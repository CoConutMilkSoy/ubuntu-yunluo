# 屏幕、触摸和 GPU 基线

用户确认修复版屏幕终端可用。DSI 1200×2000，使用约 60 Hz 模式；触摸 NT36523，应用层反转两轴。yunluo-console.service 已启用。冷启动复验另行记录。

GPU：out/noble-min/.config 未启用 CONFIG_DRM_PANFROST；当前 5.10 源码的 panfrost_drv.c 未匹配 arm,mali-valhall。厂商模块 mali_kbase_mt6789 版本 r32p1-01eac0，UK 11.31。scripts/gpu_audit.py 基于 vendor_dlkm 和启动镜像模块检查了 19 个新增模块的 1201 项符号引用，静态检查无未解析或版本失配，见 logs/gpu-audit.log。尚未加载。验收需在 Ubuntu 运行硬件渲染并核对渲染器与输出，排除软件回退。

## 2026-12-16 02:08 厂商驱动在线验证

19 个模块之外补入 mcupm.ko 与 fhctl.ko，共 21 个模块。补齐后 1316 项符号引用静态检查通过。mcupm 报告保留内存资源告警后 IPI ready；加载 fhctl 后 gpufreq、GED、mali 均绑定。真实 /dev/mali0，gpuinfo 为 Mali-G57 2 cores r0p1 0x9093，KBase r32p1-01eac0 (JM)。GED 的 core mask table 报错在本地源码 ged_gpufreq_v2.c 中返回 GED_OK，不代表动态核心调整已验证。runtime_status 显示 unsupported。日志 logs/gpu-bind.txt。

没有 /dev/dri/renderD*，尚未验证硬件渲染。当前 21 个模块只临时加载，未配置自动加载。后续 Panfrost 测试与厂商 KBase 隔离，禁止同时接管 GPU。Linux v6.12 panfrost_gpu.c 已有 G57 0x9003 型号条目，需核对 ID 掩码、GPU 电源、时钟与 MMU 接口。

5.10 panfrost_model_cmp 使用 0xf00f 掩码，0x9093 对应 v6.12 的 0x9003 G57。已运行 scripts/build_pan_base.sh 构建 5.10 原版外部模块 gpu-sched.ko 和 panfrost.ko。当前产物只验证工具链与模块依赖，未回移植 G57，不能直接绑定。厂商 GPU 节点缺少上游所需的直接时钟资源，时钟、电源交由 gpufreq。下一步分析 MT6789 平台接口与上游驱动的差异。

## 2026-12-16 G57 适配与终端渲染原型

- scripts/g57_model.py 从本地 5.10 源码生成 patches/panfrost-g57-model.diff。补齐 0x9001 / 0x9003 型号及相关标志，按 mediatek,mali 选择大写 IRQ 名。scripts/build_pan_g57.sh 生成独立候选模块。gpu-sched.ko 71 项及 panfrost.ko 186 项符号 CRC 匹配。尚未移植具体勘误处理、平台供电与时钟逻辑，未绑定平板。
- display/gles/render.c 批量绘制字形和键帽；backend.py 将有变化的行读回原 DRM 缓冲。此路径含 CPU 拷贝，不等于 DMA-BUF 零拷贝。正常模式要求渲染器同时包含 Panfrost 和 G57，测试模式允许软件渲染。display/gles/console-gles.py 是候选，未部署。
- 主机测试：gcc -fPIC -shared -Wall -Wextra -Werror -O2 display/gles/render.c -o out/libyun-test.so -lEGL -lGLESv2；python3 display/gles/build.py；LIBGL_ALWAYS_SOFTWARE=1 python3 display/gles/check.py。llvmpipe 下比较原终端键盘和三行测试文本，RGB 通道差异为 0。主机动态库为 x86_64，不可直接用于平板。
- 平板实测仅 card0 和厂商 /dev/mali0，暂无 renderD 节点，未安装 EGL/GLES/GBM/Mesa DRI。现用终端保持不变。验收需要：Panfrost 驱动绑定、真实 G57 上下文及帧结果、终端硬件绘制与登录触摸、重启复测；Wayland 另验 GBM/PRIME 与合成器。

## 2026-12-16 02:29 Panfrost 首次实机渲染

21 个厂商模块中 KBase 正常卸载，保留其余平台依赖。临时加载 out/panfrost-mt6789 的 gpu-sched.ko 与 panfrost.ko，GPU 绑定到 panfrost，出现 card1 及 renderD128。Mesa 25.2.8 的 GBM、Surfaceless 均报告 Mali-G57 (Panfrost)，无 X11/Wayland 会话，eglinfo 全平台查询返回 2。ARM64 libyun.so 禁止软件回退的离屏键盘和文字测试返回 0，RGB 各通道与参考帧一致。证据 logs/pan-first-bind.log、logs/pan-egl.log、logs/pan-first-frame.log。当前屏幕终端仍为 CPU 版本。实验驱动绑定期间持有厂商供电引用；未验证休眠、长期功耗或开机持久化。

## 02:40 PRIME 零拷贝压力测试

平板 Mesa 25.2.8，GL_RENDERER Mali-G57 (Panfrost)。创建 1200x2000 XRGB8888 dumb buffers，导出 GEM handle 为 DMA-BUF FD，经 EGL_EXT_image_dma_buf_import 导入 GLES FBO；两缓冲 DRM_MODE_PAGE_FLIP 交替扫描输出。动画不调用 glReadPixels，不执行 CPU 全屏拷贝。真机跑满 60 秒，所有安全采样正常；Panfrost 新增 GPU scheduler timeout=0。完成 992 次 KMS flips（不含初始 modeset），约 16.5 次显示提交/秒。应用侧 FPS / p95：三档分别 27.82/48.3ms、14.37/111.6ms、7.43/258.2ms。温度峰值 SoC 39.294°C、GPU 39.447°C、电池 28°C。GPU 终端自动恢复并 active。原始记录 logs/neon-prime.log。

与 02:34 旧 CPU-copy 测试相比应用侧 +19.4%、+0.8%、+21.0%；消除了应用层整帧回读，但新测试额外等待翻页事件，两轮计时口径不同，但提交帧率仍低于 60Hz，且压力日志有帧延迟毛刺。未证明 GNOME 性能或可持续刷新率。当前 shader 动画已通过 EGL GLES 着色器硬件渲染并 PRIME 分享屏幕缓冲区，满足后续 Weston/GNOME 图形基础的验收；GPU 系统任务的标记状态待主人确认是否勾选。
