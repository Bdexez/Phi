// Sandbox: a small scene exercising every layer of the engine.
//
//   - modules chosen at runtime (see sandbox.ini)
//   - ECS components and a system defined by the application (Spin)
//   - transform hierarchy (moons orbiting a pivot, carrying point lights)
//   - meshes, textures and materials (one transparent) created through the
//     renderer service
//   - a custom render feature (SkyFeature) plugged into the renderer
//
// Controls (rebindable in the [input] section of sandbox.ini): hold the
// right mouse button to look around, WASD or the arrows to move, Space /
// Left Ctrl to go up / down, Left Shift to move faster, F2 for a screenshot,
// F3 to log a frame profile, F4 for debug gizmos, left click to select an
// object, F5 / F9 to save / load the scene, F6 for a flashlight, F7 to reload
// shaders, F8 to throw a ball, F10 / Delete to duplicate / delete the
// selected object, F11 for fullscreen, F12 for the stats panel, F1 for this
// list on screen, Tab for the settings panel, G to walk
// (Space jumps) or fly, C to throw a crate, the key left of 1 for the
// console (CVars such as r.ssao, commands such as slomo), Escape to quit. A gamepad works too: sticks to
// move and look, bumpers up / down, right trigger to go faster.

#include "FlyCamera.hpp"
#include "Hud.hpp"
#include "Lamps.hpp"
#include "Level.hpp"
#include "Outliner.hpp"
#include "Palette.hpp"
#include "Project.hpp"
#include "Picking.hpp"
#include "Gizmo.hpp"
#include "Browser.hpp"
#include "SceneDocument.hpp"
#include "SettingsPanel.hpp"
#include "Studio.hpp"
#include "SkyFeature.hpp"
#include "Sounds.hpp"
#include "Sparks.hpp"
#include "Spin.hpp"
#include "StudioSerializers.hpp"

#include <phi/animation/Animation.hpp>
#include <phi/app/Application.hpp>
#include <phi/assets/Audio.hpp>
#include <phi/audio/Components.hpp>
#include <phi/audio/Mixer.hpp>
#include <phi/core/FileSystem.hpp>
#include <phi/core/FileWatcher.hpp>
#include <phi/core/JobSystem.hpp>
#include <phi/core/Log.hpp>
#include <phi/editor/Editor.hpp>
#include <phi/particles/Particles.hpp>
#include <phi/physics/Physics.hpp>
#include <phi/render/CameraShake.hpp>
#include <phi/render/DebugDraw.hpp>
#include <phi/render/Model.hpp>
#include <phi/render/ResourceNames.hpp>
#include <phi/render/Serialization.hpp>
#include <phi/scene/Serialization.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <format>
#include <limits>
#include <memory>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

using namespace phi;


class Sandbox final : public app::Application {
protected:
    void onConfigure(Config& config) override {
        config.set("window.title", "Phi sandbox");

        // Default bindings; an [input] section in sandbox.ini overrides them.
        config.setDefault("input.move_forward", "W, Up, LeftStickUp");
        config.setDefault("input.move_back", "S, Down, LeftStickDown");
        config.setDefault("input.move_left", "A, Left, LeftStickLeft");
        config.setDefault("input.move_right", "D, Right, LeftStickRight");
        config.setDefault("input.move_up", "Space, GamepadRightBumper");
        config.setDefault("input.move_down", "LeftControl, GamepadLeftBumper");
        config.setDefault("input.move_fast", "LeftShift, RightTrigger");
        config.setDefault("input.look", "MouseRight");
        config.setDefault("input.look_up", "RightStickUp");
        config.setDefault("input.look_down", "RightStickDown");
        config.setDefault("input.look_left", "RightStickLeft");
        config.setDefault("input.look_right", "RightStickRight");
        config.setDefault("input.screenshot", "F2, GamepadY");
        config.setDefault("input.profile", "F3");
        config.setDefault("input.debug_view", "F4");
        config.setDefault("input.select", "MouseLeft");
        config.setDefault("input.save_scene", "F5");
        config.setDefault("input.load_scene", "F9");
        config.setDefault("input.toggle_fullscreen", "F11");
        config.setDefault("input.flashlight", "F6, GamepadX");
        config.setDefault("input.reload_shaders", "F7");
        config.setDefault("input.throw_ball", "B, GamepadA");  // F8 opens the level editor
        config.setDefault("input.duplicate", "F10");
        config.setDefault("input.delete", "Delete");
        config.setDefault("input.stats", "F12");
        config.setDefault("input.help", "F1");
        config.setDefault("input.panel", "Tab");
        config.setDefault("input.walk", "G, GamepadB");
        config.setDefault("input.throw_crate", "C");
        config.setDefault("input.studio_play", "P");
        config.setDefault("input.studio_pause", "K");
        config.setDefault("input.studio_tool", "T");
        config.setDefault("input.studio_axes", "L");
        config.setDefault("input.studio_snap", "X");
        config.setDefault("input.studio_frame", "F");
        config.setDefault("input.studio_step", "N");
        config.setDefault("input.studio_create", "Insert");
        config.setDefault("input.hierarchy", "H");
        config.setDefault("input.lens_undo", "U");
        config.setDefault("input.lens_redo", "I");
        config.setDefault("input.lens_compare", "B");
        config.setDefault("input.quit", "Escape, GamepadBack");
        // Throws balls and crates on its own (sandbox.demo=true): for
        // headless smoke runs, which have no one at the controls.
        config.setDefault("sandbox.demo", "false");
    }

    Result<> onStart() override {
        const bool project = !engine().config().getString("studio.project").empty();
        studio_ = project || engine().config().getBool("sandbox.studio", false);
        if (studio_) {
            if (!engine().services().has<render::IRenderer>()) {
                return fail("sandbox.studio needs a renderer");
            }
            sceneFile_ = "studio_scene.ini";
            cycleTest_ = engine().config().getBool("sandbox.studio_cycles", false);
            const bool check = engine().config().getBool("sandbox.studio_check", false);
            if ((cycleTest_ || check) && std::filesystem::exists(sceneFile_)) {
                return fail("run the studio check in an empty directory");
            }
            if (const auto built = palette_.create(renderer()); !built) {
                return built;
            }
            registerSerializers();
            if (project) {
                if (cycleTest_ || check) return fail("studio checks require the reference scene");
                if (auto result = openProject(); !result) return result;
                browser_.start(engine());
            } else {
                camera_ = sandbox::buildStudio(scene(), renderer(), palette_.names);
            }
            flyCamera_.adoptFacing(scene().world(), camera_);
            lens_.bind(scene());
            lens_.shareHistory(outliner_.edits(), serializers_);
            outliner_.start(engine());
            engine().setTimeScale(0.0);
            engine().scheduler().add(Phase::EndFrame, "studio.stop", [this](const FrameTime&) {
                if (stopRequested_) {
                    stopPlay();
                }
            });
            if (!engine().config().getBool("sandbox.panel", true)) {
                panel_.toggle();
            }
            engine().scheduler().add(Phase::PreRender, "studio.compare", [this](const FrameTime&) {
                if (comparing_) {
                    lens_.previewSaved(scene().world());
                }
            });
            engine().scheduler().add(Phase::PostRender, "studio.restore", [this](const FrameTime&) {
                lens_.endPreview(scene().world());
            });
            if (project && engine().config().getBool("studio.play", false) && !startPlay()) {
                return fail("project simulation failed");
            }
            return {};
        }
        // Without a renderer module the sandbox still runs its simulation.
        if (engine().services().has<render::IRenderer>()) {
            if (const auto sky = renderer().addFeature(std::make_unique<sandbox::SkyFeature>()); !sky) {
                return sky;
            }
            if (const auto built = palette_.create(renderer()); !built) {
                return built;
            }
        } else {
            log::warn("sandbox", "no renderer module loaded: simulation only");
        }
        buildScene();
        registerSerializers();
        setUpHotReload();
        sounds_.start(engine());
        sparks_.start(engine());
        demo_ = engine().config().getBool("sandbox.demo", false);
        if (editor::Editor* editing = levelEditor()) {
            // The sandbox's own component in the Details panel, and Ctrl+S.
            editing->components()
                .add<sandbox::Spin>("Spin")
                .property("axis", &sandbox::Spin::axis)
                .range(-1.0, 1.0)
                .property("speed", &sandbox::Spin::speed)
                .range(-10.0, 10.0);
            editing->onSave = [this] { saveScene(); };
            editing->serializers = &serializers_;  // the sandbox's components too, for duplicating and undo
        }
        if (demo_) {
            // In game time: slow motion slows the throws, a pause stops them.
            (void)timers().setTimer(0.4, [this] { demoThrow(); }, true);
        }
        // Hard impacts nearby shake the view, harder the harder and closer
        // they hit (the engine advances and renders the shake).
        impacts_ = engine().events().subscribe<physics::Collision>([this](const physics::Collision& event) {
            const f32 impulse = event.contact.impulse;
            if (impulse > kShakeImpulse) {
                render::addCameraShakeAtLocation(scene().world(), event.contact.point, 2.0f, 14.0f,
                                                 std::min((impulse - kShakeImpulse) / 12.0f, 0.6f));
            }
        });

        engine().scheduler().add(Phase::Update, "sandbox.spin", [this](const FrameTime& time) {
            sandbox::spinSystem(scene().world(), engine().services().get<JobSystem>(), static_cast<f32>(time.delta));
        });
        return {};
    }

    bool onCloseRequested() override {
        if (!studio_) return true;
        if (editScene_) {
            stopRequested_ = true;
            return false;
        }
        if (gizmo_.active()) return false;
        if (!outliner_.edits().dirty() && !lens_.dirty(scene().world())) return true;
        const auto now = std::chrono::steady_clock::now();
        if (now < confirmUntil_) return true;
        confirmUntil_ = now + std::chrono::seconds(4);
        log::warn("studio", "unsaved changes: F5 to save or close again within four seconds to discard");
        return false;
    }

    void onUpdate(const FrameTime& time) override {
        // The level editor (F8) has the mouse, the keyboard and the corners
        // of the screen while it is open; the camera it flew is ours after.
        const bool editing = levelEditor() != nullptr && levelEditor()->active();
        if (wasEditing_ && !editing) {
            flyCamera_.adoptFacing(scene().world(), camera_);
        }
        wasEditing_ = editing;
        if (editing) {
            sparks_.update(scene().world());
            return;
        }
        hud_.update(engine(), time, scene().world().entityCount(), actions(), window());
        if (studio_) {
            if (cycleTest_) {
                checkPlay(time.frame);
                return;
            }
            if (editScene_) {
                updatePlay(time);
                return;
            }
            if (std::chrono::steady_clock::now() < confirmUntil_) {
                if (auto* debug = engine().services().tryGet<render::DebugDraw>()) {
                    debug->screenText({12, 42}, "Unsaved edits - F5 save or Esc again to discard", 15, Vec4(1, 0.6f, 0, 1));
                }
            }
            if (gizmo_.active()) {
                manipulate();
                return;
            }
            if (project_ && input() && !outliner_.wantsKeyboard()) {
                const auto& eye = scene().world().get<scene::Transform>(camera_);
                if (browser_.draw(engine(), *project_, scene(), *input(), selected_, outliner_.edits(),
                                  eye.position + eye.forward() * 4.0f)) return;
            }
            if (actions() && input()) {
                outliner_.draw(engine(), scene().world(), *input(), *actions(), selected_, serializers_);
            }
            lens_.select(scene().world(), selected_);
            updateStudio(time);
            if (outliner_.wantsKeyboard()) {
                highlightSelection();
                return;
            }
            if (manipulate()) return;
            if (actions() && actions()->pressed("studio_play")) {
                startPlay();
                return;
            }
        } else {
            updatePlayground(time);
        }
        if (const auto* controls = actions(); controls != nullptr && input() != nullptr) {
            // Real time: the camera flies on through slow motion or a pause.
            flyCamera_.update(scene().world(), *controls, *input(), window(), static_cast<f32>(time.unscaledDelta),
                              panel_.wantsPointer() || outliner_.wantsPointer() || browser_.wantsPointer());
        }

        if (const platform::InputActions* controls = actions(); controls != nullptr) {
            if (controls->pressed("quit") && onCloseRequested()) {
                engine().requestExit();
            }
            if (controls->pressed("screenshot") && engine().services().has<render::IRenderer>()) {
                renderer().requestScreenshot(std::format("screenshot_{}.png", time.frame));
            }
            if (controls->pressed("profile")) {
                logProfile();
            }
            if (controls->pressed("debug_view")) {
                debugView_ = !debugView_;
            }
            if (controls->pressed("stats")) {
                hud_.toggleStats();
            }
            if (controls->pressed("help")) {
                hud_.toggleHelp();
            }
            if (controls->pressed("panel")) {
                panel_.toggle();
            }
            if (controls->pressed("walk")) {
                flyCamera_.setWalking(scene().world(), !flyCamera_.walking());
                log::info("sandbox", "{}", flyCamera_.walking() ? "walking (G to fly)" : "flying (G to walk)");
            }
            if (controls->pressed("select") && !panel_.wantsPointer() && !outliner_.wantsPointer() && !browser_.wantsPointer()) {
                selectUnderCursor();  // unless the click was on the panel
            }
            if (controls->pressed("save_scene")) {
                saveScene();
            }
            if (controls->pressed("load_scene")) {
                loadScene();
            }
            if (controls->pressed("flashlight")) {
                toggleFlashlight();
            }
            if (controls->pressed("throw_ball")) {
                throwBall();
            }
            if (controls->pressed("throw_crate")) {
                throwCrate();
            }
            if (studio_ && controls->pressed("studio_create")) {
                createCube();
            }
            if (controls->pressed("duplicate")) {
                duplicateSelection();
            }
            if (controls->pressed("delete") && canChangeBranch()) {
                if (!studio_) {
                    scene::destroyHierarchy(scene().world(), selected_);
                    selected_ = {};
                } else if (outliner_.edits().erase(scene().world(), selected_, serializers_)) {
                    selected_ = {};
                } else {
                    log::warn("studio", "cannot capture selection for undo");
                }
            }
            if (controls->pressed("reload_shaders") && engine().services().has<render::IRenderer>()) {
                if (const auto reloaded = renderer().reloadShaders(); !reloaded) {
                    log::error("sandbox", "{}", reloaded.error().message);
                }
            }
            if (platform::IWindow* target = window(); target != nullptr && controls->pressed("toggle_fullscreen")) {
                target->setFullscreen(!target->fullscreen());
            }
        }
        if (debugView_) {
            drawDebugView();
        }
        highlightSelection();
    }

private:
    bool manipulate() {
        auto* debug = engine().services().tryGet<render::DebugDraw>();
        if (!actions() || !input() || !debug) return false;
        using Mode = sandbox::Gizmo::Mode;
        if (!gizmo_.active()) {
            if (actions()->pressed("studio_tool")) {
                gizmo_.mode = gizmo_.mode == Mode::Move ? Mode::Rotate :
                              gizmo_.mode == Mode::Rotate ? Mode::Scale : Mode::Move;
            }
            if (actions()->pressed("studio_axes")) gizmo_.local = !gizmo_.local;
            if (actions()->pressed("studio_snap")) gizmo_.snap = !gizmo_.snap;
        }
        auto& world = scene().world();
        if (picked_ && picked_->entity != selected_) picked_.reset();
        if (!world.has<scene::WorldTransform>(selected_) && !gizmo_.active()) return false;
        const auto hit = picked_.value_or(sandbox::Hit{selected_, {}, 0});
        const Extent2D extent = renderer().renderExtent();
        const auto view = render::makeCameraData(world.get<scene::WorldTransform>(camera_).matrix,
            world.get<render::Camera>(camera_), static_cast<float>(extent.width) / static_cast<float>(std::max(1u, extent.height)));
        if (actions()->pressed("studio_frame") && !gizmo_.active() && selected_ != camera_) {
            Mat4 target = world.get<scene::WorldTransform>(selected_).matrix;
            const auto* batch = world.tryGet<render::InstancedMesh>(selected_);
            if (batch && hit.instance && *hit.instance < batch->instances.size()) target *= batch->instances[*hit.instance];
            auto& eye = world.get<scene::Transform>(camera_);
            eye.position = Vec3(target[3]) - eye.forward() * 3.0f;
        }
        debug->screenText({12, 65}, std::format("T {}   L {}   X {}   F frame",
            gizmo_.mode == Mode::Move ? "move" : gizmo_.mode == Mode::Rotate ? "rotate" : "scale",
            gizmo_.local ? "local" : "world", gizmo_.snap ? "snap" : "free"), 12, Vec4(1));
        return gizmo_.draw(world, hit, view.viewProjection, extent, *debug, ui::fromInputState(*input()),
                           panel_.wantsPointer() || outliner_.wantsPointer() || browser_.wantsPointer(), actions()->pressed("quit"), outliner_.edits(), outliner_.selection());
    }

    void updatePlayground(const FrameTime& time) {
        sparks_.update(scene().world());
        const auto requests = panel_.draw(engine(), scene().world(), input(), {platformMoving_, sparks_.enabled, debugView_});
        if (requests.throwCrate) {
            throwCrate();
        }
        if (requests.throwBall) {
            throwBall();
        }
        if (requests.clearThrows) {
            clearThrows();
        }
        pollHotReload(time);
    }

    // Keep the edit scene, camera controller and selection alive. Only the
    // serialized studio is simulated. Never interpret edit handles in play.
    bool startPlay() {
        if (!canSerialize()) return false;
        auto& scenes = engine().services().get<scene::SceneManager>();
        const auto text = sceneText();
        auto& play = scenes.create("Studio play");
        const auto loaded = serializers_.load(play.world(), text);
        const auto camera = sandbox::cameraFor(play, true);
        if (!loaded || !play.world().has<scene::Transform, render::Camera>(camera)) {
            log::error("studio", "cannot start simulation: {}", loaded ? "missing camera" : loaded.error().message);
            scenes.destroy(play);
            return false;
        }
        play.world().view<render::Camera>().each([&](ecs::Entity entity, render::Camera& lens) {
            lens.primary = entity == camera;
        });
        editScene_ = scenes.active();
        scenes.setActive(&play);
        comparing_ = false;
        playCamera_.adoptFacing(play.world(), camera);
        editCamera_ = camera_;
        camera_ = camera;
        editBalls_ = std::exchange(balls_, {});
        editCrates_ = std::exchange(crates_, {});
        engine().setTimeScale(1.0);
        return true;
    }

    void updatePlay(const FrameTime& time) {
        if (project_ && time.frame == 3) {
            usize animated = 0;
            scene().world().view<const animation::AnimationPlayer>().each([&](const animation::AnimationPlayer& player) {
                if (player.time > 0 && !player.targets.empty()) ++animated;
            });
            log::info("project", "playing {} animated models", animated);
        }
        const auto* controls = actions();
        if (!controls || !input()) {
            return;
        }
        if (controls->pressed("quit") || controls->pressed("studio_play")) {
            stopRequested_ = true;
            return;
        }
        if (controls->pressed("studio_pause")) {
            engine().setTimeScale(engine().timeScale() == 0 ? 1 : 0);
        }
        if (controls->pressed("studio_step")) {
            engine().setTimeScale(0);
            engine().requestStep();
        }
        playCamera_.update(scene().world(), *controls, *input(), window(), static_cast<f32>(time.unscaledDelta));
        if (controls->pressed("throw_ball")) {
            throwBall();
        }
        if (controls->pressed("throw_crate")) {
            throwCrate();
        }
        if (controls->pressed("screenshot")) {
            renderer().requestScreenshot(std::format("screenshot_{}.png", time.frame));
        }
        if (auto* debug = engine().services().tryGet<render::DebugDraw>()) {
            debug->screenText({12, 88}, engine().timeScale() == 0 ? "PAUSED" : "PLAY", 14, Vec4(1.0f));
        }
    }

    void stopPlay() {
        auto& scenes = engine().services().get<scene::SceneManager>();
        auto& play = scene();
        scenes.setActive(editScene_);
        editScene_ = nullptr;
        scenes.destroy(play);
        camera_ = editCamera_;
        playCamera_ = {};
        balls_ = std::move(editBalls_);
        crates_ = std::move(editCrates_);
        if (auto* mixer = engine().services().tryGet<audio::Mixer>()) {
            mixer->stopAll(0);
        }
        if (window()) {
            window()->setCursorCaptured(false);
        }
        engine().setTimeScale(0.0);
        stopRequested_ = false;
        panel_.resetInput();
    }

    bool preparePlayCheck() {
        createCube();
        auto& world = scene().world();
        auto& edits = outliner_.edits();
        if (!edits.reparent(world, selected_, scene().find("Floor"))) {
            return false;
        }
        auto moved = world.get<scene::Transform>(selected_);
        const auto initial = moved.position;
        moved.position.x += 1;
        if (!edits.set(world, selected_, moved, false, false) || !edits.undo(world, &serializers_) ||
            world.get<scene::Transform>(selected_).position != initial) {
            return false;
        }
        editSnapshot_ = sceneText();
        saveScene();
        return !edits.dirty();
    }

    bool checkCube() {
        const auto cube = scene().find("Cube");
        auto& world = scene().world();
        return world.has<scene::Parent, render::MeshRenderer, physics::BoxCollider>(cube) &&
               world.get<scene::Parent>(cube).entity == scene().find("Floor");
    }

    // One edit frame, one running frame, one paused frame and one step.
    void checkPlay(u64 frame) {
        if (frame == 0) {
            cycleOk_ = preparePlayCheck();
        }
        if (!cycleOk_ || frame > 40) {
            return;
        }
        if (frame == 40) {
            if (!editScene_ && selected_ == scene().find("Cube") && sceneText() == editSnapshot_ &&
                engine().services().get<scene::SceneManager>().sceneCount() == 1) {
                loadScene();
                if (!selected_.valid() && checkCube() && sceneText() == editSnapshot_) {
                    log::info("studio", "10 isolated simulations verified, child reopened");
                }
            }
            return;
        }
        if (frame % 4 == 0) {
            cycleOk_ = sceneText() == editSnapshot_ && selected_ == scene().find("Cube") && startPlay() && checkCube();
            if (cycleOk_) {
                throwBall();
                cycleOk_ = !balls_.empty();
            }
        } else if (frame % 4 == 1) {
            pausedAt_ = scene().world().get<scene::Transform>(balls_.back()).position;
            engine().setTimeScale(0);
        } else if (frame % 4 == 2) {
            cycleOk_ = scene().world().get<scene::Transform>(balls_.back()).position == pausedAt_;
            engine().requestStep();
        } else {
            cycleOk_ = scene().world().get<scene::Transform>(balls_.back()).position != pausedAt_;
            stopRequested_ = true;
        }
    }

    void updateStudio(const FrameTime& time) {
        auto& world = scene().world();
        comparing_ = !outliner_.wantsKeyboard() && actions() && actions()->down("lens_compare");
        if (!outliner_.wantsKeyboard() && actions() && actions()->pressed("lens_undo")) {
            lens_.undo(world);
        }
        if (!outliner_.wantsKeyboard() && actions() && actions()->pressed("lens_redo")) {
            lens_.redo(world);
        }
        if (engine().config().getBool("sandbox.studio_check", false)) {
            checkStudio(time.frame);
        }
        panel_.drawLens(engine(), world, input(), lens_, world.get<scene::Transform>(camera_).position, comparing_);
    }

    // Exercise the same editor and disk path as the interactive controls.
    void checkStudio(u64 frame) {
        auto& world = scene().world();
        auto values = lens_.read(world);
        if (!values || frame > 5) {
            return;
        }
        if (frame == 0) {
            values->intensity = 0.8f;
            values->distance = 25.0f;
            values->focus = 4.0f;
            values->range = 1.5f;
            values->blur = 12.0f;
            expected_ = values;
            lens_.edit(world, *values);
        } else if (frame == 1) {
            checkOk_ = lens_.undo(world) && !lens_.dirty(world);
        } else if (frame == 2) {
            checkOk_ &= lens_.redo(world) && lens_.read(world) == expected_;
            saveScene();
            checkOk_ &= !lens_.dirty(world);
        } else if (frame == 3) {
            lens_.edit(world, sandbox::LensValues(render::PostProcessVolume{}));
        } else if (frame == 4) {
            loadScene();
        } else if (frame == 5 && checkOk_ && values == expected_ && !lens_.undo(world)) {
            log::info("studio", "lens edit, undo, redo and reload verified");
        }
    }

    // --- Scene files ---------------------------------------------------------------
    // Shows how applications extend scene files: Spin is the sandbox's own
    // component, and MeshRenderer handles are saved as model names.

    Result<> openProject() {
        const auto& config = engine().config();
        const bool create = config.getBool("studio.new", false);
        auto& project = project_.emplace();
        if (auto result = project.open(config.getString("studio.project"), create, config.getString("studio.scene"),
                                       renderer(), palette_.names, clips_); !result) return result;
        const auto legacy = config.getString("studio.migrate");
        if (!legacy.empty()) {
            if (!create) return fail("migration requires a new project");
            project.useReferencePalette();
        }
        if (project.catalog().getString("project.palette") == "studio") {
            // Build the known resources but never merge demo entities into
            // the authored level. A migration always writes a separate file.
            scene::Scene reference("reference resources");
            sandbox::buildStudio(reference, renderer(), palette_.names);
        }
        asset_ = config.getString("studio.asset", "Lamp");
        const auto source = config.getString("studio.import");
        const auto replacement = config.getString("studio.reimport");
        if (!source.empty() && !replacement.empty()) return fail("choose either import or reimport");
        bool changed = create;
        if (!source.empty() || !replacement.empty()) {
            std::filesystem::path path = source.empty() ? replacement : source;
            if (path == "lamp") {
                const auto bundled = engine().services().get<VirtualFileSystem>().resolve("app:/models/lamp.gltf");
                if (!bundled) return std::unexpected(bundled.error());
                path = *bundled;
            }
            if (auto result = project.import(path, asset_, !replacement.empty()); result) {
                changed = true;
            } else if (replacement.empty() || !project.catalog().has("assets." + asset_)) {
                return result;
            } else {
                log::warn("project", "reimport rejected, retaining previous version: {}", result.error().message);
            }
        }
        if (auto result = project.loadVariants(); !result) return result;

        auto& world = scene().world();
        sceneFile_ = project.scenePath().string();
        if (!legacy.empty()) {
            auto text = fs::readTextFile(legacy);
            if (!text) return std::unexpected(text.error());
            if (!restoreScene(*text, legacy)) return fail("invalid legacy scene");
            const auto lens = scene().find(sandbox::LensEditor::kName);
            if (!world.has<render::PostProcessVolume>(lens) || sandbox::role(scene(), "game").valid()) {
                return fail("expected a legacy reference studio");
            }
            const auto game = scene().createEntity("Game camera");
            const auto camera = world.get<render::Camera>(camera_);
            world.emplace<render::Camera>(game, camera).primary = false;
            world.get<scene::Transform>(game) = world.get<scene::Transform>(camera_);
            sandbox::identifyMissing(world);
            world.get<sandbox::Identity>(camera_).role = "navigation";
            world.get<sandbox::Identity>(game).role = "game";
            world.get<sandbox::Identity>(lens).role = "lens";
        } else if (create) {
            camera_ = scene().createEntity("View");
            world.emplace<render::Camera>(camera_);
            world.get<scene::Transform>(camera_).position = {0, 1.5f, 5};
            const auto game = scene().createEntity("View");
            world.emplace<render::Camera>(game).primary = false;
            world.get<scene::Transform>(game).position = {0, 1.5f, 5};
            const auto lens = scene().createEntity("Global");
            world.emplace<render::PostProcessVolume>(lens);
            world.emplace<render::DirectionalLight>(scene().createEntity("Sun"));
            sandbox::identifyMissing(world);
            world.get<sandbox::Identity>(camera_).role = "navigation";
            world.get<sandbox::Identity>(game).role = "game";
            world.get<sandbox::Identity>(lens).role = "lens";
        } else {
            const auto text = fs::readTextFile(sceneFile_);
            if (!text) return std::unexpected(text.error());
            if (!restoreScene(*text, sceneFile_)) return fail("cannot open project scene '{}'", sceneFile_);
        }
        if (const auto name = config.getString("studio.save_as"); !name.empty()) {
            if (auto result = project.saveAs(name); !result) return result;
            sceneFile_ = project.scenePath().string();
            changed = true;
        }
        if (const auto name = config.getString("studio.select"); !name.empty()) {
            const auto matches = scene().findAll(name);
            if (matches.size() != 1) return fail("expected one object named '{}'", name);
            selected_ = matches.front();
        }
        if (config.getBool("studio.place", false)) {
            auto placed = project.place(scene(), asset_, Vec3(0));
            if (!placed) return std::unexpected(placed.error());
            selected_ = *placed;
            changed = true;
        }
        if (config.getBool("studio.duplicate", false)) {
            if (!canChangeBranch()) return fail("select an editable branch to duplicate");
            if (!duplicateSelection()) return fail("cannot duplicate branch");
            changed = true;
        }
        if (const auto name = config.getString("studio.rename"); !name.empty()) {
            if (!canChangeBranch() || name.find_first_of("\r\n") != name.npos) return fail("invalid rename");
            world.get<scene::Name>(selected_).value = name;
            changed = true;
        }
        if (const auto position = config.getString("studio.position"); !position.empty()) {
            if (!canChangeBranch()) return fail("select an editable object to move");
            auto& pose = world.get<scene::Transform>(selected_);
            if (auto r = scene::parseField({{"position", position}}, "position", pose.position); !r) return r;
            changed = true;
        }
        scene::Fields edits;
        for (const std::string key : {"roughness", "metallic", "emission", "color", "albedo"}) {
            if (auto value = config.find("studio." + key)) edits[key] = *value;
        }
        if (!edits.empty()) {
            if (!world.has<render::MeshRenderer>(selected_)) {
                for (auto part : scene::branch(world, selected_)) {
                    if (world.has<render::MeshRenderer>(part)) {
                        selected_ = part;
                        break;
                    }
                }
            }
            auto* mesh = world.tryGet<render::MeshRenderer>(selected_);
            if (!mesh) return fail("select an imported mesh or model root");
            auto local = project.variant(mesh->material, edits);
            if (!local) return std::unexpected(local.error());
            mesh->material = *local;
            changed = true;
        }
        if (changed && !saveScene()) return fail("cannot save project changes");
        if (const auto move = config.getString("studio.move"); !move.empty()) {
            if (auto result = project.move(asset_, move); !result) return result;
        }
        log::info("project", "opened {} with {} animated models", project.sceneName(),
                  world.view<animation::AnimationPlayer>().count());
        world.view<const render::MeshRenderer>().each([&](ecs::Entity entity, const render::MeshRenderer& mesh) {
            if (const auto* material = project.material(mesh.material)) {
                const auto* label = world.tryGet<scene::Name>(entity);
                log::info("project", "{} {} roughness {}", label ? label->value : "(unnamed)",
                          palette_.names.nameOf(mesh.material), material->roughness);
            }
        });
        return {};
    }

    std::optional<sandbox::Project> project_;
    std::string asset_;
    std::string sceneFile_ = "sandbox_scene.ini";


    void registerSerializers() {
        serializers_ = sandbox::studioSerializers(clips_, engine().services().has<render::IRenderer>()
                                                             ? &palette_.names : nullptr);
    }

    bool canSerialize() const {
        const auto coverage = serializers_.checkCoverage(scene().world());
        if (!coverage) log::error("studio", "{}", coverage.error().message);
        return coverage.has_value();
    }

    bool saveScene() {
        if (!canSerialize()) return false;
        if (studio_) lens_.finish(scene().world());
        if (project_) sandbox::identifyMissing(scene().world());
        const std::string text = sceneText();
        // A new scene must exist before a manifest can select it. For an
        // existing one, publish newly referenced immutable materials first.
        std::error_code fileError;
        const bool newScene = project_ && !std::filesystem::exists(sceneFile_, fileError);
        if (fileError) return false;
        if (project_ && !newScene) {
            if (auto checked = sandbox::validateScene(serializers_, text, true); !checked) {
                log::error("project", "{}", checked.error().message);
                return false;
            }
            if (auto result = project_->publish(); !result) {
                log::error("project", "{}", result.error().message);
                return false;
            }
        }
        if (const auto written = sandbox::saveSceneFile(sceneFile_, serializers_, text, studio_); !written) {
            log::error("sandbox", "{}", written.error().message);
            return false;
        }
        if (newScene) {
            if (auto result = project_->publish(); !result) {
                log::error("project", "{}", result.error().message);
                return false;
            }
        }
        if (studio_) {
            lens_.markSaved(scene().world());
            outliner_.markSaved();
            confirmUntil_ = {};
        }
        log::info("sandbox", "scene saved to {} ({} entities)", sceneFile_, scene().world().entityCount());
        return true;
    }

    void loadScene() {
        if (!canSerialize()) return;
        const auto text = fs::readTextFile(std::filesystem::path(sceneFile_));
        if (!text) {
            log::warn("sandbox", "{}", text.error().message);
            return;
        }
        restoreScene(*text, sceneFile_);
    }

    /// The scene as a scene file's text.
    [[nodiscard]] std::string sceneText() const { return serializers_.save(scene().world()); }

    /// Replaces the scene with the one in `text` (read from `origin`), if it
    /// loads: a broken file must not leave the sandbox empty.
    bool restoreScene(std::string_view text, std::string_view origin) {
        if (const auto checked = sandbox::validateScene(serializers_, text, studio_); !checked) {
            log::error("sandbox", "cannot load {}: {}", origin, checked.error().message);
            return false;
        }
        ecs::World& world = scene().world();
        world.clear();
        if (const auto loaded = serializers_.load(world, text); !loaded) {
            // Validated above: only a bug could get here.
            log::error("sandbox", "reloading {} failed: {}", origin, loaded.error().message);
        }
        camera_ = sandbox::cameraFor(scene(), false);
        if (studio_) {
            lens_.bind(scene());
            lens_.shareHistory(outliner_.edits(), serializers_);
            panel_.resetInput();
            outliner_.reset();
        } else {
            addCameraShake();
        }
        selected_ = {};
        picked_.reset();
        flyCamera_.adoptFacing(world, camera_);
        platform_ = scene().find("Platform");
        // The throws came back with the scene: track them again, so the
        // oldest still go first and "clear throws" reaches them.
        balls_ = scene().findAll("Ball");
        crates_ = scene().findAll("Crate");
        log::info("sandbox", "scene loaded from {} ({} entities)", origin, world.entityCount());
        return true;
    }

    /// Throws a bouncing ball from the camera; the oldest goes once there
    /// are too many.
    void throwBall() {
        if (!palette_.sphere.valid()) {
            return;  // nothing to draw it with
        }
        ecs::World& world = scene().world();
        const scene::Transform eye = world.get<scene::Transform>(camera_);
        const ecs::Entity ball = scene().createEntity("Ball");
        scene::Transform& transform = world.get<scene::Transform>(ball);
        transform.position = eye.position + eye.forward() * 1.0f;
        transform.scale = Vec3(0.6f);
        world.emplace<render::MeshRenderer>(ball, palette_.sphere, palette_.ball);
        world.emplace<physics::SphereCollider>(ball, 0.5f);
        world.emplace<physics::RigidBody>(
            ball, physics::RigidBody{.velocity = eye.forward() * 12.0f + Vec3(0.0f, 2.0f, 0.0f),
                                     .restitution = 0.7f,
                                     .angularDamping = 1.5f});  // rolls to a stop in a few seconds
        sandbox::Sparks::addTrail(world, ball);
        sounds_.playThrow(engine());
        balls_.push_back(ball);
        if (balls_.size() > kMaxBalls) {
            world.destroy(balls_.front());
            balls_.erase(balls_.begin());
        }
    }

    /// Demo mode: a throw every 0.4 s of game time, balls and crates in turn,
    /// sweeping from left to right, as someone at the controls would.
    void demoThrow() {
        scene::Transform* eye = scene().world().tryGet<scene::Transform>(camera_);
        if (eye == nullptr) {
            return;
        }
        const Quat facing = eye->rotation;
        const f32 sweep = 0.4f * std::sin(static_cast<f32>(demoThrows_) * 0.7f);
        eye->rotation = glm::angleAxis(sweep, Vec3(0.0f, 1.0f, 0.0f)) * facing;
        if (demoThrows_ % 2 == 0) {
            throwBall();
        } else {
            throwCrate();
        }
        eye->rotation = facing;
        ++demoThrows_;
        if (demoThrows_ == 6) {
            // Halfway: save and load back, in memory, with things in flight.
            demoReloads_ += restoreScene(sceneText(), "the demo's own save") ? 1 : 0;
        }
    }

    /// Removes every thrown ball and crate.
    void clearThrows() {
        for (const ecs::Entity thrown : balls_) {
            scene().world().destroy(thrown);
        }
        for (const ecs::Entity thrown : crates_) {
            scene().world().destroy(thrown);
        }
        balls_.clear();
        crates_.clear();
    }

    /// Throws a tumbling crate from the camera; the oldest goes once there
    /// are too many.
    void throwCrate() {
        if (!palette_.cube.valid()) {
            return;
        }
        ecs::World& world = scene().world();
        const scene::Transform eye = world.get<scene::Transform>(camera_);
        const ecs::Entity crate = scene().createEntity("Crate");
        scene::Transform& transform = world.get<scene::Transform>(crate);
        transform.position = eye.position + eye.forward() * 1.2f;
        transform.rotation = eye.rotation;
        transform.scale = Vec3(0.7f);
        world.emplace<render::MeshRenderer>(crate, palette_.cube, palette_.cubes[crates_.size() % kCubeCount]);
        world.emplace<physics::BoxCollider>(crate, Vec3(0.5f));
        world.emplace<physics::RigidBody>(
            crate, physics::RigidBody{.velocity = eye.forward() * 8.0f + Vec3(0.0f, 2.0f, 0.0f),
                                      .angularVelocity = eye.right() * -4.0f,  // end over end
                                      .restitution = 0.2f,
                                      .friction = 0.7f});
        crates_.push_back(crate);
        if (crates_.size() > kMaxBalls) {
            world.destroy(crates_.front());
            crates_.erase(crates_.begin());
        }
    }

    void createCube() {
        auto& world = scene().world();
        const auto eye = world.get<scene::Transform>(camera_);
        selected_ = scene().createEntity("Cube");
        world.get<scene::Transform>(selected_).position = eye.position + eye.forward() * 3.0f;
        world.emplace<render::MeshRenderer>(selected_, palette_.cube, palette_.cubes.front());
        world.emplace<physics::BoxCollider>(selected_, Vec3(0.5f));
        outliner_.edits().created(world, selected_);
    }

    bool canChangeBranch() const {
        const auto& world = scene().world();
        if (!world.alive(selected_) || selected_ == camera_) {
            return false;
        }
        if (studio_) {
            for (const auto entity : scene::branch(world, selected_)) {
                if (!sandbox::Outliner::editable(world, entity)) {
                    return false;
                }
            }
        }
        return true;
    }

    /// Copies the selected object and everything attached to it, a little
    /// above the original, and selects the copy.
    bool duplicateSelection() {
        ecs::World& world = scene().world();
        if (!canChangeBranch()) return false;
        if (studio_) {
            const auto copy = outliner_.edits().duplicate(world, selected_, serializers_);
            if (!copy) {
                log::error("studio", "{}", copy.error().message);
                return false;
            }
            selected_ = *copy;
        } else {
            selected_ = scene::cloneHierarchy(world, selected_);
        }
        if (auto* transform = world.tryGet<scene::Transform>(selected_)) transform->position.y += 1.5f;
        return selected_.valid();
    }

    void toggleFlashlight() {
        ecs::World& world = scene().world();
        if (const ecs::Entity torch = scene().find("Flashlight"); torch.valid()) {
            world.destroy(torch);
            return;
        }
        const ecs::Entity torch = scene().createEntity("Flashlight");
        world.emplace<scene::Parent>(torch, camera_);
        world.get<scene::Transform>(torch).position = Vec3(0.3f, -0.2f, 0.0f);  // held low and right
        world.emplace<render::SpotLight>(
            torch, render::SpotLight{.color = Vec3(1.0f, 0.95f, 0.8f),
                                     .intensity = 30.0f,
                                     .range = 25.0f,
                                     .innerAngle = glm::radians(12.0f),
                                     .outerAngle = glm::radians(22.0f),
                                     .castShadows = true});
    }

    /// Picks the nearest drawn object under the cursor (broad phase followed by triangle tests).
    void selectUnderCursor() {
        const platform::InputState* pointer = input();
        if (pointer == nullptr || !engine().services().has<render::IRenderer>()) {
            return;
        }
        ecs::World& world = scene().world();
        const Extent2D extent = renderer().renderExtent();
        const render::CameraData view = render::makeCameraData(
            world.get<scene::WorldTransform>(camera_).matrix, world.get<render::Camera>(camera_),
            static_cast<f32>(extent.width) / static_cast<f32>(std::max(extent.height, 1u)));
        // InputState already reports framebuffer pixels, including on HiDPI.
        const auto ray = render::rayThroughPixel(view.viewProjection, pointer->mousePosition(), extent);
        const auto hit = sandbox::pick(world, ray, [&](render::MeshHandle mesh) -> std::optional<sandbox::PickGeometry> {
            const auto bounds = renderer().meshBounds(mesh);
            if (!bounds) return {};
            const auto name = palette_.names.nameOf(mesh);
            const auto* data = project_ ? project_->geometry(mesh) : nullptr;
            static const auto cube = assets::makeCube();
            static const auto floor = assets::makePlane(20);
            static const auto ground = assets::makePlane(40, 20);
            if (mesh == palette_.cube || name == "studio/cube") data = &cube;
            if (name == "studio/floor") data = &floor;
            if (mesh == palette_.plane) data = &ground;
            if (mesh == palette_.sphere) {
                static const auto sphere = assets::makeSphere(0.5f, 48, 24);
                data = &sphere;
            }
            return sandbox::PickGeometry{*bounds, data};
        });
        const bool extend = studio_ && hit && !hit->instance &&
            (pointer->keyDown(platform::Key::LeftShift) || pointer->keyDown(platform::Key::RightShift));
        outliner_.select(selected_, hit ? hit->entity : ecs::Entity{}, extend);
        picked_ = hit;
        if (const auto* name = world.tryGet<scene::Name>(selected_)) {
            log::info("sandbox", "selected '{}'", name->value);
        }
    }

    /// Circles the selected object.
    void highlightSelection() {
        auto* debug = engine().services().tryGet<render::DebugDraw>();
        ecs::World& world = scene().world();
        const auto* mesh = world.tryGet<render::MeshRenderer>(selected_);
        if (debug == nullptr || mesh == nullptr) {
            return;
        }
        if (const auto bounds = renderer().meshBounds(mesh->mesh)) {
            const render::BoundingSphere around =
                render::transformSphere(*bounds, world.get<scene::WorldTransform>(selected_).matrix);
            debug->sphere(around.center, around.radius, Vec4(1.0f, 0.85f, 0.1f, 1.0f), 48);
        }
    }

    /// Gizmos: the sun's direction, point light ranges, the axes and names
    /// of everything drawn, and physics colliders.
    void drawDebugView() {
        auto* debug = engine().services().tryGet<render::DebugDraw>();
        if (debug == nullptr) {
            return;
        }
        ecs::World& world = scene().world();
        world.view<const render::DirectionalLight>().each([&](const render::DirectionalLight& sun) {
            const Vec3 from(0.0f, 6.0f, 0.0f);
            debug->line(from, from + glm::normalize(sun.direction) * 3.0f, Vec4(1.0f, 0.9f, 0.2f, 1.0f));
        });
        world.view<const render::PointLight, const scene::WorldTransform>().each(
            [&](const render::PointLight& light, const scene::WorldTransform& transform) {
                debug->sphere(Vec3(transform.matrix[3]), light.range, Vec4(light.color, 0.6f), 48);
            });
        world.view<const render::MeshRenderer, const scene::WorldTransform>().each(
            [&](const render::MeshRenderer&, const scene::WorldTransform& transform) {
                debug->axes(transform.matrix, 0.75f);
            });
        // Names above what is drawn, facing the camera.
        if (world.has<scene::Transform>(camera_)) {
            const scene::Transform& eye = world.get<scene::Transform>(camera_);
            const Vec3 right = eye.right();
            const Vec3 up = eye.rotation * Vec3(0.0f, 1.0f, 0.0f);
            world.view<const scene::Name, const render::MeshRenderer, const scene::WorldTransform>().each(
                [&](ecs::Entity, const scene::Name& name, const render::MeshRenderer& mesh,
                    const scene::WorldTransform& transform) {
                    f32 top = 0.6f;
                    Vec3 center(transform.matrix[3]);
                    if (const auto bounds = renderer().meshBounds(mesh.mesh)) {
                        const render::BoundingSphere around = render::transformSphere(*bounds, transform.matrix);
                        center = around.center;
                        top = around.radius + 0.15f;
                    }
                    constexpr f32 kHeight = 0.22f;
                    const f32 width = render::DebugDraw::textWidth(name.value, kHeight);
                    // Dark ink reads on both the pale sky and the checkered floor.
                    debug->text(center + Vec3(0.0f, top, 0.0f) - right * (width * 0.5f), name.value, kHeight,
                                Vec4(0.08f, 0.08f, 0.16f, 1.0f), right, up);
                });
        }
        // Colliders as physics sees them (spheres scaled by the largest
        // axis); triggers in purple.
        const auto colorOf = [&](ecs::Entity entity) {
            return world.has<physics::Trigger>(entity) ? Vec4(0.8f, 0.3f, 1.0f, 1.0f)
                   : world.has<physics::RigidBody>(entity) ? Vec4(1.0f, 0.6f, 0.1f, 1.0f)
                                                            : Vec4(0.3f, 1.0f, 0.4f, 1.0f);
        };
        world.view<const scene::Transform, const physics::BoxCollider>().each(
            [&](ecs::Entity entity, const scene::Transform& transform, const physics::BoxCollider& box) {
                debug->box(transform.localMatrix(), box.halfExtents, colorOf(entity));
            });
        world.view<const scene::Transform, const physics::SphereCollider>().each(
            [&](ecs::Entity entity, const scene::Transform& transform, const physics::SphereCollider& sphere) {
                const Vec3 scale = glm::abs(transform.scale);
                debug->sphere(transform.position, sphere.radius * std::max({scale.x, scale.y, scale.z}),
                              colorOf(entity), 24);
            });
    }

    /// Lets impacts shake the camera (also after a load: scene files do not
    /// keep the shake, a transient effect).
    void addCameraShake() {
        if (scene().world().alive(camera_) && !scene().world().has<render::CameraShake>(camera_)) {
            render::CameraShake& shake = scene().world().emplace<render::CameraShake>(camera_);
            shake.decayRate = 1.8f;
            shake.maxOffset = Vec3(0.08f, 0.08f, 0.03f);
            shake.maxRotation = Vec3(0.02f, 0.02f, 0.03f);
        }
    }

    /// Logs the CPU time of every engine task since the previous profile.
    void logProfile() {
        Scheduler& scheduler = engine().scheduler();
        std::vector<TaskStats> stats = scheduler.taskStats();
        std::ranges::sort(stats, [](const TaskStats& a, const TaskStats& b) {
            return a.averageMs * static_cast<f64>(a.runs) > b.averageMs * static_cast<f64>(b.runs);
        });
        log::info("profile", "{:<32} {:>12} {:>10} {:>8}", "task", "phase", "avg ms", "runs");
        for (const TaskStats& task : stats) {
            log::info("profile", "{:<32} {:>12} {:>10.3f} {:>8}", task.name, phaseName(task.phase),
                      task.averageMs, task.runs);
        }
        if (engine().services().has<render::IRenderer>()) {
            const rhi::FrameStats frame = engine().services().get<rhi::IDevice>().lastFrameStats();
            log::info("profile",
                      "last frame: {} draws ({} instances), {} triangles, {} pipeline / {} bind group / "
                      "{} buffer binds",
                      frame.drawCalls, frame.instances, frame.triangles, frame.pipelineBinds,
                      frame.bindGroupBinds, frame.bufferBinds);
            for (const rhi::GpuTiming& timing : engine().services().get<rhi::IDevice>().lastGpuTimings()) {
                log::info("profile", "gpu {:<28} {:>10.3f}", std::string(timing.depth * 2, ' ') + timing.name,
                          timing.milliseconds);
            }
        }
        scheduler.resetStats();
    }

    void buildScene() {
        scene::Scene& level = scene();
        const sandbox::LevelEntities built = sandbox::buildLevel(level, palette_);
        camera_ = built.camera;
        platform_ = built.platform;
        flyCamera_.attach(level.world(), camera_, 0.0f, -0.26f);
        addCameraShake();
        if (engine().services().has<render::IRenderer>()) {
            lamps_.placeDefault(engine().services().get<VirtualFileSystem>(), renderer(), level, palette_.names, clips_);
        }
        log::info("sandbox", "scene ready: {} entities", level.world().entityCount());
    }

    /// Hot reloading: the lamp model when its file changes, shaders when
    /// they are rebuilt (no need for F7).
    void setUpHotReload() {
        const auto& vfs = engine().services().get<VirtualFileSystem>();
        for (const char* path : {sandbox::Lamps::kModel, "engine:/shaders", "app:/shaders"}) {
            if (const auto resolved = vfs.resolve(path)) {
                watcher_.watch(*resolved);
            }
        }
        if (const auto lamp = vfs.resolve(sandbox::Lamps::kModel)) {
            lampFile_ = *lamp;
        }
    }

    void pollHotReload(const FrameTime& time) {
        secondsSinceWatch_ += time.unscaledDelta;
        if (secondsSinceWatch_ < 0.5 || !engine().services().has<render::IRenderer>()) {
            return;
        }
        secondsSinceWatch_ = 0.0;
        bool shaders = false;
        for (const std::filesystem::path& changed : watcher_.poll()) {
            if (changed == lampFile_) {
                log::info("sandbox", "{} changed: reloading the lamps", changed.filename().string());
                lamps_.reload(engine().services().get<VirtualFileSystem>(), renderer(), scene(), palette_.names, clips_);
            } else if (changed.extension() == ".spv") {
                shaders = true;
            }
        }
        if (shaders) {
            log::info("sandbox", "shaders changed: reloading them");
            if (const auto reloaded = renderer().reloadShaders(); !reloaded) {
                log::error("sandbox", "{}", reloaded.error().message);
            }
        }
    }

    void onFixedUpdate(const FrameTime& time) override {
        // Ten seconds there and back, easing at the ends.
        if (!platformMoving_) {
            return;
        }
        if (auto* slab = scene().world().tryGet<scene::Transform>(platform_)) {
            platformTime_ += time.delta;
            const f32 phase = static_cast<f32>(platformTime_) * 2.0f * std::numbers::pi_v<f32> / 10.0f;
            slab->position = sandbox::kPlatformBase + Vec3(0.0f, 0.0f, 3.0f * std::sin(phase));
        }
    }

    void onStop() override {
        if (editScene_) {
            stopPlay();
        }
        if (demo_) {
            // What the smoke test checks for: the demo did run.
            log::info("sandbox", "demo: {} throws, {} reloads, {} entities at the end", demoThrows_, demoReloads_,
                      scene().world().entityCount());
        }
        if (engine().services().has<render::IRenderer>()) {
            if (project_) project_->release();
            lamps_.release(renderer());
        }
    }

    static constexpr u32 kCubeCount = sandbox::Palette::kCubeCount;

    scene::Scene* editScene_ = nullptr;
    ecs::Entity editCamera_;
    sandbox::FlyCamera playCamera_;
    std::vector<ecs::Entity> editBalls_, editCrates_;
    bool stopRequested_ = false;
    bool cycleTest_ = false;
    bool cycleOk_ = false;
    Vec3 pausedAt_{0};
    std::string editSnapshot_;
    std::chrono::steady_clock::time_point confirmUntil_{};
    bool studio_ = false;
    bool comparing_ = false;
    bool checkOk_ = false;
    std::optional<sandbox::LensValues> expected_;
    sandbox::LensEditor lens_;
    sandbox::Outliner outliner_;
    sandbox::Palette palette_;
    sandbox::Lamps lamps_;
    animation::ClipNames clips_;  ///< Before the serializers that refer to it.
    bool debugView_ = false;
    static constexpr usize kMaxBalls = 40;
    std::vector<ecs::Entity> balls_;
    std::vector<ecs::Entity> crates_;
    ecs::Entity platform_;
    f64 platformTime_ = 0.0;  ///< Paused with the platform.
    bool platformMoving_ = true;
    bool demo_ = false;
    u32 demoThrows_ = 0;
    u32 demoReloads_ = 0;
    FileWatcher watcher_;
    std::filesystem::path lampFile_;
    f64 secondsSinceWatch_ = 0.0;
    scene::ComponentSerializers serializers_;
    ecs::Entity selected_;
    std::optional<sandbox::Hit> picked_;
    sandbox::Gizmo gizmo_;
    sandbox::Browser browser_;

    ecs::Entity camera_;
    sandbox::FlyCamera flyCamera_;

    sandbox::Hud hud_;
    bool wasEditing_ = false;
    sandbox::Sounds sounds_;
    sandbox::Sparks sparks_;
    sandbox::SettingsPanel panel_;
    Subscription impacts_;
    /// N.s; gentler impacts (most rolling and resting contacts, under 2 in
    /// the demo; the hardest hits reach about 20) leave the view still.
    static constexpr f32 kShakeImpulse = 4.0f;
};

PHI_MAIN(Sandbox)
