# Ubuntu 26.04 与 GNOME 50

## 当前真机状态

- Ubuntu 26.04.1 LTS ARM64，内置 EXT4 根分区启动，剩余约 102 GiB。
- GNOME Shell 50.1 / GDM 50.3 / Mutter 50.1；Panfrost Mali-G57 在 Wayland 渲染器中实测可用。
- NetworkManager、BlueZ、WMT、Wi-Fi 与蓝牙服务已部署；蓝牙音频/耳机配对仍需完整验收。
- 手动亮度桥接、中文输入、RFKill 权限和 UPower 兼容性已配置。
- 电量计使用内核算法；BMS 注册类型改为 UNKNOWN，待持续验证 UPower 单电池显示。
- GNOME 关于页面容量统计已针对共用 UFS LUN 的 Drive.Size 问题修复。
- GNOME Shell 软件光标设置已持久化，用于规避 MediaTek 独立硬件光标平面的光标缺失/边缘撕裂。

## 内核与驱动

Linux 5.10.243，构建主机标签 `yunluo@resolute-lab`。启用 USER_NS、PID_NS、SYSVIPC、IPC_NS、TMPFS_XATTR、TMPFS_POSIX_ACL 和 CGROUP_PIDS。完整内核与 MT6789 connectivity 驱动重新编译；187 个部署模块、9244 项版本符号引用、0 ABI mismatch，依赖顺序静态检查通过。

2026-12-17：设备使用者确认完整频率版真机测试通过。Panfrost 的 `simple_ondemand` 每 50 ms 按任务槽忙碌时间在 MT6789 量产表的 38 个档位（390–1003 MHz）间选频，温度保护每 250 ms 复核 13 路温区和电池温度。2026-12-24 的 v20 修复了调频后物理 mux 留在参考时钟的问题，详见[GPU 性能排查](18-GPU性能.md)。

本地启动镜像：`out/resolute-gpu-full.img`，清单为 `out/resolute-gpu-full-manifest.sha256`。原始 VT 镜像保存在 `out/resolute-recovery.img`。

## 已知待验收

- GNOME 设置中 About 页面修复后的实际容量显示。
- 蓝牙鼠标在 GDM 与用户会话的指针显示及屏幕边缘撕裂。
- 90 Hz 模式下的帧欠载、旋转合成。
- Google Chrome ARM64 已安装；浏览器 GPU 与沙箱运行时状态待验证。
- 电池容量、UPOWER_IGNORE BMS 单电池汇总及充电状态需持续复核。
