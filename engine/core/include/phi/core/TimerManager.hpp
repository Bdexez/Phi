#pragma once

#include <phi/core/Handle.hpp>
#include <phi/core/Types.hpp>

#include <functional>
#include <vector>

namespace phi {

/// Generational handle identifying a scheduled timer in a TimerManager.
using TimerHandle = Handle<struct TimerTag>;

/// UE5-inspired handle-based timer scheduler (FTimerManager pattern).
/// Supports one-shot and looping timers, custom initial delays, pause/resume,
/// remaining/elapsed time queries, and full re-entrancy (callbacks may safely
/// schedule, pause, or cancel timers including themselves).
class TimerManager {
public:
    using Callback = std::function<void()>;

    /// Schedules a timer firing after `rateSeconds` (or `firstDelay` if >= 0).
    /// Looping timers repeat every `rateSeconds` until cleared.
    [[nodiscard]] TimerHandle setTimer(f64 rateSeconds, Callback callback, bool loop = false,
                                       f64 firstDelay = -1.0);

    /// Cancels an active timer. Returns true if the handle was valid and removed.
    bool clearTimer(TimerHandle handle);

    /// Pauses or resumes an active timer. Returns true if the handle was valid.
    bool pauseTimer(TimerHandle handle);
    bool resumeTimer(TimerHandle handle);

    [[nodiscard]] bool isActive(TimerHandle handle) const;
    [[nodiscard]] bool isPaused(TimerHandle handle) const;
    /// Seconds remaining until the next trigger (0 if invalid).
    [[nodiscard]] f64 remainingTime(TimerHandle handle) const;
    /// Seconds elapsed in the current cycle (0 if invalid).
    [[nodiscard]] f64 elapsedTime(TimerHandle handle) const;

    /// Advances all unpaused timers by `deltaSeconds` and executes any that
    /// expire. Re-entrant: callbacks may freely add, pause, or clear timers.
    void tick(f64 deltaSeconds);

    void clearAll();
    [[nodiscard]] usize activeCount() const { return timers_.size(); }

private:
    struct TimerEntry {
        f64 rate = 0.0;
        f64 remaining = 0.0;
        f64 cycleDuration = 0.0;
        bool loop = false;
        bool paused = false;
        Callback callback;
    };

    HandlePool<TimerEntry, TimerTag> timers_;
    std::vector<TimerHandle> activeHandles_;
};

}  // namespace phi
