#!/usr/bin/env python3
"""Select an electron-builder artifact and optionally rename it for a release."""
from __future__ import annotations

import argparse
import shutil
from pathlib import Path


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--dist-dir", type=Path, required=True)
    parser.add_argument("--platform", choices=("macos", "windows", "linux"), required=True)
    parser.add_argument('--asset-name', help="optional output name. Omit this to preserve electron-builder's original name")
    parser.add_argument("--output-dir", type=Path, required=True)
    args = parser.parse_args()

    if args.platform == "macos":
        candidates = sorted(args.dist_dir.glob("*.zip"))
    elif args.platform == "windows":
        candidates = sorted(args.dist_dir.glob("*.exe"))
    else:
        candidates = sorted(args.dist_dir.glob("*.AppImage"))
    candidates = [path for path in candidates if not path.name.endswith(".blockmap")]
    if not candidates:
        raise SystemExit(f"No {args.platform} release artifact found in {args.dist_dir}")

    args.output_dir.mkdir(parents=True, exist_ok=True)
    target = args.output_dir / (args.asset_name or candidates[0].name)
    shutil.copy2(candidates[0], target)
    print(target)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
