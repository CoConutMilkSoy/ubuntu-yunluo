# Redmi Pad（yunluo）Linux 主线移植

`mainline` 基于 [Linux 7.4](https://git.kernel.org/torvalds/h/v7.4)。当前产物是短时启动测试镜像。日常使用 Ubuntu 和 GNOME 请切换到 [5.10 分支](https://github.com/CoConutMilkSoy/ubuntu-yunluo/tree/5.10)。

## 目录说明

| 路径 | 内容 |
| --- | --- |
| `build.sh`、`mainline/prepare.py` | 构建入口、上游源码及工具链校验 |
| `mainline/dts/`、`mainline/yunluo_defconfig` | MT6789 设备树、Redmi Pad 板级配置和内核配置 |
| `mainline/arm64-lk.patch`、`mainline/yunluo-fdt.c` | 接收原厂启动加载器传入的内存布局 |
| `mainline/initramfs/`、`mainline/pack.py`、`mainline/tests/` | 内存启动环境、Android boot v4 打包和测试 |
| `build/mainline/images/` | 内核、板级设备树、测试镜像及校验清单 |
| [主线移植记录](docs/17-主线内核.md) | 实机范围、启动流程和验证方法 |

## 构建说明

在 Ubuntu 26.04 x86_64 上用普通用户构建。初次构建从 kernel.org 下载 Linux 7.4 和 GCC 15.3.0，校验 SHA-256 后解压。无需拉取 5.10 的 Git LFS 桌面归档。

```bash
sudo apt install build-essential python3 bc bison flex libssl-dev libelf-dev \
  curl ca-certificates xz-utils gzip tar patch cpio liblz4-1 util-linux \
  device-tree-compiler qemu-system-arm
./build.sh all
```

默认并行度为 3，可设置 `JOBS=4`。单独执行 `./build.sh prepare`、`dtbs`、`kernel` 或 `boot` 可以在相应阶段结束。执行 `./build.sh test` 或 `./build.sh all` 会构建镜像、验证设备树并启动 QEMU。构建脚本不会连接平板或写入分区。

## 烧录说明

**请勿将 `yunluo-mainline-test.img` 作为日常系统刷入。** 测试程序只在内存中运行，结束后会请求回到 Fastboot，必须由电脑恢复原启动镜像。测试机的 Fastboot 不支持 `fastboot boot`。独立 DTB 是供内核使用的模板，不能直接写入 `dtbo` 或 `vendor_boot`。

## 任务书

- [x] 构建主线 ARM64 内核、板级 DTB 和测试镜像
- [x] 校验启动加载器传入的预留内存、initramfs 和日志区
- [x] 在 QEMU 验证八核启动、帧缓冲、重启模式与日志回读
- [x] 真机 Linux 7.4 八核启动、进入内存中的用户空间并自动返回 Fastboot
- [ ] 目视确认开机帧缓冲输出并适配原生面板驱动
- [ ] 接入时钟、复位、引脚、电源管理与温控
- [ ] 接入 UFS 存储，启动现有 Ubuntu 根文件系统
- [ ] 接入显示、触摸、GPU 和 GNOME 桌面
- [ ] 移植 USB、充电、网络、音频、传感器和相机

## 开源说明

项目原创代码采用 [GPL-3.0-only](LICENSE)。内核补丁、设备树及第三方文件遵循各自的 SPDX 标识或原有许可。
