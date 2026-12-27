#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Run the unmodified L83 power and WUSB3801 modules against a QEMU-only bus."""
import gzip
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
KERNEL = ROOT / "kernel/linux-7.4"
OUT = ROOT / "build/mainline/ubuntu"
OBJ = OUT / "linux"
QEMU = ["qemu-system-aarch64", "-cpu", "cortex-a76", "-smp", "2", "-m", "512M",
        "-display", "none", "-monitor", "none", "-serial", "stdio", "-no-reboot",
        "-nic", "none"]


def build(tmp):
    env = dict(os.environ, ARCH="arm64", LOCALVERSION="",
               CROSS_COMPILE=str(ROOT / "toolchains/gcc-15.3.0-nolibc/aarch64-linux/bin/aarch64-linux-"))
    shutil.copyfile(HERE / "port-fixture.c", tmp / "port-fixture.c")
    # Give only the test HCD the same parent relationship as the physical
    # musb-hdrc. The notifier must reject children of other controllers.
    source = (KERNEL / "drivers/usb/gadget/udc/dummy_hcd.c").read_text()
    line = "retval = platform_device_add(the_hcd_pdev[i]);"
    assert source.count(line) == 1
    parent = """struct device_node *np = of_find_node_by_path("/port-test");
		struct platform_device *test = of_find_device_by_node(np);

		of_node_put(np);
		if (!test)
			return -ENODEV;
		the_hcd_pdev[i]->dev.parent = &test->dev;
		retval = platform_device_add(the_hcd_pdev[i]);
		put_device(&test->dev);"""
    includes = "#include <linux/of.h>\n#include <linux/of_platform.h>\n"
    source = source.replace("#include <linux/module.h>", includes + "#include <linux/module.h>")
    (tmp / "dummy_hcd.c").write_text(source.replace(line, parent))
    (tmp / "Makefile").write_text("obj-m := port-fixture.o dummy_hcd.o\n")
    subprocess.run(["make", "-s", "-j2", "-C", KERNEL, f"O={OBJ}", f"M={tmp}", "modules"],
                   env=env, check=True)
    tree = tmp / "root"
    tree.mkdir()
    for name in ("bin", "sys", "proc", "dev"):
        (tree / name).mkdir()
    for path in (HERE / "init", ROOT / "runtime/busybox", tmp / "dummy_hcd.ko",
                 tmp / "port-fixture.ko", OBJ / "drivers/base/regmap/regmap-i2c.ko",
                 OBJ / "drivers/usb/typec/typec.ko", OBJ / "drivers/usb/typec/wusb3801.ko",
                 OBJ / "drivers/power/supply/yunluo/yunluo-usb-power.ko"):
        shutil.copy(path, tree)
    files = "".join(p.name + "\n" for p in sorted(tree.iterdir()))
    initrd = subprocess.check_output(["cpio", "--quiet", "-o", "-H", "newc", "--owner=0:0"],
                                     cwd=tree, input=files.encode())
    (tmp / "initrd").write_bytes(gzip.compress(initrd))
    subprocess.run(QEMU + ["-machine", "virt,gic-version=3,dumpdtb=virt.dtb"],
                   cwd=tmp, check=True, timeout=15)
    subprocess.run(["dtc", "-@", "-Wno-interrupts_property", "-I", "dts", "-O", "dtb",
                    "-o", "port.dtbo", HERE / "port.dts"], cwd=tmp, check=True)
    subprocess.run(["fdtoverlay", "-i", "virt.dtb", "-o", "test.dtb", "port.dtbo"],
                   cwd=tmp, check=True)


def main():
    log = OUT / "qemu-typec.log"
    with tempfile.TemporaryDirectory(dir=OUT) as tmp:
        build(Path(tmp))
        with log.open("wb") as out:
            subprocess.run(QEMU + ["-machine", "virt,gic-version=3",
                           "-kernel", OBJ / "arch/arm64/boot/Image", "-initrd", "initrd",
                           "-dtb", "test.dtb", "-append", "console=ttyAMA0 rdinit=/init panic=1"],
                           stdout=out, stderr=subprocess.STDOUT, cwd=tmp, check=True, timeout=80)
    result = log.read_text(errors="replace")
    for line in result.splitlines():
        if "PORT_QA " in line:
            print(line)
    if "PORT_QA complete" not in result or any(s in result for s in (
            "Kernel panic", "Internal error", "BUG:", "WARNING:", "PORT_QA failed")):
        raise SystemExit(f"Type-C test failed, see {log}")


if __name__ == "__main__":
    main()
