# 固定源码依赖

MediaTek connectivity，分支 `vic`：

- `xiaomi-mt6789-devs/kernel_mediatek-modules_connectivity_common` — `33ce60bbeef3c047fcd581279142160f8833d289`
- `xiaomi-mt6789-devs/kernel_mediatek-modules_connectivity_bt_mt66xx` — `3779febdf2d9b6da8007589c014ab714ed200513`
- `xiaomi-mt6789-devs/kernel_mediatek-modules_connectivity_wlan_adaptor` — `9d6687e226868a6e4fdf5aea396b240ddbaf572a`
- `xiaomi-mt6789-devs/kernel_mediatek-modules_connectivity_wlan_core_gen4m` — `d9ebd8015bffce87b345dc1c4858ab25c79178c0`

GNOME Control Center patch targets Ubuntu `1:50.3-0ubuntu0.3`; patched package `1:50.3-0ubuntu0.3+yunluo2`。

GNOME 相机基于 Ubuntu `gnome-snapshot 50.0-0ubuntu1`，定制版本为 `50.0-0ubuntu1+yunluo1`。源码、补丁和重建说明见 [mainline/camera/snapshot](../mainline/camera/snapshot/)。持久版从 `runtime/snapshot` 加载相机与 Ubuntu 26.04 的 ARM64 依赖，摘要见 `runtime/SHA256SUMS`。

内核：damnms/kernel_xiaomi-yunluo，基线 d92da041e3ad。kernel/ 下外部仓库及工具链不入库。
