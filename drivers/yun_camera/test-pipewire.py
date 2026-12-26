"""Run in the tablet user's GNOME session with Snapshot closed. Saves no images."""

import hashlib
import json
import subprocess
import time
import gi

gi.require_version("Gst", "1.0")
from gi.repository import Gst

Gst.init(None)
sources = {}
for obj in json.loads(subprocess.check_output(["pw-dump"])):
    props = obj.get("info", {}).get("props", {})
    if props.get("media.class") != "Video/Source":
        continue
    for slot, sensor in enumerate(("GC08A3", "HI846")):
        if (sensor in props.get("api.v4l2.cap.card", "").upper() or
                props.get("node.name") == f"v4l2_input.platform-yun-camera.{slot}"):
            if slot in sources:
                raise RuntimeError(f"Ambiguous PipeWire source for {sensor}")
            sources[slot] = int(props["object.serial"])
if len(sources) != 2:
    raise RuntimeError("Expected a front and a rear V4L2 source")

for slot in (0, 1, 0, 1):
    pipeline = Gst.parse_launch(
        f"pipewiresrc target-object={sources[slot]} ! "
        "video/x-raw,format=YUY2,width=1632,height=1224 ! "
        "appsink name=frames sync=false max-buffers=1 drop=true"
    )
    sink = pipeline.get_by_name("frames")
    pipeline.set_state(Gst.State.PLAYING)
    try:
        hashes = set()
        for i in range(91):
            sample = sink.emit("try-pull-sample", 4 * Gst.SECOND)
            if not sample:
                error = pipeline.get_bus().pop_filtered(Gst.MessageType.ERROR)
                raise RuntimeError(error.parse_error() if error else "timeout")
            buffer = sample.get_buffer()
            if i == 0:
                start = time.monotonic()
            if buffer.get_size() != 1632 * 1224 * 2:
                raise RuntimeError("short frame")
            hashes.add(hashlib.sha256(buffer.extract_dup(1997568, 65536)).digest())
        if len(hashes) < 2:
            raise RuntimeError("unchanged frames")
        print(
            slot,
            len(hashes),
            "distinct samples",
            round(90 / (time.monotonic() - start), 1),
            "fps",
            flush=True,
        )
    finally:
        pipeline.set_state(Gst.State.NULL)
    time.sleep(0.3)
