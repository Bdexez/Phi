#include <gtest/gtest.h>

#include <phi/animation/Sequencer.hpp>
#include <phi/ecs/World.hpp>
#include <phi/scene/Components.hpp>

using namespace phi;
using namespace phi::animation;

TEST(Sequencer, AnimatesTransformFloatTracksAndFiresEvents) {
    ecs::World world;
    const ecs::Entity camera = world.create();
    world.emplace<scene::Transform>(camera);

    auto seq = std::make_shared<LevelSequence>();
    seq->name = "IntroCutscene";

    TransformTrack camTrack;
    camTrack.target = camera;
    camTrack.keys.push_back({0.0f, Vec3(0.0f, 0.0f, 0.0f), Quat(1, 0, 0, 0), Vec3(1.0f), KeyInterp::Linear});
    camTrack.keys.push_back({2.0f, Vec3(10.0f, 4.0f, 0.0f), Quat(1, 0, 0, 0), Vec3(2.0f), KeyInterp::Linear});
    seq->transformTracks.push_back(std::move(camTrack));

    f32 currentFov = 60.0f;
    FloatTrack fovTrack;
    fovTrack.name = "Camera.FOV";
    fovTrack.keys.push_back({0.0f, 60.0f, KeyInterp::SmoothStep});
    fovTrack.keys.push_back({2.0f, 40.0f, KeyInterp::Linear});
    fovTrack.apply = [&](f32 v) { currentFov = v; };
    seq->floatTracks.push_back(std::move(fovTrack));

    std::vector<std::string> fired;
    seq->events.push_back({0.5f, "PlayMusic", [&]() { fired.push_back("PlayMusic"); }});
    seq->events.push_back({1.5f, "FadeTitle", [&]() { fired.push_back("FadeTitle"); }});
    seq->finalize();

    EXPECT_FLOAT_EQ(seq->duration, 2.0f);

    const ecs::Entity director = world.create();
    auto& player = world.emplace<SequencePlayer>(director);
    player.sequence = seq;
    player.loop = false;

    // Advance to t = 1.0s (midpoint).
    updateSequences(world, 1.0f);
    EXPECT_NEAR(world.get<scene::Transform>(camera).position.x, 5.0f, 1e-3f);
    EXPECT_NEAR(world.get<scene::Transform>(camera).position.y, 2.0f, 1e-3f);
    EXPECT_NEAR(world.get<scene::Transform>(camera).scale.x, 1.5f, 1e-3f);
    EXPECT_NEAR(currentFov, 50.0f, 1e-3f);
    ASSERT_EQ(fired.size(), 1u);
    EXPECT_EQ(fired[0], "PlayMusic");

    // Advance past end (t = 2.0s): finishes playback and fires FadeTitle once.
    updateSequences(world, 1.2f);
    EXPECT_FALSE(player.playing);
    EXPECT_NEAR(world.get<scene::Transform>(camera).position.x, 10.0f, 1e-3f);
    ASSERT_EQ(fired.size(), 2u);
    EXPECT_EQ(fired[1], "FadeTitle");
}
