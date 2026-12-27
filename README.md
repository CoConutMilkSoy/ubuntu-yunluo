# Redmi Pad（yunluo）Linux 主线移植

`mainline` 基于 [Linux 7.4](https://git.kernel.org/torvalds/h/v7.4)。支持在已安装 Ubuntu 的 4 GB + 128 GB 机型上持久启动，也可构建只读测试镜像。

## 目录说明

| 路径 | 内容 |
| --- | --- |
| `build.sh`、`mainline/prepare.py` | 构建入口、上游源码及工具链校验 |
| `mainline/dts/`、`mainline/yunluo_defconfig` | MT6789 设备树、Redmi Pad 板级配置和内核配置 |
| `mainline/arm64-lk.patch`、`mainline/yunluo-fdt.c` | 接收原厂启动加载器传入的内存布局 |
| `mainline/initramfs/`、`mainline/pack.py`、`mainline/tests/` | 内存启动环境、Android boot v4 打包和测试 |
| `mainline/ubuntu/` | Ubuntu 测试配置、MT6789 驱动和只读启动程序 |
| `mainline/install/` | 持久启动、版本化模块包、systemd 服务和安装脚本 |
| `mainline/camera/`、`packaging/camera/` | V4L2 摄像头驱动、ISP6s 硬件任务与原厂调校表 |
| [`mainline/camera/redmiaiq/`](docs/19-redmiaiq.md) | C 语言 3A 服务、本地 IQ 配置、原厂算法对照测试 |
| [`tools/isp_tuner/`](tools/isp_tuner/README.md) | 前后摄 IQ 编辑、实拍对比、试调、部署与恢复 |
| `mainline/ubuntu/yunluo-display.c` | L83 面板、MT6789 硬件翻页与 DMA-BUF 扫描输出 |
| `mainline/motion/` | Bosch BMA4xy 加速度计 SPI 和 IIO 驱动 |
| `mainline/audio/` | 内置扬声器和麦克风的驱动补丁与构建脚本 |
| `mainline/power/` | MT6366 电量计、充电策略、WUSB3801 Type-C 和 OTG 稳压器 |
| `mainline/tools/gpu_monitor.sh` | Panfrost 占用率、频率和温度监测 |
| `build/mainline/ubuntu/installed/` | 持久版 boot 镜像、系统驱动包和校验清单 |
| `mainline/wifi/` | MT6789 WMT、Gen4m Wi-Fi、MT6631 蓝牙 HCI 驱动及 NVDATA 校准读取 |
| `build/mainline/ubuntu/development/` | 带 Panfrost、触摸、USB 网卡、Wi-Fi 和蓝牙的开发镜像 |
| `build/mainline/images/` | 内核、板级设备树、测试镜像及校验清单 |
| `build/mainline/ubuntu/images/` | Ubuntu 启动测试镜像及校验清单 |
| [主线移植记录](docs/17-主线内核.md) | 实机范围、启动流程和验证方法 |

## 构建说明

在 Ubuntu 26.04 x86_64 上用普通用户构建。初次构建从 kernel.org 下载 Linux 7.4 和 GCC 15.3.0，校验 SHA-256 后解压。只有完整的 Ubuntu 虚拟机测试需要桌面归档。

```bash
sudo apt install build-essential python3 bc bison flex libssl-dev libelf-dev \
  curl ca-certificates xz-utils gzip tar patch cpio liblz4-1 util-linux \
  device-tree-compiler qemu-system-arm
./build.sh all
```

默认并行度为 3，可设置 `JOBS=4`。单独执行 `./build.sh prepare`、`dtbs`、`kernel` 或 `boot` 可以在相应阶段结束。执行 `./build.sh test` 或 `./build.sh all` 会构建镜像、验证设备树并启动 QEMU。构建脚本不会连接平板或写入分区。

使用 `./build.sh ubuntu` 构建只读启动现有系统的测试镜像。完整虚拟机测试另需以下步骤。

```bash
sudo apt install git git-lfs kmod qemu-utils qemu-user python3-pil e2fsprogs fdisk zstd
git lfs pull --include='runtime/base/ubuntu-26.04-gnome50-arm64.tar.zst'
./build.sh ubuntu-test
```

执行 `./build.sh ubuntu-dev` 生成并验证 `yunluo-ubuntu-dev.img`。首次构建通过 Git 按 `packaging/connectivity.lock` 拉取 WMT 和 Gen4m 源码。开发版和持久版均携带通用无线固件，启动时通过平板上的 `debugfs`（`e2fsprogs`）只读提取本机 `nvdata` 分区中的校准记录和 MAC 地址。

执行 `./build.sh ubuntu-install` 生成持久版。需要前述 Ubuntu 测试依赖和桌面归档。请将 [5.10 源码](https://github.com/damnms/kernel_xiaomi-yunluo/tree/d92da041e3ad824c273877abeeeb07c145c37d02) 解压到 `kernel/vic/`，供摄像头、音频和电量计驱动构建使用。首次构建会下载并校验 ARM64 开发包，使用 `qemu-aarch64` 测试 redmiaiq。

## 烧录说明

**持久版需先安装驱动包，再更新启动分区。** 仅适用于已经安装本项目 Ubuntu 的设备。保留同机启动分区备份，核对机型和槽位，按[持久安装与回退](docs/17-主线内核.md#持久安装与回退)操作。不要格式化 `userdata`。

**两个测试镜像均需电脑配合恢复。** `yunluo-mainline-test.img` 仅运行内存诊断，`yunluo-ubuntu-test.img` 只读启动已安装的 Ubuntu。测试结束会请求返回 Fastboot，必须由电脑写回原启动镜像。测试机不支持 `fastboot boot`。独立 DTB 不能直接写入 `dtbo` 或 `vendor_boot`。实机限制和恢复步骤见[主线移植记录](docs/17-主线内核.md)。

**开发镜像通过启动自检后会继续运行。** 系统盘只读，重启后丢弃内存中的改动。可从 GNOME 连接 Wi-Fi，或通过 USB 网卡调试。SSH 只接受系统已有的授权公钥。测试前请备份当前启动分区并确认能进入 Fastboot。

## 任务书

- [x] 构建主线 ARM64 内核、板级 DTB 和测试镜像
- [x] 校验启动加载器传入的预留内存、initramfs 和日志区
- [x] 在 QEMU 验证八核启动、帧缓冲、重启模式与日志回读
- [x] 真机 Linux 7.4 八核启动、进入内存中的用户空间并自动返回 Fastboot
- [x] 原厂 L83 面板时序和 GNOME 60/90 Hz 切换
- [x] L83 原生 DRM 面板驱动与 Panfrost DMA-BUF 零拷贝扫描输出（沿用 LK 的 C-PHY 初始化）
- [x] 双簇 CPU 自动调频、13 路片上温度采集和温控限频接口
- [x] UFS、ext4 持久读写启动、交换文件、systemd 和 GNOME 50 Wayland
- [x] GNOME 桌面、GDM 和横竖屏触摸
- [x] 通过 USB 网卡及内置 Wi-Fi 连接 SSH
- [x] Mali-G57 MC2 Panfrost 渲染与 390–1003 MHz 共 38 档自动调频（已验证的 AVS 分档）
- [x] 蓝牙扫描、蓝牙鼠标和 Wi-Fi 共存
- [x] Wi-Fi 与蓝牙原生驱动、NVDATA 出厂校准和地址、蓝牙耳机 A2DP 回连
- [x] MT6366 电池计量、电压、电流、温度和供电状态
- [ ] 完整充电策略及保护阈值验证
- [x] 磁吸盖锁屏、背光联动和开盖亮屏
- [x] 加速度计、GNOME 自动旋转和触摸映射
- [x] USB 主机、外设供电、充电、9 V 快充握手与 USB 网卡自动切换
- [x] 内核 Type-C、USB 角色开关和受保护的 VBUS 稳压器
- [x] 内置扬声器和双麦克风录音
- [x] 实体音量加减键和 GNOME 音量调节
- [x] 前后摄像头硬件 ISP 和 GNOME 相机切换
- [x] GNOME 相机后摄点按对焦、四向旋转和照片方向校正
- [x] V4L2 Media Controller、ISP 直接写入采集队列、redmiaiq 热调与模组 EEPROM 校准
- [x] ISP 调试台、实拍 A/B 与平板端 IQ 部署
- [ ] ISP6s 多帧、HDR 和原厂动态场景处理的完整验证

## 开源说明

项目原创代码采用 [GPL-3.0-only](LICENSE)。内核补丁、设备树及第三方文件遵循各自的 SPDX 标识或原有许可。
