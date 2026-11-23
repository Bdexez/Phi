#pragma once

#include <phi/core/GameplayTags.hpp>
#include <phi/core/Types.hpp>
#include <phi/ecs/Entity.hpp>

#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace phi::ecs {
class World;
}

namespace phi::scene {

/// Clamped gameplay attribute with permanent base and modifier-aggregated current value
/// (UE5 FGameplayAttributeData).
struct Attribute {
    f32 base = 0.0f;
    f32 current = 0.0f;
    f32 minValue = -std::numeric_limits<f32>::infinity();
    f32 maxValue = std::numeric_limits<f32>::infinity();
};

/// Named collection of clamped gameplay attributes (UE5 UAttributeSet).
class AttributeSet {
public:
    void define(std::string name,
                f32 base,
                f32 minValue = -std::numeric_limits<f32>::infinity(),
                f32 maxValue = std::numeric_limits<f32>::infinity());

    [[nodiscard]] bool has(std::string_view name) const;
    [[nodiscard]] f32 baseValue(std::string_view name) const;
    [[nodiscard]] f32 currentValue(std::string_view name) const;
    [[nodiscard]] const Attribute* find(std::string_view name) const;
    [[nodiscard]] Attribute* find(std::string_view name);

    void setBaseValue(std::string_view name, f32 value);
    void setCurrentValue(std::string_view name, f32 value);

    [[nodiscard]] const std::unordered_map<std::string, Attribute>& all() const {
        return attributes_;
    }
    [[nodiscard]] std::unordered_map<std::string, Attribute>& all() { return attributes_; }

private:
    std::unordered_map<std::string, Attribute> attributes_;
};

/// How a GameplayEffect modifier combines with an attribute.
enum class ModifierOp : u8 {
    Add,
    Multiply,
    Override,
};

struct AttributeModifier {
    std::string attribute;
    ModifierOp op = ModifierOp::Add;
    f32 magnitude = 0.0f;
};

enum class EffectDurationPolicy : u8 {
    Instant,
    HasDuration,
    Infinite,
};

/// Data-driven gameplay effect (UE5 UGameplayEffect): instant damage/cost,
/// temporary/infinite buffs/debuffs, periodic DoTs/HoTs, and granted tags.
struct GameplayEffect {
    std::string name;
    EffectDurationPolicy durationPolicy = EffectDurationPolicy::Instant;
    f32 duration = 0.0f;  ///< Seconds, used when durationPolicy == HasDuration.
    f32 period = 0.0f;    ///< If > 0 on a non-instant effect, applies modifiers to base every period seconds.
    std::vector<AttributeModifier> modifiers;
    GameplayTagContainer grantedTags;
    GameplayTagContainer requiredTags;
    GameplayTagContainer blockedTags;
    u32 maxStacks = 1;
};

struct ActiveGameplayEffect {
    u64 handle = 0;
    GameplayEffect effect;
    f32 remaining = 0.0f;
    f32 periodTimer = 0.0f;
    u32 stacks = 1;
};

class AbilitySystemComponent;

struct AbilityContext {
    ecs::World* world = nullptr;
    ecs::Entity owner{};
    AbilitySystemComponent* asc = nullptr;
};

/// Activatable gameplay ability with tag gates, resource cost, and cooldown
/// (UE5 UGameplayAbility).
struct GameplayAbility {
    std::string name;
    GameplayTagContainer abilityTags;
    GameplayTagContainer activationRequiredTags;
    GameplayTagContainer activationBlockedTags;
    std::optional<GameplayEffect> cost;
    f32 cooldown = 0.0f;
    GameplayTag cooldownTag;
    std::function<void(const AbilityContext&)> onActivate;
};

/// ECS component managing attributes, active effects, gameplay tags, and abilities
/// (UE5 UAbilitySystemComponent).
class AbilitySystemComponent {
public:
    AttributeSet attributes;
    GameplayTagContainer ownedTags;

    /// Union of ownedTags, all active effect grantedTags, and active ability cooldown tags.
    [[nodiscard]] GameplayTagContainer effectiveTags() const;
    [[nodiscard]] bool hasTag(const GameplayTag& tag) const;
    [[nodiscard]] bool hasTag(std::string_view tag) const { return hasTag(GameplayTag(tag)); }

    /// Applies an effect if required/blocked tags allow it.
    /// Returns a non-zero handle on success (for Instant effects, returns a non-zero sentinel;
    /// for Duration/Infinite effects, returns the handle that can be passed to removeEffect).
    /// Returns 0 if blocked or missing required tags.
    u64 applyEffect(const GameplayEffect& effect);
    bool removeEffect(u64 handle);
    usize removeEffectsWithTag(const GameplayTag& tag);

    void grantAbility(GameplayAbility ability);
    bool revokeAbility(std::string_view name);
    [[nodiscard]] bool canActivateAbility(std::string_view name) const;
    bool tryActivateAbility(std::string_view name,
                            ecs::World* world = nullptr,
                            ecs::Entity owner = {});

    [[nodiscard]] f32 cooldownRemaining(std::string_view abilityName) const;
    [[nodiscard]] usize activeEffectCount() const { return activeEffects_.size(); }
    [[nodiscard]] const std::vector<ActiveGameplayEffect>& activeEffects() const {
        return activeEffects_;
    }

    /// Recomputes every attribute's current value from base + non-periodic active modifiers.
    void recalculateAttributes();

    /// Advances active effect durations, periodic ticks, and ability cooldowns.
    void tick(f32 dt);

private:
    struct CooldownEntry {
        f32 remaining = 0.0f;
        GameplayTag tag;
    };

    void applyModifiersToBase(const std::vector<AttributeModifier>& modifiers, u32 stacks);
    [[nodiscard]] bool canAffordCost(const GameplayEffect& cost) const;

    u64 nextHandle_ = 1;
    std::vector<ActiveGameplayEffect> activeEffects_;
    std::unordered_map<std::string, GameplayAbility> abilities_;
    std::unordered_map<std::string, CooldownEntry> cooldowns_;
};

/// Ticks all AbilitySystemComponent instances in the ECS world.
void updateAbilitySystems(ecs::World& world, f32 dt);

}  // namespace phi::scene
