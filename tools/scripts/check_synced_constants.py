#!/usr/bin/env python3
"""Fail when a constant that C++ and Slang (or the manifest) both define differs."""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SLANG = "assets/shaders/slang/include/"
LIGHT = "sponge/src/render/light/"


def number(path: str, pattern: str) -> float:
    text = (ROOT / path).read_text(encoding="utf-8")
    match = re.search(pattern, text)
    if not match:
        sys.exit(f"{path}: no match for {pattern}")
    return float(match.group(1).rstrip("Ff"))


def integer_list(path: str, pattern: str) -> list[int]:
    text = (ROOT / path).read_text(encoding="utf-8")
    match = re.search(pattern, text, re.S)
    if not match:
        sys.exit(f"{path}: no match for {pattern}")
    return [int(n) for n in re.findall(r"\d+", match.group(1))]


# (name, slang value, c++ value)
PAIRS = [
    (
        f"TILES_{axis}",
        number(SLANG + "clustered.slang", rf"TILES_{axis}\s*=\s*(\d+)"),
        number(LIGHT + "clusteredlights.hpp", rf"tiles{axis}\s*=\s*(\d+)"),
    )
    for axis in "XYZ"
] + [
    (
        "MAX_LIGHTS_PER_CLUSTER",
        number(SLANG + "clustered.slang", r"MAX_LIGHTS_PER_CLUSTER\s*=\s*(\d+)"),
        number(LIGHT + "clusteredlights.hpp", r"\bmaxLights\s*=\s*(\d+)"),
    ),
    (
        "maxCascades",
        number(SLANG + "shadows.slang", r"maxCascades\s*=\s*(\d+)"),
        number(LIGHT + "shadowmap.hpp", r"maxCascades\s*=\s*(\d+)"),
    ),
    (
        "evsmExponent",
        number(SLANG + "shadows.slang", r"evsmExponent\s*=\s*([\d.]+)"),
        number(LIGHT + "shadowmap.hpp", r"evsmExponent\s*=\s*([\d.]+)"),
    ),
    (
        "maxPointShadows",
        number(SLANG + "shadows.slang", r"maxPointShadows\s*=\s*(\d+)"),
        number(LIGHT + "pointshadowmap.hpp", r"maxLights\s*=\s*(\d+)"),
    ),
    (
        "noObjectMotion",
        number("assets/shaders/slang/taa.slang", r"noObjectMotion\s*=\s*([\d.]+)"),
        number("sponge/src/render/visibility/depthprepass.hpp", r"noObjectMotion\s*=\s*([\d.]+)"),
    ),
]

PAIRS_LISTS = [
    (
        "bakedFontSizes",
        integer_list("game/src/ui/menufontsize.hpp", r"bakedFontSizes\s*=\s*\{(.*?)\}"),
        integer_list("assets/manifest.yaml", r"sizes:\s*\[(.*?)\]"),
    )
]

bad = [f"{n}: slang/manifest={a} c++={b}" for n, a, b in PAIRS if a != b]
bad += [f"{n}: {a} != {b}" for n, a, b in PAIRS_LISTS if a != b]
if bad:
    sys.exit("Synced constants differ:\n" + "\n".join(bad))
print(f"{len(PAIRS) + len(PAIRS_LISTS)} synced constants match")
