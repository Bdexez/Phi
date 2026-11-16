#pragma once

#include <phi/core/Math.hpp>
#include <phi/core/Result.hpp>
#include <phi/ecs/World.hpp>
#include <phi/scene/Serialization.hpp>

#include <functional>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace phi::scene {

/// UE5-style spatial volume controlling additive loading/unloading of a
/// sub-level into the active ECS world.
///
/// The volume is an oriented box of half-extents `extents` centered at the
/// entity's WorldTransform. When the streaming origin (typically the camera or
/// player) enters the box, `subLevelName` is loaded from `assetPath`. It stays
/// loaded until the origin moves further than `unloadMargin` meters outside the
/// box (hysteresis to prevent load/unload thrashing on boundaries).
struct LevelStreamingVolume {
    std::string subLevelName;
    std::string assetPath;
    Vec3 extents{25.0f};
    f32 unloadMargin = 5.0f;
    /// World-space offset applied to root entities of the loaded sub-level.
    Vec3 offset{0.0f};
    bool enabled = true;
    bool alwaysLoaded = false;
};

/// Tag attached to every entity spawned from an additively streamed sub-level.
struct SubLevelMember {
    std::string subLevelName;
};

/// Result of a single LevelStreamer::update() evaluation.
struct StreamingUpdateReport {
    std::vector<std::string> loaded;
    std::vector<std::string> unloaded;
    std::vector<Error> errors;
};

/// Manages additive sub-level streaming into a persistent ecs::World based on
/// LevelStreamingVolume components or explicit load/unload requests.
class LevelStreamer {
public:
    /// Callback that loads the text contents of a sub-level asset given its path.
    using SourceLoader = std::function<Result<std::string>(std::string_view assetPath)>;

    /// Constructs a streamer with a custom source loader, or defaults to
    /// reading files from disk via fs::readTextFile.
    explicit LevelStreamer(SourceLoader loader = {});

    void setLoader(SourceLoader loader) { loader_ = std::move(loader); }

    /// Explicitly loads a sub-level additively into `world`. If `name` is
    /// already loaded, returns 0 without duplicating entities.
    Result<usize> loadSubLevel(ecs::World& world, std::string_view name, std::string_view assetPath,
                               const ComponentSerializers& serializers,
                               const Vec3& offset = Vec3(0.0f));

    /// Unloads a previously loaded sub-level, destroying all of its still-alive
    /// entities (and any children attached beneath them) without touching
    /// persistent entities. Returns the number of destroyed entities.
    usize unloadSubLevel(ecs::World& world, std::string_view name);

    /// Unloads every currently loaded sub-level.
    usize unloadAll(ecs::World& world);

    /// Evaluates all enabled LevelStreamingVolume components in `world` against
    /// `streamingOrigin`, loading entered sub-levels and unloading exited ones.
    StreamingUpdateReport update(ecs::World& world, const Vec3& streamingOrigin,
                                 const ComponentSerializers& serializers);

    [[nodiscard]] bool isLoaded(std::string_view name) const;
    [[nodiscard]] usize loadedCount() const { return loaded_.size(); }
    [[nodiscard]] std::span<const ecs::Entity> entitiesOf(std::string_view name) const;

private:
    struct LoadedSubLevel {
        std::string assetPath;
        std::vector<ecs::Entity> entities;
    };

    SourceLoader loader_;
    std::map<std::string, LoadedSubLevel, std::less<>> loaded_;
};

}  // namespace phi::scene
