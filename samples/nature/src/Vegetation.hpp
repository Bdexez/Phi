#pragma once

// Grass, flowers, reeds, trees, bushes and rocks scattered over the valley
// where its ground lets them grow, drawn as GPU-instanced batches
// (render::InstancedMesh): tens of thousands of plants in a few draw calls.
//
// Grass is cut into 16 m chunks, so only those near the camera are drawn
// and swayed. The wind is a shear of each instance's transform, recomputed
// on the job system's threads every frame: gusts roll across the meadow,
// tips bend most, trunks barely move.

#include "Terrain.hpp"

#include <phi/core/JobSystem.hpp>
#include <phi/render/Renderer.hpp>
#include <phi/scene/Scene.hpp>

#include <functional>
#include <string>
#include <vector>

namespace nature {

struct VegetationSettings {
    f32 grassDensity = 1.0f;  ///< 1: a tuft every ~0.75 m on the meadow.
    /// Points to keep free of trees and bushes (the camera's tour goes there).
    std::function<bool(const Vec2&)> keepClear;
};

struct VegetationCounts {
    u32 grass = 0;
    u32 flowers = 0;
    u32 reeds = 0;
    u32 trees = 0;
    u32 bushes = 0;
    u32 rocks = 0;
};

class Vegetation {
public:
    void build(const Valley& valley, phi::render::IRenderer& renderer, phi::scene::Scene& scene,
               phi::JobSystem& jobs, const VegetationSettings& settings);
    /// Wind and draw distance. `wind` 0 is still air, 1 a breeze, 2 a gale.
    void update(phi::ecs::World& world, const Vec3& camera, f32 seconds, f32 wind, f32 grassDistance,
                phi::JobSystem& jobs);

    [[nodiscard]] const VegetationCounts& counts() const { return counts_; }
    /// Materials shared with the rest of the scene (logs, campfire stones).
    [[nodiscard]] phi::render::MaterialHandle barkMaterial() const { return bark_; }
    [[nodiscard]] phi::render::MaterialHandle rockMaterial() const { return rockMaterial_; }
    [[nodiscard]] phi::render::MeshHandle rockMesh(u32 variant) const { return rocks_[variant % rocks_.size()]; }

private:
    struct Placement {
        Vec3 position{0.0f};
        phi::Quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
        Vec3 scale{1.0f};
    };
    /// One instanced batch: the same placements drawn by one or more
    /// (mesh, material) pairs, like a tree's trunk and crown.
    struct Batch {
        std::vector<phi::ecs::Entity> entities;
        std::vector<Placement> placements;
        f32 flex = 0.0f;   ///< How much the wind bends it (0: rigid).
        bool chunked = false;  ///< Drawn only near the camera.
        Vec2 center{0.0f};
        f32 radius = 0.0f;
        bool visible = true;
    };

    struct Part {
        phi::render::MeshHandle mesh;
        phi::render::MaterialHandle material;
    };
    void addBatch(phi::scene::Scene& scene, const std::string& name, const std::vector<Part>& parts,
                  std::vector<Placement> placements, f32 flex, bool castShadows, bool chunked);
    [[nodiscard]] static phi::Mat4 matrix(const Placement& placement, const phi::Mat4& shear);

    std::vector<Batch> batches_;
    VegetationCounts counts_;
    phi::render::MaterialHandle bark_;
    phi::render::MaterialHandle rockMaterial_;
    std::vector<phi::render::MeshHandle> rocks_;
};

}  // namespace nature
