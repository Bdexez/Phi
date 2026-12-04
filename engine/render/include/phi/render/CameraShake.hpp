#pragma once

#include <phi/core/Math.hpp>
#include <phi/core/Types.hpp>

namespace phi::ecs {
class World;
}

namespace phi::render {

/// Trauma-based procedural camera shake (UE5 UCameraShakeBase / GDC trauma^2 model).
/// Attach alongside `Camera`: Application runs `updateCameraShakes` every
/// frame in game time (a pause freezes it) and renderers draw from
/// `applyCameraShake` of the camera's WorldTransform, so the entity's own
/// pose, which gameplay and physics read, never shakes.
struct CameraShake {
    f32 trauma = 0.0f;                 ///< Current trauma in [0, 1]; intensity = trauma^2.
    f32 decayRate = 1.5f;              ///< Trauma decay per second.
    f32 frequency = 24.0f;             ///< Oscillation frequency in radians/sec.
    Vec3 maxOffset{0.15f, 0.15f, 0.05f};
    Vec3 maxRotation{0.04f, 0.04f, 0.06f};  ///< Max pitch, yaw, roll in radians.
    f32 clock = 0.0f;
    Vec3 currentOffset{0.0f};
    Quat currentRotation{1.0f, 0.0f, 0.0f, 0.0f};

    void addTrauma(f32 amount);
    [[nodiscard]] f32 intensity() const { return trauma * trauma; }
};

/// The point of view a shaking camera sees from: `cameraWorld` moved by
/// `currentOffset` and turned by `currentRotation`, both in the camera's
/// own frame (x right, y up, z backward).
[[nodiscard]] Mat4 applyCameraShake(const Mat4& cameraWorld, const CameraShake& shake);

/// Advances all `CameraShake` components in `world`, decaying trauma and
/// computing smooth multi-harmonic translational/rotational shake offsets.
void updateCameraShakes(ecs::World& world, f32 dt);

/// Broadcasts radial camera shake trauma from `epicenter` (UE5 PlayWorldCameraShake).
/// Entities within `innerRadius` receive full `maxTrauma`, falling off smoothly
/// to zero at `outerRadius`.
void addCameraShakeAtLocation(ecs::World& world,
                              const Vec3& epicenter,
                              f32 innerRadius,
                              f32 outerRadius,
                              f32 maxTrauma);

}  // namespace phi::render
