#include "Project.hpp"

#include "Roles.hpp"

#include <phi/assets/AssetManager.hpp>
#include <phi/core/Log.hpp>

#include <algorithm>
#include <chrono>
#include <fstream>

namespace sandbox {
using namespace phi;
namespace disk = std::filesystem;

namespace {
bool identifier(std::string_view value) {
    return !value.empty() && value.size() <= 64 &&
           value.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") ==
               std::string_view::npos;
}

// The project owns only regular files beneath its own root. Do not follow
// an asset symlink out of a project supplied by another user.
bool inside(const disk::path& root, const disk::path& relative) {
    if (relative.empty() || relative.has_root_path()) return false;
    auto here = root;
    for (const auto& part : relative) {
        if (part.empty() || part == ".." || part == ".") return false;
        here /= part;
        std::error_code ec;
        if (disk::is_symlink(here, ec) || (ec && ec != std::errc::no_such_file_or_directory)) return false;
    }
    return true;
}

std::string stamp() {
    return std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
}

scene::Fields differences(const Config& config, std::string_view variant) {
    scene::Fields result;
    const auto prefix = std::format("variant.{}.", variant);
    for (const auto& [key, value] : config.entries()) {
        if (key.starts_with(prefix)) result[key.substr(prefix.size())] = value;
    }
    return result;
}
}  // namespace

Result<> Project::open(const Path& root, bool create, std::string scene, Renderer& renderer, Names& names, Clips& clips) {
    root_ = root;
    renderer_ = &renderer;
    names_ = &names;
    clips_ = &clips;
    std::error_code ec;
    if (create) {
        const bool present = disk::exists(root, ec);
        if (ec) return fail("cannot inspect project root: {}", ec.message());
        if (present && (!disk::is_directory(root, ec) || !disk::is_empty(root, ec))) {
            return fail("new project needs an empty directory");
        }
        disk::create_directories(root / "Scenes", ec);
        if (!ec) disk::create_directories(root / "Assets", ec);
        if (ec) return fail("cannot create project: {}", ec.message());
        if (scene.empty()) scene = "Main";
        catalog_.set("project.version", "1");
        catalog_.set("project.startup", scene);
        catalog_.set("scenes." + scene, "Scenes/" + scene + ".ini");
    } else {
        if (!inside(root, "project.ini")) return fail("invalid project manifest path");
        auto loaded = Config::loadFile(root / "project.ini");
        if (!loaded) return std::unexpected(loaded.error());
        catalog_ = std::move(*loaded);
        if (catalog_.getString("project.version") != "1") return fail("unsupported project format");
        if (scene.empty()) scene = catalog_.getString("project.startup");
    }
    scene_ = std::move(scene);
    if (!identifier(scene_) || catalog_.getString("scenes." + scene_) != "Scenes/" + scene_ + ".ini" ||
        !inside(root, "Scenes/" + scene_ + ".ini")) return fail("invalid or unknown scene '{}'", scene_);
    for (const auto& [key, value] : catalog_.entries()) {
        if (key.starts_with("scenes.")) log::info("project", "scene {}", key.substr(7));
        if (!key.starts_with("assets.")) continue;
        if (!identifier(key.substr(7)) || !value.starts_with("Assets/") || !inside(root, value)) {
            return fail("invalid asset path '{}'", value);
        }
        if (auto result = prepare(key.substr(7), root / value, false); !result) return result;
        log::info("project", "{} -> {}", key.substr(7), value);
    }
    return {};
}

Result<> Project::loadVariants() {
    for (const auto& [key, value] : catalog_.entries()) {
        if (!key.starts_with("variant.") || !key.ends_with(".base")) continue;
        const auto id = key.substr(8, key.size() - 13);
        if (!identifier(id)) return fail("invalid variant ID");
        if (auto result = makeVariant(id, differences(catalog_, id)); !result) return result;
    }
    return {};
}

Result<> Project::saveAs(std::string name) {
    if (!identifier(name) || catalog_.has("scenes." + name)) return fail("invalid or existing scene '{}'", name);
    const auto relative = "Scenes/" + name + ".ini";
    std::error_code ec;
    if (!inside(root_, relative) || disk::exists(root_ / relative, ec) || ec) return fail("unsafe scene destination");
    scene_ = name;
    catalog_.set("scenes." + name, relative);
    catalog_.set("project.startup", name);
    return {};
}

Result<> Project::publish() {
    const auto path = root_ / ("project-" + stamp() + ".tmp");
    std::ofstream out(path, std::ios::binary | std::ios::noreplace);
    if (!out) return fail("cannot create project manifest");
    out << catalog_.toText();
    out.close();
    std::error_code ec;
    const auto parsed = Config::loadFile(path);
    if (out && parsed && parsed->entries() == catalog_.entries()) {
        disk::rename(path, root_ / "project.ini", ec);
        if (!ec) return {};
    }
    disk::remove(path, ec);
    return fail("could not publish project manifest");
}

Result<> Project::move(std::string_view id, const Path& relative) {
    const auto key = std::format("assets.{}", id);
    const Path previous = catalog_.getString(key);
    const auto destination = Path("Assets") / relative;
    if (previous.empty() || relative.has_root_path() || !inside(root_, destination) ||
        destination.extension() != previous.extension()) return fail("invalid move for '{}'", id);
    std::error_code ec;
    disk::create_directories((root_ / destination).parent_path(), ec);
    // Copy first so a crash before manifest replacement leaves a usable project.
    if (ec || !disk::copy_file(root_ / previous, root_ / destination, ec)) return fail("move failed: {}", ec.message());
    catalog_.set(key, destination.generic_string());
    if (auto result = publish(); !result) {
        catalog_.set(key, previous.generic_string());
        disk::remove(root_ / destination, ec);
        return result;
    }
    disk::remove(root_ / previous, ec);
    return {};
}

Result<> Project::import(const Path& source, std::string id, bool replace) {
    if ((replace && !variants_.empty()) || !identifier(id) || models_.contains(id) != replace) {
        return fail("invalid or conflicting model ID '{}'", id);
    }
    const auto ext = source.extension().string();
    if (ext != ".glb" && ext != ".gltf") return fail("expected an embedded .gltf or .glb");
    const auto relative = Path("Assets") / (id + "-" + stamp() + ext);
    std::error_code ec;
    if (!inside(root_, relative) || !disk::copy_file(source, root_ / relative, ec)) {
        return fail("cannot copy '{}': {}", source.string(), ec.message());
    }
    if (auto result = prepare(id, root_ / relative, replace); !result) {
        disk::remove(root_ / relative, ec);
        return result;
    }
    catalog_.set("assets." + id, relative.generic_string());
    return {};
}

Result<> Project::prepare(const std::string& id, const Path& path, bool replace) {
    VirtualFileSystem vfs;
    vfs.mount("project", path.parent_path());
    assets::AssetManager manager(vfs);
    // Each admitted version must be self-contained. External buffers require
    // dependency tracking and must not silently resolve outside the project.
    const auto decode = [](std::span<const u8> bytes) { return assets::decodeGltf(bytes); };
    manager.registerLoader<assets::ModelData>(".gltf", decode);
    manager.registerLoader<assets::ModelData>(".glb", decode);
    auto loaded = manager.load<assets::ModelData>("project:/" + path.filename().string());
    if (!loaded) return fail("{}: {}", id, loaded.error().message);
    const auto& src = **loaded;
    if (src.meshes.empty() || src.roots.empty()) return fail("{} has no drawable scene", id);
    if (!src.warnings.empty()) return fail("{}: {}", id, src.warnings.front());
    if (replace) {
        const auto& old = *models_.at(id).source;
        bool same = src.nodes.size() == old.nodes.size() && src.meshes.size() == old.meshes.size() &&
                    src.materials.size() == old.materials.size() && src.roots == old.roots &&
                    src.animations.empty() == old.animations.empty() && src.skins.empty() && old.skins.empty();
        for (usize i = 0; same && i < src.nodes.size(); ++i) {
            same = src.nodes[i].name == old.nodes[i].name && src.nodes[i].mesh == old.nodes[i].mesh &&
                   src.nodes[i].children == old.nodes[i].children;
        }
        for (usize i = 0; same && i < src.meshes.size(); ++i) {
            const auto& a = src.meshes[i];
            const auto& b = old.meshes[i];
            same = a.name == b.name && a.primitives.size() == b.primitives.size();
            for (usize part = 0; same && part < a.primitives.size(); ++part) {
                same = a.primitives[part].material == b.primitives[part].material;
            }
        }
        // Texture IDs are based on the order in which the source maps are
        // uploaded. A layout change would silently retarget local overrides.
        for (usize i = 0; same && i < src.materials.size(); ++i) {
            const auto& a = src.materials[i];
            const auto& b = old.materials[i];
            same = a.name == b.name && a.baseColorImage == b.baseColorImage && a.normalImage == b.normalImage &&
                   a.metallicRoughnessImage == b.metallicRoughnessImage && a.occlusionImage == b.occlusionImage &&
                   a.emissiveImage == b.emissiveImage;
        }
        if (!same) return fail("{} has an incompatible hierarchy, skin or material layout", id);
    }
    Model candidate;
    candidate.source = *loaded;
    candidate.gpu = render::uploadModel(*renderer_, src);
    const auto& gpu = candidate.gpu;
    const auto valid = [](auto handle) { return handle.valid(); };
    if (!gpu.defaultMaterial || !std::ranges::all_of(gpu.materials, valid) ||
        !std::ranges::all_of(gpu.textures, valid) ||
        !std::ranges::all_of(gpu.meshes, [&](const auto& parts) {
            return !parts.empty() && std::ranges::all_of(parts, valid);
        })) {
        render::releaseModel(*renderer_, candidate.gpu);
        return fail("unable to upload '{}'", id);
    }
    if (!src.animations.empty()) {
        candidate.animation = std::make_shared<assets::ModelAnimation>(src.animations.front());
        clips_->name(candidate.animation, id + "/animation");
    }
    names_->name(gpu.defaultMaterial, id + "/default");
    materials_[id + "/default"] = {};
    for (usize i = 0; i < gpu.materials.size(); ++i) {
        const auto name = std::format("{}/material/{}", id, i);
        names_->name(gpu.materials[i], name);
        materials_[name] = gpu.descriptions[i];
    }
    for (usize i = 0; i < gpu.textures.size(); ++i) {
        names_->name(gpu.textures[i], std::format("{}/texture/{}", id, i));
    }
    for (usize i = 0; i < gpu.meshes.size(); ++i) {
        for (usize j = 0; j < gpu.meshes[i].size(); ++j) {
            const auto name = std::format("{}/mesh/{}/{}", id, i, j);
            names_->name(gpu.meshes[i][j], name);
            geometry_[name] = &src.meshes[i].primitives[j].mesh;
        }
    }
    // Replacement runs during open, before scene deserialization. Keep the
    // previous handles valid until every candidate allocation has succeeded.
    if (replace) render::releaseModel(*renderer_, models_.at(id).gpu);
    models_[id] = std::move(candidate);
    return {};
}

Result<Project::Entity> Project::place(scene::Scene& level, const std::string& id, Vec3 position) {
    const auto found = models_.find(id);
    if (found == models_.end()) return fail("unknown project model '{}'", id);
    const auto& model = found->second;
    const Entity root = render::instantiateModel(level, *model.source, model.gpu, id);
    level.world().get<scene::Transform>(root).position = position;
    if (model.animation) level.world().emplace<animation::AnimationPlayer>(root, model.animation);
    identifyBranch(level.world(), root);
    return root;
}

const assets::MeshData* Project::geometry(render::MeshHandle mesh) const {
    const auto found = geometry_.find(names_->nameOf(mesh));
    return found == geometry_.end() ? nullptr : found->second;
}

const render::MaterialDesc* Project::material(render::MaterialHandle handle) const {
    const auto found = materials_.find(names_->nameOf(handle));
    return found == materials_.end() ? nullptr : &found->second;
}

Result<> Project::makeVariant(const std::string& id, const scene::Fields& fields) {
    const auto base = fields.find("base");
    if (base == fields.end() || !materials_.contains(base->second)) return fail("unknown base material for {}", id);
    auto desc = materials_.at(base->second);
    if (auto r = scene::parseField(fields, "roughness", desc.roughness); !r) return r;
    if (auto r = scene::parseField(fields, "metallic", desc.metallic); !r) return r;
    if (auto r = scene::parseField(fields, "color", desc.baseColor); !r) return r;
    if (auto r = scene::parseField(fields, "emission", desc.emissive); !r) return r;
    if (desc.roughness < 0 || desc.roughness > 1 || desc.metallic < 0 || desc.metallic > 1 ||
        glm::any(glm::lessThan(desc.baseColor, Vec4(0))) || glm::any(glm::greaterThan(desc.baseColor, Vec4(1))) ||
        glm::any(glm::lessThan(desc.emissive, Vec3(0)))) return fail("invalid material parameters");
    if (const auto texture = fields.find("albedo"); texture != fields.end()) {
        desc.albedo = names_->texture(texture->second);
        if (!desc.albedo) return fail("missing texture '{}'", texture->second);
    }
    const auto handle = renderer_->createMaterial(desc);
    if (!handle) return fail("failed to upload material {}", id);
    variants_.push_back(handle);
    names_->name(handle, "local/" + id);
    materials_["local/" + id] = desc;
    return {};
}

Result<render::MaterialHandle> Project::variant(render::MaterialHandle source, const scene::Fields& edits) {
    const auto previous = names_->nameOf(source);
    if (!materials_.contains(previous)) return fail("select an imported mesh");
    scene::Fields fields;
    if (previous.starts_with("local/")) fields = differences(catalog_, previous.substr(6));
    else fields["base"] = previous;
    for (const auto& [key, value] : edits) fields[key] = value;
    const auto id = "v" + stamp();
    if (auto result = makeVariant(id, fields); !result) return std::unexpected(result.error());
    for (const auto& [key, value] : fields) catalog_.set("variant." + id + "." + key, value);
    return variants_.back();
}

void Project::release() {
    for (auto handle : variants_) renderer_->destroyMaterial(handle);
    for (auto& [id, model] : models_) render::releaseModel(*renderer_, model.gpu);
    variants_.clear();
    models_.clear();
    geometry_.clear();
    materials_.clear();
}

}  // namespace sandbox
