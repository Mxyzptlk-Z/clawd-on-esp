#!/usr/bin/env python3
"""Write the user-level transport configuration used by the integrated app."""
from __future__ import annotations

import argparse
import json
import os
from pathlib import Path


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--transport", choices=("auto", "usb", "wlan"), default="auto")
    parser.add_argument("--serial", default="auto")
    parser.add_argument("--host", default="")
    parser.add_argument("--port", type=int, default=23335)
    parser.add_argument("--path", type=Path)
    args = parser.parse_args()

    target = args.path.expanduser() if args.path else Path.home() / ".clawd-on-esp" / "config.json"
    target.parent.mkdir(parents=True, exist_ok=True)
    payload = {
        "transport": args.transport,
        "serial": args.serial,
        "host": args.host,
        "port": args.port,
    }
    target.write_text(json.dumps(payload, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(target)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
