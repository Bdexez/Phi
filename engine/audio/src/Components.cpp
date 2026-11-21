#include <phi/audio/Components.hpp>

#include <phi/scene/Components.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

namespace phi::audio {

namespace {

/// Where an entity is: its world transform if computed, else its local one.
Vec3 positionOf(const ecs::World& world, ecs::Entity entity) {
    if (const auto* placed = world.tryGet<scene::WorldTransform>(entity)) {
        return Vec3(placed->matrix[3]);
    }
    if (const auto* local = world.tryGet<scene::Transform>(entity)) {
        return local->position;
    }
    return Vec3(0.0f);
}

bool pointInVolume(const Vec3& point, const AudioVolume& volume, const scene::WorldTransform* transform) {
    Vec3 local = point;
    if (transform != nullptr) {
        local = Vec3(glm::inverse(transform->matrix) * Vec4(point, 1.0f));
    }
    const Vec3 ext = glm::max(volume.extents, Vec3(0.0f));
    return std::abs(local.x) <= ext.x && std::abs(local.y) <= ext.y && std::abs(local.z) <= ext.z;
}

}  // namespace

VoiceId SoundCue::play(Mixer& mixer, const Vec3& position, f32 volumeScale) {
    std::vector<usize> candidates;
    candidates.reserve(entries.size());
    f32 totalWeight = 0.0f;
    for (usize i = 0; i < entries.size(); ++i) {
        if (entries[i].clip != nullptr && entries[i].weight > 0.0f && std::isfinite(entries[i].weight)) {
            candidates.push_back(i);
            totalWeight += entries[i].weight;
        }
    }
    if (candidates.empty() || totalWeight <= 0.0f) {
        return 0;
    }

    if (avoidRepeat && candidates.size() > 1 && lastIndex_ >= 0) {
        f32 filteredWeight = 0.0f;
        std::vector<usize> filtered;
        filtered.reserve(candidates.size());
        for (const usize idx : candidates) {
            if (static_cast<i32>(idx) != lastIndex_) {
                filtered.push_back(idx);
                filteredWeight += entries[idx].weight;
            }
        }
        if (!filtered.empty() && filteredWeight > 0.0f) {
            candidates = std::move(filtered);
            totalWeight = filteredWeight;
        }
    }

    std::uniform_real_distribution<f32> pickDist(0.0f, totalWeight);
    f32 roll = pickDist(rng_);
    usize chosen = candidates.back();
    for (const usize idx : candidates) {
        roll -= entries[idx].weight;
        if (roll <= 0.0f) {
            chosen = idx;
            break;
        }
    }
    lastIndex_ = static_cast<i32>(chosen);

    const f32 vLo = std::max(std::min(volumeMin, volumeMax), 0.0f);
    const f32 vHi = std::max(std::max(volumeMin, volumeMax), 0.0f);
    const f32 pLo = std::max(std::min(pitchMin, pitchMax), 0.05f);
    const f32 pHi = std::max(std::max(pitchMin, pitchMax), 0.05f);
    const f32 vol = vHi > vLo ? std::uniform_real_distribution<f32>(vLo, vHi)(rng_) : vLo;
    const f32 pit = pHi > pLo ? std::uniform_real_distribution<f32>(pLo, pHi)(rng_) : pLo;

    PlayParams params;
    params.volume = vol * std::max(volumeScale, 0.0f);
    params.pitch = pit;
    params.bus = bus;
    params.spatial = spatial;
    params.position = position;
    params.minDistance = minDistance;
    params.maxDistance = maxDistance;
    return mixer.play(entries[chosen].clip, params);
}

void addComponentSerializers(scene::ComponentSerializers& serializers) {
    serializers.add<AudioListener>(
        "AudioListener", [](const AudioListener&, scene::Fields&, const scene::EntityRefs&) {},
        [](AudioListener&, const scene::Fields&, const scene::EntityRefs&) -> Result<> { return {}; });
    serializers.add<AudioVolume>(
        "AudioVolume",
        [](const AudioVolume& vol, scene::Fields& out, const scene::EntityRefs&) {
            using scene::formatField;
            out["extents"] = formatField(vol.extents);
            out["priority"] = formatField(vol.priority);
            out["interior_volume"] = formatField(vol.interiorVolume);
            out["exterior_volume"] = formatField(vol.exteriorVolume);
            out["interior_pitch"] = formatField(vol.interiorPitch);
            out["exterior_pitch"] = formatField(vol.exteriorPitch);
            out["enabled"] = formatField(vol.enabled);
        },
        [](AudioVolume& vol, const scene::Fields& in, const scene::EntityRefs&) -> Result<> {
            using scene::parseField;
            for (auto parsed : {parseField(in, "extents", vol.extents),
                                parseField(in, "priority", vol.priority),
                                parseField(in, "interior_volume", vol.interiorVolume),
                                parseField(in, "exterior_volume", vol.exteriorVolume),
                                parseField(in, "interior_pitch", vol.interiorPitch),
                                parseField(in, "exterior_pitch", vol.exteriorPitch),
                                parseField(in, "enabled", vol.enabled)}) {
                if (!parsed) {
                    return parsed;
                }
            }
            return {};
        });
}

void addAudioSourceSerializer(scene::ComponentSerializers& serializers, const SoundNames& sounds) {
    // Saving cannot fail: a sound without a name is written as an empty
    // name with `unnamed` set, which loading refuses.
    serializers.add<AudioSource>(
        "AudioSource",
        [&sounds](const AudioSource& source, scene::Fields& out, const scene::EntityRefs&) {
            using scene::formatField;
            const std::string_view name = sounds.nameOf(source.clip.get());
            out["sound"] = std::string(name);
            if (source.clip != nullptr && name.empty()) {
                out["unnamed"] = formatField(true);
            }
            const PlayParams& params = source.params;
            out["volume"] = formatField(params.volume);
            out["pitch"] = formatField(params.pitch);
            out["pan"] = formatField(params.pan);
            out["loop"] = formatField(params.loop);
            out["spatial"] = formatField(params.spatial);
            out["min_distance"] = formatField(params.minDistance);
            out["max_distance"] = formatField(params.maxDistance);
            out["bus"] = std::string(busName(params.bus));
            out["autoplay"] = formatField(source.autoplay);
        },
        [&sounds](AudioSource& source, const scene::Fields& in, const scene::EntityRefs&) -> Result<> {
            using scene::parseField;
            std::string name;
            std::string bus = std::string(busName(source.params.bus));
            bool unnamed = false;
            PlayParams& params = source.params;
            for (auto parsed : {parseField(in, "sound", name), parseField(in, "unnamed", unnamed),
                                parseField(in, "volume", params.volume), parseField(in, "pitch", params.pitch),
                                parseField(in, "pan", params.pan), parseField(in, "loop", params.loop),
                                parseField(in, "spatial", params.spatial),
                                parseField(in, "min_distance", params.minDistance),
                                parseField(in, "max_distance", params.maxDistance), parseField(in, "bus", bus),
                                parseField(in, "autoplay", source.autoplay)}) {
                if (!parsed) {
                    return parsed;
                }
            }
            if (const auto known = busNamed(bus)) {
                params.bus = *known;
            } else {
                return fail("unknown bus '{}' (effects, music, voice or ambience)", bus);
            }
            if (unnamed) {
                return fail("an audio source was saved with a sound that had no name (name it with "
                            "audio::SoundNames)");
            }
            if (!name.empty()) {
                source.clip = sounds.find(name);
                if (source.clip == nullptr) {
                    return fail("unknown sound '{}' (name it with audio::SoundNames)", name);
                }
            }
            return {};
        });
}

void AudioSystem::update(ecs::World& world) {
    // The ears.
    bool heard = false;
    Vec3 listenerPos(0.0f);
    world.view<const AudioListener>().each([&](ecs::Entity entity, const AudioListener&) {
        if (heard) {
            return;
        }
        heard = true;
        listenerPos = positionOf(world, entity);
        Quat facing(1.0f, 0.0f, 0.0f, 0.0f);
        if (const auto* placed = world.tryGet<scene::WorldTransform>(entity)) {
            const Mat3 axes(placed->matrix);
            facing = glm::quat_cast(Mat3(glm::normalize(axes[0]), glm::normalize(axes[1]), glm::normalize(axes[2])));
        } else if (const auto* local = world.tryGet<scene::Transform>(entity)) {
            facing = local->rotation;
        }
        mixer_->setListener(listenerPos, facing);
    });

    // Gather active AudioVolumes (sorted descending by priority).
    struct VolumeEntry {
        const AudioVolume* volume = nullptr;
        const scene::WorldTransform* transform = nullptr;
        u32 entityIndex = 0;
    };
    std::vector<VolumeEntry> volumes;
    world.view<const AudioVolume>().each([&](ecs::Entity entity, const AudioVolume& vol) {
        if (vol.enabled) {
            volumes.push_back({&vol, world.tryGet<scene::WorldTransform>(entity), entity.index});
        }
    });
    std::sort(volumes.begin(), volumes.end(), [](const VolumeEntry& a, const VolumeEntry& b) {
        if (a.volume->priority != b.volume->priority) {
            return a.volume->priority > b.volume->priority;
        }
        return a.entityIndex < b.entityIndex;
    });

    const auto enclosingVolume = [&](const Vec3& pos) -> const VolumeEntry* {
        for (const VolumeEntry& entry : volumes) {
            if (pointInVolume(pos, *entry.volume, entry.transform)) {
                return &entry;
            }
        }
        return nullptr;
    };
    const VolumeEntry* listenerVolume = heard ? enclosingVolume(listenerPos) : nullptr;

    // Voices whose source went away.
    std::erase_if(owners_, [&](const auto& entry) {
        const auto& [voice, owner] = entry;
        const AudioSource* source = owner.world == &world ? world.tryGet<AudioSource>(owner.entity) : nullptr;
        if (source != nullptr && source->voice == voice) {
            return false;
        }
        mixer_->stop(voice);
        return true;
    });

    // Sources.
    world.view<AudioSource>().each([&](ecs::Entity entity, AudioSource& source) {
        PlayParams params = source.params;
        params.position = positionOf(world, entity);
        if (params.spatial && !volumes.empty()) {
            const VolumeEntry* sourceVolume = enclosingVolume(params.position);
            if (listenerVolume != sourceVolume) {
                if (listenerVolume != nullptr) {
                    params.volume *= std::max(listenerVolume->volume->exteriorVolume, 0.0f);
                    params.pitch *= std::max(listenerVolume->volume->exteriorPitch, 0.05f);
                } else if (sourceVolume != nullptr) {
                    params.volume *= std::max(sourceVolume->volume->interiorVolume, 0.0f);
                    params.pitch *= std::max(sourceVolume->volume->interiorPitch, 0.05f);
                }
            }
        }
        if (!source.started && source.autoplay) {
            source.started = true;
            source.voice = mixer_->play(source.clip, params);
            if (source.voice != 0) {
                owners_[source.voice] = {&world, entity};
            }
            return;
        }
        if (source.voice != 0) {
            if (mixer_->playing(source.voice)) {
                mixer_->update(source.voice, params);
            } else {
                owners_.erase(source.voice);
                source.voice = 0;  // finished
            }
        }
    });
}

}  // namespace phi::audio
