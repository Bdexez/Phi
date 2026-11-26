#include <gtest/gtest.h>

#include <phi/ecs/World.hpp>
#include <phi/scene/Components.hpp>
#include <phi/scene/Spline.hpp>

using namespace phi;
using namespace phi::scene;

TEST(Spline, ConstantSpeedArcLengthAndClosestPoint) {
    // Non-uniformly spaced control points along X: 0 -> 1 -> 10.
    // Parameter t=0.5 would be at x=1, whereas arc-length distance 5.0 must land at x=5.0!
    Spline spline;
    spline.points = {
        Vec3(0.0f, 0.0f, 0.0f),
        Vec3(1.0f, 0.0f, 0.0f),
        Vec3(10.0f, 0.0f, 0.0f),
    };
    spline.rebuildLengthTable(32);

    EXPECT_NEAR(spline.length(), 10.0f, 1e-2f);
    const Vec3 mid = spline.sampleAtDistance(5.0f);
    EXPECT_NEAR(mid.x, 5.0f, 0.05f);
    EXPECT_NEAR(mid.y, 0.0f, 1e-3f);

    const Vec3 tan = spline.tangentAtDistance(5.0f);
    EXPECT_NEAR(tan.x, 1.0f, 1e-3f);

    // Closest point to (7, 3, 0) lies at distance ~7.0.
    const f32 closest = spline.findClosestDistance(Vec3(7.0f, 3.0f, 0.0f));
    EXPECT_NEAR(closest, 7.0f, 0.05f);
}

TEST(Spline, ClosedLoopAndSplineFollowerMovement) {
    ecs::World world;
    const ecs::Entity track = world.create();
    auto& spline = world.emplace<Spline>(track);
    spline.closed = true;
    spline.points = {
        Vec3(1.0f, 0.0f, 0.0f),
        Vec3(0.0f, 0.0f, 1.0f),
        Vec3(-1.0f, 0.0f, 0.0f),
        Vec3(0.0f, 0.0f, -1.0f),
    };
    spline.rebuildLengthTable(32);

    // Smooth closed square loop has perimeter close to 2*pi (~6.28).
    const f32 len = spline.length();
    EXPECT_GT(len, 5.8f);
    EXPECT_LT(len, 6.8f);
    EXPECT_NEAR(glm::length(spline.sampleAtDistance(0.0f) - spline.sampleAtDistance(len)), 0.0f, 1e-3f);

    const ecs::Entity cart = world.create();
    world.emplace<Transform>(cart);
    auto& follower = world.emplace<SplineFollower>(cart);
    follower.splineEntity = track;
    follower.speed = len / 2.0f;  // 1 full lap in 2 seconds
    follower.loop = true;

    updateSplineFollowers(world, 0.5f);  // quarter lap -> near (0, 0, 1)
    EXPECT_NEAR(world.get<Transform>(cart).position.z, 1.0f, 0.08f);

    // Full lap wraps cleanly back near start (1, 0, 0).
    updateSplineFollowers(world, 1.5f);
    EXPECT_NEAR(world.get<Transform>(cart).position.x, 1.0f, 0.08f);
}
