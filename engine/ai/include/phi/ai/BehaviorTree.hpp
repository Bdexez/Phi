#pragma once

#include <phi/core/Math.hpp>
#include <phi/core/Types.hpp>
#include <phi/ecs/World.hpp>

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace phi::ai {

/// Typed key-value memory shared by nodes of a Behavior Tree (UE5 UBlackboardComponent).
class Blackboard {
public:
    using Value = std::variant<bool, i32, f32, Vec3, std::string, ecs::Entity>;

    template <class T>
    void set(std::string_view key, T&& value) {
        entries_[std::string(key)] = Value(std::forward<T>(value));
    }

    template <class T>
    [[nodiscard]] const T* tryGet(std::string_view key) const {
        const auto it = entries_.find(key);
        if (it == entries_.end()) {
            return nullptr;
        }
        return std::get_if<T>(&it->second);
    }

    template <class T>
    [[nodiscard]] T getOr(std::string_view key, T fallback = {}) const {
        if (const T* found = tryGet<T>(key)) {
            return *found;
        }
        return fallback;
    }

    [[nodiscard]] bool has(std::string_view key) const { return entries_.contains(key); }
    bool remove(std::string_view key);
    void clear() { entries_.clear(); }
    [[nodiscard]] usize size() const { return entries_.size(); }

private:
    std::map<std::string, Value, std::less<>> entries_;
};

/// Execution result of a Behavior Tree node tick.
enum class NodeStatus : u8 {
    Success,
    Failure,
    Running,
};

/// Per-tick execution context passed to every Behavior Tree node.
struct BtContext {
    ecs::World& world;
    ecs::Entity entity;
    Blackboard& blackboard;
    f32 dt = 0.0f;
};

/// Base interface for all Behavior Tree nodes (composites, decorators, leaves).
class BtNode {
public:
    virtual ~BtNode() = default;
    [[nodiscard]] virtual NodeStatus tick(BtContext& ctx) = 0;
    virtual void reset() {}
};

using BtNodePtr = std::shared_ptr<BtNode>;

/// Tries children in order until one succeeds or returns Running (UE5 Selector).
/// When `reactive` is true, earlier higher-priority children are re-evaluated
/// every tick even while a later child is Running (aborting the lower-priority
/// branch when a higher-priority branch activates).
class SelectorNode final : public BtNode {
public:
    explicit SelectorNode(std::vector<BtNodePtr> children, bool reactive = true)
        : children_(std::move(children)), reactive_(reactive) {}

    [[nodiscard]] NodeStatus tick(BtContext& ctx) override;
    void reset() override;

private:
    std::vector<BtNodePtr> children_;
    usize runningIndex_ = 0;
    bool hasRunning_ = false;
    bool reactive_ = true;
};

/// Runs children in order until one fails or returns Running (UE5 Sequence).
class SequenceNode final : public BtNode {
public:
    explicit SequenceNode(std::vector<BtNodePtr> children) : children_(std::move(children)) {}

    [[nodiscard]] NodeStatus tick(BtContext& ctx) override;
    void reset() override;

private:
    std::vector<BtNodePtr> children_;
    usize runningIndex_ = 0;
    bool hasRunning_ = false;
};

/// Runs all children in parallel on each tick.
class ParallelNode final : public BtNode {
public:
    ParallelNode(std::vector<BtNodePtr> children, bool requireAllSuccess = true)
        : children_(std::move(children)), requireAllSuccess_(requireAllSuccess) {}

    [[nodiscard]] NodeStatus tick(BtContext& ctx) override;
    void reset() override;

private:
    std::vector<BtNodePtr> children_;
    bool requireAllSuccess_ = true;
};

/// Decorator flipping Success <-> Failure while passing Running through.
class InverterNode final : public BtNode {
public:
    explicit InverterNode(BtNodePtr child) : child_(std::move(child)) {}
    [[nodiscard]] NodeStatus tick(BtContext& ctx) override;
    void reset() override;

private:
    BtNodePtr child_;
};

/// Decorator blocking re-execution of its child for `duration` seconds after
/// completion (UE5 UBTDecorator_Cooldown).
class CooldownNode final : public BtNode {
public:
    CooldownNode(f32 duration, BtNodePtr child) : duration_(duration), child_(std::move(child)) {}
    [[nodiscard]] NodeStatus tick(BtContext& ctx) override;
    void reset() override;

private:
    f32 duration_ = 0.0f;
    f32 remaining_ = 0.0f;
    BtNodePtr child_;
};

/// Leaf node evaluating a boolean predicate (returns Success or Failure).
class ConditionNode final : public BtNode {
public:
    using Predicate = std::function<bool(BtContext&)>;
    explicit ConditionNode(Predicate predicate) : predicate_(std::move(predicate)) {}
    [[nodiscard]] NodeStatus tick(BtContext& ctx) override;

private:
    Predicate predicate_;
};

/// Leaf node executing an action callback.
class ActionNode final : public BtNode {
public:
    using Callback = std::function<NodeStatus(BtContext&)>;
    explicit ActionNode(Callback callback) : callback_(std::move(callback)) {}
    [[nodiscard]] NodeStatus tick(BtContext& ctx) override;

private:
    Callback callback_;
};

/// Fluent builder helpers for readable Behavior Tree definitions.
namespace bt {

[[nodiscard]] inline BtNodePtr selector(std::vector<BtNodePtr> children, bool reactive = true) {
    return std::make_shared<SelectorNode>(std::move(children), reactive);
}
[[nodiscard]] inline BtNodePtr sequence(std::vector<BtNodePtr> children) {
    return std::make_shared<SequenceNode>(std::move(children));
}
[[nodiscard]] inline BtNodePtr parallel(std::vector<BtNodePtr> children, bool requireAllSuccess = true) {
    return std::make_shared<ParallelNode>(std::move(children), requireAllSuccess);
}
[[nodiscard]] inline BtNodePtr inverter(BtNodePtr child) {
    return std::make_shared<InverterNode>(std::move(child));
}
[[nodiscard]] inline BtNodePtr cooldown(f32 duration, BtNodePtr child) {
    return std::make_shared<CooldownNode>(duration, std::move(child));
}
[[nodiscard]] inline BtNodePtr condition(ConditionNode::Predicate predicate) {
    return std::make_shared<ConditionNode>(std::move(predicate));
}
[[nodiscard]] inline BtNodePtr action(ActionNode::Callback callback) {
    return std::make_shared<ActionNode>(std::move(callback));
}

}  // namespace bt

/// ECS component executing a Behavior Tree with its own Blackboard.
struct BehaviorTreeRunner {
    BtNodePtr root;
    Blackboard blackboard;
    NodeStatus lastStatus = NodeStatus::Failure;
    bool enabled = true;
};

/// Ticks all enabled BehaviorTreeRunner components in `world`.
void updateBehaviorTrees(ecs::World& world, f32 dt);

}  // namespace phi::ai
