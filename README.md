# Redmi Pad (yunluo) 原生 Ubuntu

在 Redmi Pad 国行 4 GB + 128 GB 上运行 Ubuntu 26.04.1 LTS ARM64，使用 Linux 5.10.243、GNOME 50 Wayland 和 Mali-G57 Panfrost 硬件加速。

## 目录

| 路径 | 内容 |
| --- | --- |
| `build.sh`、`scripts/image/` | 编译与制镜 |
| `configs/`、`drivers/`、`patches/` | 内核配置、驱动和补丁 |
| `initramfs/`、`packaging/` | 启动环境与系统服务 |
| `display/`、`wireless/` | 显示、触摸和无线适配 |
| `runtime/` | Git LFS 桌面基础归档、维护输入与固件 |
| `docs/` | 移植记录与[依赖版本](docs/13-DEPENDENCIES.md) |

## 构建

推荐 Ubuntu 26.04 x86_64，预留 35 GiB。安装宿主依赖：

```bash
apt install bash git build-essential python3 bc bison flex libssl-dev libelf-dev \
  libncurses-dev patch cpio tar gzip xz-utils liblz4-1 kmod util-linux \
  binutils-aarch64-linux-gnu e2fsprogs systemd fakeroot openssl zstd git-lfs
```

| 外部依赖 | 路径 |
| --- | --- |
| Android Clang r416183b | `toolchains/clang-r416183b/` 或 `CLANG_DIR` |
| [Linux 5.10.243](https://github.com/damnms/kernel_xiaomi-yunluo/tree/d92da041e3ad824c273877abeeeb07c145c37d02) | `kernel/vic/` |
| [MediaTek 无线源码](docs/13-DEPENDENCIES.md) | `kernel/external/connectivity/`，目录名和提交见 [connectivity.lock](packaging/connectivity.lock) |

在仓库根目录拉取并校验 GNOME 基础归档。日常构建使用普通用户，无需 QEMU 或 sudo。完整制镜时按提示设置 `yunluo` 的登录密码。

```bash
git lfs install --local
git lfs pull
python3 scripts/image/base.py check
```

```bash
./build.sh kernel   # 编译内核
./build.sh drivers  # 编译内核和驱动，校验模块 ABI
./build.sh rootfs   # 复用同一工作区编译的内核和模块，重新制镜
./build.sh all      # 构建包含 GNOME 50 的 boot.img 和 rootfs.ext4
```

输出目录 `build/yunluo/` 自动创建。默认并行度为 2，可用 `JOBS=4` 调整。完整镜像路径见 `build/yunluo/release.path`。

内核默认版本为 `5.10.243-yunluo-1`。所有驱动按内核版本安装到 `/usr/lib/modules/<版本>/`。更换内核或模块 ABI 时递增 `YUNLUO_REVISION`，编译和制镜使用同一值。已有系统的升级和恢复见[内核与模块](docs/15-内核与模块.md)。

新镜像默认启用 [USB OTG 自动识别](docs/14-USB-OTG.md)、[前后摄像头服务](drivers/yun_camera/README.md)、[磁吸保护套、内置双麦克风和自动旋转](docs/16-保护套与传感器.md)。已有旧构建缓存时，先执行 `./build.sh drivers` 编译新增模块，再执行 `./build.sh rootfs`。

### GNOME 基础归档（维护者）

仅在更新基础系统时需要 QEMU。另装 `qemu-system-arm curl libzstd1 gpgv ubuntu-cloudimage-keyring`，以普通用户执行：

```bash
./build.sh base
```

脚本验签 Ubuntu ARM64 内核，在断网的 QEMU 客体中以 root 安装 558 个离线包。按输出路径检查归档，将 `ubuntu-26.04-gnome50-arm64.tar.zst` 和 `SHA256SUMS` 复制到 `runtime/base/`。归档由 Git LFS 跟踪，校验清单由 Git 跟踪。

## 内置麦克风与扬声器（ALSA / PipeWire）

MT6789 AFE → ADDA → MT6366 模拟输出 → 四路 SIA81xx。GNOME「设置 → 声音」使用 `Internal Speaker`，音量和静音由 PipeWire 控制。UCM 在 `HiFi` 启用阶段接通 ADDA，避免 PCM 探测时没有后端；选择扬声器时启用两路模拟输出及四路功放，切走时关闭功放。

GNOME「设置 → 声音 → 输入」可选择 `Internal Microphone`。双麦克风经 MT6366 的 AIN0 和 AIN2 输入，支持双声道录音。新镜像已内置 `alsa-ucm-conf`、音频驱动和 `yunluo-audio.service`。

内置扬声器还需要从本机原厂 `vendor` 镜像提取的 `sipa.bin`。固件不纳入 Git。可在制镜时使用 `YUNLUO_SIPA_FIRMWARE=/绝对路径/sipa.bin ./build.sh rootfs` 带入并校验，也可在已安装系统上放入 `/usr/lib/firmware/sipa.bin` 或 `/vendor/firmware/sipa.bin` 后重启。缺少固件时，UCM 只公布麦克风。要跳过下次开机的音频加载，创建 `/etc/yunluo-audio.disabled`。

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
- ☑ 三轴加速度计已接入 Linux IIO，GNOME 支持四向自动旋转和触摸映射
- ☐ 独立陀螺仪（实测 BMA4 系列机器未上报三轴角速度）
- ☑ 霍尔开关支持合盖锁屏息屏、开盖点亮锁屏
- ☑ 双麦克风支持 GNOME 声音输入和双声道采集
- ☑ 前后摄像头通过硬件 ISP 在 GNOME 中预览和切换，支持 1632 × 1224、30 fps
- ☑ 扬声器：接入 ALSA UCM 与 PipeWire，GNOME 内置扬声器输出
- ☐ 电源键与音量键
- ☑ USB OTG自动识别和充电切换
- ☐ 休眠唤醒、待机功耗与外设恢复

## 开源协议

项目原创代码采用 [GPL-3.0-only](LICENSE)。内核、第三方代码、软件包和固件沿用各自的许可。
