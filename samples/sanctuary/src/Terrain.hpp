#pragma once

// Clearing terrain: a damp woodland glade with a meandering shallow stream,
// rain-puddle depressions, an elevated mossy knoll for the stone sanctuary,
// and encircling forest slopes with a golden-hour sunbeam corridor.

#include <phi/assets/Heightfield.hpp>
#include <phi/assets/Image.hpp>
#include <phi/core/JobSystem.hpp>

#include <vector>

namespace sanctuary {

using phi::f32;
using phi::u32;
using phi::Vec2;
using phi::Vec3;

struct PuddleSpec {
    Vec2 center{0.0f};
    f32 radiusX = 1.4f;
    f32 radiusZ = 1.0f;
    f32 angle = 0.0f;
    f32 waterY = 0.0f;
};

struct GroundSample {
    f32 height = 0.0f;
    f32 slope = 0.0f;
    f32 wetness = 0.0f;   ///< 0 = damp forest floor, 1 = rain-slicked / waterline
    f32 moss = 0.0f;
    f32 grass = 0.0f;
    f32 mud = 0.0f;
    f32 pebbles = 0.0f;
    f32 leafLitter = 0.0f;
    f32 clearing = 0.0f;  ///< 1 inside clearing, 0 deep woods
    f32 streamDist = 0.0f;  ///< Signed distance from stream bank (< 0 underwater)
    bool underwater = false;
};

class Clearing {
public:
    Clearing();

    [[nodiscard]] const phi::assets::Heightfield& field() const { return field_; }
    [[nodiscard]] f32 height(f32 x, f32 z) const { return field_.sampleHeight(x, z); }
    [[nodiscard]] Vec3 normal(f32 x, f32 z) const { return field_.sampleNormal(x, z); }
    [[nodiscard]] Vec3 onGround(f32 x, f32 z) const { return Vec3(x, height(x, z), z); }
    [[nodiscard]] GroundSample sample(f32 x, f32 z) const;

    [[nodiscard]] f32 waterLevel() const { return kWaterLevel; }
    [[nodiscard]] f32 extent() const { return field_.worldWidth() * 0.5f; }
    [[nodiscard]] Vec2 sanctuaryCenter() const { return Vec2(kSanctuaryX, kSanctuaryZ); }
    [[nodiscard]] f32 sanctuaryElevation() const { return height(kSanctuaryX, kSanctuaryZ); }

    /// Stream centerline X coordinate and half-width at world Z.
    [[nodiscard]] f32 streamCenterX(f32 z) const;
    [[nodiscard]] f32 streamHalfWidth(f32 z) const;
    [[nodiscard]] Vec2 streamFlowDir(f32 z) const;
    /// Signed distance to stream edge (< 0 inside the water).
    [[nodiscard]] f32 streamSignedDistance(f32 x, f32 z) const;

    [[nodiscard]] const std::vector<PuddleSpec>& puddles() const { return puddles_; }

    struct SplatMaps {
        phi::assets::ImageData splat;  ///< Linear RGBA: R=moss, G=grass, B=pebbles/rock, A=wetness
        phi::assets::ImageData macro;  ///< sRGB RGB=large-scale biome tint variation, A=macro AO
    };

    /// Bakes the terrain splat/wetness map and macro variation map at `size x size` in parallel on `jobs`.
    [[nodiscard]] SplatMaps bakeSplatMaps(u32 size, phi::JobSystem& jobs) const;

private:
    static constexpr f32 kWaterLevel = 0.0f;
    static constexpr f32 kSanctuaryX = 1.9f;
    static constexpr f32 kSanctuaryZ = -3.8f;

    [[nodiscard]] f32 shapedHeight(f32 x, f32 z) const;
    [[nodiscard]] f32 puddleSignedDist(const PuddleSpec& p, f32 x, f32 z) const;

    phi::assets::Heightfield field_;
    std::vector<PuddleSpec> puddles_;
};

}  // namespace sanctuary
