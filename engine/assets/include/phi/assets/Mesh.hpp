#pragma once

#include <phi/core/Math.hpp>
#include <phi/core/Result.hpp>
#include <phi/core/Types.hpp>

#include <array>
#include <string_view>
#include <vector>

namespace phi::assets {

struct Vertex {
    Vec3 position{0.0f};
    Vec3 normal{0.0f, 1.0f, 0.0f};
    Vec2 uv{0.0f};
    /// xyz: direction of increasing U on the surface. w (+1 or -1): the
    /// bitangent cross(normal, tangent) * w points up in the texture
    /// (decreasing V), so a normal map with Y up (OpenGL convention) maps
    /// to tangent * x + bitangent * y + normal * z.
    Vec4 tangent{1.0f, 0.0f, 0.0f, 1.0f};
};

/// Per-vertex linear blend skinning influences (up to 4 bone joints per vertex).
struct VertexSkinning {
    std::array<u32, 4> joints{0, 0, 0, 0};
    Vec4 weights{0.0f, 0.0f, 0.0f, 0.0f};
};

/// CPU-side triangle mesh (counter-clockwise front faces). Renderer-agnostic:
/// a renderer uploads it and hands back its own handle.
struct MeshData {
    std::vector<Vertex> vertices;
    std::vector<u32> indices;
    /// Optional per-vertex skinning stream (empty for rigid meshes; when
    /// present, matches `vertices.size()`).
    std::vector<VertexSkinning> skinning;

    [[nodiscard]] usize triangleCount() const { return indices.size() / 3; }
    [[nodiscard]] bool skinned() const { return !skinning.empty() && skinning.size() == vertices.size(); }
};

/// Fills Vertex::tangent from positions, normals and UVs (per-triangle
/// gradients averaged per vertex, then made orthogonal to the normal).
/// Vertices whose UVs give no direction get any tangent perpendicular to
/// their normal. Primitives and the OBJ loader call it already.
void computeTangents(MeshData& mesh);

// --- Procedural primitives, centered on the origin ----------------------------

/// Axis-aligned cube with per-face normals and UVs.
[[nodiscard]] MeshData makeCube(f32 size = 1.0f);
/// Square in the XZ plane facing +Y. `uvScale` tiles the texture.
[[nodiscard]] MeshData makePlane(f32 size = 1.0f, f32 uvScale = 1.0f);
/// UV sphere.
[[nodiscard]] MeshData makeSphere(f32 radius = 0.5f, u32 segments = 32, u32 rings = 16);

// --- Loading -------------------------------------------------------------------

/// Parses Wavefront OBJ text (positions, normals, UVs, polygons triangulated
/// as fans, negative indices). Missing normals are computed by averaging
/// face normals.
[[nodiscard]] Result<MeshData> parseObj(std::string_view text);

}  // namespace phi::assets
