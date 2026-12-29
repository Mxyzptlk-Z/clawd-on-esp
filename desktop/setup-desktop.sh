#!/usr/bin/env bash
set -Eeuo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TARGET_DIR="${CLAWD_ON_DESK_DIR:-}"
CLONE_SOURCE=0

usage() {
  cat >&2 <<'EOF'
Usage:
  ./tools/setup-desktop.sh /path/to/clawd-on-desk
  ./tools/setup-desktop.sh --clone

The --clone mode downloads the official Clawd on Desk source into
$HOME/.clawd-on-esp/clawd-on-desk. The source is kept outside this repository.
EOF
}

for argument in "$@"; do
  case "$argument" in
    --clone)
      CLONE_SOURCE=1
      ;;
    -h|--help)
      usage
      exit 0
      ;;
    *)
      if [[ -z "$TARGET_DIR" ]]; then
        TARGET_DIR="$argument"
      else
        echo "Error: more than one Clawd on Desk directory was provided." >&2
        usage
        exit 2
      fi
      ;;
  esac
done

if [[ -z "$TARGET_DIR" ]]; then
  for candidate in \
    "$ROOT_DIR/../clawd-on-desk" \
    "$HOME/Downloads/ESP32/clawd-on-desk" \
    "$HOME/Projects/clawd-on-desk"; do
    if [[ -f "$candidate/package.json" && -f "$candidate/src/main.js" ]]; then
      TARGET_DIR="$candidate"
      break
    fi
  done
fi

if [[ -z "$TARGET_DIR" && "$CLONE_SOURCE" == "1" ]]; then
  command -v git >/dev/null 2>&1 || { echo 'Error: git is required for --clone.' >&2; exit 1; }
  TARGET_DIR="$HOME/.clawd-on-esp/clawd-on-desk"
  if [[ ! -d "$TARGET_DIR/.git" ]]; then
    mkdir -p "$(dirname "$TARGET_DIR")"
    git clone --depth 1 https://github.com/rullerzhou-afk/clawd-on-desk.git "$TARGET_DIR"
  fi
fi

if [[ -z "$TARGET_DIR" ]]; then
  usage
  exit 2
fi

command -v python3 >/dev/null 2>&1 || { echo 'Error: python3 is required.' >&2; exit 1; }
command -v npm >/dev/null 2>&1 || { echo 'Error: npm is required.' >&2; exit 1; }

VENV_DIR="${CLAWD_ESP32_VENV:-$ROOT_DIR/.desktop-venv}"
if [[ ! -x "$VENV_DIR/bin/python" ]]; then
  python3 -m venv "$VENV_DIR"
fi
"$VENV_DIR/bin/python" -m pip install --disable-pip-version-check --quiet -r "$ROOT_DIR/desktop/requirements.txt"

if [[ ! -d "$TARGET_DIR/node_modules" ]]; then
  printf 'Installing Clawd on Desk dependencies in %s\n' "$TARGET_DIR"
  (cd "$TARGET_DIR" && npm install)
fi

"$VENV_DIR/bin/python" "$ROOT_DIR/desktop/install_clawd_on_desk.py" "$TARGET_DIR"

printf '\nDesktop integration is ready. Start it with:\n'
printf '  %q %q\n' "$ROOT_DIR/desktop/start-clawd-on-desk.sh" "$TARGET_DIR"
printf '\nThe original Clawd source stays in its own directory and is not copied into this repository.\n'
