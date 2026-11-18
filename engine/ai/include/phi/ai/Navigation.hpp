#pragma once

#include <phi/core/Math.hpp>
#include <phi/core/Types.hpp>
#include <phi/ecs/World.hpp>

#include <optional>
#include <vector>

namespace phi::ai {

/// Grid-based 2.5D navigation surface with per-cell traversal costs (UE5 UNavArea
/// / NavigationSystem pattern), obstacle baking, 8-directional A* pathfinding,
/// and line-of-sight string-pulling smoothing.
class NavGrid {
public:
    struct Cell {
        u32 x = 0;
        u32 z = 0;
        bool operator==(const Cell&) const = default;
    };

    NavGrid() = default;
    NavGrid(u32 width, u32 depth, f32 cellSize, const Vec3& origin = Vec3(0.0f));

    [[nodiscard]] u32 width() const { return width_; }
    [[nodiscard]] u32 depth() const { return depth_; }
    [[nodiscard]] f32 cellSize() const { return cellSize_; }
    [[nodiscard]] const Vec3& origin() const { return origin_; }

    [[nodiscard]] bool inBounds(i32 x, i32 z) const;
    /// Sets traversal cost multiplier (<= 0 blocks the cell; 1.0 is normal;
    /// > 1.0 represents slower terrain like mud or water).
    void setCost(u32 x, u32 z, f32 cost);
    void setBlocked(u32 x, u32 z, bool blocked = true);
    [[nodiscard]] f32 cost(u32 x, u32 z) const;
    [[nodiscard]] bool isWalkable(u32 x, u32 z) const;

    /// Marks all cells overlapping the world-space AABB [minWorld, maxWorld],
    /// inflated horizontally by `agentRadius`, as blocked (or unblocked).
    void markBoxObstacle(const Vec3& minWorld, const Vec3& maxWorld, f32 agentRadius = 0.0f,
                         bool blocked = true);

    [[nodiscard]] std::optional<Cell> worldToCell(const Vec3& worldPos) const;
    [[nodiscard]] Vec3 cellToWorld(u32 x, u32 z) const;

    /// True when the straight line between `a` and `b` stays entirely on
    /// walkable cells (using exact grid traversal).
    [[nodiscard]] bool hasLineOfSight(Cell a, Cell b) const;

    /// Computes a path in world space from `startWorld` to `goalWorld` using
    /// 8-directional A* (preventing diagonal corner-cutting). When `smooth` is
    /// true, redundant intermediate waypoints with clear line-of-sight are
    /// removed. Returns an empty vector if no path exists.
    [[nodiscard]] std::vector<Vec3> findPath(const Vec3& startWorld, const Vec3& goalWorld,
                                             bool smooth = true) const;

private:
    [[nodiscard]] usize indexOf(u32 x, u32 z) const { return static_cast<usize>(z) * width_ + x; }

    u32 width_ = 0;
    u32 depth_ = 0;
    f32 cellSize_ = 1.0f;
    Vec3 origin_{0.0f};
    std::vector<f32> costs_;  ///< <= 0 blocked, > 0 traversal cost multiplier
};

/// Path-following locomotion component (UE5 UNavMovementComponent / AIController).
struct NavAgent {
    Vec3 destination{0.0f};
    f32 speed = 3.5f;
    f32 stoppingDistance = 0.2f;
    f32 turnSpeed = 10.0f;
    std::vector<Vec3> path;
    usize waypointIndex = 0;
    bool hasPath = false;
    bool arrived = false;
};

/// Plans a path on `grid` from `currentPosition` to `destination` and assigns it
/// to `agent`. Returns true if a valid path was found.
bool setAgentDestination(NavAgent& agent, const NavGrid& grid, const Vec3& currentPosition,
                         const Vec3& destination, bool smooth = true);

/// Advances all entities with `scene::Transform` and `NavAgent` along their
/// planned paths by `dt` seconds.
void updateNavAgents(ecs::World& world, f32 dt);

}  // namespace phi::ai
