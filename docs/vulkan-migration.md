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

* One backend at the end. Phases 1 to 3 make the GL code Vulkan-shaped in
  place. Phase 4b adds `gpu/vulkan` next to `gpu/gl` behind one header set, so
  the game runs at every slice. Phase 5 deletes `gpu/gl`.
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
  write needs it. In GL it maps to `glMemoryBarrier`. A Debug build asserts
  that each compute write gets its barrier before the next shader is bound.
* Adopt Vulkan conventions in GL: `glClipControl` with zero to one depth, and
  one Y and origin rule for the viewport, scissor and readback. Fix the
  shaders and `readTexture` once.
  The Y rule needs no shader change. Row 0 of a render target is at NDC
  y = -1 in GL (lower left origin) and in Vulkan with a positive viewport, so
  offscreen passes, UVs and `SV_Position.y` agree in both. The rule is:
  * Offscreen passes use the viewport as it is. The swapchain pass in Vulkan
    uses a negative height viewport (core in 1.1), so the picture is upright
    and no matrix or shader changes.
  * No shader that draws to the swapchain may use `SV_Position.y` as a
    texture row. The scene, SSAO and cluster lookups all draw offscreen.
  * Scissor rectangles are measured from the top left of the viewport. The
    GL backend converts. Viewports start at (0, 0).
  * `Image` rows and `readBackBuffer()` start at row 0 of the memory, the
    bottom of the picture. The Vulkan swapchain read flips its rows to match.
  * Winding: the Vulkan swapchain pass flips `frontFace` with its viewport.
* Delete GPU resources after a delay of a few frames (`gpu::destroyLater`).

### Phase 3: Shader pipeline

* Emit SPIR-V from Slang. Pack it in `shaders.spnga` next to the GLSL. The
  pack has a magic and a version. Reflection runs at load time in the Vulkan
  backend with `spirv-reflect`, not in the pack. Vulkan must use the
  reflected binding for each uniform block, not the block index that
  `Shader::initUBO` sets for GL.
* Keep GLSL output until the cutover.

### Phase 4: Vulkan backend (Windows first, then Linux)

* Libraries: the Vulkan loader, vk-bootstrap, VMA, the ImGui Vulkan backend,
  Slang reflection. volk is not used, see the ImGui item below.
* Order: instance and device, swapchain, upload and staging, textures and
  buffers, pipeline cache, simple passes (`quad`, `sprite`), then `pbr`,
  shadows, `taa`.
* Then GPU timer, occlusion queries, ImGui, capture and readback.
* Frames in flight with per frame ring buffers.
* Required device features, found by creating every shader module under
  validation: `shaderDemoteToHelperInvocation` (`discard`) and
  `shaderDrawParameters` (`SV_InstanceID`; Slang subtracts the base instance,
  so `firstInstance` need not be 0), plus dynamic rendering and
  synchronization2, `dualSrcBlend` (text, see below) and `imageCubeArray`
  (`pbr` samples the point shadow maps as a cube map array; found by
  validation).
* Text blend: `text.frag` writes coverage to a second output (location 0,
  index 1). The pipeline uses `SRC1_COLOR` and `ONE_MINUS_SRC1_COLOR` for
  colour and `SRC1_ALPHA` and `ONE_MINUS_SRC1_ALPHA` for alpha, as the GL
  `glBlendFunc` does. `dualSrcBlend` is a core feature, but not on every
  device: check `maxFragmentDualSrcAttachments` for Linux and mobile, and
  plan a fallback (two draws) if a target lacks it.
* Pipelines are built from SPIR-V reflection: the descriptor set layout, the
  vertex input and the uniform block member offsets. No hand written layout.
  The `vulkan_skeleton` checks cover `quad` and `sprite` in both render
  targets (offscreen and swapchain) with a pixel readback.
  The tool was removed in Phase 5; it stays in git history.
* Winding: a face that is counter clockwise in the picture (y up) is a front
  face in both targets. Vulkan judges winding in framebuffer space, so the
  offscreen pipeline uses `frontFace` clockwise and the swapchain pipeline,
  with its negative viewport, uses counter clockwise. Found by a failing cull
  check, not from the spec: do not set `frontFace` by hand.
* Pipeline cache: one `VkPipelineCache` for every pipeline, loaded from a file
  at start and saved at exit. The driver drops data from another driver or
  version, so a stale or corrupt file costs only a cold start. The file must
  never decide whether the run works. Where the file lives (user cache
  directory) is for Phase 5.
* Swapchain rebuild: on `VK_ERROR_OUT_OF_DATE_KHR`, on `VK_SUBOPTIMAL_KHR`, and
  when the framebuffer size differs from the size the swapchain was built for
  (Windows does not always report out of date). Rebuild with the old swapchain
  handle, then destroy the old swapchain, its image views and its present
  semaphores. A minimized window (size 0) draws nothing and waits for events.
  Anything built from the extent (here the projection) is rebuilt too.
  Stopgap: the rebuild waits for the device to go idle. Without that wait,
  validation reports the swapchain and semaphores as still in use.
* `pbr` binds 15 resources: one uniform block, three storage buffers, and
  samplers for 2D, 2D array, cube and cube array images. The skeleton binds
  each by its reflected name and makes the image views from the reflected view
  type. `SV_IsFrontFace` follows the pipeline front face rule in both targets
  (checked with a lit and an unlit face), so double sided meshes light the
  right side.
* Depth: `D32_SFLOAT`, zero to one, compare `LESS`, clear to 1.
* Sprite sampling: texture row 0 is the bottom edge, as in GL.
* Open: the swapchain format is the default (sRGB). Decide it before `pbr`.
  `text.frag` needs dual source blending (`dualSrcBlend`), not yet checked.

### Phase 4b: Engine backend

The skeleton proves the Vulkan pieces. The engine still calls GL in 33 files
(about 300 calls: 105 in `render/`, the rest in `gpu/`). Phase 5 cannot start
before the engine runs on Vulkan.

* Step 1 (works on GL, gate `render_check.py`): `render/` stops calling GL.
  Each call moves behind a `gpu/` function. Exit: zero `gl` calls under
  `render/` and `game/`; golden captures difference 0.
  * Done in code: zero `gl` calls and GL includes there, enforced by
    `tools/scripts/check_gpu_state_calls.py`. The classes are in the
    `platform-backends` skill. `multiDrawIndexed` takes a list of ranges, so
    a backend with no multi draw loops (the multi-draw decision stays open).
  * The block check misses small changes. `render_check.py --save-exact=DIR`
    and `--exact=DIR` compare every value; a capture is identical on every
    run on one GPU. It sees a lost velocity attachment and a wrong noise
    wrap.
  * `render_check.py` now compares three images per case: the linear scene,
    the 8 bit back buffer that reaches the screen (new references
    `scene-backbuffer.json` and `lights-backbuffer.json`), and in the exact
    mode the bloom image, which is nearly black in this scene (mean 4e-5) and
    too faint for the block check. With `--exact`, `--capture-off=bloom`,
    `aa` and `ssao` each change the back buffer and a lost bloom image bind
    fails. The block check on the back buffer does not see bloom or edge
    anti-aliasing: both move block means by less than 3%. A lost FXAA
    texture bind is not seen by any check, which suggests FXAA is not the
    active anti-aliasing here (not confirmed).
  * Handles: `TextureHandle` and `FramebufferHandle` are opaque ids outside
    `gpu/`. No `render/` or `game/` code reads or builds one from a raw id; the
    hook fails on it. The one reader was the ImGui texture list, which now
    calls `Texture::imguiTextureId()`. A Vulkan backend keeps a table from id
    to object, so the handle types stay as they are. Step 1 is done.
* Step 2, slice 1 done: the GL sources moved to `gpu/gl/` (the headers stay
  in `gpu/`) and the CMake cache `GPU_BACKEND` (only `GL`) picks the
  directory. No behaviour change: the exact check equals the baseline.
* Step 2, slice 2 done: `GPU_BACKEND=VULKAN` (preset `windows-debug-vkbackend`,
  ImGui off). `gpu/vulkan/context.cpp` makes the instance with validation,
  the surface, the device with the skeleton's features, VMA, per frame
  command buffers, fences and semaphores, and the swapchain. A frame clears
  the swapchain to the clear colour and presents it. `Context::setVerticalSync`
  replaces `glfwSwapInterval` (present mode FIFO or IMMEDIATE, rebuild at the
  next frame). `Application::shutdown` resets the context before the window:
  without that the exit crashed (access violation). `gpu/vulkan/stubs.cpp`
  holds 109 no-op definitions, listed by the linker, so the game links. It
  is a stopgap: nothing draws until they are replaced. The game on Vulkan
  runs to a clean exit: 0 validation messages and 0 live VMA allocations;
  dropping the acquire semaphore wait gives 40 messages. Limits:
  * The run does not end by itself. `--capture-frames` stalls after about 50
    frames because the loading handshake between threads needs real GPU
    objects. Close the window to end the run. Check `Vulkan validation
    messages:` on stderr and `Vulkan live allocations at exit:` in the log.
  * The skeleton and this context repeat the instance, device and swapchain
    code. The skeleton goes when the backend replaces its checks.
  * A resize rebuilds the swapchain with a device wait (stopgap, as in the
    skeleton). Fullscreen is not tested.
  * The swapchain format is the default (sRGB). The decision stays open.
  * Order of destruction: GPU objects must go before the context. The
    stubs hide this today.
* Step 2, slice 3 done: real `VertexBuffer`, `IndexBuffer`, `SSBO`,
  `VertexArray` and the deletion queue in `gpu/vulkan/`. `resources.cpp`
  keeps the table from the opaque id to the `VkBuffer` and VMA allocation.
  A `VertexArray` keeps the ids of its two buffers, and the layout stays in
  the class. Deletion waits `deletionDelayFrames` as on GL. The stubs are
  down to 90. The run is clean: exit 0, 0 validation messages. The GL exact
  check equals the baseline. Limits:
  * Every buffer is host visible and mapped, and `update` writes straight to
    it. A write to a buffer the GPU still reads is a race. The real fix:
    static data in device memory behind a staging copy, and one copy per
    frame in flight for data that changes each frame. It needs the command
    layer. `SSBO::bindBase` does nothing until `Shader` has descriptor sets.
  * The tables never die, because a static object (the bitmap font) frees
    its buffers after the static destructors of the file. A static crashed
    the exit when the tables were plain statics.
  * `Vulkan live allocations at exit` is 94, not 0: objects owned by statics
    and by members of `Application` outlive the device. The count is not a
    leak gate until the order of destruction is fixed.
* Step 2, slice 4 done: the frame and the passes on the default framebuffer.
  `frameCommands()` opens the slot's command buffer at the first use. The
  first pass on target 0 (or `flip`, if none) acquires the swapchain image;
  `beginPass` starts dynamic rendering with a negative height viewport (the Y
  rule), `endPass` ends it, and `flip` submits and presents. `commands.cpp`
  tracks the state (`apply`, `currentState`, the setters) and records the
  viewport and scissor into the open pass. The stubs are down to 80. The run
  is clean (exit 0, 0 validation messages). Without `vkCmdEndRendering` it
  gives validation errors, so the count sees the pass. Limits:
  * A pass on an offscreen target sets the state and draws nothing. Targets
    come with the textures.
  * A target 0 pass inside another one keeps the rendering that is open and
    its clear is ignored.
  * Nothing reads the state yet: pipelines come with `Shader`. The front face
    flip for the swapchain pass belongs there.
  * Not shown: that the game's own passes (and not only the clear in
    `flip`) reach `beginBackbufferRendering`.
* Step 2, slice 5 done: `Texture` from KTX2 on Vulkan (`images.cpp`,
  `texture.cpp`). `createTexture2D` makes a device image, fills every mip
  level through a staging buffer, and moves it to the shader read layout.
  A sampler per image: linear with the file's mips and repeat, or nearest and
  clamped for `Pixelated`. Three byte pixels get an alpha channel on the CPU.
  `bindTexture` records the id per unit. The stubs are down to 76. The run
  shows 3 more live images at exit, 0 validation messages; a wrong copy
  layout gives validation errors. Limits:
  * `submitOnce` waits for the GPU on every upload (stopgap). The ceiling is
    a loading thread that stalls on large packs; the fix is a batch and a
    timeline semaphore. A queue mutex guards the shared queue.
  * The buffers of slice 3 still write through host memory: no change yet.
  * No test shows that a sample reads the right pixels: no shader runs.
* Step 2, slice 6 done: `RenderTarget`, `SceneTarget`, the framebuffer table
  and offscreen passes (`images.cpp`, `targets.cpp`, `pass.cpp`). An
  attachment image rests in the sampled layout. A pass moves it to the
  attachment layout and back, and the image table tracks the layout. One
  rendering is open at a time, so a pass inside a pass suspends the outer one
  and resumes it with load at `endPass`. `SceneTarget::copyColor` is a
  `vkCmdCopyImage` that suspends the pass it runs in. Formats: three channel
  colour is RGBA16F; depth is D32F, because D24 is optional in Vulkan. The
  stubs are down to 66. Checks:
  * The game never reaches `beginPass` in the Vulkan run yet (loading does
    not finish while shaders are stubs), so the game does not test this
    code. A temporary self-test (not in the tree) ran two targets, a nested
    pass, a copy and a clear on the default framebuffer each frame: 0
    validation messages. The self-test showed `BestPractices` warnings for
    broad barrier masks, now exact per layout. With the layout tracking
    removed it gives 20 messages.
  * There is no permanent test for it. The first one that can be permanent
    is the golden capture, when readback and `Shader` exist.
  * Barriers use all commands as the stage. It is correct and slow. Narrow
    the stages when the passes draw.
* Step 2, slice 7 done (`Shader`, slice A): `Shader` loads the SPIR-V stages
  of the pack (`shadermodules.cpp`, `shader.cpp`, `programs.hpp`), reflects
  them with `spirv-reflect` and makes the shader modules. The uniform blocks
  come from reflection by their binding. Member names follow the GL rule
  (`name`, `name[0]`, `lights[1].color`; Slang's `_N` suffix and its `data`
  array wrapper are removed). Every setter, `UniformHandle` and the staging
  copy work. `shaderutils.hpp` gains `shaderSources()`. The stubs are down to
  47. Checks:
  * The uniform members of every shader the capture run creates: 158 names
    and offsets, equal to the GL program reflection. Before the `data` fix
    one name differed, so the comparison can fail.
  * The GL exact check still equals the baseline. The normal Vulkan run:
    exit 0, 0 validation messages.
  * Finding: the menu draws with no `beginPass`, as GL draws to the default
    framebuffer. A draw with no open pass has to open one on the swapchain
    image. That is the first thing in slice B.
  * Finding: the capture run (`--capture-frames`) now aborts in the stub
    `LayerTarget::layerView`, in the shadow pass. Before `Shader`, loading
    stopped earlier. Each stubbed class that a pass uses ends the run in turn.
  Limits: `bind` and `dispatch` record nothing. A compute shader does not run.
  The staging copy is not uploaded: slice B copies a dirty block to a
  per frame uniform ring at each draw.
* Step 2, slice 8 done (`Shader`, slice B): draws. The first real picture on
  Vulkan is the main menu, and it looks like the GL menu.
  * `pipelines.cpp` builds a pipeline per program, state, topology, vertex
    layout and pass formats (kept in a map, one `VkPipelineCache` in memory).
    The layout of the descriptors comes from reflection. The resources are
    pushed with each draw (`VK_KHR_push_descriptor`, now a required device
    extension): no pool, no set to track.
  * `draw.cpp`: a uniform block is copied to a per frame uniform memory at
    the first draw after it changed, and bound by offset. The four draw calls
    are done. A draw outside a pass opens a pass on the swapchain image.
  * The swapchain format is `B8G8R8A8_UNORM`. This settles the open sRGB
    decision: GL writes the default framebuffer without conversion, and the
    sRGB format made the whole menu too light.
  * Buffers that are written after creation (the text batch: one
    `VertexBuffer::update` per string) are copied at each write and read from
    the memory of the frame at the first draw after it (`resolveBuffer`).
    This replaces the race that slice 3 listed for them. Before it, only the
    last string of a frame showed. Buffers never written stay in their own
    memory.
  * Check: a screenshot of the menu on each backend. 1184 of 2.04 million
    pixels differ, at most 62 of 255, all on the edges of the sprite icons.
    I did not find the cause (the sampler with level 0 only gives the same
    count). Inverting the winding rule changes the screenshot. The run gives
    0 validation messages and exit 0. The GL exact check equals the baseline.
  Limits: no compute, no `bindWriteImage`, no per attachment colour mask, no
  pipeline cache file, the uniform and dynamic memory are 8 MiB per frame and
  fail with an error log when full. A texture bound to a cube or array view
  has no fallback. The screenshot is a manual check: it needs the window on
  the screen, so it cannot be a gate.
* Step 2, slice 9 done: `LayerTarget`, `CubeMap`, `CubeFaceTarget` and
  `MultiTarget`. `--capture-frames 30` runs on Vulkan with exit 0 and 0
  validation messages. It loads the scene, draws the shadow cascades, the point
  shadows, the reflection probe and the depth prepass. It stops being useful at
  the bloom, which needs compute.
  * `images.cpp`: an image has levels and layers. A view of one level and
    layer (`createLayerView`) is an entry in the table with the layout of its
    image. A layout change moves the whole image. A pass that is open on a
    framebuffer whose image changes (`attach`) ends and continues with the
    new view (`retargetFramebuffer`).
  * A new attachment is cleared (colour to zero, depth to 1) and left in the
    sampled layout (`settle`). This removes the layout errors for an image no
    pass wrote yet. It waits for the GPU, like the texture upload.
  * `generateMipmaps` blits the chain. `copyImage` copies every layer and
    works for depth. `MultiTarget::clearColor` clears inside the open pass
    with `vkCmdClearAttachments`, or clears the image outside a pass.
  * The shadow map border colour needs `VK_EXT_custom_border_color`. It is a
    required device extension now. Its best practices warning is not counted.
  * A descriptor for an unbound unit, or for an image the pass draws to (the
    reflection probe samples the cube it draws into, which is undefined on
    GL), gets a 1x1 fallback of the right view type. An unbound storage
    buffer gets a 64 KiB zero buffer, as GL reads zero. This closes the
    fallback item of slice 8.
* Step 2, slice 10 done: compute. `Shader::dispatch`, `bindWriteImage`,
  `barrier`, `StorageTexture` and `TilingTexture`. `--capture-frames 30` runs
  the bloom, cluster assignment and SSAO noise on Vulkan with exit 0 and 0
  validation messages. Check: one negative (skip the layout change to
  general: 30 messages).
  * A dispatch ends the open rendering, binds the compute pipeline, pushes the
    same descriptors as a draw (`pushResources`) and starts the rendering
    again. A storage image binding takes the image of `bindWriteImage`.
  * An image a dispatch writes is in the general layout until
    `barrier(SampledTexture)` moves it back to the sampled layout. The next
    write then has a layout change before it, which orders it after any read
    of the last frame.
  * `barrier(StorageBuffer)` is a memory barrier from the compute write to the
    vertex, fragment and compute reads. A dispatch that writes a storage
    buffer first waits for the earlier reads and writes of the buffer.
  * Not checked: a picture of the bloom (no readback yet), and a device
    without storage image support for `Rgba16F`.
* Step 2, slice 11 done: readback. `readTexture`, `readBackBuffer` and
  `writePfm`. `render_check.py` runs on the Vulkan build with 0 validation
  messages. `writePfm` moved to `gpu/pfm.cpp`, as both backends use it.
  * A read needs the result on the CPU, so `flushFrame()` submits the commands
    so far, waits, and goes on recording the same frame. The image of the
    swapchain is waited for once. The swapchain has the transfer source
    usage. The back buffer is BGRA with row 0 at the top and is turned to the
    order of `Image`.
  * A view entry keeps its level and layer, so `readTexture` reads a layer of
    a cube.
  * The first picture check found a bug: after `attach` restarted a pass, the
    scissor still had the size of the old image. The irradiance map had an
    8x8 patch only, and the walls had no ambient light. `retargetFramebuffer`
    records the dynamic state again. Check: the irradiance mean went from
    0.0055 to 0.065.
  * The Vulkan scene was darker than GL. With `--capture-off=probe` only 5 of
    576 blocks (50x50, 30 frames) differed by more than 3%, with the probe on
    234. Cause: the probe cube was never wrong (face and level means match GL
    within 0.3%, also the upper half of each face). `retargetFramebuffer` left
    the dropped attachments in the attachment layout, and `endPass` fixed only
    the last one. The scene shader found the cube in that layout and read the
    black fallback, so the probe specular was 0. `retargetFramebuffer` now
    returns the dropped attachments to the read layout. Check: the specular
    term mean was 0 and is now 0.00135 (GL 0.00131). The blocks over 3% went
    from 234 to 10, the worst 9%.
  * Check: one negative. Without the layout update after the mip chain, the run
    gives 9 validation messages. The menu screenshot still has 1184 differing
    pixels. The GL exact check equals the baseline.
  * `Shader::dispatch` stays a stub, and it no longer records a write, so the
    bloom pass does not assert. Compute is the next slice.
  Limits: `Rgba32F` linear filtering (the shadow moments) is not available on
  every device. The images are not checked for the format feature flags. No
  image is checked on a picture yet, only on validation.
* Step 2, slice 12 done: `setAttachmentColorMask`. The mask of each
  attachment is in `DrawState::colorMasks` and in the pipeline key. A
  pipeline state or `setColorMask` opens every mask again, as `glColorMask`
  does. It needs the `independentBlend` feature, which the validation layer
  found. `pushResources` now warns when a bound texture is still in an
  attachment layout and the fallback replaces it. Check: 0 validation
  messages, 0 warnings, the scene is unchanged (10 of 576 blocks over 3%).
  Not checked: no picture shows the velocity mask working.
* Step 2, slice 13 done: `OcclusionQueries`. One query pool for each frame
  slot, because the GPU may still write the pool of the frame before. A query
  is reset on the host when it starts (`hostQueryReset`, Vulkan 1.2) and its
  slot is kept, so `result()` reads the right pool. A result that is not yet
  available is `NotReady`. A query that never ran is `NotReady`. The pools
  are destroyed by the deletion queue and, for owners that die after the
  device, by `destroyAllQueryPools`. The validation layer found that leak
  (2 pools). Check: 0 validation messages, the scene is unchanged. In a
  30 frame capture `result()` gave 8 visible, 1 not ready and 0 hidden.
  Not checked: the hidden result, as the capture scene hides nothing.
* Step 2, slice 14 done: `GpuTimer`. A pass is a pair of timestamps
  (`vkCmdWriteTimestamp2`, all commands), not an elapsed query, so passes
  may nest on Vulkan. One pool holds the four ring slots. The slot is reset in
  the command buffer: a host reset of the slot raced the GPU and the layer
  reported 10 messages. A pair that is not ready gives no sample. Ticks go to
  ms with `timestampPeriod` and the valid bits of the queue. The query pools
  of the timer and of `OcclusionQueries` share `vulkan/queries.cpp`.
  `GpuTimer::summary` moved to `gpu/gputimersummary.cpp`, as both backends use
  it. Check: `capture_timing.txt` shows the same passes as GL with the same
  order of size (prepass 0.14 ms, ssao 0.28 ms, opaque 0.22 ms, GL 0.08, 0.15,
  0.16), 0 validation messages, the GL exact gate equals the baseline.
  Finding for step 3: the CPU frame is 6.5 ms on Vulkan and 2.5 ms on GL.
* Step 2, slice 15 done: the last stubs, and `gpu/vulkan/stubs.cpp` is
  deleted. The engine links on the Vulkan backend with real code only.
  * `pushGroup` and `popGroup` are debug utils labels on the frame command
    buffer. The functions come from `vkGetInstanceProcAddr`, so a build with no
    validation layer skips them.
  * `Diagnostics::log` logs the Vulkan version, vendor, device and driver.
  * `flush` is empty on purpose. The frame is one command buffer and one
    submit. Starting the GPU on the prepass early needs a second command
    buffer and a semaphore. Ceiling: the GPU starts after the CPU has recorded
    the whole frame. Test this when the CPU frame time is worked on (6.5 ms on
    Vulkan, 2.5 ms on GL).
  Check: 0 validation messages in a 30 frame capture and in `render_check.py`
  (the readbacks end the command buffer inside a label, with no message).
  Not checked: the labels in RenderDoc or Nsight.
* Step 2, slice 16 done: ImGui on Vulkan. `gpu/imguirenderer.hpp` has the four
  calls that depend on the API (init with the GLFW binding, shutdown, new
  frame, draw). `gpu/gl/` and `gpu/vulkan/` implement them, and
  `imgui/glfwmanager.cpp` calls them, so it includes no GL header. The Vulkan
  renderer draws into the swapchain pass with ImGui's own viewport (no flip),
  and opens that pass if no pass is open. The `windows-debug-vkbackend` preset
  no longer turns ImGui off.
  Check: the overlay (App Info, Lights, Graphics, Logging) shows over the scene
  in a visible run, 6962 vertices per frame, 0 validation messages in a 30
  frame capture, GL exact gate equal.
  Limits: the ImGui font upload submits to the queue without `queueMutex`, so
  it can race an upload thread (not seen). ImGui has no pipeline cache. Resize
  and fullscreen were not tried. The back buffer capture is taken before
  ImGui, so no capture shows the overlay.
* Step 3, frame time: the 6.5 ms against 2.5 ms gap was a Debug effect. The
  Debug Vulkan build runs the validation layer with synchronization and best
  practice checks, and the backend code is not optimised. In Debug, a timer
  showed 57 draws a frame at 43 us each, with no queue waits. In Release
  (`windows-release-vkbackend`, same scene, `--capture-frames 300`, RTX 4070):
  | | GL | Vulkan |
  | mean frame | 1.60 ms (623 fps) | 0.80 to 0.85 ms (1170 to 1250 fps) |
  | CPU render task | 1.39 ms | 0.74 to 0.80 ms |
  | GPU frame span | 0.63 ms | 0.73 to 0.81 ms |
  The Vulkan frame is GPU bound (period equals span), and its GPU time is
  about 20% above GL. Frame time passes the 10% criterion. Not examined: why
  the GPU span is longer (barriers use ALL_COMMANDS stages), one GPU only, one
  scene, vsync off.
  `windows-release-vkbackend` is a new preset. The Release build also found an
  unused variable in `gpu/vulkan/diagnostics.cpp` (the Release log level removes
  the log calls), now marked `[[maybe_unused]]`.
* Step 3, golden captures: `render_check.py` on the Debug Vulkan build passes
  all 4 cases against the GL references in `tests/golden` (scene and lights,
  linear and back buffer; 1728 values each), with 0 validation messages. The
  rule is the one the GL build uses: 3% of a 50x50 block mean, plus 0.01. In
  the scene, 10 of 576 blocks differ by more than 3% of the mean. All 10 are
  dark blocks (mean 0.010 to 0.039) with a difference of at most 0.003, so they
  pass through the 0.01 term. The references were made on GL and were not
  changed. Not checked: Release Vulkan against the references, other GPUs, the
  cause of the dark block difference.
* Step 2: a Vulkan implementation of the `gpu/` API, built from the skeleton
  (`GpuMemory`, `PipelineCache`, `DrawScene` logic). Exit: `render_check.py`
  runs on Vulkan with 0 validation messages.
* Step 3: the Phase 4 done criteria (golden captures, frame time, other GPUs,
  Linux).
* Decided: two directories, `gpu/gl` and `gpu/vulkan`, behind one header set
  and chosen by a CMake option. The game and `render_check.py` run at every
  slice. The dual layer is temporary and Phase 5 deletes it.

### Phase 5: Cutover

* Delete the GL code in `gpu/`, glad and the GL debug code.
* Rename the directory to `vulkan`.
* Update the `platform-backends` and `architecture` skills and the invariants
  (the OpenGL 4.5 and direct state access rules).

## Other risks

* Multi-draw. Vulkan has no direct multi-draw with base vertex. Use one
  `vkCmdDrawIndexed` per range, or indirect draws if `multiDrawIndirect` is
  reported.
* Formats. Measured with `vulkan_skeleton --check-formats` (RTX 4070):
  * `RGB16F` (the GL scene target) has no features at all. Use `RGBA16F`.
  * `RGB8` textures are not supported. Bake or expand to `RGBA8`.
  * `D24` is supported here but not on every GPU. Use `D32_SFLOAT`.
  * Supported and tested: R16F, RG16F, RGBA16F and RGBA32F targets (draw,
    blend, linear filter, read back, values above 1 stay), BC5 and BC7
    sampling (exact decode), the 8 cube R16F shadow array of 512, the 4
    layer RGBA32F cascade array of 4096.
  * BC5 and BC7 are desktop formats. A mobile target needs another path.
  * The check is per device. Run it on AMD, Intel and Mesa too.
* Cascade shadow pass. Measured with `vulkan_skeleton --check-shadows`: the
  real `shadowmap.vert` and `shadowmap_evsm.frag` draw casters into the layers
  of an RGBA32F 2D array, one view and one D32F depth image per layer. The
  moments match exp(40 z) to 0.1% and each layer holds its own caster.
  Blending must be off for the moments (alpha blend fails the check). Then
  `pbr.frag` reads the array through `shadowCascaded`: the surface under the
  caster is dark, the rest is lit, in both targets. The shadow lookup uses the
  Vulkan depth range, so `z` is not remapped with `* 0.5 + 0.5`.
* Depth prepass. Measured with `vulkan_skeleton --check-prepass`: the real
  `depthprepass` stages write velocity (RG16F), normal plus reflection
  (RGBA16F) and D32F depth in one pass with two colour attachments. Checked:
  velocity from the unjittered current and previous matrices, the normal and
  its flip on a back face (`SV_IsFrontFace` under the Y rule), `discard` in the
  masked variant (the transparent half writes nothing), and two instanced
  cubes that each read their own `cubeInstances` entry (`SV_InstanceID`).
  Finding: the mesh buffer keeps the tangent, but the prepass vertex stage
  does not read it. The pipeline needs an explicit vertex stride
  (`PipelineState::vertexStride`), not one packed from the reflected inputs.
  The shadow stages are the same case. The real mesh buffer layout must be
  one description shared by all mesh pipelines.
* TAA. Measured with `vulkan_skeleton --check-taa`: the prepass and
  `taa_resolve.frag` run in one submission. Velocity and depth go from
  attachment layouts to sampled ones with barriers. Depth is sampled in
  `DEPTH_STENCIL_READ_ONLY_OPTIMAL`; any other layout in the descriptor gives
  VUID-vkCmdDraw-imageLayout-00344. Checked: the history lookup through the
  velocity target (right direction, Catmull-Rom exact on a ramp), the camera
  reprojection where the prepass drew nothing, rejection of history that
  leaves the screen, and that `taa_present.frag` shows an offscreen image the
  right way up in both targets. Texture coordinate (0, 0) is the bottom left
  of the picture, as in the prepass velocity, so the full screen quad needs
  no flip. Not covered: the first frame after a resize (`historyBlend` 1) and
  the jitter sequence.
* Point shadows. Measured with `vulkan_skeleton --check-shadows`: the real
  `pointshadow` stages draw distance / range into one face of a 12 layer R16F
  cube array (one 2D view per layer, one D32F depth image). The distances
  match the geometry, other faces and the other cube keep the clear value, and
  `pbr.frag` lights a surface from a point light in slot 1 through
  `shadowPoint`: dark under the occluder, as bright as unshadowed elsewhere,
  in both targets. Rules found:
  * Row 0 of a cube face is the +y side, and column 0 of the -z face is +x.
    The GL face matrices (up (0, -1, 0)) with a positive viewport (the
    offscreen rule) give that. All six faces are tested, each with a light
    that is off axis in both other axes, so a mirrored or transposed face
    misses the shadow (a wrong up vector on +y fails).
  * A surface seen from far away at a grazing angle self-shadows a little
    (the -x probe at 64 units); the check uses a nearer lit probe there.
  * The face projection uses depth 0 to 1.
  * The pbr light path reads three storage buffers (`lightBuffer`,
    `lightGrid`, `lightIndices`). Light i uses cube slot i.
* Frames in flight. `DrawScene` now has one uniform slice and one descriptor
  set per frame in flight (slices aligned to `minUniformBufferOffsetAlignment`,
  flushed after each write). The live loop animates the quad colour through
  `update(slot)` after the slot's fence. `vulkan_skeleton --check-frames`
  renders a colour per frame into one image per slot and reads each back:
  both slots written before either runs, then a pipelined loop. Negatives
  fail: a stale slice, a shared slice, and no fence wait (SYNC-HAZARD
  from the sync validation). Vertex data has one host-visible copy per frame
  (`updateVertices(frame, ...)`, same size), and `Draw::frameBuffers` gives
  each frame its own storage buffer. The frame check hides the quad every
  other pair of frames through the vertices, and the prepass check reads
  `cubeInstances` per frame. Negatives fail: no vertex update, and one shared
  storage buffer. Not done: a ring for data that changes in size. Ceiling:
  vertices are read from host memory, so move big meshes to device local
  buffers before the real renderer uses this.
  The one time upload path still waits for the GPU, so it is for load time.
* Queries. Measured with `vulkan_skeleton --check-queries` and the live loop:
  * Timestamps: `vkCmdWriteTimestamp2` at `ALL_COMMANDS`, 64 bit results with
    the availability bit, read after the fence. The queue has 64 valid bits and
    a 1 ns period here; use `timestampValidBits` and `timestampPeriod`, not
    constants. An empty pass reads about 2 us, 5000 quad draws about 0.14 ms.
    The live loop keeps two queries per frame in flight and averages them.
  * Every query must be reset in the command buffer before it is written
    (VUID-vkCmdWriteTimestamp2-None-03864), so the reset sits at the start of
    each frame's commands, outside the rendering scope. A slot is read only
    after its fence and not in its first use.
  * Occlusion: `occlusionbox` proxies with a depth test that does not write
    (`LESS_OR_EQUAL`) and colour write mask 0, one `vkCmdBeginQuery` per proxy
    inside the pass. A proxy behind the wall counts 0 samples, the others count
    their pixels. A proxy fully outside the screen also counts 0, as in the GL
    culler, so the frustum guard stays. Negatives fail: no depth test, wall
    without depth write, no query reset.
  * The non precise query (no `occlusionQueryPrecise`) is enough for the
    any-samples answer the culler uses.
* ImGui. The vcpkg `imgui` port with the `vulkan-binding` feature (added to the
  `vulkan` manifest feature) is built against the Vulkan prototypes, so it
  needs the loader symbols (`vkCreateBuffer` and others). volk defines
  variables with those names, so the two cannot link together: the skeleton
  moved from volk to `Vulkan::Vulkan`. Ceiling: the loader trampolines cost a
  little CPU per call against volk's direct dispatch. If a CPU profile shows
  it, the fix is to build the ImGui backend source with
  `IMGUI_IMPL_VULKAN_USE_VOLK` and go back to volk. Decide that with the
  Phase 5 profile, not now.
  Measured with `vulkan_skeleton --check-imgui` and `--imgui`:
  * The backend runs on dynamic rendering (`UseDynamicRendering`, a
    `VkPipelineRenderingCreateInfo` with the target format) and the pipeline
    cache. A format that differs from the pass gives
    VUID-vkCmdDrawIndexed-dynamicRenderingUnusedAttachments-08910.
  * ImGui sets its own viewport (row 0 is the top of the display), so it is
    drawn into the swapchain pass as it is and the scene's negative viewport
    rule does not apply to it. The check draws a rectangle and text offscreen
    and finds the rectangle in the top rows.
  * The font texture is uploaded by the backend in the first draw, so text
    shows on frame 0.
  * `MinAllocationSize` of 1 MiB removes the best practices warnings about
    small dedicated allocations.
  * The live loop overlay (`--imgui`) survives the resize test with 0
    messages. The format is assumed constant across swapchain rebuilds.
* Texture views. Per cascade views of a 2D array need a view per layer.
  Done in `GpuMemory::createLayerView`.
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
