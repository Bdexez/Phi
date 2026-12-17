#include "Gizmo.hpp"
#include "Picking.hpp"
#include <phi/assets/Mesh.hpp>
#include <phi/render/Renderer.hpp>
#include <gtest/gtest.h>

using namespace phi;

TEST(StudioPick, NarrowBarsDoNotHideTheGapOrAnInclinedPlane) {
    scene::Scene level("pick");
    auto& w = level.world();
    const auto box = assets::makeCube();
    const auto plane = assets::makePlane(4);
    const render::MeshHandle cube{1, 1}, ground{2, 1};
    const auto lookup = [&](render::MeshHandle handle) {
        const auto* mesh = handle == cube ? &box : &plane;
        return sandbox::PickGeometry{render::computeBoundingSphere(*mesh), mesh};
    };
    for (float x : {-0.25f, 0.25f}) {
        auto bar = level.createEntity("bar");
        auto& pose = w.get<scene::Transform>(bar);
        pose.position = {x, 0, -2};
        pose.scale = {0.05f, 3, 0.05f};
        w.emplace<render::MeshRenderer>(bar, cube, render::MaterialHandle{});
    }
    const auto hidden = level.createEntity("hidden");
    w.emplace<render::MeshRenderer>(hidden, cube, render::MaterialHandle{}).visible = false;
    scene::updateWorldTransforms(w);
    const render::Ray ray{};
    EXPECT_FALSE(sandbox::pick(w, ray, lookup));
    auto back = level.createEntity("slope");
    auto& transform = w.get<scene::Transform>(back);
    transform.position.z = -4;
    transform.rotation = glm::angleAxis(1.0f, Vec3(1, 0, 0));
    w.emplace<render::MeshRenderer>(back, ground, render::MaterialHandle{});
    scene::updateWorldTransforms(w);
    const auto center = sandbox::pick(w, ray, lookup);
    ASSERT_TRUE(center);
    EXPECT_EQ(center->entity, back);
    EXPECT_NEAR(center->distance, 4, 1e-4);
    const auto left = sandbox::pick(w, {{-0.25f, 0, 0}, ray.direction}, lookup);
    ASSERT_TRUE(left);
    EXPECT_EQ(left->entity, level.find("bar"));
}

TEST(StudioPick, SnapOneInstanceAtTwoResolutionsCancelAndUndoExactly) {
    const auto box = assets::makeCube();
    const auto bounds = render::computeBoundingSphere(box);
    const auto lookup = [&](render::MeshHandle) { return sandbox::PickGeometry{bounds, &box}; };
    for (Extent2D extent : {Extent2D{1280, 720}, Extent2D{2560, 1440}}) {
        SCOPED_TRACE(extent.height);
        scene::Scene level("batch");
        auto& world = level.world();
        const auto parent = level.createEntity("scaled frame");
        world.get<scene::Transform>(parent).scale = {2, 1, 1};
        const auto root = level.createEntity("trees");
        ASSERT_TRUE(scene::setParent(world, root, parent));
        world.get<scene::Transform>(root).position.z = -5;
        auto& batch = world.emplace<render::InstancedMesh>(root);
        batch.instances = {glm::translate(Mat4(1), Vec3(-2, 0, 0)), Mat4(1), glm::translate(Mat4(1), Vec3(2, 0, 0))};
        const auto original = batch.instances;
        scene::updateWorldTransforms(world);
        const auto vp = render::makeCameraData(Mat4(1), {}, 16.0f / 9).viewProjection;
        const Vec2 center(extent.width / 2, extent.height / 2);
        const auto hit = sandbox::pick(world, render::rayThroughPixel(vp, center, extent), lookup);
        ASSERT_TRUE(hit);
        EXPECT_EQ(hit->entity, root);
        ASSERT_EQ(hit->instance, 1u);
        render::DebugDraw debug;
        sandbox::Gizmo gizmo;
        sandbox::TransformEditor history;
        const Vec2 start = center + Vec2(35, 0);
        const Vec2 finish = start + Vec2(vp[0][0] * center.x * 1.04f / 5, 0);
        const auto drag = [&](ui::Input mouse, bool blocked = false, bool cancel = false) {
            return gizmo.draw(world, *hit, vp, extent, debug, mouse, blocked, cancel, history);
        };
        EXPECT_FALSE(drag({start, true, true}, true));
        EXPECT_FALSE(gizmo.active());
        EXPECT_TRUE(drag({start, true, true}));
        EXPECT_TRUE(drag({finish, true}));
        EXPECT_TRUE(drag({finish, true}, false, true));
        EXPECT_EQ(batch.instances, original);
        EXPECT_FALSE(history.dirty());
        EXPECT_TRUE(drag({start, true, true}));
        EXPECT_TRUE(drag({finish, true}));
        EXPECT_TRUE(drag({finish, false, false, true}));
        EXPECT_EQ(batch.instances[0], original[0]);
        EXPECT_EQ(batch.instances[2], original[2]);
        EXPECT_FLOAT_EQ((world.get<scene::WorldTransform>(root).matrix * batch.instances[1])[3].x, 1);
        ASSERT_TRUE(history.undo(world));
        EXPECT_EQ(batch.instances, original);
        EXPECT_FALSE(history.undo(world));
        EXPECT_TRUE(history.redo(world));
    }
}
