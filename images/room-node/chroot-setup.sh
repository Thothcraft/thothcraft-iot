#!/bin/bash
# Runs INSIDE the raspios arm64 chroot to pre-install thoth so the golden
# image advertises thoth-setup BLE provisioning on first real boot.
set -euxo pipefail
export DEBIAN_FRONTEND=noninteractive

apt-get update -qq
apt-get install -y -qq git ca-certificates sudo

# User: gad / password (matches the existing room1 convention)
id gad >/dev/null 2>&1 || useradd -m -s /bin/bash gad
echo 'gad:password' | chpasswd
getent group spi >/dev/null || groupadd -f spi
usermod -aG sudo,dialout,video,render,gpio,bluetooth,netdev,i2c,spi gad 2>/dev/null || true

# thoth checkout (owned by gad so first-boot.sh picks SERVICE_USER=gad)
sudo -u gad sh -c "git clone --depth 1 --filter=blob:none --sparse https://github.com/Thothcraft/thothcraft-iot.git /home/gad/thothcraft-iot && git -C /home/gad/thothcraft-iot sparse-checkout set firmware/room-node" \
    || sudo -u gad git -C /home/gad/thothcraft-iot pull --ff-only
sudo -u gad ln -sfn /home/gad/thothcraft-iot/firmware/room-node /home/gad/thoth

# Patch the two runtime-only systemctl calls (no systemd in chroot)
sed -i \
    -e 's/^systemctl daemon-reload$/systemctl daemon-reload || true/' \
    -e 's/^systemctl restart avahi-daemon ssh bluetooth thoth.service$/systemctl restart avahi-daemon ssh bluetooth thoth.service || true/' \
    /home/gad/thoth/setup/first-boot.sh

cd /home/gad/thoth
# Golden image ships the sense profile — inference lives on the edge
# brain; sense skips torch/whisper-stt/occupancy model seeding.
SUDO_USER=gad THOTH_PROFILE=sense bash setup/first-boot.sh

apt-get clean
rm -rf /var/lib/apt/lists/* /tmp/* /root/.cache /home/gad/.cache/pip || true
echo "=== chroot setup complete ==="
