#!/usr/bin/env python3
"""Resolve an original Clawd on Desk release artifact from GitHub."""
from __future__ import annotations

import argparse
import json
import re
from urllib.error import HTTPError, URLError
from urllib.parse import quote
from urllib.request import Request, urlopen


OWNER = "Mxyzptlk-Z"
REPOSITORY = "clawd-on-esp"


def fetch_release(release: str) -> dict:
    if release == "latest":
        endpoint = f"https://api.github.com/repos/{OWNER}/{REPOSITORY}/releases/latest"
    else:
        endpoint = (
            f"https://api.github.com/repos/{OWNER}/{REPOSITORY}/releases/tags/"
            f"{quote(release, safe='')}"
        )
    request = Request(
        endpoint,
        headers={
            "Accept": "application/vnd.github+json",
            "User-Agent": "clawd-on-esp-installer",
        },
    )
    try:
        with urlopen(request, timeout=30) as response:
            return json.load(response)
    except (HTTPError, URLError, TimeoutError) as exc:
        raise SystemExit(f"Unable to query the GitHub release: {exc}") from exc


def matches(name: str, platform: str, architecture: str) -> bool:
    if platform == "macos":
        return name.startswith("Clawd-on-Desk-") and name.endswith(f"-{architecture}.zip")
    if platform == "windows":
        return name.startswith("Clawd-on-Desk-Setup-") and name.endswith(f"-{architecture}.exe")
    if platform == "linux":
        if architecture != "x64":
            return False
        return bool(re.match(r"^Clawd-on-Desk-.+-(x86_64|x64|amd64)\.AppImage$", name))
    return False


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--release", default="latest")
    parser.add_argument("--platform", choices=("macos", "windows", "linux"), required=True)
    parser.add_argument("--architecture", choices=("arm64", "x64"), required=True)
    args = parser.parse_args()

    release = fetch_release(args.release)
    assets = release.get("assets") or []
    candidates = [
        asset for asset in assets
        if isinstance(asset, dict)
        and isinstance(asset.get("name"), str)
        and isinstance(asset.get("browser_download_url"), str)
        and matches(asset["name"], args.platform, args.architecture)
    ]
    if not candidates:
        available = ", ".join(
            str(asset.get("name")) for asset in assets if isinstance(asset, dict) and asset.get("name")
        ) or "none"
        raise SystemExit(
            f"No original Clawd on Desk artifact found for {args.platform}/{args.architecture}. "
            f"Available release assets: {available}"
        )

    print(candidates[0]["browser_download_url"])
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
