#pragma once

#include <phi/core/Result.hpp>
#include <phi/core/Types.hpp>

#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <variant>
#include <vector>

namespace phi {

using CVarValue = std::variant<bool, i32, f32, std::string>;

enum class CVarFlags : u32 {
    None = 0,
    ReadOnly = 1u << 0,
    Cheat = 1u << 1,
};

[[nodiscard]] constexpr CVarFlags operator|(CVarFlags a, CVarFlags b) {
    return static_cast<CVarFlags>(static_cast<u32>(a) | static_cast<u32>(b));
}

[[nodiscard]] constexpr bool hasFlag(CVarFlags flags, CVarFlags bit) {
    return (static_cast<u32>(flags) & static_cast<u32>(bit)) != 0u;
}

/// Runtime console variable and command registry (UE5 IConsoleManager / CVar).
/// Supports typed CVars (bool, i32, f32, string), change listeners, read-only flags,
/// custom console commands, prefix autocomplete, and string command execution.
class Console {
public:
    using ChangeCallback = std::function<void(const CVarValue&)>;
    using CommandCallback = std::function<std::string(std::span<const std::string_view>)>;
    /// Checks a value before it is assigned; an error refuses it (the CVar
    /// keeps its value and the error reaches whoever tried to set it).
    using Validator = std::function<Result<>(const CVarValue&)>;

    struct CVarEntry {
        std::string name;
        std::string description;
        CVarValue defaultValue;
        CVarValue value;
        CVarFlags flags = CVarFlags::None;
        std::vector<ChangeCallback> listeners;
        std::vector<Validator> validators;
    };

    struct CommandEntry {
        std::string name;
        std::string description;
        CommandCallback callback;
    };

    bool registerBool(std::string name, bool defaultValue, std::string description = {},
                      CVarFlags flags = CVarFlags::None);
    bool registerInt(std::string name, i32 defaultValue, std::string description = {},
                     CVarFlags flags = CVarFlags::None);
    bool registerFloat(std::string name, f32 defaultValue, std::string description = {},
                       CVarFlags flags = CVarFlags::None);
    bool registerString(std::string name, std::string defaultValue, std::string description = {},
                        CVarFlags flags = CVarFlags::None);

    bool registerCommand(std::string name, std::string description, CommandCallback callback);

    /// Subscribes a listener invoked whenever the CVar's value changes.
    bool onChanged(std::string_view name, ChangeCallback callback);

    /// Adds a check every new value of the CVar must pass (a range, one of
    /// a set of names), so a typo is refused instead of silently ignored.
    bool addValidator(std::string_view name, Validator validator);

    /// Removes a CVar or a command, with its listeners. A module calls it in
    /// onShutdown for what it registered in onInit: the callbacks are its
    /// code, which must not run (or be destroyed) once it is unloaded.
    bool remove(std::string_view name);

    [[nodiscard]] bool hasCVar(std::string_view name) const;
    [[nodiscard]] bool hasCommand(std::string_view name) const;

    [[nodiscard]] bool getBool(std::string_view name, bool fallback = false) const;
    [[nodiscard]] i32 getInt(std::string_view name, i32 fallback = 0) const;
    [[nodiscard]] f32 getFloat(std::string_view name, f32 fallback = 0.0f) const;
    [[nodiscard]] std::string getString(std::string_view name, std::string_view fallback = {}) const;

    Result<> setBool(std::string_view name, bool value);
    Result<> setInt(std::string_view name, i32 value);
    Result<> setFloat(std::string_view name, f32 value);
    Result<> setString(std::string_view name, std::string value);

    Result<> reset(std::string_view name);
    void resetAll();

    /// Executes a console line:
    /// - `<cvar>` prints the current value
    /// - `<cvar> <value>` parses and sets the CVar
    /// - `<command> [args...]` runs a registered command
    /// - `help [prefix]` lists matching CVars and commands
    /// - `reset <cvar>` resets a CVar to its default value
    Result<std::string> execute(std::string_view line);

    /// Returns sorted CVar and command names starting with `prefix` (for autocomplete).
    [[nodiscard]] std::vector<std::string> complete(std::string_view prefix = {}) const;

    [[nodiscard]] static std::string formatValue(const CVarValue& value);

private:
    bool registerCVar(std::string name, CVarValue defaultValue, std::string description,
                      CVarFlags flags);
    Result<> assignValue(CVarEntry& entry, CVarValue next);

    std::unordered_map<std::string, CVarEntry> cvars_;
    std::unordered_map<std::string, CommandEntry> commands_;
};

}  // namespace phi
