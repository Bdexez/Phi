#pragma once

#include <phi/core/Scheduler.hpp>
#include <phi/render/DebugDraw.hpp>
#include <phi/rhi/Types.hpp>

#include <array>
#include <map>
#include <string>
#include <vector>

namespace phi::ui {

/// On-screen timings, UE5's `stat unit`, `stat gpu` and `stat tasks`: in
/// the top-right corner, smoothed so they can be read while they change.
///
///   - Unit: the frame's wall-clock time (with frames per second and the
///     slowest of the last two seconds, to see hitches), the CPU time of
///     the game (Input to PostUpdate) and of rendering (PreRender to
///     PostRender), the GPU's time, draws and triangles
///   - Gpu: the GPU time of each render pass
///   - Tasks: the engine tasks that take the most CPU time
///
/// Applications toggle them with the `stat` console command.
class StatsOverlay {
public:
    enum class Group : u8 { Unit, Gpu, Tasks, Count };

    /// One frame's measurements.
    struct Frame {
        f64 frameMs = 0.0;
        f64 gameMs = 0.0;
        f64 renderMs = 0.0;
        /// The GPU's time for the whole frame (its depth-0 timings); 0 when
        /// the device does not measure it.
        f64 gpuMs = 0.0;
        rhi::FrameStats draws;
        std::vector<rhi::GpuTiming> gpu;
        std::vector<TaskStats> tasks;
    };

    /// Shows or hides a group; returns whether it is shown now.
    bool toggle(Group group);
    void show(Group group, bool shown) { shown_[static_cast<usize>(group)] = shown; }
    void hideAll() { shown_.fill(false); }
    [[nodiscard]] bool shown(Group group) const { return shown_[static_cast<usize>(group)]; }
    [[nodiscard]] bool any() const;

    /// Folds a frame's measurements into the smoothed ones.
    void add(const Frame& frame);

    /// The text drawn, line by line, for the groups shown.
    [[nodiscard]] std::vector<std::string> lines() const;
    /// Draws the lines in the top-right corner of a `width` x `height` image.
    void draw(render::DebugDraw& draw, f32 width, f32 height) const;

    /// Weight of each new frame in the smoothed values.
    static constexpr f64 kSmoothing = 0.08;
    static constexpr usize kHistory = 120;  ///< Frames kept for the slowest one.
    static constexpr usize kMaxTasks = 8;
    static constexpr f32 kTextHeight = 11.0f;
    static constexpr f32 kLineHeight = 15.0f;

private:
    struct Smoothed {
        f64 value = 0.0;
        bool seen = false;
        void add(f64 sample);
    };

    std::array<bool, static_cast<usize>(Group::Count)> shown_{};
    Smoothed frame_;
    Smoothed game_;
    Smoothed render_;
    Smoothed gpu_;
    std::array<f64, kHistory> history_{};  ///< Frame times, a ring.
    usize historyCount_ = 0;
    usize historyNext_ = 0;
    rhi::FrameStats draws_;
    /// By pass name, in the order last seen, with nesting.
    std::vector<std::pair<std::string, u32>> passOrder_;
    std::map<std::string, Smoothed> passes_;
    std::map<std::string, Smoothed> tasks_;
};

}  // namespace phi::ui
