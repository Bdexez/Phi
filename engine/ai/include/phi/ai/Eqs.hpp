#pragma once

#include <phi/core/Math.hpp>
#include <phi/core/Types.hpp>

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace phi::ai {

class NavGrid;

/// Evaluated spatial query candidate (UE5 FEnvQueryItem).
struct EqsItem {
    Vec3 location{0.0f};
    f32 score = 0.0f;
};

enum class EqsTestPurpose : u8 {
    FilterOnly,
    ScoreOnly,
    FilterAndScore,
};

/// Single filter/scoring test in an Environment Query (UE5 UEnvQueryTest).
struct EqsTest {
    std::string name;
    EqsTestPurpose purpose = EqsTestPurpose::ScoreOnly;
    f32 weight = 1.0f;
    bool inverseScore = false;  ///< When true, lower raw values yield higher normalized scores.
    std::function<bool(const Vec3&)> filter;
    std::function<f32(const Vec3&)> scorer;
};

/// Environment Query System runner (UE5 UEnvQuery): filters candidate points and
/// ranks survivors by normalized weighted test scores.
class EqsQuery {
public:
    std::vector<Vec3> candidates;
    std::vector<EqsTest> tests;

    /// Evaluates all tests and returns surviving items sorted by descending score.
    [[nodiscard]] std::vector<EqsItem> execute() const;

    /// Convenience helper returning the highest-scoring surviving location, if any.
    [[nodiscard]] std::optional<Vec3> bestLocation() const;
};

namespace eqs {

/// Generates concentric ring points around `center` in the XZ plane (UE5 Donut generator).
[[nodiscard]] std::vector<Vec3> generateDonut(const Vec3& center,
                                              f32 innerRadius,
                                              f32 outerRadius,
                                              u32 rings,
                                              u32 pointsPerRing);

/// Generates a uniform XZ grid around `center` (UE5 SimpleGrid generator).
[[nodiscard]] std::vector<Vec3> generateGrid(const Vec3& center, f32 halfExtent, f32 spacing);

/// Scores candidates by distance to `target` (optionally filtering out points beyond `maxDistance`).
[[nodiscard]] EqsTest distanceTo(const Vec3& target,
                                 f32 weight = 1.0f,
                                 bool preferCloser = true,
                                 f32 maxDistance = 1e9f);

/// Filter-only test rejecting points that fall on blocked NavGrid cells.
[[nodiscard]] EqsTest walkableOnNavGrid(const NavGrid& grid);

/// Filters or scores candidates by line-of-sight visibility from `observerPos`.
/// Use `requireVisible = false` to find cover spots hidden from an enemy.
[[nodiscard]] EqsTest visibilityFrom(const Vec3& observerPos,
                                     std::function<bool(const Vec3& from, const Vec3& to)> losFn,
                                     bool requireVisible,
                                     EqsTestPurpose purpose = EqsTestPurpose::FilterOnly,
                                     f32 weight = 1.0f);

/// Scores candidates higher when they lie behind `targetPos` relative to `targetForward`.
[[nodiscard]] EqsTest flankBehind(const Vec3& targetPos,
                                  const Vec3& targetForward,
                                  f32 weight = 1.0f);

}  // namespace eqs

}  // namespace phi::ai
