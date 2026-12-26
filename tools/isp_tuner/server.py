#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Loopback UI and a single, explicitly selected redmiaiq transport."""
import argparse
import contextlib
import hashlib
import hmac
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import platform
import re
import secrets
import selectors
import shlex
import shutil
import struct
import subprocess
import sys
import tempfile
import threading
import time
import webbrowser

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from board import LIMIT, SENSORS, camera_dir
from install import archive

ROOT = HERE.parents[1]
ASSETS = {"/": ("index.html", "text/html"), "/style.css": ("style.css", "text/css"),
          "/app.js": ("app.js", "text/javascript"), "/charts.js": ("charts.js", "text/javascript")}
DIGEST = re.compile(r"[0-9a-f]{64}")
TARGET = re.compile(r"(?:[a-z_][a-z0-9_-]{0,31}@)?[a-zA-Z0-9][a-zA-Z0-9._-]{0,252}")
REMOTE_ACTIONS = {"status", "read", "capture", "compare", "trial", "cancel",
                  "deploy", "rollback", "factory"}
MUTATIONS = {"deploy", "rollback", "factory"}


def encode(doc):
    return json.dumps(doc, ensure_ascii=False, sort_keys=True, separators=(",", ":"),
                      allow_nan=False).encode("utf-8")


def decode(raw):
    def unique(items):
        obj = {}
        for key, value in items:
            if key in obj:
                raise ValueError(f"JSON 键重复 · {key[:100]}")
            obj[key] = value
        return obj

    def invalid(token):
        raise ValueError(f"数值无效 · {token}")

    result = json.loads(raw, object_pairs_hook=unique, parse_constant=invalid)
    if not isinstance(result, dict):
        raise ValueError("JSON 顶层须为对象")
    return result


def digest(doc):
    return hashlib.sha256(encode(doc)).hexdigest()


def local_camera(temp):
    if re.fullmatch(r"[0-9.]+-yunluo-mainline-[0-9]+", platform.release()):
        folder = camera_dir()
        return folder / "iqfiles", [str(folder / "redmiaiq")]
    # A built image already has the matching validator and sysroot.
    built = ROOT / "build/mainline/ubuntu/camera"
    if ((built / "redmiaiq").is_file() and (built / "sysroot").is_dir() and
            (built / "iqfiles/fields.json").is_file() and shutil.which("qemu-aarch64")):
        return built / "iqfiles", ["qemu-aarch64", "-L", str(built / "sysroot"),
                                   str(built / "redmiaiq")]
    # A clean source checkout needs only host development headers.
    src = ROOT / "mainline/camera"
    if not (src / "profiles.py").is_file():
        raise RuntimeError("请从 ubuntu-yunluo 项目启动，或安装到已运行 redmiaiq 的平板")
    profiles = temp / "iqfiles"
    subprocess.run([sys.executable, "-I", "-B", src / "profiles.py", profiles],
                   stdout=subprocess.DEVNULL, check=True)
    binary = temp / "redmiaiq"
    compiler = ["cc", "-O2", "-std=gnu17", "-ffp-contract=off", "-I", temp, "-o", binary,
                *sorted((src / "redmiaiq").glob("*.c")), "-ljansson", "-lcrypto", "-lm"]
    try:
        subprocess.run(compiler, check=True)
    except (FileNotFoundError, subprocess.CalledProcessError) as exc:
        raise RuntimeError("主机需要 build-essential、libjansson-dev 和 libssl-dev") from exc
    return profiles, [str(binary)]


class Tablet:
    def __init__(self, target, alias, port, temp, usb=False):
        self.target = target
        self.lock = threading.Lock()
        self.streaming = threading.Lock()
        self.transport = []
        if target in ("offline", "local"):
            if usb:
                raise ValueError("USB 网络模式需要 SSH 目标")
            return
        if not TARGET.fullmatch(target) or (alias and not TARGET.fullmatch(alias)):
            raise ValueError("SSH 目标或主机密钥别名无效")
        if port is not None and not 1 <= port <= 65535:
            raise ValueError("SSH 端口无效")
        self.transport = ["ssh", "-T", "-o", "BatchMode=yes", "-o", "ConnectTimeout=5",
                          "-o", "StrictHostKeyChecking=yes", "-o", "ClearAllForwardings=yes",
                          "-o", "ForwardAgent=no", "-o", "ServerAliveInterval=5",
                          "-o", "ServerAliveCountMax=2", "-o", "ControlMaster=auto",
                          "-o", "ControlPersist=20", "-o", f"ControlPath={temp}/ssh"]
        if usb:
            if not alias:
                config = subprocess.check_output(["ssh", "-T", "-G", "--", target], text=True,
                                                 stdin=subprocess.DEVNULL, timeout=5)
                host = next(line.split()[1] for line in config.splitlines()
                            if line.startswith("hostname "))
                if not TARGET.fullmatch(host):
                    raise ValueError("请用 --host-key-alias 指定已验证的 SSH 主机名")
                alias = host
            self.transport.extend(["-o", "HostName=192.168.78.2"])
        if alias:
            self.transport.extend(["-o", "HostKeyAlias=" + alias])
        if port:
            self.transport.extend(["-p", str(port)])
        self.transport.extend(["--", target])

    def command(self, script):
        if self.target == "offline":
            raise ValueError("已启用离线模式")
        if self.target == "local":
            return [sys.executable, "-I", "-B", str(HERE / script)]
        # Only fixed code from this directory is part of the SSH command.
        # All browser input, including IQ JSON, travels through stdin.
        return [*self.transport, "python3 -I -B -c " + shlex.quote((HERE / script).read_text())]

    def send(self, payload):
        if not self.lock.acquire(timeout=1):
            raise ValueError("平板正在执行另一项操作")
        try:
            result = subprocess.run(self.command("board.py"), input=encode(payload), capture_output=True,
                                    timeout=35 if payload["action"] in ("capture", "compare") else 12)
        except subprocess.TimeoutExpired as exc:
            raise ValueError("等待平板超时，请重新读取状态") from exc
        finally:
            self.lock.release()
        if result.returncode:
            detail = result.stderr.decode("utf-8", "replace").strip().splitlines()
            raise ValueError("平板连接失败 · " + (detail[-1][:240] if detail else str(result.returncode)))
        answer = decode(result.stdout)
        if "error" in answer:
            raise ValueError(answer["error"])
        return answer

    @contextlib.contextmanager
    def live(self, sensor):
        if sensor not in SENSORS:
            raise ValueError("镜头无效")
        if not self.streaming.acquire(blocking=False):
            raise ValueError("另一个窗口正在预览")
        try:
            with subprocess.Popen(self.command("board.py"), stdin=subprocess.PIPE,
                                  stdout=subprocess.PIPE, stderr=subprocess.DEVNULL) as proc:
                try:
                    proc.stdin.write(encode({"action": "live", "sensor": sensor}))
                    proc.stdin.close()
                    yield proc.stdout
                finally:
                    proc.terminate()
                    try:
                        proc.wait(timeout=2)
                    except subprocess.TimeoutExpired:
                        proc.kill()
        finally:
            self.streaming.release()


class Tuner:
    def __init__(self, folder, validator, tablet):
        self.validator = validator
        self.tablet = tablet
        self.fields = decode((folder / "fields.json").read_bytes())
        self.factory = {}
        for sensor in SENSORS:
            doc = decode((folder / (sensor + ".json")).read_bytes())
            self.validate(doc, sensor)
            self.factory[sensor] = doc

    def validate(self, doc, sensor=None):
        if not isinstance(doc, dict) or doc.get("sensor") not in SENSORS:
            raise ValueError("请选择 GC08A3 或 HI846 的 IQ 文件")
        if sensor and doc["sensor"] != sensor:
            raise ValueError("镜头与配置不匹配")
        raw = encode(doc)
        if len(raw) >= LIMIT:
            raise ValueError("IQ 超过 128 KiB")
        result = subprocess.run([*self.validator, "--validate"], input=raw, capture_output=True,
                                timeout=8)
        if result.returncode:
            msg = result.stderr.decode("utf-8", "replace").strip().splitlines()
            raise ValueError("IQ 校验失败 · " + (msg[0][:240] if msg else "参数无效"))
        tag = result.stdout.decode("ascii").strip()
        if tag != digest(doc):
            raise ValueError("本机计算的 IQ 摘要不一致")
        return tag

    def api(self, data):
        action = data.get("action")
        if action == "init":
            return {"sensors": self.factory, "fields": self.fields, "target": self.tablet.target}
        if action == "parse":
            text = data.get("text")
            if not isinstance(text, str) or len(text.encode()) > 1024 * 1024:
                raise ValueError("请选择小于 1 MiB 的 JSON 文件")
            doc = decode(text)
            return {"document": doc, "digest": self.validate(doc, data.get("sensor"))}
        if action == "status":
            return self.tablet.send({"action": "status"})
        sensor = data.get("sensor")
        if sensor not in SENSORS:
            raise ValueError("镜头无效")
        request = {"action": action, "sensor": sensor}
        if action in ("validate", "trial", "deploy", "compare"):
            request["document"] = data.get("document")
            tag = self.validate(request["document"], sensor)
            if action == "validate":
                return {"digest": tag}
        if not isinstance(action, str) or action not in REMOTE_ACTIONS:
            raise ValueError("操作无效")
        if action != "read":
            tag_before = data.get("expected", "")
            if not isinstance(tag_before, str) or not DIGEST.fullmatch(tag_before):
                raise ValueError("请先读取平板上的配置")
            request["expected"] = tag_before
        if action in MUTATIONS and data.get("confirm") != action:
            raise ValueError("需要确认写入操作")
        result = self.tablet.send(request)
        if action == "read":
            if self.validate(result["document"], sensor) != result["digest"]:
                raise ValueError("平板回传的 IQ 摘要不一致")
        if action in ("trial", "deploy") and result.get("digest") != tag:
            raise ValueError("平板返回的版本不匹配，请重新读取")
        if action == "compare" and (result.get("restored") != request["expected"] or
                                    result["trial"]["frame"]["applied"] != tag):
            raise ValueError("A/B 帧摘要与当前配置不匹配")
        if action in MUTATIONS:
            read = self.tablet.send({"action": "read", "sensor": sensor})
            if (self.validate(read["document"], sensor) != result["digest"] or
                    read.get("digest") != result["digest"]):
                raise ValueError("回读时配置发生变化，请重新读取")
            return read
        return result


class Handler(BaseHTTPRequestHandler):
    def setup(self):
        super().setup()
        self.connection.settimeout(12)

    def log_message(self, *args):
        pass

    def respond(self, status, obj, content_type="application/json"):
        raw = obj if isinstance(obj, bytes) else encode(obj)
        self.send_response(status)
        self.send_header("Content-Type", content_type + "; charset=utf-8")
        self.send_header("Cache-Control", "no-store")
        self.send_header("X-Content-Type-Options", "nosniff")
        self.send_header("Referrer-Policy", "no-referrer")
        self.send_header("Cross-Origin-Resource-Policy", "same-origin")
        self.send_header("Content-Security-Policy", "default-src 'self'; img-src 'self' blob: data:; "
                         "object-src 'none'; base-uri 'none'; frame-ancestors 'none'; "
                         "form-action 'none'")
        self.send_header("Content-Length", str(len(raw)))
        self.end_headers()
        with contextlib.suppress(BrokenPipeError, ConnectionResetError):
            self.wfile.write(raw)

    def allowed(self):
        host = self.headers.get("Host")
        names = {f"{name}:{self.server.server_port}" for name in ("127.0.0.1", "localhost")}
        return host in names and self.headers.get("Origin", "http://" + host) == "http://" + host

    def do_GET(self):
        if not self.allowed():
            return self.respond(403, {"error": "来源无效"})
        if self.path == "/session":
            return self.respond(200, {"token": self.server.token})
        if self.path not in ASSETS:
            return self.respond(404, {"error": "文件不存在"})
        name, kind = ASSETS[self.path]
        return self.respond(200, (HERE / "web" / name).read_bytes(), kind)

    def preview(self, sensor):
        started = False
        def receive(poller, pipe, length):
            data = bytearray()
            while len(data) < length:
                items = poller.select(timeout=10)
                if not items or any(key.fileobj is self.connection for key, _ in items):
                    raise ConnectionAbortedError("预览连接已关闭或超时")
                part = os.read(pipe.fileno(), length - len(data))
                if not part:
                    break
                data.extend(part)
            return data

        try:
            with self.server.tuner.tablet.live(sensor) as pipe, selectors.DefaultSelector() as poller:
                poller.register(pipe, selectors.EVENT_READ)
                poller.register(self.connection, selectors.EVENT_READ)
                while True:
                    header = receive(poller, pipe, 4)
                    if len(header) != 4:
                        raise ValueError("预览未启动或被中断，请检查平板连接和摄像头占用")
                    length, = struct.unpack(">I", header)
                    if not 1 <= length <= 2 * 1024 * 1024:
                        raise ValueError("预览包长度异常")
                    jpeg = receive(poller, pipe, length)
                    if len(jpeg) != length or not jpeg.startswith(b"\xff\xd8"):
                        raise ValueError("预览帧不完整")
                    if not started:
                        self.send_response(200)
                        self.send_header("Content-Type", "application/octet-stream")
                        self.send_header("Cache-Control", "no-store")
                        self.send_header("X-Content-Type-Options", "nosniff")
                        self.end_headers()
                        started = True
                    self.server.touched = time.monotonic()
                    self.wfile.write(header + jpeg)
        except (ValueError, OSError):
            if not started:
                raise

    def do_POST(self):
        if (self.path not in ("/api", "/preview") or not self.allowed() or
                not hmac.compare_digest(self.headers.get("X-IQ-Session", "").encode(),
                                        self.server.token.encode())):
            return self.respond(403, {"error": "会话无效，请刷新页面"})
        if self.headers.get_content_type() != "application/json" or "Transfer-Encoding" in self.headers:
            return self.respond(415, {"error": "需要 JSON 请求"})
        try:
            size = int(self.headers.get("Content-Length", "0"))
            if not 0 < size <= 2 * 1024 * 1024:
                raise ValueError("请求大小超限")
            self.server.touched = time.monotonic()
            data = decode(self.rfile.read(size))
            if self.path == "/preview":
                return self.preview(data.get("sensor"))
            answer = self.server.tuner.api(data)
            self.respond(200, answer)
        except (OSError, ValueError, TypeError, KeyError, RecursionError, subprocess.SubprocessError) as e:
            self.respond(400, {"error": str(e)[:320]})


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    local = re.fullmatch(r"[0-9.]+-yunluo-mainline-[0-9]+", platform.release())
    parser.add_argument("--target", default="local" if local else "yunluo",
                        help="SSH alias or user@host, local on tablet, offline for local editing")
    parser.add_argument("--ssh-port", type=int)
    parser.add_argument("--host-key-alias")
    parser.add_argument("--usb", action="store_true",
                        help="use the USB network with the target's existing SSH host key")
    parser.add_argument("--port", type=int, default=8091)
    parser.add_argument("--no-browser", action="store_true")
    parser.add_argument("--install", action="store_true",
                        help="install a launcher for the SSH user on the tablet")
    parser.add_argument("--idle", type=int, default=0, help="exit after this many idle seconds")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="redmi-iq-") as work:
        temp = Path(work)
        tablet = Tablet(args.target, args.host_key_alias, args.ssh_port, temp, args.usb)
        if args.install:
            if args.target in ("offline", "local"):
                parser.error("--install requires an SSH target")
            tablet.send({"action": "status"})
            subprocess.run(tablet.command("install.py"), input=archive(HERE), timeout=30, check=True)
            return
        tuner = Tuner(*local_camera(temp), tablet)
        with ThreadingHTTPServer(("127.0.0.1", args.port), Handler) as httpd:
            httpd.tuner = tuner
            httpd.token = secrets.token_urlsafe(32)
            httpd.touched = time.monotonic()
            httpd.timeout = 2
            url = f"http://127.0.0.1:{httpd.server_port}/"
            print(f"Redmi AIQ · {url} · {tablet.target}", flush=True)
            if not args.no_browser:
                threading.Thread(target=webbrowser.open, args=(url,), daemon=True).start()
            try:
                while not args.idle or time.monotonic() - httpd.touched < args.idle:
                    httpd.handle_request()
            except KeyboardInterrupt:
                pass


if __name__ == "__main__":
    main()
