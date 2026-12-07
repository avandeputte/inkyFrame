#!/usr/bin/env bash
# Installs or updates inkyFrame on a Raspberry Pi (Raspberry Pi OS Bookworm or later) with an Inky Impression 13.3.
#
#   curl -fsSL https://raw.githubusercontent.com/avandeputte/inkyFrame/main/pi/install.sh | sudo bash
#   curl -fsSL https://raw.githubusercontent.com/avandeputte/inkyFrame/main/pi/install.sh | sudo bash -s -- --forget-wifi
#
# --forget-wifi removes every saved Wi-Fi network at the end and turns Wi-Fi off, so the frame is on no network
# from then on (this ends an SSH session that came in over Wi-Fi).
#
# Run from a copy of the repository (sudo ./pi/install.sh) it installs that copy; piped from curl it downloads the
# program first. INKYFRAME_REF=<branch or tag> picks what to download (default main).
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
here=""
if [ -n "${BASH_SOURCE[0]:-}" ] && [ -d "$(dirname "${BASH_SOURCE[0]}")/inkyframe" ]; then
    here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
else
    ref="${INKYFRAME_REF:-main}"
    echo "== downloading inkyFrame ($ref)"
    scratch="$(mktemp -d)"
    trap 'rm -rf "$scratch"' EXIT
    curl -fsSL "https://codeload.github.com/avandeputte/inkyFrame/tar.gz/$ref" | tar -xz -C "$scratch" --strip-components=1
    here="$scratch/pi"
    [ -d "$here/inkyframe" ] || { echo "the download has no pi/inkyframe" >&2; exit 1; }
fi

echo "== packages"
apt-get update -q </dev/null
apt-get install -y -q python3-venv python3-pip python3-numpy python3-pil python3-cryptography \
    bluez network-manager dnsmasq-base rfkill </dev/null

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
    raspi-config nonint do_spi 0 </dev/null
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
