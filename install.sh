#!/usr/bin/env bash
set -Eeuo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
OWNER="Mxyzptlk-Z"
REPOSITORY="clawd-on-esp"
RELEASE_TAG="${CLAWD_ESP32_RELEASE:-latest}"
DOWNLOAD_DIR="${CLAWD_ESP32_DOWNLOAD_DIR:-$ROOT_DIR/build/releases}"

fail() { printf 'Error: %s\n' "$*" >&2; exit 1; }
usage() {
  cat <<'EOF'
Usage:
  ./install.sh                         Install the integrated desktop app
  ./install.sh --flash                 Also flash the current firmware build
  ./install.sh --full-flash             Flash bootloader, app, GIFs, and reset data
  ./install.sh --configure-wlan clawd-1234.local

Environment:
  CLAWD_ESP32_RELEASE=v1.0.0  Install a specific GitHub Release
  CLAWD_ESP32_SERIAL=/dev/... Select the board port when flashing
EOF
}

if [[ "${1:-}" == "-h" || "${1:-}" == "--help" ]]; then usage; exit 0; fi

if [[ "${1:-}" == "--configure-wlan" ]]; then
  host="${2:-}"
  [[ -n "$host" ]] || fail "Pass a device hostname, for example clawd-1234.local"
  command -v python3 >/dev/null 2>&1 || fail "python3 is required to write WLAN configuration"
  python3 "$ROOT_DIR/tools/configure-desktop.py" --transport auto --host "$host"
  printf 'WLAN endpoint saved. Restart the integrated Clawd app to reconnect.\n'
  exit 0
fi

FLASH=0
FULL_FLASH=0
for argument in "$@"; do
  case "$argument" in
    --flash) FLASH=1 ;;
    --full-flash) FLASH=1; FULL_FLASH=1 ;;
    -h|--help) usage; exit 0 ;;
    *) fail "Unknown option: $argument" ;;
  esac
done

command -v curl >/dev/null 2>&1 || fail "curl is required"
command -v uname >/dev/null 2>&1 || fail "uname is required"

case "$(uname -s)" in
  Darwin) platform="macos"; extension="zip" ;;
  Linux) platform="linux"; extension="AppImage" ;;
  MINGW*|MSYS*|CYGWIN*)
    fail "Use install.ps1 from PowerShell on Windows"
    ;;
  *) fail "Unsupported operating system: $(uname -s)" ;;
esac
case "$(uname -m)" in
  arm64|aarch64) architecture="arm64" ;;
  x86_64|amd64) architecture="x64" ;;
  *) fail "Unsupported CPU architecture: $(uname -m)" ;;
esac

asset="clawd-on-esp-desktop-${platform}-${architecture}.${extension}"
if [[ "$RELEASE_TAG" == "latest" ]]; then
  download_url="https://github.com/${OWNER}/${REPOSITORY}/releases/latest/download/${asset}"
else
  download_url="https://github.com/${OWNER}/${REPOSITORY}/releases/download/${RELEASE_TAG}/${asset}"
fi

mkdir -p "$DOWNLOAD_DIR"
archive="$DOWNLOAD_DIR/$asset"
printf 'Downloading integrated Clawd on Desk for %s/%s\n' "$platform" "$architecture"
curl --fail --location --retry 3 --output "$archive" "$download_url"

if [[ "$platform" == "macos" ]]; then
  command -v unzip >/dev/null 2>&1 || fail "unzip is required"
  temporary_dir="$(mktemp -d)"
  trap 'rm -rf "$temporary_dir"' EXIT
  unzip -q -o "$archive" -d "$temporary_dir"
  app_source="$(find "$temporary_dir" -maxdepth 3 -type d -name '*.app' -print -quit)"
  [[ -n "$app_source" ]] || fail "The downloaded archive does not contain a macOS app"
  install_dir="${CLAWD_ESP32_APP_DIR:-$HOME/Applications}"
  mkdir -p "$install_dir"
  app_target="$install_dir/Clawd on Desk.app"
  legacy_app_target="$install_dir/Clawd on Desk (ESP32).app"
  rm -rf "$app_target" "$legacy_app_target"
  ditto "$app_source" "$app_target"
  printf 'Installed %s\n' "$app_target"
  printf 'Launch it from Applications or run\n  open %q\n' "$app_target"
else
  install_dir="${CLAWD_ESP32_APP_DIR:-$HOME/.local/bin}"
  mkdir -p "$install_dir"
  app_target="$install_dir/Clawd-on-Desk.AppImage"
  cp "$archive" "$app_target"
  chmod +x "$app_target"
  printf 'Installed %s\n' "$app_target"
  printf 'Launch it with\n  %q\n' "$app_target"
fi

if command -v python3 >/dev/null 2>&1; then
  python3 "$ROOT_DIR/tools/configure-desktop.py" --transport auto >/dev/null 2>&1 || true
fi

if [[ "$FLASH" == "1" ]]; then
  command -v python3 >/dev/null 2>&1 || fail "python3 is required for firmware flashing"
  firmware_asset="clawd-on-esp-firmware.tar.gz"
  if [[ "$RELEASE_TAG" == "latest" ]]; then
    firmware_url="https://github.com/${OWNER}/${REPOSITORY}/releases/latest/download/${firmware_asset}"
  else
    firmware_url="https://github.com/${OWNER}/${REPOSITORY}/releases/download/${RELEASE_TAG}/${firmware_asset}"
  fi
  firmware_archive="$DOWNLOAD_DIR/$firmware_asset"
  printf 'Downloading the prebuilt ESP32 firmware\n'
  curl --fail --location --retry 3 --output "$firmware_archive" "$firmware_url"
  mkdir -p "$ROOT_DIR/build/arduino"
  tar -xzf "$firmware_archive" -C "$ROOT_DIR/build/arduino"

  if ! command -v esptool >/dev/null 2>&1; then
    if [[ ! -x "$ROOT_DIR/.flash-venv/bin/python" ]]; then
      printf 'Installing the isolated flashing tool\n'
      python3 -m venv "$ROOT_DIR/.flash-venv"
    fi
    if ! "$ROOT_DIR/.flash-venv/bin/python" -c 'import esptool' >/dev/null 2>&1; then
      "$ROOT_DIR/.flash-venv/bin/python" -m pip install --disable-pip-version-check --quiet 'esptool>=5,<6'
    fi
  fi
  FULL_FLASH="$FULL_FLASH" SKIP_BUILD=1 \
    "$ROOT_DIR/tools/flash.sh" "${CLAWD_ESP32_SERIAL:-}"
fi

printf '\nThe integrated app uses USB automatically and falls back to WLAN when configured.\n'
printf 'The original Clawd source is not needed at runtime.\n'
