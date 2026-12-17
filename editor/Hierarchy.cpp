#include "Hierarchy.hpp"
#include "Roles.hpp"

#include <phi/core/Log.hpp>

#include <phi/scene/Prefab.hpp>

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <unordered_set>

namespace sandbox {

using namespace phi;

std::vector<HierarchyRow> hierarchyRows(const ecs::World& world, std::string_view filter) {
    std::vector<ecs::Entity> nodes;
    world.view<const scene::Transform>().each([&](ecs::Entity e, const scene::Transform&) { nodes.push_back(e); });
    std::ranges::sort(nodes, {}, &ecs::Entity::index);
    std::unordered_map<ecs::Entity, std::vector<ecs::Entity>> children;
    std::vector<ecs::Entity> roots;
    for (const auto entity : nodes) {
        const auto* link = world.tryGet<scene::Parent>(entity);
        if (link && world.has<scene::Transform>(link->entity)) {
            children[link->entity].push_back(entity);
        } else {
            roots.push_back(entity);
        }
    }

    std::vector<HierarchyRow> rows;
    std::unordered_set<ecs::Entity> visited;
    std::vector<std::pair<ecs::Entity, usize>> stack;
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : static_cast<int>(c); };
    const auto visit = [&](ecs::Entity root) {
        stack.emplace_back(root, 0);
        while (!stack.empty()) {
            const auto [entity, depth] = stack.back();
            stack.pop_back();
            if (!visited.insert(entity).second) {
                continue;
            }
            const auto* label = world.tryGet<scene::Name>(entity);
            const std::string_view name = label ? std::string_view(label->value) : "Unnamed";
            if (filter.empty() || !std::ranges::search(name, filter, {}, lower, lower).empty()) {
                rows.push_back({entity, depth, std::string(name)});
            }
            if (const auto it = children.find(entity); it != children.end()) {
                for (auto child = it->second.rbegin(); child != it->second.rend(); ++child) {
                    stack.emplace_back(*child, depth + 1);
                }
            }
        }
    };
    for (auto root : roots) {
        visit(root);
    }
    for (auto entity : nodes) {
        if (!visited.contains(entity)) {
            visit(entity);
        }
    }
    return rows;
}

std::span<const HierarchyRow> HierarchyCache::rows(const ecs::World& world, std::string_view filter) {
    bool changed = filter != filter_;
    usize n = 0;
    world.view<const scene::Transform>().each([&](ecs::Entity entity, const scene::Transform&) {
        const auto* link = world.tryGet<scene::Parent>(entity);
        const auto parent = link ? link->entity : ecs::Entity{};
        const auto* label = world.tryGet<scene::Name>(entity);
        const std::string_view name = label ? std::string_view(label->value) : "Unnamed";
        if (n == inputs_.size()) inputs_.emplace_back();
        auto& input = inputs_[n++];
        if (input.entity != entity || input.parent != parent || input.name != name) {
            input.entity = entity;
            input.parent = parent;
            input.name = name;
            changed = true;
        }
    });
    if (changed || n != inputs_.size()) {
        inputs_.resize(n);
        filter_ = filter;
        rows_ = hierarchyRows(world, filter);
    }
    return rows_;
}

Result<scene::Transform> TransformEditor::read(const World& world, Entity entity, bool worldSpace) {
    const auto* local = world.tryGet<Transform>(entity);
    if (!local) {
        return fail("Missing transform");
    }
    if (!worldSpace) {
        return *local;
    }
    const auto* global = world.tryGet<scene::WorldTransform>(entity);
    if (!global) {
        return fail("Missing world matrix");
    }
    return scene::decomposeTransform(global->matrix);
}

TransformEditor::State TransformEditor::snapshot(const World& world, Entity entity) const {
    const auto* link = world.tryGet<scene::Parent>(entity);
    const auto* pose = world.tryGet<Transform>(entity);
    return {entity, link ? link->entity : Entity{}, pose ? *pose : Transform{}, revision_};
}

void TransformEditor::remember(State before, bool dragging) {
    if (dragging_ != before.entity) {
        if (undo_.size() == 64) {
            undo_.pop_front();
        }
        undo_.push_back(std::move(before));
        redo_.clear();
    }
    revision_ = ++sequence_;
    dragging_ = dragging ? before.entity : Entity{};
}

Result<> TransformEditor::set(World& world, Entity entity, const Transform& pose, bool worldSpace, bool dragging) {
    if (!world.has<Transform>(entity)) {
        return fail("Missing transform");
    }
    Mat4 matrix = pose.localMatrix();
    if (const auto* link = world.tryGet<scene::Parent>(entity); worldSpace && link) {
        const auto* parent = world.tryGet<scene::WorldTransform>(link->entity);
        if (!parent || std::abs(glm::determinant(parent->matrix)) < 1e-8f) {
            return fail("Invalid parent matrix");
        }
        matrix = glm::inverse(parent->matrix) * matrix;
    }
    const auto local = scene::decomposeTransform(matrix);
    if (!local) {
        return std::unexpected(local.error());
    }
    remember(snapshot(world, entity), dragging);
    world.get<Transform>(entity) = *local;
    return {};
}

Result<> TransformEditor::reparent(World& world, Entity entity, Entity parent) {
    finish();
    if (!world.has<Transform>(entity)) {
        return fail("Missing transform");
    }
    const auto before = snapshot(world, entity);
    if (before.parent == parent) {
        return {};
    }
    scene::updateWorldTransforms(world);
    if (auto changed = scene::setParent(world, entity, parent, true); !changed) {
        return changed;
    }
    remember(before, false);
    return {};
}

void TransformEditor::finish() { dragging_ = {}; }

void TransformEditor::markSaved() {
    finish();
    saved_ = revision_;
}

void TransformEditor::property(const World& world, Entity entity, Exchange exchange, bool dragging) {
    if (!dragging) finish();
    auto state = snapshot(world, entity);
    state.action = Action::Property;
    state.exchange = std::move(exchange);
    remember(std::move(state), dragging);
}

Result<> TransformEditor::translate(World& world, std::span<const Entity> selection, Vec3 delta) {
    finish();
    if (selection.empty() || delta == Vec3(0)) return {};
    scene::updateWorldTransforms(world);
    std::unordered_set<Entity> selected(selection.begin(), selection.end());
    std::vector<Vec3> next;
    State state{};
    state.action = Action::Translate;
    state.revision = revision_;
    // Resolve every destination before modifying any pose. Descendants
    // inherit their ancestor's translation exactly once.
    for (const auto entity : selected) {
        const auto* pose = world.tryGet<Transform>(entity);
        if (!pose || world.has<render::Camera>(entity)) return fail("invalid selection");
        const auto* link = world.tryGet<scene::Parent>(entity);
        auto* ancestor = link;
        usize remaining = world.entityCount();
        while (ancestor && !selected.contains(ancestor->entity)) {
            if (remaining-- == 0) return fail("parent cycle");
            ancestor = world.tryGet<scene::Parent>(ancestor->entity);
        }
        if (ancestor) continue;
        Vec3 localDelta = delta;
        if (link) {
            const auto* parent = world.tryGet<scene::WorldTransform>(link->entity);
            if (!parent || std::abs(glm::determinant(parent->matrix)) < 1e-8f) return fail("invalid parent matrix");
            localDelta = Vec3(glm::inverse(parent->matrix) * Vec4(delta, 0));
        }
        const Vec3 position = pose->position + localDelta;
        if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z)) {
            return fail("invalid translation");
        }
        state.parts.push_back(entity);
        state.positions.push_back(pose->position);
        next.push_back(position);
    }
    if (state.parts.empty()) return fail("no movable root");
    state.entity = state.parts.front();
    for (usize i = 0; i < state.parts.size(); ++i) world.get<Transform>(state.parts[i]).position = next[i];
    remember(std::move(state), false);
    return {};
}

void TransformEditor::created(const World& world, Entity root) {
    finish();
    auto state = snapshot(world, root);
    state.action = Action::Remove;
    remember(std::move(state), false);
}

bool TransformEditor::capture(const World& world, State& state, const scene::ComponentSerializers& serializers) {
    if (!world.has<Transform>(state.entity)) {
        return false;
    }
    state.parts = scene::branch(world, state.entity);
    const std::unordered_set<Entity> removed(state.parts.begin(), state.parts.end());
    bool referenced = false;
    world.view<const render::SkinnedMesh>().each([&](Entity owner, const render::SkinnedMesh& skin) {
        if (removed.contains(owner)) return;
        for (const auto joint : skin.joints) {
            if (removed.contains(joint)) {
                log::error("studio", "cannot remove joint {} used by skin {}", joint.index, owner.index);
                referenced = true;
            }
        }
    });
    if (referenced) return false;
    if (const auto coverage = serializers.checkCoverage(world, state.parts); !coverage) {
        log::error("studio", "{}", coverage.error().message);
        return false;
    }
    const auto prefab = scene::Prefab::createFromHierarchy(world, state.entity, serializers);
    if (!prefab) {
        return false;
    }
    // Verify resource names and entity references before destroying anything.
    World scratch;
    const auto decoded = serializers.load(scratch, prefab->text());
    if (!decoded || decoded->size() != state.parts.size()) {
        if (!decoded) log::error("studio", "{}", decoded.error().message);
        return false;
    }
    state.text = prefab->text();
    state.action = Action::Restore;
    return true;
}

Result<ecs::Entity> TransformEditor::duplicate(World& world, Entity root,
                                                const scene::ComponentSerializers& serializers) {
    if (!world.has<Transform>(root)) return fail("missing root transform");
    const auto parts = scene::branch(world, root);
    if (auto coverage = serializers.checkCoverage(world, parts); !coverage) return std::unexpected(coverage.error());
    // Resolve every file-local reference against the copies, including skin
    // joints. A generic ECS clone can only fix up the Parent link.
    const auto state = snapshot(world, root);
    const auto prefab = scene::Prefab::createFromHierarchy(world, root, serializers);
    if (!prefab) return std::unexpected(prefab.error());
    const auto copies = serializers.load(world, prefab->text());
    if (!copies) return std::unexpected(copies.error());
    if (copies->size() != parts.size() || copies->empty() || !scene::setParent(world, copies->front(), state.parent)) {
        for (auto entity : *copies) world.destroy(entity);
        return fail("incomplete branch copy");
    }
    const auto copy = copies->front();
    if (world.has<Identity>(root)) identifyBranch(world, copy);
    created(world, copy);
    return copy;
}

bool TransformEditor::erase(World& world, Entity root, const scene::ComponentSerializers& serializers) {
    finish();
    if (!world.has<Transform>(root)) {
        return false;
    }
    auto state = snapshot(world, root);
    if (!capture(world, state, serializers)) {
        return false;
    }
    remember(std::move(state), false);
    scene::destroyHierarchy(world, root);
    return true;
}

bool TransformEditor::restore(World& world, State& state, const scene::ComponentSerializers& serializers) {
    if (state.parent.valid() && !world.alive(state.parent)) {
        return false;
    }
    const auto created = serializers.load(world, state.text);
    if (!created) {
        return false;
    }
    if (created->size() != state.parts.size() || created->empty() ||
        !scene::setParent(world, created->front(), state.parent)) {
        for (const auto entity : *created) {
            world.destroy(entity);
        }
        return false;
    }
    // Prefab uses branch order and the loader returns entities in file order.
    // Include generations in the keys: a recycled slot is unrelated.
    std::unordered_map<Entity, Entity> remap;
    for (usize i = 0; i < created->size(); ++i) {
        remap.emplace(state.parts[i], (*created)[i]);
    }
    const auto rebind = [&](Entity& entity) {
        if (const auto it = remap.find(entity); it != remap.end()) {
            entity = it->second;
        }
    };
    for (auto* stack : {&undo_, &redo_}) {
        for (auto& command : *stack) {
            rebind(command.entity);
            rebind(command.parent);
            if (command.action == Action::Translate) {
                for (auto& entity : command.parts) rebind(entity);
            }
        }
    }
    state.entity = created->front();
    state.action = Action::Remove;
    state.text.clear();
    state.parts.clear();
    return true;
}

bool TransformEditor::transfer(World& world, std::deque<State>& from, std::deque<State>& to,
                               const scene::ComponentSerializers* serializers) {
    finish();
    affected_ = {};
    while (!from.empty()) {
        auto& state = from.back();
        if (state.action != Action::Restore && !world.has<Transform>(state.entity)) {
            from.pop_back();
            continue;
        }
        const u64 nextRevision = state.revision;
        if (state.action == Action::Translate) {
            for (const auto e : state.parts) {
                if (!world.has<Transform>(e)) return false;
            }
            for (usize i = 0; i < state.parts.size(); ++i) {
                std::swap(world.get<Transform>(state.parts[i]).position, state.positions[i]);
            }
        } else if (state.action == Action::Property) {
            if (!state.exchange(world, state.entity)) return false;
        } else if (state.action == Action::Pose) {
            const auto current = snapshot(world, state.entity);
            if (!scene::setParent(world, state.entity, state.parent)) {
                return false;
            }
            world.get<Transform>(state.entity) = state.pose;
            state = current;
        } else if (state.action == Action::Remove) {
            if (!serializers || !capture(world, state, *serializers)) {
                return false;
            }
            scene::destroyHierarchy(world, state.entity);
        } else if (!serializers || !restore(world, state, *serializers)) {
            return false;
        }
        affected_ = world.alive(state.entity) ? state.entity : Entity{};
        state.revision = revision_;
        revision_ = nextRevision;
        to.push_back(std::move(state));
        from.pop_back();
        return true;
    }
    return false;
}

bool TransformEditor::undo(World& world, const scene::ComponentSerializers* serializers) {
    return transfer(world, undo_, redo_, serializers);
}
bool TransformEditor::redo(World& world, const scene::ComponentSerializers* serializers) {
    return transfer(world, redo_, undo_, serializers);
}

}  // namespace sandbox
