#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Compare every LK reservation, including split pstore and 64-bit addresses."""
import os
import shutil
import struct
import subprocess
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
OUT = HERE.parents[1] / "build/mainline"
BOARD = OUT / "images/mt6789-xiaomi-yunluo.dtb"
if os.environ.get("YUNLUO_TEST_PROFILE") == "ubuntu":
    OUT = OUT / "ubuntu"
    folder = "development" if os.environ.get("YUNLUO_DEVELOPMENT") == "1" else "images"
    BOARD = OUT / folder / "mt6789-xiaomi-yunluo-ubuntu.dtb"
if os.environ.get("YUNLUO_INSTALLED") == "1":
    BOARD = OUT / "installed/mt6789-xiaomi-yunluo-installed.dtb"
FIXTURE = OUT / "lk.dtb"


def require(ok, message):
    if not ok:
        raise SystemExit(message)


def get(path, node, prop, fmt="x"):
    return subprocess.check_output(["fdtget", "-t", fmt, path, node, prop], text=True).strip()


def listing(path, node, option="-l"):
    return subprocess.check_output(["fdtget", option, path, node], text=True).splitlines()


def put(path, node, prop, *values, fmt="x"):
    subprocess.run(["fdtput", "-t", fmt, path, node, prop, *values], check=True)


def translate(src, dest, board=BOARD):
    tree = subprocess.check_output([OUT / "handoff", src, board])
    require(tree, "LK input was not recognized")
    dest.write_bytes(tree)


def reservations(path):
    data = path.read_bytes()
    off = struct.unpack_from(">I", data, 16)[0]
    result = []
    while True:
        base, size = struct.unpack_from(">QQ", data, off)
        if not size:
            return result
        result.append((base, size))
        off += 16


def regions(path):
    intervals = []
    for name in listing(path, "/reserved-memory"):
        node = "/reserved-memory/" + name
        props = listing(path, node, "-p")
        if "reg" not in props:
            require("reusable" in props and "size" in props, f"unknown reservation {name}")
            continue
        hi, lo, shi, slo = (int(x, 16) for x in get(path, node, "reg").split())
        start = hi << 32 | lo
        size = shi << 32 | slo
        framebuffer = "compatible" in props and get(path, node, "compatible", "s") == "mediatek,framebuffer"
        intervals.append((start, start + size, "no-map" in props or framebuffer))
    merged = []
    for start, end, nomap in sorted(intervals):
        require(not merged or merged[-1][1] <= start, "overlapping memory reservations")
        if merged and merged[-1][1:] == (start, nomap):
            start = merged.pop()[0]
        merged.append((start, end, nomap))
    return merged, len(intervals)


def verify(src, dst):
    translate(src, dst)
    require(dst.stat().st_size < 65536, "translated tree exceeds scratch space")
    require(get(dst, "/", "compatible", "s") == "xiaomi,yunluo mediatek,mt6789", "wrong board")
    require(get(src, "/memory", "reg") == get(dst, "/memory", "reg"), "changed memory map")
    require(reservations(src) == reservations(dst), "lost FDT header reservations")
    before, count = regions(src)
    after, total = regions(dst)
    require(before == after and total == count + 2, "changed protected memory intervals")
    args = get(dst, "/chosen", "bootargs", "s")
    require("rdinit=/yunluo/init" in args and "androidboot" not in args, "wrong command line")
    for prop in ("linux,initrd-start", "linux,initrd-end"):
        require(get(src, "/chosen", prop) == get(dst, "/chosen", prop), f"changed {prop}")
    require(get(dst, "/reserved-memory/ramoops@4811f000", "reg") == "0 4811f000 0 40000",
            "incompatible ramoops console layout")
    cpus = [n for n in listing(dst, "/cpus") if n.startswith("cpu@")]
    require(len(cpus) == 8, "missing CPUs")
    print(f"LK handoff: {count} fixed reservations, {total} output regions, memory coverage and flags OK")


def touch_panels(src, result):
    path = "/soc/spi@1100a000/touchscreen@0"
    require(get(BOARD, path, "status", "s") == "disabled", "touch enabled without panel")
    require(get(BOARD, path, "touchscreen-size-x", "u") == "1200" and
            get(BOARD, path, "touchscreen-size-y", "u") == "2000", "wrong touch dimensions")
    properties = listing(BOARD, path, "-p")
    require(all("touchscreen-inverted-" + axis in properties for axis in ("x", "y")) and
            "touchscreen-swapped-x-y" not in properties, "wrong 180 degree touch transform")
    require(get(BOARD, path, "interrupts") == "8 1", "wrong touch interrupt")
    for panel, fw in ((b"l83_36_02_0a_cphy_vdo_lcm_drv\0", "01"),
                      (b"l83_44_02_0b_cphy_vdo_lcm_drv\0", "02"),
                      (b"l83_44_02_0c_cphy_vdo_lcm_drv\0", "02"),
                      (b"l83_36_02_0a_cphy_vdo_lcm_drv", None),
                      (b"l83_36_02_0a_cphy_vdo_lcm_drv-unknown\0", None),
                      (b"unknown\0", None)):
        shutil.copyfile(FIXTURE, src)
        tag = struct.pack("<QIII", 0x52000000, 1, 9000, 0x1c10000) + panel
        put(src, "/chosen", "atag,videolfb", *(f"{b:x}" for b in tag), fmt="bx")
        put(src, "/chosen", "atag,videolfb-lcmname", "stale-name", fmt="s")
        translate(src, result)
        fb = next(n for n in listing(result, "/chosen", "-l") if n.startswith("framebuffer@"))
        require(get(result, "/chosen/" + fb, "format", "s") == "a8r8g8b8",
                "LK overlay requires opaque ARGB output")
        require("panel" not in listing(result, "/chosen/" + fb, "-p") and
                get(result, "/chosen/" + fb, "width-mm", "u") == "139" and
                get(result, "/chosen/" + fb, "height-mm", "u") == "231", "wrong L83 panel mapping")
        if os.environ.get("YUNLUO_INSTALLED") == "1":
            for unit in ("panel@14013000", "display-controller@14006000"):
                require(get(result, "/soc/" + unit, "status", "s") ==
                        ("okay" if fw else "disabled"), "unsafe display handoff")
            simple = "/chosen/" + fb
            disabled = ("status" in listing(result, simple, "-p") and
                        get(result, simple, "status", "s") == "disabled")
            require(disabled == bool(fw), "duplicate or missing display ownership")
        if fw:
            require(get(result, path, "status", "s") == "okay" and
                    get(result, path, "firmware-name", "s") ==
                    f"novatek_nt36523_L83_fw{fw}.bin", "incorrect firmware selected")
        else:
            require(get(result, path, "status", "s") == "disabled" and
                    "firmware-name" not in listing(result, path, "-p"),
                    "touch enabled for unknown panel")
    print("LK handoff: L83 panel selection, unknown panel and 180 degree touch transform OK")


def radio_regions(src, result):
    wifi, conn = "/soc/wifi@18000000", "/soc/consys@18002000"
    dma, emi = "/reserved-memory/wifi@bf000000", "/reserved-memory/conn@7d000000"
    shutil.copyfile(FIXTURE, src)
    for node in ("/soc", wifi, dma, emi):
        subprocess.run(["fdtput", "-c", src, node], check=True)
    put(src, wifi, "memory-region", "ba")
    put(src, dma, "phandle", "ba")
    for node, addr, size, compat in ((dma, "bf000000", "600000", "shared-dma-pool"),
                                     (emi, "7d000000", "500000", "mediatek,consys_emi_reserved")):
        put(src, node, "reg", "0", addr, "0", size)
        put(src, node, "compatible", compat, fmt="s")
        put(src, node, "no-map")
    translate(src, result)
    for node, base in ((wifi, "bf000000"), (conn, "7d000000")):
        region = "/reserved-memory/reserved@" + base
        require(get(result, node, "status", "s") == "okay" and
                get(result, node, "memory-region") == get(result, region, "phandle") and
                "no-map" in listing(result, region, "-p"), "wrong radio memory mapping")
    for node, prop in ((dma, "no-map"), (emi, "no-map"), (wifi, "memory-region")):
        subprocess.run(["fdtput", "-d", src, node, prop], check=True)
        translate(src, result)
        require(all(get(result, n, "status", "s") == "disabled" for n in (wifi, conn)),
                "radio enabled without a valid LK reservation")
        put(src, node, prop, *(["ba"] if node == wifi else []))
    print("LK handoff: protected CONSYS and Wi-Fi regions and missing mappings OK")


def thermal_cells(src, result):
    node = "/soc/thermal-sensor@1100b000"
    require(get(BOARD, node, "#thermal-sensor-cells") == "1", "invalid thermal binding")
    data = bytes(range(256)) * 3
    for count in (192, 191, 193):
        shutil.copyfile(FIXTURE, src)
        tag = struct.pack("<I", count) + data
        put(src, "/chosen", "atag,devinfo", *(f"{b:x}" for b in tag), fmt="bx")
        translate(src, result)
        require("atag,devinfo" not in listing(result, "/chosen", "-p"), "devinfo leaked")
        if count == 192:
            raw = get(result, node, "mediatek,lvts-calibration", "bx")
            actual = bytes(int(x, 16) for x in raw.split())
            require(get(result, node, "status", "s") == "okay" and
                    actual == data[0x1b4:0x1e0] + data[0x2f8:0x300], "wrong LVTS cells")
        else:
            require(get(result, node, "status", "s") == "disabled", "bad devinfo accepted")
    print("LK handoff: LVTS logical calibration cells, bounds and privacy OK")


def run():
    subprocess.run(["dtc", "-I", "dts", "-O", "dtb", "-o", FIXTURE, HERE / "lk.dts"], check=True)
    with tempfile.TemporaryDirectory(dir=OUT) as tmp:
        result = Path(tmp) / "translated.dtb"
        src = Path(tmp) / "test.dtb"
        if os.environ.get("YUNLUO_TEST_PROFILE") == "ubuntu":
            touch_panels(src, result)
            radio_regions(src, result)
            thermal_cells(src, result)
        verify(FIXTURE, result)
        if live := os.environ.get("LK_DTB"):
            verify(Path(live), result)
        if os.environ.get("YUNLUO_INSTALLED") == "1":
            timer = "/soc/timer@10017000"
            require(get(result, timer, "interrupts", "u") == "0 265 4" and
                    get(result, timer, "clocks", "u") ==
                    get(result, "/clock-13000000", "phandle", "u") and
                    get(result, "/clock-13000000", "clock-frequency", "u") == "13000000",
                    "wrong idle broadcast timer")
            for cpu in range(8):
                suffix = "l" if cpu < 6 else "b"
                states = [f"/cpus/idle-states/{name}_{suffix}"
                          for name in ("cpuoff", "clusteroff")]
                refs = get(result, f"/cpus/cpu@{cpu * 256:x}", "cpu-idle-states", "u")
                require(refs.split() == [get(result, state, "phandle", "u") for state in states],
                        f"wrong idle states on CPU {cpu}")
            print("LK handoff: PSCI idle states and broadcast timer OK")
            port = "/soc/i2c@11e00000/typec@60"
            connector = port + "/connector"
            require("vbus-supply" not in listing(result, "/soc/i2c@11e00000", "-p"),
                    "the I2C controller must not use connector VBUS")
            require(get(result, port, "compatible", "s") == "willsemi,wusb3801" and
                    get(result, port, "interrupts", "u") == "26 8", "wrong Type-C controller")
            require(get(result, connector, "try-power-role", "s") == "sink" and
                    get(result, connector, "vbus-supply", "u") ==
                    get(result, "/soc/i2c@11017000/charger@6a/usb-otg-vbus", "phandle", "u"),
                    "missing protected Type-C VBUS supply")
            require(get(result, connector + "/port/endpoint", "remote-endpoint", "u") ==
                    get(result, "/soc/usb@11200000/port/endpoint", "phandle", "u"),
                    "incorrect USB role switch")
            print("LK handoff: Type-C IRQ, sink preference, role switch and protected VBUS OK")
            csi = "/soc/camera@1a094000"
            require(get(result, csi, "interrupts", "u") == "0 361 4", "wrong CAMSV4 IRQ")
            dip = "/soc/isp@15021000"
            iommu = get(result, "/soc/iommu@14016000", "phandle", "u")
            for engine, larb, ports in ((csi, 13, range(6, 9)), (dip, 9, range(15))):
                ids = get(result, engine, "iommus", "u").split()
                require(ids[::2] == [iommu] * len(ports) and
                        list(map(int, ids[1::2])) == [larb * 32 + i for i in ports],
                        f"wrong DMA ports on {engine}")
            regs = list(map(int, get(result, csi, "reg", "u").split()))
            require(regs[4:8] == [0, 0x1a004000, 0, 0x4000], "SENINF overlaps SMI")
            buses = get(result, "/camera-sensors", "i2c-buses", "u").split()
            require(buses == [get(result, "/soc/i2c@" + addr, "phandle", "u")
                              for addr in ("11eb2000", "11eb1000")], "wrong sensor buses")
            print("LK handoff: camera buses, CSI apertures and ISP DMA ports OK")
            spi = "/soc/spi@11012000"
            accel = spi + "/accelerometer@0"
            require(get(result, spi, "interrupts", "u") == "0 193 4" and
                    get(result, accel, "compatible", "s")
                    == "xiaomi,yunluo-bma4xy", "wrong accelerometer SPI mapping")
            require(get(result, "/", "chassis-type", "s") == "tablet" and
                    get(result, accel, "mount-matrix", "s") == "0 1 0 1 0 0 0 0 1",
                    "wrong tablet posture or accelerometer axes")
            for edge, delay in (("setup", 200), ("hold", 200), ("inactive", 2000)):
                require(get(result, accel, f"spi-cs-{edge}-delay-ns", "u") == str(delay),
                        f"wrong BMA4xy chip select {edge} timing")
            print("LK handoff: tablet posture, BMA4xy matrix and SPI timing OK")
            require(get(result, "/soc/spi@1100a000/touchscreen@0", "panel", "u") ==
                    get(result, "/soc/panel@14013000", "phandle", "u"),
                    "touch controller must follow the L83 panel")
            keys = "/soc/pwrap@10026000/pmic/keys"
            # The PMIC driver assigns interrupts in child order.
            require(listing(result, keys) == ["power", "home"] and
                    get(result, keys + "/power", "linux,keycodes", "u") == "152" and
                    get(result, keys + "/home", "linux,keycodes", "u") == "115",
                    "wrong PMIC screen-lock/volume-up mapping")
            kpd = "/soc/keypad@10010000"
            require(get(result, kpd, "linux,keymap", "u") == "114" and
                    get(result, kpd, "interrupts", "u") == "0 106 1",
                    "wrong volume-down mapping")
            print("LK handoff: panel follower, screen lock and volume keys OK")
        require(not subprocess.check_output([OUT / "handoff", BOARD, BOARD]), "unexpected match")
        for node, prop, value in (
            ("/chosen", "linux,initrd-end", "58000000"),
            ("/chosen", "linux,initrd-start", "48090000"),
            ("/chosen", "linux,initrd-start", "0 0 0"),
            ("/memory", "reg", "0 40000000 0 80000000"),
            ("/reserved-memory/tee@44400000", "reg", "1 3ffff000 0 2000"),
            ("/reserved-memory", "#size-cells", "1"),
        ):
            shutil.copyfile(FIXTURE, src)
            put(src, node, prop, *value.split())
            p = subprocess.run([OUT / "handoff", src, BOARD], capture_output=True)
            require(p.returncode == 1 and not p.stdout, f"accepted invalid {node}/{prop}")
        for args in (("-r", "/reserved-memory/scp@44600000"),
                     ("-r", "/gpio-keys/hall_key"),
                     ("-d", "/reserved-memory/tee@44400000", "no-map"),
                     ("-d", "/chosen", "linux,initrd-end")):
            shutil.copyfile(FIXTURE, src)
            subprocess.run(["fdtput", args[0], src, *args[1:]], check=True)
            p = subprocess.run([OUT / "handoff", src, BOARD], capture_output=True)
            require(p.returncode == 1 and not p.stdout, f"unsafe fallback after dropping {args[-1]}")
        shutil.copyfile(FIXTURE, src)
        put(src, "/chosen", "linux,initrd-start", "0", "58000000")
        put(src, "/chosen", "linux,initrd-end", "0", "58200000")
        put(src, "/chosen", "atag,videolfb-fb_base_l", "52001000")
        verify(src, result)
        require(not listing(result, "/chosen"), "unexpected framebuffer with wrong address")
        print("LK handoff: negative cases, 32/64-bit initrd and display fallback OK")


if __name__ == "__main__":
    run()
