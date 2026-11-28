#pragma once

#include <phi/assets/Mesh.hpp>
#include <phi/core/Math.hpp>
#include <phi/core/Types.hpp>

#include <optional>
#include <vector>

namespace phi::assets {

/// 2D heightmap terrain surface (UE5 Landscape foundation) with exact bilinear
/// height/normal queries, raycasting, procedural FBM generation, and tangent-space
/// mesh generation.
struct Heightfield {
    u32 width = 0;          ///< Number of grid vertices along +X (>= 2).
    u32 height = 0;         ///< Number of grid vertices along +Z (>= 2).
    f32 cellSize = 1.0f;    ///< World meters between adjacent vertices.
    f32 heightScale = 1.0f; ///< Vertical multiplier applied to `samples`.
    Vec3 origin{0.0f};      ///< World-space position of grid vertex (0, 0).
    std::vector<f32> samples;

    [[nodiscard]] bool valid() const {
        return width >= 2 && height >= 2 && cellSize > 0.0f &&
               samples.size() == static_cast<usize>(width) * height;
    }

    [[nodiscard]] f32 worldWidth() const {
        return width >= 2 ? static_cast<f32>(width - 1) * cellSize : 0.0f;
    }
    [[nodiscard]] f32 worldDepth() const {
        return height >= 2 ? static_cast<f32>(height - 1) * cellSize : 0.0f;
    }

    [[nodiscard]] f32 sampleGrid(u32 x, u32 z) const;
    void setSample(u32 x, u32 z, f32 value);

    /// World-space Y height at `(worldX, worldZ)` using exact quad-triangle interpolation
    /// matching `buildMesh()`. Clamps to terrain bounds.
    [[nodiscard]] f32 sampleHeight(f32 worldX, f32 worldZ) const;

    /// Smooth unit surface normal at `(worldX, worldZ)` via central differences.
    [[nodiscard]] Vec3 sampleNormal(f32 worldX, f32 worldZ) const;

    /// Intersects a ray with the heightfield surface using marching + binary refinement.
    [[nodiscard]] std::optional<Vec3> raycast(const Vec3& rayOrigin,
                                              const Vec3& rayDirection,
                                              f32 maxDistance = 500.0f) const;

    /// Generates a counter-clockwise triangle mesh with smooth normals, UVs, and tangents.
    [[nodiscard]] MeshData buildMesh(f32 uvTile = 1.0f) const;

    /// Generates a deterministic procedural multi-octave FBM heightfield centered on XZ = (0, 0).
    [[nodiscard]] static Heightfield makeFbm(u32 width,
                                             u32 height,
                                             f32 cellSize = 1.0f,
                                             f32 heightScale = 10.0f,
                                             u32 octaves = 4,
                                             f32 frequency = 0.05f,
                                             u32 seed = 1337u);
};

}  // namespace phi::assets
