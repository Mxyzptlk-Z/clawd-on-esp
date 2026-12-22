#!/usr/bin/env bash
set -Eeuo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SKETCH_DIR="$ROOT_DIR/firmware/clawd_esp32"
BUILD_DIR="${BUILD_DIR:-$ROOT_DIR/build/arduino}"
FQBN="esp32:esp32:esp32s3:PSRAM=opi,FlashSize=16M,FlashMode=qio,PartitionScheme=custom,CDCOnBoot=cdc"
ESP32_CORE_VERSION="3.3.11"
GFX_VERSION="1.7.0"
ESP32_INDEX_URL="https://espressif.github.io/arduino-esp32/package_esp32_index.json"

fail() {
  printf 'Error: %s\n' "$*" >&2
  exit 1
}

command -v arduino-cli >/dev/null 2>&1 || fail "arduino-cli is required. Install it once, then run this script again."

core_is_ready() {
  arduino-cli core list 2>/dev/null | awk -v wanted="$ESP32_CORE_VERSION" '$1 == "esp32:esp32" && $2 == wanted {found=1} END {exit found ? 0 : 1}'
}

arduino_user_dir() {
  arduino-cli config get directories.user 2>/dev/null | sed -n '1p'
}

gfx_library_path() {
  local sketchbook="${ARDUINO_SKETCHBOOK:-$(arduino_user_dir)}"
  local candidate
  for candidate in \
    "${GFX_LIBRARY_PATH:-}" \
    "$sketchbook/libraries/GFX_Library_for_Arduino" \
    "$HOME/Documents/Arduino/libraries/GFX_Library_for_Arduino" \
    "$HOME/Arduino/libraries/GFX_Library_for_Arduino"; do
    if [[ -n "$candidate" && -f "$candidate/src/Arduino_GFX_Library.h" ]]; then
      printf '%s\n' "$candidate"
      return 0
    fi
  done
  return 1
}

gfx_library_is_ready() {
  local path
  path="$(gfx_library_path || true)"
  [[ -n "$path" ]] && grep -Eq "^version=[[:space:]]*$GFX_VERSION[[:space:]]*$" "$path/library.properties" 2>/dev/null
}

if ! core_is_ready; then
  printf 'Installing ESP32 Arduino core %s\n' "$ESP32_CORE_VERSION"
  arduino-cli core update-index --additional-urls "$ESP32_INDEX_URL"
  arduino-cli core install --additional-urls "$ESP32_INDEX_URL" "esp32:esp32@$ESP32_CORE_VERSION"
fi

if ! gfx_library_is_ready; then
  printf 'Installing GFX Library for Arduino %s\n' "$GFX_VERSION"
  arduino-cli lib update-index
  arduino-cli lib install "GFX Library for Arduino@$GFX_VERSION"
fi

GFX_PATH="$(gfx_library_path || true)"
[[ -n "$GFX_PATH" ]] || fail "GFX Library for Arduino $GFX_VERSION was not found after installation. Set GFX_LIBRARY_PATH to its folder."

echo "Using GFX library at $GFX_PATH"
rm -rf "$BUILD_DIR"
mkdir -p "$BUILD_DIR"

arduino-cli compile \
  --clean \
  --fqbn "$FQBN" \
  --build-path "$BUILD_DIR" \
  --library "$GFX_PATH" \
  --build-property 'build.partitions=custom' \
  --build-property 'compiler.cpp.extra_flags=-DESP32QSPI_MAX_PIXELS_AT_ONCE=8192' \
  "$SKETCH_DIR"

for required_file in \
  "$BUILD_DIR/clawd_esp32.ino.bin" \
  "$BUILD_DIR/clawd_esp32.ino.bootloader.bin" \
  "$BUILD_DIR/clawd_esp32.ino.partitions.bin" \
  "$BUILD_DIR/boot_app0.bin" \
  "$BUILD_DIR/partitions.csv"; do
  [[ -f "$required_file" ]] || fail "Arduino CLI did not produce $(basename "$required_file")"
done

find_mkspiffs() {
  local candidate
  for candidate in \
    "$HOME/Library/Arduino15/packages/esp32/tools/mkspiffs"/*/mkspiffs \
    "$HOME/.arduino15/packages/esp32/tools/mkspiffs"/*/mkspiffs; do
    if [[ -x "$candidate" ]]; then
      printf '%s\n' "$candidate"
      return 0
    fi
  done
  return 1
}

MKSPIFFS="$(find_mkspiffs || true)"
[[ -n "$MKSPIFFS" ]] || fail "mkspiffs was not found. Run the ESP32 core installation again."

SPIFFS_IMAGE="$BUILD_DIR/clawd_esp32.spiffs.bin"
"$MKSPIFFS" \
  -b 4096 \
  -p 256 \
  -s 0x960000 \
  -c "$SKETCH_DIR/data" \
  "$SPIFFS_IMAGE"

SPIFFS_SIZE="$(wc -c < "$SPIFFS_IMAGE" | tr -d '[:space:]')"
[[ "$SPIFFS_SIZE" == "9830400" ]] || fail "SPIFFS image is not exactly 0x960000 bytes, got $SPIFFS_SIZE bytes"

printf '\nBuild complete\n'
printf '  Application  %s\n' "$BUILD_DIR/clawd_esp32.ino.bin"
printf '  SPIFFS       %s\n' "$SPIFFS_IMAGE"
printf '  Build dir    %s\n' "$BUILD_DIR"
