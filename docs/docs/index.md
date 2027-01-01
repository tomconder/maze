# Maze

A game engine featuring a nice walk through a maze.

![work in progress](static/img/workinprogress.png "work in progress")

## Features

* Vulkan and C++ for Windows and Linux
* Physically based rendering with glTF 2.0 materials, clear coat and diffuse transmission
* Point and directional lights with clustered light culling, and ImGui views of the cluster depth slices and lights per cluster
* Exponential variance shadow maps
* Bloom, SSAO, screen-space and planar reflections, reflection probe
* AgX, ACES, Filmic or Reinhard tone mapping
* FXAA or temporal anti-aliasing
* Frustum and occlusion culling
* Shaders in Slang, compiled at build time into one pack
* Build-time asset converter, yeschef, written in Rust: glTF models to an engine format, BC7 and BC5 textures in KTX2. See [Asset formats](asset.md).
* LCD subpixel text (skrifa, HarfRust) and Yoga flexbox UI that scales with the window
* Options screen for display, keyboard and audio, with key rebinding and gamepad support
* Audio with miniaudio
* Tracy profiling and Dear ImGui debug UI

## Project Organization

```
assets/          # game assets
docs/            # documentation
game/            # source files for maze
sponge/          # source files for sponge game engine
tools/           # tools and utility scripts, including yeschef, the Rust asset converter
```

## Installing

Clone this repository.

```
git clone https://github.com/tomconder/maze.git
```

### Install vcpkg

> The `VCPKG_ROOT` environment variable must be set so that CMake can find vcpkg to install dependencies for the build.

[Install vcpkg](https://github.com/microsoft/vcpkg#getting-started), a dependency and package manager for C++.

By far the quickest way to install vcpkg is to clone it into this project.

```
cd maze
git clone https://github.com/microsoft/vcpkg.git
cd vcpkg
bootstrap-vcpkg.bat
cd ..
setx VCPKG_ROOT vcpkg
```

If you installed vcpkg elsewhere, add an environment variable called `VCPKG_ROOT` that contains the location where you
installed vcpkg.

```
setx VCPKG_ROOT <path to vcpkg>
```

### Install CMake

Use a package manager to install [CMake](https://cmake.org/), a cross-platform build system, on your platform.
The project needs CMake 4.0 or later.

For example, on Windows use [WinGet](https://learn.microsoft.com/en-us/windows/package-manager/winget/) to install
CMake.

```
winget install cmake
```

### Install Rust

The build compiles the yeschef asset converter with cargo, so it needs [Rust](https://rustup.rs/) and libclang (LLVM).

## Building

Use a configuration preset to compile `maze`. Possible values are:

| Preset                    | Description                                    |
|---------------------------|------------------------------------------------|
| `linux-debug`             | Linux debug build                              |
| `linux-release`           | Linux release build                            |
| `linux-sanitize`          | Linux debug build with sanitizers              |
| `windows-debug`           | Windows debug build                            |
| `windows-release`         | Windows release build                          |
| `windows-release-capture` | Windows release build with the capture flags   |

Set `CMAKE_C_COMPILER_LAUNCHER=sccache` and `CMAKE_CXX_COMPILER_LAUNCHER=sccache` in the environment to cache compiles.

To use the preset on Windows:

```
cmake.exe -B build --preset windows-release
cmake.exe --build build --target game
```

## Running

On Windows, you can find the maze executable will be found in the build directory.

```
build\maze\maze.exe
```

macOS is not supported. Khronos no longer maintains MoltenVK, and KosmicKrisp does not support Intel Macs.
Support will wait for an Apple Silicon Mac to develop and test on.

Run `maze` from its own directory. It loads its assets from a path that is relative to the working directory. From any
other directory no assets load and the window stays grey.

Builds with `ENABLE_CAPTURE` (the debug presets) also take capture flags that render a fixed run, or one menu screen at any window size, and write the
results to files. See [Capture flags](capture.md).
