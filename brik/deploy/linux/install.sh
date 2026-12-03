#!/usr/bin/env bash
# Installs BrikServer and the zone service inside a container or VM.
# Usage (as root): ./install.sh <path to BrikServer> [zone name] [path to zone scripts]
set -euo pipefail

binary="${1:?path to BrikServer}"
zone="${2:-}"
scripts="${3:-}"
here="$(cd "$(dirname "$0")" && pwd)"

id brik >/dev/null 2>&1 || useradd --system --no-create-home --shell /usr/sbin/nologin brik
install -D -m 0755 "$binary" /opt/brik/BrikServer
install -D -m 0644 "$here/brik-zone@.service" /etc/systemd/system/brik-zone@.service
mkdir -p /etc/brik
systemctl daemon-reload

if [[ -n "$zone" ]]; then
  mkdir -p "/srv/brik/$zone"
  if [[ -n "$scripts" ]]; then cp -r "$scripts" "/srv/brik/$zone/game"; fi
  chown -R brik:brik "/srv/brik/$zone"
  [[ -f "/etc/brik/$zone.env" ]] || install -m 0644 "$here/zone.env.example" "/etc/brik/$zone.env"
  systemctl enable --now "brik-zone@$zone"
  echo "Zone $zone running: journalctl -u brik-zone@$zone -f"
fi
