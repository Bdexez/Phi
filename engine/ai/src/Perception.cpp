#include <phi/ai/Perception.hpp>

#include <phi/ecs/World.hpp>
#include <phi/scene/Components.hpp>

#include <algorithm>
#include <cmath>

namespace phi::ai {

namespace {

Vec3 entityPosition(const ecs::World& world, ecs::Entity e) {
    if (const auto* wt = world.tryGet<scene::WorldTransform>(e)) {
        return Vec3(wt->matrix[3]);
    }
    if (const auto* t = world.tryGet<scene::Transform>(e)) {
        return t->position;
    }
    return Vec3(0.0f);
}

Vec3 entityForward(const ecs::World& world, ecs::Entity e) {
    if (const auto* wt = world.tryGet<scene::WorldTransform>(e)) {
        const Vec3 fwd = -Vec3(wt->matrix[2]);
        const f32 len = glm::length(fwd);
        return len > 1e-5f ? (fwd / len) : Vec3(0.0f, 0.0f, -1.0f);
    }
    if (const auto* t = world.tryGet<scene::Transform>(e)) {
        return glm::normalize(t->rotation * Vec3(0.0f, 0.0f, -1.0f));
    }
    return Vec3(0.0f, 0.0f, -1.0f);
}

bool shouldDetectTeam(const PerceptionComponent& p, u32 otherTeam) {
    const bool sameTeam = (otherTeam == p.teamId);
    return sameTeam ? p.detectFriendlies : p.detectEnemies;
}

Stimulus& upsertStimulus(PerceptionComponent& p, ecs::Entity source, SenseType sense) {
    for (Stimulus& s : p.stimuli) {
        if (s.source == source && s.sense == sense) {
            return s;
        }
    }
    Stimulus created;
    created.source = source;
    created.sense = sense;
    p.stimuli.push_back(created);
    return p.stimuli.back();
}

}  // namespace

const Stimulus* PerceptionComponent::findStimulus(ecs::Entity source, SenseType sense) const {
    for (const Stimulus& s : stimuli) {
        if (s.source == source && s.sense == sense) {
            return &s;
        }
    }
    return nullptr;
}

const Stimulus* PerceptionComponent::mostRecentStimulus() const {
    const Stimulus* best = nullptr;
    for (const Stimulus& s : stimuli) {
        if (best == nullptr || s.age < best->age) {
            best = &s;
        }
    }
    return best;
}

bool PerceptionComponent::canSee(ecs::Entity source) const {
    const Stimulus* s = findStimulus(source, SenseType::Sight);
    return s != nullptr && s->active;
}

bool PerceptionComponent::hasActiveStimulus() const {
    for (const Stimulus& s : stimuli) {
        if (s.active) {
            return true;
        }
    }
    return false;
}

void reportNoiseEvent(ecs::World& world, const NoiseEvent& event) {
    const f32 effectiveEventRange = std::max(event.maxRange, 0.0f) * std::max(event.loudness, 0.0f);
    if (effectiveEventRange <= 0.0f) {
        return;
    }

    world.view<PerceptionComponent>().each([&](ecs::Entity observer, PerceptionComponent& p) {
        if (!p.enableHearing || observer == event.instigator) {
            return;
        }
        if (!shouldDetectTeam(p, event.teamId)) {
            return;
        }
        const Vec3 earPos = entityPosition(world, observer) + p.eyeOffset;
        const f32 dist = glm::length(event.location - earPos);
        const f32 maxHear = std::min(p.hearingRadius, effectiveEventRange);
        if (dist > maxHear) {
            return;
        }
        Stimulus& s = upsertStimulus(p, event.instigator, SenseType::Hearing);
        s.location = event.location;
        s.strength = maxHear > 1e-5f ? std::clamp(1.0f - dist / maxHear, 0.0f, 1.0f) : 1.0f;
        s.age = 0.0f;
        s.active = true;
    });
}

void updatePerception(ecs::World& world, f32 dt, const LineOfSightFn& losCheck) {
    struct TargetInfo {
        ecs::Entity entity;
        Vec3 pos;
        u32 teamId = 0;
    };
    std::vector<TargetInfo> targets;
    world.view<const PerceptionTarget>().each([&](ecs::Entity e, const PerceptionTarget& t) {
        if (t.detectable) {
            targets.push_back({e, entityPosition(world, e) + t.targetOffset, t.teamId});
        }
    });

    world.view<PerceptionComponent>().each([&](ecs::Entity observer, PerceptionComponent& p) {
        // Age existing stimuli and mark transient hearing stimuli inactive after the frame they arrive.
        for (Stimulus& s : p.stimuli) {
            if (dt > 0.0f) {
                s.age += dt;
            }
            if (s.sense == SenseType::Hearing && s.age > 0.0f) {
                s.active = false;
            }
        }

        if (p.enableSight) {
            const Vec3 eyePos = entityPosition(world, observer) + p.eyeOffset;
            const Vec3 fwd = entityForward(world, observer);
            const f32 cosHalfFov = std::cos(std::clamp(p.halfFovRadians, 0.0f, 3.14159265f));

            // Track which sight stimuli were refreshed this frame.
            for (Stimulus& s : p.stimuli) {
                if (s.sense == SenseType::Sight) {
                    s.active = false;
                }
            }

            for (const TargetInfo& tgt : targets) {
                if (tgt.entity == observer || !shouldDetectTeam(p, tgt.teamId)) {
                    continue;
                }
                const Stimulus* existing = p.findStimulus(tgt.entity, SenseType::Sight);
                const bool wasSeen = (existing != nullptr && existing->age <= std::max(dt, 0.0f) + 1e-4f);
                const f32 maxRange = wasSeen ? std::max(p.loseSightRadius, p.sightRadius) : p.sightRadius;

                const Vec3 toTarget = tgt.pos - eyePos;
                const f32 dist = glm::length(toTarget);
                if (dist > maxRange) {
                    continue;
                }
                if (dist > 1e-5f) {
                    const Vec3 dir = toTarget / dist;
                    if (glm::dot(fwd, dir) < cosHalfFov) {
                        continue;
                    }
                }
                if (losCheck && !losCheck(eyePos, tgt.pos, observer, tgt.entity)) {
                    continue;
                }

                Stimulus& s = upsertStimulus(p, tgt.entity, SenseType::Sight);
                s.location = tgt.pos;
                s.strength = maxRange > 1e-5f ? std::clamp(1.0f - dist / maxRange, 0.0f, 1.0f) : 1.0f;
                s.age = 0.0f;
                s.active = true;
            }
        }

        // Forget stimuli older than maxStimulusAge (or destroyed sources).
        std::erase_if(p.stimuli, [&](const Stimulus& s) {
            if (s.source.valid() && !world.alive(s.source)) {
                return true;
            }
            return !s.active && s.age > p.maxStimulusAge;
        });
    });
}

}  // namespace phi::ai
