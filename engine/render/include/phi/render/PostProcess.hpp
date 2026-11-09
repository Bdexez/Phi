#pragma once

#include <phi/core/Math.hpp>
#include <phi/ecs/World.hpp>
#include <phi/render/Components.hpp>

namespace phi::render {

/// Evaluates and blends all enabled PostProcessVolume components in `world` at
/// `cameraPosition` on top of `base`, in ascending priority order.
[[nodiscard]] PostProcessSettings blendPostProcessVolumes(const ecs::World& world,
                                                          const Vec3& cameraPosition,
                                                          const PostProcessSettings& base);

}  // namespace phi::render
