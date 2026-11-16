#include <phi/scene/LevelStreaming.hpp>

#include <phi/core/FileSystem.hpp>
#include <phi/scene/Components.hpp>
#include <phi/scene/Scene.hpp>

#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace phi::scene {
namespace {

f32 orientedBoxDistance(const Vec3& worldPoint, const WorldTransform* transform,
                        const Vec3& halfExtents) {
    Vec3 localPoint = worldPoint;
    if (transform != nullptr) {
        const Mat4 inv = glm::inverse(transform->matrix);
        localPoint = Vec3(inv * Vec4(worldPoint, 1.0f));
    }
    const Vec3 q = glm::abs(localPoint) - glm::max(halfExtents, Vec3(0.0f));
    return glm::length(glm::max(q, Vec3(0.0f)));
}

}  // namespace

LevelStreamer::LevelStreamer(SourceLoader loader) : loader_(std::move(loader)) {
    if (!loader_) {
        loader_ = [](std::string_view path) -> Result<std::string> {
            return fs::readTextFile(std::filesystem::path(path));
        };
    }
}

Result<usize> LevelStreamer::loadSubLevel(ecs::World& world, std::string_view name,
                                          std::string_view assetPath,
                                          const ComponentSerializers& serializers,
                                          const Vec3& offset) {
    if (name.empty()) {
        return fail("LevelStreamer::loadSubLevel: sub-level name is empty");
    }
    if (isLoaded(name)) {
        return usize{0};
    }
    auto text = loader_(assetPath);
    if (!text) {
        return std::unexpected(text.error());
    }
    auto created = serializers.load(world, *text);
    if (!created) {
        return std::unexpected(created.error());
    }

    const bool applyOffset = glm::dot(offset, offset) > 0.0f;
    for (const ecs::Entity entity : *created) {
        world.emplace<SubLevelMember>(entity, SubLevelMember{std::string(name)});
        if (applyOffset && !world.has<Parent>(entity)) {
            if (Transform* transform = world.tryGet<Transform>(entity)) {
                transform->position += offset;
            }
        }
    }

    LoadedSubLevel record;
    record.assetPath = std::string(assetPath);
    record.entities = std::move(*created);
    const usize count = record.entities.size();
    loaded_.emplace(std::string(name), std::move(record));
    return count;
}

usize LevelStreamer::unloadSubLevel(ecs::World& world, std::string_view name) {
    const auto it = loaded_.find(name);
    if (it == loaded_.end()) {
        return 0;
    }
    // Collect unique alive entities including any dynamically parented children.
    std::vector<ecs::Entity> toDestroy;
    std::unordered_set<u32> seen;
    for (const ecs::Entity entity : it->second.entities) {
        if (!world.alive(entity)) {
            continue;
        }
        for (const ecs::Entity descendant : branch(world, entity)) {
            if (seen.insert(descendant.index).second) {
                toDestroy.push_back(descendant);
            }
        }
    }
    usize destroyed = 0;
    for (const ecs::Entity entity : toDestroy) {
        if (world.alive(entity)) {
            world.destroy(entity);
            ++destroyed;
        }
    }
    loaded_.erase(it);
    return destroyed;
}

usize LevelStreamer::unloadAll(ecs::World& world) {
    std::vector<std::string> names;
    names.reserve(loaded_.size());
    for (const auto& [name, _] : loaded_) {
        names.push_back(name);
    }
    usize total = 0;
    for (const std::string& name : names) {
        total += unloadSubLevel(world, name);
    }
    return total;
}

StreamingUpdateReport LevelStreamer::update(ecs::World& world, const Vec3& streamingOrigin,
                                            const ComponentSerializers& serializers) {
    struct TargetInfo {
        std::string assetPath;
        Vec3 offset{0.0f};
        bool shouldLoad = false;
        bool shouldKeep = false;
    };
    std::map<std::string, TargetInfo, std::less<>> volumes;

    world.view<const LevelStreamingVolume>().each(
        [&](ecs::Entity entity, const LevelStreamingVolume& vol) {
            if (!vol.enabled || vol.subLevelName.empty()) {
                return;
            }
            TargetInfo& info = volumes[vol.subLevelName];
            if (info.assetPath.empty()) {
                info.assetPath = vol.assetPath;
                info.offset = vol.offset;
            }
            if (vol.alwaysLoaded) {
                info.shouldLoad = true;
                info.shouldKeep = true;
                return;
            }
            const WorldTransform* wt = world.tryGet<WorldTransform>(entity);
            const f32 dist = orientedBoxDistance(streamingOrigin, wt, vol.extents);
            const f32 margin = std::isfinite(vol.unloadMargin) ? std::max(vol.unloadMargin, 0.0f) : 0.0f;
            if (dist <= 0.0f) {
                info.shouldLoad = true;
                info.shouldKeep = true;
            } else if (dist <= margin) {
                info.shouldKeep = true;
            }
        });

    StreamingUpdateReport report;

    // Unload any volume-managed sub-levels that are no longer desired.
    std::vector<std::string> toUnload;
    for (const auto& [name, _] : loaded_) {
        const auto it = volumes.find(name);
        if (it != volumes.end() && !it->second.shouldKeep) {
            toUnload.push_back(name);
        }
    }
    for (const std::string& name : toUnload) {
        unloadSubLevel(world, name);
        report.unloaded.push_back(name);
    }

    // Load any newly entered sub-levels.
    for (const auto& [name, info] : volumes) {
        if (!info.shouldLoad || isLoaded(name)) {
            continue;
        }
        auto loaded = loadSubLevel(world, name, info.assetPath, serializers, info.offset);
        if (loaded) {
            report.loaded.push_back(name);
        } else {
            report.errors.push_back(loaded.error());
        }
    }

    return report;
}

bool LevelStreamer::isLoaded(std::string_view name) const {
    return loaded_.contains(name);
}

std::span<const ecs::Entity> LevelStreamer::entitiesOf(std::string_view name) const {
    const auto it = loaded_.find(name);
    if (it == loaded_.end()) {
        return {};
    }
    return it->second.entities;
}

}  // namespace phi::scene
