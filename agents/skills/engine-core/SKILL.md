---
name: engine-core
description: "Use before changing code in sponge/src outside platform/, render/, audio/ and imgui/: layers, events, input, settings, logging, Worker, math, asset reading. Paths are relative to sponge/src."
---

# Engine Core

Platform-agnostic sponge engine: layer stack, events, input *types*, settings, logging, Worker, CPU-side scene types.
Does NOT own windowing, GL, or OS file shims — see the `platform-backends` skill.
Does NOT own maze gameplay — see the `game` skill.

## Entry Points

* `entrypoint.hpp` — `main` / `WinMain` → `createApplication()` (defined in game).
* `layer/layer.hpp` — `Layer` lifecycle: `onAttach` / `onDetach` / `onEvent` / `onUpdate` / `onRender` / `onFrameSync`.
* `layer/layerstack.hpp` — `pushLayer` (game) vs `pushOverlay` (on top).
* `thread/worker.hpp` — `Worker`: `kick` then `waitForComplete`. Application owns two: update + render.
* `asset/assetfiles.hpp` — `asset::read(name)` for every baked asset, which includes the scene YAML and the audio. The asset pack (`assets.spnidx`) in the resource folder is the only source; there is no loose-file fallback. Names are relative to the asset root. The pack is case sensitive, so spell a name as the manifest does.
* `core/settings.hpp` — process-global key/value store; not thread-safe.
* `input/gameaction.hpp`, `input/inputsnapshot.hpp` — game-facing actions.
* `input/actionmap.hpp` — `ActionMap`: the bindings of each context, key overrides from `Settings`, rebinding, and the rules that turn `DeviceState` into an `InputSnapshot`. The GLFW `InputManager` fills `DeviceState` and owns the `ActionMap`.
* `logging/messagebuffer.hpp` — `MessageBuffer::get()`: every log line since startup, for the debug UI. `MessageSink` feeds it.
* `app/requestqueue.hpp` — `RequestQueue`: calls posted from any thread and run by the thread that owns the queue.

`asset/format/` is CPU-side (font atlas, mesh data), and `math/` holds `Frustum` and the cluster LOD cut. GPU types live in `render/` and `platform/opengl/renderer/`.

## Contracts & Invariants

* No GLFW, OpenGL, or OS APIs in this tree.
* `Layer::runsOnUpdateThread()` defaults to `false`: `onUpdate()` runs on the **render** thread (GL context current; `onRender()` unused). Opt in with `true` only when update work must be GL-free and overlap render; then `onUpdate()` must issue **no GL calls** and `onRender()` does the GPU work.
* `onFrameSync()` runs on the **main** thread while both workers are idle. Publish the snapshot render[N] will read here — never a slot the update thread might still write.
* `Worker` is kick-then-wait. Do not kick a worker that still has a task; the Application loop owns that discipline.
* New `GameAction` values go in `input/gameaction.hpp` and get bound in `ActionMap::buildDefaultBindings()` (`input/actionmap.cpp`). Game code reads `InputSnapshot`, not raw keys.

## Patterns

* `Layer::coversScreen()` defaults to `false`. `Application` clears the colour buffer at the start of each frame only when no active layer returns `true`. A layer may return `true` only if it overwrites every back-buffer pixel with alpha 1; otherwise stale pixels show. The clear colour on screen while a long frame renders shows as a flash.

New layer: subclass `sponge::layer::Layer`. Override `runsOnUpdateThread()` only if update must run in parallel with render. Push via `Application::pushLayer` / `pushOverlay`.

New setting: `Settings::get*` / `set` with a dotted key; persist with `Settings::save()`. Cross-thread readers need their own mutex (see MazeLayer).

## Anti-patterns

* Don't call GLFW/GL from this tree; extend `platform/` instead.
* Don't put maze-specific types here (`MazeRenderFrame` belongs in `game/src/thread/`).
* Don't put GL code in `asset/` or `math/` — that goes in `render/`.
* Don't assume `onUpdate()` is GL-free; it isn't unless `runsOnUpdateThread()` is true.

## Related Context

* Platform backends: the `platform-backends` skill
* Game usage: the `game` skill
