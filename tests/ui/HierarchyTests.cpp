#include "Outliner.hpp"
#include <phi/render/Components.hpp>
#include <phi/platform/Events.hpp>
#include <phi/platform/TextInput.hpp>
#include <algorithm>
#include <array>
#include <chrono>
#include <iostream>
#include "Hierarchy.hpp"

#include <gtest/gtest.h>

using namespace phi;

TEST(StudioHierarchy, ListsDuplicateNamesAndSurvivesCyclesAndBrokenLinks) {
    scene::Scene level("tree");
    auto& world = level.world();
    const auto left = level.createEntity("Lamp");
    const auto right = level.createEntity("Lamp");
    const auto child = level.createEntity("Bulb");
    ASSERT_TRUE(scene::setParent(world, child, left));
    const auto rows = sandbox::hierarchyRows(world, "");
    ASSERT_EQ(rows.size(), 3u);
    EXPECT_EQ(rows[0].entity, left);
    EXPECT_EQ(rows[1].entity, child);
    EXPECT_EQ(rows[1].depth, 1u);
    EXPECT_EQ(rows[2].entity, right);
    const auto lamps = sandbox::hierarchyRows(world, "amP");
    ASSERT_EQ(lamps.size(), 2u);
    EXPECT_EQ(lamps[0].entity, left);
    EXPECT_EQ(lamps[1].entity, right);
    world.emplace<scene::Parent>(left, child);
    EXPECT_EQ(sandbox::hierarchyRows(world, "").size(), 3u);
    world.destroy(left);
    EXPECT_EQ(sandbox::hierarchyRows(world, "").size(), 2u);
}

TEST(StudioHierarchy, ReparentsMovesAndRestoresWithoutRetargetingReusedEntities) {
    scene::Scene level("tree");
    auto& world = level.world();
    const auto parent = level.createEntity("Parent");
    const auto child = level.createEntity("Child");
    auto& root = world.get<scene::Transform>(parent);
    root.position = {2, 1, 0};
    root.rotation = glm::angleAxis(0.5f, Vec3(0, 1, 0));
    root.scale = Vec3(2);
    sandbox::TransformEditor editor;
    ASSERT_TRUE(editor.reparent(world, child, parent));
    EXPECT_FALSE(editor.reparent(world, parent, child));
    scene::updateWorldTransforms(world);
    auto pose = editor.read(world, child, true);
    ASSERT_TRUE(pose);
    EXPECT_LT(glm::length(pose->position), 1e-4f);
    editor.markSaved();
    for (float x : {1.0f, 2.0f, 3.0f}) {
        pose->position.x = x;
        ASSERT_TRUE(editor.set(world, child, *pose, true, true));
    }
    editor.finish();
    scene::updateWorldTransforms(world);
    EXPECT_TRUE(editor.dirty());
    EXPECT_NEAR(editor.read(world, child, true)->position.x, 3.0f, 1e-4f);
    ASSERT_TRUE(editor.undo(world));
    EXPECT_FALSE(editor.dirty());
    scene::updateWorldTransforms(world);
    EXPECT_LT(glm::length(editor.read(world, child, true)->position), 1e-4f);
    ASSERT_TRUE(editor.undo(world));
    EXPECT_FALSE(world.has<scene::Parent>(child));
    ASSERT_TRUE(editor.redo(world));
    EXPECT_EQ(world.get<scene::Parent>(child).entity, parent);
    world.get<scene::Transform>(parent).scale = Vec3(0);
    scene::updateWorldTransforms(world);
    EXPECT_FALSE(editor.set(world, child, *pose, true, false));
    world.destroy(child);
    const auto newChild = level.createEntity("Child");
    EXPECT_FALSE(editor.redo(world));
    EXPECT_FALSE(editor.undo(world));
    EXPECT_FALSE(world.has<scene::Parent>(newChild));
}

TEST(StudioHierarchy, SearchCapturesKeyboardAndClickSelectsTheFilteredEntity) {
    Config config;
    config.set("sandbox.hierarchy", "true");
    Engine engine(config);
    engine.services().provide(std::make_shared<render::DebugDraw>());
    platform::InputState input(engine.events());
    platform::InputActions actions(input);
    sandbox::Outliner outliner;
    outliner.start(engine);
    const auto serializers = scene::ComponentSerializers::withSceneComponents();
    scene::Scene level("tree");
    level.createEntity("Lamp");
    const auto chair = level.createEntity("Chair");
    ecs::Entity selected;
    const auto click = [&](double y) {
        for (const bool down : {true, false}) {
            input.beginFrame();
            engine.events().publish(platform::MouseMoved{100, y});
            engine.events().publish(platform::MouseButtonEvent{platform::MouseButton::Left, down});
            outliner.draw(engine, level.world(), input, actions, selected, serializers);
            EXPECT_TRUE(outliner.wantsPointer());
        }
    };
    click(124);  // Filter by name
    ASSERT_TRUE(outliner.wantsKeyboard());
    engine.events().publish(platform::TextInput{U'c'});
    engine.events().publish(platform::TextInput{U'h'});
    click(228);  // first result
    EXPECT_EQ(selected, chair);
    input.beginFrame();
    outliner.draw(engine, level.world(), input, actions, selected, serializers);
    EXPECT_FALSE(outliner.wantsKeyboard());
}

TEST(StudioHierarchy, RestoreRemapsChildCommandsWithoutTouchingReusedSlots) {
    auto serializers = scene::ComponentSerializers::withSceneComponents();
    scene::Scene level("tree");
    auto& world = level.world();
    sandbox::TransformEditor editor;
    const auto anchor = level.createEntity("Room");
    const auto root = level.createEntity("Table");
    const auto child = level.createEntity("Leg");
    ASSERT_TRUE(scene::setParent(world, root, anchor));
    ASSERT_TRUE(scene::setParent(world, child, root));
    editor.created(world, root);
    scene::Transform moved;
    moved.position.y = 2.0f;
    ASSERT_TRUE(editor.set(world, child, moved, false, false));
    ASSERT_TRUE(editor.erase(world, root, serializers));
    const auto unrelated = level.createEntity("Other");
    world.get<scene::Transform>(unrelated).position.x = 9;
    ASSERT_TRUE(editor.undo(world, &serializers));
    const auto restored = level.find("Table");
    EXPECT_EQ(world.get<scene::Parent>(restored).entity, anchor);
    EXPECT_EQ(world.get<scene::Parent>(level.find("Leg")).entity, restored);
    ASSERT_TRUE(editor.undo(world, &serializers));
    EXPECT_EQ(world.get<scene::Transform>(level.find("Leg")).position, Vec3(0));
    ASSERT_TRUE(editor.undo(world, &serializers));
    EXPECT_FALSE(level.find("Table").valid());
    EXPECT_FALSE(level.find("Leg").valid());
    ASSERT_TRUE(editor.redo(world, &serializers));
    ASSERT_TRUE(editor.redo(world, &serializers));
    EXPECT_EQ(world.get<scene::Transform>(level.find("Leg")).position, moved.position);
    ASSERT_TRUE(editor.redo(world, &serializers));
    EXPECT_FALSE(level.find("Leg").valid());
    EXPECT_EQ(world.get<scene::Transform>(unrelated).position, Vec3(9, 0, 0));
    EXPECT_EQ(world.entityCount(), 2u);
}

TEST(StudioHierarchy, CachedRowsTrackRenamesReparentingFilterAndRecycledSlots) {
    scene::Scene level("tree");
    auto& w = level.world();
    auto root = level.createEntity("Root");
    auto child = level.createEntity("Child");
    sandbox::HierarchyCache cache;
    ASSERT_EQ(cache.rows(w, "").size(), 2u);
    EXPECT_EQ(cache.rows(w, "")[1].depth, 0u);
    ASSERT_TRUE(scene::setParent(w, child, root));
    EXPECT_EQ(cache.rows(w, "")[1].depth, 1u);
    EXPECT_EQ(cache.rows(w, "other").size(), 0u);
    w.get<scene::Name>(child).value = "Other";
    ASSERT_EQ(cache.rows(w, "other").size(), 1u);
    w.destroy(child);
    const auto reused = level.createEntity("Other");
    EXPECT_EQ(cache.rows(w, "other")[0].entity, reused);
    EXPECT_EQ(cache.rows(w, "other")[0].depth, 0u);
    w.destroy(reused);
    EXPECT_TRUE(cache.rows(w, "other").empty());
}

// Opt-in timing, independent of CI assertions and GPU backend.
TEST(StudioHierarchy, DISABLED_ProfileVisibleRows) {
    using Clock = std::chrono::steady_clock;
    for (const int count : {1000, 10000}) {
        scene::Scene level("benchmark");
        auto& w = level.world();
        ecs::Entity parent;
        for (int i = 0; i < count; ++i) {
            const auto part = level.createEntity("Scene object " + std::to_string(i));
            if (i % 10 == 0) parent = part;
            else w.emplace<scene::Parent>(part, parent);
        }
        sandbox::HierarchyCache cache;
        for (const bool cached : {false, true}) {
            std::vector<double> samples;
            for (int i = -10; i < 101; ++i) {
                const auto start = Clock::now();
                const auto size = cached ? cache.rows(w, "").size() : sandbox::hierarchyRows(w, "").size();
                const auto elapsed = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
                ASSERT_EQ(size, static_cast<usize>(count));
                if (i >= 0) samples.push_back(elapsed);
            }
            std::ranges::sort(samples);
            std::cout << count << (cached ? " cached" : " rebuild") << " n=101 ms p50=" << samples[50]
                      << " p95=" << samples[95] << " p99=" << samples[99] << '\n';
        }
    }
}

TEST(StudioHierarchy, CameraInspectorDragIsOneReversibleProperty) {
    Config config;
    config.set("sandbox.hierarchy", "true");
    Engine engine(config);
    engine.services().provide(std::make_shared<render::DebugDraw>());
    platform::InputState input(engine.events());
    platform::InputActions actions(input);
    sandbox::Outliner outliner;
    outliner.start(engine);
    const auto registry = scene::ComponentSerializers::withSceneComponents();
    scene::Scene level("camera");
    auto selected = level.createEntity("Eye");
    auto& w = level.world();
    auto& camera = w.emplace<render::Camera>(selected);
    const auto original = camera.verticalFov;
    const auto mouse = [&](double x, double y, bool down) {
        input.beginFrame();
        engine.events().publish(platform::MouseMoved{x, y});
        engine.events().publish(platform::MouseButtonEvent{platform::MouseButton::Left, down});
        outliner.draw(engine, w, input, actions, selected, registry);
        EXPECT_TRUE(outliner.wantsPointer());
    };
    mouse(110, 254, true);  // properties, after one hierarchy row
    mouse(110, 254, false);
    mouse(180, 151, true);
    mouse(240, 151, true);
    mouse(240, 151, false);
    EXPECT_GT(camera.verticalFov, original);
    ASSERT_TRUE(outliner.edits().undo(w));
    EXPECT_EQ(camera.verticalFov, original);
    EXPECT_FALSE(outliner.edits().undo(w));
}

TEST(StudioHierarchy, GroupTranslationMovesDescendantsOnceAndSurvivesStructuralUndo) {
    scene::Scene level("multi");
    auto& w = level.world();
    const auto frame = level.createEntity("frame");
    const auto parent = level.createEntity("parent");
    const auto child = level.createEntity("child");
    const auto other = level.createEntity("other");
    w.get<scene::Transform>(frame).scale = Vec3(2);
    ASSERT_TRUE(scene::setParent(w, parent, frame));
    ASSERT_TRUE(scene::setParent(w, child, parent));
    sandbox::TransformEditor history;
    const auto registry = scene::ComponentSerializers::withSceneComponents();
    const std::array selected{child, parent, other, child};
    ASSERT_TRUE(history.translate(w, selected, {1, 0, 0}));
    scene::updateWorldTransforms(w);
    EXPECT_EQ(w.get<scene::WorldTransform>(child).matrix[3].x, 1);
    EXPECT_EQ(w.get<scene::Transform>(child).position.x, 0);
    EXPECT_EQ(w.get<scene::Transform>(parent).position.x, 0.5f);
    EXPECT_EQ(w.get<scene::Transform>(other).position.x, 1);
    ASSERT_TRUE(history.erase(w, parent, registry));
    ASSERT_TRUE(history.undo(w, &registry));
    ASSERT_TRUE(history.undo(w, &registry));
    EXPECT_EQ(w.get<scene::Transform>(level.find("parent")).position.x, 0);
    EXPECT_EQ(w.get<scene::Transform>(other).position.x, 0);
    EXPECT_FALSE(history.dirty());
}
