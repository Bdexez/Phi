#pragma once

#include <phi/render/Components.hpp>
#include <phi/render/Frustum.hpp>
#include <phi/scene/Scene.hpp>

#include <functional>
#include <optional>

namespace sandbox {
struct Hit {
    phi::ecs::Entity entity;
    std::optional<phi::usize> instance;
    float distance;
};

struct PickGeometry {
    phi::render::BoundingSphere bounds;
    const phi::assets::MeshData* triangles;
};

using GeometryLookup = std::function<std::optional<PickGeometry>(phi::render::MeshHandle)>;

std::optional<Hit> pick(const phi::ecs::World& world, const phi::render::Ray& ray, const GeometryLookup& lookup);
}  // namespace sandbox
