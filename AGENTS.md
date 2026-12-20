Do not attribute AI in code comments, commit messages and pull request descriptions.

* Choose the simplest implementation that fully satisfies the requirements. Avoid speculative abstractions, configuration and indirection.
* Grow the system in layers, starting with the simplest version that works end to end, and add each new capability on top of a product that already works. Never trade a working product for unfinished complexity.
* Keep components modular and concerns clearly separated.
* Prefer established, well-maintained libraries and frameworks when they reduce overall complexity or improve reliability. Do not reimplement common functionality without a clear reason.
* Lean on the dependencies already in the project before writing your own implementation or adding packages. Do not assume a library lacks a capability without checking its documentation.
* Make architecture decisions for the long term. If the change in front of you only warrants a stopgap, take it and say so — name the ceiling and what would force the real fix. Flag the larger decision; do not fold it into the current change unasked.
* Study how established libraries and frameworks solve similar problems. Adopt their patterns and conventions rather than inventing an approach from scratch.

## Compaction

When compacting, keep the current task goal, files changed, commands run,
failing builds and exact errors, and decisions made. Drop old exploration
paths and repeated logs.

## Skills

Skills are in `agents/skills/<name>/SKILL.md`. Read the matching skill before you start.

* `architecture` — yeschef, asset pack, shaders, global invariants. Read before any cross-cutting change.
* `game` — before you change `game/src`
* `engine-core` — before you change `sponge/src` outside `platform/`, `gpu/`, `render/`, `audio/` and `imgui/`
* `platform-backends` — before you change `sponge/src/{platform,render,audio,imgui}`
* `build-and-run` — configure, build, run, pre-commit
* `pull-requests` — PR title, body and merge
* `vcpkg-port-updates` — port bumps and upstream PRs
