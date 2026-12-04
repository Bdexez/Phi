// Level editor: opens a level file in the editor, to build a level without
// writing code, then play it.
//
//   ./level_editor --level my_level.ini
//
// A new file starts as a ground under a sun and a sky; Ctrl+S saves it (a
// star by its name means unsaved edits; closing then asks to close again).
// In the editor (F8 switches between editing and playing):
//   - Add...: cubes, spheres, planes, point and spot lights
//   - drop a .gltf / .glb on the window (or `import <file>` in the console,
//     opened with the key left of 1) to place a model; Ctrl+D duplicates,
//     Delete deletes, Ctrl+Z undoes
//   - Details: tune each instance's material, lights; add a Rotator, or a
//     Collectible the player picks up
// Playing starts from a copy of the level: the editor brings the level back
// as it was. Walk with W A S D (Z Q S D on AZERTY: keys go by position) or
// the arrows, look with the right mouse button held, Shift to run.

#include <phi/app/Application.hpp>
#include <phi/core/Log.hpp>
#include <phi/editor/Editor.hpp>
#include <phi/gameplay/Gameplay.hpp>
#include <phi/render/Components.hpp>
#include <phi/render/DebugDraw.hpp>
#include <phi/render/ModelLibrary.hpp>
#include <phi/scene/Components.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>

namespace {

using namespace phi;

/// Eye height of the player walking the level.
constexpr f32 kEyeHeight = 1.7f;

class LevelEditor final : public app::Application {
protected:
    void onConfigure(Config& config) override {
        config.setDefault("window.title", "Phi level editor");
        config.setDefault("window.width", "1600");
        config.setDefault("window.height", "900");
        config.setDefault("editor.play_snapshot", "true");
        // By key position: W A S D is Z Q S D on an AZERTY keyboard.
        config.setDefault("input.move_forward", "W, Up, LeftStickUp");
        config.setDefault("input.move_back", "S, Down, LeftStickDown");
        config.setDefault("input.move_left", "A, Left, LeftStickLeft");
        config.setDefault("input.move_right", "D, Right, LeftStickRight");
        config.setDefault("input.run", "LeftShift, RightTrigger");
        config.setDefault("input.look", "MouseRight");
    }

    Result<> onStart() override {
        if (levelFile().empty()) {
            log::info("level", "no level file: start with --level <file.ini> to save your work");
        }
        if (scene().world().entityCount() == 0) {
            buildStarterLevel();
        }
        renderer().setClearColor(Vec4(0.46f, 0.6f, 0.78f, 1.0f));
        collected_ = engine().events().subscribe<gameplay::Collected>([this](const gameplay::Collected& item) {
            score_ += item.points;
            message_ = item.remaining == 0 ? std::format("{} collected - all of them! (F8 to edit)", item.name)
                                           : std::format("{} collected, {} to go", item.name, item.remaining);
            messageTime_ = 3.0;
        });
        // Straight into the editor.
        (void)console().execute("editor");
        return {};
    }

    void onUpdate(const FrameTime& time) override {
        editor::Editor* editing = levelEditor();
        const bool playing = editing == nullptr || !editing->active();
        if (playing && !wasPlaying_) {
            // A new game: from where the camera is, looking where it looks.
            score_ = 0;
            message_.clear();
            total_ = gameplay::collectibleCount(scene().world());
            adoptCamera();
        }
        if (!playing && looking_) {
            setLooking(false);
        }
        wasPlaying_ = playing;
        if (playing) {
            walk(static_cast<f32>(time.unscaledDelta));
        }
        drawHud(playing, time.unscaledDelta);
    }

private:
    void buildStarterLevel() {
        ecs::World& world = scene().world();
        const ecs::Entity sun = scene().createEntity("Sun");
        world.emplace<render::DirectionalLight>(
            sun, render::DirectionalLight{.direction = Vec3(-0.45f, -0.8f, -0.35f),
                                          .color = Vec3(1.0f, 0.96f, 0.9f),
                                          .intensity = 1.1f,
                                          .ambient = Vec3(0.16f, 0.19f, 0.25f)});
        const ecs::Entity sky = scene().createEntity("Sky");
        world.emplace<render::SkyLight>(sky, render::SkyLight{.zenithColor = Vec3(0.10f, 0.26f, 0.58f),
                                                              .horizonColor = Vec3(0.62f, 0.74f, 0.88f),
                                                              .groundColor = Vec3(0.16f, 0.15f, 0.14f),
                                                              .intensity = 0.45f,
                                                              .reflectionIntensity = 0.85f});
        const ecs::Entity camera = scene().createEntity("Camera");
        world.emplace<render::Camera>(camera);
        auto& eye = world.get<scene::Transform>(camera);
        eye.position = Vec3(0.0f, 4.0f, 10.0f);
        eye.rotation = glm::angleAxis(-0.35f, Vec3(1.0f, 0.0f, 0.0f));
        const ecs::Entity ground = scene().createEntity("Ground");
        world.emplace<render::ModelInstance>(ground, "shape:plane");
        world.get<scene::Transform>(ground).scale = Vec3(40.0f, 1.0f, 40.0f);
        world.emplace<render::MaterialOverride>(
            ground, render::MaterialOverride{.tint = Vec3(0.45f, 0.47f, 0.42f), .metallic = 0.0f, .roughness = 0.9f});
        log::info("level", "new level: a ground, a sun and a sky (Ctrl+S saves it)");
    }

    ecs::Entity camera() const {
        ecs::Entity found;
        scene().world().view<const render::Camera>().each([&](ecs::Entity entity, const render::Camera& lens) {
            if (lens.primary || !found.valid()) {
                found = entity;
            }
        });
        return found;
    }

    void adoptCamera() {
        const ecs::Entity eye = camera();
        if (!scene().world().has<scene::Transform>(eye)) {
            return;
        }
        const Vec3 forward = scene().world().get<scene::Transform>(eye).forward();
        yaw_ = std::atan2(-forward.x, -forward.z);
        pitch_ = std::asin(std::clamp(forward.y, -1.0f, 1.0f));
    }

    void setLooking(bool looking) {
        looking_ = looking;
        if (platform::IWindow* shown = window()) {
            shown->setCursorCaptured(looking);
        }
    }

    /// First person, on the ground at eye height.
    void walk(f32 delta) {
        const platform::InputActions* bindings = actions();
        const platform::InputState* keys = input();
        const ecs::Entity eye = camera();
        if (bindings == nullptr || keys == nullptr || !scene().world().has<scene::Transform>(eye)) {
            return;
        }
        const bool look = bindings->down("look");
        if (look != looking_) {
            setLooking(look);
        }
        if (looking_) {
            const Vec2 turn = keys->mouseDelta() * 0.0025f;
            const f32 limit = std::numbers::pi_v<f32> * 0.49f;
            yaw_ -= turn.x;
            pitch_ = std::clamp(pitch_ - turn.y, -limit, limit);
        }
        auto& transform = scene().world().get<scene::Transform>(eye);
        transform.rotation =
            glm::angleAxis(yaw_, Vec3(0.0f, 1.0f, 0.0f)) * glm::angleAxis(pitch_, Vec3(1.0f, 0.0f, 0.0f));
        const Vec3 ahead(-std::sin(yaw_), 0.0f, -std::cos(yaw_));
        const Vec3 right(std::cos(yaw_), 0.0f, -std::sin(yaw_));
        Vec3 move = ahead * (bindings->value("move_forward") - bindings->value("move_back")) +
                    right * (bindings->value("move_right") - bindings->value("move_left"));
        if (const f32 length = glm::length(move); length > 1.0f) {
            move /= length;
        }
        const f32 speed = bindings->down("run") ? 9.0f : 4.5f;
        transform.position += move * speed * delta;
        // Down to eye height, gently, from wherever the editor left the camera.
        transform.position.y += (kEyeHeight - transform.position.y) * std::min(delta * 4.0f, 1.0f);
    }

    void drawHud(bool playing, f64 delta) {
        auto* debug = engine().services().tryGet<render::DebugDraw>();
        if (debug == nullptr) {
            return;
        }
        const Extent2D extent = renderer().renderExtent();
        const Vec2 bottomLeft(16.0f, static_cast<f32>(extent.height) - 28.0f);
        if (!playing) {
            std::string file = levelFile().empty() ? std::string("no level file (--level <file>)")
                                                   : levelFile().filename().string();
            if (levelEditor() != nullptr && levelEditor()->modified()) {
                file += " *";  // unsaved
            }
            debug->screenText(bottomLeft,
                              std::format("{}   F8 play   Ctrl+S save   drop a .gltf to place it", file), 14.0f,
                              Vec4(1.0f));
            return;
        }
        const Vec2 center(static_cast<f32>(extent.width) * 0.5f, static_cast<f32>(extent.height) * 0.5f);
        debug->screenRect(center - Vec2(2.0f), center + Vec2(2.0f), Vec4(1.0f, 1.0f, 1.0f, 0.8f));
        if (total_ > 0) {
            debug->screenText(Vec2(16.0f, 16.0f), std::format("COLLECTED {} / {}   SCORE {}",
                                                              total_ - gameplay::collectibleCount(scene().world()),
                                                              total_, score_),
                              18.0f, Vec4(1.0f, 0.9f, 0.4f, 1.0f));
        }
        if (messageTime_ > 0.0) {
            messageTime_ -= delta;
            const f32 width = render::DebugDraw::textWidth(message_, 20.0f);
            debug->screenText(Vec2(center.x - width * 0.5f, center.y - 80.0f), message_, 20.0f, Vec4(1.0f));
        }
        debug->screenText(bottomLeft, "playing   F8 edit (the level comes back as it was)   right mouse: look",
                          14.0f, Vec4(1.0f));
    }

    Subscription collected_;
    bool wasPlaying_ = false;
    bool looking_ = false;
    f32 yaw_ = 0.0f;
    f32 pitch_ = 0.0f;
    usize total_ = 0;
    u32 score_ = 0;
    std::string message_;
    f64 messageTime_ = 0.0;
};

}  // namespace

PHI_MAIN(LevelEditor)
