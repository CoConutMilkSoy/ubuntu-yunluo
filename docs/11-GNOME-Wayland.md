# GNOME Wayland 预检

平板实机 APT 安装成功：新增 434 包，0 升级、0 删除；GNOME Shell 46.0、Mutter 46.2、gnome-session、Xwayland、wayland-utils。dpkg --audit 未报告异常。未安装 GDM，也未修改默认登录服务。证据：logs/gnome-device-plan.log、logs/gnome-device-install.log、logs/gnome-preflight.log。

seat0 CanGraphical=yes，CanTTY=no，ActiveSession 空。CONFIG_VT 未开启，需实测 logind 与原生会话。触摸 ID_INPUT_TOUCHSCREEN=1，未配置 libinput 校准矩阵；现有软键盘在程序内反转两轴。厂商 L83 面板驱动把 90 Hz 标为首选；简易终端固定 60 Hz。display/wayland/refresh_test.py 已完成语法检查，未上板，采用 60→90→60 连续垂直同步计时。桌面验收需另核实 Mutter 输出模式、Panfrost、用户登录和触摸。

## 04:36 DRM 模式切换实测

DSI 1200×2000，按 DRM vblank 序号和时间戳采样：60 Hz 档 61.54 Hz，90 Hz 档 89.58 Hz，恢复 60 Hz 后 60.94 Hz。测试后显示和串口服务均恢复 active，Wi-Fi up。日志 logs/refresh-60-90.log。此为 DRM 直接显示测试，不代表 GNOME 会话已验证。

## VT 候选内核

PID 405873 已完成。gzip -t 和内嵌配置校验通过。scripts/check_vt.py：186 个模块，9195 项符号引用，静态不匹配 0。scripts/pack_vt.py 仅替换旧版 boot 的内核及长度字段，保持原始 ramdisk 完全一致，继续挂载内置 EXT4。候选 out/noble-persistent-vt.img；回退出厂商定制的 Ubuntu 启动镜像 out/noble-persistent.img。校验清单 logs/vt-images.sha256。尚未刷写，未验证 GNOME 会话。
