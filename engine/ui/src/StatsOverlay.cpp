#include <phi/ui/StatsOverlay.hpp>

#include <algorithm>
#include <format>

namespace phi::ui {
namespace {

std::string count(u64 value) {
    if (value >= 1'000'000) {
        return std::format("{:.1f}M", static_cast<f64>(value) / 1e6);
    }
    if (value >= 10'000) {
        return std::format("{:.1f}K", static_cast<f64>(value) / 1e3);
    }
    return std::format("{}", value);
}

/// Green within a 60 Hz frame, yellow within 30 Hz, red beyond.
Vec4 budgetColor(f64 milliseconds) {
    if (milliseconds <= 1000.0 / 60.0 + 0.5) {
        return {0.55f, 0.95f, 0.55f, 1.0f};
    }
    if (milliseconds <= 1000.0 / 30.0 + 0.5) {
        return {1.0f, 0.85f, 0.35f, 1.0f};
    }
    return {1.0f, 0.45f, 0.4f, 1.0f};
}

}  // namespace

void StatsOverlay::Smoothed::add(f64 sample) {
    value = seen ? value + (sample - value) * kSmoothing : sample;
    seen = true;
}

bool StatsOverlay::toggle(Group group) {
    bool& shown = shown_[static_cast<usize>(group)];
    shown = !shown;
    return shown;
}

bool StatsOverlay::any() const {
    return std::ranges::any_of(shown_, [](bool shown) { return shown; });
}

void StatsOverlay::add(const Frame& frame) {
    frame_.add(frame.frameMs);
    game_.add(frame.gameMs);
    render_.add(frame.renderMs);
    gpu_.add(frame.gpuMs);
    history_[historyNext_] = frame.frameMs;
    historyNext_ = (historyNext_ + 1) % kHistory;
    historyCount_ = std::min(historyCount_ + 1, kHistory);
    draws_ = frame.draws;

    if (!frame.gpu.empty()) {
        passOrder_.clear();
        for (const rhi::GpuTiming& timing : frame.gpu) {
            passOrder_.emplace_back(timing.name, timing.depth);
            passes_[timing.name].add(timing.milliseconds);
        }
    }
    for (const TaskStats& task : frame.tasks) {
        tasks_[task.name].add(task.lastMs);
    }
}

std::vector<std::string> StatsOverlay::lines() const {
    std::vector<std::string> text;
    if (shown(Group::Unit)) {
        const f64 slowest = *std::max_element(history_.begin(), history_.begin() + static_cast<std::ptrdiff_t>(
                                                                                     std::max<usize>(historyCount_, 1)));
        const f64 fps = frame_.value > 0.0 ? 1000.0 / frame_.value : 0.0;
        text.push_back(std::format("FRAME  {:6.2f} MS  {:.0f} FPS  MAX {:.1f}", frame_.value, fps, slowest));
        text.push_back(std::format("GAME   {:6.2f} MS", game_.value));
        text.push_back(std::format("RENDER {:6.2f} MS", render_.value));
        text.push_back(gpu_.value > 0.0 ? std::format("GPU    {:6.2f} MS", gpu_.value) : std::string("GPU       -"));
        text.push_back(std::format("DRAWS {}  TRIS {}", draws_.drawCalls, count(draws_.triangles)));
    }
    if (shown(Group::Gpu)) {
        text.emplace_back(passOrder_.empty() ? "GPU PASSES: not measured" : "GPU PASSES");
        for (const auto& [name, depth] : passOrder_) {
            const auto found = passes_.find(name);
            text.push_back(std::format("{}{:<22}{:6.3f}", std::string(2 + depth * 2, ' '), name,
                                       found != passes_.end() ? found->second.value : 0.0));
        }
    }
    if (shown(Group::Tasks)) {
        std::vector<std::pair<f64, std::string>> slowest;
        for (const auto& [name, time] : tasks_) {
            slowest.emplace_back(time.value, name);
        }
        std::ranges::sort(slowest, std::greater<>());
        if (slowest.size() > kMaxTasks) {
            slowest.resize(kMaxTasks);
        }
        text.emplace_back("CPU TASKS");
        for (const auto& [milliseconds, name] : slowest) {
            text.push_back(std::format("  {:<24}{:6.3f}", name, milliseconds));
        }
    }
    return text;
}

void StatsOverlay::draw(render::DebugDraw& draw, f32 width, f32 /*height*/) const {
    const std::vector<std::string> text = lines();
    if (text.empty()) {
        return;
    }
    f32 widest = 0.0f;
    for (const std::string& line : text) {
        widest = std::max(widest, render::DebugDraw::textWidth(line, kTextHeight));
    }
    constexpr f32 kMargin = 8.0f;
    const f32 left = width - widest - kMargin * 3.0f;
    const f32 bottom = kMargin * 2.0f + kLineHeight * static_cast<f32>(text.size());
    // Nearly opaque: what the game drew there (a panel) must not show through.
    draw.screenRect({left, kMargin}, {width - kMargin, bottom}, {0.02f, 0.025f, 0.04f, 0.94f});
    for (usize i = 0; i < text.size(); ++i) {
        Vec4 color(0.9f, 0.94f, 1.0f, 1.0f);
        if (shown(Group::Unit) && i == 0) {
            color = budgetColor(frame_.value);
        }
        draw.screenText({left + kMargin, kMargin * 1.5f + kLineHeight * static_cast<f32>(i)}, text[i], kTextHeight,
                        color);
    }
}

}  // namespace phi::ui
