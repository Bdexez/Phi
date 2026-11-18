#include <phi/ai/Navigation.hpp>

#include <phi/scene/Components.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <queue>

namespace phi::ai {
namespace {

constexpr f32 kSqrt2 = 1.41421356237f;

f32 octileHeuristic(u32 ax, u32 az, u32 bx, u32 bz) {
    const f32 dx = std::abs(static_cast<f32>(ax) - static_cast<f32>(bx));
    const f32 dz = std::abs(static_cast<f32>(az) - static_cast<f32>(bz));
    const f32 lo = std::min(dx, dz);
    const f32 hi = std::max(dx, dz);
    return (hi - lo) + kSqrt2 * lo;
}

}  // namespace

NavGrid::NavGrid(u32 width, u32 depth, f32 cellSize, const Vec3& origin)
    : width_(width),
      depth_(depth),
      cellSize_(std::max(cellSize, 1e-3f)),
      origin_(origin),
      costs_(static_cast<usize>(width) * depth, 1.0f) {}

bool NavGrid::inBounds(i32 x, i32 z) const {
    return x >= 0 && z >= 0 && static_cast<u32>(x) < width_ && static_cast<u32>(z) < depth_;
}

void NavGrid::setCost(u32 x, u32 z, f32 cost) {
    if (x < width_ && z < depth_) {
        costs_[indexOf(x, z)] = std::isfinite(cost) ? cost : 0.0f;
    }
}

void NavGrid::setBlocked(u32 x, u32 z, bool blocked) {
    setCost(x, z, blocked ? 0.0f : 1.0f);
}

f32 NavGrid::cost(u32 x, u32 z) const {
    if (x >= width_ || z >= depth_) {
        return 0.0f;
    }
    return costs_[indexOf(x, z)];
}

bool NavGrid::isWalkable(u32 x, u32 z) const {
    return cost(x, z) > 0.0f;
}

void NavGrid::markBoxObstacle(const Vec3& minWorld, const Vec3& maxWorld, f32 agentRadius,
                              bool blocked) {
    if (width_ == 0 || depth_ == 0) {
        return;
    }
    const f32 pad = std::max(agentRadius, 0.0f);
    const f32 minX = std::min(minWorld.x, maxWorld.x) - pad;
    const f32 maxX = std::max(minWorld.x, maxWorld.x) + pad;
    const f32 minZ = std::min(minWorld.z, maxWorld.z) - pad;
    const f32 maxZ = std::max(minWorld.z, maxWorld.z) + pad;

    const i32 x0 = std::clamp<i32>(static_cast<i32>(std::floor((minX - origin_.x) / cellSize_)), 0,
                                   static_cast<i32>(width_) - 1);
    const i32 x1 = std::clamp<i32>(static_cast<i32>(std::floor((maxX - origin_.x) / cellSize_)), 0,
                                   static_cast<i32>(width_) - 1);
    const i32 z0 = std::clamp<i32>(static_cast<i32>(std::floor((minZ - origin_.z) / cellSize_)), 0,
                                   static_cast<i32>(depth_) - 1);
    const i32 z1 = std::clamp<i32>(static_cast<i32>(std::floor((maxZ - origin_.z) / cellSize_)), 0,
                                   static_cast<i32>(depth_) - 1);
    for (i32 z = z0; z <= z1; ++z) {
        for (i32 x = x0; x <= x1; ++x) {
            setBlocked(static_cast<u32>(x), static_cast<u32>(z), blocked);
        }
    }
}

std::optional<NavGrid::Cell> NavGrid::worldToCell(const Vec3& worldPos) const {
    if (width_ == 0 || depth_ == 0) {
        return std::nullopt;
    }
    const i32 x = static_cast<i32>(std::floor((worldPos.x - origin_.x) / cellSize_));
    const i32 z = static_cast<i32>(std::floor((worldPos.z - origin_.z) / cellSize_));
    if (!inBounds(x, z)) {
        return std::nullopt;
    }
    return Cell{static_cast<u32>(x), static_cast<u32>(z)};
}

Vec3 NavGrid::cellToWorld(u32 x, u32 z) const {
    return Vec3(origin_.x + (static_cast<f32>(x) + 0.5f) * cellSize_, origin_.y,
                origin_.z + (static_cast<f32>(z) + 0.5f) * cellSize_);
}

bool NavGrid::hasLineOfSight(Cell a, Cell b) const {
    if (!isWalkable(a.x, a.z) || !isWalkable(b.x, b.z)) {
        return false;
    }
    // Supercover grid traversal so a diagonal ray never squeezes between two blocked corners.
    i32 x0 = static_cast<i32>(a.x);
    i32 z0 = static_cast<i32>(a.z);
    const i32 x1 = static_cast<i32>(b.x);
    const i32 z1 = static_cast<i32>(b.z);
    const i32 dx = std::abs(x1 - x0);
    const i32 dz = std::abs(z1 - z0);
    const i32 sx = x0 < x1 ? 1 : -1;
    const i32 sz = z0 < z1 ? 1 : -1;
    i32 err = dx - dz;

    while (true) {
        if (!inBounds(x0, z0) || !isWalkable(static_cast<u32>(x0), static_cast<u32>(z0))) {
            return false;
        }
        if (x0 == x1 && z0 == z1) {
            return true;
        }
        const i32 e2 = 2 * err;
        const bool stepX = e2 > -dz;
        const bool stepZ = e2 < dx;
        if (stepX && stepZ) {
            // Diagonal step: require both orthogonal neighbors to be walkable (no corner clipping).
            if (!inBounds(x0 + sx, z0) || !isWalkable(static_cast<u32>(x0 + sx), static_cast<u32>(z0)) ||
                !inBounds(x0, z0 + sz) || !isWalkable(static_cast<u32>(x0), static_cast<u32>(z0 + sz))) {
                return false;
            }
        }
        if (stepX) {
            err -= dz;
            x0 += sx;
        }
        if (stepZ) {
            err += dx;
            z0 += sz;
        }
    }
}

std::vector<Vec3> NavGrid::findPath(const Vec3& startWorld, const Vec3& goalWorld, bool smooth) const {
    const auto startOpt = worldToCell(startWorld);
    const auto goalOpt = worldToCell(goalWorld);
    if (!startOpt || !goalOpt) {
        return {};
    }
    const Cell start = *startOpt;
    const Cell goal = *goalOpt;
    if (!isWalkable(start.x, start.z) || !isWalkable(goal.x, goal.z)) {
        return {};
    }
    if (start == goal) {
        return {Vec3(goalWorld.x, origin_.y, goalWorld.z)};
    }

    const usize total = static_cast<usize>(width_) * depth_;
    constexpr u32 kNone = ~u32{0};
    std::vector<f32> gScore(total, std::numeric_limits<f32>::infinity());
    std::vector<u32> cameFrom(total, kNone);
    std::vector<u8> closed(total, 0);

    struct OpenEntry {
        f32 f = 0.0f;
        u32 idx = 0;
        bool operator>(const OpenEntry& other) const { return f > other.f; }
    };
    std::priority_queue<OpenEntry, std::vector<OpenEntry>, std::greater<OpenEntry>> open;

    const u32 startIdx = static_cast<u32>(indexOf(start.x, start.z));
    const u32 goalIdx = static_cast<u32>(indexOf(goal.x, goal.z));
    gScore[startIdx] = 0.0f;
    open.push({octileHeuristic(start.x, start.z, goal.x, goal.z), startIdx});

    static constexpr std::array<std::pair<i32, i32>, 8> kDirs = {{
        {1, 0}, {-1, 0}, {0, 1}, {0, -1},
        {1, 1}, {1, -1}, {-1, 1}, {-1, -1},
    }};

    bool found = false;
    while (!open.empty()) {
        const u32 current = open.top().idx;
        open.pop();
        if (closed[current] != 0) {
            continue;
        }
        closed[current] = 1;
        if (current == goalIdx) {
            found = true;
            break;
        }
        const i32 cx = static_cast<i32>(current % width_);
        const i32 cz = static_cast<i32>(current / width_);

        for (const auto& [dx, dz] : kDirs) {
            const i32 nx = cx + dx;
            const i32 nz = cz + dz;
            if (!inBounds(nx, nz)) {
                continue;
            }
            const u32 ux = static_cast<u32>(nx);
            const u32 uz = static_cast<u32>(nz);
            const f32 cellCost = cost(ux, uz);
            if (cellCost <= 0.0f) {
                continue;
            }
            // Prevent diagonal corner-cutting around blocked cells.
            if (dx != 0 && dz != 0) {
                if (!isWalkable(static_cast<u32>(cx + dx), static_cast<u32>(cz)) ||
                    !isWalkable(static_cast<u32>(cx), static_cast<u32>(cz + dz))) {
                    continue;
                }
            }
            const u32 nextIdx = static_cast<u32>(indexOf(ux, uz));
            if (closed[nextIdx] != 0) {
                continue;
            }
            const f32 stepCost = (dx != 0 && dz != 0 ? kSqrt2 : 1.0f) * cellCost;
            const f32 tentativeG = gScore[current] + stepCost;
            if (tentativeG < gScore[nextIdx]) {
                cameFrom[nextIdx] = current;
                gScore[nextIdx] = tentativeG;
                open.push({tentativeG + octileHeuristic(ux, uz, goal.x, goal.z), nextIdx});
            }
        }
    }

    if (!found) {
        return {};
    }

    std::vector<Cell> cells;
    for (u32 cur = goalIdx; cur != kNone; cur = cameFrom[cur]) {
        cells.push_back({cur % width_, cur / width_});
        if (cur == startIdx) {
            break;
        }
    }
    std::reverse(cells.begin(), cells.end());

    // String-pulling / line-of-sight smoothing: keep only essential turning corners
    // when cells have uniform normal cost (avoid skipping around high-cost terrain).
    if (smooth && cells.size() > 2) {
        bool uniformCost = true;
        for (const Cell& c : cells) {
            if (std::abs(cost(c.x, c.z) - 1.0f) > 1e-4f) {
                uniformCost = false;
                break;
            }
        }
        if (uniformCost) {
            std::vector<Cell> smoothed;
            smoothed.push_back(cells.front());
            usize anchor = 0;
            while (anchor + 1 < cells.size()) {
                usize furthest = anchor + 1;
                for (usize probe = cells.size() - 1; probe > anchor + 1; --probe) {
                    if (hasLineOfSight(cells[anchor], cells[probe])) {
                        furthest = probe;
                        break;
                    }
                }
                smoothed.push_back(cells[furthest]);
                anchor = furthest;
            }
            cells = std::move(smoothed);
        }
    }

    std::vector<Vec3> path;
    path.reserve(cells.size());
    for (usize i = 0; i < cells.size(); ++i) {
        if (i + 1 == cells.size()) {
            path.push_back(Vec3(goalWorld.x, origin_.y, goalWorld.z));
        } else {
            path.push_back(cellToWorld(cells[i].x, cells[i].z));
        }
    }
    return path;
}

bool setAgentDestination(NavAgent& agent, const NavGrid& grid, const Vec3& currentPosition,
                         const Vec3& destination, bool smooth) {
    agent.destination = destination;
    agent.path = grid.findPath(currentPosition, destination, smooth);
    agent.waypointIndex = 0;
    agent.hasPath = !agent.path.empty();
    agent.arrived = false;
    // Skip starting cell center if the agent is already right on top of it and more waypoints follow.
    if (agent.path.size() > 1) {
        const Vec2 diff(agent.path[0].x - currentPosition.x, agent.path[0].z - currentPosition.z);
        if (glm::dot(diff, diff) < 0.25f * grid.cellSize() * grid.cellSize()) {
            agent.waypointIndex = 1;
        }
    }
    return agent.hasPath;
}

void updateNavAgents(ecs::World& world, f32 dt) {
    if (dt <= 0.0f) {
        return;
    }
    world.view<scene::Transform, NavAgent>().each([dt](scene::Transform& transform, NavAgent& agent) {
        if (!agent.hasPath || agent.arrived || agent.waypointIndex >= agent.path.size()) {
            return;
        }
        f32 budget = std::max(agent.speed, 0.0f) * dt;
        while (budget > 1e-6f && agent.waypointIndex < agent.path.size()) {
            const Vec3& target = agent.path[agent.waypointIndex];
            const Vec3 delta(target.x - transform.position.x, 0.0f, target.z - transform.position.z);
            const f32 dist = glm::length(delta);
            const bool isLast = (agent.waypointIndex + 1 == agent.path.size());
            const f32 reach = isLast ? std::max(agent.stoppingDistance, 1e-4f) : 0.05f;
            if (dist <= reach) {
                ++agent.waypointIndex;
                if (agent.waypointIndex >= agent.path.size()) {
                    agent.arrived = true;
                    break;
                }
                continue;
            }
            const Vec3 dir = delta / dist;
            const f32 step = std::min(budget, dist);
            transform.position.x += dir.x * step;
            transform.position.z += dir.z * step;
            budget -= step;

            // Smoothly orient forward (-Z) toward movement direction around +Y.
            const f32 yaw = std::atan2(-dir.x, -dir.z);
            const Quat desiredRot = glm::angleAxis(yaw, Vec3(0.0f, 1.0f, 0.0f));
            const f32 alpha = agent.turnSpeed > 0.0f ? (1.0f - std::exp(-agent.turnSpeed * dt)) : 1.0f;
            transform.rotation = glm::slerp(transform.rotation, desiredRot, std::clamp(alpha, 0.0f, 1.0f));
        }
    });
}

}  // namespace phi::ai
