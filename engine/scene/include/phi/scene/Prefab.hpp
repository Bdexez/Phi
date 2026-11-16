#pragma once

#include <phi/core/Result.hpp>
#include <phi/ecs/World.hpp>
#include <phi/scene/Components.hpp>
#include <phi/scene/Serialization.hpp>

#include <span>
#include <string>
#include <string_view>

namespace phi::scene {

/// Tag attached to the root entity of an instantiated Prefab.
struct PrefabInstance {
    std::string prefabName;
};

/// Overrides a single serialized field on one entity inside a Prefab at
/// instantiation time (e.g. entityIndex = 0, component = "Transform",
/// field = "position", value = "10 0 5").
struct PrefabOverride {
    u32 entityIndex = 0;
    std::string component;
    std::string field;
    std::string value;
};

/// Reusable serialized entity hierarchy template with per-instance field
/// overrides (UE5 Blueprint/Prefab asset pattern).
class Prefab {
public:
    Prefab() = default;
    Prefab(std::string name, std::string text)
        : name_(std::move(name)), text_(std::move(text)) {}

    /// Captures `root` and its entire Parent/child hierarchy from `world`.
    /// Any Parent link on `root` itself is detached in the saved template so
    /// instances spawn as independent roots.
    [[nodiscard]] static Result<Prefab> createFromHierarchy(const ecs::World& world, ecs::Entity root,
                                                            const ComponentSerializers& serializers,
                                                            std::string name = {});

    [[nodiscard]] const std::string& name() const { return name_; }
    [[nodiscard]] const std::string& text() const { return text_; }
    [[nodiscard]] bool empty() const { return text_.empty(); }

    /// Spawns a fresh instance of the prefab into `world`, applying any
    /// `overrides` and an optional `rootTransform` to entity 0 (the root).
    /// Returns the spawned root entity.
    [[nodiscard]] Result<ecs::Entity> instantiate(
        ecs::World& world, const ComponentSerializers& serializers,
        const Transform* rootTransform = nullptr,
        std::span<const PrefabOverride> overrides = {}) const;

private:
    std::string name_;
    std::string text_;
};

}  // namespace phi::scene
