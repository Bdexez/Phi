#include <phi/scene/Prefab.hpp>

#include <phi/core/Config.hpp>
#include <phi/scene/Scene.hpp>

#include <format>

namespace phi::scene {
namespace {

std::string applyOverridesToText(std::string_view baseText,
                                 std::span<const PrefabOverride> overrides,
                                 bool stripRootParent) {
    auto config = Config::parse(baseText);
    if (!config) {
        return std::string(baseText);
    }

    // Reconstruct key-value map so overrides replace existing keys cleanly.
    std::map<std::string, std::string, std::less<>> entries;
    for (const auto& [key, value] : config->entries()) {
        if (stripRootParent && (key == "entity.0.Parent" || key.starts_with("entity.0.Parent."))) {
            continue;
        }
        entries[key] = value;
    }
    for (const PrefabOverride& ov : overrides) {
        std::string key = ov.field.empty()
                              ? std::format("entity.{}.{}", ov.entityIndex, ov.component)
                              : std::format("entity.{}.{}.{}", ov.entityIndex, ov.component, ov.field);
        entries[std::move(key)] = ov.value;
    }

    std::string out = "# phi prefab\n";
    for (const auto& [key, value] : entries) {
        out += std::format("{} = {}\n", key, value);
    }
    return out;
}

}  // namespace

Result<Prefab> Prefab::createFromHierarchy(const ecs::World& world, ecs::Entity root,
                                           const ComponentSerializers& serializers, std::string name) {
    if (!world.alive(root)) {
        return fail("Prefab::createFromHierarchy: root entity is not alive");
    }
    const std::vector<ecs::Entity> entities = branch(world, root);
    if (entities.empty()) {
        return fail("Prefab::createFromHierarchy: empty hierarchy");
    }
    std::string raw = serializers.saveEntities(world, entities);
    // Detach any external Parent on the prefab root so instances spawn cleanly.
    std::string cleaned = applyOverridesToText(raw, {}, true);
    if (name.empty()) {
        if (const Name* n = world.tryGet<Name>(root)) {
            name = n->value;
        }
    }
    return Prefab(std::move(name), std::move(cleaned));
}

Result<ecs::Entity> Prefab::instantiate(ecs::World& world, const ComponentSerializers& serializers,
                                        const Transform* rootTransform,
                                        std::span<const PrefabOverride> overrides) const {
    if (text_.empty()) {
        return fail("Prefab::instantiate: prefab '{}' is empty", name_);
    }
    const std::string effectiveText =
        overrides.empty() ? text_ : applyOverridesToText(text_, overrides, false);
    auto created = serializers.load(world, effectiveText);
    if (!created) {
        return std::unexpected(created.error());
    }
    if (created->empty()) {
        return fail("Prefab::instantiate: prefab '{}' produced no entities", name_);
    }

    const ecs::Entity root = created->front();
    if (rootTransform != nullptr) {
        if (Transform* transform = world.tryGet<Transform>(root)) {
            *transform = *rootTransform;
        } else {
            world.emplace<Transform>(root, *rootTransform);
        }
    }
    if (!world.has<PrefabInstance>(root)) {
        world.emplace<PrefabInstance>(root, PrefabInstance{name_});
    } else {
        world.get<PrefabInstance>(root).prefabName = name_;
    }
    return root;
}

}  // namespace phi::scene
