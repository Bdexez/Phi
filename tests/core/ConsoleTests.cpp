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

TEST(Console, ValidatorsRefuseValuesAndKeepTheCurrentOne) {
    Console console;
    ASSERT_TRUE(console.registerString("r.tonemap", "aces"));
    ASSERT_TRUE(console.registerFloat("r.exposure", 1.0f));
    int notified = 0;
    ASSERT_TRUE(console.onChanged("r.tonemap", [&](const CVarValue&) { ++notified; }));
    ASSERT_TRUE(console.addValidator("r.tonemap", [](const CVarValue& value) -> Result<> {
        const std::string& name = std::get<std::string>(value);
        if (name == "aces" || name == "agx") {
            return {};
        }
        return fail("unknown tone mapper '{}'", name);
    }));
    EXPECT_FALSE(console.addValidator("no.such.cvar", [](const CVarValue&) -> Result<> { return {}; }));

    const auto refused = console.execute("r.tonemap filmic");
    ASSERT_FALSE(refused.has_value());
    EXPECT_NE(refused.error().message.find("filmic"), std::string::npos);
    EXPECT_EQ(console.getString("r.tonemap"), "aces");
    EXPECT_EQ(notified, 0);

    EXPECT_TRUE(console.execute("r.tonemap agx").has_value());
    EXPECT_EQ(console.getString("r.tonemap"), "agx");
    EXPECT_EQ(notified, 1);

    // Typed setters go through the same checks.
    EXPECT_FALSE(console.setString("r.tonemap", "sepia").has_value());
    EXPECT_EQ(console.getString("r.tonemap"), "agx");

    // A float CVar never takes a value that is not a number.
    EXPECT_FALSE(console.execute("r.exposure nan").has_value());
    EXPECT_FALSE(console.execute("r.exposure inf").has_value());
    EXPECT_FLOAT_EQ(console.getFloat("r.exposure"), 1.0f);
}

TEST(Console, RemovesCVarsAndCommands) {
    Console console;
    int calls = 0;
    ASSERT_TRUE(console.registerBool("r.ssao", false));
    ASSERT_TRUE(console.onChanged("r.ssao", [&](const CVarValue&) { ++calls; }));
    ASSERT_TRUE(console.registerCommand("r.reload", "", [&](std::span<const std::string_view>) {
        ++calls;
        return std::string{};
    }));

    EXPECT_TRUE(console.remove("r.ssao"));
    EXPECT_TRUE(console.remove("r.reload"));
    EXPECT_FALSE(console.remove("r.ssao"));  // already gone
    EXPECT_FALSE(console.hasCVar("r.ssao"));
    EXPECT_FALSE(console.hasCommand("r.reload"));
    EXPECT_FALSE(console.execute("r.ssao 1").has_value());
    EXPECT_FALSE(console.execute("r.reload").has_value());
    EXPECT_EQ(calls, 0);
    EXPECT_TRUE(console.complete("r.").empty());

    // The name is free again, for a module loaded anew.
    EXPECT_TRUE(console.registerBool("r.ssao", true));
}
