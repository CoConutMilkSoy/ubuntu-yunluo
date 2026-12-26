# SPDX-License-Identifier: GPL-3.0-only
"""Read and tune redmiaiq on the tablet. Requests arrive as JSON on stdin."""
import base64
from collections import Counter
import contextlib
import json
from pathlib import Path
import re
import signal
import socket
import struct
import sys
import time

SENSORS = ("gc08a3", "hi846")
SOCKET = "/run/redmiaiq/control.sock"
WIDTH, HEIGHT = 1632, 1224
LIMIT = 128 * 1024


def camera_dir():
    release = Path("/proc/sys/kernel/osrelease").read_text().strip()
    match = re.fullmatch(r"[0-9.]+-(yunluo-mainline-[0-9]+)", release)
    if not match:
        raise ValueError("当前系统没有 Redmi Pad 主线相机")
    folder = Path("/usr/lib") / match[1] / "camera"
    if not (folder / "redmiaiq").is_file():
        raise ValueError("当前内核版本缺少 redmiaiq，请安装 v35 或更新的相机包")
    return folder


def control(action, sensor=None, **data):
    payload = json.dumps(dict(action=action, sensor=sensor, **data),
                         allow_nan=False, separators=(",", ":")).encode()
    if len(payload) > LIMIT + 2048:
        raise ValueError("IQ 请求过大")
    with socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET) as sock:
        sock.settimeout(4)
        sock.connect(SOCKET)
        if sock.send(payload) != len(payload):
            raise OSError("redmiaiq 请求发送不完整")
        answer = sock.recv(LIMIT + 2049)
    if not answer or len(answer) > LIMIT + 2048:
        raise ValueError("redmiaiq 回复长度异常")
    result = json.loads(answer)
    if "error" in result:
        raise ValueError(result["error"])
    return result


def device(sensor):
    paths = Path("/sys/class/video4linux").glob("video[0-9]*")
    matches = []
    for path in paths:
        name = (path / "name").read_text()
        if sensor in name.lower() and name.startswith("Redmi Pad "):
            matches.append(path.name)
    if len(matches) != 1:
        raise ValueError("无法确定摄像头节点")
    return "/dev/" + matches[0]


@contextlib.contextmanager
def stream(sensor, live=False):
    import gi
    gi.require_version("Gst", "1.0")
    gi.require_version("GstVideo", "1.0")
    from gi.repository import Gst, GstVideo
    Gst.init(None)
    preview = ("videorate drop-only=true ! video/x-raw,framerate=8/1 ! "
               "videoscale ! video/x-raw,width=816,height=612 ! jpegenc quality=82 ! "
               if live else "")
    camera = Gst.parse_launch(
        "v4l2src name=source io-mode=mmap ! "
        f"video/x-raw,format=YUY2,width={WIDTH},height={HEIGHT},framerate=30/1 ! "
        + preview +
        "appsink name=frames max-buffers=1 drop=true sync=false")
    camera.get_by_name("source").set_property("device", device(sensor))
    frames = camera.get_by_name("frames")

    def sample():
        frame = frames.emit("try-pull-sample", 3 * Gst.SECOND)
        if not frame:
            err = camera.get_bus().pop_filtered(Gst.MessageType.ERROR)
            detail = err.parse_error()[0].message if err else "采集超时"
            raise ValueError(f"请关闭正在预览的相机应用后再试。{detail}")
        return frame

    def image(expected, warmup):
        offsets = Counter()
        for i in range(warmup):
            frame = sample()
            if i >= warmup - 12:
                # GStreamer 1.28 renumbers buffer zero and keeps a +1
                # offset thereafter. Measure the shift on this stream.
                time.sleep(.003)
                status = control("status")["frame"]
                if status and status["sensor"] == sensor and status["applied"] == expected:
                    offsets[frame.get_buffer().offset - status["frame"]] += 1
        if not offsets or max(offsets.values()) < 8:
            raise ValueError("图像帧与统计帧不同步，请重试")
        offset = offsets.most_common(1)[0][0]
        for _ in range(12):
            frame = sample()
            raw = frame.get_buffer()
            # Statistics and video arrive through different VB2 queues.
            # Wait for this exact sequence, discarding samples overtaken
            # by the metadata queue while the client was descheduled.
            for _ in range(15):
                status = control("status")["frame"]
                if status and status["frame"] >= raw.offset - offset:
                    break
                time.sleep(.001)
            if (status and status["frame"] == raw.offset - offset and status["sensor"] == sensor and
                    status["applied"] == expected):
                break
        else:
            raise ValueError("未收到应用指定 IQ 的帧")
        if raw.get_size() != WIDTH * HEIGHT * 2:
            raise ValueError("YUYV 帧长异常")
        # Compute Y on the native frame, without JPEG or RGB conversion.
        data = raw.extract_dup(0, raw.get_size())
        pixels = data[::2]
        full = GstVideo.video_convert_sample(frame, Gst.Caps.from_string("image/jpeg"),
                                            3 * Gst.SECOND)
        if not full:
            raise ValueError("GStreamer JPEG 转换失败")
        buf = full.get_buffer()
        jpeg = buf.extract_dup(0, buf.get_size())
        return {"image": base64.b64encode(jpeg).decode("ascii"),
                "mean": round(sum(pixels) / len(pixels), 2), "frame": status}

    try:
        camera.set_state(Gst.State.PLAYING)
        yield sample if live else image
    finally:
        camera.set_state(Gst.State.NULL)


def live_preview(sensor):
    if sensor not in SENSORS:
        raise ValueError("不支持该摄像头")
    with stream(sensor, live=True) as sample:
        out = sys.stdout.buffer
        while True:
            frame = sample().get_buffer()
            jpeg = frame.extract_dup(0, frame.get_size())
            out.write(struct.pack(">I", len(jpeg)))
            out.write(jpeg)
            out.flush()


def capture(sensor, expected, candidate=None):
    state = control("status")
    # The controller displays the last frame for one second after stream-off.
    if state["frame"] and not state["trial"]:
        last = state["frame"]
        for _ in range(12):
            time.sleep(.1)
            state = control("status")
            if not state["frame"] or state["frame"] != last:
                break
    if state["trial"] or state["frame"]:
        raise ValueError("当前有试调或视频流，请先停止预览并结束试调")
    if state["profiles"][sensor] != expected:
        raise ValueError("平板上的配置已变化，请重新读取")
    if candidate is not None:
        trial = control("validate", sensor, document=candidate)["digest"]
        if trial == expected:
            raise ValueError("请先修改一个参数，再采集对照帧")
    with stream(sensor) as image:
        original = image(expected, 90)
        if candidate is None:
            return {"original": original}
        control("trial", sensor, document=candidate, expected=expected)
        try:
            adjusted = image(trial, 90)
            if original["frame"]["stream"] != adjusted["frame"]["stream"]:
                raise ValueError("采集过程中视频流被重新打开")
        finally:
            control("cancel", sensor, expected=trial)
        for _ in range(50):
            state = control("status")
            frame = state["frame"]
            if not state["trial"] and frame and frame["applied"] == expected:
                break
            time.sleep(.04)
        else:
            raise ValueError("未确认恢复效果，请检查平板当前配置")
    return {"original": original, "trial": adjusted, "restored": expected}


def handle(req):
    action = req["action"]
    if action == "status":
        return control("status")
    sensor = req["sensor"]
    if sensor not in SENSORS:
        raise ValueError("不支持该摄像头")
    if action == "read":
        return control(action, sensor)
    expected = req["expected"]
    if not isinstance(expected, str) or not re.fullmatch("[0-9a-f]{64}", expected):
        raise ValueError("缺少有效的配置摘要")
    if action == "capture":
        return capture(sensor, expected)
    if action == "compare":
        return capture(sensor, expected, req["document"])
    if action in ("rollback", "cancel", "factory"):
        return control(action, sensor, expected=expected)
    if action in ("trial", "deploy"):
        return control(action, sensor, expected=expected, document=req["document"])
    raise ValueError("未知操作")


if __name__ == "__main__":
    req = json.load(sys.stdin)
    if req["action"] == "live":
        signal.signal(signal.SIGTERM, lambda *_: sys.exit(0))
        with contextlib.suppress(BrokenPipeError):
            live_preview(req["sensor"])
        sys.exit(0)
    signal.alarm(25)
    try:
        result = handle(req)
    except (OSError, KeyError, ValueError, ImportError, RuntimeError) as err:
        result = {"error": str(err)}
    json.dump(result, sys.stdout, separators=(",", ":"), ensure_ascii=False)
