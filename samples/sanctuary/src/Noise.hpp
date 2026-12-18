#pragma once

// Deterministic noise and PRNG helpers for procedural terrain, textures, and foliage.

#include <phi/core/Math.hpp>
#include <phi/core/Types.hpp>

#include <algorithm>
#include <cmath>

namespace sanctuary {

using phi::f32;
using phi::i32;
using phi::u32;
using phi::u64;
using phi::Vec2;
using phi::Vec3;

[[nodiscard]] inline f32 smoothstep(f32 edge0, f32 edge1, f32 x) {
    const f32 t = std::clamp((x - edge0) / (edge1 - edge0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

/// Deterministic xorshift32 PRNG.
class Random {
public:
    explicit Random(u32 seed) : state_(seed == 0 ? 0x6d2b79f5u : seed) {}

    u32 next() {
        state_ ^= state_ << 13;
        state_ ^= state_ >> 17;
        state_ ^= state_ << 5;
        return state_;
    }

    f32 unit() { return static_cast<f32>(next() >> 8) * (1.0f / 16777216.0f); }
    f32 range(f32 lo, f32 hi) { return lo + (hi - lo) * unit(); }

private:
    u32 state_;
};

[[nodiscard]] inline f32 hash2(i32 x, i32 z, u32 seed = 0) {
    u32 h = static_cast<u32>(x) * 374761393u + static_cast<u32>(z) * 668265263u + seed * 1442695041u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= h >> 16;
    return static_cast<f32>(h >> 8) * (1.0f / 16777216.0f);
}

[[nodiscard]] inline f32 valueNoise(f32 x, f32 z, u32 seed = 0) {
    const i32 ix = static_cast<i32>(std::floor(x));
    const i32 iz = static_cast<i32>(std::floor(z));
    const f32 fx = x - static_cast<f32>(ix);
    const f32 fz = z - static_cast<f32>(iz);
    const f32 u = fx * fx * (3.0f - 2.0f * fx);
    const f32 v = fz * fz * (3.0f - 2.0f * fz);
    const f32 a = hash2(ix, iz, seed);
    const f32 b = hash2(ix + 1, iz, seed);
    const f32 c = hash2(ix, iz + 1, seed);
    const f32 d = hash2(ix + 1, iz + 1, seed);
    return (a + (b - a) * u) + ((c - a) + (a - b - c + d) * u) * v;
}

[[nodiscard]] inline f32 fbm(f32 x, f32 z, i32 octaves = 5, u32 seed = 0) {
    f32 sum = 0.0f;
    f32 amp = 0.5f;
    f32 freq = 1.0f;
    f32 norm = 0.0f;
    for (i32 i = 0; i < octaves; ++i) {
        sum += amp * valueNoise(x * freq, z * freq, seed + static_cast<u32>(i) * 37u);
        norm += amp;
        const f32 nx = x * 0.8f - z * 0.6f;
        const f32 nz = x * 0.6f + z * 0.8f;
        x = nx;
        z = nz;
        freq *= 2.03f;
        amp *= 0.5f;
    }
    return sum / norm;
}

[[nodiscard]] inline f32 ridged(f32 x, f32 z, i32 octaves = 4, u32 seed = 0) {
    f32 sum = 0.0f;
    f32 amp = 0.5f;
    f32 freq = 1.0f;
    f32 norm = 0.0f;
    for (i32 i = 0; i < octaves; ++i) {
        const f32 n = 1.0f - std::abs(valueNoise(x * freq, z * freq, seed + static_cast<u32>(i) * 53u) * 2.0f - 1.0f);
        sum += amp * n * n;
        norm += amp;
        freq *= 2.05f;
        amp *= 0.5f;
    }
    return sum / norm;
}

/// Seamless tiling value noise on [0, period) x [0, period).
[[nodiscard]] inline f32 tileNoise(f32 x, f32 y, i32 period, u32 seed = 0) {
    const auto wrap = [period](i32 k) {
        const i32 m = k % period;
        return m < 0 ? m + period : m;
    };
    const i32 ix = static_cast<i32>(std::floor(x));
    const i32 iy = static_cast<i32>(std::floor(y));
    const f32 fx = x - static_cast<f32>(ix);
    const f32 fy = y - static_cast<f32>(iy);
    const f32 u = fx * fx * (3.0f - 2.0f * fx);
    const f32 v = fy * fy * (3.0f - 2.0f * fy);
    const i32 x0 = wrap(ix);
    const i32 x1 = wrap(ix + 1);
    const i32 y0 = wrap(iy);
    const i32 y1 = wrap(iy + 1);
    const f32 a = hash2(x0, y0, seed);
    const f32 b = hash2(x1, y0, seed);
    const f32 c = hash2(x0, y1, seed);
    const f32 d = hash2(x1, y1, seed);
    return (a + (b - a) * u) + ((c - a) + (a - b - c + d) * u) * v;
}

[[nodiscard]] inline f32 tileFbm(f32 u, f32 v, i32 basePeriod, i32 octaves, u32 seed = 0) {
    f32 sum = 0.0f;
    f32 amp = 0.5f;
    f32 norm = 0.0f;
    i32 period = basePeriod;
    for (i32 i = 0; i < octaves; ++i) {
        sum += amp * tileNoise(u * static_cast<f32>(period), v * static_cast<f32>(period), period,
                               seed + static_cast<u32>(i) * 71u);
        norm += amp;
        period *= 2;
        amp *= 0.5f;
    }
    return sum / norm;
}

/// Seamless Voronoi/Worley cell distance (F1 and F2-F1 crack edge) for stone/pebble textures.
struct VoronoiSample {
    f32 f1 = 1.0f;
    f32 edge = 1.0f;  ///< F2 - F1: near 0 along cracks/mortar!
    f32 cellId = 0.0f;
};

[[nodiscard]] inline VoronoiSample tileVoronoi(f32 u, f32 v, i32 period, u32 seed = 0) {
    const auto wrap = [period](i32 k) {
        const i32 m = k % period;
        return m < 0 ? m + period : m;
    };
    const f32 px = u * static_cast<f32>(period);
    const f32 py = v * static_cast<f32>(period);
    const i32 ix = static_cast<i32>(std::floor(px));
    const i32 iy = static_cast<i32>(std::floor(py));
    f32 f1Sq = 100.0f;
    f32 f2Sq = 100.0f;
    f32 id = 0.0f;
    for (i32 dy = -1; dy <= 1; ++dy) {
        const i32 cy = wrap(iy + dy);
        for (i32 dx = -1; dx <= 1; ++dx) {
            const i32 cx = wrap(ix + dx);
            const f32 rx = hash2(cx, cy, seed + 11u);
            const f32 ry = hash2(cx, cy, seed + 29u);
            const f32 gx = static_cast<f32>(ix + dx) + rx - px;
            const f32 gy = static_cast<f32>(iy + dy) + ry - py;
            const f32 d2 = gx * gx + gy * gy;
            if (d2 < f1Sq) {
                f2Sq = f1Sq;
                f1Sq = d2;
                id = hash2(cx, cy, seed + 47u);
            } else if (d2 < f2Sq) {
                f2Sq = d2;
            }
        }
    }
    const f32 f1 = std::sqrt(f1Sq);
    const f32 f2 = std::sqrt(f2Sq);
    return {f1, f2 - f1, id};
}

}  // namespace sanctuary
