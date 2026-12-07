#!/usr/bin/env bash
# Installs or updates inkyFrame on a Raspberry Pi (Raspberry Pi OS Bookworm or later) with an Inky Impression 13.3.
#
#   sudo ./pi/install.sh                 from a copy of this repository on the Pi
#   sudo ./pi/install.sh --forget-wifi   the same, then removes every saved Wi-Fi network and turns Wi-Fi off,
#                                        so the frame is on no network from then on (this ends an SSH session
#                                        that came in over Wi-Fi)
#
# The install itself needs the internet once, for the packages.
set -euo pipefail

forget_wifi=no
for arg in "$@"; do
    case "$arg" in
        --forget-wifi) forget_wifi=yes ;;
        *) echo "unknown option: $arg" >&2; exit 2 ;;
    esac
done
if [ "$(id -u)" -ne 0 ]; then
    echo "run it with sudo" >&2
    exit 1
fi
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

echo "== packages"
apt-get update -q
apt-get install -y -q python3-venv python3-pip python3-numpy python3-pil python3-cryptography \
    bluez network-manager dnsmasq-base rfkill

echo "== program"
install -d /opt/inkyframe /var/lib/inkyframe
rm -rf /opt/inkyframe/inkyframe
cp -r "$here/inkyframe" /opt/inkyframe/inkyframe
find /opt/inkyframe/inkyframe -name __pycache__ -prune -exec rm -rf {} +
if [ ! -x /opt/inkyframe/venv/bin/python ]; then
    # numpy, Pillow and cryptography come from apt: building them on a Pi Zero takes an hour
    python3 -m venv --system-site-packages /opt/inkyframe/venv
fi
/opt/inkyframe/venv/bin/pip install -q --upgrade "inky>=2.1" "bless>=0.2.6" aiohttp
cat > /usr/local/bin/inkyframe <<'WRAP'
#!/bin/sh
cd /opt/inkyframe && exec /opt/inkyframe/venv/bin/python -m inkyframe --data /var/lib/inkyframe "$@"
WRAP
chmod 755 /usr/local/bin/inkyframe

echo "== panel (SPI)"
reboot_needed=no
if command -v raspi-config >/dev/null; then
    raspi-config nonint do_spi 0
fi
config=/boot/firmware/config.txt
[ -f "$config" ] || config=/boot/config.txt
if [ -f "$config" ] && ! grep -q '^dtoverlay=spi0-0cs' "$config"; then
    # the 13.3 has two chip selects that the library drives itself
    echo 'dtoverlay=spi0-0cs' >> "$config"
    reboot_needed=yes
fi

echo "== Bluetooth"
rfkill unblock bluetooth || true
systemctl enable --now bluetooth

echo "== service"
install -m 644 "$here/inkyframe.service" /etc/systemd/system/inkyframe.service
systemctl daemon-reload
systemctl enable inkyframe
if [ "$reboot_needed" = no ]; then
    systemctl restart inkyframe
fi

if [ "$forget_wifi" = yes ]; then
    echo "== forgetting Wi-Fi networks"
    nmcli -t -f NAME,TYPE connection show | while IFS=: read -r name type; do
        if [ "$type" = 802-11-wireless ]; then
            echo "   $name"
            nmcli connection delete "$name" || true
        fi
    done
    echo "Wi-Fi goes off in 5 seconds."
    if [ "$reboot_needed" = yes ]; then
        (sleep 5; nmcli radio wifi off; reboot) &
    else
        (sleep 5; nmcli radio wifi off) &
    fi
    echo "Done. The frame is on no network now."
elif [ "$reboot_needed" = yes ]; then
    echo "Done. Reboot once so the panel's SPI setting takes effect:  sudo reboot"
else
    echo "Done. Logs:  journalctl -u inkyframe -f"
fi
