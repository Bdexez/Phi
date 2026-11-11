#include <phi/ecs/World.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <memory>
#include <set>
#include <string>
#include <type_traits>
#include <vector>

using namespace phi;
using namespace phi::ecs;

namespace {
struct Position {
    float x = 0, y = 0;
};
struct Velocity {
    float x = 0, y = 0;
};
struct Tag {};
struct Label {
    std::string text;
};
struct Handle {  // move-only
    std::unique_ptr<int> value;
};
struct Inventory {  // claims to be copyable, cannot be
    std::vector<std::unique_ptr<int>> items;
};
}  // namespace

template <>
struct phi::ecs::Cloneable<Inventory> : std::false_type {};

TEST(World, CreateDestroyAndGenerations) {
    World world;
    const Entity a = world.create();
    const Entity b = world.create();
    EXPECT_NE(a, b);
    EXPECT_TRUE(world.alive(a));
    EXPECT_EQ(world.entityCount(), 2u);

    world.destroy(a);
    EXPECT_FALSE(world.alive(a));
    EXPECT_EQ(world.entityCount(), 1u);

    const Entity c = world.create();  // reuses a's slot
    EXPECT_EQ(c.index, a.index);
    EXPECT_NE(c.generation, a.generation);
    EXPECT_FALSE(world.alive(a));
    EXPECT_TRUE(world.alive(c));

    world.destroy(a);  // stale handle: no effect
    EXPECT_TRUE(world.alive(c));
    EXPECT_FALSE(world.alive(Entity{}));
}

TEST(World, ComponentsLifecycle) {
    World world;
    const Entity e = world.create();

    world.emplace<Position>(e, 1.0f, 2.0f);
    EXPECT_TRUE(world.has<Position>(e));
    EXPECT_FALSE((world.has<Position, Velocity>(e)));
    EXPECT_FLOAT_EQ(world.get<Position>(e).y, 2.0f);

    world.emplace<Position>(e, 5.0f, 6.0f);  // replace
    EXPECT_FLOAT_EQ(world.get<Position>(e).x, 5.0f);

    EXPECT_EQ(world.tryGet<Velocity>(e), nullptr);
    world.remove<Position>(e);
    EXPECT_FALSE(world.has<Position>(e));
}

TEST(World, DestroyRemovesComponentsAndKeepsOthersIntact) {
    World world;
    const Entity a = world.create();
    const Entity b = world.create();
    const Entity c = world.create();
    world.emplace<Label>(a, "a");
    world.emplace<Label>(b, "b");
    world.emplace<Label>(c, "c");

    world.destroy(a);  // swap-and-pop moves c's component into a's slot

    EXPECT_EQ(world.get<Label>(b).text, "b");
    EXPECT_EQ(world.get<Label>(c).text, "c");
    EXPECT_EQ(world.view<Label>().count(), 2u);

    const Entity reused = world.create();
    EXPECT_FALSE(world.has<Label>(reused));  // no component leaks to the new entity
}

TEST(World, ViewIteratesEntitiesWithAllComponents) {
    World world;
    const Entity moving = world.create();
    world.emplace<Position>(moving, 0.0f, 0.0f);
    world.emplace<Velocity>(moving, 1.0f, 2.0f);

    const Entity still = world.create();
    world.emplace<Position>(still, 10.0f, 10.0f);

    int visited = 0;
    world.view<Position, Velocity>().each([&](Entity entity, Position& p, Velocity& v) {
        EXPECT_EQ(entity, moving);
        p.x += v.x;
        p.y += v.y;
        ++visited;
    });

    EXPECT_EQ(visited, 1);
    EXPECT_FLOAT_EQ(world.get<Position>(moving).y, 2.0f);
    EXPECT_FLOAT_EQ(world.get<Position>(still).x, 10.0f);

    // The callback may omit the entity parameter.
    int count = 0;
    world.view<Position>().each([&](Position&) { ++count; });
    EXPECT_EQ(count, 2);
}

TEST(World, EntitiesCanBeDestroyedWhileIterating) {
    World world;
    std::set<u32> expected;
    for (int i = 0; i < 100; ++i) {
        const Entity e = world.create();
        world.emplace<Tag>(e);
        world.emplace<Position>(e, static_cast<float>(i), 0.0f);
        if (i % 2 == 1) {
            expected.insert(e.index);
        }
    }

    int visited = 0;
    world.view<Tag, Position>().each([&](Entity entity, Tag&, Position& p) {
        ++visited;
        if (static_cast<int>(p.x) % 2 == 0) {
            world.destroy(entity);
        }
    });
    EXPECT_EQ(visited, 100);  // each entity seen exactly once

    std::set<u32> remaining;
    world.view<Tag>().each([&](Entity entity, Tag&) { remaining.insert(entity.index); });
    EXPECT_EQ(remaining, expected);
}

TEST(World, ClearInvalidatesEverything) {
    World world;
    const Entity e = world.create();
    world.emplace<Position>(e);
    world.clear();

    EXPECT_FALSE(world.alive(e));
    EXPECT_EQ(world.entityCount(), 0u);
    EXPECT_EQ(world.view<Position>().count(), 0u);

    const Entity fresh = world.create();
    EXPECT_TRUE(world.alive(fresh));
    EXPECT_FALSE(world.has<Position>(fresh));
}

TEST(World, ConstViewsAndQueries) {
    World world;
    const Entity a = world.create();
    const Entity b = world.create();
    world.emplace<Position>(a, 1.0f, 2.0f);
    world.emplace<Velocity>(a, 3.0f, 4.0f);
    world.emplace<Position>(b, 5.0f, 6.0f);

    // Read-only components arrive as const references.
    float sum = 0.0f;
    world.view<const Position, Velocity>().each([&](const Position& p, Velocity& v) {
        static_assert(std::is_const_v<std::remove_reference_t<decltype(p)>>);
        v.x += p.x;
        sum += p.y;
    });
    EXPECT_FLOAT_EQ(sum, 2.0f);
    EXPECT_FLOAT_EQ(world.get<Velocity>(a).x, 4.0f);
    EXPECT_EQ(world.view<const Position>().count(), 2u);

    // Queries work through a const world.
    const World& readOnly = world;
    EXPECT_TRUE((readOnly.has<Position, Velocity>(a)));
    EXPECT_FALSE(readOnly.has<Velocity>(b));
    EXPECT_FALSE(readOnly.has<Label>(a));  // never stored anywhere
    EXPECT_FLOAT_EQ(readOnly.get<Position>(b).x, 5.0f);
    ASSERT_NE(readOnly.tryGet<Position>(a), nullptr);
    EXPECT_EQ(readOnly.tryGet<Label>(a), nullptr);
    EXPECT_EQ(readOnly.tryGet<Position>(Entity{}), nullptr);
}

TEST(World, AConstWorldGivesReadOnlyViewsAndCreatesNoPool) {
    World world;
    const Entity a = world.create();
    const Entity b = world.create();
    world.emplace<Position>(a, 1.0f, 2.0f);
    world.emplace<Velocity>(a, 3.0f, 4.0f);
    world.emplace<Position>(b, 5.0f, 6.0f);
    world.emplace<Tag>(b);

    const World& readOnly = world;
    float sum = 0.0f;
    std::vector<Entity> seen;
    readOnly.view<const Position>().each([&](Entity entity, const Position& p) {
        sum += p.x;
        seen.push_back(entity);
    });
    EXPECT_FLOAT_EQ(sum, 6.0f);
    EXPECT_EQ(seen.size(), 2u);
    EXPECT_EQ((readOnly.view<const Position, const Velocity>().count()), 1u);
    EXPECT_EQ(readOnly.view<const Position>().exclude<Tag>().count(), 1u);

    // A type no entity ever had: an empty view, and still no pool for it.
    int visits = 0;
    readOnly.view<const Label>().each([&](const Label&) { ++visits; });
    readOnly.view<const Position, const Label>().each([&](const Position&, const Label&) { ++visits; });
    EXPECT_EQ(visits, 0);
    EXPECT_EQ((readOnly.view<const Position, const Label>().count()), 0u);
    EXPECT_EQ(readOnly.storage<Label>(), nullptr);
}

TEST(World, RemovingAnUnknownComponentIsANoOp) {
    World world;
    const Entity e = world.create();
    world.remove<Label>(e);
    EXPECT_FALSE(world.has<Label>(e));
    EXPECT_TRUE(world.alive(e));
}

TEST(World, ViewsCanExcludeComponents) {
    World world;
    const Entity moving = world.create();
    world.emplace<Position>(moving);
    world.emplace<Velocity>(moving);
    const Entity still = world.create();
    world.emplace<Position>(still);
    const Entity tagged = world.create();
    world.emplace<Position>(tagged);
    world.emplace<Tag>(tagged);

    std::set<u32> seen;
    world.view<Position>().exclude<Velocity, Tag>().each(
        [&](Entity entity, Position&) { seen.insert(entity.index); });
    EXPECT_EQ(seen, (std::set<u32>{still.index}));
    EXPECT_EQ(world.view<Position>().exclude<Velocity>().count(), 2u);

    // Excluding a type no entity ever had filters nothing.
    EXPECT_EQ(world.view<Position>().exclude<Label>().count(), 3u);
    // The original view is unaffected.
    const auto all = world.view<Position>();
    const auto filtered = all.exclude<Tag>();
    EXPECT_EQ(filtered.count(), 2u);
}

TEST(World, ParallelEachVisitsEveryMatchOnce) {
    World world;
    std::vector<Entity> movers;
    for (int i = 0; i < 10000; ++i) {
        const Entity entity = world.create();
        world.emplace<Position>(entity, static_cast<float>(i), 0.0f);
        if (i % 3 != 0) {
            world.emplace<Velocity>(entity, 1.0f, 2.0f);
            movers.push_back(entity);
        }
    }

    JobSystem jobs(4);
    world.view<Position, const Velocity>().parallelEach(
        jobs, [](Position& position, const Velocity& velocity) {
            position.x += velocity.x;
            position.y += velocity.y;
        },
        64);

    usize moved = 0;
    world.view<const Position>().each([&](Entity entity, const Position& position) {
        const bool mover = world.has<Velocity>(entity);
        moved += mover ? 1 : 0;
        EXPECT_FLOAT_EQ(position.y, mover ? 2.0f : 0.0f);  // exactly once
    });
    EXPECT_EQ(moved, movers.size());

    std::atomic<usize> visited{0};
    world.view<Position>().exclude<Velocity>().parallelEach(jobs, [&](Entity, Position&) { ++visited; });
    EXPECT_EQ(visited.load(), 10000u - movers.size());
}

TEST(World, HooksObserveComponentsComingAndGoing) {
    World world;
    std::vector<std::string> events;
    const auto added = world.onAdd<Position>([&](World& w, Entity e) {
        events.push_back("add " + std::to_string(static_cast<int>(w.get<Position>(e).x)));
    });
    world.onRemove<Position>([&](World& w, Entity e) {
        events.push_back("remove " + std::to_string(static_cast<int>(w.get<Position>(e).x)));  // still readable
    });

    const Entity a = world.create();
    const Entity b = world.create();
    world.emplace<Position>(a, 1.0f, 0.0f);
    world.emplace<Position>(a, 2.0f, 0.0f);  // replaced: not a new addition
    world.emplace<Position>(b, 3.0f, 0.0f);
    world.emplace<Velocity>(b);              // other types are not observed
    world.remove<Position>(a);
    world.remove<Position>(a);               // nothing left to remove
    world.destroy(b);
    EXPECT_EQ(events, (std::vector<std::string>{"add 1", "add 3", "remove 2", "remove 3"}));

    events.clear();
    world.removeHook(added);
    const Entity c = world.create();
    world.emplace<Position>(c, 4.0f, 0.0f);
    world.clear();
    EXPECT_EQ(events, (std::vector<std::string>{"remove 4"}));
}

TEST(World, HooksMayChangeTheWorld) {
    World world;
    // Every Position gets a Velocity; removing the Position takes it away.
    world.onAdd<Position>([](World& w, Entity e) { w.emplace<Velocity>(e, 5.0f, 0.0f); });
    world.onRemove<Position>([](World& w, Entity e) { w.remove<Velocity>(e); });

    const Entity e = world.create();
    Position& position = world.emplace<Position>(e, 1.0f, 2.0f);
    EXPECT_FLOAT_EQ(position.y, 2.0f);  // the returned reference survives the hook
    ASSERT_TRUE(world.has<Velocity>(e));
    EXPECT_FLOAT_EQ(world.get<Velocity>(e).x, 5.0f);

    world.remove<Position>(e);
    EXPECT_FALSE(world.has<Velocity>(e));

    // A hook destroying the entity during destroy() is fine.
    world.onRemove<Tag>([](World& w, Entity entity) { w.destroy(entity); });
    const Entity tagged = world.create();
    world.emplace<Tag>(tagged);
    world.emplace<Position>(tagged);
    world.destroy(tagged);
    EXPECT_FALSE(world.alive(tagged));
    EXPECT_EQ(world.entityCount(), 1u);
}

TEST(World, CloneCopiesWhatCanBeCopied) {
    World world;
    const Entity source = world.create();
    world.emplace<Position>(source, 1.0f, 2.0f);
    world.emplace<Label>(source, "crate");
    world.emplace<Tag>(source);
    world.emplace<Handle>(source, std::make_unique<int>(7));
    world.emplace<Inventory>(source);

    int added = 0;
    world.onAdd<Label>([&](World& w, Entity entity) {
        ++added;
        EXPECT_EQ(w.get<Label>(entity).text, "crate");  // already there
    });
    const Entity copy = world.clone(source);
    ASSERT_TRUE(world.alive(copy));
    EXPECT_NE(copy, source);
    EXPECT_EQ(added, 1);
    EXPECT_TRUE((world.has<Position, Label, Tag>(copy)));
    EXPECT_FALSE(world.has<Handle>(copy));     // move-only
    EXPECT_FALSE(world.has<Inventory>(copy));  // opted out
    EXPECT_EQ(world.get<Position>(copy).y, 2.0f);

    // Copies are independent.
    world.get<Label>(copy).text = "barrel";
    EXPECT_EQ(world.get<Label>(source).text, "crate");
    EXPECT_EQ(*world.get<Handle>(source).value, 7);

    world.destroy(source);
    EXPECT_FALSE(world.alive(world.clone(source)));
    EXPECT_EQ(world.entityCount(), 1u);
}

TEST(World, SubsystemsLivePerWorldAndDestroyInReverseOrder) {
    std::vector<std::string> destroyed;
    struct First {
        std::vector<std::string>* log;
        int score = 0;
        ~First() { log->push_back("first"); }
    };
    struct Second {
        std::vector<std::string>* log;
        std::string name;
        ~Second() { log->push_back("second"); }
    };

    {
        World world;
        EXPECT_FALSE(world.hasSubsystem<First>());
        EXPECT_EQ(world.trySubsystem<First>(), nullptr);

        First& f = world.emplaceSubsystem<First>(&destroyed, 42);
        Second& s = world.emplaceSubsystem<Second>(&destroyed, "nav");
        EXPECT_TRUE(world.hasSubsystem<First>());
        EXPECT_EQ(world.subsystem<First>().score, 42);
        EXPECT_EQ(std::as_const(world).subsystem<Second>().name, "nav");

        f.score = 100;
        EXPECT_EQ(world.subsystem<First>().score, 100);
        (void)s;

        // Clearing entities does not remove world subsystems.
        const Entity e = world.create();
        world.emplace<Position>(e, 1.0f, 2.0f);
        world.clear();
        EXPECT_TRUE(world.hasSubsystem<First>());
    }
    EXPECT_EQ(destroyed, (std::vector<std::string>{"second", "first"}));
}
