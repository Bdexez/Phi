#pragma once

#include <phi/assets/AssetManager.hpp>
#include <phi/core/Console.hpp>
#include <phi/core/Engine.hpp>
#include <phi/core/TimerManager.hpp>
#include <phi/platform/Actions.hpp>
#include <phi/platform/Input.hpp>
#include <phi/platform/Window.hpp>
#include <phi/render/ModelLibrary.hpp>
#include <phi/render/Renderer.hpp>
#include <phi/render/ResourceNames.hpp>
#include <phi/scene/Scene.hpp>
#include <phi/scene/Serialization.hpp>

#include <filesystem>

#include <memory>
#include <string>

namespace phi::editor {
class Editor;
}

namespace phi::app {

/// Base class for games and tools. It is a thin composition layer on top of
/// the Engine kernel: it builds the configuration, registers the common
/// services, loads the modules listed in `engine.modules` and runs the loop.
///
/// Nothing here is mandatory - an application can also drive phi::Engine
/// directly - but this is the shortest path to a running game:
///
///   class MyGame : public phi::app::Application {
///       phi::Result<> onStart() override { ...build the scene...; return {}; }
///       void onUpdate(const phi::FrameTime& time) override { ... }
///   };
///   PHI_MAIN(MyGame)
///
/// Configuration precedence (lowest to highest): built-in defaults,
/// onConfigure(), the config file, the command line.
///
/// Command line:
///   --config <file>      INI file (default: <executable>.ini if present)
///   --set <key>=<value>  override any configuration key
///   --modules <a,b,c>    modules to load (engine.modules)
///   --headless           swap the window module for window_null
///   --frames <n>         exit after n frames (engine.max_frames)
///   --screenshot <file>  save a PNG of the last frame (or of frame
///                        app.screenshot_frame)
///   --level <file>       the level opened at start and saved by the editor
///                        (level.file)
///   --exec <line>        console lines run once started, ';'-separated
///                        (console.exec), e.g. --exec "r.ssao 1; slomo 0.5"
///   --log-level <level>  trace | debug | info | warn | error | off
///   --log-file <file>    also write the log to a file (log.file)
///   --strict             exit with code 3 if the RHI reported validation errors
///   --help
///
/// Exit codes: 0 success, 1 startup failure, 2 bad command line,
/// 3 validation errors in --strict mode.
class Application {
public:
    Application();
    virtual ~Application();
    Application(const Application&) = delete;
    Application& operator=(const Application&) = delete;

    int run(int argc, char** argv);

protected:
    /// Sets application defaults (window title, module list...).
    virtual void onConfigure(Config& /*config*/) {}
    /// Called once every module is initialized. Build the scene here.
    virtual Result<> onStart() { return {}; }
    virtual void onUpdate(const FrameTime& /*time*/) {}
    virtual void onFixedUpdate(const FrameTime& /*time*/) {}
    /// Return false to keep the application alive, e.g. while confirming unsaved edits.
    virtual bool onCloseRequested() { return true; }
    /// Called after the last frame, while every module is still alive.
    virtual void onStop() {}

    [[nodiscard]] Engine& engine();
    [[nodiscard]] const Engine& engine() const;
    /// The active scene (a default one is created at startup).
    [[nodiscard]] scene::Scene& scene();
    [[nodiscard]] const scene::Scene& scene() const;
    [[nodiscard]] assets::AssetManager& assets();
    /// glTF files placed in levels with render::ModelInstance, imported in
    /// the background (the models.update task gives instances their nodes).
    /// Null without a renderer module.
    [[nodiscard]] render::ModelLibrary* models();
    /// CVars and commands (also the `phi::Console` service), with the
    /// engine's own: quit, slomo, pause, log.level, and the modules' (r.*
    /// for the renderer). Register the game's in onStart. With a window,
    /// the key left of 1 (console.key, default GraveAccent; console.enabled
    /// = false to disable it) opens it in game, blocking actions() while
    /// it is open.
    [[nodiscard]] Console& console();
    /// Timers in game time (also the `phi::TimerManager` service), like
    /// UE5's world timer manager: `timers().setTimer(2.0, [this] { ... })`.
    /// They advance before onUpdate, slow down with slow motion and hold
    /// still while paused.
    [[nodiscard]] TimerManager& timers();
    /// The level editor over the running game: editor.key (F8 by default)
    /// or the `editor` console command opens and closes it, pausing game
    /// time while it is open and blocking actions(). Add the game's own
    /// components to its Details panel with levelEditor()->components(),
    /// and give it a save action with onSave. Null without a window module
    /// (or with editor.enabled = false).
    [[nodiscard]] phi::editor::Editor* levelEditor();
    /// Aborts with a clear message if no renderer module is loaded.
    [[nodiscard]] render::IRenderer& renderer();
    // --- Levels ---------------------------------------------------------------

    /// The level file: --level <file> (or level.file). It is opened before
    /// onStart, which can then add to it (or build a first version when the
    /// file does not exist yet); the editor's Ctrl+S and the `save` console
    /// command write it back, `open <file>` replaces the scene with another.
    /// Relative ModelInstance paths start from its folder. Empty without one.
    [[nodiscard]] const std::filesystem::path& levelFile() const;
    /// How level files are written and read: every engine component, plus
    /// MeshRenderers whose mesh and material resourceNames() names. Add the
    /// game's own components in onConfigure... or onStart, before saving.
    [[nodiscard]] scene::ComponentSerializers& levelSerializers();
    /// Meshes and materials made by the game, named for level files.
    [[nodiscard]] render::ResourceNames& resourceNames();
    /// Writes the active scene to `file` (the level file when empty), which
    /// becomes the level file. Transient entities are left out.
    Result<> saveLevel(const std::filesystem::path& file = {});
    /// Replaces the active scene's entities with the file's, which becomes
    /// the level file.
    Result<> openLevel(const std::filesystem::path& file);

    /// Null when no window module is loaded.
    [[nodiscard]] platform::InputState* input();
    /// Actions bound from the [input] configuration section (set defaults in
    /// onConfigure). Null when no window module is loaded.
    [[nodiscard]] platform::InputActions* actions();
    [[nodiscard]] platform::IWindow* window();

private:
    void setLevelFile(const std::filesystem::path& file);

    struct State;
    std::unique_ptr<State> state_;
};

}  // namespace phi::app

/// Defines main() for an Application subclass.
#define PHI_MAIN(ApplicationClass)       \
    int main(int argc, char** argv) {     \
        ApplicationClass application;     \
        return application.run(argc, argv); \
    }
