#include "SettingsPanel.hpp"

#include <phi/animation/Animation.hpp>
#include <phi/render/DebugDraw.hpp>
#include <phi/render/Renderer.hpp>
#include <phi/scene/Scene.hpp>

#include <phi/render/PostProcess.hpp>
#include <phi/ui/Inspector.hpp>

#include <cmath>
#include <format>

namespace sandbox {

using namespace phi;

namespace {

constexpr f32 kWidth = 230.0f;
constexpr f32 kMargin = 12.0f;

}  // namespace

SettingsPanel::SettingsPanel() {
    registry_.registerType<LensValues>("Studio lens")
        .property("Volume active", &LensValues::enabled)
        .property("Reflection strength", &LensValues::intensity).range(0.0, 1.0)
        .property("Ray length (m)", &LensValues::distance).range(1.0, 100.0)
        .property("Focus (m)", &LensValues::focus).range(0.1, 25.0)
        .property("Focus range (m)", &LensValues::range).range(0.05, 10.0)
        .property("Blur (px)", &LensValues::blur).range(0.0, 32.0);
}

void SettingsPanel::drawLens(Engine& engine, ecs::World& world, const platform::InputState* input,
                             LensEditor& editor, const Vec3& eye, bool comparing) {
    auto* debug = engine.services().tryGet<render::DebugDraw>();
    if (!visible_ || !input || !debug) {
        editor.finish(world);
        resetInput();
        return;
    }
    const auto& renderer = engine.services().get<render::IRenderer>();
    const float width = 338.0f;
    const auto mouse = ui::fromInputState(*input);
    ui_.begin(mouse, *debug);
    const auto x = std::max(kMargin, static_cast<float>(renderer.renderExtent().width) - width - kMargin);
    ui_.panel("STUDIO LENS", {x, kMargin}, width);
    if (auto values = editor.read(world)) {
        ui_.label(comparing ? "Previewing saved lens" : editor.dirty(world) ? "Unsaved changes" : "Saved settings");
        if (ui::inspect(ui_, registry_, *values)) {
            editor.edit(world, *values, mouse.down);
        }
        if (!mouse.down) {
            editor.finish(world);
        }
        if (ui_.button("Reset lens")) {
            editor.edit(world, LensValues(render::PostProcessVolume{}));
        }
        if (ui_.button("Undo")) {
            editor.undo(world);
        }
        if (ui_.button("Redo")) {
            editor.redo(world);
        }

        const auto mixed = render::blendPostProcessVolumes(world, eye, {});
        if (const auto* label = world.tryGet<scene::Name>(editor.target())) {
            ui_.label(std::format("Volume {}  {}", editor.target().index, label->value.substr(0, 20)));
        }
        ui_.label("CAMERA MIX  /  EDITED");
        ui_.label(std::format("SSR {:.2f}  /  {:.1f} m", mixed.ssrIntensity, mixed.ssrMaxDistance));
        ui_.label(std::format("Focus {:.2f} m  +/- {:.2f} m", mixed.dofFocusDistance, mixed.dofFocusRange));
        ui_.label(std::format("Blur {:.2f} px", mixed.dofMaxBlur));
        if (!engine.config().getBool("renderer.hdr", true)) {
            ui_.label("Effects require renderer.hdr");
        } else if (engine.services().get<rhi::IDevice>().info().backend == "null") {
            ui_.label("Null device - no depth image");
        } else {
            ui_.label(std::format("SSR {}    DOF {}", mixed.ssrIntensity > 0 ? "ON" : "OFF",
                                  mixed.dofMaxBlur > 0 ? "ON" : "OFF"));
        }
    } else {
        ui_.label("Select a post-process volume");
    }
    ui_.endPanel();
    ui_.end();
}

PanelRequests SettingsPanel::draw(Engine& engine, ecs::World& world, const platform::InputState* input,
                                  const PanelControls& controls) {
    auto* debug = engine.services().tryGet<render::DebugDraw>();
    if (!visible_ || debug == nullptr || input == nullptr) {
        return {};
    }
    const auto* renderer = engine.services().tryGet<render::IRenderer>();
    const f32 left = (renderer != nullptr ? static_cast<f32>(renderer->renderExtent().width) : 1280.0f) - kWidth - kMargin;
    ui_.begin(ui::fromInputState(*input), *debug);

    ui_.panel("SUN", Vec2(left, kMargin), kWidth);
    drawSun(world);
    ui_.endPanel();

    PanelRequests requests;
    ui_.panel("SCENE", Vec2(left, 190.0f), kWidth);
    ui_.checkbox("platform moves", controls.platformMoving);
    if (ui_.checkbox("lanterns sway", lanternsSway_)) {
        world.view<animation::AnimationPlayer>().each(
            [&](animation::AnimationPlayer& player) { player.playing = lanternsSway_; });
    }
    ui_.checkbox("sparks", controls.sparks);
    ui_.checkbox("gizmos", controls.gizmos);
    bool timeChanged = ui_.slider("time scale", timeScale_, 0.05f, 2.0f);
    timeChanged |= ui_.checkbox("pause", paused_);  // both drawn every frame
    if (timeChanged) {
        engine.setTimeScale(paused_ ? 0.0 : timeScale_);
    }
    requests.throwCrate = ui_.button("throw a crate");
    requests.throwBall = ui_.button("throw a ball");
    requests.clearThrows = ui_.button("clear throws");
    ui_.endPanel();

    ui_.end();
    return requests;
}

void SettingsPanel::drawSun(ecs::World& world) {
    render::DirectionalLight* sun = nullptr;
    world.view<render::DirectionalLight>().each([&](render::DirectionalLight& light) {
        if (sun == nullptr) {
            sun = &light;
        }
    });
    if (sun == nullptr) {
        ui_.label("no sun");
        return;
    }
    // The angles come from the light itself each frame, so they stay right
    // when a scene is loaded; dragging writes them back.
    const Vec3 toward = -glm::normalize(sun->direction);
    f32 elevation = glm::degrees(std::asin(std::clamp(toward.y, -1.0f, 1.0f)));
    f32 azimuth = glm::degrees(std::atan2(toward.x, toward.z));
    if (azimuth < 0.0f) {
        azimuth += 360.0f;
    }
    bool moved = ui_.slider("height", elevation, 5.0f, 85.0f);
    moved |= ui_.slider("bearing", azimuth, 0.0f, 360.0f);
    if (moved) {
        const f32 up = glm::radians(elevation);
        const f32 around = glm::radians(azimuth);
        sun->direction = -Vec3(std::cos(up) * std::sin(around), std::sin(up), std::cos(up) * std::cos(around));
    }
    ui_.slider("strength", sun->intensity, 0.0f, 3.0f);
    f32 ambient = sun->ambient.b;
    if (ui_.slider("ambient", ambient, 0.0f, 0.6f)) {
        sun->ambient = Vec3(0.64f, 0.76f, 1.0f) * ambient;  // a cool sky tint
    }
}

}  // namespace sandbox
