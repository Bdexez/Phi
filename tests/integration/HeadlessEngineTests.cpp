// End-to-end tests: the real engine loop with real modules, selected by name
// exactly like an application would. The window and RHI backends are the
// "null" ones, so these run anywhere; the last test repeats the exercise on a
// real GPU when one is available.

#include <phi/assets/AssetManager.hpp>
#include <phi/assets/Audio.hpp>
#include <phi/audio/Mixer.hpp>
#include <phi/assets/Image.hpp>
#include <phi/core/Console.hpp>
#include <phi/core/Engine.hpp>
#include <phi/core/FileSystem.hpp>
#include <phi/core/Log.hpp>
#include <phi/platform/Events.hpp>
#include <phi/platform/Input.hpp>
#include <phi/platform/Window.hpp>
#include <phi/render/DebugDraw.hpp>
#include <phi/render/RenderGraph.hpp>
#include <phi/render/Model.hpp>
#include <phi/render/ModelLibrary.hpp>
#include <phi/core/JobSystem.hpp>
#include <phi/particles/Particles.hpp>
#include <phi/render/Renderer.hpp>
#include <phi/render/ResourceNames.hpp>
#include <phi/render/Serialization.hpp>
#include <phi/rhi/Device.hpp>
#include <phi/scene/Scene.hpp>

#include <gtest/gtest.h>

#include "../robustness/HostileValues.hpp"
#include "../../samples/sandbox/src/Studio.hpp"
#include "../../samples/sandbox/src/SettingsPanel.hpp"
#include "../../samples/sandbox/src/FlyCamera.hpp"

#include <array>
#include <cmath>
#include <cstring>
#include <thread>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace phi;

namespace {

/// An engine wired like app::Application does it, minus the main loop.
struct TestEngine {
    explicit TestEngine(const std::vector<std::string>& modules, Config config = {}) {
        config.setDefault("engine.forced_delta", "0.016");
        config.setDefault("window.width", "320");
        config.setDefault("window.height", "200");
        // Frame statistics then count the scene pass only, and colors come
        // out unchanged; the shadow and HDR tests turn these back on.
        config.setDefault("renderer.shadows", "false");
        config.setDefault("renderer.hdr", "false");
        engine = std::make_unique<Engine>(config);

        auto vfs = std::make_shared<VirtualFileSystem>();
        vfs->mount("engine", fs::executableDirectory() / "assets" / "engine");
        engine->services().provide<VirtualFileSystem>(vfs);
        engine->services().provide<assets::AssetManager>(std::make_shared<assets::AssetManager>(*vfs));
        console = std::make_shared<Console>();
        engine->services().provide<Console>(console);
        auto sceneManager = std::make_shared<scene::SceneManager>();
        scenes = sceneManager.get();
        scenes->create("main");
        engine->services().provide<scene::SceneManager>(sceneManager);

        engine->scheduler().add(Phase::PostUpdate, "world_transforms", [this](const FrameTime&) {
            scene::updateWorldTransforms(world());
        });

        engine->modules().addSearchPath(fs::executableDirectory());
        for (const std::string& module : modules) {
            if (const auto loaded = engine->modules().load(module); !loaded) {
                loadError = loaded.error().message;
                return;
            }
        }
        if (const auto initialized = engine->initialize(); !initialized) {
            initError = initialized.error().message;
        }
    }

    [[nodiscard]] bool ready() const { return loadError.empty() && initError.empty(); }
    [[nodiscard]] ecs::World& world() { return scenes->active()->world(); }
    [[nodiscard]] scene::Scene& scene() { return *scenes->active(); }
    [[nodiscard]] rhi::IDevice& device() { return engine->services().get<rhi::IDevice>(); }
    [[nodiscard]] render::IRenderer& renderer() {
        return engine->services().get<render::IRenderer>();
    }

    /// Adds a camera looking at the origin and `count` cubes in front of it.
    std::vector<ecs::Entity> populate(u32 count) {
        const ecs::Entity camera = scene().createEntity("camera");
        world().emplace<render::Camera>(camera);
        world().get<scene::Transform>(camera).position = Vec3(0.0f, 0.0f, 6.0f);

        const render::MeshHandle cube = renderer().createMesh(assets::makeCube());
        render::MaterialDesc red;
        red.baseColor = Vec4(1.0f, 0.2f, 0.1f, 1.0f);
        const render::MaterialHandle material = renderer().createMaterial(red);
        std::vector<ecs::Entity> entities;
        for (u32 i = 0; i < count; ++i) {
            const ecs::Entity entity = scene().createEntity("cube");
            world().get<scene::Transform>(entity).position =
                Vec3(static_cast<f32>(i) * 1.5f - 1.5f, 0.0f, 0.0f);
            world().emplace<render::MeshRenderer>(entity, cube, material);
            entities.push_back(entity);
        }
        return entities;
    }

    std::unique_ptr<Engine> engine;
    std::shared_ptr<Console> console;  ///< Outlives the engine, to check what modules leave in it.
    scene::SceneManager* scenes = nullptr;
    std::string loadError;
    std::string initError;
};

/// Render feature recording when it is invoked.
class ProbeFeature final : public render::IRenderFeature {
public:
    ProbeFeature(std::string name, i32 order, std::vector<std::string>& trace)
        : name_(std::move(name)), order_(order), trace_(&trace) {}

    [[nodiscard]] std::string_view name() const override { return name_; }
    [[nodiscard]] i32 order() const override { return order_; }
    Result<> onAttach(const render::RenderSetupContext&) override {
        trace_->push_back("attach:" + name_);
        return {};
    }
    void onDetach(rhi::IDevice&) override { trace_->push_back("detach:" + name_); }
    void render(const render::RenderFrameContext& context) override {
        trace_->push_back("render:" + name_);
        lastExtent = context.extent;
        lastCameraPosition = context.camera.position;
    }

    Extent2D lastExtent;
    Vec3 lastCameraPosition{0.0f};

private:
    std::string name_;
    i32 order_;
    std::vector<std::string>* trace_;
};

const std::vector<std::string> kNullStack = {"renderer_forward", "rhi_null", "window_null"};

}  // namespace

TEST(HeadlessEngine, ModulesAreOrderedByCapabilitiesNotByLoadOrder) {
    TestEngine test(kNullStack);  // deliberately listed backwards
    ASSERT_TRUE(test.ready()) << test.loadError << test.initError;

    EXPECT_EQ(test.engine->modules().initializationOrder(),
              (std::vector<std::string>{"window_null", "rhi_null", "renderer_forward"}));
    EXPECT_EQ(test.device().info().backend, "null");
    EXPECT_TRUE(test.engine->services().has<render::IRenderer>());
    EXPECT_TRUE(test.engine->services().has<platform::InputState>());
}

TEST(HeadlessEngine, RendererRefusesToStartWithoutAnRhi) {
    TestEngine test({"window_null", "renderer_forward"});
    EXPECT_TRUE(test.loadError.empty());
    EXPECT_NE(test.initError.find("'rhi'"), std::string::npos) << test.initError;
}

TEST(HeadlessEngine, RendererWorksWithoutAnyWindowModule) {
    TestEngine test({"rhi_null", "renderer_forward"});
    ASSERT_TRUE(test.ready()) << test.loadError << test.initError;
    test.populate(2);
    test.engine->tick();
    EXPECT_EQ(test.device().lastFrameStats().instances, 2u);
    EXPECT_EQ(test.renderer().renderExtent(), (Extent2D{1280, 720}));  // renderer.* defaults
}

TEST(HeadlessEngine, DrawsEveryVisibleMeshEntity) {
    TestEngine test(kNullStack);
    ASSERT_TRUE(test.ready()) << test.loadError << test.initError;
    const std::vector<ecs::Entity> cubes = test.populate(3);

    test.engine->tick();
    EXPECT_EQ(test.device().lastFrameStats().instances, 3u);
    EXPECT_EQ(test.device().lastFrameStats().triangles, 36u);
    EXPECT_EQ(test.renderer().renderExtent(), (Extent2D{320, 200}));
    // One mesh and one material: a single instanced draw, everything bound once.
    EXPECT_EQ(test.device().lastFrameStats().drawCalls, 1u);
    EXPECT_EQ(test.device().lastFrameStats().pipelineBinds, 1u);
    EXPECT_EQ(test.device().lastFrameStats().bindGroupBinds, 3u);  // frame, objects, material
    EXPECT_EQ(test.device().lastFrameStats().bufferBinds, 2u);     // vertices + indices

    test.world().get<render::MeshRenderer>(cubes[0]).visible = false;
    test.world().destroy(cubes[1]);
    test.engine->tick();
    EXPECT_EQ(test.device().lastFrameStats().instances, 1u);
}

TEST(HeadlessEngine, ScenesWithHostileValuesStillRender) {
    // Cameras, lights and placements from a scene file with each value in
    // turn made nan, infinite, huge, zero or negative: the renderer's own
    // work (culling, sorting, shadow cascades and the spot atlas) runs on
    // all of them, through the null device.
    Config config;
    config.set("renderer.shadows", "true");
    config.set("renderer.hdr", "true");
    TestEngine test(kNullStack, config);
    ASSERT_TRUE(test.ready()) << test.loadError << test.initError;
    render::ResourceNames names;
    names.name(test.renderer().createMesh(assets::makeCube()), "cube");
    names.name(test.renderer().createMaterial({}), "plain");
    scene::ComponentSerializers serializers = scene::ComponentSerializers::withSceneComponents();
    render::addComponentSerializers(serializers);
    render::addMeshRendererSerializer(serializers, names);

    ecs::World& world = test.world();
    const ecs::Entity camera = test.scene().createEntity("Camera");
    world.emplace<render::Camera>(camera);
    world.get<scene::Transform>(camera).position = Vec3(0.0f, 2.0f, 6.0f);
    world.emplace<render::DirectionalLight>(test.scene().createEntity("Sun"));
    const ecs::Entity spot = test.scene().createEntity("Spot");
    world.get<scene::Transform>(spot).position = Vec3(0.0f, 4.0f, 0.0f);
    world.emplace<render::SpotLight>(spot, render::SpotLight{.castShadows = true});
    world.emplace<render::PointLight>(test.scene().createEntity("Lamp"));
    const ecs::Entity cube = test.scene().createEntity("Cube");
    world.emplace<render::MeshRenderer>(cube, names.mesh("cube"), names.material("plain"));
    const std::string text = serializers.save(world);
    test.engine->tick();
    ASSERT_GT(test.device().lastFrameStats().drawCalls, 0u);

    int files = 0;
    int rendered = 0;
    test_support::everyValueMadeHostile(text, [&](std::string_view file) {
        ++files;
        world.clear();
        if (serializers.load(world, file)) {
            test.engine->tick();
            ++rendered;
        }
    });
    // About a third load (120 of 328 when written): names, flags and
    // entity references rightly refuse numbers; the rest is rendered.
    EXPECT_GT(rendered, files / 4);
}

TEST(HeadlessEngine, DestroyedRenderResourcesAreSkippedNotDereferenced) {
    TestEngine test(kNullStack);
    ASSERT_TRUE(test.ready()) << test.loadError << test.initError;
    const std::vector<ecs::Entity> cubes = test.populate(2);

    const render::MeshRenderer renderable = test.world().get<render::MeshRenderer>(cubes[0]);
    test.renderer().destroyMaterial(renderable.material);  // falls back to the default material
    test.engine->tick();
    EXPECT_EQ(test.device().lastFrameStats().instances, 2u);

    test.renderer().destroyMesh(renderable.mesh);  // stale mesh handles are ignored
    test.engine->tick();
    EXPECT_EQ(test.device().lastFrameStats().instances, 0u);
}

TEST(HeadlessEngine, ApplicationsExtendTheRendererWithFeatures) {
    TestEngine test(kNullStack);
    ASSERT_TRUE(test.ready()) << test.loadError << test.initError;
    test.populate(1);

    std::vector<std::string> trace;
    auto overlay = std::make_unique<ProbeFeature>("overlay", 50, trace);
    ProbeFeature* overlayPtr = overlay.get();
    ASSERT_TRUE(test.renderer().addFeature(std::move(overlay)).has_value());
    ASSERT_TRUE(
        test.renderer().addFeature(std::make_unique<ProbeFeature>("background", -50, trace)).has_value());
    // Names are unique.
    EXPECT_FALSE(
        test.renderer().addFeature(std::make_unique<ProbeFeature>("overlay", 0, trace)).has_value());

    trace.clear();
    test.engine->tick();
    EXPECT_EQ(trace, (std::vector<std::string>{"render:background", "render:overlay"}));
    EXPECT_EQ(overlayPtr->lastExtent, (Extent2D{320, 200}));

    EXPECT_TRUE(test.renderer().removeFeature("background"));
    EXPECT_FALSE(test.renderer().removeFeature("background"));
    trace.clear();
    test.engine->tick();
    EXPECT_EQ(trace, (std::vector<std::string>{"render:overlay"}));

    // Remaining features are detached when the renderer module shuts down.
    trace.clear();
    test.engine->shutdown();
    EXPECT_EQ(trace, (std::vector<std::string>{"detach:overlay"}));
}

TEST(HeadlessEngine, ShadersReloadByReattachingFeatures) {
    std::vector<std::string> trace;  // outlives the engine, which detaches the probe
    TestEngine test(kNullStack);
    ASSERT_TRUE(test.ready()) << test.loadError << test.initError;
    test.populate(2);
    ASSERT_TRUE(test.renderer().addFeature(std::make_unique<ProbeFeature>("probe", 10, trace)).has_value());
    test.engine->tick();

    trace.clear();
    ASSERT_TRUE(test.renderer().reloadShaders().has_value());
    EXPECT_EQ(trace, (std::vector<std::string>{"detach:probe", "attach:probe"}));

    // Rendering carries on with the rebuilt pipelines.
    trace.clear();
    test.engine->tick();
    EXPECT_EQ(trace, (std::vector<std::string>{"render:probe"}));
    EXPECT_EQ(test.device().lastFrameStats().instances, 2u);
}

TEST(HeadlessEngine, InputStateIsDrivenByEvents) {
    TestEngine test(kNullStack);
    ASSERT_TRUE(test.ready()) << test.loadError << test.initError;
    auto& input = test.engine->services().get<platform::InputState>();
    using platform::Key;

    // Events arriving during a frame are visible to that frame's Update.
    std::vector<std::string> seen;
    test.engine->scheduler().add(Phase::Update, "probe", [&](const FrameTime&) {
        seen.push_back(std::string(input.keyPressed(Key::W) ? "pressed " : "") +
                       (input.keyDown(Key::W) ? "down" : "up"));
    });
    test.engine->scheduler().add(
        Phase::Input, "inject",
        [&](const FrameTime& time) {
            if (time.frame == 0) {
                test.engine->events().publish(platform::KeyEvent{Key::W, platform::KeyAction::Press});
                test.engine->events().publish(platform::MouseMoved{10.0, 10.0});
                test.engine->events().publish(platform::MouseMoved{14.0, 7.0});
            } else if (time.frame == 2) {
                test.engine->events().publish(
                    platform::KeyEvent{Key::W, platform::KeyAction::Release});
            }
        },
        100);  // after the window module's own Input task

    test.engine->tick();
    EXPECT_EQ(input.mouseDelta(), Vec2(4.0f, -3.0f));
    test.engine->tick();
    EXPECT_EQ(input.mouseDelta(), Vec2(0.0f));
    test.engine->tick();
    EXPECT_EQ(seen, (std::vector<std::string>{"pressed down", "down", "up"}));
}

TEST(HeadlessEngine, WindowCloseRequestReachesSubscribers) {
    TestEngine test(kNullStack);
    ASSERT_TRUE(test.ready()) << test.loadError << test.initError;

    const Subscription subscription =
        test.engine->events().subscribe<platform::WindowCloseRequested>(
            [&](const platform::WindowCloseRequested&) { test.engine->requestExit(); });

    auto* window = test.engine->services().get<platform::IWindowSystem>().primaryWindow();
    ASSERT_NE(window, nullptr);
    window->requestClose();
    EXPECT_FALSE(test.engine->tick());  // the queued event is delivered during the frame
}

TEST(HeadlessEngine, ScreenshotIsWrittenAndAnnounced) {
    TestEngine test(kNullStack);
    ASSERT_TRUE(test.ready()) << test.loadError << test.initError;
    test.populate(1);

    const std::filesystem::path path =
        std::filesystem::temp_directory_path() / "phi_tests_null_capture.png";
    std::filesystem::remove(path);

    bool announced = false;
    const Subscription subscription = test.engine->events().subscribe<render::ScreenshotSaved>(
        [&](const render::ScreenshotSaved& event) { announced = event.success; });

    test.renderer().requestScreenshot(path);
    test.engine->tick();

    EXPECT_TRUE(announced);
    const auto bytes = fs::readBinaryFile(path);
    ASSERT_TRUE(bytes.has_value());
    ASSERT_GT(bytes->size(), 8u);
    EXPECT_EQ(std::string(bytes->begin() + 1, bytes->begin() + 4), "PNG");
    std::filesystem::remove(path);
}

TEST(HeadlessEngine, DrawsAreGroupedByMaterialAndMesh) {
    TestEngine test(kNullStack);
    ASSERT_TRUE(test.ready()) << test.loadError << test.initError;
    test.populate(0);  // camera only

    // Two materials and two meshes, interleaved in creation order.
    const render::MeshHandle cube = test.renderer().createMesh(assets::makeCube());
    const render::MeshHandle sphere = test.renderer().createMesh(assets::makeSphere());
    render::MaterialDesc red;
    red.baseColor = Vec4(1.0f, 0.0f, 0.0f, 1.0f);
    render::MaterialDesc blue;
    blue.baseColor = Vec4(0.0f, 0.0f, 1.0f, 1.0f);
    const render::MaterialHandle materials[] = {test.renderer().createMaterial(red),
                                                test.renderer().createMaterial(blue)};
    for (int i = 0; i < 8; ++i) {
        const ecs::Entity entity = test.scene().createEntity("item");
        test.world().get<scene::Transform>(entity).position =
            Vec3(static_cast<f32>(i % 4) - 1.5f, static_cast<f32>(i / 4) - 0.5f, 0.0f);
        test.world().emplace<render::MeshRenderer>(entity, (i / 2) % 2 == 0 ? cube : sphere,
                                                   materials[i % 2]);
    }

    test.engine->tick();
    const rhi::FrameStats stats = test.device().lastFrameStats();
    EXPECT_EQ(stats.drawCalls, 4u);  // one instanced draw per (material, mesh)
    EXPECT_EQ(stats.instances, 8u);
    EXPECT_EQ(stats.bindGroupBinds, 2u + 2u);  // frame and objects, then each material once
    // Each material uses both meshes: at most 2 mesh switches per material.
    EXPECT_EQ(stats.bufferBinds, 2u * 4u);
}

TEST(HeadlessEngine, MeshesOutsideTheViewAreNotDrawn) {
    TestEngine test(kNullStack);
    ASSERT_TRUE(test.ready()) << test.loadError << test.initError;
    const std::vector<ecs::Entity> cubes = test.populate(3);  // in front of the camera

    test.engine->tick();
    EXPECT_EQ(test.device().lastFrameStats().instances, 3u);

    // Behind the camera, and far off to the side.
    test.world().get<scene::Transform>(cubes[0]).position = Vec3(0.0f, 0.0f, 20.0f);
    test.world().get<scene::Transform>(cubes[1]).position = Vec3(500.0f, 0.0f, 0.0f);
    test.engine->tick();
    EXPECT_EQ(test.device().lastFrameStats().instances, 1u);

    // A cube scaled up enough reaches back into the view.
    test.world().get<scene::Transform>(cubes[1]).scale = Vec3(1000.0f);
    test.engine->tick();
    EXPECT_EQ(test.device().lastFrameStats().instances, 2u);
}

TEST(HeadlessEngine, LodGroupSwitchesMeshByScreenSize) {
    Config config;
    config.set("renderer.hdr", "false");
    config.set("renderer.shadows", "false");
    TestEngine test(kNullStack, config);
    ASSERT_TRUE(test.ready()) << test.loadError << test.initError;
    test.populate(0);  // camera at z = 6 looking down -Z

    const assets::MeshData highPoly = assets::makeSphere(0.5f, 32, 16);
    const assets::MeshData lowPoly = assets::makeCube(1.0f);
    const render::MeshHandle lod0 = test.renderer().createMesh(highPoly);
    const render::MeshHandle lod1 = test.renderer().createMesh(lowPoly);
    const render::MaterialHandle mat = test.renderer().createMaterial({});

    const ecs::Entity entity = test.scene().createEntity("prop");
    test.world().emplace<render::MeshRenderer>(entity, lod0, mat);
    test.world().emplace<render::LodGroup>(
        entity, render::LodGroup{.levels = {{lod0, 0.15f}, {lod1, 0.0f}}, .lodBias = 1.0f});

    // Close to camera (z = 2, dist = 4): high screen coverage -> LOD0 (sphere).
    test.world().get<scene::Transform>(entity).position = Vec3(0.0f, 0.0f, 2.0f);
    test.engine->tick();
    EXPECT_EQ(test.device().lastFrameStats().triangles, highPoly.triangleCount());

    // Far from camera (z = -60, dist = 66): tiny screen coverage -> LOD1 (cube).
    test.world().get<scene::Transform>(entity).position = Vec3(0.0f, 0.0f, -60.0f);
    test.engine->tick();
    EXPECT_EQ(test.device().lastFrameStats().triangles, lowPoly.triangleCount());

    // Increasing lodBias pulls LOD0 back in at the same distance.
    test.world().get<render::LodGroup>(entity).lodBias = 20.0f;
    test.engine->tick();
    EXPECT_EQ(test.device().lastFrameStats().triangles, highPoly.triangleCount());
}

TEST(HeadlessEngine, OpaqueMeshesCastShadowsFromTheSun) {
    Config config;
    config.set("renderer.shadows", "true");
    TestEngine test(kNullStack, config);
    ASSERT_TRUE(test.ready()) << test.loadError << test.initError;
    test.populate(3);  // opaque cubes
    const ecs::Entity sun = test.scene().createEntity("sun");
    test.world().emplace<render::DirectionalLight>(sun);

    render::MaterialDesc glass;
    glass.transparent = true;
    const render::MaterialHandle glassMaterial = test.renderer().createMaterial(glass);
    const ecs::Entity pane = test.scene().createEntity("pane");
    test.world().emplace<render::MeshRenderer>(pane, test.renderer().createMesh(assets::makeCube()),
                                               glassMaterial);
    constexpr u32 kMainPass = 4;  // every mesh, once

    // The shadow pass draws the opaque cubes (in each cascade they reach).
    test.engine->tick();
    const u32 withGlass = test.device().lastFrameStats().instances - kMainPass;
    EXPECT_GT(withGlass, 0u);

    // The same pane, opaque, casts too.
    test.world().get<render::MeshRenderer>(pane).material = test.renderer().createMaterial({});
    test.engine->tick();
    EXPECT_GT(test.device().lastFrameStats().instances - kMainPass, withGlass);

    // A sun that casts no shadow leaves the main pass alone.
    test.world().get<render::DirectionalLight>(sun).castShadows = false;
    test.engine->tick();
    EXPECT_EQ(test.device().lastFrameStats().instances, kMainPass);
}

TEST(HeadlessEngine, TheRendererReportsMeshBounds) {
    TestEngine test(kNullStack);
    ASSERT_TRUE(test.ready()) << test.loadError << test.initError;
    const render::MeshHandle cube = test.renderer().createMesh(assets::makeCube(2.0f));
    const auto bounds = test.renderer().meshBounds(cube);
    ASSERT_TRUE(bounds.has_value());
    EXPECT_NEAR(bounds->radius, std::sqrt(3.0f), 1e-5f);
    test.renderer().destroyMesh(cube);
    EXPECT_FALSE(test.renderer().meshBounds(cube).has_value());
}

TEST(HeadlessEngine, DebugLinesAreDrawnForOneFrame) {
    TestEngine test(kNullStack);
    ASSERT_TRUE(test.ready()) << test.loadError << test.initError;
    test.populate(1);
    auto& debug = test.engine->services().get<render::DebugDraw>();

    test.engine->tick();
    const u32 sceneDraws = test.device().lastFrameStats().drawCalls;

    // Added during the frame (here from an Update task), drawn in one call.
    bool drawLines = true;
    test.engine->scheduler().add(Phase::Update, "lines", [&](const FrameTime&) {
        if (drawLines) {
            debug.box(Vec3(-1.0f), Vec3(1.0f));
            debug.line(Vec3(0.0f), Vec3(0.0f, 3.0f, 0.0f));
        }
    });
    test.engine->tick();
    EXPECT_EQ(test.device().lastFrameStats().drawCalls, sceneDraws + 1);
    EXPECT_EQ(debug.lineCount(), 0u);  // cleared once the frame is over

    drawLines = false;
    test.engine->tick();
    EXPECT_EQ(test.device().lastFrameStats().drawCalls, sceneDraws);
}

TEST(HeadlessEngine, TheFirstPrimaryCameraIsUsed) {
    std::vector<std::string> trace;  // outlives the engine, which detaches the probe
    TestEngine test(kNullStack);
    ASSERT_TRUE(test.ready()) << test.loadError << test.initError;

    auto probe = std::make_unique<ProbeFeature>("probe", 0, trace);
    ProbeFeature* probePtr = probe.get();
    ASSERT_TRUE(test.renderer().addFeature(std::move(probe)).has_value());

    const auto addCamera = [&](const Vec3& position, bool primary) {
        const ecs::Entity camera = test.scene().createEntity("camera");
        test.world().emplace<render::Camera>(camera).primary = primary;
        test.world().get<scene::Transform>(camera).position = position;
        return camera;
    };
    addCamera(Vec3(9.0f, 0.0f, 0.0f), false);
    const ecs::Entity first = addCamera(Vec3(1.0f, 0.0f, 0.0f), true);
    addCamera(Vec3(2.0f, 0.0f, 0.0f), true);

    test.engine->tick();
    EXPECT_FLOAT_EQ(probePtr->lastCameraPosition.x, 1.0f);

    // Once the first one is gone, the next primary camera takes over.
    test.world().destroy(first);
    test.engine->tick();
    EXPECT_FLOAT_EQ(probePtr->lastCameraPosition.x, 2.0f);
}

TEST(HeadlessEngine, ModelsBecomeEntityTreesSharingGpuResources) {
    TestEngine test(kNullStack);
    ASSERT_TRUE(test.ready()) << test.loadError << test.initError;
    test.populate(0);  // a camera

    // A parent node one unit right of the origin, its child scaled by 2
    // and drawing a mesh of two primitives (one without a material).
    assets::ModelData model;
    assets::ModelMaterial gold;
    gold.baseColor = Vec4(1.0f, 0.8f, 0.2f, 1.0f);
    gold.metallic = 1.0f;
    gold.roughness = 0.3f;
    model.materials.push_back(gold);
    assets::ModelMesh mesh;
    mesh.primitives.push_back({assets::makeCube(0.5f), 0});
    mesh.primitives.push_back({assets::makeSphere(0.25f), -1});
    model.meshes.push_back(mesh);
    assets::ModelNode parent;
    parent.name = "Body";
    parent.translation = Vec3(1.0f, 0.0f, 0.0f);
    parent.children = {1};
    assets::ModelNode child;
    child.name = "Head";
    child.translation = Vec3(0.0f, 1.0f, 0.0f);
    child.scale = Vec3(2.0f);
    child.mesh = 0;
    model.nodes = {parent, child};
    model.roots = {0};

    render::ModelResources resources = render::uploadModel(test.renderer(), model);
    ASSERT_EQ(resources.meshes.size(), 1u);
    ASSERT_EQ(resources.meshes[0].size(), 2u);
    const usize before = test.world().entityCount();
    const ecs::Entity first = render::instantiateModel(test.scene(), model, resources, "Robot");
    const ecs::Entity second = render::instantiateModel(test.scene(), model, resources, "Robot");
    // Root, Body, Head and Head's two parts, twice.
    EXPECT_EQ(test.world().entityCount(), before + 10);
    test.world().get<scene::Transform>(second).position = Vec3(-3.0f, 0.0f, 0.0f);

    const std::vector<ecs::Entity> body = scene::children(test.world(), first);
    ASSERT_EQ(body.size(), 1u);
    EXPECT_EQ(test.world().get<scene::Name>(body[0]).value, "Body");
    const std::vector<ecs::Entity> head = scene::children(test.world(), body[0]);
    ASSERT_EQ(head.size(), 1u);
    const std::vector<ecs::Entity> parts = scene::children(test.world(), head[0]);
    ASSERT_EQ(parts.size(), 2u);
    EXPECT_EQ(test.world().get<render::MeshRenderer>(parts[0]).material, resources.materials[0]);
    EXPECT_EQ(test.world().get<render::MeshRenderer>(parts[1]).material, resources.defaultMaterial);

    test.engine->tick();
    const Vec3 headPosition(test.world().get<scene::WorldTransform>(parts[0]).matrix[3]);
    EXPECT_EQ(headPosition, Vec3(1.0f, 1.0f, 0.0f));
    EXPECT_EQ(test.device().lastFrameStats().instances, 4u);  // two parts, two robots

    // glTF PBR parameters map directly onto MaterialDesc without Blinn-Phong loss.
    const render::MaterialDesc smoothMetal = render::materialFromGltf(gold);
    assets::ModelMaterial chalk;
    chalk.metallic = 0.0f;
    chalk.roughness = 1.0f;
    chalk.alphaMode = assets::AlphaMode::Mask;
    chalk.alphaCutoff = 0.4f;
    chalk.doubleSided = true;
    const render::MaterialDesc rough = render::materialFromGltf(chalk);
    EXPECT_FLOAT_EQ(smoothMetal.metallic, gold.metallic);
    EXPECT_FLOAT_EQ(smoothMetal.roughness, gold.roughness);
    EXPECT_EQ(smoothMetal.baseColor, gold.baseColor);
    EXPECT_FLOAT_EQ(rough.metallic, 0.0f);
    EXPECT_FLOAT_EQ(rough.roughness, 1.0f);
    EXPECT_EQ(rough.alphaMode, render::AlphaMode::Mask);
    EXPECT_FLOAT_EQ(rough.alphaCutoff, 0.4f);
    EXPECT_TRUE(rough.doubleSided);

    render::releaseModel(test.renderer(), resources);
    EXPECT_TRUE(resources.meshes.empty());

    // Uploading with names labels everything for scene files, telling
    // apart items that share a name.
    model.meshes.push_back(model.meshes[0]);
    model.meshes[0].name = "box";
    model.meshes[1].name = "box";
    render::ResourceNames names;
    resources = render::uploadModel(test.renderer(), model, &names, "robot");
    EXPECT_EQ(names.mesh("robot/box#0/1"), resources.meshes[0][1]);
    EXPECT_EQ(names.mesh("robot/box#1/0"), resources.meshes[1][0]);
    EXPECT_EQ(names.material("robot/0"), resources.materials[0]);  // unnamed: its index
    EXPECT_EQ(names.material("robot/default"), resources.defaultMaterial);
    render::releaseModel(test.renderer(), resources);
}

namespace {

/// Writes a one-triangle glTF named "Tri" with its buffer in "<bin>".
void writeTriangleModel(const std::filesystem::path& gltf, std::string_view bin) {
    const f32 positions[] = {0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
    std::ofstream(gltf.parent_path() / "tri.bin", std::ios::binary)
        .write(reinterpret_cast<const char*>(positions), sizeof(positions));
    std::ofstream(gltf) << std::format(R"({{"asset": {{"version": "2.0"}}, "scene": 0, "scenes": [{{"nodes": [0]}}],
        "nodes": [{{"name": "Tri", "mesh": 0}}], "meshes": [{{"primitives": [{{"attributes": {{"POSITION": 0}}}}]}}],
        "buffers": [{{"uri": "{}", "byteLength": 36}}], "bufferViews": [{{"buffer": 0, "byteLength": 36}}],
        "accessors": [{{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3",
                        "min": [0, 0, 0], "max": [1, 1, 0]}}]}})", bin);
}

}  // namespace

TEST(HeadlessEngine, ModelInstancesImportInTheBackgroundAndComeBackWithTheirScene) {
    TestEngine test(kNullStack);
    ASSERT_TRUE(test.ready()) << test.loadError << test.initError;
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / "phi_model_library_test";
    std::filesystem::create_directories(folder);
    writeTriangleModel(folder / "tri.gltf", "tri.bin");
    writeTriangleModel(folder / "sneaky.gltf", "../tri.bin");

    JobSystem jobs(2);
    {
        render::ModelLibrary library(test.renderer(), &jobs);
        library.setBaseDirectory(folder);
        ecs::World& world = test.world();
        const ecs::Entity first = test.scene().createEntity("Crate A");
        const ecs::Entity second = test.scene().createEntity("Crate B");
        world.emplace<render::ModelInstance>(first, "tri.gltf");
        world.emplace<render::ModelInstance>(second, "tri.gltf");

        // Requested on the first update, made once decoded, never blocking.
        render::updateModelInstances(test.scene(), library);
        for (int frame = 0; frame < 2000 && !world.has<render::ModelInstanceParts>(first); ++frame) {
            library.update();
            render::updateModelInstances(test.scene(), library);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        ASSERT_TRUE(world.has<render::ModelInstanceParts>(first));
        ASSERT_EQ(world.get<render::ModelInstanceParts>(first).entities.size(), 1u);
        ASSERT_EQ(world.get<render::ModelInstanceParts>(second).entities.size(), 1u);
        const ecs::Entity part = world.get<render::ModelInstanceParts>(first).entities[0];
        EXPECT_EQ(world.get<scene::Name>(part).value, "Tri");
        EXPECT_TRUE(world.has<scene::Transient>(part));
        EXPECT_EQ(world.get<scene::Parent>(part).entity, first);
        // One upload for both instances.
        EXPECT_EQ(world.get<render::MeshRenderer>(part).mesh,
                  world.get<render::MeshRenderer>(world.get<render::ModelInstanceParts>(second).entities[0]).mesh);

        // Scene files keep the path, not the parts.
        scene::ComponentSerializers serializers = scene::ComponentSerializers::withSceneComponents();
        render::addComponentSerializers(serializers);
        const std::string text = serializers.save(world);
        EXPECT_NE(text.find("Model.path = tri.gltf"), std::string::npos) << text;
        EXPECT_EQ(text.find("Tri"), std::string::npos) << text;

        // Loaded again, the instance gets its parts on the next update.
        scene::Scene reloaded("reloaded");
        const auto loaded = serializers.load(reloaded.world(), text);
        ASSERT_TRUE(loaded.has_value()) << loaded.error().message;
        render::updateModelInstances(reloaded, library);
        usize withParts = 0;
        reloaded.world().view<render::ModelInstanceParts>().each(
            [&](ecs::Entity, const render::ModelInstanceParts& parts) { withParts += parts.entities.size(); });
        EXPECT_EQ(withParts, 2u);

        // An override gives one instance its own material; the other keeps the model's.
        const ecs::Entity secondPart = world.get<render::ModelInstanceParts>(second).entities[0];
        const render::MaterialHandle shared = world.get<render::MeshRenderer>(secondPart).material;
        render::MaterialOverride gold;
        gold.tint = Vec3(1.0f, 0.8f, 0.3f);
        gold.metallic = 1.0f;
        world.emplace<render::MaterialOverride>(second, gold);
        render::updateModelInstances(test.scene(), library);
        const render::MaterialHandle own = world.get<render::MeshRenderer>(secondPart).material;
        EXPECT_NE(own, shared);
        EXPECT_EQ(world.get<render::MeshRenderer>(part).material, shared);
        EXPECT_EQ(library.instanceMaterialCount(), 1u);
        // Changed: remade (the old one released); unchanged: left alone.
        world.get<render::MaterialOverride>(second).roughness = 0.2f;
        render::updateModelInstances(test.scene(), library);
        EXPECT_EQ(library.instanceMaterialCount(), 1u);
        const render::MaterialHandle remade = world.get<render::MeshRenderer>(secondPart).material;
        render::updateModelInstances(test.scene(), library);
        EXPECT_EQ(world.get<render::MeshRenderer>(secondPart).material, remade);
        // Saved with the level.
        {
            scene::ComponentSerializers withLook = scene::ComponentSerializers::withSceneComponents();
            render::addComponentSerializers(withLook);
            const std::vector<ecs::Entity> chosen{second};
            const std::string saved = withLook.saveEntities(world, chosen);
            EXPECT_NE(saved.find("MaterialOverride.tint = 1 0.8 0.3"), std::string::npos) << saved;
            scene::Scene copy("copy");
            ASSERT_TRUE(withLook.load(copy.world(), saved).has_value());
            copy.world().view<render::MaterialOverride>().each([&](ecs::Entity, const render::MaterialOverride& look) {
                EXPECT_EQ(look, world.get<render::MaterialOverride>(second));
            });
        }
        // Taken away: back to the model's, the instance's released.
        world.remove<render::MaterialOverride>(second);
        render::updateModelInstances(test.scene(), library);
        EXPECT_EQ(world.get<render::MeshRenderer>(secondPart).material, shared);
        EXPECT_EQ(library.instanceMaterialCount(), 0u);
        // An overridden instance deleted: its material goes with it.
        world.emplace<render::MaterialOverride>(second, gold);
        render::updateModelInstances(test.scene(), library);
        EXPECT_EQ(library.instanceMaterialCount(), 1u);
        scene::destroyHierarchy(world, second);
        render::updateModelInstances(test.scene(), library);
        EXPECT_EQ(library.instanceMaterialCount(), 0u);

        // Another file replaces the parts; one that cannot load leaves none.
        world.get<render::ModelInstance>(first).path = "missing.gltf";
        library.request("missing.gltf");
        library.finishAll();
        render::updateModelInstances(test.scene(), library);
        EXPECT_FALSE(world.alive(part));
        EXPECT_TRUE(world.get<render::ModelInstanceParts>(first).entities.empty());
        EXPECT_EQ(library.find("missing.gltf")->state, render::ModelLibrary::State::Failed);

        // A model may only read files in its folder and below.
        library.request("sneaky.gltf");
        library.finishAll();
        const render::ModelLibrary::Entry* sneaky = library.find("sneaky.gltf");
        ASSERT_NE(sneaky, nullptr);
        EXPECT_EQ(sneaky->state, render::ModelLibrary::State::Failed);
        EXPECT_NE(sneaky->error.find("outside"), std::string::npos) << sneaky->error;
        EXPECT_FALSE(library.loading());
    }
    std::filesystem::remove_all(folder);
}

TEST(HeadlessEngine, ModelLibraryUploadsOneTexturePerFrame) {
    TestEngine test(kNullStack);
    ASSERT_TRUE(test.ready()) << test.loadError << test.initError;
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / "phi_model_upload_test";
    std::filesystem::create_directories(folder);
    writeTriangleModel(folder / "tri.gltf", "tri.bin");
    // The same triangle, with a base color and an emissive image, and the
    // base color image used again as a normal map (linear: another texture).
    std::string gltf;
    {
        std::ifstream in(folder / "tri.gltf");
        gltf.assign(std::istreambuf_iterator<char>(in), {});
    }
    const assets::ImageData pixel = assets::makeSolidImage(1, 1, {200, 100, 50, 255});
    for (const char* name : {"a.png", "b.png"}) {
        const std::vector<u8> png = assets::encodePng(pixel);
        std::ofstream(folder / name, std::ios::binary).write(reinterpret_cast<const char*>(png.data()),
                                                             static_cast<std::streamsize>(png.size()));
    }
    gltf.replace(gltf.rfind('}'), 1, R"(, "images": [{"uri": "a.png"}, {"uri": "b.png"}],
        "textures": [{"source": 0}, {"source": 1}],
        "materials": [{"pbrMetallicRoughness": {"baseColorTexture": {"index": 0}},
                       "normalTexture": {"index": 0}, "emissiveTexture": {"index": 1}}]})");
    gltf.replace(gltf.find(R"("attributes")"), 0, R"("material": 0, )");
    std::ofstream(folder / "textured.gltf") << gltf;

    // Without a JobSystem, request() decodes at once; the upload still
    // takes one texture per update, then the materials and meshes.
    render::ModelLibrary library(test.renderer(), nullptr);
    library.setBaseDirectory(folder);
    library.request("textured.gltf");
    EXPECT_TRUE(library.update().empty());
    EXPECT_TRUE(library.update().empty());
    EXPECT_TRUE(library.loading());
    EXPECT_EQ(library.update(), std::vector<std::string>{"textured.gltf"});
    EXPECT_FALSE(library.loading());

    // Built-in shapes need no file.
    library.request("shape:cube");
    library.request("shape:teapot");
    library.finishAll();
    ASSERT_EQ(library.find("shape:cube")->state, render::ModelLibrary::State::Ready);
    EXPECT_EQ(library.find("shape:cube")->resources.meshes.size(), 1u);
    EXPECT_EQ(library.find("shape:teapot")->state, render::ModelLibrary::State::Failed);
    const render::ModelLibrary::Entry* entry = library.find("textured.gltf");
    ASSERT_EQ(entry->state, render::ModelLibrary::State::Ready) << entry->error;
    ASSERT_EQ(entry->resources.textures.size(), 3u);  // albedo, normal (same image, linear), emissive
    ASSERT_EQ(entry->resources.materials.size(), 1u);
    std::filesystem::remove_all(folder);
}

TEST(HeadlessEngine, ParticlesAreDrawnPerBlendMode) {
    TestEngine test(kNullStack);
    ASSERT_TRUE(test.ready()) << test.loadError << test.initError;
    test.populate(0);  // a camera
    test.engine->tick();
    const u32 without = test.device().lastFrameStats().drawCalls;

    particles::ParticleEmitter sparks;
    sparks.rate = 0.0f;
    sparks.burst = 20;
    sparks.lifetime = 10.0f;
    const ecs::Entity first = test.scene().createEntity("sparks");
    test.world().emplace<particles::ParticleEmitter>(first, sparks);
    particles::updateParticles(test.world(), 0.0f);
    test.engine->tick();
    EXPECT_EQ(test.device().lastFrameStats().drawCalls, without + 1);  // the additive ones

    sparks.additive = false;  // smoke, blended
    test.world().emplace<particles::ParticleEmitter>(test.scene().createEntity("smoke"), sparks);
    particles::updateParticles(test.world(), 0.0f);
    test.engine->tick();
    EXPECT_EQ(test.device().lastFrameStats().drawCalls, without + 2);  // one per blend mode
}

TEST(HeadlessEngine, SilentAudioPlaysSoundsInRealTime) {
    TestEngine test({"audio_null"});
    ASSERT_TRUE(test.ready()) << test.loadError << test.initError;
    auto* mixer = test.engine->services().tryGet<audio::Mixer>();
    ASSERT_NE(mixer, nullptr);
    // 0.1 s of sound: still playing after 5 frames of 16 ms, done after 7.
    const audio::VoiceId voice =
        mixer->play(std::make_shared<assets::AudioData>(assets::makeTone(440.0f, 0.1f, mixer->sampleRate())));
    for (int i = 0; i < 5; ++i) {
        test.engine->tick();
    }
    EXPECT_TRUE(mixer->playing(voice));
    for (int i = 0; i < 2; ++i) {
        test.engine->tick();
    }
    EXPECT_FALSE(mixer->playing(voice));
    test.engine->shutdown();
    EXPECT_FALSE(test.engine->services().has<audio::Mixer>());
}

TEST(HeadlessEngine, OpenAlStreamsTheMixToTheDevice) {
    log::setLevel(log::Level::Error);
    TestEngine test({"audio_openal"});
    log::setLevel(log::Level::Info);
    if (!test.ready()) {
        GTEST_SKIP() << "audio_openal is not built here: " << test.loadError << test.initError;
    }
    auto& mixer = test.engine->services().get<audio::Mixer>();
    // Silent (volume 0): tests make no noise. Without ticking the engine,
    // only the streaming thread can move the voice to its end.
    const audio::VoiceId voice = mixer.play(
        std::make_shared<assets::AudioData>(assets::makeTone(440.0f, 0.1f, mixer.sampleRate())), {.volume = 0.0f});
    for (int i = 0; i < 100 && mixer.playing(voice); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    if (mixer.playing(voice)) {
        test.engine->shutdown();
        GTEST_SKIP() << "no audio device here (sounds play silently)";
    }
    test.engine->shutdown();
    EXPECT_FALSE(test.engine->services().has<audio::Mixer>());
}

// --- Real GPU -------------------------------------------------------------------------
// Same engine, same renderer module, same scene: only the RHI module name
// changes. Skipped on machines without a usable Vulkan 1.3 device.

TEST(VulkanHeadless, RendersTheSceneOffscreenWithoutValidationErrors) {
    Config config;
    config.set("rhi.validation", "true");
    log::setLevel(log::Level::Warn);  // keep the test output focused
    TestEngine test({"window_null", "rhi_vulkan", "renderer_forward"}, config);
    log::setLevel(log::Level::Info);
    if (!test.ready()) {
        GTEST_SKIP() << "Vulkan is not available here: " << test.loadError << test.initError;
    }
    EXPECT_EQ(test.device().info().backend, "vulkan");

    test.renderer().setClearColor(Vec4(0.0f, 0.0f, 1.0f, 1.0f));
    test.populate(3);

    const std::filesystem::path path =
        std::filesystem::temp_directory_path() / "phi_tests_vulkan_capture.png";
    std::filesystem::remove(path);

    // A few frames so both frame slots and deferred releases are exercised.
    for (int i = 0; i < 4; ++i) {
        test.engine->tick();
    }
    EXPECT_EQ(test.device().lastFrameStats().instances, 3u);

    test.renderer().requestScreenshot(path);
    test.engine->tick();
    const auto png = fs::readBinaryFile(path);
    ASSERT_TRUE(png.has_value());
    std::filesystem::remove(path);

    // Check what was actually rendered: the corner shows the clear color, the
    // center shows the middle cube (red-ish material, lit).
    const auto decoded = assets::decodePng(*png);
    ASSERT_TRUE(decoded.has_value()) << decoded.error().message;
    const assets::ImageData& frame = *decoded;
    ASSERT_EQ(frame.width, 320u);
    ASSERT_EQ(frame.height, 200u);
    ASSERT_TRUE(frame.valid());
    const auto pixel = [&](u32 x, u32 y) { return frame.pixels.data() + (y * frame.width + x) * 4; };

    const u8* corner = pixel(2, 2);
    EXPECT_EQ(corner[0], 0);
    EXPECT_EQ(corner[1], 0);
    EXPECT_EQ(corner[2], 255);
    EXPECT_EQ(corner[3], 255);

    const u8* center = pixel(frame.width / 2, frame.height / 2);
    EXPECT_GT(center[0], 60);          // lit
    EXPECT_GT(center[0], center[1]);   // red dominates
    EXPECT_GT(center[0], center[2]);

    EXPECT_EQ(test.device().validationErrorCount(), 0u);

    test.engine->shutdown();  // must release every GPU object cleanly
}

TEST(VulkanHeadless, RhiRoundTripsTextureData) {
    Config config;
    config.set("rhi.validation", "true");
    log::setLevel(log::Level::Warn);
    TestEngine test({"rhi_vulkan"}, config);
    log::setLevel(log::Level::Info);
    if (!test.ready()) {
        GTEST_SKIP() << "Vulkan is not available here: " << test.loadError << test.initError;
    }
    rhi::IDevice& device = test.device();

    // Upload a known image, read it back, compare byte for byte.
    const assets::ImageData image =
        assets::makeCheckerboard(64, 4, {255, 0, 0, 255}, {0, 64, 255, 128});
    rhi::TextureDesc desc;
    desc.width = image.width;
    desc.height = image.height;
    desc.format = rhi::Format::RGBA8Unorm;
    desc.usage = rhi::TextureUsage::Sampled | rhi::TextureUsage::TransferSrc;
    desc.mipLevels = 0;  // full chain: exercises mip generation as well
    desc.debugName = "round trip";
    const rhi::TextureHandle texture = device.createTexture(desc);
    device.writeTexture(texture, rhi::asBytes(image.pixels));

    EXPECT_EQ(device.readTexture(texture), image.pixels);  // level 0 is untouched
    EXPECT_EQ(device.textureDesc(texture).width, 64u);
    EXPECT_EQ(device.textureDesc(texture).mipLevels, 7u);  // 64, 32, 16, 8, 4, 2, 1

    device.destroyTexture(texture);
    EXPECT_EQ(device.textureDesc(texture).width, 0u);  // stale handle
    EXPECT_EQ(device.validationErrorCount(), 0u);
}

TEST(VulkanHeadless, BindGroupsOutgrowASingleDescriptorPool) {
    Config config;
    config.set("rhi.validation", "true");
    log::setLevel(log::Level::Warn);
    TestEngine test({"rhi_vulkan"}, config);
    log::setLevel(log::Level::Info);
    if (!test.ready()) {
        GTEST_SKIP() << "Vulkan is not available here: " << test.loadError << test.initError;
    }
    rhi::IDevice& device = test.device();

    const rhi::BindGroupLayoutHandle layout = device.createBindGroupLayout({
        {{0, rhi::BindingType::UniformBuffer, rhi::ShaderStage::Vertex}},
        "uniform layout",
    });
    rhi::BufferDesc bufferDesc;
    bufferDesc.size = 256;
    bufferDesc.usage = rhi::BufferUsage::Uniform;
    bufferDesc.memory = rhi::MemoryUsage::CpuToGpu;
    const rhi::BufferHandle buffer = device.createBuffer(bufferDesc);

    // More uniform-buffer descriptors than one pool holds.
    constexpr int kGroupCount = 5000;
    std::vector<rhi::BindGroupHandle> groups;
    for (int i = 0; i < kGroupCount; ++i) {
        rhi::BindGroupDesc groupDesc;
        groupDesc.layout = layout;
        rhi::BindGroupEntry entry;
        entry.binding = 0;
        entry.buffer = buffer;
        groupDesc.entries.push_back(entry);
        groups.push_back(device.createBindGroup(groupDesc));
        ASSERT_TRUE(groups.back().valid());
    }
    for (const rhi::BindGroupHandle group : groups) {
        device.destroyBindGroup(group);
    }
    device.destroyBuffer(buffer);
    device.destroyBindGroupLayout(layout);
    device.waitIdle();
    EXPECT_EQ(device.validationErrorCount(), 0u);
}

TEST(VulkanHeadless, DestroyingATextureInUseKeepsMaterialsValid) {
    Config config;
    config.set("rhi.validation", "true");
    log::setLevel(log::Level::Error);
    TestEngine test({"window_null", "rhi_vulkan", "renderer_forward"}, config);
    if (!test.ready()) {
        log::setLevel(log::Level::Info);
        GTEST_SKIP() << "Vulkan is not available here: " << test.loadError << test.initError;
    }

    test.populate(1);
    const render::TextureHandle texture =
        test.renderer().createTexture(assets::makeCheckerboard(16, 4, {255, 255, 255, 255},
                                                               {0, 0, 0, 255}));
    render::MaterialDesc textured;
    textured.albedo = texture;
    const render::MaterialHandle material = test.renderer().createMaterial(textured);
    const ecs::Entity cube = test.scene().createEntity("textured cube");
    test.world().emplace<render::MeshRenderer>(
        cube, test.renderer().createMesh(assets::makeCube()), material);

    test.engine->tick();
    test.renderer().destroyTexture(texture);  // the material still uses it
    for (int i = 0; i < 4; ++i) {
        test.engine->tick();
    }
    log::setLevel(log::Level::Info);

    EXPECT_EQ(test.device().validationErrorCount(), 0u);
    test.engine->shutdown();
}

TEST(VulkanHeadless, PointLightsLightTheScene) {
    Config config;
    config.set("rhi.validation", "true");
    log::setLevel(log::Level::Warn);
    TestEngine test({"window_null", "rhi_vulkan", "renderer_forward"}, config);
    log::setLevel(log::Level::Info);
    if (!test.ready()) {
        GTEST_SKIP() << "Vulkan is not available here: " << test.loadError << test.initError;
    }
    test.renderer().setClearColor(Vec4(0.0f, 0.0f, 0.0f, 1.0f));
    const ecs::Entity cube = test.populate(1).front();  // red-ish cube, camera at z = 6
    test.world().get<scene::Transform>(cube).position = Vec3(0.0f);

    // No sun, no ambient: only point lights contribute.
    const ecs::Entity sun = test.scene().createEntity("sun");
    test.world().emplace<render::DirectionalLight>(sun).intensity = 0.0f;
    test.world().get<render::DirectionalLight>(sun).ambient = Vec3(0.0f);

    const auto centerPixel = [&]() -> std::array<u8, 4> {
        const std::filesystem::path path =
            std::filesystem::temp_directory_path() / "phi_tests_point_lights.png";
        test.renderer().requestScreenshot(path);
        test.engine->tick();
        const auto png = fs::readBinaryFile(path);
        std::filesystem::remove(path);
        const auto image = png ? assets::decodePng(*png) : Result<assets::ImageData>{};
        if (!image) {
            ADD_FAILURE() << "no capture";
            return {};
        }
        const u8* p = image->pixels.data() + (image->height / 2 * image->width + image->width / 2) * 4;
        return {p[0], p[1], p[2], p[3]};
    };
    EXPECT_LT(centerPixel()[0], 8);  // unlit

    // More lights than the renderer keeps, all far away and created both
    // before and after the lamp: whatever the storage order, the selection
    // must keep the one next to the cube.
    const auto addFarLights = [&](int count) {
        for (int i = 0; i < count; ++i) {
            const ecs::Entity far = test.scene().createEntity("far light");
            test.world().get<scene::Transform>(far).position =
                Vec3(0.0f, 500.0f + static_cast<f32>(i), 0.0f);
            test.world().emplace<render::PointLight>(far).range = 1.0f;
        }
    };
    addFarLights(20);
    const ecs::Entity lamp = test.scene().createEntity("lamp");
    test.world().get<scene::Transform>(lamp).position = Vec3(0.0f, 0.0f, 2.0f);
    test.world().emplace<render::PointLight>(lamp, render::PointLight{Vec3(1.0f, 0.0f, 0.0f), 4.0f, 6.0f});
    addFarLights(20);

    const std::array<u8, 4> lit = centerPixel();
    EXPECT_GT(lit[0], 100);           // the face toward the lamp is red
    EXPECT_LT(lit[1], 20);
    EXPECT_EQ(test.device().validationErrorCount(), 0u);
}

TEST(VulkanHeadless, TransparentSurfacesBlendBackToFront) {
    Config config;
    config.set("rhi.validation", "true");
    log::setLevel(log::Level::Warn);
    TestEngine test({"window_null", "rhi_vulkan", "renderer_forward"}, config);
    log::setLevel(log::Level::Info);
    if (!test.ready()) {
        GTEST_SKIP() << "Vulkan is not available here: " << test.loadError << test.initError;
    }
    test.renderer().setClearColor(Vec4(0.0f, 0.0f, 0.0f, 1.0f));
    test.populate(0);  // camera at z = 6, looking at the origin

    // Unlit look: full ambient, no sun, so a surface shows its base color.
    const ecs::Entity sun = test.scene().createEntity("sun");
    test.world().emplace<render::DirectionalLight>(sun).intensity = 0.0f;
    test.world().get<render::DirectionalLight>(sun).ambient = Vec3(1.0f);

    const render::MeshHandle cube = test.renderer().createMesh(assets::makeCube());
    const auto addPane = [&](const Vec4& color, f32 z) {
        render::MaterialDesc desc;
        desc.baseColor = color;
        desc.specular = 0.0f;
        desc.transparent = true;
        const ecs::Entity pane = test.scene().createEntity("pane");
        test.world().get<scene::Transform>(pane).position = Vec3(0.0f, 0.0f, z);
        test.world().emplace<render::MeshRenderer>(pane, cube, test.renderer().createMaterial(desc));
    };
    // The far pane is created first, so storage order alone would draw it last.
    addPane(Vec4(0.0f, 0.0f, 1.0f, 0.5f), -1.5f);  // far, blue
    addPane(Vec4(1.0f, 0.0f, 0.0f, 0.5f), 1.5f);   // near, red

    const std::filesystem::path path =
        std::filesystem::temp_directory_path() / "phi_tests_transparency.png";
    test.renderer().requestScreenshot(path);
    test.engine->tick();
    const auto png = fs::readBinaryFile(path);
    std::filesystem::remove(path);
    ASSERT_TRUE(png.has_value());
    const auto image = assets::decodePng(*png);
    ASSERT_TRUE(image.has_value()) << image.error().message;
    const u8* center = image->pixels.data() + (image->height / 2 * image->width + image->width / 2) * 4;

    // Back to front, red ends on top: half red over half blue over black.
    EXPECT_GT(center[0], center[2]);
    EXPECT_GT(center[2], 50);  // the far pane still shows through
    EXPECT_EQ(test.device().lastFrameStats().pipelineBinds, 1u);  // transparent only
    EXPECT_EQ(test.device().validationErrorCount(), 0u);
}

TEST(VulkanHeadless, TheSunCastsShadows) {
    // `distance` scales the camera's position: far enough, the shadow falls
    // in a farther cascade.
    const auto render = [](bool shadows, f32 distance = 1.0f) -> std::pair<int, int> {
        Config config;
        config.set("rhi.validation", "true");
        config.set("renderer.shadows", shadows ? "true" : "false");
        log::setLevel(log::Level::Warn);
        TestEngine test({"window_null", "rhi_vulkan", "renderer_forward"}, config);
        log::setLevel(log::Level::Info);
        if (!test.ready()) {
            return {-1, -1};
        }
        // Looking down at a ground plane, with a cube floating above it and
        // the sun straight overhead.
        const ecs::Entity camera = test.scene().createEntity("camera");
        render::Camera lens;
        lens.verticalFov = glm::radians(60.0f) / distance;  // the scene keeps its size on screen
        test.world().emplace<render::Camera>(camera, lens);
        scene::Transform& eye = test.world().get<scene::Transform>(camera);
        eye.position = Vec3(0.0f, 10.0f, 10.0f) * distance;
        eye.rotation = glm::quatLookAt(glm::normalize(Vec3(0.0f, -1.0f, -1.0f)), Vec3(0.0f, 1.0f, 0.0f));

        const ecs::Entity sun = test.scene().createEntity("sun");
        test.world().emplace<render::DirectionalLight>(
            sun, render::DirectionalLight{.direction = Vec3(0.0f, -1.0f, 0.0f),
                                          .color = Vec3(1.0f),
                                          .intensity = 1.0f,
                                          .ambient = Vec3(0.1f)});
        const ecs::Entity ground = test.scene().createEntity("ground");
        test.world().emplace<render::MeshRenderer>(
            ground, test.renderer().createMesh(assets::makePlane(20.0f)),
            test.renderer().createMaterial({}));
        const ecs::Entity cube = test.scene().createEntity("cube");
        test.world().get<scene::Transform>(cube).position = Vec3(0.0f, 3.0f, 0.0f);
        test.world().get<scene::Transform>(cube).scale = Vec3(2.0f);
        test.world().emplace<render::MeshRenderer>(
            cube, test.renderer().createMesh(assets::makeCube()), test.renderer().createMaterial({}));

        const std::filesystem::path path =
            std::filesystem::temp_directory_path() / "phi_tests_shadows.png";
        test.engine->tick();  // world transforms
        test.renderer().requestScreenshot(path);
        test.engine->tick();
        const auto png = fs::readBinaryFile(path);
        std::filesystem::remove(path);
        const auto image = png ? assets::decodePng(*png) : Result<assets::ImageData>{};
        if (!image || test.device().validationErrorCount() != 0) {
            return {-2, -2};
        }

        // Where two ground points land on screen.
        const render::CameraData view = render::makeCameraData(
            test.world().get<scene::WorldTransform>(camera).matrix, lens,
            static_cast<f32>(image->width) / static_cast<f32>(image->height));
        const auto brightness = [&](const Vec3& point) {
            const Vec4 clip = view.viewProjection * Vec4(point, 1.0f);
            const u32 x = static_cast<u32>((clip.x / clip.w * 0.5f + 0.5f) * static_cast<f32>(image->width));
            const u32 y = static_cast<u32>((clip.y / clip.w * 0.5f + 0.5f) * static_cast<f32>(image->height));
            return static_cast<int>(image->pixels[(y * image->width + x) * 4]);
        };
        // Under the cube, near its front edge (seen past the cube), and well
        // away from it.
        return {brightness(Vec3(0.0f, 0.0f, 0.8f)), brightness(Vec3(5.0f, 0.0f, 5.0f))};
    };

    const auto [shadowed, lit] = render(true);
    if (shadowed == -1) {
        GTEST_SKIP() << "Vulkan is not available here";
    }
    ASSERT_NE(shadowed, -2) << "capture failed or validation errors";
    EXPECT_LT(shadowed * 2, lit) << "shadowed " << shadowed << ", lit " << lit;

    // Without shadows, both points are lit alike.
    const auto [first, second] = render(false);
    EXPECT_NEAR(first, second, 6);

    // From three times as far (about 42 m), a far cascade holds the shadow.
    const auto [farShadowed, farLit] = render(true, 3.0f);
    ASSERT_GE(farShadowed, 0);
    EXPECT_LT(farShadowed * 2, farLit) << "shadowed " << farShadowed << ", lit " << farLit;
}

TEST(VulkanHeadless, HdrKeepsLightAboveWhiteForToneMapping) {
    // Center pixel (red channel) of a white face lit head-on by a sun of
    // intensity 2: twice what an 8-bit target can hold.
    const auto render = [](std::string_view tonemap, std::string_view exposure) -> int {
        Config config;
        config.set("rhi.validation", "true");
        config.set("renderer.hdr", "true");
        config.set("renderer.tonemap", tonemap);
        config.set("renderer.exposure", exposure);
        config.set("renderer.bloom", "false");  // exact tone mapping values
        log::setLevel(log::Level::Warn);
        TestEngine test({"window_null", "rhi_vulkan", "renderer_forward"}, config);
        log::setLevel(log::Level::Info);
        if (!test.ready()) {
            return -1;
        }
        test.populate(0);  // camera at z = 6, looking down -Z
        const ecs::Entity sun = test.scene().createEntity("sun");
        test.world().emplace<render::DirectionalLight>(
            sun, render::DirectionalLight{.direction = Vec3(0.0f, 0.0f, -1.0f),
                                          .color = Vec3(1.0f),
                                          .intensity = 2.0f,
                                          .ambient = Vec3(0.0f)});
        render::MaterialDesc white;
        white.specular = 0.0f;
        const ecs::Entity cube = test.scene().createEntity("cube");
        test.world().emplace<render::MeshRenderer>(cube, test.renderer().createMesh(assets::makeCube()),
                                                   test.renderer().createMaterial(white));

        const std::filesystem::path path = std::filesystem::temp_directory_path() / "phi_tests_hdr.png";
        test.renderer().requestScreenshot(path);
        test.engine->tick();
        const auto png = fs::readBinaryFile(path);
        std::filesystem::remove(path);
        const auto image = png ? assets::decodePng(*png) : Result<assets::ImageData>{};
        if (!image || test.device().validationErrorCount() != 0) {
            return -2;
        }
        return image->pixels[(image->height / 2 * image->width + image->width / 2) * 4];
    };

    const int halfExposure = render("none", "0.25");
    if (halfExposure == -1) {
        GTEST_SKIP() << "Vulkan is not available here";
    }
    // 2.0 * 0.25 = 0.5 linear, 188 in sRGB. Had the scene pass clipped at
    // 1.0, it would be 0.25 linear (137).
    EXPECT_NEAR(halfExposure, 188, 3);

    // Without tone mapping 2.0 clips to white; ACES rolls it off below.
    EXPECT_EQ(render("none", "1"), 255);
    const int aces = render("aces", "1");
    EXPECT_GT(aces, 230);
    EXPECT_LT(aces, 252);
}

TEST(VulkanHeadless, EmissiveSurfacesShineInTheDark) {
    Config config;
    config.set("rhi.validation", "true");
    log::setLevel(log::Level::Warn);
    TestEngine test({"window_null", "rhi_vulkan", "renderer_forward"}, config);
    log::setLevel(log::Level::Info);
    if (!test.ready()) {
        GTEST_SKIP() << "Vulkan is not available here: " << test.loadError << test.initError;
    }
    test.renderer().setClearColor(Vec4(0.0f, 0.0f, 0.0f, 1.0f));
    test.populate(0);
    const ecs::Entity sun = test.scene().createEntity("sun");  // no light at all
    test.world().emplace<render::DirectionalLight>(sun).intensity = 0.0f;
    test.world().get<render::DirectionalLight>(sun).ambient = Vec3(0.0f);

    render::MaterialDesc glowing;
    glowing.emissive = Vec3(0.5f, 0.0f, 0.0f);
    const ecs::Entity cube = test.scene().createEntity("cube");
    test.world().emplace<render::MeshRenderer>(cube, test.renderer().createMesh(assets::makeCube()),
                                               test.renderer().createMaterial(glowing));

    const std::filesystem::path path = std::filesystem::temp_directory_path() / "phi_tests_emissive.png";
    test.renderer().requestScreenshot(path);
    test.engine->tick();
    const auto png = fs::readBinaryFile(path);
    std::filesystem::remove(path);
    ASSERT_TRUE(png.has_value());
    const auto image = assets::decodePng(*png);
    ASSERT_TRUE(image.has_value()) << image.error().message;
    const u8* center = image->pixels.data() + (image->height / 2 * image->width + image->width / 2) * 4;
    EXPECT_NEAR(center[0], 188, 3);  // 0.5 linear, encoded as sRGB
    EXPECT_EQ(center[1], 0);
    EXPECT_EQ(test.device().validationErrorCount(), 0u);
}

TEST(VulkanHeadless, NormalMapsBendTheLighting) {
    // Center pixel (red) of a white face lit head-on, through a normal map
    // tilting every normal 45 degrees toward +U.
    const auto render = [](f32 strength, Vec3 lightDirection) -> int {
        Config config;
        config.set("rhi.validation", "true");
        log::setLevel(log::Level::Warn);
        TestEngine test({"window_null", "rhi_vulkan", "renderer_forward"}, config);
        log::setLevel(log::Level::Info);
        if (!test.ready()) {
            return -1;
        }
        test.populate(0);  // camera at z = 6, looking down -Z
        const ecs::Entity sun = test.scene().createEntity("sun");
        test.world().emplace<render::DirectionalLight>(
            sun, render::DirectionalLight{.direction = lightDirection,
                                          .color = Vec3(1.0f),
                                          .intensity = 1.0f,
                                          .ambient = Vec3(0.0f)});
        // (sin 45, 0, cos 45) encoded in 0..255.
        const u8 tilted = static_cast<u8>(std::lround((0.70710678f * 0.5f + 0.5f) * 255.0f));
        render::MaterialDesc bumpy;
        bumpy.specular = 0.0f;
        bumpy.normalStrength = strength;
        bumpy.normalMap = test.renderer().createTexture(
            assets::makeSolidImage(4, 4, {tilted, 128, tilted, 255}), render::TextureColorSpace::Linear);
        const ecs::Entity cube = test.scene().createEntity("cube");
        test.world().emplace<render::MeshRenderer>(cube, test.renderer().createMesh(assets::makeCube()),
                                                   test.renderer().createMaterial(bumpy));

        const std::filesystem::path path = std::filesystem::temp_directory_path() / "phi_tests_normal_map.png";
        test.renderer().requestScreenshot(path);
        test.engine->tick();
        const auto png = fs::readBinaryFile(path);
        std::filesystem::remove(path);
        const auto image = png ? assets::decodePng(*png) : Result<assets::ImageData>{};
        if (!image || test.device().validationErrorCount() != 0) {
            return -2;
        }
        return image->pixels[(image->height / 2 * image->width + image->width / 2) * 4];
    };

    const Vec3 headOn(0.0f, 0.0f, -1.0f);
    const int bent = render(1.0f, headOn);
    if (bent == -1) {
        GTEST_SKIP() << "Vulkan is not available here";
    }
    // cos 45 = 0.707 linear, 219 in sRGB.
    EXPECT_NEAR(bent, 219, 4);
    EXPECT_EQ(render(0.0f, headOn), 255);  // strength 0: the flat surface, fully lit

    // Light coming from +X+Z faces the bent normals (+U is +X on the front
    // face): full light. A flipped tangent would face away and stay black.
    const Vec3 fromRight = glm::normalize(Vec3(-1.0f, 0.0f, -1.0f));
    EXPECT_EQ(render(1.0f, fromRight), 255);
    EXPECT_NEAR(render(0.0f, fromRight), 219, 4);
}

TEST(VulkanHeadless, DebugLinesShowUnlessHidden) {
    Config config;
    config.set("rhi.validation", "true");
    log::setLevel(log::Level::Warn);
    TestEngine test({"window_null", "rhi_vulkan", "renderer_forward"}, config);
    log::setLevel(log::Level::Info);
    if (!test.ready()) {
        GTEST_SKIP() << "Vulkan is not available here: " << test.loadError << test.initError;
    }
    test.renderer().setClearColor(Vec4(0.0f, 0.0f, 0.0f, 1.0f));
    test.populate(0);  // camera at z = 6, looking down -Z
    auto& debug = test.engine->services().get<render::DebugDraw>();

    const auto capture = [&]() -> assets::ImageData {
        const std::filesystem::path path = std::filesystem::temp_directory_path() / "phi_tests_debug.png";
        // A horizontal red line through the middle of the view, behind z = 0.
        debug.line(Vec3(-3.0f, 0.0f, -1.0f), Vec3(3.0f, 0.0f, -1.0f), Vec4(1.0f, 0.0f, 0.0f, 1.0f));
        test.renderer().requestScreenshot(path);
        test.engine->tick();
        const auto png = fs::readBinaryFile(path);
        std::filesystem::remove(path);
        auto image = png ? assets::decodePng(*png) : Result<assets::ImageData>{};
        return image ? *image : assets::ImageData{};
    };
    // Brightest red in the center column: the 1-pixel line may fall on
    // either row around the middle.
    const auto redAtCenter = [](const assets::ImageData& image) {
        int best = 0;
        for (u32 y = image.height / 2 - 2; y <= image.height / 2 + 2; ++y) {
            best = std::max<int>(best, image.pixels[(y * image.width + image.width / 2) * 4]);
        }
        return best;
    };

    const assets::ImageData visible = capture();
    ASSERT_TRUE(visible.valid());
    EXPECT_GT(redAtCenter(visible), 200);

    // A cube in front of the line hides it.
    render::MaterialDesc dark;
    dark.baseColor = Vec4(0.0f, 0.0f, 0.0f, 1.0f);
    dark.specular = 0.0f;
    const ecs::Entity cube = test.scene().createEntity("cube");
    test.world().emplace<render::MeshRenderer>(cube, test.renderer().createMesh(assets::makeCube()),
                                               test.renderer().createMaterial(dark));
    test.engine->tick();  // world transforms
    const assets::ImageData hidden = capture();
    ASSERT_TRUE(hidden.valid());
    EXPECT_LT(redAtCenter(hidden), 20);
    EXPECT_EQ(test.device().validationErrorCount(), 0u);
}

TEST(VulkanHeadless, BloomSpreadsBrightLight) {
    // Red level just outside a small, very bright emissive cube.
    const auto haloAround = [](bool bloom) -> int {
        Config config;
        config.set("rhi.validation", "true");
        config.set("renderer.hdr", "true");
        config.set("renderer.tonemap", "none");
        config.set("renderer.bloom", bloom ? "true" : "false");
        config.set("renderer.bloom_intensity", "0.2");
        log::setLevel(log::Level::Warn);
        TestEngine test({"window_null", "rhi_vulkan", "renderer_forward"}, config);
        log::setLevel(log::Level::Info);
        if (!test.ready()) {
            return -1;
        }
        test.renderer().setClearColor(Vec4(0.0f, 0.0f, 0.0f, 1.0f));
        test.populate(0);  // camera at z = 6, looking down -Z
        const ecs::Entity sun = test.scene().createEntity("sun");
        test.world().emplace<render::DirectionalLight>(sun).intensity = 0.0f;
        test.world().get<render::DirectionalLight>(sun).ambient = Vec3(0.0f);
        render::MaterialDesc blazing;
        blazing.emissive = Vec3(50.0f, 0.0f, 0.0f);
        const ecs::Entity cube = test.scene().createEntity("cube");
        test.world().get<scene::Transform>(cube).scale = Vec3(0.5f);
        test.world().emplace<render::MeshRenderer>(cube, test.renderer().createMesh(assets::makeCube()),
                                                   test.renderer().createMaterial(blazing));

        const std::filesystem::path path = std::filesystem::temp_directory_path() / "phi_tests_bloom.png";
        test.engine->tick();  // world transforms
        test.renderer().requestScreenshot(path);
        test.engine->tick();
        const auto png = fs::readBinaryFile(path);
        std::filesystem::remove(path);
        const auto image = png ? assets::decodePng(*png) : Result<assets::ImageData>{};
        if (!image || test.device().validationErrorCount() != 0) {
            return -2;
        }
        // The cube spans about +-15 pixels around the center at this size;
        // sample 40 pixels to the right of it, on the background.
        return image->pixels[(image->height / 2 * image->width + image->width / 2 + 40) * 4];
    };

    const int withBloom = haloAround(true);
    if (withBloom == -1) {
        GTEST_SKIP() << "Vulkan is not available here";
    }
    ASSERT_NE(withBloom, -2) << "capture failed or validation errors";
    EXPECT_EQ(haloAround(false), 0);  // plain black background
    EXPECT_GT(withBloom, 20);         // the glow reaches past the edge
}

TEST(VulkanHeadless, FxaaSmoothsEdges) {
    // Pixels partly red along the edges of a tilted, uniformly red square.
    const auto partialPixels = [](std::string_view antialiasing) -> int {
        Config config;
        config.set("rhi.validation", "true");
        config.set("renderer.hdr", "true");
        config.set("renderer.tonemap", "none");
        config.set("renderer.bloom", "false");
        config.set("renderer.antialiasing", antialiasing);
        log::setLevel(log::Level::Warn);
        TestEngine test({"window_null", "rhi_vulkan", "renderer_forward"}, config);
        log::setLevel(log::Level::Info);
        if (!test.ready()) {
            return -1;
        }
        test.renderer().setClearColor(Vec4(0.0f, 0.0f, 0.0f, 1.0f));
        test.populate(0);
        const ecs::Entity sun = test.scene().createEntity("sun");  // flat lighting
        test.world().emplace<render::DirectionalLight>(sun).intensity = 0.0f;
        test.world().get<render::DirectionalLight>(sun).ambient = Vec3(1.0f);
        render::MaterialDesc red;
        red.baseColor = Vec4(1.0f, 0.0f, 0.0f, 1.0f);
        red.specular = 0.0f;
        const ecs::Entity cube = test.scene().createEntity("cube");
        test.world().get<scene::Transform>(cube).rotation = glm::angleAxis(0.5f, Vec3(0.0f, 0.0f, 1.0f));
        test.world().emplace<render::MeshRenderer>(cube, test.renderer().createMesh(assets::makeCube(2.0f)),
                                                   test.renderer().createMaterial(red));

        const std::filesystem::path path = std::filesystem::temp_directory_path() / "phi_tests_fxaa.png";
        test.engine->tick();
        test.renderer().requestScreenshot(path);
        test.engine->tick();
        const auto png = fs::readBinaryFile(path);
        std::filesystem::remove(path);
        const auto image = png ? assets::decodePng(*png) : Result<assets::ImageData>{};
        if (!image || test.device().validationErrorCount() != 0) {
            return -2;
        }
        int partial = 0;
        for (usize i = 0; i < image->pixels.size(); i += 4) {
            partial += image->pixels[i] > 25 && image->pixels[i] < 230 ? 1 : 0;
        }
        return partial;
    };

    const int aliased = partialPixels("none");
    if (aliased == -1) {
        GTEST_SKIP() << "Vulkan is not available here";
    }
    const int smoothed = partialPixels("fxaa");
    ASSERT_GE(smoothed, 0) << "capture failed or validation errors";
    EXPECT_GT(smoothed, aliased * 3 + 50) << "aliased " << aliased << ", fxaa " << smoothed;
}

TEST(VulkanHeadless, SpotLightsLightOnlyTheirCone) {
    // Center pixel (red) of a cube lit only by a spot light at z = 3.
    const auto render = [](const Quat& aim, f32 outerAngle) -> int {
        Config config;
        config.set("rhi.validation", "true");
        log::setLevel(log::Level::Warn);
        TestEngine test({"window_null", "rhi_vulkan", "renderer_forward"}, config);
        log::setLevel(log::Level::Info);
        if (!test.ready()) {
            return -1;
        }
        test.renderer().setClearColor(Vec4(0.0f, 0.0f, 0.0f, 1.0f));
        test.populate(0);  // camera at z = 6, looking down -Z
        const ecs::Entity sun = test.scene().createEntity("sun");
        test.world().emplace<render::DirectionalLight>(sun).intensity = 0.0f;
        test.world().get<render::DirectionalLight>(sun).ambient = Vec3(0.0f);
        render::MaterialDesc white;
        white.specular = 0.0f;
        const ecs::Entity cube = test.scene().createEntity("cube");
        test.world().emplace<render::MeshRenderer>(cube, test.renderer().createMesh(assets::makeCube()),
                                                   test.renderer().createMaterial(white));
        const ecs::Entity spot = test.scene().createEntity("spot");
        test.world().get<scene::Transform>(spot).position = Vec3(0.0f, 0.0f, 3.0f);
        test.world().get<scene::Transform>(spot).rotation = aim;  // -Z looks at the cube
        render::SpotLight light;
        light.color = Vec3(1.0f, 0.0f, 0.0f);
        light.intensity = 6.0f;
        light.innerAngle = outerAngle * 0.5f;
        light.outerAngle = outerAngle;
        test.world().emplace<render::SpotLight>(spot, light);

        const std::filesystem::path path = std::filesystem::temp_directory_path() / "phi_tests_spot.png";
        test.engine->tick();
        test.renderer().requestScreenshot(path);
        test.engine->tick();
        const auto png = fs::readBinaryFile(path);
        std::filesystem::remove(path);
        const auto image = png ? assets::decodePng(*png) : Result<assets::ImageData>{};
        if (!image || test.device().validationErrorCount() != 0) {
            return -2;
        }
        return image->pixels[(image->height / 2 * image->width + image->width / 2) * 4];
    };

    const Quat atCube(1.0f, 0.0f, 0.0f, 0.0f);
    const int lit = render(atCube, glm::radians(30.0f));
    if (lit == -1) {
        GTEST_SKIP() << "Vulkan is not available here";
    }
    EXPECT_GT(lit, 150);
    // Turned away, or with a cone too narrow to reach the center: dark.
    EXPECT_LT(render(glm::angleAxis(glm::radians(90.0f), Vec3(0.0f, 1.0f, 0.0f)), glm::radians(30.0f)), 10);
    EXPECT_LT(render(glm::angleAxis(glm::radians(40.0f), Vec3(1.0f, 0.0f, 0.0f)), glm::radians(10.0f)), 10);
}

TEST(VulkanHeadless, MeasuresGpuTimePerDebugGroup) {
    Config config;
    config.set("rhi.validation", "true");
    config.set("renderer.shadows", "true");
    config.set("renderer.hdr", "true");
    log::setLevel(log::Level::Warn);
    TestEngine test({"window_null", "rhi_vulkan", "renderer_forward"}, config);
    log::setLevel(log::Level::Info);
    if (!test.ready()) {
        GTEST_SKIP() << "Vulkan is not available here: " << test.loadError << test.initError;
    }
    test.populate(3);
    for (int i = 0; i < 4; ++i) {  // timings come back once a frame slot is reused
        test.engine->tick();
    }
    const std::vector<rhi::GpuTiming> timings = test.device().lastGpuTimings();
    if (timings.empty()) {
        GTEST_SKIP() << "this GPU's graphics queue has no timestamps";
    }
    // The whole frame first, then its passes inside it.
    EXPECT_EQ(timings.front().name, "frame");
    EXPECT_EQ(timings.front().depth, 0u);
    f64 passes = 0.0;
    std::vector<std::string> names;
    for (usize i = 1; i < timings.size(); ++i) {
        EXPECT_GE(timings[i].depth, 1u);
        EXPECT_GE(timings[i].milliseconds, 0.0);
        if (timings[i].depth == 1) {
            passes += timings[i].milliseconds;
        }
        names.push_back(timings[i].name);
    }
    for (const char* pass : {"shadows", "scene", "forward.meshes", "tonemap"}) {
        EXPECT_NE(std::find(names.begin(), names.end(), pass), names.end()) << pass;
    }
    EXPECT_GT(timings.front().milliseconds, 0.0);
    EXPECT_LE(passes, timings.front().milliseconds * 1.001 + 1e-3);
    EXPECT_EQ(test.device().validationErrorCount(), 0u);
    test.engine->shutdown();
}

TEST(VulkanHeadless, OverlayLinesLandUntouchedOnTheFinalImage) {
    // HDR, tone mapping and FXAA all on: overlay lines come after them.
    Config config;
    config.set("rhi.validation", "true");
    config.set("renderer.hdr", "true");
    log::setLevel(log::Level::Warn);
    TestEngine test({"window_null", "rhi_vulkan", "renderer_forward"}, config);
    log::setLevel(log::Level::Info);
    if (!test.ready()) {
        GTEST_SKIP() << "Vulkan is not available here: " << test.loadError << test.initError;
    }
    test.renderer().setClearColor(Vec4(0.2f, 0.2f, 0.2f, 1.0f));
    test.populate(3);  // cubes in the middle: the line crosses them too
    auto& debug = test.engine->services().get<render::DebugDraw>();
    // A filled panel the line crosses: drawn first, under it.
    debug.screenRect(Vec2(140.0f, 90.0f), Vec2(180.0f, 120.0f), Vec4(0.0f, 0.0f, 1.0f, 1.0f));
    debug.screenLine(Vec2(0.0f, 100.0f), Vec2(320.0f, 100.0f), Vec4(1.0f, 0.0f, 0.0f, 1.0f));
    debug.screenText(Vec2(4.0f, 4.0f), "FPS", 12.0f, Vec4(0.0f, 1.0f, 0.0f, 1.0f));
    // Text, then a panel drawn over it (a console over a game's HUD): the
    // panel hides the text, and text drawn after it shows on top again.
    debug.screenText(Vec2(200.0f, 150.0f), "HIDDEN", 12.0f, Vec4(0.0f, 1.0f, 0.0f, 1.0f));
    debug.screenRect(Vec2(195.0f, 145.0f), Vec2(300.0f, 170.0f), Vec4(0.0f, 0.0f, 0.0f, 1.0f));
    debug.screenLine(Vec2(195.0f, 165.0f), Vec2(300.0f, 165.0f), Vec4(1.0f, 1.0f, 0.0f, 1.0f));

    // A later panel must cover older lettering, including its strokes.
    debug.screenText({210, 4}, "HIDDEN", 12, Vec4(1, 0, 0, 1));
    debug.nextOverlayLayer();
    debug.nextOverlayLayer();
    ASSERT_EQ(debug.overlayBoundaries().size(), 1u);
    debug.screenRect({200, 1}, {319, 26}, Vec4(0, 0, 1, 1));
    debug.screenLine({200, 22}, {319, 22}, Vec4(0, 1, 0, 1));

    const std::filesystem::path path = std::filesystem::temp_directory_path() / "phi_tests_overlay.png";
    test.renderer().requestScreenshot(path);
    test.engine->tick();
    const auto png = fs::readBinaryFile(path);
    std::filesystem::remove(path);
    ASSERT_TRUE(png.has_value());
    const auto image = assets::decodePng(*png);
    ASSERT_TRUE(image.has_value());
    const auto pixel = [&](u32 x, u32 y) { return image->pixels.data() + (y * image->width + x) * 4; };

    // Exactly one row of pure red, over background and cubes alike.
    for (const u32 x : {10u, 160u, 310u}) {
        const u8* on = pixel(x, 100);
        EXPECT_EQ(on[0], 255) << x;
        EXPECT_EQ(on[1], 0) << x;
        EXPECT_EQ(on[2], 0) << x;
        EXPECT_LT(pixel(x, 98)[0], 250) << x;  // not smeared by FXAA
    }
    // The panel is solid blue, under the line.
    const u8* panel = pixel(160, 112);
    EXPECT_EQ(panel[0], 0);
    EXPECT_EQ(panel[2], 255);
    EXPECT_EQ(pixel(160, 100)[0], 255);  // the line on top of it
    EXPECT_EQ(pixel(160, 100)[2], 0);
    EXPECT_LT(pixel(185, 112)[2], 250);  // and nothing beyond its edge

    // The text's top-left glyph stroke (the F's stem) is pure green.
    int green = 0;
    for (u32 y = 4; y <= 16; ++y) {
        green += pixel(4, y)[1] == 255 && pixel(4, y)[0] == 0;
    }
    EXPECT_GE(green, 10);
    for (u32 y = 2; y < 20; ++y) {
        for (u32 x = 201; x < 318; ++x) {
            ASSERT_EQ(pixel(x, y)[2], 255) << x << "," << y;
        }
    }
    EXPECT_EQ(pixel(250, 22)[1], 255);
    EXPECT_TRUE(debug.overlayBoundaries().empty());

    // Nothing of the covered text shows through the panel drawn after it.
    for (u32 y = 146; y <= 163; ++y) {
        for (u32 x = 196; x <= 299; ++x) {
            ASSERT_LT(pixel(x, y)[1], 8) << x << ", " << y;
        }
    }
    EXPECT_EQ(pixel(250, 165)[0], 255);  // the line drawn after the panel
    EXPECT_EQ(pixel(250, 165)[1], 255);
    EXPECT_EQ(test.device().validationErrorCount(), 0u);
    test.engine->shutdown();
}

TEST(VulkanHeadless, SpotLightsCastShadows) {
    // A spot straight down onto the ground, a cube floating in its cone, no
    // sun: the ground under the cube is dark only if the spot casts shadows.
    const auto render = [](bool castShadows) -> std::pair<int, int> {
        Config config;
        config.set("rhi.validation", "true");
        config.set("renderer.shadows", "true");
        log::setLevel(log::Level::Warn);
        TestEngine test({"window_null", "rhi_vulkan", "renderer_forward"}, config);
        log::setLevel(log::Level::Info);
        if (!test.ready()) {
            return {-1, -1};
        }
        const ecs::Entity camera = test.scene().createEntity("camera");
        const render::Camera lens;
        test.world().emplace<render::Camera>(camera, lens);
        scene::Transform& eye = test.world().get<scene::Transform>(camera);
        eye.position = Vec3(0.0f, 8.0f, 8.0f);
        eye.rotation = glm::quatLookAt(glm::normalize(Vec3(0.0f, -1.0f, -1.0f)), Vec3(0.0f, 1.0f, 0.0f));

        // A sun turned off: otherwise the renderer lights the scene with a default one.
        test.world().emplace<render::DirectionalLight>(
            test.scene().createEntity("sun"),
            render::DirectionalLight{.intensity = 0.0f, .ambient = Vec3(0.0f), .castShadows = false});
        const ecs::Entity spot = test.scene().createEntity("spot");
        scene::Transform& lamp = test.world().get<scene::Transform>(spot);
        lamp.position = Vec3(0.0f, 6.0f, 0.0f);
        lamp.rotation = glm::quatLookAt(Vec3(0.0f, -1.0f, 0.0f), Vec3(0.0f, 0.0f, -1.0f));  // -Z points down
        test.world().emplace<render::SpotLight>(spot, render::SpotLight{.color = Vec3(1.0f),
                                                                       .intensity = 1.0f,
                                                                       .range = 20.0f,
                                                                       .innerAngle = glm::radians(35.0f),
                                                                       .outerAngle = glm::radians(45.0f),
                                                                       .castShadows = castShadows});
        test.world().emplace<render::MeshRenderer>(test.scene().createEntity("ground"),
                                                   test.renderer().createMesh(assets::makePlane(20.0f)),
                                                   test.renderer().createMaterial({}));
        const ecs::Entity cube = test.scene().createEntity("cube");
        test.world().get<scene::Transform>(cube).position = Vec3(0.0f, 3.0f, 0.0f);
        test.world().emplace<render::MeshRenderer>(cube, test.renderer().createMesh(assets::makeCube()),
                                                   test.renderer().createMaterial({}));

        const std::filesystem::path path = std::filesystem::temp_directory_path() / "phi_tests_spot_shadows.png";
        test.engine->tick();
        test.renderer().requestScreenshot(path);
        test.engine->tick();
        const auto png = fs::readBinaryFile(path);
        std::filesystem::remove(path);
        const auto image = png ? assets::decodePng(*png) : Result<assets::ImageData>{};
        if (!image || test.device().validationErrorCount() != 0) {
            return {-2, -2};
        }
        const render::CameraData view = render::makeCameraData(
            test.world().get<scene::WorldTransform>(camera).matrix, lens,
            static_cast<f32>(image->width) / static_cast<f32>(image->height));
        const auto brightness = [&](const Vec3& point) {
            const Vec4 clip = view.viewProjection * Vec4(point, 1.0f);
            const u32 x = static_cast<u32>((clip.x / clip.w * 0.5f + 0.5f) * static_cast<f32>(image->width));
            const u32 y = static_cast<u32>((clip.y / clip.w * 0.5f + 0.5f) * static_cast<f32>(image->height));
            return static_cast<int>(image->pixels[(y * image->width + x) * 4]);
        };
        // Under the cube (its shadow: the cone from 6 m up through a 1 m cube
        // 3 m below covers 2 m of ground), and lit ground beside it.
        return {brightness(Vec3(0.5f, 0.0f, 0.0f)), brightness(Vec3(2.0f, 0.0f, 0.0f))};
    };

    const auto [shadowed, beside] = render(true);
    if (shadowed == -1) {
        GTEST_SKIP() << "Vulkan is not available here";
    }
    ASSERT_GE(shadowed, 0) << "capture failed or validation errors";
    EXPECT_LT(shadowed, 8);  // no ambient: full shadow is black
    EXPECT_GT(beside, 40);
    const auto [unblocked, besideAgain] = render(false);
    EXPECT_GE(unblocked, besideAgain);  // without shadows, the light passes through the cube
}

TEST(VulkanHeadless, ParticlesGlowWhereTheyAre) {
    Config config;
    config.set("rhi.validation", "true");
    log::setLevel(log::Level::Warn);
    TestEngine test({"window_null", "rhi_vulkan", "renderer_forward"}, config);
    log::setLevel(log::Level::Info);
    if (!test.ready()) {
        GTEST_SKIP() << "Vulkan is not available here: " << test.loadError << test.initError;
    }
    test.renderer().setClearColor(Vec4(0.0f, 0.0f, 0.0f, 1.0f));
    test.populate(0);  // camera at z = 6 looking at the origin
    // A still cloud of orange sparks at the origin.
    particles::ParticleEmitter sparks;
    sparks.rate = 0.0f;
    sparks.burst = 30;
    sparks.speed = 0.0f;
    sparks.emitRadius = 0.2f;
    sparks.gravity = Vec3(0.0f);
    sparks.lifetime = 10.0f;
    // Dim each: they add up (without HDR, past 1 everything turns white).
    sparks.startColor = sparks.endColor = Vec4(0.25f, 0.12f, 0.03f, 1.0f);
    sparks.startSize = sparks.endSize = 0.3f;
    test.world().emplace<particles::ParticleEmitter>(test.scene().createEntity("sparks"), sparks);
    particles::updateParticles(test.world(), 0.0f);  // the burst (Application does this each frame)

    const std::filesystem::path path = std::filesystem::temp_directory_path() / "phi_tests_particles.png";
    test.engine->tick();
    test.renderer().requestScreenshot(path);
    test.engine->tick();
    const auto png = fs::readBinaryFile(path);
    std::filesystem::remove(path);
    ASSERT_TRUE(png.has_value());
    const auto image = assets::decodePng(*png);
    ASSERT_TRUE(image.has_value());
    const u8* center = image->pixels.data() + ((image->height / 2) * image->width + image->width / 2) * 4;
    const u8* corner = image->pixels.data() + (4 * image->width + 4) * 4;
    EXPECT_GT(center[0], 150);         // added up: bright
    EXPECT_GT(center[0], center[2]);   // and orange
    EXPECT_LT(corner[0], 10);          // nothing far from them
    EXPECT_EQ(test.device().validationErrorCount(), 0u);
    test.engine->shutdown();
}

TEST(VulkanHeadless, PbrMetallicRoughnessOcclusionAndEmissiveMapsWork) {
    const auto capturePixel = [](const render::MaterialDesc& mat, const render::DirectionalLight& sunLight,
                                 const std::function<void(render::IRenderer&, render::MaterialDesc&)>& setupTex = {})
        -> std::optional<std::array<u8, 4>> {
        Config config;
        config.set("rhi.validation", "true");
        config.set("renderer.hdr", "true");
        config.set("renderer.tonemap", "none");
        config.set("renderer.bloom", "false");
        config.set("renderer.antialiasing", "none");
        log::setLevel(log::Level::Warn);
        TestEngine test({"window_null", "rhi_vulkan", "renderer_forward"}, config);
        log::setLevel(log::Level::Info);
        if (!test.ready()) {
            return std::nullopt;
        }
        test.renderer().setClearColor(Vec4(0.0f, 0.0f, 0.0f, 1.0f));
        test.populate(0);  // camera at z = 6 looking down -Z
        const ecs::Entity sun = test.scene().createEntity("sun");
        test.world().emplace<render::DirectionalLight>(sun, sunLight);
        render::MaterialDesc desc = mat;
        if (setupTex) {
            setupTex(test.renderer(), desc);
        }
        const ecs::Entity cube = test.scene().createEntity("cube");
        test.world().emplace<render::MeshRenderer>(cube, test.renderer().createMesh(assets::makeCube(2.0f)),
                                                   test.renderer().createMaterial(desc));
        const std::filesystem::path path = std::filesystem::temp_directory_path() / "phi_tests_pbr.png";
        test.engine->tick();
        test.renderer().requestScreenshot(path);
        test.engine->tick();
        const auto png = fs::readBinaryFile(path);
        std::filesystem::remove(path);
        const auto image = png ? assets::decodePng(*png) : Result<assets::ImageData>{};
        if (!image || test.device().validationErrorCount() != 0) {
            return std::array<u8, 4>{0, 0, 0, 0};
        }
        const u8* c = image->pixels.data() + ((image->height / 2) * image->width + image->width / 2) * 4;
        return std::array<u8, 4>{c[0], c[1], c[2], c[3]};
    };

    // 1) Roughness controls GGX specular peak under head-on lighting.
    const render::DirectionalLight headOn{
        .direction = Vec3(0.0f, 0.0f, -1.0f), .color = Vec3(1.0f), .intensity = 0.6f, .ambient = Vec3(0.0f)};
    render::MaterialDesc smoothDielectric;
    smoothDielectric.baseColor = Vec4(0.2f, 0.2f, 0.2f, 1.0f);
    smoothDielectric.roughness = 0.15f;
    const auto smoothPx = capturePixel(smoothDielectric, headOn);
    if (!smoothPx) {
        GTEST_SKIP() << "Vulkan is not available here";
    }
    render::MaterialDesc roughDielectric = smoothDielectric;
    roughDielectric.roughness = 0.95f;
    const auto roughPx = capturePixel(roughDielectric, headOn);
    ASSERT_TRUE(roughPx.has_value());
    EXPECT_GT((*smoothPx)[0], (*roughPx)[0] + 40);

    // 2) Conductor (metallic = 1) tints its specular highlight by baseColor (gold: R > G > B),
    //    and metallicRoughnessMap (G = roughness, B = metallic) modulates scalar values.
    const render::DirectionalLight gentleHeadOn{
        .direction = Vec3(0.0f, 0.0f, -1.0f), .color = Vec3(1.0f), .intensity = 0.15f, .ambient = Vec3(0.0f)};
    render::MaterialDesc gold;
    gold.baseColor = Vec4(1.0f, 0.7f, 0.15f, 1.0f);
    gold.metallic = 1.0f;
    gold.roughness = 0.55f;
    const auto goldPx = capturePixel(gold, gentleHeadOn);
    ASSERT_TRUE(goldPx.has_value());
    EXPECT_GT((*goldPx)[0], (*goldPx)[1]);
    EXPECT_GT((*goldPx)[1], (*goldPx)[2]);
    EXPECT_GT((*goldPx)[0], 100);
    // Roughness map with G = 255 (1.0) vs G = 76 (~0.3): smoother map produces brighter specular peak.
    render::MaterialDesc mrMapped;
    mrMapped.baseColor = Vec4(1.0f, 0.7f, 0.15f, 1.0f);
    mrMapped.metallic = 1.0f;
    mrMapped.roughness = 1.0f;
    const auto smoothMapPx = capturePixel(mrMapped, gentleHeadOn, [](render::IRenderer& gfx, render::MaterialDesc& d) {
        d.metallicRoughnessMap =
            gfx.createTexture(assets::makeSolidImage(2, 2, {0, 128, 255, 255}), render::TextureColorSpace::Linear);
    });
    const auto roughMapPx = capturePixel(mrMapped, gentleHeadOn, [](render::IRenderer& gfx, render::MaterialDesc& d) {
        d.metallicRoughnessMap =
            gfx.createTexture(assets::makeSolidImage(2, 2, {0, 255, 255, 255}), render::TextureColorSpace::Linear);
    });
    ASSERT_TRUE(smoothMapPx.has_value() && roughMapPx.has_value());
    EXPECT_GT((*smoothMapPx)[0], (*roughMapPx)[0] + 40);

    // 3) Occlusion map darkens ambient lighting.
    const render::DirectionalLight ambientOnly{
        .direction = Vec3(0.0f, -1.0f, 0.0f), .color = Vec3(0.0f), .intensity = 0.0f, .ambient = Vec3(0.5f)};
    render::MaterialDesc occluded;
    occluded.baseColor = Vec4(1.0f);
    occluded.occlusionStrength = 1.0f;
    const auto darkAo = capturePixel(occluded, ambientOnly, [](render::IRenderer& gfx, render::MaterialDesc& d) {
        d.occlusionMap = gfx.createTexture(assets::makeSolidImage(2, 2, {0, 0, 0, 255}), render::TextureColorSpace::Linear);
    });
    const auto brightAo = capturePixel(occluded, ambientOnly, [](render::IRenderer& gfx, render::MaterialDesc& d) {
        d.occlusionMap = gfx.createTexture(assets::makeSolidImage(2, 2, {255, 255, 255, 255}), render::TextureColorSpace::Linear);
    });
    ASSERT_TRUE(darkAo.has_value() && brightAo.has_value());
    EXPECT_LT((*darkAo)[0], 10);
    EXPECT_GT((*brightAo)[0], 160);

    // 4) Emissive map scales emissive color in total darkness.
    const render::DirectionalLight darkLight{
        .direction = Vec3(0.0f, -1.0f, 0.0f), .color = Vec3(0.0f), .intensity = 0.0f, .ambient = Vec3(0.0f)};
    render::MaterialDesc emissiveMat;
    emissiveMat.emissive = Vec3(1.0f, 1.0f, 1.0f);
    const auto emissivePx = capturePixel(emissiveMat, darkLight, [](render::IRenderer& gfx, render::MaterialDesc& d) {
        d.emissiveMap = gfx.createTexture(assets::makeSolidImage(2, 2, {0, 255, 0, 255}), render::TextureColorSpace::Srgb);
    });
    ASSERT_TRUE(emissivePx.has_value());
    EXPECT_LT((*emissivePx)[0], 5);
    EXPECT_GT((*emissivePx)[1], 240);
    EXPECT_LT((*emissivePx)[2], 5);
}

TEST(VulkanHeadless, AlphaMaskCutsOutSurfaceAndShadows) {
    Config config;
    config.set("rhi.validation", "true");
    config.set("renderer.hdr", "false");
    config.set("renderer.shadows", "true");
    log::setLevel(log::Level::Warn);
    TestEngine test({"window_null", "rhi_vulkan", "renderer_forward"}, config);
    log::setLevel(log::Level::Info);
    if (!test.ready()) {
        GTEST_SKIP() << "Vulkan is not available here: " << test.loadError << test.initError;
    }
    test.renderer().setClearColor(Vec4(0.0f, 0.0f, 0.0f, 1.0f));

    // Camera looks straight down -Y at a receiver plane at y=0, with an alpha-masked
    // frame plane floating at y=2 whose center half is transparent and outer border opaque.
    const ecs::Entity camera = test.scene().createEntity("camera");
    render::Camera lens;
    test.world().emplace<render::Camera>(camera, lens);
    auto& camTransform = test.world().get<scene::Transform>(camera);
    camTransform.position = Vec3(0.0f, 8.0f, 0.01f);
    camTransform.rotation = glm::quatLookAt(glm::normalize(Vec3(0.0f, -1.0f, -0.001f)), Vec3(0.0f, 1.0f, 0.0f));

    const ecs::Entity sun = test.scene().createEntity("sun");
    test.world().emplace<render::DirectionalLight>(
        sun, render::DirectionalLight{.direction = Vec3(0.0f, -1.0f, 0.0f),
                                      .color = Vec3(1.0f),
                                      .intensity = 1.0f,
                                      .ambient = Vec3(0.05f),
                                      .castShadows = true});

    // Receiver ground (white).
    render::MaterialDesc groundMat;
    groundMat.baseColor = Vec4(1.0f);
    groundMat.specular = 0.0f;
    const ecs::Entity ground = test.scene().createEntity("ground");
    test.world().emplace<render::MeshRenderer>(
        ground, test.renderer().createMesh(assets::makePlane(16.0f)), test.renderer().createMaterial(groundMat));

    // Alpha-masked red cutout at y = 2: center 50% has alpha=0, outer frame has alpha=255.
    assets::ImageData cutoutImg;
    cutoutImg.width = 16;
    cutoutImg.height = 16;
    cutoutImg.pixels.resize(16 * 16 * 4);
    for (u32 y = 0; y < 16; ++y) {
        for (u32 x = 0; x < 16; ++x) {
            const bool hole = x >= 4 && x < 12 && y >= 4 && y < 12;
            const usize idx = (y * 16 + x) * 4;
            cutoutImg.pixels[idx + 0] = 255;
            cutoutImg.pixels[idx + 1] = 0;
            cutoutImg.pixels[idx + 2] = 0;
            cutoutImg.pixels[idx + 3] = hole ? 0 : 255;
        }
    }
    render::MaterialDesc cutoutMat;
    cutoutMat.albedo = test.renderer().createTexture(cutoutImg, render::TextureColorSpace::Srgb);
    cutoutMat.alphaMode = render::AlphaMode::Mask;
    cutoutMat.alphaCutoff = 0.5f;
    cutoutMat.specular = 0.0f;
    const ecs::Entity occluder = test.scene().createEntity("occluder");
    test.world().get<scene::Transform>(occluder).position = Vec3(0.0f, 2.0f, 0.0f);
    test.world().emplace<render::MeshRenderer>(
        occluder, test.renderer().createMesh(assets::makePlane(4.0f)), test.renderer().createMaterial(cutoutMat));

    const std::filesystem::path path = std::filesystem::temp_directory_path() / "phi_tests_alpha_mask.png";
    test.engine->tick();
    test.renderer().requestScreenshot(path);
    test.engine->tick();
    const auto png = fs::readBinaryFile(path);
    std::filesystem::remove(path);
    ASSERT_TRUE(png.has_value());
    const auto image = assets::decodePng(*png);
    ASSERT_TRUE(image.has_value());

    // Center looks right through the transparent cutout onto the sunlit white ground:
    // both R and G are high (white, NOT red and NOT in shadow!).
    const u8* center = image->pixels.data() + ((image->height / 2) * image->width + image->width / 2) * 4;
    EXPECT_GT(center[0], 200);
    EXPECT_GT(center[1], 200);
    EXPECT_GT(center[2], 200);
    EXPECT_EQ(test.device().validationErrorCount(), 0u);
}

TEST(VulkanHeadless, DoubleSidedShowsBackFaceLit) {
    const auto captureCenter = [](bool doubleSided) -> int {
        Config config;
        config.set("rhi.validation", "true");
        config.set("renderer.hdr", "false");
        log::setLevel(log::Level::Warn);
        TestEngine test({"window_null", "rhi_vulkan", "renderer_forward"}, config);
        log::setLevel(log::Level::Info);
        if (!test.ready()) {
            return -1;
        }
        test.renderer().setClearColor(Vec4(0.0f, 0.0f, 0.0f, 1.0f));
        test.populate(0);  // camera at z = 6 looking down -Z
        const ecs::Entity sun = test.scene().createEntity("sun");
        test.world().emplace<render::DirectionalLight>(
            sun, render::DirectionalLight{.direction = Vec3(0.0f, 0.0f, -1.0f),
                                          .color = Vec3(1.0f),
                                          .intensity = 1.0f,
                                          .ambient = Vec3(0.0f)});
        // Plane normally faces +Y; rotating -90 deg around X makes its front face -Z (away from camera).
        render::MaterialDesc mat;
        mat.baseColor = Vec4(1.0f);
        mat.specular = 0.0f;
        mat.doubleSided = doubleSided;
        const ecs::Entity card = test.scene().createEntity("card");
        test.world().get<scene::Transform>(card).rotation = glm::angleAxis(glm::radians(-90.0f), Vec3(1.0f, 0.0f, 0.0f));
        test.world().emplace<render::MeshRenderer>(
            card, test.renderer().createMesh(assets::makePlane(4.0f)), test.renderer().createMaterial(mat));
        const std::filesystem::path path = std::filesystem::temp_directory_path() / "phi_tests_double_sided.png";
        test.engine->tick();
        test.renderer().requestScreenshot(path);
        test.engine->tick();
        const auto png = fs::readBinaryFile(path);
        std::filesystem::remove(path);
        const auto image = png ? assets::decodePng(*png) : Result<assets::ImageData>{};
        if (!image || test.device().validationErrorCount() != 0) {
            return -2;
        }
        return image->pixels[((image->height / 2) * image->width + image->width / 2) * 4];
    };

    const int singleSided = captureCenter(false);
    if (singleSided == -1) {
        GTEST_SKIP() << "Vulkan is not available here";
    }
    const int twoSided = captureCenter(true);
    EXPECT_EQ(singleSided, 0);    // back face culled
    EXPECT_GT(twoSided, 230);     // visible and lit with flipped normal
}

TEST(VulkanHeadless, SkyLightReflectsSkyInSmoothMetalsAndLightsHemisphere) {
    const auto capture = [](const render::MaterialDesc& mat, const Vec3& camPos, const Vec3& lookAt,
                            bool addSkyLight) -> std::optional<std::array<u8, 4>> {
        Config config;
        config.set("rhi.validation", "true");
        config.set("renderer.hdr", "false");
        log::setLevel(log::Level::Warn);
        TestEngine test({"window_null", "rhi_vulkan", "renderer_forward"}, config);
        log::setLevel(log::Level::Info);
        if (!test.ready()) {
            return std::nullopt;
        }
        test.renderer().setClearColor(Vec4(0.0f, 0.0f, 0.0f, 1.0f));
        const ecs::Entity camera = test.scene().createEntity("camera");
        test.world().emplace<render::Camera>(camera);
        auto& camT = test.world().get<scene::Transform>(camera);
        camT.position = camPos;
        const Vec3 dir = glm::normalize(lookAt - camPos);
        const Vec3 up = std::abs(dir.y) > 0.99f ? Vec3(0.0f, 0.0f, -1.0f) : Vec3(0.0f, 1.0f, 0.0f);
        camT.rotation = glm::quatLookAt(dir, up);

        // Zero direct light and zero flat ambient: all light must come from SkyLight.
        const ecs::Entity sun = test.scene().createEntity("sun");
        test.world().emplace<render::DirectionalLight>(
            sun, render::DirectionalLight{.intensity = 0.0f, .ambient = Vec3(0.0f), .castShadows = false});
        if (addSkyLight) {
            const ecs::Entity sky = test.scene().createEntity("sky");
            test.world().emplace<render::SkyLight>(sky, render::SkyLight{.zenithColor = Vec3(0.0f, 0.2f, 1.0f),
                                                                         .horizonColor = Vec3(0.0f, 0.4f, 0.9f),
                                                                         .groundColor = Vec3(1.0f, 0.05f, 0.0f),
                                                                         .intensity = 1.0f,
                                                                         .reflectionIntensity = 1.0f});
        }
        const ecs::Entity mesh = test.scene().createEntity("mesh");
        test.world().emplace<render::MeshRenderer>(
            mesh, test.renderer().createMesh(assets::makeCube(2.0f)), test.renderer().createMaterial(mat));
        const std::filesystem::path path = std::filesystem::temp_directory_path() / "phi_tests_skylight.png";
        test.engine->tick();
        test.renderer().requestScreenshot(path);
        test.engine->tick();
        const auto png = fs::readBinaryFile(path);
        std::filesystem::remove(path);
        const auto image = png ? assets::decodePng(*png) : Result<assets::ImageData>{};
        if (!image || test.device().validationErrorCount() != 0) {
            return std::array<u8, 4>{0, 0, 0, 0};
        }
        const u8* c = image->pixels.data() + ((image->height / 2) * image->width + image->width / 2) * 4;
        return std::array<u8, 4>{c[0], c[1], c[2], c[3]};
    };

    // Smooth chrome metal reflects the blue sky/horizon even with zero direct lights.
    render::MaterialDesc chrome;
    chrome.baseColor = Vec4(1.0f);
    chrome.metallic = 1.0f;
    chrome.roughness = 0.08f;
    const auto chromeSky = capture(chrome, Vec3(0.0f, 0.0f, 5.0f), Vec3(0.0f), true);
    if (!chromeSky) {
        GTEST_SKIP() << "Vulkan is not available here";
    }
    const auto chromeNoSky = capture(chrome, Vec3(0.0f, 0.0f, 5.0f), Vec3(0.0f), false);
    ASSERT_TRUE(chromeNoSky.has_value());
    EXPECT_LT((*chromeNoSky)[2], 5);
    EXPECT_GT((*chromeSky)[2], 140);
    EXPECT_GT((*chromeSky)[2], (*chromeSky)[0] + 100);

    // Matte dielectric: top face (+Y) receives blue zenith irradiance; bottom face (-Y) receives red ground.
    render::MaterialDesc matte;
    matte.baseColor = Vec4(1.0f);
    matte.metallic = 0.0f;
    matte.roughness = 1.0f;
    matte.specular = 0.0f;
    const auto topFace = capture(matte, Vec3(0.0f, 5.0f, 0.01f), Vec3(0.0f), true);
    const auto bottomFace = capture(matte, Vec3(0.0f, -5.0f, 0.01f), Vec3(0.0f), true);
    ASSERT_TRUE(topFace.has_value() && bottomFace.has_value());
    EXPECT_GT((*topFace)[2], (*topFace)[0] + 100);
    EXPECT_GT((*bottomFace)[0], (*bottomFace)[2] + 100);
}

TEST(VulkanHeadless, ExponentialHeightFogFadesLowDistantSurfacesMoreThanHighOnes) {
    const auto captureGreen = [](f32 altitude) -> int {
        Config config;
        config.set("rhi.validation", "true");
        config.set("renderer.hdr", "false");
        log::setLevel(log::Level::Warn);
        TestEngine test({"window_null", "rhi_vulkan", "renderer_forward"}, config);
        log::setLevel(log::Level::Info);
        if (!test.ready()) {
            return -1;
        }
        test.renderer().setClearColor(Vec4(0.0f, 0.0f, 0.0f, 1.0f));
        const ecs::Entity camera = test.scene().createEntity("camera");
        test.world().emplace<render::Camera>(camera);
        test.world().get<scene::Transform>(camera).position = Vec3(0.0f, altitude, 0.0f);

        const ecs::Entity sun = test.scene().createEntity("sun");
        test.world().emplace<render::DirectionalLight>(
            sun, render::DirectionalLight{.intensity = 0.0f, .ambient = Vec3(0.0f), .castShadows = false});
        const ecs::Entity fogEntity = test.scene().createEntity("fog");
        render::ExponentialHeightFog fog;
        fog.inscatteringColor = Vec3(0.0f, 1.0f, 0.0f);
        fog.density = 0.08f;
        fog.heightFalloff = 0.4f;
        fog.fogHeight = 0.0f;
        fog.startDistance = 0.0f;
        fog.maxOpacity = 1.0f;
        fog.directionalInscatteringIntensity = 0.0f;
        test.world().emplace<render::ExponentialHeightFog>(fogEntity, fog);

        // Pure black cube 25 m away at `altitude`: any green comes purely from height fog.
        render::MaterialDesc black;
        black.baseColor = Vec4(0.0f, 0.0f, 0.0f, 1.0f);
        black.specular = 0.0f;
        const ecs::Entity cube = test.scene().createEntity("cube");
        auto& cubeT = test.world().get<scene::Transform>(cube);
        cubeT.position = Vec3(0.0f, altitude, -25.0f);
        cubeT.scale = Vec3(8.0f);
        test.world().emplace<render::MeshRenderer>(
            cube, test.renderer().createMesh(assets::makeCube()), test.renderer().createMaterial(black));

        const std::filesystem::path path = std::filesystem::temp_directory_path() / "phi_tests_fog.png";
        test.engine->tick();
        test.renderer().requestScreenshot(path);
        test.engine->tick();
        const auto png = fs::readBinaryFile(path);
        std::filesystem::remove(path);
        const auto image = png ? assets::decodePng(*png) : Result<assets::ImageData>{};
        if (!image || test.device().validationErrorCount() != 0) {
            return -2;
        }
        return image->pixels[((image->height / 2) * image->width + image->width / 2) * 4 + 1];
    };

    const int lowFog = captureGreen(0.0f);
    if (lowFog == -1) {
        GTEST_SKIP() << "Vulkan is not available here";
    }
    const int highFog = captureGreen(20.0f);
    ASSERT_GE(highFog, 0) << "capture failed or validation errors";
    EXPECT_GT(lowFog, 180);   // dense fog at ground height
    EXPECT_LT(highFog, 10);   // virtually clear at y = 20 m
}

TEST(VulkanHeadless, ComputePipelineWritesBufferAndStorageTexture) {
    Config config;
    config.set("rhi.validation", "true");
    log::setLevel(log::Level::Warn);
    TestEngine test({"window_null", "rhi_vulkan"}, config);
    log::setLevel(log::Level::Info);
    if (!test.ready()) {
        GTEST_SKIP() << "Vulkan is not available here: " << test.loadError << test.initError;
    }

    const std::filesystem::path spvPath = fs::executableDirectory() / "assets/tests/shaders/test_compute.comp.spv";
    const auto spvBytes = fs::readBinaryFile(spvPath);
    ASSERT_TRUE(spvBytes.has_value()) << spvBytes.error().message;
    ASSERT_EQ(spvBytes->size() % sizeof(u32), 0u);
    std::vector<u32> words(spvBytes->size() / sizeof(u32));
    std::memcpy(words.data(), spvBytes->data(), spvBytes->size());

    rhi::IDevice& device = test.device();
    const rhi::ShaderHandle shader =
        device.createShader({rhi::ShaderStage::Compute, words, "main", "test_compute.comp"});
    const rhi::BindGroupLayoutHandle layout = device.createBindGroupLayout({
        {{0, rhi::BindingType::StorageBuffer, rhi::ShaderStage::Compute},
         {1, rhi::BindingType::StorageTexture, rhi::ShaderStage::Compute}},
        "compute test layout",
    });
    const rhi::PipelineHandle pipeline = device.createComputePipeline({
        .computeShader = shader,
        .bindGroupLayouts = {layout},
        .pushConstantSize = sizeof(u32),
        .pushConstantStages = rhi::ShaderStage::Compute,
        .debugName = "compute test",
    });
    device.destroyShader(shader);

    const rhi::BufferHandle buffer = device.createBuffer({
        .size = 16 * sizeof(u32),
        .usage = rhi::BufferUsage::Storage | rhi::BufferUsage::TransferSrc,
        .memory = rhi::MemoryUsage::GpuOnly,
        .debugName = "compute out buffer",
    });
    const rhi::TextureHandle texture = device.createTexture({
        .width = 4,
        .height = 4,
        .format = rhi::Format::RGBA8Unorm,
        .usage = rhi::TextureUsage::Storage | rhi::TextureUsage::TransferSrc,
        .mipLevels = 1,
        .debugName = "compute out image",
    });
    rhi::BindGroupDesc groupDesc;
    groupDesc.layout = layout;
    rhi::BindGroupEntry bufEntry;
    bufEntry.binding = 0;
    bufEntry.buffer = buffer;
    groupDesc.entries.push_back(bufEntry);
    rhi::BindGroupEntry imgEntry;
    imgEntry.binding = 1;
    imgEntry.texture = texture;
    groupDesc.entries.push_back(imgEntry);
    const rhi::BindGroupHandle group = device.createBindGroup(groupDesc);

    const u32 multiplier = 7;
    rhi::ICommandList& cmd = device.beginFrame();
    cmd.beginDebugGroup("compute.test");
    cmd.bindPipeline(pipeline);
    cmd.bindBindGroup(0, group);
    cmd.pushConstants(0, rhi::asBytes(multiplier));
    cmd.dispatch(1, 1, 1);
    cmd.computeBarrier();
    cmd.endDebugGroup();
    device.endFrame();

    EXPECT_EQ(device.lastFrameStats().dispatches, 1u);

    const std::vector<std::byte> rawBuffer = device.readBuffer(buffer);
    ASSERT_EQ(rawBuffer.size(), 16 * sizeof(u32));
    std::array<u32, 16> values{};
    std::memcpy(values.data(), rawBuffer.data(), rawBuffer.size());
    for (u32 i = 0; i < 16; ++i) {
        EXPECT_EQ(values[i], (i + 1u) * multiplier);
    }

    const std::vector<u8> pixels = device.readTexture(texture);
    ASSERT_EQ(pixels.size(), 4u * 4u * 4u);
    // Top-left (0, 0) -> (0, 0, 255, 255), bottom-right (3, 3) -> (255, 255, 255, 255).
    EXPECT_EQ(pixels[0], 0);
    EXPECT_EQ(pixels[1], 0);
    EXPECT_EQ(pixels[2], 255);
    const usize last = (3u * 4u + 3u) * 4u;
    EXPECT_EQ(pixels[last + 0], 255);
    EXPECT_EQ(pixels[last + 1], 255);
    EXPECT_EQ(pixels[last + 2], 255);

    device.destroyBindGroup(group);
    device.destroyTexture(texture);
    device.destroyBuffer(buffer);
    device.destroyPipeline(pipeline);
    device.destroyBindGroupLayout(layout);
    EXPECT_EQ(device.validationErrorCount(), 0u);
}

TEST(VulkanHeadless, PostProcessVolumeGradesSaturationVignetteAndAgx) {
    const auto renderImage = [](const render::PostProcessSettings& pp, const Vec4& baseColor,
                                f32 lightIntensity) -> std::optional<assets::ImageData> {
        Config config;
        config.set("rhi.validation", "true");
        config.set("renderer.hdr", "true");
        config.set("renderer.bloom", "false");
        config.set("renderer.antialiasing", "none");
        log::setLevel(log::Level::Warn);
        TestEngine test({"window_null", "rhi_vulkan", "renderer_forward"}, config);
        log::setLevel(log::Level::Info);
        if (!test.ready()) {
            return std::nullopt;
        }
        test.populate(0);  // camera at z = 6 looking down -Z
        const ecs::Entity sun = test.scene().createEntity("sun");
        test.world().emplace<render::DirectionalLight>(
            sun, render::DirectionalLight{.direction = Vec3(0.0f, 0.0f, -1.0f),
                                          .color = Vec3(1.0f),
                                          .intensity = lightIntensity,
                                          .ambient = Vec3(0.0f),
                                          .castShadows = false});
        const ecs::Entity vol = test.scene().createEntity("pp");
        render::PostProcessVolume volume;
        volume.unbound = true;
        volume.settings = pp;
        test.world().emplace<render::PostProcessVolume>(vol, volume);

        // Large cube filling the entire viewport so corners and center both hit it.
        render::MaterialDesc mat;
        mat.baseColor = baseColor;
        mat.specular = 0.0f;
        const ecs::Entity wall = test.scene().createEntity("wall");
        test.world().get<scene::Transform>(wall).scale = Vec3(20.0f, 20.0f, 1.0f);
        test.world().emplace<render::MeshRenderer>(
            wall, test.renderer().createMesh(assets::makeCube()), test.renderer().createMaterial(mat));

        const std::filesystem::path path = std::filesystem::temp_directory_path() / "phi_tests_ppvol.png";
        test.engine->tick();
        test.renderer().requestScreenshot(path);
        test.engine->tick();
        const auto png = fs::readBinaryFile(path);
        std::filesystem::remove(path);
        const auto image = png ? assets::decodePng(*png) : Result<assets::ImageData>{};
        if (!image || test.device().validationErrorCount() != 0) {
            return assets::ImageData{};
        }
        return *image;
    };

    // 1) Saturation = 0 desaturates a pure red surface to neutral gray (R == G == B).
    render::PostProcessSettings grayPp;
    grayPp.toneMapper = render::ToneMapper::None;
    grayPp.bloomIntensity = 0.0f;
    grayPp.saturation = 0.0f;
    const auto grayImg = renderImage(grayPp, Vec4(1.0f, 0.0f, 0.0f, 1.0f), 1.0f);
    if (!grayImg) {
        GTEST_SKIP() << "Vulkan is not available here";
    }
    ASSERT_TRUE(grayImg->valid());
    const u8* grayCenter = grayImg->pixels.data() + ((grayImg->height / 2) * grayImg->width + grayImg->width / 2) * 4;
    EXPECT_NEAR(grayCenter[0], grayCenter[1], 2);
    EXPECT_NEAR(grayCenter[1], grayCenter[2], 2);
    EXPECT_GT(grayCenter[0], 100);

    // 2) Vignette = 1 darkens screen corners significantly compared to the center.
    render::PostProcessSettings vigPp;
    vigPp.toneMapper = render::ToneMapper::None;
    vigPp.bloomIntensity = 0.0f;
    vigPp.vignette = 1.0f;
    const auto vigImg = renderImage(vigPp, Vec4(1.0f), 1.0f);
    ASSERT_TRUE(vigImg.has_value() && vigImg->valid());
    const u8* vigCenter = vigImg->pixels.data() + ((vigImg->height / 2) * vigImg->width + vigImg->width / 2) * 4;
    const u8* vigCorner = vigImg->pixels.data() + (2 * vigImg->width + 2) * 4;
    EXPECT_GT(vigCenter[0], 240);
    EXPECT_LT(vigCorner[0], 100);

    // 3) AgX rolls off bright HDR (intensity 3.0) smoothly below 255 without clipping.
    render::PostProcessSettings agxPp;
    agxPp.toneMapper = render::ToneMapper::AgX;
    agxPp.bloomIntensity = 0.0f;
    const auto agxImg = renderImage(agxPp, Vec4(1.0f), 3.0f);
    ASSERT_TRUE(agxImg.has_value() && agxImg->valid());
    const u8* agxCenter = agxImg->pixels.data() + ((agxImg->height / 2) * agxImg->width + agxImg->width / 2) * 4;
    EXPECT_GT(agxCenter[0], 190);
    EXPECT_LT(agxCenter[0], 252);
}

TEST(VulkanHeadless, SsaoDarkensCrevicesComparedToOpenSurfaces) {
    assets::ImageData reference;
    const auto measure = [&](f32 ssaoIntensity, bool graph = false) -> std::pair<int, int> {
        Config config;
        config.set("rhi.validation", "true");
        config.set("jobs.threads", "2");
        config.set("renderer.ssao_graph", graph ? "true" : "false");
        config.set("renderer.hdr", "true");
        config.set("renderer.tonemap", "none");
        config.set("renderer.bloom", "false");
        config.set("renderer.antialiasing", "none");
        log::setLevel(log::Level::Warn);
        TestEngine test({"window_null", "rhi_vulkan", "renderer_forward"}, config);
        log::setLevel(log::Level::Info);
        if (!test.ready()) {
            return {-1, -1};
        }
        // Camera at (0, 3, 5) looking at the floor/wall corner crease (0, 0, 0).
        const ecs::Entity camera = test.scene().createEntity("camera");
        render::Camera lens;
        test.world().emplace<render::Camera>(camera, lens);
        auto& camT = test.world().get<scene::Transform>(camera);
        camT.position = Vec3(0.0f, 3.0f, 5.0f);
        camT.rotation = glm::quatLookAt(glm::normalize(Vec3(0.0f, -3.0f, -5.0f)), Vec3(0.0f, 1.0f, 0.0f));

        // Flat ambient light so every unoccluded white pixel is 255 without SSAO.
        const ecs::Entity sun = test.scene().createEntity("sun");
        test.world().emplace<render::DirectionalLight>(
            sun, render::DirectionalLight{.intensity = 0.0f, .ambient = Vec3(0.8f), .castShadows = false});

        const ecs::Entity vol = test.scene().createEntity("ssao");
        render::PostProcessVolume pp;
        pp.unbound = true;
        pp.settings.toneMapper = render::ToneMapper::None;
        pp.settings.bloomIntensity = 0.0f;
        pp.settings.ssaoIntensity = ssaoIntensity;
        pp.settings.ssaoRadius = 1.2f;
        test.world().emplace<render::PostProcessVolume>(vol, pp);

        render::MaterialDesc white;
        white.baseColor = Vec4(1.0f);
        white.specular = 0.0f;
        const render::MaterialHandle mat = test.renderer().createMaterial(white);

        const ecs::Entity floor = test.scene().createEntity("floor");
        test.world().emplace<render::MeshRenderer>(floor, test.renderer().createMesh(assets::makePlane(20.0f)), mat);
        // Tall vertical wall right at z = 0 forming a 90-degree interior crease with the floor.
        const ecs::Entity wall = test.scene().createEntity("wall");
        auto& wallT = test.world().get<scene::Transform>(wall);
        wallT.position = Vec3(0.0f, 2.0f, -0.5f);
        wallT.scale = Vec3(12.0f, 4.0f, 1.0f);
        test.world().emplace<render::MeshRenderer>(wall, test.renderer().createMesh(assets::makeCube()), mat);

        const std::filesystem::path path = std::filesystem::temp_directory_path() / "phi_tests_ssao.png";
        auto& windows = test.engine->services().get<platform::IWindowSystem>();
        if (graph) {
            EXPECT_TRUE(windows.resizeOffscreen({416, 256}));
            test.engine->tick();
            EXPECT_TRUE(windows.resizeOffscreen({320, 200}));
        }
        for (u32 i = 0; i <= test.device().framesInFlight(); ++i) {
            test.engine->tick();
        }
        if (graph) {
            // Every retired slot now owns a raw texture and the matching
            // bilateral input set. A second rotation must reuse both.
            const auto stable = test.device().resourceCounts();
            for (u32 i = 0; i < test.device().framesInFlight(); ++i) {
                test.engine->tick();
                const auto current = test.device().resourceCounts();
                EXPECT_EQ(current.textures, stable.textures);
                EXPECT_EQ(current.bindGroups, stable.bindGroups);
            }
        }
        test.renderer().requestScreenshot(path);
        test.engine->tick();
        const auto png = fs::readBinaryFile(path);
        std::filesystem::remove(path);
        const auto image = png ? assets::decodePng(*png) : Result<assets::ImageData>{};
        if (!image || test.device().validationErrorCount() != 0) {
            return {-2, -2};
        }
        if (graph) {
            const auto timings = test.device().lastGpuTimings();
            if (!timings.empty()) {
                const auto raw = std::ranges::find(timings, "ssao.raw", &rhi::GpuTiming::name);
                const auto blur = std::ranges::find(timings, "ssao.bilateral", &rhi::GpuTiming::name);
                EXPECT_NE(blur, timings.end());
                EXPECT_LT(raw, blur);
                if (raw != timings.end() && blur != timings.end()) {
                    std::cout << "SSAO raw " << raw->milliseconds << " ms, bilateral "
                              << blur->milliseconds << " ms\n";
                }
            }
            if (reference.pixels.size() != image->pixels.size() || image->pixels.empty()) {
                return {-3, -3};
            }
            // Same device and shader inputs. Allow one code level on
            // average across RGB so rounding differences are harmless.
            double diff = 0.0;
            for (usize i = 0; i < image->pixels.size(); ++i) {
                if (i % 4 != 3) {
                    diff += std::abs(reference.pixels[i] - image->pixels[i]);
                }
            }
            diff /= 3.0 * image->width * image->height;
            std::cout << "SSAO graph vs direct mean absolute RGB error: " << diff << '\n';
            EXPECT_LT(diff, 1.0);
        } else if (ssaoIntensity > 0) {
            reference = *image;
        }
        const render::CameraData view = render::makeCameraData(
            test.world().get<scene::WorldTransform>(camera).matrix, lens,
            static_cast<f32>(image->width) / static_cast<f32>(image->height));
        const auto brightness = [&](const Vec3& point) {
            const Vec4 clip = view.viewProjection * Vec4(point, 1.0f);
            const u32 x = static_cast<u32>((clip.x / clip.w * 0.5f + 0.5f) * static_cast<f32>(image->width));
            const u32 y = static_cast<u32>((clip.y / clip.w * 0.5f + 0.5f) * static_cast<f32>(image->height));
            return static_cast<int>(image->pixels[(y * image->width + x) * 4]);
        };
        // Right in the floor-wall crease (z = 0.08) vs open flat floor (z = 2.5).
        return {brightness(Vec3(0.0f, 0.0f, 0.08f)), brightness(Vec3(0.0f, 0.0f, 2.5f))};
    };

    const auto [creaseOff, openOff] = measure(0.0f);
    if (creaseOff == -1) {
        GTEST_SKIP() << "Vulkan is not available here";
    }
    ASSERT_GE(creaseOff, 0) << "capture failed or validation errors";
    const auto [creaseOn, openOn] = measure(1.0f);
    ASSERT_GE(creaseOn, 0) << "capture failed or validation errors";
    EXPECT_NEAR(creaseOff, openOff, 3);       // without SSAO, crease and open floor match
    EXPECT_LT(creaseOn + 20, openOn);         // with SSAO, crease is measurably darker than open floor
    EXPECT_LT(creaseOn + 20, creaseOff);      // and darker than without SSAO
    const auto [creaseGraph, openGraph] = measure(1.0f, true);
    ASSERT_GE(creaseGraph, 0);
    EXPECT_NEAR(creaseOn, creaseGraph, 1);
    EXPECT_NEAR(openOn, openGraph, 1);
}

TEST(VulkanHeadless, AutoExposureHistogramAdaptsBrightAndDimScenes) {
    const auto captureCenter = [](f32 emissiveLevel, bool autoExposure, f32 adaptSpeed, u32 warmupTicks) -> int {
        Config config;
        config.set("rhi.validation", "true");
        config.set("renderer.hdr", "true");
        config.set("renderer.antialiasing", "none");
        config.set("renderer.shadows", "false");
        log::setLevel(log::Level::Warn);
        TestEngine test({"window_null", "rhi_vulkan", "renderer_forward"}, config);
        log::setLevel(log::Level::Info);
        if (!test.ready()) {
            return -1;
        }
        test.renderer().setClearColor(Vec4(0.0f, 0.0f, 0.0f, 1.0f));
        test.populate(0);  // camera at z = 6 looking down -Z

        const ecs::Entity vol = test.scene().createEntity("autoexp");
        render::PostProcessVolume pp;
        pp.unbound = true;
        pp.settings.toneMapper = render::ToneMapper::None;
        pp.settings.bloomIntensity = 0.0f;
        pp.settings.exposure = 1.0f;
        pp.settings.autoExposure = autoExposure;
        pp.settings.minExposure = 0.05f;
        pp.settings.maxExposure = 10.0f;
        pp.settings.exposureAdaptationSpeed = adaptSpeed;
        pp.settings.autoExposureKey = 0.18f;
        test.world().emplace<render::PostProcessVolume>(vol, pp);

        render::MaterialDesc mat;
        mat.baseColor = Vec4(0.0f, 0.0f, 0.0f, 1.0f);
        mat.emissive = Vec3(emissiveLevel);
        mat.specular = 0.0f;
        const ecs::Entity card = test.scene().createEntity("card");
        test.world().get<scene::Transform>(card).rotation = glm::angleAxis(glm::radians(90.0f), Vec3(1.0f, 0.0f, 0.0f));
        test.world().emplace<render::MeshRenderer>(
            card, test.renderer().createMesh(assets::makePlane(20.0f)), test.renderer().createMaterial(mat));

        for (u32 i = 0; i < warmupTicks; ++i) {
            test.engine->tick();
        }
        const std::filesystem::path path = std::filesystem::temp_directory_path() / "phi_tests_auto_exposure.png";
        test.renderer().requestScreenshot(path);
        test.engine->tick();
        const auto png = fs::readBinaryFile(path);
        std::filesystem::remove(path);
        const auto image = png ? assets::decodePng(*png) : Result<assets::ImageData>{};
        if (!image || test.device().validationErrorCount() != 0) {
            return -2;
        }
        return static_cast<int>(image->pixels[((image->height / 2) * image->width + image->width / 2) * 4]);
    };

    const int brightManual = captureCenter(4.0f, false, 0.0f, 1);
    if (brightManual == -1) {
        GTEST_SKIP() << "Vulkan is not available here";
    }
    ASSERT_GE(brightManual, 0) << "capture failed or validation errors";
    const int brightAuto = captureCenter(4.0f, true, 0.0f, 1);
    ASSERT_GE(brightAuto, 0) << "capture failed or validation errors";
    const int dimManual = captureCenter(0.03f, false, 0.0f, 1);
    ASSERT_GE(dimManual, 0) << "capture failed or validation errors";
    const int dimAuto = captureCenter(0.03f, true, 0.0f, 1);
    ASSERT_GE(dimAuto, 0) << "capture failed or validation errors";

    // Overbright HDR (4.0) clips to 255 manually, but auto-exposure brings it down toward ~18% mid-gray (~115-130 sRGB).
    EXPECT_EQ(brightManual, 255);
    EXPECT_LT(brightAuto, 160);
    EXPECT_GT(brightAuto, 90);

    // Dim HDR (0.03) is very dark manually, but auto-exposure boosts it up toward ~18% mid-gray (~115 sRGB).
    EXPECT_LT(dimManual, 65);
    EXPECT_GT(dimAuto, dimManual + 40);
    EXPECT_NEAR(dimAuto, 117, 25);
}

TEST(VulkanHeadless, SkinnedMeshDeformsByJointTransformsAndCastsShadows) {
    Config config;
    config.set("rhi.validation", "true");
    config.set("renderer.hdr", "false");
    config.set("renderer.shadows", "true");
    log::setLevel(log::Level::Warn);
    TestEngine test({"window_null", "rhi_vulkan", "renderer_forward"}, config);
    log::setLevel(log::Level::Info);
    if (!test.ready()) {
        GTEST_SKIP() << "Vulkan is not available here: " << test.loadError << test.initError;
    }
    test.renderer().setClearColor(Vec4(0.0f, 0.0f, 0.0f, 1.0f));

    // Camera looking straight down -Y at a white floor at y = 0.
    const ecs::Entity camera = test.scene().createEntity("camera");
    render::Camera lens;
    test.world().emplace<render::Camera>(camera, lens);
    auto& camT = test.world().get<scene::Transform>(camera);
    camT.position = Vec3(0.0f, 10.0f, 0.0f);
    camT.rotation = glm::angleAxis(glm::radians(-90.0f), Vec3(1.0f, 0.0f, 0.0f));

    // Overhead sun shining straight down -Y.
    const ecs::Entity sun = test.scene().createEntity("sun");
    test.world().emplace<render::DirectionalLight>(
        sun, render::DirectionalLight{.direction = Vec3(0.0f, -1.0f, 0.0f),
                                      .color = Vec3(1.0f),
                                      .intensity = 1.0f,
                                      .ambient = Vec3(0.05f),
                                      .castShadows = true});

    // White receiver ground plane at y = 0.
    render::MaterialDesc whiteMat;
    whiteMat.baseColor = Vec4(1.0f);
    whiteMat.specular = 0.0f;
    const ecs::Entity ground = test.scene().createEntity("ground");
    test.world().emplace<render::MeshRenderer>(
        ground, test.renderer().createMesh(assets::makePlane(20.0f)), test.renderer().createMaterial(whiteMat));

    // Build a skinned cube mesh bound 100% to bone 1, resting at x = 6 (off-center).
    assets::MeshData skinnedCube = assets::makeCube(2.0f);
    skinnedCube.skinning.resize(skinnedCube.vertices.size());
    for (assets::VertexSkinning& s : skinnedCube.skinning) {
        s.joints = {1u, 0u, 0u, 0u};
        s.weights = Vec4(1.0f, 0.0f, 0.0f, 0.0f);
    }
    const render::MeshHandle skinnedHandle = test.renderer().createMesh(skinnedCube);

    // Red material for the skinned mesh.
    render::MaterialDesc redMat;
    redMat.baseColor = Vec4(1.0f, 0.0f, 0.0f, 1.0f);
    redMat.specular = 0.0f;

    // Skeleton hierarchy: root bone at origin, movable joint 1 initially at (6, 2, 0).
    const ecs::Entity rootBone = test.scene().createEntity("RootBone");
    const ecs::Entity moveBone = test.scene().createEntity("MoveBone");
    ASSERT_TRUE(scene::setParent(test.world(), moveBone, rootBone).has_value());
    test.world().get<scene::Transform>(moveBone).position = Vec3(6.0f, 2.0f, 0.0f);

    const ecs::Entity character = test.scene().createEntity("Character");
    test.world().emplace<render::MeshRenderer>(character, skinnedHandle, test.renderer().createMaterial(redMat));
    render::SkinnedMesh skin;
    skin.joints = {rootBone, moveBone};
    skin.inverseBindMatrices = {Mat4(1.0f), Mat4(1.0f)};
    test.world().emplace<render::SkinnedMesh>(character, std::move(skin));

    const auto captureCenterPixel = [&]() -> std::optional<std::array<u8, 4>> {
        const std::filesystem::path path = std::filesystem::temp_directory_path() / "phi_tests_skinned.png";
        test.engine->tick();
        test.renderer().requestScreenshot(path);
        test.engine->tick();
        const auto png = fs::readBinaryFile(path);
        std::filesystem::remove(path);
        if (!png) return std::nullopt;
        const auto image = assets::decodePng(*png);
        if (!image) return std::nullopt;
        const u8* px = image->pixels.data() + ((image->height / 2) * image->width + image->width / 2) * 4;
        return std::array<u8, 4>{px[0], px[1], px[2], px[3]};
    };

    // Pose 1: bone 1 is at x = 6 (off-center), so center sees the sunlit white ground.
    const auto pose1 = captureCenterPixel();
    ASSERT_TRUE(pose1.has_value());
    EXPECT_GT((*pose1)[0], 200);
    EXPECT_GT((*pose1)[1], 200);
    EXPECT_GT((*pose1)[2], 200);

    // Pose 2: animate bone 1 directly to (0, 2, 0) (mesh entity Transform itself stays at origin!).
    // Center must now show the red skinned cube!
    test.world().get<scene::Transform>(moveBone).position = Vec3(0.0f, 2.0f, 0.0f);
    const auto pose2 = captureCenterPixel();
    ASSERT_TRUE(pose2.has_value());
    const auto& sk = test.world().get<render::SkinnedMesh>(character);
    ASSERT_EQ(sk.boneMatrices.size(), 2u);
    EXPECT_NEAR(sk.boneMatrices[1][3].y, 2.0f, 1e-4f);
    EXPECT_GT((*pose2)[0], 200);
    EXPECT_LT((*pose2)[1], 40);
    EXPECT_LT((*pose2)[2], 40);

    // Pose 3: lift bone 1 above the camera (y = 14) so it is out of camera view,
    // still directly between the overhead sun and the ground -> casts a shadow at center!
    test.world().get<scene::Transform>(moveBone).position = Vec3(0.0f, 14.0f, 0.0f);
    const auto pose3 = captureCenterPixel();
    ASSERT_TRUE(pose3.has_value());
    // Center is shadowed white ground (much darker than sunlit pose1, and neutral gray, not red).
    EXPECT_LT((*pose3)[0] + 60, (*pose1)[0]);
    EXPECT_NEAR((*pose3)[0], (*pose3)[1], 5);
    EXPECT_EQ(test.device().validationErrorCount(), 0u);
}

TEST(VulkanHeadless, ClusteredForwardPlusSupportsManyPointLights) {
    Config config;
    config.set("rhi.validation", "true");
    config.set("renderer.hdr", "false");
    config.set("renderer.shadows", "false");
    log::setLevel(log::Level::Warn);
    TestEngine test({"window_null", "rhi_vulkan", "renderer_forward"}, config);
    log::setLevel(log::Level::Info);
    if (!test.ready()) {
        GTEST_SKIP() << "Vulkan is not available here: " << test.loadError << test.initError;
    }
    test.renderer().setClearColor(Vec4(0.0f, 0.0f, 0.0f, 1.0f));

    // Top-down camera viewing a large flat white floor at y = 0.
    const ecs::Entity camera = test.scene().createEntity("camera");
    render::Camera lens;
    test.world().emplace<render::Camera>(camera, lens);
    auto& camT = test.world().get<scene::Transform>(camera);
    camT.position = Vec3(0.0f, 18.0f, 0.0f);
    camT.rotation = glm::angleAxis(glm::radians(-90.0f), Vec3(1.0f, 0.0f, 0.0f));

    // Turn off directional & ambient light so ONLY clustered point lights illuminate the floor.
    const ecs::Entity sun = test.scene().createEntity("sun");
    test.world().emplace<render::DirectionalLight>(
        sun, render::DirectionalLight{.intensity = 0.0f, .ambient = Vec3(0.0f), .castShadows = false});

    render::MaterialDesc whiteMat;
    whiteMat.baseColor = Vec4(1.0f);
    whiteMat.specular = 0.0f;
    const ecs::Entity floor = test.scene().createEntity("floor");
    test.world().emplace<render::MeshRenderer>(
        floor, test.renderer().createMesh(assets::makePlane(40.0f)), test.renderer().createMaterial(whiteMat));

    // Place 24 near-camera blue lights around the center (far exceeding the legacy 16-light limit)
    // PLUS a 25th far green light at (-8, 1, 0) and a 26th far red light at (+8, 1, 0).
    // Under the old 16-light cap, the far green & red lights would have been dropped!
    for (int i = 0; i < 24; ++i) {
        const f32 angle = static_cast<f32>(i) * (6.2831853f / 24.0f);
        const ecs::Entity l = test.scene().createEntity("near_light");
        test.world().get<scene::Transform>(l).position = Vec3(std::cos(angle) * 2.5f, 1.0f, std::sin(angle) * 2.5f);
        test.world().emplace<render::PointLight>(
            l, render::PointLight{.color = Vec3(0.0f, 0.0f, 1.0f), .intensity = 2.0f, .range = 3.5f});
    }
    const ecs::Entity farGreen = test.scene().createEntity("far_green");
    test.world().get<scene::Transform>(farGreen).position = Vec3(-8.0f, 1.0f, 0.0f);
    test.world().emplace<render::PointLight>(
        farGreen, render::PointLight{.color = Vec3(0.0f, 1.0f, 0.0f), .intensity = 8.0f, .range = 4.0f});

    const ecs::Entity farRed = test.scene().createEntity("far_red");
    test.world().get<scene::Transform>(farRed).position = Vec3(8.0f, 1.0f, 0.0f);
    test.world().emplace<render::PointLight>(
        farRed, render::PointLight{.color = Vec3(1.0f, 0.0f, 0.0f), .intensity = 8.0f, .range = 4.0f});

    const std::filesystem::path path = std::filesystem::temp_directory_path() / "phi_tests_clustered_lights.png";
    test.engine->tick();
    test.renderer().requestScreenshot(path);
    test.engine->tick();
    const auto png = fs::readBinaryFile(path);
    std::filesystem::remove(path);
    ASSERT_TRUE(png.has_value());
    const auto image = assets::decodePng(*png);
    ASSERT_TRUE(image.has_value());

    const render::CameraData view = render::makeCameraData(
        test.world().get<scene::WorldTransform>(camera).matrix, lens,
        static_cast<f32>(image->width) / static_cast<f32>(image->height));
    const auto sampleWorld = [&](const Vec3& worldPos) {
        const Vec4 clip = view.viewProjection * Vec4(worldPos, 1.0f);
        const u32 x = static_cast<u32>((clip.x / clip.w * 0.5f + 0.5f) * static_cast<f32>(image->width));
        const u32 y = static_cast<u32>((clip.y / clip.w * 0.5f + 0.5f) * static_cast<f32>(image->height));
        const u8* px = image->pixels.data() + (y * image->width + x) * 4;
        return std::array<u8, 3>{px[0], px[1], px[2]};
    };

    const auto greenSpot = sampleWorld(Vec3(-8.0f, 0.0f, 0.0f));
    const auto redSpot = sampleWorld(Vec3(8.0f, 0.0f, 0.0f));
    const auto blueRing = sampleWorld(Vec3(0.0f, 0.0f, 2.5f));
    const auto darkCorner = sampleWorld(Vec3(0.0f, 0.0f, -9.0f));

    // All 26 lights (including the distant #25 green and #26 red beyond the legacy 16-light cap) work!
    EXPECT_GT(greenSpot[1], 180);
    EXPECT_LT(greenSpot[0], 10);
    EXPECT_GT(redSpot[0], 180);
    EXPECT_LT(redSpot[1], 10);
    EXPECT_GT(blueRing[2], 150);
    EXPECT_LT(darkCorner[0] + darkCorner[1] + darkCorner[2], 10);
    EXPECT_EQ(test.device().validationErrorCount(), 0u);
}

TEST(VulkanHeadless, ProjectedDecalStampsOntoFloorFromDepthBuffer) {
    Config config;
    config.set("rhi.validation", "true");
    config.set("renderer.hdr", "false");
    config.set("renderer.shadows", "false");
    log::setLevel(log::Level::Warn);
    TestEngine test({"window_null", "rhi_vulkan", "renderer_forward"}, config);
    log::setLevel(log::Level::Info);
    if (!test.ready()) {
        GTEST_SKIP() << "Vulkan is not available here: " << test.loadError << test.initError;
    }
    test.renderer().setClearColor(Vec4(0.0f, 0.0f, 0.0f, 1.0f));

    const ecs::Entity camera = test.scene().createEntity("camera");
    render::Camera lens;
    test.world().emplace<render::Camera>(camera, lens);
    auto& camT = test.world().get<scene::Transform>(camera);
    camT.position = Vec3(0.0f, 10.0f, 0.0f);
    camT.rotation = glm::angleAxis(glm::radians(-90.0f), Vec3(1.0f, 0.0f, 0.0f));

    const ecs::Entity sun = test.scene().createEntity("sun");
    test.world().emplace<render::DirectionalLight>(
        sun, render::DirectionalLight{.direction = Vec3(0.0f, -1.0f, 0.0f),
                                      .color = Vec3(1.0f),
                                      .intensity = 1.0f,
                                      .ambient = Vec3(0.1f),
                                      .castShadows = false});

    render::MaterialDesc whiteMat;
    whiteMat.baseColor = Vec4(1.0f);
    whiteMat.specular = 0.0f;
    const ecs::Entity floor = test.scene().createEntity("floor");
    test.world().emplace<render::MeshRenderer>(
        floor, test.renderer().createMesh(assets::makePlane(20.0f)), test.renderer().createMaterial(whiteMat));

    // Red decal box overlapping the floor at (0, 0, 0) with scale (2, 1, 2).
    const ecs::Entity decalEnt = test.scene().createEntity("scorch");
    auto& decalT = test.world().get<scene::Transform>(decalEnt);
    decalT.position = Vec3(0.0f, 0.0f, 0.0f);
    decalT.scale = Vec3(2.0f, 1.0f, 2.0f);
    render::Decal decal;
    decal.color = Vec4(1.0f, 0.0f, 0.0f, 1.0f);
    decal.opacity = 1.0f;
    test.world().emplace<render::Decal>(decalEnt, decal);

    const auto capture = [&]() -> std::optional<assets::ImageData> {
        const std::filesystem::path path = std::filesystem::temp_directory_path() / "phi_tests_decal.png";
        test.engine->tick();
        test.renderer().requestScreenshot(path);
        test.engine->tick();
        const auto png = fs::readBinaryFile(path);
        std::filesystem::remove(path);
        if (!png) return std::nullopt;
        const auto img = assets::decodePng(*png);
        return img ? std::optional<assets::ImageData>(*img) : std::nullopt;
    };

    const auto img1 = capture();
    ASSERT_TRUE(img1.has_value());
    const u8* center1 = img1->pixels.data() + ((img1->height / 2) * img1->width + img1->width / 2) * 4;
    const u8* corner1 = img1->pixels.data() + ((img1->height / 2) * img1->width + 20) * 4;
    // Center of floor is stamped bright red by the decal; outside the box stays white!
    EXPECT_GT(center1[0], 200);
    EXPECT_LT(center1[1], 30);
    EXPECT_LT(center1[2], 30);
    EXPECT_GT(corner1[0], 200);
    EXPECT_GT(corner1[1], 200);
    EXPECT_GT(corner1[2], 200);

    // Lift decal volume above the floor (y = 3, local Y no longer intersects y = 0):
    // center of floor returns to white!
    test.world().get<scene::Transform>(decalEnt).position = Vec3(0.0f, 3.0f, 0.0f);
    const auto img2 = capture();
    ASSERT_TRUE(img2.has_value());
    const u8* center2 = img2->pixels.data() + ((img2->height / 2) * img2->width + img2->width / 2) * 4;
    EXPECT_GT(center2[0], 200);
    EXPECT_GT(center2[1], 200);
    EXPECT_GT(center2[2], 200);
    EXPECT_EQ(test.device().validationErrorCount(), 0u);
}

TEST(VulkanHeadless, GpuComputeParticlesSimulateAndRenderBillboards) {
    Config config;
    config.set("rhi.validation", "true");
    config.set("renderer.hdr", "true");
    config.set("renderer.bloom", "false");
    config.set("renderer.antialiasing", "none");
    config.set("renderer.tonemap", "none");
    log::setLevel(log::Level::Warn);
    TestEngine test({"window_null", "rhi_vulkan", "renderer_forward"}, config);
    log::setLevel(log::Level::Info);
    if (!test.ready()) {
        GTEST_SKIP() << "Vulkan is not available here: " << test.loadError << test.initError;
    }

    test.renderer().setClearColor(Vec4(0.0f, 0.0f, 0.0f, 1.0f));
    test.populate(0);  // camera at z = 6 looking at origin

    const ecs::Entity emitterEnt = test.scene().createEntity("gpu_sparks");
    test.world().get<scene::Transform>(emitterEnt).position = Vec3(0.0f, 0.0f, 0.0f);
    render::GpuParticleEmitter emitter;
    emitter.count = 1024;
    emitter.spawnExtents = Vec3(0.4f);
    emitter.initialVelocity = Vec3(0.0f, 0.2f, 0.0f);
    emitter.velocitySpread = 0.2f;
    emitter.gravity = Vec3(0.0f, -0.5f, 0.0f);
    emitter.startSize = 0.35f;
    emitter.endSize = 0.15f;
    emitter.startColor = Vec4(1.0f, 0.6f, 0.1f, 1.0f);
    emitter.endColor = Vec4(1.0f, 0.2f, 0.0f, 0.2f);
    emitter.additive = true;
    test.world().emplace<render::GpuParticleEmitter>(emitterEnt, emitter);

    // Tick several frames so the compute shader initializes and integrates particle motion.
    for (int i = 0; i < 4; ++i) {
        test.engine->tick();
    }
    const std::filesystem::path path = std::filesystem::temp_directory_path() / "phi_tests_gpu_particles.png";
    test.renderer().requestScreenshot(path);
    test.engine->tick();

    const auto png = fs::readBinaryFile(path);
    std::filesystem::remove(path);
    ASSERT_TRUE(png.has_value());
    const auto img = assets::decodePng(*png);
    ASSERT_TRUE(img.has_value());

    // Center region should be lit brightly orange/white by the 1024 GPU-simulated particles,
    // while far corner stays black.
    const u8* center = img->pixels.data() + ((img->height / 2) * img->width + img->width / 2) * 4;
    const u8* corner = img->pixels.data() + (4 * img->width + 4) * 4;
    EXPECT_GT(center[0], 180);
    EXPECT_GT(center[1], 80);
    EXPECT_LT(corner[0], 10);
    EXPECT_LT(corner[1], 10);
    EXPECT_LT(corner[2], 10);
    EXPECT_EQ(test.device().validationErrorCount(), 0u);
}

TEST(VulkanHeadless, ScreenSpaceReflectionsReflectBrightObjectOntoFloor) {
    Config config;
    config.set("rhi.validation", "true");
    config.set("renderer.hdr", "true");
    config.set("renderer.bloom", "false");
    config.set("renderer.antialiasing", "none");
    config.set("renderer.tonemap", "none");
    log::setLevel(log::Level::Warn);
    TestEngine test({"window_null", "rhi_vulkan", "renderer_forward"}, config);
    log::setLevel(log::Level::Info);
    if (!test.ready()) {
        GTEST_SKIP() << "Vulkan is not available here: " << test.loadError << test.initError;
    }

    test.renderer().setClearColor(Vec4(0.0f, 0.0f, 0.0f, 1.0f));

    // Camera looking at a grazing angle across a dark floor toward a bright green wall.
    const ecs::Entity cam = test.scene().createEntity("camera");
    test.world().emplace<render::Camera>(cam);
    auto& camT = test.world().get<scene::Transform>(cam);
    camT.position = Vec3(0.0f, 1.5f, 4.0f);
    camT.rotation = glm::quatLookAt(glm::normalize(Vec3(0.0f, -0.25f, -1.0f)), Vec3(0.0f, 1.0f, 0.0f));

    const ecs::Entity sun = test.scene().createEntity("sun");
    test.world().emplace<render::DirectionalLight>(
        sun, render::DirectionalLight{.direction = Vec3(0.0f, -1.0f, -0.2f),
                                      .color = Vec3(1.0f),
                                      .intensity = 0.2f,
                                      .ambient = Vec3(0.05f),
                                      .castShadows = false});

    render::MaterialDesc floorMat;
    floorMat.baseColor = Vec4(0.05f, 0.05f, 0.05f, 1.0f);
    floorMat.specular = 0.0f;
    const ecs::Entity floor = test.scene().createEntity("floor");
    test.world().emplace<render::MeshRenderer>(
        floor, test.renderer().createMesh(assets::makePlane(20.0f)), test.renderer().createMaterial(floorMat));

    render::MaterialDesc wallMat;
    wallMat.baseColor = Vec4(0.0f, 1.0f, 0.0f, 1.0f);
    wallMat.emissive = Vec3(0.0f, 2.0f, 0.0f);
    const ecs::Entity wall = test.scene().createEntity("green_wall");
    auto& wallT = test.world().get<scene::Transform>(wall);
    wallT.position = Vec3(0.0f, 1.5f, -2.0f);
    wallT.scale = Vec3(6.0f, 3.0f, 0.5f);
    test.world().emplace<render::MeshRenderer>(
        wall, test.renderer().createMesh(assets::makeCube(1.0f)), test.renderer().createMaterial(wallMat));

    const ecs::Entity ppEnt = test.scene().createEntity("post_volume");
    auto& vol = test.world().emplace<render::PostProcessVolume>(ppEnt);
    vol.unbound = true;
    vol.settings.toneMapper = render::ToneMapper::None;
    vol.settings.bloomIntensity = 0.0f;
    vol.settings.ssrIntensity = 0.0f;
    vol.settings.ssrMaxDistance = 20.0f;

    const auto captureFloorGreen = [&]() -> int {
        const std::filesystem::path path = std::filesystem::temp_directory_path() / "phi_tests_ssr.png";
        test.engine->tick();
        test.renderer().requestScreenshot(path);
        test.engine->tick();
        const auto png = fs::readBinaryFile(path);
        std::filesystem::remove(path);
        if (!png) return -1;
        const auto img = assets::decodePng(*png);
        if (!img) return -1;
        const u32 y = (img->height * 3) / 4;
        const u32 x = img->width / 2;
        const u8* px = img->pixels.data() + (y * img->width + x) * 4;
        return px[1];
    };

    const int greenOff = captureFloorGreen();
    ASSERT_GE(greenOff, 0);

    test.world().get<render::PostProcessVolume>(ppEnt).settings.ssrIntensity = 1.0f;
    const int greenOn = captureFloorGreen();
    ASSERT_GE(greenOn, 0);

    // Floor reflects the bright green wall when SSR is enabled.
    EXPECT_GT(greenOn, greenOff + 25);
    EXPECT_EQ(test.device().validationErrorCount(), 0u);
}

TEST(VulkanHeadless, DepthOfFieldBlursOutOfFocusSurface) {
    Config config;
    config.set("rhi.validation", "true");
    config.set("renderer.hdr", "true");
    config.set("renderer.bloom", "false");
    config.set("renderer.antialiasing", "none");
    config.set("renderer.tonemap", "none");
    log::setLevel(log::Level::Warn);
    TestEngine test({"window_null", "rhi_vulkan", "renderer_forward"}, config);
    log::setLevel(log::Level::Info);
    if (!test.ready()) {
        GTEST_SKIP() << "Vulkan is not available here: " << test.loadError << test.initError;
    }

    test.renderer().setClearColor(Vec4(0.0f, 0.0f, 0.0f, 1.0f));
    test.populate(0);  // camera at z = 6 looking at origin (distance = 6m)

    render::MaterialDesc barMat;
    barMat.baseColor = Vec4(1.0f);
    barMat.emissive = Vec3(1.0f);
    const ecs::Entity bar = test.scene().createEntity("white_bar");
    test.world().get<scene::Transform>(bar).scale = Vec3(0.2f, 4.0f, 0.2f);
    test.world().emplace<render::MeshRenderer>(
        bar, test.renderer().createMesh(assets::makeCube(1.0f)), test.renderer().createMaterial(barMat));

    const ecs::Entity ppEnt = test.scene().createEntity("dof_volume");
    auto& vol = test.world().emplace<render::PostProcessVolume>(ppEnt);
    vol.unbound = true;
    vol.settings.toneMapper = render::ToneMapper::None;
    vol.settings.bloomIntensity = 0.0f;
    vol.settings.dofFocusDistance = 6.0f;
    vol.settings.dofFocusRange = 1.0f;
    vol.settings.dofMaxBlur = 16.0f;

    const auto captureCenterRed = [&]() -> int {
        const std::filesystem::path path = std::filesystem::temp_directory_path() / "phi_tests_dof.png";
        test.engine->tick();
        test.renderer().requestScreenshot(path);
        test.engine->tick();
        const auto png = fs::readBinaryFile(path);
        std::filesystem::remove(path);
        if (!png) return -1;
        const auto img = assets::decodePng(*png);
        if (!img) return -1;
        const u8* px = img->pixels.data() + ((img->height / 2) * img->width + img->width / 2) * 4;
        return px[0];
    };

    // In focus at 6m: thin white bar stays crisp and bright at center.
    const int inFocus = captureCenterRed();
    ASSERT_GE(inFocus, 200);

    // Move focus plane to 1m: bar at 6m is strongly defocused and blurs with black surroundings.
    test.world().get<render::PostProcessVolume>(ppEnt).settings.dofFocusDistance = 1.0f;
    test.world().get<render::PostProcessVolume>(ppEnt).settings.dofFocusRange = 0.5f;
    const int outOfFocus = captureCenterRed();
    ASSERT_GE(outOfFocus, 0);

    EXPECT_GT(inFocus, outOfFocus + 40);
    EXPECT_EQ(test.device().validationErrorCount(), 0u);
}

TEST(VulkanHeadless, ResidentVisibilityTracksEditsAcrossBothSlots) {
    Config config;
    config.set("rhi.validation", "true");
    config.set("renderer.hdr", "false");
    config.set("renderer.shadows", "false");
    config.set("jobs.threads", "2");
    TestEngine test({"window_null", "rhi_vulkan", "renderer_forward"}, config);
    if (!test.ready()) {
        GTEST_SKIP() << test.loadError << test.initError;
    }
    test.populate(0);
    const auto entity = test.scene().createEntity("resident");
    auto& batch = test.world().emplace<render::InstancedMesh>(entity);
    batch.mesh = test.renderer().createMesh(assets::makeCube(0.6f));
    batch.resident = true;
    batch.instances.assign(64, Mat4(1));
    test.engine->tick();
    const auto cold = test.device().lastFrameStats();
    for (u32 i = 0; i < test.device().framesInFlight(); ++i) {
        test.engine->tick();
    }
    const auto warm = test.device().lastFrameStats();
    EXPECT_EQ(warm.instances, 64u);
    EXPECT_EQ(warm.descriptorAllocations, 0u);
    EXPECT_GT(cold.uploadedBytes, warm.uploadedBytes + 63 * sizeof(Mat4));
    batch.instances[0][3].x = 100;
    for (u32 i = 0; i < test.device().framesInFlight(); ++i) {
        test.engine->tick();
        EXPECT_EQ(test.device().lastFrameStats().instances, 63u);
    }
    test.world().get<scene::Transform>(entity).position.x = 100;
    test.engine->tick();
    EXPECT_EQ(test.device().lastFrameStats().instances, 0u);
    EXPECT_EQ(test.device().validationErrorCount(), 0u);
}

TEST(VulkanHeadless, TemporalAndCachedShadowsSurviveOddResize) {
    Config config;
    config.set("jobs.threads", "2");
    config.set("renderer.hdr", "true");
    config.set("renderer.shadows", "true");
    config.set("renderer.antialiasing", "taa");
    config.set("renderer.ssao", "true");
    config.set("renderer.depth_prepass", "true");
    config.set("renderer.cache_far_shadows", "true");
    config.set("renderer.shadow_map_size", "128");
    config.set("renderer.contact_shadows", "true");
    config.set("renderer.volumetric", "true");
    config.set("rhi.validation", "true");
    TestEngine test({"window_null", "rhi_vulkan", "renderer_forward"}, config);
    if (!test.ready()) {
        GTEST_SKIP() << test.loadError << test.initError;
    }
    test.populate(3);
    auto& window = test.engine->services().get<platform::IWindowSystem>();
    for (const Extent2D size : {Extent2D{201, 111}, Extent2D{257, 157}}) {
        ASSERT_TRUE(window.resizeOffscreen(size));
        for (int i = 0; i < 6; ++i) {
            test.engine->tick();
        }
        EXPECT_EQ(test.device().lastFrameStats().descriptorAllocations, 0u);
        const auto timings = test.device().lastGpuTimings();
        if (!timings.empty()) {
            for (const char* pass : {"taa", "cas", "opaque depth", "gtao+contact+shafts"}) {
                EXPECT_NE(std::ranges::find(timings, pass, &rhi::GpuTiming::name), timings.end()) << pass;
            }
        }
    }
    EXPECT_EQ(test.device().validationErrorCount(), 0u);
}

TEST(VulkanHeadless, InstancedMeshDrawsBatchInSingleDrawCall) {
    Config config;
    config.set("rhi.validation", "true");
    config.set("renderer.hdr", "false");
    config.set("renderer.shadows", "false");
    log::setLevel(log::Level::Warn);
    TestEngine test({"window_null", "rhi_vulkan", "renderer_forward"}, config);
    log::setLevel(log::Level::Info);
    if (!test.ready()) {
        GTEST_SKIP() << "Vulkan is not available here: " << test.loadError << test.initError;
    }

    test.renderer().setClearColor(Vec4(0.0f, 0.0f, 0.0f, 1.0f));
    test.populate(0);  // camera at z = 6 looking at origin

    render::MaterialDesc matDesc;
    matDesc.baseColor = Vec4(0.2f, 0.9f, 0.3f, 1.0f);
    matDesc.emissive = Vec3(0.2f, 0.9f, 0.3f);

    const ecs::Entity foliage = test.scene().createEntity("foliage_batch");
    auto& batch = test.world().emplace<render::InstancedMesh>(foliage);
    batch.mesh = test.renderer().createMesh(assets::makeCube(0.6f));
    batch.material = test.renderer().createMaterial(matDesc);
    // 25 instances in a 5x5 grid centered on the origin.
    for (int y = -2; y <= 2; ++y) {
        for (int x = -2; x <= 2; ++x) {
            batch.instances.push_back(glm::translate(Mat4(1.0f), Vec3(static_cast<f32>(x) * 1.1f,
                                                                      static_cast<f32>(y) * 1.1f, 0.0f)));
        }
    }

    // One batch straddles the frustum. The four remote transforms are
    // culled and must not be included in the submitted instance count.
    for (const float x : {-50.0f, -30.0f, 30.0f, 50.0f}) {
        batch.instances.push_back(glm::translate(Mat4(1.0f), Vec3(x, 0.0f, 0.0f)));
    }

    const std::filesystem::path path = std::filesystem::temp_directory_path() / "phi_tests_instanced.png";
    test.renderer().requestScreenshot(path);
    test.engine->tick();

    const auto png = fs::readBinaryFile(path);
    std::filesystem::remove(path);
    ASSERT_TRUE(png.has_value());
    const auto img = assets::decodePng(*png);
    ASSERT_TRUE(img.has_value());

    // Center instance (0, 0, 0) is rendered bright green, all 25 instances in ONE draw call!
    const u8* center = img->pixels.data() + ((img->height / 2) * img->width + img->width / 2) * 4;
    EXPECT_GT(center[1], 180);
    // HDR and shadows are off, so only the main geometry pass contributes.
    const auto stats = test.device().lastFrameStats();
    EXPECT_EQ(stats.drawCalls, 1u);
    EXPECT_EQ(stats.instances, 25u);
    EXPECT_EQ(stats.triangles, 25u * 12u);
    const auto& camera = test.world().get<render::Camera>(test.scene().find("camera"));
    const auto offset = static_cast<u32>(std::lround(2.2f * img->height / (12.0f * std::tan(camera.verticalFov / 2))));
    ASSERT_LT(offset, std::min(img->width, img->height) / 2);
    for (u32 y : {img->height / 2 - offset, img->height / 2 + offset}) {
        for (u32 x : {img->width / 2 - offset, img->width / 2 + offset}) {
            EXPECT_GT(img->pixels[(y * img->width + x) * 4 + 1], 180);
        }
    }
    EXPECT_EQ(test.device().validationErrorCount(), 0u);
}

TEST(HeadlessEngine, ResizesVirtualTargetsAndReusesTheirResources) {
    TestEngine test({"window_null", "rhi_null", "renderer_forward"});
    ASSERT_TRUE(test.ready());
    auto& windows = test.engine->services().get<platform::IWindowSystem>();
    ASSERT_TRUE(windows.isHeadless());
    test.populate(1);
    test.engine->tick();
    const auto before = test.device().resourceCounts();
    EXPECT_GT(before.textures, 0u);
    EXPECT_FALSE(windows.resizeOffscreen({0, 0}));
    ASSERT_TRUE(windows.resizeOffscreen({481, 271}));
    test.engine->tick();
    EXPECT_EQ(test.renderer().renderExtent(), (Extent2D{481, 271}));
    EXPECT_EQ(test.device().resourceCounts().textures, before.textures);
}

namespace {

// Normalized screen regions for the studio's 16:10 camera. Measure the
// reflection in display luma, and chart contrast in red to exclude jade.
struct StudioMetrics {
    double floor;
    double nearChart;
    double farChart;
    double panel;
    double edge;
};

StudioMetrics measureStudio(const assets::ImageData& image) {
    const auto region = [&](float x0, float x1, float y0, float y1, bool contrast) {
        double sum = 0.0, squares = 0.0;
        usize n = 0;
        for (u32 y = static_cast<u32>(image.height * y0); y < static_cast<u32>(image.height * y1); ++y) {
            for (u32 x = static_cast<u32>(image.width * x0); x < static_cast<u32>(image.width * x1); ++x) {
                const auto* p = &image.pixels[(y * image.width + x) * 4];
                const double value = contrast ? p[0] : 0.2126 * p[0] + 0.7152 * p[1] + 0.0722 * p[2];
                sum += value;
                squares += value * value;
                ++n;
            }
        }
        const double mean = sum / n;
        return contrast ? std::sqrt(std::max(0.0, squares / n - mean * mean)) : mean;
    };
    return {region(0.45f, 0.55f, 0.59f, 0.79f, false),
            region(0.25f, 0.39f, 0.34f, 0.48f, true),
            region(0.62f, 0.75f, 0.25f, 0.39f, true),
            region(0.47f, 0.53f, 0.22f, 0.38f, false),
            region(0.88f, 0.98f, 0.59f, 0.79f, false)};
}

double meanError(const assets::ImageData& a, const assets::ImageData& b) {
    if (!a.valid() || a.width != b.width || a.height != b.height || !b.valid()) {
        return std::numeric_limits<double>::infinity();
    }
    double error = 0;
    for (usize i = 0; i < a.pixels.size(); i += 4) {
        for (usize c = 0; c < 3; ++c) {
            error += std::abs(a.pixels[i + c] - b.pixels[i + c]);
        }
    }
    return error / (3.0 * a.width * a.height);
}

}  // namespace

TEST(VulkanHeadless, StudioCombinesReflectionsAndFocusAcrossResizeAndReload) {
    Config config;
    config.set("rhi.validation", "true");
    config.set("renderer.hdr", "true");
    config.set("renderer.bloom", "false");
    config.set("renderer.antialiasing", "none");
    config.set("renderer.tonemap", "none");
    config.set("jobs.threads", "2");
    TestEngine test({"window_null", "rhi_vulkan", "renderer_forward"}, config);
    if (!test.ready()) {
        GTEST_SKIP() << "Vulkan unavailable: " << test.loadError << test.initError;
    }
    render::ResourceNames names;
    sandbox::buildStudio(test.scene(), test.renderer(), names);
    auto serializers = scene::ComponentSerializers::withSceneComponents();
    render::addComponentSerializers(serializers);
    render::addMeshRendererSerializer(serializers, names);
    auto& world = test.world();
    const auto capture = [&]() {
        const auto path = std::filesystem::temp_directory_path() /
            std::format("phi-studio-{}.png", std::chrono::steady_clock::now().time_since_epoch().count());
        test.renderer().requestScreenshot(path);
        test.engine->tick();
        const auto png = fs::readBinaryFile(path);
        std::filesystem::remove(path);
        if (png) {
            if (auto image = assets::decodePng(*png); image && image->valid()) {
                return std::move(*image);
            }
        }
        ADD_FAILURE() << "Could not capture " << path;
        return assets::ImageData{};
    };
    for (u32 i = 0; i <= test.device().framesInFlight(); ++i) {
        test.engine->tick();
    }
    const auto first = capture();
    ASSERT_TRUE(first.valid());
    const auto on = measureStudio(first);
    const auto lens = test.scene().find("Studio lens");
    world.get<render::PostProcessVolume>(lens).enabled = false;
    const auto disabled = capture();
    ASSERT_TRUE(disabled.valid());
    const auto off = measureStudio(disabled);
    std::cout << std::format("studio off -> on: floor {:.2f} -> {:.2f}, near {:.2f} -> {:.2f}, far {:.2f} -> {:.2f}\n",
                             off.floor, on.floor, off.nearChart, on.nearChart, off.farChart, on.farChart);
    // The central strip is inside the panel's projected reflection. A
    // point-only depth test skips alternating rows at the 37 m ray length.
    EXPECT_GT(on.floor, off.floor + 65);
    EXPECT_GT(off.farChart, 40);
    EXPECT_LT(on.farChart, off.farChart * 0.7);
    EXPECT_GT(off.nearChart, 40);
    EXPECT_GT(on.nearChart, off.nearChart * 0.7);
    world.get<render::PostProcessVolume>(lens).enabled = true;
    EXPECT_LT(meanError(first, capture()), 1.0);

    auto& windows = test.engine->services().get<platform::IWindowSystem>();
    ASSERT_TRUE(windows.resizeOffscreen({480, 300}));
    const auto resized = capture();
    ASSERT_EQ(resized.width, 480u);
    ASSERT_EQ(resized.height, 300u);
    EXPECT_GT(measureStudio(resized).floor, off.floor + 20);
    const auto saved = serializers.save(world);
    world.clear();
    ASSERT_TRUE(serializers.load(world, saved));
    const auto restored = capture();
    // One code value per RGB channel allows small interpolation differences.
    const double error = meanError(resized, restored);
    std::cout << "studio reload mean absolute RGB error: " << error << '\n';
    EXPECT_LT(error, 1.0);

    // Resize with effects off, then enable only one. No descriptor may
    // reference either target destroyed at the previous resolution.
    auto& settings = world.get<render::PostProcessVolume>(test.scene().find("Studio lens")).settings;
    const auto original = settings;
    settings.ssrIntensity = settings.dofMaxBlur = 0;
    ASSERT_TRUE(windows.resizeOffscreen({320, 200}));
    EXPECT_LT(meanError(disabled, capture()), 1.0);
    settings.ssrIntensity = original.ssrIntensity;
    const auto reflectionOnly = capture();
    ASSERT_TRUE(reflectionOnly.valid());
    EXPECT_GT(measureStudio(reflectionOnly).floor, off.floor + 20);
    settings = original;
    ASSERT_TRUE(windows.resizeOffscreen({480, 300}));
    EXPECT_LT(meanError(restored, capture()), 1.0);

    const auto camera = test.scene().find("Camera");
    auto& eye = world.get<scene::Transform>(camera);
    const auto home = eye;
    for (int step = 1; step <= 6; ++step) {
        eye.position.x = 0.012f * step;
        eye.rotation = glm::angleAxis(0.004f * step, Vec3(0, 1, 0)) * home.rotation;
        const auto image = capture();
        ASSERT_TRUE(image.valid());
        const auto m = measureStudio(image);
        std::cout << std::format("studio pan {}: near contrast {:.2f}, floor {:.2f}, edge {:.2f}, panel {:.2f}\n",
                                 step, m.nearChart, m.floor, m.edge, m.panel);
        EXPECT_NEAR(m.panel, on.panel, 3.0);
        EXPECT_GT(m.floor, off.floor + 15);
    }
    // Carry the reflected panel to the right edge, then out of view.
    for (float yaw : {0.5f, 0.62f, 0.75f}) {
        eye.rotation = glm::angleAxis(yaw, Vec3(0, 1, 0)) * home.rotation;
        const auto image = capture();
        ASSERT_TRUE(image.valid());
        const auto m = measureStudio(image);
        std::cout << std::format("studio yaw {:.2f}: center {:.2f}, edge {:.2f}\n", yaw, m.floor, m.edge);
    }
    eye.rotation = glm::angleAxis(1.6f, Vec3(0, 1, 0)) * home.rotation;
    const auto cut = capture();
    ASSERT_TRUE(cut.valid());
    EXPECT_GT(meanError(cut, restored), 10.0);
    const auto held = capture();
    std::cout << "studio cut vs held mean absolute RGB error: " << meanError(cut, held) << '\n';
    EXPECT_LT(meanError(cut, held), 1.0);
    eye = home;
    EXPECT_LT(meanError(capture(), restored), 1.0);
    // Screenshot readback queues staging releases. Compare like-for-like
    // after each frame slot has drained, including the reference sample.
    for (u32 j = 0; j < test.device().framesInFlight() + 2; ++j) {
        test.engine->tick();
    }
    const auto stable = test.device().resourceCounts();
    EXPECT_EQ(stable.pendingReleases, 0u);
    EXPECT_GT(stable.textures, 0u);
    for (int i = 0; i < 3; ++i) {
        ASSERT_TRUE(windows.resizeOffscreen({320, 200}));
        test.engine->tick();
        ASSERT_TRUE(windows.resizeOffscreen({480, 300}));
        for (u32 j = 0; j < test.device().framesInFlight() + 2; ++j) {
            test.engine->tick();
        }
        EXPECT_EQ(test.device().resourceCounts(), stable);
    }
    EXPECT_EQ(test.device().validationErrorCount(), 0u);
}

TEST(HeadlessEngine, LensPanelConsumesDragWithoutTurningCameraAtBothOutputSizes) {
    TestEngine test({"window_null", "rhi_null", "renderer_forward"});
    ASSERT_TRUE(test.ready());
    auto& engine = *test.engine;
    auto& input = engine.services().get<platform::InputState>();
    auto& windows = engine.services().get<platform::IWindowSystem>();
    platform::InputActions actions(input);
    ASSERT_TRUE(actions.bind("look", "MouseRight"));
    sandbox::SettingsPanel panel;
    sandbox::LensEditor editor;
    sandbox::FlyCamera camera;
    render::ResourceNames names;
    const auto eye = sandbox::buildStudio(test.scene(), test.renderer(), names);
    auto& world = test.world();
    camera.adoptFacing(world, eye);
    const auto facing = world.get<scene::Transform>(eye).rotation;
    ASSERT_TRUE(editor.bind(test.scene()));
    const auto initial = editor.read(world);
    ASSERT_TRUE(initial);
    for (const auto extent : {Extent2D{1280, 720}, Extent2D{2560, 1440}}) {
        ASSERT_TRUE(windows.resizeOffscreen(extent));
        engine.tick();
        const auto drag = [&](float offset, bool pressed, bool released) {
            input.beginFrame();
            engine.events().publish(platform::MouseMoved{extent.width - 344.0 + offset, 99});
            if (pressed || released) {
                engine.events().publish(platform::MouseButtonEvent{platform::MouseButton::Left, pressed});
                engine.events().publish(platform::MouseButtonEvent{platform::MouseButton::Right, pressed});
            }
            panel.drawLens(engine, world, &input, editor, world.get<scene::Transform>(eye).position, false);
            camera.update(world, actions, input, windows.primaryWindow(), 0.016f, panel.wantsPointer());
            EXPECT_EQ(world.get<scene::Transform>(eye).rotation, facing);
            if (!released) {
                EXPECT_TRUE(panel.wantsPointer());
            }
        };
        drag(32, true, false);
        EXPECT_NEAR(editor.read(world)->intensity, 32.0f / 326.0f, 1e-4f);
        drag(163, false, false);
        EXPECT_FLOAT_EQ(editor.read(world)->intensity, 0.5f);
        drag(-100, false, false);  // captured outside the panel
        EXPECT_FLOAT_EQ(editor.read(world)->intensity, 0.0f);
        drag(-100, false, true);
        EXPECT_TRUE(editor.undo(world));
        EXPECT_FALSE(editor.undo(world));
        EXPECT_EQ(editor.read(world), initial);
    }
}

TEST(VulkanHeadless, GraphPoolReusesResourcesOnlyAfterTheirFrameSlotRetires) {
    Config config;
    config.set("rhi.validation", "true");
    config.set("jobs.threads", "2");
    TestEngine test({"window_null", "rhi_vulkan"}, config);
    if (!test.ready()) {
        GTEST_SKIP() << "Vulkan is not available here: " << test.loadError << test.initError;
    }
    auto& device = test.device();
    render::RenderGraphResourcePool pool;
    rhi::TextureDesc texture;
    texture.width = texture.height = 32;
    texture.format = rhi::Format::R8Unorm;
    texture.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::Sampled;
    rhi::BufferDesc buffer;
    buffer.size = 128;
    buffer.usage = rhi::BufferUsage::Storage;
    const auto slots = device.framesInFlight();
    std::vector<rhi::TextureHandle> images(slots);
    std::vector<rhi::BufferHandle> data(slots);
    for (u32 frame = 0; frame < 3 * slots; ++frame) {
        device.beginFrame();
        const auto slot = device.frameSlot();
        const auto image = pool.acquireTexture(device, texture, frame, 0, 1);
        const auto bytes = pool.acquireBuffer(device, buffer, frame, 0, 1);
        EXPECT_TRUE(image.valid() && bytes.valid());
        if (frame < slots) {
            images[slot] = image;
            data[slot] = bytes;
        } else {
            EXPECT_EQ(images[slot], image);
            EXPECT_EQ(data[slot], bytes);
        }
        device.endFrame();
    }
    EXPECT_EQ(pool.textureCount(), slots);
    EXPECT_EQ(pool.bufferCount(), slots);
    pool.clear(device);
    EXPECT_EQ(device.validationErrorCount(), 0u);
}

TEST(HeadlessEngine, RendererRegistersConsoleVariablesAndRemovesThemOnShutdown) {
    Config config;
    config.set("renderer.hdr", "true");
    config.set("renderer.ssao", "true");
    config.set("renderer.tonemap", "agx");
    TestEngine test({"window_null", "rhi_null", "renderer_forward"}, config);
    ASSERT_TRUE(test.ready()) << test.loadError << test.initError;
    const std::shared_ptr<Console> console = test.console;

    // Startup values come from the renderer.* configuration.
    EXPECT_TRUE(console->getBool("r.ssao"));
    EXPECT_EQ(console->getString("r.tonemap"), "agx");
    EXPECT_FLOAT_EQ(console->getFloat("r.exposure"), 1.0f);
    EXPECT_GE(console->complete("r.").size(), 20u);

    // Values outside what the renderer takes are refused, and say why.
    const auto badTonemap = console->execute("r.tonemap filmic");
    ASSERT_FALSE(badTonemap.has_value());
    EXPECT_NE(badTonemap.error().message.find("aces"), std::string::npos);
    EXPECT_FALSE(console->execute("r.bloom.intensity 3").has_value());
    EXPECT_TRUE(console->execute("r.ssr 1").has_value());
    test.populate(1);
    test.engine->tick();  // renders with the new settings

    test.engine->shutdown();
    EXPECT_FALSE(console->hasCVar("r.ssao"));
    EXPECT_TRUE(console->complete("r.").empty());
}

TEST(VulkanHeadless, ConsoleVariablesChangeTheImageWhileRunning) {
    Config config;
    config.set("rhi.validation", "true");
    config.set("renderer.hdr", "true");
    config.set("renderer.bloom", "false");
    config.set("renderer.antialiasing", "none");
    config.set("renderer.tonemap", "none");
    log::setLevel(log::Level::Warn);
    TestEngine test({"window_null", "rhi_vulkan", "renderer_forward"}, config);
    log::setLevel(log::Level::Info);
    if (!test.ready()) {
        GTEST_SKIP() << "Vulkan is not available here: " << test.loadError << test.initError;
    }
    test.populate(0);  // camera at z = 6 looking down -Z
    const ecs::Entity sun = test.scene().createEntity("sun");
    test.world().emplace<render::DirectionalLight>(
        sun, render::DirectionalLight{.direction = Vec3(0.0f, 0.0f, -1.0f),
                                      .color = Vec3(1.0f),
                                      .intensity = 1.0f,
                                      .ambient = Vec3(0.0f),
                                      .castShadows = false});
    render::MaterialDesc red;
    red.baseColor = Vec4(0.8f, 0.1f, 0.05f, 1.0f);
    red.specular = 0.0f;
    const ecs::Entity wall = test.scene().createEntity("wall");
    test.world().get<scene::Transform>(wall).scale = Vec3(20.0f, 20.0f, 1.0f);
    test.world().emplace<render::MeshRenderer>(wall, test.renderer().createMesh(assets::makeCube()),
                                               test.renderer().createMaterial(red));

    const auto center = [&]() -> std::array<int, 3> {
        const std::filesystem::path path = std::filesystem::temp_directory_path() / "phi_tests_cvars.png";
        test.renderer().requestScreenshot(path);
        test.engine->tick();
        const auto png = fs::readBinaryFile(path);
        std::filesystem::remove(path);
        const auto image = png ? assets::decodePng(*png) : Result<assets::ImageData>{};
        if (!image) {
            return {-1, -1, -1};
        }
        const u8* pixel = image->pixels.data() + ((image->height / 2) * image->width + image->width / 2) * 4;
        return {pixel[0], pixel[1], pixel[2]};
    };

    test.engine->tick();
    const auto lit = center();
    ASSERT_GT(lit[0], 60);
    EXPECT_GT(lit[0], lit[1] + 40);  // red

    // Same scene, same frame setup: only the console changed.
    ASSERT_TRUE(test.console->execute("r.exposure 0.25").has_value());
    const auto darker = center();
    EXPECT_LT(darker[0], lit[0] - 30);

    ASSERT_TRUE(test.console->execute("r.exposure 1").has_value());
    ASSERT_TRUE(test.console->execute("r.saturation 0").has_value());
    const auto gray = center();
    EXPECT_NEAR(gray[0], gray[1], 3);
    EXPECT_NEAR(gray[1], gray[2], 3);

    // Turning FXAA on at run time makes its target on the next frame.
    ASSERT_TRUE(test.console->execute("r.fxaa 1").has_value());
    const auto smoothed = center();
    EXPECT_NEAR(smoothed[0], gray[0], 3);
    EXPECT_EQ(test.device().validationErrorCount(), 0u);
}
