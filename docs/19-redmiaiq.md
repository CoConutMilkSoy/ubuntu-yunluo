# Redmi Pad 的硬件 ISP 和 redmiaiq

## 采集和控制

`./build.sh ubuntu-install` 构建内核内的 `CONFIG_VIDEO_YUNLUO=m`、ARM64 版 redmiaiq、两份出厂 IQ 和字段表。板端依赖随 Ubuntu 桌面归档提供的 Jansson、libcrypto 和 glibc。固件表按摘要从 `kernel/vic/`、`packaging/camera/`、`mainline/camera/isp6s/` 生成。

GC08A3 后摄与 HI846 前摄经 MIPI CSI-2 进入 SENINF。CAMSV4 将 10 位 Bayer 截为 RAW8，交替写入两块 IOMMU 映射的缓冲。驱动收到帧中断后检查 FBC 计数。DIP 从同一块内存读 RAW，每帧处理三块，IMG3O 将 1632×1224 YUYV 直接写入 VB2 DMA-contig 采集缓冲。应用可通过 MMAP、EXPBUF 或 PipeWire 获取帧。两路共享硬件，切换时先释放上一条采集队列。

内核负责电源、镜头、传感器、DMA、命令队列及分块几何，并在 RAW 网格上统计亮度、颜色、直方图和中心清晰度。redmiaiq 采用按传感器加载 IQ、按流准备、逐帧计算、统一提交参数的流程。它只打开统计和参数队列。程序通过驱动名、能力、格式和结构大小发现设备，节点编号可变。

| 节点 | 数据 |
| --- | --- |
| Redmi Pad Rear GC08A3、Redmi Pad Front HI846 | YUYV 视频，V4L2 曝光、增益、白平衡及后摄对焦控件 |
| Redmi ISP6s 3A statistics | META_CAPTURE，`RMS3`，带流编号、帧号、已用参数、16×12 对焦统计和 EEPROM 校准 |
| Redmi ISP6s parameters | META_OUTPUT，`RMP2`，按 [redmi-isp.h](../mainline/camera/redmi-isp.h) 提交下一次更新 |

ABI 为小端 32 位字段和定长表。驱动在入队时复制并校验参数，核对流、镜头和源帧号，丢弃过期结果。IQ 只能设置允许的系数位。数字增益延后两帧与传感器匹配。手动 V4L2 控件优先于对应的自动控制。

## IQ 文件

出厂配置位于与当前内核版本对应的 `/usr/lib/yunluo-mainline-*/camera/iqfiles/`。本机覆盖位于 `/var/lib/redmiaiq/iqfiles/`，由 systemd 的 StateDirectory 管理。文件名分别为 `gc08a3.json` 和 `hi846.json`。每次开流和服务 reload 都检查本地覆盖。文件缺失时使用出厂配置，校验失败时保留上次可用配置并在状态中给出原因。

- AE 从原厂 50 Hz 曝光表按曝光能量的对数间隔选五档，保留最低和最高档，用作默认曝光路线。完整原厂表仍保存在只读的 `tuning.json`。每行依次为微秒、Q10 模拟增益、Q10 数字增益。Linux 按 RAW 实测亮度选择曝光档位，逐帧限速。
- AE 和 AWB 参考 RKAIQ `imx678_isp_cfg_normal.json` 原厂 IQ。AE 从 `LinearAeCtrl.DySetpoint` 读取目标亮度曲线，按曝光强度 `时间(秒) × 模拟增益 × ISP 数字增益` 线性插值。后摄六点目标为 `50, 48, 45, 37, 30, 20`，前摄为 `48, 50, 52, 45, 32, 25`，曝光强度节点均为 `0, 0.01, 0.02, 0.03, 0.049, 0.06125`。无曲线的旧 IQ 文件回退到固定 `ae.target`。AE 使用 `DampOver` 0.30、`DampUnder` 0.50，在连续的目标曝光与 log₂ 曝光能量之间收敛，单帧最多变化 0.08 EV，再在相邻五档之间插值并量化到合法的快门行数、模拟增益步进和数字增益。AWB 使用 `dampFactor` 的 0.70–0.90 自适应保留系数，在 log₂ RGB 增益域逐帧平滑。
- AWB 使用六组原厂增益和色温轴。EEPROM 的单机与标准模组四通道校准通过校验后启用。根据测量值计算光源位置并平滑过渡。中间光源的色温按原厂旋转坐标和相邻色温倒数插值估算。
- LSC 从每个模组的 15×15×4 Q13 网格生成 IMGCI 表。方向变换同时调整 Bayer 相位。强度范围为 0–32。校验失败时自动旁路该模组的 LSC。
- CCM 结合亮度分档、光源投影、两帧历史加权。前摄在 LV 1.0 使用独立矩阵。HLR 使用原厂单曝光系数与 3×4 色温、亮度网格。黑电平可叠加各 ISO 的四通道 Q4 差值。
- OBC、DM、BPC、YNR、CNR、ABF、CCR、EE 共映射 657 个字段，字段表记录了字位置、起始位和宽度。每项可为常数或八个 ISO 节点。开启 `auto_slopes` 时根据插值之后的控制点重新计算 53 个斜率。YNR LUT 使用逐字段插值。GGM 使用 192 个单调的 10 位采样点。
- 后摄使用 CN3927AF 原厂 17 档马达表。默认连续对焦在中心区域运行，点按后以新位置为中心。前摄固定焦距。

## 点按对焦与画面方向

平板原厂 GC08A3 驱动没有提供 PDAF 的相位像素布局、虚拟通道和容量查询。用 [pdaf.py](../mainline/camera/isp6s/pdaf.py) 复核原厂 PD 缓冲管理库，主摄列表只有传感器 `0x0486`，其他四张表为空。执行 `GetPDBuf_Type` 时，正对照 `0x0486` 返回 4，GC08A3 和 HI846 都返回 0。以上结论限于该机型和固件。

GNOME 相机把点击位置转换为传感器坐标。内核从后摄 RAW 绿色像素按水平和垂直方向统计两种尺度的边缘能量。redmiaiq 对邻近区域加权，粗扫镜头后分别以两档、一档细搜。每次移动均等待马达指令生效和镜头稳定。黄色框表示搜索中，绿色勾表示已锁定，红叉表示本次没有确认清晰峰值。没有足够纹理时会尝试恢复原焦位。切换镜头、手动对焦或重启视频流会清除选点。

相机跟随 Mutter 的内屏方向，手动锁定与自动旋转均生效。GTK 负责预览变换，照片和录像在编码前使用相同的方向，JPEG 不依赖查看器读取 EXIF 旋转标记。录像期间保持开始时的方向，停止后再应用最新方向。其他摄像头保持 Snapshot 的原行为。

控制客户端先读取 `status.frame`，再发送 `{"action":"focus","sensor":"gc08a3","stream":42,"x":32768,"y":32768}`。将 42 换成当前 `stream`。坐标范围为 0–65535，以 V4L2 画面左上角为原点。返回的 `request` 与 `status.frame.af.request` 对应。服务会拒绝已过期的流、前摄、手动模式和越界坐标。只有统计队列升级到 RMS3，共用设置头和 RMP2 参数队列保持兼容。

## IQ 控制接口

桌面用户通过 `video` 组访问本地 Unix `SOCK_SEQPACKET` 接口。命令行一次读入一条 JSON 请求。示例在平板执行。

```sh
release=$(uname -r)
cd "/usr/lib/${release#7.4.0-}/camera"
./redmiaiq --validate <iqfiles/gc08a3.json
echo '{"action":"status"}' | ./redmiaiq --request
echo '{"action":"read","sensor":"hi846"}' | ./redmiaiq --request
```

`read` 返回当前持久配置和规范化 SHA-256，`defaults` 返回出厂配置。写操作需要 `sensor` 和原版本摘要 `expected`。`trial` 与 `deploy` 还需提供完整的 `document`。试调只在内存中生效，30 秒后自动撤销。`cancel` 使用试调摘要。提交同一试调可直接 `deploy`，服务先备份旧配置，再通过同目录原子重命名发布新配置。`rollback` 恢复上一版，`factory` 恢复出厂值。服务拒绝串用镜头、未知字段、冲突更新及越界值。

## 复核

`mainline/camera/isp6s/audit.py` 在本机模拟执行已校验的 OS1.0.8.0.ULYCNXM ARM64 库函数，输出 `build/mainline/isp6s/isp6s.json` 并与两份版本化记录作比较。设置 `V` 为该系统的 `vendor/lib64/mt6789` 目录，Python 环境需装有 unicorn 和 pyelftools。运行对照测试前先完成持久版构建。

```sh
python3 -B mainline/camera/isp6s/audit.py "$V"
python3 -B mainline/camera/isp6s/compare.py "$V" --count 4096
```

本机每颗传感器匹配 7,202 个场景查询，解析 68 组 NVRAM、45 个 ISP 管理器、60 条下发路径、1,947 个插值字段、674 个 TPIPE 输入和 150 个 CQ 槽。对照测试分别输入 4,096 组增益、亮度、色温和 ISO，核对编译后的 C 程序输出。可重复传入 `--grid` 指定本机 1,800 字节的 Q13 小端网格。出厂文件只包含通用调校，单机 EEPROM 数据在开流时读取。

平板关闭其他相机应用后执行以下命令。最后一组事务测试需要独占两个元数据节点，使用临时目录测试损坏文件、并发版本冲突、持久化和超时撤销。

```sh
python3 -I mainline/tests/camera.py --frames 600
python3 -I drivers/yun_camera/test-pipewire.py
(
    set -e
    sudo systemctl stop yunluo-mainline-camera
    trap 'sudo systemctl start yunluo-mainline-camera' EXIT
    release=$(uname -r)
    python3 -I mainline/tests/camera.py --isolated "/usr/lib/${release#7.4.0-}/camera/redmiaiq"
)
```

v35 真机两路各 600 帧约 30 fps，四次 PipeWire 开流及 CAMSV4 中断、停流断电通过。v4l2-compliance 1.32.0 在无占用时通过两个视频和两个元数据节点全部 194 项。整个媒体图通过 592/596 项。其余四项是 DIP 两个固定元数据 pad 的 TRY 和 ACTIVE 尺寸检查。Linux 的 `Documentation/userspace-api/media/v4l/subdev-formats.rst` 为 `MEDIA_BUS_FMT_METADATA_FIXED` 指定宽高 0，1.32.0 对所有 pad 统一要求非零。已单独检查两条 pad 均返回 0×0、编码 0x7001。

## 当前范围

实机验证覆盖线性单曝光预览。RAW 统计、曝光收敛、AWB 投影和对比度对焦由 Linux 实现。Android 完整动态选场、P1 独立硬件统计、PDAF、HDR 和跨帧算法仍需单独验证。原厂 `libdip_postproc` 对此 SoC 屏蔽 LDNR 与 AKS，实机直接启用会使分块超时，预览沿用该限制。场景索引、参数表及下发入口的覆盖范围与可实际运行的处理模式分别记录。
