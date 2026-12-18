#pragma once

// Deterministic noise and random numbers: the whole valley (terrain,
// textures, where every blade of grass stands) grows from fixed seeds, so
// every run, and every machine, sees the same place.

#include <phi/core/Math.hpp>
#include <phi/core/Types.hpp>

#include <algorithm>
#include <cmath>

namespace nature {

using phi::f32;
using phi::i32;
using phi::u32;
using phi::Vec2;
using phi::Vec3;

[[nodiscard]] inline u32 hash(u32 x) {
    x ^= x >> 16;
    x *= 0x7feb352dU;
    x ^= x >> 15;
    x *= 0x846ca68bU;
    x ^= x >> 16;
    return x;
}

[[nodiscard]] inline u32 hash(i32 x, i32 y, u32 seed) {
    return hash(static_cast<u32>(x) * 0x8da6b343U ^ hash(static_cast<u32>(y) * 0xd8163841U ^ seed));
}

[[nodiscard]] inline u32 hash(i32 x, i32 y, i32 z, u32 seed) {
    return hash(static_cast<u32>(z) * 0xcb1ab31fU ^ hash(x, y, seed));
}

/// [0, 1) from the top 24 bits.
[[nodiscard]] inline f32 unitFloat(u32 h) { return static_cast<f32>(h >> 8) * (1.0f / 16777216.0f); }

[[nodiscard]] inline f32 smoothstep(f32 edge0, f32 edge1, f32 x) {
    const f32 t = std::clamp((x - edge0) / (edge1 - edge0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

/// 2D value noise in [-1, 1]. With `period` > 0 it tiles every `period`
/// units along X, and every `periodY` along Y (the same when negative).
[[nodiscard]] inline f32 valueNoise(f32 x, f32 y, u32 seed, i32 period = 0, i32 periodY = -1) {
    if (periodY < 0) {
        periodY = period;
    }
    const f32 fx = std::floor(x);
    const f32 fy = std::floor(y);
    const i32 ix = static_cast<i32>(fx);
    const i32 iy = static_cast<i32>(fy);
    const auto fade = [](f32 t) { return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f); };
    const f32 tx = fade(x - fx);
    const f32 ty = fade(y - fy);
    const auto at = [&](i32 a, i32 b) {
        if (period > 0) {
            a = ((a % period) + period) % period;
        }
        if (periodY > 0) {
            b = ((b % periodY) + periodY) % periodY;
        }
        return unitFloat(hash(a, b, seed)) * 2.0f - 1.0f;
    };
    const f32 top = std::lerp(at(ix, iy), at(ix + 1, iy), tx);
    const f32 bottom = std::lerp(at(ix, iy + 1), at(ix + 1, iy + 1), tx);
    return std::lerp(top, bottom, ty);
}

/// Fractal sum of value noise, roughly in [-1, 1].
[[nodiscard]] inline f32 fbm(f32 x, f32 y, u32 seed, u32 octaves, i32 period = 0, i32 periodY = -1) {
    if (periodY < 0) {
        periodY = period;
    }
    f32 sum = 0.0f;
    f32 amplitude = 0.5f;
    f32 norm = 0.0f;
    for (u32 octave = 0; octave < octaves; ++octave) {
        sum += valueNoise(x, y, seed + octave * 101u, period, periodY) * amplitude;
        norm += amplitude;
        amplitude *= 0.5f;
        x *= 2.0f;
        y *= 2.0f;
        period *= 2;
        periodY *= 2;
    }
    return sum / norm;
}

/// 3D value noise in [-1, 1].
[[nodiscard]] inline f32 valueNoise3(const Vec3& p, u32 seed) {
    const Vec3 f = glm::floor(p);
    const i32 ix = static_cast<i32>(f.x);
    const i32 iy = static_cast<i32>(f.y);
    const i32 iz = static_cast<i32>(f.z);
    const Vec3 t = glm::smoothstep(Vec3(0.0f), Vec3(1.0f), p - f);
    const auto at = [&](i32 a, i32 b, i32 c) { return unitFloat(hash(ix + a, iy + b, iz + c, seed)) * 2.0f - 1.0f; };
    const f32 x00 = std::lerp(at(0, 0, 0), at(1, 0, 0), t.x);
    const f32 x10 = std::lerp(at(0, 1, 0), at(1, 1, 0), t.x);
    const f32 x01 = std::lerp(at(0, 0, 1), at(1, 0, 1), t.x);
    const f32 x11 = std::lerp(at(0, 1, 1), at(1, 1, 1), t.x);
    return std::lerp(std::lerp(x00, x10, t.y), std::lerp(x01, x11, t.y), t.z);
}

[[nodiscard]] inline f32 fbm3(Vec3 p, u32 seed, u32 octaves) {
    f32 sum = 0.0f;
    f32 amplitude = 0.5f;
    f32 norm = 0.0f;
    for (u32 octave = 0; octave < octaves; ++octave) {
        sum += valueNoise3(p, seed + octave * 131u) * amplitude;
        norm += amplitude;
        amplitude *= 0.5f;
        p *= 2.0f;
    }
    return sum / norm;
}

/// Small deterministic random number generator.
class Random {
public:
    explicit Random(u32 seed) : state_(hash(seed + 0x9e3779b9U)) {}

    [[nodiscard]] f32 next() {
        state_ = hash(state_ + 0x6d2b79f5U);
        return unitFloat(state_);
    }
    [[nodiscard]] f32 range(f32 low, f32 high) { return low + (high - low) * next(); }
    [[nodiscard]] u32 below(u32 count) {
        return std::min(static_cast<u32>(next() * static_cast<f32>(count)), count - 1);
    }
    /// Uniformly inside the unit ball.
    [[nodiscard]] Vec3 inBall() {
        for (;;) {
            const Vec3 p(range(-1.0f, 1.0f), range(-1.0f, 1.0f), range(-1.0f, 1.0f));
            if (glm::dot(p, p) <= 1.0f) {
                return p;
            }
        }
    }
    [[nodiscard]] Vec3 onSphere() {
        for (;;) {
            const Vec3 p = inBall();
            if (const f32 length = glm::length(p); length > 1e-3f) {
                return p / length;
            }
        }
    }

private:
    u32 state_;
};

}  // namespace nature
