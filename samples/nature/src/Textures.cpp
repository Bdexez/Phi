#include "Textures.hpp"

#include "Noise.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

namespace nature {

using namespace phi;

namespace {

class Canvas {
public:
    Canvas(u32 width, u32 height) {
        image_.width = width;
        image_.height = height;
        image_.pixels.resize(static_cast<usize>(width) * height * 4, 0);
    }
    /// `color` is linear; alpha is stored as is.
    void set(u32 x, u32 y, const Vec3& color, f32 alpha = 1.0f) {
        u8* pixel = &image_.pixels[(static_cast<usize>(y) * image_.width + x) * 4];
        pixel[0] = toSrgb(color.r);
        pixel[1] = toSrgb(color.g);
        pixel[2] = toSrgb(color.b);
        pixel[3] = static_cast<u8>(std::clamp(alpha, 0.0f, 1.0f) * 255.0f + 0.5f);
    }
    [[nodiscard]] ImageData take() { return std::move(image_); }

private:
    ImageData image_;
};

/// Tangent-space normals of a tiling height field (row-major, top first).
ImageData normalsOf(const std::vector<f32>& heights, u32 size, f32 strength) {
    return assets::makeNormalMap(heights, size, size, strength);
}

}  // namespace

u8 toSrgb(f32 linear) {
    const f32 c = std::clamp(linear, 0.0f, 1.0f);
    const f32 encoded = c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
    return static_cast<u8>(encoded * 255.0f + 0.5f);
}

ImageData makeGrassBladeTexture(f32 dryness) {
    constexpr u32 kHeight = 64;
    Canvas canvas(8, kHeight);
    const Vec3 root(0.025f, 0.05f, 0.012f);
    const Vec3 middle = glm::mix(Vec3(0.1f, 0.21f, 0.03f), Vec3(0.2f, 0.2f, 0.06f), dryness);
    const Vec3 tip = glm::mix(Vec3(0.33f, 0.42f, 0.1f), Vec3(0.55f, 0.45f, 0.2f), dryness);
    for (u32 y = 0; y < kHeight; ++y) {
        // Row 0 is the tip (v = 0).
        const f32 t = 1.0f - static_cast<f32>(y) / static_cast<f32>(kHeight - 1);
        const Vec3 color = t < 0.45f ? glm::mix(root, middle, t / 0.45f) : glm::mix(middle, tip, (t - 0.45f) / 0.55f);
        for (u32 x = 0; x < 8; ++x) {
            // A faint lighter midrib down the blade.
            const f32 rib = (x == 3 || x == 4) ? 1.12f : 1.0f;
            canvas.set(x, y, color * rib);
        }
    }
    return canvas.take();
}

ImageData makeLeafTexture(u32 seed, const Vec3& dark, const Vec3& light) {
    constexpr u32 kSize = 256;
    Canvas canvas(kSize, kSize);
    // Transparent texels carry the average leaf color, so filtering toward
    // the edges (and mip levels) does not darken the outline.
    const Vec3 average = glm::mix(dark, light, 0.5f);
    for (u32 y = 0; y < kSize; ++y) {
        for (u32 x = 0; x < kSize; ++x) {
            canvas.set(x, y, average, 0.0f);
        }
    }
    Random random(seed);
    // Twigs first, behind the leaves.
    std::vector<Vec2> tips;
    for (u32 twig = 0; twig < 5; ++twig) {
        const Vec2 from(random.range(0.3f, 0.7f) * kSize, random.range(0.3f, 0.7f) * kSize);
        const f32 angle = random.range(0.0f, 2.0f * std::numbers::pi_v<f32>);
        const Vec2 direction(std::cos(angle), std::sin(angle));
        const f32 length = random.range(50.0f, 90.0f);
        for (f32 s = 0.0f; s < length; s += 0.5f) {
            const Vec2 at = from + direction * s;
            const u32 px = static_cast<u32>(std::clamp(at.x, 0.0f, kSize - 1.0f));
            const u32 py = static_cast<u32>(std::clamp(at.y, 0.0f, kSize - 1.0f));
            canvas.set(px, py, Vec3(0.06f, 0.04f, 0.02f), 1.0f);
        }
        tips.push_back(from + direction * length);
    }
    constexpr u32 kLeaves = 90;
    for (u32 leaf = 0; leaf < kLeaves; ++leaf) {
        const f32 depth = static_cast<f32>(leaf) / static_cast<f32>(kLeaves);  // later ones in front
        const f32 length = random.range(26.0f, 44.0f);
        const f32 halfWidth = length * random.range(0.18f, 0.26f);
        // Keep away from the card's edges: the card's square must not show.
        const Vec2 origin(random.range(0.14f, 0.86f) * kSize - length * 0.5f,
                          random.range(0.14f, 0.86f) * kSize);
        const f32 angle = random.range(0.0f, 2.0f * std::numbers::pi_v<f32>);
        const Vec2 along(std::cos(angle), std::sin(angle));
        const Vec2 across(-along.y, along.x);
        const Vec2 start = origin;
        const Vec3 tint = glm::mix(dark, light, std::clamp(depth * 0.7f + random.range(0.0f, 0.4f), 0.0f, 1.0f));
        const f32 reach = length + halfWidth;
        const i32 minX = std::max(0, static_cast<i32>(std::min(start.x, start.x + along.x * length) - reach));
        const i32 last = static_cast<i32>(kSize) - 1;
        const i32 maxX = std::min(last, static_cast<i32>(std::max(start.x, start.x + along.x * length) + reach));
        const i32 minY = std::max(0, static_cast<i32>(std::min(start.y, start.y + along.y * length) - reach));
        const i32 maxY = std::min(last, static_cast<i32>(std::max(start.y, start.y + along.y * length) + reach));
        for (i32 y = minY; y <= maxY; ++y) {
            for (i32 x = minX; x <= maxX; ++x) {
                const Vec2 offset = Vec2(static_cast<f32>(x) + 0.5f, static_cast<f32>(y) + 0.5f) - start;
                const f32 u = glm::dot(offset, along) / length;
                const f32 v = glm::dot(offset, across);
                if (u <= 0.0f || u >= 1.0f) {
                    continue;
                }
                const f32 edge = halfWidth * std::sin(std::numbers::pi_v<f32> * std::pow(u, 0.8f));
                if (std::abs(v) > edge) {
                    continue;
                }
                const f32 side = std::abs(v) / std::max(edge, 1e-3f);
                f32 shade = 1.0f - 0.25f * side + (v > 0.0f ? 0.06f : -0.06f);
                if (std::abs(v) < 0.8f) {
                    shade *= 0.8f;  // the midrib
                }
                canvas.set(static_cast<u32>(x), static_cast<u32>(y), tint * shade, 1.0f);
            }
        }
    }
    return canvas.take();
}

ImageData makeNeedleTexture() {
    constexpr u32 kSize = 128;
    Canvas canvas(kSize, kSize);
    for (u32 y = 0; y < kSize; ++y) {
        for (u32 x = 0; x < kSize; ++x) {
            const f32 fx = static_cast<f32>(x) / kSize;
            const f32 fy = static_cast<f32>(y) / kSize;
            // Streaks running down the skirt, in clumps.
            const f32 streak = valueNoise(fx * 64.0f, fy * 6.0f, 5u, 64, 6) * 0.5f + 0.5f;
            const f32 clump = fbm(fx * 8.0f, fy * 8.0f, 9u, 3, 8) * 0.5f + 0.5f;
            const f32 light = std::clamp(0.35f + 0.5f * streak * clump + 0.2f * clump, 0.0f, 1.0f);
            canvas.set(x, y, glm::mix(Vec3(0.012f, 0.03f, 0.014f), Vec3(0.06f, 0.13f, 0.05f), light));
        }
    }
    return canvas.take();
}

SurfaceTextures makeBarkTextures(bool birch) {
    constexpr u32 kSize = 256;
    Canvas canvas(kSize, kSize);
    std::vector<f32> heights(static_cast<usize>(kSize) * kSize);
    for (u32 y = 0; y < kSize; ++y) {
        for (u32 x = 0; x < kSize; ++x) {
            const f32 fx = static_cast<f32>(x) / kSize;
            const f32 fy = static_cast<f32>(y) / kSize;
            f32 height = 0.0f;
            Vec3 color;
            if (birch) {
                // White bark, dark lenticels stretched around the trunk,
                // a few dark patches.
                const f32 lenticel = valueNoise(fx * 8.0f, fy * 48.0f, 21u, 8, 48);
                const f32 patch = fbm(fx * 4.0f, fy * 4.0f, 23u, 3, 4);
                const f32 mark = std::max(smoothstep(0.55f, 0.75f, lenticel), smoothstep(0.35f, 0.5f, patch));
                const f32 grain = fbm(fx * 16.0f, fy * 64.0f, 25u, 2, 16, 64) * 0.5f + 0.5f;
                color = glm::mix(Vec3(0.62f, 0.6f, 0.55f) * (0.85f + 0.15f * grain), Vec3(0.03f, 0.03f, 0.03f), mark);
                height = 0.5f - mark * 0.6f + grain * 0.1f;
            } else {
                // Furrows running up the trunk.
                const f32 ridge = 1.0f - std::abs(fbm(fx * 12.0f, fy * 2.0f, 11u, 4, 12, 2));
                const f32 crack = std::pow(ridge, 3.0f);
                const f32 grain = fbm(fx * 32.0f, fy * 16.0f, 13u, 2, 32, 16) * 0.5f + 0.5f;
                color = glm::mix(Vec3(0.025f, 0.018f, 0.012f), Vec3(0.16f, 0.12f, 0.08f), crack);
                color *= 0.8f + 0.4f * grain;
                height = crack + 0.15f * grain;
            }
            canvas.set(x, y, color);
            heights[static_cast<usize>(y) * kSize + x] = height;
        }
    }
    return {canvas.take(), normalsOf(heights, kSize, birch ? 2.0f : 6.0f)};
}

SurfaceTextures makeRockTextures() {
    constexpr u32 kSize = 256;
    Canvas canvas(kSize, kSize);
    std::vector<f32> heights(static_cast<usize>(kSize) * kSize);
    for (u32 y = 0; y < kSize; ++y) {
        for (u32 x = 0; x < kSize; ++x) {
            const f32 fx = static_cast<f32>(x) / kSize;
            const f32 fy = static_cast<f32>(y) / kSize;
            const f32 body = fbm(fx * 4.0f, fy * 4.0f, 31u, 5, 4) * 0.5f + 0.5f;
            const f32 speckle = valueNoise(fx * 128.0f, fy * 128.0f, 33u, 128);
            const f32 lichen = smoothstep(0.25f, 0.45f, fbm(fx * 6.0f, fy * 6.0f, 35u, 4, 6));
            Vec3 color = glm::mix(Vec3(0.09f, 0.085f, 0.08f), Vec3(0.3f, 0.28f, 0.25f), body);
            color *= 0.85f + 0.3f * (speckle * 0.5f + 0.5f);
            color = glm::mix(color, Vec3(0.2f, 0.22f, 0.08f), lichen * 0.7f);
            canvas.set(x, y, color);
            heights[static_cast<usize>(y) * kSize + x] = body * 0.8f + speckle * 0.06f - lichen * 0.05f;
        }
    }
    return {canvas.take(), normalsOf(heights, kSize, 5.0f)};
}

ImageData makeWaterNormal() {
    constexpr u32 kSize = 256;
    std::vector<f32> heights(static_cast<usize>(kSize) * kSize);
    for (u32 y = 0; y < kSize; ++y) {
        for (u32 x = 0; x < kSize; ++x) {
            const f32 fx = static_cast<f32>(x) / kSize;
            const f32 fy = static_cast<f32>(y) / kSize;
            heights[static_cast<usize>(y) * kSize + x] =
                fbm(fx * 8.0f, fy * 8.0f, 41u, 4, 8) + 0.3f * fbm(fx * 4.0f, fy * 16.0f, 43u, 2, 4, 16);
        }
    }
    return normalsOf(heights, kSize, 3.0f);
}

ImageData makeFlowerTexture(const Vec3& petal) {
    Canvas canvas(64, 16);
    for (u32 y = 0; y < 16; ++y) {
        for (u32 x = 0; x < 64; ++x) {
            Vec3 color;
            if (x < 32) {
                color = Vec3(0.05f, 0.14f, 0.03f);
            } else if (x < 56) {
                // Petals lighter toward their tips.
                const f32 out = std::abs(static_cast<f32>(y) - 7.5f) / 7.5f;
                color = petal * (0.85f + 0.15f * out);
            } else {
                color = Vec3(0.9f, 0.55f, 0.04f);
            }
            canvas.set(x, y, color);
        }
    }
    return canvas.take();
}

}  // namespace nature
