#include "Hud.hpp"

#include <phi/audio/Mixer.hpp>
#include <phi/render/DebugDraw.hpp>
#include <phi/rhi/Device.hpp>

#include <format>
#include <string_view>
#include <utility>

namespace sandbox {

using namespace phi;

void Hud::update(Engine& engine, const FrameTime& time, usize entityCount, const platform::InputActions* actions,
                 platform::IWindow* window) {
    ++frames_;
    seconds_ += time.unscaledDelta;  // frames per real second, paused or not
    if (seconds_ >= 0.5) {
        const f64 fps = frames_ / seconds_;
        if (window != nullptr) {
            window->setTitle(std::format("Phi sandbox - {:.0f} fps ({:.2f} ms)", fps, 1000.0 / fps));
        }
        f64 gpu = 0.0;
        if (const auto* device = engine.services().tryGet<rhi::IDevice>()) {
            for (const rhi::GpuTiming& timing : device->lastGpuTimings()) {
                if (timing.depth == 0) {
                    gpu = timing.milliseconds;
                }
            }
        }
        const auto* mixer = engine.services().tryGet<audio::Mixer>();
        stats_ = std::format("{:.0f} FPS  {:.2f} MS\nGPU {:.2f} MS\n{} ENTITIES  {} VOICES", fps, 1000.0 / fps, gpu,
                             entityCount, mixer != nullptr ? mixer->voiceCount() : 0);
        frames_ = 0;
        seconds_ = 0.0;
    }

    auto* debug = engine.services().tryGet<render::DebugDraw>();
    if (debug == nullptr) {
        return;
    }
    // A shadow one pixel off keeps the text readable on any background.
    const auto write = [&](const Vec2& at, std::string_view text, const Vec4& color) {
        debug->screenText(at + Vec2(1.0f), text, 12.0f, Vec4(0.0f, 0.0f, 0.0f, 0.8f));
        debug->screenText(at, text, 12.0f, color);
    };
    if (showStats_ && !stats_.empty()) {
        write(Vec2(12.0f), stats_ + (showHelp_ ? "" : "\nF1 HELP"), Vec4(1.0f, 1.0f, 0.6f, 1.0f));
    }
    if (showHelp_) {
        const bool studio = engine.config().getBool("sandbox.studio", false);
        const Vec2 origin = studio ? Vec2(324, 64) : Vec2(12, 100);
        if (studio) {
            debug->screenRect({314, 54}, {916, 694}, {0.015f, 0.02f, 0.03f, 0.87f});
        }
        write(origin, helpText(actions, studio, engine.services().tryGet<platform::InputState>()),
              Vec4(0.75f, 0.95f, 1.0f, 1.0f));
    }
}

std::string Hud::helpText(const platform::InputActions* actions, bool studio, const platform::InputState* input) {
    static constexpr std::pair<const char*, const char*> kActions[] = {
        {"move_forward", "forward"},    {"move_back", "back"},              {"move_left", "left"},
        {"move_right", "right"},        {"move_up", "up / jump"},           {"move_down", "down"},
        {"move_fast", "faster"},        {"look", "look around"},            {"select", "select"},
        {"throw_ball", "throw a ball"}, {"throw_crate", "throw a crate"},   {"walk", "walk / fly"},
        {"flashlight", "flashlight"},   {"duplicate", "duplicate"},         {"delete", "delete"},
        {"debug_view", "gizmos"},       {"save_scene", "save scene"},       {"load_scene", "load scene"},
        {"screenshot", "screenshot"},   {"profile", "log profile"},         {"reload_shaders", "reload shaders"},
        {"stats", "stats"},             {"toggle_fullscreen", "fullscreen"}, {"help", "this help"},       {"panel", "settings panel"},
        {"quit", "quit"},
    };
    static constexpr std::pair<const char*, const char*> kStudio[] = {
        {"hierarchy", "scene tree"}, {"studio_create", "create cube"}, {"lens_compare", "hold saved"},
        {"lens_undo", "undo lens"},  {"lens_redo", "redo lens"},      {"studio_play", "play / stop"},
        {"studio_pause", "pause"},    {"studio_step", "single step"},
    };
    std::string text;
    const auto append = [&](const char* action, const char* description) {
        std::string keys;
        if (actions != nullptr) {
            for (const std::string& binding : actions->bindings(action)) {
                // Bindings name key positions; show what this keyboard prints there.
                const auto key = platform::parseKey(binding);
                const std::string shown = input != nullptr && key ? input->keyLabel(*key) : binding;
                keys += (keys.empty() ? "" : ", ") + shown;
            }
        }
        text += std::format("{:<16}{}\n", description, keys.empty() ? "-" : keys);
    };
    if (studio) {
        for (const auto& [action, description] : kStudio) {
            append(action, description);
        }
    }
    for (const auto& [action, description] : kActions) {
        append(action, description);
    }
    // Not an action: the engine's own, on the key left of 1 (console.key).
    text += std::format("{:<16}{}\n", "console", "GraveAccent (r.ssao 1, slomo 0.5, help r.)");
    text += std::format("{:<16}{}\n", "level editor", "F8 (pauses; W move, E rotate, right mouse flies, Ctrl+Z)");
    return text;
}

}  // namespace sandbox
