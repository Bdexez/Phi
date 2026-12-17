#include <phi/render/ResourceNames.hpp>

#include <charconv>

namespace phi::render {

template <class HandleType>
void ResourceNames::Table<HandleType>::set(HandleType handle, std::string_view name) {
    // One name per handle and one handle per name.
    if (const auto old = byHandle.find(key(handle)); old != byHandle.end()) {
        byName.erase(old->second);
    }
    if (const auto taken = byName.find(std::string(name)); taken != byName.end()) {
        byHandle.erase(key(taken->second));
    }
    byName.insert_or_assign(std::string(name), handle);
    byHandle.insert_or_assign(key(handle), std::string(name));
}

template <class HandleType>
HandleType ResourceNames::Table<HandleType>::find(std::string_view name) const {
    const auto it = byName.find(std::string(name));
    return it == byName.end() ? HandleType{} : it->second;
}

template <class HandleType>
std::string_view ResourceNames::Table<HandleType>::nameOf(HandleType handle) const {
    const auto it = byHandle.find(key(handle));
    return it == byHandle.end() ? std::string_view{} : std::string_view(it->second);
}

void ResourceNames::name(MeshHandle mesh, std::string_view name) { meshes_.set(mesh, name); }
void ResourceNames::name(MaterialHandle material, std::string_view name) { materials_.set(material, name); }
MeshHandle ResourceNames::mesh(std::string_view name) const { return meshes_.find(name); }
MaterialHandle ResourceNames::material(std::string_view name) const { return materials_.find(name); }
std::string_view ResourceNames::nameOf(MeshHandle mesh) const { return meshes_.nameOf(mesh); }
std::string_view ResourceNames::nameOf(MaterialHandle material) const { return materials_.nameOf(material); }

namespace {

using scene::Fields;
using scene::EntityRefs;
using scene::formatField;
using scene::parseField;

void writeMatrix(Fields& fields, const std::string& key, const Mat4& matrix) {
    for (int col = 0; col < 4; ++col) {
        fields[std::format("{}.{}", key, col)] = formatField(matrix[col]);
    }
}

Result<> readMatrix(const Fields& fields, const std::string& key, Mat4& matrix) {
    for (int col = 0; col < 4; ++col) {
        const auto field = std::format("{}.{}", key, col);
        if (!fields.contains(field)) return fail("missing matrix column '{}'", field);
        if (auto result = parseField(fields, field, matrix[col]); !result) return result;
    }
    return {};
}

// Never allocate from an unchecked count. Each element must have its fields.
Result<> readCount(const Fields& fields, u32& count, usize stride, u32 limit) {
    if (!fields.contains("count")) return fail("missing count");
    if (auto r = parseField(fields, "count", count); !r) return r;
    if (count > limit || count > fields.size() / stride) return fail("invalid count {}", count);
    return {};
}

Result<> signedField(const Fields& fields, std::string_view key, i32& value) {
    const auto it = fields.find(key);
    if (it == fields.end()) return {};
    const auto& text = it->second;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size()) return fail("invalid integer '{}'", key);
    return {};
}

void addBatches(scene::ComponentSerializers& registry, const ResourceNames& names) {
    registry.add<InstancedMesh>(
        "InstancedMesh",
        [&names](const InstancedMesh& batch, Fields& out, const EntityRefs&) {
            out["mesh"] = names.nameOf(batch.mesh);
            out["material"] = names.nameOf(batch.material);
            out["visible"] = formatField(batch.visible);
            out["cast_shadows"] = formatField(batch.castShadows);
            out["count"] = std::to_string(batch.instances.size());
            for (usize i = 0; i < batch.instances.size(); ++i) {
                writeMatrix(out, std::format("instance.{}", i), batch.instances[i]);
            }
        },
        [&names](InstancedMesh& batch, const Fields& in, const EntityRefs&) -> Result<> {
            std::string mesh, material;
            parseField(in, "mesh", mesh);
            parseField(in, "material", material);
            batch.mesh = names.mesh(mesh);
            batch.material = names.material(material);
            if (!batch.mesh.valid()) return fail("InstancedMesh unknown mesh '{}'", mesh);
            if (!batch.material.valid()) return fail("InstancedMesh unknown material '{}'", material);
            if (auto r = parseField(in, "visible", batch.visible); !r) return r;
            if (auto r = parseField(in, "cast_shadows", batch.castShadows); !r) return r;
            u32 count = 0;
            if (auto r = readCount(in, count, 4, 1'000'000); !r) return r;
            for (u32 i = 0; i < count; ++i) {
                if (auto r = readMatrix(in, std::format("instance.{}", i), batch.instances.emplace_back()); !r) return r;
            }
            return {};
        });
    registry.add<LodGroup>(
        "LodGroup",
        [&names](const LodGroup& group, Fields& out, const EntityRefs&) {
            out["count"] = std::to_string(group.levels.size());
            out["bias"] = formatField(group.lodBias);
            out["shadow"] = std::to_string(group.shadowLod);
            for (usize i = 0; i < group.levels.size(); ++i) {
                out[std::format("mesh.{}", i)] = names.nameOf(group.levels[i].mesh);
                out[std::format("threshold.{}", i)] = formatField(group.levels[i].minScreenSize);
            }
        },
        [&names](LodGroup& group, const Fields& in, const EntityRefs&) -> Result<> {
            u32 count = 0;
            if (auto r = readCount(in, count, 2, 256); !r) return r;
            if (auto r = parseField(in, "bias", group.lodBias); !r) return r;
            if (auto r = signedField(in, "shadow", group.shadowLod); !r) return r;
            if (group.lodBias <= 0 || group.shadowLod < -1 || group.shadowLod >= static_cast<i32>(count)) {
                return fail("invalid LodGroup bias or shadow level");
            }
            for (u32 i = 0; i < count; ++i) {
                std::string mesh;
                parseField(in, std::format("mesh.{}", i), mesh);
                auto& level = group.levels.emplace_back();
                level.mesh = names.mesh(mesh);
                if (!level.mesh.valid()) return fail("LodGroup unknown mesh '{}'", mesh);
                const auto key = std::format("threshold.{}", i);
                if (!in.contains(key)) return fail("missing {}", key);
                if (auto r = parseField(in, key, level.minScreenSize); !r) return r;
                if (level.minScreenSize < 0) return fail("negative LodGroup threshold");
            }
            return {};
        });
}

}  // namespace

void addMeshRendererSerializer(scene::ComponentSerializers& serializers, const ResourceNames& names) {
    addBatches(serializers, names);
    // Saving cannot fail, so an unnamed handle is written as an empty name,
    // which loading then refuses with the entity's context.
    serializers.add<MeshRenderer>(
        "MeshRenderer",
        [&names](const MeshRenderer& renderer, scene::Fields& out, const scene::EntityRefs&) {
            out["mesh"] = std::string(names.nameOf(renderer.mesh));
            out["material"] = std::string(names.nameOf(renderer.material));
            out["visible"] = scene::formatField(renderer.visible);
        },
        [&names](MeshRenderer& renderer, const scene::Fields& in, const scene::EntityRefs&) -> Result<> {
            std::string meshName;
            std::string materialName;
            for (auto parsed : {scene::parseField(in, "mesh", meshName), scene::parseField(in, "material", materialName),
                                scene::parseField(in, "visible", renderer.visible)}) {
                if (!parsed) {
                    return parsed;
                }
            }
            renderer.mesh = names.mesh(meshName);
            renderer.material = names.material(materialName);
            if (!renderer.mesh.valid()) {
                return fail("unknown mesh '{}' (name it with render::ResourceNames)", meshName);
            }
            if (!renderer.material.valid()) {
                return fail("unknown material '{}' (name it with render::ResourceNames)", materialName);
            }
            return {};
        });
}

}  // namespace phi::render
