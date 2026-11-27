#include <phi/animation/Ik.hpp>

#include <phi/ecs/World.hpp>
#include <phi/scene/Components.hpp>

#include <algorithm>
#include <cmath>

namespace phi::animation {

namespace {

Quat shortestArc(const Vec3& from, const Vec3& to) {
    const f32 lenF = glm::length(from);
    const f32 lenT = glm::length(to);
    if (lenF < 1e-6f || lenT < 1e-6f) {
        return Quat(1.0f, 0.0f, 0.0f, 0.0f);
    }
    const Vec3 a = from / lenF;
    const Vec3 b = to / lenT;
    const f32 cosTheta = std::clamp(glm::dot(a, b), -1.0f, 1.0f);
    if (cosTheta > 1.0f - 1e-6f) {
        return Quat(1.0f, 0.0f, 0.0f, 0.0f);
    }
    if (cosTheta < -1.0f + 1e-6f) {
        Vec3 ortho = glm::cross(Vec3(1.0f, 0.0f, 0.0f), a);
        if (glm::length(ortho) < 1e-4f) {
            ortho = glm::cross(Vec3(0.0f, 1.0f, 0.0f), a);
        }
        return glm::angleAxis(std::numbers::pi_v<f32>, glm::normalize(ortho));
    }
    const Vec3 axis = glm::cross(a, b);
    return glm::normalize(Quat(1.0f + cosTheta, axis.x, axis.y, axis.z));
}

Vec3 entityWorldPos(const ecs::World& world, ecs::Entity e) {
    if (const auto* wt = world.tryGet<scene::WorldTransform>(e)) {
        return Vec3(wt->matrix[3]);
    }
    if (const auto* t = world.tryGet<scene::Transform>(e)) {
        return t->position;
    }
    return Vec3(0.0f);
}

}  // namespace

TwoBoneIkResult solveTwoBoneIk(const Vec3& rootPos,
                               const Vec3& midPos,
                               const Vec3& endPos,
                               const Vec3& targetPos,
                               const Vec3& poleTarget,
                               f32 weight) {
    TwoBoneIkResult result;
    result.midPosition = midPos;
    result.endPosition = endPos;

    const f32 w = std::clamp(weight, 0.0f, 1.0f);
    if (w <= 1e-5f) {
        return result;
    }

    const Vec3 upperVec = midPos - rootPos;
    const Vec3 lowerVec = endPos - midPos;
    const f32 lenA = glm::length(upperVec);
    const f32 lenB = glm::length(lowerVec);
    if (lenA < 1e-5f || lenB < 1e-5f) {
        return result;
    }

    const Vec3 toTarget = targetPos - rootPos;
    const f32 rawDist = glm::length(toTarget);
    const f32 minReach = std::abs(lenA - lenB) + 1e-4f;
    const f32 maxReach = (lenA + lenB) - 1e-4f;

    result.reached = (rawDist >= minReach && rawDist <= maxReach);
    const f32 clampedDist = std::clamp(rawDist, minReach, maxReach);
    const Vec3 dir = rawDist > 1e-5f ? (toTarget / rawDist) : glm::normalize(upperVec);

    // Law of cosines for the angle at the root joint between dir and upper bone.
    const f32 cosRoot = std::clamp(
        (lenA * lenA + clampedDist * clampedDist - lenB * lenB) / (2.0f * lenA * clampedDist),
        -1.0f, 1.0f);
    const f32 sinRoot = std::sqrt(std::max(0.0f, 1.0f - cosRoot * cosRoot));

    // Bend direction in the plane spanned by (dir, poleTarget - rootPos).
    Vec3 poleVec = poleTarget - rootPos;
    Vec3 bendDir = poleVec - dir * glm::dot(poleVec, dir);
    if (glm::length(bendDir) < 1e-5f) {
        // Fallback to current elbow/knee bend direction if pole is collinear.
        bendDir = upperVec - dir * glm::dot(upperVec, dir);
    }
    if (glm::length(bendDir) < 1e-5f) {
        Vec3 fallback = std::abs(dir.y) < 0.99f ? Vec3(0.0f, 1.0f, 0.0f) : Vec3(1.0f, 0.0f, 0.0f);
        bendDir = glm::cross(dir, fallback);
    }
    bendDir = glm::normalize(bendDir);

    const Vec3 solvedMid = rootPos + (dir * cosRoot + bendDir * sinRoot) * lenA;
    const Vec3 solvedEnd = rootPos + dir * clampedDist;

    const Quat fullRootDelta = shortestArc(upperVec, solvedMid - rootPos);
    const Vec3 rotatedLower = fullRootDelta * lowerVec;
    const Quat fullMidDelta = shortestArc(rotatedLower, solvedEnd - solvedMid);

    const Quat identity(1.0f, 0.0f, 0.0f, 0.0f);
    result.rootDeltaRotation = glm::normalize(glm::slerp(identity, fullRootDelta, w));
    result.midDeltaRotation = glm::normalize(glm::slerp(identity, fullMidDelta, w));

    result.midPosition = rootPos + result.rootDeltaRotation * upperVec;
    result.endPosition = result.midPosition + (result.midDeltaRotation * result.rootDeltaRotation) * lowerVec;
    return result;
}

Quat solveAimIk(const Vec3& bonePos,
                const Vec3& currentForward,
                const Vec3& targetPos,
                f32 maxAngleRadians,
                f32 weight) {
    const Quat identity(1.0f, 0.0f, 0.0f, 0.0f);
    const f32 w = std::clamp(weight, 0.0f, 1.0f);
    if (w <= 1e-5f || maxAngleRadians <= 1e-5f) {
        return identity;
    }
    const Vec3 toTarget = targetPos - bonePos;
    const f32 dist = glm::length(toTarget);
    const f32 fwdLen = glm::length(currentForward);
    if (dist < 1e-5f || fwdLen < 1e-5f) {
        return identity;
    }

    const Vec3 a = currentForward / fwdLen;
    const Vec3 b = toTarget / dist;
    const f32 dotVal = std::clamp(glm::dot(a, b), -1.0f, 1.0f);
    const f32 angle = std::acos(dotVal);
    if (angle < 1e-5f) {
        return identity;
    }

    const f32 clampedAngle = std::min(angle, maxAngleRadians) * w;
    Vec3 axis = glm::cross(a, b);
    const f32 axisLen = glm::length(axis);
    if (axisLen < 1e-5f) {
        axis = std::abs(a.y) < 0.99f ? Vec3(0.0f, 1.0f, 0.0f) : Vec3(1.0f, 0.0f, 0.0f);
        axis = glm::normalize(glm::cross(a, axis));
    } else {
        axis /= axisLen;
    }
    return glm::angleAxis(clampedAngle, axis);
}

TwoBoneIkResult applyTwoBoneIk(ecs::World& world,
                               ecs::Entity root,
                               ecs::Entity mid,
                               ecs::Entity end,
                               const Vec3& targetWorld,
                               const Vec3& poleWorld,
                               f32 weight) {
    if (!world.alive(root) || !world.alive(mid) || !world.alive(end)) {
        return {};
    }
    const Vec3 rPos = entityWorldPos(world, root);
    const Vec3 mPos = entityWorldPos(world, mid);
    const Vec3 ePos = entityWorldPos(world, end);

    const TwoBoneIkResult res = solveTwoBoneIk(rPos, mPos, ePos, targetWorld, poleWorld, weight);
    if (auto* rt = world.tryGet<scene::Transform>(root)) {
        rt->rotation = glm::normalize(res.rootDeltaRotation * rt->rotation);
    }
    if (auto* mt = world.tryGet<scene::Transform>(mid)) {
        mt->rotation = glm::normalize(res.midDeltaRotation * mt->rotation);
    }
    return res;
}

}  // namespace phi::animation
