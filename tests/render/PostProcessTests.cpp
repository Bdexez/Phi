#include <phi/render/PostProcess.hpp>
#include <phi/render/Serialization.hpp>
#include <phi/scene/Scene.hpp>

#include <gtest/gtest.h>

#include <limits>

using namespace phi;
using namespace phi::render;

TEST(PostProcessVolumes, BlendsByPriorityAndSpatialRadius) {
    scene::Scene level("level");
    ecs::World& world = level.world();

    PostProcessSettings base;
    base.exposure = 1.0f;
    base.saturation = 1.0f;
    base.vignette = 0.0f;
    base.toneMapper = ToneMapper::Aces;

    // Global unbound volume with priority 0.
    const ecs::Entity global = level.createEntity("Global");
    PostProcessVolume globalVol;
    globalVol.unbound = true;
    globalVol.priority = 0.0f;
    globalVol.settings.exposure = 2.0f;
    globalVol.settings.saturation = 0.8f;
    globalVol.settings.toneMapper = ToneMapper::AgX;
    world.emplace<PostProcessVolume>(global, globalVol);

    // Bounded cave volume centered at (10, 0, 0), half-extents (2, 2, 2), blend radius 4, priority 10.
    const ecs::Entity cave = level.createEntity("Cave");
    world.get<scene::Transform>(cave).position = Vec3(10.0f, 0.0f, 0.0f);
    PostProcessVolume caveVol;
    caveVol.unbound = false;
    caveVol.extents = Vec3(2.0f);
    caveVol.blendRadius = 4.0f;
    caveVol.priority = 10.0f;
    caveVol.settings.exposure = 0.4f;
    caveVol.settings.vignette = 0.8f;
    caveVol.settings.saturation = 0.2f;
    caveVol.settings.toneMapper = ToneMapper::Reinhard;
    world.emplace<PostProcessVolume>(cave, caveVol);

    // Disabled volume with even higher priority must be ignored.
    const ecs::Entity disabled = level.createEntity("Disabled");
    PostProcessVolume offVol;
    offVol.unbound = true;
    offVol.priority = 100.0f;
    offVol.enabled = false;
    offVol.settings.exposure = 99.0f;
    world.emplace<PostProcessVolume>(disabled, offVol);

    scene::updateWorldTransforms(world);

    // Far outside the cave (x = 0): purely the unbound global volume.
    const PostProcessSettings outside = blendPostProcessVolumes(world, Vec3(0.0f), base);
    EXPECT_FLOAT_EQ(outside.exposure, 2.0f);
    EXPECT_FLOAT_EQ(outside.saturation, 0.8f);
    EXPECT_FLOAT_EQ(outside.vignette, 0.0f);
    EXPECT_EQ(outside.toneMapper, ToneMapper::AgX);

    // Halfway through the blend radius (box edge is at x = 8, blend ends at x = 4 -> x = 6 is 50%).
    const PostProcessSettings half = blendPostProcessVolumes(world, Vec3(6.0f, 0.0f, 0.0f), base);
    EXPECT_NEAR(half.exposure, 1.2f, 1e-4f);    // lerp(2.0, 0.4, 0.5)
    EXPECT_NEAR(half.saturation, 0.5f, 1e-4f);  // lerp(0.8, 0.2, 0.5)
    EXPECT_NEAR(half.vignette, 0.4f, 1e-4f);    // lerp(0.0, 0.8, 0.5)
    EXPECT_EQ(half.toneMapper, ToneMapper::Reinhard);

    // Inside the cave (x = 10): full cave volume override.
    const PostProcessSettings inside = blendPostProcessVolumes(world, Vec3(10.0f, 0.0f, 0.0f), base);
    EXPECT_FLOAT_EQ(inside.exposure, 0.4f);
    EXPECT_FLOAT_EQ(inside.vignette, 0.8f);
    EXPECT_FLOAT_EQ(inside.saturation, 0.2f);
    EXPECT_EQ(inside.toneMapper, ToneMapper::Reinhard);
}

TEST(PostProcessVolumes, RoundTripsThroughSceneFiles) {
    scene::ComponentSerializers serializers = scene::ComponentSerializers::withSceneComponents();
    render::addComponentSerializers(serializers);

    scene::Scene source("source");
    const ecs::Entity entity = source.createEntity("Grading");
    PostProcessVolume vol;
    vol.settings.exposure = 1.4f;
    vol.settings.toneMapper = ToneMapper::AgX;
    vol.settings.vignette = 0.35f;
    vol.settings.chromaticAberration = 0.015f;
    vol.settings.saturation = 1.25f;
    vol.settings.contrast = 1.1f;
    vol.settings.temperature = 0.3f;
    vol.settings.tint = -0.15f;
    vol.settings.colorFilter = Vec3(1.0f, 0.9f, 0.85f);
    vol.settings.autoExposure = true;
    vol.settings.minExposure = 0.2f;
    vol.settings.maxExposure = 6.0f;
    vol.settings.exposureAdaptationSpeed = 4.5f;
    vol.settings.autoExposureKey = 0.22f;
    vol.settings.ssrIntensity = 0.65f;
    vol.settings.ssrMaxDistance = 37.0f;
    vol.settings.dofFocusDistance = 4.25f;
    vol.settings.dofFocusRange = 0.75f;
    vol.settings.dofMaxBlur = 9.0f;
    vol.extents = Vec3(5.0f, 3.0f, 7.0f);
    vol.blendRadius = 3.5f;
    vol.priority = 4.0f;
    vol.unbound = false;
    source.world().emplace<PostProcessVolume>(entity, vol);

    scene::Scene copy("copy");
    const auto loaded = serializers.load(copy.world(), serializers.save(source.world()));
    ASSERT_TRUE(loaded.has_value()) << loaded.error().message;
    const PostProcessVolume& out = copy.world().get<PostProcessVolume>(copy.find("Grading"));
    EXPECT_FLOAT_EQ(out.settings.exposure, 1.4f);
    EXPECT_EQ(out.settings.toneMapper, ToneMapper::AgX);
    EXPECT_FLOAT_EQ(out.settings.vignette, 0.35f);
    EXPECT_FLOAT_EQ(out.settings.chromaticAberration, 0.015f);
    EXPECT_FLOAT_EQ(out.settings.saturation, 1.25f);
    EXPECT_FLOAT_EQ(out.settings.contrast, 1.1f);
    EXPECT_FLOAT_EQ(out.settings.temperature, 0.3f);
    EXPECT_FLOAT_EQ(out.settings.tint, -0.15f);
    EXPECT_EQ(out.settings.colorFilter, Vec3(1.0f, 0.9f, 0.85f));
    EXPECT_TRUE(out.settings.autoExposure);
    EXPECT_FLOAT_EQ(out.settings.minExposure, 0.2f);
    EXPECT_FLOAT_EQ(out.settings.maxExposure, 6.0f);
    EXPECT_FLOAT_EQ(out.settings.exposureAdaptationSpeed, 4.5f);
    EXPECT_FLOAT_EQ(out.settings.autoExposureKey, 0.22f);
    EXPECT_EQ(out.extents, Vec3(5.0f, 3.0f, 7.0f));
    EXPECT_FLOAT_EQ(out.blendRadius, 3.5f);
    EXPECT_FLOAT_EQ(out.priority, 4.0f);
    EXPECT_FALSE(out.unbound);

    const auto check = [](const PostProcessSettings& settings) {
        EXPECT_FLOAT_EQ(settings.ssrIntensity, 0.65f);
        EXPECT_FLOAT_EQ(settings.ssrMaxDistance, 37.0f);
        EXPECT_FLOAT_EQ(settings.dofFocusDistance, 4.25f);
        EXPECT_FLOAT_EQ(settings.dofFocusRange, 0.75f);
        EXPECT_FLOAT_EQ(settings.dofMaxBlur, 9.0f);
    };
    check(out.settings);
    check(blendPostProcessVolumes(copy.world(), Vec3(0.0f), {}));

    scene::Scene reopened("reopened");
    ASSERT_TRUE(serializers.load(reopened.world(), serializers.save(copy.world())));
    check(blendPostProcessVolumes(reopened.world(), Vec3(0.0f), {}));
}

TEST(PostProcessVolumes, LegacyDefaultsAndMalformedFieldRollback) {
    auto serializers = scene::ComponentSerializers::withSceneComponents();
    render::addComponentSerializers(serializers);
    scene::Scene level("legacy");
    ecs::World& world = level.world();
    ASSERT_TRUE(serializers.load(world, "[entity.0]\nName.value = Old\nPostProcessVolume.exposure = 2\n"));
    const auto original = level.find("Old");
    const auto& s = world.get<PostProcessVolume>(original).settings;
    EXPECT_FLOAT_EQ(s.ssrIntensity, 0.0f);
    EXPECT_FLOAT_EQ(s.ssrMaxDistance, 15.0f);
    EXPECT_FLOAT_EQ(s.dofFocusDistance, 10.0f);
    EXPECT_FLOAT_EQ(s.dofFocusRange, 5.0f);
    EXPECT_FLOAT_EQ(s.dofMaxBlur, 0.0f);

    EXPECT_FALSE(serializers.load(world, "[entity.0]\nName.value = New\n[entity.1]\n"
                                         "PostProcessVolume.dof_focus_range = broken\n"));
    EXPECT_FALSE(serializers.load(world, "[entity.0]\nPostProcessVolume.ssr_intensity = nan\n"));
    EXPECT_FALSE(serializers.load(world, "[entity.0]\nPostProcessVolume.dof_max_blur = inf\n"));
    EXPECT_EQ(world.entityCount(), 1u);
    EXPECT_EQ(level.find("Old"), original);
    EXPECT_FLOAT_EQ(world.get<PostProcessVolume>(original).settings.exposure, 2.0f);
}

TEST(PostProcessVolumes, ClampsBeforeWeightingAndIgnoresInvalidOverrides) {
    scene::Scene level("stack");
    ecs::World& world = level.world();
    PostProcessVolume high;
    high.priority = 10.0f;
    high.blendWeight = 0.5f;
    high.settings.ssrIntensity = 3.0f;
    high.settings.ssrMaxDistance = -5.0f;
    high.settings.dofFocusDistance = 800.0f;
    high.settings.dofFocusRange = -10.0f;
    high.settings.dofMaxBlur = 90.0f;
    world.emplace<PostProcessVolume>(level.createEntity("high"), high);

    PostProcessVolume low;
    low.settings.ssrIntensity = 0.2f;
    low.settings.ssrMaxDistance = 9.0f;
    low.settings.dofFocusDistance = 8.0f;
    low.settings.dofFocusRange = 1.95f;
    low.settings.dofMaxBlur = 4.0f;
    world.emplace<PostProcessVolume>(level.createEntity("low"), low);
    PostProcessVolume invalid;
    invalid.priority = 20.0f;
    invalid.settings.ssrIntensity = std::numeric_limits<f32>::infinity();
    invalid.settings.ssrMaxDistance = std::numeric_limits<f32>::quiet_NaN();
    invalid.settings.dofFocusDistance = -std::numeric_limits<f32>::infinity();
    invalid.settings.dofFocusRange = invalid.settings.ssrMaxDistance;
    invalid.settings.dofMaxBlur = invalid.settings.ssrIntensity;
    world.emplace<PostProcessVolume>(level.createEntity("invalid"), invalid);
    high.enabled = false;
    high.priority = 30.0f;
    world.emplace<PostProcessVolume>(level.createEntity("off"), high);

    const auto s = blendPostProcessVolumes(world, Vec3(0.0f), {});
    EXPECT_FLOAT_EQ(s.ssrIntensity, 0.6f);
    EXPECT_FLOAT_EQ(s.ssrMaxDistance, 5.0f);
    EXPECT_FLOAT_EQ(s.dofFocusDistance, 254.0f);
    EXPECT_FLOAT_EQ(s.dofFocusRange, 1.0f);
    EXPECT_FLOAT_EQ(s.dofMaxBlur, 18.0f);
}
