#pragma once

#include <phi/core/Math.hpp>
#include <phi/core/Types.hpp>
#include <phi/ecs/Entity.hpp>

#include <vector>

namespace phi::ecs {
class World;
}

namespace phi::scene {

/// 3D Catmull-Rom spline with arc-length parameterization (UE5 USplineComponent).
/// Suitable for camera rails, roads, procedural paths, and AI patrol routes.
class Spline {
public:
    std::vector<Vec3> points;
    bool closed = false;
    f32 tension = 0.5f;  ///< Catmull-Rom tension (0.5 = standard Catmull-Rom).

    /// Rebuilds the cumulative arc-length lookup table. Call after mutating `points` or `closed`.
    void rebuildLengthTable(u32 subdivisionsPerSegment = 16);

    [[nodiscard]] usize segmentCount() const;
    [[nodiscard]] f32 length() const;

    /// Evaluates position at normalized parameter `t` in [0, 1].
    [[nodiscard]] Vec3 samplePosition(f32 t) const;
    /// Evaluates unit tangent at normalized parameter `t` in [0, 1].
    [[nodiscard]] Vec3 sampleTangent(f32 t) const;

    /// Converts arc-length distance in [0, length()] to normalized parameter t in [0, 1].
    [[nodiscard]] f32 distanceToParam(f32 distance) const;
    /// Constant-speed position sampling by arc-length distance.
    [[nodiscard]] Vec3 sampleAtDistance(f32 distance) const;
    /// Constant-speed unit tangent sampling by arc-length distance.
    [[nodiscard]] Vec3 tangentAtDistance(f32 distance) const;

    /// Returns the arc-length distance along the spline closest to `worldPoint`.
    [[nodiscard]] f32 findClosestDistance(const Vec3& worldPoint, u32 samples = 64) const;

private:
    struct LengthSample {
        f32 t = 0.0f;
        f32 distance = 0.0f;
    };

    [[nodiscard]] Vec3 evaluateSegment(usize segment, f32 u) const;
    [[nodiscard]] Vec3 evaluateSegmentDerivative(usize segment, f32 u) const;
    [[nodiscard]] const Vec3& controlPoint(i32 index) const;

    mutable std::vector<LengthSample> lut_;
};

/// Moves an entity along a target `Spline` at constant arc-length speed.
struct SplineFollower {
    ecs::Entity splineEntity{};
    f32 distance = 0.0f;
    f32 speed = 2.0f;
    bool loop = true;
    bool orientToTangent = true;
    bool playing = true;
};

/// Advances all `SplineFollower` entities in `world`, writing their `Transform`.
void updateSplineFollowers(ecs::World& world, f32 dt);

}  // namespace phi::scene
