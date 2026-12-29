#!/usr/bin/env python3
"""Install the ESP32 mirror integration into a Clawd on Desk source checkout.

The repository stores only this integration package. It never copies the full
Clawd source into the ESP32 repository. A release build can optionally include
an already-built frame-sink executable so the packaged desktop app has no
Python runtime dependency.
"""
from __future__ import annotations

import argparse
import json
import os
import shutil
import stat
import sys
from pathlib import Path


REPO_ROOT = Path(__file__).resolve().parents[1]
SNIPPET = (REPO_ROOT / "desktop" / "main-esp32-integration.snippet.js").read_text(encoding="utf-8")


def fail(message: str) -> None:
    raise SystemExit(f"Error: {message}")


def copy_file(source: Path, target: Path) -> bool:
    target.parent.mkdir(parents=True, exist_ok=True)
    source_bytes = source.read_bytes()
    if target.exists() and target.read_bytes() == source_bytes:
        return False
    target.write_bytes(source_bytes)
    try:
        target.chmod(target.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
    except OSError:
        pass
    return True


def patch_package_json(package_file: Path, frame_sink_name: str | None, release_build: bool) -> bool:
    package = json.loads(package_file.read_text(encoding="utf-8"))
    original = json.dumps(package, ensure_ascii=False, indent=2) + "\n"
    build = package.setdefault("build", {})

    if frame_sink_name:
        extra_resources = build.setdefault("extraResources", [])
        if not isinstance(extra_resources, list):
            fail(f"{package_file} 的 build.extraResources 不是数组")
        extra_resources[:] = [
            item for item in extra_resources
            if not (
                isinstance(item, dict)
                and str(item.get("to", "")) in {"esp32-frame-sink", "esp32-frame-sink.exe"}
            )
        ]
        extra_resources.append({
            "from": f".clawd-on-esp/{frame_sink_name}",
            "to": frame_sink_name,
        })

    # The integrated app is the original Clawd on Desk application with an
    # additional ESP32 mirror resource. Keep the upstream identity and
    # platform-specific artifact names unchanged. This migration removes
    # overrides written by older versions of this installer.
    if build.get("appId") == "com.clawd.on-desk.esp32":
        build["appId"] = "com.clawd.on-desk"
    if build.get("productName") == "Clawd on Desk (ESP32)":
        build["productName"] = "Clawd on Desk"
    if build.get("artifactName") == "Clawd-on-Desk-ESP32-${version}-${arch}.${ext}":
        build.pop("artifactName", None)

    updated = json.dumps(package, ensure_ascii=False, indent=2) + "\n"
    if updated == original:
        return False
    package_file.write_text(updated, encoding="utf-8")
    return True


def patch_main(main_file: Path) -> bool:
    text = main_file.read_text(encoding="utf-8")
    original = text

    import_marker = 'const { createDisplayedVisualProjection } = require("./displayed-visual-projection");'
    import_line = 'const { createEsp32FrameMirror } = require("./esp32-frame-mirror");'
    if 'require("./esp32-frame-mirror")' not in text:
        if import_marker not in text:
            fail(f"无法在 {main_file} 找到显示投影模块导入位置")
        text = text.replace(import_marker, f"{import_marker}\n{import_line}", 1)

    old_drag = '''function requestDragReaction(direction) {
  // Ignore queued moves from a gesture that main already released.
  if (isWin && !petWindowRuntime.isDragLocked()) return null;
  const normalizedDirection = direction === "left" || direction === "right" ? direction : null;
  const file = resolveDragReactionFile(normalizedDirection);
  if (!file) return null;
  const snapshot = displayedVisualProjection.getSnapshot();
  const activeReaction = snapshot.requested || snapshot.committed;
  if (activeReaction && activeReaction.source === "reaction" && activeReaction.file === file) {
    sendRawToRenderer("start-drag-reaction", null, normalizedDirection);
    return activeReaction;
  }
  return requestDisplayedVisual(_state.getCurrentState(), file, {
    source: "reaction",
    deliver: (payload) => sendRawToRenderer("start-drag-reaction", payload, normalizedDirection),
  });
}'''
    new_drag = '''function requestDragReaction(direction, options = {}) {
  // Ignore queued moves from a gesture that main already released. External
  // touch gestures have no hit-window drag lock, but still use the same visual
  // projection and renderer reaction path.
  if (isWin && !petWindowRuntime.isDragLocked() && options.external !== true) return null;
  const normalizedDirection = direction === "left" || direction === "right" ? direction : null;
  const file = resolveDragReactionFile(normalizedDirection);
  if (!file) return null;
  const snapshot = displayedVisualProjection.getSnapshot();
  const activeReaction = snapshot.requested || snapshot.committed;
  if (activeReaction && activeReaction.source === "reaction" && activeReaction.file === file) {
    sendRawToRenderer("start-drag-reaction", null, normalizedDirection);
    return activeReaction;
  }
  return requestDisplayedVisual(_state.getCurrentState(), file, {
    source: "reaction",
    deliver: (payload) => sendRawToRenderer("start-drag-reaction", payload, normalizedDirection),
  });
}'''
    if 'function requestDragReaction(direction, options = {})' not in text:
        if old_drag not in text:
            fail(f"无法在 {main_file} 找到 requestDragReaction()，当前 Clawd 版本可能不兼容")
        text = text.replace(old_drag, new_drag, 1)

    eye_update = '''  if (channel === "eye-move") {
    _esp32EyeOffsetX = Number.isFinite(Number(args[0])) ? Number(args[0]) : 0;
    _esp32EyeOffsetY = Number.isFinite(Number(args[1])) ? Number(args[1]) : 0;
  }
'''
    if 'channel === "eye-move"' not in text:
        send_marker = 'function sendToRenderer(channel, ...args) {\n'
        if send_marker not in text:
            fail(f"无法在 {main_file} 找到 sendToRenderer()")
        text = text.replace(send_marker, send_marker + eye_update, 1)

    if 'let _esp32FrameMirror = null;' in text:
        # Refresh an earlier installation in place. This keeps developer
        # checkouts upgradeable when the packaged sink or transport policy
        # changes between releases.
        integration_start = text.find('let _esp32EyeOffsetX = 0;\n')
        integration_end = text.find('let _mobilePreviewReconcileRevision = 0;')
        if integration_start >= 0 and integration_end > integration_start:
            text = text[:integration_start] + SNIPPET.rstrip() + "\n" + text[integration_end:]
    else:
        lan_marker = '// ── LAN WebSocket bridge for PWA mobile clients (lazy-loaded) ──\n'
        if lan_marker not in text:
            fail(f"无法在 {main_file} 找到 LAN bridge 插入位置")
        text = text.replace(lan_marker, lan_marker + SNIPPET + "\n", 1)

    visual_export = """    // The ESP32 integration needs the exact visual currently committed by the
    // renderer, including idle variants, one-shot reactions, mini mode, and
    // eye tracking.
    getVisual: () => {
      const visual = getDisplayedVisualTuple();
      return {
        state: visual.displayState || _state.getCurrentState(),
        logicalState: _state.getCurrentState(),
        file: visual.file || _state.getCurrentSvg(),
        source: visual.source || "state",
        mini: !!(_mini && typeof _mini.getMiniMode === "function" && _mini.getMiniMode()),
        eyeX: _esp32EyeOffsetX,
        eyeY: _esp32EyeOffsetY,
      };
    },
"""
    if 'getVisual: () => {' not in text:
        preview_marker = '    permissionObservation: _perm && _perm.permissionObservation,\n'
        if preview_marker not in text:
            fail(f"无法在 {main_file} 找到 mobile preview 配置位置")
        text = text.replace(preview_marker, preview_marker + visual_export, 1)

    if 'app.on("will-quit", () => stopEsp32FrameMirror());' not in text:
        quit_marker = 'app.on("will-quit", () => '
        index = text.find(quit_marker)
        if index < 0:
            fail(f"无法在 {main_file} 找到 app will-quit 注册位置")
        text = text[:index] + 'app.on("will-quit", () => stopEsp32FrameMirror());\n' + text[index:]

    if '    startEsp32FrameMirrorIfConfigured();' not in text:
        create_marker = '    createWindow();\n'
        if create_marker not in text:
            fail(f"无法在 {main_file} 找到 createWindow() 启动位置")
        text = text.replace(create_marker, create_marker + '    startEsp32FrameMirrorIfConfigured();\n', 1)

    if text == original:
        return False
    backup = main_file.with_suffix(main_file.suffix + ".before-esp32")
    if not backup.exists():
        shutil.copy2(main_file, backup)
    main_file.write_text(text, encoding="utf-8")
    return True


def install(target: Path, frame_sink: Path | None, release_build: bool) -> None:
    target = target.expanduser().resolve()
    if not target.is_dir():
        fail(f"Clawd on Desk 目录不存在：{target}")
    package_file = target / "package.json"
    main_file = target / "src" / "main.js"
    if not package_file.exists() or not main_file.exists():
        fail(f"{target} 不是可识别的 Clawd on Desk 源码目录，需要 package.json 和 src/main.js")

    try:
        package_name = json.loads(package_file.read_text(encoding="utf-8")).get("name")
    except Exception as exc:
        fail(f"无法读取 {package_file}：{exc}")
    if package_name != "clawd-on-desk":
        fail(f"目标目录 package.json 的 name 是 {package_name!r}，不是 clawd-on-desk")

    copied = []
    for name in ("esp32-frame-encoder.js", "esp32-frame-mirror.js"):
        if copy_file(REPO_ROOT / "desktop" / name, target / "src" / name):
            copied.append(f"src/{name}")
    if copy_file(REPO_ROOT / "desktop" / "esp32_serial_frame_sink.py", target / "tools" / "esp32_serial_frame_sink.py"):
        copied.append("tools/esp32_serial_frame_sink.py")

    sink_name = None
    if frame_sink is not None:
        frame_sink = frame_sink.expanduser().resolve()
        if not frame_sink.is_file():
            fail(f"frame sink 不存在：{frame_sink}")
        sink_name = "esp32-frame-sink.exe" if frame_sink.suffix.lower() == ".exe" else "esp32-frame-sink"
        sink_target = target / ".clawd-on-esp" / sink_name
        if copy_file(frame_sink, sink_target):
            copied.append(f".clawd-on-esp/{sink_name}")

    if patch_package_json(package_file, sink_name, release_build):
        copied.append("package.json")
    if patch_main(main_file):
        copied.append("src/main.js")

    print(f"ESP32 mirror integration installed in {target}")
    if copied:
        print("Updated:")
        for item in copied:
            print(f"  - {item}")
    else:
        print("Already installed, no source changes were needed.")
    if sink_name:
        print(f"Bundled frame sink: {sink_name}")
    print(f"Backup: {main_file.with_suffix(main_file.suffix + '.before-esp32')}")


def main() -> int:
    parser = argparse.ArgumentParser(description="Install Clawd on Desk mirror integration")
    parser.add_argument("clawd_dir", help="Clawd on Desk source directory")
    parser.add_argument("--frame-sink", type=Path, help="PyInstaller-built frame sink executable to bundle")
    parser.add_argument("--release-build", action="store_true", help="kept for compatibility while migrating older ESP32 overrides")
    args = parser.parse_args()
    install(Path(args.clawd_dir), args.frame_sink, args.release_build)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
