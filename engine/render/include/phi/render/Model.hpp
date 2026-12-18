#pragma once

#include <phi/assets/Gltf.hpp>
#include <phi/render/Renderer.hpp>
#include <phi/render/ResourceNames.hpp>
#include <phi/scene/Scene.hpp>

#include <string_view>
#include <vector>

namespace phi::render {

/// The GPU side of a ModelData: what uploadModel made, shared by every
/// instance of the model.
struct ModelResources {
    std::vector<std::vector<MeshHandle>> meshes;  ///< Per mesh, per primitive.
    std::vector<MaterialHandle> materials;
    /// What each of `materials` was made from (textures included).
    std::vector<MaterialDesc> materialDescs;
    MaterialHandle defaultMaterial;  ///< For primitives without one.
    std::vector<TextureHandle> textures;
    /// Resolved PBR inputs, including texture bindings, for local variants.
    std::vector<MaterialDesc> descriptions;
};

/// Converts a glTF metallic-roughness material into the engine's PBR MaterialDesc.
[[nodiscard]] MaterialDesc materialFromGltf(const assets::ModelMaterial& material);

/// Creates the meshes, textures and materials of `model` (once, for any
/// number of instances). Images that did not decode leave their materials
/// untextured. With `names`, the meshes and materials are named after
/// `prefix` for scene files: "<prefix>/<mesh name or index>/<primitive>",
/// "<prefix>/<material name or index>", "<prefix>/default".
[[nodiscard]] ModelResources uploadModel(IRenderer& renderer, const assets::ModelData& model,
                                         ResourceNames* names = nullptr, std::string_view prefix = {});

/// A texture uploadModel makes: one of the model's images, in the color
/// space a material uses it in.
struct ModelTexture {
    i32 image = -1;
    TextureColorSpace space = TextureColorSpace::Srgb;
    bool operator==(const ModelTexture&) const = default;
};
/// The textures uploadModel makes for `model`, in order.
[[nodiscard]] std::vector<ModelTexture> modelTextures(const assets::ModelData& model);
[[nodiscard]] TextureHandle createModelTexture(IRenderer& renderer, const assets::ModelData& model,
                                               const ModelTexture& texture);
/// uploadModel with its textures made already (createModelTexture for each
/// of modelTextures(model), in order), so that uploading a large model can
/// be spread over several frames.
[[nodiscard]] ModelResources uploadModel(IRenderer& renderer, const assets::ModelData& model,
                                         std::vector<TextureHandle> textures, ResourceNames* names = nullptr,
                                         std::string_view prefix = {});
void releaseModel(IRenderer& renderer, ModelResources& resources);

/// Creates an entity per node of the model's scene under one root entity
/// named `name` (returned), with Name, Transform, Parent and ModelNode (its
/// node index, which animations find nodes by); a node's mesh
/// becomes a MeshRenderer on it, or on one child per primitive when the
/// mesh has several.
ecs::Entity instantiateModel(scene::Scene& scene, const assets::ModelData& model, const ModelResources& resources,
                             std::string_view name = "Model");

/// Recomputes `SkinnedMesh::boneMatrices` for every skinned entity whose
/// `joints` list is non-empty, from the current `WorldTransform`s of the mesh
/// and its joint entities.
void updateSkinnedMeshes(ecs::World& world);

}  // namespace phi::render
