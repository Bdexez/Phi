#pragma once

#include "Hierarchy.hpp"

#include <phi/core/Engine.hpp>
#include <phi/core/Reflection.hpp>
#include <phi/platform/Actions.hpp>
#include <phi/ui/Ui.hpp>

namespace sandbox {

/// Optional studio hierarchy, sharing the sandbox's scene selection.
class Outliner {
public:
    void start(phi::Engine& engine);
    void reset();
    void markSaved();
    void select(phi::ecs::Entity& selected, phi::ecs::Entity hit, bool extend);
    std::span<const phi::ecs::Entity> selection() const { return selection_; }
    void draw(phi::Engine& engine, phi::ecs::World& world, const phi::platform::InputState& input,
              const phi::platform::InputActions& actions, phi::ecs::Entity& selected,
              const phi::scene::ComponentSerializers& serializers);
    bool wantsPointer() const { return visible_ && ui_.wantsPointer(); }
    bool wantsKeyboard() const { return editing_ || consumed_; }
    TransformEditor& edits() { return editor_; }
    static bool editable(const phi::ecs::World& world, phi::ecs::Entity entity);

private:
    void properties(phi::ecs::World& world, phi::ecs::Entity selected, bool down);
    void details(phi::ecs::World& world, phi::ecs::Entity selected, bool down);
    void result(const phi::Result<>& changed);

    phi::ui::Context ui_;
    phi::reflect::TypeRegistry registry_;
    bool properties_ = false;
    TransformEditor editor_;
    HierarchyCache cache_;
    std::vector<phi::ecs::Entity> selection_;
    phi::ecs::Entity pinned_, last_;
    phi::Subscription text_;
    std::string filter_, message_;
    phi::usize page_ = 0;
    bool visible_ = false, editing_ = false, consumed_ = false;
    bool inspecting_ = false, global_ = false, snap_ = false;
    float positionStep_ = 0.25f, angleStep_ = 15.0f, scaleStep_ = 0.1f;
};

}  // namespace sandbox
