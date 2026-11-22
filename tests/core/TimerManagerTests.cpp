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
