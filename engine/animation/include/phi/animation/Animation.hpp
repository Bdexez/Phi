#pragma once

#include <phi/assets/Gltf.hpp>
#include <phi/ecs/World.hpp>
#include <phi/scene/AssetNames.hpp>
#include <phi/scene/Serialization.hpp>

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace phi::animation {

/// Named event placed at a timestamp along an animation clip (UE5 AnimNotify).
struct AnimNotify {
    f32 time = 0.0f;
    std::string name;
};

/// Fired when an AnimationPlayer crosses an AnimNotify timestamp during updateAnimations().
struct AnimNotifyEvent {
    ecs::Entity entity;
    std::string name;
    f32 time = 0.0f;
};

/// Plays a model's animation on the entities instantiated from it, with support
/// for smooth pose crossfading between clips and timed AnimNotify events.
struct AnimationPlayer {
    std::shared_ptr<const assets::ModelAnimation> clip;
    f32 time = 0.0f;   ///< Seconds into the clip.
    f32 speed = 1.0f;  ///< 2 plays twice as fast; negative plays backward.
    bool loop = true;
    bool playing = true;  ///< Cleared when a clip that does not loop ends.
    std::vector<AnimNotify> notifies;

    // Crossfade state: outgoing clip blended smoothly into `clip`.
    std::shared_ptr<const assets::ModelAnimation> previousClip;
    f32 previousTime = 0.0f;
    f32 previousSpeed = 1.0f;
    bool previousLoop = true;
    f32 blendElapsed = 0.0f;
    f32 blendDuration = 0.0f;

    // Runtime, kept by updateAnimations: node index -> entity.
    std::vector<ecs::Entity> targets;

    AnimationPlayer() = default;
    AnimationPlayer(std::shared_ptr<const assets::ModelAnimation> animation, bool looping = true)
        : clip(std::move(animation)), loop(looping) {}

    // A copy finds its own nodes again.
    AnimationPlayer(const AnimationPlayer& other)
        : clip(other.clip),
          time(other.time),
          speed(other.speed),
          loop(other.loop),
          playing(other.playing),
          notifies(other.notifies),
          previousClip(other.previousClip),
          previousTime(other.previousTime),
          previousSpeed(other.previousSpeed),
          previousLoop(other.previousLoop),
          blendElapsed(other.blendElapsed),
          blendDuration(other.blendDuration) {}

    AnimationPlayer& operator=(const AnimationPlayer& other) {
        if (this != &other) {
            clip = other.clip;
            time = other.time;
            speed = other.speed;
            loop = other.loop;
            playing = other.playing;
            notifies = other.notifies;
            previousClip = other.previousClip;
            previousTime = other.previousTime;
            previousSpeed = other.previousSpeed;
            previousLoop = other.previousLoop;
            blendElapsed = other.blendElapsed;
            blendDuration = other.blendDuration;
            targets.clear();
        }
        return *this;
    }
    AnimationPlayer(AnimationPlayer&&) noexcept = default;
    AnimationPlayer& operator=(AnimationPlayer&&) noexcept = default;
    ~AnimationPlayer() = default;

    /// Smoothly blends from the current clip into `nextClip` over `duration` seconds.
    /// If `duration <= 0` or no current clip is set, switches immediately.
    void crossfadeTo(std::shared_ptr<const assets::ModelAnimation> nextClip, f32 duration,
                     bool looping = true, f32 playbackSpeed = 1.0f);

    [[nodiscard]] bool isBlending() const {
        return previousClip != nullptr && blendDuration > 0.0f && blendElapsed < blendDuration;
    }
};

/// Parameter table driving AnimationStateMachine transition conditions.
class AnimParameters {
public:
    void setBool(std::string name, bool value) { bools_[std::move(name)] = value; }
    void setFloat(std::string name, f32 value) { floats_[std::move(name)] = value; }
    void setTrigger(std::string name) { triggers_[std::move(name)] = true; }
    void clearTrigger(std::string_view name);

    [[nodiscard]] bool getBool(std::string_view name, bool fallback = false) const;
    [[nodiscard]] f32 getFloat(std::string_view name, f32 fallback = 0.0f) const;
    [[nodiscard]] bool hasTrigger(std::string_view name) const;
    /// Consumes and clears a trigger if set.
    bool consumeTrigger(std::string_view name);

private:
    std::unordered_map<std::string, bool> bools_;
    std::unordered_map<std::string, f32> floats_;
    std::unordered_map<std::string, bool> triggers_;
};

/// Declarative animation state machine (UE5 AnimGraph State Machine).
/// Attach alongside an AnimationPlayer (or alone — updateAnimations creates one).
struct AnimationStateMachine {
    struct State {
        std::string name;
        std::shared_ptr<const assets::ModelAnimation> clip;
        f32 speed = 1.0f;
        bool loop = true;
        std::vector<AnimNotify> notifies;
    };

    struct Transition {
        std::string from;  ///< Source state name, or "*" for any state.
        std::string to;    ///< Destination state name.
        f32 blendDuration = 0.2f;
        std::function<bool(const AnimParameters&)> condition;
        /// Optional trigger name automatically consumed when this transition fires.
        std::string consumeTrigger;
    };

    std::vector<State> states;
    std::vector<Transition> transitions;
    AnimParameters parameters;
    std::string currentState;

    void addState(std::string name, std::shared_ptr<const assets::ModelAnimation> clip,
                  bool loop = true, f32 speed = 1.0f, std::vector<AnimNotify> notifies = {});
    void addTransition(std::string from, std::string to, f32 blendDuration,
                       std::function<bool(const AnimParameters&)> condition,
                       std::string consumeTrigger = {});
    [[nodiscard]] const State* findState(std::string_view name) const;
};

/// Evaluates AnimationStateMachines, advances every playing AnimationPlayer by
/// `dt` seconds (including crossfades), writes blended poses into node Transforms,
/// and optionally appends crossed AnimNotify events into `firedNotifies`.
void updateAnimations(ecs::World& world, f32 dt, std::vector<AnimNotifyEvent>* firedNotifies = nullptr);

/// The pose of `clip` at `time` on the nodes below `root`, without a
/// player (for tools, or to set a starting pose).
void applyAnimation(ecs::World& world, ecs::Entity root, const assets::ModelAnimation& clip, f32 time);

/// Names for animation clips, so scene files can refer to them ("lamp/sway").
using ClipNames = scene::AssetNames<assets::ModelAnimation>;

/// Registers AnimationPlayer with scene files.
void addComponentSerializers(scene::ComponentSerializers& serializers, const ClipNames& clips);

}  // namespace phi::animation
