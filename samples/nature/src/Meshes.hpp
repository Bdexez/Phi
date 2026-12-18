#pragma once

// Procedural plant and rock meshes. Everything is built here, in code: no
// model file is needed to fill the valley.

#include <phi/assets/Mesh.hpp>

namespace nature {

using phi::assets::MeshData;

struct GrassShape {
    phi::u32 blades = 14;
    phi::f32 radius = 0.3f;  ///< Blades stand within this disc.
    phi::f32 minHeight = 0.3f;
    phi::f32 maxHeight = 0.7f;
    phi::f32 minWidth = 0.025f;
    phi::f32 maxWidth = 0.045f;
    phi::f32 bend = 0.35f;  ///< How far the tips lean, in blade heights.
};

/// A tuft of blades, two-sided, with normals leaning up so they shade like
/// the ground they grow from. UV v runs from 1 at the root to 0 at the tip.
[[nodiscard]] MeshData makeGrassClump(phi::u32 seed, const GrassShape& shape);

/// A few flowers on stems. Texture layout: stems sample u = 0.25, petals
/// u = 0.65, hearts u = 0.94 (see makeFlowerTexture).
[[nodiscard]] MeshData makeFlowerClump(phi::u32 seed);

/// A tree is two meshes drawn with the same transforms: wood and leaves.
struct TreeMeshes {
    MeshData trunk;
    MeshData crown;
};

/// A conifer: a tapered trunk under stacked, jagged skirts of needles.
[[nodiscard]] TreeMeshes makePine(phi::u32 seed);
/// A broadleaf tree: a trunk forking into branches, each ending in a cluster
/// of alpha-masked leaf cards. `slender` gives a tall, thin birch.
[[nodiscard]] TreeMeshes makeBroadleaf(phi::u32 seed, bool slender);
/// Leaf cards close to the ground.
[[nodiscard]] MeshData makeBush(phi::u32 seed);
/// A noise-displaced icosphere, about one meter across, flat underneath.
[[nodiscard]] MeshData makeRock(phi::u32 seed);
/// A log lying along X, with cut ends.
[[nodiscard]] MeshData makeLog(phi::f32 length, phi::f32 radius);

}  // namespace nature
