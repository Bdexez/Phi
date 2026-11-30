#include <gtest/gtest.h>

#include <phi/ai/Eqs.hpp>
#include <phi/ai/Navigation.hpp>

using namespace phi;
using namespace phi::ai;

TEST(Eqs, FindsNearestWalkableCoverSpotHiddenFromEnemy) {
    NavGrid grid(20, 20, 1.0f, Vec3(-10.0f, 0.0f, -10.0f));
    // Wall running along z = 0 from x = -5 to x = 5.
    grid.markBoxObstacle(Vec3(-5.0f, -1.0f, -0.4f), Vec3(5.0f, 3.0f, 0.4f));

    const Vec3 enemyPos(0.0f, 1.0f, -4.0f);
    const Vec3 agentPos(0.0f, 0.0f, 3.0f);

    // Points with z > 0.5 and |x| <= 5 are hidden behind the wall from enemyPos (z = -4).
    const auto losCheck = [](const Vec3& from, const Vec3& to) {
        const bool wallBetween = (from.z < 0.0f && to.z > 0.5f && std::abs(to.x) <= 5.0f);
        return !wallBetween;
    };

    EqsQuery query;
    query.candidates = eqs::generateGrid(Vec3(0.0f, 0.0f, 0.0f), 6.0f, 1.0f);
    query.tests.push_back(eqs::walkableOnNavGrid(grid));
    query.tests.push_back(eqs::visibilityFrom(enemyPos, losCheck, /*requireVisible=*/false));
    query.tests.push_back(eqs::distanceTo(agentPos, /*weight=*/1.0f, /*preferCloser=*/true));

    const auto best = query.bestLocation();
    ASSERT_TRUE(best.has_value());
    // Closest hidden walkable grid point to agentPos (0, 0, 3) is (0, 0, 3)!
    EXPECT_NEAR(best->x, 0.0f, 0.01f);
    EXPECT_NEAR(best->z, 3.0f, 0.01f);
}

TEST(Eqs, DonutGeneratorAndFlankBehindSelectsRearPosition) {
    const Vec3 targetPos(0.0f, 0.0f, 0.0f);
    const Vec3 targetForward(0.0f, 0.0f, -1.0f);  // facing -Z, so +Z is behind!

    EqsQuery query;
    query.candidates = eqs::generateDonut(targetPos, 2.0f, 4.0f, 2, 8);
    query.tests.push_back(eqs::flankBehind(targetPos, targetForward, 2.0f));
    query.tests.push_back(eqs::distanceTo(targetPos, 0.5f, /*preferCloser=*/true));

    const auto best = query.bestLocation();
    ASSERT_TRUE(best.has_value());
    // Best flanking spot is directly behind target (+Z) at inner radius (2.0m).
    EXPECT_NEAR(best->x, 0.0f, 0.05f);
    EXPECT_NEAR(best->z, 2.0f, 0.05f);
}
