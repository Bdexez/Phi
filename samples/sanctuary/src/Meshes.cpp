#include "Meshes.hpp"

#include "Noise.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <span>
#include <unordered_map>

namespace sanctuary {

using namespace phi;

namespace {

constexpr f32 kPi = std::numbers::pi_v<f32>;
const Vec3 kUp(0.0f, 1.0f, 0.0f);

class Builder {
public:
    u32 vertex(const Vec3& pos, const Vec3& norm, const Vec2& uv) {
        const f32 len = glm::length(norm);
        const Vec3 n = len > 1e-6f ? norm / len : kUp;
        mesh_.vertices.push_back(assets::Vertex{.position = pos, .normal = n, .uv = uv});
        return static_cast<u32>(mesh_.vertices.size() - 1);
    }
    void tri(u32 a, u32 b, u32 c) { mesh_.indices.insert(mesh_.indices.end(), {a, b, c}); }
    [[nodiscard]] MeshData& mesh() { return mesh_; }

    /// Recomputes smooth-weighted normals per vertex from triangle geometry, then tangents.
    [[nodiscard]] MeshData finishRecomputeNormals() {
        std::vector<Vec3> acc(mesh_.vertices.size(), Vec3(0.0f));
        for (usize i = 0; i + 2 < mesh_.indices.size(); i += 3) {
            const u32 a = mesh_.indices[i];
            const u32 b = mesh_.indices[i + 1];
            const u32 c = mesh_.indices[i + 2];
            const Vec3 n = glm::cross(mesh_.vertices[b].position - mesh_.vertices[a].position,
                                      mesh_.vertices[c].position - mesh_.vertices[a].position);
            acc[a] += n;
            acc[b] += n;
            acc[c] += n;
        }
        for (usize i = 0; i < mesh_.vertices.size(); ++i) {
            const f32 len = glm::length(acc[i]);
            if (len > 1e-6f) {
                mesh_.vertices[i].normal = acc[i] / len;
            }
        }
        assets::computeTangents(mesh_);
        return std::move(mesh_);
    }

    [[nodiscard]] MeshData finish() {
        assets::computeTangents(mesh_);
        return std::move(mesh_);
    }

private:
    MeshData mesh_;
};

void frameAround(const Vec3& axis, Vec3& right, Vec3& forward) {
    const Vec3 ref = std::abs(axis.y) < 0.95f ? kUp : Vec3(1.0f, 0.0f, 0.0f);
    right = glm::normalize(glm::cross(axis, ref));
    forward = glm::cross(right, axis);
}

/// Adds a subdivided, beveled, organically weathered stone block (no razor-sharp CG edges!).
void addWeatheredBox(Builder& b, const Mat4& xform, const Vec3& halfExt, u32 seed, f32 erosion = 0.032f,
                     f32 uvScale = 0.78f) {
    constexpr int kSub = 4;
    const f32 bevel = std::min(0.038f, 0.22f * std::min({halfExt.x, halfExt.y, halfExt.z}));
    const auto ring = [bevel](int i, f32 half) {
        const f32 inset = 1.0f - bevel / std::max(half, 1e-5f);
        return std::array<f32,5>{-1, -inset, 0, inset, 1}[static_cast<usize>(i)];
    };
    const Vec3 core = halfExt - Vec3(bevel);
    const auto erode = [&](const Vec3& local) {
        // Soften corners toward a beveled stone profile.
        const Vec3 normPos = local / glm::max(halfExt, Vec3(1e-4f));
        const Vec3 nearest = glm::clamp(local, -core, core);
        Vec3 p = nearest + glm::normalize(local-nearest)*bevel;
        const f32 n1 = fbm(p.x * 2.1f + p.y * 1.3f, p.z * 2.1f - p.y * 0.9f, 3, seed) - 0.5f;
        const f32 n2 = fbm(p.y * 3.7f, p.x * 3.1f + p.z * 2.9f, 2, seed + 41u) - 0.5f;
        const Vec3 dir = glm::length(normPos) > 1e-4f ? glm::normalize(normPos) : kUp;
        return p + dir * ((n1 * 0.7f + n2 * 0.3f) * erosion);
    };

    const Mat3 rot(xform);
    struct Face {
        Vec3 n, u, v;
    };
    const std::array<Face, 6> faces = {{
        {{0, 0, 1}, {1, 0, 0}, {0, 1, 0}},
        {{0, 0, -1}, {-1, 0, 0}, {0, 1, 0}},
        {{1, 0, 0}, {0, 0, -1}, {0, 1, 0}},
        {{-1, 0, 0}, {0, 0, 1}, {0, 1, 0}},
        {{0, 1, 0}, {1, 0, 0}, {0, 0, -1}},
        {{0, -1, 0}, {1, 0, 0}, {0, 0, 1}},
    }};

    for (const Face& f : faces) {
        const u32 base = static_cast<u32>(b.mesh().vertices.size());
        const f32 hu = glm::length(f.u * halfExt);
        const f32 hv = glm::length(f.v * halfExt);
        const f32 hn = glm::length(f.n * halfExt);
        for (int iy = 0; iy <= kSub; ++iy) {
            const f32 tv = ring(iy, hv);
            for (int ix = 0; ix <= kSub; ++ix) {
                const f32 tu = ring(ix, hu);
                const Vec3 local = f.n * hn + f.u * (tu * hu) + f.v * (tv * hv);
                const Vec3 pLocal = erode(local);
                const Vec3 worldPos = Vec3(xform * Vec4(pLocal, 1.0f));
                const Vec3 worldNorm = glm::normalize(rot * (local - glm::clamp(local,-core,core)));
                b.vertex(worldPos, worldNorm, Vec2((tu + 1.0f) * hu * uvScale, (tv + 1.0f) * hv * uvScale));
            }
        }
        const u32 stride = kSub + 1;
        for (int iy = 0; iy < kSub; ++iy) {
            for (int ix = 0; ix < kSub; ++ix) {
                const u32 v0 = base + static_cast<u32>(iy) * stride + static_cast<u32>(ix);
                const u32 v1 = v0 + 1;
                const u32 v2 = v0 + stride;
                const u32 v3 = v2 + 1;
                b.tri(v0, v1, v3);
                b.tri(v0, v3, v2);
            }
        }
    }
}

/// Adds a fluted, weathered stone cylinder with optional jagged broken top.
void addFlutedColumn(Builder& b, const Vec3& origin, f32 baseRadius, f32 topRadius, f32 height, u32 segs, u32 stacks,
                     u32 seed, bool brokenTop, f32 fluteDepth = 0.045f) {
    const u32 first = static_cast<u32>(b.mesh().vertices.size());
    for (u32 iy = 0; iy <= stacks; ++iy) {
        const f32 t = static_cast<f32>(iy) / static_cast<f32>(stacks);
        for (u32 ix = 0; ix <= segs; ++ix) {
            const f32 a = 2.0f * kPi * static_cast<f32>(ix) / static_cast<f32>(segs);
            const f32 flute = -fluteDepth * std::pow(std::max(0.0f, std::sin(a * 8.0f)), 1.5f);
            const f32 erode = (fbm(std::cos(a) * 1.8f + t * 2.5f, std::sin(a) * 1.8f - t * 1.7f, 3, seed) - 0.5f) * 0.03f;
            const f32 r = glm::mix(baseRadius, topRadius, t) + flute + erode;
            f32 y = t * height;
            if (brokenTop && iy == stacks) {
                // Asymmetric fractured break line across the top of the ruined pillar.
                y += 0.22f * std::sin(a + 0.7f) + 0.14f * std::cos(a * 2.0f - 0.4f) +
                     (fbm(std::cos(a) * 2.5f, std::sin(a) * 2.5f, 3, seed + 77u) - 0.5f) * 0.24f;
            }
            const Vec3 pos = origin + Vec3(std::cos(a) * r, y, std::sin(a) * r);
            b.vertex(pos, Vec3(std::cos(a), 0.0f, std::sin(a)),
                     Vec2(static_cast<f32>(ix) / static_cast<f32>(segs) * 2.2f, y * 0.55f));
        }
    }
    const u32 ring = segs + 1;
    for (u32 iy = 0; iy < stacks; ++iy) {
        for (u32 ix = 0; ix < segs; ++ix) {
            const u32 a = first + iy * ring + ix;
            const u32 c = a + ring;
            b.tri(a, c + 1, a + 1);
            b.tri(a, c, c + 1);
        }
    }
    // Cap the fractured/flat top.
    const f32 centerY = origin.y + height + (brokenTop ? -0.05f : 0.0f);
    const u32 topCenter = b.vertex(Vec3(origin.x, centerY, origin.z), kUp, Vec2(0.5f));
    const u32 topRow = first + stacks * ring;
    for (u32 ix = 0; ix < segs; ++ix) {
        b.tri(topCenter, topRow + ix + 1, topRow + ix);
    }
}

void addTube(Builder& b, std::span<const Vec3> path, std::span<const f32> radii, u32 sides, f32 uRepeat, f32 vPerM) {
    const u32 first = static_cast<u32>(b.mesh().vertices.size());
    f32 v = 0.0f;
    Vec3 right, forward;
    for (usize i = 0; i < path.size(); ++i) {
        const Vec3 axis = glm::normalize(i + 1 < path.size() ? path[i + 1] - path[i] : path[i] - path[i - 1]);
        if (i == 0) {
            frameAround(axis, right, forward);
        } else {
            right = glm::normalize(right - axis * glm::dot(right, axis));
            forward = glm::cross(right, axis);
            v += glm::length(path[i] - path[i - 1]) * vPerM;
        }
        for (u32 k = 0; k <= sides; ++k) {
            const f32 ang = 2.0f * kPi * static_cast<f32>(k) / static_cast<f32>(sides);
            const Vec3 out = right * std::cos(ang) + forward * std::sin(ang);
            b.vertex(path[i] + out * radii[i], out, Vec2(uRepeat * static_cast<f32>(k) / static_cast<f32>(sides), v));
        }
    }
    const u32 ring = sides + 1;
    for (u32 i = 0; i + 1 < path.size(); ++i) {
        for (u32 k = 0; k < sides; ++k) {
            const u32 a = first + i * ring + k;
            const u32 d = a + ring;
            b.tri(a, d, d + 1);
            b.tri(a, d + 1, a + 1);
        }
    }
}

/// Adds a gently cupped alpha-masked foliage card with spherical outward normal bias.
void addLeafCard(Builder& b, const Vec3& center, const Vec3& right, const Vec3& up, f32 halfW, f32 halfH,
                 const Vec3& crownCenter) {
    const Vec3 normalDir = glm::normalize(center - crownCenter + Vec3(0.0f, 0.35f, 0.0f));
    const Vec3 fwd = glm::normalize(glm::cross(right, up));
    const f32 cup = halfW * 0.14f;
    const u32 v0 = b.vertex(center - right * halfW - up * halfH - fwd * cup, normalDir, Vec2(0.0f, 1.0f));
    const u32 v1 = b.vertex(center + right * halfW - up * halfH - fwd * cup, normalDir, Vec2(1.0f, 1.0f));
    const u32 v2 = b.vertex(center + right * halfW + up * halfH - fwd * cup, normalDir, Vec2(1.0f, 0.0f));
    const u32 v3 = b.vertex(center - right * halfW + up * halfH - fwd * cup, normalDir, Vec2(0.0f, 0.0f));
    const u32 vc = b.vertex(center + fwd * cup, normalDir, Vec2(0.5f, 0.5f));
    b.tri(v0, v1, vc);
    b.tri(v1, v2, vc);
    b.tri(v2, v3, vc);
    b.tri(v3, v0, vc);
}

void addBlade(Builder& b, const Vec3& base, const Vec3& side, const Vec3& lean, f32 height, f32 width, f32 bend,
              u32 segs) {
    const auto pt = [&](f32 t) { return base + kUp * (t * height) + lean * (t * t * bend * height); };
    std::vector<u32> left, right;
    for (u32 s = 0; s < segs; ++s) {
        const f32 t = static_cast<f32>(s) / static_cast<f32>(segs);
        const Vec3 c = pt(t);
        const Vec3 along = glm::normalize(pt(t + 0.02f) - c);
        const Vec3 facing = glm::normalize(glm::cross(side, along));
        const Vec3 n = glm::normalize(facing * 0.35f + kUp * 0.78f);
        const f32 half = width * 0.5f * (1.0f - std::pow(t, 1.5f));
        const f32 v = 1.0f - t;
        left.push_back(b.vertex(c - side * half, n, Vec2(0.0f, v)));
        right.push_back(b.vertex(c + side * half, n, Vec2(1.0f, v)));
    }
    const u32 tip = b.vertex(pt(1.0f), kUp, Vec2(0.5f, 0.0f));
    for (u32 s = 0; s + 1 < segs; ++s) {
        b.tri(left[s], right[s], right[s + 1]);
        b.tri(left[s], right[s + 1], left[s + 1]);
    }
    b.tri(left.back(), right.back(), tip);
}

}  // namespace

MeshData makeSanctuaryArchway() {
    Builder b;
    constexpr f32 kPierX = 1.68f;
    constexpr f32 kPierH = 2.95f;
    constexpr f32 kArchRadius = 1.68f;

    // Left and right piers built from stacked ashlar plinths, fluted shafts & carved capitals.
    for (int side : {-1, 1}) {
        const f32 sx = static_cast<f32>(side) * kPierX;
        const u32 seed = side < 0 ? 101u : 202u;

        // Heavy stepped base plinths.
        addWeatheredBox(b, glm::translate(Mat4(1.0f), Vec3(sx, 0.22f, 0.0f)), Vec3(0.68f, 0.24f, 0.72f), seed + 1u, 0.035f);
        addWeatheredBox(b, glm::translate(Mat4(1.0f), Vec3(sx, 0.52f, 0.0f)), Vec3(0.56f, 0.14f, 0.60f), seed + 2u, 0.025f);

        // Main pier masonry courses + engaged decorative half-columns on front & back.
        for (int course = 0; course < 4; ++course) {
            const f32 y = 0.92f + static_cast<f32>(course) * 0.50f;
            const f32 jitterX = (hash2(course, side, 77u) - 0.5f) * 0.03f;
            addWeatheredBox(b, glm::translate(Mat4(1.0f), Vec3(sx + jitterX, y, 0.0f)),
                            Vec3(0.46f, 0.25f, 0.50f), seed + 10u + static_cast<u32>(course), 0.032f);
        }
        // Engaged fluted shafts on the inner & front sides for rich silhouette light catch!
        addFlutedColumn(b, Vec3(sx - static_cast<f32>(side) * 0.36f, 0.62f, 0.28f), 0.19f, 0.17f, 2.22f, 14, 6, seed + 30u, false, 0.018f);
        addFlutedColumn(b, Vec3(sx - static_cast<f32>(side) * 0.36f, 0.62f, -0.28f), 0.19f, 0.17f, 2.22f, 14, 6, seed + 35u, false, 0.018f);

        // Molded stone capital supporting the arch springline.
        addWeatheredBox(b, glm::translate(Mat4(1.0f), Vec3(sx, kPierH - 0.06f, 0.0f)), Vec3(0.58f, 0.12f, 0.62f), seed + 50u, 0.025f);
        addWeatheredBox(b, glm::translate(Mat4(1.0f), Vec3(sx, kPierH + 0.12f, 0.0f)), Vec3(0.66f, 0.11f, 0.68f), seed + 51u, 0.028f);
    }

    // Semicircular stone arch built from 13 distinct wedge-like voussoirs + prominent keystone!
    constexpr int kVoussoirs = 13;
    const Vec3 archCenter(0.0f, kPierH + 0.18f, 0.0f);
    for (int i = 0; i < kVoussoirs; ++i) {
        const bool isKeystone = (i == kVoussoirs / 2);
        const f32 t = (static_cast<f32>(i) + 0.5f) / static_cast<f32>(kVoussoirs);
        const f32 ang = t * kPi;  // 0 (+X) -> PI (-X)
        const Vec3 dir(std::cos(ang), std::sin(ang), 0.0f);
        const f32 radialH = isKeystone ? 0.52f : 0.38f;
        const f32 depthZ = isKeystone ? 0.58f : 0.50f;
        const f32 arcW = (kPi * kArchRadius / static_cast<f32>(kVoussoirs)) * (isKeystone ? 0.58f : 0.54f);
        const Vec3 center = archCenter + dir * (kArchRadius + (isKeystone ? 0.07f : 0.0f));
        Mat4 m = glm::translate(Mat4(1.0f), center);
        m = glm::rotate(m, ang - kPi * 0.5f, Vec3(0.0f, 0.0f, 1.0f));
        addWeatheredBox(b, m, Vec3(arcW, radialH, depthZ), 400u + static_cast<u32>(i), 0.032f);
    }

    // Spandrel masonry blocks and fractured ancient cornice on the upper left/right shoulders
    // (deliberately eroded asymmetrically on the right for authentic ancient ruin storytelling).
    addWeatheredBox(b, glm::translate(Mat4(1.0f), Vec3(-1.58f, kPierH + 1.15f, 0.0f)), Vec3(0.55f, 0.68f, 0.44f), 501u, 0.045f);
    addWeatheredBox(b, glm::translate(Mat4(1.0f), Vec3(-1.12f, kPierH + 1.88f, 0.0f)), Vec3(0.95f, 0.24f, 0.52f), 502u, 0.042f);
    // Slightly tilted weathered top cornice slab on the left shoulder.
    {
        Mat4 m = glm::translate(Mat4(1.0f), Vec3(-1.45f, kPierH + 2.22f, 0.02f));
        m = glm::rotate(m, 0.045f, Vec3(0.0f, 0.0f, 1.0f));
        addWeatheredBox(b, m, Vec3(0.82f, 0.16f, 0.60f), 503u, 0.04f);
    }
    // Shorter weathered right shoulder (partially crumbled over centuries).
    addWeatheredBox(b, glm::translate(Mat4(1.0f), Vec3(1.62f, kPierH + 0.92f, 0.0f)), Vec3(0.48f, 0.52f, 0.43f), 504u, 0.05f);
    {
        Mat4 m = glm::translate(Mat4(1.0f), Vec3(1.38f, kPierH + 1.56f, -0.02f));
        m = glm::rotate(m, -0.07f, Vec3(0.0f, 0.0f, 1.0f));
        addWeatheredBox(b, m, Vec3(0.46f, 0.18f, 0.46f), 505u, 0.048f);
    }

    return b.finishRecomputeNormals();
}

MeshData makeSanctuaryDais() {
    Builder b;
    // Broad weathered stone step tiers with a deep anchored foundation skirt.
    struct Tier {
        f32 y;
        f32 halfY;
        f32 halfX;
        f32 halfZ;
        int nx;
        int nz;
    };
    const std::array<Tier, 3> tiers = {{
        {-0.06f, 0.30f, 3.65f, 3.15f, 5, 4},
        {0.34f, 0.14f, 2.95f, 2.45f, 4, 3},
        {0.58f, 0.14f, 2.35f, 1.85f, 3, 3},
    }};
    u32 seed = 700u;
    for (usize t = 0; t < tiers.size(); ++t) {
        const Tier& tr = tiers[t];
        const f32 sx = (tr.halfX * 2.0f) / static_cast<f32>(tr.nx);
        const f32 sz = (tr.halfZ * 2.0f) / static_cast<f32>(tr.nz);
        for (int iz = 0; iz < tr.nz; ++iz) {
            for (int ix = 0; ix < tr.nx; ++ix) {
                ++seed;
                // Skip interior stones hidden under upper tiers to save triangles.
                if (t < 2 && ix > 0 && ix < tr.nx - 1 && iz > 0 && iz < tr.nz - 1) {
                    continue;
                }
                const f32 cx = -tr.halfX + (static_cast<f32>(ix) + 0.5f) * sx;
                const f32 cz = -tr.halfZ + (static_cast<f32>(iz) + 0.5f) * sz;
                const f32 tiltX = (hash2(ix, iz, seed) - 0.5f) * 0.035f;
                const f32 tiltZ = (hash2(ix + 11, iz, seed) - 0.5f) * 0.035f;
                const f32 sink = (hash2(ix, iz + 17, seed) - 0.5f) * 0.03f;
                Mat4 m = glm::translate(Mat4(1.0f), Vec3(cx, tr.y + sink, cz));
                m = glm::rotate(m, tiltX, Vec3(1.0f, 0.0f, 0.0f));
                m = glm::rotate(m, tiltZ, Vec3(0.0f, 0.0f, 1.0f));
                addWeatheredBox(b, m, Vec3(sx * 0.485f, tr.halfY, sz * 0.485f), seed, 0.026f, 0.52f);
            }
        }
    }
    return b.finishRecomputeNormals();
}

MeshData makeSanctuaryStatue() {
    Builder b;
    // Broad weathered stone offering altar table with stepped base and beveled top slab.
    addWeatheredBox(b, glm::translate(Mat4(1.0f), Vec3(0.0f, 0.14f, 0.0f)), Vec3(0.95f, 0.15f, 0.72f), 801u, 0.025f);
    addWeatheredBox(b, glm::translate(Mat4(1.0f), Vec3(0.0f, 0.56f, 0.0f)), Vec3(0.72f, 0.30f, 0.52f), 802u, 0.028f);
    // Corner fluted colonnettes flanking the altar base.
    for (f32 sx : {-0.62f, 0.62f}) {
        for (f32 sz : {-0.40f, 0.40f}) {
            addFlutedColumn(b, Vec3(sx, 0.26f, sz), 0.11f, 0.10f, 0.62f, 10, 3, 804u, false, 0.01f);
        }
    }
    // Thick projecting altar tabletop with carved edge.
    addWeatheredBox(b, glm::translate(Mat4(1.0f), Vec3(0.0f, 0.94f, 0.0f)), Vec3(0.92f, 0.10f, 0.68f), 805u, 0.022f);

    // Tall ancient carved monolith stele rising behind the altar, tapering organically
    // with weathered side reliefs and a slightly tilted ancient presence.
    {
        Mat4 m = glm::translate(Mat4(1.0f), Vec3(0.0f, 1.88f, -0.18f));
        m = glm::rotate(m, 0.025f, Vec3(0.0f, 0.0f, 1.0f));
        addWeatheredBox(b, m, Vec3(0.42f, 0.92f, 0.20f), 810u, 0.042f);
        // Sculpted stepped upper cap / finial of the monolith.
        Mat4 cap = glm::translate(Mat4(1.0f), Vec3(-0.02f, 2.86f, -0.18f));
        cap = glm::rotate(cap, 0.025f, Vec3(0.0f, 0.0f, 1.0f));
        addWeatheredBox(b, cap, Vec3(0.32f, 0.22f, 0.16f), 811u, 0.038f);
    }

    // Carved ancient weathered stone sun-ring halo rising around the monolith (partially broken
    // on the upper-right arc for authentic ancient ruin storytelling!).
    constexpr u32 kMajor = 28;
    constexpr u32 kMinor = 10;
    const f32 haloR = 0.88f;
    const f32 tubeR = 0.095f;
    const Vec3 haloCenter(0.0f, 2.22f, -0.22f);
    const u32 hFirst = static_cast<u32>(b.mesh().vertices.size());
    constexpr u32 kArcSteps = 23;  // leaves an ancient weathered fracture gap!
    for (u32 i = 0; i <= kArcSteps; ++i) {
        const f32 frac = static_cast<f32>(i) / static_cast<f32>(kMajor);
        const f32 u = frac * 2.0f * kPi + 0.55f;
        const Vec3 radial(std::cos(u), std::sin(u), 0.0f);
        for (u32 j = 0; j <= kMinor; ++j) {
            const f32 v = 2.0f * kPi * static_cast<f32>(j) / static_cast<f32>(kMinor);
            const f32 chip = (fbm(std::cos(u) * 3.0f, std::sin(u) * 3.0f + std::cos(v), 2, 853u) - 0.5f) * 0.028f;
            const f32 endTaper = (i == 0 || i == kArcSteps) ? 0.55f : 1.0f;
            const f32 r = (tubeR + chip) * endTaper;
            const Vec3 out = radial * std::cos(v) + Vec3(0.0f, 0.0f, std::sin(v));
            const Vec3 pos = haloCenter + radial * haloR + out * r;
            b.vertex(pos, out, Vec2(frac * 3.2f, static_cast<f32>(j) / static_cast<f32>(kMinor)));
        }
    }
    const u32 hRing = kMinor + 1;
    for (u32 i = 0; i < kArcSteps; ++i) {
        for (u32 j = 0; j < kMinor; ++j) {
            const u32 a = hFirst + i * hRing + j;
            const u32 c = a + hRing;
            b.tri(a, c, c + 1);
            b.tri(a, c + 1, a + 1);
        }
    }

    // Small weathered stone offering basin resting on the front of the altar slab.
    addFlutedColumn(b, Vec3(0.0f, 1.02f, 0.22f), 0.24f, 0.30f, 0.16f, 12, 2, 871u, false, 0.015f);

    return b.finishRecomputeNormals();
}

MeshData makeBrokenPillar(f32 height, u32 seed) {
    Builder b;
    addWeatheredBox(b, glm::translate(Mat4(1.0f), Vec3(0.0f, 0.14f, 0.0f)), Vec3(0.46f, 0.16f, 0.46f), seed + 1u, 0.028f);
    addFlutedColumn(b, Vec3(0.0f, 0.24f, 0.0f), 0.34f, 0.30f, std::max(height - 0.24f, 0.4f), 16, 7, seed + 10u, true, 0.025f);
    return b.finishRecomputeNormals();
}

MeshData makeRuinedWall(f32 length, f32 height, u32 seed) {
    Builder b;
    const int cols = std::max(2, static_cast<int>(std::round(length / 0.85f)));
    const int rows = std::max(2, static_cast<int>(std::round(height / 0.42f)));
    const f32 bw = length / static_cast<f32>(cols);
    const f32 bh = height / static_cast<f32>(rows);
    for (int r = 0; r < rows; ++r) {
        for (int c = 0; c < cols; ++c) {
            // Top courses crumble organically near the ends of the ruined wall.
            const f32 edgeFactor = std::abs((static_cast<f32>(c) + 0.5f) / static_cast<f32>(cols) * 2.0f - 1.0f);
            if (r == rows - 1 && (edgeFactor > 0.55f || hash2(c, r, seed + 9u) > 0.62f)) {
                continue;
            }
            if (r == rows - 2 && edgeFactor > 0.82f && hash2(c, r, seed + 13u) > 0.45f) {
                continue;
            }
            const f32 shift = (r & 1) ? bw * 0.22f : -bw * 0.22f;
            const f32 x = -length * 0.5f + (static_cast<f32>(c) + 0.5f) * bw + shift * 0.4f;
            const f32 y = (static_cast<f32>(r) + 0.5f) * bh;
            const f32 tilt = (hash2(c, r, seed + 23u) - 0.5f) * 0.04f;
            Mat4 m = glm::translate(Mat4(1.0f), Vec3(x, y, (hash2(c, r, seed + 31u) - 0.5f) * 0.04f));
            m = glm::rotate(m, tilt, Vec3(0.0f, 0.0f, 1.0f));
            addWeatheredBox(b, m, Vec3(bw * 0.49f, bh * 0.49f, 0.30f), seed + static_cast<u32>(r * 17 + c), 0.036f);
        }
    }
    return b.finishRecomputeNormals();
}

MeshData makeSteppingStone(u32 seed) {
    Builder b;
    constexpr u32 kSegs = 16;
    constexpr u32 kRings = 4;
    Random rng(seed);
    const f32 rx = rng.range(0.46f, 0.64f);
    const f32 rz = rng.range(0.34f, 0.48f);
    const f32 h = rng.range(0.16f, 0.22f);

    const auto radAt = [&](f32 ang) {
        const f32 n = fbm(std::cos(ang) * 1.4f + static_cast<f32>(seed), std::sin(ang) * 1.4f, 3, seed);
        return 0.80f + 0.36f * n;
    };

    const u32 topCenter = b.vertex(Vec3(0.0f, h, 0.0f), kUp, Vec2(0.5f, 0.5f));
    std::vector<u32> prevRing;
    for (u32 r = 1; r <= kRings; ++r) {
        const f32 t = static_cast<f32>(r) / static_cast<f32>(kRings);
        const f32 y = t < 0.7f ? h * (1.0f - 0.14f * t * t) : glm::mix(h * 0.86f, -0.10f, (t - 0.7f) / 0.3f);
        const f32 radialScale = t < 0.75f ? t / 0.75f : 1.0f + (1.0f - t) * 0.08f;
        std::vector<u32> ring;
        for (u32 i = 0; i <= kSegs; ++i) {
            const f32 a = 2.0f * kPi * static_cast<f32>(i) / static_cast<f32>(kSegs);
            const f32 w = radAt(a) * radialScale;
            const Vec3 p(std::cos(a) * rx * w, y, std::sin(a) * rz * w);
            ring.push_back(b.vertex(p, kUp, Vec2(p.x * 0.9f + 0.5f, p.z * 0.9f + 0.5f)));
        }
        if (r == 1) {
            for (u32 i = 0; i < kSegs; ++i) {
                b.tri(topCenter, ring[i + 1], ring[i]);
            }
        } else {
            for (u32 i = 0; i < kSegs; ++i) {
                b.tri(prevRing[i], prevRing[i + 1], ring[i + 1]);
                b.tri(prevRing[i], ring[i + 1], ring[i]);
            }
        }
        prevRing = std::move(ring);
    }
    return b.finishRecomputeNormals();
}

MeshData makeBoulder(u32 seed, bool distant) {
    // Subdivided icosahedron displaced with organic rock planes & flattened base.
    const f32 phi = (1.0f + std::sqrt(5.0f)) * 0.5f;
    std::vector<Vec3> verts = {
        {-1, phi, 0},  {1, phi, 0},  {-1, -phi, 0}, {1, -phi, 0},
        {0, -1, phi},  {0, 1, phi},  {0, -1, -phi}, {0, 1, -phi},
        {phi, 0, -1},  {phi, 0, 1},  {-phi, 0, -1}, {-phi, 0, 1},
    };
    for (Vec3& v : verts) {
        v = glm::normalize(v);
    }
    std::vector<u32> tris = {
        0, 11, 5, 0, 5, 1, 0, 1, 7, 0, 7, 10, 0, 10, 11,
        1, 5, 9, 5, 11, 4, 11, 10, 2, 10, 7, 6, 7, 1, 8,
        3, 9, 4, 3, 4, 2, 3, 2, 6, 3, 6, 8, 3, 8, 9,
        4, 9, 5, 2, 4, 11, 6, 2, 10, 8, 6, 7, 9, 8, 1,
    };

    for (int sub = 0; sub < (distant ? 1 : 2); ++sub) {
        std::unordered_map<u64, u32> midCache;
        auto mid = [&](u32 a, u32 b) {
            const u64 key = (static_cast<u64>(std::min(a, b)) << 32) | std::max(a, b);
            if (auto it = midCache.find(key); it != midCache.end()) {
                return it->second;
            }
            const u32 idx = static_cast<u32>(verts.size());
            verts.push_back(glm::normalize(verts[a] + verts[b]));
            midCache.emplace(key, idx);
            return idx;
        };
        std::vector<u32> next;
        next.reserve(tris.size() * 4);
        for (usize i = 0; i < tris.size(); i += 3) {
            const u32 a = tris[i], b = tris[i + 1], c = tris[i + 2];
            const u32 ab = mid(a, b), bc = mid(b, c), ca = mid(c, a);
            next.insert(next.end(), {a, ab, ca, b, bc, ab, c, ca, bc, ab, bc, ca});
        }
        tris = std::move(next);
    }

    Random rng(seed);
    const Vec3 stretch(rng.range(0.85f, 1.35f), rng.range(0.58f, 0.92f), rng.range(0.85f, 1.35f));
    Builder b;
    for (const Vec3& dir : verts) {
        const f32 n1 = fbm(dir.x * 1.6f + 3.0f, dir.z * 1.6f + dir.y * 1.4f, 4, seed);
        const f32 n2 = ridged(dir.y * 2.5f + dir.x, dir.z * 2.5f, 3, seed + 59u);
        const f32 r = 0.72f + 0.34f * n1 + 0.14f * n2;
        Vec3 p = dir * stretch * r;
        if (p.y < -0.35f) {
            p.y = -0.35f + (p.y + 0.35f) * 0.25f;
        }
        const f32 u = std::atan2(dir.z, dir.x) / (2.0f * kPi) + 0.5f;
        const f32 v = std::acos(std::clamp(dir.y, -1.0f, 1.0f)) / kPi;
        b.vertex(p, dir, Vec2(u * 2.0f, v * 1.5f));
    }
    for (usize i = 0; i < tris.size(); i += 3) {
        b.tri(tris[i], tris[i + 1], tris[i + 2]);
    }
    return b.finishRecomputeNormals();
}

MeshData makeRootTendril(u32 seed, f32 length, f32 baseRadius) {
    Builder b;
    Random rng(seed);
    constexpr int kPts = 12;
    std::vector<Vec3> path;
    std::vector<f32> radii;
    Vec3 p(0.0f);
    f32 heading = 0.0f;
    for (int i = 0; i < kPts; ++i) {
        const f32 t = static_cast<f32>(i) / static_cast<f32>(kPts - 1);
        path.push_back(p);
        radii.push_back(baseRadius * std::pow(1.0f - t * 0.84f, 1.15f));
        heading += rng.range(-0.32f, 0.32f);
        const f32 step = length / static_cast<f32>(kPts - 1);
        const f32 arch = std::sin(t * kPi) * 0.16f - t * 0.08f;
        p += Vec3(std::cos(heading) * step, arch * 0.28f, std::sin(heading) * step);
    }
    addTube(b, path, radii, 7, 1.0f, 1.4f);
    for (usize i : {3u, 5u, 8u}) {
        const Vec3 d = glm::normalize(path[i+1]-path[i]);
        const Vec3 lateral = Vec3(-d.z,0,d.x) * (i==5 ? -1.0f : 1.0f);
        const Vec3 mid = path[i] + (d + lateral) * (length*0.095f);
        const std::array<Vec3,3> fork{path[i],mid,mid + (d*0.7f+lateral)*length*0.12f-kUp*baseRadius};
        const std::array<f32,3> widths{radii[i]*0.55f, radii[i]*0.31f, radii[i]*0.05f};
        addTube(b, fork, widths, 5, 1, 1);
    }
    return b.finish();
}

TreeMesh makeOakTree(u32 seed, bool heroFraming, bool distant) {
    Builder trunk;
    Builder foliage;
    Random rng(seed);

    const f32 trunkH = heroFraming ? rng.range(7.2f, 8.6f) : rng.range(5.4f, 7.6f);
    const f32 baseR = heroFraming ? rng.range(0.56f, 0.68f) : rng.range(0.38f, 0.54f);
    const Vec3 lean(rng.range(-0.45f, 0.45f), 0.0f, rng.range(-0.45f, 0.45f));

    // Gnarled main trunk with flared buttress root collar.
    std::vector<Vec3> spine;
    std::vector<f32> radii;
    constexpr int kSegs = 9;
    for (int i = 0; i < kSegs; ++i) {
        const f32 t = static_cast<f32>(i) / static_cast<f32>(kSegs - 1);
        const f32 flare = std::exp(-t * 8.0f) * 0.45f;
        const Vec3 bend(std::sin(t * 2.8f + rng.range(0.0f, 0.1f)) * 0.28f, 0.0f, std::cos(t * 2.2f) * 0.22f);
        spine.push_back(Vec3(0.0f, t * trunkH - 0.18f, 0.0f) + lean * (t * t) + bend * t);
        radii.push_back(baseR * (1.0f - t * 0.68f + flare));
    }
    addTube(trunk, spine, radii, distant ? 5 : 10, 2.0f, 0.65f);

    // Flared buttress roots gripping the ground.
    const int rootCount = heroFraming ? 6 : 4;
    for (int r = 0; r < rootCount; ++r) {
        const f32 ang = (static_cast<f32>(r) + rng.range(-0.25f, 0.25f)) * (2.0f * kPi / static_cast<f32>(rootCount));
        const Vec3 dir(std::cos(ang), 0.0f, std::sin(ang));
        const f32 rLen = heroFraming ? rng.range(2.2f, 3.4f) : rng.range(1.3f, 2.1f);
        std::vector<Vec3> rp;
        std::vector<f32> rr;
        for (int k = 0; k < 6; ++k) {
            const f32 u = static_cast<f32>(k) / 5.0f;
            const f32 y = 0.62f * std::pow(1.0f - u, 1.8f) - 0.16f * u + std::sin(u * kPi) * 0.12f;
            rp.push_back(dir * (baseR * 0.55f + u * rLen) + Vec3(0.0f, y, 0.0f));
            rr.push_back(baseR * 0.44f * (1.0f - u * 0.82f));
        }
        addTube(trunk, rp, rr, distant ? 3 : 6, 1.0f, 1.0f);
    }

    const Vec3 crownCenter = spine.back() + Vec3(0.0f, 1.3f, 0.0f);
    const auto addCluster = [&](const Vec3& center, f32 spread, int cards) {
        for (int c = 0; c < cards; ++c) {
            const f32 theta = rng.range(0.0f, 2.0f * kPi);
            const f32 phi = rng.range(-0.45f, 0.85f);
            const Vec3 off = Vec3(std::cos(theta) * std::cos(phi), std::sin(phi) * 0.72f, std::sin(theta) * std::cos(phi)) *
                             rng.range(0.15f, spread);
            const Vec3 p = center + off;
            const f32 yaw = rng.range(0.0f, 2.0f * kPi);
            const f32 pitch = rng.range(-0.55f, 0.55f);
            const Vec3 right(std::cos(yaw), 0.0f, std::sin(yaw));
            const Vec3 up = glm::normalize(Vec3(-std::sin(yaw) * std::sin(pitch), std::cos(pitch), std::cos(yaw) * std::sin(pitch)));
            const f32 sz = rng.range(0.88f, 1.38f);
            // Consume the same RNG stream so branch positions match LOD0.
            if (!distant || c % 2 == 0) {
                const f32 scale = distant ? 1.12f : 1.0f;
                addLeafCard(foliage, p, right, up, sz * scale, sz * scale, crownCenter);
            }
        }
    };

    // Primary and secondary twisting branches with rich leaf clusters.
    const int branchCount = heroFraming ? 9 : 7;
    for (int i = 0; i < branchCount; ++i) {
        const f32 startT = heroFraming ? rng.range(0.42f, 0.92f) : rng.range(0.50f, 0.94f);
        const usize idx = std::min<usize>(static_cast<usize>(startT * static_cast<f32>(kSegs - 1)), kSegs - 1);
        const Vec3 origin = spine[idx];
        const f32 ang = static_cast<f32>(i) * (2.0f * kPi / static_cast<f32>(branchCount)) + rng.range(-0.35f, 0.35f);
        const f32 elev = (heroFraming && i < 3) ? rng.range(0.18f, 0.42f) : rng.range(0.32f, 0.78f);
        const Vec3 dir = glm::normalize(Vec3(std::cos(ang) * std::cos(elev), std::sin(elev), std::sin(ang) * std::cos(elev)));
        const f32 bLen = (heroFraming ? rng.range(3.8f, 5.8f) : rng.range(2.6f, 4.4f)) * (1.15f - startT * 0.35f);
        const f32 bRad = radii[idx] * 0.58f;

        std::vector<Vec3> bp;
        std::vector<f32> br;
        for (int k = 0; k < 6; ++k) {
            const f32 u = static_cast<f32>(k) / 5.0f;
            const Vec3 droop(0.0f, std::sin(u * kPi) * 0.35f - u * u * 0.25f, 0.0f);
            bp.push_back(origin + dir * (u * bLen) + droop);
            br.push_back(bRad * (1.0f - u * 0.78f));
        }
        addTube(trunk, bp, br, distant ? 3 : 6, 1.0f, 0.9f);
        addCluster(bp.back(), 1.45f, heroFraming ? 18 : 13);
        addCluster(bp[3], 1.15f, heroFraming ? 10 : 7);
    }
    addCluster(crownCenter, 1.9f, heroFraming ? 22 : 16);

    return {trunk.finish(), foliage.finish()};
}

TreeMesh makeBirchTree(u32 seed, bool distant) {
    Builder trunk;
    Builder foliage;
    Random rng(seed);
    const f32 h = rng.range(6.5f, 9.2f);
    const f32 r0 = rng.range(0.17f, 0.24f);
    const Vec3 lean(rng.range(-0.55f, 0.55f), 0.0f, rng.range(-0.55f, 0.55f));
    std::vector<Vec3> spine;
    std::vector<f32> radii;
    for (int i = 0; i < 8; ++i) {
        const f32 t = static_cast<f32>(i) / 7.0f;
        spine.push_back(Vec3(0.0f, t * h - 0.15f, 0.0f) + lean * (t * t));
        radii.push_back(r0 * (1.0f - t * 0.78f));
    }
    addTube(trunk, spine, radii, distant ? 4 : 8, 1.0f, 0.65f);

    const Vec3 crownCenter = spine.back() - Vec3(0.0f, 1.2f, 0.0f);
    for (int i = 0; i < 6; ++i) {
        const f32 t = rng.range(0.48f, 0.95f);
        const Vec3 origin = spine[static_cast<usize>(t * 7.0f)];
        const f32 ang = static_cast<f32>(i) * 1.05f + rng.range(-0.3f, 0.3f);
        const Vec3 dir = glm::normalize(Vec3(std::cos(ang), rng.range(0.35f, 0.85f), std::sin(ang)));
        const f32 len = rng.range(1.6f, 2.8f) * (1.2f - t * 0.4f);
        const std::array<Vec3, 3> bp = {origin, origin + dir * (len * 0.55f), origin + dir * len - Vec3(0.0f, 0.25f, 0.0f)};
        const std::array<f32, 3> br = {r0 * 0.34f, r0 * 0.20f, r0 * 0.07f};
        addTube(trunk, bp, br, distant ? 3 : 5, 1.0f, 1.0f);
        for (int c = 0; c < 10; ++c) {
            const Vec3 p = bp[2] + Vec3(rng.range(-0.95f, 0.95f), rng.range(-0.7f, 0.85f), rng.range(-0.95f, 0.95f));
            const f32 yaw = rng.range(0.0f, 2.0f * kPi);
            const Vec3 right(std::cos(yaw), 0.0f, std::sin(yaw));
            const Vec3 up = glm::normalize(Vec3(rng.range(-0.3f, 0.3f), 1.0f, rng.range(-0.3f, 0.3f)));
            const f32 sz = rng.range(0.68f, 1.05f);
            // Consume the same RNG stream so branch positions match LOD0.
            if (!distant || c % 2 == 0) {
                const f32 scale = distant ? 1.12f : 1.0f;
                addLeafCard(foliage, p, right, up, sz * scale, sz * scale, crownCenter);
            }
        }
    }
    return {trunk.finish(), foliage.finish()};
}

TreeMesh makePineTree(u32 seed, bool distant) {
    Builder trunk;
    Builder foliage;
    Random rng(seed);
    const f32 h = rng.range(10.5f, 15.5f);
    const f32 r0 = rng.range(0.28f, 0.38f);
    std::vector<Vec3> spine;
    std::vector<f32> radii;
    for (int i = 0; i < 8; ++i) {
        const f32 t = static_cast<f32>(i) / 7.0f;
        spine.push_back(Vec3(rng.range(-0.08f, 0.08f) * t, t * h - 0.2f, rng.range(-0.08f, 0.08f) * t));
        radii.push_back(r0 * (1.0f - t * 0.88f));
    }
    addTube(trunk, spine, radii, distant ? 4 : 8, 1.5f, 0.55f);

    const Vec3 crownCenter(0.0f, h * 0.65f, 0.0f);
    constexpr int kTiers = 8;
    for (int tier = 0; tier < kTiers; ++tier) {
        const f32 t = static_cast<f32>(tier) / static_cast<f32>(kTiers - 1);
        const f32 y = glm::mix(h * 0.26f, h * 0.94f, t);
        const f32 radius = (1.0f - t * 0.82f) * rng.range(2.3f, 3.1f);
        const int fronds = 6 + (1 - tier / 4) * 2;
        for (int f = 0; f < fronds; ++f) {
            const f32 ang = (static_cast<f32>(f) + static_cast<f32>(tier) * 0.45f) * (2.0f * kPi / static_cast<f32>(fronds)) +
                            rng.range(-0.18f, 0.18f);
            const Vec3 out(std::cos(ang), 0.0f, std::sin(ang));
            const Vec3 side(-out.z, 0.0f, out.x);
            const Vec3 p = Vec3(0.0f, y, 0.0f) + out * (radius * 0.55f) - Vec3(0.0f, 0.28f, 0.0f);
            const Vec3 up = glm::normalize(out * 0.85f - Vec3(0.0f, 0.42f, 0.0f));
            if (!distant || (f + tier) % 3 != 0) {
                addLeafCard(foliage, p, side, up, radius * 0.48f, radius * 0.62f, crownCenter);
            }
        }
    }
    return {trunk.finish(), foliage.finish()};
}

MeshData makeFernRosette(u32 seed) {
    Builder b;
    Random rng(seed);
    constexpr int kFronds = 10;
    for (int i = 0; i < kFronds; ++i) {
        const f32 ang = (static_cast<f32>(i) + rng.range(-0.22f, 0.22f)) * (2.0f * kPi / static_cast<f32>(kFronds));
        const Vec3 out(std::cos(ang), 0.0f, std::sin(ang));
        const Vec3 side(-out.z, 0.0f, out.x);
        const f32 len = rng.range(0.65f, 1.05f);
        const f32 archH = rng.range(0.32f, 0.56f);
        const f32 halfW = len * 0.24f;
        constexpr int kSegs = 5;
        std::vector<u32> left, right;
        for (int s = 0; s <= kSegs; ++s) {
            const f32 t = static_cast<f32>(s) / static_cast<f32>(kSegs);
            const Vec3 c = out * (t * len) + Vec3(0.0f, std::sin(t * 2.15f) * archH + 0.04f, 0.0f);
            const Vec3 n = glm::normalize(Vec3(0.0f, 0.88f, 0.0f) + out * (0.25f * t));
            const f32 v = 1.0f - t;
            left.push_back(b.vertex(c - side * halfW, n, Vec2(0.0f, v)));
            right.push_back(b.vertex(c + side * halfW, n, Vec2(1.0f, v)));
        }
        for (int s = 0; s < kSegs; ++s) {
            b.tri(left[static_cast<usize>(s)], right[static_cast<usize>(s)], right[static_cast<usize>(s + 1)]);
            b.tri(left[static_cast<usize>(s)], right[static_cast<usize>(s + 1)], left[static_cast<usize>(s + 1)]);
        }
    }
    return b.finish();
}

MeshData makeClover() {
    Builder b;
    for (int leaf=0; leaf<3; ++leaf) {
        const f32 a = static_cast<f32>(leaf) * 2.0f*kPi/3.0f;
        const Vec3 axis(std::cos(a),0,std::sin(a));
        const Vec3 side(-axis.z,0,axis.x);
        const auto center = b.vertex(kUp*0.067f+axis*0.046f,kUp,Vec2(0.5f));
        for (u32 j=0; j<10; ++j) {
            const f32 t = static_cast<f32>(j)*kPi*0.2f;
            const f32 u = std::sin(t);
            const f32 v = std::cos(t);
            const auto idx = b.vertex(axis*(0.046f+v*0.045f)+side*u*0.035f+kUp*(0.067f+v*0.018f+u*u*0.012f),
                                      kUp-axis*0.3f-side*u*0.5f, Vec2(u,v)*0.5f+0.5f);
            b.tri(center,idx,center+1+(j+1)%10);
        }
    }
    return b.finish();
}

MeshData makeMushroom(bool cap) {
    Builder b;
    const std::array<Vec3,4> path = cap
        ? std::array<Vec3,4>{kUp*0.095f,kUp*0.102f,kUp*0.139f,kUp*0.148f}
        : std::array<Vec3,4>{-kUp*0.02f,kUp*0.03f,kUp*0.08f,kUp*0.11f};
    const std::array<f32,4> widths = cap ? std::array<f32,4>{0.022f,0.077f,0.052f,0.001f}
                                         : std::array<f32,4>{0.028f,0.024f,0.016f,0.019f};
    addTube(b,path,widths,cap ? 10 : 5,1,1);
    return b.finishRecomputeNormals();
}

MeshData makeGrassTuft(u32 seed) {
    Builder b;
    Random rng(seed);
    constexpr int kBlades = 9;
    for (int i = 0; i < kBlades; ++i) {
        const f32 ang = rng.range(0.0f, 2.0f * kPi);
        const Vec3 out(std::cos(ang), 0.0f, std::sin(ang));
        const Vec3 side(-out.z, 0.0f, out.x);
        const Vec3 base = out * rng.range(0.02f, 0.18f);
        addBlade(b, base, side, out, rng.range(0.16f, 0.60f), rng.range(0.032f, 0.055f), rng.range(0.25f, 0.65f), 4);
    }
    return b.finish();
}

MeshData makeReedClump(u32 seed) {
    Builder b;
    Random rng(seed);
    constexpr int kStems = 11;
    for (int i = 0; i < kStems; ++i) {
        const f32 ang = rng.range(0.0f, 2.0f * kPi);
        const Vec3 out(std::cos(ang), 0.0f, std::sin(ang));
        const Vec3 side(-out.z, 0.0f, out.x);
        const Vec3 base = out * rng.range(0.02f, 0.22f);
        addBlade(b, base, side, out, rng.range(0.95f, 1.65f), rng.range(0.038f, 0.058f), rng.range(0.14f, 0.42f), 5);
    }
    return b.finish();
}

MeshData makeIvyDrape(u32 seed, f32 width, f32 height) {
    Builder b;
    constexpr int kSegs = 6;
    std::vector<u32> left, right;
    for (int s = 0; s <= kSegs; ++s) {
        const f32 t = static_cast<f32>(s) / static_cast<f32>(kSegs);
        const f32 y = -t * height;
        const f32 swayX = std::sin(t * 4.0f + static_cast<f32>(seed)) * 0.08f;
        const f32 zOut = std::sin(t * kPi) * 0.12f;
        const Vec3 n(0.0f, 0.15f, 1.0f);
        left.push_back(b.vertex(Vec3(-width * 0.5f + swayX, y, zOut), n, Vec2(0.0f, t)));
        right.push_back(b.vertex(Vec3(width * 0.5f + swayX, y, zOut), n, Vec2(1.0f, t)));
    }
    for (int s = 0; s < kSegs; ++s) {
        b.tri(left[static_cast<usize>(s)], right[static_cast<usize>(s)], right[static_cast<usize>(s + 1)]);
        b.tri(left[static_cast<usize>(s)], right[static_cast<usize>(s + 1)], left[static_cast<usize>(s + 1)]);
    }
    return b.finish();
}

MeshData makeFallenLeafMesh() {
    Builder b;
    const f32 s = 0.075f;
    const u32 v0 = b.vertex(Vec3(-s, 0.012f, -s), kUp, Vec2(0.0f, 0.0f));
    const u32 v1 = b.vertex(Vec3(s, 0.018f, -s), kUp, Vec2(1.0f, 0.0f));
    const u32 v2 = b.vertex(Vec3(s, 0.010f, s), kUp, Vec2(1.0f, 1.0f));
    const u32 v3 = b.vertex(Vec3(-s, 0.016f, s), kUp, Vec2(0.0f, 1.0f));
    const u32 vc = b.vertex(Vec3(0.0f, 0.004f, 0.0f), kUp, Vec2(0.5f, 0.5f));
    b.tri(v0, v1, vc);
    b.tri(v1, v2, vc);
    b.tri(v2, v3, vc);
    b.tri(v3, v0, vc);
    return b.finish();
}

WaterMeshData buildWaterMesh(const Clearing& clearing, const std::vector<Vec3>& steppingStoneCenters) {
    WaterMeshData out;
    // 1. High-resolution tessellated stream ribbon following the exact channel.
    constexpr int kAlong = 200;
    constexpr int kAcross = 16;
    const f32 zMin = -54.0f;
    const f32 zMax = 54.0f;
    const f32 waterY = clearing.waterLevel();

    const u32 streamBase = static_cast<u32>(out.vertices.size());
    for (int iz = 0; iz <= kAlong; ++iz) {
        const f32 tz = static_cast<f32>(iz) / static_cast<f32>(kAlong);
        const f32 z = glm::mix(zMin, zMax, tz);
        const f32 cx = clearing.streamCenterX(z);
        const f32 hw = clearing.streamHalfWidth(z) + 0.85f;  // overlap slightly into wet banks
        const Vec2 flow = clearing.streamFlowDir(z);
        for (int ix = 0; ix <= kAcross; ++ix) {
            const f32 tx = static_cast<f32>(ix) / static_cast<f32>(kAcross) * 2.0f - 1.0f;
            const f32 x = cx + tx * hw;
            const f32 bedY = clearing.height(x, z);
            const f32 depth = std::max(waterY - bedY, 0.005f);

            // Subtle foam near stepping stones and fast shallow gravel edges.
            f32 foam = smoothstep(0.16f, 0.02f, depth) * 0.45f;
            for (const Vec3& stone : steppingStoneCenters) {
                const f32 d = glm::length(Vec2(x - stone.x, z - stone.z));
                foam = std::max(foam, (1.0f - smoothstep(0.45f, 0.92f, d)) * 0.85f);
            }
            out.vertices.push_back(WaterVertex{
                .position = Vec3(x, waterY, z),
                .flowDir = flow,
                .params = Vec3(depth, 0.0f, foam),
            });
        }
    }
    const u32 stride = kAcross + 1;
    for (int iz = 0; iz < kAlong; ++iz) {
        for (int ix = 0; ix < kAcross; ++ix) {
            const u32 a = streamBase + static_cast<u32>(iz) * stride + static_cast<u32>(ix);
            const u32 b = a + 1;
            const u32 c = a + stride;
            const u32 d = c + 1;
            out.indices.insert(out.indices.end(), {a, c, d, a, d, b});
        }
    }

    // 2. Post-rain reflective puddles nestled in shallow clearing basins.
    for (const PuddleSpec& p : clearing.puddles()) {
        constexpr u32 kSegs = 28;
        const f32 c = std::cos(p.angle);
        const f32 s = std::sin(p.angle);
        const u32 centerIdx = static_cast<u32>(out.vertices.size());
        const f32 centerDepth = std::max(p.waterY - clearing.height(p.center.x, p.center.y), 0.02f);
        out.vertices.push_back(WaterVertex{
            .position = Vec3(p.center.x, p.waterY, p.center.y),
            .flowDir = Vec2(0.0f, 1.0f),
            .params = Vec3(centerDepth, 1.0f, 0.0f),
        });
        for (u32 i = 0; i <= kSegs; ++i) {
            const f32 a = 2.0f * kPi * static_cast<f32>(i) / static_cast<f32>(kSegs);
            const Vec2 local(std::cos(a) * p.radiusX * 1.15f, std::sin(a) * p.radiusZ * 1.15f);
            const Vec2 world(p.center.x + local.x * c - local.y * s, p.center.y + local.x * s + local.y * c);
            const f32 depth = std::max(p.waterY - clearing.height(world.x, world.y), 0.005f);
            out.vertices.push_back(WaterVertex{
                .position = Vec3(world.x, p.waterY, world.y),
                .flowDir = Vec2(0.0f, 1.0f),
                .params = Vec3(depth, 1.0f, 0.0f),
            });
        }
        for (u32 i = 0; i < kSegs; ++i) {
            out.indices.insert(out.indices.end(), {centerIdx, centerIdx + 1 + i + 1, centerIdx + 1 + i});
        }
    }
    return out;
}

SunbeamMeshData buildSunbeamMesh(const Vec3& toSun, const Vec3& sanctuaryPos) {
    SunbeamMeshData out;
    const Vec3 sunDir = glm::normalize(toSun);
    Vec3 right, up;
    frameAround(sunDir, right, up);

    // 6 soft volumetric light shafts streaming diagonally from upper-left canopy gaps
    // right across the misty clearing onto the mossy sanctuary archway, altar, and stream!
    struct Shaft {
        Vec3 target;
        f32 radiusTop;
        f32 radiusBot;
        f32 length;
    };
    const std::array<Shaft, 6> shafts = {{
        {sanctuaryPos + Vec3(0.0f, 1.6f, 0.4f), 1.05f, 2.35f, 22.0f},
        {sanctuaryPos + Vec3(-2.4f, 1.3f, 2.8f), 0.95f, 2.15f, 21.0f},
        {sanctuaryPos + Vec3(-4.2f, 1.0f, 5.2f), 1.15f, 2.50f, 20.0f},
        {sanctuaryPos + Vec3(1.6f, 1.5f, -0.8f), 0.95f, 2.05f, 22.0f},
        {sanctuaryPos + Vec3(-1.4f, 0.9f, 4.4f), 0.90f, 1.90f, 20.0f},
        {sanctuaryPos + Vec3(-3.2f, 2.1f, -1.6f), 1.05f, 2.25f, 22.0f},
    }};

    constexpr u32 kSides = 16;
    for (const Shaft& sh : shafts) {
        const Vec3 top = sh.target + sunDir * sh.length;
        const Vec3 bot = sh.target - sunDir * 2.2f;
        const u32 first = static_cast<u32>(out.vertices.size());
        for (u32 i = 0; i <= kSides; ++i) {
            const f32 u = static_cast<f32>(i) / static_cast<f32>(kSides);
            const f32 ang = u * 2.0f * kPi;
            const Vec3 radial = right * std::cos(ang) + up * std::sin(ang);
            out.vertices.push_back(SunbeamVertex{top + radial * sh.radiusTop, radial, Vec2(u, 0.0f)});
            out.vertices.push_back(SunbeamVertex{bot + radial * sh.radiusBot, radial, Vec2(u, 1.0f)});
        }
        for (u32 i = 0; i < kSides; ++i) {
            const u32 a = first + i * 2;
            out.indices.insert(out.indices.end(), {a, a + 1, a + 3, a, a + 3, a + 2});
        }
    }
    return out;
}

}  // namespace sanctuary
