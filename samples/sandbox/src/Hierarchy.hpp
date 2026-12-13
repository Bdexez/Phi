#pragma once

#include <phi/scene/Scene.hpp>

#include <deque>
#include <optional>

namespace sandbox {

struct HierarchyRow {
    phi::ecs::Entity entity;
    phi::usize depth;
    std::string name;
};

/// Iterative traversal, including malformed cycles at most once.
std::vector<HierarchyRow> hierarchyRows(const phi::ecs::World& world, std::string_view filter);

/// A history entry holds one local pose and its parent, never a world copy.
class TransformEditor {
public:
    using Entity = phi::ecs::Entity;
    using World = phi::ecs::World;
    using Transform = phi::scene::Transform;

    static phi::Result<Transform> read(const World& world, Entity entity, bool worldSpace);
    phi::Result<> set(World& world, Entity entity, const Transform& pose, bool worldSpace, bool dragging);
    phi::Result<> reparent(World& world, Entity entity, Entity parent);
    void finish();
    bool undo(World& world);
    bool redo(World& world);
    void markSaved();
    [[nodiscard]] bool dirty() const { return revision_ != saved_; }

private:
    struct State {
        Entity entity;
        Entity parent;
        Transform pose;
        phi::u64 revision;
    };
    State snapshot(const World& world, Entity entity) const;
    void remember(State before, bool dragging);
    bool transfer(World& world, std::deque<State>& from, std::deque<State>& to);

    std::deque<State> undo_, redo_;
    Entity dragging_;
    phi::u64 revision_ = 0, saved_ = 0, sequence_ = 0;
};

}  // namespace sandbox
