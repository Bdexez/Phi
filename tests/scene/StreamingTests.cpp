#include <phi/scene/LevelStreaming.hpp>
#include <phi/scene/Prefab.hpp>
#include <phi/scene/Scene.hpp>

#include <gtest/gtest.h>

#include <unordered_map>

using namespace phi;
using namespace phi::scene;

TEST(Prefab, CapturesHierarchyAndInstantiatesWithOverrides) {
    ComponentSerializers serializers = ComponentSerializers::withSceneComponents();

    Scene authoring("authoring");
    ecs::World& src = authoring.world();
    const ecs::Entity worldRoot = authoring.createEntity("WorldRoot");
    const ecs::Entity turret = authoring.createEntity("Turret");
    const ecs::Entity barrel = authoring.createEntity("Barrel");
    ASSERT_TRUE(setParent(src, turret, worldRoot).has_value());
    ASSERT_TRUE(setParent(src, barrel, turret).has_value());
    src.get<Transform>(turret).position = Vec3(1.0f, 2.0f, 3.0f);
    src.get<Transform>(barrel).position = Vec3(0.0f, 1.5f, -1.0f);

    const auto prefab = Prefab::createFromHierarchy(src, turret, serializers);
    ASSERT_TRUE(prefab.has_value()) << prefab.error().message;
    EXPECT_EQ(prefab->name(), "Turret");

    Scene game("game");
    ecs::World& dst = game.world();

    // Instantiate with custom root transform and child name override.
    Transform spawnTransform;
    spawnTransform.position = Vec3(20.0f, 0.0f, -5.0f);
    const std::array<PrefabOverride, 1> overrides = {{
        {1u, "Name", "value", "HeavyBarrel"},
    }};
    const auto spawned = prefab->instantiate(dst, serializers, &spawnTransform, overrides);
    ASSERT_TRUE(spawned.has_value()) << spawned.error().message;

    // Root should have detached external Parent, applied transform, and PrefabInstance tag.
    EXPECT_FALSE(dst.has<Parent>(*spawned));
    EXPECT_EQ(dst.get<Transform>(*spawned).position, Vec3(20.0f, 0.0f, -5.0f));
    ASSERT_TRUE(dst.has<PrefabInstance>(*spawned));
    EXPECT_EQ(dst.get<PrefabInstance>(*spawned).prefabName, "Turret");

    // Child hierarchy is intact with override applied.
    const std::vector<ecs::Entity> kids = children(dst, *spawned);
    ASSERT_EQ(kids.size(), 1u);
    EXPECT_EQ(dst.get<Name>(kids[0]).value, "HeavyBarrel");
    EXPECT_EQ(dst.get<Transform>(kids[0]).position, Vec3(0.0f, 1.5f, -1.0f));

    updateWorldTransforms(dst);
    EXPECT_EQ(Vec3(dst.get<WorldTransform>(kids[0]).matrix[3]), Vec3(20.0f, 1.5f, -6.0f));
}

TEST(LevelStreaming, StreamsAndUnloadsSubLevelsWithHysteresisAndOffset) {
    ComponentSerializers serializers = ComponentSerializers::withSceneComponents();

    // Author two sub-level texts in memory.
    std::unordered_map<std::string, std::string> assets;
    {
        Scene cave("cave");
        const ecs::Entity boss = cave.createEntity("CaveBoss");
        const ecs::Entity sword = cave.createEntity("BossSword");
        ASSERT_TRUE(setParent(cave.world(), sword, boss).has_value());
        cave.world().get<Transform>(boss).position = Vec3(2.0f, 0.0f, 0.0f);
        cave.world().get<Transform>(sword).position = Vec3(0.0f, 1.0f, 0.0f);
        assets["levels/cave.scene"] = serializers.save(cave.world());
    }
    {
        Scene town("town");
        const ecs::Entity npc = town.createEntity("Blacksmith");
        town.world().get<Transform>(npc).position = Vec3(0.0f, 0.0f, 0.0f);
        assets["levels/town.scene"] = serializers.save(town.world());
    }

    // Persistent world with a permanent player and two streaming volumes.
    Scene persistent("persistent");
    ecs::World& world = persistent.world();
    const ecs::Entity player = persistent.createEntity("Player");

    const ecs::Entity caveVolEnt = persistent.createEntity("CaveVolume");
    world.get<Transform>(caveVolEnt).position = Vec3(50.0f, 0.0f, 0.0f);
    LevelStreamingVolume caveVol;
    caveVol.subLevelName = "Cave";
    caveVol.assetPath = "levels/cave.scene";
    caveVol.extents = Vec3(10.0f);
    caveVol.unloadMargin = 5.0f;
    caveVol.offset = Vec3(50.0f, 0.0f, 0.0f);
    world.emplace<LevelStreamingVolume>(caveVolEnt, caveVol);

    const ecs::Entity townVolEnt = persistent.createEntity("TownVolume");
    LevelStreamingVolume townVol;
    townVol.subLevelName = "Town";
    townVol.assetPath = "levels/town.scene";
    townVol.alwaysLoaded = true;
    world.emplace<LevelStreamingVolume>(townVolEnt, townVol);

    updateWorldTransforms(world);

    LevelStreamer streamer([&](std::string_view path) -> Result<std::string> {
        const auto it = assets.find(std::string(path));
        if (it == assets.end()) {
            return fail("missing asset '{}'", path);
        }
        return it->second;
    });

    // Origin at (0,0,0): Town loads (alwaysLoaded), Cave stays unloaded.
    const StreamingUpdateReport r1 = streamer.update(world, Vec3(0.0f), serializers);
    EXPECT_TRUE(r1.errors.empty());
    ASSERT_EQ(r1.loaded.size(), 1u);
    EXPECT_EQ(r1.loaded[0], "Town");
    EXPECT_TRUE(streamer.isLoaded("Town"));
    EXPECT_FALSE(streamer.isLoaded("Cave"));
    EXPECT_TRUE(persistent.find("Blacksmith").valid());

    // Enter Cave volume at x = 50: Cave loads with offset applied to root only.
    const StreamingUpdateReport r2 = streamer.update(world, Vec3(50.0f, 0.0f, 0.0f), serializers);
    ASSERT_EQ(r2.loaded.size(), 1u);
    EXPECT_EQ(r2.loaded[0], "Cave");
    EXPECT_TRUE(streamer.isLoaded("Cave"));
    const ecs::Entity boss = persistent.find("CaveBoss");
    ASSERT_TRUE(boss.valid());
    EXPECT_EQ(world.get<Transform>(boss).position, Vec3(52.0f, 0.0f, 0.0f));
    EXPECT_EQ(world.get<SubLevelMember>(boss).subLevelName, "Cave");
    updateWorldTransforms(world);
    const ecs::Entity sword = persistent.find("BossSword");
    ASSERT_TRUE(sword.valid());
    EXPECT_EQ(Vec3(world.get<WorldTransform>(sword).matrix[3]), Vec3(52.0f, 1.0f, 0.0f));

    // Move just outside Cave box (edge at x=60, unloadMargin=5 -> x=63 is inside hysteresis zone).
    const StreamingUpdateReport r3 = streamer.update(world, Vec3(63.0f, 0.0f, 0.0f), serializers);
    EXPECT_TRUE(r3.unloaded.empty());
    EXPECT_TRUE(streamer.isLoaded("Cave"));

    // Move past hysteresis margin (x=66): Cave unloads cleanly, persistent Player & Town remain intact.
    const StreamingUpdateReport r4 = streamer.update(world, Vec3(66.0f, 0.0f, 0.0f), serializers);
    ASSERT_EQ(r4.unloaded.size(), 1u);
    EXPECT_EQ(r4.unloaded[0], "Cave");
    EXPECT_FALSE(streamer.isLoaded("Cave"));
    EXPECT_FALSE(world.alive(boss));
    EXPECT_FALSE(world.alive(sword));
    EXPECT_TRUE(world.alive(player));
    EXPECT_TRUE(streamer.isLoaded("Town"));
    EXPECT_TRUE(persistent.find("Blacksmith").valid());
}

TEST(LevelStreaming, VolumeSerializesThroughSceneFiles) {
    ComponentSerializers serializers = ComponentSerializers::withSceneComponents();

    Scene src("src");
    const ecs::Entity e = src.createEntity("ZoneA");
    LevelStreamingVolume vol;
    vol.subLevelName = "Dungeon";
    vol.assetPath = "content:/levels/dungeon.scene";
    vol.extents = Vec3(30.0f, 10.0f, 20.0f);
    vol.unloadMargin = 8.0f;
    vol.offset = Vec3(100.0f, -5.0f, 0.0f);
    vol.alwaysLoaded = false;
    src.world().emplace<LevelStreamingVolume>(e, vol);

    Scene dst("dst");
    const auto loaded = serializers.load(dst.world(), serializers.save(src.world()));
    ASSERT_TRUE(loaded.has_value()) << loaded.error().message;
    const LevelStreamingVolume& out = dst.world().get<LevelStreamingVolume>(dst.find("ZoneA"));
    EXPECT_EQ(out.subLevelName, "Dungeon");
    EXPECT_EQ(out.assetPath, "content:/levels/dungeon.scene");
    EXPECT_EQ(out.extents, Vec3(30.0f, 10.0f, 20.0f));
    EXPECT_FLOAT_EQ(out.unloadMargin, 8.0f);
    EXPECT_EQ(out.offset, Vec3(100.0f, -5.0f, 0.0f));
    EXPECT_FALSE(out.alwaysLoaded);
    EXPECT_TRUE(out.enabled);
}
