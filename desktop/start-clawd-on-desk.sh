#!/usr/bin/env bash
set -Eeuo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TARGET_DIR="${1:-${CLAWD_ON_DESK_DIR:-}}"
if [[ -z "$TARGET_DIR" ]]; then
  TARGET_DIR="$ROOT_DIR/../clawd-on-desk"
fi
if [[ ! -d "$TARGET_DIR" ]]; then
  echo "Error: Clawd on Desk directory not found: $TARGET_DIR" >&2
  exit 1
fi
TARGET_DIR="$(cd "$TARGET_DIR" && pwd)"

[[ -f "$TARGET_DIR/package.json" ]] || { echo "Error: package.json not found in $TARGET_DIR" >&2; exit 1; }

if [[ -x "${CLAWD_ESP32_PYTHON:-}" ]]; then
  PYTHON_PATH="$CLAWD_ESP32_PYTHON"
elif [[ -x "$ROOT_DIR/.desktop-venv/bin/python" ]]; then
  PYTHON_PATH="$ROOT_DIR/.desktop-venv/bin/python"
elif [[ -x "$ROOT_DIR/../clawd-esp32/.venv/bin/python" ]]; then
  PYTHON_PATH="$ROOT_DIR/../clawd-esp32/.venv/bin/python"
else
  PYTHON_PATH="$(command -v python3)"
fi

export CLAWD_ESP32_PYTHON="$PYTHON_PATH"
export CLAWD_ESP32_TRANSPORT="${CLAWD_ESP32_TRANSPORT:-auto}"
export CLAWD_ESP32_SERIAL="${CLAWD_ESP32_SERIAL:-auto}"
export CLAWD_ESP32_HOST="${CLAWD_ESP32_HOST:-}"
export CLAWD_ESP32_PORT="${CLAWD_ESP32_PORT:-23335}"
export CLAWD_ESP32_BAUD="${CLAWD_ESP32_BAUD:-8000000}"
export CLAWD_ESP32_FRAME_INTERVAL_MS="${CLAWD_ESP32_FRAME_INTERVAL_MS:-16}"

printf 'Starting Clawd on Desk with ESP32 mirror\n'
printf '  source:    %s\n' "$TARGET_DIR"
printf '  transport: %s\n' "$CLAWD_ESP32_TRANSPORT"
printf '  usb:       %s\n' "$CLAWD_ESP32_SERIAL"
printf '  wlan:      %s:%s\n' "${CLAWD_ESP32_HOST:-disabled}" "$CLAWD_ESP32_PORT"
printf '  python:    %s\n' "$CLAWD_ESP32_PYTHON"

cd "$TARGET_DIR"
exec npm start
