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
