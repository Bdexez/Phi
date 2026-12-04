#pragma once

#include <phi/core/Math.hpp>
#include <phi/core/Types.hpp>
#include <phi/render/Frustum.hpp>

#include <optional>

namespace phi::editor {

// Geometry behind the transform gizmo: where things land on screen, and
// how far a mouse ray has dragged along an axis or around it.

/// The pixel `point` lands on (rows growing down, as rayThroughPixel takes
/// them), or nothing when it is behind the camera.
[[nodiscard]] std::optional<Vec2> projectToScreen(const Mat4& viewProjection, const Vec3& point, Extent2D extent);

/// Distance in pixels from `point` to the segment from `a` to `b`.
[[nodiscard]] f32 distanceToSegment(const Vec2& point, const Vec2& a, const Vec2& b);

/// How far along the line `origin + t * axis` (unit axis) the point closest
/// to `ray` is; nothing when the ray runs along the axis, where dragging
/// along it means nothing.
[[nodiscard]] std::optional<f32> closestOnAxis(const render::Ray& ray, const Vec3& origin, const Vec3& axis);

/// The angle around `axis` (unit), measured from `reference` (perpendicular
/// to it), at which `ray` crosses the plane through `center` facing along
/// the axis; nothing when the ray is edge-on to that plane or points away.
[[nodiscard]] std::optional<f32> angleAround(const render::Ray& ray, const Vec3& center, const Vec3& axis,
                                             const Vec3& reference);

/// `value` rounded to a multiple of `step` (unchanged when step <= 0).
[[nodiscard]] f32 snap(f32 value, f32 step);

/// Any unit vector perpendicular to `axis`.
[[nodiscard]] Vec3 perpendicular(const Vec3& axis);

}  // namespace phi::editor
