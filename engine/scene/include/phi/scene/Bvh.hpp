#pragma once

#include <phi/core/Math.hpp>
#include <phi/core/Types.hpp>
#include <phi/ecs/Entity.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <optional>
#include <span>
#include <vector>

namespace phi::scene {

/// Axis-aligned bounding box in world or local space.
struct Aabb {
    Vec3 min{std::numeric_limits<f32>::infinity()};
    Vec3 max{-std::numeric_limits<f32>::infinity()};

    [[nodiscard]] static Aabb fromCenterExtents(const Vec3& center, const Vec3& halfExtents) {
        return {center - halfExtents, center + halfExtents};
    }

    [[nodiscard]] bool valid() const { return min.x <= max.x && min.y <= max.y && min.z <= max.z; }
    [[nodiscard]] Vec3 center() const { return (min + max) * 0.5f; }
    [[nodiscard]] Vec3 extents() const { return (max - min) * 0.5f; }

    [[nodiscard]] f32 surfaceArea() const {
        const Vec3 d = max - min;
        return 2.0f * (d.x * d.y + d.y * d.z + d.z * d.x);
    }

    [[nodiscard]] Aabb expanded(f32 margin) const {
        return {min - Vec3(margin), max + Vec3(margin)};
    }

    [[nodiscard]] static Aabb merged(const Aabb& a, const Aabb& b) {
        return {glm::min(a.min, b.min), glm::max(a.max, b.max)};
    }

    [[nodiscard]] bool contains(const Aabb& other) const {
        return min.x <= other.min.x && min.y <= other.min.y && min.z <= other.min.z &&
               max.x >= other.max.x && max.y >= other.max.y && max.z >= other.max.z;
    }

    [[nodiscard]] bool intersects(const Aabb& other) const {
        return min.x <= other.max.x && max.x >= other.min.x &&
               min.y <= other.max.y && max.y >= other.min.y &&
               min.z <= other.max.z && max.z >= other.min.z;
    }

    [[nodiscard]] bool intersectsSphere(const Vec3& sphereCenter, f32 radius) const {
        const Vec3 closest = glm::clamp(sphereCenter, min, max);
        const Vec3 delta = sphereCenter - closest;
        return glm::dot(delta, delta) <= radius * radius;
    }

    /// Slab ray-AABB intersection returning entry distance in [0, maxDistance], or nullopt.
    [[nodiscard]] std::optional<f32> intersectRay(const Vec3& origin, const Vec3& invDir,
                                                  f32 maxDistance) const {
        const Vec3 t0 = (min - origin) * invDir;
        const Vec3 t1 = (max - origin) * invDir;
        const Vec3 tMin = glm::min(t0, t1);
        const Vec3 tMax = glm::max(t0, t1);
        const f32 tEnter = std::max({tMin.x, tMin.y, tMin.z, 0.0f});
        const f32 tExit = std::min({tMax.x, tMax.y, tMax.z, maxDistance});
        if (tEnter <= tExit) {
            return tEnter;
        }
        return std::nullopt;
    }

    /// Conservative AABB test against 6 inward-pointing frustum planes (dot(xyz, p) + w >= 0).
    [[nodiscard]] bool intersectsFrustum(std::span<const Vec4, 6> planes) const {
        for (const Vec4& plane : planes) {
            const Vec3 p(plane.x >= 0.0f ? max.x : min.x,
                         plane.y >= 0.0f ? max.y : min.y,
                         plane.z >= 0.0f ? max.z : min.z);
            if (plane.x * p.x + plane.y * p.y + plane.z * p.z + plane.w < 0.0f) {
                return false;
            }
        }
        return true;
    }
};

/// Dynamic AABB Bounding Volume Hierarchy (SAH insertion + AVL rotations + fat
/// AABBs) for O(log N) spatial overlap, frustum culling, and ray queries.
class DynamicBvh {
public:
    using ProxyId = i32;
    static constexpr ProxyId kInvalidProxy = -1;

    explicit DynamicBvh(f32 fatMargin = 0.1f) : fatMargin_(std::max(fatMargin, 0.0f)) {}

    /// Inserts an entity with `bounds` and returns its proxy handle.
    [[nodiscard]] ProxyId insert(ecs::Entity entity, const Aabb& bounds);

    /// Removes a previously inserted proxy.
    void remove(ProxyId proxy);

    /// Updates a proxy's bounds. Returns true if the node was reinserted
    /// (fast-path returns false when `bounds` still fits inside the fat AABB).
    bool update(ProxyId proxy, const Aabb& bounds);

    /// Clears all nodes from the tree.
    void clear();

    [[nodiscard]] usize size() const { return leafCount_; }
    [[nodiscard]] bool empty() const { return leafCount_ == 0; }
    [[nodiscard]] ecs::Entity entityOf(ProxyId proxy) const;
    [[nodiscard]] const Aabb& fatBounds(ProxyId proxy) const;

    /// Invokes `fn(ProxyId, ecs::Entity)` for every leaf overlapping `bounds`.
    /// Returning false from `fn` stops traversal early (void callbacks visit all).
    template <class Fn>
    void queryAabb(const Aabb& bounds, Fn&& fn) const {
        if (root_ == kInvalidProxy) {
            return;
        }
        std::array<i32, 256> stack{};
        std::vector<i32> overflow;
        usize sp = 0;
        const auto push = [&](i32 idx) {
            if (sp < stack.size()) {
                stack[sp++] = idx;
            } else {
                overflow.push_back(idx);
            }
        };
        const auto pop = [&]() -> i32 {
            if (!overflow.empty()) {
                const i32 v = overflow.back();
                overflow.pop_back();
                return v;
            }
            return stack[--sp];
        };
        push(root_);
        while (sp > 0 || !overflow.empty()) {
            const i32 idx = pop();
            const Node& node = nodes_[static_cast<usize>(idx)];
            if (!node.bounds.intersects(bounds)) {
                continue;
            }
            if (node.isLeaf()) {
                if constexpr (std::is_same_v<std::invoke_result_t<Fn, ProxyId, ecs::Entity>, bool>) {
                    if (!fn(idx, node.entity)) {
                        return;
                    }
                } else {
                    fn(idx, node.entity);
                }
            } else {
                push(node.left);
                push(node.right);
            }
        }
    }

    /// Invokes `fn(ProxyId, ecs::Entity)` for every leaf intersecting the sphere.
    template <class Fn>
    void querySphere(const Vec3& center, f32 radius, Fn&& fn) const {
        if (root_ == kInvalidProxy || radius < 0.0f) {
            return;
        }
        std::vector<i32> stack;
        stack.reserve(64);
        stack.push_back(root_);
        while (!stack.empty()) {
            const i32 idx = stack.back();
            stack.pop_back();
            const Node& node = nodes_[static_cast<usize>(idx)];
            if (!node.bounds.intersectsSphere(center, radius)) {
                continue;
            }
            if (node.isLeaf()) {
                if constexpr (std::is_same_v<std::invoke_result_t<Fn, ProxyId, ecs::Entity>, bool>) {
                    if (!fn(idx, node.entity)) {
                        return;
                    }
                } else {
                    fn(idx, node.entity);
                }
            } else {
                stack.push_back(node.left);
                stack.push_back(node.right);
            }
        }
    }

    /// Invokes `fn(ProxyId, ecs::Entity)` for every leaf intersecting the 6 frustum planes.
    template <class Fn>
    void queryFrustum(std::span<const Vec4, 6> planes, Fn&& fn) const {
        if (root_ == kInvalidProxy) {
            return;
        }
        std::vector<i32> stack;
        stack.reserve(64);
        stack.push_back(root_);
        while (!stack.empty()) {
            const i32 idx = stack.back();
            stack.pop_back();
            const Node& node = nodes_[static_cast<usize>(idx)];
            if (!node.bounds.intersectsFrustum(planes)) {
                continue;
            }
            if (node.isLeaf()) {
                fn(idx, node.entity);
            } else {
                stack.push_back(node.left);
                stack.push_back(node.right);
            }
        }
    }

    /// Traverses leaves hit by the ray in near-to-far order. `fn(ProxyId, ecs::Entity, f32 boxT)`
    /// returns an updated maximum distance (e.g., exact hit distance) to tighten pruning!
    template <class Fn>
    void raycast(const Vec3& origin, const Vec3& direction, f32 maxDistance, Fn&& fn) const {
        if (root_ == kInvalidProxy || maxDistance < 0.0f) {
            return;
        }
        const auto safeInv = [](f32 d) {
            return std::abs(d) > 1e-12f ? (1.0f / d) : (d < 0.0f ? -1e30f : 1e30f);
        };
        const Vec3 invDir(safeInv(direction.x), safeInv(direction.y), safeInv(direction.z));

        const auto rootHit = nodes_[static_cast<usize>(root_)].bounds.intersectRay(origin, invDir, maxDistance);
        if (!rootHit) {
            return;
        }

        f32 bestT = maxDistance;
        std::vector<std::pair<i32, f32>> stack;
        stack.reserve(64);
        stack.emplace_back(root_, *rootHit);
        while (!stack.empty()) {
            const auto [idx, entryT] = stack.back();
            stack.pop_back();
            if (entryT > bestT) {
                continue;
            }
            const Node& node = nodes_[static_cast<usize>(idx)];
            if (node.isLeaf()) {
                const f32 nextMax = fn(idx, node.entity, entryT);
                bestT = std::min(bestT, nextMax);
            } else {
                const auto hitL = nodes_[static_cast<usize>(node.left)].bounds.intersectRay(origin, invDir, bestT);
                const auto hitR = nodes_[static_cast<usize>(node.right)].bounds.intersectRay(origin, invDir, bestT);
                if (hitL && hitR) {
                    // Push farther child first so nearer child is popped first.
                    if (*hitL < *hitR) {
                        stack.emplace_back(node.right, *hitR);
                        stack.emplace_back(node.left, *hitL);
                    } else {
                        stack.emplace_back(node.left, *hitL);
                        stack.emplace_back(node.right, *hitR);
                    }
                } else if (hitL) {
                    stack.emplace_back(node.left, *hitL);
                } else if (hitR) {
                    stack.emplace_back(node.right, *hitR);
                }
            }
        }
    }

    /// Validates internal tree invariants (parent links, bounding containment, heights).
    [[nodiscard]] bool validate() const;

private:
    struct Node {
        Aabb bounds;
        ecs::Entity entity;
        i32 parent = kInvalidProxy;  ///< Also next-free index when on free list.
        i32 left = kInvalidProxy;
        i32 right = kInvalidProxy;
        i32 height = -1;  ///< 0 for leaf, -1 for free node.

        [[nodiscard]] bool isLeaf() const { return left == kInvalidProxy; }
    };

    [[nodiscard]] i32 allocateNode();
    void freeNode(i32 index);
    void insertLeaf(i32 leaf);
    void removeLeaf(i32 leaf);
    [[nodiscard]] i32 findBestSibling(const Aabb& leafBounds) const;
    [[nodiscard]] i32 balance(i32 index);

    f32 fatMargin_ = 0.1f;
    i32 root_ = kInvalidProxy;
    i32 freeList_ = kInvalidProxy;
    usize leafCount_ = 0;
    std::vector<Node> nodes_;
};

}  // namespace phi::scene
