# 2026-12-15 真机恢复与控制台准备

旧 ROM 请求 fastbootd 后循环重启。三次读取的 misc 均含 boot-recovery 和 --fastboot，backups/spft/misc-before.img 是故障状态，不用于当前系统还原。核对 GPT 后写入修复块，随后 Android 启动完成，写后未独立回读。

LineageOS 24.0-20261214-UNOFFICIAL-yunluo，安装后实际槽位 _b，sys.boot_completed=1，内核 5.10.243-android12-9-gd92da041e3ad，UDC musb-hdrc。Virtual A/B 合并完成前不换槽。维护者安装说明：https://github.com/damnms/android_releases_yunluo/releases/tag/yunluo-24.0-20261214 。进入 Recovery 使用普通重启并按音量加键。

工程根目录运行 python3 scripts/pack_console.py 和 python3 scripts/test_console.py。out/console-gki.img 使用预编译内核，自定义 initramfs。ARM64 BusyBox 在 QEMU 用户态 PTY 下完成交互式算术测试；未测试内核启动、USB 枚举和串口控制终端。只用于本地 USB 调试，尚未刷入。

目标源码 damnms/kernel_xiaomi-yunluo d92da041e3ad824c273877abeeeb07c145c37d02，工具链 Android Clang r416183b，ThinLTO + CFI。核对 KMI generation 9 和模块符号版本。电量 38%，温度 29°C。Android shell 能读 battery 的 capacity、voltage_now、temp、status，不能读 usb/online；不计为原生 Linux 验收。
