#include "Vegetation.hpp"

#include "Meshes.hpp"
#include "Noise.hpp"
#include "Textures.hpp"

#include <phi/core/Log.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <map>
#include <numbers>

namespace nature {

using namespace phi;

namespace {

constexpr f32 kPi = std::numbers::pi_v<f32>;
constexpr f32 kChunk = 16.0f;
constexpr f32 kGrassReach = 104.0f;  ///< Grass grows within this square.

/// Random numbers tied to a spot, the same whichever thread asks.
struct SpotRandom {
    u32 state;
    SpotRandom(i32 x, i32 z, u32 seed) : state(hash(x, z, seed)) {}
    f32 next() {
        state = hash(state + 0x6d2b79f5U);
        return unitFloat(state);
    }
};

Quat yawTilt(f32 yaw, f32 tiltX, f32 tiltZ) {
    return glm::angleAxis(tiltX, Vec3(1.0f, 0.0f, 0.0f)) * glm::angleAxis(tiltZ, Vec3(0.0f, 0.0f, 1.0f)) *
           glm::angleAxis(yaw, Vec3(0.0f, 1.0f, 0.0f));
}

}  // namespace

Mat4 Vegetation::matrix(const Placement& placement, const Mat4& shear) {
    Mat4 m = glm::translate(Mat4(1.0f), placement.position) * shear * glm::mat4_cast(placement.rotation);
    return glm::scale(m, placement.scale);
}

void Vegetation::addBatch(scene::Scene& scene, const std::string& name, const std::vector<Part>& parts,
                          std::vector<Placement> placements, f32 flex, bool castShadows, bool chunked) {
    if (placements.empty()) {
        return;
    }
    Batch batch;
    batch.flex = flex;
    batch.chunked = chunked;
    Vec2 low(1e9f);
    Vec2 high(-1e9f);
    for (const Placement& placement : placements) {
        low = glm::min(low, Vec2(placement.position.x, placement.position.z));
        high = glm::max(high, Vec2(placement.position.x, placement.position.z));
    }
    batch.center = (low + high) * 0.5f;
    batch.radius = glm::length(high - low) * 0.5f;
    std::vector<Mat4> instances;
    instances.reserve(placements.size());
    for (const Placement& placement : placements) {
        instances.push_back(matrix(placement, Mat4(1.0f)));
    }
    for (const Part& part : parts) {
        const ecs::Entity entity = scene.createEntity(name);
        scene.world().emplace<render::InstancedMesh>(
            entity, render::InstancedMesh{.mesh = part.mesh,
                                          .material = part.material,
                                          .instances = instances,
                                          .visible = true,
                                          .castShadows = castShadows});
        batch.entities.push_back(entity);
    }
    batch.placements = std::move(placements);
    batches_.push_back(std::move(batch));
}

void Vegetation::build(const Valley& valley, render::IRenderer& renderer, scene::Scene& scene, JobSystem& jobs,
                       const VegetationSettings& settings) {
    using render::AlphaMode;
    using render::MaterialDesc;
    using render::TextureColorSpace;

    // --- Materials ----------------------------------------------------------------
    // A textured, rough material; the rest is set by the caller.
    const auto textured = [&](const assets::ImageData& albedo, f32 roughness) {
        MaterialDesc desc;
        desc.albedo = renderer.createTexture(albedo);
        desc.roughness = roughness;
        return desc;
    };
    std::array<render::MaterialHandle, 3> grassMaterials;
    for (u32 i = 0; i < grassMaterials.size(); ++i) {
        MaterialDesc desc = textured(makeGrassBladeTexture(static_cast<f32>(i) * 0.45f), 0.7f);
        desc.specular = 0.35f;
        grassMaterials[i] = renderer.createMaterial(desc);
    }
    MaterialDesc reedDesc = textured(makeGrassBladeTexture(0.25f), 0.6f);
    reedDesc.baseColor = Vec4(0.75f, 0.8f, 0.6f, 1.0f);
    reedDesc.specular = 0.4f;
    const render::MaterialHandle reedMaterial = renderer.createMaterial(reedDesc);
    const std::array<Vec3, 4> petals = {Vec3(0.85f, 0.85f, 0.8f), Vec3(0.95f, 0.7f, 0.05f), Vec3(0.35f, 0.15f, 0.7f),
                                        Vec3(0.8f, 0.06f, 0.03f)};
    std::array<render::MaterialHandle, 4> flowerMaterials;
    for (u32 i = 0; i < petals.size(); ++i) {
        flowerMaterials[i] = renderer.createMaterial(textured(makeFlowerTexture(petals[i]), 0.6f));
    }
    // Leaf cards: cut out along their alpha, in their shadows too.
    const auto leaves = [&](u32 seed, const Vec3& dark, const Vec3& light) {
        MaterialDesc desc = textured(makeLeafTexture(seed, dark, light), 0.7f);
        desc.specular = 0.35f;
        desc.alphaMode = AlphaMode::Mask;
        desc.alphaCutoff = 0.5f;
        return renderer.createMaterial(desc);
    };
    const render::MaterialHandle oakLeaves = leaves(1, Vec3(0.015f, 0.045f, 0.01f), Vec3(0.1f, 0.21f, 0.03f));
    const render::MaterialHandle birchLeaves = leaves(2, Vec3(0.04f, 0.09f, 0.015f), Vec3(0.2f, 0.3f, 0.05f));
    const render::MaterialHandle autumnLeaves = leaves(3, Vec3(0.2f, 0.04f, 0.01f), Vec3(0.75f, 0.32f, 0.03f));
    const render::MaterialHandle bushLeaves = leaves(4, Vec3(0.01f, 0.035f, 0.01f), Vec3(0.07f, 0.16f, 0.03f));
    // Needle skirts are seen from below too.
    MaterialDesc needleDesc = textured(makeNeedleTexture(), 0.85f);
    needleDesc.specular = 0.3f;
    needleDesc.doubleSided = true;
    const render::MaterialHandle needles = renderer.createMaterial(needleDesc);
    const auto surface = [&](const SurfaceTextures& textures, const Vec4& tint, f32 roughness) {
        MaterialDesc desc = textured(textures.albedo, roughness);
        desc.baseColor = tint;
        desc.normalMap = renderer.createTexture(textures.normal, TextureColorSpace::Linear);
        return renderer.createMaterial(desc);
    };
    bark_ = surface(makeBarkTextures(false), Vec4(1.0f), 0.9f);
    const render::MaterialHandle birchBark = surface(makeBarkTextures(true), Vec4(1.0f), 0.75f);
    const SurfaceTextures rockTextures = makeRockTextures();
    rockMaterial_ = surface(rockTextures, Vec4(1.0f), 0.8f);
    const render::MaterialHandle mossyRock = surface(rockTextures, Vec4(0.75f, 0.95f, 0.55f, 1.0f), 0.85f);

    // --- Meshes -------------------------------------------------------------------
    std::array<render::MeshHandle, 3> grassMeshes;
    for (u32 i = 0; i < grassMeshes.size(); ++i) {
        grassMeshes[i] = renderer.createMesh(makeGrassClump(100 + i, GrassShape{}));
    }
    const render::MeshHandle reedMesh = renderer.createMesh(makeGrassClump(
        200, GrassShape{.blades = 10, .radius = 0.25f, .minHeight = 0.9f, .maxHeight = 1.7f, .minWidth = 0.02f,
                        .maxWidth = 0.03f, .bend = 0.15f}));
    const std::array<render::MeshHandle, 2> flowerMeshes = {renderer.createMesh(makeFlowerClump(300)),
                                                            renderer.createMesh(makeFlowerClump(301))};
    const auto tree = [&](const TreeMeshes& meshes) {
        return std::pair(renderer.createMesh(meshes.trunk), renderer.createMesh(meshes.crown));
    };
    std::array<std::pair<render::MeshHandle, render::MeshHandle>, 3> pineMeshes;
    std::array<std::pair<render::MeshHandle, render::MeshHandle>, 3> oakMeshes;
    std::array<std::pair<render::MeshHandle, render::MeshHandle>, 2> birchMeshes;
    for (u32 i = 0; i < 3; ++i) {
        pineMeshes[i] = tree(makePine(400 + i));
        oakMeshes[i] = tree(makeBroadleaf(500 + i, false));
    }
    for (u32 i = 0; i < 2; ++i) {
        birchMeshes[i] = tree(makeBroadleaf(600 + i, true));
    }
    std::array<render::MeshHandle, 3> bushMeshes;
    for (u32 i = 0; i < bushMeshes.size(); ++i) {
        bushMeshes[i] = renderer.createMesh(makeBush(700 + i));
    }
    for (u32 i = 0; i < 5; ++i) {
        rocks_.push_back(renderer.createMesh(makeRock(800 + i)));
    }
    const render::MeshHandle logMesh = renderer.createMesh(makeLog(4.0f, 0.28f));

    const Vec2 lake = valley.lakeCenter();
    const Vec3 camp = valley.clearing();
    const auto lakeDistance = [&](const Vec2& p) {
        const Vec2 offset = p - lake;
        return glm::length(offset) - valley.lakeRadius(std::atan2(offset.y, offset.x));
    };
    const auto campDistance = [&](const Vec2& p) { return glm::length(p - Vec2(camp.x, camp.z)); };
    const auto clear = [&](const Vec2& p) { return settings.keepClear && settings.keepClear(p); };

    // --- Grass, flowers and reeds, chunk by chunk, in parallel -----------------------
    const i32 chunksPerSide = static_cast<i32>(2.0f * kGrassReach / kChunk);
    struct ChunkPlants {
        std::array<std::vector<Placement>, 3> grass;
        std::array<std::vector<Placement>, 4> flowers;
        std::vector<Placement> reeds;
    };
    std::vector<ChunkPlants> chunks(static_cast<usize>(chunksPerSide * chunksPerSide));
    const f32 spacing = 0.75f / std::sqrt(std::max(settings.grassDensity, 0.05f));
    jobs.parallelFor(chunks.size(), 1, [&](usize begin, usize end) {
        for (usize index = begin; index < end; ++index) {
            ChunkPlants& plants = chunks[index];
            const f32 x0 = -kGrassReach + static_cast<f32>(static_cast<i32>(index) % chunksPerSide) * kChunk;
            const f32 z0 = -kGrassReach + static_cast<f32>(static_cast<i32>(index) / chunksPerSide) * kChunk;
            const i32 cells = static_cast<i32>(kChunk / spacing);
            for (i32 cz = 0; cz < cells; ++cz) {
                for (i32 cx = 0; cx < cells; ++cx) {
                    const i32 gx = static_cast<i32>(std::lround(x0 / spacing)) + cx;
                    const i32 gz = static_cast<i32>(std::lround(z0 / spacing)) + cz;
                    SpotRandom random(gx, gz, 1001u);
                    const f32 x = x0 + (static_cast<f32>(cx) + random.next()) * spacing;
                    const f32 z = z0 + (static_cast<f32>(cz) + random.next()) * spacing;
                    const Ground g = valley.ground(x, z);
                    const f32 chance = g.grass * (0.6f + 0.4f * g.lush) * (1.0f - 0.5f * g.forest) *
                                       (1.0f - smoothstep(0.25f, 0.35f, g.slope));
                    if (random.next() >= chance) {
                        continue;
                    }
                    const f32 lushness = std::clamp(g.lush + (random.next() - 0.5f) * 0.35f, 0.0f, 1.0f);
                    const u32 variant = lushness > 0.62f ? 0u : (lushness > 0.3f ? 1u : 2u);
                    const f32 size = (0.75f + 0.45f * g.lush) * (0.8f + 0.4f * random.next());
                    plants.grass[variant].push_back(
                        Placement{.position = Vec3(x, g.height - 0.02f, z),
                                  .rotation = glm::angleAxis(random.next() * 2.0f * kPi, Vec3(0.0f, 1.0f, 0.0f)),
                                  .scale = Vec3(size, size * (0.85f + 0.3f * random.next()), size)});
                }
            }
            // Flowers in patches of one color, thickest on the meadow round the clearing.
            const i32 flowerCells = static_cast<i32>(kChunk / 1.1f);
            for (i32 cz = 0; cz < flowerCells; ++cz) {
                for (i32 cx = 0; cx < flowerCells; ++cx) {
                    SpotRandom random(static_cast<i32>(index) * 64 + cx, cz, 1003u);
                    const f32 x = x0 + (static_cast<f32>(cx) + random.next()) * 1.1f;
                    const f32 z = z0 + (static_cast<f32>(cz) + random.next()) * 1.1f;
                    const Ground g = valley.ground(x, z);
                    const f32 patch = smoothstep(0.08f, 0.3f, fbm(x * 0.07f, z * 0.07f, 701u, 2)) * 0.7f +
                                      smoothstep(26.0f, 12.0f, campDistance(Vec2(x, z))) * 0.35f;
                    if (g.grass < 0.6f || random.next() >= patch * g.grass * (1.0f - g.forest)) {
                        continue;
                    }
                    u32 color = static_cast<u32>((fbm(x * 0.03f, z * 0.03f, 703u, 2) * 0.5f + 0.5f) * 4.0f) % 4u;
                    if (random.next() < 0.15f) {
                        color = static_cast<u32>(random.next() * 4.0f) % 4u;
                    }
                    const f32 size = 0.8f + 0.5f * random.next();
                    plants.flowers[color].push_back(
                        Placement{.position = Vec3(x, g.height - 0.02f, z),
                                  .rotation = glm::angleAxis(random.next() * 2.0f * kPi, Vec3(0.0f, 1.0f, 0.0f)),
                                  .scale = Vec3(size)});
                }
            }
            // Reeds along the shore, some standing in the shallows.
            const i32 reedCells = static_cast<i32>(kChunk / 0.8f);
            for (i32 cz = 0; cz < reedCells; ++cz) {
                for (i32 cx = 0; cx < reedCells; ++cx) {
                    SpotRandom random(static_cast<i32>(index) * 64 + cx, cz, 1005u);
                    const f32 x = x0 + (static_cast<f32>(cx) + random.next()) * 0.8f;
                    const f32 z = z0 + (static_cast<f32>(cz) + random.next()) * 0.8f;
                    const f32 h = valley.height(x, z);
                    const f32 depth = valley.waterLevel() - h;
                    if (depth < -0.35f || depth > 0.5f || fbm(x * 0.12f, z * 0.12f, 705u, 2) < -0.15f ||
                        random.next() > 0.75f) {
                        continue;
                    }
                    const f32 size = 0.7f + 0.6f * random.next();
                    plants.reeds.push_back(
                        Placement{.position = Vec3(x, h - 0.05f, z),
                                  .rotation = glm::angleAxis(random.next() * 2.0f * kPi, Vec3(0.0f, 1.0f, 0.0f)),
                                  .scale = Vec3(size, size * (0.8f + 0.4f * random.next()), size)});
                }
            }
        }
    });
    for (usize index = 0; index < chunks.size(); ++index) {
        ChunkPlants& plants = chunks[index];
        for (u32 v = 0; v < 3; ++v) {
            counts_.grass += static_cast<u32>(plants.grass[v].size());
            addBatch(scene, "Grass", {{grassMeshes[v], grassMaterials[v]}}, std::move(plants.grass[v]), 0.28f, false,
                     true);
        }
        for (u32 c = 0; c < 4; ++c) {
            counts_.flowers += static_cast<u32>(plants.flowers[c].size());
            addBatch(scene, "Flowers", {{flowerMeshes[c % 2], flowerMaterials[c]}}, std::move(plants.flowers[c]),
                     0.22f, false, true);
        }
        counts_.reeds += static_cast<u32>(plants.reeds.size());
        addBatch(scene, "Reeds", {{reedMesh, reedMaterial}}, std::move(plants.reeds), 0.12f, false, true);
    }

    // --- Trees ----------------------------------------------------------------------
    // Keyed by species and variant: each key is one batch (trunk + crown).
    enum class Species : u32 { Pine, Oak, AutumnOak, Birch };
    std::map<std::pair<Species, u32>, std::vector<Placement>> trees;
    constexpr f32 kTreeSpacing = 6.0f;
    const i32 treeCells = static_cast<i32>(240.0f / kTreeSpacing);
    for (i32 cz = 0; cz < treeCells; ++cz) {
        for (i32 cx = 0; cx < treeCells; ++cx) {
            SpotRandom random(cx, cz, 2001u);
            const f32 x = -120.0f + (static_cast<f32>(cx) + random.next()) * kTreeSpacing;
            const f32 z = -120.0f + (static_cast<f32>(cz) + random.next()) * kTreeSpacing;
            const Vec2 p(x, z);
            const Ground g = valley.ground(x, z);
            if (g.underwater || g.sand > 0.2f || g.path > 0.05f || g.slope > 0.42f || g.height > 27.0f ||
                g.dirt > 0.4f || campDistance(p) < 11.0f || lakeDistance(p) < 2.5f || clear(p)) {
                continue;
            }
            if (random.next() >= g.forest * 0.85f + 0.03f) {
                continue;
            }
            const f32 pineChance = smoothstep(3.0f, 14.0f, g.height) * 0.75f + 0.15f;
            Species species = Species::Pine;
            u32 variant = static_cast<u32>(random.next() * 3.0f) % 3u;
            if (random.next() >= pineChance) {
                if (lakeDistance(p) < 25.0f && random.next() < 0.5f) {
                    species = Species::Birch;
                    variant %= 2u;
                } else {
                    species = random.next() < 0.12f ? Species::AutumnOak : Species::Oak;
                }
            }
            // Planted at the lowest point under the trunk, so it never floats.
            f32 base = g.height;
            for (const Vec2& offset : {Vec2(0.6f, 0.0f), Vec2(-0.6f, 0.0f), Vec2(0.0f, 0.6f), Vec2(0.0f, -0.6f)}) {
                base = std::min(base, valley.height(x + offset.x, z + offset.y));
            }
            const f32 size = 0.8f + 0.45f * random.next();
            const f32 tilt = 0.05f;
            trees[{species, variant}].push_back(
                Placement{.position = Vec3(x, base - 0.1f, z),
                          .rotation = yawTilt(random.next() * 2.0f * kPi, (random.next() - 0.5f) * tilt,
                                              (random.next() - 0.5f) * tilt),
                          .scale = Vec3(size, size * (0.9f + 0.25f * random.next()), size)});
        }
    }
    for (auto& [key, placements] : trees) {
        const auto [species, variant] = key;
        counts_.trees += static_cast<u32>(placements.size());
        switch (species) {
        case Species::Pine:
            addBatch(scene, "Pines", {{pineMeshes[variant].first, bark_}, {pineMeshes[variant].second, needles}},
                     std::move(placements), 0.012f, true, false);
            break;
        case Species::Oak:
        case Species::AutumnOak:
            addBatch(scene, "Oaks",
                     {{oakMeshes[variant].first, bark_},
                      {oakMeshes[variant].second, species == Species::Oak ? oakLeaves : autumnLeaves}},
                     std::move(placements), 0.015f, true, false);
            break;
        case Species::Birch:
            addBatch(scene, "Birches",
                     {{birchMeshes[variant].first, birchBark}, {birchMeshes[variant].second, birchLeaves}},
                     std::move(placements), 0.02f, true, false);
            break;
        }
    }

    // --- Bushes, thickest at the edges of the woods ------------------------------------
    std::array<std::vector<Placement>, 6> bushes;
    constexpr f32 kBushSpacing = 3.5f;
    const i32 bushCells = static_cast<i32>(220.0f / kBushSpacing);
    for (i32 cz = 0; cz < bushCells; ++cz) {
        for (i32 cx = 0; cx < bushCells; ++cx) {
            SpotRandom random(cx, cz, 3001u);
            const f32 x = -110.0f + (static_cast<f32>(cx) + random.next()) * kBushSpacing;
            const f32 z = -110.0f + (static_cast<f32>(cz) + random.next()) * kBushSpacing;
            const Vec2 p(x, z);
            const Ground g = valley.ground(x, z);
            if (g.underwater || g.sand > 0.3f || g.path > 0.05f || g.slope > 0.4f || g.height > 24.0f ||
                g.dirt > 0.5f || campDistance(p) < 6.0f || lakeDistance(p) < 1.5f || clear(p)) {
                continue;
            }
            const f32 edge = 4.0f * g.forest * (1.0f - g.forest);
            if (random.next() >= edge * 0.55f + g.forest * 0.12f + 0.02f) {
                continue;
            }
            const u32 variant = static_cast<u32>(random.next() * 3.0f) % 3u + (random.next() < 0.15f ? 3u : 0u);
            const f32 size = 0.7f + 0.7f * random.next();
            bushes[variant].push_back(
                Placement{.position = Vec3(x, g.height - 0.1f, z),
                          .rotation = glm::angleAxis(random.next() * 2.0f * kPi, Vec3(0.0f, 1.0f, 0.0f)),
                          .scale = Vec3(size, size * (0.8f + 0.3f * random.next()), size)});
        }
    }
    for (u32 v = 0; v < bushes.size(); ++v) {
        counts_.bushes += static_cast<u32>(bushes[v].size());
        addBatch(scene, "Bushes", {{bushMeshes[v % 3], v < 3 ? bushLeaves : autumnLeaves}}, std::move(bushes[v]),
                 0.04f, true, false);
    }

    // --- Rocks: pebbles on the shore and the slopes, boulders here and there --------------
    std::array<std::vector<Placement>, 10> rocks;
    const auto scatterRocks = [&](f32 rockSpacing, u32 seed, f32 minSize, f32 maxSize, bool boulders) {
        const i32 cells = static_cast<i32>(230.0f / rockSpacing);
        for (i32 cz = 0; cz < cells; ++cz) {
            for (i32 cx = 0; cx < cells; ++cx) {
                SpotRandom random(cx, cz, seed);
                const f32 x = -115.0f + (static_cast<f32>(cx) + random.next()) * rockSpacing;
                const f32 z = -115.0f + (static_cast<f32>(cz) + random.next()) * rockSpacing;
                const Vec2 p(x, z);
                const Ground g = valley.ground(x, z);
                if (g.path > 0.2f || campDistance(p) < (boulders ? 9.0f : 4.5f) || (boulders && clear(p))) {
                    continue;
                }
                const f32 shore = smoothstep(4.0f, 0.0f, std::abs(lakeDistance(p)));
                const f32 chance = boulders ? 0.1f + 0.35f * g.rock + 0.1f * g.forest + 0.15f * shore
                                            : 0.02f + 0.3f * g.rock + 0.35f * shore + 0.05f * g.forest;
                if (random.next() >= chance) {
                    continue;
                }
                const u32 variant = static_cast<u32>(random.next() * 5.0f) % 5u;
                const bool mossy = random.next() < g.forest * 0.8f + (boulders ? 0.15f : 0.0f);
                const f32 size = minSize + (maxSize - minSize) * random.next() * random.next();
                rocks[variant + (mossy ? 5u : 0u)].push_back(
                    Placement{.position = Vec3(x, g.height - 0.08f * size, z),
                              .rotation = yawTilt(random.next() * 2.0f * kPi, (random.next() - 0.5f) * 0.4f,
                                                  (random.next() - 0.5f) * 0.4f),
                              .scale = Vec3(size)});
            }
        }
    };
    scatterRocks(2.4f, 4001u, 0.2f, 0.8f, false);
    scatterRocks(11.0f, 4003u, 1.2f, 4.0f, true);
    for (u32 v = 0; v < rocks.size(); ++v) {
        counts_.rocks += static_cast<u32>(rocks[v].size());
        addBatch(scene, "Rocks", {{rocks_[v % 5], v < 5 ? rockMaterial_ : mossyRock}}, std::move(rocks[v]), 0.0f,
                 true, false);
    }

    // --- Fallen logs in the woods -----------------------------------------------------
    std::vector<Placement> logs;
    Random logRandom(5001u);
    for (u32 attempt = 0; attempt < 400 && logs.size() < 14; ++attempt) {
        const f32 x = logRandom.range(-90.0f, 90.0f);
        const f32 z = logRandom.range(-90.0f, 90.0f);
        const Ground g = valley.ground(x, z);
        if (g.forest < 0.5f || g.slope > 0.2f || g.underwater || g.path > 0.0f || clear(Vec2(x, z))) {
            continue;
        }
        logs.push_back(Placement{.position = Vec3(x, g.height + 0.15f, z),
                                 .rotation = glm::angleAxis(logRandom.range(0.0f, 2.0f * kPi), Vec3(0.0f, 1.0f, 0.0f)),
                                 .scale = Vec3(logRandom.range(0.7f, 1.3f), 1.0f, 1.0f)});
    }
    addBatch(scene, "Fallen logs", {{logMesh, bark_}}, std::move(logs), 0.0f, true, false);

    log::info("nature", "{} grass tufts, {} flower clumps, {} reeds, {} trees, {} bushes, {} rocks in {} batches",
              counts_.grass, counts_.flowers, counts_.reeds, counts_.trees, counts_.bushes, counts_.rocks,
              batches_.size());
}

void Vegetation::update(ecs::World& world, const Vec3& camera, f32 seconds, f32 wind, f32 grassDistance,
                        JobSystem& jobs) {
    // Look up the components first: the threads below only write their own.
    std::vector<std::vector<render::InstancedMesh*>> targets(batches_.size());
    for (usize i = 0; i < batches_.size(); ++i) {
        Batch& batch = batches_[i];
        const bool visible = !batch.chunked ||
                             glm::length(Vec2(camera.x, camera.z) - batch.center) < grassDistance + batch.radius;
        for (const ecs::Entity entity : batch.entities) {
            if (auto* instanced = world.tryGet<render::InstancedMesh>(entity)) {
                instanced->visible = visible;
                if (visible && batch.flex > 0.0f) {
                    targets[i].push_back(instanced);
                }
            }
        }
    }

    const Vec3 along = glm::normalize(Vec3(1.0f, 0.0f, 0.35f));
    const Vec3 across(-along.z, 0.0f, along.x);
    jobs.parallelFor(batches_.size(), 8, [&](usize begin, usize end) {
        for (usize i = begin; i < end; ++i) {
            if (targets[i].empty()) {
                continue;
            }
            const Batch& batch = batches_[i];
            std::vector<Mat4>& out = targets[i].front()->instances;
            out.resize(batch.placements.size());
            for (usize k = 0; k < batch.placements.size(); ++k) {
                const Placement& placement = batch.placements[k];
                const Vec3& p = placement.position;
                // Gusts roll downwind across the valley; each plant also
                // sways at its own phase.
                const f32 travel = seconds * 0.6f * (0.5f + wind);
                const f32 gust = valueNoise(p.x * 0.05f - travel, p.z * 0.05f, 901u) * 0.5f + 0.5f;
                const f32 phase = p.x * 0.37f + p.z * 0.23f;
                const f32 sway = std::sin(seconds * (1.4f + 0.8f * wind) + phase);
                const f32 flutter = std::sin(seconds * 3.3f + phase * 1.7f);
                const f32 bend = batch.flex * wind * (0.5f * (0.3f + gust * gust * 1.4f) + 0.25f * sway);
                const f32 side = batch.flex * wind * 0.12f * flutter;
                Mat4 shear(1.0f);
                shear[1][0] = along.x * bend + across.x * side;
                shear[1][2] = along.z * bend + across.z * side;
                // Bending shortens the plant a little, as a real stem would.
                shear[1][1] = 1.0f - 0.25f * (bend * bend + side * side);
                out[k] = matrix(placement, shear);
            }
            for (usize t = 1; t < targets[i].size(); ++t) {
                targets[i][t]->instances = out;
            }
        }
    });
}

}  // namespace nature
