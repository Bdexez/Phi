#include <phi/ai/Navigation.hpp>
#include <phi/scene/Scene.hpp>

#include <gtest/gtest.h>

using namespace phi;
using namespace phi::ai;

TEST(AiNavigation, FindsShortestPathAroundWallAndSmoothsWaypoints) {
    // 10 x 10 grid, 1m cells, origin at (0, 0, 0).
    NavGrid grid(10, 10, 1.0f, Vec3(0.0f));
    // Vertical wall blocking x = 5 for z in [0, 7], leaving a gap at z = 8..9.
    grid.markBoxObstacle(Vec3(5.0f, 0.0f, 0.0f), Vec3(5.9f, 2.0f, 7.9f));

    const Vec3 start(1.5f, 0.0f, 1.5f);
    const Vec3 goal(8.5f, 0.0f, 1.5f);
    const std::vector<Vec3> raw = grid.findPath(start, goal, false);
    const std::vector<Vec3> smooth = grid.findPath(start, goal, true);

    ASSERT_FALSE(raw.empty());
    ASSERT_FALSE(smooth.empty());
    EXPECT_LT(smooth.size(), raw.size());  // string-pulling removes redundant grid steps
    EXPECT_EQ(smooth.back(), goal);

    // Every raw cell along the path must be walkable (never tunnels through the wall).
    for (const Vec3& p : raw) {
        const auto cell = grid.worldToCell(p);
        ASSERT_TRUE(cell.has_value());
        EXPECT_TRUE(grid.isWalkable(cell->x, cell->z));
    }

    // Blocking the remaining gap makes the goal unreachable.
    grid.setBlocked(5, 8, true);
    grid.setBlocked(5, 9, true);
    EXPECT_TRUE(grid.findPath(start, goal).empty());
}

TEST(AiNavigation, RespectsHighCostTerrainAndSteersNavAgentToGoal) {
    NavGrid grid(8, 5, 1.0f, Vec3(0.0f));
    // Make the straight middle lane (z = 2, x = 2..5) expensive mud (cost 10).
    for (u32 x = 2; x <= 5; ++x) {
        grid.setCost(x, 2, 10.0f);
    }
    const std::vector<Vec3> path = grid.findPath(Vec3(0.5f, 0.0f, 2.5f), Vec3(7.5f, 0.0f, 2.5f), false);
    ASSERT_FALSE(path.empty());
    // Agent should route around the mud instead of paying 40 cost straight through it.
    bool leftMiddleLane = false;
    for (const Vec3& wp : path) {
        if (std::abs(wp.z - 2.5f) > 0.5f) {
            leftMiddleLane = true;
        }
    }
    EXPECT_TRUE(leftMiddleLane);

    // Steer an ECS NavAgent along a path around a wall and verify arrival.
    NavGrid room(10, 10, 1.0f, Vec3(0.0f));
    room.markBoxObstacle(Vec3(4.0f, 0.0f, 0.0f), Vec3(4.9f, 2.0f, 5.9f));

    scene::Scene level("nav");
    const ecs::Entity npc = level.createEntity("Guard");
    level.world().get<scene::Transform>(npc).position = Vec3(1.5f, 0.0f, 2.5f);
    NavAgent& agent = level.world().emplace<NavAgent>(npc);
    agent.speed = 4.0f;
    agent.stoppingDistance = 0.15f;

    const Vec3 goal(8.5f, 0.0f, 2.5f);
    ASSERT_TRUE(setAgentDestination(agent, room, level.world().get<scene::Transform>(npc).position, goal));

    for (int i = 0; i < 400 && !agent.arrived; ++i) {
        updateNavAgents(level.world(), 1.0f / 60.0f);
    }
    EXPECT_TRUE(agent.arrived);
    EXPECT_LT(glm::distance(level.world().get<scene::Transform>(npc).position, goal), 0.25f);
}
