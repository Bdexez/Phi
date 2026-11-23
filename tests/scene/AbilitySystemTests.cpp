#include <gtest/gtest.h>

#include <phi/ecs/World.hpp>
#include <phi/scene/AbilitySystem.hpp>

using namespace phi;
using namespace phi::scene;

TEST(AbilitySystem, AttributesClampAndAggregateDurationBuffs) {
    AbilitySystemComponent asc;
    asc.attributes.define("Health", 100.0f, 0.0f, 100.0f);
    asc.attributes.define("Attack", 20.0f, 0.0f, 500.0f);

    // Instant damage clamped at 0.
    GameplayEffect dmg;
    dmg.name = "Hit";
    dmg.durationPolicy = EffectDurationPolicy::Instant;
    dmg.modifiers.push_back({"Health", ModifierOp::Add, -35.0f});
    EXPECT_NE(asc.applyEffect(dmg), 0u);
    EXPECT_FLOAT_EQ(asc.attributes.baseValue("Health"), 65.0f);
    EXPECT_FLOAT_EQ(asc.attributes.currentValue("Health"), 65.0f);

    // Stackable duration buff (+10 Attack per stack, max 2 stacks, grants Buff.Strength).
    GameplayEffect strength;
    strength.name = "StrengthBuff";
    strength.durationPolicy = EffectDurationPolicy::HasDuration;
    strength.duration = 2.0f;
    strength.maxStacks = 2;
    strength.modifiers.push_back({"Attack", ModifierOp::Add, 10.0f});
    strength.grantedTags.addTag("Buff.Strength");

    const u64 h1 = asc.applyEffect(strength);
    EXPECT_NE(h1, 0u);
    EXPECT_FLOAT_EQ(asc.attributes.currentValue("Attack"), 30.0f);
    EXPECT_TRUE(asc.hasTag("Buff"));
    EXPECT_TRUE(asc.hasTag("Buff.Strength"));

    // Applying again stacks to 2.
    const u64 h2 = asc.applyEffect(strength);
    EXPECT_EQ(h1, h2);
    EXPECT_FLOAT_EQ(asc.attributes.currentValue("Attack"), 40.0f);

    // Multiplicative buff stacks on top of additive: (20 + 20) * 1.5 = 60.
    GameplayEffect fury;
    fury.name = "Fury";
    fury.durationPolicy = EffectDurationPolicy::Infinite;
    fury.modifiers.push_back({"Attack", ModifierOp::Multiply, 1.5f});
    const u64 furyHandle = asc.applyEffect(fury);
    EXPECT_FLOAT_EQ(asc.attributes.currentValue("Attack"), 60.0f);

    // After 2.1s StrengthBuff expires, leaving only Fury: 20 * 1.5 = 30.
    asc.tick(2.1f);
    EXPECT_FALSE(asc.hasTag("Buff.Strength"));
    EXPECT_FLOAT_EQ(asc.attributes.currentValue("Attack"), 30.0f);

    // Removing Fury restores base Attack.
    EXPECT_TRUE(asc.removeEffect(furyHandle));
    EXPECT_FLOAT_EQ(asc.attributes.currentValue("Attack"), 20.0f);
}

TEST(AbilitySystem, PeriodicEffectsAndTagGating) {
    ecs::World world;
    const ecs::Entity hero = world.create();
    auto& asc = world.emplace<AbilitySystemComponent>(hero);
    asc.attributes.define("Health", 100.0f, 0.0f, 100.0f);

    // Poison deals 5 damage every 0.5s for 1.6s, blocked by Status.Immune.
    GameplayEffect poison;
    poison.name = "Poison";
    poison.durationPolicy = EffectDurationPolicy::HasDuration;
    poison.duration = 1.6f;
    poison.period = 0.5f;
    poison.modifiers.push_back({"Health", ModifierOp::Add, -5.0f});
    poison.grantedTags.addTag("Status.Debuff.Poison");
    poison.blockedTags.addTag("Status.Immune");

    asc.ownedTags.addTag("Status.Immune");
    EXPECT_EQ(asc.applyEffect(poison), 0u);  // Blocked!

    asc.ownedTags.removeTag("Status.Immune");
    EXPECT_NE(asc.applyEffect(poison), 0u);
    EXPECT_TRUE(asc.hasTag("Status.Debuff"));

    // Tick 3 times at 0.5s -> 3 periodic ticks = -15 HP.
    updateAbilitySystems(world, 0.5f);
    updateAbilitySystems(world, 0.5f);
    updateAbilitySystems(world, 0.5f);
    EXPECT_FLOAT_EQ(asc.attributes.baseValue("Health"), 85.0f);

    // Cleanse all debuffs by parent tag.
    EXPECT_EQ(asc.removeEffectsWithTag(GameplayTag("Status.Debuff")), 1u);
    EXPECT_FALSE(asc.hasTag("Status.Debuff.Poison"));
}

TEST(AbilitySystem, AbilityCostCooldownAndTagRequirements) {
    ecs::World world;
    const ecs::Entity mage = world.create();
    auto& asc = world.emplace<AbilitySystemComponent>(mage);
    asc.attributes.define("Mana", 30.0f, 0.0f, 100.0f);

    int castCount = 0;
    GameplayAbility fireball;
    fireball.name = "Fireball";
    fireball.cooldown = 3.0f;
    fireball.cooldownTag = GameplayTag("Cooldown.Fireball");
    fireball.activationBlockedTags.addTag("Status.Stunned");

    GameplayEffect manaCost;
    manaCost.durationPolicy = EffectDurationPolicy::Instant;
    manaCost.modifiers.push_back({"Mana", ModifierOp::Add, -20.0f});
    fireball.cost = manaCost;
    fireball.onActivate = [&](const AbilityContext& ctx) {
        EXPECT_EQ(ctx.owner, mage);
        ++castCount;
    };

    asc.grantAbility(std::move(fireball));

    // Stunned blocks activation.
    asc.ownedTags.addTag("Status.Stunned");
    EXPECT_FALSE(asc.canActivateAbility("Fireball"));
    EXPECT_FALSE(asc.tryActivateAbility("Fireball", &world, mage));
    asc.ownedTags.removeTag("Status.Stunned");

    // First cast succeeds: spends 20 mana (10 left) and starts 3s cooldown.
    EXPECT_TRUE(asc.tryActivateAbility("Fireball", &world, mage));
    EXPECT_EQ(castCount, 1);
    EXPECT_FLOAT_EQ(asc.attributes.currentValue("Mana"), 10.0f);
    EXPECT_TRUE(asc.hasTag("Cooldown.Fireball"));
    EXPECT_GT(asc.cooldownRemaining("Fireball"), 2.9f);

    // Cannot cast while on cooldown.
    EXPECT_FALSE(asc.tryActivateAbility("Fireball", &world, mage));

    // After cooldown expires, still cannot cast because Mana (10) < cost (20).
    asc.tick(3.1f);
    EXPECT_FALSE(asc.hasTag("Cooldown.Fireball"));
    EXPECT_FALSE(asc.canActivateAbility("Fireball"));

    // Restore mana -> can cast again.
    asc.attributes.setBaseValue("Mana", 50.0f);
    asc.recalculateAttributes();
    EXPECT_TRUE(asc.tryActivateAbility("Fireball", &world, mage));
    EXPECT_EQ(castCount, 2);
}
