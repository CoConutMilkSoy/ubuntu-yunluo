# SPDX-License-Identifier: GPL-3.0-only
"""Publish a versioned GNOME launcher in the tablet user's home directory."""
import hashlib
from io import BytesIO
from pathlib import Path
import re
import sys
import tarfile
import tempfile

NAMES = ("run.sh", "server.py", "board.py", "install.py", "web/index.html", "web/style.css",
         "web/app.js", "web/charts.js")


def archive(root):
    buf = BytesIO()
    with tarfile.open(fileobj=buf, mode="w") as tar:
        for name in NAMES:
            data = (root / name).read_bytes()
            info = tarfile.TarInfo(name)
            info.size = len(data)
            info.mode = 0o755 if name == "run.sh" else 0o644
            tar.addfile(info, BytesIO(data))
    return buf.getvalue()


def install(raw):
    if not Path("/run/redmiaiq/control.sock").is_socket():
        raise RuntimeError("平板 redmiaiq 尚未启动")
    data = Path.home() / ".local/share"
    if not re.fullmatch(r"/[\w./-]+", str(data)):
        raise ValueError("无法生成本机启动器路径")
    folder = data / "redmiaiq-tuner"
    desktop = data / "applications" / "redmiaiq-tuner.desktop"
    desktop.parent.mkdir(parents=True, exist_ok=True)
    folder.mkdir(parents=True, exist_ok=True)
    version = hashlib.sha256(raw).hexdigest()[:16]
    dest = folder / version
    with tempfile.TemporaryDirectory(dir=folder) as tmp:
        stage = Path(tmp) / "app"
        with tarfile.open(fileobj=BytesIO(raw)) as tar:
            if (tuple(tar.getnames()) != NAMES or
                    any(not m.isfile() or m.size > 1024 * 1024 for m in tar)):
                raise ValueError("调试程序文件清单不匹配")
            tar.extractall(stage, filter="data")
        for name in NAMES:
            if name.endswith(".py"):
                compile((stage / name).read_text(), name, "exec")
        if dest.exists():
            if any((dest / name).read_bytes() != (stage / name).read_bytes() for name in NAMES):
                raise RuntimeError("已安装的同版本文件被修改")
        else:
            stage.rename(dest)
        link = Path(tmp) / "current"
        link.symlink_to(version)
        link.replace(folder / "current")
        entry = Path(tmp) / "launcher"
        entry.write_text(
            "[Desktop Entry]\nType=Application\nName=Redmi AIQ\n"
            "Name[zh_CN]=Redmi AIQ 调试台\n"
            "Comment=Inspect and deploy camera IQ profiles\n"
            "Comment[zh_CN]=调试前后摄像头并部署图像配置\n"
            f"Exec={folder}/current/run.sh --target local --port 0 --idle 600\n"
            "Icon=camera-photo\nTerminal=false\nCategories=Graphics;Photography;\n")
        entry.chmod(0o644)
        entry.replace(desktop)
    print(f"已安装 Redmi AIQ {version} · {desktop}")


if __name__ == "__main__":
    install(sys.stdin.buffer.read(2 * 1024 * 1024))
