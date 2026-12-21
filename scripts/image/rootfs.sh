#!/usr/bin/env bash
# Executed in one fakeroot session. No mount, chroot, user emulation or APT.
set -Eeuo pipefail
work=$1; uuid=$2; k=$3
[[ -n ${FAKEROOTKEY:-} && $work == "$OUT"/stage.* && ! -e $work/system ]]
r=$work/system; img=$work/release/rootfs.ext4
[[ ! -e $img && ! -L $img ]]
base=runtime/base/ubuntu-26.04-gnome50-arm64.tar.zst
python3 scripts/image/base.py check
mkdir -m 755 "$r"
tar --zstd --numeric-owner --same-owner --same-permissions --xattrs --xattrs-include='*' -xf "$base" -C "$r"
python3 scripts/image/base.py validate "$r"
bash scripts/image/populate.sh "$work" "$uuid" "$k"
for f in /usr/bin/gnome-shell /usr/sbin/gdm3 /etc/yunluo-installed \
         /usr/lib/modules/"$k"/extra/{yun_motion,snd-soc-mt6366}.ko \
         /usr/lib/modules/"$k"/kernel/drivers/misc/mediatek/sensor/2.0/{core/hf_manager,sensorhub/sensorhub}.ko \
         /usr/share/alsa/ucm2/ucm.conf /usr/share/alsa/ucm2/MediaTek/mt6789-mt6366/{HiFi,Speaker}.conf \
         /usr/local/lib/yunluo/lid.py /etc/systemd/logind.conf.d/70-yunluo-lid.conf \
         /usr/lib/systemd/user/yunluo-lid.service /usr/libexec/iio-sensor-proxy \
         /usr/lib/modules/"$k"/extra/{camera_dip_isp6s,mainaf,yun_camera}.ko /usr/local/lib/yunluo/camera/{job0.bin,job1.bin,worker.py,p2.json,tuning.json} \
         /usr/lib/modules/"$k"/extra/yun_otg.ko /usr/local/lib/yunluo/yun-otg-auto /usr/local/sbin/yun-otg \
         /etc/systemd/system/yun-otg{,-auto}.service /usr/local/share/applications/yun-otg.desktop; do
 debugfs -R "stat $f" "$img" 2>/dev/null |grep 'Type: regular'
done
debugfs -R 'stat /etc/systemd/system/multi-user.target.wants/yun-otg-auto.service' "$img" 2>/dev/null | grep 'Type: symlink'
debugfs -R 'stat /etc/systemd/system/multi-user.target.wants/yunluo-camera.service' "$img" 2>/dev/null | grep 'Type: symlink'
debugfs -R 'stat /etc/systemd/system/multi-user.target.wants/yunluo-motion.service' "$img" 2>/dev/null | grep 'Type: symlink'
debugfs -R 'stat /etc/systemd/user/gnome-session.target.wants/yunluo-lid.service' "$img" 2>/dev/null | grep 'Type: symlink'
