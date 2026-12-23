#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Play a quiet left/right tone pair and report only microphone statistics."""
import array
import math
import subprocess
import time
import threading

RATE = 48000
FREQ = (996, 1752)
args = ["--raw", "--rate", str(RATE), "--channels", "2", "--format", "s16"]
samples = array.array("h")
for channel, freq in enumerate(FREQ):
    for i in range(RATE):
        edge = min(1, i / 960, (RATE - 1 - i) / 960)
        v = int(2600 * edge * math.sin(2 * math.pi * freq * i / RATE))
        samples.extend((0, v) if channel else (v, 0))
audio = bytearray()


def read_input(stream):
    while len(audio) < 4 * RATE * 5:
        chunk = stream.read(8192)
        if not chunk:
            break
        audio.extend(chunk)


with subprocess.Popen(["pw-record", *args, "-"], stdout=subprocess.PIPE) as proc:
    worker = threading.Thread(target=read_input, args=(proc.stdout,))
    worker.start()
    try:
        time.sleep(0.8)
        subprocess.run(["pw-play", *args, "-"], input=samples.tobytes(), check=True, timeout=6)
        time.sleep(0.35)
    finally:
        proc.terminate()
        proc.wait(timeout=3)
        worker.join()
pcm = array.array("h", audio)
print("Stereo frames", len(pcm) // 2)
assert len(pcm) >= 2 * RATE * 2
for ch in range(2):
    channel = pcm[ch::2]
    for f in FREQ:
        phase = 2 * math.pi * f / RATE
        c, s = [math.cos(phase*i) for i in range(4800)], [math.sin(phase*i) for i in range(4800)]
        levels = []
        for off in range(0, len(channel)-4800, 4800):
            w = channel[off:off+4800]
            levels.append(math.hypot(sum((a*b for a,b in zip(c,w))), sum((a*b for a,b in zip(s,w)))) / 2400)
        # Require multiple independent windows with the same spectral peak.
        print(ch, f, "baseline", round(sum(levels[:4])/4, 2),
              "peak", round(sorted(levels)[-3], 2), "window", levels.index(max(levels)))
