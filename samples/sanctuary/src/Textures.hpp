#pragma once

// High-frequency procedural PBR texture sets (albedo, 3x3 Sobel tangent-space
// normal, metallic-roughness, AO) for weathered & wet mossy sanctuary stone,
// fibrous wet bark, tiled splatmap terrain layers, serrated foliage, ferns,
// ivy, grass blades, and fallen rain-slicked autumn leaves.

#include <phi/assets/Image.hpp>
#include <phi/core/JobSystem.hpp>
#include <phi/core/Math.hpp>

namespace sanctuary {

using phi::f32;
using phi::u32;
using phi::Vec3;
using phi::assets::ImageData;

struct PbrTextureSet {
    ImageData albedo;             ///< sRGB
    ImageData normal;             ///< Linear tangent-space normal (3x3 Sobel)
    ImageData metallicRoughness;  ///< Linear (G = roughness, B = metallic)
    ImageData occlusion;          ///< Linear (R = AO)
};

struct AlphaTextureSet {
    ImageData albedo;  ///< sRGB RGBA (alpha mask)
    ImageData normal;  ///< Linear tangent-space normal
};

/// Packed tiled PBR detail layer for splatmapped terrain:
///   - `albedo`: sRGB RGB + micro AO in A
///   - `detail`: Linear RG = Sobel normal XY, B = roughness, A = height (for height-blending)
struct TerrainDetailLayer {
    ImageData albedo;
    ImageData detail;
};

enum class TerrainLayerKind : u32 {
    ForestHumus = 0,
    WoodlandMoss = 1,
    MeadowTurf = 2,
    RiverPebbles = 3,
};

/// Generates a crisp seamless tiled `size x size` PBR terrain detail layer.
[[nodiscard]] TerrainDetailLayer makeTerrainDetailLayer(TerrainLayerKind kind, u32 size, u32 seed,
                                                        phi::JobSystem& jobs);

/// Ancient weathered sanctuary limestone/granite with strata, sharp Voronoi cracks,
/// mineral micro-grain, lichen, tufted moss & rain-slicked wetness.
/// Set `ashlarJoints = false` for natural boulders and stepping stones.
[[nodiscard]] PbrTextureSet makeStonePbr(u32 size, u32 seed, f32 mossAmount, f32 wetness, phi::JobSystem& jobs,
                                         bool ashlarJoints = true);

/// Deeply furrowed rain-darkened woodland tree bark with crisp fibers & moss tufts.
[[nodiscard]] PbrTextureSet makeBarkPbr(u32 size, u32 seed, f32 mossAmount, bool birch, phi::JobSystem& jobs);

/// Crisp 512x512 alpha-masked woodland leaf cluster (veined oak/beech canopy).
[[nodiscard]] AlphaTextureSet makeCanopyLeafTexture(u32 seed, const Vec3& dark, const Vec3& light);

/// Crisp 512x1024 alpha-masked serrated woodland fern frond with rachis & veins.
[[nodiscard]] AlphaTextureSet makeFernFrondTexture(u32 seed);

/// Crisp 512x512 alpha-masked heart-shaped creeping ivy vine cluster with veins.
[[nodiscard]] AlphaTextureSet makeIvyTexture(u32 seed);

/// Crisp vertical grass/reed blade gradient texture with parallel ribs.
[[nodiscard]] ImageData makeGrassBladeTexture(f32 warmth);

/// Crisp 256x256 alpha-masked fallen rain-wet autumn leaf with sharp venation.
[[nodiscard]] ImageData makeFallenLeafTexture(u32 seed);

}  // namespace sanctuary
