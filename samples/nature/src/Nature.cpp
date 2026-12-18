// Nature: a valley built entirely in code, to show what the engine can draw.
//
//   ./nature                      a guided tour at the golden hour
//   ./nature --set nature.hour=6  dawn, mist in the low ground
//
// Everything is procedural: the terrain and its painted texture, grass
// tufts, flowers, reeds, pines, oaks, birches, bushes, rocks, the bark and
// leaf textures, the sky. What it exercises:
//   - Heightfield terrain with a texture baked from slope, height and water
//   - GPU instancing (render::InstancedMesh): tens of thousands of plants,
//     chunked by distance, swayed by gusts of wind on the job system
//   - alpha-masked leaf cards with alpha-tested shadows, double-sided needles
//   - cascaded sun shadows, a day / night cycle driving the sun, the moon,
//     the SkyLight, height fog (morning mist) and a scattering sky with stars
//   - Forward+ clustered point lights: a campfire and fireflies
//   - CPU particles (flames, embers, smoke) and GPU compute particles
//   - SSAO, bloom, ACES tone mapping, auto exposure, vignette
//   - a Catmull-Rom spline camera tour
//
// Controls (by key position: W A S D is Z Q S D on AZERTY): F1 lists them.

#include "Meshes.hpp"
#include "Noise.hpp"
#include "Sky.hpp"
#include "Terrain.hpp"
#include "Textures.hpp"
#include "Vegetation.hpp"

#include <phi/app/Application.hpp>
#include <phi/core/Log.hpp>
#include <phi/editor/Editor.hpp>
#include <phi/particles/Particles.hpp>
#include <phi/render/DebugDraw.hpp>
#include <phi/scene/Components.hpp>
#include <phi/scene/Spline.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <format>
#include <numbers>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using namespace phi;
using nature::smoothstep;

constexpr f32 kPi = std::numbers::pi_v<f32>;
constexpr f32 kEyeHeight = 1.7f;

/// Wind presets, cycled with the wind key.
constexpr std::array<std::pair<f32, const char*>, 3> kWinds = {
    std::pair{0.35f, "calm"}, std::pair{1.0f, "breeze"}, std::pair{2.0f, "gale"}};

class Nature final : public app::Application {
protected:
    void onConfigure(Config& config) override {
        config.setDefault("window.title", "Phi - nature");
        config.setDefault("window.width", "1600");
        config.setDefault("window.height", "900");
        // The look: soft contact shadows, glow, filmic ACES, eye adaptation.
        config.setDefault("renderer.ssao", "true");
        config.setDefault("renderer.ssao_intensity", "0.6");
        config.setDefault("renderer.ssao_radius", "0.6");
        config.setDefault("renderer.bloom_intensity", "0.05");
        config.setDefault("renderer.tonemap", "aces");
        config.setDefault("renderer.auto_exposure", "true");
        config.setDefault("renderer.vignette", "0.25");
        config.setDefault("renderer.saturation", "1.05");
        config.setDefault("renderer.shadow_distance", "120");
        config.setDefault("renderer.anisotropy", "8");
        // By key position: W A S D is Z Q S D on an AZERTY keyboard.
        config.setDefault("input.move_forward", "W, Up, LeftStickUp");
        config.setDefault("input.move_back", "S, Down, LeftStickDown");
        config.setDefault("input.move_left", "A, Left, LeftStickLeft");
        config.setDefault("input.move_right", "D, Right, LeftStickRight");
        config.setDefault("input.move_up", "Space, E, GamepadRightBumper");
        config.setDefault("input.move_down", "LeftControl, Q, GamepadLeftBumper");
        config.setDefault("input.move_fast", "LeftShift, RightTrigger");
        config.setDefault("input.look", "MouseRight");
        config.setDefault("input.look_up", "RightStickUp");
        config.setDefault("input.look_down", "RightStickDown");
        config.setDefault("input.look_left", "RightStickLeft");
        config.setDefault("input.look_right", "RightStickRight");
        config.setDefault("input.tour", "C, GamepadY");
        config.setDefault("input.walk", "G, GamepadB");
        config.setDefault("input.time_lapse", "T, GamepadX");
        config.setDefault("input.later", "PageUp, GamepadDpadRight");
        config.setDefault("input.earlier", "PageDown, GamepadDpadLeft");
        config.setDefault("input.dawn", "1");
        config.setDefault("input.noon", "2");
        config.setDefault("input.sunset", "3");
        config.setDefault("input.night", "4");
        config.setDefault("input.wind", "V");
        config.setDefault("input.hud", "H");
        config.setDefault("input.help", "F1");
        config.setDefault("input.screenshot", "F2");
        config.setDefault("input.quit", "Escape, GamepadBack");
        config.setDefault("nature.hour", "17.6");
        config.setDefault("nature.grass_density", "1.0");
        config.setDefault("nature.grass_distance", "70");
        config.setDefault("nature.tour_start", "0");
    }

    Result<> onStart() override {
        const Config& config = engine().config();
        hour_ = static_cast<f32>(config.getFloat("nature.hour", 17.6));
        grassDistance_ = static_cast<f32>(config.getFloat("nature.grass_distance", 70.0));
        tourDistance_ = static_cast<f32>(config.getFloat("nature.tour_start", 0.0));
        if (!engine().services().has<render::IRenderer>()) {
            log::warn("nature", "no renderer module loaded: nothing to show");
            return {};
        }
        auto sky = std::make_unique<nature::SkyFeature>();
        sky_ = sky.get();
        if (const auto added = renderer().addFeature(std::move(sky)); !added) {
            return added;
        }
        renderer().setClearColor(Vec4(0.0f, 0.0f, 0.0f, 1.0f));

        buildTour();
        buildLandscape();
        nature::VegetationSettings settings;
        settings.grassDensity = static_cast<f32>(config.getFloat("nature.grass_density", 1.0));
        settings.keepClear = [this](const Vec2& p) { return tourClearance(p) < 5.0f; };
        vegetation_.build(valley_, renderer(), scene(), engine().services().get<JobSystem>(), settings);
        buildCampfire();
        buildFireflies();
        buildCamera();
        registerCommands();
        applyLighting();
        log::info("nature", "valley ready: {} entities", scene().world().entityCount());
        return {};
    }

    void onUpdate(const FrameTime& time) override {
        const f32 delta = static_cast<f32>(time.unscaledDelta);
        seconds_ += static_cast<f32>(time.delta);
        handleKeys(delta);
        if (hourSpeed_ != 0.0f) {
            hour_ = std::fmod(hour_ + hourSpeed_ * delta + 24.0f, 24.0f);
        }
        wind_ += (kWinds[windIndex_].first - wind_) * std::min(delta * 0.8f, 1.0f);

        if (!engine().services().has<render::IRenderer>()) {
            return;
        }
        const bool editing = levelEditor() != nullptr && levelEditor()->active();
        if (!editing) {
            moveCamera(delta);
        }
        applyLighting();
        const Vec3 eye = scene().world().get<scene::Transform>(camera_).position;
        vegetation_.update(scene().world(), eye, seconds_, wind_, grassDistance_, engine().services().get<JobSystem>());
        animateCampfire();
        animateFireflies();
        animateWater();
        drawHud(time);
    }

private:
    // --- Building -----------------------------------------------------------------

    /// A closed loop round the lake and the clearing, a few meters up.
    void buildTour() {
        const std::array<Vec2, 10> stops = {Vec2(-40.0f, 32.0f), Vec2(-12.0f, 36.0f), Vec2(10.0f, 24.0f),
                                            Vec2(24.0f, 8.0f),   Vec2(50.0f, -2.0f),  Vec2(54.0f, -32.0f),
                                            Vec2(30.0f, -48.0f), Vec2(2.0f, -38.0f),  Vec2(-12.0f, -12.0f),
                                            Vec2(-36.0f, 2.0f)};
        for (const Vec2& stop : stops) {
            const f32 ground = std::max(valley_.height(stop.x, stop.y), valley_.waterLevel());
            tour_.points.push_back(Vec3(stop.x, ground + 3.5f, stop.y));
        }
        tour_.closed = true;
        tour_.rebuildLengthTable(32);
        for (u32 i = 0; i < 240; ++i) {
            const Vec3 at = tour_.sampleAtDistance(tour_.length() * static_cast<f32>(i) / 240.0f);
            tourLine_.emplace_back(at.x, at.z);
        }
    }

    [[nodiscard]] f32 tourClearance(const Vec2& p) const {
        f32 nearest = 1e9f;
        for (const Vec2& point : tourLine_) {
            nearest = std::min(nearest, glm::length(point - p));
        }
        return nearest;
    }

    void buildLandscape() {
        ecs::World& world = scene().world();
        JobSystem& jobs = engine().services().get<JobSystem>();

        const ecs::Entity terrain = scene().createEntity("Terrain");
        // One texture painted over the whole terrain, 12 cm a texel.
        render::MaterialDesc soil;
        soil.albedo = renderer().createTexture(valley_.bakeAlbedo(2048, jobs));
        soil.normalMap = renderer().createTexture(valley_.bakeNormals(2048, jobs), render::TextureColorSpace::Linear);
        soil.normalStrength = 0.6f;
        soil.roughness = 0.92f;
        soil.specular = 0.3f;
        const render::MaterialHandle ground = renderer().createMaterial(soil);
        world.emplace<render::MeshRenderer>(terrain, renderer().createMesh(valley_.field().buildMesh(1.0f)), ground);

        // The lake: a sheet of glassy, rippled water drifting slowly.
        const f32 size = 2.0f * (valley_.lakeMaxRadius() + 8.0f);
        render::MaterialDesc water;
        water.baseColor = Vec4(0.02f, 0.06f, 0.06f, 0.78f);
        water.normalMap = renderer().createTexture(nature::makeWaterNormal(), render::TextureColorSpace::Linear);
        water.normalStrength = 0.35f;
        water.roughness = 0.04f;
        water.specular = 0.5f;
        water.transparent = true;
        lake_ = scene().createEntity("Lake");
        world.get<scene::Transform>(lake_).position =
            Vec3(valley_.lakeCenter().x, valley_.waterLevel(), valley_.lakeCenter().y);
        world.emplace<render::MeshRenderer>(
            lake_, renderer().createMesh(assets::makePlane(size, size / 6.0f)),
            renderer().createMaterial(water));

        sun_ = scene().createEntity("Sun");
        world.emplace<render::DirectionalLight>(sun_);
        atmosphere_ = scene().createEntity("Atmosphere");
        world.emplace<render::SkyLight>(atmosphere_);
        world.emplace<render::ExponentialHeightFog>(atmosphere_);
    }

    /// A plain material giving off light of its own (HDR: above 1 blooms).
    render::MaterialHandle glowing(const Vec3& color, f32 roughness, const Vec3& emissive) {
        render::MaterialDesc desc;
        desc.baseColor = Vec4(color, 1.0f);
        desc.roughness = roughness;
        desc.emissive = emissive;
        return renderer().createMaterial(desc);
    }

    void buildCampfire() {
        ecs::World& world = scene().world();
        const Vec3 center = valley_.clearing();
        campfire_ = center;

        // A ring of stones.
        nature::Random random(77u);
        for (u32 i = 0; i < 11; ++i) {
            const f32 angle = 2.0f * kPi * static_cast<f32>(i) / 11.0f;
            const ecs::Entity stone = scene().createEntity("Fire stone");
            auto& transform = world.get<scene::Transform>(stone);
            transform.position = center + Vec3(std::cos(angle) * 0.75f, -0.02f, std::sin(angle) * 0.75f);
            transform.rotation = glm::angleAxis(random.range(0.0f, 2.0f * kPi), Vec3(0.0f, 1.0f, 0.0f));
            transform.scale = Vec3(random.range(0.28f, 0.38f));
            world.emplace<render::MeshRenderer>(stone, vegetation_.rockMesh(i), vegetation_.rockMaterial());
        }
        // Logs leaning together over a bed of glowing embers.
        const render::MeshHandle stick = renderer().createMesh(nature::makeLog(1.1f, 0.06f));
        const render::MaterialHandle charred =
            glowing(Vec3(0.04f, 0.03f, 0.025f), 0.95f, Vec3(0.25f, 0.05f, 0.0f));
        for (u32 i = 0; i < 6; ++i) {
            const f32 angle = 2.0f * kPi * static_cast<f32>(i) / 6.0f + 0.3f;
            const ecs::Entity log = scene().createEntity("Firewood");
            auto& transform = world.get<scene::Transform>(log);
            const Vec3 out(std::cos(angle), 0.0f, std::sin(angle));
            transform.position = center + out * 0.22f + Vec3(0.0f, 0.3f, 0.0f);
            // Along -out, raised 55 degrees: the tops meet over the middle.
            transform.rotation = glm::angleAxis(-angle + kPi, Vec3(0.0f, 1.0f, 0.0f)) *
                                 glm::angleAxis(glm::radians(55.0f), Vec3(0.0f, 0.0f, 1.0f));
            world.emplace<render::MeshRenderer>(log, stick, charred);
        }
        const ecs::Entity embers = scene().createEntity("Embers");
        world.get<scene::Transform>(embers).position = center + Vec3(0.0f, 0.02f, 0.0f);
        world.get<scene::Transform>(embers).scale = Vec3(0.9f, 0.12f, 0.9f);
        world.emplace<render::MeshRenderer>(
            embers, renderer().createMesh(assets::makeSphere(0.5f, 16, 8)),
            glowing(Vec3(0.05f, 0.02f, 0.01f), 1.0f, Vec3(4.0f, 0.9f, 0.12f)));
        // Logs to sit on.
        const render::MeshHandle seat = renderer().createMesh(nature::makeLog(2.4f, 0.24f));
        for (u32 i = 0; i < 3; ++i) {
            const f32 angle = 2.0f * kPi * static_cast<f32>(i) / 3.0f + 0.9f;
            const ecs::Entity log = scene().createEntity("Seat log");
            auto& transform = world.get<scene::Transform>(log);
            const Vec3 at = center + Vec3(std::cos(angle), 0.0f, std::sin(angle)) * 2.7f;
            transform.position = Vec3(at.x, valley_.height(at.x, at.z) + 0.18f, at.z);
            transform.rotation = glm::angleAxis(-angle + kPi * 0.5f, Vec3(0.0f, 1.0f, 0.0f));
            world.emplace<render::MeshRenderer>(log, seat, vegetation_.barkMaterial());
        }

        // Flames, embers flying up, smoke drifting downwind.
        const ecs::Entity flames = scene().createEntity("Flames");
        world.get<scene::Transform>(flames).position = center + Vec3(0.0f, 0.12f, 0.0f);
        particles::ParticleEmitter fire;
        fire.rate = 110.0f;
        fire.lifetime = 0.75f;
        fire.lifetimeVariance = 0.4f;
        fire.spread = glm::radians(16.0f);
        fire.speed = 1.2f;
        fire.emitRadius = 0.2f;
        fire.gravity = Vec3(0.0f, 1.6f, 0.0f);  // hot air rises
        fire.drag = 1.3f;
        fire.startColor = Vec4(4.0f, 1.5f, 0.3f, 1.0f);
        fire.endColor = Vec4(1.2f, 0.12f, 0.02f, 0.0f);
        fire.startSize = 0.38f;
        fire.endSize = 0.08f;
        fire.seed = 11u;
        world.emplace<particles::ParticleEmitter>(flames, std::move(fire));

        const ecs::Entity sparks = scene().createEntity("Sparks");
        world.get<scene::Transform>(sparks).position = center + Vec3(0.0f, 0.3f, 0.0f);
        particles::ParticleEmitter spark;
        spark.rate = 14.0f;
        spark.lifetime = 1.8f;
        spark.lifetimeVariance = 0.5f;
        spark.spread = glm::radians(28.0f);
        spark.speed = 1.8f;
        spark.speedVariance = 0.5f;
        spark.emitRadius = 0.15f;
        spark.gravity = Vec3(0.2f, 0.5f, 0.05f);
        spark.drag = 0.7f;
        spark.startColor = Vec4(6.0f, 2.2f, 0.4f, 1.0f);
        spark.endColor = Vec4(2.0f, 0.3f, 0.0f, 0.0f);
        spark.startSize = 0.035f;
        spark.endSize = 0.015f;
        spark.seed = 13u;
        world.emplace<particles::ParticleEmitter>(sparks, std::move(spark));

        smoke_ = scene().createEntity("Smoke");
        world.get<scene::Transform>(smoke_).position = center + Vec3(0.0f, 1.0f, 0.0f);
        particles::ParticleEmitter puff;
        puff.rate = 9.0f;
        puff.lifetime = 5.0f;
        puff.lifetimeVariance = 0.3f;
        puff.spread = glm::radians(10.0f);
        puff.speed = 0.7f;
        puff.emitRadius = 0.15f;
        puff.gravity = Vec3(0.3f, 0.25f, 0.1f);
        puff.drag = 0.35f;
        puff.startColor = Vec4(0.22f, 0.21f, 0.2f, 0.32f);
        puff.endColor = Vec4(0.45f, 0.45f, 0.47f, 0.0f);
        puff.startSize = 0.4f;
        puff.endSize = 2.6f;
        puff.additive = false;
        puff.seed = 17u;
        world.emplace<particles::ParticleEmitter>(smoke_, std::move(puff));

        fireLight_ = scene().createEntity("Firelight");
        world.get<scene::Transform>(fireLight_).position = center + Vec3(0.0f, 0.7f, 0.0f);
        world.emplace<render::PointLight>(
            fireLight_, render::PointLight{.color = Vec3(1.0f, 0.5f, 0.18f), .intensity = 9.0f, .range = 15.0f});
    }

    void buildFireflies() {
        ecs::World& world = scene().world();
        const render::MeshHandle dot = renderer().createMesh(assets::makeSphere(0.5f, 8, 4));
        const render::MaterialHandle glow = glowing(Vec3(0.0f), 0.5f, Vec3(5.0f, 8.0f, 1.2f));
        // Each gets a home: on the shore, or in the meadow round the fire.
        nature::Random random(99u);
        const Vec2 lake = valley_.lakeCenter();
        for (u32 i = 0; i < 40; ++i) {
            const f32 angle = random.range(0.0f, 2.0f * kPi);
            const Vec2 way(std::cos(angle), std::sin(angle));
            const Vec2 home = i % 2 == 0
                                  ? lake + way * (valley_.lakeRadius(angle) + random.range(-2.0f, 4.0f))
                                  : Vec2(campfire_.x, campfire_.z) + way * random.range(4.0f, 16.0f);
            const ecs::Entity fly = scene().createEntity("Firefly");
            world.get<scene::Transform>(fly).scale = Vec3(0.05f);
            world.emplace<render::MeshRenderer>(fly, dot, glow);
            world.emplace<render::PointLight>(
                fly, render::PointLight{.color = Vec3(0.7f, 1.0f, 0.25f), .intensity = 0.0f, .range = 1.3f});
            fireflies_.push_back({fly, home, random.range(0.0f, 100.0f)});
        }
        // Thousands more, simulated on the GPU, over the meadow and the shore.
        swarm_ = scene().createEntity("Firefly swarm");
        world.get<scene::Transform>(swarm_).position =
            Vec3((campfire_.x + lake.x) * 0.5f, std::max(campfire_.y, valley_.waterLevel()) + 1.0f,
                 (campfire_.z + lake.y) * 0.5f);
        world.emplace<render::GpuParticleEmitter>(
            swarm_, render::GpuParticleEmitter{.count = 2500,
                                               .spawnExtents = Vec3(30.0f, 1.2f, 30.0f),
                                               .initialVelocity = Vec3(0.0f),
                                               .velocitySpread = 0.3f,
                                               .gravity = Vec3(0.0f, 0.05f, 0.0f),
                                               .drag = 0.4f,
                                               .turbulence = 0.7f,
                                               .minLifetime = 3.0f,
                                               .maxLifetime = 7.0f,
                                               .startSize = 0.05f,
                                               .endSize = 0.02f,
                                               .startColor = Vec4(2.0f, 3.2f, 0.5f, 1.0f),
                                               .endColor = Vec4(0.4f, 0.9f, 0.1f, 0.0f),
                                               .additive = true,
                                               .active = false});
        // By day, pollen and dust motes drifting in the light over the clearing.
        pollen_ = scene().createEntity("Pollen");
        world.get<scene::Transform>(pollen_).position = campfire_ + Vec3(8.0f, 2.0f, -4.0f);
        world.emplace<render::GpuParticleEmitter>(
            pollen_, render::GpuParticleEmitter{.count = 800,
                                                .spawnExtents = Vec3(22.0f, 2.0f, 22.0f),
                                                .initialVelocity = Vec3(0.15f, 0.0f, 0.05f),
                                                .velocitySpread = 0.15f,
                                                .gravity = Vec3(0.0f, -0.01f, 0.0f),
                                                .drag = 0.2f,
                                                .turbulence = 0.4f,
                                                .minLifetime = 6.0f,
                                                .maxLifetime = 12.0f,
                                                .startSize = 0.012f,
                                                .endSize = 0.01f,
                                                .startColor = Vec4(0.35f, 0.32f, 0.22f, 1.0f),
                                                .endColor = Vec4(0.35f, 0.32f, 0.22f, 0.0f),
                                                .additive = true,
                                                .active = true});
    }

    void buildCamera() {
        camera_ = scene().createEntity("Camera");
        scene().world().emplace<render::Camera>(camera_, render::Camera{.farPlane = 700.0f});
        followTour(0.0f, true);
    }

    void registerCommands() {
        console().registerCommand("time", "Time of day in hours: 'time 6.5' (dawn), 'time 21'",
                                  [this](std::span<const std::string_view> args) { return setTime(args); });
    }

    std::string setTime(std::span<const std::string_view> args) {
        if (args.empty()) {
            return std::format("time = {:.2f}", hour_);
        }
        f32 value = 0.0f;
        const std::string_view text = args[0];
        const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
        if (error != std::errc{} || end != text.data() + text.size() || value < 0.0f || value >= 24.0f) {
            return "time: expected an hour in [0, 24)";
        }
        hour_ = value;
        return std::format("time = {:.2f}", hour_);
    }

    // --- Each frame --------------------------------------------------------------

    void handleKeys(f32 delta) {
        const platform::InputActions* controls = actions();
        if (controls == nullptr) {
            return;
        }
        if (controls->pressed("quit")) {
            engine().requestExit();
        }
        if (controls->pressed("tour")) {
            mode_ = mode_ == Mode::Tour ? Mode::Fly : Mode::Tour;
            if (mode_ == Mode::Tour) {
                // Rejoin the loop where it passes closest.
                const Vec3 eye = scene().world().get<scene::Transform>(camera_).position;
                tourDistance_ = tour_.findClosestDistance(eye, 128);
            }
        }
        if (controls->pressed("walk")) {
            mode_ = mode_ == Mode::Walk ? Mode::Fly : Mode::Walk;
            adoptFacing();
        }
        if (controls->pressed("time_lapse")) {
            hourSpeed_ = hourSpeed_ == 0.0f ? 0.25f : 0.0f;  // an hour every four seconds
        }
        if (controls->down("later")) {
            hour_ = std::fmod(hour_ + delta * 2.0f, 24.0f);
        }
        if (controls->down("earlier")) {
            hour_ = std::fmod(hour_ - delta * 2.0f + 24.0f, 24.0f);
        }
        for (const auto& [action, hour] : {std::pair{"dawn", 6.2f}, std::pair{"noon", 12.5f},
                                           std::pair{"sunset", 17.8f}, std::pair{"night", 22.5f}}) {
            if (controls->pressed(action)) {
                hour_ = hour;
            }
        }
        if (controls->pressed("wind")) {
            windIndex_ = (windIndex_ + 1) % kWinds.size();
        }
        if (controls->pressed("hud")) {
            showHud_ = !showHud_;
        }
        if (controls->pressed("help")) {
            showHelp_ = !showHelp_;
        }
        if (controls->pressed("screenshot") && engine().services().has<render::IRenderer>()) {
            renderer().requestScreenshot(std::format("nature_{:02}h{:02}.png", static_cast<i32>(hour_),
                                                     static_cast<i32>(std::fmod(hour_, 1.0f) * 60.0f)));
        }
    }

    void adoptFacing() {
        const Vec3 forward = scene().world().get<scene::Transform>(camera_).forward();
        yaw_ = std::atan2(-forward.x, -forward.z);
        pitch_ = std::asin(std::clamp(forward.y, -1.0f, 1.0f));
    }

    void applyRotation() {
        scene().world().get<scene::Transform>(camera_).rotation =
            glm::angleAxis(yaw_, Vec3(0.0f, 1.0f, 0.0f)) * glm::angleAxis(pitch_, Vec3(1.0f, 0.0f, 0.0f));
    }

    void moveCamera(f32 delta) {
        const platform::InputActions* controls = actions();
        const platform::InputState* keys = input();
        const auto value = [&](const char* action) { return controls != nullptr ? controls->value(action) : 0.0f; };
        const Vec3 move(value("move_right") - value("move_left"), value("move_up") - value("move_down"),
                        value("move_forward") - value("move_back"));
        const bool looking = controls != nullptr && controls->down("look");
        if (mode_ == Mode::Tour && (glm::length(move) > 0.1f || looking)) {
            mode_ = Mode::Fly;  // taking the controls ends the tour
            adoptFacing();
        }
        if (mode_ == Mode::Tour) {
            followTour(delta, false);
            return;
        }

        if (looking != looking_) {
            looking_ = looking;
            if (platform::IWindow* shown = window()) {
                shown->setCursorCaptured(looking);
            }
        }
        Vec2 turn = looking_ && keys != nullptr ? keys->mouseDelta() * 0.0025f : Vec2(0.0f);
        turn += Vec2(value("look_right") - value("look_left"), value("look_down") - value("look_up")) * (2.0f * delta);
        yaw_ -= turn.x;
        pitch_ = std::clamp(pitch_ - turn.y, -kPi * 0.49f, kPi * 0.49f);
        applyRotation();

        auto& transform = scene().world().get<scene::Transform>(camera_);
        const Vec3 ahead(-std::sin(yaw_), 0.0f, -std::cos(yaw_));
        const Vec3 right(std::cos(yaw_), 0.0f, -std::sin(yaw_));
        const f32 fast = value("move_fast");
        if (mode_ == Mode::Walk) {
            Vec3 step = ahead * move.z + right * move.x;
            if (const f32 length = glm::length(step); length > 1.0f) {
                step /= length;
            }
            transform.position += step * glm::mix(3.0f, 7.0f, fast) * delta;
            const f32 ground = std::max(valley_.height(transform.position.x, transform.position.z),
                                        valley_.waterLevel() - 0.6f);
            transform.position.y += (ground + kEyeHeight - transform.position.y) * std::min(delta * 10.0f, 1.0f);
        } else {
            Vec3 step = transform.forward() * move.z + transform.right() * move.x + Vec3(0.0f, move.y, 0.0f);
            if (const f32 length = glm::length(step); length > 1.0f) {
                step /= length;
            }
            transform.position += step * glm::mix(8.0f, 30.0f, fast) * delta;
            const f32 floor = std::max(valley_.height(transform.position.x, transform.position.z),
                                       valley_.waterLevel()) + 0.4f;
            transform.position.y = std::max(transform.position.y, floor);
        }
        const f32 limit = valley_.extent() - 2.0f;
        transform.position.x = std::clamp(transform.position.x, -limit, limit);
        transform.position.z = std::clamp(transform.position.z, -limit, limit);
    }

    /// Glides along the tour, looking ahead and a little toward the middle
    /// of the valley.
    void followTour(f32 delta, bool snap) {
        constexpr f32 kSpeed = 3.2f;
        tourDistance_ = std::fmod(tourDistance_ + kSpeed * delta, tour_.length());
        Vec3 position = tour_.sampleAtDistance(tourDistance_);
        const f32 ground = std::max(valley_.height(position.x, position.z), valley_.waterLevel());
        position.y = std::max(position.y, ground + 2.2f);
        const Vec3 ahead = tour_.sampleAtDistance(std::fmod(tourDistance_ + 14.0f, tour_.length()));
        const Vec3 middle((campfire_.x + valley_.lakeCenter().x) * 0.5f, campfire_.y + 1.0f,
                          (campfire_.z + valley_.lakeCenter().y) * 0.5f);
        Vec3 look = glm::normalize(glm::mix(ahead, middle, 0.45f) - position);
        look.y -= 0.08f;
        look = glm::normalize(look);
        const f32 yaw = std::atan2(-look.x, -look.z);
        const f32 pitch = std::asin(std::clamp(look.y, -1.0f, 1.0f));
        if (snap) {
            yaw_ = yaw;
            pitch_ = pitch;
        } else {
            const f32 blend = 1.0f - std::exp(-delta * 1.5f);
            f32 turn = yaw - yaw_;
            turn = std::remainder(turn, 2.0f * kPi);
            yaw_ += turn * blend;
            pitch_ += (pitch - pitch_) * blend;
        }
        scene().world().get<scene::Transform>(camera_).position = position;
        applyRotation();
    }

    void applyLighting() {
        const nature::Lighting lit = nature::lightingAt(hour_);
        night_ = lit.night;
        ecs::World& world = scene().world();
        world.get<render::DirectionalLight>(sun_) = lit.light;
        world.get<render::SkyLight>(atmosphere_) = lit.skyLight;
        world.get<render::ExponentialHeightFog>(atmosphere_) = lit.fog;
        if (sky_ != nullptr) {
            sky_->constants = lit.sky;
            sky_->constants.params = Vec4(seconds_, 0.0f, 0.0f, 0.0f);
        }
        world.get<render::GpuParticleEmitter>(swarm_).active = night_ > 0.35f;
        world.get<render::GpuParticleEmitter>(pollen_).active = night_ < 0.2f;
    }

    void animateCampfire() {
        ecs::World& world = scene().world();
        // Flicker: a slow wander and a fast shiver, and the light dances.
        const f32 slow = nature::valueNoise(seconds_ * 2.0f, 0.0f, 31u);
        const f32 fast = nature::valueNoise(seconds_ * 11.0f, 5.0f, 37u);
        world.get<render::PointLight>(fireLight_).intensity = 9.0f * (0.85f + 0.12f * slow + 0.08f * fast);
        world.get<scene::Transform>(fireLight_).position =
            campfire_ + Vec3(0.06f * fast, 0.7f + 0.05f * slow, 0.06f * slow);
        // The smoke leans with the wind.
        if (auto* puff = world.tryGet<particles::ParticleEmitter>(smoke_)) {
            puff->gravity = Vec3(0.25f, 0.2f, 0.09f) * (0.5f + wind_) + Vec3(0.0f, 0.15f, 0.0f);
        }
    }

    void animateFireflies() {
        ecs::World& world = scene().world();
        const f32 glow = smoothstep(0.3f, 0.8f, night_);
        for (const Firefly& fly : fireflies_) {
            const f32 t = seconds_ * 0.25f + fly.phase;
            const Vec2 wander(nature::fbm(t, fly.phase, 51u, 2), nature::fbm(fly.phase, t, 53u, 2));
            const Vec2 at = fly.home + wander * 6.0f;
            const f32 ground = std::max(valley_.height(at.x, at.y), valley_.waterLevel());
            auto& transform = world.get<scene::Transform>(fly.entity);
            transform.position = Vec3(at.x, ground + 0.8f + 0.6f * nature::valueNoise(t * 2.0f, fly.phase, 55u), at.y);
            // Each blinks on its own rhythm.
            const f32 blink = smoothstep(0.1f, 0.6f, std::sin(seconds_ * 1.7f + fly.phase * 3.0f) * 0.5f + 0.5f);
            world.get<render::PointLight>(fly.entity).intensity = 0.35f * glow * blink;
            world.get<render::MeshRenderer>(fly.entity).visible = glow * blink > 0.05f;
        }
    }

    void animateWater() {
        // Sliding the rippled sheet makes the reflections move.
        auto& transform = scene().world().get<scene::Transform>(lake_);
        const Vec2 lake = valley_.lakeCenter();
        transform.position = Vec3(lake.x + 1.5f * std::sin(seconds_ * 0.05f), valley_.waterLevel(),
                                  lake.y + 1.5f * std::cos(seconds_ * 0.037f));
    }

    void drawHud(const FrameTime& time) {
        ++frames_;
        fpsSeconds_ += time.unscaledDelta;
        if (fpsSeconds_ >= 0.5) {
            fps_ = static_cast<f32>(static_cast<f64>(frames_) / fpsSeconds_);
            frames_ = 0;
            fpsSeconds_ = 0.0;
            if (const auto* device = engine().services().tryGet<rhi::IDevice>()) {
                stats_ = device->lastFrameStats();
                gpuMs_ = 0.0;
                for (const rhi::GpuTiming& timing : device->lastGpuTimings()) {
                    gpuMs_ += timing.depth == 0 ? timing.milliseconds : 0.0;
                }
            }
        }
        auto* debug = engine().services().tryGet<render::DebugDraw>();
        if (debug == nullptr || !showHud_) {
            return;
        }
        const auto write = [&](const Vec2& at, std::string_view text, f32 size, const Vec4& color) {
            debug->screenText(at + Vec2(1.5f), text, size, Vec4(0.0f, 0.0f, 0.0f, 0.75f));
            debug->screenText(at, text, size, color);
        };
        const i32 hours = static_cast<i32>(hour_);
        const i32 minutes = static_cast<i32>(std::fmod(hour_, 1.0f) * 60.0f);
        const char* moment = hour_ < 5.0f || hour_ >= 21.0f ? "night"
                             : hour_ < 8.0f                 ? "dawn"
                             : hour_ < 16.5f                ? "day"
                             : hour_ < 19.5f                ? "golden hour"
                                                            : "dusk";
        const char* modeName = mode_ == Mode::Tour ? "tour" : mode_ == Mode::Walk ? "walking" : "flying";
        const char* lapse = hourSpeed_ != 0.0f ? "  (time-lapse)" : "";
        write(Vec2(18.0f, 16.0f), std::format("{:02}:{:02}  {}{}", hours, minutes, moment, lapse), 22.0f,
              Vec4(1.0f, 0.92f, 0.7f, 1.0f));
        const nature::VegetationCounts& counts = vegetation_.counts();
        write(Vec2(18.0f, 46.0f),
              std::format("{:.0f} FPS   GPU {:.1f} MS   {} DRAWS   {:.1f}M TRIANGLES   {} INSTANCES\n"
                          "{} GRASS TUFTS  {} FLOWERS  {} REEDS  {} TREES  {} BUSHES  {} ROCKS\n"
                          "WIND: {}   CAMERA: {}",
                          fps_, gpuMs_, stats_.drawCalls, static_cast<f64>(stats_.triangles) / 1e6, stats_.instances,
                          counts.grass, counts.flowers, counts.reeds, counts.trees, counts.bushes, counts.rocks,
                          kWinds[windIndex_].second, modeName),
              12.0f, Vec4(0.85f, 0.95f, 1.0f, 1.0f));
        const Extent2D extent = renderer().renderExtent();
        if (showHelp_) {
            write(Vec2(18.0f, 110.0f), helpText(), 13.0f, Vec4(0.85f, 1.0f, 0.85f, 1.0f));
        } else {
            write(Vec2(18.0f, static_cast<f32>(extent.height) - 30.0f),
                  std::format("{} help   {} tour   {} time-lapse   {}-{} dawn/noon/sunset/night   {} wind",
                              keysOf("help"), keysOf("tour"), keysOf("time_lapse"), keysOf("dawn"), keysOf("night"),
                              keysOf("wind")),
                  13.0f, Vec4(1.0f, 1.0f, 1.0f, 0.85f));
        }
    }

    /// What the keyboard prints on the keys bound to an action.
    [[nodiscard]] std::string keysOf(std::string_view action) {
        const platform::InputActions* controls = actions();
        const platform::InputState* keys = input();
        if (controls == nullptr) {
            return "-";
        }
        std::string shown;
        for (const std::string& binding : controls->bindings(action)) {
            const auto key = platform::parseKey(binding);
            if (!key) {
                continue;  // mouse buttons and gamepads: keyboard keys only here
            }
            shown += (shown.empty() ? "" : "/") + (keys != nullptr ? keys->keyLabel(*key) : binding);
        }
        if (shown.empty()) {
            const auto& bindings = controls->bindings(action);
            return bindings.empty() ? std::string("-") : bindings.front();
        }
        return shown;
    }

    [[nodiscard]] std::string helpText() {
        static constexpr std::pair<const char*, const char*> kHelp[] = {
            {"move_forward", "forward"}, {"move_back", "back"},          {"move_left", "left"},
            {"move_right", "right"},     {"move_up", "up"},              {"move_down", "down"},
            {"move_fast", "faster"},     {"look", "look around"},        {"tour", "guided tour"},
            {"walk", "walk / fly"},      {"time_lapse", "time-lapse"},   {"later", "later"},
            {"earlier", "earlier"},      {"dawn", "dawn"},               {"noon", "noon"},
            {"sunset", "sunset"},        {"night", "night"},             {"wind", "wind"},
            {"hud", "hide this"},        {"screenshot", "screenshot"},   {"help", "help"},
            {"quit", "quit"},
        };
        std::string text;
        for (const auto& [action, description] : kHelp) {
            text += std::format("{:<14}{}\n", description, keysOf(action));
        }
        text += std::format("{:<14}{}\n", "console", "key left of 1: time 6.5, r.ssao 0, stat");
        return text;
    }

    enum class Mode { Tour, Fly, Walk };
    struct Firefly {
        ecs::Entity entity;
        Vec2 home{0.0f};
        f32 phase = 0.0f;
    };

    nature::Valley valley_;
    nature::Vegetation vegetation_;
    nature::SkyFeature* sky_ = nullptr;  ///< Owned by the renderer.
    scene::Spline tour_;
    std::vector<Vec2> tourLine_;
    f32 tourDistance_ = 0.0f;

    ecs::Entity camera_;
    ecs::Entity sun_;
    ecs::Entity atmosphere_;
    ecs::Entity lake_;
    ecs::Entity fireLight_;
    ecs::Entity smoke_;
    ecs::Entity swarm_;
    ecs::Entity pollen_;
    Vec3 campfire_{0.0f};
    std::vector<Firefly> fireflies_;

    Mode mode_ = Mode::Tour;
    bool looking_ = false;
    f32 yaw_ = 0.0f;
    f32 pitch_ = 0.0f;
    f32 hour_ = 17.6f;
    f32 hourSpeed_ = 0.0f;
    f32 night_ = 0.0f;
    f32 seconds_ = 0.0f;
    usize windIndex_ = 1;
    f32 wind_ = 1.0f;
    f32 grassDistance_ = 70.0f;

    bool showHud_ = true;
    bool showHelp_ = false;
    u32 frames_ = 0;
    f64 fpsSeconds_ = 0.0;
    f32 fps_ = 0.0f;
    f64 gpuMs_ = 0.0;
    rhi::FrameStats stats_;
};

}  // namespace

PHI_MAIN(Nature)
