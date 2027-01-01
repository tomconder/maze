# Maze

A game engine featuring a nice walk through a maze.

![work in progress](docs/docs/static/img/workinprogress.png "work in progress")

## Getting Started

For instructions on how to build and run the application, see
the [full documentation](https://tomconder.github.io/maze/).

## Background

This repository holds two programs and one tool:

* `sponge` is a game engine written in C++ with Vulkan. It runs on Windows and Linux.
* `maze` is a game built on `sponge`. The player walks through a maze.
* `yeschef` is a Rust tool that the build runs. It converts source assets (glTF models, textures, fonts, shaders) into the formats the engine reads.

To run the `yeschef` tests, build the `yeschef-test` target, for example `cmake --build out/build/windows-debug --target yeschef-test`. `cmake --workflow --preset windows-debug` (or `linux-debug`) configures, builds and runs them in one step. It sets `SLANG_DIR` and the library search path. To run `cargo` in `tools/yeschef` yourself, set `SLANG_DIR` to the vcpkg install folder of a configured preset, for example `out/build/windows-debug/vcpkg_installed/x64-windows-static-md`. On Windows, add its `bin` folder to `PATH` as well.

The engine code that does not depend on the platform is kept apart from the GLFW, Vulkan and OS code. The game is the test of the engine.

## Project Scope

The project covers a real-time 3D renderer and the systems a walkable game needs.

**Rendering**

* Physically based materials from glTF 2.0, with clear coat and diffuse transmission
* Point and directional lights with clustered light culling, and ImGui views of the cluster depth slices and lights per cluster
* Exponential variance shadow maps
* Bloom, SSAO, screen-space and planar reflections, and a reflection probe
* AgX, ACES, Filmic and Reinhard tone mapping
* FXAA and temporal anti-aliasing
* Frustum and occlusion culling

**Assets and build**

* Shaders in Slang, compiled at build time into one pack
* glTF models converted to an engine format, with BC7 and BC5 textures in KTX2

**Game systems**

* LCD subpixel text and a Yoga flexbox UI that scales with the window
* Options screen for display, keyboard and audio, with key rebinding and gamepad support
* Audio with miniaudio
* Tracy profiling and a Dear ImGui debug UI
