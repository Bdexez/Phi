#pragma once

#include <phi/core/Math.hpp>
#include <phi/core/Types.hpp>
#include <phi/ecs/Entity.hpp>

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace phi::ecs {
class World;
}

namespace phi::animation {

enum class KeyInterp : u8 {
    Step,
    Linear,
    SmoothStep,
};

struct TransformKey {
    f32 time = 0.0f;
    Vec3 position{0.0f};
    Quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    Vec3 scale{1.0f};
    KeyInterp interp = KeyInterp::Linear;
};

struct TransformTrack {
    ecs::Entity target{};
    std::vector<TransformKey> keys;
};

struct FloatKey {
    f32 time = 0.0f;
    f32 value = 0.0f;
    KeyInterp interp = KeyInterp::Linear;
};

struct FloatTrack {
    std::string name;
    std::vector<FloatKey> keys;
    std::function<void(f32)> apply;
};

struct EventKey {
    f32 time = 0.0f;
    std::string name;
    std::function<void()> callback;
};

/// Multi-track cinematic timeline (UE5 ULevelSequence): animates entity transforms,
/// arbitrary float properties (FOV, exposure, lights), and timed gameplay events.
struct LevelSequence {
    std::string name;
    f32 duration = 0.0f;
    std::vector<TransformTrack> transformTracks;
    std::vector<FloatTrack> floatTracks;
    std::vector<EventKey> events;

    /// Sorts all track keys chronologically and sets `duration` to at least the latest keyframe.
    void finalize();
};

/// ECS playback controller for a `LevelSequence` (UE5 ULevelSequencePlayer).
struct SequencePlayer {
    std::shared_ptr<LevelSequence> sequence;
    f32 time = 0.0f;
    f32 playbackRate = 1.0f;
    bool loop = false;
    bool playing = true;

    void play() { playing = true; }
    void pause() { playing = false; }
    void stop() {
        playing = false;
        time = 0.0f;
    }
    void seek(f32 seconds);
};

/// Evaluates all `SequencePlayer` components in `world`, advancing playback time,
/// interpolating transform/float tracks, and firing crossed event triggers.
void updateSequences(ecs::World& world, f32 dt);

}  // namespace phi::animation
