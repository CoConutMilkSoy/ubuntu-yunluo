# SPDX-License-Identifier: GPL-2.0
"""Yunluo MT6789 ISP6s, CAMSV4. Run only on this board as a system service."""

import ctypes as C
import fcntl
import json
import mmap
import os
import signal
import struct
import time
from contextlib import ExitStack
from pathlib import Path

ROOT = Path(__file__).parent
BOARD = Path("/sys/firmware/devicetree/base/soc/kd_camera_hw1@1a004000")
SENSORS = [(0x08A3, b"gc08a3_mipi_raw"), (0x0846, b"hi846_mipi_raw")]
TABLES = json.loads((ROOT / "tuning.json").read_text())
# Preview line lengths and clocks from the two vendor sensor drivers.
TIMING = [(3640, 280000000), (3800, 288000000)]
WIDTH, HEIGHT = 1632, 1224
FRAME = WIDTH * HEIGHT
HEADER = 4096
ISP = C.CDLL(str(ROOT / "isp.so"))
ISP.convert.argtypes = [
    C.c_void_p,
    C.c_void_p,
    C.c_int,
    C.c_int,
    C.c_int,
    C.c_void_p,
    C.c_int,
    C.c_void_p,
    C.c_int,
]
ISP.convert.restype = None
running = True


class Feature(C.Structure):
    _fields_ = [
        ("slot", C.c_uint32),
        ("feature", C.c_uint32),
        ("data", C.c_void_p),
        ("size", C.POINTER(C.c_uint32)),
    ]


class Map(C.Structure):
    _fields_ = [
        ("fd", C.c_int),
        ("iova", C.c_uint64),
        ("name", C.c_char * 64),
        ("secure", C.c_bool),
        ("handle", C.c_uint32),
    ]


def pack(*v):
    return struct.pack("<" + "I" * len(v), *v)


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

    return data, desc.iova & 0xFFFFFFFF, sync


def receiver(bits, s, a, slot):
    # Two analog slices per port, followed by digital PHY and CSI receiver.
    base = slot * 0x4000
    for off in (base, base + 0x1000):
        for reg, mask, val in [
            (4, 0x70F77, 0x20844),
            (8, 0x77031F1F, 0x44001010),
            (0x14, 0xFF7F, 0x77),
            (0x24, 0xFFFF0000, 0x30030000),
            (0xF0, 0x30000, 0x20000),
            (12, 0x1F1F, 0x1010),
            (16, 0x1F1F, 0x1010),
            (0, 0x600000, 0),
            (24, 0x3F3F3F3F, 0x90909),
            (28, 0x3F3F3F3F, 0x90909),
        ]:
            bits(a, off + reg, mask, val)
    digital = base + 0x2000
    for i in range(4):
        bits(a, digital + 0x20 + i * 4, 0x20FFFFFF, 0x20201702)
    for i in (16, 20):
        bits(a, digital + i, 0xFF0000, 0)
    bits(a, base + 0x3018, 16, 16)
    rx = slot * 0x2000
    bits(s, rx + 0xAE0, 0x20000, 0x20000)
    bits(s, rx + 0xA10, 0x100, 0x100)
    bits(s, rx + 0xA04, 1, 0)
    bits(s, rx + 0xA00, 0xFFFFFFFF, 3 if slot else 15)
    bits(s, rx + 0xA08, 0x7FF, 0)
    bits(s, rx + 0x210, 1, 1)
    bits(s, rx + 0x200, 1, 1)
    bits(s, 0x60 + 4 * slot, 3, 1)
    for off in (base, base + 0x1000):
        bits(a, off, 0x707700, 0x4700 if off == base else 0x700)
        bits(a, off + 0x14, 0xFF7F, 0x45)
        bits(a, off + 0x20, 0x3F0000, 0)
        for state, delay in [(0, 200), (1, 30), (3, 1)]:
            bits(a, off, 3, state)
            time.sleep(delay / 1e6)
        bits(a, off + 0x20, 0x3F0000, 0x3F0000)
    bits(a, digital + 4, 0x777707, 0x403102)
    bits(a, digital, 0xF03, 0xF01)
    bits(a, digital + 4, 0x80000000, 0x80000000)
    # VC0 RAW10, one pixel per clock, SENINF mux 0 -> CAMSV4.
    bits(s, rx + 0xA20, 0x3F1F31, 0x2B0011)
    bits(s, 0x10, 15, slot * 2)
    bits(s, 0xD00, 6, 6)
    bits(s, 0xD00, 6, 0)
    bits(s, 0xD04, 0x30F, 8)
    bits(s, 0xD00, 1, 1)
    for offset in (0x400, 0x404, 0x408, 0x40C):
        bits(s, offset, 0x0F0F0F0F, 0)
    bits(s, 0x438, 0xFFFFFFFF, 0)
    bits(s, 0x560, 3, 0)
    bits(s, 0x410, 0x1FFF, 0x1FFF)


class Controls:
    def __init__(self, slot, feature):
        self.table = TABLES[slot]
        self.slot = slot
        self.feature = feature
        self.black = self.table["black"]
        self.noise = 0
        self.illuminants = [
            (round(r * 512 / g), round(b * 512 / g)) for r, g, b in self.table["awb"]
        ]
        self.set_white(len(self.illuminants) - 1)
        self.program = self.table["exposure"]
        # Start on the first 50 Hz plateau. Convert microseconds to whole sensor lines.
        self.select(
            next(
                i
                for i, row in enumerate(self.program)
                if row[0] == self.program[i + 1][0] and row[0] > 9000
            )
        )

    def set_white(self, i):
        self.red, self.blue = self.illuminants[i]
        matrices = self.table["ccm"]
        # Nearest table position. Android's proprietary scene classifier is unavailable.
        index = round(i * (len(matrices) - 1) / (len(self.illuminants) - 1))
        self.matrix = (C.c_int * 9)(*matrices[index])

    def select(self, index):
        us, analog, digital = self.program[index]
        line, clock = TIMING[self.slot]
        self.exposure = round(us * clock / (line * 1000000))
        self.gain = analog // 16
        self.energy = us * analog
        # ISP6s GMA has 192 packed RGB knots on a nonuniform 10-bit grid.
        lut = self.table["gamma"] + [1023]

        def gamma(x):
            x = min(1023, x * 4 * digital / 1024)
            step = 1 << max(0, int(x).bit_length() - 6)
            pos = x / step + 32 * (step.bit_length() - 1)
            i = int(pos)
            return round((lut[i] + (lut[i + 1] - lut[i]) * (pos - i)) * 255 / 1023)

        self.curve = bytes(gamma(v) for v in range(256))

    def update(self, data, slot):
        end = FRAME - WIDTH - 2
        rows = [data[i : end : 2 * (WIDTH + 1)] for i in (0, 1, WIDTH, WIDTH + 1)]
        r, g, h, b = (rows[1], rows[0], rows[3], rows[2]) if slot else rows
        # Estimate noise directly from the two green samples in each Bayer quad.
        differences = sorted(abs(x - y) for x, y in zip(g, h))
        self.noise = differences[len(differences) // 2]
        black = self.black
        level = max(1, (sum(g) + sum(h)) / (len(g) + len(h)) - black)
        target = self.energy * self.table["target"] / level
        i = min(
            range(len(self.program)),
            key=lambda i: abs(
                self.program[i][0] * self.program[i][1] * self.program[i][2] / 1024
                - target
            ),
        )
        self.select(i)
        self.feature(3004, self.exposure)
        self.feature(3006, self.gain)
        valid = [
            (x - black, (y + z) / 2 - black, w - black)
            for x, y, z, w in zip(r, g, h, b)
            if min(x, y, z, w) > black and max(x, y, z, w) < 255
        ]
        if valid:
            sr, sg, sb = map(sum, zip(*valid))
            red, blue = 512 * sg / sr, 512 * sg / sb
            self.set_white(
                min(
                    range(len(self.illuminants)),
                    key=lambda i: (red - self.illuminants[i][0]) ** 2
                    + (blue - self.illuminants[i][1]) ** 2,
                )
            )


def capture(worker, token, stack):
    slot = token & 1

    def dev(name):
        return stack.enter_context(open("/dev/" + name, "r+b", buffering=0))

    # RAWB must stay powered for the full lifetime of LARB13 writes.
    for larb in ("1a010000.smi_larb17", "1a001000.smi_larb13"):
        power = Path("/sys/bus/platform/devices") / larb / "power"
        control = power / "control"
        if control.read_text().strip() == "auto":
            control.write_text("on")
            stack.callback(control.write_text, "auto")
        check((power / "runtime_status").read_text().strip() == "active", larb)
    heap = dev("dma_heap/mtk_mm")
    cam = dev("camera-mem")
    buffers = [dma(stack, heap, cam, 2 * 1024 * 1024) for _ in range(2)]
    header, hdr, _ = dma(stack, heap, cam, HEADER)
    isp = dev("camera-isp")
    sen = dev("seninf")
    fcntl.ioctl(isp, 0xC0086B32, pack(12, 1))
    stack.callback(fcntl.ioctl, isp, 0xC0086B32, pack(12, 0))

    def mm(f, off, n):
        return stack.enter_context(mmap.mmap(f.fileno(), n, offset=off))

    c = mm(isp, 0x1A094000, 0x1000)
    s = mm(sen, 0x1A004000, 0xA000)
    a = mm(sen, 0x11C80000, 0x10000)

    def get(m, o):
        return struct.unpack_from("<I", m, o)[0]

    def put(m, o, v):
        struct.pack_into("<I", m, o, v)

    def setr(m, o, v):
        stack.callback(put, m, o, get(m, o))
        put(m, o, v)

    def bits(m, o, mask, v):
        setr(m, o, (get(m, o) & ~mask) | v)

    check(
        get(c, 0x10) == 0x50000000
        and not any(get(c, i) for i in (0x18, 0x130, 0x134, 0x420)),
        "CAMSV busy",
    )
    put(c, 0x20, 1)
    try:
        until = time.monotonic() + 0.02
        while get(c, 0x20) & 3 != 3:
            check(time.monotonic() < until, "CAMSV reset timeout")
            time.sleep(0.0001)
        put(c, 0x20, 4)
    finally:
        put(c, 0x20, 0)
    sensor = dev("kd_camera_hw")

    def feature(n, val=0):
        buf = C.create_string_buffer(48)
        size = C.c_uint32(48)
        struct.pack_into("<Q", buf, 0, val)
        arg = Feature(slot, n, C.addressof(buf), C.pointer(size))
        check(not fcntl.ioctl(sensor, 0xC018690F, arg), f"sensor feature {n}")
        return buf.raw

    ident = feature(3107)
    check(
        (int.from_bytes(ident[:4], "little"), ident[4:36].split(b"\0")[0])
        == SENSORS[slot],
        "sensor mismatch",
    )
    feature(3105)
    stack.callback(feature, 3106)
    fcntl.ioctl(sensor, 0xC0186914, struct.pack("<IIQQ", slot, 0, 0, 0))
    feature(3103)
    receiver(bits, s, a, slot)
    # CAMSV4 TG and RAW8 IMGO, 1632-byte stride. Latch TOP on both sides of FBC setup.
    bits(c, 0x10, 4, 4)

    def latch():
        bits(c, 0x10, 1 << 30, 0)
        bits(c, 0x10, 1 << 30, 1 << 30)

    latch()
    setr(c, 0x138, WIDTH << 16)
    setr(c, 0x13C, HEIGHT << 16)
    bits(c, 0x30, 0x8005, 0x8005)
    bits(c, 0x5C, 1, 0)
    bits(c, 0x58, 0x80, 0)
    setr(c, 0x14, 0)
    bits(c, 0x4C, 0x7F, 8)
    bits(c, 0x2D0, 0x1F0000, 0xE0000)
    for reg, val in [
        (0x428, 0),
        (0x430, WIDTH - 1),
        (0x434, HEIGHT - 1),
        (0x438, 0x08010000 | WIDTH),
        (0x448, (HEIGHT << 16) | WIDTH),
        (0x43C, 0x80000080),
        (0x440, 0x00400030),
        (0x444, 0x00200010),
    ]:
        setr(c, reg, val)
    bits(c, 0x418, 0xE1000000, 0xE1000000)
    bits(c, 0x7B0, 0x80000000, 0)
    setr(c, 0xA00, 0x800)
    setr(c, 0x18, 0x31871 | 0x800)
    bits(c, 0x130, 0x10001, 0x10001)
    bits(c, 0xA00, 0x8000, 0x8000)
    bits(c, 0xA00, 0x400, 0x400)
    bits(c, 0x10, 0x51, 0x51)
    bits(c, 0x800, 1, 1)
    check(get(c, 0xA04) == 0, "FBC busy")
    setr(c, 0x420, buffers[0][1])
    setr(c, 0x804, hdr)

    def enqueue(index):
        put(c, 0x420, buffers[index][1])
        put(c, 0x804, hdr)
        put(c, 0x2C, 1)

    enqueue(0)
    latch()
    ctrl = Controls(slot, feature)
    frame = bytearray(4 + 800 * 600 * 2)
    struct.pack_into("<I", frame, 0, token)
    dst = C.addressof(C.c_char.from_buffer(frame, 4))
    count = 0
    fcntl.ioctl(isp, 0x40086B18, pack(11, 12))
    try:
        feature(3006, ctrl.gain)
        feature(3104, ctrl.exposure)
        limit = time.monotonic() + 1
        while running and demand(worker) == token:
            # Wait for the FBC to consume one entry. Never convert the active target.
            status = get(c, 0xA04)
            if status >> 8 & 255 == count & 255 or status & 0xFF0000:
                check(
                    time.monotonic() < limit,
                    f"CAMSV timeout {status:x} TG {get(c,0x168):x}",
                )
                time.sleep(0.002)
                continue
            data, _, sync = buffers[count % 2]
            src = C.addressof(C.c_char.from_buffer(data))
            count += 1
            enqueue(count % 2)
            sync(1)
            try:
                if count % 6 == 2:
                    ctrl.update(data, slot)
                ISP.convert(
                    src,
                    dst,
                    slot,
                    ctrl.red,
                    ctrl.blue,
                    ctrl.curve,
                    ctrl.noise,
                    ctrl.matrix,
                    ctrl.black,
                )
            finally:
                sync(5)
            limit = time.monotonic() + 1
            try:
                os.write(worker, frame)
            except BlockingIOError:
                pass
    finally:
        try:
            feature(3103)
        finally:
            fcntl.ioctl(isp, 0x40086B18, pack(10, 12))
            put(c, 0x10, get(c, 0x10) & ~16)
            time.sleep(0.025)
        print(
            "slot",
            slot,
            "frames",
            count,
            "lines",
            ctrl.exposure,
            "gain",
            ctrl.gain,
            "wb",
            ctrl.red,
            ctrl.blue,
        )


def demand(fd):
    return int.from_bytes(os.read(fd, 4), "little")


def stop(*args):
    global running
    running = False


def main():
    check(os.uname().machine == "aarch64" and C.sizeof(Map) == 88, "wrong ABI")
    for slot, (_, name) in enumerate(SENSORS):
        check(
            (BOARD / f"cam{slot}_enable_sensor").read_bytes().rstrip(b"\0") == name,
            "wrong camera board",
        )
    signal.signal(signal.SIGTERM, stop)
    signal.signal(signal.SIGINT, stop)
    fd = os.open("/dev/yun-camera", os.O_RDWR | os.O_NONBLOCK)
    while running:
        token = demand(fd)
        if not token:
            time.sleep(0.1)
            continue
        with ExitStack() as stack:
            capture(fd, token, stack)


if __name__ == "__main__":
    main()
