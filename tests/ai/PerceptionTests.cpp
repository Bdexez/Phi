#include <gtest/gtest.h>

#include <phi/ai/Perception.hpp>
#include <phi/ecs/World.hpp>
#include <phi/scene/Components.hpp>

using namespace phi;
using namespace phi::ai;

TEST(Perception, SightConeHysteresisOcclusionAndMemoryDecay) {
    ecs::World world;

    // Guard at origin facing -Z (default forward).
    const ecs::Entity guard = world.create();
    world.emplace<scene::Transform>(guard).position = Vec3(0.0f, 0.0f, 0.0f);
    auto& perc = world.emplace<PerceptionComponent>(guard);
    perc.teamId = 1;
    perc.sightRadius = 10.0f;
    perc.loseSightRadius = 14.0f;
    perc.halfFovRadians = glm::radians(45.0f);
    perc.maxStimulusAge = 2.0f;

    // Player starts behind guard (+Z) -> outside vision cone.
    const ecs::Entity player = world.create();
    world.emplace<scene::Transform>(player).position = Vec3(0.0f, 0.0f, 5.0f);
    world.emplace<PerceptionTarget>(player).teamId = 0;

    updatePerception(world, 0.1f);
    EXPECT_FALSE(perc.canSee(player));

    // Player moves in front of guard at z = -8 (within 10m sightRadius).
    world.get<scene::Transform>(player).position = Vec3(0.0f, 0.0f, -8.0f);
    updatePerception(world, 0.1f);
    EXPECT_TRUE(perc.canSee(player));

    // Player backs up to z = -12 (beyond sightRadius=10, but inside loseSightRadius=14 -> still seen!).
    world.get<scene::Transform>(player).position = Vec3(0.0f, 0.0f, -12.0f);
    updatePerception(world, 0.1f);
    EXPECT_TRUE(perc.canSee(player));

    // Wall blocks line of sight -> no longer actively seen, but remembered for maxStimulusAge=2s.
    bool wallBlocked = true;
    const LineOfSightFn los = [&](const Vec3&, const Vec3&, ecs::Entity, ecs::Entity) {
        return !wallBlocked;
    };
    updatePerception(world, 0.5f, los);
    EXPECT_FALSE(perc.canSee(player));
    ASSERT_NE(perc.findStimulus(player, SenseType::Sight), nullptr);

    // After 2.5s total age, stimulus is forgotten.
    updatePerception(world, 2.5f, los);
    EXPECT_EQ(perc.findStimulus(player, SenseType::Sight), nullptr);
}

TEST(Perception, HearingDeliversNoiseEventsWithinRangeAndTeamFilter) {
    ecs::World world;

    const ecs::Entity guard = world.create();
    world.emplace<scene::Transform>(guard).position = Vec3(0.0f, 0.0f, 0.0f);
    auto& perc = world.emplace<PerceptionComponent>(guard);
    perc.teamId = 1;
    perc.hearingRadius = 15.0f;
    perc.maxStimulusAge = 3.0f;

    const ecs::Entity player = world.create();
    world.emplace<scene::Transform>(player).position = Vec3(8.0f, 0.0f, 0.0f);

    // Friendly noise (team 1) is ignored.
    reportNoiseEvent(world, NoiseEvent{player, Vec3(5.0f, 0.0f, 0.0f), 12.0f, 1.0f, 1u});
    EXPECT_EQ(perc.mostRecentStimulus(), nullptr);

    // Enemy noise (team 0) at distance 8m within 12m range is heard!
    reportNoiseEvent(world, NoiseEvent{player, Vec3(8.0f, 0.0f, 0.0f), 12.0f, 1.0f, 0u});
    const Stimulus* heard = perc.findStimulus(player, SenseType::Hearing);
    ASSERT_NE(heard, nullptr);
    EXPECT_TRUE(heard->active);
    EXPECT_NEAR(heard->location.x, 8.0f, 1e-4f);
    EXPECT_GT(heard->strength, 0.2f);
}
