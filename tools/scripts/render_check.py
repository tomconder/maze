#!/usr/bin/env python3
"""Render the maze in a Debug build and compare it to a saved reference.

Usage: python tools/scripts/render_check.py <build>/maze [--update]
                                            [-- extra maze.exe flags]

Runs `maze --capture-frames 120` from the build's maze folder, once per case,
and reads the linear scene image. A case is a set of extra maze flags: the
scene as it ships, and the scene with 8 point lights, which draws the point
light cube shadows. The reference (tests/golden/<case>.json) holds the mean of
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

GOLDEN_DIR = Path(__file__).resolve().parents[2] / "tests" / "golden"
CASES = {"scene": [], "lights": ["--capture-lights=8"]}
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


def check(folder, name, flags, update):
    subprocess.run(
        [str(folder / "maze.exe"), "--capture-frames", "120",
         "--capture-hidden", *flags],
        cwd=folder, check=True, timeout=300, stdout=subprocess.DEVNULL,
    )
    width, height, data = read_pfm(folder / "capture_scene_last.pfm")
    means = block_means(width, height, data)

    if any(v != v or abs(v) == float("inf") for v in means):
        sys.exit(f"FAIL {name}: the image has NaN or Inf")
    if sum(means) / len(means) < MIN_MEAN:
        sys.exit(f"FAIL {name}: the image is nearly black")
    golden = GOLDEN_DIR / f"{name}.json"
    if update:
        with open(golden, "w", encoding="utf-8", newline="\n") as f:
            json.dump({"width": width, "height": height, "block": BLOCK,
                       "means": means}, f)
            f.write("\n")
        print(f"wrote {golden}")
        return True
    want = json.loads(golden.read_text())
    if (want["width"], want["height"], want["block"]) != (width, height, BLOCK):
        print(f"FAIL {name}: image size differs from the reference")
        return False
    bad = [i for i, (a, b) in enumerate(zip(means, want["means"]))
           if abs(a - b) > ABSOLUTE + RELATIVE * abs(b)]
    if bad:
        worst = max(bad, key=lambda i: abs(means[i] - want["means"][i]))
        print(f"FAIL {name}: {len(bad)} of {len(means)} values differ; worst "
              f"{means[worst]:.4f} vs {want['means'][worst]:.4f}")
        return False
    print(f"ok {name}: {len(means)} values match")
    return True


def main():
    args = sys.argv[1:]
    extra = args[args.index("--") + 1 :] if "--" in args else []
    args = args[: args.index("--")] if "--" in args else args
    update = "--update" in args
    folder = Path([a for a in args if not a.startswith("--")][0])
    results = [check(folder, name, [*flags, *extra], update)
               for name, flags in CASES.items()]
    sys.exit(0 if all(results) else 1)


main()
