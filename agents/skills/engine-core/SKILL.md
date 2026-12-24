---
name: engine-core
description: "Use before changing code in sponge/src outside platform/, gpu/, render/, audio/ and imgui/: layers, events, input, settings, logging, Worker, math, asset reading. Paths are relative to sponge/src."
---

# Engine Core

Platform-agnostic sponge engine: layer stack, events, input *types*, settings, logging, Worker, CPU-side scene types.
Does NOT own windowing, Vulkan, or OS file shims — see the `platform-backends` skill.
Does NOT own maze gameplay — see the `game` skill.

## Entry Points

* `entrypoint.hpp` — `main` / `WinMain` → `createApplication()` (defined in game).
* `layer/layer.hpp` — `Layer` lifecycle: `onAttach` / `onDetach` / `onEvent` / `onUpdate` / `onRender`.
* `layer/layerstack.hpp` — `pushLayer` (game) vs `pushOverlay` (on top).
* `thread/worker.hpp` — `Worker`: `kick` then `waitForComplete`. Application owns one: render. It runs the game logic and then the GPU work.
* `asset/assetfiles.hpp` — `asset::read(name)` for every baked asset, which includes the scene YAML and the audio. The asset pack (`assets.spnidx`) in the resource folder is the only source; there is no loose-file fallback. Names are relative to the asset root. The pack is case sensitive, so spell a name as the manifest does.
* `core/settings.hpp` — process-global key/value store; not thread-safe.
* `input/gameaction.hpp`, `input/inputsnapshot.hpp` — game-facing actions.
* `input/actionmap.hpp` — `ActionMap`: the bindings of each context, key overrides from `Settings`, rebinding, and the rules that turn `DeviceState` into an `InputSnapshot`. The GLFW `InputManager` fills `DeviceState` and owns the `ActionMap`.
* `logging/messagebuffer.hpp` — `MessageBuffer::get()`: every log line since startup, for the debug UI. `MessageSink` feeds it.
* `app/requestqueue.hpp` — `RequestQueue`: calls posted from any thread and run by the thread that owns the queue.

`asset/format/` is CPU-side (font atlas, mesh data), and `math/` holds `Frustum` and the cluster LOD cut. GPU types live in `render/` and `gpu/`.

## Contracts & Invariants

* No GLFW, Vulkan, or OS APIs in this tree.
* `onUpdate()` and then `onRender()` run on the **render** thread, one layer after another in stack order, with the GPU context current. Put game logic in `onUpdate()`. A layer that draws in `onUpdate()` needs no `onRender()`; `onRender()` defaults to a no-op.
* `Worker` is kick-then-wait. Do not kick a worker that still has a task; the Application loop owns that discipline.
* New `GameAction` values go in `input/gameaction.hpp` and get bound in `ActionMap::buildDefaultBindings()` (`input/actionmap.cpp`). Game code reads `InputSnapshot`, not raw keys.

## Patterns

* `Layer::coversScreen()` defaults to `false`. `Application` clears the colour buffer at the start of each frame only when no active layer returns `true`. A layer may return `true` only if it overwrites every back-buffer pixel with alpha 1; otherwise stale pixels show. The clear colour on screen while a long frame renders shows as a flash.

New layer: subclass `sponge::layer::Layer`. Push via `Application::pushLayer` / `pushOverlay`.

New setting: `Settings::get*` / `set` with a dotted key; persist with `Settings::save()`. Cross-thread readers need their own mutex (see MazeLayer).

## Anti-patterns

* Don't call GLFW/Vulkan from this tree; extend `platform/` instead.
* Don't put maze-specific types here (`MazeRenderFrame` belongs in `game/src/thread/`).
* Do not put GPU code in `asset/` or `math/` — that goes in `render/`.

## Related Context

* Platform backends: the `platform-backends` skill
* Game usage: the `game` skill
