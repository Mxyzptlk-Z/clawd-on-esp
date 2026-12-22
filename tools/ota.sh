#!/usr/bin/env bash
set -Eeuo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${BUILD_DIR:-$ROOT_DIR/build/arduino}"
HOST="${1:-${CLAWD_HOST:-}}"
PORT="${PORT:-80}"
USER="${CLAWD_OTA_USER:-admin}"
PASSWORD="${CLAWD_OTA_PASSWORD:-clawd-ota}"
FIRMWARE="${FIRMWARE:-$BUILD_DIR/clawd_esp32.ino.bin}"

if [[ -z "$HOST" ]]; then
  printf 'Usage: %s <device-ip-or-hostname>\n' "$0" >&2
  exit 2
fi
if [[ ! -f "$FIRMWARE" ]]; then
  printf 'Missing %s. Run tools/build.sh first.\n' "$FIRMWARE" >&2
  exit 1
fi

URL="http://${HOST}:${PORT}/update"
printf 'Uploading %s to %s\n' "$FIRMWARE" "$URL"
curl --fail-with-body --silent --show-error \
  --user "$USER:$PASSWORD" \
  --form "firmware=@$FIRMWARE;type=application/octet-stream" \
  "$URL"
printf '\nOTA upload accepted. The device will reboot into the new firmware.\n'
