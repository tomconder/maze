---
name: build-and-run
description: "Use to configure, build, run or pre-commit check the maze executable on Windows or Linux."
---

# Building

Use a configuration preset to compile `maze` (list in `CMakePresets.json`).

These are configure presets, and each builds into `out/build/<preset>`:

```
cmake --preset windows-debug
cmake --build out/build/windows-debug
```

To cache compiles, use `windows-debug-sccache`, `windows-release-sccache`,
`linux-debug-sccache` or `linux-release-sccache`
(sccache must be on `PATH`), or set `CMAKE_C_COMPILER_LAUNCHER=sccache` and
`CMAKE_CXX_COMPILER_LAUNCHER=sccache` in the environment first. CI does the latter.

To use the preset on Windows:

```
cmake.exe -B build --preset windows-release
cmake.exe --build build --target game
```

All Windows presets use LLVM `clang` (the GNU-style driver, not `clang-cl`) —
run both commands from a Developer Command Prompt, or `VsDevCmd.bat` first, so
`rc.exe`/`INCLUDE`/`LIB` are on `PATH`.

# Running

On Windows, the maze executable is in the build directory:

```
build\maze\maze.exe
```

Run it from its own directory. `File::getResourceDir()` returns the relative
path `assets` on Windows and Linux, so a different working directory loads no
assets and the window stays grey.

Debug capture flags and Linux leak checks: see `docs/capture-flags.md`. Run from the build directory.

To check a menu without a window, build Debug (or any build with `ENABLE_CAPTURE`) and run `maze.exe --capture-menu=display --capture-hidden`. It writes `capture_menu_<name>.png` to the working directory and exits. Names: `intro`, `exit`, `display`, `keyboard`, `audio`, `confirm`, `reset`. Builds without `ENABLE_CAPTURE` ignore the flag. To capture from an optimized build, configure `windows-release-capture` (or add `-DENABLE_CAPTURE=ON`); use it for CPU times, not for `render_check.py`.

# Before you commit

Run the pre-commit script:

```
pre-commit.exe run --all-files
```
