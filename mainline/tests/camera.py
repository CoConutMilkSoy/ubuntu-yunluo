#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""On-device verification. Close camera applications first. No frames are saved."""
import argparse
from contextlib import contextmanager
from copy import deepcopy
import errno
import hashlib
import json
from pathlib import Path
import signal
import socket
import subprocess
import tempfile
import time

SENSORS = ("gc08a3", "hi846")
SIZE = 1632 * 1224 * 2
SOCKET = Path("/run/redmiaiq/control.sock")


def check(value, message):
    if not value:
        raise RuntimeError(message)


def encode(doc):
    return json.dumps(doc, allow_nan=False, separators=(",", ":"), sort_keys=True).encode()


def digest(doc):
    return hashlib.sha256(encode(doc)).hexdigest()


def request(address, action, sensor=None, *, reject=False, **payload):
    with socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET) as sock:
        sock.settimeout(3)
        sock.connect(str(address))
        sock.sendall(encode(dict(action=action, sensor=sensor, **payload)))
        reply = json.loads(sock.recv(136000))
    check(("error" in reply) == reject, f"{action}: {reply.get('error', 'unexpected success')}")
    return reply


def video(sensor):
    nodes = [p.name for p in Path("/sys/class/video4linux").glob("video*")
             if sensor in (p / "name").read_text().lower()]
    check(len(nodes) == 1, f"Cannot uniquely identify {sensor}")
    return Path("/dev") / nodes[0]


def capture(addr, name, frames):
    profile = request(addr, "read", name)
    original = profile["digest"]
    doc = profile["document"]
    check(digest(doc) == original, "IQ readback")
    trial = deepcopy(doc)
    trial["gamma"] = [v // 2 for v in trial["gamma"]]
    if trial == doc:
        trial["lsc"]["source"] = "off" if doc["lsc"]["source"] == "eeprom" else "eeprom"
    other = SENSORS[1 - SENSORS.index(name)]
    unique = set()
    with video(name).open("rb", buffering=0) as f:
        def sample():
            data = f.read(SIZE)
            check(len(data) == SIZE, "short capture")
            unique.add(hashlib.sha256(data[::1024]).digest())
            return sum(data[::512]) / len(data[::512])

        def applied(expected):
            for _ in range(12):
                sample()
                frame = request(addr, "status")["frame"]
                if frame and frame["sensor"] == name and frame["applied"] == expected:
                    check(0 < frame["frame"] - frame["source_frame"] <= 5, "late IQ")
                    check(sum(frame["histogram"]) == 884, "incomplete statistics")
                    return frame
            raise RuntimeError(f"{name}: IQ did not reach DIP")

        first = applied(original)
        try:
            with video(other).open("rb", buffering=0) as second:
                second.read(SIZE)
        except OSError as exc:
            if exc.errno != errno.EBUSY:
                raise
        else:
            raise RuntimeError("shared route was not exclusive")
        begin = time.monotonic()
        for _ in range(frames):
            sample()
        fps = frames / (time.monotonic() - begin)
        check(fps > 25 and len(unique) > 1, f"{name} stalled at {fps:.1f} fps")
        steady = applied(original)
        check(steady["stream"] == first["stream"], "unexpected restart")
        check(steady["calibration"] == 3, "bad EEPROM AWB/LSC")
        if doc["lsc"]["source"] == "eeprom":
            check(steady["lsc"] == doc["lsc"]["ratio"], "wrong LSC")
        tag = digest(trial)
        before = sum(sample() for _ in range(5)) / 5
        changed = request(addr, "trial", name, expected=original, document=trial)
        try:
            check(changed["digest"] == tag, "trial digest")
            applied(tag)
            during = sum(sample() for _ in range(6)) / 6
        finally:
            request(addr, "cancel", name, expected=tag)
        applied(original)
        after = sum(sample() for _ in range(6)) / 6
        print(f"{name} stream {first['stream']}: {fps:.2f} fps, {len(unique)} distinct frames,"
              f" calibration {steady['calibration']}, AF {steady['af_locked']},"
              f" mean Y {before:.2f} / {during:.2f} / {after:.2f}", flush=True)


@contextmanager
def controller(binary, directory):
    addr = directory / "test.sock"
    proc = subprocess.Popen([binary, "--defaults", binary.parent / "iqfiles",
                             "--socket", addr, "--iq-dir", directory / "local"])
    try:
        for _ in range(100):
            check(proc.poll() is None, "Stop the main camera service for isolated testing")
            if addr.is_socket():
                break
            time.sleep(.05)
        check(addr.is_socket(), "no control socket")
        yield addr, proc
    finally:
        proc.terminate()
        proc.wait(timeout=5)


def transactions(binary):
    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(tmp)
        with controller(binary, folder) as (addr, proc):
            for sensor in SENSORS:
                original = request(addr, "read", sensor)
                doc = original["document"]
                old = original["digest"]
                changed = deepcopy(doc)
                changed["ae"]["target"] += 1
                new = digest(changed)
                request(addr, "validate", sensor, document=changed)
                bad = deepcopy(doc)
                bad["gamma"][20] = 1024
                request(addr, "deploy", sensor, document=bad, expected=old, reject=True)
                request(addr, "trial", sensor, document=changed, expected="wrong", reject=True)
                request(addr, "trial", sensor, document=changed, expected=old)
                request(addr, "cancel", sensor, expected=old, reject=True)
                request(addr, "deploy", sensor, document=doc, expected=old, reject=True)
                r = request(addr, "deploy", sensor, document=changed, expected=old)
                check(r["digest"] == new and r["backup"], "missing backup")
                request(addr, "deploy", sensor, document=doc, expected=old, reject=True)
                request(addr, "deploy", sensor, document=changed, expected=new)
                check(request(addr, "rollback", sensor, expected=new)["digest"] == old,
                      "idempotent deploy lost the backup")
                check(request(addr, "rollback", sensor, expected=old)["digest"] == new,
                      "redo failed")
                path = folder / "local" / (sensor + ".json")
                check(path.read_bytes().strip() == encode(changed), "on-disk IQ")
                path.write_text('{"sensor":1,"sensor":2}')
                proc.send_signal(signal.SIGHUP)
                for _ in range(30):
                    status = request(addr, "status")
                    if sensor in status["errors"]:
                        break
                    time.sleep(.05)
                check(sensor in status["errors"] and status["profiles"][sensor] == new,
                      "invalid file replaced the last good profile")
                request(addr, "factory", sensor, expected=new)
                check(path.read_bytes().strip() == encode(doc), "factory repair")
                request(addr, "deploy", sensor, document=changed, expected=old)
                print(sensor, "validated, stale updates blocked, backup, undo, redo, reload OK",
                      flush=True)
        with controller(binary, folder) as (addr, _):
            check(request(addr, "read", sensor)["digest"] == new, "restart persistence")
            request(addr, "trial", sensor, expected=new, document=doc)
            start = time.monotonic()
            check(request(addr, "status")["trial_digest"] == old, "trial missing")
            time.sleep(30.2)
            status = request(addr, "status")
            check(status["trial"] is None and status["profiles"][sensor] == new,
                  "trial did not expire")
            print(f"restart and disconnected-client timeout OK in {time.monotonic()-start:.1f}s")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--socket", type=Path, default=SOCKET)
    parser.add_argument("--frames", type=int, default=300)
    parser.add_argument("--isolated", type=Path, metavar="REDMIAIQ",
                        help="run transaction tests with a private directory, service stopped")
    args = parser.parse_args()
    if args.isolated:
        transactions(args.isolated.resolve())
        return
    check(args.frames >= 100, "need at least 100 frames for convergence")
    status = request(args.socket, "status")
    check(not status["errors"] and not status["trial"], "IQ transaction in progress or invalid")
    for name in SENSORS:
        capture(args.socket, name, args.frames)
    time.sleep(1.2)
    status = request(args.socket, "status")
    check(not status["trial"] and not status["frame"], "stream remains active")
    for dev in ("1a094000.camera", "15021000.isp"):
        path = Path("/sys/bus/platform/devices") / dev / "power/runtime_status"
        check(path.read_text().strip() == "suspended", f"{dev} did not power down")
    print("shared route, trial cancellation and runtime suspend OK")


if __name__ == "__main__":
    main()
