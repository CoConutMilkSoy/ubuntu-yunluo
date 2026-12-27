# Redmi Pad 的 GNOME 相机

基于 GNOME Snapshot 50.0 和 Aperture 0.12.0，按 GPL-3.0-or-later 发布。补丁仅针对 Redmi Pad 的 GC08A3 和 HI846 启用板级方向校正。后摄通过 redmiaiq 的本地套接字提交对焦区域。使用和复核方法见 [redmiaiq](../../../docs/19-redmiaiq.md)。

## 重建 ARM64 软件包

普通内核构建使用 `runtime/snapshot` 中已校验的包。修改相机时，可在 Ubuntu 26.04 ARM64 上使用 Rust 1.93、Cargo、Python 3.12 以上版本、curl、patch、xz-utils、binutils、dpkg-dev 以及 Ubuntu 的 Snapshot 构建依赖重新构建。若已配置源码仓库，可用 `sudo apt build-dep gnome-snapshot` 安装后者。交叉编译还要指定 AArch64 的 Rust 标准库、链接器、pkg-config sysroot 和 `STRIP`。

```sh
mainline/camera/snapshot/build.sh
dpkg-deb -I build/mainline/snapshot/dist/gnome-snapshot_50.0-0ubuntu1+yunluo1_arm64.deb
```

脚本核对 Ubuntu 上游源码包、Debian 补丁包和原始 ARM64 二进制包的 SHA-256。Ubuntu 源码包为平台筛选掉的依赖保留了空文件，`vendor.py` 按原始 `Cargo.lock` 恢复 `serde_json`、`itoa` 和 `zmij`，校验下载内容后在本地离线编译。重建包保留 Ubuntu 的资源、翻译、桌面入口和版权声明，并附带新增依赖的 MIT 许可。

发布新版本时更新 `build.sh`、`mainline/install/snapshot`、`mainline/tests/installed.py` 中的版本号，替换 `runtime/snapshot` 内的软件包，同步 `runtime/SHA256SUMS` 后执行 `./build.sh ubuntu-install`。构建会对基础系统执行离线安装和二次启动校验。

## 验收

- 在有近景和远景的环境中，对两处细节分别点按。检查对焦提示并通过控制接口读取焦位。点击黑边、切换到前摄时不应产生后摄请求。
- 切换四个显示方向，使用有文字或其他不对称图案的物体对照预览与成片。正常横屏尺寸为 1632×1224，竖屏为 1224×1632。翻转后的照片像素本身应保持正确方向。
- 开始录像后转动屏幕，录像分辨率应保持不变。停止后预览跟随最新方向。
