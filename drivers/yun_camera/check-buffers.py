"""Allocate and release MT6789 camera mappings without starting any engine."""

import ctypes as C
import fcntl
import mmap
import os
import struct
from contextlib import ExitStack
from pathlib import Path


class Map(C.Structure):
    _fields_ = [
        ("fd", C.c_int),
        ("iova", C.c_uint64),
        ("name", C.c_char * 64),
        ("secure", C.c_bool),
        ("handle", C.c_uint32),
    ]


def check(ok, msg):
    if not ok:
        raise RuntimeError(msg)


def dma(stack, heap, cam, size):
    arg = bytearray(struct.pack("<QIIQ", size, 0, os.O_RDWR | os.O_CLOEXEC, 0))
    fcntl.ioctl(heap, 0xC0184800, arg)
    fd = struct.unpack_from("<I", arg, 8)[0]
    stack.callback(os.close, fd)
    desc = Map(fd, 0, b"yunluo-camera", False, 0)
    fcntl.ioctl(cam, 0xC0584900, desc)
    stack.callback(fcntl.ioctl, cam, 0x40584901, desc)
    # LARB13 uses bank 2. Reject mappings crossing a bank boundary.
    check(
        desc.iova >> 32 == (desc.iova + size - 1) >> 32 == 2 and not desc.handle,
        "unexpected IOVA",
    )
    data = stack.enter_context(mmap.mmap(fd, size))

    def sync(flags):
        fcntl.ioctl(fd, 0x40086200, struct.pack("<Q", flags))

    return data, desc.iova & 0xFFFFFFFF, sync, fd


def verify(test_ports=False):
    # Both LARB13 CAMSV4 and LARB9 IMGI/IMG3O use CAMMDP_DOM.
    sizes = dict(raw=2040 * 1224, img3o=3264 * 1224, cq=151 * 8, regs=0xC000, tdr=288)
    spans = []
    ports = []
    with ExitStack() as stack:
        heap = stack.enter_context(open("/dev/dma_heap/mtk_mm", "rb", buffering=0))
        cam = stack.enter_context(open("/dev/camera-mem", "r+b", buffering=0))
        for name, n in sizes.items():
            size = (n + 4095) & ~4095
            buf, addr, sync, fd = dma(stack, heap, cam, size)
            check(
                addr % 4096 == 0
                and all(addr + size <= a or addr >= b for a, b in spans),
                name,
            )
            spans.append((addr, addr + size))
            sync(2)
            try:
                buf[:] = bytes(size)
                buf[n - 1] = 0xA5
            finally:
                sync(6)
            sync(1)
            try:
                check(buf[n - 1] == 0xA5 and not any(buf[n:]), name)
            finally:
                sync(5)
            if name in ("raw", "img3o"):
                ports.append((fd, addr))
        if test_ports:
            verify_ports(ports)
    print("5 non-overlapping bank 2 mappings, CPU sync and unmap OK")


def verify_ports(ports):
    # DpWrapper_ISP::onConfigFrame: 0x15021200 and 0x15022004 - 1908.
    # No writes to the CQ thread, enable or start registers.
    offsets = (0x200, 0x890)
    meta = C.create_string_buffer(
        b"".join(
            struct.pack("<BxHH2xII", 8, 12, off, fd, 0)
            for off, (fd, _) in zip(offsets, ports, strict=True)
        )
    )
    hw = C.create_string_buffer(
        b"".join(struct.pack("<HH", off, 12) for off in offsets)
    )
    expected = [addr for _, addr in ports]
    result = (C.c_uint32 * 2)()
    job = bytearray(336)
    struct.pack_into("<QIIQ", job, 0, C.addressof(meta), 2, 0, 1 << 4)
    struct.pack_into("<I4xQ", job, 48, 2, C.addressof(hw))
    with open("/dev/camera-dip", "r+b", buffering=0) as dip, open(
        "/dev/mtk_mdp", "r+b", buffering=0
    ) as mdp, mmap.mmap(dip.fileno(), 0xC000, offset=0x15021000) as reg:

        def read(off):
            return struct.unpack_from("<I", reg, off)[0]

        check(
            not read(0x1000)
            and read(0x1004) == 2
            and not any(read(i) for i in range(0x1010, 0x102C, 4)),
            "DIP not idle",
        )
        before = [read(i) for i in offsets]
        try:
            fcntl.ioctl(mdp, 0x41507814, job)
            wait = bytearray(48)
            struct.pack_into(
                "<QI4xQ",
                wait,
                0,
                struct.unpack_from("<Q", job, 64)[0],
                2,
                C.addressof(result),
            )
            fcntl.ioctl(mdp, 0x80307815, wait)
            check(
                list(result) == expected == [read(i) for i in offsets],
                "GCE address mismatch",
            )
        finally:
            for off, value in zip(offsets, before):
                struct.pack_into("<I", reg, off, value)
            check(before == [read(i) for i in offsets], "DIP address restore failed")
        print("IMGI and IMG3O WRITE_FD, GCE readback and restore OK")


if __name__ == "__main__":
    check(
        Path("/sys/bus/platform/drivers/camera-dip/15021000.dip_a0").exists(),
        "DIP A not bound",
    )
    import sys

    verify(sys.argv[1:] == ["--idle-ports"])
