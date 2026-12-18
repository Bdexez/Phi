#include <phi/scene/Serialization.hpp>

#include <phi/core/Config.hpp>
#include <phi/core/Log.hpp>
#include <phi/scene/Components.hpp>
#include <phi/scene/LevelStreaming.hpp>
#include <phi/scene/Scene.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>
#include <unordered_set>

namespace phi::scene {
namespace {

Result<> parseFloats(std::string_view key, std::string_view text, f32* out, int count) {
    for (int i = 0; i < count; ++i) {
        const usize begin = text.find_first_not_of(' ');
        if (begin == std::string_view::npos) {
            return fail("'{}' needs {} numbers", key, count);
        }
        text.remove_prefix(begin);
        const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), out[i]);
        if (error != std::errc{} || !std::isfinite(out[i])) {
            return fail("'{}': '{}' is not a number", key, text);
        }
        text.remove_prefix(static_cast<usize>(end - text.data()));
    }
    if (text.find_first_not_of(' ') != std::string_view::npos) {
        return fail("'{}' has more than {} numbers", key, count);
    }
    return {};
}

}  // namespace

// --- Fields ----------------------------------------------------------------------

std::string formatField(f32 value) {
    return std::format("{}", value);  // shortest form that reads back exactly
}

std::string formatField(const Vec3& value) {
    return std::format("{} {} {}", value.x, value.y, value.z);
}

std::string formatField(const Vec4& value) {
    return std::format("{} {} {} {}", value.x, value.y, value.z, value.w);
}

std::string formatField(const Quat& value) {
    return std::format("{} {} {} {}", value.w, value.x, value.y, value.z);
}

std::string formatField(bool value) {
    return value ? "true" : "false";
}

std::string formatField(u32 value) {
    return std::format("{}", value);
}

Result<> parseField(const Fields& fields, std::string_view key, f32& out) {
    const auto it = fields.find(key);
    return it == fields.end() ? Result<>{} : parseFloats(key, it->second, &out, 1);
}

Result<> parseField(const Fields& fields, std::string_view key, Vec3& out) {
    const auto it = fields.find(key);
    if (it == fields.end()) {
        return {};
    }
    // Through an array: indexing past out.x would leave the member.
    f32 values[3];
    if (auto parsed = parseFloats(key, it->second, values, 3); !parsed) {
        return parsed;
    }
    out = Vec3(values[0], values[1], values[2]);
    return {};
}

Result<> parseField(const Fields& fields, std::string_view key, Vec4& out) {
    const auto it = fields.find(key);
    if (it == fields.end()) {
        return {};
    }
    f32 values[4];
    if (auto parsed = parseFloats(key, it->second, values, 4); !parsed) {
        return parsed;
    }
    out = Vec4(values[0], values[1], values[2], values[3]);
    return {};
}

Result<> parseField(const Fields& fields, std::string_view key, Quat& out) {
    const auto it = fields.find(key);
    if (it == fields.end()) {
        return {};
    }
    f32 values[4];
    if (auto parsed = parseFloats(key, it->second, values, 4); !parsed) {
        return parsed;
    }
    out = Quat(values[0], values[1], values[2], values[3]);
    // Hand-edited values may not be unit length; saved ones are, and are
    // kept bit for bit so a load-save round trip is exact.
    const f32 length = glm::length(out);
    if (!(length > 1e-6f) || !std::isfinite(length)) {
        out = Quat(1.0f, 0.0f, 0.0f, 0.0f);
    } else if (std::abs(length - 1.0f) > 1e-5f) {
        out /= length;
    }
    return {};
}

Result<> parseField(const Fields& fields, std::string_view key, bool& out) {
    const auto it = fields.find(key);
    if (it == fields.end()) {
        return {};
    }
    if (it->second == "true" || it->second == "false") {
        out = it->second == "true";
        return {};
    }
    return fail("'{}': '{}' is not true or false", key, it->second);
}

Result<> parseField(const Fields& fields, std::string_view key, u32& out) {
    const auto it = fields.find(key);
    if (it == fields.end()) {
        return {};
    }
    const std::string& text = it->second;
    u32 value = 0;
    // from_chars takes no sign and reports overflow: "-1" and "5e9" fail
    // rather than wrapping around.
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (text.empty() || error != std::errc{} || end != text.data() + text.size()) {
        return fail("'{}': '{}' is not a whole number from 0 to 4294967295", key, text);
    }
    out = value;
    return {};
}

Result<> parseField(const Fields& fields, std::string_view key, std::string& out) {
    if (const auto it = fields.find(key); it != fields.end()) {
        out = it->second;
    }
    return {};
}

// --- EntityRefs ------------------------------------------------------------------

std::string EntityRefs::save(ecs::Entity entity) const {
    if (world_ == nullptr || !world_->alive(entity)) {
        return {};
    }
    const auto it = fileIdOfSlot_.find(entity.index);
    return it == fileIdOfSlot_.end() ? std::string{} : std::to_string(it->second);
}

ecs::Entity EntityRefs::load(std::string_view id) const {
    usize index = 0;
    const auto [end, error] = std::from_chars(id.data(), id.data() + id.size(), index);
    if (error != std::errc{} || end != id.data() + id.size()) {
        return {};
    }
    const auto it = entityOfId_.find(index);
    return it == entityOfId_.end() ? ecs::Entity{} : it->second;
}

// --- ComponentSerializers --------------------------------------------------------

ComponentSerializers ComponentSerializers::withSceneComponents() {
    ComponentSerializers serializers;
    serializers.add<Name>(
        "Name", [](const Name& name, Fields& out, const EntityRefs&) { out["value"] = name.value; },
        [](Name& name, const Fields& in, const EntityRefs&) { return parseField(in, "value", name.value); });
    serializers.add<Transform>(
        "Transform",
        [](const Transform& transform, Fields& out, const EntityRefs&) {
            out["position"] = formatField(transform.position);
            out["rotation"] = formatField(transform.rotation);
            out["scale"] = formatField(transform.scale);
        },
        [](Transform& transform, const Fields& in, const EntityRefs&) -> Result<> {
            if (auto parsed = parseField(in, "position", transform.position); !parsed) return parsed;
            if (auto parsed = parseField(in, "rotation", transform.rotation); !parsed) return parsed;
            return parseField(in, "scale", transform.scale);
        });
    serializers.add<Parent>(
        "Parent",
        [](const Parent& parent, Fields& out, const EntityRefs& refs) { out["entity"] = refs.save(parent.entity); },
        [](Parent& parent, const Fields& in, const EntityRefs& refs) -> Result<> {
            const auto it = in.find("entity");
            if (it == in.end()) {
                return fail("Parent needs an entity");
            }
            parent.entity = refs.load(it->second);
            if (!parent.entity.valid() && !it->second.empty()) {
                return fail("Parent refers to unknown entity '{}'", it->second);
            }
            return {};
        });
    serializers.add<ModelNode>(
        "ModelNode", [](const ModelNode& node, Fields& out, const EntityRefs&) { out["index"] = std::to_string(node.index); },
        [](ModelNode& node, const Fields& in, const EntityRefs&) -> Result<> {
            f32 index = 0.0f;
            if (auto parsed = parseField(in, "index", index); !parsed) {
                return parsed;
            }
            if (!(index >= 0.0f) || index > 1e9f || index != std::floor(index)) {
                return fail("ModelNode.index must be a whole number");
            }
            node.index = static_cast<u32>(index);
            return {};
        });
    // Derived every frame from Transform and Parent: nothing to store, but
    // entities need one to be drawn.
    serializers.add<WorldTransform>(
        "WorldTransform", [](const WorldTransform&, Fields&, const EntityRefs&) {},
        [](WorldTransform&, const Fields&, const EntityRefs&) -> Result<> { return {}; });
    serializers.add<LevelStreamingVolume>(
        "LevelStreamingVolume",
        [](const LevelStreamingVolume& vol, Fields& out, const EntityRefs&) {
            out["sub_level_name"] = vol.subLevelName;
            out["asset_path"] = vol.assetPath;
            out["extents"] = formatField(vol.extents);
            out["unload_margin"] = formatField(vol.unloadMargin);
            out["offset"] = formatField(vol.offset);
            out["enabled"] = formatField(vol.enabled);
            out["always_loaded"] = formatField(vol.alwaysLoaded);
        },
        [](LevelStreamingVolume& vol, const Fields& in, const EntityRefs&) -> Result<> {
            if (auto r = parseField(in, "sub_level_name", vol.subLevelName); !r) return r;
            if (auto r = parseField(in, "asset_path", vol.assetPath); !r) return r;
            if (auto r = parseField(in, "extents", vol.extents); !r) return r;
            if (auto r = parseField(in, "unload_margin", vol.unloadMargin); !r) return r;
            if (auto r = parseField(in, "offset", vol.offset); !r) return r;
            if (auto r = parseField(in, "enabled", vol.enabled); !r) return r;
            return parseField(in, "always_loaded", vol.alwaysLoaded);
        });
    return serializers;
}

std::vector<ecs::Entity> ComponentSerializers::written(const ecs::World& world,
                                                       std::span<const ecs::Entity> entities) const {
    std::vector<ecs::Entity> saved;
    saved.reserve(entities.size());
    std::unordered_set<u32> seenSlots;
    for (const ecs::Entity entity : entities) {
        if (!world.alive(entity) || !seenSlots.insert(entity.index).second) {
            continue;
        }
        const bool known = std::any_of(entries_.begin(), entries_.end(),
                                       [&](const Entry& entry) { return entry.has(world, entity); });
        if (known) {
            saved.push_back(entity);
        }
    }
    return saved;
}

std::vector<ecs::Entity> ComponentSerializers::written(const ecs::World& world) const {
    // Transient entities stay out, with everything below them.
    std::unordered_set<u32> transient;
    world.view<const Transient>().each([&](ecs::Entity root, const Transient&) {
        for (const ecs::Entity part : branch(world, root)) {
            transient.insert(part.index);
        }
    });
    std::vector<ecs::Entity> candidates;
    for (u32 slot = 0; slot < world.slotCount(); ++slot) {
        const ecs::Entity entity = world.entityAt(slot);
        if (world.alive(entity) && !transient.contains(slot)) {
            candidates.push_back(entity);
        }
    }
    return written(world, candidates);
}

std::string ComponentSerializers::saveEntities(const ecs::World& world,
                                               std::span<const ecs::Entity> entities) const {
    EntityRefs refs;
    refs.world_ = &world;
    const std::vector<ecs::Entity> saved = written(world, entities);
    for (usize id = 0; id < saved.size(); ++id) {
        refs.fileIdOfSlot_[saved[id].index] = static_cast<u32>(id);
    }

    std::string text = "# phi scene\n";
    for (usize id = 0; id < saved.size(); ++id) {
        text += std::format("\n[entity.{}]\n", id);
        for (const Entry& entry : entries_) {
            if (!entry.has(world, saved[id])) {
                continue;
            }
            Fields fields;
            entry.save(world, saved[id], fields, refs);
            if (fields.empty()) {
                text += std::format("{} =\n", entry.name);
            }
            for (const auto& [key, value] : fields) {
                text += std::format("{}.{} = {}\n", entry.name, key, value);
            }
        }
    }
    return text;
}

static std::vector<ecs::Entity> persistentEntities(const ecs::World& world) {
    // Transient entities stay out, with everything below them.
    std::unordered_set<u32> transient;
    world.view<const Transient>().each([&](ecs::Entity root, const Transient&) {
        for (const ecs::Entity part : branch(world, root)) {
            transient.insert(part.index);
        }
    });
    std::vector<ecs::Entity> candidates;
    for (u32 slot = 0; slot < world.slotCount(); ++slot) {
        const ecs::Entity entity = world.entityAt(slot);
        if (world.alive(entity) && !transient.contains(slot)) {
            candidates.push_back(entity);
        }
    }
    return candidates;
}

Result<> ComponentSerializers::checkCoverage(const ecs::World& world) const {
    return checkCoverage(world, persistentEntities(world));
}

Result<> ComponentSerializers::checkCoverage(const ecs::World& world, std::span<const ecs::Entity> entities) const {
    std::unordered_set<TypeId> registered;
    for (const auto& entry : entries_) registered.insert(entry.type);
    for (const auto entity : entities) {
        std::string_view missing;
        world.visitComponents(entity, [&](TypeId type, std::string_view name) {
            if (!registered.contains(type)) missing = name;
        });
        if (!missing.empty()) {
            const auto* label = world.tryGet<Name>(entity);
            return fail("entity {} '{}': no serializer for {}", entity.index, label ? label->value : "", missing);
        }
    }
    return {};
}

std::string ComponentSerializers::save(const ecs::World& world) const {
    return saveEntities(world, written(world));
}

Result<std::vector<ecs::Entity>> ComponentSerializers::load(ecs::World& world, std::string_view text) const {
    auto config = Config::parse(text);
    if (!config) {
        return std::unexpected(config.error());
    }

    // entity id -> component name -> fields
    std::map<usize, std::map<std::string, Fields, std::less<>>> entities;
    for (const auto& [key, value] : config->entries()) {
        // "entity.<id>.<Component>[.<field>]"
        constexpr std::string_view kPrefix = "entity.";
        if (!key.starts_with(kPrefix)) {
            return fail("scene: unexpected key '{}'", key);
        }
        const std::string_view rest = std::string_view(key).substr(kPrefix.size());
        const usize dot = rest.find('.');
        usize id = 0;
        const auto [end, error] = std::from_chars(rest.data(), rest.data() + (dot == std::string_view::npos ? rest.size() : dot), id);
        if (error != std::errc{} || dot == std::string_view::npos || end != rest.data() + dot) {
            return fail("scene: malformed key '{}'", key);
        }
        const std::string_view componentAndField = rest.substr(dot + 1);
        const usize fieldDot = componentAndField.find('.');
        const std::string component(componentAndField.substr(0, fieldDot));
        Fields& fields = entities[id][component];  // created even without fields
        if (fieldDot != std::string_view::npos) {
            fields[std::string(componentAndField.substr(fieldDot + 1))] = value;
        }
    }

    // Check file-local links before touching the destination. Each chain is
    // visited once, without recursion even for deeply nested imported scenes.
    std::unordered_map<usize, usize> parents;
    for (const auto& [id, components] : entities) {
        if (strict_) {
            for (const auto& [name, fields] : components) {
                if (std::ranges::none_of(entries_, [&](const Entry& entry) { return entry.name == name; })) {
                    return fail("scene: entity {}: unknown component '{}', refusing destructive load", id, name);
                }
            }
        }
        const auto parent = components.find("Parent");
        if (parent == components.end()) continue;
        const auto field = parent->second.find("entity");
        if (field == parent->second.end()) return fail("scene: entity {}: missing Parent.entity", id);
        const auto& value = field->second;
        if (value.empty() && !strict_) continue;  // legacy detached roots
        usize target = 0;
        const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), target);
        if (error != std::errc{} || end != value.data() + value.size() || !entities.contains(target)) {
            return fail("scene: entity {}: Parent refers to unknown entity '{}'", id, value);
        }
        parents.emplace(id, target);
    }
    std::unordered_map<usize, usize> visited;
    for (const auto& [start, parent] : parents) {
        for (usize id = start; parents.contains(id); id = parents.at(id)) {
            const auto [it, fresh] = visited.emplace(id, start);
            if (!fresh) {
                if (it->second == start) return fail("scene: Parent cycle at entity {}", id);
                break;
            }
        }
    }

    // Two passes: every entity exists before components refer to them.
    EntityRefs refs;
    refs.world_ = &world;
    std::vector<ecs::Entity> created;
    for (const auto& [id, components] : entities) {
        refs.entityOfId_[id] = world.create();
        created.push_back(refs.entityOfId_[id]);
    }
    for (const auto& [id, components] : entities) {
        for (const auto& [name, fields] : components) {
            const auto entry = std::find_if(entries_.begin(), entries_.end(),
                                            [&](const Entry& candidate) { return candidate.name == name; });
            if (entry == entries_.end()) {
                log::warn("scene", "skipping unknown component '{}' of entity {}", name, id);
                continue;
            }
            if (auto loaded = entry->load(world, refs.entityOfId_[id], fields, refs); !loaded) {
                for (const ecs::Entity entity : created) {
                    world.destroy(entity);  // leave the world as it was
                }
                const auto label = components.find("Name");
                std::string entityName;
                if (label != components.end()) (void)parseField(label->second, "value", entityName);
                return fail("scene: entity {} '{}': {}: {}", id, entityName, name, loaded.error().message);
            }
        }
    }
    return created;
}

}  // namespace phi::scene
