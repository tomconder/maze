#!/usr/bin/env python3
"""Render the maze in a Debug build and compare it to a saved reference.

Usage: python tools/scripts/render_check.py <build>/maze [--update]
                                            [-- extra maze.exe flags]

Runs `maze --capture-frames 120` from the build's maze folder and reads the
linear scene image. The reference (tests/golden/scene.json) holds the mean of
each 50x50 pixel block, so it is a few KB and needs no image library. The check
fails when a block moves more than 3% (plus 0.01 for dark blocks), when the
image has a NaN or Inf, or when the image is nearly black.

The reference depends on the GPU and driver. Run --update after a driver change.
"""
import array
import json
import subprocess
import sys
from pathlib import Path

GOLDEN = Path(__file__).resolve().parents[2] / "tests" / "golden" / "scene.json"
BLOCK = 50
RELATIVE = 0.03
ABSOLUTE = 0.01
MIN_MEAN = 0.01


def read_pfm(path):
    with open(path, "rb") as f:
        kind = f.readline().strip()
        width, height = (int(v) for v in f.readline().split())
        scale = float(f.readline())
        assert kind == b"PF", "expected a color PFM"
        data = array.array("f")
        data.frombytes(f.read(width * height * 3 * 4))
    if (scale < 0) != (sys.byteorder == "little"):
        data.byteswap()
    return width, height, data


def block_means(width, height, data):
    cols, rows = width // BLOCK, height // BLOCK
    sums = [0.0] * (cols * rows * 3)
    for y in range(rows * BLOCK):
        row = data[y * width * 3 : (y * width + cols * BLOCK) * 3]
        base = (y // BLOCK) * cols
        for bx in range(cols):
            chunk = row[bx * BLOCK * 3 : (bx + 1) * BLOCK * 3]
            for c in range(3):
                sums[(base + bx) * 3 + c] += sum(chunk[c::3])
    return [s / (BLOCK * BLOCK) for s in sums]


def main():
    args = sys.argv[1:]
    extra = args[args.index("--") + 1 :] if "--" in args else []
    args = args[: args.index("--")] if "--" in args else args
    update = "--update" in args
    folder = Path([a for a in args if not a.startswith("--")][0])

    subprocess.run(
        [str(folder / "maze.exe"), "--capture-frames", "120",
         "--capture-hidden", *extra],
        cwd=folder, check=True, timeout=300, stdout=subprocess.DEVNULL,
    )
    width, height, data = read_pfm(folder / "capture_scene_last.pfm")
    means = block_means(width, height, data)

    if any(v != v or abs(v) == float("inf") for v in means):
        sys.exit("FAIL: the image has NaN or Inf")
    if sum(means) / len(means) < MIN_MEAN:
        sys.exit("FAIL: the image is nearly black")
    if update:
        with open(GOLDEN, "w", encoding="utf-8", newline="\n") as f:
            json.dump({"width": width, "height": height, "block": BLOCK,
                       "means": means}, f)
            f.write("\n")
        print(f"wrote {GOLDEN}")
        return
    want = json.loads(GOLDEN.read_text())
    if (want["width"], want["height"], want["block"]) != (width, height, BLOCK):
        sys.exit("FAIL: image size differs from the reference")
    bad = [i for i, (a, b) in enumerate(zip(means, want["means"]))
           if abs(a - b) > ABSOLUTE + RELATIVE * abs(b)]
    if bad:
        worst = max(bad, key=lambda i: abs(means[i] - want["means"][i]))
        sys.exit(f"FAIL: {len(bad)} of {len(means)} values differ; worst "
                 f"{means[worst]:.4f} vs {want['means'][worst]:.4f}")
    print(f"ok: {len(means)} values match")


main()
