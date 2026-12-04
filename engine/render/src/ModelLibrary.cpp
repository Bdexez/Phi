#include <phi/render/ModelLibrary.hpp>

#include <phi/core/JobSystem.hpp>
#include <phi/core/Log.hpp>

#include <algorithm>
#include <chrono>
#include <optional>

namespace phi::render {

ModelLibrary::ModelLibrary(IRenderer& renderer, JobSystem* jobs) : renderer_(&renderer), jobs_(jobs) {}

ModelLibrary::~ModelLibrary() {
    for (auto& [path, slot] : slots_) {
        if (slot.pending.valid()) {
            slot.pending.wait();  // its job reads nothing of ours, but must not outlive the program's state
        }
        releaseModel(*renderer_, slot.entry.resources);
        for (const TextureHandle texture : slot.made) {
            renderer_->destroyTexture(texture);
        }
    }
    for (const auto& [key, materials] : instanceMaterials_) {
        for (const MaterialHandle material : materials) {
            renderer_->destroyMaterial(material);
        }
    }
}

MaterialDesc applyOverride(MaterialDesc desc, const MaterialOverride& override) {
    desc.baseColor = Vec4(Vec3(desc.baseColor) * override.tint, desc.baseColor.a);
    if (override.metallic >= 0.0f) {
        desc.metallic = std::min(override.metallic, 1.0f);
    }
    if (override.roughness >= 0.0f) {
        desc.roughness = std::min(override.roughness, 1.0f);
    }
    desc.emissive += override.emissive;
    return desc;
}

void ModelLibrary::setInstanceMaterials(const ecs::World& world, ecs::Entity entity,
                                        std::vector<MaterialHandle> materials) {
    const InstanceKey key{&world, entity};
    if (const auto found = instanceMaterials_.find(key); found != instanceMaterials_.end()) {
        for (const MaterialHandle material : found->second) {
            renderer_->destroyMaterial(material);
        }
        instanceMaterials_.erase(found);
    }
    if (!materials.empty()) {
        instanceMaterials_.emplace(key, std::move(materials));
    }
}

void ModelLibrary::releaseUnused(const ecs::World& world) {
    for (auto it = instanceMaterials_.begin(); it != instanceMaterials_.end();) {
        if (it->first.world == &world && !world.has<ModelInstanceParts>(it->first.entity)) {
            for (const MaterialHandle material : it->second) {
                renderer_->destroyMaterial(material);
            }
            it = instanceMaterials_.erase(it);
        } else {
            ++it;
        }
    }
}

usize ModelLibrary::instanceMaterialCount() const {
    usize count = 0;
    for (const auto& [key, materials] : instanceMaterials_) {
        count += materials.size();
    }
    return count;
}

namespace {

constexpr std::string_view kShapePrefix = "shape:";

/// A built-in shape as a one-node model, or nothing for an unknown name.
std::optional<assets::ModelData> shapeModel(std::string_view shape) {
    assets::MeshData mesh;
    if (shape == "cube") {
        mesh = assets::makeCube(1.0f);
    } else if (shape == "plane") {
        mesh = assets::makePlane(1.0f, 1.0f);
    } else if (shape == "sphere") {
        mesh = assets::makeSphere(0.5f);
    } else {
        return std::nullopt;
    }
    assets::ModelData model;
    assets::ModelMesh& modelMesh = model.meshes.emplace_back();
    modelMesh.name = std::string(shape);
    modelMesh.primitives.push_back({std::move(mesh), 0});
    model.materials.emplace_back().name = "default";
    assets::ModelNode& node = model.nodes.emplace_back();
    node.name = std::string(shape);
    node.mesh = 0;
    model.roots = {0};
    return model;
}

}  // namespace

void ModelLibrary::request(std::string_view path) {
    if (slots_.contains(path)) {
        return;
    }
    Slot& slot = slots_[std::string(path)];
    if (path.starts_with(kShapePrefix)) {
        std::promise<Result<assets::ModelData>> done;
        const std::string_view shape = path.substr(kShapePrefix.size());
        if (auto model = shapeModel(shape)) {
            done.set_value(std::move(*model));
        } else {
            done.set_value(fail("unknown shape '{}' (cube, plane or sphere)", shape));
        }
        slot.pending = done.get_future();
        return;
    }
    std::filesystem::path file(path);
    if (file.is_relative()) {
        file = base_ / file;
    }
    JobSystem* jobs = jobs_;
    auto load = [file, jobs] { return assets::loadGltfFile(file, jobs); };
    if (jobs_ != nullptr) {
        slot.pending = jobs_->submit(std::move(load));
    } else {
        std::promise<Result<assets::ModelData>> done;
        done.set_value(load());
        slot.pending = done.get_future();
    }
}

std::vector<std::string> ModelLibrary::update() {
    std::vector<std::string> finished;
    usize budget = kTexturesPerUpdate;
    for (auto& [path, slot] : slots_) {
        if (slot.pending.valid() && slot.pending.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            Result<assets::ModelData> model = slot.pending.get();
            if (!model) {
                slot.entry.state = State::Failed;
                slot.entry.error = model.error().message;
                log::warn("models", "cannot import '{}': {}", path, slot.entry.error);
                finished.push_back(path);
                continue;
            }
            for (const std::string& warning : model->warnings) {
                log::warn("models", "'{}': {}", path, warning);
            }
            slot.decoded = std::make_shared<const assets::ModelData>(std::move(*model));
            slot.planned = modelTextures(*slot.decoded);
        }
        if (slot.decoded == nullptr) {
            continue;
        }
        while (budget > 0 && slot.made.size() < slot.planned.size()) {
            slot.made.push_back(createModelTexture(*renderer_, *slot.decoded, slot.planned[slot.made.size()]));
            --budget;
        }
        if (slot.made.size() == slot.planned.size()) {
            slot.entry.resources = uploadModel(*renderer_, *slot.decoded, std::move(slot.made));
            slot.entry.model = std::move(slot.decoded);
            slot.entry.state = State::Ready;
            slot.decoded = nullptr;
            slot.planned.clear();
            slot.made.clear();
            finished.push_back(path);
        }
    }
    return finished;
}

std::vector<std::string> ModelLibrary::finishAll() {
    for (auto& [path, slot] : slots_) {
        if (slot.pending.valid()) {
            if (jobs_ != nullptr) {
                jobs_->wait(slot.pending);
            } else {
                slot.pending.wait();
            }
        }
    }
    std::vector<std::string> finished;
    do {
        std::vector<std::string> now = update();
        finished.insert(finished.end(), now.begin(), now.end());
    } while (loading());
    return finished;
}

const ModelLibrary::Entry* ModelLibrary::find(std::string_view path) const {
    const auto found = slots_.find(path);
    return found != slots_.end() ? &found->second.entry : nullptr;
}

bool ModelLibrary::loading() const {
    for (const auto& [path, slot] : slots_) {
        if (slot.entry.state == State::Loading) {
            return true;
        }
    }
    return false;
}

void updateModelInstances(scene::Scene& scene, ModelLibrary& library) {
    ecs::World& world = scene.world();
    struct Attach {
        ecs::Entity entity;
        std::string path;
    };
    std::vector<Attach> changed;
    world.view<ModelInstance>().each([&](ecs::Entity entity, const ModelInstance& instance) {
        const ModelInstanceParts* parts = world.tryGet<ModelInstanceParts>(entity);
        if (parts == nullptr || parts->path != instance.path) {
            changed.push_back({entity, instance.path});
        }
    });
    for (const Attach& attach : changed) {
        if (attach.path.empty()) {
            continue;
        }
        library.request(attach.path);
        const ModelLibrary::Entry* entry = library.find(attach.path);
        if (entry == nullptr || entry->state == ModelLibrary::State::Loading) {
            continue;  // next frame
        }
        // Replacing: the previous file's parts go, and the materials made for them.
        library.setInstanceMaterials(world, attach.entity, {});
        if (ModelInstanceParts* old = world.tryGet<ModelInstanceParts>(attach.entity)) {
            for (const ecs::Entity part : old->entities) {
                if (world.alive(part)) {
                    world.destroy(part);
                }
            }
        }
        ModelInstanceParts parts{attach.path, {}, {}, std::nullopt};
        if (entry->state == ModelLibrary::State::Ready) {
            parts.entities = attachModel(scene, *entry->model, entry->resources, attach.entity);
            for (const ecs::Entity part : parts.entities) {
                const MeshRenderer* mesh = world.tryGet<MeshRenderer>(part);
                parts.modelMaterials.push_back(mesh != nullptr ? mesh->material : MaterialHandle{});
            }
        }
        if (world.has<ModelInstanceParts>(attach.entity)) {
            world.get<ModelInstanceParts>(attach.entity) = std::move(parts);
        } else {
            world.emplace<ModelInstanceParts>(attach.entity, std::move(parts));
        }
    }

    // Overrides added, changed or taken away since the materials were made.
    std::vector<ecs::Entity> restyled;
    world.view<ModelInstanceParts>().each([&](ecs::Entity entity, const ModelInstanceParts& parts) {
        const MaterialOverride* wanted = world.tryGet<MaterialOverride>(entity);
        const bool same = wanted == nullptr ? !parts.applied.has_value() : parts.applied == *wanted;
        if (!same && !parts.entities.empty()) {
            restyled.push_back(entity);
        }
    });
    for (const ecs::Entity entity : restyled) {
        ModelInstanceParts& parts = world.get<ModelInstanceParts>(entity);
        const MaterialOverride* wanted = world.tryGet<MaterialOverride>(entity);
        const ModelLibrary::Entry* entry = library.find(parts.path);
        std::vector<std::pair<MaterialHandle, MaterialHandle>> made;  // the model's, the instance's
        for (usize i = 0; i < parts.entities.size(); ++i) {
            MeshRenderer* mesh = world.tryGet<MeshRenderer>(parts.entities[i]);
            if (mesh == nullptr) {
                continue;
            }
            const MaterialHandle shared = parts.modelMaterials[i];
            if (wanted == nullptr || entry == nullptr) {
                mesh->material = shared;
                continue;
            }
            const auto known = std::ranges::find(made, shared, &std::pair<MaterialHandle, MaterialHandle>::first);
            if (known != made.end()) {
                mesh->material = known->second;
                continue;
            }
            const auto& models = entry->resources.materials;
            const auto index = static_cast<usize>(std::ranges::find(models, shared) - models.begin());
            const MaterialDesc desc = index < entry->resources.materialDescs.size()
                                          ? entry->resources.materialDescs[index]
                                          : MaterialDesc{};
            mesh->material = library.renderer().createMaterial(applyOverride(desc, *wanted));
            made.emplace_back(shared, mesh->material);
        }
        std::vector<MaterialHandle> own;
        for (const auto& [shared, instance] : made) {
            own.push_back(instance);
        }
        // Releases the instance's previous ones, now unused.
        library.setInstanceMaterials(world, entity, std::move(own));
        parts.applied = wanted != nullptr ? std::optional(*wanted) : std::nullopt;
    }
    library.releaseUnused(world);
}

}  // namespace phi::render
