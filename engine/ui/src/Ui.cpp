#include <phi/ui/Ui.hpp>

#include <algorithm>
#include <format>
#include <functional>

namespace phi::ui {

namespace {

constexpr Vec4 kBackground(0.05f, 0.06f, 0.08f, 0.85f);
constexpr Vec4 kTitle(0.16f, 0.3f, 0.55f, 0.95f);
constexpr Vec4 kWidget(0.18f, 0.2f, 0.25f, 1.0f);
constexpr Vec4 kHover(0.26f, 0.29f, 0.36f, 1.0f);
constexpr Vec4 kAccent(0.35f, 0.58f, 0.95f, 1.0f);
constexpr Vec4 kText(0.9f, 0.95f, 1.0f, 1.0f);

}  // namespace

Input fromInputState(const platform::InputState& input) {
    return {input.mousePosition(), input.mouseButtonDown(platform::MouseButton::Left),
            input.mouseButtonPressed(platform::MouseButton::Left),
            input.mouseButtonReleased(platform::MouseButton::Left), input.scrollDelta().y};
}

void Context::begin(const Input& input, render::DebugDraw& draw) {
    input_ = input;
    draw_ = &draw;
    lastPanels_ = std::move(panels_);
    panels_.clear();
}

void Context::end() {
    if (!input_.down) {
        active_ = 0;  // nothing is held any more
    }
    draw_ = nullptr;
}

u64 Context::idOf(std::string_view text) const {
    const u64 a = std::hash<std::string_view>{}(panel_);
    const u64 b = std::hash<std::string_view>{}(text);
    return (a ^ (b + 0x9e3779b97f4a7c15ull + (a << 6) + (a >> 2))) | 1ull;  // never 0
}

void Context::text(const Vec2& at, std::string_view content, const Vec4& color) {
    draw_->screenText(at, content, kTextHeight, color);
}

void Context::panel(std::string_view title, const Vec2& at, f32 width, f32 maxHeight) {
    panel_ = std::string(title);
    panelAt_ = at;
    panelWidth_ = width;
    if (draw_ != nullptr) {
        draw_->nextOverlayLayer();
    }
    maxHeight_ = maxHeight;
    const auto scrolled = scrolls_.find(panel_);
    scroll_ = scrolled != scrolls_.end() ? scrolled->second : 0.0f;
    // The background goes first, so widgets land on it: as tall as the
    // panel was last frame.
    if (const auto known = heights_.find(panel_); known != heights_.end() && draw_ != nullptr) {
        draw_->screenRect(at, at + Vec2(width, known->second), kBackground);
    }
    if (draw_ != nullptr) {
        draw_->screenRect(at, at + Vec2(width, kRowHeight), kTitle);
        text(at + Vec2(kPadding, (kRowHeight - kTextHeight) * 0.5f), title, kText);
    }
    cursor_ = at.y + kRowHeight + kPadding - scroll_;
}

void Context::endPanel() {
    const f32 content = cursor_ + scroll_ - panelAt_.y;  // all its rows
    f32 height = content;
    if (maxHeight_ > 0.0f && content > maxHeight_) {
        height = maxHeight_;
        const Rect shown{panelAt_, panelAt_ + Vec2(panelWidth_, height)};
        const f32 step = kRowHeight + kPadding;
        f32 next = scroll_;
        if (input_.scroll != 0.0f && shown.contains(input_.pointer)) {
            next -= input_.scroll * step * 3.0f;
        }
        scrolls_[panel_] = std::clamp(next, 0.0f, content - height);
        if (draw_ != nullptr) {
            // Where the view is, along the panel's right edge.
            const f32 track = height - kRowHeight;
            const f32 top = panelAt_.y + kRowHeight + track * (scroll_ / content);
            draw_->screenRect(Vec2(panelAt_.x + panelWidth_ - 3.0f, top),
                              Vec2(panelAt_.x + panelWidth_, top + track * (height / content)), kAccent);
        }
    } else {
        scrolls_.erase(panel_);
    }
    heights_[panel_] = height;
    panels_.push_back({panelAt_, panelAt_ + Vec2(panelWidth_, height)});
    panel_.clear();
    maxHeight_ = 0.0f;
    scroll_ = 0.0f;
    rowShown_ = true;
}

Context::Rect Context::row() {
    const Rect rect{Vec2(panelAt_.x + kPadding, cursor_), Vec2(panelAt_.x + panelWidth_ - kPadding, cursor_ + kRowHeight)};
    cursor_ += kRowHeight + kPadding;
    rowShown_ = maxHeight_ <= 0.0f || (rect.min.y >= panelAt_.y + kRowHeight + kPadding * 0.5f &&
                                       rect.max.y <= panelAt_.y + maxHeight_);
    return rect;
}

void Context::label(std::string_view content) {
    const Rect rect = row();
    if (draw_ != nullptr && rowShown_) {
        text(rect.min + Vec2(0.0f, (kRowHeight - kTextHeight) * 0.5f), content, kText);
    }
}

bool Context::button(std::string_view content) {
    const Rect rect = row();
    const u64 id = idOf(content);
    if (!rowShown_) {
        return false;
    }
    const bool over = rect.contains(input_.pointer);
    if (over && input_.pressed) {
        active_ = id;
    }
    const bool clicked = active_ == id && over && input_.released;
    if (draw_ != nullptr) {
        draw_->screenRect(rect.min, rect.max, active_ == id && over ? kAccent : over ? kHover : kWidget);
        const f32 width = render::DebugDraw::textWidth(content, kTextHeight);
        text(Vec2((rect.min.x + rect.max.x - width) * 0.5f, rect.min.y + (kRowHeight - kTextHeight) * 0.5f), content,
             kText);
    }
    return clicked;
}

bool Context::checkbox(std::string_view content, bool& value) {
    const Rect rect = row();
    const u64 id = idOf(content);
    if (!rowShown_) {
        return false;
    }
    const bool over = rect.contains(input_.pointer);
    if (over && input_.pressed) {
        active_ = id;
    }
    const bool clicked = active_ == id && over && input_.released;
    if (clicked) {
        value = !value;
    }
    if (draw_ != nullptr) {
        const Vec2 box = rect.min + Vec2(0.0f, 3.0f);
        const f32 side = kRowHeight - 6.0f;
        draw_->screenRect(box, box + Vec2(side), over ? kHover : kWidget);
        if (value) {
            draw_->screenRect(box + Vec2(3.0f), box + Vec2(side - 3.0f), kAccent);
        }
        text(Vec2(box.x + side + kPadding, rect.min.y + (kRowHeight - kTextHeight) * 0.5f), content, kText);
    }
    return clicked;
}

bool Context::slider(std::string_view content, f32& value, f32 min, f32 max) {
    const Rect rect = row();
    const u64 id = idOf(content);
    if (!rowShown_) {
        return false;
    }
    const bool over = rect.contains(input_.pointer);
    if (over && input_.pressed) {
        active_ = id;
    }
    bool changed = false;
    if (active_ == id && input_.down && max > min) {
        // Dragging: the pointer's place along the track, wherever it is.
        const f32 along = std::clamp((input_.pointer.x - rect.min.x) / (rect.max.x - rect.min.x), 0.0f, 1.0f);
        const f32 next = min + along * (max - min);
        changed = next != value;
        value = next;
    }
    if (draw_ != nullptr) {
        const f32 fraction = max > min ? std::clamp((value - min) / (max - min), 0.0f, 1.0f) : 0.0f;
        draw_->screenRect(rect.min, rect.max, over || active_ == id ? kHover : kWidget);
        draw_->screenRect(rect.min, Vec2(rect.min.x + (rect.max.x - rect.min.x) * fraction, rect.max.y),
                          Vec4(kAccent.r, kAccent.g, kAccent.b, 0.6f));
        text(rect.min + Vec2(kPadding, (kRowHeight - kTextHeight) * 0.5f), std::format("{} {:.2f}", content, value),
             kText);
    }
    return changed;
}

bool Context::wantsPointer() const {
    if (active_ != 0) {
        return true;
    }
    const auto over = [&](const Rect& rect) { return rect.contains(input_.pointer); };
    return std::any_of(panels_.begin(), panels_.end(), over) || std::any_of(lastPanels_.begin(), lastPanels_.end(), over);
}

}  // namespace phi::ui
