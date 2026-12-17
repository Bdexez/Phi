# Studio and rendering checks

The studio is an optional sandbox scene. Omit `sandbox.studio=true` to get the normal playground and its own save file. Build from the repository root with GoogleTest, Vulkan headers, glslc and the sample modules enabled.

```sh
cmake --preset release
cmake --build --preset release --parallel 2
BIN="$PWD/build-release/bin"
OUT="$(mktemp -d)"
printf 'Studio files in %s\n' "$OUT"
(cd "$OUT" && "$BIN/sandbox" --set jobs.threads=2 --set sandbox.studio=true \
  --set sandbox.hierarchy=true --set window.width=1280 --set window.height=720)
```

For a portable scene with imported glTF models, see [Studio projects](PROJECTS.md). The following walkthrough uses the built-in reference scene.

## Edit a shot

The jade panel lights its own pixels. Look at its reflection on the dark floor, then at the bright bars on the left and right. The left group should have clearer edges. Press F1 for the current bindings. For a French layout, use the arrows or bind `move_forward = Z, Up` and `move_left = Q, Left` under `[input]` in the executable's sandbox.ini.

| Control | Expected result |
| --- | --- |
| Tab | Hide or show the lens inspector. Start hidden with `--set sandbox.panel=false`. |
| Drag Reflection strength to zero | The jade reflection disappears. Move Ray length to change how far the ray can travel. |
| Drag Focus toward 8 m | The far group sharpens. Focus range controls the sharp interval. Blur limits the radius in pixels. |
| Volume active | Bypass the volume and keep its five settings. Other volumes may still affect the image. |
| U / I | Undo or redo the latest document change. Drag beyond the panel and release to commit one edit. |
| Hold B | Render the last saved lens, or the initial lens before the first save. Release to resume editing. The mixed readout describes the edited lens. |
| Reset lens | Apply component defaults. U restores the previous settings. |
| F5 / F9 | Save to or reopen studio_scene.ini in the working directory. Reopening clears selection and undo history. |
| F2 | Save a screenshot in the working directory. |

The inspector follows a selected post-process volume. Project scenes use explicit roles for the default volume and cameras. Older reference shots still use the name `Studio lens`. The top values belong to that component. Camera mix reports the blended settings at the eye. Both effects require the HDR path and sampled depth. A null device can exercise the controls but produces no pixels. Reflections only see visible screen data and can disappear as the source leaves the frame. The depth-aware blur approximates the lens at half resolution. It cannot reveal hidden geometry.

| Scene field | Studio | Missing field in an older scene |
| --- | ---: | ---: |
| `ssr_intensity` | 0.65 | 0 |
| `ssr_max_distance` | 37 m | 15 m |
| `dof_focus_distance` | 4.25 m | 10 m |
| `dof_focus_range` | 0.75 m | 5 m |
| `dof_max_blur` | 9 px | 0 px |

## Build and play a scene

1. Press H for the hierarchy. Click Filter by name and type part of a name. Backspace edits the filter. Enter or Escape leaves text input. A row shows its entity index and nesting. Search accepts printable ASCII in the current stroke font. Picking checks triangles for registered static geometry and can select an individual instance. Use the list for deformed meshes with approximate bounds.
2. Select Floor and choose Mark as parent. Press Insert to create a cube three metres ahead. Choose Attach to with the floor's index. Select Transform, change X, then Undo scene edit. The cube remains attached. Local and world modes offer translation, Euler angles, scale, reset and configurable snapping. A singular parent or a matrix with shear can prevent world-space edits. Use local space in that case.
3. F10 duplicates a branch. Delete removes it. Lens, property, transform and hierarchy commands share one 64-edit undo history. Camera and post-process volume branches are protected. Structural undo uses components registered with the scene serializers. Custom components need serializers and named resources before relying on their restoration.
4. Save, press P, then F8 to throw a ball or C for a crate. K pauses or resumes. N requests one fixed tick and leaves playback paused. P or Escape leaves play. The engine discards the cloned simulation and returns to the edit camera and selection. Escape cancels an active drag. When quitting with unsaved edits, save with F5 or repeat the close request within four seconds to discard them.
5. Press F9. Verify the cube is still under Floor and the play objects are absent. A save is written to an exclusive sibling file, read back and loaded into a scratch scene before rename. A failed parse or failed replacement leaves the prior file intact. This is a replacement safeguard without a crash recovery journal or power-loss durability guarantee.

The scene edit indicator tracks document commands. Camera navigation and other playground shortcuts are outside that history. Save before quitting. Filtering captures typing. There is no interactive console overlay in this sandbox build.

## Reproducible checks

Run these from the root after the build above. Check discovery first. A missing GoogleTest installation can leave just the sandbox runs. Inspect skipped tests and device names, especially on hosts without Vulkan.

```sh
ctest --preset release -N
ctest --preset release -j 1 --no-tests=error --output-on-failure -R \
  'PostProcessVolumes|LensEditor|LensPanel|StudioHierarchy|StudioPick|StudioProject|SceneDocument|ScreenSpaceReflections|DepthOfField|InstancedMesh|StudioCombines|OverlayLines|sandbox\.'
ctest --preset release -j 1 --no-tests=error -V -R 'StudioCombines|SsaoDarkens|RenderGraph|GraphPool'
ctest --preset release -j 1 --no-tests=error --output-on-failure
```

Use a new empty directory for each replay. Both scripted modes refuse an existing studio_scene.ini. The null checks use isolated CTest directories. The capture below saves all five edited values, undoes and redoes a lens transaction, reloads and checks the target. The separate input test injects mouse events at 1280 × 720 and 2560 × 1440. The play check creates a cube, attaches it, moves it, undoes that move, validates ten play cycles and reopens the file.

```sh
BIN="$PWD/build-release/bin"
OUT="$(mktemp -d)"
(
  cd "$OUT" || exit 1
  "$BIN/sandbox" --headless --frames 8 --set jobs.threads=2 --set engine.forced_delta=0.0167 \
    --set sandbox.studio=true --set sandbox.studio_check=true --set sandbox.hierarchy=true \
    --set rhi.validation=true --strict --screenshot "$OUT/studio.png" --trace "$OUT/studio.json"
  "$BIN/sandbox" --headless --frames 300 --set jobs.threads=2 --set engine.forced_delta=0.0167 \
    --set sandbox.demo=true --set rhi.validation=true --strict \
    --screenshot "$OUT/demo.png" --trace "$OUT/demo.json"
)
```

The combined Vulkan case disables FXAA, bloom and tone mapping. At 320 × 200 it compares weighted display RGB on the central floor and red-channel standard deviation on the two charts. At 480 × 300 it checks reload, a pan, yaw and a hard cut. Mean absolute RGB differences under one 8-bit level allow rounding. The test checks live buffers, textures, bind groups and pending releases after draining all frame slots. These counters do not measure driver allocations or total VRAM.

## Compare geometry submissions

```sh
BIN="$PWD/build-release/bin"
for size in 1280x720 2560x1440; do
  for mode in false true; do
    "$BIN/benchmark" --set jobs.threads=2 --set bench.entities=10000 \
      --set bench.materials=4 --set bench.warmup=30 --set bench.frames=200 \
      --set window.width="${size%x*}" --set window.height="${size#*x}" \
      --set rhi.validation=false --set bench.instanced="$mode"
  done
done
```

Add `--modules window_null,rhi_null,renderer_forward` for CPU-only runs. The simulated step stays at 16 ms. A monotonic clock measures the interval from the beginning to the end of the frame schedule. Per-task CPU averages overlap and cannot be summed into a wall time. GPU root timestamps arrive a few slots later. The report excludes warm-up samples and leaves the tail undrained, so the two counts can differ. The renderer already batches matching ordinary meshes. Counters include shadow and fullscreen passes. Compare identical settings with validation and captures disabled. An offscreen run has no display presentation interval.

## Inspect ambient occlusion

The Vulkan test `SsaoDarkensCrevicesComparedToOpenSurfaces` checks the floor-wall corner against an open patch. It renders direct and graph paths on the same device, resizes the graph path, compares the full image and checks the order of the timestamp groups when available. Run this additional short probe separately from the geometry comparison.

```sh
for graph in false true; do
  ./build-release/bin/benchmark --set jobs.threads=2 --set bench.entities=10000 \
    --set bench.materials=4 --set bench.warmup=10 --set bench.frames=40 \
    --set window.width=640 --set window.height=360 --set rhi.validation=false \
    --set renderer.hdr=true --set renderer.ssao=true --set renderer.ssao_graph="$graph"
done
```

Compare the total SSAO time with the root frame time. Raw and bilateral timings are nested inside SSAO. Their sum must not be added again. See the [resource and synchronization notes](ARCHITECTURE.md#post-processing-and-the-ssao-graph) before migrating another pass.
