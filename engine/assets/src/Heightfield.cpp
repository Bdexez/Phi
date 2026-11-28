#include <phi/assets/Heightfield.hpp>

#include <algorithm>
#include <cmath>

namespace phi::assets {

namespace {

f32 hash2D(i32 x, i32 z, u32 seed) {
    u32 h = static_cast<u32>(x) * 374761393u + static_cast<u32>(z) * 668265263u + seed * 1442695041u;
    h = (h ^ (h >> 13u)) * 1274126177u;
    h ^= (h >> 16u);
    return static_cast<f32>(h & 0x00FFFFFFu) / static_cast<f32>(0x01000000u);
}

f32 valueNoise2D(f32 x, f32 z, u32 seed) {
    const i32 xi = static_cast<i32>(std::floor(x));
    const i32 zi = static_cast<i32>(std::floor(z));
    const f32 fx = x - static_cast<f32>(xi);
    const f32 fz = z - static_cast<f32>(zi);
    const f32 u = fx * fx * (3.0f - 2.0f * fx);
    const f32 v = fz * fz * (3.0f - 2.0f * fz);

    const f32 a = hash2D(xi, zi, seed);
    const f32 b = hash2D(xi + 1, zi, seed);
    const f32 c = hash2D(xi, zi + 1, seed);
    const f32 d = hash2D(xi + 1, zi + 1, seed);

    return (a + (b - a) * u) + ((c + (d - c) * u) - (a + (b - a) * u)) * v;
}

}  // namespace

f32 Heightfield::sampleGrid(u32 x, u32 z) const {
    if (!valid()) {
        return origin.y;
    }
    x = std::min(x, width - 1);
    z = std::min(z, height - 1);
    return origin.y + samples[static_cast<usize>(z) * width + x] * heightScale;
}

void Heightfield::setSample(u32 x, u32 z, f32 value) {
    if (x < width && z < height && samples.size() == static_cast<usize>(width) * height) {
        samples[static_cast<usize>(z) * width + x] = value;
    }
}

f32 Heightfield::sampleHeight(f32 worldX, f32 worldZ) const {
    if (!valid()) {
        return origin.y;
    }
    const f32 gx = std::clamp((worldX - origin.x) / cellSize, 0.0f, static_cast<f32>(width - 1));
    const f32 gz = std::clamp((worldZ - origin.z) / cellSize, 0.0f, static_cast<f32>(height - 1));

    const u32 x0 = std::min(static_cast<u32>(std::floor(gx)), width - 2);
    const u32 z0 = std::min(static_cast<u32>(std::floor(gz)), height - 2);
    const f32 fx = gx - static_cast<f32>(x0);
    const f32 fz = gz - static_cast<f32>(z0);

    const f32 h00 = sampleGrid(x0, z0);
    const f32 h10 = sampleGrid(x0 + 1, z0);
    const f32 h01 = sampleGrid(x0, z0 + 1);
    const f32 h11 = sampleGrid(x0 + 1, z0 + 1);

    // Match the quad triangulation diagonal (0,0)-(1,1) used in buildMesh().
    if (fx >= fz) {
        return h00 + (h10 - h00) * fx + (h11 - h10) * fz;
    }
    return h00 + (h01 - h00) * fz + (h11 - h01) * fx;
}

Vec3 Heightfield::sampleNormal(f32 worldX, f32 worldZ) const {
    if (!valid()) {
        return Vec3(0.0f, 1.0f, 0.0f);
    }
    const f32 eps = cellSize * 0.5f;
    const f32 hL = sampleHeight(worldX - eps, worldZ);
    const f32 hR = sampleHeight(worldX + eps, worldZ);
    const f32 hD = sampleHeight(worldX, worldZ - eps);
    const f32 hU = sampleHeight(worldX, worldZ + eps);
    return glm::normalize(Vec3(hL - hR, 2.0f * eps, hD - hU));
}

std::optional<Vec3> Heightfield::raycast(const Vec3& rayOrigin,
                                         const Vec3& rayDirection,
                                         f32 maxDistance) const {
    if (!valid() || maxDistance <= 0.0f) {
        return std::nullopt;
    }
    const f32 dirLen = glm::length(rayDirection);
    if (dirLen < 1e-6f) {
        return std::nullopt;
    }
    const Vec3 dir = rayDirection / dirLen;

    const f32 minX = origin.x;
    const f32 maxX = origin.x + worldWidth();
    const f32 minZ = origin.z;
    const f32 maxZ = origin.z + worldDepth();

    const f32 step = std::max(cellSize * 0.5f, maxDistance / 512.0f);
    f32 prevT = 0.0f;
    bool prevAbove = false;
    bool havePrev = false;

    for (f32 t = 0.0f; t <= maxDistance; t += step) {
        const Vec3 p = rayOrigin + dir * t;
        const bool insideXZ = (p.x >= minX && p.x <= maxX && p.z >= minZ && p.z <= maxZ);
        if (!insideXZ) {
            havePrev = false;
            continue;
        }
        const f32 terrainY = sampleHeight(p.x, p.z);
        const bool above = (p.y >= terrainY);
        if (!above) {
            if (!havePrev) {
                return Vec3(p.x, terrainY, p.z);
            }
            if (prevAbove) {
                f32 lo = prevT;
                f32 hi = t;
                for (int b = 0; b < 12; ++b) {
                    const f32 mid = 0.5f * (lo + hi);
                    const Vec3 mp = rayOrigin + dir * mid;
                    if (mp.y >= sampleHeight(mp.x, mp.z)) {
                        lo = mid;
                    } else {
                        hi = mid;
                    }
                }
                const Vec3 hit = rayOrigin + dir * (0.5f * (lo + hi));
                return Vec3(hit.x, sampleHeight(hit.x, hit.z), hit.z);
            }
        }
        prevT = t;
        prevAbove = above;
        havePrev = true;
    }
    return std::nullopt;
}

MeshData Heightfield::buildMesh(f32 uvTile) const {
    MeshData mesh;
    if (!valid()) {
        return mesh;
    }
    const usize vertexCount = static_cast<usize>(width) * height;
    const usize quadCount = static_cast<usize>(width - 1) * (height - 1);
    mesh.vertices.resize(vertexCount);
    mesh.indices.reserve(quadCount * 6);

    const f32 invW = 1.0f / static_cast<f32>(width - 1);
    const f32 invH = 1.0f / static_cast<f32>(height - 1);

    for (u32 z = 0; z < height; ++z) {
        for (u32 x = 0; x < width; ++x) {
            const f32 wx = origin.x + static_cast<f32>(x) * cellSize;
            const f32 wz = origin.z + static_cast<f32>(z) * cellSize;
            const f32 wy = sampleGrid(x, z);

            Vertex& v = mesh.vertices[static_cast<usize>(z) * width + x];
            v.position = Vec3(wx, wy, wz);
            v.normal = sampleNormal(wx, wz);
            v.uv = Vec2(static_cast<f32>(x) * invW * uvTile, static_cast<f32>(z) * invH * uvTile);
        }
    }

    for (u32 z = 0; z < height - 1; ++z) {
        for (u32 x = 0; x < width - 1; ++x) {
            const u32 i00 = z * width + x;
            const u32 i10 = i00 + 1;
            const u32 i01 = i00 + width;
            const u32 i11 = i01 + 1;
            // Counter-clockwise when viewed from +Y:
            mesh.indices.push_back(i00);
            mesh.indices.push_back(i11);
            mesh.indices.push_back(i10);

            mesh.indices.push_back(i00);
            mesh.indices.push_back(i01);
            mesh.indices.push_back(i11);
        }
    }

    computeTangents(mesh);
    return mesh;
}

Heightfield Heightfield::makeFbm(u32 width,
                                 u32 height,
                                 f32 cellSize,
                                 f32 heightScale,
                                 u32 octaves,
                                 f32 frequency,
                                 u32 seed) {
    Heightfield hf;
    hf.width = std::max<u32>(width, 2u);
    hf.height = std::max<u32>(height, 2u);
    hf.cellSize = std::max(cellSize, 1e-3f);
    hf.heightScale = heightScale;
    hf.origin = Vec3(-0.5f * hf.worldWidth(), 0.0f, -0.5f * hf.worldDepth());
    hf.samples.resize(static_cast<usize>(hf.width) * hf.height, 0.0f);

    const u32 oct = std::max<u32>(octaves, 1u);
    for (u32 z = 0; z < hf.height; ++z) {
        for (u32 x = 0; x < hf.width; ++x) {
            f32 sum = 0.0f;
            f32 amp = 0.5f;
            f32 freq = frequency;
            f32 norm = 0.0f;
            for (u32 o = 0; o < oct; ++o) {
                sum += valueNoise2D(static_cast<f32>(x) * freq, static_cast<f32>(z) * freq, seed + o * 97u) * amp;
                norm += amp;
                amp *= 0.5f;
                freq *= 2.0f;
            }
            hf.samples[static_cast<usize>(z) * hf.width + x] = norm > 0.0f ? (sum / norm) : 0.0f;
        }
    }
    return hf;
}

}  // namespace phi::assets
