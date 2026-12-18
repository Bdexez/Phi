#include <phi/animation/Animation.hpp>
#include <phi/app/Application.hpp>
#include <phi/audio/Components.hpp>

#include <phi/core/Console.hpp>
#include <phi/core/FileSystem.hpp>
#include <phi/particles/Particles.hpp>
#include <phi/core/JobSystem.hpp>
#include <phi/core/Log.hpp>
#include <phi/editor/Editor.hpp>
#include <phi/gameplay/Gameplay.hpp>
#include <phi/physics/Physics.hpp>
#include <phi/render/CameraShake.hpp>
#include <phi/render/ModelLibrary.hpp>
#include <phi/render/ResourceNames.hpp>
#include <phi/render/Serialization.hpp>
#include <phi/scene/Serialization.hpp>
#include <phi/platform/Events.hpp>
#include <phi/ui/ConsoleOverlay.hpp>
#include <phi/ui/StatsOverlay.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <format>
#include <optional>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace phi::app {
namespace {

constexpr int kExitSuccess = 0;
constexpr int kExitStartupFailure = 1;
constexpr int kExitBadCommandLine = 2;
constexpr int kExitValidationErrors = 3;

// A C string (not a string_view): printed with printf's %s.
constexpr const char kUsage[] =
    "Options:\n"
    "  --config <file>      INI configuration file\n"
    "  --set <key>=<value>  override a configuration key (repeatable)\n"
    "  --modules <a,b,c>    modules to load\n"
    "  --headless           run without a window (offscreen rendering)\n"
    "  --frames <n>         exit after n frames\n"
    "  --screenshot <file>  save a PNG capture\n"
    "  --level <file>       open (and save to) this level file\n"
    "  --exec <line>        run console lines once started, separated by ';'\n"
    "                       (repeatable), e.g. --exec \"r.ssao 1; slomo 0.5\"\n"
    "  --trace <file>       record a timeline of every frame, phase and task\n"
    "                       (Chrome trace JSON: open it in ui.perfetto.dev)\n"
    "  --log-level <level>  trace | debug | info | warn | error | off\n"
    "  --log-file <file>    also write the log to a file\n"
    "  --strict             fail if the RHI reports validation errors\n"
    "  --help               show this message\n";

struct CommandLine {
    std::optional<std::string> configFile;
    Config overrides;
    bool help = false;
};

Result<CommandLine> parseCommandLine(int argc, char** argv) {
    CommandLine cli;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        const auto value = [&]() -> Result<std::string_view> {
            if (i + 1 >= argc) {
                return fail("option '{}' expects a value", arg);
            }
            return std::string_view(argv[++i]);
        };

        if (arg == "--help" || arg == "-h") {
            cli.help = true;
        } else if (arg == "--level") {
            const auto v = value();
            if (!v) {
                return std::unexpected(v.error());
            }
            cli.overrides.set("level.file", std::string(*v));
        } else if (arg == "--headless") {
            cli.overrides.set("app.headless", "true");
        } else if (arg == "--strict") {
            cli.overrides.set("app.strict", "true");
        } else if (arg == "--config") {
            const auto v = value();
            if (!v) return std::unexpected(v.error());
            cli.configFile = std::string(*v);
        } else if (arg == "--modules") {
            const auto v = value();
            if (!v) return std::unexpected(v.error());
            cli.overrides.set("engine.modules", *v);
        } else if (arg == "--frames") {
            const auto v = value();
            if (!v) return std::unexpected(v.error());
            cli.overrides.set("engine.max_frames", *v);
        } else if (arg == "--screenshot") {
            const auto v = value();
            if (!v) return std::unexpected(v.error());
            cli.overrides.set("app.screenshot", *v);
        } else if (arg == "--exec") {
            const auto v = value();
            if (!v) return std::unexpected(v.error());
            const std::string previous = cli.overrides.getString("console.exec");
            cli.overrides.set("console.exec", previous.empty() ? std::string(*v) : previous + ";" + std::string(*v));
        } else if (arg == "--trace") {
            const auto v = value();
            if (!v) return std::unexpected(v.error());
            cli.overrides.set("app.trace", *v);
        } else if (arg == "--log-file") {
            const auto v = value();
            if (!v) return std::unexpected(v.error());
            cli.overrides.set("log.file", *v);
        } else if (arg == "--log-level") {
            const auto v = value();
            if (!v) return std::unexpected(v.error());
            cli.overrides.set("log.level", *v);
        } else if (arg == "--set") {
            const auto v = value();
            if (!v) return std::unexpected(v.error());
            const usize equals = v->find('=');
            if (equals == std::string_view::npos || equals == 0) {
                return fail("--set expects <key>=<value>, got '{}'", *v);
            }
            cli.overrides.set(v->substr(0, equals), v->substr(equals + 1));
        } else {
            return fail("unknown option '{}'", arg);
        }
    }
    return cli;
}

/// Splits `console.exec` into console lines (';' separates them, as a
/// semicolon cannot appear in a CVar name or value worth typing).
std::vector<std::string> consoleLines(std::string_view text) {
    std::vector<std::string> lines;
    while (!text.empty()) {
        const usize end = std::min(text.find(';'), text.size());
        std::string_view line = text.substr(0, end);
        while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) {
            line.remove_prefix(1);
        }
        while (!line.empty() && (line.back() == ' ' || line.back() == '\t')) {
            line.remove_suffix(1);
        }
        if (!line.empty()) {
            lines.emplace_back(line);
        }
        text.remove_prefix(std::min(end + 1, text.size()));
    }
    return lines;
}

/// Commands every application has: leaving, slowing or pausing game time,
/// and changing how much the log says.
void registerEngineCommands(Console& console, Engine& engine) {
    console.registerCommand("quit", "Leave the application", [&engine](std::span<const std::string_view>) {
        engine.requestExit();
        return std::string("quitting");
    });
    console.registerCommand(
        "slomo", "Game time scale: 'slomo 0.25' for slow motion, 'slomo 1' for normal, 'slomo' to show it",
        [&engine](std::span<const std::string_view> args) -> std::string {
            if (!args.empty()) {
                f64 scale = 0.0;
                const std::string_view text = args[0];
                const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), scale);
                if (ec != std::errc{} || end != text.data() + text.size() || !std::isfinite(scale) || scale < 0.0) {
                    return std::format("slomo: expected a time scale of 0 or more, got '{}'", text);
                }
                engine.setTimeScale(scale);
            }
            return std::format("slomo = {}", engine.timeScale());
        });
    console.registerCommand("pause", "Pause or resume game time (the camera and the interface keep running)",
                            [&engine, resumeScale = 1.0](std::span<const std::string_view>) mutable {
                                if (engine.timeScale() > 0.0) {
                                    resumeScale = engine.timeScale();
                                    engine.setTimeScale(0.0);
                                    return std::string("paused");
                                }
                                engine.setTimeScale(resumeScale);
                                return std::format("resumed (slomo = {})", resumeScale);
                            });
    console.registerCommand("log.level", "Log verbosity: trace | debug | info | warn | error | off",
                            [](std::span<const std::string_view> args) -> std::string {
                                if (args.empty()) {
                                    return "log.level: expected trace | debug | info | warn | error | off";
                                }
                                log::Level level;
                                if (!log::parseLevel(args[0], level)) {
                                    return std::format("log.level: unknown level '{}'", args[0]);
                                }
                                log::setLevel(level);
                                return std::format("log.level = {}", args[0]);
                            });
}

/// The camera the scene is drawn from: the first primary one, else the
/// first one.
ecs::Entity primaryCamera(const ecs::World& world) {
    ecs::Entity found;
    bool primary = false;
    world.view<const render::Camera>().each([&](ecs::Entity entity, const render::Camera& camera) {
        if (!found.valid() || (camera.primary && !primary)) {
            found = entity;
            primary = camera.primary;
        }
    });
    return found;
}

std::string joinModules(const std::vector<std::string>& modules) {
    std::string result;
    for (const std::string& module : modules) {
        if (!result.empty()) {
            result += ',';
        }
        result += module;
    }
    return result;
}

}  // namespace

struct Application::State {
    std::unique_ptr<Engine> engine;
    scene::SceneManager* scenes = nullptr;
    assets::AssetManager* assets = nullptr;
    Console* console = nullptr;
    TimerManager* timers = nullptr;
    Subscription closeSubscription;
    Subscription dropSubscription;
    std::unique_ptr<audio::AudioSystem> audio;  ///< When an audio module provides a mixer.
    std::unique_ptr<ui::ConsoleOverlay> consoleOverlay;  ///< When a window module provides input.
    bool consoleHasKeyboard = false;                     ///< This frame.
    ui::StatsOverlay stats;                              ///< `stat unit`, `stat gpu`, `stat tasks`.

    render::ModelLibrary* models = nullptr;  ///< When a renderer module is loaded.
    std::filesystem::path levelFile;
    scene::ComponentSerializers levelSerializers;
    render::ResourceNames resourceNames;
    animation::ClipNames clips;
    std::unique_ptr<phi::editor::Editor> editor;  ///< When a window module provides input.
    std::string editorKey;
    f64 resumeScale = 1.0;  ///< The game's time scale before the editor paused it.
    /// editor.play_snapshot: playing starts from a copy of the level, which
    /// comes back as it was when the editor opens again (UE5's Play in
    /// Editor), instead of editing the game where it stands.
    bool playSnapshot = false;
    std::string snapshot;                     ///< The level when play started.
    std::vector<ecs::Entity> snapshotEntities;  ///< Its entities then, in the text's order.
    bool cursorCaptured = false;
    bool closeWarned = false;  ///< Closing with unsaved edits was refused once.

    /// What the editor looks through in the active scene.
    [[nodiscard]] phi::editor::Editor::View editorView() const {
        const auto* drawer = engine->services().tryGet<render::IRenderer>();
        return {primaryCamera(scenes->active()->world()), drawer != nullptr ? drawer->renderExtent() : Extent2D{1280, 720},
                drawer};
    }

    /// A model file as a level refers to it: from the level's folder when
    /// it is inside it (the level can then move with its models).
    [[nodiscard]] std::string modelPath(const std::filesystem::path& file) const {
        const std::filesystem::path absolute = std::filesystem::absolute(file).lexically_normal();
        if (!levelFile.empty()) {
            const std::filesystem::path relative = absolute.lexically_relative(levelFile.parent_path());
            if (!relative.empty() && *relative.begin() != "..") {
                return relative.generic_string();
            }
        }
        return absolute.generic_string();
    }

    /// Places a model file in front of the camera, the editor open.
    std::string importModel(const std::filesystem::path& file) {
        if (editor == nullptr || scenes->active() == nullptr) {
            return "no level editor here";
        }
        const std::string extension = file.extension().string();
        if (extension != ".gltf" && extension != ".glb" && extension != ".GLTF" && extension != ".GLB") {
            return std::format("'{}' is not a glTF model (.gltf or .glb)", file.string());
        }
        // A relative name is looked for from where the engine runs, then
        // from the level's folder (where the level keeps its models).
        std::error_code ec;
        std::filesystem::path found = file;
        if (!std::filesystem::exists(found, ec) && file.is_relative() && !levelFile.empty()) {
            found = levelFile.parent_path() / file;
        }
        if (!std::filesystem::exists(found, ec)) {
            return std::format("'{}' does not exist", file.string());
        }
        setEditing(true);
        const std::string path = modelPath(found);
        editor->placeModel(scenes->active()->world(), editorView(), path);
        return std::format("placed {}", path);
    }

    /// Opens or closes the editor: game time stops while it is open.
    void setEditing(bool editing) {
        if (editor == nullptr || editing == editor->active()) {
            return;
        }
        editor->setActive(editing);
        scene::Scene* active = scenes->active();
        if (editing) {
            resumeScale = engine->timeScale();
            engine->setTimeScale(0.0);
            if (!snapshot.empty() && active != nullptr) {
                // Back to the level as it was before playing.
                active->world().clear();
                if (const auto loaded = levelSerializers.load(active->world(), snapshot); loaded) {
                    editor->remapEntities(snapshotEntities, *loaded);
                } else {
                    log::error("editor", "could not restore the level: {}", loaded.error().message);
                }
                snapshot.clear();
                snapshotEntities.clear();
                log::info("editor", "editing: the level is back as it was before playing ({} to play)", editorKey);
            } else {
                log::info("editor", "editing: the game is paused ({} or 'editor' to play)", editorKey);
            }
        } else {
            if (playSnapshot && active != nullptr) {
                snapshotEntities = levelSerializers.written(active->world());
                snapshot = levelSerializers.saveEntities(active->world(), snapshotEntities);
            }
            engine->setTimeScale(resumeScale);
            log::info("editor", "playing");
        }
    }
};

Application::Application() : state_(std::make_unique<State>()) {}

Application::~Application() = default;

render::ModelLibrary* Application::models() {
    return state_->models;
}

const std::filesystem::path& Application::levelFile() const {
    return state_->levelFile;
}

scene::ComponentSerializers& Application::levelSerializers() {
    return state_->levelSerializers;
}

render::ResourceNames& Application::resourceNames() {
    return state_->resourceNames;
}

Result<> Application::saveLevel(const std::filesystem::path& file) {
    const std::filesystem::path target = file.empty() ? state_->levelFile : std::filesystem::absolute(file);
    if (target.empty()) {
        return fail("no level file: start with --level <file>, or save <file>");
    }
    const std::string text = state_->levelSerializers.save(scene().world());
    // Written next to it, then renamed over it: a crash mid-write leaves the
    // previous version whole.
    std::filesystem::path temporary = target;
    temporary += ".tmp";
    if (auto written = fs::writeBinaryFile(temporary, text.data(), text.size()); !written) {
        return written;
    }
    std::error_code ec;
    std::filesystem::rename(temporary, target, ec);
    if (ec) {
        return fail("cannot write '{}': {}", target.string(), ec.message());
    }
    setLevelFile(target);
    if (state_->editor != nullptr) {
        state_->editor->markSaved();
    }
    state_->closeWarned = false;  // later edits are warned about again
    return {};
}

Result<> Application::openLevel(const std::filesystem::path& file) {
    const std::filesystem::path source = std::filesystem::absolute(file);
    const auto text = fs::readTextFile(source);
    if (!text) {
        return std::unexpected(text.error());
    }
    // Read into a scratch world first: a damaged file leaves the scene as it was.
    ecs::World scratch;
    if (auto checked = state_->levelSerializers.load(scratch, *text); !checked) {
        return fail("{}: {}", source.string(), checked.error().message);
    }
    scene().world().clear();
    if (state_->editor != nullptr) {
        state_->editor->clearHistory();
    }
    setLevelFile(source);
    auto loaded = state_->levelSerializers.load(scene().world(), *text);
    if (!loaded) {
        return std::unexpected(loaded.error());
    }
    log::info("app", "opened level {} ({} entities)", source.string(), loaded->size());
    return {};
}

void Application::setLevelFile(const std::filesystem::path& file) {
    state_->levelFile = file;
    if (state_->models != nullptr) {
        state_->models->setBaseDirectory(file.parent_path());
    }
}

Engine& Application::engine() {
    PHI_ASSERT(state_->engine != nullptr, "the engine only exists while run() is executing");
    return *state_->engine;
}

const Engine& Application::engine() const {
    PHI_ASSERT(state_->engine != nullptr, "the engine only exists while run() is executing");
    return *state_->engine;
}

scene::Scene& Application::scene() {
    scene::Scene* active = state_->scenes != nullptr ? state_->scenes->active() : nullptr;
    PHI_ASSERT(active != nullptr, "no active scene");
    return *active;
}

const scene::Scene& Application::scene() const {
    const scene::Scene* active = state_->scenes != nullptr ? std::as_const(*state_->scenes).active() : nullptr;
    PHI_ASSERT(active != nullptr, "no active scene");
    return *active;
}

assets::AssetManager& Application::assets() {
    PHI_ASSERT(state_->assets != nullptr);
    return *state_->assets;
}

render::IRenderer& Application::renderer() {
    return engine().services().get<render::IRenderer>();
}

Console& Application::console() {
    PHI_ASSERT(state_->console != nullptr, "the console only exists while run() is executing");
    return *state_->console;
}

TimerManager& Application::timers() {
    PHI_ASSERT(state_->timers != nullptr, "timers only exist while run() is executing");
    return *state_->timers;
}

platform::InputState* Application::input() {
    return engine().services().tryGet<platform::InputState>();
}

platform::InputActions* Application::actions() {
    return engine().services().tryGet<platform::InputActions>();
}

phi::editor::Editor* Application::levelEditor() {
    return state_->editor.get();
}

platform::IWindow* Application::window() {
    auto* windows = engine().services().tryGet<platform::IWindowSystem>();
    return windows != nullptr ? windows->primaryWindow() : nullptr;
}

int Application::run(int argc, char** argv) {
    const std::filesystem::path executable = fs::executablePath();
    const std::filesystem::path executableDir = executable.parent_path();

    // --- Configuration: defaults < onConfigure < file < command line ---------
    const auto cli = parseCommandLine(argc, argv);
    if (!cli) {
        std::fprintf(stderr, "error: %s\n\n%s", cli.error().message.c_str(), kUsage);
        return kExitBadCommandLine;
    }
    if (cli->help) {
        std::printf("Usage: %s [options]\n\n%s", executable.filename().string().c_str(), kUsage);
        return kExitSuccess;
    }

    Config config;
    config.set("app.name", executable.stem().string());
    config.set("engine.modules", std::string("window_glfw,rhi_vulkan,renderer_forward") +
                                     (std::string_view(PHI_DEFAULT_AUDIO_MODULE).empty() ? "" : ",") +
                                     PHI_DEFAULT_AUDIO_MODULE);
    onConfigure(config);

    std::filesystem::path configFile = executableDir / (executable.stem().string() + ".ini");
    const bool explicitConfig = cli->configFile.has_value();
    if (explicitConfig) {
        configFile = *cli->configFile;
    }
    std::error_code ec;
    if (explicitConfig || std::filesystem::exists(configFile, ec)) {
        const auto fileConfig = Config::loadFile(configFile);
        if (!fileConfig) {
            std::fprintf(stderr, "error: %s\n", fileConfig.error().message.c_str());
            return kExitStartupFailure;
        }
        config.merge(*fileConfig);
    }
    config.merge(cli->overrides);

    if (log::Level level; log::parseLevel(config.getString("log.level", "info"), level)) {
        log::setLevel(level);
    } else {
        log::warn("app", "unknown log level '{}'", config.getString("log.level"));
    }
    // Closed when run() returns, after the last message.
    struct FileLog {
        u32 sink = 0;
        ~FileLog() {
            if (sink != 0) {
                log::removeSink(sink);
            }
        }
    } fileLog;
    if (const std::string logFile = config.getString("log.file"); !logFile.empty()) {
        if (const auto sink = log::addFileSink(logFile)) {
            fileLog.sink = *sink;
        } else {
            log::warn("app", "{}", sink.error().message);
        }
    }

    // Headless: keep the configured stack but swap the window and audio
    // backends for silent ones.
    std::vector<std::string> modules = config.getList("engine.modules");
    if (config.getBool("app.headless", false)) {
        for (std::string& module : modules) {
            if (module.starts_with("window_")) {
                module = "window_null";
            } else if (module.starts_with("audio_")) {
                module = "audio_null";
            }
        }
        config.set("engine.modules", joinModules(modules));
    }

    // A capture implies a bounded run when no frame count was given.
    const std::string screenshotPath = config.getString("app.screenshot");
    if (!screenshotPath.empty() && config.getInt("engine.max_frames", 0) <= 0) {
        config.set("engine.max_frames", "3");
    }

    // --- Engine and common services -------------------------------------------
    state_->engine = std::make_unique<Engine>(config);
    Engine& engine = *state_->engine;
    ServiceRegistry& services = engine.services();

    auto vfs = std::make_shared<VirtualFileSystem>();
    vfs->mount("engine", executableDir / "assets" / "engine");
    vfs->mount("app", executableDir / "assets" / config.getString("app.name"));
    services.provide<VirtualFileSystem>(vfs);

    auto jobs = std::make_shared<JobSystem>(
        static_cast<u32>(std::max<i64>(config.getInt("jobs.threads", 0), 0)));
    services.provide<JobSystem>(jobs);

    auto assetManager = std::make_shared<assets::AssetManager>(*vfs, jobs.get());
    state_->assets = assetManager.get();
    services.provide<assets::AssetManager>(std::move(assetManager));

    // Before the modules, so they register their CVars in onInit.
    auto console = std::make_shared<Console>();
    state_->console = console.get();
    registerEngineCommands(*console, engine);
    services.provide<Console>(console);

    auto timerManager = std::make_shared<TimerManager>();
    state_->timers = timerManager.get();
    services.provide<TimerManager>(timerManager);

    auto sceneManager = std::make_shared<scene::SceneManager>();
    state_->scenes = sceneManager.get();
    sceneManager->create("main");
    // Component pools may have vtables in a plugin. Let the service registry
    // destroy scenes and cached assets while the modules are still mapped.
    services.provide<scene::SceneManager>(std::move(sceneManager));

    // --- Modules -----------------------------------------------------------------
    engine.modules().addSearchPath(executableDir);
    for (const std::string& module : modules) {
        if (const auto loaded = engine.modules().load(module); !loaded) {
            log::error("app", "{}", loaded.error().message);
            return kExitStartupFailure;
        }
    }
    if (const auto initialized = engine.initialize(); !initialized) {
        log::error("app", "{}", initialized.error().message);
        return kExitStartupFailure;
    }

    // --- Models placed in levels ----------------------------------------------------------
    if (auto* drawer = services.tryGet<render::IRenderer>()) {
        auto models = std::make_shared<render::ModelLibrary>(*drawer, jobs.get());
        models->setBaseDirectory(std::filesystem::current_path());
        state_->models = models.get();
        services.provide<render::ModelLibrary>(models);
    }

    // --- Input actions -----------------------------------------------------------------
    if (auto* inputState = services.tryGet<platform::InputState>()) {
        auto inputActions = std::make_shared<platform::InputActions>(*inputState);
        if (const auto loaded = inputActions->load(engine.config()); !loaded) {
            log::warn("app", "{}", loaded.error().message);
        }
        services.provide<platform::InputActions>(inputActions);
    }

    // --- Frame tasks ---------------------------------------------------------------
    Scheduler& scheduler = engine.scheduler();
    // The in-game console, before the game reads its input: while it is
    // open, typing must not drive the game's actions.
    if (auto* inputState = services.tryGet<platform::InputState>();
        inputState != nullptr && config.getBool("console.enabled", true)) {
        const std::string keyName = config.getString("console.key", "GraveAccent");
        platform::Key key = platform::Key::GraveAccent;
        if (const auto parsed = platform::parseKey(keyName)) {
            key = *parsed;
        } else {
            log::warn("app", "console.key: unknown key '{}'; using GraveAccent", keyName);
        }
        state_->consoleOverlay = std::make_unique<ui::ConsoleOverlay>(*console, key);
        scheduler.add(
            Phase::Update, "app.console",
            [this, inputState](const FrameTime&) {
                Engine& running = *state_->engine;
                ui::ConsoleOverlay& overlay = *state_->consoleOverlay;
                // Still blocked the frame it closes, or the Escape that
                // closed it would also reach the game (often as "quit").
                const bool wasOpen = overlay.open();
                const bool open = overlay.update(*inputState);
                state_->consoleHasKeyboard = wasOpen || open;
                if (auto* bindings = running.services().tryGet<platform::InputActions>()) {
                    bindings->setBlocked(state_->consoleHasKeyboard);
                }
            },
            -100);
        // Drawn once the game has drawn its own interface, so it stays on top.
        scheduler.add(Phase::PreRender, "app.console_draw", [this](const FrameTime&) {
            Engine& running = *state_->engine;
            auto* debug = running.services().tryGet<render::DebugDraw>();
            auto* drawer = running.services().tryGet<render::IRenderer>();
            if (state_->consoleOverlay->open() && debug != nullptr && drawer != nullptr) {
                const Extent2D extent = drawer->renderExtent();
                state_->consoleOverlay->draw(*debug, static_cast<f32>(extent.width),
                                             static_cast<f32>(extent.height));
            }
        });
    }
    // The level editor, after the console (which keeps the keyboard while
    // open) and before the game: while editing, the game's actions are
    // blocked and its time stands still.
    if (auto* inputState = services.tryGet<platform::InputState>();
        inputState != nullptr && config.getBool("editor.enabled", true)) {
        state_->editorKey = config.getString("editor.key", "F8");
        platform::Key key = platform::Key::F8;
        if (const auto parsed = platform::parseKey(state_->editorKey)) {
            key = *parsed;
        } else {
            log::warn("app", "editor.key: unknown key '{}'; using F8", state_->editorKey);
            state_->editorKey = "F8";
        }
        state_->editor = std::make_unique<phi::editor::Editor>();
        state_->editor->serializers = &state_->levelSerializers;
        state_->playSnapshot = config.getBool("editor.play_snapshot", false);
        // The ready-made gameplay components, in the Details panel.
        phi::editor::ComponentEditors& editors = state_->editor->components();
        editors.add<gameplay::Rotator>("Rotator")
            .property("axis", &gameplay::Rotator::axis).range(-1.0, 1.0)
            .property("speed", &gameplay::Rotator::speed).displayName("speed (rad/s)").range(-10.0, 10.0);
        editors.add<gameplay::Collectible>("Collectible")
            .property("radius", &gameplay::Collectible::radius).range(0.1, 10.0)
            .property("points", &gameplay::Collectible::points).range(0.0, 100.0);
        editors.add<gameplay::Player>("Player");
        editors.allowAdding<gameplay::Rotator>();
        editors.allowAdding<gameplay::Collectible>();
        console->registerCommand("import", "Place a glTF model (.gltf or .glb) in front of the camera: import <file>",
                                 [this](std::span<const std::string_view> args) -> std::string {
                                     return args.empty() ? std::string("import <file>")
                                                         : state_->importModel(std::filesystem::path(args[0]));
                                 });
        state_->dropSubscription = engine.events().subscribe<platform::FilesDropped>(
            [this](const platform::FilesDropped& dropped) {
                for (const std::string& path : dropped.paths) {
                    log::info("editor", "{}", state_->importModel(path));
                }
            });
        console->registerCommand("editor", "Open or close the level editor (the game pauses while it is open)",
                                 [this](std::span<const std::string_view>) -> std::string {
                                     state_->setEditing(!state_->editor->active());
                                     return state_->editor->active() ? "editing" : "playing";
                                 });
        scheduler.add(
            Phase::Update, "app.editor",
            [this, inputState, key](const FrameTime& time) {
                State& state = *state_;
                ServiceRegistry& running = state.engine->services();
                phi::editor::Editor& editing = *state.editor;
                const bool wasActive = editing.active();
                if (!state.consoleHasKeyboard && inputState->keyPressed(key)) {
                    state.setEditing(!wasActive);
                }
                scene::Scene* active = state.scenes->active();
                auto* debug = running.tryGet<render::DebugDraw>();
                if (editing.active() && !state.consoleHasKeyboard && active != nullptr && debug != nullptr) {
                    const auto* drawer = running.tryGet<render::IRenderer>();
                    const phi::editor::Editor::View view{primaryCamera(active->world()),
                                                         drawer != nullptr ? drawer->renderExtent() : Extent2D{1280, 720},
                                                         drawer};
                    editing.update(active->world(), *inputState, *debug, view, static_cast<f32>(time.unscaledDelta));
                }
                // The cursor stays put while the right mouse button flies the
                // camera (and is let go when the console takes over).
                const bool capture = editing.active() && editing.navigating() && !state.consoleHasKeyboard;
                if (capture != state.cursorCaptured) {
                    if (platform::IWindow* shown = window()) {
                        shown->setCursorCaptured(capture);
                    }
                    state.cursorCaptured = capture;
                }
                // Still blocked the frame it closes, as the console does.
                if (auto* bindings = running.tryGet<platform::InputActions>()) {
                    bindings->setBlocked(state.consoleHasKeyboard || wasActive || editing.active());
                }
            },
            -90);
    }
    // On-screen timings, under the console.
    console->registerCommand(
        "stat", "On-screen timings: 'stat unit' (frame, game, render, GPU), 'stat gpu' (render passes), "
                "'stat tasks' (CPU tasks), 'stat none'; each one toggles",
        [this](std::span<const std::string_view> args) -> std::string {
            ui::StatsOverlay& stats = state_->stats;
            if (args.empty()) {
                return "stat: unit | gpu | tasks | none";
            }
            using Group = ui::StatsOverlay::Group;
            const std::string_view name = args[0];
            if (name == "none") {
                stats.hideAll();
                return "stats hidden";
            }
            const Group group = name == "unit" ? Group::Unit : name == "gpu" ? Group::Gpu : name == "tasks" ? Group::Tasks
                                                                                                            : Group::Count;
            if (group == Group::Count) {
                return std::format("stat: unknown group '{}' (unit, gpu, tasks or none)", name);
            }
            return std::format("stat {} {}", name, stats.toggle(group) ? "on" : "off");
        });
    scheduler.add(
        Phase::PreRender, "app.stats",
        [this](const FrameTime& time) {
            ui::StatsOverlay& stats = state_->stats;
            ServiceRegistry& running = state_->engine->services();
            auto* debug = running.tryGet<render::DebugDraw>();
            auto* drawer = running.tryGet<render::IRenderer>();
            if (!stats.any() || debug == nullptr || drawer == nullptr) {
                return;
            }
            const Scheduler& timed = state_->engine->scheduler();
            ui::StatsOverlay::Frame frame;
            frame.frameMs = time.unscaledDelta * 1000.0;
            for (const Phase phase : {Phase::Input, Phase::PreUpdate, Phase::FixedUpdate, Phase::Update, Phase::PostUpdate}) {
                frame.gameMs += timed.lastFramePhaseMs(phase);
            }
            for (const Phase phase : {Phase::PreRender, Phase::Render, Phase::PostRender}) {
                frame.renderMs += timed.lastFramePhaseMs(phase);
            }
            if (const auto* device = running.tryGet<rhi::IDevice>()) {
                frame.draws = device->lastFrameStats();
                frame.gpu = device->lastGpuTimings();
                for (const rhi::GpuTiming& timing : frame.gpu) {
                    frame.gpuMs += timing.depth == 0 ? timing.milliseconds : 0.0;
                }
            }
            if (stats.shown(ui::StatsOverlay::Group::Tasks)) {
                frame.tasks = timed.taskStats();
            }
            if (state_->engine->config().getBool("stat.log", false)) {
                const auto& d = frame.draws;
                log::info("stat", "unit frame={} ms={:.4f} game={:.4f} render={:.4f} fence={:.4f} "
                          "acquire={:.4f} present={:.4f} gpu={:.4f} draws={} triangles={} bytes={} sets={}",
                          time.frame, frame.frameMs, frame.gameMs, frame.renderMs, d.fenceMs,
                          d.acquireMs, d.presentMs, frame.gpuMs, d.drawCalls, d.triangles,
                          d.uploadedBytes, d.descriptorAllocations);
                for (const auto& t : frame.gpu) {
                    if (t.depth == 1) {
                        log::info("stat", "gpu {} {:.4f}", t.name, t.milliseconds);
                    }
                }
            }
            stats.add(frame);
            const Extent2D extent = drawer->renderExtent();
            stats.draw(*debug, static_cast<f32>(extent.width), static_cast<f32>(extent.height));
        },
        -10);
    // Timers that come due this frame fire before the game's update sees it.
    scheduler.add(
        Phase::Update, "app.timers",
        [this](const FrameTime& time) { state_->timers->tick(time.delta); }, -50);
    scheduler.add(Phase::Update, "app.update", [this](const FrameTime& time) { onUpdate(time); });
    scheduler.add(Phase::FixedUpdate, "app.fixed_update",
                  [this](const FrameTime& time) { onFixedUpdate(time); });
    // Physics after the application's own fixed step, so forces it applies
    // act in the same step.
    physics::Settings physicsSettings;
    if (const auto gravity = config.find("physics.gravity")) {
        scene::Fields fields{{"gravity", *gravity}};
        if (const auto parsed = scene::parseField(fields, "gravity", physicsSettings.gravity); !parsed) {
            log::warn("app", "physics.gravity: {}", parsed.error().message);
        }
    }
    physicsSettings.minimumContactImpulse = static_cast<f32>(
        std::max(config.getFloat("physics.collision_impulse", physicsSettings.minimumContactImpulse), 0.0));
    physicsSettings.sleepSpeed =
        static_cast<f32>(std::max(config.getFloat("physics.sleep_speed", physicsSettings.sleepSpeed), 0.0));
    scheduler.add(
        Phase::FixedUpdate, "physics.step",
        [this, physicsSettings, contacts = std::vector<physics::Contact>(),
         triggers = std::vector<physics::TriggerEvent>()](const FrameTime& time) mutable {
            if (scene::Scene* active = state_->scenes->active()) {
                contacts.clear();
                triggers.clear();
                physics::step(active->world(), static_cast<f32>(time.delta), physicsSettings, &contacts,
                              &triggers);
                for (const physics::Contact& contact : contacts) {
                    this->engine().events().publish(physics::Collision{contact});
                }
                for (const physics::TriggerEvent& event : triggers) {
                    this->engine().events().publish(event);
                }
            }
        },
        100);
    // Models imported in the background are uploaded and given to the
    // entities placing them, before animations and transforms see them.
    scheduler.add(
        Phase::PostUpdate, "models.update",
        [this](const FrameTime&) {
            scene::Scene* active = state_->scenes->active();
            if (state_->models != nullptr && active != nullptr) {
                state_->models->update();
                render::updateModelInstances(*active, *state_->models);
            }
        },
        800);
    // Animations pose their nodes before world transforms are derived.
    scheduler.add(
        Phase::PostUpdate, "animation.update",
        [this](const FrameTime& time) {
            if (scene::Scene* active = state_->scenes->active()) {
                animation::updateAnimations(active->world(), static_cast<f32>(time.delta));
            }
        },
        900);
    scheduler.add(
        Phase::PostUpdate, "scene.world_transforms",
        [this](const FrameTime& time) {
            if (scene::Scene* active = state_->scenes->active()) {
                scene::updateWorldTransforms(active->world(), this->engine().services().get<JobSystem>());
                // Rigid bodies are drawn between their last two fixed steps.
                physics::interpolate(active->world(), static_cast<f32>(time.fixedAlpha));
            }
        },
        1000);
    // Ready-made gameplay: rotators turn in game time (still while editing);
    // collectibles are picked up by the player, or the camera, in play.
    scheduler.add(
        Phase::Update, "gameplay.rotators",
        [this](const FrameTime& time) {
            if (scene::Scene* active = state_->scenes->active()) {
                gameplay::updateRotators(active->world(), static_cast<f32>(time.delta));
            }
        },
        50);
    scheduler.add(
        Phase::PostUpdate, "gameplay.collectibles",
        [this](const FrameTime&) {
            scene::Scene* active = state_->scenes->active();
            if (active == nullptr || (state_->editor != nullptr && state_->editor->active())) {
                return;
            }
            ecs::World& world = active->world();
            ecs::Entity player;
            world.view<const gameplay::Player>().each([&](ecs::Entity entity, const gameplay::Player&) { player = entity; });
            if (!player.valid()) {
                player = primaryCamera(world);
            }
            const auto* placed = world.tryGet<scene::WorldTransform>(player);
            if (placed == nullptr) {
                return;
            }
            for (const gameplay::Collected& item :
                 gameplay::updateCollectibles(world, Vec3(placed->matrix[3]))) {
                log::info("gameplay", "collected {} ({} left)", item.name, item.remaining);
                this->engine().events().publish(item);
            }
        },
        1100);
    // Camera shakes advance in game time: slow motion slows them, a pause
    // holds them. Renderers draw shaking cameras from applyCameraShake.
    scheduler.add(
        Phase::PostUpdate, "camera_shake.update",
        [this](const FrameTime& time) {
            if (scene::Scene* active = state_->scenes->active()) {
                render::updateCameraShakes(active->world(), static_cast<f32>(time.delta));
            }
        },
        1010);
    console->registerCommand(
        "camera.shake", "Add trauma in [0, 1] to every CameraShake of the active scene: 'camera.shake 0.6'",
        [this](std::span<const std::string_view> args) -> std::string {
            f32 trauma = 0.5f;
            if (!args.empty()) {
                const auto [end, error] = std::from_chars(args[0].data(), args[0].data() + args[0].size(), trauma);
                if (error != std::errc{} || end != args[0].data() + args[0].size() || !std::isfinite(trauma)) {
                    return std::format("camera.shake: expected a trauma in [0, 1], got '{}'", args[0]);
                }
            }
            scene::Scene* active = state_->scenes->active();
            u32 shaken = 0;
            if (active != nullptr) {
                active->world().view<render::CameraShake>().each([&](render::CameraShake& shake) {
                    shake.addTrauma(trauma);
                    ++shaken;
                });
            }
            return shaken == 0 ? std::string("camera.shake: no CameraShake in the active scene")
                               : std::format("camera.shake: {} camera(s) shaken", shaken);
        });
    // Particles leave from where their emitters now are.
    scheduler.add(
        Phase::PostUpdate, "particles.update",
        [this](const FrameTime& time) {
            if (scene::Scene* active = state_->scenes->active()) {
                particles::updateParticles(active->world(), static_cast<f32>(time.delta));
            }
        },
        1050);
    // Sounds follow their entities, once those have their world transforms.
    if (auto mixer = engine.services().tryGetShared<audio::Mixer>()) {
        // Sound settings: audio.volume for everything, audio.volume.<bus>.
        mixer->setMasterVolume(static_cast<f32>(std::max(config.getFloat("audio.volume", 1.0), 0.0)));
        for (usize bus = 0; bus < audio::kBusCount; ++bus) {
            const auto id = static_cast<audio::Bus>(bus);
            const std::string key = std::format("audio.volume.{}", audio::busName(id));
            mixer->setBusVolume(id, static_cast<f32>(std::max(config.getFloat(key, 1.0), 0.0)));
        }
        state_->audio = std::make_unique<audio::AudioSystem>(std::move(mixer));
        scheduler.add(
            Phase::PostUpdate, "audio.update",
            [this](const FrameTime&) {
                // The game's sounds follow its time scale, slowing down and
                // pausing with it; music plays on, as it would under a menu.
                Engine& running = *state_->engine;
                auto& sound = running.services().get<audio::Mixer>();
                for (const audio::Bus bus : {audio::Bus::Effects, audio::Bus::Voice, audio::Bus::Ambience}) {
                    sound.setBusSpeed(bus, static_cast<f32>(running.timeScale()));
                }
                if (scene::Scene* active = state_->scenes->active()) {
                    state_->audio->update(active->world());
                }
            },
            1100);
    }

    if (!screenshotPath.empty()) {
        // Capture the requested frame, or the last one of a bounded run.
        const i64 requestedFrame = config.getInt("app.screenshot_frame", -1);
        const u64 lastFrame =
            static_cast<u64>(std::max<i64>(config.getInt("engine.max_frames", 1), 1)) - 1;
        const u64 screenshotFrame =
            requestedFrame >= 0 ? static_cast<u64>(requestedFrame) : lastFrame;
        scheduler.add(Phase::PreRender, "app.screenshot",
                      [this, screenshotPath, screenshotFrame](const FrameTime& time) {
                          if (time.frame != screenshotFrame) {
                              return;
                          }
                          if (auto* target = this->engine().services().tryGet<render::IRenderer>()) {
                              target->requestScreenshot(screenshotPath);
                          } else {
                              log::warn("app", "--screenshot ignored: no renderer module loaded");
                          }
                      });
    }

    // Closing the window with unsaved edits asks first, as UE5 does: the
    // first close only warns, a second one quits without saving.
    state_->closeSubscription = engine.events().subscribe<platform::WindowCloseRequested>(
        [this, &engine](const platform::WindowCloseRequested&) {
            if (!onCloseRequested()) {
                return;
            }
            phi::editor::Editor* editing = state_->editor.get();
            if (editing != nullptr && editing->modified() && !state_->closeWarned) {
                state_->closeWarned = true;
                state_->setEditing(true);
                editing->setStatus("unsaved: Ctrl+S saves, close again to quit");
                log::warn("app", "the level has unsaved changes: Ctrl+S saves them, closing again quits without saving");
                return;
            }
            engine.requestExit();
        });

    // --- Level -------------------------------------------------------------------------
    // Every engine component, in level files.
    state_->levelSerializers = scene::ComponentSerializers::withSceneComponents();
    render::addComponentSerializers(state_->levelSerializers);
    physics::addComponentSerializers(state_->levelSerializers);
    audio::addComponentSerializers(state_->levelSerializers);
    particles::addComponentSerializers(state_->levelSerializers);
    animation::addComponentSerializers(state_->levelSerializers, state_->clips);
    gameplay::addComponentSerializers(state_->levelSerializers);
    render::addMeshRendererSerializer(state_->levelSerializers, state_->resourceNames);
    console->registerCommand("save", "Save the level (to its file, or to the one given): save [file]",
                             [this](std::span<const std::string_view> args) -> std::string {
                                 const auto saved = saveLevel(args.empty() ? std::filesystem::path()
                                                                           : std::filesystem::path(args[0]));
                                 return saved ? std::format("saved {}", state_->levelFile.string())
                                              : saved.error().message;
                             });
    console->registerCommand("open", "Replace the scene with a level file: open <file>",
                             [this](std::span<const std::string_view> args) -> std::string {
                                 if (args.empty()) {
                                     return "open <file>";
                                 }
                                 const auto opened = openLevel(std::filesystem::path(args[0]));
                                 return opened ? std::format("opened {}", state_->levelFile.string())
                                               : opened.error().message;
                             });
    if (const std::string level = config.getString("level.file"); !level.empty()) {
        const std::filesystem::path file = std::filesystem::absolute(level);
        if (std::filesystem::exists(file, ec)) {
            if (const auto opened = openLevel(file); !opened) {
                log::error("app", "{}", opened.error().message);
                return kExitStartupFailure;
            }
        } else {
            setLevelFile(file);
            log::info("app", "new level: saving writes {}", file.string());
        }
        if (state_->editor != nullptr) {
            state_->editor->onSave = [this] {
                const auto saved = saveLevel();
                const std::string status =
                    saved ? std::format("Saved {}", state_->levelFile.filename().string()) : saved.error().message;
                state_->editor->setStatus(status);
                if (saved) {
                    log::info("app", "saved level {}", state_->levelFile.string());
                } else {
                    log::warn("app", "{}", status);
                }
            };
        }
    }

    // --- Run -------------------------------------------------------------------------
    int exitCode = kExitSuccess;
    if (const auto started = onStart(); started) {
        log::info("app", "running ({} modules: {})", modules.size(), joinModules(modules));
        // Console lines from --exec / console.exec, once the application has
        // registered its own CVars too.
        for (const std::string& line : consoleLines(config.getString("console.exec"))) {
            if (const auto result = console->execute(line); result) {
                log::info("console", "{}{}{}", line, result->empty() ? "" : " -> ", *result);
            } else {
                log::warn("console", "{}: {}", line, result.error().message);
            }
        }
        // A timeline of the whole run, written once it ends.
        const std::string tracePath = config.getString("app.trace");
        std::optional<TraceRecorder> trace;
        if (!tracePath.empty()) {
            trace.emplace();
            engine.setTrace(&*trace);
        }
        engine.run();
        if (trace) {
            engine.setTrace(nullptr);
            if (const auto written = trace->writeFile(tracePath); written) {
                log::info("app", "trace of {} spans written to {}{}", trace->events().size(), tracePath,
                          trace->truncated() ? " (truncated: the run was too long)" : "");
            } else {
                log::error("app", "{}", written.error().message);
            }
        }
        log::info("app", "stopping after {} frames", engine.time().frame);
    } else {
        log::error("app", "startup failed: {}", started.error().message);
        exitCode = kExitStartupFailure;
    }
    onStop();

    if (const auto* device = services.tryGet<rhi::IDevice>(); device != nullptr) {
        const u32 validationErrors = device->validationErrorCount();
        if (validationErrors > 0) {
            log::error("app", "the RHI reported {} validation error(s)", validationErrors);
            if (config.getBool("app.strict", false) && exitCode == kExitSuccess) {
                exitCode = kExitValidationErrors;
            }
        }
    }

    state_->closeSubscription.reset();
    state_->dropSubscription.reset();
    services.remove<platform::InputActions>();  // refers to the window module's InputState
    // Shares the mixer, which the audio module made: the module's code (and
    // the shared_ptr's control block) goes away when modules unload.
    state_->audio.reset();
    state_->consoleOverlay.reset();  // its log sink, and the console it uses
    state_->editor.reset();          // its undo history holds components
    // Waits for imports under way and releases the models' GPU side while
    // the renderer is still there.
    services.remove<render::ModelLibrary>();
    state_->models = nullptr;
    // The services made here must not outlive the modules' libraries: a
    // module that first used a component type created that type's pool in a
    // scene's world, and destroying the pool runs the module's code. Only the
    // registry holds them now, and it lets go before the libraries unload.
    sceneManager.reset();
    timerManager->clearAll();  // callbacks may hold module code
    timerManager.reset();
    console.reset();
    assetManager.reset();
    jobs.reset();
    vfs.reset();
    engine.shutdown();
    state_->scenes = nullptr;
    state_->assets = nullptr;
    state_->console = nullptr;
    state_->timers = nullptr;
    state_->engine.reset();
    return exitCode;
}

}  // namespace phi::app
