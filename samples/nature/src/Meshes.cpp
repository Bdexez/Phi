#include "Meshes.hpp"

#include "Noise.hpp"

#include <array>
#include <cmath>
#include <numbers>
#include <span>
#include <unordered_map>
#include <vector>

namespace nature {

using namespace phi;

namespace {

constexpr f32 kPi = std::numbers::pi_v<f32>;
const Vec3 kUp(0.0f, 1.0f, 0.0f);

class Builder {
public:
    u32 vertex(const Vec3& position, const Vec3& normal, const Vec2& uv) {
        mesh_.vertices.push_back(assets::Vertex{.position = position, .normal = glm::normalize(normal), .uv = uv});
        return static_cast<u32>(mesh_.vertices.size() - 1);
    }
    void triangle(u32 a, u32 b, u32 c) { mesh_.indices.insert(mesh_.indices.end(), {a, b, c}); }
    /// Both faces of a triangle, sharing its vertices (and their normals).
    void twoSided(u32 a, u32 b, u32 c) {
        triangle(a, b, c);
        triangle(a, c, b);
    }
    [[nodiscard]] MeshData& mesh() { return mesh_; }
    [[nodiscard]] MeshData finish() {
        assets::computeTangents(mesh_);
        return std::move(mesh_);
    }

private:
    MeshData mesh_;
};

/// Two unit vectors perpendicular to `axis` and to each other, with
/// cross(right, axis) == forward.
void frameAround(const Vec3& axis, Vec3& right, Vec3& forward) {
    const Vec3 reference = std::abs(axis.y) < 0.95f ? kUp : Vec3(1.0f, 0.0f, 0.0f);
    right = glm::normalize(glm::cross(axis, reference));
    forward = glm::cross(right, axis);
}

/// A tube through `path`, `radii` wide at each point, its faces outward.
/// U wraps `uRepeat` times around it; V advances `vPerMeter` per meter.
void addTube(Builder& builder, std::span<const Vec3> path, std::span<const f32> radii, u32 sides, f32 uRepeat,
             f32 vPerMeter) {
    const u32 first = static_cast<u32>(builder.mesh().vertices.size());
    f32 v = 0.0f;
    Vec3 right;
    Vec3 forward;
    for (usize i = 0; i < path.size(); ++i) {
        const Vec3 axis = glm::normalize(i + 1 < path.size() ? path[i + 1] - path[i] : path[i] - path[i - 1]);
        if (i == 0) {
            frameAround(axis, right, forward);
        } else {
            // Carry the previous frame along, so the tube does not twist.
            right = glm::normalize(right - axis * glm::dot(right, axis));
            forward = glm::cross(right, axis);
            v += glm::length(path[i] - path[i - 1]) * vPerMeter;
        }
        for (u32 k = 0; k <= sides; ++k) {
            const f32 angle = 2.0f * kPi * static_cast<f32>(k) / static_cast<f32>(sides);
            const Vec3 out = right * std::cos(angle) + forward * std::sin(angle);
            builder.vertex(path[i] + out * radii[i], out,
                           Vec2(uRepeat * static_cast<f32>(k) / static_cast<f32>(sides), v));
        }
    }
    const u32 ring = sides + 1;
    for (u32 i = 0; i + 1 < path.size(); ++i) {
        for (u32 k = 0; k < sides; ++k) {
            const u32 a = first + i * ring + k;
            const u32 b = a + 1;
            const u32 d = a + ring;
            const u32 c = d + 1;
            builder.triangle(a, d, c);
            builder.triangle(a, c, b);
        }
    }
}

/// One tapered, curved blade from `base`, two-sided. Its normals lean up
/// (like the ground's) so a meadow shades evenly instead of flickering.
void addBlade(Builder& builder, const Vec3& base, const Vec3& side, const Vec3& lean, f32 height, f32 width,
              f32 bend, f32 u0, f32 u1, u32 segments) {
    const auto point = [&](f32 t) { return base + kUp * (t * height) + lean * (t * t * bend * height); };
    std::vector<u32> left;
    std::vector<u32> right;
    for (u32 s = 0; s < segments; ++s) {
        const f32 t = static_cast<f32>(s) / static_cast<f32>(segments);
        const Vec3 center = point(t);
        const Vec3 along = glm::normalize(point(t + 0.01f) - center);
        const Vec3 facing = glm::normalize(glm::cross(side, along));
        const Vec3 normal = facing * 0.35f + kUp * 0.75f;
        const f32 half = width * 0.5f * (1.0f - std::pow(t, 1.6f));
        const f32 v = 1.0f - t;
        left.push_back(builder.vertex(center - side * half, normal, Vec2(u0, v)));
        right.push_back(builder.vertex(center + side * half, normal, Vec2(u1, v)));
    }
    const u32 tip = builder.vertex(point(1.0f), kUp, Vec2((u0 + u1) * 0.5f, 0.0f));
    for (u32 s = 0; s + 1 < segments; ++s) {
        builder.twoSided(left[s], right[s], right[s + 1]);
        builder.twoSided(left[s], right[s + 1], left[s + 1]);
    }
    builder.twoSided(left.back(), right.back(), tip);
}

/// A square card of leaves, two-sided, its normals pointing out of the
/// cluster it belongs to so the crown shades as one soft volume.
void addLeafCard(Builder& builder, Random& random, const Vec3& center, f32 size, const Vec3& clusterCenter,
                 const Vec3& crownCenter) {
    const Vec3 facing = random.onSphere();
    Vec3 u;
    Vec3 v;
    frameAround(facing, u, v);
    const f32 spin = random.range(0.0f, 2.0f * kPi);
    const Vec3 a = u * std::cos(spin) + v * std::sin(spin);
    const Vec3 b = glm::cross(facing, a);
    const f32 half = size * 0.5f;
    const std::array<Vec3, 4> corners = {center - a * half - b * half, center + a * half - b * half,
                                         center + a * half + b * half, center - a * half + b * half};
    const std::array<Vec2, 4> uvs = {Vec2(0.0f, 1.0f), Vec2(1.0f, 1.0f), Vec2(1.0f, 0.0f), Vec2(0.0f, 0.0f)};
    std::array<u32, 4> index{};
    for (u32 i = 0; i < 4; ++i) {
        const Vec3 fromCluster = corners[i] - clusterCenter;
        const Vec3 fromCrown = corners[i] - crownCenter;
        const Vec3 normal = glm::normalize(fromCluster) * 0.6f + glm::normalize(fromCrown) * 0.6f + kUp * 0.35f;
        index[i] = builder.vertex(corners[i], normal, uvs[i]);
    }
    builder.twoSided(index[0], index[1], index[2]);
    builder.twoSided(index[0], index[2], index[3]);
}

}  // namespace

MeshData makeGrassClump(u32 seed, const GrassShape& shape) {
    Random random(seed);
    Builder builder;
    for (u32 i = 0; i < shape.blades; ++i) {
        const f32 r = shape.radius * std::sqrt(random.next());
        const f32 around = random.range(0.0f, 2.0f * kPi);
        const Vec3 base(std::cos(around) * r, -0.03f, std::sin(around) * r);
        const f32 yaw = random.range(0.0f, 2.0f * kPi);
        const Vec3 side(std::cos(yaw), 0.0f, std::sin(yaw));
        // Lean mostly outward from the tuft's middle, a little sideways.
        Vec3 lean = glm::normalize(Vec3(base.x, 0.0f, base.z) + side * random.range(-0.4f, 0.4f) + Vec3(1e-3f, 0, 0));
        // The tallest stand in the middle.
        const f32 middle = 1.0f - 0.35f * (r / std::max(shape.radius, 1e-3f));
        const f32 height = random.range(shape.minHeight, shape.maxHeight) * middle;
        addBlade(builder, base, side, lean, height, random.range(shape.minWidth, shape.maxWidth),
                 shape.bend * random.range(0.5f, 1.3f), 0.0f, 1.0f, 4);
    }
    return builder.finish();
}

MeshData makeFlowerClump(u32 seed) {
    Random random(seed);
    Builder builder;
    const u32 flowers = 3 + random.below(3);
    for (u32 f = 0; f < flowers; ++f) {
        const f32 around = random.range(0.0f, 2.0f * kPi);
        const f32 r = random.range(0.0f, 0.22f);
        const Vec3 base(std::cos(around) * r, -0.02f, std::sin(around) * r);
        const f32 height = random.range(0.22f, 0.5f);
        const f32 yaw = random.range(0.0f, 2.0f * kPi);
        const Vec3 side(std::cos(yaw), 0.0f, std::sin(yaw));
        const Vec3 lean = glm::normalize(Vec3(std::cos(around), 0.0f, std::sin(around)));
        const f32 bend = random.range(0.05f, 0.18f);
        addBlade(builder, base, side, lean, height, 0.014f, bend, 0.22f, 0.28f, 3);
        // A couple of leaves at the foot of the stem.
        for (u32 leaf = 0; leaf < 2; ++leaf) {
            const f32 leafYaw = random.range(0.0f, 2.0f * kPi);
            addBlade(builder, base, Vec3(std::cos(leafYaw), 0.0f, std::sin(leafYaw)),
                     Vec3(-std::sin(leafYaw), 0.0f, std::cos(leafYaw)), height * 0.35f, 0.035f, 0.6f, 0.05f,
                     0.45f, 3);
        }

        // The head: petals around a raised heart, facing up and a little out.
        const Vec3 top = base + kUp * height + lean * (bend * height);
        const u32 petals = 5 + random.below(3);
        const f32 length = random.range(0.035f, 0.06f);
        const f32 tilt = random.range(0.15f, 0.5f);
        const f32 turn = random.range(0.0f, 2.0f * kPi);
        for (u32 p = 0; p < petals; ++p) {
            const f32 angle = turn + 2.0f * kPi * static_cast<f32>(p) / static_cast<f32>(petals);
            const Vec3 out = glm::normalize(Vec3(std::cos(angle), tilt, std::sin(angle)));
            const Vec3 across = glm::normalize(glm::cross(out, kUp)) * (length * 0.32f);
            const Vec3 normal = kUp + out * 0.3f;
            const u32 a = builder.vertex(top, normal, Vec2(0.62f, 0.5f));
            const u32 b = builder.vertex(top + out * (length * 0.5f) + across, normal, Vec2(0.66f, 0.3f));
            const u32 c = builder.vertex(top + out * length, normal, Vec2(0.68f, 0.5f));
            const u32 d = builder.vertex(top + out * (length * 0.5f) - across, normal, Vec2(0.66f, 0.7f));
            builder.twoSided(a, b, c);
            builder.twoSided(a, c, d);
        }
        const f32 heart = length * 0.28f;
        const Vec3 raised = top + kUp * 0.008f;
        std::array<u32, 6> ring{};
        for (u32 i = 0; i < ring.size(); ++i) {
            const f32 angle = 2.0f * kPi * static_cast<f32>(i) / static_cast<f32>(ring.size());
            ring[i] = builder.vertex(raised + Vec3(std::cos(angle) * heart, 0.0f, std::sin(angle) * heart), kUp,
                                     Vec2(0.94f, 0.5f));
        }
        const u32 middle = builder.vertex(raised + kUp * 0.006f, kUp, Vec2(0.95f, 0.5f));
        for (u32 i = 0; i < ring.size(); ++i) {
            builder.twoSided(middle, ring[(i + 1) % ring.size()], ring[i]);
        }
    }
    return builder.finish();
}

TreeMeshes makePine(u32 seed) {
    Random random(seed);
    const f32 height = random.range(9.0f, 15.0f);
    TreeMeshes tree;

    Builder wood;
    {
        std::vector<Vec3> path;
        std::vector<f32> radii;
        const f32 base = 0.18f + height * 0.012f;
        for (u32 i = 0; i <= 6; ++i) {
            const f32 t = static_cast<f32>(i) / 6.0f;
            path.push_back(Vec3(0.0f, t * height * 0.96f - 0.3f, 0.0f));
            // Flared at the foot.
            radii.push_back(base * (1.0f - 0.85f * t) + (i == 0 ? base * 0.5f : 0.0f));
        }
        addTube(wood, path, radii, 8, 2.0f, 0.6f);
    }
    tree.trunk = wood.finish();

    Builder needles;
    const u32 layers = 7 + random.below(3);
    const f32 maxRadius = height * random.range(0.26f, 0.32f);
    const u32 sides = 22;
    for (u32 layer = 0; layer < layers; ++layer) {
        const f32 f = static_cast<f32>(layer) / static_cast<f32>(layers - 1);
        const f32 bottom = height * (0.16f + 0.72f * f);
        const f32 top = std::min(bottom + height * (0.24f - 0.08f * f), height);
        const f32 radius = maxRadius * std::pow(1.0f - f, 0.85f) + 0.35f;
        const f32 droop = radius * 0.22f;
        const f32 turn = random.range(0.0f, 2.0f * kPi);
        // Rings from the top of the skirt to its jagged hem.
        const std::array<f32, 3> ringRadius = {0.08f, radius * 0.62f, radius};
        const std::array<f32, 3> ringHeight = {top, bottom + (top - bottom) * 0.42f, bottom - droop};
        const u32 first = static_cast<u32>(needles.mesh().vertices.size());
        for (u32 ring = 0; ring < 3; ++ring) {
            for (u32 k = 0; k <= sides; ++k) {
                const u32 wrapped = k % sides;
                const f32 angle = turn + 2.0f * kPi * static_cast<f32>(k) / static_cast<f32>(sides);
                f32 r = ringRadius[ring];
                f32 y = ringHeight[ring];
                if (ring == 2) {
                    // Alternate branch tips and gaps, each a little different.
                    const f32 jitter = unitFloat(hash(seed * 31u + layer * 977u + wrapped));
                    r *= (wrapped % 2 == 0 ? 1.1f : 0.82f) * (0.9f + 0.2f * jitter);
                    y += (wrapped % 2 == 0 ? -0.12f : 0.18f) * radius * 0.3f + (jitter - 0.5f) * 0.25f;
                } else if (ring == 1) {
                    r *= 0.92f + 0.16f * unitFloat(hash(seed * 17u + layer * 389u + wrapped));
                }
                const Vec3 out(std::cos(angle), 0.0f, std::sin(angle));
                const Vec3 normal = out * (ring == 0 ? 0.4f : 1.0f) + kUp * 0.7f;
                needles.vertex(out * r + Vec3(0.0f, y, 0.0f), normal,
                               Vec2(3.0f * static_cast<f32>(k) / static_cast<f32>(sides),
                                    static_cast<f32>(ring) * radius * 0.5f));
            }
        }
        const u32 ring = sides + 1;
        for (u32 j = 0; j < 2; ++j) {
            for (u32 k = 0; k < sides; ++k) {
                const u32 a = first + j * ring + k;
                const u32 b = a + 1;
                const u32 d = a + ring;
                const u32 c = d + 1;
                needles.triangle(a, b, c);
                needles.triangle(a, c, d);
            }
        }
    }
    tree.crown = needles.finish();
    return tree;
}

TreeMeshes makeBroadleaf(u32 seed, bool slender) {
    Random random(seed);
    const f32 height = slender ? random.range(10.0f, 14.0f) : random.range(8.0f, 12.0f);
    TreeMeshes tree;
    Builder wood;
    Builder leaves;

    // The trunk wanders a little on its way up.
    const f32 trunkTop = height * (slender ? 0.7f : 0.45f);
    const f32 baseRadius = slender ? 0.16f : 0.26f + height * 0.01f;
    std::vector<Vec3> trunk;
    std::vector<f32> trunkRadii;
    const Vec2 wander(random.range(-1.0f, 1.0f), random.range(-1.0f, 1.0f));
    for (u32 i = 0; i <= 6; ++i) {
        const f32 t = static_cast<f32>(i) / 6.0f;
        trunk.push_back(Vec3(wander.x * t * t * 0.6f, t * trunkTop - 0.3f, wander.y * t * t * 0.6f) +
                        Vec3(std::sin(t * 7.0f + static_cast<f32>(seed)) * 0.08f, 0.0f, 0.0f));
        trunkRadii.push_back(baseRadius * (1.0f - 0.45f * t) * (i == 0 ? 1.35f : 1.0f));
    }
    addTube(wood, trunk, trunkRadii, 9, 2.0f, 0.5f);

    struct Cluster {
        Vec3 center;
        f32 radius;
    };
    std::vector<Cluster> clusters;
    const u32 branches = slender ? 4 : 4 + random.below(3);
    const f32 turn = random.range(0.0f, 2.0f * kPi);
    for (u32 b = 0; b < branches; ++b) {
        const f32 angle = turn + 2.0f * kPi * (static_cast<f32>(b) + random.range(-0.25f, 0.25f)) /
                                     static_cast<f32>(branches);
        const Vec3 out(std::cos(angle), 0.0f, std::sin(angle));
        const f32 startT = random.range(slender ? 0.55f : 0.7f, 1.0f);
        const Vec3 start = trunk[static_cast<usize>(startT * 6.0f)];
        const f32 length = height * (slender ? random.range(0.18f, 0.26f) : random.range(0.3f, 0.4f));
        const f32 rise = slender ? 1.6f : random.range(0.7f, 1.1f);
        const Vec3 direction = glm::normalize(out + kUp * rise);
        const Vec3 mid = start + direction * (length * 0.5f) + kUp * (length * 0.05f);
        const Vec3 end = start + direction * length + kUp * (length * 0.18f);
        const std::array<Vec3, 3> path = {start - direction * 0.1f, mid, end};
        const f32 width = baseRadius * (slender ? 0.35f : 0.5f);
        const std::array<f32, 3> radii = {width, width * 0.6f, width * 0.25f};
        addTube(wood, path, radii, 6, 1.0f, 0.5f);
        clusters.push_back({end + kUp * 0.3f, height * (slender ? 0.15f : 0.2f) * random.range(0.85f, 1.15f)});
    }
    clusters.push_back({trunk.back() + kUp * (height * (slender ? 0.18f : 0.3f)),
                        height * (slender ? 0.17f : 0.22f)});
    tree.trunk = wood.finish();

    Vec3 crownCenter(0.0f);
    for (const Cluster& cluster : clusters) {
        crownCenter += cluster.center;
    }
    crownCenter /= static_cast<f32>(clusters.size());
    const f32 cardSize = height * (slender ? 0.11f : 0.14f);
    for (const Cluster& cluster : clusters) {
        const u32 cards = static_cast<u32>(cluster.radius * cluster.radius * 14.0f) + 12;
        for (u32 i = 0; i < cards; ++i) {
            // Mostly near the surface of the cluster: the inside is never seen.
            const Vec3 direction = random.onSphere();
            const f32 depth = 0.45f + 0.55f * std::sqrt(random.next());
            const Vec3 center = cluster.center + direction * (cluster.radius * depth) * Vec3(1.0f, 0.75f, 1.0f);
            addLeafCard(leaves, random, center, cardSize * random.range(0.8f, 1.2f), cluster.center, crownCenter);
        }
    }
    tree.crown = leaves.finish();
    return tree;
}

MeshData makeBush(u32 seed) {
    Random random(seed);
    Builder leaves;
    const u32 clusters = 2 + random.below(3);
    std::vector<std::pair<Vec3, f32>> blobs;
    for (u32 c = 0; c < clusters; ++c) {
        const f32 radius = random.range(0.55f, 0.9f);
        const Vec3 center(random.range(-0.6f, 0.6f), radius * 0.75f, random.range(-0.6f, 0.6f));
        blobs.emplace_back(center, radius);
    }
    const Vec3 middle(0.0f, 0.6f, 0.0f);
    for (const auto& [center, radius] : blobs) {
        const u32 cards = static_cast<u32>(radius * radius * 40.0f) + 10;
        for (u32 i = 0; i < cards; ++i) {
            const Vec3 at = center + random.onSphere() * (radius * (0.5f + 0.5f * std::sqrt(random.next())));
            addLeafCard(leaves, random, at, random.range(0.5f, 0.75f), center, middle);
        }
    }
    return leaves.finish();
}

MeshData makeRock(u32 seed) {
    // Icosphere: even triangles everywhere, so the noise displaces evenly.
    const f32 t = (1.0f + std::sqrt(5.0f)) * 0.5f;
    std::vector<Vec3> points = {
        {-1, t, 0}, {1, t, 0}, {-1, -t, 0}, {1, -t, 0}, {0, -1, t}, {0, 1, t},
        {0, -1, -t}, {0, 1, -t}, {t, 0, -1}, {t, 0, 1}, {-t, 0, -1}, {-t, 0, 1},
    };
    for (Vec3& point : points) {
        point = glm::normalize(point);
    }
    std::vector<u32> faces = {0, 11, 5, 0, 5,  1,  0,  1,  7, 0, 7,  10, 0, 10, 11, 1, 5, 9, 5, 11,
                              4, 11, 10, 2, 10, 7, 6,  7,  1, 8, 3,  9,  4, 3,  4,  2, 3, 2, 6, 3,
                              6, 8,  3,  8, 9,  4, 9,  5,  2, 4, 11, 6,  2, 10, 8,  6, 7, 9, 8, 1};
    for (u32 level = 0; level < 3; ++level) {
        std::unordered_map<u64, u32> midpoints;
        const auto midpoint = [&](u32 a, u32 b) {
            const u64 key = (static_cast<u64>(std::min(a, b)) << 32) | std::max(a, b);
            if (const auto found = midpoints.find(key); found != midpoints.end()) {
                return found->second;
            }
            points.push_back(glm::normalize(points[a] + points[b]));
            const u32 index = static_cast<u32>(points.size() - 1);
            midpoints.emplace(key, index);
            return index;
        };
        std::vector<u32> finer;
        finer.reserve(faces.size() * 4);
        for (usize f = 0; f < faces.size(); f += 3) {
            const u32 a = faces[f];
            const u32 b = faces[f + 1];
            const u32 c = faces[f + 2];
            const u32 ab = midpoint(a, b);
            const u32 bc = midpoint(b, c);
            const u32 ca = midpoint(c, a);
            finer.insert(finer.end(), {a, ab, ca, b, bc, ab, c, ca, bc, ab, bc, ca});
        }
        faces = std::move(finer);
    }

    Random random(seed);
    const Vec3 stretch(random.range(0.8f, 1.25f), random.range(0.55f, 0.85f), random.range(0.8f, 1.25f));
    const Vec3 offset = random.inBall() * 10.0f;
    for (Vec3& point : points) {
        const f32 large = fbm3(point * 1.2f + offset, seed, 3);
        const f32 small = fbm3(point * 4.0f + offset, seed + 7u, 2);
        Vec3 displaced = point * (1.0f + 0.4f * large + 0.08f * small) * stretch * 0.5f;
        // Sit flat: what is below the ground line is pressed up into it.
        displaced.y = std::max(displaced.y, -0.12f - 0.05f * small);
        point = displaced;
    }

    // Smooth normals from the faces around each vertex.
    std::vector<Vec3> normals(points.size(), Vec3(0.0f));
    for (usize f = 0; f < faces.size(); f += 3) {
        const Vec3 n = glm::cross(points[faces[f + 1]] - points[faces[f]], points[faces[f + 2]] - points[faces[f]]);
        for (usize k = 0; k < 3; ++k) {
            normals[faces[f + k]] += n;
        }
    }
    Builder builder;
    for (usize i = 0; i < points.size(); ++i) {
        const Vec3& p = points[i];
        builder.vertex(p, glm::length(normals[i]) > 1e-6f ? normals[i] : kUp,
                       Vec2(p.x * 0.9f + p.z * 0.5f, p.y * 0.9f - p.z * 0.4f));
    }
    builder.mesh().indices = std::move(faces);
    return builder.finish();
}

MeshData makeLog(f32 length, f32 radius) {
    Builder builder;
    const u32 sides = 12;
    std::vector<Vec3> path;
    std::vector<f32> radii;
    for (u32 i = 0; i <= 4; ++i) {
        const f32 t = static_cast<f32>(i) / 4.0f;
        path.push_back(Vec3((t - 0.5f) * length, 0.0f, 0.0f));
        radii.push_back(radius * (1.0f + 0.06f * std::sin(t * 9.0f)));
    }
    addTube(builder, path, radii, sides, 2.0f, 0.7f);
    // Cut ends, showing rings (the texture's lighter heartwood).
    for (const f32 side : {-1.0f, 1.0f}) {
        const Vec3 axis(side, 0.0f, 0.0f);
        const Vec3 center = axis * (length * 0.5f);
        const u32 middle = builder.vertex(center, axis, Vec2(0.5f, 0.5f));
        std::vector<u32> ring;
        for (u32 k = 0; k < sides; ++k) {
            const f32 angle = 2.0f * kPi * static_cast<f32>(k) / static_cast<f32>(sides);
            const f32 r = radii[side < 0.0f ? 0 : radii.size() - 1];
            ring.push_back(builder.vertex(center + Vec3(0.0f, std::cos(angle) * r, std::sin(angle) * r), axis,
                                          Vec2(0.5f + 0.5f * std::cos(angle), 0.5f + 0.5f * std::sin(angle))));
        }
        for (u32 k = 0; k < sides; ++k) {
            const u32 a = ring[k];
            const u32 b = ring[(k + 1) % sides];
            if (side > 0.0f) {
                builder.triangle(middle, a, b);
            } else {
                builder.triangle(middle, b, a);
            }
        }
    }
    return builder.finish();
}

}  // namespace nature
