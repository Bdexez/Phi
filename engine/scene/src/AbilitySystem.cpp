#include <phi/scene/AbilitySystem.hpp>

#include <phi/ecs/World.hpp>

#include <algorithm>
#include <cmath>

namespace phi::scene {

namespace {

f32 clampAttr(const Attribute& attr, f32 v) {
    return std::clamp(v, attr.minValue, attr.maxValue);
}

}  // namespace

void AttributeSet::define(std::string name, f32 base, f32 minValue, f32 maxValue) {
    if (minValue > maxValue) {
        std::swap(minValue, maxValue);
    }
    const f32 clamped = std::clamp(base, minValue, maxValue);
    attributes_[std::move(name)] = Attribute{
        .base = clamped,
        .current = clamped,
        .minValue = minValue,
        .maxValue = maxValue,
    };
}

bool AttributeSet::has(std::string_view name) const {
    return attributes_.find(std::string(name)) != attributes_.end();
}

const Attribute* AttributeSet::find(std::string_view name) const {
    auto it = attributes_.find(std::string(name));
    return it != attributes_.end() ? &it->second : nullptr;
}

Attribute* AttributeSet::find(std::string_view name) {
    auto it = attributes_.find(std::string(name));
    return it != attributes_.end() ? &it->second : nullptr;
}

f32 AttributeSet::baseValue(std::string_view name) const {
    const Attribute* a = find(name);
    return a ? a->base : 0.0f;
}

f32 AttributeSet::currentValue(std::string_view name) const {
    const Attribute* a = find(name);
    return a ? a->current : 0.0f;
}

void AttributeSet::setBaseValue(std::string_view name, f32 value) {
    if (Attribute* a = find(name)) {
        a->base = clampAttr(*a, value);
    }
}

void AttributeSet::setCurrentValue(std::string_view name, f32 value) {
    if (Attribute* a = find(name)) {
        a->current = clampAttr(*a, value);
    }
}

GameplayTagContainer AbilitySystemComponent::effectiveTags() const {
    GameplayTagContainer result = ownedTags;
    for (const auto& active : activeEffects_) {
        result.appendTags(active.effect.grantedTags);
    }
    for (const auto& [name, cd] : cooldowns_) {
        if (cd.remaining > 0.0f && cd.tag.valid()) {
            result.addTag(cd.tag);
        }
    }
    return result;
}

bool AbilitySystemComponent::hasTag(const GameplayTag& tag) const {
    if (ownedTags.hasTag(tag)) {
        return true;
    }
    for (const auto& active : activeEffects_) {
        if (active.effect.grantedTags.hasTag(tag)) {
            return true;
        }
    }
    for (const auto& [name, cd] : cooldowns_) {
        if (cd.remaining > 0.0f && cd.tag.valid() && cd.tag.matchesTag(tag)) {
            return true;
        }
    }
    return false;
}

void AbilitySystemComponent::applyModifiersToBase(const std::vector<AttributeModifier>& modifiers,
                                                  u32 stacks) {
    const f32 stackScale = static_cast<f32>(std::max<u32>(stacks, 1u));
    for (const auto& mod : modifiers) {
        Attribute* attr = attributes.find(mod.attribute);
        if (!attr) {
            continue;
        }
        switch (mod.op) {
            case ModifierOp::Add:
                attr->base = clampAttr(*attr, attr->base + mod.magnitude * stackScale);
                break;
            case ModifierOp::Multiply:
                attr->base = clampAttr(*attr, attr->base * std::pow(mod.magnitude, stackScale));
                break;
            case ModifierOp::Override:
                attr->base = clampAttr(*attr, mod.magnitude);
                break;
        }
    }
}

u64 AbilitySystemComponent::applyEffect(const GameplayEffect& effect) {
    const GameplayTagContainer tags = effectiveTags();
    if (!effect.requiredTags.empty() && !tags.hasAll(effect.requiredTags)) {
        return 0;
    }
    if (!effect.blockedTags.empty() && tags.hasAny(effect.blockedTags)) {
        return 0;
    }

    if (effect.durationPolicy == EffectDurationPolicy::Instant) {
        applyModifiersToBase(effect.modifiers, 1);
        recalculateAttributes();
        return nextHandle_++;
    }

    // Stackable non-instant effect with matching non-empty name: increment stacks and refresh duration.
    if (!effect.name.empty()) {
        for (auto& active : activeEffects_) {
            if (active.effect.name == effect.name) {
                const u32 cap = std::max<u32>(effect.maxStacks, 1u);
                if (active.stacks < cap) {
                    ++active.stacks;
                }
                if (effect.durationPolicy == EffectDurationPolicy::HasDuration) {
                    active.remaining = effect.duration;
                }
                recalculateAttributes();
                return active.handle;
            }
        }
    }

    const u64 handle = nextHandle_++;
    ActiveGameplayEffect active;
    active.handle = handle;
    active.effect = effect;
    active.remaining = (effect.durationPolicy == EffectDurationPolicy::HasDuration)
                           ? std::max(effect.duration, 0.0f)
                           : 0.0f;
    active.periodTimer = std::max(effect.period, 0.0f);
    active.stacks = 1;
    activeEffects_.push_back(std::move(active));
    recalculateAttributes();
    return handle;
}

bool AbilitySystemComponent::removeEffect(u64 handle) {
    const auto it = std::find_if(activeEffects_.begin(), activeEffects_.end(),
                                 [handle](const ActiveGameplayEffect& e) {
                                     return e.handle == handle;
                                 });
    if (it == activeEffects_.end()) {
        return false;
    }
    activeEffects_.erase(it);
    recalculateAttributes();
    return true;
}

usize AbilitySystemComponent::removeEffectsWithTag(const GameplayTag& tag) {
    const usize before = activeEffects_.size();
    std::erase_if(activeEffects_, [&tag](const ActiveGameplayEffect& e) {
        return e.effect.grantedTags.hasTag(tag);
    });
    const usize removed = before - activeEffects_.size();
    if (removed > 0) {
        recalculateAttributes();
    }
    return removed;
}

void AbilitySystemComponent::grantAbility(GameplayAbility ability) {
    std::string key = ability.name;
    abilities_[std::move(key)] = std::move(ability);
}

bool AbilitySystemComponent::revokeAbility(std::string_view name) {
    return abilities_.erase(std::string(name)) > 0;
}

bool AbilitySystemComponent::canAffordCost(const GameplayEffect& cost) const {
    for (const auto& mod : cost.modifiers) {
        const Attribute* attr = attributes.find(mod.attribute);
        if (!attr) {
            return false;
        }
        if (mod.op == ModifierOp::Add && mod.magnitude < 0.0f) {
            const f32 floorVal = std::isfinite(attr->minValue) ? attr->minValue : 0.0f;
            if (attr->current + mod.magnitude < floorVal - 1e-4f) {
                return false;
            }
        }
    }
    return true;
}

bool AbilitySystemComponent::canActivateAbility(std::string_view name) const {
    const auto it = abilities_.find(std::string(name));
    if (it == abilities_.end()) {
        return false;
    }
    const GameplayAbility& ability = it->second;
    if (cooldownRemaining(name) > 0.0f) {
        return false;
    }
    const GameplayTagContainer tags = effectiveTags();
    if (!ability.activationRequiredTags.empty() && !tags.hasAll(ability.activationRequiredTags)) {
        return false;
    }
    if (!ability.activationBlockedTags.empty() && tags.hasAny(ability.activationBlockedTags)) {
        return false;
    }
    if (ability.cost.has_value() && !canAffordCost(*ability.cost)) {
        return false;
    }
    return true;
}

bool AbilitySystemComponent::tryActivateAbility(std::string_view name,
                                                ecs::World* world,
                                                ecs::Entity owner) {
    if (!canActivateAbility(name)) {
        return false;
    }
    const auto it = abilities_.find(std::string(name));
    if (it == abilities_.end()) {
        return false;
    }
    // Copy callback and metadata before invoking in case callback mutates abilities_.
    const auto cost = it->second.cost;
    const f32 cooldown = it->second.cooldown;
    const GameplayTag cooldownTag = it->second.cooldownTag;
    const auto onActivate = it->second.onActivate;

    if (cost.has_value()) {
        applyEffect(*cost);
    }
    if (cooldown > 0.0f) {
        cooldowns_[std::string(name)] = CooldownEntry{
            .remaining = cooldown,
            .tag = cooldownTag,
        };
    }
    if (onActivate) {
        onActivate(AbilityContext{
            .world = world,
            .owner = owner,
            .asc = this,
        });
    }
    return true;
}

f32 AbilitySystemComponent::cooldownRemaining(std::string_view abilityName) const {
    const auto it = cooldowns_.find(std::string(abilityName));
    if (it == cooldowns_.end()) {
        return 0.0f;
    }
    return std::max(it->second.remaining, 0.0f);
}

void AbilitySystemComponent::recalculateAttributes() {
    for (auto& [name, attr] : attributes.all()) {
        f32 additive = 0.0f;
        f32 multiplicative = 1.0f;
        bool hasOverride = false;
        f32 overrideVal = 0.0f;

        for (const auto& active : activeEffects_) {
            // Periodic effects mutate base on tick rather than applying a continuous current offset.
            if (active.effect.period > 0.0f) {
                continue;
            }
            const f32 stackScale = static_cast<f32>(std::max<u32>(active.stacks, 1u));
            for (const auto& mod : active.effect.modifiers) {
                if (mod.attribute != name) {
                    continue;
                }
                switch (mod.op) {
                    case ModifierOp::Add:
                        additive += mod.magnitude * stackScale;
                        break;
                    case ModifierOp::Multiply:
                        multiplicative *= std::pow(mod.magnitude, stackScale);
                        break;
                    case ModifierOp::Override:
                        hasOverride = true;
                        overrideVal = mod.magnitude;
                        break;
                }
            }
        }

        const f32 computed = hasOverride ? overrideVal : (attr.base + additive) * multiplicative;
        attr.current = clampAttr(attr, computed);
    }
}

void AbilitySystemComponent::tick(f32 dt) {
    if (dt <= 0.0f) {
        return;
    }

    bool dirty = false;

    for (auto it = cooldowns_.begin(); it != cooldowns_.end();) {
        it->second.remaining -= dt;
        if (it->second.remaining <= 0.0f) {
            it = cooldowns_.erase(it);
        } else {
            ++it;
        }
    }

    for (auto& active : activeEffects_) {
        if (active.effect.period > 0.0f) {
            active.periodTimer -= dt;
            while (active.periodTimer <= 0.0f) {
                applyModifiersToBase(active.effect.modifiers, active.stacks);
                active.periodTimer += active.effect.period;
                dirty = true;
            }
        }
        if (active.effect.durationPolicy == EffectDurationPolicy::HasDuration) {
            active.remaining -= dt;
        }
    }

    const usize before = activeEffects_.size();
    std::erase_if(activeEffects_, [](const ActiveGameplayEffect& e) {
        return e.effect.durationPolicy == EffectDurationPolicy::HasDuration && e.remaining <= 0.0f;
    });
    if (activeEffects_.size() != before) {
        dirty = true;
    }

    if (dirty) {
        recalculateAttributes();
    }
}

void updateAbilitySystems(ecs::World& world, f32 dt) {
    world.view<AbilitySystemComponent>().each([dt](ecs::Entity, AbilitySystemComponent& asc) {
        asc.tick(dt);
    });
}

}  // namespace phi::scene
