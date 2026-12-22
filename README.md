# Redmi Pad（yunluo）原生 Ubuntu 26.04.1 LTS

## 目录说明

| 路径 | 内容 |
| --- | --- |
| `build.sh`、`scripts/image/` | 构建入口与制镜脚本 |
| `configs/`、`drivers/`、`patches/` | 内核配置、驱动和补丁，含[前后摄像头](drivers/yun_camera/README.md) |
| `initramfs/`、`packaging/` | 启动环境、系统配置和服务 |
| `display/`、`wireless/` | 显示、触摸和无线适配 |
| `runtime/base/`、`runtime/packages/` | Git LFS 桌面基础归档和离线软件包 |
| `runtime/firmware/` | 随镜像和驱动包安装的触屏、无线及扬声器固件 |
| `docs/` | 移植记录、[USB OTG](docs/14-USB-OTG.md)、[保护套与传感器](docs/16-保护套与传感器.md) |
| `build/yunluo/` | 默认构建输出 |

## 构建说明

推荐使用 Ubuntu 26.04 x86_64，预留 35 GiB 空间。先安装宿主依赖。

```bash
sudo apt install bash git build-essential python3 bc bison flex libssl-dev libelf-dev \
  libncurses-dev patch cpio tar gzip xz-utils liblz4-1 kmod util-linux \
  binutils-aarch64-linux-gnu e2fsprogs systemd fakeroot openssl zstd git-lfs
```

| 外部依赖 | 放置位置 |
| --- | --- |
| Android Clang r416183b | `toolchains/clang-r416183b/` 或设置 `CLANG_DIR` |
| [Linux 5.10.243](https://github.com/damnms/kernel_xiaomi-yunluo/tree/d92da041e3ad824c273877abeeeb07c145c37d02) | `kernel/vic/`，使用不含 `.git` 的源码归档 |
| [MediaTek 无线源码](docs/13-DEPENDENCIES.md) | `kernel/external/connectivity/`，按 [connectivity.lock](packaging/connectivity.lock) 检出各仓库 |

在项目根目录用普通用户执行完整构建，按提示设置 `yunluo` 的登录密码。固件已纳入 Git，构建时自动校验并打包。

```bash
git lfs install --local
git lfs pull
python3 scripts/image/base.py check
./build.sh all
```

默认并行度为 2，可用 `JOBS=4 ./build.sh all` 调整。`build/yunluo/release.path` 指向包含 `boot.img`、`rootfs.ext4` 和校验清单的目录。

| 分步构建 | 用途 |
| --- | --- |
| `./build.sh kernel` | 仅编译内核 |
| `./build.sh drivers` | 编译内核和驱动，校验模块 ABI，生成 `build/yunluo/images/drivers.tar.gz` |
| `./build.sh rootfs` | 复用已编译的内核和驱动，重新生成完整镜像 |
| `ROOT_UUID="原根分区的 UUID" ./build.sh boot` | 为已有系统生成启动镜像和驱动升级包 |

默认内核版本为 `5.10.243-yunluo-1`。更换内核或模块 ABI 时递增 `YUNLUO_REVISION`，编译和制镜使用同一值。

仅重建 GNOME 基础归档时需要额外安装 `qemu-system-arm curl libzstd1 gpgv ubuntu-cloudimage-keyring`。执行 `./build.sh base`，校验后将输出的 `ubuntu-26.04-gnome50-arm64.tar.zst` 和 `SHA256SUMS` 放入 `runtime/base/`。

## 烧录说明

适用于已解锁、当前使用 B 槽的国行 4 GB + 128 GB Redmi Pad。电脑需安装 `fastboot` 和 `img2simg`。进入 Fastboot 后，先用 `fastboot getvar current-slot` 确认当前槽位为 `b`。

**全量烧录会清空 `userdata`，请先备份数据。** 以下分段写入流程尚未完成实机验证。

```bash
cd "$(cat build/yunluo/release.path)" || exit 1
sha256sum -c SHA256SUMS && \
img2simg rootfs.ext4 rootfs.sparse && \
fastboot -S 64M flash userdata rootfs.sparse && \
fastboot flash boot_b boot.img && \
fastboot reboot
```

保留现有系统时，在平板上用 `findmnt -no UUID /` 获取根分区 UUID，按[内核与模块升级说明](docs/15-内核与模块.md)同步驱动并更新启动分区。

## 任务书

- [x] 自编译内核启动与 USB 串口 Shell
- [x] 电量、电压、温度及供电状态读取
- [x] 温度监测与模拟降频、恢复测试
- [x] USB 充电与插拔测试、保护逻辑离线检查
- [x] 内置 EXT4 启动、systemd 与本地登录
- [x] 屏幕显示、触摸与软键盘
- [x] Panfrost 硬件加速与 DMA-BUF 零拷贝显示
- [x] Wi-Fi 联网、蓝牙扫描与鼠标连接
- [x] Ubuntu 26.04.1 LTS ARM64 真机部署
- [x] GNOME 50 Wayland 硬件加速、触摸、旋转和 60/90 Hz 切换
- [x] 三轴加速度计、GNOME 四向自动旋转和触摸映射
- [ ] 独立陀螺仪（本机未上报三轴角速度）
- [x] 磁吸保护套合盖锁屏息屏、开盖点亮锁屏
- [x] GNOME 内置双麦克风和双声道采集
- [x] 前后摄像头硬件 ISP 预览和切换，支持 1632 × 1224、30 fps
- [x] GNOME 内置扬声器输出
- [ ] 电源键与音量键
- [x] USB OTG 自动识别和充电切换
- [ ] 休眠唤醒、待机功耗与外设恢复

## 开源说明

项目原创代码采用 [GPL-3.0-only](LICENSE)。内核、第三方代码、软件包和固件沿用各自的许可。
