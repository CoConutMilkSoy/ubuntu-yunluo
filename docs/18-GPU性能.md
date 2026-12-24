# GPU 调频性能排查与修复

## 结论

v19 及之前，Linux 时钟框架报告的 GPU 频率虽然能在 390–1003 MHz 间变化，但 TOPCK 物理寄存器没有把 GPU 接到 MFGPLL。`CLK_CFG_4`（偏移 `0x50`）的 bit18 `mfg_pll_sel` 始终为 0，GPU 核心实际一直使用 364 MHz 的 `mfg_ref`。这使 Panfrost 的软件频率、调频状态和 `gpu_monitor.sh` 看起来正常，实际算力却固定在约 36% 的最高频率。

根因位于 `mainline/ubuntu/clk-mt6789.c` 使用的通用 MTK mux rate notifier：MFGPLL 调频前 mux 会停到参考时钟，调频结束后通用回调恢复的父索引可能已经是被停靠后的 0，导致硬件永久停在 `mfg_ref`。v19 临时探测只把物理 bit18 置位后，相同着色器负载的耗时立即随频率线性下降。

## v20 修复

`mt6789_mfg_rate_notify()` 保留调频前停靠到参考时钟的流程；在最后一次后置或中止通知中固定恢复到父分支 1，即 MFGPLL。实机验证 `CLK_CFG_4` 从修复前的 `0x81020000` 变为 `0x81060000`，自动调频和逐档扫描后 bit18 均保持为 1。

`mainline/tests/gpu-sweep.py` 现在同时检查：

- CCF 与调试时钟读数命中 38 档表中的目标频率；
- TOPCK 物理寄存器 bit18 选中 MFGPLL；
- VGPU AVS 电压在 575–725 mV、VSRAM 保持 750 mV。

## 实测

Panfrost 重负载每帧耗时与硬件 cycle counter 推算的实际频率：

| 请求频率 | 修复前每帧 | 修复后每帧 | 修复后实测频率 |
| ---: | ---: | ---: | ---: |
| 390 MHz | 约 68 ms | 63.0 ms | 388.6 MHz |
| 648 MHz | 约 68 ms | 38.1 ms | 642.3 MHz |
| 880 MHz | 约 68 ms | 28.1 ms | 869.9 MHz |
| 1003 MHz | 约 68 ms | 24.7 ms | 991.8 MHz |

同一 1.5 秒离屏 EGL/GLES2 读回测试从 97 帧提升到 239 帧。`simple_ondemand` 在 50 ms 周期内按任务槽忙碌占比选频，重负载可自动到达 1003 MHz，空闲回落到低档。温度保护仍按 250 ms 周期缓存 13 路温区和电池温度，异常时限制升频。

GNOME Shell 使用 `/dev/dri/card0` 与 `/dev/dri/renderD128`，Mesa `libgallium` 为 Panfrost G57 MC2 渲染器，没有 llvmpipe 软件渲染线程。`gpu_monitor.sh` 实测能读取 GPU 忙碌时间、当前频率和两路 GPU 温度。

## 注意事项

- L83 正常生产分段的原厂工作表本身就是 38 档，最高为 1003 MHz。原厂签名表虽有 1100 MHz 条目，但 `MT6789_SEGMENT` 的 `segment_upbound=7` 会从 1003 MHz 开始向下取 38 档，当前表未漏档。
- `simple_ondemand` 衡量的是 GPU job 活跃时间占比，不是着色器流水线利用率。低占空比短任务会留在较低频点，这是该 governor 的功耗策略，不等同于本次已修复的物理 mux 故障。
- 不要读取 `/sys/kernel/debug/clk/clk_summary` 做诊断，该机实测会触发时钟锁阻塞并重启。使用各时钟目录下的 `clk_rate`、`clk_parent` 和 regmap `registers` 定向读取。
