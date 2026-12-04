#include <phi/core/EventBus.hpp>
#include <phi/platform/Actions.hpp>
#include <phi/platform/EnhancedInput.hpp>
#include <phi/platform/Events.hpp>
#include <phi/platform/Input.hpp>
#include <phi/platform/Window.hpp>

#include <gtest/gtest.h>

using namespace phi;
using namespace phi::platform;

TEST(InputState, TracksKeyTransitionsPerFrame) {
    EventBus events;
    InputState input(events);

    input.beginFrame();
    events.publish(KeyEvent{Key::W, KeyAction::Press});
    EXPECT_TRUE(input.keyDown(Key::W));
    EXPECT_TRUE(input.keyPressed(Key::W));
    EXPECT_FALSE(input.keyReleased(Key::W));

    input.beginFrame();
    EXPECT_TRUE(input.keyDown(Key::W));
    EXPECT_FALSE(input.keyPressed(Key::W));

    input.beginFrame();
    events.publish(KeyEvent{Key::W, KeyAction::Release});
    EXPECT_FALSE(input.keyDown(Key::W));
    EXPECT_TRUE(input.keyReleased(Key::W));

    // A tap within one frame is still seen as pressed and released.
    input.beginFrame();
    events.publish(KeyEvent{Key::Space, KeyAction::Press});
    events.publish(KeyEvent{Key::Space, KeyAction::Release});
    EXPECT_TRUE(input.keyPressed(Key::Space));
    EXPECT_TRUE(input.keyReleased(Key::Space));
    EXPECT_FALSE(input.keyDown(Key::Space));
}

TEST(InputState, CollectsTypedTextAndKeyRepeatsPerFrame) {
    EventBus events;
    InputState input(events);

    input.beginFrame();
    events.publish(TextEntered{'r'});
    events.publish(TextEntered{'.'});
    events.publish(TextEntered{0xe9});     // é: two UTF-8 bytes
    events.publish(TextEntered{0x20ac});   // €: three
    events.publish(TextEntered{0x1f600});  // an emoji: four
    events.publish(TextEntered{'\b'});     // control characters are not text
    events.publish(TextEntered{0xd800});   // nor lone surrogates
    EXPECT_EQ(input.typedText(), "r.\xc3\xa9\xe2\x82\xac\xf0\x9f\x98\x80");
    input.beginFrame();
    EXPECT_TRUE(input.typedText().empty());

    // A held key repeats: a text field's Backspace acts on each repeat.
    events.publish(KeyEvent{Key::Backspace, KeyAction::Press});
    EXPECT_TRUE(input.keyRepeated(Key::Backspace));
    input.beginFrame();
    EXPECT_FALSE(input.keyRepeated(Key::Backspace));
    EXPECT_FALSE(input.keyPressed(Key::Backspace));
    events.publish(KeyEvent{Key::Backspace, KeyAction::Repeat});
    EXPECT_TRUE(input.keyRepeated(Key::Backspace));
    EXPECT_FALSE(input.keyPressed(Key::Backspace));  // still one press
    EXPECT_TRUE(input.keyDown(Key::Backspace));
}

TEST(InputState, TracksMouseButtonTransitionsPerFrame) {
    EventBus events;
    InputState input(events);

    input.beginFrame();
    events.publish(MouseButtonEvent{MouseButton::Right, true});
    EXPECT_TRUE(input.mouseButtonDown(MouseButton::Right));
    EXPECT_TRUE(input.mouseButtonPressed(MouseButton::Right));
    EXPECT_FALSE(input.mouseButtonReleased(MouseButton::Right));

    input.beginFrame();
    events.publish(MouseButtonEvent{MouseButton::Right, false});
    EXPECT_FALSE(input.mouseButtonDown(MouseButton::Right));
    EXPECT_FALSE(input.mouseButtonPressed(MouseButton::Right));
    EXPECT_TRUE(input.mouseButtonReleased(MouseButton::Right));

    input.beginFrame();
    EXPECT_FALSE(input.mouseButtonReleased(MouseButton::Right));
}

TEST(InputState, LosingFocusReleasesEverything) {
    EventBus events;
    InputState input(events);

    input.beginFrame();
    events.publish(KeyEvent{Key::A, KeyAction::Press});
    events.publish(MouseButtonEvent{MouseButton::Left, true});
    events.publish(MouseMoved{100.0, 100.0});

    input.beginFrame();
    events.publish(WindowFocusChanged{nullptr, false});
    EXPECT_FALSE(input.keyDown(Key::A));
    EXPECT_TRUE(input.keyReleased(Key::A));
    EXPECT_FALSE(input.mouseButtonDown(MouseButton::Left));
    EXPECT_TRUE(input.mouseButtonReleased(MouseButton::Left));
    EXPECT_FALSE(input.keyReleased(Key::B));  // was not held

    // Back in focus, the cursor re-enters elsewhere without a delta spike.
    input.beginFrame();
    events.publish(WindowFocusChanged{nullptr, true});
    events.publish(MouseMoved{900.0, 20.0});
    EXPECT_EQ(input.mouseDelta(), Vec2(0.0f));
    events.publish(MouseMoved{905.0, 20.0});
    EXPECT_EQ(input.mouseDelta(), Vec2(5.0f, 0.0f));
}

TEST(KeyNames, RoundTripEveryKey) {
    usize named = 0;
    for (u16 value = 0; value < static_cast<u16>(Key::Count); ++value) {
        const Key key = static_cast<Key>(value);
        const std::string_view name = keyName(key);
        if (name.empty()) {
            continue;
        }
        ++named;
        EXPECT_EQ(parseKey(name), key) << name;
    }
    EXPECT_EQ(named, 83u);  // every enumerator but Unknown and Count
    EXPECT_EQ(keyName(Key::Unknown), "");
}

TEST(KeyNames, ParsingIgnoresCaseAndAcceptsAliases) {
    EXPECT_EQ(parseKey("leftshift"), Key::LeftShift);
    EXPECT_EQ(parseKey("SPACE"), Key::Space);
    EXPECT_EQ(parseKey("ctrl"), Key::LeftControl);
    EXPECT_EQ(parseKey("Num7"), Key::Num7);
    EXPECT_EQ(parseKey("7"), Key::Num7);
    EXPECT_EQ(parseKey("Esc"), Key::Escape);
    EXPECT_FALSE(parseKey("NotAKey").has_value());
    EXPECT_FALSE(parseKey("").has_value());

    EXPECT_EQ(parseMouseButton("mouseright"), MouseButton::Right);
    EXPECT_EQ(mouseButtonName(MouseButton::Middle), "MouseMiddle");
    EXPECT_FALSE(parseMouseButton("Mouse9").has_value());
}

TEST(InputActions, BindsKeysAndButtonsFromConfiguration) {
    EventBus events;
    InputState input(events);
    InputActions actions(input);

    Config config;
    config.set("input.jump", "Space");
    config.set("input.fire", "MouseLeft, f");
    config.set("input.broken", "Space, Kaboom");
    config.set("window.width", "800");  // other sections are ignored
    const auto loaded = actions.load(config);
    ASSERT_FALSE(loaded.has_value());  // "broken" is reported...
    EXPECT_NE(loaded.error().message.find("Kaboom"), std::string::npos);
    EXPECT_TRUE(actions.has("jump"));  // ...the others still bound
    EXPECT_TRUE(actions.has("fire"));
    EXPECT_FALSE(actions.has("broken"));
    EXPECT_FALSE(actions.has("width"));
    EXPECT_EQ(actions.bindings("fire"), (std::vector<std::string>{"MouseLeft", "F"}));

    input.beginFrame();
    events.publish(KeyEvent{Key::F, KeyAction::Press});
    EXPECT_TRUE(actions.down("fire"));
    EXPECT_TRUE(actions.pressed("fire"));
    EXPECT_FALSE(actions.down("jump"));
    EXPECT_FALSE(actions.down("unknown"));

    // Held through two bindings: releasing one keeps the action down.
    input.beginFrame();
    events.publish(MouseButtonEvent{MouseButton::Left, true});
    events.publish(KeyEvent{Key::F, KeyAction::Release});
    EXPECT_TRUE(actions.down("fire"));
    EXPECT_FALSE(actions.released("fire"));

    input.beginFrame();
    events.publish(MouseButtonEvent{MouseButton::Left, false});
    EXPECT_FALSE(actions.down("fire"));
    EXPECT_TRUE(actions.released("fire"));
}

TEST(InputActions, BlockedActionsReadAsIdle) {
    EventBus events;
    InputState input(events);
    InputActions actions(input);
    ASSERT_TRUE(actions.bind("move_forward", "W, LeftStickUp").has_value());

    input.beginFrame();
    events.publish(KeyEvent{Key::W, KeyAction::Press});
    ASSERT_TRUE(actions.down("move_forward"));

    // Typing "w" into a console must not walk the player forward.
    actions.setBlocked(true);
    EXPECT_TRUE(actions.blocked());
    EXPECT_FALSE(actions.down("move_forward"));
    EXPECT_FALSE(actions.pressed("move_forward"));
    EXPECT_FLOAT_EQ(actions.value("move_forward"), 0.0f);
    input.beginFrame();
    events.publish(KeyEvent{Key::W, KeyAction::Release});
    EXPECT_FALSE(actions.released("move_forward"));

    actions.setBlocked(false);
    input.beginFrame();
    events.publish(KeyEvent{Key::W, KeyAction::Press});
    EXPECT_TRUE(actions.pressed("move_forward"));
    EXPECT_FLOAT_EQ(actions.value("move_forward"), 1.0f);
}

TEST(InputActions, RebindingReplacesBindings) {
    EventBus events;
    InputState input(events);
    InputActions actions(input);
    ASSERT_TRUE(actions.bind("jump", "Space").has_value());
    ASSERT_TRUE(actions.bind("jump", "J, K").has_value());
    EXPECT_EQ(actions.bindings("jump"), (std::vector<std::string>{"J", "K"}));
    EXPECT_FALSE(actions.bind("jump", "Nope").has_value());
    EXPECT_EQ(actions.bindings("jump"), (std::vector<std::string>{"J", "K"}));  // unchanged
}

TEST(InputState, TracksGamepads) {
    EventBus events;
    InputState input(events);
    EXPECT_FALSE(input.gamepadConnected(0));

    input.beginFrame();
    events.publish(GamepadConnected{1, true});
    events.publish(GamepadButtonEvent{1, GamepadButton::A, true});
    events.publish(GamepadAxisMoved{1, GamepadAxis::LeftY, -0.75f});
    EXPECT_TRUE(input.gamepadConnected(1));
    EXPECT_TRUE(input.gamepadButtonDown(GamepadButton::A, 1));
    EXPECT_TRUE(input.gamepadButtonPressed(GamepadButton::A, 1));
    EXPECT_FALSE(input.gamepadButtonDown(GamepadButton::A, 0));  // another pad
    EXPECT_FLOAT_EQ(input.gamepadAxis(GamepadAxis::LeftY, 1), -0.75f);

    input.beginFrame();
    EXPECT_FALSE(input.gamepadButtonPressed(GamepadButton::A, 1));
    EXPECT_TRUE(input.gamepadButtonDown(GamepadButton::A, 1));

    // Unplugging releases everything and recenters the sticks.
    input.beginFrame();
    events.publish(GamepadConnected{1, false});
    EXPECT_FALSE(input.gamepadConnected(1));
    EXPECT_TRUE(input.gamepadButtonReleased(GamepadButton::A, 1));
    EXPECT_FLOAT_EQ(input.gamepadAxis(GamepadAxis::LeftY, 1), 0.0f);

    // Out-of-range pads are ignored.
    events.publish(GamepadButtonEvent{9, GamepadButton::B, true});
    EXPECT_FALSE(input.gamepadButtonDown(GamepadButton::B, 9));
}

TEST(KeyNames, GamepadButtonsHaveNames) {
    EXPECT_EQ(gamepadButtonName(GamepadButton::Start), "GamepadStart");
    EXPECT_EQ(parseGamepadButton("gamepaddpadleft"), GamepadButton::DpadLeft);
    EXPECT_FALSE(parseGamepadButton("GamepadZ").has_value());
}

TEST(InputActions, ReadGamepadButtonsAndSticks) {
    EventBus events;
    InputState input(events);
    InputActions actions(input);
    ASSERT_TRUE(actions.bind("forward", "W, LeftStickUp").has_value());
    ASSERT_TRUE(actions.bind("jump", "Space, GamepadA").has_value());
    ASSERT_TRUE(actions.bind("brake", "LeftTrigger").has_value());
    EXPECT_EQ(actions.bindings("forward"), (std::vector<std::string>{"W", "LeftStickUp"}));

    input.beginFrame();
    events.publish(GamepadConnected{2, true});
    events.publish(GamepadAxisMoved{2, GamepadAxis::LeftY, -0.1f});  // inside the dead zone
    EXPECT_FLOAT_EQ(actions.value("forward"), 0.0f);

    events.publish(GamepadAxisMoved{2, GamepadAxis::LeftY, -0.6f});  // halfway past it
    EXPECT_FLOAT_EQ(actions.value("forward"), 0.5f);
    events.publish(GamepadAxisMoved{2, GamepadAxis::LeftY, -0.4f});
    EXPECT_FLOAT_EQ(actions.value("forward"), 0.25f);
    EXPECT_FALSE(actions.down("forward"));  // not past halfway
    events.publish(GamepadAxisMoved{2, GamepadAxis::LeftY, 0.9f});   // pushed the other way
    EXPECT_FLOAT_EQ(actions.value("forward"), 0.0f);
    events.publish(GamepadAxisMoved{2, GamepadAxis::LeftY, -1.0f});
    EXPECT_FLOAT_EQ(actions.value("forward"), 1.0f);
    EXPECT_TRUE(actions.down("forward"));

    events.publish(GamepadAxisMoved{2, GamepadAxis::LeftTrigger, 0.6f});
    EXPECT_FLOAT_EQ(actions.value("brake"), 0.5f);

    events.publish(GamepadButtonEvent{2, GamepadButton::A, true});
    EXPECT_TRUE(actions.pressed("jump"));
    EXPECT_FLOAT_EQ(actions.value("jump"), 1.0f);

    // A disconnected pad no longer counts.
    input.beginFrame();
    events.publish(GamepadConnected{2, false});
    EXPECT_FLOAT_EQ(actions.value("forward"), 0.0f);
    EXPECT_TRUE(actions.released("jump"));
}

TEST(EnhancedInput, Evaluates2DAxesContextPriorityHoldTapAndChordTriggers) {
    EventBus events;
    InputState input(events);
    EnhancedInput enhanced;

    // Gameplay context: WASD -> 2D Move axis, Hold E to Interact, Tap Q to Dodge, Shift+F Chord for HeavyAttack.
    InputMappingContext gameplay{"Gameplay", {}};
    gameplay.mapKey("Move", Key::D);
    gameplay.mapKey("Move", Key::A, {InputModifier::negate()});
    gameplay.mapKey("Move", Key::W, {InputModifier::swizzleYX()});
    gameplay.mapKey("Move", Key::S, {InputModifier::swizzleYX(), InputModifier::negate()});
    gameplay.mapKey("Jump", Key::Space, {}, InputTrigger::pressed());
    gameplay.mapKey("Interact", Key::E, {}, InputTrigger::hold(0.3f, true));
    gameplay.mapKey("Dodge", Key::Q, {}, InputTrigger::tap(0.2f));
    gameplay.mapKey("ModifierShift", Key::LeftShift, {}, InputTrigger::down());
    gameplay.mapKey("HeavyAttack", Key::F, {}, InputTrigger::chord("ModifierShift"));
    enhanced.addContext(std::move(gameplay), 0);

    int interactCount = 0;
    enhanced.bindAction("Interact", TriggerEvent::Triggered, [&](const ActionState&) { ++interactCount; });

    // 1) Composite 2D movement (W + D -> (1, 1)).
    input.beginFrame();
    events.publish(KeyEvent{Key::W, KeyAction::Press});
    events.publish(KeyEvent{Key::D, KeyAction::Press});
    enhanced.update(input, 0.016f);
    EXPECT_EQ(enhanced.axis2D("Move"), Vec2(1.0f, 1.0f));
    EXPECT_TRUE(enhanced.triggered("Move"));

    // 2) Hold trigger: ongoing at 0.15 s, triggered once at 0.35 s, then completed.
    input.beginFrame();
    events.publish(KeyEvent{Key::E, KeyAction::Press});
    enhanced.update(input, 0.15f);
    EXPECT_TRUE(enhanced.ongoing("Interact"));
    EXPECT_EQ(interactCount, 0);

    input.beginFrame();
    enhanced.update(input, 0.20f);
    EXPECT_TRUE(enhanced.triggered("Interact"));
    EXPECT_EQ(interactCount, 1);

    input.beginFrame();
    enhanced.update(input, 0.10f);
    EXPECT_FALSE(enhanced.triggered("Interact"));  // oneShot: only fired once
    EXPECT_EQ(interactCount, 1);

    // 3) Tap trigger: quick press + release within 0.2 s triggers on release.
    input.beginFrame();
    events.publish(KeyEvent{Key::Q, KeyAction::Press});
    enhanced.update(input, 0.05f);
    EXPECT_EQ(enhanced.state("Dodge").event, TriggerEvent::Started);
    input.beginFrame();
    events.publish(KeyEvent{Key::Q, KeyAction::Release});
    enhanced.update(input, 0.05f);
    EXPECT_TRUE(enhanced.triggered("Dodge"));

    // 4) Chord trigger: F alone does NOT trigger; Shift + F DOES trigger!
    input.beginFrame();
    events.publish(KeyEvent{Key::F, KeyAction::Press});
    enhanced.update(input, 0.016f);
    EXPECT_FALSE(enhanced.triggered("HeavyAttack"));
    input.beginFrame();
    events.publish(KeyEvent{Key::LeftShift, KeyAction::Press});
    enhanced.update(input, 0.016f);
    EXPECT_TRUE(enhanced.triggered("HeavyAttack"));

    // 5) Higher-priority Menu context consumes Space so Gameplay Jump does NOT fire.
    InputMappingContext menu{"Menu", {}};
    menu.mapKey("Confirm", Key::Space, {}, InputTrigger::pressed());
    enhanced.addContext(std::move(menu), 100);

    input.beginFrame();
    events.publish(KeyEvent{Key::Space, KeyAction::Press});
    enhanced.update(input, 0.016f);
    EXPECT_TRUE(enhanced.triggered("Confirm"));
    EXPECT_FALSE(enhanced.triggered("Jump"));
}

TEST(InputState, TellsKeyPositionsFromThePrintedLetters) {
    // A French AZERTY layout: the key at the US W position prints Z, the
    // one at Z prints W.
    EventBus events;
    InputState input(events);
    input.beginFrame();
    events.publish(KeyEvent{Key::LeftControl, KeyAction::Press});
    events.publish(KeyEvent{Key::W, KeyAction::Press, Key::Z});
    EXPECT_TRUE(input.keyDown(Key::W));           // by position: forward
    EXPECT_FALSE(input.keyDown(Key::Z));
    EXPECT_TRUE(input.shortcutPressed(Key::Z));   // by letter: Ctrl+Z
    EXPECT_TRUE(input.shortcutDown(Key::Z));
    EXPECT_FALSE(input.shortcutDown(Key::W));
    EXPECT_TRUE(input.shortcutDown(Key::LeftControl));  // printing nothing: by position

    input.beginFrame();
    EXPECT_FALSE(input.shortcutPressed(Key::Z));
    events.publish(KeyEvent{Key::W, KeyAction::Repeat, Key::Z});
    EXPECT_TRUE(input.shortcutRepeated(Key::Z));
    // Released (even reported without its letter): no longer held.
    events.publish(KeyEvent{Key::W, KeyAction::Release});
    EXPECT_FALSE(input.shortcutDown(Key::Z));
    EXPECT_FALSE(input.keyDown(Key::W));

    // Losing focus lets go of shortcuts too.
    events.publish(KeyEvent{Key::Z, KeyAction::Press, Key::W});
    EXPECT_TRUE(input.shortcutDown(Key::W));
    events.publish(WindowFocusChanged{nullptr, false});
    EXPECT_FALSE(input.shortcutDown(Key::W));

    // Labels come from the layout when the window knows it.
    EXPECT_EQ(input.keyLabel(Key::W), "W");
    input.setKeyLabeler([](Key key) { return key == Key::W ? std::string("Z") : std::string(); });
    EXPECT_EQ(input.keyLabel(Key::W), "Z");
    EXPECT_EQ(input.keyLabel(Key::Space), "Space");  // the labeler had nothing: the key's name
}

TEST(Window, CursorPositionsBecomeFramebufferPixels) {
    // A 1280 x 720 window on a display scaled 2x: 2560 x 1440 pixels.
    const Vec2 scaled = toFramebufferPixels(Vec2(640.0f, 360.0f), {1280, 720}, {2560, 1440});
    EXPECT_FLOAT_EQ(scaled.x, 1280.0f);
    EXPECT_FLOAT_EQ(scaled.y, 720.0f);
    // Fractional scaling (1.25), and unscaled displays.
    const Vec2 fractional = toFramebufferPixels(Vec2(100.0f, 80.0f), {1024, 768}, {1280, 960});
    EXPECT_FLOAT_EQ(fractional.x, 125.0f);
    EXPECT_FLOAT_EQ(fractional.y, 100.0f);
    EXPECT_EQ(toFramebufferPixels(Vec2(5.0f, 7.0f), {800, 600}, {800, 600}), Vec2(5.0f, 7.0f));
    // A minimized window (no size) leaves positions as they are.
    EXPECT_EQ(toFramebufferPixels(Vec2(5.0f, 7.0f), {0, 0}, {0, 0}), Vec2(5.0f, 7.0f));
}
