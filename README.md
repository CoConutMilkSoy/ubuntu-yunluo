# Redmi Pad (yunluo) 原生 Ubuntu

在 Redmi Pad 国行 4 GB + 128 GB 上运行 Ubuntu 26.04.1 LTS ARM64，使用 Linux 5.10.243、GNOME 50 Wayland 和 Mali-G57 Panfrost 硬件加速。

## 目录

| 路径 | 内容 |
| --- | --- |
| `build.sh`、`scripts/image/` | 编译与制镜 |
| `configs/`、`drivers/`、`patches/` | 内核配置、驱动和补丁 |
| `initramfs/`、`packaging/` | 启动环境与系统服务 |
| `display/`、`wireless/` | 显示、触摸和无线适配 |
| `runtime/` | Ubuntu 根文件系统、GNOME 软件包和固件 |
| `docs/` | 移植记录与[依赖版本](docs/13-DEPENDENCIES.md) |

## 构建

推荐 Ubuntu 26.04 x86_64，预留 35 GiB。安装宿主依赖：

```bash
apt install bash git build-essential python3 bc bison flex libssl-dev libelf-dev \
  libncurses-dev patch cpio tar gzip xz-utils liblz4-1 kmod util-linux \
  binutils-aarch64-linux-gnu e2fsprogs bubblewrap gpgv ubuntu-cloudimage-keyring \
  qemu-user qemu-user-binfmt
```

| 外部依赖 | 路径 |
| --- | --- |
| Android Clang r416183b | `toolchains/clang-r416183b/` 或 `CLANG_DIR` |
| [Linux 5.10.243](https://github.com/damnms/kernel_xiaomi-yunluo/tree/d92da041e3ad824c273877abeeeb07c145c37d02) | `kernel/vic/` |
| [MediaTek 无线源码](docs/13-DEPENDENCIES.md) | `kernel/external/connectivity/`，目录名和提交见 [connectivity.lock](packaging/connectivity.lock) |

在项目根目录任选一个目标。`all` 需要 root、交互终端和启用 `F` 标志的 ARM64 binfmt。

```bash
./build.sh kernel   # 编译内核
./build.sh drivers  # 编译内核和驱动，校验模块 ABI
./build.sh all      # 构建包含 GNOME 50 的 boot.img 和 rootfs.ext4
```

输出目录 `build/yunluo/` 自动创建。默认并行度为 2，可用 `JOBS=4` 调整。完整镜像路径见 `build/yunluo/release.path`。

## 烧录

适用于已解锁、当前使用 B 槽的 128 GB `yunluo`。电脑需安装 `fastboot` 和 `img2simg`。

**全量安装会清空 `userdata`。** 以下为待实机验证的 Fastboot 分段写入流程。

```bash
cd "$(cat build/yunluo/release.path)" || exit 1
img2simg rootfs.ext4 rootfs.sparse && \
fastboot -S 64M flash userdata rootfs.sparse && \
fastboot flash boot_b boot.img && \
fastboot reboot
```

仅更新内核时，用原系统 `findmnt -no UUID /` 的输出设置 `ROOT_UUID`，重新构建后只刷 `boot_b`，保留 `userdata`。

## 任务清单

- ☑ 自编译内核启动与 USB 串口 Shell
- ☑ 电量、电压、温度及供电状态读取
- ☑ 温度监测与模拟降频、恢复测试
- ☑ USB 充电与插拔测试、保护逻辑离线检查
- ☑ 内置 EXT4 启动、systemd 与本地登录
- ☑ 屏幕显示、触摸与软键盘
- ☑ Panfrost 硬件加速与 DMA-BUF 零拷贝显示
- ☑ Wi-Fi 联网、蓝牙扫描与鼠标连接
- ☑ Ubuntu 26.04.1 LTS ARM64 真机部署
- ☑ GNOME 50 Wayland 下复测硬件加速、触摸、旋转和 60/90 Hz 切换
- ☐ 电源键与音量键
- ☐ USB OTG、外设供电与串口切换
- ☐ 休眠唤醒、待机功耗与外设恢复

## 开源协议

项目原创代码采用 [GPL-3.0-only](LICENSE)。内核、第三方代码、软件包和固件沿用各自的许可。
