#pragma once

// Procedural textures: painted pixel by pixel from noise, no image file.

#include <phi/assets/Image.hpp>
#include <phi/core/Math.hpp>

namespace nature {

using phi::assets::ImageData;

/// Linear color to an sRGB byte.
[[nodiscard]] phi::u8 toSrgb(phi::f32 linear);

/// Dark at the root (bottom rows), light at the tip (top rows); `dryness`
/// in [0, 1] turns the tips to straw.
[[nodiscard]] ImageData makeGrassBladeTexture(phi::f32 dryness);
/// Leaves scattered on a transparent card (alpha-masked), shaded from
/// `dark` (those behind) to `light`.
[[nodiscard]] ImageData makeLeafTexture(phi::u32 seed, const phi::Vec3& dark, const phi::Vec3& light);
/// Pine needles streaking down the skirts.
[[nodiscard]] ImageData makeNeedleTexture();

struct SurfaceTextures {
    ImageData albedo;  ///< sRGB
    ImageData normal;  ///< linear
};
/// Furrowed bark, or a birch's white bark with dark marks. Tiles.
[[nodiscard]] SurfaceTextures makeBarkTextures(bool birch);
/// Speckled stone with lichen. Tiles.
[[nodiscard]] SurfaceTextures makeRockTextures();
/// Ripples, as a normal map that tiles.
[[nodiscard]] ImageData makeWaterNormal();
/// Stem green on the left, `petal` in the middle, a golden heart on the right.
[[nodiscard]] ImageData makeFlowerTexture(const phi::Vec3& petal);

}  // namespace nature
