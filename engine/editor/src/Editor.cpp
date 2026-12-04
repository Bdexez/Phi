#include <phi/editor/Editor.hpp>

#include <phi/editor/Gizmo.hpp>
#include <phi/physics/Physics.hpp>
#include <phi/render/Components.hpp>
#include <phi/render/ModelLibrary.hpp>
#include <phi/scene/Components.hpp>
#include <phi/scene/Scene.hpp>
#include <phi/ui/Inspector.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <filesystem>
#include <format>
#include <limits>
#include <numbers>
#include <utility>

namespace phi::editor {
namespace {

using platform::Key;
using platform::MouseButton;

constexpr Vec4 kAxisColors[3] = {
    {0.95f, 0.27f, 0.25f, 1.0f},
    {0.38f, 0.86f, 0.3f, 1.0f},
    {0.3f, 0.52f, 1.0f, 1.0f},
};
constexpr Vec4 kHot{1.0f, 0.85f, 0.2f, 1.0f};
constexpr Vec4 kSelection{1.0f, 0.62f, 0.15f, 1.0f};
constexpr f32 kToolbarWidth = 250.0f;
constexpr f32 kDetailsWidth = 300.0f;
constexpr f32 kMargin = 12.0f;

Vec3 axisVector(i32 axis) {
    Vec3 v(0.0f);
    v[axis] = 1.0f;
    return v;
}

/// Rotation of a matrix that may also scale.
Quat rotationOf(const Mat4& matrix) {
    const Mat3 m(matrix);
    const auto unit = [](const Vec3& v) {
        const f32 length = glm::length(v);
        return length > 1e-8f ? v / length : v;
    };
    return glm::normalize(glm::quat_cast(Mat3(unit(m[0]), unit(m[1]), unit(m[2]))));
}

Mat4 parentMatrixOf(const ecs::World& world, ecs::Entity entity) {
    if (const auto* parent = world.tryGet<scene::Parent>(entity);
        parent != nullptr && world.alive(parent->entity)) {
        if (const auto* placed = world.tryGet<scene::WorldTransform>(parent->entity)) {
            return placed->matrix;
        }
    }
    return Mat4(1.0f);
}

bool hasCollider(const ecs::World& world, ecs::Entity entity) {
    return world.has<physics::SphereCollider>(entity) || world.has<physics::BoxCollider>(entity) ||
           world.has<physics::CapsuleCollider>(entity);
}

/// A line a little thicker than one pixel.
void thickLine(render::DebugDraw& draw, const Vec2& a, const Vec2& b, const Vec4& color) {
    draw.screenLine(a, b, color);
    draw.screenLine(a + Vec2(1.0f, 0.0f), b + Vec2(1.0f, 0.0f), color);
    draw.screenLine(a + Vec2(0.0f, 1.0f), b + Vec2(0.0f, 1.0f), color);
}

std::string nameOf(const ecs::World& world, ecs::Entity entity) {
    if (const auto* name = world.tryGet<scene::Name>(entity); name != nullptr && !name->value.empty()) {
        return name->value;
    }
    return std::format("entity {}", entity.index);
}

/// "Crate 2" for a copy of "Crate" (or of "Crate 2"): the first number no
/// other entity's name has.
std::string copyName(const ecs::World& world, std::string_view name) {
    std::string_view base = name;
    if (const usize space = name.rfind(' '); space != std::string_view::npos && space + 1 < name.size()) {
        u32 number = 0;
        const auto [end, error] = std::from_chars(name.data() + space + 1, name.data() + name.size(), number);
        if (error == std::errc() && end == name.data() + name.size()) {
            base = name.substr(0, space);
        }
    }
    std::vector<std::string> taken;
    world.view<const scene::Name>().each([&](ecs::Entity, const scene::Name& other) { taken.push_back(other.value); });
    for (u32 number = 2;; ++number) {
        std::string candidate = std::format("{} {}", base, number);
        if (std::ranges::find(taken, candidate) == taken.end()) {
            return candidate;
        }
    }
}

/// The entity that stands for `entity` in the editor: a placed model's
/// part (Transient, made by the engine) stands for the model.
ecs::Entity editable(const ecs::World& world, ecs::Entity entity) {
    for (u32 depth = 0; depth < 64 && world.has<scene::Transient>(entity); ++depth) {
        const auto* parent = world.tryGet<scene::Parent>(entity);
        if (parent == nullptr || !world.alive(parent->entity)) {
            break;
        }
        entity = parent->entity;
    }
    return entity;
}

}  // namespace

Mat4 worldMatrixOf(const ecs::World& world, ecs::Entity entity) {
    if (const auto* transform = world.tryGet<scene::Transform>(entity)) {
        return parentMatrixOf(world, entity) * transform->localMatrix();
    }
    if (const auto* placed = world.tryGet<scene::WorldTransform>(entity)) {
        return placed->matrix;
    }
    return Mat4(1.0f);
}

void placedByHand(ecs::World& world, ecs::Entity entity) {
    if (auto* body = world.tryGet<physics::RigidBody>(entity)) {
        body->velocity = Vec3(0.0f);
        body->angularVelocity = Vec3(0.0f);
        body->hasPrevious = false;
        physics::wake(*body);
    }
}

Editor::Editor(ComponentEditors components) : components_(std::move(components)) {}

void Editor::setActive(bool active) {
    if (active == active_) {
        return;
    }
    active_ = active;
    drag_.reset();
    navigating_ = false;
    status_.clear();
}

void Editor::select(ecs::World& world, ecs::Entity entity) {
    if (entity != selected_) {
        commitPending(world);
        drag_.reset();
        selected_ = entity;
    }
}

render::CameraData Editor::cameraData(const ecs::World& world, const View& view) const {
    const auto* camera = world.tryGet<render::Camera>(view.camera);
    const f32 aspect = static_cast<f32>(view.extent.width) / static_cast<f32>(std::max(view.extent.height, 1u));
    return render::makeCameraData(worldMatrixOf(world, view.camera), camera != nullptr ? *camera : render::Camera{},
                                  aspect);
}

render::BoundingSphere Editor::boundsOf(const ecs::World& world, const View& view, ecs::Entity entity) const {
    // Everything drawn by the entity and what is attached below it (a
    // placed model's parts).
    std::optional<render::BoundingSphere> all;
    if (view.renderer != nullptr) {
        for (const ecs::Entity member : scene::branch(world, entity)) {
            const auto* mesh = world.tryGet<render::MeshRenderer>(member);
            const auto bounds = mesh != nullptr ? view.renderer->meshBounds(mesh->mesh) : std::nullopt;
            if (!bounds) {
                continue;
            }
            const render::BoundingSphere placed = render::transformSphere(*bounds, worldMatrixOf(world, member));
            if (!all) {
                all = placed;
                continue;
            }
            const f32 apart = glm::length(placed.center - all->center);
            if (apart + placed.radius <= all->radius) {
                continue;  // inside already
            }
            if (apart + all->radius <= placed.radius) {
                all = placed;
                continue;
            }
            const f32 radius = (apart + all->radius + placed.radius) * 0.5f;
            const Vec3 toward = (placed.center - all->center) / apart;
            all = render::BoundingSphere{all->center + toward * (radius - all->radius), radius};
        }
    }
    return all ? *all : render::BoundingSphere{Vec3(worldMatrixOf(world, entity)[3]), 0.5f};
}

ecs::Entity Editor::pick(const ecs::World& world, const View& view, const Vec2& pixel) const {
    const render::CameraData camera = cameraData(world, view);
    const render::Ray ray = render::rayThroughPixel(camera.viewProjection, pixel, view.extent);
    ecs::Entity best;
    f32 nearest = std::numeric_limits<f32>::max();

    // Colliders are exact: they decide for the entities that have one.
    if (const auto hit = physics::raycast(world, ray.origin, ray.direction);
        hit.has_value() && hit->entity != view.camera) {
        best = hit->entity;
        nearest = hit->distance;
    }
    const auto consider = [&](ecs::Entity entity, const render::BoundingSphere& sphere) {
        const auto hit = render::intersect(ray, sphere);
        if (!hit) {
            return;
        }
        // Bounds around the camera (the ground) say little about what is
        // under the cursor: they only win when nothing else is hit.
        const f32 rank = *hit > 0.0f ? *hit : std::numeric_limits<f32>::max() * 0.5f;
        if (rank < nearest) {
            nearest = rank;
            best = entity;
        }
    };
    if (view.renderer != nullptr) {
        world.view<const render::MeshRenderer, const scene::WorldTransform>().each(
            [&](ecs::Entity entity, const render::MeshRenderer& mesh, const scene::WorldTransform& placed) {
                if (!mesh.visible || hasCollider(world, entity)) {
                    return;
                }
                if (const auto bounds = view.renderer->meshBounds(mesh.mesh)) {
                    consider(entity, render::transformSphere(*bounds, placed.matrix));
                }
            });
    }
    // Lights and cameras have nothing drawn: a small ball where they are.
    const auto marker = [&](ecs::Entity entity, const scene::WorldTransform& placed) {
        if (entity != view.camera) {
            consider(entity, {Vec3(placed.matrix[3]), 0.35f});
        }
    };
    world.view<const render::PointLight, const scene::WorldTransform>().each(
        [&](ecs::Entity entity, const render::PointLight&, const scene::WorldTransform& placed) { marker(entity, placed); });
    world.view<const render::SpotLight, const scene::WorldTransform>().each(
        [&](ecs::Entity entity, const render::SpotLight&, const scene::WorldTransform& placed) { marker(entity, placed); });
    world.view<const render::Camera, const scene::WorldTransform>().each(
        [&](ecs::Entity entity, const render::Camera&, const scene::WorldTransform& placed) { marker(entity, placed); });
    return best.valid() ? editable(world, best) : best;
}

i32 Editor::handleUnder(const ecs::World& world, const render::CameraData& camera, const View& view,
                        const Vec2& pixel) const {
    if (!world.alive(selected_) || !world.has<scene::Transform>(selected_)) {
        return -1;
    }
    const Vec3 origin(worldMatrixOf(world, selected_)[3]);
    const auto center = projectToScreen(camera.viewProjection, origin, view.extent);
    if (!center) {
        return -1;
    }
    const f32 length = kGizmoScale * std::max(glm::length(origin - camera.position), 0.1f);
    i32 best = -1;
    f32 nearest = kHandlePixels;
    for (i32 axis = 0; axis < 3; ++axis) {
        const Vec3 direction = axisVector(axis);
        if (mode_ == GizmoMode::Translate) {
            const auto end = projectToScreen(camera.viewProjection, origin + direction * length, view.extent);
            if (end) {
                const f32 distance = distanceToSegment(pixel, *center, *end);
                if (distance < nearest) {
                    nearest = distance;
                    best = axis;
                }
            }
            continue;
        }
        const Vec3 reference = perpendicular(direction);
        const Vec3 side = glm::cross(direction, reference);
        std::optional<Vec2> previous;
        for (i32 i = 0; i <= 48; ++i) {
            const f32 t = static_cast<f32>(i) / 48.0f * 2.0f * std::numbers::pi_v<f32>;
            const auto point = projectToScreen(
                camera.viewProjection, origin + (reference * std::cos(t) + side * std::sin(t)) * length, view.extent);
            if (point && previous) {
                const f32 distance = distanceToSegment(pixel, *previous, *point);
                if (distance < nearest) {
                    nearest = distance;
                    best = axis;
                }
            }
            previous = point;
        }
    }
    return best;
}

void Editor::update(ecs::World& world, const platform::InputState& input, render::DebugDraw& draw, const View& view,
                    f32 realDelta) {
    if (!active_) {
        return;
    }
    if (selected_.valid() && !world.alive(selected_)) {
        selected_ = {};
        pending_.reset();
        drag_.reset();
    }
    // The keys that fly, as this keyboard prints them (Z Q S D on AZERTY).
    flyHint_ = std::format("Fly: right mouse + {}{}{}{}, {}/{}", input.keyLabel(Key::W), input.keyLabel(Key::A),
                           input.keyLabel(Key::S), input.keyLabel(Key::D), input.keyLabel(Key::Q),
                           input.keyLabel(Key::E));
    navigate(world, input, view, realDelta);
    // While flying, the panels ignore the pointer.
    currentInput_ = navigating_ ? ui::Input{} : ui::fromInputState(input);
    if (!navigating_) {
        shortcuts(world, input, view);
    }

    const render::CameraData camera = cameraData(world, view);
    const Vec2 pointer = input.mousePosition();
    i32 hovered = -1;
    if (drag_) {
        updateDrag(world, input, camera, view);
    } else if (!navigating_ && !ui_.wantsPointer()) {
        hovered = handleUnder(world, camera, view, pointer);
        if (input.mouseButtonPressed(MouseButton::Left)) {
            if (hovered >= 0) {
                const Mat4 start = worldMatrixOf(world, selected_);
                const Vec3 origin(start[3]);
                const Vec3 axis = axisVector(hovered);
                const render::Ray ray = render::rayThroughPixel(camera.viewProjection, pointer, view.extent);
                const auto at = mode_ == GizmoMode::Translate
                                    ? closestOnAxis(ray, origin, axis)
                                    : angleAround(ray, origin, axis, perpendicular(axis));
                if (at) {
                    commitPending(world);
                    const ComponentEditors::Entry* transform = components_.find(typeId<scene::Transform>());
                    drag_ = Drag{.axis = hovered,
                                 .mode = mode_,
                                 .start = *at,
                                 .previousAngle = *at,
                                 .startWorld = start,
                                 .before = transform->copy(&world.get<scene::Transform>(selected_))};
                }
            } else {
                select(world, pick(world, view, pointer));
            }
        }
    }

    drawGizmo(world, draw, camera, view, drag_ ? drag_->axis : hovered);
    drawPanels(world, draw, view);
    if (pending_ && !input.mouseButtonDown(MouseButton::Left)) {
        commitPending(world);
    }
}

void Editor::navigate(ecs::World& world, const platform::InputState& input, const View& view, f32 realDelta) {
    navigating_ = input.mouseButtonDown(MouseButton::Right) && !drag_;
    if (!navigating_ || !world.has<scene::Transform>(view.camera)) {
        return;
    }
    auto& eye = world.get<scene::Transform>(view.camera);
    const Vec3 forward = eye.forward();
    f32 yaw = std::atan2(-forward.x, -forward.z);
    f32 pitch = std::asin(std::clamp(forward.y, -1.0f, 1.0f));
    const Vec2 turn = input.mouseDelta() * 0.0025f;
    const f32 limit = std::numbers::pi_v<f32> * 0.49f;
    yaw -= turn.x;
    pitch = std::clamp(pitch - turn.y, -limit, limit);
    eye.rotation = glm::angleAxis(yaw, Vec3(0.0f, 1.0f, 0.0f)) * glm::angleAxis(pitch, Vec3(1.0f, 0.0f, 0.0f));

    if (const f32 scroll = input.scrollDelta().y; scroll != 0.0f) {
        flySpeed = std::clamp(flySpeed * std::pow(1.25f, scroll), 0.5f, 200.0f);
    }
    const auto axis = [&](Key positive, Key negative) {
        return (input.keyDown(positive) ? 1.0f : 0.0f) - (input.keyDown(negative) ? 1.0f : 0.0f);
    };
    Vec3 move = eye.forward() * axis(Key::W, Key::S) + eye.right() * axis(Key::D, Key::A) +
                Vec3(0.0f, 1.0f, 0.0f) * axis(Key::E, Key::Q);
    if (const f32 length = glm::length(move); length > 1.0f) {
        move /= length;
    }
    const bool fast = input.keyDown(Key::LeftShift) || input.keyDown(Key::RightShift);
    eye.position += move * flySpeed * (fast ? 3.0f : 1.0f) * realDelta;
}

void Editor::shortcuts(ecs::World& world, const platform::InputState& input, const View& view) {
    // Editing shortcuts go by the letter on the key (Ctrl+Z is Ctrl+Z on
    // AZERTY too); flying, in navigate(), by position (Z Q S D there).
    const bool control = input.keyDown(Key::LeftControl) || input.keyDown(Key::RightControl);
    const bool shift = input.keyDown(Key::LeftShift) || input.keyDown(Key::RightShift);
    if (control) {
        if (input.shortcutRepeated(Key::Z)) {
            shift ? redo(world) : undo(world);
        } else if (input.shortcutRepeated(Key::Y)) {
            redo(world);
        } else if (input.shortcutPressed(Key::S) && onSave) {
            commitPending(world);
            status_ = "saved";
            onSave();
        } else if (input.shortcutPressed(Key::D)) {
            duplicateSelected(world);
        }
        return;
    }
    if (input.keyPressed(Key::Delete) && !drag_) {
        deleteSelected(world);
    }
    if (input.shortcutPressed(Key::W)) {
        mode_ = GizmoMode::Translate;
    }
    if (input.shortcutPressed(Key::E)) {
        mode_ = GizmoMode::Rotate;
    }
    if (input.shortcutPressed(Key::F)) {
        focus(world, view);
    }
    if (input.keyPressed(Key::Escape) && !drag_) {
        select(world, {});
    }
}

void Editor::focus(ecs::World& world, const View& view) {
    if (!world.alive(selected_) || !world.has<scene::Transform>(view.camera) || view.camera == selected_) {
        return;
    }
    const render::BoundingSphere bounds = boundsOf(world, view, selected_);
    auto& eye = world.get<scene::Transform>(view.camera);
    eye.position = bounds.center - eye.forward() * std::max(bounds.radius * 3.0f, 2.0f);
}

void Editor::updateDrag(ecs::World& world, const platform::InputState& input, const render::CameraData& camera,
                        const View& view) {
    Drag& drag = *drag_;
    if (!world.alive(selected_) || !world.has<scene::Transform>(selected_)) {
        drag_.reset();
        return;
    }
    auto& transform = world.get<scene::Transform>(selected_);
    const Mat4 parent = parentMatrixOf(world, selected_);
    const Vec3 origin(drag.startWorld[3]);
    const Vec3 axis = axisVector(drag.axis);
    const render::Ray ray = render::rayThroughPixel(camera.viewProjection, input.mousePosition(), view.extent);

    if (drag.mode == GizmoMode::Translate) {
        if (const auto along = closestOnAxis(ray, origin, axis)) {
            Vec3 placed = origin + axis * (*along - drag.start);
            if (snapping) {
                placed[drag.axis] = snap(placed[drag.axis], translateSnap);  // onto the world grid
            }
            transform.position = Vec3(glm::inverse(parent) * Vec4(placed, 1.0f));
        }
    } else if (const auto angle = angleAround(ray, origin, axis, perpendicular(axis))) {
        f32 step = *angle - drag.previousAngle;
        const f32 pi = std::numbers::pi_v<f32>;
        step -= std::round(step / (2.0f * pi)) * 2.0f * pi;  // the short way across +-180 degrees
        drag.turned += step;
        drag.previousAngle = *angle;
        const f32 turned = snapping ? snap(drag.turned, rotateSnap) : drag.turned;
        const Quat placed = glm::angleAxis(turned, axis) * rotationOf(drag.startWorld);
        transform.rotation = glm::normalize(glm::inverse(rotationOf(parent)) * placed);
    }
    placedByHand(world, selected_);

    if (!input.mouseButtonDown(MouseButton::Left)) {
        const ComponentEditors::Entry* entry = components_.find(typeId<scene::Transform>());
        const scene::Transform& before = std::any_cast<const scene::Transform&>(drag.before);
        if (before.position != transform.position || before.rotation != transform.rotation) {
            record(Change(selected_, entry->type, std::move(drag.before), entry->copy(&transform)));
        }
        drag_.reset();
    }
}

void Editor::drawGizmo(const ecs::World& world, render::DebugDraw& draw, const render::CameraData& camera,
                       const View& view, i32 hovered) const {
    if (!world.alive(selected_)) {
        return;
    }
    // Corner brackets around the selection's bounds.
    const render::BoundingSphere bounds = boundsOf(world, view, selected_);
    if (const auto center = projectToScreen(camera.viewProjection, bounds.center, view.extent)) {
        const f32 distance = std::max(glm::length(bounds.center - camera.position), 0.01f);
        const f32 radius = std::clamp(bounds.radius * std::abs(camera.projection[1][1]) *
                                          static_cast<f32>(view.extent.height) * 0.5f / distance,
                                      8.0f, 4096.0f);
        const f32 arm = std::max(radius * 0.3f, 5.0f);
        for (const Vec2 corner : {Vec2(-1.0f, -1.0f), Vec2(1.0f, -1.0f), Vec2(1.0f, 1.0f), Vec2(-1.0f, 1.0f)}) {
            const Vec2 at = *center + corner * radius;
            draw.screenLine(at, at - Vec2(corner.x * arm, 0.0f), kSelection);
            draw.screenLine(at, at - Vec2(0.0f, corner.y * arm), kSelection);
        }
    }
    if (!world.has<scene::Transform>(selected_) || selected_ == view.camera) {
        return;
    }
    const Vec3 origin(worldMatrixOf(world, selected_)[3]);
    const auto center = projectToScreen(camera.viewProjection, origin, view.extent);
    if (!center) {
        return;
    }
    const f32 length = kGizmoScale * std::max(glm::length(origin - camera.position), 0.1f);
    for (i32 axis = 0; axis < 3; ++axis) {
        const Vec4 color = axis == hovered ? kHot : kAxisColors[axis];
        const Vec3 direction = axisVector(axis);
        if (mode_ == GizmoMode::Translate) {
            if (const auto end = projectToScreen(camera.viewProjection, origin + direction * length, view.extent)) {
                thickLine(draw, *center, *end, color);
                draw.screenRect(*end - Vec2(4.0f), *end + Vec2(4.0f), color);
            }
            continue;
        }
        const Vec3 reference = perpendicular(direction);
        const Vec3 side = glm::cross(direction, reference);
        std::optional<Vec2> previous;
        for (i32 i = 0; i <= 48; ++i) {
            const f32 t = static_cast<f32>(i) / 48.0f * 2.0f * std::numbers::pi_v<f32>;
            const auto point = projectToScreen(
                camera.viewProjection, origin + (reference * std::cos(t) + side * std::sin(t)) * length, view.extent);
            if (point && previous) {
                thickLine(draw, *previous, *point, color);
            }
            previous = point;
        }
    }
    draw.screenRect(*center - Vec2(3.0f), *center + Vec2(3.0f), Vec4(1.0f));
}

void Editor::drawPanels(ecs::World& world, render::DebugDraw& draw, const View& view) {
    ui_.begin(currentInput_, draw);
    ui_.panel("Editor", Vec2(kMargin), kToolbarWidth);
    ui_.label(std::format("{}, snap {}", mode_ == GizmoMode::Translate ? "Move" : "Rotate",
                          !snapping                         ? std::string("off")
                          : mode_ == GizmoMode::Translate   ? std::format("{:g} m", translateSnap)
                                                            : std::format("{:g} deg", glm::degrees(rotateSnap))));
    if (ui_.button("Move (W)")) {
        mode_ = GizmoMode::Translate;
    }
    if (ui_.button("Rotate (E)")) {
        mode_ = GizmoMode::Rotate;
    }
    ui_.checkbox("Snap", snapping);
    if (ui_.button(std::format("Undo (Ctrl+Z)  {}", undo_.size()))) {
        undo(world);
    }
    if (ui_.button(std::format("Redo (Ctrl+Y)  {}", redo_.size()))) {
        redo(world);
    }
    // A star while there is something to save, as in UE5's tabs.
    if (onSave && ui_.button(modified() ? "Save (Ctrl+S) *" : "Save (Ctrl+S)")) {
        commitPending(world);
        status_ = "saved";
        onSave();
    }
    if (ui_.button(addOpen_ ? "Add... <" : "Add...")) {
        addOpen_ = !addOpen_;
    }
    if (ui_.button("Duplicate (Ctrl+D)")) {
        duplicateSelected(world);
    }
    if (ui_.button("Delete (Del)")) {
        deleteSelected(world);
    }
    ui_.label(flyHint_);
    if (!status_.empty()) {
        ui_.label(status_);
    }
    ui_.endPanel();
    // Under the toolbar: its title, then a label, eight widgets, Save, the fly hint and the status.
    const f32 rows = 10.0f + (onSave ? 1.0f : 0.0f) + (status_.empty() ? 0.0f : 1.0f);
    const f32 top = kMargin + ui::Context::kRowHeight + ui::Context::kPadding +
                    rows * (ui::Context::kRowHeight + ui::Context::kPadding) + 8.0f;
    // As many outliner rows as fit under it (title and page buttons too).
    const f32 row = ui::Context::kRowHeight + ui::Context::kPadding;
    outlinerRows_ = static_cast<usize>(std::clamp(
        (static_cast<f32>(view.extent.height) - top - kMargin) / row - 5.0f, 3.0f, static_cast<f32>(kOutlinerPage)));
    drawOutliner(world, top);
    if (addOpen_) {
        drawAddPanel(world, view);
    }
    drawDetails(world, view);
    ui_.end();
}

void Editor::drawOutliner(ecs::World& world, f32 top) {
    std::vector<ecs::Entity> named;
    std::as_const(world).view<const scene::Name>().each([&](ecs::Entity entity, const scene::Name&) {
        if (!world.has<scene::Transient>(entity)) {
            named.push_back(entity);
        }
    });
    std::ranges::sort(named, [](ecs::Entity a, ecs::Entity b) { return a.index < b.index; });
    const usize page = std::max<usize>(outlinerRows_, 1);
    const usize pages = std::max<usize>((named.size() + page - 1) / page, 1);
    outlinerPage_ = std::min(outlinerPage_, pages - 1);

    ui_.panel("Outliner", Vec2(kMargin, top), kToolbarWidth);
    const usize first = outlinerPage_ * page;
    for (usize i = first; i < std::min(first + page, named.size()); ++i) {
        std::string label = nameOf(world, named[i]);
        if (label.size() > 22) {
            label = label.substr(0, 21) + "~";
        }
        if (ui_.button(named[i] == selected_ ? std::format("> {} <", label) : label)) {
            select(world, named[i]);
        }
    }
    if (pages > 1) {
        ui_.label(std::format("page {} of {}", outlinerPage_ + 1, pages));
        if (ui_.button("Previous page")) {
            outlinerPage_ = outlinerPage_ > 0 ? outlinerPage_ - 1 : pages - 1;
        }
        if (ui_.button("Next page")) {
            outlinerPage_ = (outlinerPage_ + 1) % pages;
        }
    }
    ui_.endPanel();
}

void Editor::drawDetails(ecs::World& world, const View& view) {
    // As tall as the window allows; the wheel scrolls what does not fit.
    ui_.panel("Details", Vec2(static_cast<f32>(view.extent.width) - kDetailsWidth - kMargin, kMargin), kDetailsWidth,
              static_cast<f32>(view.extent.height) - 2.0f * kMargin);
    if (!world.alive(selected_)) {
        ui_.label("Click something to select it");
        ui_.endPanel();
        return;
    }
    ui_.label(nameOf(world, selected_));
    for (const ComponentEditors::Entry& entry : components_.entries()) {
        if (entry.type == typeId<scene::Name>()) {
            continue;  // the name is the panel's first line
        }
        void* component = entry.find(world, selected_);
        const reflect::TypeInfo* info = components_.registry().find(entry.type);
        if (component == nullptr || info == nullptr) {
            continue;
        }
        ui_.label(std::format("-- {} --", entry.title));
        std::any before = entry.copy(component);
        if (ui::inspectObject(ui_, components_.registry(), *info, component)) {
            if (!pending_ || pending_->entity != selected_ || pending_->type != entry.type) {
                commitPending(world);
                pending_ = Pending{selected_, entry.type, std::move(before)};
            }
            if (entry.type == typeId<scene::Transform>()) {
                placedByHand(world, selected_);
            }
        }
    }
    // Components the entity could have.
    for (const ComponentEditors::Entry& entry : components_.entries()) {
        if (!entry.addable || entry.find(world, selected_) != nullptr) {
            continue;
        }
        if (ui_.button(std::format("+ {}", entry.title))) {
            commitPending(world);
            const std::any value = entry.make();
            entry.put(world, selected_, value);
            record(Change(selected_, entry.type, {}, value));
            status_ = std::format("added {}", entry.title);
        }
    }
    ui_.endPanel();
}

void Editor::drawAddPanel(ecs::World& world, const View& view) {
    ui_.panel("Add", Vec2(kMargin * 2.0f + kToolbarWidth, kMargin), 200.0f);
    const auto shape = [&](std::string_view label, std::string_view path, f32 lift) {
        if (ui_.button(label)) {
            place(world, view, label, [&](ecs::World& placedIn, ecs::Entity entity) {
                placedIn.emplace<render::ModelInstance>(entity, std::string(path));
                placedIn.get<scene::Transform>(entity).position.y += lift;
            });
            addOpen_ = false;
        }
    };
    shape("Cube", "shape:cube", 0.5f);
    shape("Sphere", "shape:sphere", 0.5f);
    shape("Plane", "shape:plane", 0.0f);
    if (ui_.button("Point light")) {
        place(world, view, "Point light", [](ecs::World& placedIn, ecs::Entity entity) {
            placedIn.emplace<render::PointLight>(entity);
            placedIn.get<scene::Transform>(entity).position.y += 2.0f;
        });
        addOpen_ = false;
    }
    if (ui_.button("Spot light")) {
        place(world, view, "Spot light", [](ecs::World& placedIn, ecs::Entity entity) {
            placedIn.emplace<render::SpotLight>(entity);
            // Pointing down from above.
            auto& transform = placedIn.get<scene::Transform>(entity);
            transform.position.y += 3.0f;
            transform.rotation = glm::angleAxis(-std::numbers::pi_v<f32> * 0.5f, Vec3(1.0f, 0.0f, 0.0f));
        });
        addOpen_ = false;
    }
    if (ui_.button("Empty")) {
        place(world, view, "Empty", {});
        addOpen_ = false;
    }
    ui_.label("Models: drop a .gltf / .glb");
    ui_.label("here, or 'import <file>'");
    ui_.endPanel();
}

Vec3 Editor::placement(const ecs::World& world, const View& view) const {
    const Mat4 eye = worldMatrixOf(world, view.camera);
    const Vec3 from(eye[3]);
    const Vec3 forward = -glm::normalize(Vec3(eye[2]));
    Vec3 at = from + forward * 6.0f;
    // Looking down at the ground: where the view's center meets it.
    if (forward.y < -0.05f) {
        const f32 distance = -from.y / forward.y;
        if (distance > 0.5f && distance < 40.0f) {
            at = from + forward * distance;
            at.y = 0.0f;
        }
    }
    if (snapping && translateSnap > 0.0f) {
        at.x = std::round(at.x / translateSnap) * translateSnap;
        at.z = std::round(at.z / translateSnap) * translateSnap;
    }
    return at;
}

std::vector<ecs::Entity> Editor::savedBranch(const ecs::World& world, ecs::Entity root) const {
    std::vector<ecs::Entity> members = scene::branch(world, root);
    std::erase_if(members, [&](ecs::Entity member) { return world.has<scene::Transient>(member); });
    // What the text will hold, in its order.
    return serializers != nullptr ? serializers->written(world, members) : members;
}

ecs::Entity Editor::place(ecs::World& world, const View& view, std::string_view name,
                          const std::function<void(ecs::World&, ecs::Entity)>& setup) {
    commitPending(world);
    const ecs::Entity entity = world.create();
    world.emplace<scene::Name>(entity, std::string(name));
    world.emplace<scene::Transform>(entity).position = placement(world, view);
    world.emplace<scene::WorldTransform>(entity);
    if (setup) {
        setup(world, entity);
    }
    select(world, entity);
    if (serializers != nullptr) {
        Change change = Change::hierarchyOf(entity, {entity}, {}, true);
        change.hierarchy = serializers->saveEntities(world, change.members);
        record(std::move(change));
    }
    status_ = std::format("added {}", name);
    return entity;
}

ecs::Entity Editor::placeModel(ecs::World& world, const View& view, const std::string& path) {
    const std::string name = std::filesystem::path(path).stem().string();
    return place(world, view, name.empty() ? std::string_view("Model") : std::string_view(name),
                 [&](ecs::World& placedIn, ecs::Entity entity) { placedIn.emplace<render::ModelInstance>(entity, path); });
}

ecs::Entity Editor::duplicateSelected(ecs::World& world) {
    commitPending(world);
    if (!world.alive(selected_)) {
        status_ = "select something to duplicate";
        return {};
    }
    if (serializers == nullptr) {
        status_ = "cannot duplicate here";
        return {};
    }
    const std::vector<ecs::Entity> members = savedBranch(world, selected_);
    const auto copies = serializers->load(world, serializers->saveEntities(world, members));
    if (!copies || copies->empty()) {
        status_ = "cannot duplicate this";
        return {};
    }
    const ecs::Entity copy = copies->front();
    const auto* parent = world.tryGet<scene::Parent>(selected_);
    const ecs::Entity parentEntity = parent != nullptr ? parent->entity : ecs::Entity{};
    if (world.alive(parentEntity)) {
        world.emplace<scene::Parent>(copy, parentEntity);
    }
    if (auto* name = world.tryGet<scene::Name>(copy)) {
        name->value = copyName(world, name->value);
    }
    // Beside the original, a meter along X (on the snapping grid).
    if (auto* transform = world.tryGet<scene::Transform>(copy)) {
        transform->position.x += 1.0f;
    }
    Change change = Change::hierarchyOf(copy, *copies, parentEntity, true);
    change.hierarchy = serializers->saveEntities(world, change.members);
    const std::string original = nameOf(world, selected_);
    selected_ = copy;
    record(std::move(change));
    status_ = std::format("duplicated {}", original);
    return copy;
}

bool Editor::deleteSelected(ecs::World& world) {
    commitPending(world);
    if (!world.alive(selected_)) {
        status_ = "select something to delete";
        return false;
    }
    const ecs::Entity root = selected_;
    status_ = std::format("deleted {}", nameOf(world, root));
    if (serializers != nullptr) {
        const auto* parent = world.tryGet<scene::Parent>(root);
        Change change = Change::hierarchyOf(root, savedBranch(world, root),
                                            parent != nullptr ? parent->entity : ecs::Entity{}, false);
        change.hierarchy = serializers->saveEntities(world, change.members);
        record(std::move(change));
    }
    scene::destroyHierarchy(world, root);
    selected_ = {};
    drag_.reset();
    return true;
}

void Editor::remapEntities(std::span<const ecs::Entity> from, std::span<const ecs::Entity> to) {
    const auto remap = [&](ecs::Entity& entity) {
        for (usize i = 0; i < from.size() && i < to.size(); ++i) {
            if (entity == from[i]) {
                entity = to[i];
                return;
            }
        }
    };
    const auto remapChange = [&](Change& change) {
        remap(change.entity);
        remap(change.parent);
        for (ecs::Entity& member : change.members) {
            remap(member);
        }
    };
    for (Change& change : undo_) {
        remapChange(change);
    }
    for (Change& change : redo_) {
        remapChange(change);
    }
    if (pending_) {
        remap(pending_->entity);
    }
    remap(selected_);
}

void Editor::restore(ecs::World& world, Change& change) {
    if (serializers == nullptr) {
        return;
    }
    const auto made = serializers->load(world, change.hierarchy);
    if (!made || made->size() != change.members.size()) {
        status_ = "could not bring it back";
        return;
    }
    if (world.alive(change.parent) && !made->empty()) {
        world.emplace<scene::Parent>(made->front(), change.parent);
    }
    // The history refers to the old handles: point it at the new entities
    // (`change` is out of it while it is applied).
    const std::vector<ecs::Entity> old = change.members;
    remapEntities(old, *made);
    change.entity = made->front();
    for (usize i = 0; i < old.size(); ++i) {
        if (change.parent == old[i]) {
            change.parent = (*made)[i];
        }
    }
    change.members = *made;
}

std::string Editor::changeTitle(const Change& change) const {
    if (!change.hierarchy.empty()) {
        return change.created ? "add" : "delete";
    }
    const ComponentEditors::Entry* entry = components_.find(change.type);
    return entry != nullptr ? entry->title : "edit";
}

void Editor::commitPending(ecs::World& world) {
    if (!pending_) {
        return;
    }
    Pending pending = std::move(*pending_);
    pending_.reset();
    const ComponentEditors::Entry* entry = components_.find(pending.type);
    if (entry == nullptr || !world.alive(pending.entity)) {
        return;
    }
    if (void* component = entry->find(world, pending.entity)) {
        record(Change(pending.entity, pending.type, std::move(pending.before), entry->copy(component)));
    }
}

void Editor::record(Change change) {
    ++revision_;
    undo_.push_back(std::move(change));
    if (undo_.size() > kMaxUndo) {
        undo_.erase(undo_.begin());
    }
    redo_.clear();
}

void Editor::apply(ecs::World& world, Change& change, bool forward) {
    if (!change.hierarchy.empty()) {
        // Made again when redoing its creation or undoing its deletion.
        if (change.created == forward) {
            restore(world, change);
            selected_ = change.entity;
        } else {
            if (world.alive(change.entity)) {
                scene::destroyHierarchy(world, change.entity);
            }
            if (selected_ == change.entity) {
                selected_ = {};
            }
        }
        return;
    }
    const ComponentEditors::Entry* entry = components_.find(change.type);
    if (entry == nullptr || !world.alive(change.entity)) {
        return;
    }
    const std::any& value = forward ? change.after : change.before;
    if (!value.has_value()) {
        entry->remove(world, change.entity);  // it was added: taken away again
        return;
    }
    entry->put(world, change.entity, value);
    if (change.type == typeId<scene::Transform>()) {
        placedByHand(world, change.entity);
    }
}

void Editor::clearHistory() {
    undo_.clear();
    redo_.clear();
    pending_.reset();
    drag_.reset();
    selected_ = {};
    outlinerPage_ = 0;
    savedRevision_ = revision_;
}

bool Editor::undo(ecs::World& world) {
    commitPending(world);
    drag_.reset();
    if (undo_.empty()) {
        status_ = "nothing to undo";
        return false;
    }
    Change change = std::move(undo_.back());
    undo_.pop_back();
    apply(world, change, false);
    ++revision_;
    status_ = std::format("undid: {}", changeTitle(change));
    redo_.push_back(std::move(change));
    return true;
}

bool Editor::redo(ecs::World& world) {
    commitPending(world);
    drag_.reset();
    if (redo_.empty()) {
        status_ = "nothing to redo";
        return false;
    }
    Change change = std::move(redo_.back());
    redo_.pop_back();
    apply(world, change, true);
    ++revision_;
    status_ = std::format("redid: {}", changeTitle(change));
    undo_.push_back(std::move(change));
    return true;
}

}  // namespace phi::editor
