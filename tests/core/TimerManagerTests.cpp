#include <phi/core/TimerManager.hpp>

#include <gtest/gtest.h>

using namespace phi;

TEST(TimerManager, OneShotLoopPauseAndReentrancyWork) {
    TimerManager timers;

    int oneShotCount = 0;
    const TimerHandle oneShot = timers.setTimer(0.5, [&] { ++oneShotCount; }, false);
    EXPECT_TRUE(timers.isActive(oneShot));
    EXPECT_NEAR(timers.remainingTime(oneShot), 0.5, 1e-6);

    timers.tick(0.2);
    EXPECT_EQ(oneShotCount, 0);
    EXPECT_NEAR(timers.remainingTime(oneShot), 0.3, 1e-6);
    EXPECT_NEAR(timers.elapsedTime(oneShot), 0.2, 1e-6);

    // Pause prevents progress; resume restores it.
    EXPECT_TRUE(timers.pauseTimer(oneShot));
    EXPECT_TRUE(timers.isPaused(oneShot));
    timers.tick(1.0);
    EXPECT_EQ(oneShotCount, 0);
    EXPECT_NEAR(timers.remainingTime(oneShot), 0.3, 1e-6);

    EXPECT_TRUE(timers.resumeTimer(oneShot));
    timers.tick(0.35);
    EXPECT_EQ(oneShotCount, 1);
    EXPECT_FALSE(timers.isActive(oneShot));

    // Looping timer with custom initial delay that self-cancels on the 3rd trigger
    // and schedules a follow-up timer inside its callback (re-entrancy test).
    int loopCount = 0;
    int followUpCount = 0;
    TimerHandle looper;
    looper = timers.setTimer(
        0.25,
        [&] {
            ++loopCount;
            if (loopCount == 3) {
                timers.clearTimer(looper);
                (void)timers.setTimer(0.1, [&] { ++followUpCount; }, false);
            }
        },
        true, 0.1);

    timers.tick(0.1);   // fires 1st time (initial delay 0.1)
    EXPECT_EQ(loopCount, 1);
    timers.tick(0.25);  // fires 2nd time
    EXPECT_EQ(loopCount, 2);
    timers.tick(0.25);  // fires 3rd time, self-cancels, schedules follow-up
    EXPECT_EQ(loopCount, 3);
    EXPECT_FALSE(timers.isActive(looper));
    EXPECT_EQ(followUpCount, 0);

    timers.tick(0.15);  // follow-up fires
    EXPECT_EQ(followUpCount, 1);
    EXPECT_EQ(timers.activeCount(), 0u);
}

TEST(TimerManager, FiresOnTheFrameItsDeadlineIsReachedDespiteRounding) {
    // Five 0.05 s frames make 0.25 s, but 0.25 - 5 x 0.05 is not exactly 0
    // in floating point: the one-shot used to fire a frame late.
    TimerManager timers;
    int oneShot = 0;
    int loops = 0;
    (void)timers.setTimer(0.25, [&] { ++oneShot; });
    (void)timers.setTimer(0.1, [&] { ++loops; }, true);
    for (int frame = 1; frame <= 5; ++frame) {
        timers.tick(0.05);
        EXPECT_EQ(oneShot, frame == 5 ? 1 : 0) << "frame " << frame;
        EXPECT_EQ(loops, frame / 2) << "frame " << frame;
    }
    // Sixty frames at 60 Hz are one second of looping at 0.1 s: ten fires,
    // each on its own frame.
    TimerManager sixty;
    int fires = 0;
    (void)sixty.setTimer(0.1, [&] { ++fires; }, true);
    for (int frame = 0; frame < 60; ++frame) {
        sixty.tick(1.0 / 60.0);
    }
    EXPECT_EQ(fires, 10);
}
