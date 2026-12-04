#include <phi/editor/ComponentEditors.hpp>
#include <phi/physics/Physics.hpp>
#include <phi/render/Components.hpp>
#include <phi/scene/Components.hpp>
#include <phi/ui/Inspector.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <utility>

using namespace phi;

namespace {
struct Spin {
    f32 speed = 1.0f;
};
}  // namespace

TEST(ComponentEditors, KnowTheEngineComponentsAndFindThemOnEntities) {
    editor::ComponentEditors editors = editor::ComponentEditors::withEngineComponents();
    for (const TypeId type : {typeId<scene::Transform>(), typeId<render::PointLight>(),
                              typeId<render::DirectionalLight>(), typeId<physics::RigidBody>(),
                              typeId<render::PostProcessVolume>()}) {
        const auto* entry = editors.find(type);
        ASSERT_NE(entry, nullptr);
        const reflect::TypeInfo* info = editors.registry().find(type);
        ASSERT_NE(info, nullptr) << entry->title;
        EXPECT_FALSE(info->properties.empty()) << entry->title;
    }
    // A nested struct is reflected for the inspector, without being a component.
    EXPECT_NE(editors.registry().find<render::PostProcessSettings>(), nullptr);
    EXPECT_EQ(editors.find(typeId<render::PostProcessSettings>()), nullptr);

    ecs::World world;
    const ecs::Entity lamp = world.create();
    world.emplace<scene::Transform>(lamp).position = Vec3(1.0f, 2.0f, 3.0f);
    world.emplace<render::PointLight>(lamp).intensity = 4.0f;
    std::vector<std::string> found;
    for (const auto& entry : editors.entries()) {
        if (entry.find(world, lamp) != nullptr) {
            found.push_back(entry.title);
        }
    }
    EXPECT_EQ(found, (std::vector<std::string>{"Transform", "Point light"}));
    // Looking does not create pools for what the world never had.
    world.emplace<physics::RigidBody>(world.create());  // the pool exists from here
    int bodies = 0;
    std::as_const(world).view<const physics::RigidBody>().each([&](const physics::RigidBody&) { ++bodies; });
    EXPECT_EQ(bodies, 1);

    // Copy and restore, as undo does.
    const auto* light = editors.find(typeId<render::PointLight>());
    void* component = light->find(world, lamp);
    const std::any before = light->copy(component);
    world.get<render::PointLight>(lamp).intensity = 9.0f;
    light->assign(component, before);
    EXPECT_FLOAT_EQ(world.get<render::PointLight>(lamp).intensity, 4.0f);
}

TEST(ComponentEditors, ApplicationsAddTheirOwnComponents) {
    editor::ComponentEditors editors = editor::ComponentEditors::withEngineComponents();
    const usize engine = editors.entries().size();
    editors.add<Spin>("Spin").property("speed", &Spin::speed).range(0.0, 10.0);
    editors.add<Spin>("Spin");  // again: replaces, does not duplicate
    EXPECT_EQ(editors.entries().size(), engine + 1);

    ecs::World world;
    const ecs::Entity top = world.create();
    world.emplace<Spin>(top);
    EXPECT_NE(editors.find(typeId<Spin>())->find(world, top), nullptr);
}

TEST(ComponentEditors, DriveTheInspector) {
    editor::ComponentEditors editors = editor::ComponentEditors::withEngineComponents();
    render::PointLight light;
    ui::Context ui;
    render::DebugDraw draw;
    // A drag along the first slider (color.r, in [0, 1]) from its left end.
    const auto frame = [&](const ui::Input& input) {
        draw.clear();
        ui.begin(input, draw);
        ui.panel("Details", Vec2(0.0f), 200.0f);
        const bool changed = ui::inspect(ui, editors.registry(), light);
        ui.endPanel();
        ui.end();
        return changed;
    };
    frame({});
    // Rows: title 0-20, then widgets 26 apart from y = 26.
    frame({Vec2(10.0f, 36.0f), true, true, false});
    EXPECT_TRUE(frame({Vec2(194.0f, 36.0f), true, false, false}));
    EXPECT_GT(light.color.r, 0.9f);
}
