#include "Picking.hpp"

#include <cmath>
#include <limits>

namespace sandbox {
using namespace phi;

namespace {
// Transform rays, not triangle buffers. Keep the direction unnormalised
// after inversion so the parameter is still measured in world metres.
float triangleDistance(const render::Ray& ray, const Mat4& matrix, const assets::MeshData& mesh) {
    float nearest = std::numeric_limits<float>::infinity();
    const float determinant = glm::determinant(matrix);
    if (!std::isfinite(determinant) || determinant == 0) return nearest;
    const auto inverse = glm::inverse(matrix);
    const Vec3 origin(inverse * Vec4(ray.origin, 1));
    const Vec3 direction(inverse * Vec4(ray.direction, 0));
    for (usize i = 0; i + 2 < mesh.indices.size(); i += 3) {
        const auto a = mesh.indices[i], b = mesh.indices[i + 1], c = mesh.indices[i + 2];
        if (std::max({a, b, c}) >= mesh.vertices.size()) continue;
        const Vec3 start = mesh.vertices[a].position;
        const Vec3 ab = mesh.vertices[b].position - start;
        const Vec3 ac = mesh.vertices[c].position - start;
        const Vec3 p = glm::cross(direction, ac);
        const float det = glm::dot(ab, p);
        if (std::abs(det) < 1e-8f) continue;
        const Vec3 offset = origin - start;
        const float u = glm::dot(offset, p) / det;
        if (u < 0 || u > 1) continue;
        const Vec3 q = glm::cross(offset, ab);
        const float v = glm::dot(direction, q) / det;
        if (v < 0 || u + v > 1) continue;
        const float distance = glm::dot(ac, q) / det;
        if (distance > 0 && distance < nearest) nearest = distance;
    }
    return nearest;
}
}  // namespace

std::optional<Hit> pick(const ecs::World& world, const render::Ray& ray, const GeometryLookup& lookup) {
    std::optional<Hit> best;
    const auto consider = [&](ecs::Entity entity, std::optional<usize> instance, const PickGeometry& geometry,
                              const Mat4& matrix) {
        const auto bound = render::intersect(ray, render::transformSphere(geometry.bounds, matrix));
        if (!bound || (best && *bound >= best->distance)) return;
        const float distance = geometry.triangles ? triangleDistance(ray, matrix, *geometry.triangles)
                                                  : (*bound > 0 ? *bound : std::numeric_limits<float>::max());
        if (std::isfinite(distance) && (!best || distance < best->distance)) best = Hit{entity, instance, distance};
    };
    world.view<const render::MeshRenderer, const scene::WorldTransform>().each(
        [&](ecs::Entity e, const render::MeshRenderer& mesh, const scene::WorldTransform& pose) {
            if (!mesh.visible) return;
            if (auto geometry = lookup(mesh.mesh)) {
                if (world.has<render::SkinnedMesh>(e)) geometry->triangles = nullptr;
                consider(e, {}, *geometry, pose.matrix);
            }
        });
    world.view<const render::InstancedMesh, const scene::WorldTransform>().each(
        [&](ecs::Entity e, const render::InstancedMesh& batch, const scene::WorldTransform& pose) {
            if (!batch.visible) return;
            if (const auto geometry = lookup(batch.mesh)) {
                for (usize i = 0; i < batch.instances.size(); ++i) consider(e, i, *geometry, pose.matrix * batch.instances[i]);
            }
        });
    return best;
}
}  // namespace sandbox
