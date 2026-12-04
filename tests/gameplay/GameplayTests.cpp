#include <phi/gameplay/Gameplay.hpp>
#include <phi/scene/Components.hpp>
#include <phi/scene/Scene.hpp>

#include <gtest/gtest.h>

#include <numbers>

using namespace phi;

TEST(Gameplay, RotatorsTurnInGameTime) {
    scene::Scene level("level");
    const ecs::Entity wheel = level.createEntity("Wheel");
    level.world().emplace<gameplay::Rotator>(wheel, Vec3(0.0f, 2.0f, 0.0f), std::numbers::pi_v<f32>);
    gameplay::updateRotators(level.world(), 0.5f);  // a quarter turn about Y
    const Vec3 forward = level.world().get<scene::Transform>(wheel).rotation * Vec3(0.0f, 0.0f, -1.0f);
    EXPECT_NEAR(forward.x, -1.0f, 1e-5f);
    EXPECT_NEAR(forward.z, 0.0f, 1e-5f);
    gameplay::updateRotators(level.world(), 0.0f);  // paused: still
    EXPECT_NEAR((level.world().get<scene::Transform>(wheel).rotation * Vec3(0.0f, 0.0f, -1.0f)).x, -1.0f, 1e-5f);
}

TEST(Gameplay, CollectiblesArePickedUpWithinReach) {
    scene::Scene level("level");
    ecs::World& world = level.world();
    const auto coin = [&](const char* name, const Vec3& at, f32 radius) {
        const ecs::Entity entity = level.createEntity(name);
        world.get<scene::WorldTransform>(entity).matrix = glm::translate(Mat4(1.0f), at);
        world.emplace<gameplay::Collectible>(entity, radius, 5u);
        return entity;
    };
    const ecs::Entity near = coin("Near", Vec3(1.0f, 0.0f, 0.0f), 1.5f);
    const ecs::Entity far = coin("Far", Vec3(10.0f, 0.0f, 0.0f), 1.5f);
    const ecs::Entity part = level.createEntity("Glint");  // attached below the near coin
    world.emplace<scene::Parent>(part, near);
    EXPECT_EQ(gameplay::collectibleCount(world), 2u);

    const auto collected = gameplay::updateCollectibles(world, Vec3(0.0f));
    ASSERT_EQ(collected.size(), 1u);
    EXPECT_EQ(collected[0].name, "Near");
    EXPECT_EQ(collected[0].points, 5u);
    EXPECT_EQ(collected[0].remaining, 1u);
    EXPECT_FALSE(world.alive(near));
    EXPECT_FALSE(world.alive(part));
    EXPECT_TRUE(world.alive(far));
    EXPECT_TRUE(gameplay::updateCollectibles(world, Vec3(0.0f)).empty());

    // On the ground, under eyes 1.7 m up: the body reaches it.
    const ecs::Entity low = coin("Low", Vec3(0.5f, 0.0f, 20.0f), 1.0f);
    EXPECT_TRUE(gameplay::updateCollectibles(world, Vec3(0.0f, 1.7f, 18.0f)).empty());  // 2 m away
    EXPECT_EQ(gameplay::updateCollectibles(world, Vec3(0.0f, 1.7f, 20.0f)).size(), 1u);
    EXPECT_FALSE(world.alive(low));
    // Over the head: only within the radius of the eyes.
    coin("High", Vec3(0.0f, 4.0f, 30.0f), 1.0f);
    EXPECT_TRUE(gameplay::updateCollectibles(world, Vec3(0.0f, 1.7f, 30.0f)).empty());
    EXPECT_EQ(gameplay::updateCollectibles(world, Vec3(0.0f, 3.2f, 30.0f)).size(), 1u);
}

TEST(Gameplay, ComponentsAreSavedWithTheLevel) {
    scene::ComponentSerializers serializers = scene::ComponentSerializers::withSceneComponents();
    gameplay::addComponentSerializers(serializers);
    scene::Scene level("level");
    const ecs::Entity gem = level.createEntity("Gem");
    level.world().emplace<gameplay::Rotator>(gem, Vec3(0.0f, 1.0f, 0.0f), 2.5f);
    level.world().emplace<gameplay::Collectible>(gem, 0.75f, 3u);
    const ecs::Entity hero = level.createEntity("Hero");
    level.world().emplace<gameplay::Player>(hero);
    const std::string text = serializers.save(level.world());

    scene::Scene copy("copy");
    const auto loaded = serializers.load(copy.world(), text);
    ASSERT_TRUE(loaded.has_value()) << loaded.error().message;
    ASSERT_EQ(loaded->size(), 2u);
    const auto& rotator = copy.world().get<gameplay::Rotator>((*loaded)[0]);
    EXPECT_FLOAT_EQ(rotator.speed, 2.5f);
    EXPECT_FLOAT_EQ(copy.world().get<gameplay::Collectible>((*loaded)[0]).radius, 0.75f);
    EXPECT_EQ(copy.world().get<gameplay::Collectible>((*loaded)[0]).points, 3u);
    EXPECT_TRUE(copy.world().has<gameplay::Player>((*loaded)[1]));
}
