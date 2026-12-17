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
        w.emplace<render::MeshRenderer>(bar, cube);
    }
    const auto hidden = level.createEntity("hidden");
    w.emplace<render::MeshRenderer>(hidden, cube).visible = false;
    scene::updateWorldTransforms(w);
    const render::Ray ray{};
    EXPECT_FALSE(sandbox::pick(w, ray, lookup));
    auto back = level.createEntity("slope");
    auto& transform = w.get<scene::Transform>(back);
    transform.position.z = -4;
    transform.rotation = glm::angleAxis(1.0f, Vec3(1, 0, 0));
    w.emplace<render::MeshRenderer>(back, ground);
    scene::updateWorldTransforms(w);
    const auto center = sandbox::pick(w, ray, lookup);
    ASSERT_TRUE(center);
    EXPECT_EQ(center->entity, back);
    EXPECT_NEAR(center->distance, 4, 1e-4);
    const auto left = sandbox::pick(w, {{-0.25f, 0, 0}, ray.direction}, lookup);
    ASSERT_TRUE(left);
    EXPECT_EQ(left->entity, level.find("bar"));
}
