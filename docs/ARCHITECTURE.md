# Architecture

This document explains how the engine is put together and how to extend it. The [README](../README.md) covers building and running.

## The idea in one paragraph

The engine is a small **kernel** plus **modules**. The kernel knows nothing about windows, GPUs, or scenes: it only offers four mechanisms (modules, services, events, scheduled tasks) and a loop that runs the phases of a frame. Everything visible - the window, the Vulkan device, the renderer - is a module that implements an interface declared in an engine library. Modules never link against each other; they meet through interfaces registered in the kernel. Replacing a backend is therefore a configuration change, not a code change.

```text
                 ┌──────────────────────────────────────────────┐
  application    │ sandbox (phi::app::Application)             │
                 └──────────────────────┬───────────────────────┘
                                        │ uses interfaces only
                 ┌──────────────────────▼───────────────────────┐
  engine         │ app                                          │
  libraries      │ render  physics  animation  audio  scene     │
                 │ assets                                       │
  (interfaces    │ rhi       platform ecs                       │
   + shared      │ core  ← kernel: modules, services, events,   │
   logic)        │         scheduler, config, jobs, filesystem  │
                 └──────────────────────▲───────────────────────┘
                                        │ implement interfaces
                 ┌──────────────────────┴───────────────────────┐
  modules        │ window_glfw   rhi_vulkan   renderer_forward  │
  (plugins)      │ window_null   rhi_null     audio_openal      │
                 │                            audio_null        │
                 └──────────────────────────────────────────────┘
```

## Engine libraries

Each library is one CMake target (`phi::<name>`) with its public headers under `include/phi/<name>/`. A library only depends on the ones listed for it; there are no cycles.

| Library | Contents | Depends on |
| --- | --- | --- |
| `core` | `Engine`, `ModuleManager`, `ServiceRegistry`, `EventBus`, `Scheduler`, `Config`, `JobSystem`, `VirtualFileSystem`, JSON parser, runtime `reflect` type registry, hierarchical `GameplayTag`s, `TimerManager`, `Console` (validated CVars & commands), handles, logging, math aliases | GLM |
| `ecs` | `World`, sparse-set component pools, views, per-world typed Subsystems (`emplaceSubsystem<T>`) | `core` |
| `platform` | `IWindowSystem`, `IWindow`, input events, `InputState`, UE5-style `EnhancedInput` (prioritized contexts, modifiers, triggers) | `core` |
| `rhi` | `IDevice`, `ICommandList`, graphics & compute pipelines, storage textures, indirect draw/dispatch, buffer readback | `core`, `platform` |
| `assets` | `MeshData` (with optional `VertexSkinning`), `Heightfield` (FBM terrain, mesh gen, raycast), `ImageData`, `AudioData`, glTF 2.0 (PBR materials, skins, animations) / OBJ / PNG / baseline JPEG / TGA / WAV / SPIR-V loaders, `AssetManager` | `core` |
| `audio` | `Mixer` (voices, resampling, panning, 3D attenuation), `AudioSource`, `AudioListener`, `SoundCue`, spatial `AudioVolume` zones | `core`, `ecs`, `assets`, `scene` |
| `animation` | `AnimationPlayer` (crossfade blending, `AnimNotify`), `AnimationStateMachine`, analytical Two-Bone & Aim IK (`Ik`), `LevelSequence` / `SequencePlayer` (`Sequencer`) | `core`, `ecs`, `assets`, `scene` |
| `particles` | `ParticleEmitter`, `updateParticles`: particle emission and motion | `core`, `ecs`, `scene` |
| `scene` | `Scene`, `SceneManager`, `Transform`, hierarchy, SAH `DynamicBvh`, `Prefab` with overrides, additive `LevelStreamingVolume` / `LevelStreamer`, Centripetal Catmull-Rom `Spline` & `SplineFollower`, `SaveGameManager`, Gameplay Ability System (`AttributeSet`, `GameplayEffect`, `AbilitySystemComponent`) | `core`, `ecs` |
| `render` | `IRenderer`, `IRenderFeature`, `RenderGraph` (RDG with culling & aliasing), PBR `MaterialDesc`, `SkyLight`, `ExponentialHeightFog`, `PostProcessVolume` (SSAO, SSR, DoF, auto-exposure, grading), `Decal`, `InstancedMesh`, `GpuParticleEmitter`, `CameraShake`, `LodGroup`, `SkinnedMesh`, shared GLSL headers (`frame_uniforms`, `shadows`, `environment`, `atmosphere`) | `core`, `ecs`, `rhi`, `assets`, `scene` |
| `physics` | Rigid bodies, sphere/box/`CapsuleCollider`, `CollisionFilter`, `DistanceConstraint`, triggers, 3D BVH broadphase & `SpatialIndex`, `raycast`, `sphereCast`, `overlapSphere`, `moveAndSlide` with stair step-up, `SpringArm` camera boom | `core`, `ecs`, `scene` |
| `ai` | `NavGrid` (8-way A* pathfinding, terrain costs, LOS smoothing), `NavAgent`, `Blackboard`, reactive `BehaviorTree`, `PerceptionComponent` (Sight/Hearing), Environment Query System (`EqsQuery`) | `core`, `ecs`, `scene` |
| `ui` | `Context` (immediate-mode panels, labels, buttons, checkboxes, sliders), reflection-driven `inspect` Property Inspector, the in-game `ConsoleOverlay`, and `StatsOverlay` (`stat unit`, `stat gpu`, `stat tasks`) | `core`, `platform`, `render` |
| `editor` | `Editor` (in-game level editor: picking, translate/rotate gizmo with snapping, Outliner, Details panel, undo/redo, fly camera), `ComponentEditors` (the reflected components it edits), gizmo geometry | `core`, `ecs`, `platform`, `render`, `scene`, `ui`, `physics`, `particles` |
| `app` | `Application`: configuration, services, module loading, main loop | all of the above |

## The kernel

`phi::Engine` (in `core`) owns the four mechanisms modules are built from.

### Modules

A module implements `IModule`: a description (`info()`) and two lifecycle hooks (`onInit`, `onShutdown`). `ModuleManager::load(name)` finds a module by name, either in the static registry or as a plugin `phi_module_<name>` next to the executable; application code is identical in both cases.

Initialization order is computed from what modules declare, not from the order in which they are listed. Dependencies are expressed on **capabilities** rather than module names:

| Field | Meaning |
| --- | --- |
| `provides` | Capabilities the module offers, e.g. `"rhi"`. A module always provides its own name. |
| `dependencies` | Capabilities that must be provided by another loaded module. Missing one is a startup error. |
| `after` | Capabilities to be initialized after *if present*. Not an error when absent. |

`renderer_forward` depends on `"rhi"`, which `rhi_vulkan` and `rhi_null` both provide. `rhi_vulkan` declares `after = {"window"}`: with a window module it initializes second (it needs the window system's instance extensions), without one it simply renders offscreen. Cycles and missing capabilities are reported with the names involved. Shutdown runs in reverse order.

### Services

`ServiceRegistry` maps an **interface type** to an implementation:

```cpp
engine.services().provide<rhi::IDevice>(device);         // in rhi_vulkan
rhi::IDevice& device = engine.services().get<rhi::IDevice>();  // anywhere else
```

Consumers see the interface only. `get` aborts with the missing interface's name; `tryGet` returns null for optional services.

### Events

`EventBus` delivers plain structs to subscribers. `subscribe` returns an RAII `Subscription`; `publish` dispatches immediately, `enqueue` defers until the middle of the frame. The window module publishes `KeyEvent`, `WindowResized`...; `InputState` and the application subscribe without knowing which module emitted them.

### Scheduled tasks

The main loop does nothing but run phases. Behaviour is added as tasks:

```cpp
engine.scheduler().add(Phase::Update, "game.ai", [](const FrameTime& time) { ... });
```

| Phase | Typical use | Registered by |
| --- | --- | --- |
| `BeginFrame` | | |
| `Input` | Reset input transitions, poll OS events | window module |
| `PreUpdate` | | |
| `FixedUpdate` | Runs 0..n times with a constant delta (`engine.fixed_timestep`) | application |
| `Update` | Gameplay | application |
| `PostUpdate` | Derived data; world transforms run here with order 1000 | `app` |
| *(queued events are dispatched)* | | |
| `PreRender` | | |
| `Render` | Draw the active scene | renderer module |
| `PostRender` | | |
| `EndFrame` | | |

Within a phase, tasks run by ascending `order`, then by registration order.

`FixedUpdate` has its own clock: each step receives `delta = engine.fixed_timestep` and an `elapsed` that advances by exactly one step, so a simulation driven from it is deterministic. At most `engine.max_fixed_steps` steps (8 by default) run per frame; beyond that the backlog is dropped. The other phases receive `FrameTime::fixedAlpha`, the fraction of a step accumulated but not simulated yet, to interpolate between the last two fixed-step states when rendering. `Engine::setTimeScale` (config `engine.time_scale`, 1 by default) runs game time at a multiple of real time: 0.25 for slow motion, 0 to pause. `FrameTime::delta` and `elapsed`, and so fixed steps, animations and particles, follow it; `FrameTime::unscaledDelta` keeps real time, for what must not slow down: a camera, menus, the interface.

### Identity across plugin boundaries

Services, events, and ECS components are keyed by `phi::typeId<T>()`, a hash of the type's **name** computed at compile time. The same type therefore has the same id in the executable and in every plugin, without relying on RTTI or on static variables being shared between shared libraries. A plugin also exports its ABI version (`kModuleAbiVersion`); a mismatch is rejected at load time.

## Writing a module

A module is a directory under `modules/` with one `CMakeLists.txt` and its sources. The example below adds a module providing a new capability.

**1. Declare the interface** in an engine library (or reuse an existing one), so that consumers can include it without depending on the module:

```cpp
// engine/audio/include/phi/audio/Audio.hpp
#include <string_view>

namespace phi::audio {
class IAudio {
public:
    virtual ~IAudio() = default;
    virtual void play(std::string_view sound) = 0;
};
}
```

**2. Implement the module:**

```cpp
// modules/audio_null/src/AudioNullModule.cpp
#include <phi/audio/Audio.hpp>
#include <phi/core/Engine.hpp>
#include <phi/core/Log.hpp>
#include <phi/core/Module.hpp>

#include <memory>

namespace phi {
namespace {

class NullAudio final : public audio::IAudio {
public:
    void play(std::string_view sound) override { log::debug("audio", "play {}", sound); }
};

class AudioNullModule final : public IModule {
public:
    ModuleInfo info() const override {
        return ModuleInfo{
            .name = PHI_MODULE_NAME_STRING,   // injected by phi_add_module()
            .description = "Silent audio backend",
            .provides = {"audio"},
            .dependencies = {},
            .after = {},
        };
    }

    Result<> onInit(Engine& engine) override {
        if (!engine.config().getBool("audio.enabled", true)) {
            return fail("audio is disabled");   // startup stops with this message
        }
        audio_ = std::make_shared<NullAudio>();
        engine.services().provide<audio::IAudio>(audio_);
        return {};
    }

    void onShutdown(Engine& engine) override {
        engine.services().remove<audio::IAudio>();
        audio_.reset();
    }

private:
    std::shared_ptr<NullAudio> audio_;
};

}  // namespace
}  // namespace phi

PHI_DEFINE_MODULE(phi::AudioNullModule)
```

**3. Build it:**

```cmake
# modules/audio_null/CMakeLists.txt
phi_add_module(audio_null
    SOURCES src/AudioNullModule.cpp
    DEPS phi::core phi::audio)
```

Add `add_subdirectory(audio_null)` to `modules/CMakeLists.txt`.

**4. Make it available to an application and load it:**

```cmake
phi_target_modules(sandbox window_glfw rhi_vulkan renderer_forward audio_null)
```

```ini
[engine]
modules = window_glfw, rhi_vulkan, renderer_forward, audio_null
```

`phi_target_modules` adds a build dependency in plugin builds, and links and registers the module in static builds. The executable itself needs no change.

### Rules for modules

- Link against engine libraries only, never against another module.
- Talk to the rest of the engine through `Engine`: services, events, tasks, configuration.
- Release in `onShutdown` everything registered in `onInit` (services, tasks, subscriptions, console entries). `ScopedTask` and `Subscription` make this automatic.
- A module's code is unmapped when it unloads, after every module's `onShutdown` and once the service registry is cleared. Anything still holding module code at that point crashes on destruction: a component pool a module created first in a scene's world (its destructor is the module's), a console callback, a timer callback. `Application` therefore keeps no reference of its own to the services it provides past `onShutdown`.
- Read settings from your own configuration section and document them at the top of the module's source file.
- Recoverable failures return `Result` with a message; `PHI_ASSERT` is for programming errors.

[`tests/plugins/TestPlugin.cpp`](../tests/plugins/TestPlugin.cpp) is a complete minimal module, and [`modules/rhi_null`](../modules/rhi_null/src/NullRhiModule.cpp) is the smallest real backend.

## Entities and components

`ecs::World` stores components in sparse sets keyed by `typeId`, so any movable type is a component and plugins share pools with the executable. Systems are functions over views:

```cpp
world.view<Transform, const Velocity>().each([&](Transform& t, const Velocity& v) { t.position += v.value * dt; });
world.view<Transform>().exclude<Parent>().each(...);              // roots only
world.view<Transform, const Spin>().parallelEach(jobs, spinFn);   // on the job system
```

- A `const` component type is handed to the callback as a const reference, which documents what a system only reads.
- A `const World` gives views of `const` types only (anything else fails to compile) and creates no pool: a type no entity ever had makes the view empty. Functions that only read the world take it as `const World&`.
- `parallelEach` splits the view across the `JobSystem`; its callback may only touch the components it is given.
- `onAdd<T>` / `onRemove<T>` observe components coming and going (including through `destroy` and `clear`), for indexes or resources that follow components.
- `clone(entity)` creates an entity with a copy of every copyable component, firing `onAdd` hooks; move-only components are left out, and a type whose copy constructor cannot compile (holding a `std::vector<std::unique_ptr<...>>`, say) opts out by specializing `ecs::Cloneable<T>` as `std::false_type`.
- `scene::updateWorldTransforms(world, jobs)` derives `WorldTransform` from `Transform` and `Parent` once per frame in O(n), computing roots in parallel. `scene::setParent` re-parents an entity (refusing cycles, optionally keeping its world pose), `scene::children` lists a node's children, `scene::cloneHierarchy` duplicates a whole branch (the copy beside the original, its children linked to each other), and `scene::destroyHierarchy` removes one.

## Physics

`physics::step(world, dt)` advances every `RigidBody` (velocity, mass, restitution, friction): gravity with semi-implicit Euler, then collisions of dynamic spheres (`SphereCollider`) with static boxes oriented by their `Transform` (`BoxCollider` without a `RigidBody`) and with each other, found by sort and sweep and resolved with impulses. Spheres moving more than half their radius in a step are swept against boxes first, so fast ones cannot pass through thin walls between steps. Bodies use their entity's `Transform` as a world pose, so they have no `Parent`. Friction at a contact also spins spheres (`angularVelocity`, solid-sphere inertia), so a sliding ball ends up rolling; `linearDamping` and `angularDamping` act as drag, the latter slowing rolling balls to rest; bodies that stay slower than `Settings::sleepSpeed` (config `physics.sleep_speed`, 0 disables) for half a second fall asleep, skipping integration and box tests and acting as static to others until hit faster than resting contact, given a velocity, or `physics::wake`d; `physics::interpolate` blends rotations as well as positions. `Application` runs it in `FixedUpdate`, after `onFixedUpdate`, and draws bodies between their last two steps with `physics::interpolate(world, fixedAlpha)`, so motion is smooth at any frame rate; `physics.gravity` sets the gravity. A step is deterministic for a given world. `physics::raycast` returns the first collider a ray touches, with the hit point and surface normal, for shooting, line of sight, or ground checks. Each resolved collision harder than `physics.collision_impulse` (0.5 N·s by default, which leaves resting contacts out) is published as a `physics::Collision` event, for impact sounds or damage. A `physics::Trigger` turns a static collider into a zone that bodies, spheres and boxes alike, pass through; entering and leaving it are published as `physics::TriggerEvent`. A `BoxCollider` with a `RigidBody` is a dynamic box: it tumbles with the inertia of a solid box and meets static boxes, other dynamic boxes, and spheres, static or dynamic. Box-to-box contacts come from separating axes: the face axis of least overlap is the reference, and the other box's facing face, clipped to the reference face, gives contact points sharing one normal, which keeps stacks square; when an edge-to-edge axis overlaps least, one contact joins the two edges' closest points. Candidate pairs come from sorting every box and sphere along X and sweeping (bounds grown by how far each can move this step). All are solved by sequential impulses (ten passes, accumulated and clamped, with friction on two tangents and gentle overlap correction) so it settles flat and rests on slopes its friction holds. Corners near enough to reach a surface during the step become speculative contacts, which may close the gap but not cross it: a fast box cannot pass through a thin floor. A static box with `physics::Kinematic` is moved by the game or an animation (a platform, a door, a lift): each step derives its velocity from how it moved since the last, contacts take its surface velocity into account, so what rests on it is carried by friction, lifted without sinking in, and woken if asleep, and `moveAndSlide` reports it as `groundVelocity`. Characters are kinematic: `physics::moveAndSlide(world, entity, displacement)` moves a sphere without a `RigidBody` exactly as asked, sweeping it against boxes (crates as they stand), and other spheres and sliding along what it meets (walls, slopes up to `MoveSettings::maxSlope`; steeper ones act as walls), and reports whether it touched walkable ground, for gravity and jumps.

## Audio

The `audio::Mixer` service comes from an audio module (capability `"audio"`). `audio_openal` streams the mix to the device from its own thread through a queue of four OpenAL buffers (`audio.buffer_frames`, 512 by default, about 11 ms each at `audio.sample_rate` 48000), restarting the source if it runs dry; if no device opens, it logs a warning and plays silently. It is built when CMake finds OpenAL, and applications load it by default (else `audio_null`). `audio_null` runs it in real time and discards its output, so sounds still start, play for their length, and finish in headless runs and tests (`--headless` swaps any audio module for it). `audio::Mixer` sums voices into one stereo stream at its own sample rate. `play(clip, params)` starts an `assets::AudioData` (kept alive while it plays) and returns a `VoiceId` to change its volume, pitch, or position, or to stop it; finished voices drop out on their own. Clips at any rate are resampled (linear interpolation), mono ones are panned with equal power and stereo ones balanced, and `spatial` voices are attenuated as `minDistance / distance` (silent past `maxDistance`) and panned by their direction from the listener set with `setListener`. An audio backend calls `mix(buffer)` from its own thread to fill device buffers while the game drives voices from another; a mutex, held for one buffer at a time, keeps them apart. Each voice belongs to a bus (`PlayParams::bus`: effects by default, music, voice, ambience) whose volume, `setBusVolume`, scales all of its voices, as a game's sound settings do; `Application` applies `audio.volume` (master) and `audio.volume.<bus>` from the configuration. Scene files keep an `AudioSource`'s sound by name: name sounds in an `audio::SoundNames` and register `audio::addAudioSourceSerializer(serializers, sounds)`, which also keeps how it plays and its bus; a loaded source starts from the beginning. `setBusSpeed` plays a bus's voices faster or slower (and higher or lower), on top of their pitch, so sound can follow slow motion; 0 pauses the bus: its voices fade out over a buffer, hold their place, and fade back in when it resumes. `Application` sets the effects, voice and ambience buses to the engine's time scale every frame, so the game's sounds slow down and pause with it, while music plays on. To avoid clicks and crackle, a voice whose gains change (volume, position, listener) glides to the new ones across the next buffer, and `stop` fades a voice out over 5 ms (`Mixer::kStopFade`; 0 cuts at once) instead of cutting it mid-wave. Mixing 64 voices costs under 1% of real time.

Entities make sounds through components. An `audio::AudioSource` holds a clip and its `PlayParams` (spatial by default); an `audio::AudioListener` marks the entity heard from, usually the camera. `Application` runs an `audio::AudioSystem` in `PostUpdate`, after world transforms, whenever an audio module provides a mixer: it places the listener, starts sources set to `autoplay`, keeps each voice at its entity's world position with the source's current volume and pitch, and stops voices whose source went away (destroyed entity, removed component, `audio::stop`) or whose scene is no longer the active one. `audio::restart` plays a source again, so gameplay code never handles voice ids; a copied source (`World::clone`) plays its own voice. `AudioListener` is saved in scene files; `AudioSource` is not, as a clip has no file name to write.

## Animation

Models carry their animations (`assets::ModelAnimation`: keyframed translation, rotation and scale channels, each naming a node). `render::instantiateModel` tags each entity it makes with `scene::ModelNode`, its node index, and an `animation::AnimationPlayer` on the model's root plays a clip: it finds its nodes among the entities below it by those indices, so a copied model (`scene::cloneHierarchy`) animates its own nodes, and `animation::updateAnimations` (run by `Application` in `PostUpdate`, before world transforms) advances it, looping or stopping at the end, and writes the sampled values into the nodes' `Transform`. `applyAnimation` poses a model at a given time without a player. Scene files save a player's clip by name: name clips in an `animation::ClipNames` (a `scene::AssetNames`, the template that names any shared asset for scene files) and register `animation::addComponentSerializers(serializers, clips)`, which also keeps the time, speed, looping and whether it plays; an unnamed clip or an unknown name fails the load with a message naming it.

## Particles

A `particles::ParticleEmitter` emits from its entity's world position, continuously (`rate`) or in bursts (`burst`), up to `maxParticles`: each particle leaves within a cone (`direction`, `spread`) at a varied speed, lives a varied lifetime, falls with its `gravity` and slows with its `drag`, its color and size blending from start to end values with age (`colorAt`, `sizeAt`). Particles live in world space, so a moving emitter leaves a trail. Each emitter draws from its own seed, so a run replays identically. A continuous emitter spreads each frame's particles over the frame: each is born where the emitter was when its count came due, along its way since the last update, and already aged since, so a fast emitter leaves an even trail rather than clumps; `inheritVelocity` lets them carry some of the emitter's own motion. With `localDirection` the cone is given in the emitter's own frame and turns with it (an exhaust, a hose), ignoring its scale. `particles::addComponentSerializers` saves an emitter's settings and seed in scene files, not its live particles. `Application` runs `updateParticles` in `PostUpdate`, after world transforms. The forward renderer's particle feature draws them after scene geometry as soft camera-facing discs, tested against depth but not writing it: blended emitters back to front, then `additive` ones, which add light (and glow under bloom when their color exceeds 1).

## Input

Window modules publish keyboard, mouse, and gamepad events; `platform::InputState` turns them into polled state with per-frame transitions, and releases everything when the window loses focus. `platform::InputActions` maps named actions to keys, mouse buttons, gamepad buttons, and stick directions loaded from the `[input]` configuration section, with `value()` for analog strength past a dead zone. `Application` provides it as a service.

## Tools

- `render::DebugDraw` (service of the forward renderer): lines, boxes, spheres, axes, frusta, and text in a stroke font (`text`, facing any direction, for labels in the world) drawn for one frame; `screenLine`, `screenText` and `screenRect` draw in pixels on the finished image, after tone mapping and FXAA, crisp and never hidden, for heads-up debug panels. Overlay shapes stack in the order they were drawn (`overlayBatches`), so a panel drawn later covers the text under it.
- `render::rayThroughPixel` and `render::intersect`, with `IRenderer::meshBounds`, for picking.
- `Scheduler::taskStats()`: CPU time of every task; the `benchmark` sample prints it for a reproducible scene. `Scheduler::lastFramePhaseMs(phase)`: each phase's total over the last whole frame, which `stat unit` adds up into game and render time.
- `editor::Editor` (`Application::levelEditor()`, `F8` / `editor.key`, the `editor` command): the level editor over the running game. While it is open `Application` sets the time scale to 0 (restoring the game's own after), blocks the game's `InputActions`, and captures the cursor while the right mouse button flies the camera. Picking uses colliders exactly (`physics::raycast`), then mesh bounds, then a small ball around lights and cameras. The gizmo works on world axes and writes the local `Transform` through the parent's `WorldTransform`; a rigid body moved by hand restarts from rest (`placedByHand`). Each drag, or each run of edits to one component until the mouse button is released, is one `Change` (the component before and after, copied through `ComponentEditors`) on the undo stack. `ComponentEditors::withEngineComponents()` reflects the engine's components; applications `add<T>` theirs.
- `ui::Context`: an immediate-mode interface drawn on the overlay, for tools and tweaking: describe panels with labels, buttons, checkboxes and sliders every frame from a `ui::Input` (`fromInputState` reads the mouse), and each widget reports whether it changed; `wantsPointer` tells the game to leave clicks over it alone.
- `render::CameraShake`: `Application` advances shakes in `PostUpdate` in game time, and the forward renderer draws the primary camera from `applyCameraShake(worldMatrix, shake)`, so the view shakes while the entity's pose, which gameplay and physics read, does not. `addCameraShakeAtLocation` adds trauma around an impact; the sandbox does it for hard collisions.
- `TraceRecorder` (`Engine::setTrace`, or `--trace <file>` / `app.trace`): every frame, phase and task as a timed span, written in the Chrome trace event format for ui.perfetto.dev or chrome://tracing. Spans nest by time (frame, phase, task), so a slow frame among many shows which task made it slow. Recording is bounded (two million spans by default). The job system's work is on it too, each job and each chunk of a `parallelFor` on the row of the thread that ran it ("main", "worker N"), which shows whether work is really spread: in the sandbox, every chunk stays on main, its scene being too small to share.
- `IRenderer::reloadShaders()`: rebuilds pipelines from the shader files on disk.
- `FileWatcher`: reports files modified, created or removed under watched files or directories, by polling their modification times, for hot reloading; the sandbox reloads its lamp model when the file changes and its shaders when they are rebuilt.
- `log.file`: a copy of the log on disk.
- `Console` (service, `Application::console()`): typed CVars and commands. `Application` provides it before modules initialize so they register theirs in `onInit` (and `remove` them in `onShutdown`: the callbacks are module code); `addValidator` refuses values a CVar cannot take. The forward renderer registers `r.*` CVars seeded from `renderer.*` and applies them from the next frame, as the defaults `PostProcessVolume`s blend over. `--exec` / `console.exec` runs lines at startup; with a window, `ui::ConsoleOverlay` (the key left of 1) types them in game, showing the log, and `InputActions::setBlocked` keeps the game's actions idle meanwhile, including the frame it closes on.
- `TimerManager` (service, `Application::timers()`): one-shot and looping timers ticked in game time just before `onUpdate`; deadlines within a nanosecond count as reached, so summed frame deltas do not make a timer slip a frame.

## Assets

`AssetManager` loads files through the virtual file system and caches them by type and virtual path. Loaders are registered per type and extension (case-insensitive), so a module or an application can add a format without touching the engine:

```cpp
auto mesh = assets.load<assets::MeshData>("app:/meshes/ship.obj");      // blocks
auto sky = assets.loadAsync<assets::ImageData>("app:/textures/sky.png");  // returns at once
// ... later, e.g. in a following frame:
if (sky.ready()) { auto image = sky.get(); }
```

Built-in loaders: `.obj` (`MeshData`), `.png` and `.tga` (`ImageData`, RGBA8), `.wav` (`AudioData`: interleaved float samples, mono or stereo, from 8- to 32-bit integer or 32-bit float PCM), and `.spv` shaders. `makeTone` builds a sound without any file, as the procedural meshes and textures do for geometry.

`decodeGltf` reads glTF 2.0 scenes, `.gltf` (with buffers and images inline or read through a `UriReader`) or `.glb`, into a renderer-agnostic `ModelData`: a node tree (translation, rotation, scale, or a matrix), meshes of triangle primitives (positions, normals computed when absent, UVs, tangents, any component type, interleaved or not), metallic-roughness materials, PNG and baseline JPEG images (`decodeImage` tells them apart by their first bytes), and animations (translation, rotation and scale channels, linear, step or cubic-spline, sampled with `sampleChannel`). Every offset and count is checked against the data it points into, nodes must form trees, and features it does not read (progressive JPEG and other image formats, sparse accessors, other primitive modes) are skipped with a warning or refused with an error. `loadGltf(vfs, "app:/models/ship.gltf")` reads a file and the ones it refers to next to it, through the virtual file system, so a model cannot reach outside its mount point.

In `render`, `uploadModel` turns a `ModelData` into GPU meshes, textures and materials once (`ModelResources`, freed with `releaseModel`), and `instantiateModel(scene, model, resources)` creates as many copies as wanted: an entity per node with `Name`, `Transform` and `Parent` under one root, a `MeshRenderer` per primitive. glTF's metallic-roughness materials map onto the forward renderer's Cook-Torrance GGX `MaterialDesc`.

`loadAsync` reads and decodes on the `JobSystem` service. It is thread-safe: a request for an asset already being loaded joins that load, a failed load is retried on the next request, and the manager waits for loads still in flight when it is destroyed. Built-in loaders handle OBJ, PNG, JPEG (`.jpg`, `.jpeg`: baseline, any chroma subsampling, restart markers), TGA, and SPIR-V.

## Scene files

`scene::ComponentSerializers` saves a world's entities as text and loads them back. The format is the engine's INI dialect, one section per entity:

```ini
[entity.0]
Name.value = Player
Transform.position = 0 1 0
Transform.rotation = 1 0 0 0
Parent.entity = 3
WorldTransform =
```

`withSceneComponents()` knows `Name`, `Transform`, `Parent`, and `WorldTransform`; `render::addComponentSerializers` adds cameras and lights. Applications register their own components with `add<T>(name, save, load)`, using `formatField` / `parseField` for values. An entity marked `scene::Transient` is left out, with everything attached below it: what the game makes as it runs (effects, a player's body) rather than what the level is made of. Entity references are renumbered on save and resolved on load; loading adds to the world and removes what it created if any value is malformed. A `MeshRenderer`'s handles only mean something to the renderer that made them, so it is saved by name: an application names its meshes and materials in a `render::ResourceNames` (`uploadModel` can name a model's, as `<prefix>/<mesh>/<primitive>`) and registers `render::addMeshRendererSerializer(serializers, names)`; loading a name nobody gave is an error naming it.

## Rendering

### RHI

`rhi::IDevice` is a small, explicit description of a GPU: buffers, textures, samplers, shaders, bind groups (descriptor sets), graphics pipelines, and swapchains, all referred to by typed generational handles. A renderer is written against it once and runs on any backend module.

Frame protocol:

```cpp
rhi::ICommandList& commands = device.beginFrame();
rhi::TextureHandle target = device.acquireSwapchainTexture(swapchain);
if (target) {                       // invalid while minimized or resizing
    commands.beginRendering({colorAttachments, &depthAttachment});
    ...
    commands.endRendering();
}
device.endFrame();                  // submits and presents
```

What the backend takes care of, so that renderers do not have to:

- **Resource states.** Image layouts are tracked per texture; attachments, sampled textures, and presented images are transitioned automatically.
- **Lifetimes.** `destroy*` is always safe: the object is released once no in-flight frame can reference it.
- **Resizing.** The swapchain follows its window and is rebuilt when out of date.
- **GPU timings.** Each `beginDebugGroup` / `endDebugGroup` pair is also timed on the GPU with timestamp queries, read back without stalling once the frame's slot comes around again; `lastGpuTimings()` lists them, nested under a `frame` entry, for the last frame the GPU finished (empty where the queue has no timestamps). The forward renderer's groups span whole passes (`shadows`, `scene` with its features inside, `bloom`, `tonemap`, `fxaa`), so they add up to the frame.

The Vulkan backend uses Vulkan 1.3 dynamic rendering (no render pass or framebuffer objects), synchronization2, and Vulkan Memory Allocator. Clip space follows Vulkan conventions (Y down, depth in `[0, 1]`); `render::makeCameraData` flips the projection so the world stays Y-up with counter-clockwise front faces.

The window backend, not the RHI, creates the presentation surface (`IWindow::createVulkanSurface`), because it is the only component that knows the native windowing API. `rhi_vulkan` therefore has no dependency on GLFW, X11, or Wayland.

### Renderer and features

`render::IRenderer` owns meshes, textures, and materials (returned as handles that ECS components store) and draws the active scene during `Phase::Render`. `renderer_forward` renders one color + depth pass; **what** is drawn in that pass is decided by render features, sorted by `order()`:

| Order | Feature | Defined in |
| --- | --- | --- |
| -100 | `sandbox.sky` | the sandbox application |
| 0 | `forward.meshes` | `renderer_forward` |

A feature implements `IRenderFeature` (`onAttach`, `render`, `onDetach`) and is added with `IRenderer::addFeature`. It draws into the color format given in `RenderSetupContext`: a 16-bit float HDR target by default, tone mapped afterwards, so shaders output linear light that may exceed 1. Every feature receives the per-frame constants and the sun's shadow map as bind group 0; shaders get the matching declarations with `#include "phi/frame_uniforms.glsl"`, and `#include "phi/shadows.glsl"` provides `phiSunShadow()` to receive shadows. To cast them, a feature overrides `renderShadows`, called inside the depth-only shadow pass before `render`, once per cascade with the cascade's index in the context.

Without a presentable window the renderer draws into an offscreen target; screenshots read that target back.

### Post-processing and the SSAO graph

Use `--set renderer.hdr=true --set renderer.ssao=true --set renderer.ssao_graph=true` to route ambient occlusion through the graph. The last flag defaults to false. A scene volume can override SSAO intensity down to zero. Use the [studio checks](STUDIO.md) for a controlled comparison with the direct recorder.

| Step | Reads | Writes | Owner and lifetime |
| --- | --- | --- | --- |
| Scene, decals and particles | View uniforms, material data, lights and shadow maps | HDR scene and depth | Forward renderer and post targets, outside this graph |
| Exposure, if enabled | HDR scene, histogram and previous exposure | Histogram and exposure buffer | Persistent, outside this graph |
| `ssao.raw` | Imported sampled depth, frame binding and radius | Temporary half-size R8 image | Graph pool, per active slot |
| `ssao.bilateral` | Depth and raw occlusion | Imported half-size R8 image marked as output | Sampled later by the tone mapper |
| SSR and focus blur | HDR scene and depth | Half-resolution reflection and blur targets | Post targets, outside this graph |
| Bloom, composite, optional FXAA | Scene, active effects, full-resolution depth and exposure | Bloom chain, optional intermediate, final color | Outside this graph |
| Overlay | Final color and per-slot vertex buffer | Final color and optional screenshot | UI panels begin separate layers. Fills precede strokes within each layer. |

The SSAO schedule is compiled when its targets are built. The direct path retains a single raw target. The graph imports depth and the filtered output, keeping the latter alive for tone mapping. Each active device slot resolves a transient raw image. Its bilateral descriptor is keyed by the full texture handle and reused until that handle changes. Resize and shader reload release the descriptors before the pool. At 2560 × 1440 each raw R8 image represents 921,600 bytes before alignment. Two active slots can therefore cost an extra 921,600 bytes compared with direct recording. There is no later transient pass in this graph to alias the raw allocation yet. The frame uniform binding is supplied by the renderer on every execution. GPU debug groups expose both pass names when timestamps are supported.

`RenderGraph::compile` resolves declared read/write edges, including readers declared before a transient's first producer. It rejects missing producers and cycles, culls from outputs and side effects, and tracks lifetimes. Exporting a resource pins it against later aliasing for the rest of the frame. History spanning multiple frames must be retained by its owner and imported. Within a pool, reuse requires a matching descriptor, a retired device slot and non-overlapping pass intervals. Vulkan waits for the slot fence at frame start. The synchronous null device uses one transient slot. Device lifetime must exceed pool lifetime. Call `clear(device)` before device shutdown.

`execute` schedules callbacks and compute barriers after compute dependencies. It does not derive all image layouts, queue transfers or arbitrary alias barriers. For the graphics-only AO path, Vulkan's dynamic rendering commands transition attachment images into renderable layouts and return sampled targets to readable layouts on scope exit. There is no asynchronous compute hand-off here. Assess those hazards explicitly before adding storage-image paths or enabling further aliasing. Live RHI object counters exclude allocations internal to a driver.

## Build system

`cmake/PhiEngine.cmake` provides the building blocks:

| Function | Purpose |
| --- | --- |
| `phi_add_library(name ...)` | Engine library `phi::<name>`. |
| `phi_add_module(name ...)` | Module `phi_module_<name>`: plugin or static library depending on `PHI_SHARED_MODULES`. |
| `phi_target_modules(target modules...)` | Makes modules available to an executable (build dependency, or link + static registration). |
| `phi_compile_shaders(target ...)` | GLSL to SPIR-V with `glslc`, with `#include` dependency tracking. |

Runtime layout, relative to the executable: plugins sit next to it, `assets/engine/` is mounted as `engine:/`, and `assets/<app.name>/` as `app:/`.

## Current limits

Known gaps, listed so they are not mistaken for design decisions:

- One window; `IWindowSystem` exposes a primary window only.
- The forward renderer has a shadow pass, a color pass, and a post pass with bloom, exposure, tone mapping, and FXAA (no temporal or multisample anti-aliasing). The sun casts shadows from four cascades covering `renderer.shadow_distance` in front of the camera, each blending into the next over the last tenth of its range, the last fading out toward the shadow distance; up to four spot lights with `castShadows` (the closest) add a perspective shadow each, in the second row of the same 4 x 2 atlas. Point lights cast none. Culling is per object against the view frustum, and transparent objects are sorted per object, not per triangle.
- The RHI is main-thread only.
- No scripting.
- Only built and run on Linux (GCC and Clang). Windows and macOS code paths exist (library loading, executable path, export macros) but are untested.
