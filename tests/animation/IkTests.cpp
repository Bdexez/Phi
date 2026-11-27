#include <gtest/gtest.h>

#include <phi/animation/Ik.hpp>
#include <phi/ecs/World.hpp>
#include <phi/scene/Components.hpp>

using namespace phi;
using namespace phi::animation;

TEST(Ik, TwoBoneSolverReachesTargetPreservesLengthsAndHonorsPole) {
    // Straight leg pointing down: hip (0,2,0), knee (0,1,0), foot (0,0,0), each segment = 1.0m.
    const Vec3 hip(0.0f, 2.0f, 0.0f);
    const Vec3 knee(0.0f, 1.0f, 0.0f);
    const Vec3 foot(0.0f, 0.0f, 0.0f);

    // Reachable target lifted forward and up; pole in +Z so knee bends forward (+Z).
    const Vec3 target(0.0f, 0.8f, 0.6f);
    const Vec3 pole(0.0f, 1.0f, 2.0f);

    const TwoBoneIkResult res = solveTwoBoneIk(hip, knee, foot, target, pole, 1.0f);
    EXPECT_TRUE(res.reached);
    EXPECT_NEAR(glm::length(res.endPosition - target), 0.0f, 1e-3f);
    EXPECT_NEAR(glm::length(res.midPosition - hip), 1.0f, 1e-3f);
    EXPECT_NEAR(glm::length(res.endPosition - res.midPosition), 1.0f, 1e-3f);
    EXPECT_GT(res.midPosition.z, 0.2f);  // Knee bent toward +Z pole!

    // Unreachable target (distance 5m > 2m): clamps cleanly along hip->target without NaNs.
    const TwoBoneIkResult farRes = solveTwoBoneIk(hip, knee, foot, Vec3(0.0f, 2.0f, 5.0f), pole, 1.0f);
    EXPECT_FALSE(farRes.reached);
    EXPECT_NEAR(glm::length(farRes.endPosition - hip), 2.0f, 2e-3f);
    EXPECT_NEAR(farRes.endPosition.z, 2.0f, 2e-3f);

    // Half weight blends partway between original foot and target.
    const TwoBoneIkResult halfRes = solveTwoBoneIk(hip, knee, foot, target, pole, 0.5f);
    EXPECT_GT(halfRes.endPosition.y, 0.1f);
    EXPECT_LT(halfRes.endPosition.y, 0.75f);
}

TEST(Ik, AimSolverAlignsTowardTargetWithAngularClamp) {
    const Vec3 headPos(0.0f, 1.7f, 0.0f);
    const Vec3 forward(0.0f, 0.0f, -1.0f);
    const Vec3 targetRight(5.0f, 1.7f, 0.0f);  // 90 degrees to the right (+X)

    // Full rotation aligns forward directly onto +X.
    const Quat fullRot = solveAimIk(headPos, forward, targetRight, std::numbers::pi_v<f32>, 1.0f);
    const Vec3 aimed = fullRot * forward;
    EXPECT_NEAR(aimed.x, 1.0f, 1e-4f);
    EXPECT_NEAR(aimed.z, 0.0f, 1e-4f);

    // Clamped to 30 degrees max turn.
    const f32 maxAngle = glm::radians(30.0f);
    const Quat clampedRot = solveAimIk(headPos, forward, targetRight, maxAngle, 1.0f);
    const Vec3 clampedDir = clampedRot * forward;
    const f32 turned = std::acos(std::clamp(glm::dot(forward, clampedDir), -1.0f, 1.0f));
    EXPECT_NEAR(turned, maxAngle, 1e-3f);
}
