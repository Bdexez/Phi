#include "Terrain.hpp"

#include "Noise.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace sanctuary {

using namespace phi;

namespace {

u8 toSrgb8(f32 linear) {
    const f32 c = std::clamp(linear, 0.0f, 1.0f);
    const f32 encoded = c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
    return static_cast<u8>(encoded * 255.0f + 0.5f);
}

u8 toUnorm8(f32 v) {
    return static_cast<u8>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f);
}

}  // namespace

Clearing::Clearing() {
    // Organic post-rain puddle basins on flat clearing ground (away from sloped banks & steps).
    puddles_ = {
        {.center = Vec2(-4.4f, 7.6f), .radiusX = 1.45f, .radiusZ = 0.90f, .angle = 0.35f, .waterY = 0.0f},
        {.center = Vec2(4.9f, 2.4f), .radiusX = 1.30f, .radiusZ = 0.85f, .angle = -0.30f, .waterY = 0.0f},
    };

    // Determine natural puddle water heights from the un-carved base terrain.
    for (PuddleSpec& p : puddles_) {
        p.waterY = 0.0f;
    }
    // Build a temporary pass to read base height at puddle centers before carving basins.
    auto baseHeight = [this](f32 x, f32 z) {
        // Evaluate base without puddles by temporarily clearing waterY check (waterY == 0 skips carve).
        return shapedHeight(x, z);
    };
    for (PuddleSpec& p : puddles_) {
        const f32 h = baseHeight(p.center.x, p.center.y);
        p.waterY = std::max(h - 0.015f, kWaterLevel + 0.12f);
    }

    constexpr u32 kGrid = 257;
    constexpr f32 kWorldSize = 140.0f;
    const f32 half = kWorldSize * 0.5f;
    field_.width = kGrid;
    field_.height = kGrid;
    field_.cellSize = kWorldSize / static_cast<f32>(kGrid - 1);
    field_.heightScale = 1.0f;
    field_.origin = Vec3(-half, 0.0f, -half);
    field_.samples.resize(static_cast<usize>(kGrid) * kGrid);

    for (u32 gz = 0; gz < kGrid; ++gz) {
        const f32 z = static_cast<f32>(gz) * field_.cellSize - half;
        for (u32 gx = 0; gx < kGrid; ++gx) {
            const f32 x = static_cast<f32>(gx) * field_.cellSize - half;
            field_.samples[static_cast<usize>(gz) * kGrid + gx] = shapedHeight(x, z);
        }
    }
}

f32 Clearing::streamCenterX(f32 z) const {
    // Graceful S-curve flowing from upper-left (-14, -28), sweeping right past
    // the front-left of the sanctuary (-2.9, 1.5), and opening toward lower-right.
    const f32 base = -2.6f + 0.36f * z + 2.55f * std::sin(z * 0.135f + 0.35f) + 0.9f * std::cos(z * 0.06f);
    return base;
}

f32 Clearing::streamHalfWidth(f32 z) const {
    // Gently widens into a reflective mirror pool in the foreground (z = 2..8).
    const f32 pool = std::exp(-std::pow((z - 4.6f) / 4.2f, 2.0f)) * 0.85f;
    const f32 ripple = 0.25f * std::sin(z * 0.27f + 1.1f);
    return 1.75f + pool + ripple;
}

Vec2 Clearing::streamFlowDir(f32 z) const {
    constexpr f32 dz = 0.2f;
    const f32 dx = streamCenterX(z + dz) - streamCenterX(z - dz);
    return glm::normalize(Vec2(dx, 2.0f * dz));
}

f32 Clearing::streamSignedDistance(f32 x, f32 z) const {
    // Approximate perpendicular distance to the curved stream channel.
    const f32 cx = streamCenterX(z);
    const Vec2 flow = streamFlowDir(z);
    const f32 cosSlope = std::max(std::abs(flow.y), 0.35f);
    const f32 perpDist = std::abs(x - cx) * cosSlope;
    const f32 bankJitter = (fbm(x * 0.28f, z * 0.28f, 3, 211u) - 0.5f) * 0.55f;
    return perpDist - (streamHalfWidth(z) + bankJitter);
}

f32 Clearing::puddleSignedDist(const PuddleSpec& p, f32 x, f32 z) const {
    const Vec2 d = Vec2(x, z) - p.center;
    const f32 c = std::cos(p.angle);
    const f32 s = std::sin(p.angle);
    const Vec2 local(d.x * c + d.y * s, -d.x * s + d.y * c);
    const f32 nx = local.x / p.radiusX;
    const f32 nz = local.y / p.radiusZ;
    const f32 warp = (fbm(x * 1.15f, z * 1.15f, 3, 401u) - 0.5f) * 0.32f;
    return (std::sqrt(nx * nx + nz * nz) - 1.0f + warp) * std::min(p.radiusX, p.radiusZ);
}

f32 Clearing::shapedHeight(f32 x, f32 z) const {
    // Base gentle forest terrain undulation.
    const f32 macro = (fbm(x * 0.025f, z * 0.025f, 5, 17u) - 0.45f) * 4.5f;
    const f32 micro = (fbm(x * 0.14f, z * 0.14f, 4, 83u) - 0.5f) * 0.42f;
    const f32 ridge = ridged(x * 0.018f, z * 0.018f, 4, 131u) * 5.2f;

    // Clearing bowl: relatively flat, lush glade around (0, 2) rising into wooded hills beyond r=16m.
    const f32 distClearing = glm::length(Vec2(x * 0.92f, (z - 1.5f) * 0.85f));
    const f32 bowl = smoothstep(13.0f, 46.0f, distClearing);

    // Lower saddle along the golden-hour sun corridor (-0.79, -0.61) so the 17 deg sun
    // enters cleanly through the forest gap and bathes the sanctuary archway.
    const Vec2 dir = distClearing > 0.1f ? Vec2(x, z - 1.5f) / distClearing : Vec2(0.0f);
    const f32 sunCorridor = smoothstep(0.55f, 0.96f, glm::dot(dir, glm::normalize(Vec2(-0.78f, -0.62f))));
    const f32 hillHeight = (1.6f + ridge + std::max(macro, 0.0f)) * bowl * (1.0f - 0.55f * sunCorridor);

    f32 h = 0.48f + macro * 0.12f * (1.0f - bowl) + micro * (0.45f + 0.55f * bowl) + hillHeight;

    // Elevated mossy sanctuary knoll at (kSanctuaryX, kSanctuaryZ), flat plateau for steps & arch.
    const f32 distSanc = glm::length(Vec2(x - kSanctuaryX, z - kSanctuaryZ));
    const f32 knoll = 1.0f - smoothstep(4.2f, 10.5f, distSanc);
    const f32 plateauHeight = 0.62f + (fbm(x * 0.35f, z * 0.35f, 2, 307u) - 0.5f) * 0.04f;
    h = glm::mix(h, plateauHeight, knoll * 0.92f);

    // Carve the meandering stream channel smoothly into the clearing floor.
    const f32 sDist = streamSignedDistance(x, z);
    const f32 bankBlend = 1.0f - smoothstep(-0.3f, 2.8f, sDist);
    const f32 bedDepth = -0.46f + (fbm(x * 0.45f, z * 0.45f, 3, 509u) - 0.5f) * 0.16f;
    const f32 inChannel = 1.0f - smoothstep(-1.1f, 0.25f, sDist);
    const f32 bankTarget = glm::mix(kWaterLevel + 0.16f, bedDepth, inChannel);
    h = glm::mix(h, bankTarget, bankBlend);

    // Carve subtle shallow rain-puddle depressions once puddle waterY is initialized.
    for (const PuddleSpec& p : puddles_) {
        if (p.waterY <= 0.0f) {
            continue;
        }
        const f32 pd = puddleSignedDist(p, x, z);
        if (pd < 0.7f) {
            const f32 basin = 1.0f - smoothstep(-0.25f, 0.55f, pd);
            const f32 target = p.waterY - 0.055f * (1.0f - smoothstep(-0.35f, 0.05f, pd));
            h = glm::mix(h, std::min(h, target), basin);
        }
    }
    return h;
}

GroundSample Clearing::sample(f32 x, f32 z) const {
    GroundSample g;
    g.height = height(x, z);
    const Vec3 n = normal(x, z);
    g.slope = 1.0f - std::clamp(n.y, 0.0f, 1.0f);
    g.streamDist = streamSignedDistance(x, z);
    g.underwater = g.height < kWaterLevel + 0.01f;

    const f32 distClearing = glm::length(Vec2(x * 0.92f, (z - 1.5f) * 0.85f));
    g.clearing = 1.0f - smoothstep(10.0f, 24.0f, distClearing);

    // Wetness radiates from the stream waterline, rain puddles, and low damp ground.
    f32 wet = 1.0f - smoothstep(0.0f, 1.85f, g.streamDist);
    wet = std::max(wet, 1.0f - smoothstep(kWaterLevel, kWaterLevel + 0.34f, g.height));
    for (const PuddleSpec& p : puddles_) {
        const f32 pd = puddleSignedDist(p, x, z);
        wet = std::max(wet, 1.0f - smoothstep(-0.05f, 0.95f, pd));
    }
    const f32 rainPatch = smoothstep(0.45f, 0.78f, fbm(x * 0.22f, z * 0.22f, 4, 701u));
    g.wetness = std::clamp(std::max(wet, rainPatch * 0.55f), 0.0f, 1.0f);

    // Pebbles dominate the stream bed and immediate wet gravel shoreline.
    g.pebbles = 1.0f - smoothstep(-0.15f, 1.05f, g.streamDist);
    g.mud = std::clamp((1.0f - smoothstep(0.2f, 2.3f, g.streamDist)) * (1.0f - g.pebbles * 0.6f), 0.0f, 1.0f);

    // Lush emerald moss covers damp banks, sanctuary knoll, and shady bases.
    const f32 mossNoise = fbm(x * 0.32f, z * 0.32f, 4, 809u);
    const f32 nearSanctuary = 1.0f - smoothstep(3.5f, 11.5f, glm::length(Vec2(x - kSanctuaryX, z - kSanctuaryZ)));
    g.moss = std::clamp((mossNoise * 0.75f + g.wetness * 0.35f + nearSanctuary * 0.35f) * (1.0f - g.pebbles * 0.75f),
                        0.0f, 1.0f);

    // Woodland grass covers the clearing & glade meadows outside the stream.
    g.grass = std::clamp((1.0f - g.pebbles) * (1.0f - g.mud * 0.65f) * (1.0f - smoothstep(0.18f, 0.42f, g.slope)),
                         0.0f, 1.0f);

    // Fallen autumn/forest leaves gather in forest floor hollows and damp borders.
    const f32 leafNoise = fbm(x * 0.45f, z * 0.45f, 4, 919u);
    g.leafLitter = std::clamp(smoothstep(0.46f, 0.74f, leafNoise) * (1.0f - g.pebbles) * (0.45f + 0.55f * (1.0f - g.clearing)),
                              0.0f, 1.0f);
    return g;
}

Clearing::SplatMaps Clearing::bakeSplatMaps(u32 size, JobSystem& jobs) const {
    SplatMaps maps;
    const auto alloc = [size](assets::ImageData& img) {
        img.width = size;
        img.height = size;
        img.pixels.resize(static_cast<usize>(size) * size * 4, 255);
    };
    alloc(maps.splat);
    alloc(maps.macro);

    const f32 worldSize = field_.worldWidth();
    const f32 half = worldSize * 0.5f;

    jobs.parallelFor(size, 16, [&](usize beginY, usize endY) {
        for (usize y = beginY; y < endY; ++y) {
            const f32 z = (static_cast<f32>(y) + 0.5f) / static_cast<f32>(size) * worldSize - half;
            for (u32 x = 0; x < size; ++x) {
                const f32 wx = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(size) * worldSize - half;
                const GroundSample g = sample(wx, z);

                const f32 n1 = fbm(wx * 0.16f, z * 0.16f, 4, 1013u);
                const f32 n2 = fbm(wx * 0.55f, z * 0.55f, 3, 1217u);

                // Compute clean splat weights:
                //   R = moss, G = meadow grass, B = river pebbles/rock, (1 - R - G - B) = humus/mud/leaf litter
                const f32 rockSlope = smoothstep(0.22f, 0.48f, g.slope);
                f32 wPebble = std::clamp(std::max(g.pebbles * 0.96f, rockSlope * 0.78f), 0.0f, 1.0f);
                f32 wHumus = std::clamp(g.mud * 0.78f + g.leafLitter * 0.48f + (1.0f - g.clearing) * 0.16f, 0.0f, 1.0f);
                f32 wMoss = std::clamp(g.moss * 0.96f, 0.0f, 1.0f);
                f32 wGrass = std::clamp(g.grass * 0.94f, 0.0f, 1.0f);

                // Pebbles/rock dominate the stream channel & steep slopes; mud/humus edges the bank.
                const f32 nonRock = 1.0f - wPebble;
                wMoss *= nonRock;
                wGrass *= nonRock;
                wHumus *= nonRock;

                const f32 total = wHumus + wMoss + wGrass + wPebble;
                if (total > 1e-4f) {
                    wMoss /= total;
                    wGrass /= total;
                    wPebble /= total;
                }

                // Macro biome color variation centered around 0.5 linear (breaks up far tiling).
                const Vec3 warmLeafShift = glm::mix(Vec3(0.46f, 0.49f, 0.45f), Vec3(0.68f, 0.52f, 0.34f), g.leafLitter * 0.65f);
                const Vec3 macroRgb = glm::mix(warmLeafShift * 0.82f, warmLeafShift * 1.18f, n1 * 0.7f + n2 * 0.3f);
                const f32 macroAo = std::clamp(0.76f + 0.24f * n1 - g.mud * 0.14f, 0.35f, 1.0f);

                const usize idx = (y * size + x) * 4;
                maps.splat.pixels[idx + 0] = toUnorm8(wMoss);
                maps.splat.pixels[idx + 1] = toUnorm8(wGrass);
                maps.splat.pixels[idx + 2] = toUnorm8(wPebble);
                maps.splat.pixels[idx + 3] = toUnorm8(g.wetness);

                maps.macro.pixels[idx + 0] = toSrgb8(macroRgb.r);
                maps.macro.pixels[idx + 1] = toSrgb8(macroRgb.g);
                maps.macro.pixels[idx + 2] = toSrgb8(macroRgb.b);
                maps.macro.pixels[idx + 3] = toUnorm8(macroAo);
            }
        }
    });

    return maps;
}

}  // namespace sanctuary
