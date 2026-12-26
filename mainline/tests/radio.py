#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Read-only on-device checks for the L83 radios. Run as root with both on."""
import argparse
import os
from pathlib import Path
import re
import socket
import struct
import subprocess
import time

PARTITION = Path("/dev/disk/by-partlabel/nvdata")


def require(condition, message):
    if not condition:
        raise SystemExit(message)


def factory_address(name, length, offset):
    record = subprocess.check_output(
        ["debugfs", "-R", f"cat /APCFG/APRDEB/{name}", PARTITION],
        stderr=subprocess.DEVNULL,
    )
    require(len(record) == length + 2, f"{name}: unexpected length")
    checksum = 0
    for index, value in enumerate(record[:-2]):
        checksum = (checksum ^ value if index % 2 else checksum + value) & 255
    require(record[-2:] == bytes((0xaa, checksum)), f"{name}: invalid trailer")
    fw = Path("/lib/firmware", os.uname().release, "yunluo", name)
    require(fw.resolve() == Path("/run/yun-radio", name), f"{name}: unexpected source")
    require(fw.stat().st_mode & 0o077 == 0, f"{name}: record is accessible to other users")
    require(fw.read_bytes() == record, f"{name}: runtime copy differs from NVDATA")
    address = record[offset:offset + 6]
    require(any(address) and not address[0] & 1, f"{name}: invalid address")
    return address.hex(":")


def check_sbc(index):
    """Check outgoing A2DP sequence numbers during 12 seconds of SBC playback."""
    # Monitor, ACL and L2CAP headers, RTP fixed header, SBC frame count and sync.
    # Read only this prefix and keep counters per stream.
    header = struct.Struct("<7H")
    previous = {}
    packets = gaps = 0
    with socket.socket(socket.AF_BLUETOOTH, socket.SOCK_RAW, socket.BTPROTO_HCI) as sock:
        sock.bind((socket.HCI_DEV_NONE, socket.HCI_CHANNEL_MONITOR))
        sock.settimeout(0.5)
        end = time.monotonic() + 12
        while time.monotonic() < end:
            try:
                data = sock.recv(28)
            except TimeoutError:
                continue
            if len(data) < 28:
                continue
            op, adapter, size, handle, acl, l2cap, cid = header.unpack_from(data)
            if op != 4 or adapter != index or handle >> 12 not in (0, 2):
                continue
            if size != acl + 4 or acl != l2cap + 4 or cid < 0x40:
                continue
            if data[14] != 0x80 or data[15] & 0x7f != 96 or data[27] != 0x9c:
                continue
            stream = (handle & 0xfff, cid, data[22:26])
            seq = int.from_bytes(data[16:18], "big")
            if stream in previous and (seq - previous[stream]) % 65536 != 1:
                gaps += 1
            previous[stream] = seq
            packets += 1
    require(packets >= 100, "Play continuous A2DP SBC audio during the check")
    require(not gaps, f"SBC: {gaps} RTP discontinuities in {packets} packets")
    print(f"SBC: {packets} outgoing RTP packets, no sequence gaps")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sbc", action="store_true", help="check an active A2DP SBC stream")
    args = parser.parse_args()
    require(os.geteuid() == 0, "Run as root on the tablet")
    for name in ("wmtdetect", "stpwmt", "wmtWifi", "stpbt"):
        require(not Path("/dev", name).exists(), f"Legacy transport /dev/{name} present")
    for name in ("radio", "bt"):
        unit = f"yunluo-mainline-{name}.service"
        subprocess.run(["systemctl", "is-active", "--quiet", unit], check=True)
        pid = subprocess.check_output(["systemctl", "show", "-p", "MainPID", "--value", unit])
        require(pid.strip() == b"0", f"{unit} still has a userspace worker")

    wifi = Path("/sys/class/net/wlan0")
    phy = (wifi / "phy80211").resolve(strict=True)
    require((phy / "device/driver/module").resolve().name == "wlan_drv_gen4m_6789",
            "Wireless PHY is not attached to Gen4m")
    address = factory_address("WIFI", 2048, 4)
    require((phy / "macaddress").read_text().strip() == address, "Wi-Fi PHY address mismatch")
    # NetworkManager may use a private address while scanning or for a connection.
    permanent = subprocess.check_output(["ethtool", "-P", "wlan0"], text=True)
    require(permanent.strip().lower().endswith(address), "Wi-Fi permanent address mismatch")
    print("Wi-Fi: Gen4m, 2048-byte calibration and permanent MAC OK")

    controllers = [p for p in Path("/sys/class/bluetooth").glob("hci*")
                   if re.fullmatch(r"hci\d+", p.name)
                   and (p / "device/driver/module").resolve().name == "mt6631_stp"]
    require(len(controllers) == 1, "Expected one MT6631 STP controller")
    index = int(controllers[0].name[3:])
    info = subprocess.check_output(["btmgmt", "-i", str(index), "info"], text=True)
    require(f"addr {factory_address('BT_Addr', 438, 0)} " in info.lower(),
            "Bluetooth public address mismatch")
    require(re.search(r"current settings:.*\bpowered\b", info), "Bluetooth is powered off")
    print("Bluetooth: native STP HCI, 438-byte calibration and public address OK")
    if args.sbc:
        check_sbc(index)


if __name__ == "__main__":
    main()
