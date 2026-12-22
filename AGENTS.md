Do not attribute AI in code comments, commit messages and pull request descriptions.

* Choose the simplest implementation that fully satisfies the requirements. Avoid speculative abstractions, configuration and indirection.
* Grow the system in layers, starting with the simplest version that works end to end, and add each new capability on top of a product that already works. Never trade a working product for unfinished complexity.
* Keep components modular and concerns clearly separated.
* Prefer established, well-maintained libraries and frameworks when they reduce overall complexity or improve reliability. Do not reimplement common functionality without a clear reason.
* Lean on the dependencies already in the project before writing your own implementation or adding packages. Do not assume a library lacks a capability without checking its documentation.
* Make architecture decisions for the long term. If the change in front of you only warrants a stopgap, take it and say so — name the ceiling and what would force the real fix. Flag the larger decision; do not fold it into the current change unasked.
* Study how established libraries and frameworks solve similar problems. Adopt their patterns and conventions rather than inventing an approach from scratch.

## Communication

* Use as few words as possible in comments, commit messages and replies. Pick each word with care.
* No praise or superlatives. State the facts.

## Code style

* Name recurring or meaningful magic numbers and strings with constants or enums. Keep self-explanatory one-off values inline. Always name values that come from a spec (e.g. HTTP 200).
* Use enums, not booleans, for function parameters.
* Keep function names under 30 characters.
* Reduce indentation. Use early return and `continue` instead of nesting.
* Always use `{}`, even for one-line `if`.
* Separate logical blocks with empty lines.
* Comment what a block does and why. Keep it short. Use examples. Use ASCII drawings for whole systems.

## Design

* Keep fields and functions private unless the design requires external access. Ask before widening any access modifier.
* Encapsulate low-level mechanics (raw hardware I/O, sockets, parsing) in a driver or abstraction layer. Expose domain-level APIs above it.
* Each layer talks only to the layer directly below it. Do not bypass layers (e.g. UI calling a database or raw driver).
* Do not touch code unrelated to the feature. Do not add comments to code you did not write or change. Keep changed lines to a minimum.

## Bug fixes

Write a test that reproduces the bug first. Confirm it fails. Then write the fix. Confirm the test passes.

## Commit messages

1. Separate subject and body with one blank line.
2. Subject: 50 characters or fewer (72 is the hard limit).
3. Capitalize the subject.
4. No period at the end of the subject.
5. Imperative mood. It must complete: "If applied, this commit will <subject>".
6. Wrap the body at 72 characters.
7. The body explains what and why, not how.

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
