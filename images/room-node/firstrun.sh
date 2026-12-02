#!/bin/bash
# thoth golden-image first boot: runs once via systemd.run kernel arg.
# Installs the BLE WiFi provisioning shim + deferred thoth installer.
exec >/dev/tty1 2>&1 || true
set -x

BOOT=/boot/firmware
PAYLOAD="$BOOT/thoth-prov"
DST=/opt/thoth-prov

mkdir -p "$DST"
cp -a "$PAYLOAD/." "$DST/"

# Provisioning GATT service — pure python, vendored dbus_next
cat > /etc/systemd/system/thoth-prov.service <<'EOF'
[Unit]
Description=thoth BLE provisioning (thoth-setup)
After=bluetooth.service
Wants=bluetooth.service
ConditionPathExists=!/etc/thoth-installed

[Service]
Type=simple
Environment=PYTHONPATH=/opt/thoth-prov
ExecStart=/usr/bin/python3 /opt/thoth-prov/prov.py
Restart=always
RestartSec=3

[Install]
WantedBy=multi-user.target
EOF

# Deferred full installer — runs once internet is reachable
# (after BLE-provisioned WiFi or Ethernet comes up)
cat > /etc/systemd/system/thoth-install.service <<'EOF'
[Unit]
Description=thoth one-time installer
ConditionPathExists=!/etc/thoth-installed

[Service]
Type=oneshot
ExecStart=/opt/thoth-prov/install.sh
RemainAfterExit=yes

[Install]
WantedBy=multi-user.target
EOF

systemctl daemon-reload
systemctl enable thoth-prov.service thoth-install.service
systemctl start thoth-prov.service thoth-install.service || true
