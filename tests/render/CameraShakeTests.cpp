#include <gtest/gtest.h>

#include <phi/ecs/World.hpp>
#include <phi/render/CameraShake.hpp>
#include <phi/scene/Components.hpp>

using namespace phi;
using namespace phi::render;

TEST(CameraShake, TraumaDecaysSmoothlyAndRadialFalloffScalesByDistance) {
    ecs::World world;

    const ecs::Entity nearCam = world.create();
    world.emplace<scene::Transform>(nearCam).position = Vec3(0.0f, 0.0f, 0.0f);
    world.emplace<CameraShake>(nearCam).decayRate = 1.0f;

    const ecs::Entity midCam = world.create();
    world.emplace<scene::Transform>(midCam).position = Vec3(10.0f, 0.0f, 0.0f);
    world.emplace<CameraShake>(midCam);

    const ecs::Entity farCam = world.create();
    world.emplace<scene::Transform>(farCam).position = Vec3(30.0f, 0.0f, 0.0f);
    world.emplace<CameraShake>(farCam);

    // Explosion at origin: inner=5m, outer=20m, maxTrauma=0.8.
    addCameraShakeAtLocation(world, Vec3(0.0f), 5.0f, 20.0f, 0.8f);
    EXPECT_FLOAT_EQ(world.get<CameraShake>(nearCam).trauma, 0.8f);
    EXPECT_GT(world.get<CameraShake>(midCam).trauma, 0.1f);
    EXPECT_LT(world.get<CameraShake>(midCam).trauma, 0.8f);
    EXPECT_FLOAT_EQ(world.get<CameraShake>(farCam).trauma, 0.0f);

    // Stepping produces non-zero offset & decays trauma.
    updateCameraShakes(world, 0.1f);
    EXPECT_GT(glm::length(world.get<CameraShake>(nearCam).currentOffset), 1e-4f);
    EXPECT_NEAR(world.get<CameraShake>(nearCam).trauma, 0.7f, 1e-4f);

    // After full decay, offset and rotation reset cleanly to zero/identity.
    updateCameraShakes(world, 1.0f);
    EXPECT_FLOAT_EQ(world.get<CameraShake>(nearCam).trauma, 0.0f);
    EXPECT_FLOAT_EQ(glm::length(world.get<CameraShake>(nearCam).currentOffset), 0.0f);
    EXPECT_NEAR(world.get<CameraShake>(nearCam).currentRotation.w, 1.0f, 1e-5f);
}

TEST(CameraShake, ShakesThePointOfViewInTheCameraFrame) {
    // A camera at (1, 2, 3) turned to look down +X (yaw -90 degrees).
    const Mat4 eye = glm::translate(Mat4(1.0f), Vec3(1.0f, 2.0f, 3.0f)) *
                     glm::mat4_cast(glm::angleAxis(glm::radians(-90.0f), Vec3(0.0f, 1.0f, 0.0f)));
    CameraShake shake;
    EXPECT_EQ(applyCameraShake(eye, shake), eye);  // at rest: the camera as it is

    // Looking down +X, the camera's right is world +Z.
    shake.currentOffset = Vec3(0.5f, 0.0f, 0.0f);
    const Mat4 moved = applyCameraShake(eye, shake);
    EXPECT_NEAR(moved[3].x, 1.0f, 1e-5f);
    EXPECT_NEAR(moved[3].y, 2.0f, 1e-5f);
    EXPECT_NEAR(moved[3].z, 3.5f, 1e-5f);

    // A roll turns the view about its own axis, keeping the position.
    shake.currentOffset = Vec3(0.0f);
    shake.currentRotation = glm::angleAxis(0.1f, Vec3(0.0f, 0.0f, 1.0f));
    const Mat4 rolled = applyCameraShake(eye, shake);
    EXPECT_NEAR(glm::length(Vec3(rolled[3]) - Vec3(eye[3])), 0.0f, 1e-5f);
    EXPECT_NEAR(glm::dot(Vec3(rolled[2]), Vec3(eye[2])), 1.0f, 1e-5f);  // still looking the same way
    EXPECT_LT(glm::dot(Vec3(rolled[1]), Vec3(eye[1])), 0.9999f);        // but tilted
}
