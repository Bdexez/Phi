#pragma once

#include <phi/core/Math.hpp>
#include <phi/core/Types.hpp>
#include <phi/ecs/Entity.hpp>

#include <functional>
#include <vector>

namespace phi::ecs {
class World;
}

namespace phi::ai {

enum class SenseType : u8 {
    Sight,
    Hearing,
};

/// A perceived stimulus tracked in an AI agent's memory (UE5 FAIStimulus).
struct Stimulus {
    ecs::Entity source{};
    SenseType sense = SenseType::Sight;
    Vec3 location{0.0f};
    f32 strength = 1.0f;
    f32 age = 0.0f;     ///< Seconds since last sensed.
    bool active = false; ///< True while continuously sensed.
};

/// Marks an entity as detectable by AI Sight senses (UE5 UAIPerceptionStimuliSourceComponent).
struct PerceptionTarget {
    u32 teamId = 0;
    Vec3 targetOffset{0.0f, 1.0f, 0.0f};
    bool detectable = true;
};

/// Transient acoustic event broadcast to nearby hearing agents.
struct NoiseEvent {
    ecs::Entity instigator{};
    Vec3 location{0.0f};
    f32 maxRange = 15.0f;
    f32 loudness = 1.0f;
    u32 teamId = 0;
};

/// Optional line-of-sight occlusion predicate. Return true when `from` has an
/// unobstructed view of `to`.
using LineOfSightFn =
    std::function<bool(const Vec3& from, const Vec3& to, ecs::Entity observer, ecs::Entity target)>;

/// ECS component giving an AI agent Sight & Hearing senses with memory decay
/// (UE5 UAIPerceptionComponent).
struct PerceptionComponent {
    u32 teamId = 1;
    bool detectEnemies = true;
    bool detectFriendlies = false;

    // Sight sense (with hysteresis: sightRadius to acquire, loseSightRadius to maintain).
    bool enableSight = true;
    f32 sightRadius = 15.0f;
    f32 loseSightRadius = 18.0f;
    f32 halfFovRadians = 1.0471975f;  ///< 60 degrees half-angle (120 degree cone).
    Vec3 eyeOffset{0.0f, 1.5f, 0.0f};

    // Hearing sense.
    bool enableHearing = true;
    f32 hearingRadius = 20.0f;

    // Stimulus memory retention.
    f32 maxStimulusAge = 5.0f;

    std::vector<Stimulus> stimuli;

    [[nodiscard]] const Stimulus* findStimulus(ecs::Entity source, SenseType sense) const;
    [[nodiscard]] const Stimulus* mostRecentStimulus() const;
    [[nodiscard]] bool canSee(ecs::Entity source) const;
    [[nodiscard]] bool hasActiveStimulus() const;
};

/// Delivers an acoustic noise event to all listening PerceptionComponents in range.
void reportNoiseEvent(ecs::World& world, const NoiseEvent& event);

/// Updates Sight senses and ages/forgets stimuli across all PerceptionComponents in `world`.
void updatePerception(ecs::World& world, f32 dt, const LineOfSightFn& losCheck = {});

}  // namespace phi::ai
