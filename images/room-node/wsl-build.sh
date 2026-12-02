#!/bin/bash
# WSL-side golden image build: pristine raspios-lite + thoth pre-installed
# via qemu-arm64 chroot. Runs as root inside Ubuntu-24.04.
set -euxo pipefail
export DEBIAN_FRONTEND=noninteractive

WORK=/var/tmp/thoth-img
SRC=/mnt/c/Users/ggad/Desktop/thothcraft/_rpi
mkdir -p "$WORK"

apt-get update -qq
apt-get install -y -qq qemu-user-static binfmt-support mount util-linux \
    parted e2fsprogs xz-utils gzip curl ca-certificates >/dev/null

# Pristine image (the Windows-side .img was touched by pyfatfs experiments)
if [ ! -f "$WORK/raspios-lite.img" ]; then
    xz -dc "$SRC/raspios-lite.img.xz" > "$WORK/raspios-lite.img"
fi
IMG="$WORK/raspios-lite.img"

# Grow for the thoth venv (+2.5 GB)
if [ "$(stat -c%s "$IMG")" -lt 5200000000 ]; then
    dd if=/dev/zero bs=1M count=2560 status=none >> "$IMG"
fi

modprobe loop || true
LOOP=$(losetup -fP --show "$IMG")
echo "loop: $LOOP"
cleanup() {
    umount -R /mnt/imgroot 2>/dev/null || true
    losetup -d "$LOOP" 2>/dev/null || true
}
trap cleanup EXIT

parted -s "$IMG" resizepart 2 100% || true
e2fsck -fy "${LOOP}p2" || true
resize2fs "${LOOP}p2"

mkdir -p /mnt/imgroot
mount "${LOOP}p2" /mnt/imgroot
mkdir -p /mnt/imgroot/boot/firmware
mount "${LOOP}p1" /mnt/imgroot/boot/firmware

# binfmt for arm64 chroot
mount -t binfmt_misc binfmt_misc /proc/sys/fs/binfmt_misc 2>/dev/null || true
update-binfmts --enable qemu-aarch64 2>/dev/null || \
    echo ':qemu-aarch64:M::\x7fELF\x02\x01\x01\x00\x00\x00\x00\x00\x00\x00\x00\x00\x02\x00\xb7\x00:\xff\xff\xff\xff\xff\xff\xff\x00\xff\xff\xff\xff\xff\xff\xff\xff\xfe\xff\xff\xff:/usr/bin/qemu-aarch64-static:OCF' \
    > /proc/sys/fs/binfmt_misc/register || true
cp /usr/bin/qemu-aarch64-static /mnt/imgroot/usr/bin/

for d in dev dev/pts proc sys; do mount --bind "/$d" "/mnt/imgroot/$d" || true; done
cp /etc/resolv.conf /mnt/imgroot/etc/resolv.conf || true

cp "$SRC/chroot-setup.sh" /mnt/imgroot/root/chroot-setup.sh
chmod +x /mnt/imgroot/root/chroot-setup.sh
SUDO_USER=gad chroot /mnt/imgroot /bin/bash /root/chroot-setup.sh 2>&1 | tee "$SRC/chroot-log.txt"

# first-real-boot hostname oneshot (hostnamectl can't run in chroot)
echo thoth > /mnt/imgroot/etc/hostname
grep -q '127.0.1.1' /mnt/imgroot/etc/hosts || printf '127.0.1.1\tthoth\n' >> /mnt/imgroot/etc/hosts
cat > /mnt/imgroot/etc/systemd/system/thoth-hostname.service <<'EOF'
[Unit]
Description=Assign thoth-<name> hostname
Before=avahi-daemon.service
ConditionPathExists=!/etc/thoth-hostname-done
[Service]
Type=oneshot
ExecStart=/bin/bash /home/gad/thoth/setup/device-hostname.sh
ExecStartPost=/bin/touch /etc/thoth-hostname-done
[Install]
WantedBy=multi-user.target
EOF
mkdir -p /mnt/imgroot/etc/systemd/system/multi-user.target.wants
ln -sf ../thoth-hostname.service \
    /mnt/imgroot/etc/systemd/system/multi-user.target.wants/thoth-hostname.service

umount -R /mnt/imgroot
e2fsck -fy "${LOOP}p2" || true
sync

cp "$IMG" "$SRC/thoth-rpi5.img"
echo "=== done: $SRC/thoth-rpi5.img ==="
