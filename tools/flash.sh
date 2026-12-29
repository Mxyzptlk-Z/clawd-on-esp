#!/usr/bin/env bash
set -Eeuo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${BUILD_DIR:-$ROOT_DIR/build/arduino}"
PORT="${1:-${PORT:-}}"
BAUD="${BAUD:-921600}"
FULL_FLASH="${FULL_FLASH:-0}"

fail() {
  printf 'Error: %s\n' "$*" >&2
  exit 1
}

find_esptool_path() {
  if command -v esptool >/dev/null 2>&1; then
    command -v esptool
    return 0
  fi
  local candidate
  for candidate in \
    "$HOME/Library/Arduino15/packages/esp32/tools/esptool_py"/*/esptool \
    "$HOME/.arduino15/packages/esp32/tools/esptool_py"/*/esptool; do
    if [[ -x "$candidate" ]]; then
      printf '%s\n' "$candidate"
      return 0
    fi
  done
  return 1
}

if [[ -z "$PORT" ]]; then
  shopt -s nullglob
  candidates=(/dev/cu.usbmodem* /dev/cu.usbserial* /dev/cu.SLAB_USBtoUART /dev/ttyACM* /dev/ttyUSB*)
  shopt -u nullglob
  if [[ ${#candidates[@]} -eq 1 ]]; then
    PORT="${candidates[0]}"
  elif [[ ${#candidates[@]} -gt 1 ]]; then
    printf 'Several serial ports were found. Choose one of these\n' >&2
    printf '  %s\n' "${candidates[@]}" >&2
    exit 2
  else
    fail "No ESP32-S3 USB port found. Pass it explicitly, for example ./tools/flash.sh /dev/cu.usbmodem1101"
  fi
fi

if [[ "${SKIP_BUILD:-0}" != "1" ]]; then
  "$ROOT_DIR/tools/build.sh"
fi

for required_file in \
  "$BUILD_DIR/clawd_esp32.ino.bootloader.bin" \
  "$BUILD_DIR/clawd_esp32.ino.partitions.bin" \
  "$BUILD_DIR/boot_app0.bin" \
  "$BUILD_DIR/clawd_esp32.ino.bin" \
  "$BUILD_DIR/clawd_esp32.spiffs.bin"; do
  [[ -f "$required_file" ]] || fail "Missing build artifact $(basename "$required_file"). Run tools/build.sh first."
done

ESPTOOL_PATH="$(find_esptool_path || true)"
if [[ -n "$ESPTOOL_PATH" ]]; then
  ESPTOOL_CMD=("$ESPTOOL_PATH")
else
  FLASH_PYTHON="${CLAWD_ESP32_FLASH_PYTHON:-$ROOT_DIR/.flash-venv/bin/python}"
  if [[ -x "$FLASH_PYTHON" ]] && "$FLASH_PYTHON" -c 'import esptool' >/dev/null 2>&1; then
    ESPTOOL_CMD=("$FLASH_PYTHON" -m esptool)
  else
    fail "esptool was not found. Install the ESP32 toolchain or provide CLAWD_ESP32_FLASH_PYTHON."
  fi
fi

if [[ "$FULL_FLASH" == "1" ]]; then
  printf 'About to erase the full 16 MB Flash on %s and install the standalone Clawd firmware.\n' "$PORT"
  printf 'This removes firmware, WLAN credentials, applications, settings, and data currently on the board.\n'
  printf 'Press Ctrl-C within 5 seconds to cancel.\n'
  sleep 5

  "${ESPTOOL_CMD[@]}" \
    --chip esp32s3 \
    --port "$PORT" \
    --baud "$BAUD" \
    --before default-reset \
    --after hard-reset \
    write-flash \
    --erase-all \
    --flash-mode dio \
    --flash-freq 80m \
    --flash-size 16MB \
    0x0000 "$BUILD_DIR/clawd_esp32.ino.bootloader.bin" \
    0x8000 "$BUILD_DIR/clawd_esp32.ino.partitions.bin" \
    0xE000 "$BUILD_DIR/boot_app0.bin" \
    0x10000 "$BUILD_DIR/clawd_esp32.ino.bin" \
    0x610000 "$BUILD_DIR/clawd_esp32.spiffs.bin"
else
  printf 'Updating application and GIF assets on %s while preserving NVS/WLAN settings.\n' "$PORT"
  "${ESPTOOL_CMD[@]}" \
    --chip esp32s3 \
    --port "$PORT" \
    --baud "$BAUD" \
    --before default-reset \
    --after hard-reset \
    write-flash \
    --flash-mode dio \
    --flash-freq 80m \
    --flash-size 16MB \
    0x10000 "$BUILD_DIR/clawd_esp32.ino.bin" \
    0x610000 "$BUILD_DIR/clawd_esp32.spiffs.bin"
fi

printf '\nFlash complete. The board should reboot into the standalone Clawd firmware.\n'
