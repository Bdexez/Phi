#include "Roles.hpp"

#include <chrono>
#include <unordered_set>

namespace sandbox {
using namespace phi;

namespace {
std::string nextId() {
    static const auto epoch = std::chrono::system_clock::now().time_since_epoch().count();
    static u64 sequence = 0;  // all document edits run on the main thread
    return std::format("{:x}-{:x}", epoch, ++sequence);
}
}  // namespace

void addIdentities(scene::ComponentSerializers& serializers) {
    serializers.add<Identity>(
        "StudioIdentity",
        [](const Identity& identity, scene::Fields& out, const scene::EntityRefs&) {
            out["id"] = identity.id;
            if (!identity.role.empty()) out["role"] = identity.role;
        },
        [](Identity& identity, const scene::Fields& fields, const scene::EntityRefs&) -> Result<> {
            if (auto r = scene::parseField(fields, "id", identity.id); !r) return r;
            if (auto r = scene::parseField(fields, "role", identity.role); !r) return r;
            if (identity.id.empty()) return fail("missing studio identity");
            return {};
        });
}

void identifyBranch(ecs::World& world, ecs::Entity root) {
    for (auto part : scene::branch(world, root)) world.emplace<Identity>(part, nextId(), std::string{});
}

void identifyMissing(ecs::World& world) {
    world.view<const scene::Transform>().each([&](ecs::Entity entity, const scene::Transform&) {
        if (!world.has<Identity>(entity)) world.emplace<Identity>(entity, nextId(), std::string{});
    });
}

Result<> validateIdentities(const ecs::World& world) {
    std::unordered_set<std::string> ids, roles;
    Result<> result;
    world.view<const Identity>().each([&](const Identity& value) {
        if (!ids.insert(value.id).second) result = fail("duplicate studio ID '{}'", value.id);
        if (!value.role.empty() && !roles.insert(value.role).second) result = fail("duplicate role '{}'", value.role);
    });
    return result;
}

ecs::Entity role(const scene::Scene& level, std::string_view key) {
    ecs::Entity found;
    level.world().view<const Identity>().each([&](ecs::Entity entity, const Identity& value) {
        if (value.role == key) found = entity;
    });
    return found;
}

ecs::Entity cameraFor(const scene::Scene& level, bool playing) {
    const auto explicitCamera = role(level, playing ? "game" : "navigation");
    if (explicitCamera.valid()) return explicitCamera;
    if (role(level, "navigation").valid() || role(level, "game").valid()) return {};
    const auto legacy = level.findAll("Camera");
    return legacy.size() == 1 ? legacy.front() : ecs::Entity{};
}

}  // namespace sandbox
