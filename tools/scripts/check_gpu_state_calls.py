#!/usr/bin/env python3
"""Fail when render or game code sets GL pipeline state or binds a framebuffer.

State goes through gpu/commands.hpp and render targets through gpu/pass.hpp,
so a backend can track the state and replace the calls. Only gpu/ calls GL for
these.
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
DIRECTORIES = ["sponge/src/render", "game/src"]

CALLS = (
    "glBindFramebuffer|glViewport|glScissor|glIsEnabled|glDepthFunc|glDepthMask"
    "|glColorMask|glColorMaski|glBlendFunc[A-Za-z]*|glBlendEquation[A-Za-z]*"
    "|glCullFace|glFrontFace|glPolygonOffset"
)
CAPABILITIES = "DEPTH_TEST|BLEND|CULL_FACE|SCISSOR_TEST|POLYGON_OFFSET_FILL|STENCIL_TEST"
FORBIDDEN = re.compile(
    rf"\b(?:(?:{CALLS})\s*\(|gl(?:Enable|Disable)\s*\(\s*GL_(?:{CAPABILITIES})\b"
    rf"|glGetIntegerv\s*\(\s*GL_VIEWPORT\b)"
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
                match = FORBIDDEN.search(line)
                if match:
                    failures.append(f"{path.relative_to(ROOT)}:{number}: {match.group(0)}")
    if failures:
        print(
            "Set the state with gpu/commands.hpp and bind targets with gpu/pass.hpp:",
            *failures,
            sep="\n  ",
        )
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
