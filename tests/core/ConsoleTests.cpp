#include <gtest/gtest.h>

#include <phi/core/Console.hpp>

using namespace phi;

TEST(Console, RegistersGetsSetsAndNotifiesCVars) {
    Console console;
    EXPECT_TRUE(console.registerFloat("r.SSR.Intensity", 0.5f, "SSR strength"));
    EXPECT_TRUE(console.registerBool("r.Shadows", true, "Enable shadows"));
    EXPECT_TRUE(console.registerInt("r.ShadowCascades", 4, "Cascade count", CVarFlags::ReadOnly));
    EXPECT_TRUE(console.registerString("game.Map", "sandbox", "Active map"));

    // Duplicate names are rejected.
    EXPECT_FALSE(console.registerFloat("r.SSR.Intensity", 1.0f));

    f32 observed = -1.0f;
    int notifyCount = 0;
    EXPECT_TRUE(console.onChanged("r.SSR.Intensity", [&](const CVarValue& v) {
        observed = std::get<f32>(v);
        ++notifyCount;
    }));

    // Execute assignment via command string.
    const auto r1 = console.execute("r.SSR.Intensity 0.85");
    ASSERT_TRUE(r1.has_value());
    EXPECT_FLOAT_EQ(console.getFloat("r.SSR.Intensity"), 0.85f);
    EXPECT_FLOAT_EQ(observed, 0.85f);
    EXPECT_EQ(notifyCount, 1);

    // Setting the same value does not re-fire listeners.
    EXPECT_TRUE(console.setFloat("r.SSR.Intensity", 0.85f).has_value());
    EXPECT_EQ(notifyCount, 1);

    // Read-only CVar cannot be modified.
    EXPECT_FALSE(console.setInt("r.ShadowCascades", 2).has_value());
    EXPECT_FALSE(console.execute("r.ShadowCascades 2").has_value());
    EXPECT_EQ(console.getInt("r.ShadowCascades"), 4);

    // Reset restores default and fires listener.
    const auto rReset = console.execute("reset r.SSR.Intensity");
    ASSERT_TRUE(rReset.has_value());
    EXPECT_FLOAT_EQ(console.getFloat("r.SSR.Intensity"), 0.5f);
    EXPECT_EQ(notifyCount, 2);

    // Quoted string argument.
    ASSERT_TRUE(console.execute("game.Map \"arena level 2\"").has_value());
    EXPECT_EQ(console.getString("game.Map"), "arena level 2");
}

TEST(Console, ExecutesCommandsAutocompletesAndListsHelp) {
    Console console;
    console.registerBool("r.Bloom", true, "Enable bloom");
    console.registerFloat("r.Exposure", 1.0f, "Exposure");

    std::string lastArg;
    EXPECT_TRUE(console.registerCommand("stat", "Toggle stats", [&](std::span<const std::string_view> args) {
        lastArg = args.empty() ? "" : std::string(args[0]);
        return "stat " + lastArg + " toggled";
    }));

    const auto cmdRes = console.execute("stat fps");
    ASSERT_TRUE(cmdRes.has_value());
    EXPECT_EQ(*cmdRes, "stat fps toggled");
    EXPECT_EQ(lastArg, "fps");

    const auto matches = console.complete("r.");
    ASSERT_EQ(matches.size(), 2u);
    EXPECT_EQ(matches[0], "r.Bloom");
    EXPECT_EQ(matches[1], "r.Exposure");

    const auto helpRes = console.execute("help r.");
    ASSERT_TRUE(helpRes.has_value());
    EXPECT_NE(helpRes->find("r.Bloom = true"), std::string::npos);
    EXPECT_NE(helpRes->find("r.Exposure = 1"), std::string::npos);

    // Unknown command or invalid number returns error.
    EXPECT_FALSE(console.execute("does.not.exist").has_value());
    EXPECT_FALSE(console.execute("r.Exposure not_a_float").has_value());
}
