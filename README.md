# Phi Game Engine

A modular 3D game engine written in **C++23**, featuring a **Vulkan 1.3** backend, an entity component system, and a sandbox for exploring rendering and simulation.

The project separates engine interfaces from their implementations: windowing, graphics backends, rendering, and audio output are modules selected at startup. The same application can display a scene in a window, render an image offscreen, or run its simulation without a GPU.

**Project status:** in development, currently version `0.1.0`. The repository includes the engine, its modules, a sample application, and unit and integration tests.

## Features

- **Modular core:** plugin loading, module dependency resolution, a service registry, an event bus, INI configuration, a JSON reader/writer, a C++23 runtime reflection registry (`phi::reflect`), hierarchical `GameplayTag`s, a re-entrant handle-based `TimerManager` ticked in game time by every application, and a runtime `Console` (typed, validated CVars, commands, change listeners, autocomplete) with an in-game overlay and live `r.*` rendering CVars.
- **Simulation loop:** ordered execution phases, fixed timestep updates, and a multithreaded job system.
- **ECS and scenes:** entities with generational handles, typed views, per-world Subsystems (`emplaceSubsystem<T>`), hierarchical transforms, SAH `DynamicBvh`, `Prefab` assets with field overrides, spatial additive `LevelStreamingVolume` / `LevelStreamer`, Centripetal Catmull-Rom 3D `Spline`s with arc-length LUT & `SplineFollower`, versioned `SaveGameManager` (atomic writes + FNV-1a checksums), and a UE5-style Gameplay Ability System (`AttributeSet`, `GameplayEffect`, `GameplayAbility`, `AbilitySystemComponent`).
- **3D rendering (UE5-inspired Forward+ PBR):** Cook-Torrance GGX PBR materials (metallic/roughness, normal, occlusion, emissive, alpha-mask cutout + alpha-tested shadows, double-sided), `SkyLight` IBL + `ExponentialHeightFog`, physical Rayleigh/Mie `atmosphere.glsl`, Forward+ 3D froxel clustered light culling compute grid (up to 1024 dynamic point lights + 8 spot lights with 4 shadowed + 4-cascade CSM sun shadows), GPU skeletal skinning (`SkinnedMesh`) with animated shadows, GPU-instanced `InstancedMesh` foliage/prop batching, depth-projected `Decal` volumes, GPU compute particles (`GpuParticleEmitter`, Niagara foundation), screen-size mesh `LodGroup`s, `RenderGraph` (RDG with dead-pass culling & resource aliasing), trauma-based `CameraShake` (applied to the rendered view, never to the camera entity), and HDR post-processing (`PostProcessVolume` spatial blending, half-res SSAO + bilateral blur, half-res Screen-Space Reflections `ssr.frag`, Cinematic Depth of Field `dof.frag`, compute luminance histogram auto-exposure, bloom, ACES/AgX/Reinhard tone mapping, color grading, vignette, chromatic aberration, and FXAA).
- **Vulkan 1.3 backend:** dynamic rendering, synchronization2, compute pipelines, storage textures, indirect draw/dispatch, buffer readback, Vulkan Memory Allocator, mipmap generation, anisotropic filtering, and PNG screenshots.
- **Physics:** rigid bodies with gravity, sphere, oriented box, and `CapsuleCollider`s, `CollisionFilter` channels, `DistanceConstraint`s (rods/ropes/springs), tumbling dynamic boxes, triggers, 3D BVH broadphase & `SpatialIndex`, `raycast`, `sphereCast` sweeps, `overlapSphere`, a collide-and-slide character controller with stair step-up, and a `SpringArm` third-person camera boom with collision probe and lag interpolation.
- **Audio:** a software mixer with any number of voices, resampling, pitch, looping, 3D panning/attenuation, weighted non-repeating `SoundCue`s, and spatial `AudioVolume` dampening zones.
- **Particles:** emitters with rates and bursts, cones, gravity, drag, and colors and sizes over life, drawn as soft additive or blended sprites.
- **Animation & Input:** glTF keyframe animations (linear, step, cubic spline), smooth crossfade pose blending, `AnimNotify` events, `AnimationStateMachine`, glTF skeletal skins, analytical Two-Bone & Aim IK solvers (`solveTwoBoneIk`, `solveAimIk`), multi-track `LevelSequence` / `SequencePlayer` cinematic timelines, and UE5-style `EnhancedInput` (prioritized contexts, modifiers, triggers).
- **AI:** `NavGrid` 8-way A* pathfinding with terrain costs and LOS path smoothing, `NavAgent` steering, typed `Blackboard`, reactive `BehaviorTree` (`Selector`, `Sequence`, `Parallel`, `Inverter`, `Cooldown`, `Condition`, `Action`), `PerceptionComponent` (Sight cone hysteresis, Hearing noise events, memory decay), and Environment Query System (`EqsQuery` Donut/Grid generators & weighted tactical tests).
- **Assets:** a virtual file system, asset caching, glTF 2.0 (`.gltf`, `.glb`), OBJ, PNG, baseline JPEG, TGA, WAV, and SPIR-V loaders, procedural cubes/planes/spheres/textures/tones, and `Heightfield` terrain (Landscape foundation with FBM generation, smooth-normal mesh building, and raycasting).
- **Tools:** debug lines, shapes and text in the world or on screen, immediate-mode UI with reflection-driven Property Inspector, per-task CPU and per-pass GPU timings, Chrome/Perfetto traces of whole runs, hot reloading of changed files, and robustness tests fuzzing every loader.
- **Headless execution:** offscreen Vulkan rendering or a `null` graphics backend for tests without a GPU.

## Architecture

Libraries in `engine/` expose the APIs. Modules in `modules/` implement them and communicate through engine services. Their initialization order is determined by their declared dependencies.

```text
engine/
├── core/       Modules, services, events, configuration, and jobs
├── ecs/        Entities, components, and views
├── platform/   Window interfaces and input handling
├── rhi/        Render hardware abstraction
├── assets/     Asset loading, caching, and generation
├── scene/      Scenes, hierarchies, DynamicBvh, Prefabs, and LevelStreaming
├── audio/      Software mixer, sound sources, SoundCues, and AudioVolumes
├── animation/  Keyframe animation, crossfading, notifies, and state machines
├── particles/  Particle emitters and simulation
├── render/     Rendering interfaces, RenderGraph, PBR/post/LOD/skinning components
├── ui/         Immediate-mode UI, reflection-driven Property Inspector, console and stats overlays
├── physics/    Rigid bodies, sphere/box/capsule colliders, constraints, and BVH spatial queries
├── ai/         A* NavGrid pathfinding, NavAgent, Blackboard, and BehaviorTree
├── editor/     In-game level editor: picking, transform gizmo, Outliner, Details panel, undo
└── app/        Configuration, initialization, and application loop
modules/        Implementations of engine interfaces
samples/        3D sandbox, nature scene, level editor, benchmark and sample shaders
tests/          Unit and integration tests
cmake/          Helpers for building libraries, modules, and shaders
```

| Module | Purpose |
| --- | --- |
| `window_glfw` | Interactive window and keyboard/mouse input through GLFW. |
| `window_null` | Virtual window with no display. |
| `rhi_vulkan` | Vulkan 1.3 graphics backend. |
| `rhi_null` | Backend with no GPU execution, used for testing. |
| `renderer_forward` | Scene rendering and support for custom render features. |
| `audio_openal` | Sound output through OpenAL, streamed from the engine's mixer; silent if no device can be opened. Built when OpenAL is found. |
| `audio_null` | Audio mixer without a device: sounds play and finish in real time, silently. |

By default, modules are shared libraries loaded at runtime. Set the CMake option `PHI_SHARED_MODULES=OFF` to link them statically and register their factories in the executable.

[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) describes the kernel, the frame phases, the RHI frame protocol, and how to write a new module.

## Requirements

To build the default configuration:

| Dependency | Purpose |
| --- | --- |
| C++23 compiler and standard library | Including `std::expected` and `std::format`. |
| CMake ≥ 3.25 | Project configuration. |
| Make or Ninja | Building, depending on the selected CMake generator. |
| GLM | Engine mathematics. |
| GLFW ≥ 3.3 | Interactive window module. |
| Vulkan headers and loader library | Building the Vulkan and GLFW modules. |
| `glslc` | Compiling GLSL shaders to SPIR-V. |
| OpenAL (OpenAL Soft), optional | Sound output (`audio_openal`); without it, sound plays silently through `audio_null`. |
| GoogleTest, optional | Building the tests. |

CMake first looks for a system installation of **Vulkan Memory Allocator**. If none is found, it downloads version `3.3.0`, so the initial configuration requires network access in that case.

Vulkan rendering requires a **Vulkan 1.3** compatible driver with dynamic rendering and synchronization2 support. Install `VK_LAYER_KHRONOS_validation` to enable Vulkan validation diagnostics.

## Build and run

From the repository root:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build --parallel
./build/bin/sandbox
```

The same steps are available as CMake presets (`debug`, `release`, `static`, `asan`, `tsan`), each building into its own `build-<preset>/` directory:

```sh
cmake --preset debug
cmake --build --preset debug --parallel
ctest --preset debug
```

Executables, shared libraries, and modules are placed in `build/bin/`. Shaders are compiled automatically into `build/bin/assets/`, and the sandbox configuration is copied to `build/bin/sandbox.ini`.

### The sandbox

Launch the optional [studio](docs/STUDIO.md) to edit reflections and depth of field, arrange a hierarchy and run an isolated physics preview.

```sh
./build/bin/sandbox --set sandbox.studio=true --set sandbox.hierarchy=true --set jobs.threads=2
```

Press F1 for bindings, Tab for the lens panel, H for the scene tree and P to play or stop. F5 and F9 use `studio_scene.ini` in the current directory. See [Studio projects](docs/PROJECTS.md) to import a model and keep multiple scenes in a portable folder. The regular playground below remains the default.

The demo features a textured ground plane, a sphere, animated cubes, and two moons carrying colored point lights, attached to a rotating pivot. A procedural sky demonstrates how applications can add custom render features. The window title displays FPS and average frame time.

| Control | Action |
| --- | --- |
| Hold the right mouse button | Look around. |
| `W` / `A` / `S` / `D` | Move the camera. |
| `Space` / `Left Ctrl` | Move up / down. |
| `Left Shift` | Move faster. |
| `F1` | Show every control on screen, with the keys actually bound (rebinding in `sandbox.ini` shows there). |
| `Tab` | Show or hide the settings panel: the sun's height, bearing, strength and ambient light, the platform, the lanterns, sparks, gizmos, slow motion and pause, and buttons to throw and clear. |
| `F2` | Save a screenshot as `screenshot_<frame>.png`. |
| `F3` | Log the CPU time of every engine task, the last frame's draw statistics, and the GPU time of each render pass. |
| `F4` | Toggle debug gizmos: the sun's direction, point light ranges, object axes and names, and physics colliders. |
| Left click | Select the object under the cursor (logged and circled). |
| `F5` / `F9` | Save the scene to `sandbox_scene.ini` / load it back. |
| `F6` | Toggle a flashlight (a spot light carried by the camera, casting shadows). |
| `F7` | Reload shaders. The sandbox also does it by itself once they are rebuilt (`cmake --build build`), and reloads `models/lamp.gltf` when the file changes. |
| `B` | Throw a bouncing ball (rigid-body physics); impacts are heard where they happen, as loud as they are hard. |
| `F8` | Open or close the level editor (the game pauses): click to select, drag the gizmo's handles to move (`W`) or rotate (`E`) on a grid, edit components in the Details panel, pick objects in the Outliner, fly with the right mouse button and `W A S D Q E`, `F` to frame the selection, `Ctrl+Z` / `Ctrl+Y` to undo / redo, `Ctrl+S` to save the scene. |
| `F10` / `Delete` | Duplicate the selected object, with everything attached to it / delete it. |
| `C` | Throw a tumbling crate (a dynamic box). |
| `G` | Walk instead of flying: the camera gets a body that falls, walks on what it stands on (collide and slide), rides the moving platform, and jumps with `Space`; `G` again to fly. |
| `F12` | Toggle the stats panel: frame rate, GPU time, entity and voice counts. |
| `` ` `` / `²` (the key left of `1`) | Open the console: type a CVar or a command (`r.ssao 1`, `r.tonemap agx`, `slomo 0.25`, `camera.shake 0.8`, `help r.`), `Tab` to complete, `Up`/`Down` for history, `Escape` to close. The game ignores the keyboard while it is open. |
| `F11` | Toggle fullscreen (or start with `window.fullscreen = true`). |
| `Escape` | Quit. |

A gamepad works too: the left stick moves, the right stick looks around, the bumpers go up and down, and the right trigger goes faster. Every control is an input action that can be rebound in the `[input]` section of `sandbox.ini` (for example `move_forward = Z, Up` on an AZERTY keyboard), from keys, mouse buttons, gamepad buttons, or stick directions. Applications define their actions the same way and query them through `InputActions`, with `value()` for analog strength.

Screenshots are saved in the current working directory.

### Run without a window

Capture an image using the offscreen Vulkan backend:

```sh
./build/bin/sandbox --headless --frames 3 --screenshot /tmp/phi-sandbox.png
```

`--headless` replaces the window module with `window_null` (and any audio module with `audio_null`) and keeps the configured graphics backend. With the default configuration, this mode still requires Vulkan.

With `--set sandbox.demo=true` the sandbox throws balls and crates on its own, every 0.4 s, so a headless run exercises impacts, sparks, trails and sounds with no one at the controls:

```bash
./build/bin/sandbox --headless --frames 300 --set sandbox.demo=true --screenshot /tmp/phi-demo.png
```

`ctest` runs it as the `sandbox.demo` smoke test, with the null device.

Run the same application with the `null` backend, without a GPU:

```sh
./build/bin/sandbox --modules window_null,rhi_null,renderer_forward --frames 120
```

To run the simulation alone, load only the virtual window module:

```sh
./build/bin/sandbox --modules window_null --frames 120
```

### The nature scene

`nature` builds a whole valley in code, with no asset file, to show what the renderer can draw: a heightfield terrain painted from its slope, height and water, about 30,000 grass tufts, flowers and reeds swaying in gusts of wind, pines, oaks and birches with alpha-masked leaf cards, bushes, rocks, a lake, a campfire with flames, embers and smoke, and fireflies. A day and night cycle moves the sun and the moon and drives the sky (scattering, stars), the sky light and the height fog (morning mist).

```sh
./build/bin/nature                            # a guided tour at the golden hour
./build/bin/nature --set nature.hour=22.5     # night: stars, campfire, fireflies
./build/bin/nature --set nature.grass_density=0.5 --set nature.grass_distance=50   # lighter
```

Plants are GPU-instanced (`InstancedMesh`) and grouped in 16 m chunks: only the grass near the camera is drawn, and the wind shears each instance's transform on the job system every frame.

| Control | Action |
| --- | --- |
| `W` `A` `S` `D` (by position: `Z` `Q` `S` `D` on AZERTY), `Space` / `E`, `Ctrl` / `Q` | Move; any of them leaves the tour. |
| Hold the right mouse button | Look around. |
| `Left Shift` | Move faster. |
| `C` | Take the guided tour again (a Catmull-Rom spline around the lake). |
| `G` | Walk on the ground, or fly. |
| `T` | Time-lapse: an hour every four seconds. |
| `Page Up` / `Page Down` | Later / earlier. |
| `1` `2` `3` `4` | Dawn, noon, sunset, night. |
| `V` | Wind: calm, breeze, gale. |
| `H` / `F1` | Hide the HUD / list the controls. |
| `F2` | Screenshot. |

The console's `time 6.5` command sets the hour; the renderer's CVars (`r.ssao 0`, `r.tonemap agx`, `stat`) work as in every application.

### The benchmark

`benchmark` renders a grid of cubes offscreen and reports per-task CPU means, frame-time percentiles and available GPU timestamps. Compare [identical mesh and instance grids](docs/STUDIO.md#compare-geometry-submissions) with `bench.instanced=false` (default) and `true`.

```sh
./build/bin/benchmark                                   # 10,000 cubes on Vulkan
./build/bin/benchmark --set bench.entities=50000 --set renderer.shadows=false
./build/bin/benchmark --modules window_null,rhi_null,renderer_forward   # CPU side only
```

`bench.entities`, `bench.materials`, `bench.warmup`, and `bench.frames` size the run; renderer settings apply as usual.

## Configuration

Configuration is applied in the following order, from lowest to highest priority: engine defaults, application defaults, the INI file, then command-line arguments.

The sandbox uses [sandbox.ini](samples/sandbox/sandbox.ini), which CMake copies next to the executable during configuration, with the audio module the build has:

```ini
[engine]
modules = window_glfw, rhi_vulkan, renderer_forward, audio_openal

[window]
title = Phi sandbox
width = 1280
height = 720

[renderer]
vsync = true
anisotropy = 8
```

Override any key at startup with `--set`:

```sh
./build/bin/sandbox --set window.width=1920 --set window.height=1080 --set renderer.vsync=false
```

With `renderer.vsync=false`, `engine.max_fps` caps the frame rate (for example `--set engine.max_fps=144`) instead of running flat out.

Shadows from the directional light are on by default, in four cascades that keep them sharp near the camera; `renderer.shadows`, `renderer.shadow_map_size` (texels per side of each cascade, default `1024`), and `renderer.shadow_distance` (how far from the camera shadows are drawn, default `100`) tune them.

The scene is rendered in HDR and tone mapped for display: `renderer.exposure` scales the light (default `1`), `renderer.tonemap` picks `aces` (default) or `none` (clamp), `renderer.bloom` / `renderer.bloom_intensity` (default `0.04`) control the glow around bright light, `renderer.antialiasing` picks `fxaa` (default) or `none`, and `renderer.hdr=false` draws straight into the display target instead, which is cheaper but clips anything brighter than white.

| Option | Effect |
| --- | --- |
| `--config <file>` | Load a different INI file. |
| `--set <key>=<value>` | Override a configuration key; may be repeated. |
| `--modules <a,b,c>` | Select the modules to load. |
| `--headless` | Use the virtual window module. |
| `--frames <n>` | Stop after the given number of frames. |
| `--screenshot <file>` | Save a PNG screenshot; limits the run to three frames if no frame limit is set. |
| `--exec "<line>; <line>"` | Run console lines once the application has started (repeatable; also `console.exec` in the INI file), e.g. `--exec "r.ssao 1; slomo 0.5"`. |
| `--trace <file>` | Record every frame, phase and task, and the job system's work on each worker thread, as a timeline in Chrome trace JSON: open it in [ui.perfetto.dev](https://ui.perfetto.dev) to find what made a frame slow. |
| `--log-level <level>` | Choose from `trace`, `debug`, `info`, `warn`, `error`, and `off`. |
| `--log-file <file>` | Also write the log to a file (`log.file`), flushed line by line. |
| `--strict` | Return exit code `3` if the graphics backend reports validation errors. |
| `--help` | Show usage information. |

### Console and CVars

Every application has a console (`Application::console()`, also the `phi::Console` service). It holds typed console variables and commands, as in UE5:

- the engine's commands: `quit`, `slomo <scale>`, `pause`, `log.level <level>`, `camera.shake <trauma>`, `editor`, `stat unit` / `stat gpu` / `stat tasks` / `stat none`, and `help [prefix]` / `reset <cvar>`;
- the renderer's `r.*` CVars, each starting from its `renderer.*` key and applied from the next frame: `r.exposure`, `r.tonemap` (`aces`, `agx`, `reinhard`, `none`), `r.bloom` / `r.bloom.intensity`, `r.ssao` / `r.ssao.intensity` / `r.ssao.radius`, `r.ssr` / `r.ssr.intensity` / `r.ssr.max_distance`, `r.dof` / `r.dof.focus_distance` / `r.dof.focus_range` / `r.dof.max_blur`, `r.auto_exposure`, `r.vignette`, `r.saturation`, `r.contrast`, `r.chromatic_aberration`, `r.fxaa`, `r.shadows`, `r.shadow_distance`. Values outside what the renderer accepts are refused with the accepted range;
- the game's own, registered in `onStart` with `console().registerFloat("game.speed", 1.0f, "...")` and `onChanged`.

With a window, the key left of `1` (`console.key`, default `GraveAccent`; `console.enabled=false` turns it off) opens the console in game; it shows the log, suggests matching names with their values, and blocks the game's input actions while open. Without one, `--exec` runs the same lines:

```sh
./build/bin/sandbox --headless --exec "r.ssao 1; r.vignette 0.3" --screenshot /tmp/phi-ssao.png
```

`stat unit` shows, in the top-right corner, the frame time (with frames per second and the slowest frame of the last two seconds), the CPU time of the game and of rendering, the GPU time, and draw and triangle counts; `stat gpu` adds each render pass's GPU time and `stat tasks` the slowest CPU tasks. Each toggles; `stat none` hides them:

```sh
./build/bin/sandbox --headless --frames 120 --exec "stat unit; stat gpu" --screenshot /tmp/phi-stats.png
```

### Level editor

With a window, `F8` (`editor.key`; `editor.enabled=false` turns it off) or the `editor` console command opens the level editor over the running game, which pauses until it closes. Click an object, or pick it in the Outliner, to select it; drag the gizmo's handles to move it along a world axis (`W`) or turn it about one (`E`), snapped to 0.25 m or 15 degrees while Snap is ticked; edit its components in the Details panel (the wheel scrolls it when it is taller than the window), or add a material, a light, a Rotator or a Collectible with its `+` buttons. Hold the right mouse button to fly (`W A S D`, `Q` / `E` down and up, `Shift` faster, the wheel sets the speed), and press `F` to frame the selection. `Add...` places cubes, spheres, planes and lights; a `.gltf` / `.glb` dropped on the window, or `import <file>` in the console, places a model, loaded in the background so the editor keeps responding. `Ctrl+D` duplicates, `Delete` deletes, and each change is one step for `Ctrl+Z` / `Ctrl+Y`. `Ctrl+S` saves the level; a star on the Save button means unsaved edits, and closing the window then asks to close again. Shortcuts go by the letter printed on the key (`Ctrl+Z` is the Z key on AZERTY too), flying by the key's position (`Z Q S D` on AZERTY); the toolbar shows the keys of the current layout.

### Build a level

`level_editor` opens a level file in the editor; a new file starts as a ground under a sun and a sky:

```bash
cd build/bin
./level_editor --level assets/level_editor/my_level.ini
```

In its console (the key left of `1`), `import models/crate.gltf` places the textured crate that ships with it (relative names are looked for in the level's folder too); `Ctrl+D` copies it, the Details panel tints it (`+ Material`) and makes it spin (`+ Rotator`) or collectible (`+ Collectible`). `Ctrl+S` saves; the next `./level_editor --level ...` opens the level as it was saved. `F8` plays it from a copy, as UE5's Play in Editor does: walk with `W A S D` (by position), look with the right mouse button, pick up the collectibles, then `F8` brings the level back as it was before playing. Any application can open a level with `--level <file>` (`level.file`), and `save [file]` / `open <file>` in the console; `editor.play_snapshot=true` gives it the same play-from-a-copy.

Applications show their own components in the Details panel by reflecting them:

```cpp
if (editor::Editor* editing = levelEditor()) {
    editing->components().add<Spin>("Spin").property("speed", &Spin::speed).range(-10.0, 10.0);
    editing->onSave = [this] { saveLevel(); };
}
```

Request Vulkan diagnostics during a headless run:

```sh
./build/bin/sandbox --headless --frames 120 --set rhi.validation=true --strict
```

The validation layer must be installed for these diagnostics to be active.

If validation reports errors about extensions the engine never enables, an implicit Vulkan layer installed on the machine (overlay, frame generation, capture tool) is most likely modifying the engine's requests. Rule it out by running once without implicit layers:

```sh
VK_LOADER_LAYERS_DISABLE='~implicit~' ./build/bin/sandbox --set rhi.validation=true --strict
```

## Build options

Pass options to CMake as `-DOPTION=ON` or `-DOPTION=OFF`.

| Option | Default | Effect |
| --- | --- | --- |
| `PHI_SHARED_MODULES` | `ON` | Build shared libraries and modules; use `OFF` for static linking. |
| `PHI_BUILD_SAMPLES` | `ON` | Build the sandbox. |
| `PHI_BUILD_TESTS` | `ON` | Build tests if GoogleTest is available. |
| `PHI_WARNINGS_AS_ERRORS` | `OFF` | Treat compiler warnings as errors. |

Each module can also be disabled independently: `PHI_MODULE_WINDOW_GLFW`, `PHI_MODULE_WINDOW_NULL`, `PHI_MODULE_RHI_VULKAN`, `PHI_MODULE_RHI_NULL`, `PHI_MODULE_RENDERER_FORWARD`, `PHI_MODULE_AUDIO_NULL`, and `PHI_MODULE_AUDIO_OPENAL`. All are enabled by default (`audio_openal` only if OpenAL is found; applications then load it by default, `audio_null` otherwise). The modules selected at runtime must be available in the build.

## Tests

With GoogleTest installed and `PHI_BUILD_TESTS=ON`:

```sh
ctest --test-dir build --output-on-failure
```

Tests cover the core, plugin loading, ECS, assets, scenes, physics, audio, animation, and renderer integration with the `null` and Vulkan backends. Vulkan tests run offscreen and are skipped if no usable Vulkan device is available. Robustness tests feed tens of thousands of deterministic corruptions of valid files to every loader of outside data (PNG, JPEG, TGA, WAV, OBJ, glTF, JSON, config and scene files, then a few physics steps over what loaded); they must never crash or throw, which the `asan` preset checks down to memory accesses and undefined behavior (any UBSan report, float-to-integer overflows included, fails the run). Leaks fail it too; [`tests/sanitizers/lsan.supp`](tests/sanitizers/lsan.supp) only silences leaks inside system libraries, such as PipeWire's when the OpenAL test opens a desktop's audio device. The `tsan` preset runs the same tests under ThreadSanitizer, for races between the job system's threads, the audio thread and the game; [`tests/sanitizers/tsan.supp`](tests/sanitizers/tsan.supp) likewise silences only OpenAL's and PipeWire's own threads.

If GoogleTest is missing, CMake prints a warning and continues configuration without building the tests.

[`.clang-tidy`](.clang-tidy) selects clang-tidy's bug-finding checks (bugprone, performance, concurrency, and the Clang static analyzer). Run them over the engine and modules with the compile commands of a build: `run-clang-tidy -p build -quiet '/(engine|modules)/.*\.cpp$'`.

[Continuous integration](.github/workflows/ci.yml) builds the `release`, `static`, `asan` and `tsan` presets on Ubuntu 24.04 with GCC 14, and `release` with Clang 19, warnings treated as errors, then runs the tests. Vulkan tests run there too, on lavapipe, Mesa's CPU implementation of Vulkan (the sanitizer presets leave them out).

## Extending the engine

- **Create an application:** derive from [`phi::app::Application`](engine/app/include/phi/app/Application.hpp), implement the callbacks you need (`onStart`, `onUpdate`, `onFixedUpdate`, `onStop`), and define the entry point with `PHI_MAIN`.
- **Add gameplay:** define components and iterate over [`ecs::World`](engine/ecs/include/phi/ecs/World.hpp) views, then register your systems with the scheduler.
- **Add a render feature:** implement `IRenderFeature` and register it with the renderer. The [sandbox sky](samples/sandbox/src/SkyFeature.cpp) provides a complete example.
- **Add an asset format:** register a loader with [`AssetManager`](engine/assets/include/phi/assets/AssetManager.hpp).
- **Add a module:** implement `IModule`, declare it with `phi_add_module()`, and list it in `engine.modules`. See [Writing a module](docs/ARCHITECTURE.md#writing-a-module).

The [sandbox application](samples/sandbox/src/Sandbox.cpp) brings these mechanisms together in a working example.
