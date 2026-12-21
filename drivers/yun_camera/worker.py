# SPDX-License-Identifier: GPL-2.0
"""Yunluo MT6789 ISP6s, CAMSV4. Run only on this board as a system service."""

from collections import deque
from statistics import median
import ctypes as C
import fcntl
import hashlib
import sys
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
tuning = (ROOT / "tuning.json").read_bytes()
if (
    hashlib.sha256(tuning).hexdigest()
    != "0f41c73a2b190aec577ddfa435ad15afa3e2b209ce3d5862c8e9614a82d22483"
):
    raise ValueError("unknown sensor tables")
TABLES = json.loads(tuning)
# Preview line lengths and clocks from the two vendor sensor drivers.
TIMING = [(3640, 280000000), (3800, 288000000)]
WIDTH, HEIGHT = 1632, 1224
FRAME = WIDTH * HEIGHT
HEADER = 4096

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
        self.estimates = deque(maxlen=5)
        self.white = self.white_goal = (len(self.table["awb"]) - 1) / 2
        self.black = self.table["black"]
        self.program = self.table["exposure"]
        # Start on the first 50 Hz plateau. Convert microseconds to whole sensor lines.
        self.select(
            next(
                i
                for i, row in enumerate(self.program)
                if row[0] == self.program[i + 1][0] and row[0] > 9000
            )
        )

        self.goal = self.index

    def select(self, index):
        self.index = index
        us, analog, digital = self.program[index]
        line, clock = TIMING[self.slot]
        self.exposure = round(us * clock / (line * 1000000))
        self.gain = analog // 16
        self.energy = us * analog
        self.digital = digital

    def update(self, data, slot):
        # Sample a grid, not a single diagonal. Only statistics cross into
        # userspace. All pixel transforms, including white balance, stay on DIP.
        rows = [
            b"".join(
                data[i + y * WIDTH : i + y * WIDTH + WIDTH - 1 : 48]
                for y in range(0, HEIGHT - 1, 48)
            )
            for i in (0, 1, WIDTH, WIDTH + 1)
        ]
        r, g, h, b = (rows[1], rows[0], rows[3], rows[2]) if not slot else rows
        black = self.black
        level = max(1, (sum(g) + sum(h)) / (len(g) + len(h)) - black)
        target = self.energy * self.table["target"] / level
        self.goal = min(
            range(len(self.program)),
            key=lambda i: abs(
                self.program[i][0] * self.program[i][1] * self.program[i][2] / 1024
                - target
            ),
        )
        valid = [
            (x - black, (y + z) / 2 - black, w - black)
            for x, y, z, w in zip(r, g, h, b)
            if min(x, y, z, w) > black and max(x, y, z, w) < 255
        ]
        if valid:
            sr, sg, sb = map(sum, zip(*valid))
            self.estimates.append((sg / sr, sg / sb))
            red, blue = map(median, zip(*self.estimates))
            # Project onto adjoining factory illuminants. Interpolate each
            # register field separately so a carry cannot change another gain.
            points = [(x / y, z / y) for x, y, z in self.table["awb"]]
            candidates = []
            for i, ((x, y), (u, v)) in enumerate(zip(points, points[1:])):
                dx, dy = u - x, v - y
                t = max(
                    0, min(1, ((red - x) * dx + (blue - y) * dy) / (dx * dx + dy * dy))
                )
                candidates.append(
                    ((x + t * dx - red) ** 2 + (y + t * dy - blue) ** 2, i + t)
                )
            self.white_goal = min(candidates)[1]
        if len(sys.argv) > 1:
            print(
                "control",
                self.index,
                self.goal,
                round(level, 1),
                round(self.white, 2),
                round(self.white_goal, 2),
            )

    def advance(self):
        # At most one neighbouring 50 Hz program line per frame.
        if self.index != self.goal:
            self.select(self.index + (1 if self.index < self.goal else -1))
            self.feature(3004, self.exposure)
            self.feature(3006, self.gain)
        self.white += max(-1 / 8, min(1 / 8, (self.white_goal - self.white) / 6))


class Focus:
    """Contrast AF on centre luma samples. The driver parks the VCM on close."""

    def __init__(self, lens):
        self.lens = lens
        self.steps = TABLES[0]["focus"]
        check(
            len(self.steps) == 17
            and self.steps == sorted(set(self.steps))
            and 0 < self.steps[0] < self.steps[-1] < 1024,
            "AF table",
        )
        result = fcntl.ioctl(lens, 0x4020410A, bytearray(b"CN3927AF".ljust(32, b"\0")))
        check(result == 1, "CN3927AF selection")
        self.reference = None
        self.history = deque(maxlen=6)
        self.move(0)
        self.wait = 10
        self.scan = []

    def move(self, i):
        pos = self.steps[i]
        fcntl.ioctl(self.lens, 0x40044101, pos)
        info = bytearray(16)
        fcntl.ioctl(self.lens, 0x80104100, info)
        check(struct.unpack_from("<I", info)[0] == pos, "CN3927AF move")
        self.index = i
        self.wait = 3

    @staticmethod
    def score(frame):
        # Compare short and long edges to reduce sensitivity to illumination.
        fine = coarse = 0
        for row in range(HEIGHT // 3, 2 * HEIGHT // 3, 12):
            off = 4 + 2 * (row * WIDTH + WIDTH // 3)
            y = frame[off : off + 2 * (WIDTH // 3) : 4]
            fine += sum(abs(a - b) for a, b in zip(y, y[1:]))
            coarse += sum(abs(a - b) for a, b in zip(y, y[5:]))
        return fine / max(1, coarse)

    def update(self, frame):
        if self.wait:
            self.wait -= 1
            return
        score = self.score(frame)
        if self.reference is not None:
            self.wait = 3
            self.history.append(score)
            if len(self.history) < self.history.maxlen:
                return
            # Only restart if the entire recent window has moved away
            # from the locked contrast. Avoid hunting on isolated frames.
            if abs(median(self.history) - self.reference) < max(
                self.tolerance, max(self.history) - min(self.history)
            ):
                return
            self.reference = None
            self.history.clear()
            self.scan = []
            self.move(0)
            return
        self.scan.append((score, self.index))
        if self.index < 16 and not self.index % 4:
            self.move(self.index + 4)
            return
        if len(self.scan) == 5:
            best = max(self.scan)[1]
            self.refine = [i for i in (best - 2, best + 2) if 0 <= i <= 16]
        if self.refine:
            self.move(self.refine.pop())
            return
        self.reference, best = max(self.scan)
        self.tolerance = max(
            (self.reference - min(self.scan)[0]) / 2, self.reference / 8
        )
        self.move(best)
        self.wait = 15
        print("AF", self.steps[best], round(self.reference, 3), flush=True)


def dip_setup(stack, dev, slot, heap, cam, buffers, frame):
    data = (ROOT / f"job{slot}.bin").read_bytes()
    if (
        hashlib.sha256(data).hexdigest()
        != (
            "644d0b3daa54a4084b08c7fe51e30fb1420d737b4b90cabec74e85e89c826c43",
            "7317e5c292ea20ae101b2e18d436f38882346e7b3cfeb8e5abf8ea673dbdab77",
        )[slot]
    ):
        raise ValueError("job")
    check(len(data) == 1208 + 0xC000 + 3 * 34 * 4, "job size")
    cq = bytearray(data[:1208])
    image = data[1208 : 1208 + 49152]
    tdr = data[1208 + 49152 :]
    N = FRAME
    dip = dev("camera-dip")
    m = stack.enter_context(mmap.mmap(dip.fileno(), 0xC000, offset=0x15021000))

    def r(i):
        return struct.unpack_from("<I", m, i)[0]

    def w(i, v):
        struct.pack_into("<I", m, i, v)

    if (
        r(0x1000)
        or r(0x1004) != 2
        or r(0x1204) != 17
        or r(0x1210) != 1208
        or any(r(i) for i in range(0x1010, 0x102C, 4))
    ):
        raise ValueError("DIP not idle")
    spans = [(a, a + len(b)) for b, a, _ in buffers]

    def alloc(content, size):
        buf, addr, sync = dma(stack, heap, cam, size)
        if (
            not addr
            or addr % 4096
            or any(addr < b and a < addr + size for a, b in spans)
        ):
            raise ValueError("IOVA")
        spans.append((addr, addr + size))
        sync(2)
        buf[: len(content)] = content
        buf[len(content) :] = bytes(size - len(content))
        sync(6)
        return buf, addr, sync

    profile = (ROOT / "p2.json").read_bytes()
    check(
        hashlib.sha256(profile).hexdigest()
        == "afda5cc4b9c53642efe93acf50be18f459520f091efa4e4ece4a2bf5c7b11da7",
        "P2",
    )
    presets = json.loads(profile)[slot]["presets"]
    regs, regaddr, regsync = alloc(image, 65536)
    previous = None
    for idx in range(150):
        cmd, offset = struct.unpack_from("<II", cq, idx * 8)
        if cmd == 0x04004184:
            continue
        if not 0 < offset < 49152 or offset + 4 * (1 + ((cmd >> 16) & 1023)) > 49152:
            raise ValueError(idx)
        struct.pack_into("<I", cq, idx * 8 + 4, regaddr + offset)
    _, cqaddr, _ = alloc(cq, 16384)
    _, tdraddr, _ = alloc(
        b"".join(
            tdr[j * len(tdr) // 3 : (j + 1) * len(tdr) // 3].ljust(1024, b"\0")
            for j in range(3)
        ),
        65536,
    )

    out, dst, sync = alloc(bytes([165]) * (2 * N + 4096), 8 << 20)

    # CAMSV has finished this RAW buffer. No CPU image conversion takes place.
    def process(src, white, digital):
        nonlocal previous
        white = round(white, 3)
        if previous != (white, digital):
            regsync(2)
            try:
                # ISP_MGR_DGN::apply_P2 maps the Q10 exposure table gain in Q12 to all four
                # 21-bit channels, separately from the sensor analogue gain.
                check(1024 <= digital <= 2560, "DGN range")
                struct.pack_into("<4I", regs, 0x2300, *([digital << 2] * 4))
                i = min(int(white), len(presets) - 2)
                t = white - i
                for group in ("OBC", "WB"):
                    for (addr, a), (other, b) in zip(
                        presets[i][group], presets[i + 1][group]
                    ):
                        if a == b:
                            continue
                        check(
                            addr == other
                            and addr
                            in (0x2244, 0x2248, 0x224C, 0x2250, 0x2380, 0x2384),
                            "WB range",
                        )
                        value = sum(
                            round(
                                (1 - t) * ((a >> shift) & 65535)
                                + t * ((b >> shift) & 65535)
                            )
                            << shift
                            for shift in (0, 16)
                        )
                        struct.pack_into("<I", regs, addr, value)
            finally:
                regsync(6)
            previous = (white, digital)
        ports = {
            0x200: src,
            0x890: dst,
            4: tdraddr,
            0x1208: cqaddr,
            0x11AC: r(0x11AC) | 0xC00,
        }
        before = {i: r(i) for i in ports}
        try:
            for i, v in ports.items():
                w(i, v)
                check(r(i) == v, "DIP address")
            for j in range(3):
                w(4, tdraddr + j * 1024)
                w(0x1000, 1)
                limit = time.monotonic() + 0.1
                while r(0x1000) and time.monotonic() < limit:
                    time.sleep(0.0002)
                check(not r(0x1000) and r(0x10A8) & 1 and r(0x1004) == 2, "DIP timeout")
            sync(1)
            try:
                check(out[2 * N : 2 * N + 4096] == bytes([165]) * 4096, "IMG3O overrun")
                memoryview(frame)[4:] = memoryview(out)[: 2 * N]
            finally:
                sync(5)
        finally:
            # The driver reset callback is empty. Quiesce before relinquishing IOVAs.
            if r(0x1004) == 2:
                for v in (3, 2, 6, 2):
                    w(0x1004, v)
                    time.sleep(0.001)
            if not any(r(i) for i in (0x1000, 0x1150, 0x1154, 0x1158)):
                for i in range(0x1010, 0x102C, 4):
                    w(i, 0)
            if (
                r(0) != 0x3FFFFFFF
                or r(0x1000)
                or r(0x1004) != 2
                or any(r(i) for i in (0x1150, 0x1154, 0x1158))
            ):
                print("DIP not idle, holding mappings", flush=True)
                while True:
                    signal.pause()
            for i, v in before.items():
                w(i, v)

    return process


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
    # Flip the sensor readout before stream-on. The horizontal Bayer phase
    # changes with it. GC08A3 uses bit 0, HI846 uses bit 9 (high byte).
    address, expected, flipped = ((0x0101, 0, 1), (0x000E, 2, 3))[slot]

    def read_orientation():
        return struct.unpack_from("<I", feature(3012, address), 4)[0]

    original = read_orientation()
    check(original in (expected, flipped), f"unexpected orientation {original:x}")
    feature(3011, address | flipped << 32)
    focus = None if slot else Focus(dev("MAINAF"))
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
    frame = bytearray(4 + FRAME * 2)
    struct.pack_into("<I", frame, 0, token)
    process = dip_setup(stack, dev, slot, heap, cam, buffers, frame)
    gains = deque([ctrl.digital, ctrl.digital])
    count = 0
    fcntl.ioctl(isp, 0x40086B18, pack(11, 12))
    try:
        feature(3006, ctrl.gain)
        feature(3104, ctrl.exposure)
        limit = time.monotonic() + 1
        while running and (worker is None or demand(worker) == token):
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
            count += 1
            if count == 3:
                check(read_orientation() == flipped, "sensor orientation")
            enqueue(count % 2)
            if count % 4 == 2:
                sync(1)
                try:
                    ctrl.update(data, slot)
                finally:
                    sync(5)
            ctrl.advance()
            gains.append(ctrl.digital)
            process(buffers[(count - 1) % 2][1], ctrl.white, gains.popleft())
            limit = time.monotonic() + 1
            if focus:
                focus.update(frame)
            if worker is None:
                if count in (1, 5, 12, 20, 60, 90):
                    y = frame[4::202]
                    print(
                        "sample",
                        slot,
                        count,
                        min(y),
                        max(y),
                        round(sum(y) / len(y), 2),
                        len(set(y)),
                        *[
                            round(sum(frame[i::404]) / len(frame[i::404]))
                            for i in (5, 7)
                        ],
                        hashlib.sha256(frame).hexdigest()[:12],
                    )
                if count == 90:
                    break
                continue
            limit = time.monotonic() + 1
            try:
                os.write(worker, frame)
            except BlockingIOError:
                pass
    finally:
        # VF_OFF must reach the next frame boundary while CSI still has
        # sync pulses. ISP_StopSVHW waits for CAMSV_TG_INTER_ST == idle.
        try:
            fcntl.ioctl(isp, 0x40086B18, pack(10, 12))
            deadline = time.monotonic() + 0.15
            while ((get(c, 0x16C) >> 8) & 63) not in (0, 1):
                if time.monotonic() >= deadline:
                    print("CAMSV idle timeout", hex(get(c, 0x16C)), flush=True)
                    break
                time.sleep(0.001)
        finally:
            feature(3103)
            put(c, 0x10, get(c, 0x10) & ~16)
        print(
            "slot",
            slot,
            "frames",
            count,
            "lines",
            ctrl.exposure,
            "gain",
            ctrl.gain,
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
    # Serialize debug capture and the service before opening either engine.
    lock = os.open(
        "/run/yunluo-camera.lock",
        os.O_CREAT | os.O_RDWR | os.O_CLOEXEC | os.O_NOFOLLOW,
        0o600,
    )
    fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    if len(sys.argv) > 1:
        check(sys.argv[1:] in (["0"], ["1"]), "expected camera 0 or 1")
        with ExitStack() as stack:
            capture(None, int(sys.argv[1]), stack)
        return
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
