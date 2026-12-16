# Ubuntu ARM64 内存启动验收 · 2026-12-16

B 槽启动镜像 out/noble-ram.img，内核 5.10.243-android12-9-gd92da041e3ad，构建标识 yunluo@noble-lab。Ubuntu Minimal 24.04.5 LTS arm64，根目录为 tmpfs，启动时占用约 359 MiB。官方归档和设备端 SHA-256 一致。

内存副本清空云镜像 fstab，禁用 cloud-init，启用 ttyGS0 串口登录。switch_root 后 PID 1 为 systemd。普通用户 yunluo（UID 1000）通过 /dev/ttyGS0 登录。最终 systemctl is-system-running 返回 running，multi-user.target 为 active，未列出失败单元。日志 logs/noble-accept.txt、logs/noble-followup.txt、logs/noble-final.txt。

未部署到 userdata。重启后只进入初始内存环境，需要重新传输和配置根文件系统。一次性登录口令未保存，退出登录前需安排后续登录方式。

## 2026-12-16 00:57 持久化启动

> 历史记录（2026-12-15，Ubuntu 24.04 首次启动测试）：userdata 已格式化 EXT4，UUID 见本地 configs/rootfs.uuid。卸载后 e2fsck -fn 返回 0。boot_b 写入 out/noble-persistent.img 后正常重启，未传输根文件系统，电脑 /dev/ttyACM0 收到 Ubuntu 24.04.5 LTS ubuntu ttyGS0 和 ubuntu login:。持久化系统的用户登录、findmnt / 和 systemctl 状态待复核。
> 后续版本与当前状态见 docs/12-Ubuntu-26.04.md。
