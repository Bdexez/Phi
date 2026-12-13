#include <phi/core/Engine.hpp>

#include <gtest/gtest.h>

#include <chrono>
#include <limits>

#include <string>
#include <vector>

using namespace phi;

TEST(Engine, RunsPhasesInOrderEveryFrame) {
    Config config;
    config.set("engine.forced_delta", "0.1");      // deterministic time
    config.set("engine.fixed_timestep", "0.05");   // => 2 fixed steps per frame
    Engine engine(config);
    ASSERT_TRUE(engine.initialize().has_value());

    std::vector<std::string> trace;
    for (const Phase phase : {Phase::Render, Phase::Update, Phase::Input, Phase::FixedUpdate,
                              Phase::BeginFrame, Phase::EndFrame, Phase::PostUpdate}) {
        engine.scheduler().add(phase, "trace", [&trace, phase](const FrameTime&) {
            trace.emplace_back(phaseName(phase));
        });
    }

    engine.tick();
    EXPECT_EQ(trace, (std::vector<std::string>{"BeginFrame", "Input", "FixedUpdate", "FixedUpdate",
                                               "Update", "PostUpdate", "Render", "EndFrame"}));
}

TEST(Engine, ForcedDeltaDrivesFrameTime) {
    Config config;
    config.set("engine.forced_delta", "0.25");
    Engine engine(config);
    ASSERT_TRUE(engine.initialize().has_value());

    std::vector<FrameTime> seen;
    engine.scheduler().add(Phase::Update, "capture",
                           [&](const FrameTime& time) { seen.push_back(time); });
    engine.tick();
    engine.tick();

    ASSERT_EQ(seen.size(), 2u);
    EXPECT_DOUBLE_EQ(seen[0].delta, 0.25);
    EXPECT_DOUBLE_EQ(seen[1].elapsed, 0.5);
    EXPECT_EQ(seen[0].frame, 0u);
    EXPECT_EQ(seen[1].frame, 1u);
}

TEST(Engine, TheTimeScaleSlowsAndPausesGameTimeButNotRealTime) {
    Config config;
    config.set("engine.forced_delta", "0.5");
    config.set("engine.fixed_timestep", "0.25");
    config.set("engine.time_scale", "0.5");
    Engine engine(config);
    ASSERT_TRUE(engine.initialize().has_value());
    EXPECT_DOUBLE_EQ(engine.timeScale(), 0.5);

    FrameTime seen;
    int steps = 0;
    engine.scheduler().add(Phase::Update, "capture", [&](const FrameTime& time) { seen = time; });
    engine.scheduler().add(Phase::FixedUpdate, "count", [&](const FrameTime&) { ++steps; });

    // Half speed: 0.25 s of game time, one fixed step, 0.5 s of real time.
    engine.tick();
    EXPECT_DOUBLE_EQ(seen.delta, 0.25);
    EXPECT_DOUBLE_EQ(seen.unscaledDelta, 0.5);
    EXPECT_DOUBLE_EQ(seen.elapsed, 0.25);
    EXPECT_EQ(steps, 1);

    // Paused: no game time, no steps; real time goes on.
    engine.setTimeScale(0.0);
    engine.tick();
    EXPECT_DOUBLE_EQ(seen.delta, 0.0);
    EXPECT_DOUBLE_EQ(seen.unscaledDelta, 0.5);
    EXPECT_DOUBLE_EQ(seen.elapsed, 0.25);
    EXPECT_EQ(steps, 1);

    // Double speed: four steps in one frame.
    engine.setTimeScale(2.0);
    engine.tick();
    EXPECT_DOUBLE_EQ(seen.delta, 1.0);
    EXPECT_EQ(steps, 5);

    // Nonsense scales are refused.
    engine.setTimeScale(-3.0);
    EXPECT_DOUBLE_EQ(engine.timeScale(), 0.0);
    engine.setTimeScale(std::numeric_limits<f64>::quiet_NaN());
    EXPECT_DOUBLE_EQ(engine.timeScale(), 1.0);
}

TEST(Engine, FixedUpdateReceivesTheFixedStep) {
    Config config;
    // Values exactly representable in binary, so the accumulator is exact.
    config.set("engine.forced_delta", "0.375");
    config.set("engine.fixed_timestep", "0.25");
    Engine engine(config);
    ASSERT_TRUE(engine.initialize().has_value());

    int steps = 0;
    engine.scheduler().add(Phase::FixedUpdate, "count", [&](const FrameTime& time) {
        EXPECT_DOUBLE_EQ(time.delta, 0.25);
        ++steps;
    });

    // 0.375 s per frame with a 0.25 s step: 1 step, then 2 (0.125 s carried over).
    engine.tick();
    EXPECT_EQ(steps, 1);
    engine.tick();
    EXPECT_EQ(steps, 3);
}

TEST(Engine, FixedStepsAdvanceTheirOwnClock) {
    Config config;
    config.set("engine.forced_delta", "0.375");
    config.set("engine.fixed_timestep", "0.25");
    Engine engine(config);
    ASSERT_TRUE(engine.initialize().has_value());

    std::vector<FrameTime> fixed;
    std::vector<FrameTime> frames;
    engine.scheduler().add(Phase::FixedUpdate, "fixed",
                           [&](const FrameTime& time) { fixed.push_back(time); });
    engine.scheduler().add(Phase::Update, "frame",
                           [&](const FrameTime& time) { frames.push_back(time); });

    engine.tick();  // 0.375 s: one step, 0.125 s left over
    engine.tick();  // 0.750 s: two steps, nothing left over
    engine.tick();  // 1.125 s: one step, 0.125 s left over

    ASSERT_EQ(fixed.size(), 4u);
    for (usize i = 0; i < fixed.size(); ++i) {
        EXPECT_DOUBLE_EQ(fixed[i].elapsed, 0.25 * static_cast<f64>(i + 1));
        EXPECT_DOUBLE_EQ(fixed[i].fixedAlpha, 0.0);
    }

    ASSERT_EQ(frames.size(), 3u);
    EXPECT_DOUBLE_EQ(frames[0].fixedAlpha, 0.5);
    EXPECT_DOUBLE_EQ(frames[1].fixedAlpha, 0.0);
    EXPECT_DOUBLE_EQ(frames[2].fixedAlpha, 0.5);
}

TEST(Engine, DropsTheFixedBacklogWhenItCannotKeepUp) {
    Config config;
    config.set("engine.forced_delta", "1");
    config.set("engine.fixed_timestep", "0.0625");  // 16 steps per frame, cap is 8
    Engine engine(config);
    ASSERT_TRUE(engine.initialize().has_value());

    int steps = 0;
    FrameTime frame;
    engine.scheduler().add(Phase::FixedUpdate, "count", [&](const FrameTime&) { ++steps; });
    engine.scheduler().add(Phase::Update, "frame", [&](const FrameTime& time) { frame = time; });

    engine.tick();
    EXPECT_EQ(steps, 8);
    EXPECT_DOUBLE_EQ(frame.fixedAlpha, 0.0);
}

TEST(Engine, TheFixedStepCapIsConfigurable) {
    Config config;
    config.set("engine.forced_delta", "1");
    config.set("engine.fixed_timestep", "0.0625");  // 16 steps per frame
    config.set("engine.max_fixed_steps", "20");
    Engine engine(config);
    ASSERT_TRUE(engine.initialize().has_value());

    int steps = 0;
    engine.scheduler().add(Phase::FixedUpdate, "count", [&](const FrameTime&) { ++steps; });
    engine.tick();
    EXPECT_EQ(steps, 16);  // all of them fit under the cap
}

TEST(Engine, MaxFpsPacesFrames) {
    Config config;
    config.set("engine.max_fps", "100");  // 10 ms per frame
    Engine engine(config);
    ASSERT_TRUE(engine.initialize().has_value());

    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < 11; ++i) {  // the first frame starts at once
        engine.tick();
    }
    const auto elapsed = std::chrono::steady_clock::now() - start;
    EXPECT_GE(elapsed, std::chrono::milliseconds(95));
    EXPECT_LT(elapsed, std::chrono::milliseconds(400));  // generous for loaded machines
}

TEST(Engine, StopsOnRequestOrFrameLimit) {
    Config config;
    config.set("engine.max_frames", "5");
    Engine limited(config);
    ASSERT_TRUE(limited.initialize().has_value());
    limited.run();
    EXPECT_EQ(limited.time().frame, 5u);

    Engine engine;
    ASSERT_TRUE(engine.initialize().has_value());
    int frames = 0;
    engine.scheduler().add(Phase::Update, "quit", [&](const FrameTime&) {
        if (++frames == 3) {
            engine.requestExit();
        }
    });
    engine.run();
    EXPECT_EQ(frames, 3);
    EXPECT_TRUE(engine.exitRequested());
}

TEST(Engine, QueuedEventsAreFlushedDuringTheFrame) {
    struct Scored {
        int points;
    };
    Engine engine;
    ASSERT_TRUE(engine.initialize().has_value());

    int total = 0;
    const Subscription subscription =
        engine.events().subscribe<Scored>([&](const Scored& event) { total += event.points; });
    engine.scheduler().add(Phase::Update, "score",
                           [&](const FrameTime&) { engine.events().enqueue(Scored{10}); });

    engine.tick();
    EXPECT_EQ(total, 10);
}

TEST(Engine, PausedStepAdvancesExactlyOnceAndKeepsTheFractionalClock) {
    Config config;
    config.set("engine.fixed_timestep", "0.25");
    config.set("engine.forced_delta", "0.125");
    Engine engine(config);
    ASSERT_TRUE(engine.initialize());
    int steps = 0;
    engine.scheduler().add(Phase::FixedUpdate, "count", [&](const FrameTime&) { ++steps; });
    engine.tick();
    engine.setTimeScale(0);
    engine.requestStep();
    engine.requestStep();
    engine.tick();
    EXPECT_EQ(steps, 1);
    EXPECT_DOUBLE_EQ(engine.time().delta, 0.25);
    EXPECT_DOUBLE_EQ(engine.time().fixedAlpha, 1.0);
    engine.tick();
    EXPECT_EQ(steps, 1);
    EXPECT_DOUBLE_EQ(engine.time().delta, 0.0);
    EXPECT_DOUBLE_EQ(engine.time().fixedAlpha, 1.0);
    engine.requestStep();
    engine.setTimeScale(1);
    engine.tick();
    EXPECT_EQ(steps, 2);
    EXPECT_DOUBLE_EQ(engine.time().fixedAlpha, 0.0);
    EXPECT_DOUBLE_EQ(engine.time().elapsed, 0.5);
}
