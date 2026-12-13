#include "../../samples/sandbox/src/Outliner.hpp"
#include <phi/platform/Events.hpp>
#include <phi/platform/TextInput.hpp>
#include "../../samples/sandbox/src/Hierarchy.hpp"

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
