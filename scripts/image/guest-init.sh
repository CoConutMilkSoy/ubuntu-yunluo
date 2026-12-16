#!/busybox sh
# PID 1 in the offline QEMU guest only.
export PATH=/bin:/sbin:/usr/bin:/usr/sbin HOME=/root LC_ALL=C DEBIAN_FRONTEND=noninteractive
/busybox --install -s /bin
/busybox mount -t devtmpfs devtmpfs /dev
exec >/dev/console 2>&1 </dev/null
finish() {
 sync
 echo "YUN-BASE-EXIT=$1"
 poweroff -f
 while :; do sleep 5; done
}
trap 'finish 1' EXIT
set -ex
mount -t proc proc /proc
mount -t sysfs sysfs /sys
grep -qw yunluo_base_builder=1 /proc/cmdline
for i in $(seq 1 30); do [ -b /dev/vdc ] && break; sleep 1; done
for dev in /dev/vda /dev/vdb /dev/vdc; do
 case "$(cat /sys/class/block/${dev##*/}/serial)" in
   yun-system) system=$dev;;
   yun-pool) pool=$dev;;
   yun-export) output=$dev;;
   *) exit 1;;
 esac
done
set -u
mount -t ext4 "$system" /system
mount -t ext4 "$output" /export
mkdir -p /system/pool /dev/pts /dev/shm
mount -t devpts devpts /dev/pts
mount -t tmpfs tmpfs /dev/shm
mount -t ext4 -o ro "$pool" /system/pool
mount --bind /dev /system/dev
mount --bind /dev/pts /system/dev/pts
mount --bind /dev/shm /system/dev/shm
mount -t proc proc /system/proc
mount -t sysfs sysfs /system/sys
mount -t tmpfs tmpfs /system/run
mount -t tmpfs tmpfs /system/tmp
chroot /system /bin/bash /pool/guest-install.sh
for d in tmp run sys proc dev/shm dev/pts dev pool; do umount "/system/$d"; done
chroot /system /usr/bin/tar --numeric-owner --xattrs --xattrs-include='*' --acls --one-file-system --exclude='./dev/*' -cpf - -C / . >/export/base.tar
sync
umount /export
umount /system
trap - EXIT
finish 0
