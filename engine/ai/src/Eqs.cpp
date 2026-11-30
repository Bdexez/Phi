#include <phi/ai/Eqs.hpp>

#include <phi/ai/Navigation.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace phi::ai {

std::vector<EqsItem> EqsQuery::execute() const {
    if (candidates.empty()) {
        return {};
    }

    std::vector<EqsItem> items;
    items.reserve(candidates.size());
    for (const Vec3& pt : candidates) {
        items.push_back({pt, 0.0f});
    }

    // Pass 1: apply all filtering predicates first so scoring normalizes over valid points only.
    for (const EqsTest& test : tests) {
        if ((test.purpose == EqsTestPurpose::FilterOnly ||
             test.purpose == EqsTestPurpose::FilterAndScore) &&
            test.filter) {
            std::erase_if(items, [&](const EqsItem& item) { return !test.filter(item.location); });
            if (items.empty()) {
                return {};
            }
        }
    }

    // Pass 2: evaluate scoring tests, normalize to [0, 1], and accumulate weighted scores.
    std::vector<f32> rawScores(items.size(), 0.0f);
    for (const EqsTest& test : tests) {
        if ((test.purpose == EqsTestPurpose::ScoreOnly ||
             test.purpose == EqsTestPurpose::FilterAndScore) &&
            test.scorer) {
            f32 minVal = std::numeric_limits<f32>::infinity();
            f32 maxVal = -std::numeric_limits<f32>::infinity();
            for (usize i = 0; i < items.size(); ++i) {
                const f32 v = test.scorer(items[i].location);
                rawScores[i] = v;
                minVal = std::min(minVal, v);
                maxVal = std::max(maxVal, v);
            }
            const f32 span = maxVal - minVal;
            for (usize i = 0; i < items.size(); ++i) {
                f32 normalized = span > 1e-6f ? (rawScores[i] - minVal) / span : 1.0f;
                if (test.inverseScore) {
                    normalized = 1.0f - normalized;
                }
                items[i].score += normalized * test.weight;
            }
        }
    }

    std::stable_sort(items.begin(), items.end(),
                     [](const EqsItem& a, const EqsItem& b) { return a.score > b.score; });
    return items;
}

std::optional<Vec3> EqsQuery::bestLocation() const {
    const std::vector<EqsItem> items = execute();
    if (items.empty()) {
        return std::nullopt;
    }
    return items.front().location;
}

namespace eqs {

std::vector<Vec3> generateDonut(const Vec3& center,
                                f32 innerRadius,
                                f32 outerRadius,
                                u32 rings,
                                u32 pointsPerRing) {
    std::vector<Vec3> pts;
    if (rings == 0 || pointsPerRing == 0) {
        return pts;
    }
    const f32 rMin = std::max(innerRadius, 0.0f);
    const f32 rMax = std::max(outerRadius, rMin);
    pts.reserve(static_cast<usize>(rings) * pointsPerRing);

    for (u32 r = 0; r < rings; ++r) {
        const f32 t = rings == 1 ? 1.0f : static_cast<f32>(r) / static_cast<f32>(rings - 1);
        const f32 radius = rMin + (rMax - rMin) * t;
        for (u32 i = 0; i < pointsPerRing; ++i) {
            const f32 angle = (static_cast<f32>(i) / static_cast<f32>(pointsPerRing)) *
                              (2.0f * std::numbers::pi_v<f32>);
            pts.push_back(center + Vec3(std::cos(angle) * radius, 0.0f, std::sin(angle) * radius));
        }
    }
    return pts;
}

std::vector<Vec3> generateGrid(const Vec3& center, f32 halfExtent, f32 spacing) {
    std::vector<Vec3> pts;
    if (halfExtent < 0.0f || spacing <= 1e-4f) {
        return pts;
    }
    const i32 steps = static_cast<i32>(std::floor(halfExtent / spacing));
    for (i32 gz = -steps; gz <= steps; ++gz) {
        for (i32 gx = -steps; gx <= steps; ++gx) {
            pts.push_back(center +
                          Vec3(static_cast<f32>(gx) * spacing, 0.0f, static_cast<f32>(gz) * spacing));
        }
    }
    return pts;
}

EqsTest distanceTo(const Vec3& target, f32 weight, bool preferCloser, f32 maxDistance) {
    EqsTest t;
    t.name = "DistanceTo";
    t.purpose = (maxDistance < 1e8f) ? EqsTestPurpose::FilterAndScore : EqsTestPurpose::ScoreOnly;
    t.weight = weight;
    t.inverseScore = preferCloser;
    t.filter = [target, maxDistance](const Vec3& pt) {
        return glm::length(pt - target) <= maxDistance;
    };
    t.scorer = [target](const Vec3& pt) { return glm::length(pt - target); };
    return t;
}

EqsTest walkableOnNavGrid(const NavGrid& grid) {
    EqsTest t;
    t.name = "WalkableOnNavGrid";
    t.purpose = EqsTestPurpose::FilterOnly;
    t.filter = [&grid](const Vec3& pt) {
        const auto cell = grid.worldToCell(pt);
        return cell.has_value() && grid.isWalkable(cell->x, cell->z);
    };
    return t;
}

EqsTest visibilityFrom(const Vec3& observerPos,
                       std::function<bool(const Vec3& from, const Vec3& to)> losFn,
                       bool requireVisible,
                       EqsTestPurpose purpose,
                       f32 weight) {
    EqsTest t;
    t.name = "Visibility";
    t.purpose = purpose;
    t.weight = weight;
    t.filter = [observerPos, losFn, requireVisible](const Vec3& pt) {
        const bool vis = losFn ? losFn(observerPos, pt) : true;
        return requireVisible ? vis : !vis;
    };
    t.scorer = [observerPos, losFn, requireVisible](const Vec3& pt) {
        const bool vis = losFn ? losFn(observerPos, pt) : true;
        return (vis == requireVisible) ? 1.0f : 0.0f;
    };
    return t;
}

EqsTest flankBehind(const Vec3& targetPos, const Vec3& targetForward, f32 weight) {
    const f32 fLen = glm::length(targetForward);
    const Vec3 fwd = fLen > 1e-5f ? (targetForward / fLen) : Vec3(0.0f, 0.0f, -1.0f);
    EqsTest t;
    t.name = "FlankBehind";
    t.purpose = EqsTestPurpose::ScoreOnly;
    t.weight = weight;
    t.scorer = [targetPos, fwd](const Vec3& pt) {
        const Vec3 dir = pt - targetPos;
        const f32 len = glm::length(dir);
        if (len < 1e-5f) {
            return 0.0f;
        }
        // Negative dot product means behind the target's forward vector -> higher score.
        return -glm::dot(dir / len, fwd);
    };
    return t;
}

}  // namespace eqs

}  // namespace phi::ai
