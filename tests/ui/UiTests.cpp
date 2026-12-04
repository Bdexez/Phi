#include <phi/ui/Inspector.hpp>
#include <phi/ui/Ui.hpp>

#include <gtest/gtest.h>

#include <format>
#include <vector>

using namespace phi;

namespace {

/// One frame of a panel at (10, 10), 200 wide: a button, a checkbox and a
/// slider, in rows 20 high with 6 of padding after a 20-high title.
struct Panel {
    ui::Context context;
    render::DebugDraw draw;
    bool clicked = false;
    bool toggled = false;
    bool slid = false;
    bool flag = false;
    f32 value = 0.0f;

    void frame(const ui::Input& input) {
        draw.clear();
        context.begin(input, draw);
        context.panel("Tools", Vec2(10.0f), 200.0f);
        clicked = context.button("go");
        toggled = context.checkbox("flag", flag);
        slid = context.slider("amount", value, 0.0f, 10.0f);
        context.endPanel();
        context.end();
    }
};

// Rows: title 10-30, button 36-56, checkbox 62-82, slider 88-108; widgets
// span x 16-204.
constexpr f32 kButtonY = 46.0f;
constexpr f32 kCheckboxY = 72.0f;
constexpr f32 kSliderY = 98.0f;

ui::Input at(f32 x, f32 y, bool down = false, bool pressed = false, bool released = false) {
    return {Vec2(x, y), down, pressed, released};
}

}  // namespace

TEST(Ui, ButtonsClickOnReleaseOverThem) {
    Panel panel;
    panel.frame(at(100, kButtonY));
    panel.frame(at(100, kButtonY, true, true));
    EXPECT_FALSE(panel.clicked);  // not yet: on release
    panel.frame(at(100, kButtonY, false, false, true));
    EXPECT_TRUE(panel.clicked);
    panel.frame(at(100, kButtonY));
    EXPECT_FALSE(panel.clicked);  // once

    // Pressed on it, released elsewhere: no click.
    panel.frame(at(100, kButtonY, true, true));
    panel.frame(at(300, kButtonY, false, false, true));
    EXPECT_FALSE(panel.clicked);
}

TEST(Ui, CheckboxesToggleAndSlidersFollowTheDrag) {
    Panel panel;
    panel.frame(at(30, kCheckboxY, true, true));
    panel.frame(at(30, kCheckboxY, false, false, true));
    EXPECT_TRUE(panel.toggled);
    EXPECT_TRUE(panel.flag);
    panel.frame(at(30, kCheckboxY, true, true));
    panel.frame(at(30, kCheckboxY, false, false, true));
    EXPECT_FALSE(panel.flag);

    // Press at a quarter of the track (x 16-204): 2.5; drag past its end,
    // even off the panel: clamped to 10.
    panel.frame(at(16.0f + 188.0f * 0.25f, kSliderY, true, true));
    EXPECT_TRUE(panel.slid);
    EXPECT_NEAR(panel.value, 2.5f, 1e-4f);
    panel.frame(at(400, 300, true));
    EXPECT_FLOAT_EQ(panel.value, 10.0f);
    EXPECT_TRUE(panel.context.wantsPointer());  // still dragging, off the panel
    panel.frame(at(400, 300, false, false, true));
    panel.frame(at(400, 300));
    EXPECT_FALSE(panel.context.wantsPointer());
    EXPECT_FLOAT_EQ(panel.value, 10.0f);  // let go: it stays

    // Hovering a widget's row of another panel does nothing to these.
    panel.frame(at(100, kSliderY));
    EXPECT_FALSE(panel.slid);
    EXPECT_TRUE(panel.context.wantsPointer());  // over the panel
}

TEST(Ui, PanelsDrawTheirBackgroundUnderTheirWidgets) {
    Panel panel;
    panel.frame(at(-1, -1));
    // First frame: the height is not known yet.
    const usize first = panel.draw.overlayTriangles().size();
    panel.frame(at(-1, -1));
    ASSERT_EQ(panel.draw.overlayTriangles().size(), first + 6);  // plus the background
    // The background is the first rectangle, spanning the whole panel.
    const auto& background = panel.draw.overlayTriangles();
    EXPECT_EQ(background[0].position, Vec3(10.0f, 10.0f, 0.0f));
    EXPECT_EQ(background[2].position, Vec3(210.0f, 10.0f + 20.0f + 6.0f + 3.0f * 26.0f, 0.0f));
    EXPECT_FALSE(panel.draw.overlayVertices().empty());  // text
}

TEST(Ui, InspectorEditsReflectedPropertiesAndCyclesEnums) {
    enum class Mode : u8 { Fast, Quality };
    struct Target {
        bool enabled = false;
        f32 exposure = 1.0f;
        Mode mode = Mode::Fast;
    };

    reflect::TypeRegistry registry;
    registry.registerType<Target>("Target")
        .property("enabled", &Target::enabled)
        .property("exposure", &Target::exposure)
        .range(0.0, 4.0)
        .property("mode", &Target::mode)
        .enumValue("Fast", Mode::Fast)
        .enumValue("Quality", Mode::Quality);

    ui::Context ctx;
    render::DebugDraw draw;
    Target target;

    const auto runFrame = [&](const ui::Input& input) {
        draw.clear();
        ctx.begin(input, draw);
        ctx.panel("Details", Vec2(10.0f), 200.0f);
        const bool dirty = ui::inspect(ctx, registry, target);
        ctx.endPanel();
        ctx.end();
        return dirty;
    };

    // Row 0 (y 36-56): checkbox "enabled"
    EXPECT_FALSE(runFrame(at(30, 46, true, true)));
    EXPECT_TRUE(runFrame(at(30, 46, false, false, true)));
    EXPECT_TRUE(target.enabled);

    // Row 1 (y 62-82): slider "exposure" in [0, 4]; halfway across x 16-204 -> 2.0
    EXPECT_TRUE(runFrame(at(16.0f + 188.0f * 0.5f, 72, true, true)));
    EXPECT_NEAR(target.exposure, 2.0f, 1e-3f);
    EXPECT_FALSE(runFrame(at(16.0f + 188.0f * 0.5f, 72, false, false, true)));

    // Row 2 (y 88-108): enum cycle button "mode: Fast" -> clicks to Quality
    EXPECT_FALSE(runFrame(at(100, 98, true, true)));
    EXPECT_TRUE(runFrame(at(100, 98, false, false, true)));
    EXPECT_EQ(target.mode, Mode::Quality);
}

TEST(Ui, TallPanelsScrollWithTheWheel) {
    ui::Context context;
    render::DebugDraw draw;
    std::vector<f32> values(10, 0.0f);
    const auto frame = [&](const ui::Input& input) {
        bool changed = false;
        draw.clear();
        context.begin(input, draw);
        // Ten sliders (26 each under a 26 title) in at most 120: three fit.
        context.panel("Long", Vec2(10.0f), 200.0f, 120.0f);
        for (usize i = 0; i < values.size(); ++i) {
            changed |= context.slider(std::format("value {}", i), values[i], 0.0f, 1.0f);
        }
        context.endPanel();
        context.end();
        return changed;
    };
    frame(at(-1, -1));
    // Below the panel's 120: not there, even where the 5th slider would be.
    frame(at(100, 36.0f + 4.0f * 26.0f + 10.0f, true, true));
    EXPECT_EQ(values[4], 0.0f);
    frame(at(100, 300, false, false, true));

    // Two wheel steps down over the panel: six rows further.
    ui::Input wheel = at(100, 60);
    wheel.scroll = -2.0f;
    frame(wheel);
    frame(at(-1, -1));
    // The first row in sight is now the 7th slider: pressing at its place
    // sets it, not the 1st.
    frame(at(200, 46, true, true));
    EXPECT_GT(values[6], 0.9f);
    EXPECT_EQ(values[0], 0.0f);
    frame(at(200, 46, false, false, true));

    // Never past the end (scrolled 286 - 120 = 166): the last slider ends
    // at the panel's bottom, rows 104-124.
    wheel.scroll = -10.0f;
    frame(wheel);
    frame(at(-1, -1));
    frame(at(200, 114, true, true));
    EXPECT_GT(values[9], 0.9f);
}
