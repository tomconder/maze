Do not attribute AI in code comments, commit messages and pull request descriptions.

* Choose the simplest implementation that fully satisfies the requirements. Avoid speculative abstractions, configuration and indirection.
* Grow the system in layers, starting with the simplest version that works end to end, and add each new capability on top of a product that already works. Never trade a working product for unfinished complexity.
* Keep components modular and concerns clearly separated.
* Prefer established, well-maintained libraries and frameworks when they reduce overall complexity or improve reliability. Do not reimplement common functionality without a clear reason.
* Lean on the dependencies already in the project before writing your own implementation or adding packages. Do not assume a library lacks a capability without checking its documentation.
* Make architecture decisions for the long term. If the change in front of you only warrants a stopgap, take it and say so — name the ceiling and what would force the real fix. Flag the larger decision; do not fold it into the current change unasked.
* Study how established libraries and frameworks solve similar problems. Adopt their patterns and conventions rather than inventing an approach from scratch.

## Pull Requests

Also in `~/.claude/skills/writing-pr` (Claude Code skill); kept here so other agents see it.

* Don't write essays. Write a concise body.
* Use bullet points, code snippets, and Mermaid diagrams.
* For visual changes, show a before/after table with images.
* For benchmarks, show before/after tables (baseline from target branch).
* Merge with a merge commit. Every commit stays in history, so write each commit message to stand alone.
* For large or high-risk changes, write it like a technical blog post.
* Set the body with `gh pr create/edit --body-file <file>`. `--body -` does not read stdin; it sets the body to a literal `-`. Read the body back with `gh pr view <n> --json body -q .body`.

## Compaction

When compacting, keep the current task goal, files changed, commands run,
failing builds and exact errors, and decisions made. Drop old exploration
paths and repeated logs.

## Architecture

* `tools/yeschef/` — Rust workspace. `format` defines the baked file layout (see Global Invariants). `yeschef` is the asset converter the build runs: CLI, manifest, up-to-date checks, notices, the rayon job pool, every converter and `--verify`. CMake builds it with cargo, so a build needs Rust, libclang and the Slang from vcpkg; see `tools/yeschef/README.md`.
* `assets/shaders/slang/` — Slang sources. `yeschef --manifest` compiles every stage listed under `shaders` in `assets/manifest.yaml` to GLSL 450, column-major, into one `shaders/shaders.spnga`. `Shader` looks stages up by manifest name (`"pbr.vert"`), not by path.
* `MAZE_PACK_ASSETS` (CMake option, off by default in Debug and on in other build types): yeschef also writes the baked assets to `<build>/assets-pack` as `assets.spnidx` and `assets_NNN.spndat`, and that folder deploys in place of the loose baked files. Scene YAML and audio are in the pack. CMake caches the value the first time it configures a build folder with this option, and a later change of build type does not change it.
* No automated test suite. Verify with compile + run + `pre-commit.exe run --all-files`.

## Intent Layer

**Before modifying code in a subdirectory, read its AGENTS.md first** to understand local patterns and invariants.

* **Game**: `game/src/AGENTS.md` — maze layers, scenes, UI
* **Engine core**: `sponge/src/AGENTS.md` — platform-agnostic engine (layers, events, input types, Worker)
* **Platform backends**: `sponge/src/platform/AGENTS.md` — GLFW / OpenGL / OS-specific code

`CLAUDE.md` is a Claude Code pointer to this file. Do not duplicate rules there.

### Global Invariants

* `sponge/src/{core,debug,event,input,layer,logging,scene,thread}` must not call GLFW/GL/OS APIs — those go through `sponge/src/platform/`.
* No tool or persona names in code comments (`ponytail:`, agent names, etc.) — tag deliberate simplifications in plain words.
* Cluster grid and max-lights constants in `assets/shaders/slang/include/clustered.slang` must match `sponge/src/platform/opengl/scene/clusteredlights.hpp`.
* `maxCascades` in `assets/shaders/slang/include/shadows.slang` must match `ShadowMap::maxCascades` in `sponge/src/platform/opengl/scene/shadowmap.hpp`.
* `evsmExponent` in `assets/shaders/slang/include/shadows.slang` must match `ShadowMap::evsmExponent` in `sponge/src/platform/opengl/scene/shadowmap.hpp`.
* `maxPointShadows` in `assets/shaders/slang/include/shadows.slang` must match `PointShadowMap::maxLights` in `sponge/src/platform/opengl/scene/pointshadowmap.hpp`.
* `bakedFontSizes` in `game/src/ui/menufontsize.hpp` must match `fonts[].sizes` in `assets/manifest.yaml`. The font holds only those sizes; a text size outside the list draws nothing.
* Don't edit generated files in `out/` or 3rd-party files in `sponge/deps`.
* The baked-format readers in `sponge/src/scene/format/` (`archive`, `assetformat`, `font`, `ktx2`, `modeldata`, `readbytes`, `shaderpack`, `vertex`) must not include logging or other engine headers. They are plain readers of the files `yeschef` writes.
* `sponge/src/scene/format/assetlayout.generated.hpp` is generated by cbindgen from `tools/yeschef/format` (Rust). That crate defines the byte layout of the `.spnga` model container, the shader pack, the font file and the asset pack. Change the layout in the Rust source, then run `UPDATE_LAYOUT_HEADER=1 cargo test` in `tools/yeschef` to rewrite the header. `cargo test` fails when the header is stale. Bump `ASSET_VERSION`, `SHADERPACK_VERSION`, `FONT_VERSION` or `ARCHIVE_VERSION` in the same edit as any layout change.
* `PackedVertex`, `ClusterBounds`, `MeshCluster`, `UVTransform` and `MeshUVTransforms` stay hand-written because they use glm. `assetformat.hpp` asserts that each matches its generated twin, field by field.

## Building

Use a configuration preset to compile `maze` (list in `CMakePresets.json`).

These are configure presets. The only build presets are `windows-release`,
`osx-release` and `linux-release`, which build the matching `ci-*-release`
configuration. For any other configure preset, build its binary directory:

```
cmake --build out/build/ci-windows-debug
```

To use the preset on Windows:

```
cmake.exe -B build --preset windows-clang-release
cmake.exe --build build --target game
```

All Windows presets use LLVM `clang` (the GNU-style driver, not `clang-cl`) —
run both commands from a Developer Command Prompt, or `VsDevCmd.bat` first, so
`rc.exe`/`INCLUDE`/`LIB` are on `PATH`.

## Running

On Windows, the maze executable is in the build directory:

```
build\maze\maze.exe
```

Run it from its own directory. `File::getResourceDir()` returns the relative
path `assets` on Windows and Linux, so a different working directory loads no
assets and the window stays grey.

Or, for MacOS, the app bundle is in the build directory:

```
build/maze/maze.app
```

Debug capture flags and Linux leak checks: see `docs/capture-flags.md`. Run from the build directory.

Before you commit changes run the pre-commit script:

```
pre-commit.exe run --all-files
```

## vcpkg port updates
- When bumping a port, update the version, SHA512, port-version, and versions/ database, AND raise the `version>=` floors in the consuming project's vcpkg.json.
- Run `vcpkg x-add-version <port>` for a single port only. Never use `--all`, because it has truncated baseline.json before. Check `git diff versions/baseline.json` afterward.
- Open upstream PRs against microsoft/vcpkg (`--repo microsoft/vcpkg`), not against my fork.
- If a fix applies to every platform, remove stale baseline/ci entries for all triplets, not just Windows.
- Don't declare a dependent build failure out of scope without asking. Find the root cause first.
