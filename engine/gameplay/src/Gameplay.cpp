#include <phi/gameplay/Gameplay.hpp>

#include <algorithm>

#include <phi/scene/Components.hpp>
#include <phi/scene/Scene.hpp>

namespace phi::gameplay {

void updateRotators(ecs::World& world, f32 delta) {
    world.view<Rotator, scene::Transform>().each([&](ecs::Entity, const Rotator& rotator, scene::Transform& transform) {
        const f32 length = glm::length(rotator.axis);
        if (length < 1e-6f || rotator.speed == 0.0f) {
            return;
        }
        transform.rotation =
            glm::normalize(glm::angleAxis(rotator.speed * delta, rotator.axis / length) * transform.rotation);
    });
}

std::vector<Collected> updateCollectibles(ecs::World& world, const Vec3& eyes, f32 height) {
    std::vector<ecs::Entity> reached;
    std::as_const(world).view<const Collectible, const scene::WorldTransform>().each(
        [&](ecs::Entity entity, const Collectible& collectible, const scene::WorldTransform& placed) {
            const Vec3 at(placed.matrix[3]);
            // The body's point nearest to it, from the feet up to the eyes.
            const Vec3 body(eyes.x, std::clamp(at.y, eyes.y - std::max(height, 0.0f), eyes.y), eyes.z);
            if (glm::length(at - body) <= collectible.radius) {
                reached.push_back(entity);
            }
        });
    std::vector<Collected> collected;
    for (const ecs::Entity entity : reached) {
        const auto* name = world.tryGet<scene::Name>(entity);
        collected.push_back({name != nullptr ? name->value : std::string(), world.get<Collectible>(entity).points, 0});
        scene::destroyHierarchy(world, entity);
    }
    const usize remaining = collectibleCount(world);
    for (Collected& item : collected) {
        item.remaining = remaining;
    }
    return collected;
}

usize collectibleCount(const ecs::World& world) {
    usize count = 0;
    world.view<const Collectible>().each([&](ecs::Entity, const Collectible&) { ++count; });
    return count;
}

void addComponentSerializers(scene::ComponentSerializers& serializers) {
    using scene::EntityRefs;
    using scene::Fields;
    serializers.add<Rotator>(
        "Rotator",
        [](const Rotator& rotator, Fields& out, const EntityRefs&) {
            out["axis"] = scene::formatField(rotator.axis);
            out["speed"] = scene::formatField(rotator.speed);
        },
        [](Rotator& rotator, const Fields& in, const EntityRefs&) -> Result<> {
            if (auto parsed = scene::parseField(in, "axis", rotator.axis); !parsed) {
                return parsed;
            }
            return scene::parseField(in, "speed", rotator.speed);
        });
    serializers.add<Collectible>(
        "Collectible",
        [](const Collectible& collectible, Fields& out, const EntityRefs&) {
            out["radius"] = scene::formatField(collectible.radius);
            out["points"] = scene::formatField(collectible.points);
        },
        [](Collectible& collectible, const Fields& in, const EntityRefs&) -> Result<> {
            if (auto parsed = scene::parseField(in, "radius", collectible.radius); !parsed) {
                return parsed;
            }
            return scene::parseField(in, "points", collectible.points);
        });
    serializers.add<Player>(
        "Player", [](const Player&, Fields&, const EntityRefs&) {},
        [](Player&, const Fields&, const EntityRefs&) -> Result<> { return {}; });
}

}  // namespace phi::gameplay
