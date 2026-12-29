#!/usr/bin/env python3
"""Remove opaque white mattes from fallback GIFs without changing animation timing.

The published fallback assets contain a white compositing matte in several
animations. This tool removes only the near-white region connected to the
canvas edge. Light details enclosed by the character remain opaque. A single
palette is built per GIF so colors stay stable from frame to frame.
"""
from __future__ import annotations

import argparse
from collections import Counter, deque
from pathlib import Path
from typing import Iterable

import numpy as np
from PIL import Image, ImageSequence

AFFECTED_FILES = {
    "clawd-collapse-sleep.gif",
    "clawd-collapsing.gif",
    "clawd-designing.gif",
    "clawd-dizzy.gif",
    "clawd-dozing.gif",
    "clawd-heart-eyes.gif",
    "clawd-idle-bubble.gif",
    "clawd-idle-doze.gif",
    "clawd-idle-follow.gif",
    "clawd-idle-living.gif",
    "clawd-idle-look.gif",
    "clawd-idle-low-battery.gif",
    "clawd-idle-yawn.gif",
    "clawd-mini-enter-sleep.gif",
    "clawd-mini-sleep.gif",
    "clawd-mini-typing.gif",
    "clawd-outlaw-bender.gif",
    "clawd-wake.gif",
    "clawd-waking.gif",
    "clawd-working-typing-boss.gif",
    "clawd-working-ultrathink.gif",
    "clawd-working-wizard.gif",
    "clawd-yawn.gif",
}

TRANSPARENT_INDEX = 255


def edge_connected_background(rgb: np.ndarray) -> np.ndarray:
    """Return the near-white pixels connected to the canvas edge.

    The threshold accepts the warm and cool off-white colors used by the
    source matte and one-pixel anti-aliased fringe. Gray shadows stay intact
    because they are darker than the threshold or do not match the white
    matte's low-chroma profile.
    """
    minimum = rgb.min(axis=2)
    maximum = rgb.max(axis=2)
    spread = maximum - minimum
    candidate = (minimum >= 170) & (rgb.mean(axis=2) >= 205) & (spread <= 95)

    height, width = candidate.shape
    connected = np.zeros_like(candidate, dtype=bool)
    queue: deque[tuple[int, int]] = deque()

    for x in range(width):
        if candidate[0, x]:
            connected[0, x] = True
            queue.append((0, x))
        if candidate[height - 1, x] and not connected[height - 1, x]:
            connected[height - 1, x] = True
            queue.append((height - 1, x))
    for y in range(height):
        if candidate[y, 0] and not connected[y, 0]:
            connected[y, 0] = True
            queue.append((y, 0))
        if candidate[y, width - 1] and not connected[y, width - 1]:
            connected[y, width - 1] = True
            queue.append((y, width - 1))

    while queue:
        y, x = queue.popleft()
        for next_y, next_x in (
            (y - 1, x),
            (y + 1, x),
            (y, x - 1),
            (y, x + 1),
        ):
            if (
                0 <= next_y < height
                and 0 <= next_x < width
                and candidate[next_y, next_x]
                and not connected[next_y, next_x]
            ):
                connected[next_y, next_x] = True
                queue.append((next_y, next_x))
    return connected


def make_palette(frames: Iterable[tuple[np.ndarray, np.ndarray]]) -> Image.Image:
    """Build a stable 255-color palette from all opaque frame pixels."""
    color_counts: Counter[tuple[int, int, int]] = Counter()
    for rgb, transparent in frames:
        pixels = rgb[~transparent].reshape(-1, 3)
        if len(pixels) == 0:
            continue
        colors, counts = np.unique(pixels, axis=0, return_counts=True)
        color_counts.update(
            {
                tuple(int(channel) for channel in color): int(count)
                for color, count in zip(colors, counts)
            }
        )

    if len(color_counts) <= 255:
        palette = [channel for color, _ in color_counts.most_common() for channel in color]
        palette.extend([0] * (255 * 3 - len(palette)))
        image = Image.new("P", (1, 1))
        image.putpalette(palette + [0, 0, 0])
        return image

    # This branch is rarely needed, but keeps the tool safe for a future GIF
    # with more than 255 opaque colors. Sampling is deterministic.
    samples: list[np.ndarray] = []
    for rgb, transparent in frames:
        pixels = rgb[~transparent]
        if len(pixels):
            samples.append(pixels[:: max(1, len(pixels) // 20000)])
    sample = np.concatenate(samples, axis=0) if samples else np.zeros((1, 3), dtype=np.uint8)
    sample_image = Image.fromarray(sample.reshape(1, -1, 3), "RGB")
    palette_image = sample_image.quantize(colors=255, method=Image.Quantize.MEDIANCUT)
    palette = palette_image.getpalette()[: 255 * 3]
    palette.extend([0] * (255 * 3 - len(palette)))
    palette_image = Image.new("P", (1, 1))
    palette_image.putpalette(palette + [0, 0, 0])
    return palette_image


def indexed_frame(rgb: np.ndarray, transparent: np.ndarray, palette: Image.Image) -> Image.Image:
    """Map a frame to the stable palette and reserve index 255 for alpha 0."""
    source = Image.fromarray(rgb, "RGB")
    indexed = source.quantize(palette=palette, dither=Image.Dither.NONE)
    values = np.array(indexed, dtype=np.uint8)
    values[transparent] = TRANSPARENT_INDEX
    indexed = Image.fromarray(values, "P")
    indexed.putpalette(palette.getpalette())
    return indexed


def clean_file(path: Path, output: Path) -> tuple[int, int, int]:
    source = Image.open(path)
    frames: list[tuple[np.ndarray, np.ndarray]] = []
    durations: list[int] = []

    for frame in ImageSequence.Iterator(source):
        rgb = np.array(frame.convert("RGB"), dtype=np.uint8)
        transparent = edge_connected_background(rgb)
        frames.append((rgb, transparent))
        durations.append(int(frame.info.get("duration", source.info.get("duration", 100)) or 100))

    palette = make_palette(frames)
    indexed_frames = [indexed_frame(rgb, transparent, palette) for rgb, transparent in frames]

    output.parent.mkdir(parents=True, exist_ok=True)
    indexed_frames[0].save(
        output,
        save_all=True,
        append_images=indexed_frames[1:],
        duration=durations,
        loop=int(source.info.get("loop", 0)),
        transparency=TRANSPARENT_INDEX,
        background=TRANSPARENT_INDEX,
        disposal=2,
        optimize=False,
    )

    removed = sum(int(transparent.sum()) for _, transparent in frames)
    total = sum(int(transparent.size) for _, transparent in frames)
    return len(frames), removed, total


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "--data-dir",
        type=Path,
        default=Path(__file__).resolve().parent.parent / "firmware/clawd_esp32/data",
    )
    parser.add_argument("--dry-run", action="store_true")
    parser.add_argument("--files", nargs="*", help="Optional GIF filenames")
    args = parser.parse_args()

    requested = set(args.files) if args.files else AFFECTED_FILES
    paths = [args.data_dir / name for name in sorted(requested)]
    missing = [path for path in paths if not path.is_file()]
    if missing:
        parser.error("Missing GIFs: " + ", ".join(str(path) for path in missing))

    for path in paths:
        output = path if not args.dry_run else path.with_suffix(".clean.gif")
        frame_count, removed, total = clean_file(path, output)
        ratio = removed / total if total else 0.0
        action = "would clean" if args.dry_run else "cleaned"
        print(f"{action} {path.name}: {frame_count} frames, removed {removed}/{total} ({ratio:.1%})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
