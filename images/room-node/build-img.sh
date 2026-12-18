#!/bin/bash
# Runs inside the arm64v8/debian container (privileged) to turn the stock
# raspios-lite img into a thoth golden image with the daemon pre-installed.
set -euxo pipefail
export DEBIAN_FRONTEND=noninteractive

apt-get update -qq
apt-get install -y -qq --no-install-recommends \
    mount util-linux parted e2fsprogs qemu-user-static \
    ca-certificates git rsync file

IMG=/work/raspios-lite.img

# Grow the image so rootfs has room for the thoth venv (+ ~2.5 GB)
if [ "$(stat -c%s "$IMG")" -lt 4500000000 ]; then
    dd if=/dev/zero bs=1M count=2560 status=progress >> "$IMG"
fi

LOOP=$(losetup -fP --show "$IMG")
# docker containers have no udev: losetup -P registers the partitions in
# sysfs but /dev/loopNpM nodes are never created — mknod them from sysfs.
for p in 1 2; do
    node="${LOOP}p${p}"
    sys="/sys/block/$(basename "$LOOP")/$(basename "$LOOP")p${p}"
    if [ ! -b "$node" ] && [ -d "$sys" ]; then
        majmin="$(cat "$sys/dev")"
        mknod "$node" b "${majmin%%:*}" "${majmin##*:}"
    fi
done
trap 'umount -R /mnt/imgroot 2>/dev/null || true; losetup -d $LOOP 2>/dev/null || true' EXIT

# Grow partition 2 to fill the image, then the ext4 fs
parted -s "$IMG" resizepart 2 100% || true
e2fsck -fy "${LOOP}p2" || true
resize2fs "${LOOP}p2" || true

mkdir -p /mnt/imgroot
mount "${LOOP}p2" /mnt/imgroot
mkdir -p /mnt/imgroot/boot/firmware
mount "${LOOP}p1" /mnt/imgroot/boot/firmware || true

# qemu for any stray host-arch assumptions (container is already arm64,
# this is just belt-and-suspenders)
cp /usr/bin/qemu-aarch64-static /mnt/imgroot/usr/bin/ 2>/dev/null || true

for d in dev dev/pts proc sys; do
    mount --bind "/$d" "/mnt/imgroot/$d" || true
done
cp /etc/resolv.conf /mnt/imgroot/etc/resolv.conf 2>/dev/null || true

cp /work/chroot-setup.sh /mnt/imgroot/root/chroot-setup.sh
chmod +x /mnt/imgroot/root/chroot-setup.sh

SUDO_USER=gad chroot /mnt/imgroot /bin/bash /root/chroot-setup.sh 2>&1 | tee /work/chroot-log.txt

# Post-install fixups the runtime steps couldn't do offline:
# hostname file (hostnamectl can't run in chroot) + first-boot marker
echo "thoth" > /mnt/imgroot/etc/hostname
if ! grep -q "127.0.1.1" /mnt/imgroot/etc/hosts; then
    printf '127.0.1.1\tthoth\n' >> /mnt/imgroot/etc/hosts
fi

# Friendly unique name on first real boot (thoth-<name>) via a oneshot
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
ln -sf ../thoth-hostname.service /mnt/imgroot/etc/systemd/system/multi-user.target.wants/thoth-hostname.service

umount -R /mnt/imgroot
e2fsck -fy "${LOOP}p2" || true
sync
echo "=== image build complete ==="
