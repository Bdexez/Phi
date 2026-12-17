#pragma once

#include <phi/render/Components.hpp>
#include <phi/scene/Scene.hpp>
#include <phi/scene/Serialization.hpp>

namespace sandbox {

/// Document-local identity, independent of display names and ECS slot reuse.
struct Identity {
    std::string id;
    std::string role;
};

void addIdentities(phi::scene::ComponentSerializers& serializers);
void identifyBranch(phi::ecs::World& world, phi::ecs::Entity root);
void identifyMissing(phi::ecs::World& world);
phi::Result<> validateIdentities(const phi::ecs::World& world);
phi::ecs::Entity role(const phi::scene::Scene& scene, std::string_view key);
phi::ecs::Entity cameraFor(const phi::scene::Scene& scene, bool playing);

}  // namespace sandbox
