#pragma once

#include <phi/animation/Animation.hpp>
#include <phi/core/Config.hpp>
#include <phi/render/Model.hpp>

#include <map>

namespace sandbox {

/// The catalogue owns immutable model versions and material variants. Scene
/// files only reference their stable IDs. The renderer outlives release().
class Project {
public:
    using Entity = phi::ecs::Entity;
    using Path = std::filesystem::path;
    using Renderer = phi::render::IRenderer;
    using Names = phi::render::ResourceNames;
    using Clips = phi::animation::ClipNames;
    phi::Result<> open(const Path& root, bool create, std::string scene, Renderer& renderer, Names& names, Clips& clips);
    /// Startup phase, before scene deserialization. Resolve variants last.
    phi::Result<> loadVariants();
    void useReferencePalette() { catalog_.set("project.palette", "studio"); }
    phi::Result<> import(const Path& source, std::string id, bool replace);
    phi::Result<> move(std::string_view id, const Path& relative);
    phi::Result<> publish();
    phi::Result<> saveAs(std::string name);
    phi::Result<Entity> place(phi::scene::Scene& level, const std::string& id, phi::Vec3 position);
    phi::Result<phi::render::MaterialHandle> variant(phi::render::MaterialHandle source, const phi::scene::Fields& edits);
    const phi::render::MaterialDesc* material(phi::render::MaterialHandle handle) const;
    const phi::assets::MeshData* geometry(phi::render::MeshHandle mesh) const;
    void release();
    Path scenePath() const { return root_ / "Scenes" / (scene_ + ".ini"); }
    const auto& catalog() const { return catalog_; }
    const std::string& sceneName() const { return scene_; }

private:
    struct Model {
        std::shared_ptr<const phi::assets::ModelData> source;
        phi::render::ModelResources gpu;
        std::shared_ptr<const phi::assets::ModelAnimation> animation;
    };
    phi::Result<> prepare(const std::string& id, const Path& path, bool replace);
    phi::Result<> makeVariant(const std::string& id, const phi::scene::Fields& fields);
    Path root_;
    std::string scene_;
    Renderer* renderer_ = nullptr;
    Names* names_ = nullptr;
    Clips* clips_ = nullptr;
    phi::Config catalog_;
    std::map<std::string, Model> models_;
    std::map<std::string, phi::render::MaterialDesc, std::less<>> materials_;
    std::map<std::string, const phi::assets::MeshData*, std::less<>> geometry_;
    std::vector<phi::render::MaterialHandle> variants_;
};

}  // namespace sandbox
