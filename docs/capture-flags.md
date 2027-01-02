# Capture flags and leak checking

## Capture flags (builds with `ENABLE_CAPTURE`)

The flags exist only when CMake sets `ENABLE_CAPTURE`. The debug presets set
it; a release preset does not, unless it is `windows-release-capture` or
you pass `-DENABLE_CAPTURE=ON`. A build without it ignores the flags and starts
normally. Use them to check the render pipeline for NaN, Inf
and isolated bright pixels without a screen capture, which quantizes to 8 bits.

```
maze.exe --capture-frames 600
maze.exe --capture-frames=600 --dump-nan-stats
```

* `--capture-frames N` (or `=N`): skips the splash and intro screens, loads the
  maze, turns the camera once over N frames in a fixed 1600x900 window with
  vsync off, writes the last frame of each stage and exits. The `scene` and
  `bloom` stages hold radiance and are float `capture_<stage>_last.pfm`; the
  0 to 1 stages (`tonemap`, `taa`, `backbuffer`) are 8-bit
  `capture_<stage>_last.png`. A missing, zero or non-numeric N leaves the
  normal start. Animations advance by a fixed 1/60 s each update, so frame N
  shows the same pose on every run.
* `--dump-nan-stats`: scans every stage on every frame and writes
  `capture_stats.txt` (NaN, Inf, values over 1000, bright and dark specks,
  highest finite value, first hit), `capture_specks.txt` (frame and pixel of
  each scene-stage speck) and `capture_<stage>_first_hit.pfm`. N defaults to
  600 when `--capture-frames` is not given.
* `--capture-occlusion=queries|hiz|compare`: choose what hides occluded
  objects. `hiz` (default) uses a depth pyramid and a compute cull. `queries`
  uses hardware occlusion queries. `compare` runs both, draws with the
  queries, and writes to `capture_occlusion.txt` how many objects each one hid
  and on how many they differ, counted after a 60 frame warm-up.
* `--capture-sync`: wait for the GPU at the start of every frame. The
  occlusion queries and the Hi-Z cull then both answer exactly one frame
  late, so `--capture-occlusion=compare` on a moving camera compares like with
  like. Without it the query delay depends on GPU timing. Frame times are not
  meaningful with it.
* `--capture-walk=D`: with `--capture-frames`, move the camera D world units
  per update along +X and keep its yaw fixed, instead of turning it. The
  camera stops at the scene's collision meshes. A turn
  never redraws a shadow cascade, so a walk is the way to count redraws:
  `gpu shadow calls` in `capture_timing.txt` is one per cascade redraw. A
  near cascade redraws when the camera has moved `ShadowMap::snapTexels`
  texels of its map.
* `--capture-lights=N`: use N point lights in place of the scene's count (0 to
  128). The shipped scene has none, so this is how a capture draws the point
  light cube shadows.
* `--capture-aa=none|fxaa|taa`: force the anti-aliasing mode in place of the
  saved setting. The run does not save it.
* `--capture-scale=P`: render the scene at P percent of the window size
  (25 to 100, default 100) and scale it up in the resolve.
* `--capture-cascades=N`: use N shadow cascades (1 to 4, default 2). One is
  the whole-scene map alone, for an A/B against the cascades.
* `--capture-vsync`: run with vsync on, which a capture run has off by default. Do not combine it with `--capture-hidden`: a hidden window may not wait for the display.
* `--capture-hidden`: never show the window, so a capture run does not flash a window or take focus. `render_check.py` passes it.
* `--capture-scene=<name>`: load `assets/scenes/<name>.yaml` in place of
  `maze.yaml`. `lodtest` is the mesh LOD test scene. `worlddata` is the glTF world
  data test: the camera starts at the model's spawn point.
* `--capture-menu=intro|exit|display|keyboard|audio|confirm|reset|splash`: skip the splash, show that
  menu screen for two seconds, write the back buffer as
  `capture_menu_<name>.png` (8-bit RGB) and exit. The window has no frame, so
  `--capture-size=WxH` can be larger than the screen; it also sets the window
  size of any other capture run (default 1600x900). Use it to check menu layout
  at a resolution the monitor cannot show, such as
  `--capture-menu=display --capture-size=3840x2160`. Builds with `ENABLE_CAPTURE` link libspng
  for the PNG.
* `--dump-yoga`: with `--capture-menu=<name>`, write that menu's Yoga tree as
  JSX for yogalayout.dev/playground to `capture_menu_<name>.jsx` at the
  `--capture-size` window size (default 1600x900) and exit. No window or
  a GPU is used. The tree has every row part (sliders, select lists,
  checkboxes, buttons). The display tab lists three aspect ratios and four
  resolutions in place of what a monitor reports, so its dot counts and
  value width can differ from a run on a real monitor.
* `--capture-off=a,b`: turn passes off for the run. Names: `aa`, `bloom`,
  `ssao`, `ssr`, `shadow`, `pointshadow`, `probe`, `gi` (flat ambient diffuse in place of
  the probe irradiance), `planar`, `lod` (draw LOD0 for every
  mesh, for an A/B of the cut). Two more names change the measurement:
  `shadowcache` draws the shadow map and the point light cubes every frame (the
  cache would otherwise draw them once and hide their cost), and `gputimer` turns the GPU timer off. Without
  `--dump-nan-stats`, the run also writes `capture_timing.txt` (mean, p50, p95 frame time, a `gpu frame` line, and one `gpu` line per pass
  with its GPU time) from the frames after a 60 frame warm-up. Pass times come
  from timestamp queries, so they hold in a debug build; only the CPU
  side is slower there. Use a release build with `ENABLE_CAPTURE` for CPU
  times and frame rate. `gpu frame` has two GPU clock times: the span, from
  the start of `onRender()` to its last pass, and the period, from one frame
  start to the next. Period minus span is the time the GPU spends idle, in
  the swap, or in work outside `onRender()`. The `cpu` line gives the median
  wall time of each part of the frame loop (`Application::loopTimes`): the
  render task (game logic and GPU work), the buffer swap inside it, the
  update calls (`onUserUpdate` and each layer's `onUpdate`), the record time
  (the CPU time of the rest of the task, without the swap and without the two
  waits that follow), `fenceWait` (blocked for the GPU to free the frame slot),
  `acquireWait` (blocked for the swapchain image), `present` (submit and
  present, which is part of the swap), `gpuFrame` (GPU clock, first command of
  a frame to its last, with everything the frame drew and any stall on the
  swapchain image), `gpuIdle` (GPU clock, from the end of the frame before to
  the start of this one), the time the main thread waits for the render
  task, `drawPrepare` (the CPU time of all draw calls of the frame: pipeline
  lookup, uniform upload and descriptor push), `drawPush` (the descriptor push
  part of `drawPrepare`) and `draws` (the number of draw calls, not a time).
  The two GPU values are for a frame about two frames old. A layer that
  draws in `onUpdate()` has that work counted as update. Time the CPU numbers
  in a release build, because a debug build is several times slower.
* Stages: `scene` and `bloom` (RGB16F, linear radiance), `tonemap` and `taa`
  or `fxaa` input (0 to 1), `backbuffer` (8-bit). Files go to the working
  directory, so run from the build directory as above.
* The back buffer cannot show NaN: it reads as black. Trust the float stages.
* Each stage read stalls the GPU. Debug builds also run slower, so a 600-frame
  stats run takes minutes. The test scenes (`lodtest`,
  `instancedprops`, `manydraws_1k` and others) are baked by debug builds and by
  builds with `ENABLE_CAPTURE`. A release build without it does not bake them.

## Render check (debug builds)

```
python tools/scripts/render_check.py out/build/windows-debug/maze
```

Runs `--capture-frames 120` twice, once as the scene ships and once with
`--capture-lights=8`, and compares each linear scene image and each back
buffer image to `tests/golden/<case>.json` and `<case>-backbuffer.json`, the
mean of each 50x50 block. It fails on a block
that moves more than 3%, on NaN or Inf, and on a near-black image. The
reference depends on the GPU and driver: after a driver change or an intended
render change, run it again with `--update` and review the picture. Flags after
`--` go to `maze.exe`, for example `-- --capture-off=shadow`.

For a refactor that must not change a pixel, run it with `--save-exact=DIR`
before the change and `--exact=DIR` after. It compares every value of the scene,
bloom and back buffer images. The images are the same on every run on one GPU
and driver. Keep DIR out of the repository.

## Leak checking (Linux)

The `linux-sanitize` preset builds Debug with AddressSanitizer, LeakSanitizer
and UBSan (`ENABLE_SANITIZERS`). Run the game from its build directory and
quit normally; leaks print at exit. Windows has no leak checker, and
`ENABLE_SANITIZERS` stops the configure on Windows.

```
cmake --preset linux-sanitize
cmake --build out/build/linux-sanitize --target game
cd out/build/linux-sanitize/maze && ASAN_OPTIONS=detect_leaks=1 ./maze
```

Driver and GLFW leaks can show up as noise; suppress them with
`LSAN_OPTIONS=suppressions=<file>` once seen.
