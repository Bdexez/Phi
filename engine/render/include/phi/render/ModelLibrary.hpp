#pragma once

#include <phi/assets/Gltf.hpp>
#include <phi/render/Model.hpp>

#include <filesystem>
#include <future>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace phi {
class JobSystem;
}  // namespace phi

namespace phi::render {

/// Places a glTF model file in a level: the entity gets the model's nodes
/// as children, made by updateModelInstances once the library has imported
/// it. Scene files keep only the path; the children are Transient, made
/// again when the level loads. Relative paths are from the library's
/// base directory (the level's folder). "shape:cube" (1 m), "shape:plane"
/// (1 m, facing up) and "shape:sphere" (1 m across) are built in, for
/// blocking out a level as with UE5's basic shapes.
struct ModelInstance {
    std::string path;
};

/// Changes how one ModelInstance looks without changing its file, as a
/// UE5 material instance on a component does: the instance gets its own
/// copies of the model's materials, made by updateModelInstances.
struct MaterialOverride {
    Vec3 tint{1.0f};        ///< Multiplies the base color.
    f32 metallic = -1.0f;   ///< 0 to 1 replaces the model's; below 0 keeps it.
    f32 roughness = -1.0f;  ///< 0 to 1 replaces the model's; below 0 keeps it.
    /// Light given off, added to the model's (above 1 glows with HDR).
    Vec3 emissive{0.0f};
    bool operator==(const MaterialOverride&) const = default;
};

/// `desc` changed by `override`.
[[nodiscard]] MaterialDesc applyOverride(MaterialDesc desc, const MaterialOverride& override);

/// The children updateModelInstances made for an entity's ModelInstance,
/// and from which file (runtime only, never saved).
struct ModelInstanceParts {
    std::string path;
    std::vector<ecs::Entity> entities;
    /// Each part's material from the model, which overrides start from.
    std::vector<MaterialHandle> modelMaterials;
    /// The MaterialOverride the parts' materials were made with, if any.
    std::optional<MaterialOverride> applied;
};

/// Models by file, imported in the background, as UE5 streams assets in:
/// request() returns at once, a JobSystem job reads and decodes the file
/// (its images in parallel), and update(), on the main thread, uploads to
/// the renderer the models decoded since, one texture per call at most so
/// that no frame takes all of a large model's upload. The application
/// keeps running meanwhile.
class ModelLibrary {
public:
    enum class State : u8 { Loading, Ready, Failed };

    struct Entry {
        State state = State::Loading;
        std::shared_ptr<const assets::ModelData> model;
        ModelResources resources;
        std::string error;
    };

    /// Without `jobs`, request() imports synchronously.
    ModelLibrary(IRenderer& renderer, JobSystem* jobs);
    /// Waits for the imports under way, then releases every model's GPU side.
    ~ModelLibrary();
    ModelLibrary(const ModelLibrary&) = delete;
    ModelLibrary& operator=(const ModelLibrary&) = delete;

    /// Where relative paths start from.
    void setBaseDirectory(std::filesystem::path directory) { base_ = std::move(directory); }
    [[nodiscard]] const std::filesystem::path& baseDirectory() const { return base_; }

    /// Starts importing `path` unless it is known already.
    void request(std::string_view path);
    /// Uploads (part of) the models decoded since the last call; returns
    /// the paths of those now ready or failed.
    std::vector<std::string> update();
    /// Waits for every import under way, then update()s.
    std::vector<std::string> finishAll();

    /// Null for a path never requested.
    [[nodiscard]] const Entry* find(std::string_view path) const;
    [[nodiscard]] bool loading() const;

    [[nodiscard]] IRenderer& renderer() const { return *renderer_; }
    /// Gives one instance the materials made for its MaterialOverride,
    /// releasing those it had; kept here so they are released with the
    /// instance (see releaseUnused).
    void setInstanceMaterials(const ecs::World& world, ecs::Entity entity, std::vector<MaterialHandle> materials);
    /// Releases the instance materials of `world`'s entities that are gone
    /// or no longer have parts.
    void releaseUnused(const ecs::World& world);
    [[nodiscard]] usize instanceMaterialCount() const;

private:
    struct Slot {
        Entry entry;
        std::future<Result<assets::ModelData>> pending;
        /// Decoded, being uploaded: the textures to make and those made.
        std::shared_ptr<const assets::ModelData> decoded;
        std::vector<ModelTexture> planned;
        std::vector<TextureHandle> made;
    };

    /// Textures uploaded per update().
    static constexpr usize kTexturesPerUpdate = 1;

    IRenderer* renderer_;
    JobSystem* jobs_;
    std::filesystem::path base_;
    std::map<std::string, Slot, std::less<>> slots_;
    struct InstanceKey {
        const ecs::World* world;
        ecs::Entity entity;
        auto operator<=>(const InstanceKey& other) const {
            return std::tie(world, entity.index, entity.generation) <=>
                   std::tie(other.world, other.entity.index, other.entity.generation);
        }
        bool operator==(const InstanceKey& other) const = default;
    };
    std::map<InstanceKey, std::vector<MaterialHandle>> instanceMaterials_;
};

/// Gives each entity with a ModelInstance its model's nodes as Transient
/// children, requesting the model from `library` first; a changed path
/// replaces them. A MaterialOverride (added, changed or removed) remakes
/// the instance's own materials. Call once a frame after library.update().
void updateModelInstances(scene::Scene& scene, ModelLibrary& library);

/// Creates the model's nodes under `owner` (as instantiateModel does under
/// a new root), each Transient; returns them.
std::vector<ecs::Entity> attachModel(scene::Scene& scene, const assets::ModelData& model,
                                     const ModelResources& resources, ecs::Entity owner);

}  // namespace phi::render
