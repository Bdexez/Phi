#include <phi/render/Model.hpp>

#include <phi/render/ModelLibrary.hpp>

#include <phi/render/Components.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <utility>

namespace phi::render {

MaterialDesc materialFromGltf(const assets::ModelMaterial& material) {
    MaterialDesc desc;
    desc.baseColor = material.baseColor;
    desc.metallic = std::clamp(material.metallic, 0.0f, 1.0f);
    desc.roughness = std::clamp(material.roughness, 0.0f, 1.0f);
    desc.occlusionStrength = std::clamp(material.occlusionStrength, 0.0f, 1.0f);
    desc.emissive = material.emissive;
    desc.normalStrength = material.normalScale;
    desc.doubleSided = material.doubleSided;
    desc.alphaCutoff = std::clamp(material.alphaCutoff, 0.0f, 1.0f);
    switch (material.alphaMode) {
        case assets::AlphaMode::Mask:
            desc.alphaMode = AlphaMode::Mask;
            break;
        case assets::AlphaMode::Blend:
            desc.alphaMode = AlphaMode::Blend;
            break;
        case assets::AlphaMode::Opaque:
            desc.alphaMode = material.blend ? AlphaMode::Blend : AlphaMode::Opaque;
            break;
    }
    desc.transparent = desc.alphaMode == AlphaMode::Blend;
    return desc;
}

namespace {

/// A model's name for its index-th item: its own name if no other item has
/// it, else the name and the index ("box#2"), or the index alone.
template <class Items>
std::string itemName(const Items& items, usize index) {
    const std::string& name = items[index].name;
    if (name.empty()) {
        return std::to_string(index);
    }
    const auto same = std::count_if(items.begin(), items.end(), [&](const auto& item) { return item.name == name; });
    return same > 1 ? std::format("{}#{}", name, index) : name;
}

}  // namespace

std::vector<ModelTexture> modelTextures(const assets::ModelData& model) {
    std::vector<ModelTexture> textures;
    const auto use = [&](i32 image, TextureColorSpace space) {
        if (image < 0 || static_cast<usize>(image) >= model.images.size() ||
            !model.images[static_cast<usize>(image)].valid()) {
            return;
        }
        if (std::ranges::find(textures, ModelTexture{image, space}) == textures.end()) {
            textures.push_back({image, space});
        }
    };
    for (const assets::ModelMaterial& material : model.materials) {
        use(material.baseColorImage, TextureColorSpace::Srgb);
        use(material.normalImage, TextureColorSpace::Linear);
        use(material.metallicRoughnessImage, TextureColorSpace::Linear);
        use(material.occlusionImage, TextureColorSpace::Linear);
        use(material.emissiveImage, TextureColorSpace::Srgb);
    }
    return textures;
}

TextureHandle createModelTexture(IRenderer& renderer, const assets::ModelData& model, const ModelTexture& texture) {
    return renderer.createTexture(model.images[static_cast<usize>(texture.image)], texture.space);
}

ModelResources uploadModel(IRenderer& renderer, const assets::ModelData& model, ResourceNames* names,
                           std::string_view prefix) {
    std::vector<TextureHandle> textures;
    for (const ModelTexture& texture : modelTextures(model)) {
        textures.push_back(createModelTexture(renderer, model, texture));
    }
    return uploadModel(renderer, model, std::move(textures), names, prefix);
}

ModelResources uploadModel(IRenderer& renderer, const assets::ModelData& model, std::vector<TextureHandle> textures,
                           ResourceNames* names, std::string_view prefix) {
    ModelResources resources;
    const std::vector<ModelTexture> planned = modelTextures(model);
    resources.textures = std::move(textures);
    const auto textureFor = [&](i32 image, TextureColorSpace space) -> TextureHandle {
        const auto found = std::ranges::find(planned, ModelTexture{image, space});
        const auto index = static_cast<usize>(found - planned.begin());
        return found != planned.end() && index < resources.textures.size() ? resources.textures[index]
                                                                            : TextureHandle{};
    };
    for (usize index = 0; index < model.materials.size(); ++index) {
        const assets::ModelMaterial& material = model.materials[index];
        MaterialDesc desc = materialFromGltf(material);
        desc.albedo = textureFor(material.baseColorImage, TextureColorSpace::Srgb);
        desc.normalMap = textureFor(material.normalImage, TextureColorSpace::Linear);
        desc.metallicRoughnessMap = textureFor(material.metallicRoughnessImage, TextureColorSpace::Linear);
        desc.occlusionMap = textureFor(material.occlusionImage, TextureColorSpace::Linear);
        desc.emissiveMap = textureFor(material.emissiveImage, TextureColorSpace::Srgb);
        resources.descriptions.push_back(desc);
        resources.materials.push_back(renderer.createMaterial(desc));
        resources.materialDescs.push_back(desc);
        if (names != nullptr) {
            names->name(resources.materials.back(), std::format("{}/{}", prefix, itemName(model.materials, index)));
        }
    }
    resources.defaultMaterial = renderer.createMaterial(MaterialDesc{});
    if (names != nullptr) {
        names->name(resources.defaultMaterial, std::format("{}/default", prefix));
    }
    for (usize index = 0; index < model.meshes.size(); ++index) {
        const assets::ModelMesh& mesh = model.meshes[index];
        std::vector<MeshHandle>& parts = resources.meshes.emplace_back();
        for (usize part = 0; part < mesh.primitives.size(); ++part) {
            parts.push_back(renderer.createMesh(mesh.primitives[part].mesh));
            if (names != nullptr) {
                names->name(parts.back(), std::format("{}/{}/{}", prefix, itemName(model.meshes, index), part));
            }
        }
    }
    return resources;
}

void releaseModel(IRenderer& renderer, ModelResources& resources) {
    for (const std::vector<MeshHandle>& parts : resources.meshes) {
        for (const MeshHandle mesh : parts) {
            renderer.destroyMesh(mesh);
        }
    }
    for (const MaterialHandle material : resources.materials) {
        renderer.destroyMaterial(material);
    }
    renderer.destroyMaterial(resources.defaultMaterial);
    for (const TextureHandle texture : resources.textures) {
        renderer.destroyTexture(texture);
    }
    resources = {};
}

namespace {

/// The model's nodes under `root`; with `created`, every entity made is
/// recorded there.
void createNodes(scene::Scene& scene, const assets::ModelData& model, const ModelResources& resources,
                 ecs::Entity root, std::vector<ecs::Entity>* created) {
    ecs::World& world = scene.world();
    const auto make = [&](std::string_view entityName) {
        const ecs::Entity entity = scene.createEntity(entityName);
        if (created != nullptr) {
            created->push_back(entity);
        }
        return entity;
    };
    const auto materialOf = [&](i32 index) {
        return index >= 0 && static_cast<usize>(index) < resources.materials.size()
                   ? resources.materials[static_cast<usize>(index)]
                   : resources.defaultMaterial;
    };

    // Depth-first from the scene's roots. ModelData from decodeGltf is a
    // forest; the visited marks keep hand-made ones from looping.
    std::vector<u8> visited(model.nodes.size(), 0);
    std::vector<ecs::Entity> nodeEntities(model.nodes.size());
    std::vector<std::pair<ecs::Entity, u32>> skinnedHolders;
    std::vector<std::pair<u32, ecs::Entity>> pending;
    for (auto it = model.roots.rbegin(); it != model.roots.rend(); ++it) {
        pending.emplace_back(*it, root);
    }
    while (!pending.empty()) {
        const auto [index, parent] = pending.back();
        pending.pop_back();
        if (index >= model.nodes.size() || visited[index] != 0) {
            continue;
        }
        visited[index] = 1;
        const assets::ModelNode& node = model.nodes[index];
        const ecs::Entity entity = make(node.name.empty() ? std::format("node {}", index) : node.name);
        nodeEntities[index] = entity;
        scene::Transform& transform = world.get<scene::Transform>(entity);
        transform.position = node.translation;
        transform.rotation = node.rotation;
        transform.scale = node.scale;
        world.emplace<scene::Parent>(entity, parent);
        world.emplace<scene::ModelNode>(entity, index);

        if (node.mesh >= 0 && static_cast<usize>(node.mesh) < resources.meshes.size()) {
            const std::vector<MeshHandle>& parts = resources.meshes[static_cast<usize>(node.mesh)];
            const std::vector<assets::ModelPrimitive>& primitives = model.meshes[static_cast<usize>(node.mesh)].primitives;
            for (usize part = 0; part < parts.size() && part < primitives.size(); ++part) {
                ecs::Entity holder = entity;
                if (parts.size() > 1) {
                    holder = make(std::format("{} part {}", world.get<scene::Name>(entity).value, part));
                    world.emplace<scene::Parent>(holder, entity);
                }
                world.emplace<MeshRenderer>(holder, parts[part], materialOf(primitives[part].material));
                if (node.skin >= 0 && static_cast<usize>(node.skin) < model.skins.size() &&
                    primitives[part].mesh.skinned()) {
                    skinnedHolders.emplace_back(holder, static_cast<u32>(node.skin));
                }
            }
        }
        for (auto child = node.children.rbegin(); child != node.children.rend(); ++child) {
            pending.emplace_back(*child, entity);
        }
    }

    for (const auto& [holder, skinIndex] : skinnedHolders) {
        const assets::ModelSkin& srcSkin = model.skins[skinIndex];
        SkinnedMesh skin;
        skin.joints.reserve(srcSkin.joints.size());
        for (const u32 jointNode : srcSkin.joints) {
            skin.joints.push_back(jointNode < nodeEntities.size() ? nodeEntities[jointNode] : ecs::Entity{});
        }
        skin.inverseBindMatrices = srcSkin.inverseBindMatrices;
        skin.boneMatrices.assign(srcSkin.joints.size(), Mat4(1.0f));
        world.emplace<SkinnedMesh>(holder, std::move(skin));
    }
}

}  // namespace

ecs::Entity instantiateModel(scene::Scene& scene, const assets::ModelData& model, const ModelResources& resources,
                             std::string_view name) {
    const ecs::Entity root = scene.createEntity(name);
    createNodes(scene, model, resources, root, nullptr);
    return root;
}

std::vector<ecs::Entity> attachModel(scene::Scene& scene, const assets::ModelData& model,
                                     const ModelResources& resources, ecs::Entity owner) {
    std::vector<ecs::Entity> created;
    createNodes(scene, model, resources, owner, &created);
    for (const ecs::Entity entity : created) {
        scene.world().emplace<scene::Transient>(entity);
    }
    return created;
}

void updateSkinnedMeshes(ecs::World& world) {
    world.view<SkinnedMesh>().each([&](ecs::Entity entity, SkinnedMesh& skin) {
        if (skin.joints.empty()) {
            return;
        }
        Mat4 invMeshWorld(1.0f);
        if (const scene::WorldTransform* meshWorld = world.tryGet<scene::WorldTransform>(entity)) {
            invMeshWorld = glm::inverse(meshWorld->matrix);
        }
        skin.boneMatrices.resize(skin.joints.size(), Mat4(1.0f));
        for (usize j = 0; j < skin.joints.size(); ++j) {
            const ecs::Entity joint = skin.joints[j];
            if (!world.alive(joint)) {
                skin.boneMatrices[j] = Mat4(1.0f);
                continue;
            }
            const scene::WorldTransform* jointWorld = world.tryGet<scene::WorldTransform>(joint);
            if (jointWorld == nullptr) {
                skin.boneMatrices[j] = Mat4(1.0f);
                continue;
            }
            const Mat4 ibm = j < skin.inverseBindMatrices.size() ? skin.inverseBindMatrices[j] : Mat4(1.0f);
            skin.boneMatrices[j] = invMeshWorld * jointWorld->matrix * ibm;
        }
    });
}

}  // namespace phi::render
