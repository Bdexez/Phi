#pragma once

#include <phi/core/Reflection.hpp>
#include <phi/ecs/World.hpp>

#include <any>
#include <functional>
#include <span>
#include <string>
#include <vector>

namespace phi::editor {

/// The components the level editor knows how to show and edit (its Details
/// panel), like UE5's details customizations: each is reflected (its
/// editable properties) and can be found on an entity, copied and restored
/// (for undo). Applications add their own components next to the engine's:
///
///   auto editors = editor::ComponentEditors::withEngineComponents();
///   editors.add<Spin>("Spin").property("speed", &Spin::speed).range(0.0, 10.0);
class ComponentEditors {
public:
    struct Entry {
        TypeId type = 0;
        std::string title;
        /// The entity's component, or null.
        std::function<void*(ecs::World&, ecs::Entity)> find;
        /// A copy of a component, and putting one back.
        std::function<std::any(const void*)> copy;
        std::function<void(void*, const std::any&)> assign;
    };

    /// Registers `T` under `title`; declare its editable properties on the
    /// returned builder. Registering a type again replaces it.
    template <class T>
    reflect::TypeBuilder<T> add(std::string title) {
        std::erase_if(entries_, [](const Entry& entry) { return entry.type == typeId<T>(); });
        entries_.push_back(Entry{
            .type = typeId<T>(),
            .title = title,
            .find = [](ecs::World& world, ecs::Entity entity) -> void* { return world.tryGet<T>(entity); },
            .copy = [](const void* component) { return std::any(*static_cast<const T*>(component)); },
            .assign = [](void* component, const std::any& value) {
                *static_cast<T*>(component) = std::any_cast<const T&>(value);
            },
        });
        return registry_.registerType<T>(std::move(title));
    }

    /// Reflects a type used inside components (a nested struct), without
    /// listing it as a component.
    template <class T>
    reflect::TypeBuilder<T> addNested(std::string name) {
        return registry_.registerType<T>(std::move(name));
    }

    /// The engine's components: Transform, Camera, MeshRenderer, lights,
    /// sky and fog, post-process volumes, decals, camera shakes, rigid
    /// bodies and colliders, particle emitters.
    [[nodiscard]] static ComponentEditors withEngineComponents();

    [[nodiscard]] const reflect::TypeRegistry& registry() const { return registry_; }
    [[nodiscard]] std::span<const Entry> entries() const { return entries_; }
    [[nodiscard]] const Entry* find(TypeId type) const;

private:
    reflect::TypeRegistry registry_;
    std::vector<Entry> entries_;
};

}  // namespace phi::editor
