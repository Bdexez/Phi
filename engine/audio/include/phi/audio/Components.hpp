#pragma once

#include <phi/audio/Mixer.hpp>
#include <phi/ecs/World.hpp>
#include <phi/scene/AssetNames.hpp>
#include <phi/scene/Serialization.hpp>

#include <memory>
#include <random>
#include <unordered_map>
#include <vector>

namespace phi::audio {

/// A sound attached to an entity. AudioSystem plays it (once, if
/// `autoplay`) and keeps a spatial one where its entity is; volume and
/// pitch changes apply while it plays.
struct AudioSource {
    std::shared_ptr<const assets::AudioData> clip;
    PlayParams params{.spatial = true};
    bool autoplay = true;

    // Runtime state, kept by AudioSystem.
    VoiceId voice = 0;
    bool started = false;

    AudioSource() = default;
    AudioSource(std::shared_ptr<const assets::AudioData> sound, const PlayParams& play = {.spatial = true},
                bool startAtOnce = true)
        : clip(std::move(sound)), params(play), autoplay(startAtOnce) {}
    // A copy (World::clone, say) plays its own sound rather than sharing
    // the original's voice. Moves keep it.
    AudioSource(const AudioSource& other) : clip(other.clip), params(other.params), autoplay(other.autoplay) {}
    AudioSource& operator=(const AudioSource& other) {
        if (this == &other) {
            return *this;  // keeps playing
        }
        clip = other.clip;
        params = other.params;
        autoplay = other.autoplay;
        voice = 0;
        started = false;
        return *this;
    }
    AudioSource(AudioSource&&) noexcept = default;
    AudioSource& operator=(AudioSource&&) noexcept = default;
    ~AudioSource() = default;
};

/// Plays a source again from the start on the next update.
inline void restart(AudioSource& source) {
    source.voice = 0;
    source.started = false;
    source.autoplay = true;
}

/// Stops a source on the next update (until restart()).
inline void stop(AudioSource& source) {
    source.voice = 0;
    source.started = true;
}

/// Marks the entity the mixer hears from (its WorldTransform), usually the
/// camera. With several, the first found is used.
struct AudioListener {};

/// One weighted clip variation inside a SoundCue.
struct SoundCueEntry {
    std::shared_ptr<const assets::AudioData> clip;
    f32 weight = 1.0f;
};

/// UE5-style SoundCue: weighted-random clip selection (with optional
/// non-repeating playback) and randomized volume & pitch variation.
class SoundCue {
public:
    std::vector<SoundCueEntry> entries;
    f32 volumeMin = 1.0f;
    f32 volumeMax = 1.0f;
    f32 pitchMin = 1.0f;
    f32 pitchMax = 1.0f;
    Bus bus = Bus::Effects;
    bool spatial = true;
    f32 minDistance = 1.0f;
    f32 maxDistance = 30.0f;
    /// When true and at least 2 weighted entries exist, avoids playing the same
    /// entry twice in a row (UE5 Random without replacement).
    bool avoidRepeat = true;

    void seed(u32 seedValue) { rng_.seed(seedValue); }

    /// Picks a variation, randomizes volume and pitch, and plays it on `mixer`.
    /// Returns the playing VoiceId, or 0 if no playable entries exist.
    VoiceId play(Mixer& mixer, const Vec3& position = Vec3(0.0f), f32 volumeScale = 1.0f);

    /// Index of the most recently selected entry, or -1 if never played.
    [[nodiscard]] i32 lastPlayedIndex() const { return lastIndex_; }

private:
    std::mt19937 rng_{0x50686941u};
    i32 lastIndex_ = -1;
};

/// UE5-style AudioVolume (AAudioVolume): oriented box zone that modulates
/// volume and pitch of spatial AudioSources based on whether the listener and
/// source are inside or outside the zone (e.g. muffling outdoor sounds when
/// entering a building or cave).
struct AudioVolume {
    Vec3 extents{10.0f};
    f32 priority = 0.0f;
    /// Volume multiplier applied to sounds inside this volume when the listener is outside.
    f32 interiorVolume = 1.0f;
    /// Volume multiplier applied to sounds outside this volume when the listener is inside.
    f32 exteriorVolume = 0.35f;
    /// Pitch multiplier applied to sounds inside this volume when the listener is outside.
    f32 interiorPitch = 1.0f;
    /// Pitch multiplier applied to sounds outside this volume when the listener is inside.
    f32 exteriorPitch = 1.0f;
    bool enabled = true;
};

/// Registers AudioListener and AudioVolume with scene files. AudioSource needs
/// its sounds named: see addAudioSourceSerializer.
void addComponentSerializers(scene::ComponentSerializers& serializers);

/// Names for sounds, so scene files can refer to them ("sounds/rain").
using SoundNames = scene::AssetNames<assets::AudioData>;

/// Registers AudioSource with scene files: its sound by name, how it plays
/// (volume, pitch, pan, loop, spatial, distances, bus by name) and
/// autoplay. What is playing is not saved: a loaded source starts from the
/// beginning. A sound with no name in `sounds`, or a name it does not know,
/// fails the load naming it; a source without a sound stays without one.
/// `sounds` must outlive the serializers.
void addAudioSourceSerializer(scene::ComponentSerializers& serializers, const SoundNames& sounds);

/// Connects entities to the mixer, once per frame after world transforms.
/// Holds the mixer: release it before the engine shuts down (see
/// ServiceRegistry::tryGetShared).
class AudioSystem {
public:
    explicit AudioSystem(std::shared_ptr<Mixer> mixer) : mixer_(std::move(mixer)) {}

    /// Places the listener, starts sources due to play, moves and adjusts
    /// the voices of the others, and stops voices whose source is gone
    /// (destroyed entity, removed component, stop()) or that belong to
    /// another world than this one: a scene's sounds stop when another
    /// becomes the one updated.
    void update(ecs::World& world);

    /// Voices this system is keeping track of.
    [[nodiscard]] usize trackedVoices() const { return owners_.size(); }

private:
    struct Owner {
        const ecs::World* world;
        ecs::Entity entity;
    };

    std::shared_ptr<Mixer> mixer_;
    std::unordered_map<VoiceId, Owner> owners_;
};

}  // namespace phi::audio
