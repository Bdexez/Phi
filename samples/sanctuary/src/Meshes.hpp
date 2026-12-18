#pragma once

// Procedural weathered architecture, trees, understory foliage, roots,
// boulders, stream/puddle water geometry, and volumetric sunbeam shafts.

#include "Terrain.hpp"

#include <phi/assets/Mesh.hpp>
#include <phi/core/Math.hpp>
#include <phi/core/Types.hpp>

#include <vector>

namespace sanctuary {

using phi::f32;
using phi::u32;
using phi::Vec2;
using phi::Vec3;
using phi::assets::MeshData;

struct TreeMesh {
    MeshData trunk;
    MeshData foliage;
};

struct WaterVertex {
    Vec3 position;
    Vec2 flowDir;
    Vec3 params;  ///< x: depth (m), y: isPuddle (0..1), z: foamHint (0..1)
};

struct WaterMeshData {
    std::vector<WaterVertex> vertices;
    std::vector<u32> indices;
};

struct SunbeamVertex {
    Vec3 position;
    Vec3 normal;
    Vec2 uv;
};

struct SunbeamMeshData {
    std::vector<SunbeamVertex> vertices;
    std::vector<u32> indices;
};

/// Ancient Romanesque/Celtic stone archway built from beveled chipped blocks,
/// fluted piers, capitals, 13 voussoirs, protruding keystone, and weathered cornice.
[[nodiscard]] MeshData makeSanctuaryArchway();

/// Raised stepped sanctuary stone dais (3 weathered cracked tiers).
[[nodiscard]] MeshData makeSanctuaryDais();

/// Central mossy stone shrine: octagonal altar plinth + hooded sentinel statue + sun-ring halo.
[[nodiscard]] MeshData makeSanctuaryStatue();

/// Fractured fluted ancient stone pillar of given height.
[[nodiscard]] MeshData makeBrokenPillar(f32 height, u32 seed);

/// Crumbled low mossy sanctuary stone wall segment.
[[nodiscard]] MeshData makeRuinedWall(f32 length, f32 height, u32 seed);

/// River-worn flat stepping stone / cracked flagstone slab.
[[nodiscard]] MeshData makeSteppingStone(u32 seed);

/// Mossy irregular woodland boulder.
[[nodiscard]] MeshData makeBoulder(u32 seed, bool distant = false);

/// Gnarled exposed tree root snaking over ground or stone steps.
[[nodiscard]] MeshData makeRootTendril(u32 seed, f32 length, f32 baseRadius);

/// Branching mossy oak/beech tree (`heroFraming` builds dramatic sweeping lower boughs).
[[nodiscard]] TreeMesh makeOakTree(u32 seed, bool heroFraming = false, bool distant = false);

/// Slender white-barked woodland birch.
[[nodiscard]] TreeMesh makeBirchTree(u32 seed, bool distant = false);

/// Tall dark woodland conifer / pine for background forest depth.
[[nodiscard]] TreeMesh makePineTree(u32 seed, bool distant = false);

/// Arching woodland fern rosette (9-11 curved fronds).
[[nodiscard]] MeshData makeFernRosette(u32 seed);

/// Lush meadow / clearing grass tuft.
[[nodiscard]] MeshData makeClover();
[[nodiscard]] MeshData makeMushroom(bool cap);
[[nodiscard]] MeshData makeGrassTuft(u32 seed);

/// Tall riverside reed clump.
[[nodiscard]] MeshData makeReedClump(u32 seed);

/// Hanging creeping ivy curtain to drape over stonework.
[[nodiscard]] MeshData makeIvyDrape(u32 seed, f32 width, f32 height);

/// Slightly cupped fallen leaf mesh for wet ground/step scatter.
[[nodiscard]] MeshData makeFallenLeafMesh();

/// Tessellated flowing stream ribbon + organic post-rain puddle sheets.
[[nodiscard]] WaterMeshData buildWaterMesh(const Clearing& clearing,
                                           const std::vector<Vec3>& steppingStoneCenters);

/// Volumetric golden-hour sunbeam shafts aligned with `toSun`.
[[nodiscard]] SunbeamMeshData buildSunbeamMesh(const Vec3& toSun, const Vec3& sanctuaryPos);

}  // namespace sanctuary
