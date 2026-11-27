#pragma once

#include <phi/core/Math.hpp>
#include <phi/core/Types.hpp>
#include <phi/ecs/Entity.hpp>

#include <numbers>

namespace phi::ecs {
class World;
}

namespace phi::animation {

/// Output of the analytical two-bone IK solver (UE5 AnimNode_TwoBoneIK).
struct TwoBoneIkResult {
    Vec3 midPosition{0.0f};            ///< Solved knee/elbow position in the same space as inputs.
    Vec3 endPosition{0.0f};            ///< Solved foot/hand position.
    Quat rootDeltaRotation{1.0f, 0.0f, 0.0f, 0.0f};  ///< World-space rotation delta for root bone.
    Quat midDeltaRotation{1.0f, 0.0f, 0.0f, 0.0f};   ///< World-space rotation delta for mid bone.
    bool reached = false;              ///< True when target was within reachable range.
};

/// Analytical law-of-cosines two-bone IK solver with pole vector and blend weight.
/// All input positions must be in the same coordinate space (typically world space).
[[nodiscard]] TwoBoneIkResult solveTwoBoneIk(const Vec3& rootPos,
                                             const Vec3& midPos,
                                             const Vec3& endPos,
                                             const Vec3& targetPos,
                                             const Vec3& poleTarget,
                                             f32 weight = 1.0f);

/// Analytical aim / look-at bone solver with angular limit and blend weight
/// (UE5 AnimNode_LookAt). Returns the world-space rotation delta to align
/// `currentForward` toward `targetPos` from `bonePos`.
[[nodiscard]] Quat solveAimIk(const Vec3& bonePos,
                              const Vec3& currentForward,
                              const Vec3& targetPos,
                              f32 maxAngleRadians = std::numbers::pi_v<f32>,
                              f32 weight = 1.0f);

/// Convenience ECS helper applying `solveTwoBoneIk` directly to a 3-entity bone
/// chain (`root` -> `mid` -> `end`) and writing updated `Transform` rotations.
TwoBoneIkResult applyTwoBoneIk(ecs::World& world,
                               ecs::Entity root,
                               ecs::Entity mid,
                               ecs::Entity end,
                               const Vec3& targetWorld,
                               const Vec3& poleWorld,
                               f32 weight = 1.0f);

}  // namespace phi::animation
