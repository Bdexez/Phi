#include "Textures.hpp"

#include "Noise.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <vector>

namespace sanctuary {

using namespace phi;

namespace {

// 4096-entry linear->sRGB LUT: exact to 8-bit sRGB and ~15x faster than std::pow per pixel.
const std::array<u8, 4096>& srgbLut() {
    static const std::array<u8, 4096> lut = [] {
        std::array<u8, 4096> table{};
        for (usize i = 0; i < table.size(); ++i) {
            const f32 c = static_cast<f32>(i) / 4095.0f;
            const f32 encoded = c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
            table[i] = static_cast<u8>(std::clamp(encoded, 0.0f, 1.0f) * 255.0f + 0.5f);
        }
        return table;
    }();
    return lut;
}

inline u8 toSrgb(f32 linear) {
    const f32 c = std::clamp(linear, 0.0f, 1.0f);
    return srgbLut()[static_cast<usize>(c * 4095.0f + 0.5f)];
}

inline u8 toUnorm(f32 v) {
    return static_cast<u8>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f);
}

/// Seamless tileable 3x3 Sobel tangent-space normal map (OpenGL +Y up convention).
ImageData makeSobelNormalMap(const std::vector<f32>& heights, u32 width, u32 height, f32 strength,
                             JobSystem& jobs) {
    ImageData out;
    out.width = width;
    out.height = height;
    out.pixels.resize(static_cast<usize>(width) * height * 4, 255);

    const auto at = [&](u32 x, u32 y) -> f32 { return heights[static_cast<usize>(y) * width + x]; };
    jobs.parallelFor(height, 16, [&](usize beginY, usize endY) {
        for (usize y = beginY; y < endY; ++y) {
            const u32 ym = static_cast<u32>(y == 0 ? height - 1 : y - 1);
            const u32 yc = static_cast<u32>(y);
            const u32 yp = static_cast<u32>(y + 1 == height ? 0 : y + 1);
            for (u32 x = 0; x < width; ++x) {
                const u32 xm = x == 0 ? width - 1 : x - 1;
                const u32 xp = x + 1 == width ? 0 : x + 1;

                const f32 tl = at(xm, ym);
                const f32 t = at(x, ym);
                const f32 tr = at(xp, ym);
                const f32 l = at(xm, yc);
                const f32 r = at(xp, yc);
                const f32 bl = at(xm, yp);
                const f32 b = at(x, yp);
                const f32 br = at(xp, yp);

                // 3x3 Sobel gradient (normalized by 8).
                const f32 dx = ((tr + 2.0f * r + br) - (tl + 2.0f * l + bl)) * (0.125f * strength);
                // Image Y goes top->down while OpenGL normal +Y points up.
                const f32 dy = ((tl + 2.0f * t + tr) - (bl + 2.0f * b + br)) * (0.125f * strength);
                const Vec3 n = glm::normalize(Vec3(-dx, -dy, 1.0f));

                const usize idx = (static_cast<usize>(y) * width + x) * 4;
                out.pixels[idx + 0] = toUnorm(n.x * 0.5f + 0.5f);
                out.pixels[idx + 1] = toUnorm(n.y * 0.5f + 0.5f);
                out.pixels[idx + 2] = toUnorm(n.z * 0.5f + 0.5f);
                out.pixels[idx + 3] = 255;
            }
        }
    });
    return out;
}

/// Writes seamless 3x3 Sobel normal XY into RG channels of an existing packed detail image.
void writeSobelNormalsIntoRG(const std::vector<f32>& heights, u32 size, f32 strength, ImageData& detail,
                             JobSystem& jobs) {
    const auto at = [&](u32 x, u32 y) -> f32 { return heights[static_cast<usize>(y) * size + x]; };
    jobs.parallelFor(size, 16, [&](usize beginY, usize endY) {
        for (usize y = beginY; y < endY; ++y) {
            const u32 ym = static_cast<u32>(y == 0 ? size - 1 : y - 1);
            const u32 yc = static_cast<u32>(y);
            const u32 yp = static_cast<u32>(y + 1 == size ? 0 : y + 1);
            for (u32 x = 0; x < size; ++x) {
                const u32 xm = x == 0 ? size - 1 : x - 1;
                const u32 xp = x + 1 == size ? 0 : x + 1;

                const f32 tl = at(xm, ym);
                const f32 t = at(x, ym);
                const f32 tr = at(xp, ym);
                const f32 l = at(xm, yc);
                const f32 r = at(xp, yc);
                const f32 bl = at(xm, yp);
                const f32 b = at(x, yp);
                const f32 br = at(xp, yp);

                const f32 dx = ((tr + 2.0f * r + br) - (tl + 2.0f * l + bl)) * (0.125f * strength);
                const f32 dy = ((tl + 2.0f * t + tr) - (bl + 2.0f * b + br)) * (0.125f * strength);
                const Vec3 n = glm::normalize(Vec3(-dx, -dy, 1.0f));

                const usize idx = (static_cast<usize>(y) * size + x) * 4;
                detail.pixels[idx + 0] = toUnorm(n.x * 0.5f + 0.5f);
                detail.pixels[idx + 1] = toUnorm(n.y * 0.5f + 0.5f);
            }
        }
    });
}

/// Fast high-frequency tileable micro-grain (returns [0, 1]).
inline f32 tileGrain(f32 u, f32 v, i32 period, u32 seed) {
    const f32 px = u * static_cast<f32>(period);
    const f32 py = v * static_cast<f32>(period);
    const i32 ix = static_cast<i32>(std::floor(px));
    const i32 iy = static_cast<i32>(std::floor(py));
    const f32 fx = px - static_cast<f32>(ix);
    const f32 fy = py - static_cast<f32>(iy);
    const f32 ux = fx * fx * (3.0f - 2.0f * fx);
    const f32 uy = fy * fy * (3.0f - 2.0f * fy);
    const auto wrap = [period](i32 c) {
        const i32 r = c % period;
        return r < 0 ? r + period : r;
    };
    const i32 x0 = wrap(ix);
    const i32 y0 = wrap(iy);
    const i32 x1 = wrap(ix + 1);
    const i32 y1 = wrap(iy + 1);
    const f32 a = hash2(x0, y0, seed);
    const f32 b = hash2(x1, y0, seed);
    const f32 c = hash2(x0, y1, seed);
    const f32 d = hash2(x1, y1, seed);
    return glm::mix(glm::mix(a, b, ux), glm::mix(c, d, ux), uy);
}

class Canvas {
public:
    Canvas(u32 w, u32 h) {
        img_.width = w;
        img_.height = h;
        img_.pixels.resize(static_cast<usize>(w) * h * 4, 0);
    }
    void set(u32 x, u32 y, const Vec3& linearColor, f32 alpha = 1.0f) {
        u8* p = &img_.pixels[(static_cast<usize>(y) * img_.width + x) * 4];
        p[0] = toSrgb(linearColor.r);
        p[1] = toSrgb(linearColor.g);
        p[2] = toSrgb(linearColor.b);
        p[3] = toUnorm(alpha);
    }
    void blend(u32 x, u32 y, const Vec3& linearColor, f32 alpha) {
        if (alpha <= 0.001f) {
            return;
        }
        if (alpha >= 0.995f) {
            set(x, y, linearColor, 1.0f);
            return;
        }
        u8* p = &img_.pixels[(static_cast<usize>(y) * img_.width + x) * 4];
        const f32 dstA = static_cast<f32>(p[3]) / 255.0f;
        const f32 outA = alpha + dstA * (1.0f - alpha);
        // Keep sharp crisp color without dark halo fringes around transparent background.
        if (dstA < 0.05f) {
            p[0] = toSrgb(linearColor.r);
            p[1] = toSrgb(linearColor.g);
            p[2] = toSrgb(linearColor.b);
            p[3] = toUnorm(alpha);
        } else {
            p[0] = static_cast<u8>(glm::mix(static_cast<f32>(p[0]), static_cast<f32>(toSrgb(linearColor.r)), alpha));
            p[1] = static_cast<u8>(glm::mix(static_cast<f32>(p[1]), static_cast<f32>(toSrgb(linearColor.g)), alpha));
            p[2] = static_cast<u8>(glm::mix(static_cast<f32>(p[2]), static_cast<f32>(toSrgb(linearColor.b)), alpha));
            p[3] = toUnorm(outA);
        }
    }
    [[nodiscard]] ImageData take() { return std::move(img_); }

private:
    ImageData img_;
};

}  // namespace

TerrainDetailLayer makeTerrainDetailLayer(TerrainLayerKind kind, u32 size, u32 seed, JobSystem& jobs) {
    TerrainDetailLayer out;
    out.albedo.width = size;
    out.albedo.height = size;
    out.albedo.pixels.resize(static_cast<usize>(size) * size * 4, 255);
    out.detail.width = size;
    out.detail.height = size;
    out.detail.pixels.resize(static_cast<usize>(size) * size * 4, 255);

    std::vector<f32> heights(static_cast<usize>(size) * size, 0.5f);
    f32 normalStrength = 9.0f;

    switch (kind) {
        case TerrainLayerKind::ForestHumus: {
            normalStrength = 9.5f;
            jobs.parallelFor(size, 16, [&](usize beginY, usize endY) {
                for (usize y = beginY; y < endY; ++y) {
                    const f32 v = static_cast<f32>(y) / static_cast<f32>(size);
                    for (u32 x = 0; x < size; ++x) {
                        const f32 u = static_cast<f32>(x) / static_cast<f32>(size);

                        // Clumpy damp woodland soil + fine sand/humus granules + crushed leaf flecks.
                        const VoronoiSample clods = tileVoronoi(u, v, 14, seed + 11u);
                        const VoronoiSample grit = tileVoronoi(u, v, 42, seed + 37u);
                        const f32 macro = tileFbm(u, v, 6, 4, seed + 53u);
                        const f32 micro = tileGrain(u, v, 128, seed + 97u);
                        const f32 speck = tileGrain(u, v, 256, seed + 149u);

                        // Crisp soil clod relief + embedded pebbles & organic leaf bits.
                        const f32 clodProfile = smoothstep(0.02f, 0.24f, clods.edge);
                        const f32 gritProfile = smoothstep(0.03f, 0.28f, grit.edge);
                        const f32 leafBit = smoothstep(0.76f, 0.88f, tileFbm(u, v, 18, 3, seed + 211u));
                        const f32 twigBit = smoothstep(0.84f, 0.93f, tileGrain(u * 0.4f + v * 0.9f, v * 0.3f - u * 0.8f, 64, seed + 277u));

                        Vec3 col = glm::mix(Vec3(0.024f, 0.017f, 0.011f), Vec3(0.068f, 0.048f, 0.028f),
                                            macro * 0.55f + clodProfile * 0.25f + micro * 0.20f);
                        // Fine mineral sand grains + dark organic mulch pockets.
                        col = glm::mix(col, Vec3(0.110f, 0.092f, 0.070f), smoothstep(0.78f, 0.94f, speck) * 0.35f);
                        // Scattered crushed amber/brown forest leaves pressed into the damp soil.
                        const Vec3 leafTint = glm::mix(Vec3(0.115f, 0.048f, 0.015f), Vec3(0.185f, 0.088f, 0.022f), micro);
                        col = glm::mix(col, leafTint, leafBit * 0.65f);
                        col = glm::mix(col, Vec3(0.095f, 0.072f, 0.045f), twigBit * 0.55f);

                        const f32 h = std::clamp(0.20f + 0.38f * clodProfile + 0.22f * gritProfile +
                                                     0.12f * micro + 0.08f * leafBit + 0.08f * twigBit,
                                                 0.0f, 1.0f);
                        const f32 ao = std::clamp(0.45f + 0.55f * (clodProfile * 0.65f + gritProfile * 0.35f), 0.28f, 1.0f);
                        const f32 rough = std::clamp(0.84f - 0.16f * leafBit + 0.12f * (1.0f - micro), 0.52f, 0.95f);

                        const usize idx = (y * size + x) * 4;
                        out.albedo.pixels[idx + 0] = toSrgb(col.r);
                        out.albedo.pixels[idx + 1] = toSrgb(col.g);
                        out.albedo.pixels[idx + 2] = toSrgb(col.b);
                        out.albedo.pixels[idx + 3] = toUnorm(ao);
                        out.detail.pixels[idx + 2] = toUnorm(rough);
                        out.detail.pixels[idx + 3] = toUnorm(h);
                        heights[y * size + x] = h;
                    }
                }
            });
            break;
        }
        case TerrainLayerKind::WoodlandMoss: {
            normalStrength = 10.5f;
            jobs.parallelFor(size, 16, [&](usize beginY, usize endY) {
                for (usize y = beginY; y < endY; ++y) {
                    const f32 v = static_cast<f32>(y) / static_cast<f32>(size);
                    for (u32 x = 0; x < size; ++x) {
                        const f32 u = static_cast<f32>(x) / static_cast<f32>(size);

                        // Cushion-like Voronoi moss mounds + crisp star-moss micro-tufts!
                        const f32 wx = (tileFbm(u, v, 5, 3, seed + 7u) - 0.5f) * 0.06f;
                        const f32 wy = (tileFbm(u, v, 5, 3, seed + 23u) - 0.5f) * 0.06f;
                        const VoronoiSample cushions = tileVoronoi(u + wx, v + wy, 10, seed + 41u);
                        const VoronoiSample tufts = tileVoronoi(u, v, 36, seed + 67u);
                        const f32 macro = tileFbm(u, v, 8, 4, seed + 89u);
                        const f32 fuzz = tileGrain(u, v, 160, seed + 131u);
                        const f32 microTip = tileGrain(u, v, 320, seed + 179u);

                        const f32 mound = smoothstep(0.0f, 0.30f, cushions.edge);
                        const f32 rosette = std::clamp(1.0f - tufts.f1 * 1.45f, 0.0f, 1.0f);
                        const f32 tipMask = smoothstep(0.35f, 0.90f, rosette * 0.65f + fuzz * 0.35f);

                        // Rich dark damp velvet base -> lush sunlit chartreuse-emerald fuzzy tips.
                        const Vec3 deepMoss(0.012f, 0.042f, 0.008f);
                        const Vec3 midMoss(0.036f, 0.098f, 0.015f);
                        const Vec3 brightTip(0.095f, 0.165f, 0.024f);
                        Vec3 col = glm::mix(deepMoss, midMoss, mound * 0.65f + macro * 0.35f);
                        col = glm::mix(col, brightTip, tipMask * (0.55f + 0.45f * microTip));
                        // Tiny dark humus specks peeking between moss cushions.
                        const f32 gap = 1.0f - smoothstep(0.0f, 0.08f, cushions.edge);
                        col = glm::mix(col, Vec3(0.022f, 0.018f, 0.011f), gap * 0.72f);

                        const f32 h = std::clamp(0.18f + 0.42f * mound + 0.24f * rosette + 0.16f * fuzz, 0.0f, 1.0f);
                        const f32 ao = std::clamp(0.36f + 0.64f * mound * (0.65f + 0.35f * rosette), 0.22f, 1.0f);
                        const f32 rough = std::clamp(0.86f - 0.10f * microTip, 0.70f, 0.95f);

                        const usize idx = (y * size + x) * 4;
                        out.albedo.pixels[idx + 0] = toSrgb(col.r);
                        out.albedo.pixels[idx + 1] = toSrgb(col.g);
                        out.albedo.pixels[idx + 2] = toSrgb(col.b);
                        out.albedo.pixels[idx + 3] = toUnorm(ao);
                        out.detail.pixels[idx + 2] = toUnorm(rough);
                        out.detail.pixels[idx + 3] = toUnorm(h);
                        heights[y * size + x] = h;
                    }
                }
            });
            break;
        }
        case TerrainLayerKind::MeadowTurf: {
            normalStrength = 8.5f;
            jobs.parallelFor(size, 16, [&](usize beginY, usize endY) {
                for (usize y = beginY; y < endY; ++y) {
                    const f32 v = static_cast<f32>(y) / static_cast<f32>(size);
                    for (u32 x = 0; x < size; ++x) {
                        const f32 u = static_cast<f32>(x) / static_cast<f32>(size);

                        // Multi-directional crisp matted grass blades + clover patches over dark soil.
                        const f32 b1 = tileGrain(u * 0.25f + v * 0.95f, v * 0.25f - u * 0.95f, 96, seed + 13u);
                        const f32 b2 = tileGrain(u * 0.85f - v * 0.45f, v * 0.85f + u * 0.45f, 112, seed + 47u);
                        const f32 b3 = tileGrain(u * 0.55f + v * 0.55f, u * 0.55f - v * 0.55f, 180, seed + 83u);
                        const f32 blades = std::max({smoothstep(0.42f, 0.86f, b1),
                                                     smoothstep(0.45f, 0.88f, b2) * 0.92f,
                                                     smoothstep(0.50f, 0.92f, b3) * 0.85f});
                        const f32 patch = tileFbm(u, v, 7, 4, seed + 127u);
                        const f32 dryStraw = smoothstep(0.76f, 0.92f, tileGrain(u * 0.9f, v * 0.2f, 96, seed + 193u));

                        const Vec3 soil(0.025f, 0.022f, 0.014f);
                        const Vec3 darkGrass(0.024f, 0.068f, 0.014f);
                        const Vec3 lushGrass(0.088f, 0.155f, 0.026f);
                        const Vec3 straw(0.165f, 0.135f, 0.048f);

                        Vec3 grassCol = glm::mix(darkGrass, lushGrass, std::clamp(patch * 0.65f + b3 * 0.45f, 0.0f, 1.0f));
                        grassCol = glm::mix(grassCol, straw, dryStraw * 0.35f);
                        const Vec3 col = glm::mix(soil, grassCol, smoothstep(0.10f, 0.72f, blades));

                        const f32 h = std::clamp(0.18f + 0.56f * blades + 0.18f * patch + 0.08f * b3, 0.0f, 1.0f);
                        const f32 ao = std::clamp(0.42f + 0.58f * smoothstep(0.05f, 0.75f, blades), 0.28f, 1.0f);
                        const f32 rough = std::clamp(0.76f - 0.14f * blades + 0.08f * dryStraw, 0.52f, 0.92f);

                        const usize idx = (y * size + x) * 4;
                        out.albedo.pixels[idx + 0] = toSrgb(col.r);
                        out.albedo.pixels[idx + 1] = toSrgb(col.g);
                        out.albedo.pixels[idx + 2] = toSrgb(col.b);
                        out.albedo.pixels[idx + 3] = toUnorm(ao);
                        out.detail.pixels[idx + 2] = toUnorm(rough);
                        out.detail.pixels[idx + 3] = toUnorm(h);
                        heights[y * size + x] = h;
                    }
                }
            });
            break;
        }
        case TerrainLayerKind::RiverPebbles: {
            normalStrength = 13.5f;
            jobs.parallelFor(size, 16, [&](usize beginY, usize endY) {
                for (usize y = beginY; y < endY; ++y) {
                    const f32 v = static_cast<f32>(y) / static_cast<f32>(size);
                    for (u32 x = 0; x < size; ++x) {
                        const f32 u = static_cast<f32>(x) / static_cast<f32>(size);

                        // Two-scale smooth rounded river cobbles & interstitial gravel!
                        const f32 wx = (tileFbm(u, v, 8, 3, seed + 17u) - 0.5f) * 0.025f;
                        const f32 wy = (tileFbm(u, v, 8, 3, seed + 31u) - 0.5f) * 0.025f;
                        const VoronoiSample bigStone = tileVoronoi(u + wx, v + wy, 12, seed + 59u);
                        const VoronoiSample gravel = tileVoronoi(u, v, 32, seed + 107u);
                        const f32 mineral = tileGrain(u, v, 144, seed + 163u);
                        const f32 microGrit = tileGrain(u, v, 288, seed + 229u);

                        // Domed smooth river stone profile: sharp rounded shoulder into dark sand crevice.
                        const f32 bigMask = smoothstep(0.035f, 0.16f, bigStone.edge);
                        const f32 bigDome = std::sqrt(std::clamp(1.0f - bigStone.f1 * bigStone.f1 * 1.65f, 0.0f, 1.0f)) * bigMask;
                        const f32 gravMask = smoothstep(0.03f, 0.18f, gravel.edge);
                        const f32 gravDome = std::sqrt(std::clamp(1.0f - gravel.f1 * gravel.f1 * 1.8f, 0.0f, 1.0f)) * gravMask;

                        // Pick dominant stone at this texel (large cobble or smaller gravel filling gaps).
                        const bool useBig = bigDome >= gravDome * 0.72f;
                        const f32 stoneH = useBig ? bigDome : gravDome * 0.68f;
                        const f32 stoneId = useBig ? bigStone.cellId : gravel.cellId;
                        const f32 stoneEdge = useBig ? bigMask : gravMask;

                        // Natural river-stone palette: cool slate, warm granite, ochre quartz, dark basalt.
                        Vec3 stoneCol;
                        if (stoneId < 0.25f) {
                            stoneCol = Vec3(0.052f, 0.054f, 0.058f);  // wet slate
                        } else if (stoneId < 0.55f) {
                            stoneCol = Vec3(0.115f, 0.106f, 0.092f);  // limestone cobble
                        } else if (stoneId < 0.80f) {
                            stoneCol = Vec3(0.135f, 0.104f, 0.072f);  // warm ochre sandstone
                        } else {
                            stoneCol = Vec3(0.038f, 0.036f, 0.034f);  // dark river basalt
                        }
                        stoneCol *= (0.78f + 0.42f * mineral + 0.14f * (microGrit - 0.5f));
                        // Fine mineral veins / quartz speckles on stones.
                        stoneCol = glm::mix(stoneCol, Vec3(0.22f, 0.21f, 0.19f), smoothstep(0.86f, 0.96f, mineral) * 0.35f);

                        // Dark damp river sand & silt in crevices between pebbles.
                        const Vec3 sandCol = Vec3(0.026f, 0.023f, 0.018f) * (0.8f + 0.4f * microGrit);
                        const Vec3 col = glm::mix(sandCol, stoneCol, stoneEdge);

                        const f32 h = std::clamp(0.08f + stoneH * 0.86f + microGrit * 0.06f, 0.0f, 1.0f);
                        const f32 ao = std::clamp(0.24f + 0.76f * smoothstep(0.02f, 0.38f, stoneH), 0.18f, 1.0f);
                        // Water-worn stones are smoother on top, gritty sand rougher in crevices.
                        const f32 rough = std::clamp(glm::mix(0.82f, 0.26f + 0.18f * mineral, stoneEdge), 0.18f, 0.92f);

                        const usize idx = (y * size + x) * 4;
                        out.albedo.pixels[idx + 0] = toSrgb(col.r);
                        out.albedo.pixels[idx + 1] = toSrgb(col.g);
                        out.albedo.pixels[idx + 2] = toSrgb(col.b);
                        out.albedo.pixels[idx + 3] = toUnorm(ao);
                        out.detail.pixels[idx + 2] = toUnorm(rough);
                        out.detail.pixels[idx + 3] = toUnorm(h);
                        heights[y * size + x] = h;
                    }
                }
            });
            break;
        }
    }

    writeSobelNormalsIntoRG(heights, size, normalStrength, out.detail, jobs);
    return out;
}

PbrTextureSet makeStonePbr(u32 size, u32 seed, f32 mossAmount, f32 wetness, JobSystem& jobs, bool ashlarJoints) {
    PbrTextureSet out;
    const auto alloc = [size](ImageData& img) {
        img.width = size;
        img.height = size;
        img.pixels.resize(static_cast<usize>(size) * size * 4, 255);
    };
    alloc(out.albedo);
    alloc(out.metallicRoughness);
    alloc(out.occlusion);
    std::vector<f32> heights(static_cast<usize>(size) * size, 0.5f);

    jobs.parallelFor(size, 16, [&](usize beginY, usize endY) {
        for (usize y = beginY; y < endY; ++y) {
            const f32 v = static_cast<f32>(y) / static_cast<f32>(size);
            for (u32 x = 0; x < size; ++x) {
                const f32 u = static_cast<f32>(x) / static_cast<f32>(size);

                // Domain warp for organic weathered limestone strata & fractures.
                const f32 warpX = (tileFbm(u, v, 4, 3, seed + 5u) - 0.5f) * 0.055f;
                const f32 warpY = (tileFbm(u, v, 4, 3, seed + 17u) - 0.5f) * 0.055f;
                const f32 coarse = tileFbm(u + warpX, v + warpY, 5, 4, seed + 13u);
                // Crisp sedimentary limestone bedding planes (horizontally stretched).
                const f32 strata = tileFbm(u * 0.5f, v * 4.0f + warpY * 1.4f, 6, 4, seed + 31u);
                const f32 strataSharp = std::abs(strata * 2.0f - 1.0f);
                // High-frequency mineral grain, micro-pitting & crystalline calcite speckles!
                const f32 medGrain = tileGrain(u, v, 48, seed + 47u);
                const f32 fineGrain = tileGrain(u, v, 144, seed + 89u);
                const f32 microSpark = tileGrain(u, v, 320, seed + 113u);

                // Multi-scale Voronoi/Worley fractures & spalling pits.
                const VoronoiSample bigCracks = tileVoronoi(u + warpX * 1.4f, v + warpY * 1.4f, 5, seed + 131u);
                const VoronoiSample fineCracks = tileVoronoi(u + warpX * 0.6f, v + warpY * 0.6f, 16, seed + 163u);
                const VoronoiSample pits = tileVoronoi(u, v, 44, seed + 199u);

                // Crisp eroded ashlar stone courses with beveled mortar edges (masonry only).
                f32 blockMask = 1.0f;
                f32 blockBevel = 1.0f;
                f32 blockTint = 0.5f;
                if (ashlarJoints) {
                    const f32 row = v * 3.0f + (coarse - 0.5f) * 0.045f;
                    const i32 rowIdx = static_cast<i32>(std::floor(row));
                    const f32 rowFrac = row - std::floor(row);
                    const f32 colShift = (rowIdx & 1) ? 0.5f : 0.0f;
                    const f32 col = u * 2.0f + colShift + (medGrain - 0.5f) * 0.018f;
                    const f32 colFrac = col - std::floor(col);
                    const f32 mortarY = smoothstep(0.004f, 0.022f, rowFrac) * smoothstep(0.004f, 0.022f, 1.0f - rowFrac);
                    const f32 mortarX = smoothstep(0.003f, 0.018f, colFrac) * smoothstep(0.003f, 0.018f, 1.0f - colFrac);
                    const f32 bevelY = smoothstep(0.0f, 0.055f, rowFrac) * smoothstep(0.0f, 0.055f, 1.0f - rowFrac);
                    const f32 bevelX = smoothstep(0.0f, 0.045f, colFrac) * smoothstep(0.0f, 0.045f, 1.0f - colFrac);
                    blockMask = glm::mix(1.0f, std::min(mortarX, mortarY), 0.85f);
                    blockBevel = glm::mix(0.86f, 1.0f, std::min(bevelX, bevelY));
                    blockTint = hash2(static_cast<i32>(std::floor(col)) & 7, rowIdx & 7, seed + 311u);
                }

                // Razor-sharp hairline fractures where bigCracks.edge is narrow.
                const f32 crackZone = smoothstep(0.32f, 0.68f, tileFbm(u, v, 4, 3, seed + 173u));
                const f32 mainCrack = glm::mix(1.0f, smoothstep(0.002f, 0.016f, bigCracks.edge), crackZone * 0.85f);
                const f32 hairline = glm::mix(1.0f, smoothstep(0.002f, 0.018f, fineCracks.edge), crackZone * 0.45f);
                const f32 crackCut = mainCrack * hairline;
                // Natural limestone weathering pits (small sharp dimples).
                const f32 pitCut = 1.0f - smoothstep(0.18f, 0.04f, pits.f1) * smoothstep(0.55f, 0.85f, pits.cellId) * 0.35f;

                // Physically calibrated ancient weathered limestone/granite (linear 0.045..0.165)
                // with crisp mineral flecks & sedimentary strata variation.
                const Vec3 darkSlate(0.046f, 0.049f, 0.050f);
                const Vec3 lightLimestone(0.158f, 0.150f, 0.135f);
                const f32 stoneTone = std::clamp(
                    coarse * 0.36f + strataSharp * 0.22f + blockTint * 0.18f + medGrain * 0.14f + fineGrain * 0.10f,
                    0.0f, 1.0f);
                Vec3 colRgb = glm::mix(darkSlate, lightLimestone, stoneTone);

                // Crisp calcite/quartz bright & dark mineral speckles!
                const f32 brightSpeck = smoothstep(0.82f, 0.95f, microSpark);
                const f32 darkSpeck = smoothstep(0.18f, 0.05f, microSpark);
                colRgb = glm::mix(colRgb, Vec3(0.24f, 0.23f, 0.21f), brightSpeck * 0.32f);
                colRgb *= (1.0f - darkSpeck * 0.28f);

                // Subtle chisel tool marks & lichen crustose patches.
                const f32 lichenPatch = smoothstep(0.70f, 0.82f, tileFbm(u, v, 10, 4, seed + 409u) + (fineGrain - 0.5f) * 0.18f);
                colRgb = glm::mix(colRgb, Vec3(0.155f, 0.160f, 0.092f) * (0.8f + 0.4f * microSpark), lichenPatch * 0.50f);

                // Deep dark crevices in mortar joints, fractures & pits.
                const f32 crevice = 1.0f - std::min(blockMask, crackCut) * pitCut;
                colRgb *= glm::mix(1.0f, 0.16f, std::clamp(crevice, 0.0f, 1.0f));

                // Velvety granular emerald moss tufts clinging to joints & damp stone faces!
                const f32 mossMacro = tileFbm(u + warpX, v + warpY, 4, 4, seed + 557u);
                const f32 mossTuft = tileGrain(u, v, 96, seed + 593u);
                const f32 mossFine = tileGrain(u, v, 240, seed + 601u);
                const f32 mossMask = std::clamp(
                    smoothstep(0.55f - mossAmount * 0.30f, 0.72f - mossAmount * 0.22f,
                               mossMacro * 0.76f + mossTuft * 0.24f + crevice * 0.34f) *
                        mossAmount,
                    0.0f, 1.0f);
                const Vec3 mossRgb = glm::mix(Vec3(0.012f, 0.044f, 0.008f), Vec3(0.068f, 0.132f, 0.019f),
                                              mossTuft * 0.55f + mossFine * 0.45f);
                colRgb = glm::mix(colRgb, mossRgb, mossMask);

                // Rain-slicked wetness with subtle vertical drip streaks!
                const f32 drip = tileFbm(u * 2.5f, v * 0.6f, 6, 3, seed + 619u);
                const f32 wetPatch = std::clamp(wetness * (0.62f + 0.58f * drip), 0.0f, 1.0f);
                colRgb *= glm::mix(1.0f, 0.40f, wetPatch);

                f32 rough = 0.72f + 0.20f * fineGrain - 0.12f * coarse + 0.10f * crevice;
                rough = glm::mix(rough, 0.90f, mossMask * 0.80f);
                rough = glm::mix(rough, 0.06f + 0.09f * fineGrain, wetPatch * (1.0f - mossMask * 0.50f));
                rough = std::clamp(rough, 0.05f, 0.96f);

                const f32 ao = std::clamp(
                    0.22f + 0.78f * std::min(blockMask, crackCut) * pitCut * (0.80f + 0.20f * medGrain), 0.15f, 1.0f);
                const f32 h = (0.28f * coarse + 0.18f * strataSharp + 0.18f * medGrain + 0.14f * fineGrain +
                               0.08f * microSpark) *
                                  std::min(blockMask, crackCut) * blockBevel * pitCut +
                              mossMask * (0.14f + 0.12f * mossTuft + 0.06f * mossFine);

                const usize idx = (y * size + x) * 4;
                out.albedo.pixels[idx + 0] = toSrgb(colRgb.r);
                out.albedo.pixels[idx + 1] = toSrgb(colRgb.g);
                out.albedo.pixels[idx + 2] = toSrgb(colRgb.b);
                out.albedo.pixels[idx + 3] = 255;

                out.metallicRoughness.pixels[idx + 0] = toUnorm(h * 1.5f);
                out.metallicRoughness.pixels[idx + 1] = toUnorm(rough);
                out.metallicRoughness.pixels[idx + 2] = 0;
                out.metallicRoughness.pixels[idx + 3] = 255;

                const u8 aoByte = toUnorm(ao);
                out.occlusion.pixels[idx + 0] = aoByte;
                out.occlusion.pixels[idx + 1] = aoByte;
                out.occlusion.pixels[idx + 2] = aoByte;
                out.occlusion.pixels[idx + 3] = 255;

                heights[y * size + x] = h;
            }
        }
    });

    out.normal = makeSobelNormalMap(heights, size, size, 10.5f, jobs);
    return out;
}

PbrTextureSet makeBarkPbr(u32 size, u32 seed, f32 mossAmount, bool birch, JobSystem& jobs) {
    PbrTextureSet out;
    const auto alloc = [size](ImageData& img) {
        img.width = size;
        img.height = size;
        img.pixels.resize(static_cast<usize>(size) * size * 4, 255);
    };
    alloc(out.albedo);
    alloc(out.metallicRoughness);
    alloc(out.occlusion);
    std::vector<f32> heights(static_cast<usize>(size) * size, 0.5f);

    jobs.parallelFor(size, 16, [&](usize beginY, usize endY) {
        for (usize y = beginY; y < endY; ++y) {
            const f32 v = static_cast<f32>(y) / static_cast<f32>(size);
            for (u32 x = 0; x < size; ++x) {
                const f32 u = static_cast<f32>(x) / static_cast<f32>(size);

                // Deep longitudinal fibrous bark furrows (anisotropic ridged waves + wood fibers,
                // avoiding polygonal Voronoi cells so trunks look like authentic gnarled oak!).
                const f32 warp = (tileFbm(u, v, 4, 3, seed + 19u) - 0.5f) * 0.11f;
                const f32 uW = u + warp;
                const f32 rawA = tileFbm(uW, v * 0.25f, 12, 4, seed + 73u);
                const f32 rawB = tileFbm(uW * 1.5f + 0.17f, v * 0.5f, 20, 3, seed + 109u);
                const f32 fissureA = smoothstep(0.10f, 0.62f, std::abs(rawA * 2.0f - 1.0f));
                const f32 fissureB = smoothstep(0.08f, 0.55f, std::abs(rawB * 2.0f - 1.0f));
                const f32 ridge = fissureA * 0.72f + fissureB * 0.28f;
                const f32 fiberMed = tileGrain(uW, v * 0.12f, 72, seed + 139u);
                const f32 fiberFine = tileGrain(u, v * 0.16f, 200, seed + 191u);
                const f32 crossCheck = smoothstep(0.80f, 0.94f, tileGrain(u * 0.35f, v * 2.0f, 48, seed + 211u));

                Vec3 col;
                f32 h = 0.0f;
                f32 ao = 1.0f;
                if (birch) {
                    const f32 peel = tileFbm(u * 0.35f, v * 5.0f, 8, 3, seed + 223u);
                    const f32 lenticel = smoothstep(0.66f, 0.78f, peel) * smoothstep(0.25f, 0.75f, fiberMed);
                    const f32 fineHoriz = tileGrain(u * 0.25f, v, 140, seed + 251u);
                    col = glm::mix(Vec3(0.46f, 0.43f, 0.39f) * (0.86f + 0.22f * fineHoriz),
                                   Vec3(0.048f, 0.040f, 0.032f), lenticel);
                    h = 0.72f - lenticel * 0.45f + fineHoriz * 0.16f + fiberFine * 0.08f;
                    ao = 1.0f - lenticel * 0.45f;
                } else {
                    // Deep rain-darkened oak bark with crisp longitudinal fissures & fibrous grain.
                    const f32 barkTone = std::clamp(ridge * 0.58f + fiberMed * 0.26f + fiberFine * 0.16f, 0.0f, 1.0f);
                    col = glm::mix(Vec3(0.018f, 0.013f, 0.009f), Vec3(0.084f, 0.064f, 0.044f), barkTone);
                    col *= (1.0f - crossCheck * 0.38f);
                    col = glm::mix(col, Vec3(0.118f, 0.098f, 0.076f), smoothstep(0.72f, 0.92f, ridge * fiberMed) * 0.36f);
                    h = std::clamp(0.10f + 0.58f * ridge + 0.20f * fiberMed + 0.12f * fiberFine - crossCheck * 0.16f,
                                   0.0f, 1.0f);
                    ao = std::clamp(0.24f + 0.76f * ridge * (1.0f - crossCheck * 0.3f), 0.20f, 1.0f);
                }

                // Granular emerald moss tufts clinging inside damp bark furrows.
                const f32 mossN = tileFbm(u, v, 6, 4, seed + 353u);
                const f32 mossMicro = tileGrain(u, v, 140, seed + 389u);
                const f32 mossMask = std::clamp(
                    smoothstep(0.54f - mossAmount * 0.26f, 0.72f - mossAmount * 0.18f,
                               mossN * 0.78f + mossMicro * 0.22f + (1.0f - ridge) * 0.18f) *
                        mossAmount,
                    0.0f, 1.0f);
                col = glm::mix(col,
                               glm::mix(Vec3(0.016f, 0.052f, 0.010f), Vec3(0.072f, 0.138f, 0.022f), mossMicro),
                               mossMask);

                // Post-rain dampness along bark streaks.
                const f32 damp = smoothstep(0.35f, 0.75f, tileFbm(u * 2.0f, v * 0.7f, 6, 3, seed + 461u));
                col *= glm::mix(0.88f, 0.58f, damp);
                const f32 rough = std::clamp(glm::mix(0.78f, 0.28f, damp) + mossMask * 0.16f, 0.22f, 0.94f);
                h += mossMask * (0.12f + 0.08f * mossMicro);

                const usize idx = (y * size + x) * 4;
                out.albedo.pixels[idx + 0] = toSrgb(col.r);
                out.albedo.pixels[idx + 1] = toSrgb(col.g);
                out.albedo.pixels[idx + 2] = toSrgb(col.b);
                out.albedo.pixels[idx + 3] = 255;

                out.metallicRoughness.pixels[idx + 0] = 0;
                out.metallicRoughness.pixels[idx + 1] = toUnorm(rough);
                out.metallicRoughness.pixels[idx + 2] = 0;
                out.metallicRoughness.pixels[idx + 3] = 255;

                const u8 aoByte = toUnorm(ao);
                out.occlusion.pixels[idx + 0] = aoByte;
                out.occlusion.pixels[idx + 1] = aoByte;
                out.occlusion.pixels[idx + 2] = aoByte;
                out.occlusion.pixels[idx + 3] = 255;

                heights[y * size + x] = h;
            }
        }
    });

    out.normal = makeSobelNormalMap(heights, size, size, 10.0f, jobs);
    return out;
}

AlphaTextureSet makeCanopyLeafTexture(u32 seed, const Vec3& dark, const Vec3& light) {
    constexpr u32 kSize = 512;
    Canvas canvas(kSize, kSize);
    const Vec3 avg = glm::mix(dark, light, 0.45f);
    for (u32 y = 0; y < kSize; ++y) {
        for (u32 x = 0; x < kSize; ++x) {
            canvas.set(x, y, avg, 0.0f);
        }
    }

    Random rng(seed);
    // Fine dark branching wooden twigs behind the leaves.
    for (u32 twig = 0; twig < 8; ++twig) {
        const Vec2 from(rng.range(0.24f, 0.76f) * kSize, rng.range(0.24f, 0.76f) * kSize);
        const f32 ang = rng.range(0.0f, 2.0f * std::numbers::pi_v<f32>);
        const Vec2 dir(std::cos(ang), std::sin(ang));
        const Vec2 perp(-dir.y, dir.x);
        const f32 len = rng.range(95.0f, 185.0f);
        for (f32 s = 0.0f; s < len; s += 0.6f) {
            const f32 t = s / len;
            const Vec2 p = from + dir * s + perp * (std::sin(t * 5.0f) * 6.0f);
            const f32 halfT = glm::mix(2.6f, 0.9f, t);
            for (i32 dy = -3; dy <= 3; ++dy) {
                for (i32 dx = -3; dx <= 3; ++dx) {
                    if (dx * dx + dy * dy <= static_cast<i32>(halfT * halfT + 0.5f)) {
                        const i32 px = std::clamp(static_cast<i32>(p.x) + dx, 1, static_cast<i32>(kSize) - 2);
                        const i32 py = std::clamp(static_cast<i32>(p.y) + dy, 1, static_cast<i32>(kSize) - 2);
                        canvas.set(static_cast<u32>(px), static_cast<u32>(py), Vec3(0.042f, 0.029f, 0.017f), 1.0f);
                    }
                }
            }
        }
    }

    constexpr u32 kLeaves = 120;
    for (u32 i = 0; i < kLeaves; ++i) {
        const f32 depth = static_cast<f32>(i) / static_cast<f32>(kLeaves);
        const f32 len = rng.range(48.0f, 88.0f);
        const f32 halfW = len * rng.range(0.24f, 0.34f);
        const f32 ang = rng.range(0.0f, 2.0f * std::numbers::pi_v<f32>);
        const Vec2 along(std::cos(ang), std::sin(ang));
        const Vec2 across(-along.y, along.x);
        const Vec2 center(rng.range(0.17f, 0.83f) * kSize, rng.range(0.17f, 0.83f) * kSize);
        const Vec2 start = center - along * (len * 0.5f);
        const Vec3 tint = glm::mix(dark, light, std::clamp(depth * 0.72f + rng.range(0.0f, 0.34f), 0.0f, 1.0f));

        const f32 reach = len * 0.65f + halfW + 2.0f;
        const i32 minX = std::max(0, static_cast<i32>(center.x - reach));
        const i32 maxX = std::min(static_cast<i32>(kSize) - 1, static_cast<i32>(center.x + reach));
        const i32 minY = std::max(0, static_cast<i32>(center.y - reach));
        const i32 maxY = std::min(static_cast<i32>(kSize) - 1, static_cast<i32>(center.y + reach));
        for (i32 y = minY; y <= maxY; ++y) {
            for (i32 x = minX; x <= maxX; ++x) {
                const Vec2 off = Vec2(static_cast<f32>(x) + 0.5f, static_cast<f32>(y) + 0.5f) - start;
                const f32 u = glm::dot(off, along) / len;
                if (u <= 0.0f || u >= 1.0f) {
                    continue;
                }
                const f32 v = glm::dot(off, across);
                // Crisp lobed oak/beech leaf silhouette with subtle serration.
                const f32 lobe = 1.0f + 0.16f * std::sin(u * 5.0f * std::numbers::pi_v<f32>) +
                                 0.05f * std::sin(u * 15.0f * std::numbers::pi_v<f32>);
                const f32 profile = std::sin(u * std::numbers::pi_v<f32>) * std::pow(1.0f - u * 0.28f, 0.52f) * lobe;
                const f32 width = halfW * profile;
                const f32 absV = std::abs(v);
                if (absV > width + 1.0f) {
                    continue;
                }
                const f32 cov = smoothstep(width + 0.9f, width - 0.6f, absV);
                const f32 midrib = std::exp(-absV * 0.55f);
                // Crisp diagonal lateral leaf veins!
                const f32 veinCoord = u * 9.5f - (absV / std::max(halfW, 1.0f)) * 2.4f;
                const f32 veinDist = std::abs(veinCoord - std::round(veinCoord));
                const f32 latVein = smoothstep(0.13f, 0.02f, veinDist) * (1.0f - absV / std::max(width, 1.0f)) * 0.55f;
                const f32 shade = 0.74f + 0.38f * u + 0.22f * midrib + 0.15f * latVein -
                                  0.14f * (absV / std::max(width, 1.0f));
                const Vec3 c = tint * shade;
                canvas.blend(static_cast<u32>(x), static_cast<u32>(y), c, cov);
            }
        }
    }
    return {canvas.take(), assets::makeSolidImage(1, 1, {128, 128, 255, 255})};
}

AlphaTextureSet makeFernFrondTexture(u32 seed) {
    constexpr u32 kW = 512;
    constexpr u32 kH = 1024;
    Canvas canvas(kW, kH);
    const Vec3 dark(0.024f, 0.084f, 0.015f);
    const Vec3 bright(0.125f, 0.245f, 0.036f);
    const Vec3 avg = glm::mix(dark, bright, 0.42f);
    for (u32 y = 0; y < kH; ++y) {
        for (u32 x = 0; x < kW; ++x) {
            canvas.set(x, y, avg, 0.0f);
        }
    }

    // Crisp central stem (rachis) from bottom (y=kH-1) to tip (y=24).
    for (u32 y = 24; y < kH; ++y) {
        const f32 t = 1.0f - static_cast<f32>(y) / static_cast<f32>(kH);
        const f32 stemW = (1.0f - t * 0.82f) * 6.0f;
        const f32 cx = kW * 0.5f + std::sin(t * 3.2f + static_cast<f32>(seed)) * 5.0f;
        const i32 rad = static_cast<i32>(std::ceil(stemW)) + 1;
        for (i32 dx = -rad; dx <= rad; ++dx) {
            const f32 d = std::abs(static_cast<f32>(dx));
            if (d <= stemW + 0.8f) {
                const f32 cov = smoothstep(stemW + 0.8f, stemW - 0.6f, d);
                const u32 px = static_cast<u32>(std::clamp(cx + static_cast<f32>(dx), 0.0f, kW - 1.0f));
                const f32 highlight = 0.85f + 0.35f * (1.0f - d / std::max(stemW, 1.0f));
                canvas.blend(px, y, glm::mix(Vec3(0.042f, 0.088f, 0.018f), bright, t * 0.5f) * highlight, cov);
            }
        }
    }

    // Paired sharply serrated pinnae curving outward and upward along the frond.
    constexpr i32 kPairs = 24;
    for (i32 p = 0; p < kPairs; ++p) {
        const f32 t = (static_cast<f32>(p) + 0.5f) / static_cast<f32>(kPairs);
        const f32 yBase = static_cast<f32>(kH) * (0.94f - t * 0.88f);
        const f32 env = std::sin(std::pow(t, 0.72f) * std::numbers::pi_v<f32>);
        const f32 pinnaLen = (28.0f + 196.0f * env);
        const f32 pinnaW = 13.0f + 17.5f * env;
        const f32 cx = kW * 0.5f + std::sin(t * 3.2f + static_cast<f32>(seed)) * 5.0f;

        for (i32 side : {-1, 1}) {
            const f32 angle = (side > 0 ? -0.25f : std::numbers::pi_v<f32> + 0.25f) - side * t * 0.22f;
            const Vec2 along(std::cos(angle), std::sin(angle));
            const Vec2 across(-along.y, along.x);
            const Vec2 start(cx, yBase);
            const f32 reach = pinnaLen + pinnaW + 2.0f;
            const i32 minX = std::max(0, static_cast<i32>(std::min(start.x, start.x + along.x * pinnaLen) - pinnaW - 2.0f));
            const i32 maxX = std::min(static_cast<i32>(kW) - 1,
                                      static_cast<i32>(std::max(start.x, start.x + along.x * pinnaLen) + pinnaW + 2.0f));
            const i32 minY = std::max(0, static_cast<i32>(std::min(start.y, start.y + along.y * pinnaLen) - reach * 0.35f));
            const i32 maxY = std::min(static_cast<i32>(kH) - 1,
                                      static_cast<i32>(std::max(start.y, start.y + along.y * pinnaLen) + pinnaW + 2.0f));

            for (i32 y = minY; y <= maxY; ++y) {
                for (i32 x = minX; x <= maxX; ++x) {
                    const Vec2 off = Vec2(static_cast<f32>(x) + 0.5f, static_cast<f32>(y) + 0.5f) - start;
                    const f32 u = glm::dot(off, along) / pinnaLen;
                    if (u < 0.0f || u > 1.0f) {
                        continue;
                    }
                    const f32 v = glm::dot(off, across) - u * u * 11.0f;
                    // Crisp deeply serrated fern sub-lobes (pinnules)!
                    const f32 subPhase = u * 10.5f * std::numbers::pi_v<f32>;
                    const f32 serrate = 0.62f + 0.42f * std::pow(std::abs(std::sin(subPhase)), 0.7f);
                    const f32 halfW = pinnaW * (1.0f - u * 0.84f) *
                                      std::sin(std::clamp(u * 1.15f, 0.05f, 0.98f) * std::numbers::pi_v<f32>) * serrate;
                    const f32 absV = std::abs(v);
                    if (absV > halfW + 1.0f) {
                        continue;
                    }
                    const f32 cov = smoothstep(halfW + 0.9f, halfW - 0.6f, absV);
                    const f32 midrib = std::exp(-absV * 0.42f);
                    const f32 subVein = smoothstep(0.18f, 0.02f, std::abs(std::sin(subPhase))) * 0.25f;
                    const Vec3 c = glm::mix(dark, bright, std::clamp(t * 0.52f + u * 0.48f, 0.0f, 1.0f)) *
                                   (0.84f + 0.28f * midrib + subVein);
                    canvas.blend(static_cast<u32>(x), static_cast<u32>(y), c, cov);
                }
            }
        }
    }
    return {canvas.take(), assets::makeSolidImage(1, 1, {128, 128, 255, 255})};
}

AlphaTextureSet makeIvyTexture(u32 seed) {
    constexpr u32 kSize = 512;
    Canvas canvas(kSize, kSize);
    const Vec3 dark(0.020f, 0.078f, 0.014f);
    const Vec3 light(0.095f, 0.198f, 0.030f);
    for (u32 y = 0; y < kSize; ++y) {
        for (u32 x = 0; x < kSize; ++x) {
            canvas.set(x, y, glm::mix(dark, light, 0.38f), 0.0f);
        }
    }

    // Winding central hanging woody vine stem.
    for (u32 y = 0; y < kSize; ++y) {
        const f32 v = static_cast<f32>(y) / static_cast<f32>(kSize);
        const f32 cx = kSize * 0.5f + std::sin(v * 7.5f + static_cast<f32>(seed)) * 36.0f;
        for (i32 dx = -4; dx <= 4; ++dx) {
            const f32 d = std::abs(static_cast<f32>(dx));
            if (d <= 3.6f) {
                const u32 px = static_cast<u32>(std::clamp(cx + static_cast<f32>(dx), 0.0f, kSize - 1.0f));
                canvas.blend(px, y, Vec3(0.044f, 0.046f, 0.020f), smoothstep(3.6f, 2.2f, d));
            }
        }
    }

    Random rng(seed + 19u);
    for (u32 i = 0; i < 42; ++i) {
        const f32 v = (static_cast<f32>(i) + 0.5f) / 42.0f;
        const f32 cx = kSize * 0.5f + std::sin(v * 7.5f + static_cast<f32>(seed)) * 36.0f + rng.range(-96.0f, 96.0f);
        const f32 cy = v * (kSize - 56.0f) + 28.0f;
        const f32 radius = rng.range(28.0f, 50.0f);
        const f32 ang = rng.range(-1.2f, 1.2f) + std::numbers::pi_v<f32> * 0.5f;
        const Vec2 along(std::cos(ang), std::sin(ang));
        const Vec2 across(-along.y, along.x);
        const Vec3 tint = glm::mix(dark, light, rng.range(0.12f, 1.0f));

        const i32 minY = std::max(0, static_cast<i32>(cy - radius - 2.0f));
        const i32 maxY = std::min(static_cast<i32>(kSize) - 1, static_cast<i32>(cy + radius + 2.0f));
        const i32 minX = std::max(0, static_cast<i32>(cx - radius - 2.0f));
        const i32 maxX = std::min(static_cast<i32>(kSize) - 1, static_cast<i32>(cx + radius + 2.0f));
        for (i32 y = minY; y <= maxY; ++y) {
            for (i32 x = minX; x <= maxX; ++x) {
                const Vec2 p = (Vec2(static_cast<f32>(x) + 0.5f, static_cast<f32>(y) + 0.5f) - Vec2(cx, cy)) / radius;
                const f32 a = glm::dot(p, along);
                const f32 b = std::abs(glm::dot(p, across));
                // Crisp 3-lobed ivy leaf with bright pale radiating palmate veins!
                const f32 theta = std::atan2(b, a);
                const f32 rLimit = 0.64f + 0.34f * std::cos(theta * 3.0f);
                const f32 r = std::sqrt(a * a + b * b);
                if (r < rLimit + 0.03f) {
                    const f32 cov = smoothstep(rLimit + 0.025f, rLimit - 0.02f, r);
                    const f32 mainVein = std::exp(-b * 10.0f) * smoothstep(-0.2f, 0.1f, a);
                    const f32 sideVein = std::exp(-std::abs(theta - 1.05f) * 9.0f) * smoothstep(0.05f, 0.85f, r);
                    const f32 veins = std::max(mainVein, sideVein * 0.75f);
                    const Vec3 c = glm::mix(tint * (0.76f + 0.30f * (1.0f - r)),
                                            Vec3(0.145f, 0.255f, 0.055f), veins * 0.55f);
                    canvas.blend(static_cast<u32>(x), static_cast<u32>(y), c, cov);
                }
            }
        }
    }
    return {canvas.take(), assets::makeSolidImage(1, 1, {128, 128, 255, 255})};
}

ImageData makeGrassBladeTexture(f32 warmth) {
    constexpr u32 kW = 64;
    constexpr u32 kH = 256;
    Canvas canvas(kW, kH);
    const Vec3 rootCol(0.018f, 0.044f, 0.010f);
    const Vec3 midCol = glm::mix(Vec3(0.038f, 0.125f, 0.018f), Vec3(0.095f, 0.145f, 0.024f), warmth);
    const Vec3 tipCol = glm::mix(Vec3(0.115f, 0.220f, 0.028f), Vec3(0.240f, 0.205f, 0.042f), warmth);
    for (u32 y = 0; y < kH; ++y) {
        const f32 t = 1.0f - static_cast<f32>(y) / static_cast<f32>(kH - 1);
        const Vec3 base = t < 0.5f ? glm::mix(rootCol, midCol, t * 2.0f) : glm::mix(midCol, tipCol, (t - 0.5f) * 2.0f);
        for (u32 x = 0; x < kW; ++x) {
            const f32 u = static_cast<f32>(x) / static_cast<f32>(kW - 1);
            // Crisp parallel grass-blade ribs & central fold crease.
            const f32 midCrease = std::exp(-std::abs(u - 0.5f) * 16.0f);
            const f32 ribs = 0.5f + 0.5f * std::cos((u - 0.5f) * 24.0f * std::numbers::pi_v<f32>);
            const f32 edgeShade = 0.80f + 0.24f * std::sin(u * std::numbers::pi_v<f32>);
            const Vec3 col = base * edgeShade * (0.92f + 0.12f * ribs + 0.18f * midCrease);
            canvas.set(x, y, col, 1.0f);
        }
    }
    return canvas.take();
}

ImageData makeFallenLeafTexture(u32 seed) {
    constexpr u32 kSize = 256;
    Canvas canvas(kSize, kSize);
    const Vec3 russet(0.145f, 0.042f, 0.010f);
    const Vec3 amber(0.320f, 0.140f, 0.024f);
    const Vec3 bg = glm::mix(russet, amber, 0.4f);
    for (u32 y = 0; y < kSize; ++y) {
        for (u32 x = 0; x < kSize; ++x) {
            canvas.set(x, y, bg, 0.0f);
        }
    }

    for (u32 y = 0; y < kSize; ++y) {
        const f32 u = (static_cast<f32>(y) + 0.5f) / static_cast<f32>(kSize);
        for (u32 x = 0; x < kSize; ++x) {
            const f32 v = ((static_cast<f32>(x) + 0.5f) / static_cast<f32>(kSize) - 0.5f) * 2.0f;
            // Short leaf stem at base (u < 0.12).
            if (u < 0.13f && std::abs(v) < 0.032f) {
                canvas.set(x, y, Vec3(0.06f, 0.025f, 0.008f), 1.0f);
                continue;
            }
            const f32 lu = (u - 0.10f) / 0.85f;
            if (lu <= 0.0f || lu >= 1.0f) {
                continue;
            }
            const f32 lobe = 1.0f + 0.19f * std::sin(lu * 6.0f * std::numbers::pi_v<f32>);
            const f32 w = 0.68f * std::sin(lu * std::numbers::pi_v<f32>) * std::pow(1.0f - lu * 0.22f, 0.55f) * lobe;
            const f32 absV = std::abs(v);
            if (absV > w + 0.015f) {
                continue;
            }
            const f32 cov = smoothstep(w + 0.014f, w - 0.010f, absV);
            const f32 mottle = fbm(u * 9.0f, v * 9.0f, 4, seed);
            const f32 midrib = std::exp(-absV * 24.0f);
            const f32 veinCoord = lu * 8.5f - (absV / std::max(w, 0.05f)) * 2.2f;
            const f32 latVein = smoothstep(0.14f, 0.02f, std::abs(veinCoord - std::round(veinCoord))) * 0.45f;
            Vec3 c = glm::mix(russet, amber, std::clamp(mottle * 0.65f + (1.0f - absV / std::max(w, 0.05f)) * 0.35f, 0.0f, 1.0f));
            c *= (0.76f + 0.38f * midrib + 0.22f * latVein);
            // Subtle dark damp decay spots on fallen autumn leaves.
            const f32 spot = smoothstep(0.72f, 0.86f, fbm(u * 16.0f, v * 16.0f, 3, seed + 77u));
            c *= (1.0f - spot * 0.45f);
            canvas.blend(x, y, c, cov);
        }
    }
    return canvas.take();
}

}  // namespace sanctuary
