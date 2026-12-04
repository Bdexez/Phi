// The in-game console driven like a player would: key and text events on
// the bus, one InputState frame at a time.

#include <phi/core/EventBus.hpp>
#include <phi/platform/Events.hpp>
#include <phi/ui/ConsoleOverlay.hpp>

#include <gtest/gtest.h>

#include <algorithm>

using namespace phi;
using platform::Key;

namespace {

struct Keyboard {
    EventBus events;
    platform::InputState input{events};

    /// A new frame in which `keys` are tapped and `text` typed.
    const platform::InputState& frame(std::initializer_list<Key> keys = {}, std::string_view text = {}) {
        input.beginFrame();
        for (const Key key : keys) {
            events.publish(platform::KeyEvent{key, platform::KeyAction::Press});
            events.publish(platform::KeyEvent{key, platform::KeyAction::Release});
        }
        for (const char c : text) {
            events.publish(platform::TextEntered{static_cast<u32>(static_cast<unsigned char>(c))});
        }
        return input;
    }
};

bool shows(const ui::ConsoleOverlay& overlay, std::string_view text) {
    const auto lines = overlay.lines();
    return std::ranges::any_of(lines, [&](const ui::ConsoleOverlay::Line& line) {
        return line.text.find(text) != std::string::npos;
    });
}

}  // namespace

TEST(ConsoleOverlay, OpensTypesRunsAndCloses) {
    Console console;
    console.registerFloat("r.exposure", 1.0f, "light");
    ui::ConsoleOverlay overlay(console, Key::GraveAccent, false);
    Keyboard keyboard;

    // Closed: typing goes to the game, not the console.
    EXPECT_FALSE(overlay.update(keyboard.frame({}, "w")));
    EXPECT_TRUE(overlay.input().empty());

    // The toggle key's own character ('`' or '²') is not typed in.
    EXPECT_TRUE(overlay.update(keyboard.frame({Key::GraveAccent}, "`")));
    EXPECT_TRUE(overlay.input().empty());

    overlay.update(keyboard.frame({}, "r.exposure 2.5x"));
    overlay.update(keyboard.frame({Key::Backspace}));
    EXPECT_EQ(overlay.input(), "r.exposure 2.5");
    overlay.update(keyboard.frame({Key::Enter}));
    EXPECT_FLOAT_EQ(console.getFloat("r.exposure"), 2.5f);
    EXPECT_TRUE(overlay.input().empty());
    EXPECT_TRUE(shows(overlay, "> r.exposure 2.5"));
    EXPECT_TRUE(shows(overlay, "r.exposure = 2.5"));

    // Errors are shown, in the error tone.
    overlay.update(keyboard.frame({}, "r.nothing 1"));
    overlay.update(keyboard.frame({Key::Enter}));
    const auto lines = overlay.lines();
    ASSERT_FALSE(lines.empty());
    EXPECT_EQ(lines.back().tone, ui::ConsoleOverlay::Tone::Error);
    EXPECT_NE(lines.back().text.find("r.nothing"), std::string::npos);

    EXPECT_FALSE(overlay.update(keyboard.frame({Key::Escape})));
    EXPECT_FALSE(overlay.open());
}

TEST(ConsoleOverlay, CompletesNamesAndWalksTheHistory) {
    Console console;
    console.registerBool("r.ssao", false);
    console.registerFloat("r.ssao.radius", 0.5f);
    console.registerBool("r.ssr", false);
    console.registerCommand("slomo", "", [](std::span<const std::string_view>) { return std::string("ok"); });
    ui::ConsoleOverlay overlay(console, Key::GraveAccent, false);
    overlay.setOpen(true);
    Keyboard keyboard;

    // One candidate: completed with a space, ready for the value.
    overlay.update(keyboard.frame({}, "slo"));
    overlay.update(keyboard.frame({Key::Tab}));
    EXPECT_EQ(overlay.input(), "slomo ");
    overlay.update(keyboard.frame({Key::Enter}));

    // Several: as far as they agree, and the candidates are listed with
    // their values.
    overlay.update(keyboard.frame({}, "r.s"));
    EXPECT_EQ(overlay.suggestions(), (std::vector<std::string>{"r.ssao", "r.ssao.radius", "r.ssr"}));
    overlay.update(keyboard.frame({Key::Tab}));
    EXPECT_EQ(overlay.input(), "r.ss");
    EXPECT_TRUE(shows(overlay, "r.ssao.radius = 0.5"));
    overlay.update(keyboard.frame({}, "ao 1"));
    overlay.update(keyboard.frame({Key::Enter}));
    EXPECT_TRUE(console.getBool("r.ssao"));

    // Up goes back through what was entered, Down forward to an empty line.
    EXPECT_EQ(overlay.history(), (std::vector<std::string>{"slomo", "r.ssao 1"}));
    overlay.update(keyboard.frame({Key::Up}));
    EXPECT_EQ(overlay.input(), "r.ssao 1");
    overlay.update(keyboard.frame({Key::Up}));
    EXPECT_EQ(overlay.input(), "slomo");
    overlay.update(keyboard.frame({Key::Up}));
    EXPECT_EQ(overlay.input(), "slomo");  // stays at the oldest
    overlay.update(keyboard.frame({Key::Down}));
    overlay.update(keyboard.frame({Key::Down}));
    EXPECT_TRUE(overlay.input().empty());
}

TEST(ConsoleOverlay, ShowsTheLogAndDrawsOnlyWhenOpen) {
    Console console;
    ui::ConsoleOverlay overlay(console);
    log::setConsoleEnabled(false);
    log::info("test", "hello from the log");
    log::debug("test", "too chatty to show");
    log::setConsoleEnabled(true);
    EXPECT_TRUE(shows(overlay, "test: hello from the log"));
    EXPECT_FALSE(shows(overlay, "too chatty"));

    render::DebugDraw draw;
    overlay.draw(draw, 640.0f, 360.0f);
    EXPECT_TRUE(draw.overlayTriangles().empty());
    overlay.setOpen(true);
    overlay.draw(draw, 640.0f, 360.0f);
    EXPECT_FALSE(draw.overlayTriangles().empty());
    EXPECT_FALSE(draw.overlayVertices().empty());
}
