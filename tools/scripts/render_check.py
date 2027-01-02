#!/usr/bin/env python3
"""Render the maze in a Debug build and compare it to a saved reference.

Usage: python tools/scripts/render_check.py <build>/maze [--update]
                                            [--save-exact=DIR | --exact=DIR]
                                            [-- extra maze flags]

Runs `maze --capture-frames 120` from the build's maze folder, once per case,
and reads the linear scene image. A case is a set of extra maze flags: the
scene as it ships, and the scene with 8 point lights, which draws the point
light cube shadows. The reference (tests/golden/<case>.json) holds the mean of
each 50x50 pixel block, so it is a few KB and needs no image library. The check
fails when a block moves more than 3% (plus 0.01 for dark blocks), when the
image has a NaN or Inf, or when the image is nearly black. It also fails on a
Vulkan validation message, and on a build that does not run validation.

The reference depends on the GPU and driver. Run --update after a driver change.

The block check is coarse: a change that moves a block mean by less than 3%, such
as a lost bloom pass, passes. A capture is the same on every run on one GPU and
driver, so a refactor can use an exact check instead. --save-exact=DIR writes the
full image of each case to DIR before the change. --exact=DIR then fails on any
differing value and reports how many differ and the largest difference. The
images are big and depend on the GPU, so keep DIR out of the repository.
"""
import array
import json
import os
import re
import struct
import subprocess
import sys
import zlib
from pathlib import Path

GOLDEN_DIR = Path(__file__).resolve().parents[2] / "tests" / "golden"
CASES = {"scene": [], "lights": ["--capture-lights=8"]}
# What each case compares: the scene before post processing, the bloom image
# and the 8 bit image that reaches the screen. The first keeps the name of its
# case for its reference file, the others add the stage. The bloom image is
# nearly black in this scene (mean 4e-5), so only the exact check reads it.
STAGES = {"scene": "pfm", "bloom": "pfm", "backbuffer": "png"}
EXACT_ONLY = {"bloom"}
BLOCK = 50
RELATIVE = 0.03
ABSOLUTE = 0.01
MIN_MEAN = 0.01
EXECUTABLE = "maze.exe" if os.name == "nt" else "maze"
# Debug builds print the count at exit. Builds without validation do not.
VALIDATION_COUNT = re.compile(r"^Vulkan validation messages: (\d+)$", re.MULTILINE)
# The loader logs with the same prefix, but its messages do not count.
VALIDATION_LOG = re.compile(r"^[EW].*\[GPU\] \[(?!Loader Message\]).*$", re.MULTILINE)
MAX_LOG_LINES = 5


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


def read_png(path):
    """An 8 bit RGB PNG without interlacing, as floats from 0 to 1."""
    raw = Path(path).read_bytes()
    width, height, depth, kind, _, _, interlace = struct.unpack(">IIBBBBB", raw[16:29])
    assert (depth, kind, interlace) == (8, 2, 0), "expected 8 bit RGB, no interlace"
    chunks, pos = [], 8
    while pos < len(raw):
        size, name = struct.unpack(">I4s", raw[pos : pos + 8])
        if name == b"IDAT":
            chunks.append(raw[pos + 8 : pos + 8 + size])
        pos += 12 + size
    packed = zlib.decompress(b"".join(chunks))
    stride, bpp = width * 3, 3
    rows, prev = [], bytearray(stride)
    for y in range(height):
        start = y * (stride + 1)
        filt, line = packed[start], bytearray(packed[start + 1 : start + 1 + stride])
        for i in range(stride):
            a = line[i - bpp] if i >= bpp else 0
            b, c = prev[i], (prev[i - bpp] if i >= bpp else 0)
            if filt == 1:
                line[i] = (line[i] + a) & 255
            elif filt == 2:
                line[i] = (line[i] + b) & 255
            elif filt == 3:
                line[i] = (line[i] + (a + b) // 2) & 255
            elif filt == 4:
                pa, pb, pc = abs(b - c), abs(a - c), abs(a + b - 2 * c)
                pred = a if pa <= pb and pa <= pc else b if pb <= pc else c
                line[i] = (line[i] + pred) & 255
        rows.append(line)
        prev = line
    return width, height, array.array("f", (v / 255 for row in rows for v in row))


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


def check_exact(name, data, width, height, exact_dir, save):
    path = exact_dir / f"{name}.pfm"
    if save:
        exact_dir.mkdir(parents=True, exist_ok=True)
        with open(path, "wb") as f:
            f.write(f"PF\n{width} {height}\n-1\n".encode())
            f.write(data.tobytes())
        print(f"saved {path}")
        return True
    w, h, want = read_pfm(path)
    if (w, h) != (width, height):
        print(f"FAIL {name}: image size differs from {path}")
        return False
    bad = [i for i, (a, b) in enumerate(zip(data, want)) if a != b]
    if bad:
        worst = max(abs(data[i] - want[i]) for i in bad)
        print(f"FAIL {name}: {len(bad)} of {len(data)} values differ; "
              f"largest difference {worst:.6f}")
        return False
    print(f"ok {name}: exact, {len(data)} values equal")
    return True


def check_validation(name, run):
    count = VALIDATION_COUNT.search(run.stderr)
    if count is None:
        print(f"FAIL {name}: no validation count; use a Debug build")
        return False
    if int(count[1]) > 0:
        print(f"FAIL {name}: {count[1]} Vulkan validation messages",
              *VALIDATION_LOG.findall(run.stdout)[:MAX_LOG_LINES], sep="\n  ")
        return False
    print(f"ok {name}: 0 Vulkan validation messages")
    return True


def check(folder, name, flags, update, exact_dir=None, save=False):
    # Absolute, because Linux resolves a relative program path against cwd.
    run = subprocess.run(
        [str(folder.resolve() / EXECUTABLE), "--capture-frames", "120",
         "--capture-hidden", *flags],
        cwd=folder, timeout=300, capture_output=True, encoding="utf-8",
        errors="replace",
    )
    if run.returncode != 0:
        print(run.stderr, file=sys.stderr)
        run.check_returncode()
    if not check_validation(name, run):
        return False

    results = []
    for stage, kind in STAGES.items():
        if stage in EXACT_ONLY and exact_dir is None:
            continue
        stage_name = name if stage == "scene" else f"{name}-{stage}"
        path = folder / f"capture_{stage}_last.{kind}"
        results.append(check_stage(stage_name, path, kind, update, exact_dir, save))
    return all(results)


def check_stage(name, path, kind, update, exact_dir, save):
    width, height, data = read_pfm(path) if kind == "pfm" else read_png(path)
    if exact_dir is not None:
        return check_exact(name, data, width, height, exact_dir, save)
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
    exact = [a.split("=", 1)[1] for a in args if a.startswith("--exact=")]
    saved = [a.split("=", 1)[1] for a in args if a.startswith("--save-exact=")]
    exact_dir = Path((exact or saved)[0]) if exact or saved else None
    folder = Path([a for a in args if not a.startswith("--")][0])
    results = [check(folder, name, [*flags, *extra], update, exact_dir,
                     bool(saved))
               for name, flags in CASES.items()]
    sys.exit(0 if all(results) else 1)


main()
