---
name: platform-backends
description: "Use before changing code in sponge/src/platform, gpu, render, audio or imgui: GLFW, Vulkan, audio, OS shims, clustered lighting, shadows, anti-aliasing. Paths are relative to sponge/src."
---

# Platform Backends

Everything that talks to the OS, the window, or the GPU directly. Game code
(`game/src`) and the rest of the engine (`sponge/src/{app,asset,core,debug,
event,input,layer,logging,math,thread}`) should stay platform-agnostic and go
through these backends rather than calling GLFW/Vulkan/OS APIs directly.

## Layout

* `app/application.*` - `sponge::app::Application`: main loop, layer stack,
  window/vsync/mouse state. It drives the update/render worker threads.
* `platform/glfw/core/` - `Window`, the only place that owns the GLFW window.
* `input/inputmanager.*` - `sponge::input::InputManager` only polls GLFW into
  an `input::DeviceState`. The bindings and the rules that turn a press into
  an action are in `input/actionmap.*`.
* `audio/` - miniaudio playback (`Audio::init` / `shutdown` / `play` /
  `setMasterVolume` / `setSfxVolume` / `setMusicVolume`). Init and shutdown
  from `Application`; game code calls `play` and the volume setters.
  `play` takes an asset name, such as `audio/click.wav`. It reads the file
  through `asset::read()`, so a sound must be listed under `audio` in
  `assets/manifest.yaml`. The file stays in memory until `shutdown`. A long
  music track would need a miniaudio file system that reads ranges.
  `init` seeds all three volumes from `Settings` (`audio.masterVolume` /
  `audio.sfxVolume` / `audio.musicVolume`, 0-100, default 100) — it runs after
  `startupCore()` has loaded `Settings`, so the values are already on disk by
  then. `play` routes through the sfx sound group, not the engine's master
  sound directly, so sfx and music volume can be controlled independently of
  each other and of master.
* `imgui/` - `GLFWManager` (real ImGui backend, built when
  `ENABLE_IMGUI`) vs `NoopManager` (stub for release builds). The GPU part of the
  ImGui backend is in `gpu/imguirenderer.hpp`, implemented in `gpu/vulkan/`.
* `gpu/` - the GPU API. The headers are in `gpu/`; the Vulkan code that
  implements them is in `gpu/vulkan/`. Backend
  independent code, such as `hazardcheck`, stays in `gpu/`. Primitives: `Context`, `RendererAPI` (the state that
  `Application` sets up), buffers (`vertexbuffer`, `indexbuffer`, `vertexarray`, `ssbo`), `Shader`,
  `Texture`, `SceneTarget`, `AssetManager`.
  `gpu/commands.hpp` has the free functions game code calls between passes
  (`setDepth`, `setAlphaBlend`, `clearColor`, `bindTexture`, `setScissor`,
  `flush`, `pushGroup`, `barrier`). `gpu/pass.hpp` has `beginPass` and `endPass` for render
  targets. `PassInfo::state` is the full `PipelineState` a pass draws with; a
  pass that needs a state other than the default sets it there, and `endPass`
  puts back the one it replaced. `Shader::dispatch` takes the `Barrier` kind it writes; call `barrier()` with it before the next shader is bound. A Debug build asserts that (`gpu/hazardcheck.hpp`). Shader uniforms are block members only: `Shader` has no loose uniform path, so a texture is bound to its `[[vk::binding]]` unit. A GPU object is deleted with `destroyLater()` (`gpu/deletionqueue.hpp`), never a direct delete: it waits `deletionDelayFrames` frames. `setScissor` measures from the top left of the viewport. Render target row 0 is the picture bottom (NDC y = -1). `PassInfo::reads` lists the textures a pass samples; a Debug
  build asserts that none of them is an attachment of the target. A pass that
  samples a texture lists it there. A `FramebufferHandle` carries the `TargetFormats` of its
  attachments, so a target built by hand has to fill them in, and a `VertexArray`
  records its `VertexLayout`. A backend that builds pipelines reads both. A texture crosses to game code as a
  `gpu::TextureHandle` (`gpu/texturehandle.hpp`), never a raw `uint32_t`.
* `render/` - render features built on the primitives, in namespace
  `sponge::render`. They call no GPU: a hook (`tools/scripts/check_gpu_state_calls.py`)
  fails on any raw GPU id or backend include under `render/` and `game/`. A GPU object
  is a `gpu/` class that owns it: `CubeMap` and `CubeFaceTarget` (cube faces),
  `LayerTarget` (array or cube array layers, one depth buffer), `MultiTarget`
  (several colours and a sampled depth), `RenderTarget`, `StorageTexture` (a
  compute shader writes it), `TilingTexture` (small repeating data) and
  `OcclusionQueries`. Draws go through `drawArrays`, `drawArraysInstanced`,
  `drawIndexed` and `multiDrawIndexed` in `gpu/commands.hpp`.
  * `render/draw/` - `Quad`, `Sprite`, `SpriteAtlas`, `BitmapFont`, `Cube`,
    `ScreenQuad`, and `DrawList`. `Quad`, `Sprite` and `BitmapFont` draw only
    through a `DrawList`; their render calls are private.
  * `render/mesh/` - `Mesh`, `Model`, `Animator`.
  * `render/light/` - `ClusteredLights`, `ShadowMap`, `PointShadowMap`,
    `ReflectionProbe`, `PlanarReflection`.
  * `render/effect/` - `Bloom`, `FXAA`, `TAA`, `Ssao`, `Ssr`,
    `Upscale`.
  * `render/visibility/` - `DepthPrepass`, `HiZCuller` (the default occlusion
    cull: a depth pyramid and a compute test, with the answers read back one
    frame later through a `SSBO::Access::HostRead` buffer), `OcclusionCuller`
    (the query path, behind `--capture-occlusion=queries`). Read a GPU result
    on the CPU only after `gpu::frameFinished(frame)`.
* `gpu/debug/` - GPU diagnostics/profiler, debug-build only.
* `platform/{windows,linux}/core/*file.*` - the only OS-specific file I/O
  shims; everything else is GLFW-portable.

## Contracts & Invariants

* The backend is Vulkan 1.2 with `VK_KHR_dynamic_rendering`,
  `VK_KHR_synchronization2` and `VK_EXT_shader_demote_to_helper_invocation`,
  so it runs on Haswell. Call the KHR functions through `State::dispatch`,
  and do not call a 1.3 core function. VMA allocates the memory. A
  GPU object is deleted with `destroyLater()`. Texture storage is immutable,
  so a resize deletes and recreates the texture.
* `Application` owns the GLFW window and the Vulkan context. Anything that must
  run on the thread owning the window/context (vsync, mouse visibility,
  fullscreen toggle, resolution change, viewport resize) is posted from other
  threads to one of `Application`'s two `app::RequestQueue`s:
  `mainThreadRequests` for GLFW window calls and `renderThreadRequests` for
  calls that need the GPU context. Each thread drains its queue once a frame
  and runs the calls in the order they were posted — never call the GLFW
  function directly from a layer.
* The main loop only paces itself through the blocking swap, which a minimised
  window does not do. So `Application::run()` reads `GLFW_ICONIFIED` and
  `GLFW_FOCUSED` each iteration, once both workers are idle. Minimised: no
  update and no render kick, and a `glfwWaitEventsTimeout(0.1)` instead; the
  update step that reads a close request does not run, so that branch checks
  `glfwWindowShouldClose()` itself. Unfocused: the loop sleeps to a 30 fps
  cap (`ApplicationSpecification::throttleInBackground`, off for capture
  runs). The player's cap (`ApplicationSpecification::frameRateCap`,
  `setFrameRateCap()`, 0 is off) uses the same sleep. While an active layer
  returns true from `Layer::isMenu()` (the intro, exit and options screens),
  the loop runs at no more than 30 fps. Unfocused, the same limit applies. The wait is `core::Timer::sleepUntil()`, which on Windows uses
  `windows/core/wintimer.hpp` (`WinTimer`, a high resolution waitable timer),
  because `sleep_until` wakes on the 15.6 ms tick and held a
  60 fps cap to 32. The next frame time is the last target, not the wake time,
  so a late wake does not slow the rate. Audio is not paused. A window hidden behind another one is neither,
  so it still runs at full rate.
* SSBOs: do not use `row_major mat4` layout for driver-uploaded matrices — it
  is broken on at least one driver in this project's history. Pass matrices
  as individual float4 rows instead. See `gpu/ssbo.*` and
  `render/light/clusteredlights.cpp`.
* `ClusteredLights::maxLightsPerCluster` is defined as `= maxLights`
  (currently 128) so per-cluster truncation can never occur; don't split it
  back into its own literal or it silently truncates instead of erroring.
* `ShadowMap` uses EVSM (exponentially warped depth, positive and negative
  warp, so four moments in an RGBA32F layer) with a Dual Kawase blur; shadow resolution is a
  discrete quality setting (`video.shadowQuality`), not a continuous slider, and
  FBO rebuilds are deferred to the render thread the same way viewport resize
  is (request queue above) — never rebuild the FBO from the thread
  that requested the change.
* `PointShadowMap` shadows the first `maxLights` (8) point lights, one cube
  map each, in one a cube array texture (R16F, 512 px a face, about
  25 MB). A texel is the distance from the light to the nearest surface,
  divided by the light's range, so a lookup needs only the direction and the
  clear value of 1 reads as lit. The lit shader (`shadowPoint()` in
  `shadows.slang`) compares it with a bias that grows with distance, a
  normal offset and four taps. The slot of a light is its index, so
  `PointLightGPU` and the light buffer do not change; lights past `maxLights`
  are not shadowed, and so is the point light transmission term. The cubes
  are on unit 13 of `pbr.slang`. A cube is drawn again only when its light
  moves, the range changes or a model moves a mesh, and it draws the meshes inside each face's
  frustum at LOD0, so it does not depend on the camera. A face is culled with
  the static per-mesh bounds in `MazeRenderFrame::objectMeshWorldBounds`; a
  mesh outside the frustum cannot shadow that face. The bounds of a moving
  mesh cover every pose of its model (see the node animation bullet below).
  The faces use `ReflectionProbe::faceView()`, and the draw runs with
  blending off and clears with a clear, like the
  cascades. The probe capture and the planar mirror draw with no point lights,
  so they need no cubes.
* `ShadowMap` is a stack of cascades, one layer each of a
  a 2D array texture. Cascade 0 is the finest; the last cascade in use
  covers the whole scene, so it is the fallback and never changes while the
  light is still. The lit shaders sample the array and pick the finest cascade
  whose light-space box holds the point (`shadowCascaded()`), blending into
  the next near its edge. They pick by position, not by camera depth, so the
  mirrored view and the reflection probe stay correct. All
  `maxCascades` (4) layers are always allocated, and one cascade is at most
  `ShadowMap::maxResolution` (2048) on a side, so a larger request
  builds a 2048 map. The blur reads a 2D view per layer. A view shares the
  parent's sampler.
* Node animation. A mesh that a glTF animation moves has one instance, its
  matrix at rest, and a driver node. `Model::poseAt()` (CPU, `onUpdate`) gives
  `Animator` the clip and the time and writes the new matrices; `uploadPose()`
  (render thread) sends them. The meshes of the model share one pose, so a
  scene object with an `animation` key gets a model of its own. A moving model
  keeps the matrices of the current pose and then those of the previous pose in
  its instance buffer (binding 11); the depth prepass reads the previous ones
  at `previousInstanceOffset` for the velocity, and a model that does not move
  has the offset 0. A pose that changed a matrix sets `Model::moved()`, which
  puts the object in the prepass group that writes velocity and draws the
  shadow cascades and cubes again. Bounds are swept over every pose of every
  clip at load, and a moving mesh keeps LOD0, so neither changes per frame. The
  collision, lights, named points and the reflection probe stay at rest.
* Skinning. A mesh with a skin has its vertices in the space of the joints, one
  instance, the identity, and no LOD. The joint matrices (joint node world
  matrix times inverse bind matrix) follow the mesh matrices in the instance
  buffer, current pose then previous pose, so the prepass finds the previous
  ones with the same offset. The joints and weights of each vertex are in a
  second buffer at binding 16, found by `SV_VertexID`; `include/skin.slang`
  blends the matrices. Every vertex shader that draws a model includes it
  (`pbr`, `depthprepass`, `shadowmap`, `pointshadow`), so a new one has to as
  well. `Model::render()` binds the buffer, or clears the binding for a model
  with no skin, because a binding keeps the buffer of the model drawn last. A
  vertex with no weight keeps its instance matrix. The bounds of a skinned mesh
  are swept like those of a moving mesh, from a box for each joint around the
  vertices it weighs. Four joints move a vertex at most, and a model has at most
  65536 joints.
* Morph targets. A mesh with a `weights` channel on its node keeps its targets;
  one without has them baked into the vertices by the baker. The offsets (position
  and normal, at most 4 targets) are in a third buffer at binding 17, found by
  `SV_VertexID`, with a block per vertex. The weights of a node are the first
  column of one matrix in the instance buffer after the joints, so the previous
  pose and the prepass velocity come from the same offset.
  `include/morph.slang` adds the offsets before the skin matrix, in the same
  four shaders as the skin. `Model::render()` binds the buffer, or clears the
  binding. Bounds grow by the largest offset of each target times its largest
  weight. A mesh with targets keeps LOD0.
* A near cascade is a box around the camera eye, not around the middle of the
  frustum slice: a centre in front of the camera moves when the camera
  turns, and that would redraw the cascade on every turn. Its size comes from
  the split distances only, and its centre snaps to whole texels, so it
  changes only when the camera moves a texel. All cascades share one light
  view and one light-space depth range; keep that, or the depths stop
  comparing and the EVSM minimum spread needs a scale per cascade.
* The warp exponent `c` is at most about 44: the map holds `exp(2c * depth)`,
  which overflows float32 past about 88. The moments are data, so the shadow
  draw and the blur run with blending off, and the map is cleared to the
  far-plane moments (`farMoments`), never to the global clear colour. The
  bleed threshold (`evsmBleedThreshold`) trims the low end of the lit factor;
  raise it only if a lit outline shows where two occluders overlap.
* `ShadowMap::fitLightSpace()` is static and touches no GPU state: the update
  thread calls it while the render thread may be replacing the `ShadowMap`.
  The shadow pass has no object-level occlusion query: only per-mesh frustum
  culling, per cascade and per point light cube face.
* The pipeline is: the reflection probe capture (first frame only, after the
  shadow map), depth prepass, then the mirrored scene render for the
  planar mirror (if any), then opaque scene to a linear HDR `SceneTarget`,
  then the light cubes, then the planar composite draws the mirror over them
  from its mirrored render, then the full-screen `Ssr` pass blends
  reflections into that target, then bloom extracts and blurs in linear ->
  `SceneTarget::resolve()` composites bloom, tone maps, gamma encodes. `Ssr`
  runs only when SSR is on and at least one object other than the active
  planar mirror has `reflective > 0`. SSR takes the mirror over when the
  planar path is inactive: the Planar toggle is off, the mirror is culled,
  or the camera is on or behind its plane. The probe is bound on unit 12 and
  feeds the PBR ambient specular term; the mirrored render and the capture
  itself run with it off. Nothing upstream of resolve() may tone map, or the
  bloom threshold stops being a radiance value. Do not sample the prepass
  depth while it is the bound depth attachment: that feedback is undefined.
  `Ssr` samples `SceneTarget::copyColor()`, never the color attachment it
  draws into. The prepass normal alpha is the SSR
  strength mask.
* Diffuse indirect light comes from the probe's irradiance cube
  (`ReflectionProbe::getIrradiance()`, a 32 px cosine convolution of the same
  capture, on unit 15), which feeds the PBR ambient diffuse term. It is one
  bounce of what the capture saw, from one point: the light is the same
  across the whole probe box, with no local colour bleed. The GI term is
  `irradiance * albedo * aoTex * ambientStrength * giStrength`: per-pixel
  occlusion only, with no flat `ambientOcclusion`, so `ambientStrength` is
  still its slider. `giStrength` (`lighting.ambient.giStrength` in
  `maze.yaml`, 4.0) scales this term only, so the flat fallback keeps its own
  level. Retune it if the environment image, the scene's lights or the probe
  position change. The flat term is the fallback when there is no probe or
  `giEnabled` is off.
* The probe capture fills each face with an equirect environment image
  (`ReflectionProbe::beginFace()` draws it with `probe_sky.frag`, before the
  scene, so it shows only through openings in the scene). The image is
  `environment` in the scene's `probe:` block: a baked half-float KTX2
  (`ktx2::formatR16G16B16A16Sfloat`) made by `yeschef` from a Radiance
  `.hdr` listed under `environments` in `assets/manifest.yaml`. Without it,
  or when the file does not load, the face is a flat grey 0.6. The shader
  caps each texel at `maxRadiance`: the image holds a sun and bright
  windows, the directional light already lights surfaces and would be
  counted twice, and one texel of thousands would swamp a 32 px irradiance
  face. The `.hdr` is a bake input, so `DEPLOY_EXCLUDE_REGEX` keeps it out of
  the shipped assets, and `.gitattributes` marks `*.hdr` binary (an
  LF rewrite of the file breaks its run-length rows).
* resolve() takes a `ToneMapper` (Reinhard, Filmic, ACES, AgX). Every
  operator outputs linear display light and shares the one gamma encode, so
  AgX includes its own inverse transfer step. Keep `ToneMapper` in
  `scenetarget.hpp` in step with the `tone*` constants in `tonemap.slang`.
* The glTF `baseColorFactor` is in the baked mesh entry as a linear `float4`
  and multiplies the albedo in `pbr.slang`. With no albedo texture it is the
  albedo.
* glTF `alphaMode` MASK is supported: the baked mesh entry carries
  `alphaMode` and `alphaCutoff` (the cutoff is 0 unless the mode is Mask), and a fragment whose albedo alpha
  (`texture.a * baseColorFactor.a`) is below it is discarded. `pbr.slang`, the
  depth prepass and the shadow pass run the same test, so their depth agrees;
  a mismatch leaves holes or z-fighting in the scene pass. The prepass and
  shadow passes each have an opaque and a masked program (`*_masked.frag`), so
  a discard does not turn off early-Z for opaque meshes: `Model::render` draws
  `AlphaPass::Opaque` with one and `AlphaPass::Masked` with the other. The
  masked program reads the albedo on unit 0, and `Mesh::draw` sets its inputs.
  `yeschef` scales each mip's alpha of a masked
  albedo so the share of texels passing the cutoff matches level 0; the
  cutoff is part of the baked pixels, so changing a material's cutoff needs a
  rebake.
* glTF `alphaMode` BLEND draws in a sorted pass (farthest first) after the opaque pass and planar composite, before SSR. Blended meshes keep LOD0, stay out of the prepass, shadows, probes and mirrors, and skip SSAO. Output is straight alpha, so specular dims too.
* Each texture slot of a mesh carries its sampling: the `KHR_texture_transform`
  offset, scale and rotation, and the sampler wrap modes. The shader gets the
  rotation as (cos, sin) in `*UVRotation`. A wrap mode belongs to the
  `gpu::Texture`, so `Model::buildTexture` makes a separate texture, and a
  separate upload, for each wrap pair an image is used with.
* `KHR_materials_unlit` is baked as `Shading::Unlit`. `pbr.slang` returns the
  albedo as it is for it: no light, shadow, occlusion or emission. It still
  draws in the depth prepass like any opaque mesh.
* glTF `doubleSided` is baked per mesh. Face culling is on by default; `Model`
  turns it off for a double-sided mesh and back on after, and the PBR and
  depth prepass fragment programs flip the normal when `SV_IsFrontFace` is
  false. The shadow pass also goes through `Model::render`, so a double-sided mesh casts
  shadow from both faces.
* Clear coat (`KHR_materials_clearcoat`) carries the two factors only; the
  three coat textures are not read. The coat uses
  the geometric normal, a fixed F0 of 0.04, and takes its Fresnel share off
  the base light and the base ambient. It adds its own probe reflection,
  because that is most of what a coat looks like. A factor of 0 skips all of
  it. The factors are in the baked mesh entry, so changing them changes
  `asset::version`.
* Diffuse transmission (`KHR_materials_diffuse_transmission`) carries the
  color and factor, packed in one `float4` (`rgb` color, `w` factor), and the
  strength texture (alpha channel, slot 6, texture unit 14, linear BC7). The
  color texture is not read. The factor, times that alpha, moves that share
  of the Lambert lobe from the front to the back of the surface
  (`evaluateTransmission`). The back term is not shadowed, since a back-lit pixel is in its own shadow, so
  objects in between do not block it. Fixing that needs a thickness
  (`KHR_materials_volume`). A factor of 0 skips all of it.
* Dither exactly once, at the final 8-bit write, and keep every intermediate
  target float (RGB16F). An 8-bit intermediate quantises undithered and
  then quantises again at the real output — the banding `dither8` exists to
  prevent. resolve() dithers only when it writes the back buffer directly;
  when FXAA or TAA follows, each dithers on its own final write instead.
* Anti-aliasing is a three-way mode (`AntiAliasing::None/Fxaa/Taa`), not a
  toggle. `FXAA` is single-pass; `TAA` jitters the camera with Halton(2,3),
  accumulates into a ping-pong RGB16F history, and reprojects it through
  the depth prepass texture. The history must stay float — an 8-bit target
  quantises every sub-LSB increment to zero and never converges.
* TAA reprojects through an RG16F velocity buffer (`current UV - previous UV`)
  written as a second attachment on the depth prepass FBO, so a moving object
  reprojects correctly. Depth 1.0 is the coverage mask — background pixels,
  which the prepass never draws, fall back to reconstructing the world
  position from depth and reprojecting with the camera alone.
* The prepass draws the light cubes as well as the models, so they carry
  motion vectors. That also puts their depth in the buffer, which means the
  cube pass must run `LessEqual`: under `Less` every cube fragment is
  rejected by its own prepass depth and the cubes vanish.
* The velocity pass must run with blending disabled. Blending is enabled
  globally in `RendererAPI::init()` and the prepass shader writes no alpha, so motion
  vectors get blended against the clear colour and never reach the texture.
  Clear that attachment with a clear to zero, never the default clear — the
  global clear colour is grey and reads back as ~22 pixels of bogus motion.
* Motion is measured with unjittered matrices while rasterization uses the
  jittered one; mixing them makes the TAA jitter itself read as movement.
* The TAA history is resampled with a Catmull-Rom filter, not the bilinear
  `Sample()` the hardware gives you. `prevUV` rarely lands on a texel centre
  while the camera moves, so the history is refiltered every frame; bilinear
  compounded over a ~10-frame tail is a low-pass filter and the image goes
  soft in motion. Do not "simplify" it back to a single `Sample()`.
* Model vertices are `PackedVertex` (32 bytes): float position and UV, normal and
  tangent as packed 2_10_10_10 normalized, and `COLOR_0` as four unsigned
  normalized bytes (white when the mesh has none). `pbr.slang` multiplies the
  albedo by the color rgb. The color alpha is stored but no pass reads it. Shaders read them as float
  vectors and must normalize the normal and tangent before use.
* A mesh carries a cluster LOD hierarchy over one vertex range.
  `Model::render` draws the slice of a `ClusterCut` that the caller passes,
  with one `multiDrawIndexed` per mesh; no cut draws LOD0. `onUpdate()` makes the camera cut once per frame. The
  depth prepass and the opaque pass must draw the same cut, because the
  opaque pass draws with `LessEqual` and depth writes off against the
  prepass depth. Never make a cut inside a pass.
  Each shadow cascade draws its own cut, made from its texel size alone:
  a cluster's world error against one texel, with no distance. That cut
  does not depend on the camera, which keeps the shadow cache correct. Do
  not make a shadow cut from the camera position.

## Anti-patterns

* Don't call GLFW or raw Vulkan functions from `game/src` or engine-core code;
  add/extend a wrapper here instead.
* Don't add OS-specific code outside `windows/` and `linux/` — those
  two directories exist so the rest of the tree stays portable.

## Related Context

* Threading (Worker, double-buffered frame snapshots): `sponge/src/thread/`.
* Game-side usage of these backends: the `game` skill.
