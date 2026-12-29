#!/usr/bin/env python3
"""Build a distributable Clawd on Desk app with the ESP32 integration bundled."""
from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
UPSTREAM_REPO = "https://github.com/rullerzhou-afk/clawd-on-desk.git"
INSTALLER = ROOT / "desktop" / "install_clawd_on_desk.py"


def run(command: list[str], cwd: Path | None = None, env: dict[str, str] | None = None) -> None:
    print("+", " ".join(command), flush=True)
    subprocess.run(command, cwd=cwd, env=env, check=True)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--upstream-ref", default=os.environ.get("CLAWD_UPSTREAM_REF", "main"))
    parser.add_argument("--upstream-repo", default=os.environ.get("CLAWD_UPSTREAM_REPO", UPSTREAM_REPO))
    parser.add_argument("--frame-sink", type=Path, required=True)
    parser.add_argument("--build-script", required=True, help="npm script, for example build:mac:arm64")
    parser.add_argument("--work-dir", type=Path)
    parser.add_argument("--keep-work-dir", action="store_true")
    args = parser.parse_args()

    if shutil.which("git") is None:
        raise SystemExit("git is required")
    npm_command = "npm.cmd" if os.name == "nt" else "npm"
    if shutil.which(npm_command) is None:
        raise SystemExit(f"{npm_command} is required")

    sink = args.frame_sink.expanduser().resolve()
    if not sink.is_file():
        raise SystemExit(f"frame sink not found: {sink}")

    owned_temp = args.work_dir is None
    if owned_temp:
        temp = tempfile.TemporaryDirectory(prefix="clawd-on-esp-build-")
        work_root = Path(temp.name)
    else:
        work_root = args.work_dir.expanduser().resolve()
        work_root.mkdir(parents=True, exist_ok=True)
        temp = None

    target = work_root / "clawd-on-desk"
    try:
        run(["git", "clone", "--depth", "1", "--branch", args.upstream_ref, args.upstream_repo, str(target)])
        run([
            sys.executable,
            str(INSTALLER),
            str(target),
            "--frame-sink",
            str(sink),
            "--release-build",
        ])

        npm_install = [npm_command, "ci"] if (target / "package-lock.json").exists() else [npm_command, "install"]
        run(npm_install, cwd=target)
        # The workflow uploads stable artifacts in its publish job. Disable
        # electron-builder's implicit tag-based GitHub upload here.
        run([npm_command, "run", args.build_script, "--", "--publish", "never"], cwd=target)

        print(f"Integrated desktop build complete: {target / 'dist'}")
        return 0
    finally:
        if temp is not None and not args.keep_work_dir:
            temp.cleanup()
        elif temp is not None:
            print(f"Kept build directory: {work_root}")


if __name__ == "__main__":
    raise SystemExit(main())
