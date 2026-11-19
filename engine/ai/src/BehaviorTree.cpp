#include <phi/ai/BehaviorTree.hpp>

#include <algorithm>

namespace phi::ai {

bool Blackboard::remove(std::string_view key) {
    const auto it = entries_.find(key);
    if (it == entries_.end()) {
        return false;
    }
    entries_.erase(it);
    return true;
}

NodeStatus SelectorNode::tick(BtContext& ctx) {
    const usize startIndex = (!reactive_ && hasRunning_) ? runningIndex_ : 0;
    for (usize i = startIndex; i < children_.size(); ++i) {
        if (!children_[i]) {
            continue;
        }
        const NodeStatus status = children_[i]->tick(ctx);
        if (status == NodeStatus::Running) {
            // If a higher-priority branch took over, reset the previously running lower branch.
            if (hasRunning_ && runningIndex_ != i && runningIndex_ < children_.size() && children_[runningIndex_]) {
                children_[runningIndex_]->reset();
            }
            runningIndex_ = i;
            hasRunning_ = true;
            return NodeStatus::Running;
        }
        if (status == NodeStatus::Success) {
            if (hasRunning_ && runningIndex_ != i && runningIndex_ < children_.size() && children_[runningIndex_]) {
                children_[runningIndex_]->reset();
            }
            hasRunning_ = false;
            runningIndex_ = 0;
            return NodeStatus::Success;
        }
    }
    hasRunning_ = false;
    runningIndex_ = 0;
    return NodeStatus::Failure;
}

void SelectorNode::reset() {
    hasRunning_ = false;
    runningIndex_ = 0;
    for (const BtNodePtr& child : children_) {
        if (child) {
            child->reset();
        }
    }
}

NodeStatus SequenceNode::tick(BtContext& ctx) {
    const usize startIndex = hasRunning_ ? runningIndex_ : 0;
    for (usize i = startIndex; i < children_.size(); ++i) {
        if (!children_[i]) {
            continue;
        }
        const NodeStatus status = children_[i]->tick(ctx);
        if (status == NodeStatus::Running) {
            runningIndex_ = i;
            hasRunning_ = true;
            return NodeStatus::Running;
        }
        if (status == NodeStatus::Failure) {
            hasRunning_ = false;
            runningIndex_ = 0;
            return NodeStatus::Failure;
        }
    }
    hasRunning_ = false;
    runningIndex_ = 0;
    return NodeStatus::Success;
}

void SequenceNode::reset() {
    hasRunning_ = false;
    runningIndex_ = 0;
    for (const BtNodePtr& child : children_) {
        if (child) {
            child->reset();
        }
    }
}

NodeStatus ParallelNode::tick(BtContext& ctx) {
    usize succeeded = 0;
    usize failed = 0;
    usize validCount = 0;
    for (const BtNodePtr& child : children_) {
        if (!child) {
            continue;
        }
        ++validCount;
        const NodeStatus status = child->tick(ctx);
        if (status == NodeStatus::Success) {
            ++succeeded;
        } else if (status == NodeStatus::Failure) {
            ++failed;
        }
    }
    if (validCount == 0) {
        return NodeStatus::Success;
    }
    if (requireAllSuccess_) {
        if (failed > 0) {
            return NodeStatus::Failure;
        }
        return succeeded == validCount ? NodeStatus::Success : NodeStatus::Running;
    }
    if (succeeded > 0) {
        return NodeStatus::Success;
    }
    return failed == validCount ? NodeStatus::Failure : NodeStatus::Running;
}

void ParallelNode::reset() {
    for (const BtNodePtr& child : children_) {
        if (child) {
            child->reset();
        }
    }
}

NodeStatus InverterNode::tick(BtContext& ctx) {
    if (!child_) {
        return NodeStatus::Failure;
    }
    const NodeStatus status = child_->tick(ctx);
    if (status == NodeStatus::Success) {
        return NodeStatus::Failure;
    }
    if (status == NodeStatus::Failure) {
        return NodeStatus::Success;
    }
    return NodeStatus::Running;
}

void InverterNode::reset() {
    if (child_) {
        child_->reset();
    }
}

NodeStatus CooldownNode::tick(BtContext& ctx) {
    if (remaining_ > 0.0f) {
        remaining_ = std::max(remaining_ - std::max(ctx.dt, 0.0f), 0.0f);
        if (remaining_ > 0.0f) {
            return NodeStatus::Failure;
        }
    }
    if (!child_) {
        return NodeStatus::Failure;
    }
    const NodeStatus status = child_->tick(ctx);
    if (status != NodeStatus::Running) {
        remaining_ = std::max(duration_, 0.0f);
    }
    return status;
}

void CooldownNode::reset() {
    remaining_ = 0.0f;
    if (child_) {
        child_->reset();
    }
}

NodeStatus ConditionNode::tick(BtContext& ctx) {
    return predicate_ && predicate_(ctx) ? NodeStatus::Success : NodeStatus::Failure;
}

NodeStatus ActionNode::tick(BtContext& ctx) {
    return callback_ ? callback_(ctx) : NodeStatus::Failure;
}

void updateBehaviorTrees(ecs::World& world, f32 dt) {
    world.view<BehaviorTreeRunner>().each([&](ecs::Entity entity, BehaviorTreeRunner& runner) {
        if (!runner.enabled || !runner.root) {
            return;
        }
        BtContext ctx{world, entity, runner.blackboard, dt};
        runner.lastStatus = runner.root->tick(ctx);
    });
}

}  // namespace phi::ai
