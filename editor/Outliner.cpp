#include "Outliner.hpp"

#include <phi/core/Log.hpp>
#include <phi/platform/TextInput.hpp>
#include <phi/render/Components.hpp>
#include <phi/physics/Physics.hpp>
#include <phi/ui/Inspector.hpp>

#include <algorithm>
#include <cmath>
#include <format>

namespace sandbox {

using namespace phi;

void Outliner::start(Engine& engine) {
    registry_.registerType<render::Camera>("Camera")
        .property("Vertical FOV (rad)", &render::Camera::verticalFov).range(0.17, 2.8)
        .property("Near (m)", &render::Camera::nearPlane).range(0.01, 2)
        .property("Far (m)", &render::Camera::farPlane).range(3, 5000);
    registry_.registerType<render::PointLight>("Point light")
        .property("Light RGB", &render::PointLight::color).range(0, 1)
        .property("Intensity", &render::PointLight::intensity).range(0, 100)
        .property("Range (m)", &render::PointLight::range).range(0.1, 100);
    registry_.registerType<render::DirectionalLight>("Sun")
        .property("Sun RGB", &render::DirectionalLight::color).range(0, 1)
        .property("Intensity", &render::DirectionalLight::intensity).range(0, 20)
        .property("Cast shadows", &render::DirectionalLight::castShadows);
    registry_.registerType<render::SpotLight>("Spot")
        .property("Spot RGB", &render::SpotLight::color).range(0, 1)
        .property("Intensity", &render::SpotLight::intensity).range(0, 100)
        .property("Range (m)", &render::SpotLight::range).range(0.1, 100)
        .property("Cast shadows", &render::SpotLight::castShadows);
    registry_.registerType<physics::SphereCollider>("Sphere")
        .property("Radius (m)", &physics::SphereCollider::radius).range(0.01, 10);
    registry_.registerType<physics::BoxCollider>("Box")
        .property("Half size (m)", &physics::BoxCollider::halfExtents).range(0.01, 25);
    registry_.registerType<physics::CapsuleCollider>("Capsule")
        .property("Radius (m)", &physics::CapsuleCollider::radius).range(0.01, 10)
        .property("Half height (m)", &physics::CapsuleCollider::halfHeight).range(0.01, 10);
    registry_.registerType<render::PostProcessVolume>("Volume")
        .property("Unbound", &render::PostProcessVolume::unbound)
        .property("Half size (m)", &render::PostProcessVolume::extents).range(0.01, 100)
        .property("Blend radius (m)", &render::PostProcessVolume::blendRadius).range(0, 30)
        .property("Blend weight", &render::PostProcessVolume::blendWeight).range(0, 1)
        .property("Priority", &render::PostProcessVolume::priority).range(-10, 10);
    visible_ = engine.config().getBool("sandbox.hierarchy", false);
    text_ = engine.events().subscribe<platform::TextInput>([this](const platform::TextInput& event) {
        // The overlay stroke font supports ASCII. Use text input rather
        // than physical key positions so the desktop layout is respected.
        if (editing_ && event.codepoint >= 32 && event.codepoint <= 126 && filter_.size() < 15) {
            filter_ += static_cast<char>(event.codepoint);
            page_ = 0;
        }
    });
}

void Outliner::reset() {
    editor_ = {};
    cache_ = {};
    selection_.clear();
    ui_ = {};
    pinned_ = last_ = {};
    page_ = 0;
    properties_ = inspecting_ = editing_ = consumed_ = false;
    filter_.clear();
    message_.clear();
}

void Outliner::select(ecs::Entity& selected, ecs::Entity hit, bool extend) {
    if (!extend || !hit.valid()) selection_.clear();
    if (extend && hit.valid() && selected.valid()) {
        if (selection_.empty()) selection_.push_back(selected);
        std::erase(selection_, hit);
        selection_.push_back(hit);
    }
    selected = hit;
}

void Outliner::markSaved() {
    editor_.markSaved();
}

bool Outliner::editable(const ecs::World& world, ecs::Entity entity) {
    return world.has<scene::Transform>(entity) && !world.has<render::Camera>(entity) &&
           !world.has<render::PostProcessVolume>(entity);
}

void Outliner::result(const Result<>& changed) {
    message_.clear();
    if (!changed) {
        log::warn("studio", "{}", changed.error().message);
        message_ = "Rejected - see log";
    }
}

void Outliner::draw(Engine& engine, ecs::World& world, const platform::InputState& input,
                    const platform::InputActions& actions, ecs::Entity& selected,
                    const scene::ComponentSerializers& serializers) {
    if (!selection_.empty() && selected != selection_.back()) selection_.clear();
    std::erase_if(selection_, [&](ecs::Entity e) { return !world.alive(e); });
    consumed_ = editing_;
    if (editing_) {
        if (input.keyPressed(platform::Key::Backspace) && !filter_.empty()) {
            filter_.pop_back();
            page_ = 0;
        }
        if (input.keyPressed(platform::Key::Enter) || input.keyPressed(platform::Key::Escape)) {
            editing_ = false;
        }
    } else if (actions.pressed("hierarchy")) {
        visible_ = !visible_;
        editor_.finish();
        ui_ = {};
    }
    auto* debug = engine.services().tryGet<render::DebugDraw>();
    if (!visible_ || !debug) {
        return;
    }
    const auto mouse = ui::fromInputState(input);
    ui_.begin(mouse, *debug);
    if (selected != last_) {
        editor_.finish();
        properties_ = inspecting_ = false;
        message_.clear();
    }
    ui_.panel("SCENE", {12, 88}, 292);
    if (properties_ && world.has<scene::Transform>(selected)) {
        properties(world, selected, mouse.down);
    } else if (inspecting_ && editable(world, selected)) {
        details(world, selected, mouse.down);
    } else {
        constexpr usize kPage = 10;
        if (ui_.button(editing_ ? "Enter to finish" : "Filter by name")) {
            editing_ = !editing_;
        }
        ui_.label(std::format("Find {}{}", filter_, editing_ ? "_" : ""));
        if (ui_.button("Clear filter")) {
            filter_.clear();
            editing_ = false;
            page_ = 0;
        }
        auto rows = cache_.rows(world, filter_);
        if (selected != last_ && selected.valid()) {
            auto found = std::ranges::find(rows, selected, &HierarchyRow::entity);
            if (found == rows.end()) {
                filter_.clear();
                rows = cache_.rows(world, filter_);
                found = std::ranges::find(rows, selected, &HierarchyRow::entity);
            }
            if (found != rows.end()) {
                page_ = static_cast<usize>(found - rows.begin()) / kPage;
            }
        }
        const usize pages = std::max<usize>(1, (rows.size() + kPage - 1) / kPage);
        page_ = std::min(page_, pages - 1);
        if (ui_.button(std::format("Page {} of {} - next", page_ + 1, pages))) {
            page_ = (page_ + 1) % pages;
        }
        for (usize i = page_ * kPage; i < std::min(rows.size(), (page_ + 1) * kPage); ++i) {
            const auto& row = rows[i];
            const auto prefix = std::string(std::min<usize>(row.depth, 4), '>');
            const bool active = selected == row.entity || std::ranges::find(selection_, row.entity) != selection_.end();
            if (ui_.button(std::format("{}{}{} {}", active ? "*" : "", prefix,
                                       row.entity.index, row.name.substr(0, 14)))) {
                select(selected, row.entity, input.keyDown(platform::Key::LeftShift) ||
                                             input.keyDown(platform::Key::RightShift));
                editing_ = false;
                message_.clear();
            }
        }
        if (world.has<scene::Transform>(selected) && ui_.button("Properties")) {
            properties_ = true;
            editing_ = false;
        }
        if (editable(world, selected)) {
            if (ui_.button("Transform")) {
                inspecting_ = true;
                editing_ = false;
            }
            if (ui_.button("Mark as parent")) {
                pinned_ = selected;
            }
            if (world.alive(pinned_) && ui_.button(std::format("Attach to {}", pinned_.index))) {
                result(editor_.reparent(world, selected, pinned_));
            }
            if (ui_.button("Detach")) {
                result(editor_.reparent(world, selected, {}));
            }
        }
    }
    if (!mouse.down) {
        editor_.finish();
    }
    const bool undo = ui_.button("Undo scene edit");
    const bool redo = ui_.button("Redo scene edit");
    if (undo || redo) {
        if (undo ? editor_.undo(world, &serializers) : editor_.redo(world, &serializers)) {
            selected = editor_.affected();
            inspecting_ = false;
            message_.clear();
        } else {
            message_ = "No applicable edit";
        }
    }
    ui_.label(message_.empty() ? (editor_.dirty() ? "Scene modified" : "Scene saved") : message_);
    ui_.endPanel();
    ui_.end();
    last_ = selected;
}

void Outliner::properties(ecs::World& world, ecs::Entity selected, bool down) {
    if (ui_.button("Back to hierarchy")) {
        properties_ = false;
        return;
    }
    const auto inspect = [&]<class T>() {
        auto* component = world.tryGet<T>(selected);
        if (!component) return;
        auto draft = *component;
        if (!ui::inspect(ui_, registry_, draft)) return;
        editor_.property(world, selected, [prior = *component](ecs::World& w, ecs::Entity e) mutable {
            auto* target = w.tryGet<T>(e);
            if (!target) return false;
            std::swap(*target, prior);
            return true;
        }, down);
        *component = draft;
    };
    inspect.operator()<render::Camera>();
    inspect.operator()<render::PointLight>();
    inspect.operator()<render::DirectionalLight>();
    inspect.operator()<render::SpotLight>();
    inspect.operator()<physics::SphereCollider>();
    inspect.operator()<physics::BoxCollider>();
    inspect.operator()<physics::CapsuleCollider>();
    inspect.operator()<render::PostProcessVolume>();
    if (world.has<render::MeshRenderer>(selected)) ui_.label("M for project materials");
}

void Outliner::details(ecs::World& world, ecs::Entity selected, bool down) {
    if (ui_.button("Back to hierarchy")) {
        inspecting_ = false;
        return;
    }
    ui_.label(std::format("Transform {}", selected.index));
    ui_.checkbox("World space", global_);
    ui_.checkbox("Snap", snap_);
    if (snap_) {
        ui_.slider("Move step m", positionStep_, 0.01f, 2.0f);
        ui_.slider("Angle step deg", angleStep_, 1.0f, 90.0f);
        ui_.slider("Scale step", scaleStep_, 0.01f, 1.0f);
    }
    auto pose = TransformEditor::read(world, selected, global_);
    if (!pose) {
        ui_.label("Use local space");
        return;
    }
    const auto axes = [&](const char* label, Vec3& value, float lo, float hi, float step) {
        bool changed = false;
        for (int i = 0; i < 3; ++i) {
            const auto previous = value[i];
            if (ui_.slider(std::format("{} {}", label, "XYZ"[i]), value[i], lo, hi)) {
                if (snap_) {
                    value[i] = std::clamp(std::round(value[i] / step) * step, lo, hi);
                }
                changed |= previous != value[i];
            }
        }
        return changed;
    };
    bool changed = axes("Position m", pose->position, -12, 12, positionStep_);
    auto angles = glm::degrees(glm::eulerAngles(pose->rotation));
    if (axes("Angle deg", angles, -180, 180, angleStep_)) {
        pose->rotation = Quat(glm::radians(angles));
        changed = true;
    }
    changed |= axes("Scale", pose->scale, 0.01f, 10.0f, scaleStep_);
    if (ui_.button("Reset transform")) {
        *pose = scene::Transform{};
        changed = true;
    }
    if (changed) {
        result(editor_.set(world, selected, *pose, global_, down));
    }
}

}  // namespace sandbox
