# Vulkan migration plan

## Goal

Return macOS support. macOS stops at OpenGL 4.1, and the renderer needs 4.5
(direct state access, compute, SSBOs). The route is Vulkan through MoltenVK
(Vulkan on top of Metal). When the migration is done, OpenGL is removed.

## Principles

* One backend at the end. Do not build a GL and Vulkan abstraction layer that
  supports both. Make the GL code Vulkan-shaped in place, then replace it.
* Every phase leaves a working GL build on Windows and Linux. Gate each phase
  with `python tools/scripts/render_check.py <build>/maze`.
* MoltenVK sets the limits. Retire its risks first (phase 0).

## Current state

* GL is contained. `game/src` and engine core make no raw GL calls. All GL is
  in `sponge/src/platform/opengl` and `sponge/src/render` (about 4,000 lines in
  the `.cpp` files).
* Game code includes `platform/opengl/...` and `render/...` types directly (`quad.hpp`,
  `bitmapfont.hpp`, `shader.hpp`, `rendererapi.hpp`, and others).
* Slang sources already use `[[vk::binding(n)]]`. No geometry shaders,
  atomics, wave operations or clip distances are used. Storage use is one
  RGBA16F write image and two SSBOs.
* `sponge/CMakeLists.txt` has an `APPLE` branch and `platform/osx/core` file
  shims.

## What makes the move hard

1. Global state calls: `setDepth`, `setAlphaBlend`, `setScissor`, cull
   toggles. Vulkan bakes these into pipelines.
2. Implicit sync. Compute passes (bloom, cluster assign), SSBOs and sampling
   the prepass depth need explicit barriers and image layouts.
3. Raw `uint32_t` texture ids reach game code (`bindTexture`,
   `Postpass::*Texture()`). Vulkan needs descriptors.
4. Shader reflection by name (`uniformLocations`, `UniformHandle` with a GL
   offset) depends on GL program reflection.
5. Conventions: GL clip depth is -1 to 1, scissor and readback origin is the
   bottom left, and the Y direction differs from Vulkan.
6. `glMultiDrawElementsBaseVertex` (cluster LOD), GL queries (timer,
   occlusion), the ImGui backend, and the swapchain and vsync path
   (`Application`, `Context`).
7. Render and update thread split. Pending flags for window changes need a
   rethink for swapchain recreation.

## MoltenVK risks

These come from Metal and MoltenVK limits. The spike must confirm each one.

1. Sampler limit. Metal allows 16 samplers per stage. `pbr.slang` binds up to
   slot 15 and likely uses more than 16 samplers. Use a few shared sampler
   objects with separate sampled images, not one sampler per texture.
2. Multi-draw. Vulkan has no direct multi-draw with base vertex. Use one
   `vkCmdDrawIndexed` per range, or indirect draws if `multiDrawIndirect` is
   reported.
3. Vulkan version. Dynamic rendering and synchronization2 need a recent
   MoltenVK. Check what the vcpkg port or SDK provides. Fall back to render
   pass objects if needed.
4. Formats. BC5 and BC7 sampling, the R16F cube map array, and the RGBA16F
   storage image need per device feature checks.
5. Texture views. Per cascade views of a 2D array need a view per layer.
6. No GL reference on a Mac. The golden capture comes from Windows or Linux.
   Compare with a tolerance for float differences.
7. Alternative. A Metal native route (SDL3 GPU, or wgpu with Slang emitting
   MSL) avoids MoltenVK. Revisit only if the phase 0 spike fails.

## Phases

### Phase 0: MoltenVK spike

Build a standalone sample, outside the engine. Open a GLFW window with
`GLFW_NO_API` and a MoltenVK swapchain. Test:

* compute write to an RGBA16F image
* SSBO written by compute and read by a fragment shader
* 2D array with per layer views
* R16F cube map array
* BC5 and BC7 sampling
* 16 or more sampled textures in one fragment shader
* indexed multi-draw
* timestamp query and occlusion query
* `pbr.slang` compiled to SPIR-V and run

Exit criterion: every item passes on Apple Silicon. Record the device limits
and the MoltenVK version. This phase needs a Mac.

### Phase 1: Isolate the seam (GL only)

* Add a `gpu` facade: `Shader`, `Texture`, `Buffer`, render targets. Game code
  includes only these headers.
* Replace `uint32_t` texture ids with a `TextureHandle` type.
* Move `Quad`, `BitmapFont` and `Sprite` to a draw list style API.

### Phase 2: Make state explicit (GL only)

* Replace `setDepth`, `setAlphaBlend`, `setScissor` and cull toggles with a
  `PipelineState` value passed per draw or per pass.
* Add `beginPass(targets, loadOps)` and `endPass()`. Each pass declares the
  textures it reads and writes. No `glBindFramebuffer` outside these calls.
* The pass order rules in the platform skill (prepass `LEQUAL`, no blend on
  velocity) become data in the pass setup.

### Phase 3: Make sync and bindings explicit (GL only)

* Move every uniform into blocks. Bind resources by set and slot. Remove
  `uniformLocations`.
* Bind textures through a small set of shared samplers and separate sampled
  images (MoltenVK risk 1).
* Add one `barrier(...)` call and use it wherever compute or a read after
  write needs it. In GL it maps to `glMemoryBarrier`.
* Adopt Vulkan conventions in GL: `glClipControl` with zero to one depth, and
  one Y and origin rule for the viewport, scissor and readback. Fix the
  shaders and `readTexture` once.
* Delete GPU resources after a delay of a few frames.

### Phase 4: Shader pipeline

* Emit SPIR-V from Slang. Pack it with reflection data in `shaders.spnga`.
* Keep GLSL output until the cutover.

### Phase 5: Vulkan backend (Windows first)

* Libraries: volk, vk-bootstrap, VMA, the ImGui Vulkan backend, Slang
  reflection.
* Order: instance and device, swapchain, upload and staging, textures and
  buffers, pipeline cache, simple passes (`quad`, `sprite`), then `pbr`,
  shadows, `taa`.
* Then GPU timer, occlusion queries, ImGui, capture and readback.
* Frames in flight with per frame ring buffers.

### Phase 6: macOS bring up

* vcpkg: `molten-vk` and the Vulkan loader, or the Vulkan SDK.
* Enable the portability subset extension and device features found in
  phase 0.
* Finish the `osx/` shims. Bundle the loader and the MoltenVK library in the
  app.
* Compare against the golden capture with a tolerance.

### Phase 7: Cutover

* Delete `platform/opengl`, glad and the GL debug code.
* Rename the directory to `vulkan`.
* Update the `platform-backends` and `architecture` skills and the invariants
  (the OpenGL 4.5 and direct state access rules).

## Other risks

* `pbr.slang` or the cube array shadow code may use GL only features. Not yet
  checked.
* EVSM precision and TAA behavior can change between drivers. Compare against
  golden captures on every target.
* Swapchain recreation (resize, fullscreen, vsync) moves into the render
  thread and replaces the current `RequestQueue` posts.

## Open decisions

* Test Mac: chip and macOS version (the spike needs one).
* Baseline: Vulkan 1.3 with dynamic rendering, or render pass objects.
* Multi-draw: loop of draws or indirect.
