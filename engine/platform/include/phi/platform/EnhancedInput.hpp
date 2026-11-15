#pragma once

#include <phi/core/Math.hpp>
#include <phi/core/Types.hpp>
#include <phi/platform/Input.hpp>

#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace phi::platform {

/// Trigger lifecycle states (UE5 ETriggerEvent).
enum class TriggerEvent : u8 {
    None,
    Started,    ///< Evaluation began (e.g., button first pressed).
    Ongoing,    ///< Evaluation in progress (e.g., holding toward Hold threshold).
    Triggered,  ///< Trigger condition succeeded this frame.
    Completed,  ///< Actuation ended cleanly.
    Canceled,   ///< Trigger aborted before succeeding (e.g., released before Hold threshold).
};

/// Trigger rule attached to an Enhanced Input mapping (UE5 UInputTrigger).
struct InputTrigger {
    enum class Kind : u8 { Down, Pressed, Released, Hold, Tap, Chord };

    Kind kind = Kind::Down;
    f32 threshold = 0.5f;         ///< Actuation threshold in [0, 1].
    f32 holdDuration = 0.4f;      ///< Seconds required for Hold, or max duration for Tap.
    bool oneShot = true;          ///< For Hold: fire once per press or continuously after threshold.
    std::string chordAction;      ///< Required active action name for Kind::Chord.

    [[nodiscard]] static InputTrigger down(f32 threshold = 0.5f) {
        return {Kind::Down, threshold, 0.0f, false, {}};
    }
    [[nodiscard]] static InputTrigger pressed(f32 threshold = 0.5f) {
        return {Kind::Pressed, threshold, 0.0f, true, {}};
    }
    [[nodiscard]] static InputTrigger released(f32 threshold = 0.5f) {
        return {Kind::Released, threshold, 0.0f, true, {}};
    }
    [[nodiscard]] static InputTrigger hold(f32 seconds, bool oneShot = true) {
        return {Kind::Hold, 0.5f, seconds, oneShot, {}};
    }
    [[nodiscard]] static InputTrigger tap(f32 maxSeconds = 0.25f) {
        return {Kind::Tap, 0.5f, maxSeconds, true, {}};
    }
    [[nodiscard]] static InputTrigger chord(std::string requiredAction) {
        return {Kind::Chord, 0.5f, 0.0f, false, std::move(requiredAction)};
    }
};

/// Value modifier transforming raw 1D/2D input before triggering (UE5 UInputModifier).
struct InputModifier {
    enum class Kind : u8 { Negate, SwizzleYX, Scale, DeadZone };

    Kind kind = Kind::Scale;
    Vec2 factor{1.0f};  ///< Scale factor or (lower, upper) deadzone thresholds.

    [[nodiscard]] static InputModifier negate(bool x = true, bool y = true) {
        return {Kind::Negate, Vec2(x ? -1.0f : 1.0f, y ? -1.0f : 1.0f)};
    }
    [[nodiscard]] static InputModifier swizzleYX() { return {Kind::SwizzleYX, Vec2(1.0f)}; }
    [[nodiscard]] static InputModifier scale(f32 s) { return {Kind::Scale, Vec2(s, s)}; }
    [[nodiscard]] static InputModifier scale(Vec2 s) { return {Kind::Scale, s}; }
    [[nodiscard]] static InputModifier deadZone(f32 lower = 0.2f, f32 upper = 1.0f) {
        return {Kind::DeadZone, Vec2(lower, upper)};
    }
};

/// Physical input source in an InputMappingContext.
struct InputChordKey {
    enum class Kind : u8 { Key, MouseButton, GamepadButton, GamepadAxis };
    Kind kind = Kind::Key;
    u16 code = 0;

    [[nodiscard]] static InputChordKey fromKey(Key k) { return {Kind::Key, static_cast<u16>(k)}; }
    [[nodiscard]] static InputChordKey fromMouse(MouseButton b) {
        return {Kind::MouseButton, static_cast<u16>(b)};
    }
    [[nodiscard]] static InputChordKey fromGamepadButton(GamepadButton b) {
        return {Kind::GamepadButton, static_cast<u16>(b)};
    }
    [[nodiscard]] static InputChordKey fromGamepadAxis(GamepadAxis a) {
        return {Kind::GamepadAxis, static_cast<u16>(a)};
    }
    bool operator==(const InputChordKey&) const = default;
};

struct InputMapping {
    std::string action;
    InputChordKey input;
    std::vector<InputModifier> modifiers;
    InputTrigger trigger = InputTrigger::down();
    /// If true, higher-priority contexts consume this physical input so lower contexts ignore it.
    bool consumeInput = true;
};

/// Layered set of input mappings (e.g., "Gameplay", "Vehicle", "Menu") activated
/// with an integer priority (UE5 UInputMappingContext).
struct InputMappingContext {
    std::string name;
    std::vector<InputMapping> mappings;

    InputMapping& mapKey(std::string action, Key key, std::vector<InputModifier> modifiers = {},
                         InputTrigger trigger = InputTrigger::down()) {
        mappings.push_back(
            {std::move(action), InputChordKey::fromKey(key), std::move(modifiers), std::move(trigger), true});
        return mappings.back();
    }

    InputMapping& mapMouse(std::string action, MouseButton button,
                           std::vector<InputModifier> modifiers = {},
                           InputTrigger trigger = InputTrigger::down()) {
        mappings.push_back({std::move(action), InputChordKey::fromMouse(button), std::move(modifiers),
                            std::move(trigger), true});
        return mappings.back();
    }
};

/// Snapshot of an action's evaluated state for the current frame.
struct ActionState {
    Vec2 value{0.0f};
    TriggerEvent event = TriggerEvent::None;
    f32 elapsed = 0.0f;  ///< Continuous actuation duration in seconds.
    bool active = false;
};

/// UE5-inspired Enhanced Input processor: evaluates prioritized InputMappingContexts,
/// applies modifier pipelines (2D composite axes, swizzle, deadzones), tracks timed
/// triggers (Pressed, Down, Hold, Tap, Chord), and fires action callbacks.
class EnhancedInput {
public:
    using ActionCallback = std::function<void(const ActionState&)>;

    void addContext(InputMappingContext context, i32 priority = 0);
    bool removeContext(std::string_view name);
    void clearContexts();

    void bindAction(std::string action, TriggerEvent event, ActionCallback callback);
    void clearBindings();

    /// Evaluates every active context against `input` for a frame of `dt` seconds.
    void update(const InputState& input, f32 dt);

    [[nodiscard]] const ActionState& state(std::string_view action) const;
    [[nodiscard]] bool triggered(std::string_view action) const {
        return state(action).event == TriggerEvent::Triggered;
    }
    [[nodiscard]] bool ongoing(std::string_view action) const {
        return state(action).event == TriggerEvent::Ongoing;
    }
    [[nodiscard]] f32 axis1D(std::string_view action) const { return state(action).value.x; }
    [[nodiscard]] Vec2 axis2D(std::string_view action) const { return state(action).value; }

private:
    struct PrioritizedContext {
        InputMappingContext context;
        i32 priority = 0;
    };
    struct RuntimeTracker {
        bool wasActuated = false;
        f32 heldSeconds = 0.0f;
        bool holdFired = false;
    };
    struct Binding {
        std::string action;
        TriggerEvent event = TriggerEvent::Triggered;
        ActionCallback callback;
    };

    std::vector<PrioritizedContext> contexts_;
    std::unordered_map<std::string, ActionState> states_;
    std::unordered_map<std::string, RuntimeTracker> trackers_;
    std::vector<Binding> bindings_;
};

}  // namespace phi::platform
