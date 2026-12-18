#pragma once

#include <phi/core/Math.hpp>
#include <phi/render/Frustum.hpp>

#include <span>
#include <string_view>
#include <vector>

namespace phi::render {

/// Immediate-mode debug lines: anything can add shapes during a frame
/// (bounds, paths, light ranges...), the renderer draws them that frame and
/// starts the next one empty. Colors are linear RGBA; lines are hidden by
/// geometry in front of them.
///
///   if (auto* debug = services.tryGet<render::DebugDraw>()) {
///       debug->sphere(enemy.position, enemy.alertRadius, {1, 0, 0, 1});
///   }
///
/// Main-thread only, like the rest of the frame.
class DebugDraw {
public:
    struct Vertex {
        Vec3 position;
        Vec4 color;
    };

    void line(const Vec3& from, const Vec3& to, const Vec4& color = Vec4(1.0f));
    /// Axis-aligned box.
    void box(const Vec3& min, const Vec3& max, const Vec4& color = Vec4(1.0f));
    /// Box of the given half extents, placed by `transform` (rotation and
    /// scale included).
    void box(const Mat4& transform, const Vec3& halfExtents, const Vec4& color = Vec4(1.0f));
    /// Three great circles, one per axis plane.
    void sphere(const Vec3& center, f32 radius, const Vec4& color = Vec4(1.0f), u32 segments = 32);
    void sphere(const BoundingSphere& bounds, const Vec4& color = Vec4(1.0f)) {
        sphere(bounds.center, bounds.radius, color);
    }
    /// The transform's X, Y and Z axes in red, green and blue.
    void axes(const Mat4& transform, f32 length = 1.0f);
    /// The edges of the volume a view-projection matrix sees (engine depth
    /// range [0, 1]).
    void frustum(const Mat4& viewProjection, const Vec4& color = Vec4(1.0f));

    /// Text in a simple stroke font, drawn with lines: digits, letters
    /// (lowercase drawn as capitals), common punctuation; other characters
    /// show as '?', and '\n' starts a new line below. `origin` is the
    /// bottom-left corner of the first line, `right` and `up` the directions
    /// letters advance and stand in (the camera's, for text facing it), and
    /// `height` the height of capitals.
    void text(const Vec3& origin, std::string_view text, f32 height, const Vec4& color = Vec4(1.0f),
              const Vec3& right = Vec3(1.0f, 0.0f, 0.0f), const Vec3& up = Vec3(0.0f, 1.0f, 0.0f));
    /// Width of the longest line of `text` at that height.
    [[nodiscard]] static f32 textWidth(std::string_view text, f32 height);

    // --- Overlay: drawn on the final image, after post-processing, in
    // pixels from its top-left corner, never hidden by the scene. -----------
    struct OverlayBoundary {
        usize triangles;  ///< End offsets in the two vertex lists.
        usize lines;
        bool operator==(const OverlayBoundary&) const = default;
    };

    /// Begin a panel above all earlier overlay content. Within each layer
    /// fills still precede text, keeping the draw count independent of the
    /// number of controls.
    void nextOverlayLayer() {
        const OverlayBoundary end{overlayTriangles_.size(), overlay_.size()};
        if (end != OverlayBoundary{} && (boundaries_.empty() || boundaries_.back() != end)) {
            boundaries_.push_back(end);
        }
    }
    [[nodiscard]] std::span<const OverlayBoundary> overlayBoundaries() const { return boundaries_; }
    void screenLine(const Vec2& from, const Vec2& to, const Vec4& color = Vec4(1.0f));
    /// Text whose first line's top-left corner is at `position`, `height`
    /// pixels tall.
    void screenText(const Vec2& position, std::string_view text, f32 height, const Vec4& color = Vec4(1.0f));
    /// A filled rectangle between two corners (panels, bars, buttons).
    /// Overlay shapes stack in the order they are drawn: a rectangle covers
    /// the text drawn before it, and text drawn after it lands on top.
    void screenRect(const Vec2& min, const Vec2& max, const Vec4& color);

    /// A run of overlay shapes to draw in turn: its triangles, then its
    /// lines. A rectangle that follows lines starts a new batch, so drawing
    /// batch after batch keeps the submission order.
    struct OverlayBatch {
        u32 triangleVertices = 0;
        u32 lineVertices = 0;
    };
    /// Spans overlayTriangles() and overlayVertices() in order.
    [[nodiscard]] std::span<const OverlayBatch> overlayBatches() const { return overlayBatches_; }
    /// Overlay line list: two vertices per line, positions in pixels (z 0).
    [[nodiscard]] std::span<const Vertex> overlayVertices() const { return overlay_; }
    /// Overlay triangle list: three vertices per triangle, in pixels.
    [[nodiscard]] std::span<const Vertex> overlayTriangles() const { return overlayTriangles_; }

    /// Line list: two vertices per line.
    [[nodiscard]] std::span<const Vertex> vertices() const { return vertices_; }
    [[nodiscard]] usize lineCount() const { return vertices_.size() / 2; }
    void clear() {
        vertices_.clear();
        overlay_.clear();
        boundaries_.clear();
        overlayTriangles_.clear();
        overlayBatches_.clear();
    }

private:
    static void writeText(std::vector<Vertex>& out, const Vec3& origin, std::string_view text, f32 height,
                          const Vec4& color, const Vec3& right, const Vec3& up);

    std::vector<Vertex> vertices_;
    std::vector<OverlayBoundary> boundaries_;
    std::vector<Vertex> overlay_;
    std::vector<Vertex> overlayTriangles_;
    std::vector<OverlayBatch> overlayBatches_;
};

}  // namespace phi::render
