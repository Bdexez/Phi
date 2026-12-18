#include <phi/render/CameraShake.hpp>

#include <phi/ecs/World.hpp>
#include <phi/scene/Components.hpp>

#include <algorithm>
#include <cmath>

namespace phi::render {

namespace {

f32 harmonicNoise(f32 t, f32 phase) {
    // Smooth deterministic multi-harmonic oscillator in [-1, 1].
    const f32 s1 = std::sin(t + phase);
    const f32 s2 = std::sin(t * 2.13f + phase * 1.7f) * 0.5f;
    const f32 s3 = std::sin(t * 3.71f + phase * 2.9f) * 0.25f;
    return (s1 + s2 + s3) / 1.75f;
}

}  // namespace

void CameraShake::addTrauma(f32 amount) {
    if (amount > 0.0f) {
        trauma = std::clamp(trauma + amount, 0.0f, 1.0f);
    }
}

Mat4 applyCameraShake(const Mat4& cameraWorld, const CameraShake& shake) {
    return cameraWorld * glm::translate(Mat4(1.0f), shake.currentOffset) * glm::mat4_cast(shake.currentRotation);
}

void updateCameraShakes(ecs::World& world, f32 dt) {
    if (dt <= 0.0f) {
        return;
    }
    world.view<CameraShake>().each([dt](ecs::Entity, CameraShake& shake) {
        if (shake.trauma <= 0.0f) {
            shake.trauma = 0.0f;
            shake.currentOffset = Vec3(0.0f);
            shake.currentRotation = Quat(1.0f, 0.0f, 0.0f, 0.0f);
            return;
        }

        shake.clock += dt * std::max(shake.frequency, 0.0f);
        const f32 amp = shake.trauma * shake.trauma;
        const f32 t = shake.clock;

        shake.currentOffset = Vec3(harmonicNoise(t, 0.37f) * shake.maxOffset.x,
                                   harmonicNoise(t, 1.91f) * shake.maxOffset.y,
                                   harmonicNoise(t, 3.43f) * shake.maxOffset.z) *
                              amp;

        const Vec3 euler(harmonicNoise(t, 5.17f) * shake.maxRotation.x * amp,
                         harmonicNoise(t, 7.29f) * shake.maxRotation.y * amp,
                         harmonicNoise(t, 9.61f) * shake.maxRotation.z * amp);
        shake.currentRotation = glm::normalize(Quat(euler));

        shake.trauma = std::max(0.0f, shake.trauma - std::max(shake.decayRate, 0.0f) * dt);
        if (shake.trauma == 0.0f) {
            shake.currentOffset = Vec3(0.0f);
            shake.currentRotation = Quat(1.0f, 0.0f, 0.0f, 0.0f);
        }
    });
}

void addCameraShakeAtLocation(ecs::World& world,
                              const Vec3& epicenter,
                              f32 innerRadius,
                              f32 outerRadius,
                              f32 maxTrauma) {
    if (maxTrauma <= 0.0f || outerRadius <= 0.0f) {
        return;
    }
    const f32 rIn = std::max(innerRadius, 0.0f);
    const f32 rOut = std::max(outerRadius, rIn);

    world.view<CameraShake>().each([&](ecs::Entity e, CameraShake& shake) {
        Vec3 pos{0.0f};
        if (const auto* wt = world.tryGet<scene::WorldTransform>(e)) {
            pos = Vec3(wt->matrix[3]);
        } else if (const auto* t = world.tryGet<scene::Transform>(e)) {
            pos = t->position;
        }
        const f32 dist = glm::length(pos - epicenter);
        if (dist >= rOut) {
            return;
        }
        f32 falloff = 1.0f;
        if (dist > rIn && rOut > rIn + 1e-5f) {
            const f32 u = (dist - rIn) / (rOut - rIn);
            falloff = (1.0f - u) * (1.0f - u);
        }
        shake.addTrauma(maxTrauma * falloff);
    });
}

}  // namespace phi::render
