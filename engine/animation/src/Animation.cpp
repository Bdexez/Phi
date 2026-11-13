#include <phi/animation/Animation.hpp>

#include <phi/scene/Components.hpp>
#include <phi/scene/Scene.hpp>

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace phi::animation {

namespace {

/// node index -> entity, for the nodes below `root`.
std::vector<ecs::Entity> findTargets(const ecs::World& world, ecs::Entity root) {
    std::vector<ecs::Entity> targets;
    for (const ecs::Entity entity : scene::branch(world, root)) {
        if (const auto* node = world.tryGet<scene::ModelNode>(entity)) {
            if (node->index >= targets.size()) {
                targets.resize(static_cast<usize>(node->index) + 1);
            }
            if (!targets[node->index].valid()) {
                targets[node->index] = entity;  // the nearest copy of a node wins
            }
        }
    }
    return targets;
}

struct NodePoseSample {
    Vec3 position{0.0f};
    Quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    Vec3 scale{1.0f};
    bool hasPosition = false;
    bool hasRotation = false;
    bool hasScale = false;
};

void sampleClip(const assets::ModelAnimation& clip, f32 time,
                std::unordered_map<u32, NodePoseSample>& out) {
    for (const assets::AnimationChannel& channel : clip.channels) {
        NodePoseSample& sample = out[channel.node];
        const Vec4 value = assets::sampleChannel(channel, time);
        switch (channel.property) {
            case assets::AnimatedProperty::Translation:
                sample.position = Vec3(value);
                sample.hasPosition = true;
                break;
            case assets::AnimatedProperty::Rotation:
                sample.rotation = Quat(value.w, value.x, value.y, value.z);
                sample.hasRotation = true;
                break;
            case assets::AnimatedProperty::Scale:
                sample.scale = Vec3(value);
                sample.hasScale = true;
                break;
        }
    }
}

void pose(ecs::World& world, const std::vector<ecs::Entity>& targets,
          const assets::ModelAnimation& clip, f32 time) {
    auto* transforms = world.storage<scene::Transform>();
    if (transforms == nullptr) {
        return;
    }
    for (const assets::AnimationChannel& channel : clip.channels) {
        if (channel.node >= targets.size()) {
            continue;
        }
        const ecs::Entity target = targets[channel.node];
        auto* transform = world.alive(target) ? transforms->tryGet(target.index) : nullptr;
        if (transform == nullptr) {
            continue;
        }
        const Vec4 value = assets::sampleChannel(channel, time);
        switch (channel.property) {
            case assets::AnimatedProperty::Translation: transform->position = Vec3(value); break;
            case assets::AnimatedProperty::Rotation: transform->rotation = Quat(value.w, value.x, value.y, value.z); break;
            case assets::AnimatedProperty::Scale: transform->scale = Vec3(value); break;
        }
    }
}

void poseBlended(ecs::World& world, const std::vector<ecs::Entity>& targets,
                 const assets::ModelAnimation& fromClip, f32 fromTime,
                 const assets::ModelAnimation& toClip, f32 toTime, f32 alpha) {
    auto* transforms = world.storage<scene::Transform>();
    if (transforms == nullptr) {
        return;
    }
    std::unordered_map<u32, NodePoseSample> fromPose;
    std::unordered_map<u32, NodePoseSample> toPose;
    sampleClip(fromClip, fromTime, fromPose);
    sampleClip(toClip, toTime, toPose);

    // Collect every node affected by either clip.
    for (const auto& [nodeIdx, to] : toPose) {
        if (nodeIdx >= targets.size()) {
            continue;
        }
        const ecs::Entity target = targets[nodeIdx];
        auto* transform = world.alive(target) ? transforms->tryGet(target.index) : nullptr;
        if (transform == nullptr) {
            continue;
        }
        const auto fromIt = fromPose.find(nodeIdx);
        const NodePoseSample* from = fromIt != fromPose.end() ? &fromIt->second : nullptr;

        if (to.hasPosition) {
            const Vec3 a = (from != nullptr && from->hasPosition) ? from->position : transform->position;
            transform->position = glm::mix(a, to.position, alpha);
        } else if (from != nullptr && from->hasPosition) {
            transform->position = glm::mix(from->position, transform->position, alpha);
        }
        if (to.hasRotation) {
            const Quat a = (from != nullptr && from->hasRotation) ? from->rotation : transform->rotation;
            transform->rotation = glm::normalize(glm::slerp(a, to.rotation, alpha));
        } else if (from != nullptr && from->hasRotation) {
            transform->rotation = glm::normalize(glm::slerp(from->rotation, transform->rotation, alpha));
        }
        if (to.hasScale) {
            const Vec3 a = (from != nullptr && from->hasScale) ? from->scale : transform->scale;
            transform->scale = glm::mix(a, to.scale, alpha);
        } else if (from != nullptr && from->hasScale) {
            transform->scale = glm::mix(from->scale, transform->scale, alpha);
        }
    }
}

void advanceClipTime(f32& time, f32 duration, f32 dt, f32 speed, bool loop, bool& playing) {
    if (!playing || !std::isfinite(speed) || !std::isfinite(dt)) {
        return;
    }
    time += dt * speed;
    if (loop && duration > 0.0f) {
        time = std::fmod(time, duration);
        if (time < 0.0f) {
            time += duration;
        }
    } else if (time >= duration || time <= 0.0f) {
        time = std::clamp(time, 0.0f, duration);
        playing = speed > 0.0f ? time < duration : time > 0.0f;
    }
}

void collectCrossedNotifies(ecs::Entity entity, const std::vector<AnimNotify>& notifies,
                            f32 prevTime, f32 nextTime, f32 speed, bool wrapped,
                            std::vector<AnimNotifyEvent>& out) {
    if (notifies.empty() || speed == 0.0f) {
        return;
    }
    for (const AnimNotify& notify : notifies) {
        bool crossed = false;
        if (speed > 0.0f) {
            crossed = wrapped ? (notify.time > prevTime || notify.time <= nextTime)
                              : (notify.time > prevTime && notify.time <= nextTime);
        } else {
            crossed = wrapped ? (notify.time < prevTime || notify.time >= nextTime)
                              : (notify.time < prevTime && notify.time >= nextTime);
        }
        if (crossed) {
            out.push_back({entity, notify.name, notify.time});
        }
    }
}

}  // namespace

void AnimationPlayer::crossfadeTo(std::shared_ptr<const assets::ModelAnimation> nextClip,
                                  f32 duration, bool looping, f32 playbackSpeed) {
    if (clip != nullptr && duration > 0.0f) {
        previousClip = std::move(clip);
        previousTime = time;
        previousSpeed = speed;
        previousLoop = loop;
        blendElapsed = 0.0f;
        blendDuration = duration;
    } else {
        previousClip.reset();
        blendElapsed = 0.0f;
        blendDuration = 0.0f;
    }
    clip = std::move(nextClip);
    time = 0.0f;
    speed = playbackSpeed;
    loop = looping;
    playing = true;
}

void AnimParameters::clearTrigger(std::string_view name) {
    if (const auto it = triggers_.find(std::string(name)); it != triggers_.end()) {
        it->second = false;
    }
}

bool AnimParameters::getBool(std::string_view name, bool fallback) const {
    const auto it = bools_.find(std::string(name));
    return it != bools_.end() ? it->second : fallback;
}

f32 AnimParameters::getFloat(std::string_view name, f32 fallback) const {
    const auto it = floats_.find(std::string(name));
    return it != floats_.end() ? it->second : fallback;
}

bool AnimParameters::hasTrigger(std::string_view name) const {
    const auto it = triggers_.find(std::string(name));
    return it != triggers_.end() && it->second;
}

bool AnimParameters::consumeTrigger(std::string_view name) {
    const auto it = triggers_.find(std::string(name));
    if (it != triggers_.end() && it->second) {
        it->second = false;
        return true;
    }
    return false;
}

void AnimationStateMachine::addState(std::string name,
                                     std::shared_ptr<const assets::ModelAnimation> clip, bool loop,
                                     f32 speed, std::vector<AnimNotify> notifies) {
    if (currentState.empty()) {
        currentState = name;
    }
    states.push_back({std::move(name), std::move(clip), speed, loop, std::move(notifies)});
}

void AnimationStateMachine::addTransition(std::string from, std::string to, f32 blendDuration,
                                          std::function<bool(const AnimParameters&)> condition,
                                          std::string consumeTrigger) {
    transitions.push_back({std::move(from), std::move(to), blendDuration, std::move(condition),
                           std::move(consumeTrigger)});
}

const AnimationStateMachine::State* AnimationStateMachine::findState(std::string_view name) const {
    for (const State& state : states) {
        if (state.name == name) {
            return &state;
        }
    }
    return nullptr;
}

void applyAnimation(ecs::World& world, ecs::Entity root, const assets::ModelAnimation& clip, f32 time) {
    pose(world, findTargets(world, root), clip, time);
}

void updateAnimations(ecs::World& world, f32 dt, std::vector<AnimNotifyEvent>* firedNotifies) {
    // 1) Evaluate declarative AnimationStateMachines and drive their AnimationPlayers.
    world.view<AnimationStateMachine>().each([&](ecs::Entity entity, AnimationStateMachine& sm) {
        if (sm.states.empty()) {
            return;
        }
        AnimationPlayer* player = world.tryGet<AnimationPlayer>(entity);
        if (player == nullptr) {
            player = &world.emplace<AnimationPlayer>(entity);
        }
        if (player->clip == nullptr) {
            if (const auto* initial = sm.findState(sm.currentState)) {
                player->crossfadeTo(initial->clip, 0.0f, initial->loop, initial->speed);
                player->notifies = initial->notifies;
            }
        }
        for (const AnimationStateMachine::Transition& tr : sm.transitions) {
            const bool fromMatch = tr.from == "*" || tr.from == sm.currentState;
            if (!fromMatch || tr.to == sm.currentState) {
                continue;
            }
            if (tr.condition && tr.condition(sm.parameters)) {
                if (const auto* next = sm.findState(tr.to)) {
                    if (!tr.consumeTrigger.empty()) {
                        sm.parameters.consumeTrigger(tr.consumeTrigger);
                    }
                    sm.currentState = next->name;
                    player->crossfadeTo(next->clip, tr.blendDuration, next->loop, next->speed);
                    player->notifies = next->notifies;
                    break;
                }
            }
        }
    });

    // 2) Advance all AnimationPlayers, fire notifies, and apply blended or direct poses.
    world.view<AnimationPlayer>().each([&](ecs::Entity entity, AnimationPlayer& player) {
        if (player.clip == nullptr) {
            return;
        }
        const f32 prevTime = player.time;
        const bool wasPlaying = player.playing;
        const f32 duration = player.clip->duration;
        const f32 rawNext = prevTime + dt * player.speed;
        const bool wrapped = wasPlaying && player.loop && duration > 0.0f &&
                             (rawNext >= duration || rawNext < 0.0f);
        advanceClipTime(player.time, duration, dt, player.speed, player.loop, player.playing);

        if (firedNotifies != nullptr && wasPlaying && dt > 0.0f) {
            collectCrossedNotifies(entity, player.notifies, prevTime, player.time, player.speed,
                                   wrapped, *firedNotifies);
        }

        // Advance outgoing crossfade clip if active.
        if (player.previousClip != nullptr) {
            bool prevPlaying = true;
            advanceClipTime(player.previousTime, player.previousClip->duration, dt,
                            player.previousSpeed, player.previousLoop, prevPlaying);
            player.blendElapsed += std::max(dt, 0.0f);
            if (player.blendDuration <= 0.0f || player.blendElapsed >= player.blendDuration) {
                player.previousClip.reset();
                player.blendElapsed = 0.0f;
                player.blendDuration = 0.0f;
            }
        }

        // Targets are found once, and again when one disappears.
        const bool stale = player.targets.empty() ||
                           std::any_of(player.targets.begin(), player.targets.end(),
                                       [&](ecs::Entity target) { return target.valid() && !world.alive(target); });
        if (stale) {
            player.targets = findTargets(world, entity);
        }

        if (player.isBlending()) {
            const f32 alpha = std::clamp(player.blendElapsed / player.blendDuration, 0.0f, 1.0f);
            poseBlended(world, player.targets, *player.previousClip, player.previousTime,
                        *player.clip, player.time, alpha);
        } else {
            pose(world, player.targets, *player.clip, player.time);
        }
    });
}

void addComponentSerializers(scene::ComponentSerializers& serializers, const ClipNames& clips) {
    serializers.add<AnimationPlayer>(
        "AnimationPlayer",
        [&clips](const AnimationPlayer& player, scene::Fields& out, const scene::EntityRefs&) {
            const std::string_view name = clips.nameOf(player.clip.get());
            out["clip"] = std::string(name);
            if (player.clip != nullptr && name.empty()) {
                out["unnamed"] = scene::formatField(true);
            }
            out["time"] = scene::formatField(player.time);
            out["speed"] = scene::formatField(player.speed);
            out["loop"] = scene::formatField(player.loop);
            out["playing"] = scene::formatField(player.playing);
        },
        [&clips](AnimationPlayer& player, const scene::Fields& in, const scene::EntityRefs&) -> Result<> {
            std::string name;
            bool unnamed = false;
            for (auto parsed : {scene::parseField(in, "clip", name), scene::parseField(in, "unnamed", unnamed),
                                scene::parseField(in, "time", player.time),
                                scene::parseField(in, "speed", player.speed),
                                scene::parseField(in, "loop", player.loop),
                                scene::parseField(in, "playing", player.playing)}) {
                if (!parsed) {
                    return parsed;
                }
            }
            if (unnamed) {
                return fail("an animation player was saved with a clip that had no name (name it with "
                            "animation::ClipNames)");
            }
            if (!name.empty()) {
                player.clip = clips.find(name);
                if (player.clip == nullptr) {
                    return fail("unknown animation clip '{}' (name it with animation::ClipNames)", name);
                }
            }
            return {};
        });
}

}  // namespace phi::animation
