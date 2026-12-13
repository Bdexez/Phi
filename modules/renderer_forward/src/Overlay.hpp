#pragma once

#include <phi/assets/AssetManager.hpp>
#include <phi/render/DebugDraw.hpp>
#include <phi/rhi/Device.hpp>

#include <span>
#include <vector>

namespace phi::forward {

/// Draws render::DebugDraw's overlay (rectangles, then lines and
/// text per layer) on the final image, after
/// post-processing: crisp, never tone mapped, blurred or hidden.
class Overlay {
public:
    Result<> create(rhi::IDevice& device, assets::AssetManager& assets, rhi::Format format);
    void destroy(rhi::IDevice& device);

    /// Uploads this frame's triangles and lines; call once before draw().
    void upload(rhi::IDevice& device, const render::DebugDraw& debug);
    /// Composite each panel above previous panels, retaining the target.
    void draw(rhi::ICommandList& commands, rhi::TextureHandle target, Extent2D extent) const;

private:
    struct VertexBuffer {
        rhi::BufferHandle buffer;
        usize capacity = 0;
    };
    rhi::PipelineHandle lines_;
    rhi::PipelineHandle triangles_;
    std::vector<VertexBuffer> buffers_;
    rhi::BufferHandle current_;
    std::vector<render::DebugDraw::OverlayBoundary> layers_;
    std::vector<render::DebugDraw::Vertex> staging_;
};

}  // namespace phi::forward
