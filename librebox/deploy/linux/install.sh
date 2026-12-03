#!/usr/bin/env bash
# Installs LibreboxServer and the zone service inside a container or VM.
# Usage (as root): ./install.sh <path to LibreboxServer> [zone name] [path to zone scripts]
set -euo pipefail

binary="${1:?path to LibreboxServer}"
zone="${2:-}"
scripts="${3:-}"
here="$(cd "$(dirname "$0")" && pwd)"

id librebox >/dev/null 2>&1 || useradd --system --no-create-home --shell /usr/sbin/nologin librebox
install -D -m 0755 "$binary" /opt/librebox/LibreboxServer
install -D -m 0644 "$here/librebox-zone@.service" /etc/systemd/system/librebox-zone@.service
mkdir -p /etc/librebox
systemctl daemon-reload

if [[ -n "$zone" ]]; then
  mkdir -p "/srv/librebox/$zone"
  if [[ -n "$scripts" ]]; then cp -r "$scripts" "/srv/librebox/$zone/game"; fi
  chown -R librebox:librebox "/srv/librebox/$zone"
  [[ -f "/etc/librebox/$zone.env" ]] || install -m 0644 "$here/zone.env.example" "/etc/librebox/$zone.env"
  systemctl enable --now "librebox-zone@$zone"
  echo "Zone $zone running: journalctl -u librebox-zone@$zone -f"
fi
