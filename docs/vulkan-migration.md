# Vulkan migration plan

## Goal

Move the renderer on Windows and Linux from OpenGL 4.5 to Vulkan. When the
migration is done, OpenGL is removed.

## macOS

macOS is not supported and is not a goal of this migration. Do not add macOS
support until there is an Arm based (Apple Silicon) Mac to develop and test
on. Khronos no longer maintains MoltenVK, and KosmicKrisp does not support
Intel Macs.

## Principles

* One backend at the end. Do not build a GL and Vulkan abstraction layer that
  supports both. Make the GL code Vulkan-shaped in place, then replace it.
* Every phase leaves a working GL build on Windows and Linux. Gate each phase
  with `python tools/scripts/render_check.py <build>/maze`. The script runs
  `maze.exe`, so the gate works only on Windows until that is fixed.

## Current state

As of December 2026.

* GL is contained. `game/src` and engine core make no raw GL calls. All GL is
  in `sponge/src/gpu` and `sponge/src/render`.
* Game code reaches the GPU only through `gpu/` and `render/`. Textures are
  `TextureHandle` values and 2D draws go through `DrawList`.
* Phase 1 is mostly done. `PipelineState`, `beginPass` and `endPass` are in.
  `PassInfo` does not yet declare the textures a pass reads and writes.
* Phase 2 is open. Shaders still use loose `uniform` globals, and there is no
  `glClipControl`.
* Slang sources use `[[vk::binding(n)]]`. No geometry shaders, atomics, wave
  operations or clip distances are used. Storage use is one RGBA16F write
  image and SSBOs for lights, clusters and cube instances.

## What makes the move hard

1. Global state calls: `setDepth`, `setAlphaBlend`, `setScissor`, cull
   toggles. Vulkan bakes these into pipelines.
2. Implicit sync. Compute passes (bloom, cluster assign), SSBOs and sampling
   the prepass depth need explicit barriers and image layouts.
3. Game code passes textures as `TextureHandle` to `bindTexture`. Vulkan
   needs descriptors behind it.
4. Shader reflection by name (`uniformLocations`, `UniformHandle` with a GL
   offset) depends on GL program reflection.
5. Conventions: GL clip depth is -1 to 1, scissor and readback origin is the
   bottom left, and the Y direction differs from Vulkan.
6. `glMultiDrawElementsBaseVertex` (cluster LOD), GL queries (timer,
   occlusion), the ImGui backend, and the swapchain and vsync path
   (`Application`, `Context`).
7. Render and update thread split. Pending flags for window changes need a
   rethink for swapchain recreation.

## Phases

### Phase 1: Make state explicit (GL only)

* Replace `setDepth`, `setAlphaBlend`, `setScissor` and cull toggles with a
  `PipelineState` value passed per draw or per pass.
* Add `beginPass(targets, loadOps)` and `endPass()`. Each pass declares the
  textures it reads and writes. No `glBindFramebuffer` outside these calls.
* The pass order rules in the platform skill (prepass `LEQUAL`, no blend on
  velocity) become data in the pass setup.

### Phase 2: Make sync and bindings explicit (GL only)

* Move every uniform into blocks. Bind resources by set and slot. Remove
  `uniformLocations`.
* Add one `barrier(...)` call and use it wherever compute or a read after
  write needs it. In GL it maps to `glMemoryBarrier`.
* Adopt Vulkan conventions in GL: `glClipControl` with zero to one depth, and
  one Y and origin rule for the viewport, scissor and readback. Fix the
  shaders and `readTexture` once.
* Delete GPU resources after a delay of a few frames.

### Phase 3: Shader pipeline

* Emit SPIR-V from Slang. Pack it with reflection data in `shaders.spnga`.
* Keep GLSL output until the cutover.

### Phase 4: Vulkan backend (Windows first, then Linux)

* Libraries: volk, vk-bootstrap, VMA, the ImGui Vulkan backend, Slang
  reflection.
* Order: instance and device, swapchain, upload and staging, textures and
  buffers, pipeline cache, simple passes (`quad`, `sprite`), then `pbr`,
  shadows, `taa`.
* Then GPU timer, occlusion queries, ImGui, capture and readback.
* Frames in flight with per frame ring buffers.

### Phase 5: Cutover

* Delete the GL code in `gpu/`, glad and the GL debug code.
* Rename the directory to `vulkan`.
* Update the `platform-backends` and `architecture` skills and the invariants
  (the OpenGL 4.5 and direct state access rules).

## Other risks

* Multi-draw. Vulkan has no direct multi-draw with base vertex. Use one
  `vkCmdDrawIndexed` per range, or indirect draws if `multiDrawIndirect` is
  reported.
* Formats. BC5 and BC7 sampling, the R16F cube map array and the RGBA16F
  storage image need per device feature checks.
* Texture views. Per cascade views of a 2D array need a view per layer.
* `pbr.slang` or the cube array shadow code may use GL only features. Not yet
  checked.
* EVSM precision and TAA behavior can change between drivers. Compare against
  golden captures on every target.
* Swapchain recreation (resize, fullscreen, vsync) moves into the render
  thread and replaces the current `RequestQueue` posts.

## Open decisions

* Multi-draw: loop of draws or indirect.

## Decided

* Baseline: Vulkan 1.3 with dynamic rendering. No render pass object fallback.
