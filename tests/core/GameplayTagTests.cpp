#include <phi/core/GameplayTags.hpp>

#include <gtest/gtest.h>

using namespace phi;

TEST(GameplayTags, HierarchicalMatchingAndParentsWork) {
    const GameplayTag stunned("Status.Debuff.Stunned");
    const GameplayTag debuff("Status.Debuff");
    const GameplayTag status("Status");
    const GameplayTag buff("Status.Buff");

    EXPECT_TRUE(stunned.valid());
    EXPECT_EQ(stunned.parent(), debuff);
    EXPECT_EQ(debuff.parent(), status);
    EXPECT_FALSE(status.parent().valid());

    EXPECT_TRUE(stunned.matchesTag(stunned));
    EXPECT_TRUE(stunned.matchesTag(debuff));
    EXPECT_TRUE(stunned.matchesTag(status));
    EXPECT_FALSE(debuff.matchesTag(stunned));
    EXPECT_FALSE(stunned.matchesTag(buff));
    EXPECT_FALSE(stunned.matchesTagExact(debuff));

    // Prefix collision guard: "Status.DebuffExtra" must NOT match "Status.Debuff".
    EXPECT_FALSE(GameplayTag("Status.DebuffExtra").matchesTag(debuff));
}

TEST(GameplayTags, ContainerQueriesHasTagHasAnyAndHasAll) {
    GameplayTagContainer tags{"Status.Debuff.Stunned", "Damage.Type.Fire", "Status.Debuff.Stunned"};
    EXPECT_EQ(tags.size(), 2u);  // deduplicated

    EXPECT_TRUE(tags.hasTag("Status"));
    EXPECT_TRUE(tags.hasTag("Status.Debuff"));
    EXPECT_TRUE(tags.hasTag("Status.Debuff.Stunned"));
    EXPECT_FALSE(tags.hasTagExact("Status.Debuff"));
    EXPECT_TRUE(tags.hasTagExact("Status.Debuff.Stunned"));

    const GameplayTagContainer required{"Status.Debuff", "Damage.Type"};
    EXPECT_TRUE(tags.hasAll(required));
    EXPECT_FALSE(tags.hasAllExact(required));
    EXPECT_TRUE(tags.hasAny(GameplayTagContainer{"Ability.Jump", "Damage.Type.Fire"}));
    EXPECT_FALSE(tags.hasAny(GameplayTagContainer{"Ability.Jump", "Damage.Type.Ice"}));

    EXPECT_TRUE(tags.removeTag("Status.Debuff.Stunned"));
    EXPECT_FALSE(tags.hasTag("Status"));
    EXPECT_EQ(tags.size(), 1u);
}
