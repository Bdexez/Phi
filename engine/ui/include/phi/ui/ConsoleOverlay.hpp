#pragma once

#include <phi/core/Console.hpp>
#include <phi/core/Log.hpp>
#include <phi/platform/Input.hpp>
#include <phi/render/DebugDraw.hpp>

#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace phi::ui {

/// The in-game console (UE5's ~ console): a strip across the top of the
/// screen showing the log and the results of what was typed, and a line to
/// type CVars and commands into.
///
///   - the toggle key (`~` / `²` position by default) opens and closes it,
///     Escape closes it
///   - Enter runs the line; Up / Down walk through the previous ones
///   - Tab completes the name being typed, as far as it is unambiguous,
///     and lists the candidates; matching names and current values are
///     shown under the line while typing
///
/// Feed it input with update() and draw it with draw() every frame; while
/// open(), the game should leave the keyboard alone (Application blocks its
/// InputActions).
class ConsoleOverlay {
public:
    enum class Tone : u8 { Input, Output, Info, Warning, Error };

    struct Line {
        std::string text;
        Tone tone = Tone::Output;
    };

    /// With `captureLog`, the engine's log (Info and above) shows in the
    /// console as it is written, from any thread.
    explicit ConsoleOverlay(Console& console, platform::Key toggleKey = platform::Key::GraveAccent,
                            bool captureLog = true);
    ~ConsoleOverlay();
    ConsoleOverlay(const ConsoleOverlay&) = delete;
    ConsoleOverlay& operator=(const ConsoleOverlay&) = delete;

    /// Reads this frame's keys and typed text. Returns whether it is open.
    bool update(const platform::InputState& input);
    /// Draws it on the overlay of a `width` x `height` pixel image, if open.
    void draw(render::DebugDraw& draw, f32 width, f32 height);

    [[nodiscard]] bool open() const { return open_; }
    void setOpen(bool open) { open_ = open; }

    /// Runs `line` as if typed and entered: echoed, executed, its result or
    /// error shown, and added to the history.
    void submit(std::string_view line);
    /// Completes the line being typed (what Tab does).
    void complete();

    [[nodiscard]] std::string_view input() const { return input_; }
    void setInput(std::string_view text) { input_ = text; }
    /// Everything shown, oldest first (bounded to kMaxLines).
    [[nodiscard]] std::vector<Line> lines() const;
    [[nodiscard]] const std::vector<std::string>& history() const { return history_; }
    /// Up to kMaxSuggestions names matching what is being typed.
    [[nodiscard]] std::vector<std::string> suggestions() const;

    void print(std::string_view text, Tone tone = Tone::Output);

    static constexpr usize kMaxLines = 256;
    static constexpr usize kMaxSuggestions = 6;
    static constexpr f32 kTextHeight = 11.0f;
    static constexpr f32 kLineHeight = 16.0f;

private:
    void browseHistory(i32 step);

    Console* console_;
    platform::Key toggleKey_;
    bool open_ = false;
    std::string input_;
    std::vector<std::string> history_;
    usize historyCursor_ = 0;  ///< history_.size() when not browsing.

    // Written by the log sink, from any thread.
    mutable std::mutex linesMutex_;
    std::deque<Line> lines_;
    u32 logSink_ = 0;
};

}  // namespace phi::ui
