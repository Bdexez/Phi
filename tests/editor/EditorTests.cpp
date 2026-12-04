#include <phi/core/EventBus.hpp>
#include <phi/editor/Editor.hpp>
#include <phi/editor/Gizmo.hpp>
#include <phi/physics/Physics.hpp>
#include <phi/platform/Events.hpp>
#include <phi/platform/Window.hpp>
#include <phi/render/Components.hpp>
#include <phi/render/ModelLibrary.hpp>
#include <phi/render/Serialization.hpp>
#include <phi/scene/Serialization.hpp>
#include <phi/scene/Components.hpp>

#include <gtest/gtest.h>

#include <algorithm>

using namespace phi;
using platform::Key;
using platform::KeyAction;
using platform::MouseButton;

namespace {

constexpr Extent2D kExtent{1280, 720};

/// A camera at (0, 2, 10) looking at a crate at the origin, a lamp beside it.
struct EditorScene : ::testing::Test {
    EventBus events;
    platform::InputState input{events};
    render::DebugDraw draw;
    ecs::World world;
    editor::Editor editor;
    ecs::Entity camera;
    ecs::Entity crate;
    ecs::Entity lamp;

    void SetUp() override {
        camera = world.create();
        auto& eye = world.emplace<scene::Transform>(camera);
        eye.position = Vec3(0.0f, 2.0f, 10.0f);
        eye.rotation = glm::quat_cast(
            Mat3(glm::inverse(glm::lookAt(eye.position, Vec3(0.0f), Vec3(0.0f, 1.0f, 0.0f)))));
        world.emplace<render::Camera>(camera);

        crate = world.create();
        world.emplace<scene::Name>(crate, "Crate");
        world.emplace<scene::Transform>(crate);
        world.emplace<physics::BoxCollider>(crate, Vec3(0.5f));
        world.emplace<physics::RigidBody>(crate).velocity = Vec3(0.0f, -3.0f, 0.0f);

        lamp = world.create();
        world.emplace<scene::Name>(lamp, "Lamp");
        world.emplace<scene::Transform>(lamp).position = Vec3(3.0f, 1.0f, 0.0f);
        world.emplace<render::PointLight>(lamp).intensity = 4.0f;
        settle();
        editor.setActive(true);
    }

    /// What updateWorldTransforms does, for these parentless entities.
    void settle() {
        world.view<const scene::Transform>().each([&](ecs::Entity entity, const scene::Transform& transform) {
            if (auto* placed = world.tryGet<scene::WorldTransform>(entity)) {
                placed->matrix = transform.localMatrix();
            } else {
                world.emplace<scene::WorldTransform>(entity).matrix = transform.localMatrix();
            }
        });
    }

    [[nodiscard]] editor::Editor::View view() const { return {camera, kExtent, nullptr}; }

    [[nodiscard]] render::CameraData cameraData() const {
        return render::makeCameraData(world.get<scene::WorldTransform>(camera).matrix, world.get<render::Camera>(camera),
                                      static_cast<f32>(kExtent.width) / static_cast<f32>(kExtent.height));
    }

    [[nodiscard]] Vec2 pixelOf(const Vec3& point) const {
        return *editor::projectToScreen(cameraData().viewProjection, point, kExtent);
    }

    /// The gizmo handles' length around the crate's position.
    [[nodiscard]] f32 handleLength(const Vec3& origin) const {
        return editor::Editor::kGizmoScale * glm::length(origin - cameraData().position);
    }

    /// One editor frame; `events` happen during it.
    template <class... Events>
    void frame(const Events&... happening) {
        input.beginFrame();
        (events.publish(happening), ...);
        draw.clear();
        editor.update(world, input, draw, view(), 1.0f / 60.0f);
        settle();
    }

    void moveTo(const Vec2& pixel) { frame(platform::MouseMoved{pixel.x, pixel.y}); }
    void click(const Vec2& pixel) {
        frame(platform::MouseMoved{pixel.x, pixel.y}, platform::MouseButtonEvent{MouseButton::Left, true});
        frame(platform::MouseButtonEvent{MouseButton::Left, false});
    }
};

}  // namespace

TEST_F(EditorScene, ClicksSelectWhatIsUnderTheCursor) {
    EXPECT_EQ(editor.pick(world, view(), pixelOf(Vec3(0.0f))), crate);       // by its collider
    EXPECT_EQ(editor.pick(world, view(), pixelOf(Vec3(3.0f, 1.0f, 0.0f))), lamp);  // a light: a ball around it
    EXPECT_FALSE(editor.pick(world, view(), Vec2(1200.0f, 680.0f)).valid());  // nothing there

    frame();  // the panels' places are known from here
    click(pixelOf(Vec3(0.0f, 0.3f, 0.0f)));
    EXPECT_EQ(editor.selected(), crate);
    click(pixelOf(Vec3(3.0f, 1.0f, 0.0f)));
    EXPECT_EQ(editor.selected(), lamp);
    frame(platform::KeyEvent{Key::Escape, KeyAction::Press});
    EXPECT_FALSE(editor.selected().valid());

    // Inactive, it does nothing.
    editor.setActive(false);
    click(pixelOf(Vec3(0.0f)));
    EXPECT_FALSE(editor.selected().valid());
}

TEST_F(EditorScene, DraggingAnAxisMovesAlongItOnTheGridAsOneUndoStep) {
    frame();
    editor.select(world, crate);
    const f32 length = handleLength(Vec3(0.0f));
    // Grab the X handle near its end, drag 1.1 m further along X.
    const Vec2 grab = pixelOf(Vec3(length * 0.8f, 0.0f, 0.0f));
    moveTo(grab);
    frame(platform::MouseButtonEvent{MouseButton::Left, true});
    EXPECT_TRUE(editor.wantsPointer());
    moveTo(pixelOf(Vec3(length * 0.8f + 0.6f, 0.0f, 0.0f)));
    moveTo(pixelOf(Vec3(length * 0.8f + 1.1f, 0.0f, 0.0f)));

    // Snapped onto the 0.25 m grid, on X only.
    const Vec3 moved = world.get<scene::Transform>(crate).position;
    EXPECT_NEAR(moved.x, 1.0f, 1e-4f);
    EXPECT_NEAR(moved.y, 0.0f, 1e-5f);
    EXPECT_NEAR(moved.z, 0.0f, 1e-5f);
    // Placed by hand: the body starts again from rest there.
    EXPECT_EQ(world.get<physics::RigidBody>(crate).velocity, Vec3(0.0f));
    frame(platform::MouseButtonEvent{MouseButton::Left, false});
    EXPECT_EQ(editor.undoCount(), 1u);
    EXPECT_EQ(editor.selected(), crate);  // releasing over empty space does not deselect

    // Without snapping, it follows the mouse exactly.
    editor.snapping = false;
    const f32 further = handleLength(moved);
    moveTo(pixelOf(moved + Vec3(further * 0.8f, 0.0f, 0.0f)));
    frame(platform::MouseButtonEvent{MouseButton::Left, true});
    moveTo(pixelOf(moved + Vec3(further * 0.8f + 0.37f, 0.0f, 0.0f)));
    frame(platform::MouseButtonEvent{MouseButton::Left, false});
    EXPECT_NEAR(world.get<scene::Transform>(crate).position.x, 1.37f, 2e-3f);
    EXPECT_EQ(editor.undoCount(), 2u);

    // Undo walks back, redo forward again; Ctrl+Z does what the button does.
    frame(platform::KeyEvent{Key::LeftControl, KeyAction::Press}, platform::KeyEvent{Key::Z, KeyAction::Press});
    EXPECT_NEAR(world.get<scene::Transform>(crate).position.x, 1.0f, 1e-4f);
    frame(platform::KeyEvent{Key::Z, KeyAction::Release}, platform::KeyEvent{Key::Z, KeyAction::Press});
    EXPECT_NEAR(world.get<scene::Transform>(crate).position.x, 0.0f, 1e-5f);
    EXPECT_FALSE(editor.undo(world));
    EXPECT_TRUE(editor.redo(world));
    EXPECT_NEAR(world.get<scene::Transform>(crate).position.x, 1.0f, 1e-4f);
    EXPECT_EQ(editor.redoCount(), 1u);
}

TEST_F(EditorScene, RotatingTurnsAboutTheAxisBySnappedSteps) {
    frame();
    editor.select(world, crate);
    editor.setMode(editor::GizmoMode::Rotate);
    const f32 length = handleLength(Vec3(0.0f));
    const Vec3 up(0.0f, 1.0f, 0.0f);
    const Vec3 reference = editor::perpendicular(up);
    const Vec3 side = glm::cross(up, reference);
    const auto ring = [&](f32 degrees) {
        const f32 t = glm::radians(degrees);
        return pixelOf((reference * std::cos(t) + side * std::sin(t)) * length);
    };
    // Grab the Y ring where no other ring passes, and turn it by 50 degrees.
    moveTo(ring(45.0f));
    frame(platform::MouseButtonEvent{MouseButton::Left, true});
    moveTo(ring(70.0f));
    moveTo(ring(95.0f));
    frame(platform::MouseButtonEvent{MouseButton::Left, false});
    // 45 degrees, the nearest 15-degree step, about Y.
    const Quat turned = world.get<scene::Transform>(crate).rotation;
    const Vec3 x = turned * Vec3(1.0f, 0.0f, 0.0f);
    EXPECT_NEAR(x.y, 0.0f, 1e-4f);
    EXPECT_NEAR(std::atan2(-x.z, x.x), glm::radians(45.0f), 1e-3f);
    EXPECT_EQ(world.get<scene::Transform>(crate).position, Vec3(0.0f));
    EXPECT_EQ(editor.undoCount(), 1u);
}

TEST_F(EditorScene, DetailsPanelEditsAreUndoable) {
    frame();
    editor.select(world, lamp);
    frame();
    // Details: right-hand panel, 300 px wide; rows 26 px apart from y = 38:
    // name, Transform (header, position, rotation, scale x 3), Point light
    // (header, color x 3, intensity).
    const f32 left = 1280.0f - 300.0f - 12.0f + 6.0f;
    const f32 width = 300.0f - 12.0f;
    const f32 intensityRow = 38.0f + 26.0f * 11.0f + 10.0f;
    moveTo(Vec2(left + width * 0.5f, intensityRow));
    frame(platform::MouseButtonEvent{MouseButton::Left, true});
    EXPECT_NEAR(world.get<render::PointLight>(lamp).intensity, 50.0f, 0.5f);
    moveTo(Vec2(left + width * 0.25f, intensityRow));
    EXPECT_NEAR(world.get<render::PointLight>(lamp).intensity, 25.0f, 0.5f);
    EXPECT_EQ(editor.undoCount(), 0u);  // still dragging
    frame(platform::MouseButtonEvent{MouseButton::Left, false});
    EXPECT_EQ(editor.undoCount(), 1u);  // the whole drag, one step
    EXPECT_EQ(editor.selected(), lamp);  // clicks on the panel do not pick through it

    EXPECT_TRUE(editor.undo(world));
    EXPECT_FLOAT_EQ(world.get<render::PointLight>(lamp).intensity, 4.0f);
    EXPECT_TRUE(editor.redo(world));
    EXPECT_NEAR(world.get<render::PointLight>(lamp).intensity, 25.0f, 0.5f);
}

TEST_F(EditorScene, RightMouseFliesTheCameraAndFFramesTheSelection) {
    frame();
    const Vec3 start = world.get<scene::Transform>(camera).position;
    const Vec3 forward = world.get<scene::Transform>(camera).forward();
    frame(platform::MouseButtonEvent{MouseButton::Right, true}, platform::KeyEvent{Key::W, KeyAction::Press});
    EXPECT_TRUE(editor.navigating());
    for (int i = 0; i < 59; ++i) {
        frame();
    }
    // A second at the default 6 m/s, straight ahead.
    const Vec3 flown = world.get<scene::Transform>(camera).position - start;
    EXPECT_NEAR(glm::length(flown), editor.flySpeed, 0.05f);
    EXPECT_GT(glm::dot(glm::normalize(flown), forward), 0.999f);
    // W while flying moves; it does not switch the gizmo.
    EXPECT_EQ(editor.mode(), editor::GizmoMode::Translate);
    frame(platform::MouseButtonEvent{MouseButton::Right, false}, platform::KeyEvent{Key::W, KeyAction::Release});
    EXPECT_FALSE(editor.navigating());

    editor.select(world, lamp);
    frame(platform::KeyEvent{Key::F, KeyAction::Press});
    const scene::Transform& eye = world.get<scene::Transform>(camera);
    const Vec3 toLamp = Vec3(3.0f, 1.0f, 0.0f) - eye.position;
    EXPECT_NEAR(glm::length(toLamp), 2.0f, 1e-3f);
    EXPECT_GT(glm::dot(glm::normalize(toLamp), eye.forward()), 0.999f);
}

TEST_F(EditorScene, AzertyShortcutsGoByLetterAndFlyingByPosition) {
    frame();
    editor.select(world, crate);
    world.get<scene::Transform>(crate).position.x = 0.0f;
    editor.record({crate, typeId<scene::Transform>(), std::any(world.get<scene::Transform>(crate)),
                   std::any(world.get<scene::Transform>(crate))});
    // An AZERTY layout: the key printing Z is at the US W position, the one
    // printing W at Z.
    input.setKeyLabeler([](Key key) {
        switch (key) {
            case Key::W: return std::string("Z");
            case Key::A: return std::string("Q");
            case Key::Q: return std::string("A");
            case Key::Z: return std::string("W");
            default: return std::string();
        }
    });
    // Ctrl + the key printing Z (at W): undo, not the move gizmo.
    frame(platform::KeyEvent{Key::LeftControl, KeyAction::Press}, platform::KeyEvent{Key::W, KeyAction::Press, Key::Z});
    EXPECT_EQ(editor.undoCount(), 0u);
    EXPECT_EQ(editor.redoCount(), 1u);
    frame(platform::KeyEvent{Key::W, KeyAction::Release, Key::Z}, platform::KeyEvent{Key::LeftControl, KeyAction::Release});
    // The key printing E (same place on both): rotate; the one printing W
    // (at Z): move.
    frame(platform::KeyEvent{Key::E, KeyAction::Press, Key::E});
    EXPECT_EQ(editor.mode(), editor::GizmoMode::Rotate);
    frame(platform::KeyEvent{Key::Z, KeyAction::Press, Key::W});
    EXPECT_EQ(editor.mode(), editor::GizmoMode::Translate);
    frame(platform::KeyEvent{Key::Z, KeyAction::Release, Key::W}, platform::KeyEvent{Key::E, KeyAction::Release, Key::E});

    // Flying: the key printing Z, at the W position, goes forward.
    const Vec3 start = world.get<scene::Transform>(camera).position;
    const Vec3 forward = world.get<scene::Transform>(camera).forward();
    frame(platform::MouseButtonEvent{MouseButton::Right, true}, platform::KeyEvent{Key::W, KeyAction::Press, Key::Z});
    frame();
    EXPECT_GT(glm::dot(world.get<scene::Transform>(camera).position - start, forward), 0.1f);
    EXPECT_EQ(editor.mode(), editor::GizmoMode::Translate);  // and switches nothing while flying
    // The toolbar names the fly keys as this keyboard prints them.
    EXPECT_EQ(editor.flyHint(), "Fly: right mouse + ZQSD, A/E");
}

TEST_F(EditorScene, PicksInFramebufferPixelsOnHighDpiDisplays) {
    // The same view on a display scaled 2x: the window reports the cursor
    // in its own coordinates, the window module converts them to pixels.
    const editor::Editor::View dense{camera, {2560, 1440}, nullptr};
    const render::CameraData data = render::makeCameraData(
        world.get<scene::WorldTransform>(camera).matrix, world.get<render::Camera>(camera), 2560.0f / 1440.0f);
    const Vec2 lampPixel = *editor::projectToScreen(data.viewProjection, Vec3(3.0f, 1.0f, 0.0f), dense.extent);
    const Vec2 lampInWindow = lampPixel / 2.0f;  // what the windowing system reports
    EXPECT_EQ(editor.pick(world, dense, platform::toFramebufferPixels(lampInWindow, {1280, 720}, {2560, 1440})), lamp);
    // Unconverted, the click lands elsewhere (up and left).
    EXPECT_NE(editor.pick(world, dense, lampInWindow), lamp);
}

namespace {

scene::ComponentSerializers editorSerializers() {
    scene::ComponentSerializers serializers = scene::ComponentSerializers::withSceneComponents();
    render::addComponentSerializers(serializers);
    physics::addComponentSerializers(serializers);
    return serializers;
}

}  // namespace

TEST_F(EditorScene, ClickingAPlacedModelSelectsTheWholeModel) {
    // A placed model's part: Transient, under the entity placing it.
    const ecs::Entity model = world.create();
    world.emplace<scene::Name>(model, "Statue");
    world.emplace<scene::Transform>(model).position = Vec3(-3.0f, 0.0f, 0.0f);
    world.emplace<render::ModelInstance>(model, "statue.gltf");
    const ecs::Entity part = world.create();
    world.emplace<scene::Transform>(part);
    world.emplace<scene::Parent>(part, model);
    world.emplace<scene::Transient>(part);
    world.emplace<render::PointLight>(part);  // something pickable (a mesh needs a renderer)
    settle();
    world.get<scene::WorldTransform>(part).matrix = world.get<scene::WorldTransform>(model).matrix;
    EXPECT_EQ(editor.pick(world, view(), pixelOf(Vec3(-3.0f, 0.0f, 0.0f))), model);
}

TEST_F(EditorScene, PlacesDuplicatesAndDeletesWithUndo) {
    const scene::ComponentSerializers serializers = editorSerializers();
    editor.serializers = &serializers;
    frame();
    const usize before = world.entityCount();

    // Placed in front of the camera, on the ground it looks down at.
    const ecs::Entity cube = editor.place(world, view(), "Cube", [](ecs::World& in, ecs::Entity entity) {
        in.emplace<render::ModelInstance>(entity, "shape:cube");
    });
    EXPECT_EQ(world.entityCount(), before + 1);
    EXPECT_EQ(editor.selected(), cube);
    EXPECT_NEAR(world.get<scene::Transform>(cube).position.y, 0.0f, 1e-4f);
    EXPECT_LT(world.get<scene::Transform>(cube).position.z, 10.0f);

    // Moved, then duplicated beside itself under the next free name.
    world.get<scene::Transform>(cube).position = Vec3(2.0f, 0.0f, 1.0f);
    editor.record(editor::Editor::Change(cube, typeId<scene::Transform>(), std::any(scene::Transform{}),
                                         std::any(world.get<scene::Transform>(cube))));
    const ecs::Entity copy = editor.duplicateSelected(world);
    ASSERT_TRUE(world.alive(copy));
    EXPECT_EQ(world.get<scene::Name>(copy).value, "Cube 2");
    EXPECT_EQ(world.get<render::ModelInstance>(copy).path, "shape:cube");
    EXPECT_EQ(world.get<scene::Transform>(copy).position, Vec3(3.0f, 0.0f, 1.0f));
    EXPECT_EQ(editor.selected(), copy);
    EXPECT_TRUE(editor.undo(world));  // the copy goes
    EXPECT_FALSE(world.alive(copy));

    // Deleted (with Delete), then brought back by undo: a new entity, which
    // the older steps now refer to.
    editor.select(world, cube);
    frame(platform::KeyEvent{Key::Delete, KeyAction::Press});
    EXPECT_FALSE(world.alive(cube));
    EXPECT_EQ(world.entityCount(), before);
    ASSERT_TRUE(editor.undo(world));
    const ecs::Entity back = editor.selected();
    ASSERT_TRUE(world.alive(back));
    EXPECT_EQ(world.get<scene::Name>(back).value, "Cube");
    EXPECT_EQ(world.get<scene::Transform>(back).position, Vec3(2.0f, 0.0f, 1.0f));
    ASSERT_TRUE(editor.undo(world));  // the move, on the entity brought back
    EXPECT_EQ(world.get<scene::Transform>(back).position, Vec3(0.0f));
    ASSERT_TRUE(editor.undo(world));  // the placing
    EXPECT_FALSE(world.alive(back));
    EXPECT_EQ(world.entityCount(), before);
    // And all of it again.
    ASSERT_TRUE(editor.redo(world));
    ASSERT_TRUE(editor.redo(world));
    const ecs::Entity again = editor.selected();
    EXPECT_EQ(world.get<scene::Transform>(again).position, Vec3(2.0f, 0.0f, 1.0f));
    ASSERT_TRUE(editor.redo(world));  // deleted again
    EXPECT_FALSE(world.alive(again));
    EXPECT_EQ(world.entityCount(), before);
}

TEST_F(EditorScene, AddedComponentsAreTakenAwayByUndo) {
    frame();
    render::MaterialOverride gold;
    gold.tint = Vec3(1.0f, 0.8f, 0.2f);
    world.emplace<render::MaterialOverride>(crate, gold);
    editor.record(editor::Editor::Change(crate, typeId<render::MaterialOverride>(), {}, std::any(gold)));
    ASSERT_TRUE(editor.undo(world));
    EXPECT_FALSE(world.has<render::MaterialOverride>(crate));
    ASSERT_TRUE(editor.redo(world));
    ASSERT_TRUE(world.has<render::MaterialOverride>(crate));
    EXPECT_EQ(world.get<render::MaterialOverride>(crate).tint, gold.tint);
    // The Details panel offers what can be added.
    const auto entries = editor.components().entries();
    const auto offered = std::ranges::count_if(entries, [](const editor::ComponentEditors::Entry& entry) {
        return entry.addable;
    });
    EXPECT_GE(offered, 3);  // a material override and lights
}
