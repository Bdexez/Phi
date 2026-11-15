#include <phi/platform/EnhancedInput.hpp>

#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace phi::platform {

namespace {

u32 packInputKey(const InputChordKey& k) {
    return (static_cast<u32>(k.kind) << 16) | k.code;
}

f32 sampleRaw(const InputState& input, const InputChordKey& key) {
    switch (key.kind) {
        case InputChordKey::Kind::Key:
            return input.keyDown(static_cast<Key>(key.code)) ? 1.0f : 0.0f;
        case InputChordKey::Kind::MouseButton:
            return input.mouseButtonDown(static_cast<MouseButton>(key.code)) ? 1.0f : 0.0f;
        case InputChordKey::Kind::GamepadButton: {
            for (u32 pad = 0; pad < kMaxGamepads; ++pad) {
                if (input.gamepadConnected(pad) &&
                    input.gamepadButtonDown(static_cast<GamepadButton>(key.code), pad)) {
                    return 1.0f;
                }
            }
            return 0.0f;
        }
        case InputChordKey::Kind::GamepadAxis: {
            f32 best = 0.0f;
            for (u32 pad = 0; pad < kMaxGamepads; ++pad) {
                if (input.gamepadConnected(pad)) {
                    const f32 v = input.gamepadAxis(static_cast<GamepadAxis>(key.code), pad);
                    if (std::abs(v) > std::abs(best)) {
                        best = v;
                    }
                }
            }
            return best;
        }
    }
    return 0.0f;
}

Vec2 applyModifiers(Vec2 v, const std::vector<InputModifier>& modifiers) {
    for (const InputModifier& mod : modifiers) {
        switch (mod.kind) {
            case InputModifier::Kind::Negate:
                v *= mod.factor;
                break;
            case InputModifier::Kind::SwizzleYX:
                v = Vec2(v.y, v.x);
                break;
            case InputModifier::Kind::Scale:
                v *= mod.factor;
                break;
            case InputModifier::Kind::DeadZone: {
                const f32 lower = std::clamp(mod.factor.x, 0.0f, 0.99f);
                const f32 upper = std::clamp(mod.factor.y, lower + 1e-4f, 1.0f);
                const f32 mag = glm::length(v);
                if (mag <= lower) {
                    v = Vec2(0.0f);
                } else {
                    const f32 scaled = std::clamp((mag - lower) / (upper - lower), 0.0f, 1.0f);
                    v = (v / mag) * scaled;
                }
                break;
            }
        }
    }
    return v;
}

const ActionState kEmptyState{};

}  // namespace

void EnhancedInput::addContext(InputMappingContext context, i32 priority) {
    removeContext(context.name);
    contexts_.push_back({std::move(context), priority});
    std::stable_sort(contexts_.begin(), contexts_.end(),
                     [](const PrioritizedContext& a, const PrioritizedContext& b) {
                         return a.priority > b.priority;
                     });
}

bool EnhancedInput::removeContext(std::string_view name) {
    const usize removed = std::erase_if(
        contexts_, [name](const PrioritizedContext& entry) { return entry.context.name == name; });
    return removed > 0;
}

void EnhancedInput::clearContexts() {
    contexts_.clear();
    states_.clear();
    trackers_.clear();
}

void EnhancedInput::bindAction(std::string action, TriggerEvent event, ActionCallback callback) {
    bindings_.push_back({std::move(action), event, std::move(callback)});
}

void EnhancedInput::clearBindings() {
    bindings_.clear();
}

const ActionState& EnhancedInput::state(std::string_view action) const {
    const auto it = states_.find(std::string(action));
    return it != states_.end() ? it->second : kEmptyState;
}

void EnhancedInput::update(const InputState& input, f32 dt) {
    struct AccumulatedAction {
        Vec2 value{0.0f};
        InputTrigger trigger = InputTrigger::down();
        bool hasTrigger = false;
    };

    std::unordered_map<std::string, AccumulatedAction> frameActions;
    std::unordered_set<u32> consumedInputs;

    // 1) Gather and accumulate 2D values across contexts in descending priority order.
    for (const PrioritizedContext& ctx : contexts_) {
        std::vector<u32> contextConsumed;
        for (const InputMapping& mapping : ctx.context.mappings) {
            const u32 keyId = packInputKey(mapping.input);
            if (consumedInputs.contains(keyId)) {
                continue;
            }
            const f32 raw = sampleRaw(input, mapping.input);
            AccumulatedAction& acc = frameActions[mapping.action];
            if (!acc.hasTrigger) {
                acc.trigger = mapping.trigger;
                acc.hasTrigger = true;
            }
            if (std::abs(raw) > 0.0f) {
                const Vec2 modified = applyModifiers(Vec2(raw, 0.0f), mapping.modifiers);
                acc.value += modified;
                if (mapping.consumeInput) {
                    contextConsumed.push_back(keyId);
                }
            }
        }
        // Consumed keys are locked out for LOWER-priority contexts (multiple mappings
        // inside the SAME context can still share a key, e.g., chords).
        for (const u32 keyId : contextConsumed) {
            consumedInputs.insert(keyId);
        }
    }

    // 2) Precompute raw actuation per action so Chord triggers can inspect sibling actions.
    std::unordered_map<std::string, bool> rawActuated;
    for (const auto& [name, acc] : frameActions) {
        rawActuated[name] = glm::length(acc.value) >= acc.trigger.threshold;
    }

    // 3) Evaluate trigger state machines and produce frame ActionStates.
    states_.clear();
    const f32 safeDt = std::isfinite(dt) ? std::max(dt, 0.0f) : 0.0f;

    for (const auto& [name, acc] : frameActions) {
        RuntimeTracker& tracker = trackers_[name];
        bool actuated = rawActuated[name];
        if (acc.trigger.kind == InputTrigger::Kind::Chord) {
            const auto chordIt = rawActuated.find(acc.trigger.chordAction);
            actuated = actuated && (chordIt != rawActuated.end() && chordIt->second);
        }

        ActionState out;
        out.value = acc.value;
        out.active = actuated;

        const bool justPressed = actuated && !tracker.wasActuated;
        const bool justReleased = !actuated && tracker.wasActuated;

        if (actuated) {
            tracker.heldSeconds = justPressed ? safeDt : tracker.heldSeconds + safeDt;
        }

        switch (acc.trigger.kind) {
            case InputTrigger::Kind::Down:
            case InputTrigger::Kind::Chord:
                if (actuated) {
                    out.event = TriggerEvent::Triggered;
                } else if (justReleased) {
                    out.event = TriggerEvent::Completed;
                }
                break;
            case InputTrigger::Kind::Pressed:
                if (justPressed) {
                    out.event = TriggerEvent::Triggered;
                } else if (justReleased) {
                    out.event = TriggerEvent::Completed;
                }
                break;
            case InputTrigger::Kind::Released:
                if (justPressed) {
                    out.event = TriggerEvent::Started;
                } else if (actuated) {
                    out.event = TriggerEvent::Ongoing;
                } else if (justReleased) {
                    out.event = TriggerEvent::Triggered;
                }
                break;
            case InputTrigger::Kind::Hold:
                if (justPressed) {
                    tracker.holdFired = false;
                }
                if (actuated) {
                    if (tracker.heldSeconds >= acc.trigger.holdDuration) {
                        if (!acc.trigger.oneShot || !tracker.holdFired) {
                            out.event = TriggerEvent::Triggered;
                            tracker.holdFired = true;
                        } else {
                            out.event = TriggerEvent::Completed;
                        }
                    } else {
                        out.event = TriggerEvent::Ongoing;
                    }
                } else if (justReleased) {
                    out.event = tracker.holdFired ? TriggerEvent::Completed : TriggerEvent::Canceled;
                    tracker.holdFired = false;
                }
                break;
            case InputTrigger::Kind::Tap:
                if (justPressed) {
                    out.event = TriggerEvent::Started;
                } else if (actuated) {
                    out.event = tracker.heldSeconds <= acc.trigger.holdDuration ? TriggerEvent::Ongoing
                                                                                : TriggerEvent::Canceled;
                } else if (justReleased) {
                    out.event = tracker.heldSeconds <= acc.trigger.holdDuration ? TriggerEvent::Triggered
                                                                                : TriggerEvent::Canceled;
                }
                break;
        }

        out.elapsed = actuated ? tracker.heldSeconds : 0.0f;
        if (!actuated) {
            tracker.heldSeconds = 0.0f;
        }
        tracker.wasActuated = actuated;
        states_[name] = out;
    }

    // 4) Dispatch bound callbacks.
    for (const Binding& binding : bindings_) {
        const auto it = states_.find(binding.action);
        if (it != states_.end() && it->second.event == binding.event && binding.callback) {
            binding.callback(it->second);
        }
    }
}

}  // namespace phi::platform
