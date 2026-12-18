#include <phi/ui/ConsoleOverlay.hpp>

#include <algorithm>
#include <cmath>
#include <format>

namespace phi::ui {
namespace {

/// Removes the last UTF-8 character of `text`.
void popCharacter(std::string& text) {
    while (!text.empty()) {
        const auto byte = static_cast<unsigned char>(text.back());
        text.pop_back();
        if ((byte & 0xc0) != 0x80) {
            return;  // the first byte of a character (or plain ASCII)
        }
    }
}

/// The name being typed: the line's first word.
std::string_view firstWord(std::string_view line) {
    const usize start = line.find_first_not_of(' ');
    if (start == std::string_view::npos) {
        return {};
    }
    line.remove_prefix(start);
    return line.substr(0, line.find(' '));
}

Vec4 colorOf(ConsoleOverlay::Tone tone) {
    switch (tone) {
        case ConsoleOverlay::Tone::Input:
            return {0.55f, 0.85f, 1.0f, 1.0f};
        case ConsoleOverlay::Tone::Info:
            return {0.62f, 0.66f, 0.72f, 1.0f};
        case ConsoleOverlay::Tone::Warning:
            return {1.0f, 0.82f, 0.3f, 1.0f};
        case ConsoleOverlay::Tone::Error:
            return {1.0f, 0.42f, 0.38f, 1.0f};
        case ConsoleOverlay::Tone::Output:
            break;
    }
    return {0.92f, 0.94f, 0.96f, 1.0f};
}

}  // namespace

ConsoleOverlay::ConsoleOverlay(Console& console, platform::Key toggleKey, bool captureLog)
    : console_(&console), toggleKey_(toggleKey) {
    if (captureLog) {
        logSink_ = log::addSink([this](const log::Record& record) {
            if (record.level < log::Level::Info) {
                return;
            }
            const Tone tone = record.level >= log::Level::Error  ? Tone::Error
                              : record.level == log::Level::Warn ? Tone::Warning
                                                                 : Tone::Info;
            print(std::format("{}: {}", record.category, record.message), tone);
        });
    }
}

ConsoleOverlay::~ConsoleOverlay() {
    if (logSink_ != 0) {
        log::removeSink(logSink_);
    }
}

bool ConsoleOverlay::update(const platform::InputState& input) {
    using platform::Key;
    if (input.keyPressed(toggleKey_)) {
        open_ = !open_;
        return open_;  // the toggle key's own character is not typed
    }
    if (!open_) {
        return false;
    }
    if (input.keyPressed(Key::Escape)) {
        open_ = false;
        return false;
    }
    input_ += input.typedText();
    if (input.keyRepeated(Key::Backspace)) {
        popCharacter(input_);
    }
    if (input.keyPressed(Key::Tab)) {
        complete();
    }
    if (input.keyRepeated(Key::Up)) {
        browseHistory(-1);
    }
    if (input.keyRepeated(Key::Down)) {
        browseHistory(1);
    }
    if (input.keyPressed(Key::Enter)) {
        const std::string line = std::move(input_);
        input_.clear();
        submit(line);
    }
    return open_;
}

void ConsoleOverlay::submit(std::string_view line) {
    const usize start = line.find_first_not_of(' ');
    if (start == std::string_view::npos) {
        return;
    }
    line.remove_prefix(start);
    line = line.substr(0, line.find_last_not_of(' ') + 1);
    print(std::format("> {}", line), Tone::Input);
    if (history_.empty() || history_.back() != line) {
        history_.emplace_back(line);
    }
    historyCursor_ = history_.size();

    const auto result = console_->execute(line);
    if (!result) {
        print(result.error().message, Tone::Error);
        return;
    }
    std::string_view text = *result;
    while (!text.empty()) {
        const usize end = std::min(text.find('\n'), text.size());
        print(text.substr(0, end));
        text.remove_prefix(std::min(end + 1, text.size()));
    }
}

void ConsoleOverlay::complete() {
    const std::string_view typed = firstWord(input_);
    if (typed.empty() || input_.find(' ', input_.find_first_not_of(' ')) != std::string::npos) {
        return;  // nothing typed, or already past the name
    }
    const std::vector<std::string> candidates = console_->complete(typed);
    if (candidates.empty()) {
        return;
    }
    if (candidates.size() == 1) {
        input_ = candidates.front() + " ";
        return;
    }
    // As far as every candidate agrees, then list them.
    std::string common = candidates.front();
    for (const std::string& candidate : candidates) {
        usize same = 0;
        while (same < common.size() && same < candidate.size() && common[same] == candidate[same]) {
            ++same;
        }
        common.resize(same);
    }
    input_ = common;
    for (const std::string& candidate : candidates) {
        print(console_->hasCVar(candidate) ? std::format("  {} = {}", candidate, console_->getString(candidate))
                                           : std::format("  {}", candidate),
              Tone::Info);
    }
}

std::vector<std::string> ConsoleOverlay::suggestions() const {
    const std::string_view typed = firstWord(input_);
    if (typed.empty()) {
        return {};
    }
    std::vector<std::string> names = console_->complete(typed);
    if (names.size() > kMaxSuggestions) {
        names.resize(kMaxSuggestions);
    }
    return names;
}

void ConsoleOverlay::browseHistory(i32 step) {
    if (history_.empty()) {
        return;
    }
    if (step < 0) {
        historyCursor_ = historyCursor_ > 0 ? historyCursor_ - 1 : 0;
    } else if (historyCursor_ < history_.size()) {
        ++historyCursor_;
    }
    input_ = historyCursor_ < history_.size() ? history_[historyCursor_] : std::string();
}

void ConsoleOverlay::print(std::string_view text, Tone tone) {
    const std::scoped_lock lock(linesMutex_);
    lines_.push_back({std::string(text), tone});
    while (lines_.size() > kMaxLines) {
        lines_.pop_front();
    }
}

std::vector<ConsoleOverlay::Line> ConsoleOverlay::lines() const {
    const std::scoped_lock lock(linesMutex_);
    return {lines_.begin(), lines_.end()};
}

void ConsoleOverlay::draw(render::DebugDraw& draw, f32 width, f32 height) {
    if (!open_) {
        return;
    }
    constexpr f32 kMargin = 8.0f;
    const f32 bottom = std::max(std::round(height * 0.45f), kLineHeight * 4.0f);
    draw.screenRect({0.0f, 0.0f}, {width, bottom}, {0.01f, 0.012f, 0.02f, 0.95f});
    draw.screenRect({0.0f, bottom}, {width, bottom + 2.0f}, {0.35f, 0.6f, 0.95f, 1.0f});

    // The line being typed, at the bottom, with a caret.
    const f32 inputTop = bottom - kLineHeight - 2.0f;
    draw.screenRect({0.0f, inputTop - 3.0f}, {width, bottom}, {0.04f, 0.05f, 0.09f, 1.0f});
    const std::string prompt = std::format("> {}", input_);
    draw.screenText({kMargin, inputTop}, prompt, kTextHeight, colorOf(Tone::Input));
    const f32 caretX = kMargin + render::DebugDraw::textWidth(prompt, kTextHeight) + 3.0f;
    draw.screenRect({caretX, inputTop}, {caretX + 7.0f, inputTop + kTextHeight}, {0.55f, 0.85f, 1.0f, 0.8f});

    // Output, newest at the bottom, as many lines as fit.
    const std::vector<Line> shown = lines();
    f32 y = inputTop - 6.0f - kLineHeight;
    for (auto it = shown.rbegin(); it != shown.rend() && y >= kMargin * 0.5f; ++it, y -= kLineHeight) {
        draw.screenText({kMargin, y}, it->text, kTextHeight, colorOf(it->tone));
    }

    // Names matching what is typed, with their values, under the console.
    const std::vector<std::string> names = suggestions();
    if (names.empty()) {
        return;
    }
    f32 widest = 0.0f;
    std::vector<std::string> entries;
    for (const std::string& name : names) {
        entries.push_back(console_->hasCVar(name) ? std::format("{} = {}", name, console_->getString(name)) : name);
        widest = std::max(widest, render::DebugDraw::textWidth(entries.back(), kTextHeight));
    }
    const f32 top = bottom + 4.0f;
    draw.screenRect({kMargin, top}, {kMargin * 3.0f + widest, top + kLineHeight * static_cast<f32>(entries.size()) + 4.0f},
                    {0.02f, 0.025f, 0.045f, 0.95f});
    for (usize i = 0; i < entries.size(); ++i) {
        draw.screenText({kMargin * 2.0f, top + 4.0f + kLineHeight * static_cast<f32>(i)}, entries[i], kTextHeight,
                        colorOf(Tone::Output));
    }
}

}  // namespace phi::ui
