# Redmi AIQ 调试台

调试台可在电脑上通过 SSH 连接平板，也可安装到平板的 GNOME 应用列表。默认只监听本机回环地址。相机和 IQ 服务需要项目的 v35 或更新版持久系统。调试用户需要属于 `video` 组。

## 启动

在项目根目录执行以下命令。默认使用 SSH 配置中的 `yunluo`，通过已有公钥登录并核对主机密钥。启动时会打印网址并打开浏览器。

```sh
./tools/isp_tuner/run.sh
```

| 用途 | 命令 |
| --- | --- |
| 指定 SSH 地址 | `./tools/isp_tuner/run.sh --target 用户名@地址` |
| 平板通过 USB 网卡连接 | `./tools/isp_tuner/run.sh --usb` |
| 离线编辑与校验 | `./tools/isp_tuner/run.sh --target offline` |
| 安装或更新平板上的「Redmi AIQ 调试台」 | `./tools/isp_tuner/run.sh --install` |
| 从 USB 连接安装调试台 | `./tools/isp_tuner/run.sh --usb --install` |

USB 模式使用 `192.168.78.2`，按指定 SSH 目标的原主机名核对主机密钥。需要时可用 `--host-key-alias` 明确指定已验证的主机名。HTTP 端口用 `--port`，SSH 端口用 `--ssh-port`。可用 `--no-browser` 只打印网址。

已完成 `./build.sh ubuntu-install` 的电脑可直接运行，调试台通过 QEMU 调用同一个 ARM64 C 校验器。在全新源码目录中使用 `sudo apt install build-essential libjansson-dev libssl-dev python3 openssh-client` 安装主机依赖，启动时会在临时目录生成出厂表和主机版校验器。

平板安装将文件写入登录用户的 `~/.local/share/redmiaiq-tuner/`，核对程序包后原子切换 `current` 链接。GNOME 入口使用空闲本机端口，关闭页面后约 10 分钟结束服务。普通 IQ 部署及试调使用系统已经运行的 redmiaiq。只在主动采集与预览时调用平板的 GStreamer 和 Python GI。

## 调校

1. 选择后摄或前摄。联网启动时读取该平板当前的 IQ，离线启动时载入出厂配置。使用「打开 IQ」导入本地 JSON。前后摄分别保存编辑历史。
2. 调整曝光、白平衡、CCM、伽马、镜头校准和各 ISO 系数。「完整 JSON」还可编辑全部分档与查找表。查看「校验与差异」核对改动，导出文件可留作本地版本。
3. 关闭占用相机的应用，点击「实时预览」，再选「试调 30 秒」。预览以 816×612、8 fps 传输。查看平板回报的帧摘要和 RAW 直方图，试调结束或连接中断后由平板端计时回退。
4. 停止实时预览后可用「实拍 A/B」。调试台在同一条 1632×1224 视频流上分别预热两次，采集当前平板配置与编辑配置各一帧，撤销试调并核对已恢复的摘要。图像只在内存中处理。两次曝光与对焦可能不同，比较时可核对画面下方的数值。
5. 确认「平板配置」页中的差异，再点「备份并部署」。成功后工具回读并核对完整配置。若另一客户端修改了配置，可选择「同步平板基准」保留本地编辑，或「读取平板」重新载入。可恢复上一版或出厂值。

校验器、元数据接口和原厂对照范围见 [redmiaiq](../../docs/19-redmiaiq.md)。在电脑运行 `python3 -B tools/isp_tuner/test_tuner.py` 可离线检查校验、回读和本机服务。
