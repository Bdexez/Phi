#include <phi/platform/Input.hpp>

#include <phi/platform/Events.hpp>

namespace phi::platform {

InputState::InputState(EventBus& events) {
    keySubscription_ = events.subscribe<KeyEvent>([this](const KeyEvent& event) {
        const usize index = static_cast<usize>(event.key);
        if (event.key == Key::Unknown || index >= kKeyCount) {
            return;
        }
        const usize printedIndex = static_cast<usize>(event.printed);
        const Key printed = event.printed != Key::Unknown && printedIndex < kKeyCount ? event.printed : event.key;
        if (event.action == KeyAction::Press) {
            keysDown_.set(index);
            keysPressed_.set(index);
            keysRepeated_.set(index);
            printedAs_[index] = printed;
            shortcutsDown_.set(static_cast<usize>(printed));
            shortcutsPressed_.set(static_cast<usize>(printed));
            shortcutsRepeated_.set(static_cast<usize>(printed));
        } else if (event.action == KeyAction::Repeat) {
            keysRepeated_.set(index);
            shortcutsRepeated_.set(static_cast<usize>(printed));
        } else if (event.action == KeyAction::Release) {
            keysDown_.reset(index);
            keysReleased_.set(index);
            // What it printed when it went down (the layout may have changed since).
            const Key held = printedAs_[index] != Key::Unknown ? printedAs_[index] : printed;
            shortcutsDown_.reset(static_cast<usize>(held));
            printedAs_[index] = Key::Unknown;
        }
    });

    textSubscription_ = events.subscribe<TextEntered>([this](const TextEntered& event) {
        const u32 c = event.codepoint;
        if (c < 0x20 || c == 0x7f || c > 0x10ffff || (c >= 0xd800 && c <= 0xdfff)) {
            return;  // control characters and invalid code points are not text
        }
        if (c < 0x80) {
            typedText_.push_back(static_cast<char>(c));
        } else if (c < 0x800) {
            typedText_.push_back(static_cast<char>(0xc0 | (c >> 6)));
            typedText_.push_back(static_cast<char>(0x80 | (c & 0x3f)));
        } else if (c < 0x10000) {
            typedText_.push_back(static_cast<char>(0xe0 | (c >> 12)));
            typedText_.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3f)));
            typedText_.push_back(static_cast<char>(0x80 | (c & 0x3f)));
        } else {
            typedText_.push_back(static_cast<char>(0xf0 | (c >> 18)));
            typedText_.push_back(static_cast<char>(0x80 | ((c >> 12) & 0x3f)));
            typedText_.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3f)));
            typedText_.push_back(static_cast<char>(0x80 | (c & 0x3f)));
        }
    });

    buttonSubscription_ = events.subscribe<MouseButtonEvent>([this](const MouseButtonEvent& event) {
        const usize index = static_cast<usize>(event.button);
        if (index >= kButtonCount) {
            return;
        }
        buttonsDown_.set(index, event.pressed);
        if (event.pressed) {
            buttonsPressed_.set(index);
        } else {
            buttonsReleased_.set(index);
        }
    });

    moveSubscription_ = events.subscribe<MouseMoved>([this](const MouseMoved& event) {
        const Vec2 position(static_cast<f32>(event.x), static_cast<f32>(event.y));
        if (hasMousePosition_) {
            mouseDelta_ += position - mousePosition_;
        }
        // The first sample only establishes the origin: no jump on startup.
        mousePosition_ = position;
        hasMousePosition_ = true;
    });

    scrollSubscription_ = events.subscribe<MouseScrolled>([this](const MouseScrolled& event) {
        scrollDelta_ += Vec2(static_cast<f32>(event.deltaX), static_cast<f32>(event.deltaY));
    });

    focusSubscription_ = events.subscribe<WindowFocusChanged>([this](const WindowFocusChanged& event) {
        if (event.focused) {
            return;
        }
        keysReleased_ |= keysDown_;
        keysDown_.reset();
        shortcutsDown_.reset();
        printedAs_.fill(Key::Unknown);
        buttonsReleased_ |= buttonsDown_;
        buttonsDown_.reset();
        // The cursor may come back anywhere: do not turn that into a jump.
        hasMousePosition_ = false;
    });

    gamepadConnectionSubscription_ =
        events.subscribe<GamepadConnected>([this](const GamepadConnected& event) {
            if (event.gamepad >= kMaxGamepads) {
                return;
            }
            Gamepad& pad = gamepads_[event.gamepad];
            if (!event.connected) {
                pad.released |= pad.down;  // unplugging releases what was held
                pad.down.reset();
                pad.axes.fill(0.0f);
            }
            pad.connected = event.connected;
        });
    gamepadButtonSubscription_ =
        events.subscribe<GamepadButtonEvent>([this](const GamepadButtonEvent& event) {
            const usize index = static_cast<usize>(event.button);
            if (event.gamepad >= kMaxGamepads || index >= Gamepad::kButtons) {
                return;
            }
            Gamepad& pad = gamepads_[event.gamepad];
            pad.down.set(index, event.pressed);
            (event.pressed ? pad.pressed : pad.released).set(index);
        });
    gamepadAxisSubscription_ = events.subscribe<GamepadAxisMoved>([this](const GamepadAxisMoved& event) {
        const usize index = static_cast<usize>(event.axis);
        if (event.gamepad < kMaxGamepads && index < gamepads_[event.gamepad].axes.size()) {
            gamepads_[event.gamepad].axes[index] = event.value;
        }
    });
}

void InputState::beginFrame() {
    keysPressed_.reset();
    keysReleased_.reset();
    keysRepeated_.reset();
    shortcutsPressed_.reset();
    shortcutsRepeated_.reset();
    typedText_.clear();
    buttonsPressed_.reset();
    buttonsReleased_.reset();
    for (Gamepad& pad : gamepads_) {
        pad.pressed.reset();
        pad.released.reset();
    }
    mouseDelta_ = Vec2(0.0f);
    scrollDelta_ = Vec2(0.0f);
}

bool InputState::shortcutDown(Key key) const {
    const auto index = static_cast<usize>(key);
    return index < kKeyCount && shortcutsDown_.test(index);
}

bool InputState::shortcutPressed(Key key) const {
    const auto index = static_cast<usize>(key);
    return index < kKeyCount && shortcutsPressed_.test(index);
}

bool InputState::shortcutRepeated(Key key) const {
    const auto index = static_cast<usize>(key);
    return index < kKeyCount && shortcutsRepeated_.test(index);
}

std::string InputState::keyLabel(Key key) const {
    if (labeler_) {
        if (std::string label = labeler_(key); !label.empty()) {
            return label;
        }
    }
    return std::string(keyName(key));
}

bool InputState::keyDown(Key key) const {
    const usize index = static_cast<usize>(key);
    return index < kKeyCount && keysDown_.test(index);
}

bool InputState::keyPressed(Key key) const {
    const usize index = static_cast<usize>(key);
    return index < kKeyCount && keysPressed_.test(index);
}

bool InputState::keyReleased(Key key) const {
    const usize index = static_cast<usize>(key);
    return index < kKeyCount && keysReleased_.test(index);
}

bool InputState::keyRepeated(Key key) const {
    const usize index = static_cast<usize>(key);
    return index < kKeyCount && keysRepeated_.test(index);
}

bool InputState::mouseButtonDown(MouseButton button) const {
    const usize index = static_cast<usize>(button);
    return index < kButtonCount && buttonsDown_.test(index);
}

bool InputState::mouseButtonPressed(MouseButton button) const {
    const usize index = static_cast<usize>(button);
    return index < kButtonCount && buttonsPressed_.test(index);
}

bool InputState::mouseButtonReleased(MouseButton button) const {
    const usize index = static_cast<usize>(button);
    return index < kButtonCount && buttonsReleased_.test(index);
}

const InputState::Gamepad* InputState::gamepad(u32 index) const {
    return index < kMaxGamepads ? &gamepads_[index] : nullptr;
}

bool InputState::gamepadConnected(u32 gamepad) const {
    const Gamepad* pad = this->gamepad(gamepad);
    return pad != nullptr && pad->connected;
}

bool InputState::gamepadButtonDown(GamepadButton button, u32 gamepad) const {
    const Gamepad* pad = this->gamepad(gamepad);
    const usize index = static_cast<usize>(button);
    return pad != nullptr && index < Gamepad::kButtons && pad->down.test(index);
}

bool InputState::gamepadButtonPressed(GamepadButton button, u32 gamepad) const {
    const Gamepad* pad = this->gamepad(gamepad);
    const usize index = static_cast<usize>(button);
    return pad != nullptr && index < Gamepad::kButtons && pad->pressed.test(index);
}

bool InputState::gamepadButtonReleased(GamepadButton button, u32 gamepad) const {
    const Gamepad* pad = this->gamepad(gamepad);
    const usize index = static_cast<usize>(button);
    return pad != nullptr && index < Gamepad::kButtons && pad->released.test(index);
}

f32 InputState::gamepadAxis(GamepadAxis axis, u32 gamepad) const {
    const Gamepad* pad = this->gamepad(gamepad);
    const usize index = static_cast<usize>(axis);
    return pad != nullptr && index < pad->axes.size() ? pad->axes[index] : 0.0f;
}

}  // namespace phi::platform
