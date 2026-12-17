#pragma once

#include <phi/scene/Scene.hpp>
#include <phi/scene/Serialization.hpp>

#include <deque>
#include <functional>
#include <string>

namespace sandbox {

struct HierarchyRow {
    phi::ecs::Entity entity;
    phi::usize depth;
    std::string name;
};

/// Iterative traversal, including malformed cycles at most once.
std::vector<HierarchyRow> hierarchyRows(const phi::ecs::World& world, std::string_view filter);

/// Compare only inputs that affect the tree, including in-place component
/// mutations by gameplay code. Stable frames neither allocate nor sort.
class HierarchyCache {
public:
    std::span<const HierarchyRow> rows(const phi::ecs::World& world, std::string_view filter);

private:
    struct Input {
        phi::ecs::Entity entity, parent;
        std::string name;
    };
    std::vector<Input> inputs_;
    std::vector<HierarchyRow> rows_;
    std::string filter_;
};

/// Pose edits store a single local transform. Structural edits capture
/// just the affected branch and rebind earlier commands when it returns.
class TransformEditor {
public:
    using Entity = phi::ecs::Entity;
    using World = phi::ecs::World;
    using Transform = phi::scene::Transform;

    static phi::Result<Transform> read(const World& world, Entity entity, bool worldSpace);
    phi::Result<> set(World& world, Entity entity, const Transform& pose, bool worldSpace, bool dragging);
    phi::Result<> reparent(World& world, Entity entity, Entity parent);
    /// Reversible field swaps resolve the current entity on every transfer.
    /// No pointers into component pools survive a drag or structural undo.
    using Exchange = std::function<bool(World&, Entity)>;
    void property(const World& world, Entity entity, Exchange exchange, bool dragging = false);
    phi::Result<> translate(World& world, std::span<const Entity> selection, phi::Vec3 delta);
    void created(const World& world, Entity root);
    phi::Result<Entity> duplicate(World& world, Entity root, const phi::scene::ComponentSerializers& serializers);
    bool erase(World& world, Entity root, const phi::scene::ComponentSerializers& serializers);
    [[nodiscard]] Entity affected() const { return affected_; }
    void finish();
    bool undo(World& world, const phi::scene::ComponentSerializers* serializers = nullptr);
    bool redo(World& world, const phi::scene::ComponentSerializers* serializers = nullptr);
    void markSaved();
    [[nodiscard]] bool dirty() const { return revision_ != saved_; }

private:
    enum class Action { Pose, Property, Translate, Remove, Restore };
    struct State {
        Entity entity;
        Entity parent;
        Transform pose;
        phi::u64 revision;
        Action action = Action::Pose;
        std::string text{};
        std::vector<Entity> parts{};
        Exchange exchange{};
        std::vector<phi::Vec3> positions{};
    };
    State snapshot(const World& world, Entity entity) const;
    void remember(State before, bool dragging);
    bool capture(const World& world, State& state, const phi::scene::ComponentSerializers& serializers);
    bool restore(World& world, State& state, const phi::scene::ComponentSerializers& serializers);
    bool transfer(World& world, std::deque<State>& from, std::deque<State>& to,
                  const phi::scene::ComponentSerializers* serializers);

    std::deque<State> undo_, redo_;
    Entity dragging_, affected_;
    phi::u64 revision_ = 0, saved_ = 0, sequence_ = 0;
};

}  // namespace sandbox
