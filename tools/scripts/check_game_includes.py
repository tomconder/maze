#!/usr/bin/env python3
"""Fail when game code includes a GPU or platform header that is not allowed.

Game code reaches the GPU through gpu/ and render/, and never includes GLFW or
glad. The lists below hold the gpu/ and platform/ headers game code still
includes. Remove a line when its last include goes. Do not add one: put a type
behind gpu/ or render/ instead.
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]

ALLOWED = {
    "gpu/assetmanager.hpp",
    "gpu/commands.hpp",
    "gpu/debug/gputimer.hpp",
    "gpu/readback.hpp",
    "gpu/scenetarget.hpp",
    "gpu/shader.hpp",
    "gpu/texturehandle.hpp",
    "platform/glfw/core/application.hpp",
    "platform/glfw/core/inputmanager.hpp",
}

INCLUDE = re.compile(r'^\s*#\s*include\s+([<"])([^>"]+)[>"]')
FORBIDDEN_ANGLE = ("GLFW/", "glad/")


def main() -> int:
    failures = []
    for path in sorted((ROOT / "game" / "src").rglob("*")):
        if path.suffix not in (".cpp", ".hpp"):
            continue
        text = path.read_text(encoding="utf-8")
        for number, line in enumerate(text.splitlines(), 1):
            match = INCLUDE.match(line)
            if not match:
                continue
            kind, header = match.groups()
            bad = (
                header.startswith(FORBIDDEN_ANGLE)
                if kind == "<"
                else header.startswith(("gpu/", "platform/")) and header not in ALLOWED
            )
            if bad:
                failures.append(f"{path.relative_to(ROOT)}:{number}: {header}")
    if failures:
        print("Game code may not include these headers:", *failures, sep="\n  ")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
