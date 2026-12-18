#pragma once

#include <phi/core/Math.hpp>
#include <phi/core/Result.hpp>
#include <phi/core/Types.hpp>

#include <string>
#include <string_view>
#include <vector>

namespace phi::platform {

/// A native window (or a stand-in for one when running headless).
class IWindow {
public:
    virtual ~IWindow() = default;

    /// Size of the drawable area in pixels. {0, 0} while minimized.
    [[nodiscard]] virtual Extent2D framebufferSize() const = 0;
    [[nodiscard]] virtual bool shouldClose() const = 0;
    virtual void requestClose() = 0;
    virtual void setTitle(std::string_view title) = 0;
    /// Hides the cursor and delivers unbounded relative motion (camera look).
    virtual void setCursorCaptured(bool captured) = 0;
    [[nodiscard]] virtual bool cursorCaptured() const = 0;
    /// Covers the primary monitor in its current video mode, or goes back
    /// to the windowed size and position. The framebuffer is resized
    /// accordingly (WindowResized follows).
    virtual void setFullscreen(bool fullscreen) = 0;
    [[nodiscard]] virtual bool fullscreen() const = 0;

    /// Creates a Vulkan presentation surface for this window.
    ///
    /// The window backend is the only component that knows the native
    /// windowing API (X11, Wayland, Win32...), so it is the one creating the
    /// surface; the Vulkan types are passed opaquely to keep this interface
    /// free of any graphics API header:
    ///   - `vkInstance` is a `VkInstance`,
    ///   - the returned value is a `VkSurfaceKHR`, owned by the caller.
    /// Fails for windows that cannot be presented to (headless).
    [[nodiscard]] virtual Result<u64> createVulkanSurface(void* vkInstance) = 0;
};

/// A cursor position in window coordinates (what windowing systems report)
/// as framebuffer pixels (what rendering and picking use): on a high-DPI
/// display scaled 2x, a 1280 x 720 window has 2560 x 1440 pixels.
[[nodiscard]] inline Vec2 toFramebufferPixels(const Vec2& position, Extent2D windowSize, Extent2D framebufferSize) {
    const f32 scaleX = windowSize.width > 0 ? static_cast<f32>(framebufferSize.width) / static_cast<f32>(windowSize.width)
                                            : 1.0f;
    const f32 scaleY = windowSize.height > 0
                           ? static_cast<f32>(framebufferSize.height) / static_cast<f32>(windowSize.height)
                           : 1.0f;
    return {position.x * scaleX, position.y * scaleY};
}

/// Service provided by a window module ("window" capability).
class IWindowSystem {
public:
    virtual ~IWindowSystem() = default;

    [[nodiscard]] virtual IWindow* primaryWindow() = 0;

    /// True when there is no real display: renderers should draw offscreen.
    [[nodiscard]] virtual bool isHeadless() const = 0;

    /// Vulkan instance extensions required to create surfaces for this
    /// window system. Empty when headless.
    [[nodiscard]] virtual std::vector<std::string> vulkanInstanceExtensions() const = 0;

    /// Pumps OS events and publishes them on the engine EventBus.
    virtual void pollEvents() = 0;

    /// Resize a virtual framebuffer between frames. Native systems decline.
    virtual bool resizeOffscreen(Extent2D) { return false; }
};

}  // namespace phi::platform
