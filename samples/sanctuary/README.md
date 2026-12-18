# Sanctuary rendering and profiling

Run from the root of a Release build tree's source checkout.

```sh
./build-release/bin/sanctuary --set renderer.vsync=false --exec 'stat unit; stat gpu'
python3 samples/sanctuary/benchmark.py --window
python3 samples/sanctuary/benchmark.py
```

The two benchmark commands measure the presentation path and the offscreen path respectively.
Each warms 60 frames, samples 600 frames, fixes the camera, simulates at a fixed 1/60 s per step,
and reports throughput from elapsed log timestamps. Keep the resolution, driver, worker count and
camera identical for comparisons. Set `--set renderer.depth_prepass=false` or
`--set renderer.cache_far_shadows=false` to isolate the cost of those options.

* Times are in milliseconds. The render phase includes time blocked in the driver. `outside_waits`
  subtracts measured slot fence, acquire and present calls. It can still include driver stalls.
  GPU timestamps are delayed by the slots in flight. CPU and GPU intervals can overlap.
* The `bytes` counter tracks buffer writes and `sets` counts newly allocated descriptor sets.
  Both exclude asset initialization during the benchmark warmup.
* Presets 1–4 show the main composition, river, altar and clearing. Keys 5/6 show fern and riverbank details.
  C toggles orbit, H toggles the HUD, B toggles directional inscattering and F1 opens help.
* `renderer.antialiasing=taa` requires HDR. The resolve uses depth and camera reprojection with
  reactive luminance clipping. Animated geometry has no velocity buffer. Compare wind and
  disocclusion with `--set renderer.antialiasing=fxaa`.
* The last two shadow cascades keep their transforms and texels for up to three extra frames.
  Disable the cache for scenes with fast distant casters. The optional prepass covers eligible
  solid meshes, excluding masked foliage, skinned, resident and double-sided draws.
* GTAO, contact and shafts share the half-resolution AO path. Keep `renderer.ssao=true` to use
  it. Toggle `renderer.contact_shadows` and `renderer.volumetric` independently within this path.
  The six-face environment atlas caches a sky snapshot until the sun changes.

Example validation capture with a fixed camera and time step

```sh
./build-release/bin/sanctuary --headless --strict --frames 12 --set rhi.validation=true \
  --set engine.forced_delta=0.016666666666667 --set sanctuary.orbit=false \
  --set sanctuary.hud=false --set sanctuary.preset=6 --screenshot "$PWD/waterline.png"
```
