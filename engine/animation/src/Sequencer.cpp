#include <phi/animation/Sequencer.hpp>

#include <phi/ecs/World.hpp>
#include <phi/scene/Components.hpp>

#include <algorithm>
#include <cmath>

namespace phi::animation {

namespace {

f32 easeFactor(f32 u, KeyInterp interp) {
    u = std::clamp(u, 0.0f, 1.0f);
    switch (interp) {
        case KeyInterp::Step:
            return 0.0f;
        case KeyInterp::Linear:
            return u;
        case KeyInterp::SmoothStep:
            return u * u * (3.0f - 2.0f * u);
    }
    return u;
}

void sampleTransformTrack(const TransformTrack& track, f32 time, scene::Transform& out) {
    if (track.keys.empty()) {
        return;
    }
    if (track.keys.size() == 1 || time <= track.keys.front().time) {
        out.position = track.keys.front().position;
        out.rotation = track.keys.front().rotation;
        out.scale = track.keys.front().scale;
        return;
    }
    if (time >= track.keys.back().time) {
        out.position = track.keys.back().position;
        out.rotation = track.keys.back().rotation;
        out.scale = track.keys.back().scale;
        return;
    }

    const auto it = std::upper_bound(track.keys.begin(), track.keys.end(), time,
                                     [](f32 t, const TransformKey& k) { return t < k.time; });
    const TransformKey& b = *it;
    const TransformKey& a = *(it - 1);
    const f32 span = b.time - a.time;
    const f32 rawU = span > 1e-6f ? (time - a.time) / span : 0.0f;
    const f32 alpha = easeFactor(rawU, a.interp);

    out.position = glm::mix(a.position, b.position, alpha);
    out.rotation = glm::normalize(glm::slerp(a.rotation, b.rotation, alpha));
    out.scale = glm::mix(a.scale, b.scale, alpha);
}

f32 sampleFloatTrack(const FloatTrack& track, f32 time) {
    if (track.keys.empty()) {
        return 0.0f;
    }
    if (track.keys.size() == 1 || time <= track.keys.front().time) {
        return track.keys.front().value;
    }
    if (time >= track.keys.back().time) {
        return track.keys.back().value;
    }
    const auto it = std::upper_bound(track.keys.begin(), track.keys.end(), time,
                                     [](f32 t, const FloatKey& k) { return t < k.time; });
    const FloatKey& b = *it;
    const FloatKey& a = *(it - 1);
    const f32 span = b.time - a.time;
    const f32 rawU = span > 1e-6f ? (time - a.time) / span : 0.0f;
    const f32 alpha = easeFactor(rawU, a.interp);
    return a.value + (b.value - a.value) * alpha;
}

void fireEventsInRange(const std::vector<EventKey>& events, f32 startExclusive, f32 endInclusive,
                       bool includeStart) {
    for (const EventKey& ev : events) {
        const bool afterStart = includeStart ? (ev.time >= startExclusive) : (ev.time > startExclusive);
        if (afterStart && ev.time <= endInclusive && ev.callback) {
            ev.callback();
        }
    }
}

}  // namespace

void LevelSequence::finalize() {
    f32 maxT = duration;
    for (auto& track : transformTracks) {
        std::sort(track.keys.begin(), track.keys.end(),
                  [](const TransformKey& a, const TransformKey& b) { return a.time < b.time; });
        if (!track.keys.empty()) {
            maxT = std::max(maxT, track.keys.back().time);
        }
    }
    for (auto& track : floatTracks) {
        std::sort(track.keys.begin(), track.keys.end(),
                  [](const FloatKey& a, const FloatKey& b) { return a.time < b.time; });
        if (!track.keys.empty()) {
            maxT = std::max(maxT, track.keys.back().time);
        }
    }
    std::sort(events.begin(), events.end(),
              [](const EventKey& a, const EventKey& b) { return a.time < b.time; });
    if (!events.empty()) {
        maxT = std::max(maxT, events.back().time);
    }
    duration = std::max(maxT, 0.0f);
}

void SequencePlayer::seek(f32 seconds) {
    if (sequence && sequence->duration > 0.0f) {
        time = std::clamp(seconds, 0.0f, sequence->duration);
    } else {
        time = std::max(seconds, 0.0f);
    }
}

void updateSequences(ecs::World& world, f32 dt) {
    world.view<SequencePlayer>().each([&](ecs::Entity, SequencePlayer& player) {
        if (!player.sequence) {
            return;
        }
        const LevelSequence& seq = *player.sequence;
        const f32 prevTime = player.time;

        if (player.playing && dt > 0.0f && player.playbackRate != 0.0f) {
            const f32 nextTime = prevTime + dt * player.playbackRate;
            if (seq.duration > 0.0f) {
                if (player.loop) {
                    if (player.playbackRate > 0.0f && nextTime > seq.duration) {
                        fireEventsInRange(seq.events, prevTime, seq.duration, prevTime == 0.0f);
                        const f32 wrapped = std::fmod(nextTime, seq.duration);
                        fireEventsInRange(seq.events, 0.0f, wrapped, true);
                        player.time = wrapped;
                    } else {
                        player.time = std::fmod(nextTime, seq.duration);
                        if (player.time < 0.0f) {
                            player.time += seq.duration;
                        }
                        if (player.playbackRate > 0.0f) {
                            fireEventsInRange(seq.events, prevTime, player.time, prevTime == 0.0f);
                        }
                    }
                } else {
                    const f32 clamped = std::clamp(nextTime, 0.0f, seq.duration);
                    if (player.playbackRate > 0.0f) {
                        fireEventsInRange(seq.events, prevTime, clamped, prevTime == 0.0f);
                    }
                    player.time = clamped;
                    if (player.playbackRate > 0.0f && player.time >= seq.duration) {
                        player.playing = false;
                    } else if (player.playbackRate < 0.0f && player.time <= 0.0f) {
                        player.playing = false;
                    }
                }
            } else {
                player.time = std::max(nextTime, 0.0f);
            }
        }

        for (const TransformTrack& track : seq.transformTracks) {
            if (track.target.valid() && world.alive(track.target)) {
                if (auto* t = world.tryGet<scene::Transform>(track.target)) {
                    sampleTransformTrack(track, player.time, *t);
                }
            }
        }
        for (const FloatTrack& track : seq.floatTracks) {
            if (track.apply) {
                track.apply(sampleFloatTrack(track, player.time));
            }
        }
    });
}

}  // namespace phi::animation
