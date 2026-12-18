#include "Terrain.hpp"

#include "Noise.hpp"
#include "Textures.hpp"

#include <phi/scene/Spline.hpp>

#include <algorithm>
#include <cmath>

namespace nature {

using namespace phi;

namespace {

constexpr u32 kVertices = 257;  ///< Per side: 256 m at one meter per cell.
constexpr f32 kPathHalfWidth = 0.9f;

f32 distanceToSegment(const Vec2& p, const Vec2& a, const Vec2& b) {
    const Vec2 ab = b - a;
    const f32 t = std::clamp(glm::dot(p - a, ab) / std::max(glm::dot(ab, ab), 1e-6f), 0.0f, 1.0f);
    return glm::length(p - (a + ab * t));
}

}  // namespace

Valley::Valley() {
    field_.width = kVertices;
    field_.height = kVertices;
    field_.cellSize = 1.0f;
    field_.heightScale = 1.0f;
    field_.origin = Vec3(-0.5f * static_cast<f32>(kVertices - 1), 0.0f, -0.5f * static_cast<f32>(kVertices - 1));
    field_.samples.resize(static_cast<usize>(kVertices) * kVertices);

    // A winding path from the clearing down to the shore.
    const Vec2 lake(kLakeX, kLakeZ);
    const Vec2 camp(kClearingX, kClearingZ);
    const f32 toCamp = std::atan2(camp.y - lake.y, camp.x - lake.x);
    const Vec2 shore = lake + Vec2(std::cos(toCamp), std::sin(toCamp)) * (lakeRadius(toCamp) - 1.5f);
    scene::Spline spline;
    for (const Vec2& point : {camp + Vec2(2.5f, -2.0f), camp + Vec2(9.0f, -2.0f), Vec2(0.0f, 2.0f),
                              Vec2(6.0f, -8.0f), shore}) {
        spline.points.push_back(Vec3(point.x, 0.0f, point.y));
    }
    spline.rebuildLengthTable();
    const f32 length = spline.length();
    for (u32 i = 0; i <= 64; ++i) {
        const Vec3 at = spline.sampleAtDistance(length * static_cast<f32>(i) / 64.0f);
        path_.emplace_back(at.x, at.z);
    }
    pathMin_ = pathMax_ = path_.front();
    for (const Vec2& point : path_) {
        pathMin_ = glm::min(pathMin_, point);
        pathMax_ = glm::max(pathMax_, point);
    }

    {
        // The clearing is flattened to the height the hills give it.
        const f32 x = kClearingX;
        const f32 z = kClearingZ;
        f32 base = fbm(x * 0.012f + 3.0f, z * 0.012f, 101u, 5) * 9.0f + 3.0f;
        base += fbm(x * 0.05f, z * 0.05f, 103u, 3) * 1.2f;
        clearingHeight_ = lakeHeight(x, z, base);
    }
    for (u32 z = 0; z < kVertices; ++z) {
        for (u32 x = 0; x < kVertices; ++x) {
            const f32 wx = field_.origin.x + static_cast<f32>(x);
            const f32 wz = field_.origin.z + static_cast<f32>(z);
            field_.samples[static_cast<usize>(z) * kVertices + x] = shapedHeight(wx, wz);
        }
    }
}

f32 Valley::lakeRadius(f32 angle) const {
    return 16.0f + 5.0f * fbm(std::cos(angle) * 1.3f + 10.0f, std::sin(angle) * 1.3f + 10.0f, 301u, 3);
}

f32 Valley::lakeHeight(f32 x, f32 z, f32 base) const {
    const Vec2 offset = Vec2(x, z) - Vec2(kLakeX, kLakeZ);
    const f32 distance = glm::length(offset);
    const f32 radius = lakeRadius(std::atan2(offset.y, offset.x));
    // A gentle shore sloping down to a flat bed.
    const f32 shore = std::max(kWaterLevel + 0.22f * (distance - radius), kWaterLevel - 3.2f);
    return std::lerp(base, shore, smoothstep(radius + 16.0f, radius + 3.0f, distance));
}

f32 Valley::shapedHeight(f32 x, f32 z) const {
    // Rolling hills...
    f32 h = fbm(x * 0.012f + 3.0f, z * 0.012f, 101u, 5) * 9.0f + 3.0f;
    h += fbm(x * 0.05f, z * 0.05f, 103u, 3) * 1.2f;
    // ...ringed by ridged mountains.
    const f32 r = std::sqrt(x * x + z * z);
    const f32 mountain = smoothstep(58.0f, 120.0f, r);
    const f32 ridge = 1.0f - std::abs(fbm(x * 0.018f, z * 0.018f, 107u, 5));
    h += std::pow(mountain, 1.5f) * (10.0f + 38.0f * ridge * ridge);
    h = lakeHeight(x, z, h);
    // The clearing, flat around the fire.
    const f32 toCamp = glm::length(Vec2(x - kClearingX, z - kClearingZ));
    h = std::lerp(h, clearingHeight_, smoothstep(17.0f, 7.0f, toCamp));
    // The path wears a shallow rut.
    h -= 0.12f * smoothstep(kPathHalfWidth + 0.6f, kPathHalfWidth * 0.3f, pathDistance(x, z));
    return h;
}

f32 Valley::pathDistance(f32 x, f32 z) const {
    constexpr f32 kMargin = 4.0f;
    if (x < pathMin_.x - kMargin || x > pathMax_.x + kMargin || z < pathMin_.y - kMargin ||
        z > pathMax_.y + kMargin) {
        return kMargin;
    }
    f32 nearest = kMargin;
    const Vec2 p(x, z);
    for (usize i = 0; i + 1 < path_.size(); ++i) {
        nearest = std::min(nearest, distanceToSegment(p, path_[i], path_[i + 1]));
    }
    return nearest;
}

Ground Valley::ground(f32 x, f32 z) const {
    Ground g;
    g.height = height(x, z);
    g.slope = 1.0f - normal(x, z).y;
    const f32 h = g.height;
    const f32 wobble = fbm(x * 0.15f, z * 0.15f, 401u, 3);

    g.underwater = h < kWaterLevel - 0.05f;
    g.rock = std::max(smoothstep(0.2f, 0.36f, g.slope + wobble * 0.05f), smoothstep(20.0f, 30.0f, h + wobble * 4.0f));
    g.snow = smoothstep(33.0f, 38.0f, h + wobble * 4.0f) * (1.0f - smoothstep(0.45f, 0.65f, g.slope));
    g.sand = smoothstep(kWaterLevel + 1.0f + wobble * 0.3f, kWaterLevel + 0.35f, h);
    g.path = smoothstep(kPathHalfWidth + 0.25f, kPathHalfWidth - 0.35f, pathDistance(x, z) + wobble * 0.35f);
    const f32 toCamp = glm::length(Vec2(x - kClearingX, z - kClearingZ));
    g.dirt = std::max(smoothstep(4.5f, 2.2f, toCamp + wobble * 1.2f),
                      0.45f * smoothstep(0.45f, 0.65f, fbm(x * 0.05f, z * 0.05f, 403u, 3)));
    g.grass = (1.0f - g.rock) * (1.0f - g.snow) * (1.0f - g.sand) * (1.0f - g.path) * (1.0f - g.dirt) *
              (g.underwater ? 0.0f : 1.0f);
    // Woods in patches, thicker toward the mountains, never on the meadow
    // around the clearing.
    const f32 r = std::sqrt(x * x + z * z);
    const f32 woods = fbm(x * 0.022f + 7.0f, z * 0.022f, 405u, 3) + 0.25f * smoothstep(45.0f, 80.0f, r);
    g.forest = smoothstep(-0.02f, 0.22f, woods) * smoothstep(16.0f, 24.0f, toCamp);
    // Greener near the water.
    const f32 green = fbm(x * 0.03f, z * 0.03f, 407u, 3) + 0.3f * smoothstep(6.0f, 1.0f, h - kWaterLevel);
    g.lush = smoothstep(-0.3f, 0.3f, green);
    return g;
}

phi::assets::ImageData Valley::bakeAlbedo(u32 size, JobSystem& jobs) const {
    assets::ImageData image;
    image.width = size;
    image.height = size;
    image.pixels.resize(static_cast<usize>(size) * size * 4);
    const f32 span = field_.worldWidth();
    jobs.parallelFor(size, 16, [&](usize begin, usize end) {
        for (usize row = begin; row < end; ++row) {
            const f32 z = field_.origin.z + (static_cast<f32>(row) + 0.5f) / static_cast<f32>(size) * span;
            for (u32 column = 0; column < size; ++column) {
                const f32 x = field_.origin.x + (static_cast<f32>(column) + 0.5f) / static_cast<f32>(size) * span;
                const Ground g = ground(x, z);
                const f32 fine = valueNoise(x * 2.3f, z * 2.3f, 501u) * 0.5f + 0.5f;
                const f32 mottled = fbm(x * 0.4f, z * 0.4f, 503u, 3) * 0.5f + 0.5f;

                const Vec3 lushGrass(0.055f, 0.12f, 0.02f);
                const Vec3 dryGrass(0.13f, 0.14f, 0.045f);
                const Vec3 litter(0.06f, 0.05f, 0.025f);  // needles and leaves under the trees
                Vec3 grass = glm::mix(dryGrass, lushGrass, std::clamp(g.lush + (mottled - 0.5f) * 0.5f, 0.0f, 1.0f));
                grass = glm::mix(grass, litter, g.forest * 0.55f);
                const Vec3 dirt(0.11f, 0.075f, 0.045f);
                const Vec3 trail(0.16f, 0.115f, 0.07f);
                const Vec3 sandWet(0.16f, 0.13f, 0.09f);
                const Vec3 sandDry(0.34f, 0.29f, 0.2f);
                const Vec3 mud(0.05f, 0.05f, 0.035f);
                const Vec3 rock = glm::mix(Vec3(0.1f, 0.095f, 0.09f), Vec3(0.26f, 0.25f, 0.23f), mottled);
                const Vec3 snow(0.75f, 0.78f, 0.82f);

                Vec3 color = grass;
                color = glm::mix(color, dirt, g.dirt);
                color = glm::mix(color, trail, g.path);
                const f32 dry = smoothstep(kWaterLevel + 0.1f, kWaterLevel + 0.8f, g.height);
                const Vec3 sand = glm::mix(sandWet, sandDry, dry);
                color = glm::mix(color, g.underwater ? mud : sand, g.underwater ? 1.0f : g.sand);
                color = glm::mix(color, rock, g.rock);
                color = glm::mix(color, snow, g.snow);
                color *= 0.8f + 0.4f * fine;

                u8* pixel = &image.pixels[(row * size + column) * 4];
                pixel[0] = toSrgb(color.r);
                pixel[1] = toSrgb(color.g);
                pixel[2] = toSrgb(color.b);
                pixel[3] = 255;
            }
        }
    });
    return image;
}

phi::assets::ImageData Valley::bakeNormals(u32 size, JobSystem& jobs) const {
    std::vector<f32> heights(static_cast<usize>(size) * size);
    const f32 span = field_.worldWidth();
    jobs.parallelFor(size, 32, [&](usize begin, usize end) {
        for (usize row = begin; row < end; ++row) {
            const f32 z = field_.origin.z + (static_cast<f32>(row) + 0.5f) / static_cast<f32>(size) * span;
            for (u32 column = 0; column < size; ++column) {
                const f32 x = field_.origin.x + (static_cast<f32>(column) + 0.5f) / static_cast<f32>(size) * span;
                // Pebbles and clods, and the rock's cracks.
                const f32 rocky = smoothstep(0.2f, 0.36f, 1.0f - normal(x, z).y);
                heights[row * size + column] = fbm(x * 1.5f, z * 1.5f, 601u, 3) * (0.5f + rocky) +
                                               (1.0f - std::abs(fbm(x * 0.3f, z * 0.3f, 603u, 3))) * rocky;
            }
        }
    });
    return assets::makeNormalMap(heights, size, size, 1.5f);
}

}  // namespace nature
