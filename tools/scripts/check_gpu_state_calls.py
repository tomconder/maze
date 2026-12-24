#!/usr/bin/env python3
"""Fail when render or game code calls Vulkan, includes a Vulkan header, or reads
or builds a handle from a raw id.

State goes through gpu/commands.hpp and render targets through gpu/pass.hpp,
so a backend can track the state and replace the calls. Only gpu/ calls Vulkan.
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
DIRECTORIES = ["sponge/src/render", "game/src"]

ANY_CALL = re.compile(
    r"\bhandle\(\)\.id\b"
    r"|\b(?:Texture|Framebuffer)Handle\s*\{\s*[A-Za-z0-9_]"
    r"|\bvk[A-Z][A-Za-z0-9]*\s*\("
    r"|#include\s+[<\"](?:vulkan/|gpu/vulkan/)"
)


def main() -> int:
    failures = []
    for directory in DIRECTORIES:
        for path in sorted((ROOT / directory).rglob("*")):
            if path.suffix not in (".cpp", ".hpp"):
                continue
            lines = path.read_text(encoding="utf-8").splitlines()
            for number, line in enumerate(lines, 1):
                if line.lstrip().startswith("//"):
                    continue
                match = ANY_CALL.search(line)
                if match:
                    failures.append(f"{path.relative_to(ROOT)}:{number}: {match.group(0)}")
    if failures:
        print(
            "Call Vulkan only in gpu/. Set the state with gpu/commands.hpp and bind targets with gpu/pass.hpp:",
            *failures,
            sep="\n  ",
        )
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
