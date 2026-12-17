#pragma once

#include "Hierarchy.hpp"
#include "Picking.hpp"
#include <phi/ui/Ui.hpp>

namespace sandbox {

/// Screen-space handles anchored to the projected 3D axes. Screen deltas
/// are converted to metres at the pivot, in framebuffer pixels throughout.
class Gizmo {
public:
    enum class Mode { Move, Rotate, Scale };
    Mode mode = Mode::Move;
    bool local = false;
    bool snap = true;

    bool draw(phi::ecs::World& world, const Hit& hit, const phi::Mat4& viewProjection, phi::Extent2D extent,
              phi::render::DebugDraw& debug, const phi::ui::Input& mouse, bool blocked, bool cancel,
              TransformEditor& history, std::span<const phi::ecs::Entity> selection = {});
    bool active() const { return drag_.has_value(); }

private:
    struct Drag {
        Hit hit;
        phi::Mat4 base, parent;
        phi::scene::Transform original;
        phi::Vec3 axis;
        phi::Vec2 mouse, pixels;
    };
    std::optional<Drag> drag_;
};

}  // namespace sandbox
