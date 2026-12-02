#!/bin/bash
# Deferred installer: waits for internet, then runs the thoth installer,
# marks install done (which stops the provisioning shim on next boot).
set -x
exec >/var/log/thoth-install.log 2>&1

# Wait for outbound connectivity (BLE-provisioned WiFi or Ethernet)
for i in $(seq 1 120); do
    if curl -fsS --max-time 5 https://github.com -o /dev/null 2>&1; then
        break
    fi
    sleep 5
done
if ! curl -fsS --max-time 5 https://github.com -o /dev/null 2>&1; then
    echo "no internet after 10 min — retrying on next boot"
    exit 1
fi

apt-get update -qq
apt-get install -y -qq git || true
su - gad -c "git clone --depth 1 https://github.com/Thothcraft/thothNode.git ~/thoth || git -C ~/thoth pull --ff-only" || true
cd /home/gad/thoth && SUDO_USER=gad bash setup/first-boot.sh
bash /home/gad/thoth/setup/device-hostname.sh || true

# Disable the shim + installer on future boots; stop the GATT app now so
# the daemon can own BLE when it needs it.
touch /etc/thoth-installed
systemctl disable thoth-prov.service thoth-install.service || true
systemctl stop thoth-prov.service || true
