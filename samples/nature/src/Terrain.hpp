#pragma once

// The valley: a heightfield of rolling hills ringed by mountains, a lake, a
// clearing for the campfire and a dirt path between the two. Its ground
// (grass, dirt, sand, rock, snow) is decided in one place, ground(), which
// both paints the terrain texture and tells the scattering where plants grow.

#include <phi/assets/Heightfield.hpp>
#include <phi/assets/Image.hpp>
#include <phi/core/JobSystem.hpp>

#include <vector>

namespace nature {

using phi::f32;
using phi::u32;
using phi::Vec2;
using phi::Vec3;

/// What covers the ground at a point; the weights are in [0, 1].
struct Ground {
    f32 height = 0.0f;
    f32 slope = 0.0f;  ///< 0 flat, 1 vertical.
    f32 grass = 0.0f;
    f32 dirt = 0.0f;
    f32 path = 0.0f;
    f32 sand = 0.0f;
    f32 rock = 0.0f;
    f32 snow = 0.0f;
    f32 forest = 0.0f;  ///< Where woods grow.
    f32 lush = 0.0f;    ///< Green and dense (1) or dry and sparse (0).
    bool underwater = false;
};

class Valley {
public:
    /// Shapes the terrain (a few milliseconds).
    Valley();

    [[nodiscard]] const phi::assets::Heightfield& field() const { return field_; }
    [[nodiscard]] f32 height(f32 x, f32 z) const { return field_.sampleHeight(x, z); }
    [[nodiscard]] Vec3 normal(f32 x, f32 z) const { return field_.sampleNormal(x, z); }
    [[nodiscard]] Vec3 onGround(f32 x, f32 z) const { return Vec3(x, height(x, z), z); }
    [[nodiscard]] Ground ground(f32 x, f32 z) const;

    [[nodiscard]] f32 waterLevel() const { return kWaterLevel; }
    [[nodiscard]] Vec2 lakeCenter() const { return Vec2(kLakeX, kLakeZ); }
    /// Distance from the lake's center to its shore in that direction.
    [[nodiscard]] f32 lakeRadius(f32 angle) const;
    [[nodiscard]] f32 lakeMaxRadius() const { return 22.0f; }
    [[nodiscard]] Vec3 clearing() const { return onGround(kClearingX, kClearingZ); }
    /// Half the terrain's width.
    [[nodiscard]] f32 extent() const { return field_.worldWidth() * 0.5f; }

    /// The texture spread over the whole terrain (sRGB), and its fine relief
    /// (linear normals), `size` texels across, painted in parallel.
    [[nodiscard]] phi::assets::ImageData bakeAlbedo(u32 size, phi::JobSystem& jobs) const;
    [[nodiscard]] phi::assets::ImageData bakeNormals(u32 size, phi::JobSystem& jobs) const;

private:
    static constexpr f32 kWaterLevel = 0.0f;
    static constexpr f32 kLakeX = 26.0f;
    static constexpr f32 kLakeZ = -18.0f;
    static constexpr f32 kClearingX = -14.0f;
    static constexpr f32 kClearingZ = 14.0f;

    [[nodiscard]] f32 shapedHeight(f32 x, f32 z) const;
    [[nodiscard]] f32 lakeHeight(f32 x, f32 z, f32 base) const;
    [[nodiscard]] f32 pathDistance(f32 x, f32 z) const;

    phi::assets::Heightfield field_;
    std::vector<Vec2> path_;  ///< The dirt path, as a polyline.
    Vec2 pathMin_{0.0f};
    Vec2 pathMax_{0.0f};
    f32 clearingHeight_ = 0.0f;
};

}  // namespace nature
