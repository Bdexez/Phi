// The application layer end to end: command line, configuration layering,
// exit codes and lifecycle callbacks, on the headless window module.

#include <phi/app/Application.hpp>
#include <phi/assets/Audio.hpp>
#include <phi/audio/Components.hpp>
#include <phi/core/FileSystem.hpp>
#include <phi/core/Json.hpp>
#include <phi/core/Log.hpp>
#include <phi/editor/Editor.hpp>
#include <phi/gameplay/Gameplay.hpp>
#include <phi/physics/Physics.hpp>
#include <phi/platform/Events.hpp>
#include <phi/render/CameraShake.hpp>
#include <phi/render/DebugDraw.hpp>
#include <phi/render/ModelLibrary.hpp>
#include <phi/render/Renderer.hpp>
#include <phi/render/Components.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <format>
#include <fstream>
#include <string>
#include <vector>

using namespace phi;

namespace {

/// Records what the application went through.
class ProbeApp final : public app::Application {
public:
    bool failStart = false;
    std::vector<std::string> trace;
    Config seen;  // the engine configuration, as onStart saw it
    bool hadActions = false;
    bool jumpBound = false;
    int updates = 0;
    bool confirmClose = false;
    int requests = 0;
    f64 lastTimeScale = -1.0;
    bool registerCVar = false;
    bool startTimers = false;
    /// Per frame, from the first: keys tapped and text typed, injected after
    /// the window module's input phase as a player would type them.
    std::vector<std::pair<std::vector<platform::Key>, std::string>> script;
    std::vector<bool> jumpPressed;   // per frame
    std::vector<bool> leavePressed;  // per frame
    std::vector<f64> timeScales;     // per frame
    bool hadEditor = false;
    std::vector<std::pair<u64, f64>> timerFires;  // (frame, game time) when the probe's timers fired
    f32 gameSpeed = 0.0f;  // the probe's own CVar, as a game registers one

    int run(std::vector<std::string> arguments) {
        arguments.insert(arguments.begin(), "probe");
        std::vector<char*> argv;
        for (std::string& argument : arguments) {
            argv.push_back(argument.data());
        }
        log::setConsoleEnabled(false);
        const int code = Application::run(static_cast<int>(argv.size()), argv.data());
        log::setConsoleEnabled(true);
        return code;
    }

protected:
    void onConfigure(Config& config) override {
        config.set("engine.modules", "window_null");
        config.set("probe.layer", "application");
        config.set("input.jump", "Space");
        config.set("input.leave", "Escape");
    }
    Result<> onStart() override {
        trace.push_back("start");
        seen = engine().config();
        hadActions = actions() != nullptr;
        jumpBound = hadActions && actions()->has("jump");
        if (!script.empty()) {
            engine().scheduler().add(Phase::PreUpdate, "probe.keyboard", [this](const FrameTime& time) {
                if (time.frame >= script.size()) {
                    return;
                }
                const auto& [keys, text] = script[time.frame];
                for (const platform::Key key : keys) {
                    engine().events().publish(platform::KeyEvent{key, platform::KeyAction::Press});
                    engine().events().publish(platform::KeyEvent{key, platform::KeyAction::Release});
                }
                for (const char c : text) {
                    engine().events().publish(platform::TextEntered{static_cast<u32>(c)});
                }
            });
        }
        if (startTimers) {
            // A one-shot after 0.25 s and a looping one every 0.1 s, stopped
            // by the one-shot.
            const TimerHandle loop = timers().setTimer(0.1, [this] { timerFires.emplace_back(0, 0.1); }, true);
            (void)timers().setTimer(0.25, [this, loop] {
                timerFires.emplace_back(engine().time().frame, engine().time().elapsed);
                timers().clearTimer(loop);
            });
        }
        if (registerCVar) {
            console().registerFloat("game.speed", 1.0f, "Probe speed");
            console().onChanged("game.speed", [this](const CVarValue& value) { gameSpeed = std::get<f32>(value); });
        }
        if (failStart) {
            return fail("refusing to start");
        }
        return {};
    }
    bool onCloseRequested() override { return !confirmClose || ++requests == 2; }
    void onUpdate(const FrameTime&) override {
        ++updates;
        if (confirmClose) {
            engine().events().publish(platform::WindowCloseRequested{window()});
        }
        lastTimeScale = engine().timeScale();
        timeScales.push_back(lastTimeScale);
        hadEditor = levelEditor() != nullptr;
        if (actions() != nullptr) {
            jumpPressed.push_back(actions()->pressed("jump"));
            leavePressed.push_back(actions()->pressed("leave"));
        }
    }
    void onStop() override {
        trace.push_back("stop");
    }
};

}  // namespace

TEST(Application, RunsTheLifecycleForTheRequestedFrames) {
    ProbeApp app;
    EXPECT_EQ(app.run({"--frames", "5"}), 0);
    EXPECT_EQ(app.trace, (std::vector<std::string>{"start", "stop"}));
    EXPECT_EQ(app.updates, 5);
    // The window module provides input, so actions from [input] exist.
    EXPECT_TRUE(app.hadActions);
    EXPECT_TRUE(app.jumpBound);
}

TEST(Application, CanDeferAWindowCloseUntilConfirmation) {
    ProbeApp app;
    app.confirmClose = true;
    EXPECT_EQ(app.run({"--frames", "5", "--set", "jobs.threads=2"}), 0);
    EXPECT_EQ(app.updates, 2);
    EXPECT_EQ(app.requests, 2);
}

TEST(Application, CommandLineOverridesFileOverridesDefaults) {
    const std::filesystem::path file = std::filesystem::temp_directory_path() / "phi_tests_app.ini";
    std::ofstream(file) << "[probe]\nlayer = file\nonly_in_file = yes\n";

    ProbeApp app;
    EXPECT_EQ(app.run({"--config", file.string(), "--frames", "1"}), 0);
    EXPECT_EQ(app.seen.getString("probe.layer"), "file");
    EXPECT_TRUE(app.seen.getBool("probe.only_in_file"));

    ProbeApp overridden;
    EXPECT_EQ(overridden.run({"--config", file.string(), "--set", "probe.layer=cli", "--frames", "1"}), 0);
    EXPECT_EQ(overridden.seen.getString("probe.layer"), "cli");
    std::filesystem::remove(file);
}

// A module that is first to use a component type creates that type's pool in
// the scene's world, with code from the module's library. The scenes must go
// before the library is unloaded, or closing the application crashes (the
// sandbox did, whenever the renderer had looked for decals or particles).
TEST(Application, ClosesCleanlyWhenAModuleAddedComponentsToTheScene) {
    ProbeApp app;
    EXPECT_EQ(app.run({"--modules", "window_null,test_plugin", "--set", "test_plugin.touch_world=true",
                       "--frames", "3"}),
              0);
    EXPECT_EQ(app.trace, (std::vector<std::string>{"start", "stop"}));
}

TEST(Application, RunsConsoleLinesFromTheCommandLine) {
    ProbeApp app;
    app.registerCVar = true;
    // Engine commands, the application's own CVar, and lines that fail
    // (logged, the run goes on), across two --exec options.
    EXPECT_EQ(app.run({"--exec", "slomo 0.5; game.speed 2.5", "--exec", "no.such.cvar 1;slomo -3", "--frames",
                       "2"}),
              0);
    EXPECT_DOUBLE_EQ(app.lastTimeScale, 0.5);
    EXPECT_FLOAT_EQ(app.gameSpeed, 2.5f);

    // From the configuration too, e.g. a [console] section in the INI file.
    ProbeApp paused;
    EXPECT_EQ(paused.run({"--set", "console.exec=pause", "--frames", "2"}), 0);
    EXPECT_DOUBLE_EQ(paused.lastTimeScale, 0.0);

    // quit ends the run at the end of the first frame.
    ProbeApp quitting;
    EXPECT_EQ(quitting.run({"--exec", "quit", "--frames", "50"}), 0);
    EXPECT_EQ(quitting.updates, 1);
}

TEST(Application, InGameConsoleTakesTheKeyboardWhileOpen) {
    using platform::Key;
    ProbeApp app;
    app.script = {
        {{Key::GraveAccent}, "`"},            // 0: opens it
        {{Key::Space}, "slomo 0.25"},         // 1: typed into it, not a jump
        {{Key::Enter}, ""},                   // 2: runs the line
        {{Key::Escape}, ""},                  // 3: closes it, without "leave"
        {{Key::Space, Key::Escape}, ""},      // 4: the game has the keys again
    };
    EXPECT_EQ(app.run({"--frames", "5"}), 0);
    EXPECT_DOUBLE_EQ(app.lastTimeScale, 0.25);
    EXPECT_EQ(app.jumpPressed, (std::vector<bool>{false, false, false, false, true}));
    EXPECT_EQ(app.leavePressed, (std::vector<bool>{false, false, false, false, true}));

    // console.enabled = false: the key is the game's.
    ProbeApp disabled;
    disabled.script = {{{Key::GraveAccent}, "`"}, {{Key::Space}, ""}};
    EXPECT_EQ(disabled.run({"--set", "console.enabled=false", "--frames", "2"}), 0);
    EXPECT_EQ(disabled.jumpPressed, (std::vector<bool>{false, true}));
}

TEST(Application, LevelEditorPausesTheGameAndTakesItsInput) {
    using platform::Key;
    ProbeApp app;
    app.script = {
        {{Key::F8}, ""},     // 0: opens the editor
        {{Key::Space}, ""},  // 1: the editor's, not a jump
        {{Key::F8}, ""},     // 2: back to the game
        {{Key::Space}, ""},  // 3: a jump again
    };
    EXPECT_EQ(app.run({"--exec", "slomo 0.5", "--frames", "4"}), 0);
    EXPECT_TRUE(app.hadEditor);
    // Paused while editing, back to the game's own slow motion after.
    EXPECT_EQ(app.timeScales, (std::vector<f64>{0.0, 0.0, 0.5, 0.5}));
    EXPECT_EQ(app.jumpPressed, (std::vector<bool>{false, false, false, true}));

    // From the console, and on another key.
    ProbeApp commanded;
    EXPECT_EQ(commanded.run({"--exec", "editor", "--frames", "2"}), 0);
    EXPECT_DOUBLE_EQ(commanded.lastTimeScale, 0.0);
    ProbeApp rebound;
    rebound.script = {{{Key::F8}, ""}, {{Key::Insert}, ""}};
    EXPECT_EQ(rebound.run({"--set", "editor.key=Insert", "--frames", "2"}), 0);
    EXPECT_EQ(rebound.timeScales, (std::vector<f64>{1.0, 0.0}));

    // editor.enabled = false: no editor, the key is the game's.
    ProbeApp disabled;
    EXPECT_EQ(disabled.run({"--set", "editor.enabled=false", "--frames", "1"}), 0);
    EXPECT_FALSE(disabled.hadEditor);
}

namespace {

/// Counts what is drawn on the overlay each frame, once the frame is drawn.
class OverlayProbe final : public app::Application {
public:
    std::vector<usize> overlayLines;  // per frame

    int run(std::vector<std::string> arguments) {
        arguments.insert(arguments.begin(), "probe");
        std::vector<char*> argv;
        for (std::string& argument : arguments) {
            argv.push_back(argument.data());
        }
        log::setConsoleEnabled(false);
        const int code = Application::run(static_cast<int>(argv.size()), argv.data());
        log::setConsoleEnabled(true);
        return code;
    }

protected:
    void onConfigure(Config& config) override {
        config.set("engine.modules", "window_null,rhi_null,renderer_forward");
    }
    Result<> onStart() override {
        engine().scheduler().add(Phase::PostRender, "probe.overlay", [this](const FrameTime&) {
            overlayLines.push_back(engine().services().get<render::DebugDraw>().overlayVertices().size());
        });
        return {};
    }
};

}  // namespace

namespace {

/// Flies the editor's camera with the right mouse button, then lets go of
/// it in two ways, recording whether the window held the cursor.
class CursorProbe final : public app::Application {
public:
    std::vector<bool> captured;  // per frame, after the frame's update
    bool loseFocus = false;      // let go by losing focus, not by releasing the button

    int run(std::vector<std::string> arguments) {
        arguments.insert(arguments.begin(), "probe");
        std::vector<char*> argv;
        for (std::string& argument : arguments) {
            argv.push_back(argument.data());
        }
        log::setConsoleEnabled(false);
        const int code = Application::run(static_cast<int>(argv.size()), argv.data());
        log::setConsoleEnabled(true);
        return code;
    }

protected:
    void onConfigure(Config& config) override {
        config.set("engine.modules", "window_null,rhi_null,renderer_forward");
    }
    Result<> onStart() override {
        const ecs::Entity eye = scene().createEntity("camera");
        scene().world().emplace<render::Camera>(eye);
        engine().scheduler().add(Phase::PreUpdate, "probe.mouse", [this](const FrameTime& time) {
            EventBus& events = engine().events();
            if (time.frame == 0) {
                events.publish(platform::KeyEvent{platform::Key::F8, platform::KeyAction::Press});
            }
            if (time.frame == 1) {
                events.publish(platform::MouseButtonEvent{platform::MouseButton::Right, true});
            }
            if (time.frame == 3) {
                if (loseFocus) {
                    events.publish(platform::WindowFocusChanged{window(), false});
                } else {
                    events.publish(platform::MouseButtonEvent{platform::MouseButton::Right, false});
                }
            }
        });
        return {};
    }
    void onUpdate(const FrameTime&) override { captured.push_back(window()->cursorCaptured()); }
};

}  // namespace

TEST(Application, EditorFlightCapturesTheCursorUntilReleasedOrUnfocused) {
    CursorProbe released;
    EXPECT_EQ(released.run({"--frames", "5"}), 0);
    EXPECT_EQ(released.captured, (std::vector<bool>{false, true, true, false, false}));

    CursorProbe unfocused;
    unfocused.loseFocus = true;
    EXPECT_EQ(unfocused.run({"--frames", "5"}), 0);
    EXPECT_EQ(unfocused.captured, (std::vector<bool>{false, true, true, false, false}));
}

namespace {

/// Builds a small level the first time, and reports what it found the
/// next times: the scene as onStart sees it.
class LevelApp final : public app::Application {
public:
    std::vector<std::string> namesAtStart;
    std::string lampColor;
    bool hadLevelFile = false;

    int run(std::vector<std::string> arguments) {
        arguments.insert(arguments.begin(), "level");
        std::vector<char*> argv;
        for (std::string& argument : arguments) {
            argv.push_back(argument.data());
        }
        log::setConsoleEnabled(false);
        const int code = Application::run(static_cast<int>(argv.size()), argv.data());
        log::setConsoleEnabled(true);
        return code;
    }

protected:
    void onConfigure(Config& config) override { config.set("engine.modules", "window_null,rhi_null,renderer_forward"); }
    Result<> onStart() override {
        hadLevelFile = !levelFile().empty();
        ecs::World& world = scene().world();
        world.view<scene::Name>().each([&](ecs::Entity entity, const scene::Name& name) {
            namesAtStart.push_back(name.value);
            if (const auto* light = world.tryGet<render::PointLight>(entity)) {
                lampColor = std::format("{} {} {}", light->color.r, light->color.g, light->color.b);
            }
        });
        if (namesAtStart.empty()) {  // a new level
            const ecs::Entity lamp = scene().createEntity("Lamp");
            world.emplace<render::PointLight>(lamp).color = Vec3(1.0f, 0.5f, 0.25f);
            world.get<scene::Transform>(lamp).position = Vec3(1.0f, 2.0f, 3.0f);
            const ecs::Entity crate = scene().createEntity("Crate");
            world.emplace<render::ModelInstance>(crate, "models/crate.gltf");
            const ecs::Entity effect = scene().createEntity("Spark");  // made as the game runs
            world.emplace<scene::Transient>(effect);
        }
        return {};
    }
};

}  // namespace

TEST(Application, LevelsAreSavedAndOpenedAgainAfterARestart) {
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / "phi_level_test";
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder);
    const std::string file = (folder / "first.ini").string();

    // A new level: built by the game, saved with the console's `save`.
    LevelApp first;
    ASSERT_EQ(first.run({"--level", file, "--frames", "2", "--exec", "save"}), 0);
    EXPECT_TRUE(first.hadLevelFile);
    EXPECT_TRUE(first.namesAtStart.empty());
    ASSERT_TRUE(std::filesystem::exists(file));
    const std::string text = *fs::readTextFile(file);
    EXPECT_NE(text.find("Model.path = models/crate.gltf"), std::string::npos) << text;
    EXPECT_EQ(text.find("Spark"), std::string::npos) << text;  // Transient

    // The engine restarted: the level is back before onStart.
    LevelApp second;
    ASSERT_EQ(second.run({"--level", file, "--frames", "2", "--exec", "save " + (folder / "copy.ini").string()}), 0);
    std::ranges::sort(second.namesAtStart);
    EXPECT_EQ(second.namesAtStart, (std::vector<std::string>{"Crate", "Lamp"}));
    EXPECT_EQ(second.lampColor, "1 0.5 0.25");
    // `save <file>` wrote another file, which is the level from then on.
    EXPECT_EQ(*fs::readTextFile(folder / "copy.ini"), text);

    // `import` finds a relative name in the level's folder too.
    std::filesystem::create_directories(folder / "models");
    { std::ofstream(folder / "models" / "rock.gltf") << "{}"; }
    LevelApp third;
    ASSERT_EQ(third.run({"--level", file, "--frames", "2", "--exec", "import models/rock.gltf; save"}), 0);
    EXPECT_NE(fs::readTextFile(file)->find("Model.path = models/rock.gltf"), std::string::npos);

    // A damaged level is refused, saying where.
    {
        std::ofstream(folder / "broken.ini") << "[entity.0]\nTransform.position = 1 two 3\n";
    }
    LevelApp broken;
    EXPECT_NE(broken.run({"--level", (folder / "broken.ini").string(), "--frames", "1"}), 0);
    std::filesystem::remove_all(folder);
}

namespace {

/// Edits a level, plays it (picking up a coin), and comes back to the
/// editor, with editor.play_snapshot.
class PlayProbe final : public app::Application {
public:
    std::vector<std::string> collectedNames;
    usize coinsWhilePlaying = 99;
    usize coinsBackInEditor = 99;
    Vec3 crateAfterUndo{-1.0f};
    Vec3 eyeBack{-1.0f};       ///< The camera's position back in the editor.
    Vec3 eyeDrawnBack{-1.0f};  ///< Where it is drawn from then.
    bool undid = false;

    int run(std::vector<std::string> arguments) {
        arguments.insert(arguments.begin(), "play");
        std::vector<char*> argv;
        for (std::string& argument : arguments) {
            argv.push_back(argument.data());
        }
        log::setConsoleEnabled(false);
        const int code = Application::run(static_cast<int>(argv.size()), argv.data());
        log::setConsoleEnabled(true);
        return code;
    }

protected:
    void onConfigure(Config& config) override {
        config.set("engine.modules", "window_null");
        config.set("editor.play_snapshot", "true");
    }
    Result<> onStart() override {
        ecs::World& world = scene().world();
        const ecs::Entity eye = scene().createEntity("Camera");
        world.emplace<render::Camera>(eye);
        world.get<scene::Transform>(eye).position = Vec3(0.0f, 1.7f, 0.0f);
        const ecs::Entity coin = scene().createEntity("Coin");
        world.get<scene::Transform>(coin).position = Vec3(6.0f, 1.7f, 0.0f);
        world.emplace<gameplay::Collectible>(coin);
        crate_ = scene().createEntity("Crate");
        collected_ = engine().events().subscribe<gameplay::Collected>(
            [this](const gameplay::Collected& item) { collectedNames.push_back(item.name); });
        engine().scheduler().add(Phase::PreUpdate, "probe.play", [this](const FrameTime& time) {
            EventBus& events = engine().events();
            ecs::World& w = scene().world();
            const auto press = [&] {
                events.publish(platform::KeyEvent{platform::Key::F8, platform::KeyAction::Press});
                events.publish(platform::KeyEvent{platform::Key::F8, platform::KeyAction::Release});
            };
            switch (time.frame) {
                case 0: press(); break;  // edit
                case 1: {                // move the crate, as the gizmo does
                    auto& transform = w.get<scene::Transform>(crate_);
                    const scene::Transform before = transform;
                    transform.position = Vec3(2.0f, 0.0f, 0.0f);
                    levelEditor()->record(editor::Editor::Change(crate_, typeId<scene::Transform>(), std::any(before),
                                                                 std::any(transform)));
                    break;
                }
                case 2: press(); break;  // play
                case 3:                  // walk to the coin
                    w.get<scene::Transform>(scene().findAll("Camera").front()).position = Vec3(5.5f, 1.7f, 0.0f);
                    break;
                case 5: coinsWhilePlaying = gameplay::collectibleCount(w); press(); break;  // edit again
                case 7: {
                    coinsBackInEditor = gameplay::collectibleCount(w);
                    undid = levelEditor()->undo(w);  // the crate's move, on the restored crate
                    const auto crates = scene().findAll("Crate");
                    if (!crates.empty()) {
                        crateAfterUndo = w.get<scene::Transform>(crates.front()).position;
                    }
                    const auto eyes = scene().findAll("Camera");
                    if (!eyes.empty()) {
                        eyeBack = w.get<scene::Transform>(eyes.front()).position;
                        eyeDrawnBack = Vec3(w.get<scene::WorldTransform>(eyes.front()).matrix[3]);
                    }
                    break;
                }
                default: break;
            }
        });
        return {};
    }

private:
    ecs::Entity crate_;
    Subscription collected_;
};

}  // namespace

TEST(Application, PlayingStartsFromACopyOfTheLevel) {
    PlayProbe probe;
    ASSERT_EQ(probe.run({"--frames", "9"}), 0);
    EXPECT_EQ(probe.collectedNames, std::vector<std::string>{"Coin"});
    EXPECT_EQ(probe.coinsWhilePlaying, 0u);
    EXPECT_EQ(probe.coinsBackInEditor, 1u);  // the level as it was before playing
    EXPECT_TRUE(probe.undid);
    EXPECT_EQ(probe.crateAfterUndo, Vec3(0.0f));
    EXPECT_EQ(probe.eyeBack, Vec3(0.0f, 1.7f, 0.0f));  // where it was before playing
    EXPECT_EQ(probe.eyeDrawnBack, Vec3(0.0f, 1.7f, 0.0f));
}

namespace {

/// Asks to close the window at frames 2 and 4, after an edit at frame 1
/// (or none); counts the frames that ran.
class CloseProbe final : public app::Application {
public:
    bool edit = false;
    bool save = false;
    int frames = 0;
    bool modifiedBeforeSave = false;
    bool modifiedAfterSave = true;
    std::filesystem::path level;

    int run(std::vector<std::string> arguments) {
        arguments.insert(arguments.begin(), "close");
        std::vector<char*> argv;
        for (std::string& argument : arguments) {
            argv.push_back(argument.data());
        }
        log::setConsoleEnabled(false);
        const int code = Application::run(static_cast<int>(argv.size()), argv.data());
        log::setConsoleEnabled(true);
        return code;
    }

protected:
    void onConfigure(Config& config) override { config.set("engine.modules", "window_null"); }
    Result<> onStart() override {
        crate_ = scene().createEntity("Crate");
        engine().scheduler().add(Phase::PreUpdate, "probe.close", [this](const FrameTime& time) {
            ecs::World& w = scene().world();
            if (time.frame == 1 && edit) {
                auto& transform = w.get<scene::Transform>(crate_);
                const scene::Transform before = transform;
                transform.position.x += 1.0f;
                levelEditor()->record(editor::Editor::Change(crate_, typeId<scene::Transform>(), std::any(before),
                                                             std::any(transform)));
                modifiedBeforeSave = levelEditor()->modified();
                if (save) {
                    (void)saveLevel(level);
                    modifiedAfterSave = levelEditor()->modified();
                }
            }
            if (time.frame == 2 || time.frame == 4) {
                engine().events().publish(platform::WindowCloseRequested{window()});
            }
        });
        return {};
    }
    void onUpdate(const FrameTime&) override { ++frames; }

private:
    ecs::Entity crate_;
};

}  // namespace

TEST(Application, ClosingWithUnsavedEditsAsksFirst) {
    CloseProbe untouched;
    ASSERT_EQ(untouched.run({"--frames", "10"}), 0);
    EXPECT_EQ(untouched.frames, 3);  // closed at once

    CloseProbe edited;
    edited.edit = true;
    ASSERT_EQ(edited.run({"--frames", "10"}), 0);
    EXPECT_TRUE(edited.modifiedBeforeSave);
    EXPECT_EQ(edited.frames, 5);  // the first close only warned

    const std::filesystem::path folder = std::filesystem::temp_directory_path() / "phi_close_test";
    std::filesystem::create_directories(folder);
    CloseProbe saved;
    saved.edit = true;
    saved.save = true;
    saved.level = folder / "level.ini";
    ASSERT_EQ(saved.run({"--frames", "10"}), 0);
    EXPECT_FALSE(saved.modifiedAfterSave);
    EXPECT_EQ(saved.frames, 3);
    std::filesystem::remove_all(folder);
}

TEST(Application, StatCommandsDrawTimingsOnScreen) {
    OverlayProbe quiet;
    EXPECT_EQ(quiet.run({"--frames", "2"}), 0);
    EXPECT_EQ(quiet.overlayLines, (std::vector<usize>{0, 0}));

    OverlayProbe timed;
    EXPECT_EQ(timed.run({"--exec", "stat unit; stat bogus", "--frames", "2"}), 0);
    ASSERT_EQ(timed.overlayLines.size(), 2u);
    EXPECT_GT(timed.overlayLines[0], 100u);  // five lines of text

    OverlayProbe hidden;
    EXPECT_EQ(hidden.run({"--exec", "stat unit; stat gpu; stat none", "--frames", "1"}), 0);
    EXPECT_EQ(hidden.overlayLines, (std::vector<usize>{0}));
}

namespace {

/// Records where the renderer put the eye, frame after frame.
class EyeProbe final : public render::IRenderFeature {
public:
    explicit EyeProbe(std::vector<Vec3>& eyes) : eyes_(&eyes) {}
    [[nodiscard]] std::string_view name() const override { return "probe.eye"; }
    [[nodiscard]] i32 order() const override { return 0; }
    Result<> onAttach(const render::RenderSetupContext&) override { return {}; }
    void onDetach(rhi::IDevice&) override {}
    void render(const render::RenderFrameContext& context) override { eyes_->push_back(context.camera.position); }

private:
    std::vector<Vec3>* eyes_;
};

class ShakeApp final : public app::Application {
public:
    std::vector<Vec3> eyes;      // where the renderer drew from
    std::vector<Vec3> poses;     // where the camera entity was
    std::string consoleLine;     // run after the first frame
    std::string consoleReply;

    int run(std::vector<std::string> arguments) {
        arguments.insert(arguments.begin(), "probe");
        std::vector<char*> argv;
        for (std::string& argument : arguments) {
            argv.push_back(argument.data());
        }
        log::setConsoleEnabled(false);
        const int code = Application::run(static_cast<int>(argv.size()), argv.data());
        log::setConsoleEnabled(true);
        return code;
    }

protected:
    void onConfigure(Config& config) override {
        config.set("engine.modules", "window_null,rhi_null,renderer_forward");
        config.set("engine.forced_delta", "0.1");
    }
    Result<> onStart() override {
        if (const auto added = renderer().addFeature(std::make_unique<EyeProbe>(eyes)); !added) {
            return added;
        }
        camera_ = scene().createEntity("camera");
        scene().world().emplace<render::Camera>(camera_);
        scene().world().get<scene::Transform>(camera_).position = Vec3(0.0f, 2.0f, 5.0f);
        scene().world().emplace<render::CameraShake>(camera_).decayRate = 2.0f;  // calm after 0.5 s of trauma
        return {};
    }
    void onUpdate(const FrameTime& time) override {
        poses.push_back(scene().world().get<scene::Transform>(camera_).position);
        if (time.frame == 1) {
            const auto reply = console().execute(consoleLine);
            consoleReply = reply ? *reply : reply.error().message;
        }
    }

private:
    ecs::Entity camera_;
};

}  // namespace

TEST(Application, CameraShakesMoveTheViewNotTheCamera) {
    ShakeApp app;
    app.consoleLine = "camera.shake 1";
    ASSERT_EQ(app.run({"--frames", "16"}), 0);
    EXPECT_NE(app.consoleReply.find("1 camera"), std::string::npos) << app.consoleReply;
    ASSERT_EQ(app.eyes.size(), 16u);

    const Vec3 rest(0.0f, 2.0f, 5.0f);
    EXPECT_EQ(app.eyes[0], rest);  // no trauma yet
    // Shaken while the trauma lasts, by no more than the shake's offsets.
    f32 largest = 0.0f;
    for (usize frame = 2; frame < 6; ++frame) {
        largest = std::max(largest, glm::length(app.eyes[frame] - rest));
        EXPECT_LT(glm::length(app.eyes[frame] - rest), 0.25f);
    }
    EXPECT_GT(largest, 0.01f);
    // Gameplay never saw the camera move, and the view settles back.
    for (const Vec3& pose : app.poses) {
        EXPECT_EQ(pose, rest);
    }
    EXPECT_EQ(app.eyes.back(), rest);

    // Paused, a shake holds still instead of running on.
    ShakeApp paused;
    paused.consoleLine = "camera.shake 1";
    ASSERT_EQ(paused.run({"--exec", "pause", "--frames", "6"}), 0);
    EXPECT_EQ(paused.eyes[4], paused.eyes[5]);
}

TEST(Application, TimersFireInGameTime) {
    ProbeApp app;
    app.startTimers = true;
    // 0.05 s frames: the one-shot is due at 0.25 s, during the fifth frame.
    ASSERT_EQ(app.run({"--set", "engine.forced_delta=0.05", "--frames", "10"}), 0);
    ASSERT_EQ(app.timerFires.size(), 3u);  // the loop at 0.1 and 0.2, then the one-shot
    EXPECT_EQ(app.timerFires.back().first, 4u);
    EXPECT_NEAR(app.timerFires.back().second, 0.25, 1e-9);

    // In slow motion, twice the frames for the same game time.
    ProbeApp slow;
    slow.startTimers = true;
    ASSERT_EQ(slow.run({"--set", "engine.forced_delta=0.05", "--exec", "slomo 0.5", "--frames", "20"}), 0);
    ASSERT_FALSE(slow.timerFires.empty());
    EXPECT_EQ(slow.timerFires.back().first, 9u);

    // Paused, nothing fires.
    ProbeApp paused;
    paused.startTimers = true;
    ASSERT_EQ(paused.run({"--set", "engine.forced_delta=0.05", "--exec", "pause", "--frames", "20"}), 0);
    EXPECT_TRUE(paused.timerFires.empty());
}

TEST(Application, ReportsProblemsThroughExitCodes) {
    ProbeApp badOption;
    EXPECT_EQ(badOption.run({"--no-such-option"}), 2);
    EXPECT_TRUE(badOption.trace.empty());  // nothing started

    ProbeApp missingValue;
    EXPECT_EQ(missingValue.run({"--frames"}), 2);

    ProbeApp help;
    EXPECT_EQ(help.run({"--help"}), 0);
    EXPECT_TRUE(help.trace.empty());

    ProbeApp unknownModule;
    EXPECT_EQ(unknownModule.run({"--modules", "window_null,no_such_module"}), 1);
    EXPECT_TRUE(unknownModule.trace.empty());

    ProbeApp missingConfig;
    EXPECT_EQ(missingConfig.run({"--config", "/nonexistent/probe.ini"}), 1);

    // A failing onStart still gets onStop, and no frame runs.
    ProbeApp refusing;
    refusing.failStart = true;
    EXPECT_EQ(refusing.run({"--frames", "5"}), 1);
    EXPECT_EQ(refusing.trace, (std::vector<std::string>{"start", "stop"}));
    EXPECT_EQ(refusing.updates, 0);
}

TEST(Application, StepsPhysicsInTheFixedUpdate) {
    struct Dropper final : app::Application {
        f32 height = 0.0f;
        ecs::Entity ball;
        int run(std::vector<std::string> arguments) {
            arguments.insert(arguments.begin(), "dropper");
            std::vector<char*> argv;
            for (std::string& argument : arguments) {
                argv.push_back(argument.data());
            }
            log::setConsoleEnabled(false);
            const int code = Application::run(static_cast<int>(argv.size()), argv.data());
            log::setConsoleEnabled(true);
            return code;
        }
        void onConfigure(Config& config) override { config.set("engine.modules", "window_null"); }
        Result<> onStart() override {
            ball = scene().createEntity("ball");
            scene().world().emplace<physics::SphereCollider>(ball);
            scene().world().emplace<physics::RigidBody>(ball);
            return {};
        }
        void onStop() override { height = scene().world().get<scene::Transform>(ball).position.y; }
    };

    // 10 frames of 0.1 s with a 0.1 s step: 10 steps of a 2 m/s^2 gravity.
    Dropper dropper;
    EXPECT_EQ(dropper.run({"--frames", "10", "--set", "engine.forced_delta=0.1", "--set",
                           "engine.fixed_timestep=0.1", "--set", "physics.gravity=0 -2 0"}),
              0);
    // Semi-implicit Euler: y = -g dt^2 (1 + 2 + ... + 10) = -2 * 0.01 * 55.
    EXPECT_NEAR(dropper.height, -1.1f, 1e-4f);
}

TEST(Application, PublishesCollisions) {
    struct Bouncer final : app::Application {
        int collisions = 0;
        Subscription subscription;
        int run(std::vector<std::string> arguments) {
            arguments.insert(arguments.begin(), "bouncer");
            std::vector<char*> argv;
            for (std::string& argument : arguments) {
                argv.push_back(argument.data());
            }
            log::setConsoleEnabled(false);
            const int code = Application::run(static_cast<int>(argv.size()), argv.data());
            log::setConsoleEnabled(true);
            return code;
        }
        void onConfigure(Config& config) override { config.set("engine.modules", "window_null"); }
        Result<> onStart() override {
            ecs::World& world = scene().world();
            const ecs::Entity floor = scene().createEntity("floor");
            world.get<scene::Transform>(floor).position = Vec3(0.0f, -0.5f, 0.0f);
            world.emplace<physics::BoxCollider>(floor, Vec3(10.0f, 0.5f, 10.0f));
            const ecs::Entity ball = scene().createEntity("ball");
            world.get<scene::Transform>(ball).position = Vec3(0.0f, 3.0f, 0.0f);
            world.emplace<physics::SphereCollider>(ball);
            world.emplace<physics::RigidBody>(ball).restitution = 0.0f;
            subscription = engine().events().subscribe<physics::Collision>(
                [this](const physics::Collision&) { ++collisions; });
            return {};
        }
        void onStop() override { subscription.reset(); }
    };
    Bouncer bouncer;
    EXPECT_EQ(bouncer.run({"--frames", "120", "--set", "engine.forced_delta=0.016"}), 0);
    EXPECT_EQ(bouncer.collisions, 1);
}

TEST(Application, PlaysAudioSourcesWithAnAudioModule) {
    struct Player final : app::Application {
        usize voicesAtFirstFrame = 0;
        usize voicesAtStop = 0;
        int run(std::vector<std::string> arguments) {
            arguments.insert(arguments.begin(), "player");
            std::vector<char*> argv;
            for (std::string& argument : arguments) {
                argv.push_back(argument.data());
            }
            log::setConsoleEnabled(false);
            const int code = Application::run(static_cast<int>(argv.size()), argv.data());
            log::setConsoleEnabled(true);
            return code;
        }
        void onConfigure(Config& config) override { config.set("engine.modules", "window_null,audio_null"); }
        Result<> onStart() override {
            // 0.25 s of sound, from an entity: nothing else to do.
            const ecs::Entity speaker = scene().createEntity("speaker");
            scene().world().emplace<audio::AudioSource>(
                speaker, std::make_shared<assets::AudioData>(assets::makeTone(440.0f, 0.25f)));
            return {};
        }
        void onUpdate(const FrameTime& time) override {
            if (time.frame == 1) {
                voicesAtFirstFrame = engine().services().get<audio::Mixer>().voiceCount();
            }
        }
        void onStop() override { voicesAtStop = engine().services().get<audio::Mixer>().voiceCount(); }
    };

    Player player;
    EXPECT_EQ(player.run({"--frames", "20", "--set", "engine.forced_delta=0.02"}), 0);
    EXPECT_EQ(player.voicesAtFirstFrame, 1u);  // started by itself
    EXPECT_EQ(player.voicesAtStop, 0u);        // and played out in 0.4 s
}

TEST(Application, ReadsSoundSettings) {
    struct Settings final : app::Application {
        f32 music = -1.0f;
        f32 effects = -1.0f;
        int run(std::vector<std::string> arguments) {
            arguments.insert(arguments.begin(), "settings");
            std::vector<char*> argv;
            for (std::string& argument : arguments) {
                argv.push_back(argument.data());
            }
            log::setConsoleEnabled(false);
            const int code = Application::run(static_cast<int>(argv.size()), argv.data());
            log::setConsoleEnabled(true);
            return code;
        }
        void onConfigure(Config& config) override { config.set("engine.modules", "window_null,audio_null"); }
        Result<> onStart() override {
            const auto& mixer = engine().services().get<audio::Mixer>();
            music = mixer.busVolume(audio::Bus::Music);
            effects = mixer.busVolume(audio::Bus::Effects);
            return {};
        }
    };
    Settings settings;
    EXPECT_EQ(settings.run({"--frames", "1", "--set", "audio.volume.music=0.25"}), 0);
    EXPECT_FLOAT_EQ(settings.music, 0.25f);
    EXPECT_FLOAT_EQ(settings.effects, 1.0f);
}

TEST(Application, GameSoundsFollowTheTimeScaleButMusicDoesNot) {
    struct Slowed final : app::Application {
        f32 effects = -1.0f;
        f32 ambience = -1.0f;
        f32 music = -1.0f;
        int run() {
            std::vector<std::string> arguments{"slowed", "--frames", "2", "--set", "engine.time_scale=0.25"};
            std::vector<char*> argv;
            for (std::string& argument : arguments) {
                argv.push_back(argument.data());
            }
            log::setConsoleEnabled(false);
            const int code = Application::run(static_cast<int>(argv.size()), argv.data());
            log::setConsoleEnabled(true);
            return code;
        }
        void onConfigure(Config& config) override { config.set("engine.modules", "window_null,audio_null"); }
        void onStop() override {
            const auto& mixer = engine().services().get<audio::Mixer>();
            effects = mixer.busSpeed(audio::Bus::Effects);
            ambience = mixer.busSpeed(audio::Bus::Ambience);
            music = mixer.busSpeed(audio::Bus::Music);
        }
    };
    Slowed slowed;
    EXPECT_EQ(slowed.run(), 0);
    EXPECT_FLOAT_EQ(slowed.effects, 0.25f);
    EXPECT_FLOAT_EQ(slowed.ambience, 0.25f);
    EXPECT_FLOAT_EQ(slowed.music, 1.0f);
}

TEST(Application, WritesATraceOfTheRun) {
    struct Traced final : app::Application {
        int run(std::vector<std::string> arguments) {
            arguments.insert(arguments.begin(), "traced");
            std::vector<char*> argv;
            for (std::string& argument : arguments) {
                argv.push_back(argument.data());
            }
            log::setConsoleEnabled(false);
            const int code = Application::run(static_cast<int>(argv.size()), argv.data());
            log::setConsoleEnabled(true);
            return code;
        }
        void onConfigure(Config& config) override { config.set("engine.modules", "window_null"); }
    };
    const std::filesystem::path path = std::filesystem::temp_directory_path() / "phi_tests_trace.json";
    std::filesystem::remove(path);
    Traced traced;
    ASSERT_EQ(traced.run({"--frames", "5", "--trace", path.string()}), 0);
    const auto text = fs::readTextFile(path);
    std::filesystem::remove(path);
    ASSERT_TRUE(text.has_value());
    const auto parsed = json::parse(*text);
    ASSERT_TRUE(parsed.has_value()) << parsed.error().message;
    int frames = 0;
    bool sawTransforms = false;
    for (const json::Value& event : (*parsed)["traceEvents"].asArray()) {
        frames += event["cat"].asString() == "frame";
        sawTransforms |= event["name"].asString() == "scene.world_transforms";
    }
    EXPECT_EQ(frames, 5);
    EXPECT_TRUE(sawTransforms);  // engine tasks are in it
}
