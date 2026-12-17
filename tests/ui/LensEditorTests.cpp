#include "LensEditor.hpp"

#include <gtest/gtest.h>

using namespace phi;

namespace {

class LensEditorTest : public testing::Test {
protected:
    scene::Scene level{"studio"};
    ecs::World& world = level.world();
    ecs::Entity target = level.createEntity(sandbox::LensEditor::kName);
    sandbox::LensEditor editor;

    void SetUp() override {
        world.emplace<render::PostProcessVolume>(target);
        ASSERT_TRUE(editor.bind(level));
    }
};

TEST_F(LensEditorTest, DragIsOneCommandAndNewEditsDiscardRedo) {
    auto values = *editor.read(world);
    for (float focus : {4.0f, 4.1f, 4.25f}) {
        values.focus = focus;
        editor.edit(world, values, true);
    }
    editor.finish(world);
    world.get<render::PostProcessVolume>(target).settings.exposure = 1.5f;
    EXPECT_TRUE(editor.dirty(world));
    ASSERT_TRUE(editor.undo(world));
    EXPECT_FALSE(editor.dirty(world));
    EXPECT_FALSE(editor.undo(world));
    ASSERT_TRUE(editor.redo(world));
    EXPECT_EQ(editor.read(world), values);
    ASSERT_TRUE(editor.undo(world));
    values.enabled = false;
    editor.edit(world, values);
    EXPECT_FALSE(editor.redo(world));
    EXPECT_FLOAT_EQ(world.get<render::PostProcessVolume>(target).settings.exposure, 1.5f);
    editor.previewSaved(world);
    EXPECT_TRUE(editor.read(world)->enabled);
    editor.endPreview(world);
    EXPECT_EQ(editor.read(world), values);
    editor.markSaved(world);
    EXPECT_FALSE(editor.dirty(world));
}

TEST_F(LensEditorTest, HistoryIsBounded) {
    auto values = *editor.read(world);
    for (usize i = 0; i < editor.kCapacity + 2; ++i) {
        values.focus += 1.0f;
        editor.edit(world, values);
    }
    for (usize i = 0; i < editor.kCapacity; ++i) {
        ASSERT_TRUE(editor.undo(world));
    }
    EXPECT_FALSE(editor.undo(world));
    EXPECT_FLOAT_EQ(editor.read(world)->focus, 12.0f);
}

TEST_F(LensEditorTest, RejectsReusedSlotsAndAmbiguousNamesAndClearsHistoryOnReload) {
    auto values = *editor.read(world);
    values.blur = 9.0f;
    editor.edit(world, values);
    world.destroy(target);
    const auto replacement = level.createEntity(editor.kName);
    ASSERT_EQ(target.index, replacement.index);
    world.emplace<render::PostProcessVolume>(replacement).settings.dofMaxBlur = 7.0f;
    EXPECT_FALSE(editor.undo(world));
    EXPECT_FALSE(editor.read(world));
    EXPECT_FLOAT_EQ(world.get<render::PostProcessVolume>(replacement).settings.dofMaxBlur, 7.0f);
    ASSERT_TRUE(editor.bind(level));
    editor.edit(world, values);
    ASSERT_TRUE(editor.bind(level));
    EXPECT_FALSE(editor.undo(world));
    world.emplace<render::PostProcessVolume>(level.createEntity(editor.kName));
    EXPECT_FALSE(editor.bind(level));
    EXPECT_FALSE(editor.read(world));
}

}  // namespace

TEST_F(LensEditorTest, HistoryOrdersLensAndPoseAndInvalidatesRedoAcrossTools) {
    const auto registry = scene::ComponentSerializers::withSceneComponents();
    sandbox::TransformEditor history;
    editor.shareHistory(history, registry);
    const auto cube = level.createEntity("Cube");
    auto pose = world.get<scene::Transform>(cube);
    pose.position.x = 2;
    ASSERT_TRUE(history.set(world, cube, pose, false, false));
    auto values = *editor.read(world);
    values.focus = 6;
    editor.edit(world, values, true);
    values.focus = 8;
    editor.edit(world, values, true);
    editor.finish(world);
    ASSERT_TRUE(history.undo(world));
    EXPECT_FALSE(editor.dirty(world));
    EXPECT_EQ(world.get<scene::Transform>(cube).position.x, 2);
    ASSERT_TRUE(editor.undo(world));
    EXPECT_EQ(world.get<scene::Transform>(cube).position.x, 0);
    EXPECT_FALSE(history.dirty());
    editor.edit(world, values);
    EXPECT_FALSE(history.redo(world));
    EXPECT_TRUE(history.dirty());
}

TEST_F(LensEditorTest, SelectingDuplicateVolumeNamesKeepsSeparateSavedValues) {
    const auto second = level.createEntity("Studio lens");
    world.emplace<render::PostProcessVolume>(second).settings.dofFocusDistance = 11;
    const auto registry = scene::ComponentSerializers::withSceneComponents();
    sandbox::TransformEditor history;
    editor.shareHistory(history, registry);
    editor.markSaved(world);
    auto first = *editor.read(world);
    first.focus = 3;
    editor.edit(world, first);
    editor.select(world, second);
    auto next = *editor.read(world);
    EXPECT_EQ(next.focus, 11);
    next.focus = 7;
    editor.edit(world, next);
    editor.select(world, target);
    EXPECT_EQ(editor.read(world), first);
    ASSERT_TRUE(history.undo(world));
    EXPECT_EQ(world.get<render::PostProcessVolume>(second).settings.dofFocusDistance, 11);
    EXPECT_TRUE(editor.dirty(world));
    ASSERT_TRUE(history.undo(world));
    EXPECT_FALSE(editor.dirty(world));
}
