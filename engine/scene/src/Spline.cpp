#include <phi/scene/Spline.hpp>

#include <phi/ecs/World.hpp>
#include <phi/scene/Components.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

namespace phi::scene {

usize Spline::segmentCount() const {
    if (points.size() < 2) {
        return 0;
    }
    return closed ? points.size() : (points.size() - 1);
}

const Vec3& Spline::controlPoint(i32 index) const {
    const i32 n = static_cast<i32>(points.size());
    if (closed) {
        i32 wrapped = index % n;
        if (wrapped < 0) {
            wrapped += n;
        }
        return points[static_cast<usize>(wrapped)];
    }
    const i32 clamped = std::clamp(index, 0, n - 1);
    return points[static_cast<usize>(clamped)];
}

Vec3 Spline::evaluateSegment(usize segment, f32 u) const {
    const i32 i = static_cast<i32>(segment);
    const i32 n = static_cast<i32>(points.size());
    const Vec3& p1 = controlPoint(i);
    const Vec3& p2 = controlPoint(i + 1);
    const Vec3 p0 = (!closed && i == 0) ? (2.0f * p1 - p2) : controlPoint(i - 1);
    const Vec3 p3 = (!closed && i + 2 >= n) ? (2.0f * p2 - p1) : controlPoint(i + 2);

    // Centripetal Catmull-Rom (alpha = 0.5): eliminates cusps and overshoots on
    // non-uniformly spaced control points (Yuksel et al. 2011).
    const auto knot = [](f32 prev, const Vec3& a, const Vec3& b) {
        const f32 d = glm::length(b - a);
        return prev + std::sqrt(std::max(d, 1e-6f));
    };
    const f32 t0 = 0.0f;
    const f32 t1 = knot(t0, p0, p1);
    const f32 t2 = knot(t1, p1, p2);
    const f32 t3 = knot(t2, p2, p3);

    const f32 t = t1 + (t2 - t1) * u;
    const auto lerpKnot = [](const Vec3& a, const Vec3& b, f32 ta, f32 tb, f32 tt) {
        const f32 denom = tb - ta;
        const f32 w = denom > 1e-6f ? (tt - ta) / denom : 0.0f;
        return a + (b - a) * w;
    };

    const Vec3 a1 = lerpKnot(p0, p1, t0, t1, t);
    const Vec3 a2 = lerpKnot(p1, p2, t1, t2, t);
    const Vec3 a3 = lerpKnot(p2, p3, t2, t3, t);
    const Vec3 b1 = lerpKnot(a1, a2, t0, t2, t);
    const Vec3 b2 = lerpKnot(a2, a3, t1, t3, t);
    return lerpKnot(b1, b2, t1, t2, t);
}

Vec3 Spline::evaluateSegmentDerivative(usize segment, f32 u) const {
    constexpr f32 kEps = 1e-3f;
    const f32 u0 = std::max(0.0f, u - kEps);
    const f32 u1 = std::min(1.0f, u + kEps);
    return (evaluateSegment(segment, u1) - evaluateSegment(segment, u0)) / std::max(u1 - u0, 1e-6f);
}

void Spline::rebuildLengthTable(u32 subdivisionsPerSegment) {
    lut_.clear();
    const usize segs = segmentCount();
    if (segs == 0) {
        return;
    }
    const u32 subs = std::max<u32>(subdivisionsPerSegment, 2u);
    const usize totalSteps = segs * subs;
    lut_.reserve(totalSteps + 1);

    Vec3 prev = samplePosition(0.0f);
    f32 accum = 0.0f;
    lut_.push_back({0.0f, 0.0f});
    for (usize i = 1; i <= totalSteps; ++i) {
        const f32 t = static_cast<f32>(i) / static_cast<f32>(totalSteps);
        const Vec3 cur = samplePosition(t);
        accum += glm::length(cur - prev);
        lut_.push_back({t, accum});
        prev = cur;
    }
}

f32 Spline::length() const {
    if (segmentCount() == 0) {
        return 0.0f;
    }
    if (lut_.empty()) {
        const_cast<Spline*>(this)->rebuildLengthTable();
    }
    return lut_.empty() ? 0.0f : lut_.back().distance;
}

Vec3 Spline::samplePosition(f32 t) const {
    if (points.empty()) {
        return Vec3(0.0f);
    }
    if (points.size() == 1) {
        return points.front();
    }
    const usize segs = segmentCount();
    const f32 clamped = closed ? (t - std::floor(t)) : std::clamp(t, 0.0f, 1.0f);
    const f32 scaled = clamped * static_cast<f32>(segs);
    usize seg = static_cast<usize>(std::floor(scaled));
    f32 localU = scaled - static_cast<f32>(seg);
    if (seg >= segs) {
        seg = segs - 1;
        localU = 1.0f;
    }
    return evaluateSegment(seg, localU);
}

Vec3 Spline::sampleTangent(f32 t) const {
    if (points.size() < 2) {
        return Vec3(0.0f, 0.0f, -1.0f);
    }
    const usize segs = segmentCount();
    const f32 clamped = closed ? (t - std::floor(t)) : std::clamp(t, 0.0f, 1.0f);
    const f32 scaled = clamped * static_cast<f32>(segs);
    usize seg = static_cast<usize>(std::floor(scaled));
    f32 localU = scaled - static_cast<f32>(seg);
    if (seg >= segs) {
        seg = segs - 1;
        localU = 1.0f;
    }
    const Vec3 d = evaluateSegmentDerivative(seg, localU);
    const f32 len = glm::length(d);
    return len > 1e-6f ? (d / len) : Vec3(0.0f, 0.0f, -1.0f);
}

f32 Spline::distanceToParam(f32 distance) const {
    const f32 totalLen = length();
    if (totalLen <= 1e-6f || lut_.size() < 2) {
        return 0.0f;
    }
    f32 d = distance;
    if (closed) {
        d = std::fmod(d, totalLen);
        if (d < 0.0f) {
            d += totalLen;
        }
    } else {
        d = std::clamp(d, 0.0f, totalLen);
    }

    const auto it = std::lower_bound(lut_.begin(), lut_.end(), d,
                                     [](const LengthSample& s, f32 target) {
                                         return s.distance < target;
                                     });
    if (it == lut_.begin()) {
        return lut_.front().t;
    }
    if (it == lut_.end()) {
        return lut_.back().t;
    }
    const LengthSample& hi = *it;
    const LengthSample& lo = *(it - 1);
    const f32 span = hi.distance - lo.distance;
    const f32 alpha = span > 1e-6f ? (d - lo.distance) / span : 0.0f;
    return lo.t + (hi.t - lo.t) * alpha;
}

Vec3 Spline::sampleAtDistance(f32 distance) const {
    return samplePosition(distanceToParam(distance));
}

Vec3 Spline::tangentAtDistance(f32 distance) const {
    return sampleTangent(distanceToParam(distance));
}

f32 Spline::findClosestDistance(const Vec3& worldPoint, u32 samples) const {
    const f32 totalLen = length();
    if (totalLen <= 1e-6f) {
        return 0.0f;
    }
    const u32 n = std::max<u32>(samples, 8u);
    f32 bestDist = 0.0f;
    f32 bestSq = std::numeric_limits<f32>::infinity();
    const f32 step = totalLen / static_cast<f32>(n);

    for (u32 i = 0; i <= n; ++i) {
        const f32 d = static_cast<f32>(i) * step;
        const Vec3 diff = sampleAtDistance(d) - worldPoint;
        const f32 sq = glm::dot(diff, diff);
        if (sq < bestSq) {
            bestSq = sq;
            bestDist = d;
        }
    }

    // Ternary refinement around the best coarse sample.
    f32 lo = std::max(0.0f, bestDist - step);
    f32 hi = std::min(totalLen, bestDist + step);
    for (int iter = 0; iter < 12; ++iter) {
        const f32 m1 = lo + (hi - lo) / 3.0f;
        const f32 m2 = hi - (hi - lo) / 3.0f;
        const Vec3 d1 = sampleAtDistance(m1) - worldPoint;
        const Vec3 d2 = sampleAtDistance(m2) - worldPoint;
        if (glm::dot(d1, d1) < glm::dot(d2, d2)) {
            hi = m2;
        } else {
            lo = m1;
        }
    }
    return 0.5f * (lo + hi);
}

void updateSplineFollowers(ecs::World& world, f32 dt) {
    world.view<SplineFollower, Transform>().each([&](ecs::Entity, SplineFollower& follower, Transform& t) {
        if (!follower.splineEntity.valid() || !world.alive(follower.splineEntity)) {
            return;
        }
        const auto* spline = world.tryGet<Spline>(follower.splineEntity);
        if (spline == nullptr || spline->segmentCount() == 0) {
            return;
        }
        const f32 totalLen = spline->length();
        if (totalLen <= 1e-6f) {
            return;
        }
        if (follower.playing && dt > 0.0f) {
            follower.distance += follower.speed * dt;
            if (follower.loop) {
                follower.distance = std::fmod(follower.distance, totalLen);
                if (follower.distance < 0.0f) {
                    follower.distance += totalLen;
                }
            } else {
                follower.distance = std::clamp(follower.distance, 0.0f, totalLen);
            }
        }

        Vec3 localPos = spline->sampleAtDistance(follower.distance);
        Vec3 localTan = spline->tangentAtDistance(follower.distance);
        if (const auto* wt = world.tryGet<WorldTransform>(follower.splineEntity)) {
            localPos = Vec3(wt->matrix * Vec4(localPos, 1.0f));
            localTan = glm::normalize(Vec3(wt->matrix * Vec4(localTan, 0.0f)));
        }
        t.position = localPos;
        if (follower.orientToTangent && glm::length(localTan) > 1e-5f) {
            const Vec3 up = std::abs(localTan.y) > 0.99f ? Vec3(1.0f, 0.0f, 0.0f) : Vec3(0.0f, 1.0f, 0.0f);
            t.rotation = glm::quatLookAt(localTan, up);
        }
    });
}

}  // namespace phi::scene
