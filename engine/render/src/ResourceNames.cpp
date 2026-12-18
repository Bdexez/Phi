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
void ResourceNames::name(TextureHandle texture, std::string_view name) { textures_.set(texture, name); }
MeshHandle ResourceNames::mesh(std::string_view name) const { return meshes_.find(name); }
MaterialHandle ResourceNames::material(std::string_view name) const { return materials_.find(name); }
TextureHandle ResourceNames::texture(std::string_view name) const { return textures_.find(name); }
std::string_view ResourceNames::nameOf(MeshHandle mesh) const { return meshes_.nameOf(mesh); }
std::string_view ResourceNames::nameOf(MaterialHandle material) const { return materials_.nameOf(material); }
std::string_view ResourceNames::nameOf(TextureHandle texture) const { return textures_.nameOf(texture); }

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
            if (auto r = parseField(in, "mesh", mesh); !r) return r;
            if (auto r = parseField(in, "material", material); !r) return r;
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
                if (auto r = parseField(in, std::format("mesh.{}", i), mesh); !r) return r;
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

void addSkinAndDecal(scene::ComponentSerializers& registry, const ResourceNames& names) {
    registry.add<SkinnedMesh>(
        "SkinnedMesh",
        [](const SkinnedMesh& skin, Fields& out, const EntityRefs& refs) {
            out["count"] = std::to_string(skin.joints.size());
            out["bind_count"] = std::to_string(skin.inverseBindMatrices.size());
            for (usize i = 0; i < skin.joints.size(); ++i) {
                out[std::format("joint.{}", i)] = refs.save(skin.joints[i]);
            }
            for (usize i = 0; i < skin.inverseBindMatrices.size(); ++i) {
                writeMatrix(out, std::format("bind.{}", i), skin.inverseBindMatrices[i]);
            }
            // Only a skeleton without joints has an authored palette.
            if (skin.joints.empty()) {
                out["palette"] = std::to_string(skin.boneMatrices.size());
                for (usize i = 0; i < skin.boneMatrices.size(); ++i) {
                    writeMatrix(out, std::format("bone.{}", i), skin.boneMatrices[i]);
                }
            }
        },
        [](SkinnedMesh& skin, const Fields& in, const EntityRefs& refs) -> Result<> {
            u32 count = 0, binds = 0, palette = 0;
            if (auto r = readCount(in, count, 1, 65536); !r) return r;
            if (auto r = parseField(in, "bind_count", binds); !r) return r;
            if (auto r = parseField(in, "palette", palette); !r) return r;
            if ((binds && binds != count) || (count && palette) || palette > 65536 || palette > in.size() / 4) {
                return fail("invalid SkinnedMesh matrix count");
            }
            for (u32 i = 0; i < count; ++i) {
                std::string id;
                if (auto r = parseField(in, std::format("joint.{}", i), id); !r) return r;
                const auto joint = refs.load(id);
                if (!joint.valid()) return fail("SkinnedMesh missing joint {} ('{}')", i, id);
                skin.joints.push_back(joint);
            }
            for (u32 i = 0; i < binds; ++i) {
                auto& matrix = skin.inverseBindMatrices.emplace_back();
                if (auto r = readMatrix(in, std::format("bind.{}", i), matrix); !r) return r;
            }
            for (u32 i = 0; i < palette; ++i) {
                auto& matrix = skin.boneMatrices.emplace_back();
                if (auto r = readMatrix(in, std::format("bone.{}", i), matrix); !r) return r;
            }
            return {};
        });
    registry.add<Decal>(
        "Decal",
        [&names](const Decal& decal, Fields& out, const EntityRefs&) {
            if (decal.texture.valid()) out["texture"] = names.nameOf(decal.texture);
            out["color"] = formatField(decal.color);
            out["opacity"] = formatField(decal.opacity);
            out["fade"] = formatField(decal.fade);
            out["order"] = std::to_string(decal.sortOrder);
            out["visible"] = formatField(decal.visible);
        },
        [&names](Decal& decal, const Fields& in, const EntityRefs&) -> Result<> {
            if (const auto it = in.find("texture"); it != in.end()) {
                decal.texture = names.texture(it->second);
                if (!decal.texture.valid()) return fail("Decal unknown texture '{}'", it->second);
            }
            if (auto r = parseField(in, "color", decal.color); !r) return r;
            if (auto r = parseField(in, "opacity", decal.opacity); !r) return r;
            if (auto r = parseField(in, "fade", decal.fade); !r) return r;
            if (decal.opacity < 0 || decal.opacity > 1 || decal.fade < 0) return fail("invalid Decal opacity or fade");
            if (auto r = signedField(in, "order", decal.sortOrder); !r) return r;
            return parseField(in, "visible", decal.visible);
        });
}

}  // namespace

void addMeshRendererSerializer(scene::ComponentSerializers& serializers, const ResourceNames& names) {
    addBatches(serializers, names);
    addSkinAndDecal(serializers, names);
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
