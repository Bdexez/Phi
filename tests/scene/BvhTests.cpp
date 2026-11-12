#include <phi/scene/Bvh.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <random>
#include <unordered_set>
#include <vector>

using namespace phi;
using namespace phi::scene;

TEST(DynamicBvh, MatchesBruteForceForAabbSphereAndRayQueries) {
    DynamicBvh bvh(0.2f);
    std::mt19937 rng(1337);
    std::uniform_real_distribution<f32> posDist(-50.0f, 50.0f);
    std::uniform_real_distribution<f32> extDist(0.3f, 2.5f);

    struct Item {
        ecs::Entity entity;
        Aabb bounds;
        DynamicBvh::ProxyId proxy = DynamicBvh::kInvalidProxy;
    };
    std::vector<Item> items;
    items.reserve(500);
    for (u32 i = 0; i < 500; ++i) {
        const Vec3 c(posDist(rng), posDist(rng), posDist(rng));
        const Vec3 e(extDist(rng), extDist(rng), extDist(rng));
        Item item{ecs::Entity{i, 1}, Aabb::fromCenterExtents(c, e)};
        item.proxy = bvh.insert(item.entity, item.bounds);
        items.push_back(item);
    }
    EXPECT_EQ(bvh.size(), 500u);
    EXPECT_TRUE(bvh.validate());

    // Move half of the items and remove a quarter to exercise updates & rotations.
    for (usize i = 0; i < 250; ++i) {
        const Vec3 delta(posDist(rng) * 0.2f, posDist(rng) * 0.2f, posDist(rng) * 0.2f);
        items[i].bounds.min += delta;
        items[i].bounds.max += delta;
        bvh.update(items[i].proxy, items[i].bounds);
    }
    for (usize i = 375; i < 500; ++i) {
        bvh.remove(items[i].proxy);
    }
    items.resize(375);
    EXPECT_EQ(bvh.size(), 375u);
    EXPECT_TRUE(bvh.validate());

    // 1) AABB query must return a superset of every true box overlap (due to fat margin)
    //    and never miss any overlapping entity.
    const Aabb queryBox = Aabb::fromCenterExtents(Vec3(0.0f), Vec3(15.0f));
    std::unordered_set<u32> bvhHits;
    bvh.queryAabb(queryBox, [&](DynamicBvh::ProxyId, ecs::Entity e) { bvhHits.insert(e.index); });
    for (const Item& item : items) {
        if (item.bounds.intersects(queryBox)) {
            EXPECT_TRUE(bvhHits.contains(item.entity.index));
        }
    }

    // 2) Sphere query must never miss any intersecting box.
    const Vec3 sphereCenter(5.0f, -3.0f, 8.0f);
    const f32 sphereRadius = 12.0f;
    std::unordered_set<u32> sphereHits;
    bvh.querySphere(sphereCenter, sphereRadius,
                    [&](DynamicBvh::ProxyId, ecs::Entity e) { sphereHits.insert(e.index); });
    for (const Item& item : items) {
        if (item.bounds.intersectsSphere(sphereCenter, sphereRadius)) {
            EXPECT_TRUE(sphereHits.contains(item.entity.index));
        }
    }

    // 3) Raycast with tightening finds the exact nearest hit compared to brute force!
    for (int r = 0; r < 40; ++r) {
        const Vec3 origin(posDist(rng), posDist(rng), posDist(rng));
        Vec3 dir(posDist(rng), posDist(rng), posDist(rng));
        if (glm::length(dir) < 1e-3f) {
            dir = Vec3(0.0f, 0.0f, -1.0f);
        }
        dir = glm::normalize(dir);
        const Vec3 invDir(1.0f / dir.x, 1.0f / dir.y, 1.0f / dir.z);

        f32 bruteT = 200.0f;
        u32 bruteId = ~0u;
        for (const Item& item : items) {
            if (const auto hit = item.bounds.intersectRay(origin, invDir, bruteT)) {
                if (*hit < bruteT) {
                    bruteT = *hit;
                    bruteId = item.entity.index;
                }
            }
        }

        f32 bvhT = 200.0f;
        u32 bvhId = ~0u;
        bvh.raycast(origin, dir, 200.0f, [&](DynamicBvh::ProxyId, ecs::Entity e, f32) -> f32 {
            if (const auto hit = items[e.index].bounds.intersectRay(origin, invDir, bvhT)) {
                if (*hit < bvhT) {
                    bvhT = *hit;
                    bvhId = e.index;
                }
            }
            return bvhT;
        });

        EXPECT_EQ(bvhId, bruteId);
        EXPECT_NEAR(bvhT, bruteT, 1e-4f);
    }
}

TEST(DynamicBvh, SmallMovesStayInsideFatBoundsWithoutReinsert) {
    DynamicBvh bvh(0.5f);
    const Aabb box = Aabb::fromCenterExtents(Vec3(0.0f), Vec3(1.0f));
    const auto proxy = bvh.insert(ecs::Entity{0, 1}, box);

    // Moving by 0.1 stays inside the 0.5 fat margin -> fast path returns false.
    EXPECT_FALSE(bvh.update(proxy, Aabb::fromCenterExtents(Vec3(0.1f, 0.0f, 0.0f), Vec3(1.0f))));
    // Moving by 2.0 leaves the fat bounds -> triggers reinsert (returns true).
    EXPECT_TRUE(bvh.update(proxy, Aabb::fromCenterExtents(Vec3(2.0f, 0.0f, 0.0f), Vec3(1.0f))));
    EXPECT_TRUE(bvh.validate());
}
