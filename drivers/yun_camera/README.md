# Redmi Pad 的 GC08A3 与 HI846

GNOME Snapshot 通过 PipeWire 使用两个 V4L2 视频源。两个传感器共享 CAMSV4 和 DIP，同一时间只允许一路采集。前后摄像头都输出 1632×1224 YUYV，标称每秒 30 帧。应用关闭后释放传感器、镜头、DMA 映射和 LARB 电源引用。没有应用请求时服务只等待读取流标识。

## 构建和启动

项目根目录执行 `./build.sh drivers`，再按主项目说明构建镜像。模块打包时检查 ABI 和依赖顺序。新镜像由 populate.sh 启用 yunluo-camera.service。单独的 build-hw.sh 供开发时核对模块和参数使用，不会安装到平板。单独替换已有系统的驱动包后需运行 depmod，并启用相机服务。

内核构建使用两个板级补丁。DIP 只要求 LARB9，在 MDP 回调就绪之后注册。主镜头通过设备树已有的 camera_af_hw_node 注册，避免第二次注册 MAINAF。不要热卸载厂商相机模块，MDP 持有回调。

服务按 packaging/camera/load.order 加载模块。只有 root 能操作底层节点。桌面用户通过 PipeWire 请求视频。在用户的 GNOME 会话中关闭相机应用后，执行以下测试。测试交替打开前后摄像头，检查帧大小、样本变化和帧率，不保存图片。

```sh
python3 -I drivers/yun_camera/test-pipewire.py
systemctl status yunluo-camera.service
journalctl -b -u yunluo-camera.service
```

## 图像路径

- CAMSV4 输出 RAW8。LARB13 和 LARB17 在采集期间保持运行。FBC 消耗完成的缓冲直接用作 DIP 的 IMGI，另一块留给下一帧。先关 VF 并等 TG 空闲，再停止传感器。
- 每次打开设备时核对机型、传感器、任务哈希及 IOVA 所属的域。CQ 模板只有偏移，运行时填入实际地址。TDR 每帧三块，每块 34 字。逐块检查完成状态和整帧边界，复位并确认空闲后释放映射。
- DIP 完成黑电平、白平衡、去马赛克、色彩矩阵、伽马、降噪及 YUV 输出。YNR 链接 SLK2。IGGM 和第三个 GGM 按原厂管理器的旁路方式配置，保留第一个 GGM 的曲线。格式寄存器保留原厂正常路径的两个精度位。IMG3O 的像素直接复制给视频队列。reference 下的 CPU 参考程序不进入驱动包或镜像。
- GC08A3 使用 0x0101 的水平翻转，HI846 使用 0x000e 高字节的双轴翻转。分别使用 GRBG、RGGB。传感器开启后读回方向，GC08A3 的变更在帧边界生效。
- 原厂镜头表将 0x08a3 映射到 CN3927AF。后摄按 AF_0000 的 17 个位置在中心区域进行对比度搜索，清晰度持续变化时重新搜索。前摄没有接入后摄的马达。

## 原厂表及限制

传感器固件表和生成任务已随项目打包，常规构建无需 Android 运行环境。以下命令用于复核。V 指向同一版本的 vendor/lib64/mt6789。主机 Python 需要 unicorn、pyelftools。脚本先校验库哈希，在模拟内存中运行原厂参数转换和分块函数。

```sh
python3 scripts/image/camera-tuning.py "$V" | cmp - packaging/camera/tuning.json
python3 scripts/image/camera-p2.py "$V" | cmp - packaging/camera/p2.json
python3 drivers/yun_camera/check-tpipe.py "$V/libdpframework.so"
python3 drivers/yun_camera/make-jobs.py "$V"
git diff -- packaging/camera
```

make-jobs.py 重新生成两个任务。修改任何表或模板后，复核 worker.py 和 check-p2.py 的固定哈希。调整模板时必须同时核对模块开关、TDR 表、DMA 跨度和前后摄 Bayer 相位。

目前使用原厂预览记录。Linux 端按采样统计选择曝光表、在相邻白平衡记录间插值并控制对焦。曝光每帧最多移动一个档位。快门、模拟增益和数字增益均取自原厂 50 Hz 曝光表。数字增益从 Q10 转为 DIP DGN 的 Q12 格式，延迟两帧匹配传感器。色彩矩阵和降噪使用固定记录。尚未移植 Android 的完整动态场景选择、每台设备的 OTP 补偿和多帧处理。暗光表现和颜色可能与原系统有差异。
