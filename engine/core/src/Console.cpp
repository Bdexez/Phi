#include <phi/core/Console.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cctype>
#include <sstream>

namespace phi {

namespace {

std::vector<std::string> tokenize(std::string_view line) {
    std::vector<std::string> tokens;
    usize i = 0;
    const usize n = line.size();
    while (i < n) {
        while (i < n && std::isspace(static_cast<unsigned char>(line[i])) != 0) {
            ++i;
        }
        if (i >= n) {
            break;
        }
        if (line[i] == '"') {
            ++i;
            std::string tok;
            while (i < n && line[i] != '"') {
                if (line[i] == '\\' && i + 1 < n) {
                    ++i;
                }
                tok.push_back(line[i++]);
            }
            if (i < n && line[i] == '"') {
                ++i;
            }
            tokens.push_back(std::move(tok));
        } else {
            const usize start = i;
            while (i < n && std::isspace(static_cast<unsigned char>(line[i])) == 0) {
                ++i;
            }
            tokens.emplace_back(line.substr(start, i - start));
        }
    }
    return tokens;
}

std::string toLower(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

}  // namespace

std::string Console::formatValue(const CVarValue& value) {
    return std::visit(
        [](const auto& v) -> std::string {
            using T = std::decay_t<decltype(v)>;
            if constexpr (std::is_same_v<T, bool>) {
                return v ? "true" : "false";
            } else if constexpr (std::is_same_v<T, i32>) {
                return std::to_string(v);
            } else if constexpr (std::is_same_v<T, f32>) {
                std::ostringstream oss;
                oss << v;
                return oss.str();
            } else {
                return v;
            }
        },
        value);
}

bool Console::registerCVar(std::string name, CVarValue defaultValue, std::string description,
                           CVarFlags flags) {
    if (name.empty() || cvars_.contains(name) || commands_.contains(name)) {
        return false;
    }
    CVarEntry entry;
    entry.name = name;
    entry.description = std::move(description);
    entry.defaultValue = defaultValue;
    entry.value = std::move(defaultValue);
    entry.flags = flags;
    cvars_.emplace(std::move(name), std::move(entry));
    return true;
}

bool Console::registerBool(std::string name, bool defaultValue, std::string description,
                           CVarFlags flags) {
    return registerCVar(std::move(name), defaultValue, std::move(description), flags);
}

bool Console::registerInt(std::string name, i32 defaultValue, std::string description,
                          CVarFlags flags) {
    return registerCVar(std::move(name), defaultValue, std::move(description), flags);
}

bool Console::registerFloat(std::string name, f32 defaultValue, std::string description,
                            CVarFlags flags) {
    return registerCVar(std::move(name), defaultValue, std::move(description), flags);
}

bool Console::registerString(std::string name, std::string defaultValue, std::string description,
                             CVarFlags flags) {
    return registerCVar(std::move(name), std::move(defaultValue), std::move(description), flags);
}

bool Console::registerCommand(std::string name, std::string description, CommandCallback callback) {
    if (name.empty() || !callback || cvars_.contains(name) || commands_.contains(name)) {
        return false;
    }
    CommandEntry entry;
    entry.name = name;
    entry.description = std::move(description);
    entry.callback = std::move(callback);
    commands_.emplace(std::move(name), std::move(entry));
    return true;
}

bool Console::onChanged(std::string_view name, ChangeCallback callback) {
    auto it = cvars_.find(std::string(name));
    if (it == cvars_.end() || !callback) {
        return false;
    }
    it->second.listeners.push_back(std::move(callback));
    return true;
}

bool Console::addValidator(std::string_view name, Validator validator) {
    auto it = cvars_.find(std::string(name));
    if (it == cvars_.end() || !validator) {
        return false;
    }
    it->second.validators.push_back(std::move(validator));
    return true;
}

bool Console::remove(std::string_view name) {
    const std::string key(name);
    return cvars_.erase(key) > 0 || commands_.erase(key) > 0;
}

bool Console::hasCVar(std::string_view name) const {
    return cvars_.contains(std::string(name));
}

bool Console::hasCommand(std::string_view name) const {
    return commands_.contains(std::string(name));
}

bool Console::getBool(std::string_view name, bool fallback) const {
    const auto it = cvars_.find(std::string(name));
    if (it == cvars_.end()) {
        return fallback;
    }
    if (const auto* v = std::get_if<bool>(&it->second.value)) {
        return *v;
    }
    return fallback;
}

i32 Console::getInt(std::string_view name, i32 fallback) const {
    const auto it = cvars_.find(std::string(name));
    if (it == cvars_.end()) {
        return fallback;
    }
    if (const auto* v = std::get_if<i32>(&it->second.value)) {
        return *v;
    }
    return fallback;
}

f32 Console::getFloat(std::string_view name, f32 fallback) const {
    const auto it = cvars_.find(std::string(name));
    if (it == cvars_.end()) {
        return fallback;
    }
    if (const auto* v = std::get_if<f32>(&it->second.value)) {
        return *v;
    }
    return fallback;
}

std::string Console::getString(std::string_view name, std::string_view fallback) const {
    const auto it = cvars_.find(std::string(name));
    if (it == cvars_.end()) {
        return std::string(fallback);
    }
    if (const auto* v = std::get_if<std::string>(&it->second.value)) {
        return *v;
    }
    return formatValue(it->second.value);
}

Result<> Console::assignValue(CVarEntry& entry, CVarValue next) {
    if (hasFlag(entry.flags, CVarFlags::ReadOnly)) {
        return fail("CVar '{}' is read-only", entry.name);
    }
    if (entry.value.index() != next.index()) {
        return fail("type mismatch for CVar '{}'", entry.name);
    }
    if (entry.value == next) {
        return {};
    }
    for (const auto& validate : entry.validators) {
        if (auto accepted = validate(next); !accepted) {
            return accepted;
        }
    }
    entry.value = std::move(next);
    for (const auto& cb : entry.listeners) {
        cb(entry.value);
    }
    return {};
}

Result<> Console::setBool(std::string_view name, bool value) {
    auto it = cvars_.find(std::string(name));
    if (it == cvars_.end()) {
        return fail("unknown CVar '{}'", name);
    }
    return assignValue(it->second, value);
}

Result<> Console::setInt(std::string_view name, i32 value) {
    auto it = cvars_.find(std::string(name));
    if (it == cvars_.end()) {
        return fail("unknown CVar '{}'", name);
    }
    return assignValue(it->second, value);
}

Result<> Console::setFloat(std::string_view name, f32 value) {
    auto it = cvars_.find(std::string(name));
    if (it == cvars_.end()) {
        return fail("unknown CVar '{}'", name);
    }
    return assignValue(it->second, value);
}

Result<> Console::setString(std::string_view name, std::string value) {
    auto it = cvars_.find(std::string(name));
    if (it == cvars_.end()) {
        return fail("unknown CVar '{}'", name);
    }
    return assignValue(it->second, std::move(value));
}

Result<> Console::reset(std::string_view name) {
    auto it = cvars_.find(std::string(name));
    if (it == cvars_.end()) {
        return fail("unknown CVar '{}'", name);
    }
    return assignValue(it->second, it->second.defaultValue);
}

void Console::resetAll() {
    for (auto& [_, entry] : cvars_) {
        if (!hasFlag(entry.flags, CVarFlags::ReadOnly)) {
            (void)assignValue(entry, entry.defaultValue);
        }
    }
}

Result<std::string> Console::execute(std::string_view line) {
    const std::vector<std::string> tokens = tokenize(line);
    if (tokens.empty()) {
        return std::string{};
    }
    const std::string& head = tokens[0];

    if (head == "help") {
        const std::string_view prefix = tokens.size() > 1 ? std::string_view(tokens[1]) : std::string_view{};
        const std::vector<std::string> names = complete(prefix);
        std::ostringstream oss;
        for (const std::string& n : names) {
            if (const auto it = cvars_.find(n); it != cvars_.end()) {
                oss << n << " = " << formatValue(it->second.value);
                if (!it->second.description.empty()) {
                    oss << "  (" << it->second.description << ")";
                }
                oss << '\n';
            } else if (const auto cit = commands_.find(n); cit != commands_.end()) {
                oss << n << " [cmd]";
                if (!cit->second.description.empty()) {
                    oss << "  (" << cit->second.description << ")";
                }
                oss << '\n';
            }
        }
        return oss.str();
    }

    if (head == "reset" && tokens.size() == 2) {
        if (const auto r = reset(tokens[1]); !r) {
            return std::unexpected(r.error());
        }
        return tokens[1] + " = " + formatValue(cvars_.at(tokens[1]).value);
    }

    if (const auto cit = commands_.find(head); cit != commands_.end()) {
        std::vector<std::string_view> args;
        args.reserve(tokens.size() - 1);
        for (usize i = 1; i < tokens.size(); ++i) {
            args.emplace_back(tokens[i]);
        }
        return cit->second.callback(args);
    }

    auto vit = cvars_.find(head);
    if (vit == cvars_.end()) {
        return fail("unknown console command or CVar '{}'", head);
    }

    CVarEntry& entry = vit->second;
    if (tokens.size() == 1) {
        return entry.name + " = " + formatValue(entry.value);
    }

    const std::string& arg = tokens[1];
    Result<> res;
    if (std::holds_alternative<bool>(entry.value)) {
        const std::string low = toLower(arg);
        if (low == "1" || low == "true" || low == "on") {
            res = assignValue(entry, true);
        } else if (low == "0" || low == "false" || low == "off") {
            res = assignValue(entry, false);
        } else {
            return fail("expected boolean value for '{}'", entry.name);
        }
    } else if (std::holds_alternative<i32>(entry.value)) {
        i32 parsed = 0;
        const auto [ptr, ec] = std::from_chars(arg.data(), arg.data() + arg.size(), parsed);
        if (ec != std::errc{} || ptr != arg.data() + arg.size()) {
            return fail("expected integer value for '{}'", entry.name);
        }
        res = assignValue(entry, parsed);
    } else if (std::holds_alternative<f32>(entry.value)) {
        f32 parsed = 0.0f;
        const auto [ptr, ec] = std::from_chars(arg.data(), arg.data() + arg.size(), parsed);
        if (ec != std::errc{} || ptr != arg.data() + arg.size() || !std::isfinite(parsed)) {
            return fail("expected float value for '{}'", entry.name);
        }
        res = assignValue(entry, parsed);
    } else {
        res = assignValue(entry, arg);
    }

    if (!res) {
        return std::unexpected(res.error());
    }
    return entry.name + " = " + formatValue(entry.value);
}

std::vector<std::string> Console::complete(std::string_view prefix) const {
    std::vector<std::string> result;
    for (const auto& [name, _] : cvars_) {
        if (name.starts_with(prefix)) {
            result.push_back(name);
        }
    }
    for (const auto& [name, _] : commands_) {
        if (name.starts_with(prefix)) {
            result.push_back(name);
        }
    }
    std::sort(result.begin(), result.end());
    return result;
}

}  // namespace phi
