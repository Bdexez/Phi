#include <phi/ui/StatsOverlay.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <string>

using namespace phi;
using Group = ui::StatsOverlay::Group;

namespace {

bool contains(const std::vector<std::string>& lines, std::string_view text) {
    return std::ranges::any_of(lines, [&](const std::string& line) { return line.find(text) != std::string::npos; });
}

ui::StatsOverlay::Frame frameOf(f64 frameMs) {
    ui::StatsOverlay::Frame frame;
    frame.frameMs = frameMs;
    frame.gameMs = 2.0;
    frame.renderMs = 3.0;
    frame.gpuMs = 4.0;
    frame.draws.drawCalls = 18;
    frame.draws.triangles = 123456;
    frame.gpu = {{"frame", 0, 4.0}, {"shadows", 1, 1.5}, {"scene", 1, 2.0}};
    frame.tasks = {{"physics.step", Phase::FixedUpdate, 0.75, 0.7, 1}, {"app.update", Phase::Update, 0.25, 0.2, 1}};
    return frame;
}

}  // namespace

TEST(StatsOverlay, ShowsTheGroupsToggledOn) {
    ui::StatsOverlay stats;
    EXPECT_FALSE(stats.any());
    EXPECT_TRUE(stats.lines().empty());
    stats.add(frameOf(16.0));

    EXPECT_TRUE(stats.toggle(Group::Unit));
    auto lines = stats.lines();
    ASSERT_EQ(lines.size(), 5u);
    EXPECT_TRUE(lines[0].starts_with("FRAME   16.00 MS  62 FPS"));
    EXPECT_TRUE(contains(lines, "GAME     2.00 MS"));
    EXPECT_TRUE(contains(lines, "RENDER   3.00 MS"));
    EXPECT_TRUE(contains(lines, "GPU      4.00 MS"));
    EXPECT_TRUE(contains(lines, "DRAWS 18  TRIS 123.5K"));

    stats.toggle(Group::Gpu);
    stats.toggle(Group::Tasks);
    lines = stats.lines();
    EXPECT_TRUE(contains(lines, "GPU PASSES"));
    EXPECT_TRUE(contains(lines, "    shadows"));  // nested in "frame"
    EXPECT_TRUE(contains(lines, "CPU TASKS"));
    // The slowest task first.
    const auto physics = std::ranges::find_if(lines, [](const std::string& l) { return l.find("physics.step") != std::string::npos; });
    const auto update = std::ranges::find_if(lines, [](const std::string& l) { return l.find("app.update") != std::string::npos; });
    ASSERT_NE(physics, lines.end());
    ASSERT_NE(update, lines.end());
    EXPECT_LT(physics, update);

    EXPECT_FALSE(stats.toggle(Group::Unit));
    stats.hideAll();
    EXPECT_FALSE(stats.any());

    // Drawn in the top-right corner, on a background, text over it.
    stats.show(Group::Unit, true);
    render::DebugDraw draw;
    stats.draw(draw, 1280.0f, 720.0f);
    ASSERT_FALSE(draw.overlayTriangles().empty());
    ASSERT_FALSE(draw.overlayVertices().empty());
    for (const auto& vertex : draw.overlayVertices()) {
        EXPECT_GT(vertex.position.x, 700.0f);
        EXPECT_LT(vertex.position.x, 1280.0f);
    }
}

TEST(StatsOverlay, SmoothsTimingsButKeepsTheSlowestFrame) {
    ui::StatsOverlay stats;
    stats.show(Group::Unit, true);
    for (int i = 0; i < 200; ++i) {
        stats.add(frameOf(10.0));
    }
    stats.add(frameOf(50.0));  // one hitch
    const std::string first = stats.lines()[0];
    // The average barely moves; the slowest frame shows it.
    EXPECT_TRUE(first.starts_with("FRAME   13.20 MS")) << first;
    EXPECT_NE(first.find("MAX 50.0"), std::string::npos) << first;
    // Two seconds of frames later (at 60 Hz), it is forgotten.
    for (usize i = 0; i < ui::StatsOverlay::kHistory; ++i) {
        stats.add(frameOf(10.0));
    }
    EXPECT_NE(stats.lines()[0].find("MAX 10.0"), std::string::npos) << stats.lines()[0];
}
