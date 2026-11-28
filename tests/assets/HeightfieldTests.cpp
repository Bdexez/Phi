#include <gtest/gtest.h>

#include <phi/assets/Heightfield.hpp>

using namespace phi;
using namespace phi::assets;

TEST(Heightfield, BuildsMeshSamplesHeightsNormalsAndRaycasts) {
    // Simple 4x4 sloped ramp: y = x (slope 45 degrees along +X).
    Heightfield hf;
    hf.width = 4;
    hf.height = 4;
    hf.cellSize = 2.0f;
    hf.heightScale = 1.0f;
    hf.origin = Vec3(0.0f, 0.0f, 0.0f);
    hf.samples.resize(16, 0.0f);
    for (u32 z = 0; z < 4; ++z) {
        for (u32 x = 0; x < 4; ++x) {
            hf.setSample(x, z, static_cast<f32>(x) * 2.0f);
        }
    }
    ASSERT_TRUE(hf.valid());
    EXPECT_FLOAT_EQ(hf.worldWidth(), 6.0f);
    EXPECT_FLOAT_EQ(hf.worldDepth(), 6.0f);

    // Exact height on ramp at (3.5, 2.5) must be 3.5.
    EXPECT_NEAR(hf.sampleHeight(3.5f, 2.5f), 3.5f, 1e-4f);

    // Smooth normal on 45-degree +X ramp is normalize(-1, 1, 0).
    const Vec3 n = hf.sampleNormal(3.0f, 3.0f);
    EXPECT_NEAR(n.x, -std::sqrt(0.5f), 1e-3f);
    EXPECT_NEAR(n.y, std::sqrt(0.5f), 1e-3f);
    EXPECT_NEAR(n.z, 0.0f, 1e-3f);

    // Vertical ray from (3.5, 20.0, 2.5) straight down hits y = 3.5.
    const auto hit = hf.raycast(Vec3(3.5f, 20.0f, 2.5f), Vec3(0.0f, -1.0f, 0.0f), 50.0f);
    ASSERT_TRUE(hit.has_value());
    EXPECT_NEAR(hit->y, 3.5f, 1e-2f);

    // Mesh generation produces 16 vertices and 9 quads * 2 tris = 18 triangles.
    const MeshData mesh = hf.buildMesh(2.0f);
    EXPECT_EQ(mesh.vertices.size(), 16u);
    EXPECT_EQ(mesh.triangleCount(), 18u);
    EXPECT_GT(mesh.vertices[5].normal.y, 0.5f);
}

TEST(Heightfield, ProceduralFbmIsDeterministicAndBounded) {
    const Heightfield a = Heightfield::makeFbm(33, 33, 1.0f, 12.0f, 4, 0.08f, 42u);
    const Heightfield b = Heightfield::makeFbm(33, 33, 1.0f, 12.0f, 4, 0.08f, 42u);
    ASSERT_TRUE(a.valid());
    EXPECT_EQ(a.samples, b.samples);

    f32 minH = 1e9f;
    f32 maxH = -1e9f;
    for (const f32 s : a.samples) {
        minH = std::min(minH, s);
        maxH = std::max(maxH, s);
    }
    EXPECT_GE(minH, 0.0f);
    EXPECT_LE(maxH, 1.0f);
    EXPECT_GT(maxH - minH, 0.1f);  // Non-flat terrain!
}
