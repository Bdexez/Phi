#include <phi/core/TimerManager.hpp>

#include <algorithm>
#include <cmath>

namespace phi {
namespace {

/// Deadlines within this of the clock count as reached: summing frame
/// deltas leaves rounding error (0.25 - 5 x 0.05 is 1.4e-17, not 0), and a
/// timer must not slip a whole frame for it.
constexpr f64 kDueTolerance = 1e-9;

}  // namespace

TimerHandle TimerManager::setTimer(f64 rateSeconds, Callback callback, bool loop, f64 firstDelay) {
    if (!callback) {
        return {};
    }
    const f64 rate = std::isfinite(rateSeconds) ? std::max(rateSeconds, 0.0) : 0.0;
    const f64 delay = (firstDelay >= 0.0 && std::isfinite(firstDelay)) ? firstDelay : rate;

    TimerEntry entry;
    entry.rate = rate;
    entry.remaining = delay;
    entry.cycleDuration = delay;
    entry.loop = loop && rate > 0.0;
    entry.paused = false;
    entry.callback = std::move(callback);

    const TimerHandle handle = timers_.insert(std::move(entry));
    activeHandles_.push_back(handle);
    return handle;
}

bool TimerManager::clearTimer(TimerHandle handle) {
    return timers_.take(handle).has_value();
}

bool TimerManager::pauseTimer(TimerHandle handle) {
    if (TimerEntry* entry = timers_.get(handle)) {
        entry->paused = true;
        return true;
    }
    return false;
}

bool TimerManager::resumeTimer(TimerHandle handle) {
    if (TimerEntry* entry = timers_.get(handle)) {
        entry->paused = false;
        return true;
    }
    return false;
}

bool TimerManager::isActive(TimerHandle handle) const {
    return timers_.get(handle) != nullptr;
}

bool TimerManager::isPaused(TimerHandle handle) const {
    const TimerEntry* entry = timers_.get(handle);
    return entry != nullptr && entry->paused;
}

f64 TimerManager::remainingTime(TimerHandle handle) const {
    const TimerEntry* entry = timers_.get(handle);
    return entry != nullptr ? std::max(entry->remaining, 0.0) : 0.0;
}

f64 TimerManager::elapsedTime(TimerHandle handle) const {
    const TimerEntry* entry = timers_.get(handle);
    if (entry == nullptr) {
        return 0.0;
    }
    return std::max(entry->cycleDuration - entry->remaining, 0.0);
}

void TimerManager::tick(f64 deltaSeconds) {
    if (!std::isfinite(deltaSeconds) || deltaSeconds < 0.0) {
        return;
    }

    // Snapshot handles so callbacks can safely mutate timers_ and activeHandles_.
    std::vector<TimerHandle> snapshot;
    snapshot.reserve(activeHandles_.size());
    for (const TimerHandle handle : activeHandles_) {
        if (timers_.get(handle) != nullptr) {
            snapshot.push_back(handle);
        }
    }

    for (const TimerHandle handle : snapshot) {
        TimerEntry* entry = timers_.get(handle);
        if (entry == nullptr || entry->paused) {
            continue;
        }
        entry->remaining -= deltaSeconds;
        if (entry->remaining > kDueTolerance) {
            continue;
        }

        if (!entry->loop) {
            // Take ownership before invoking so self-clear or re-scheduling is safe.
            auto taken = timers_.take(handle);
            if (taken && taken->callback) {
                taken->callback();
            }
            continue;
        }

        // Looping timer: fire once per elapsed interval (capped to avoid runaway
        // loops on huge hitches), re-checking validity before each invocation.
        constexpr int kMaxFiresPerTick = 16;
        int fired = 0;
        while (fired < kMaxFiresPerTick) {
            TimerEntry* current = timers_.get(handle);
            if (current == nullptr || current->paused || current->remaining > kDueTolerance) {
                break;
            }
            current->remaining += current->rate;
            current->cycleDuration = current->rate;
            Callback cb = current->callback;
            ++fired;
            if (cb) {
                cb();
            }
        }
        if (TimerEntry* current = timers_.get(handle); current != nullptr && current->remaining < 0.0) {
            current->remaining = std::fmod(current->remaining, current->rate);
            if (current->remaining < 0.0) {
                current->remaining += current->rate;
            }
        }
    }

    // Compact dead handles out of activeHandles_.
    std::erase_if(activeHandles_, [this](TimerHandle h) { return timers_.get(h) == nullptr; });
}

void TimerManager::clearAll() {
    timers_.clear();
    activeHandles_.clear();
}

}  // namespace phi
