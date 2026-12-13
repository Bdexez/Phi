#pragma once

#include <phi/core/Result.hpp>
#include <phi/core/Types.hpp>
#include <phi/rhi/Device.hpp>

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace phi::render {

/// Virtual texture handle inside a RenderGraph (resolved to a physical RHI
/// texture during compilation/execution).
struct RGTextureHandle {
    static constexpr u32 kInvalid = ~u32{0};
    u32 index = kInvalid;

    [[nodiscard]] bool valid() const { return index != kInvalid; }
    explicit operator bool() const { return valid(); }
    bool operator==(const RGTextureHandle&) const = default;
};

/// Virtual buffer handle inside a RenderGraph.
struct RGBufferHandle {
    static constexpr u32 kInvalid = ~u32{0};
    u32 index = kInvalid;

    [[nodiscard]] bool valid() const { return index != kInvalid; }
    explicit operator bool() const { return valid(); }
    bool operator==(const RGBufferHandle&) const = default;
};

enum class RGPassType : u8 {
    Graphics,
    Compute,
};

/// Persistent pool of physical transient RHI textures and buffers reused
/// across frames and aliased across non-overlapping lifetimes within a frame.
class RenderGraphResourcePool {
public:
    RenderGraphResourcePool() = default;
    RenderGraphResourcePool(const RenderGraphResourcePool&) = delete;
    RenderGraphResourcePool& operator=(const RenderGraphResourcePool&) = delete;

    /// Releases every pooled GPU resource. Call before device shutdown.
    void clear(rhi::IDevice& device);

    /// Destroys pooled resources untouched for more than `maxIdleFrames` frames.
    void evictUnused(rhi::IDevice& device, u64 currentFrame, u64 maxIdleFrames = 4);

    [[nodiscard]] usize textureCount() const { return textures_.size(); }
    [[nodiscard]] usize bufferCount() const { return buffers_.size(); }

    // Internal API used by RenderGraph::execute.
    struct PooledTexture {
        rhi::TextureDesc desc;
        rhi::TextureHandle handle;
        u32 slot = 0;
        u64 lastUsedFrame = 0;
        u32 lastPassEnd = 0;  ///< In-frame aliasing cursor (exclusive of current frame).
        u64 aliasedFrame = ~u64{0};
    };
    struct PooledBuffer {
        rhi::BufferDesc desc;
        rhi::BufferHandle handle;
        u32 slot = 0;
        u64 lastUsedFrame = 0;
        u32 lastPassEnd = 0;
        u64 aliasedFrame = ~u64{0};
    };

    [[nodiscard]] rhi::TextureHandle acquireTexture(rhi::IDevice& device, const rhi::TextureDesc& desc,
                                                    u64 frame, u32 firstPass, u32 lastPass);
    [[nodiscard]] rhi::BufferHandle acquireBuffer(rhi::IDevice& device, const rhi::BufferDesc& desc,
                                                  u64 frame, u32 firstPass, u32 lastPass);

private:
    std::vector<PooledTexture> textures_;
    std::vector<PooledBuffer> buffers_;
};

/// Compilation and execution summary of a RenderGraph (for profiling & tests).
struct RenderGraphStats {
    u32 totalPasses = 0;
    u32 executedPasses = 0;
    u32 culledPasses = 0;
    u32 virtualTextures = 0;
    u32 physicalTextures = 0;
    u32 virtualBuffers = 0;
    u32 physicalBuffers = 0;
    u32 insertedComputeBarriers = 0;
};

class RenderGraph;

/// Resolved physical RHI resources passed to a render graph pass's execute callback.
class RGPassResources {
public:
    [[nodiscard]] rhi::TextureHandle texture(RGTextureHandle handle) const;
    [[nodiscard]] rhi::BufferHandle buffer(RGBufferHandle handle) const;
    [[nodiscard]] const rhi::TextureDesc& textureDesc(RGTextureHandle handle) const;
    [[nodiscard]] const rhi::BufferDesc& bufferDesc(RGBufferHandle handle) const;

private:
    friend class RenderGraph;
    explicit RGPassResources(const RenderGraph& graph) : graph_(&graph) {}
    const RenderGraph* graph_;
};

/// Declarative pass setup builder (UE5 FRDGBuilder-inspired).
class RGPassBuilder {
public:
    RGTextureHandle read(RGTextureHandle handle);
    RGTextureHandle write(RGTextureHandle handle);
    RGBufferHandle read(RGBufferHandle handle);
    RGBufferHandle write(RGBufferHandle handle);

    /// Marks this pass as having external side effects so dead-pass culling never removes it.
    void sideEffect();

private:
    friend class RenderGraph;
    RGPassBuilder(RenderGraph& graph, u32 passIndex) : graph_(&graph), passIndex_(passIndex) {}
    RenderGraph* graph_;
    u32 passIndex_;
};

/// Declarative Render Dependency Graph (UE5 RDG-inspired):
/// - Declares virtual transient textures/buffers and imported external targets.
/// - Infers pass dependencies from reads/writes, detects cycles, topologically sorts passes.
/// - Automatically culls dead passes whose outputs never reach an output or side effect.
/// - Aliases non-overlapping transient resources onto shared physical RHI handles.
/// - Inserts compute barriers automatically when compute passes feed subsequent passes.
class RenderGraph {
public:
    using ExecuteFn = std::function<void(const RGPassResources&, rhi::ICommandList&)>;

    /// Resets the graph for a new frame (keeps internal vector capacities).
    void reset();

    /// Declares a transient virtual texture owned and aliased by the graph.
    [[nodiscard]] RGTextureHandle createTexture(std::string name, const rhi::TextureDesc& desc);
    /// Imports an externally owned texture (swapchain, shadow map, persistent history).
    /// Writing to an imported texture automatically keeps the writer pass alive.
    [[nodiscard]] RGTextureHandle importTexture(std::string name, rhi::TextureHandle handle,
                                                const rhi::TextureDesc& desc);

    /// Declares a transient virtual buffer owned and aliased by the graph.
    [[nodiscard]] RGBufferHandle createBuffer(std::string name, const rhi::BufferDesc& desc);
    /// Imports an externally owned buffer.
    [[nodiscard]] RGBufferHandle importBuffer(std::string name, rhi::BufferHandle handle,
                                              const rhi::BufferDesc& desc);

    /// Keep a virtual resource and its producer through the end of the frame.
    /// Import externally owned resources for history spanning multiple frames.
    void markOutput(RGTextureHandle handle);
    void markOutput(RGBufferHandle handle);

    /// Registers a pass with its setup (declaring reads/writes) and execution callback.
    template <class SetupFn>
    void addPass(std::string name, RGPassType type, SetupFn&& setup, ExecuteFn execute) {
        const u32 index = static_cast<u32>(passes_.size());
        PassNode pass;
        pass.name = std::move(name);
        pass.type = type;
        pass.execute = std::move(execute);
        passes_.push_back(std::move(pass));
        RGPassBuilder builder(*this, index);
        setup(builder);
    }

    /// Resolves dependencies, detects cycles, culls dead passes, and computes
    /// resource lifetimes. Must succeed before execute().
    [[nodiscard]] Result<> compile();

    /// Acquires physical transient resources from `pool` (aliasing non-overlapping
    /// lifetimes), inserts compute barriers where needed, and runs surviving passes
    /// in topological order wrapped in GPU debug groups.
    void execute(rhi::IDevice& device, rhi::ICommandList& commands, RenderGraphResourcePool& pool,
                 u64 frameNumber);

    [[nodiscard]] const RenderGraphStats& stats() const { return stats_; }
    /// Ordered names of passes scheduled to execute (valid after compile()).
    [[nodiscard]] std::vector<std::string_view> executionOrder() const;
    /// Exports the compiled graph in Graphviz DOT format for visualization/debugging.
    [[nodiscard]] std::string toDot() const;

private:
    friend class RGPassBuilder;
    friend class RGPassResources;

    struct TextureNode {
        std::string name;
        rhi::TextureDesc desc;
        rhi::TextureHandle importedHandle;
        rhi::TextureHandle physicalHandle;
        bool imported = false;
        bool output = false;
        u32 firstPass = ~u32{0};
        u32 lastPass = 0;
    };

    struct BufferNode {
        std::string name;
        rhi::BufferDesc desc;
        rhi::BufferHandle importedHandle;
        rhi::BufferHandle physicalHandle;
        bool imported = false;
        bool output = false;
        u32 firstPass = ~u32{0};
        u32 lastPass = 0;
    };

    struct PassNode {
        std::string name;
        RGPassType type = RGPassType::Graphics;
        ExecuteFn execute;
        std::vector<u32> readTextures;
        std::vector<u32> writeTextures;
        std::vector<u32> readBuffers;
        std::vector<u32> writeBuffers;
        bool sideEffect = false;
        bool alive = false;
    };

    std::vector<TextureNode> textures_;
    std::vector<BufferNode> buffers_;
    std::vector<PassNode> passes_;
    std::vector<std::vector<u32>> edges_;  ///< Adjacency list: producer -> consumers.
    std::vector<u32> sortedPasses_;        ///< Surviving passes in execution order.
    std::vector<bool> barrierBeforePass_;  ///< Indexed by position in sortedPasses_.
    RenderGraphStats stats_;
    bool compiled_ = false;
};

}  // namespace phi::render
