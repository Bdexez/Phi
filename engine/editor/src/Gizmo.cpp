#include <phi/editor/Gizmo.hpp>

#include <algorithm>
#include <cmath>

namespace phi::editor {

std::optional<Vec2> projectToScreen(const Mat4& viewProjection, const Vec3& point, Extent2D extent) {
    const Vec4 clip = viewProjection * Vec4(point, 1.0f);
    if (clip.w <= 1e-5f) {
        return std::nullopt;
    }
    const Vec2 ndc = Vec2(clip) / clip.w;
    return Vec2((ndc.x + 1.0f) * 0.5f * static_cast<f32>(extent.width),
                (ndc.y + 1.0f) * 0.5f * static_cast<f32>(extent.height));
}

f32 distanceToSegment(const Vec2& point, const Vec2& a, const Vec2& b) {
    const Vec2 along = b - a;
    const f32 lengthSquared = glm::dot(along, along);
    const f32 t = lengthSquared > 0.0f ? std::clamp(glm::dot(point - a, along) / lengthSquared, 0.0f, 1.0f) : 0.0f;
    return glm::length(point - (a + along * t));
}

std::optional<f32> closestOnAxis(const render::Ray& ray, const Vec3& origin, const Vec3& axis) {
    // Closest points of two lines: origin + t * axis and ray.origin + s * dir.
    const Vec3 between = origin - ray.origin;
    const f32 b = glm::dot(axis, ray.direction);
    const f32 denominator = 1.0f - b * b;
    if (denominator < 1e-4f) {
        return std::nullopt;
    }
    const f32 d = glm::dot(axis, between);
    const f32 e = glm::dot(ray.direction, between);
    return (b * e - d) / denominator;
}

std::optional<f32> angleAround(const render::Ray& ray, const Vec3& center, const Vec3& axis, const Vec3& reference) {
    const f32 facing = glm::dot(ray.direction, axis);
    if (std::abs(facing) < 1e-4f) {
        return std::nullopt;
    }
    const f32 distance = glm::dot(center - ray.origin, axis) / facing;
    if (distance < 0.0f) {
        return std::nullopt;
    }
    const Vec3 offset = ray.origin + ray.direction * distance - center;
    const Vec3 side = glm::cross(axis, reference);
    return std::atan2(glm::dot(offset, side), glm::dot(offset, reference));
}

f32 snap(f32 value, f32 step) {
    return step > 0.0f ? std::round(value / step) * step : value;
}

Vec3 perpendicular(const Vec3& axis) {
    const Vec3 other = std::abs(axis.x) < 0.9f ? Vec3(1.0f, 0.0f, 0.0f) : Vec3(0.0f, 1.0f, 0.0f);
    return glm::normalize(glm::cross(axis, other));
}

}  // namespace phi::editor
