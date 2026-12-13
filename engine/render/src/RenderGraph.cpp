#include <phi/render/RenderGraph.hpp>

#include <phi/core/Assert.hpp>

#include <algorithm>
#include <format>
#include <queue>
#include <unordered_set>

namespace phi::render {

namespace {

bool textureDescMatches(const rhi::TextureDesc& a, const rhi::TextureDesc& b) {
    return a.width == b.width && a.height == b.height && a.format == b.format &&
           a.usage == b.usage && a.mipLevels == b.mipLevels;
}

bool bufferDescMatches(const rhi::BufferDesc& a, const rhi::BufferDesc& b) {
    return a.size == b.size && a.usage == b.usage && a.memory == b.memory;
}

void pushUnique(std::vector<u32>& list, u32 value) {
    if (std::find(list.begin(), list.end(), value) == list.end()) {
        list.push_back(value);
    }
}

}  // namespace

// =============================================================================
// RenderGraphResourcePool
// =============================================================================

void RenderGraphResourcePool::clear(rhi::IDevice& device) {
    for (const PooledTexture& tex : textures_) {
        device.destroyTexture(tex.handle);
    }
    for (const PooledBuffer& buf : buffers_) {
        device.destroyBuffer(buf.handle);
    }
    textures_.clear();
    buffers_.clear();
}

void RenderGraphResourcePool::evictUnused(rhi::IDevice& device, u64 currentFrame, u64 maxIdleFrames) {
    std::erase_if(textures_, [&](const PooledTexture& tex) {
        if (currentFrame > tex.lastUsedFrame && currentFrame - tex.lastUsedFrame > maxIdleFrames) {
            device.destroyTexture(tex.handle);
            return true;
        }
        return false;
    });
    std::erase_if(buffers_, [&](const PooledBuffer& buf) {
        if (currentFrame > buf.lastUsedFrame && currentFrame - buf.lastUsedFrame > maxIdleFrames) {
            device.destroyBuffer(buf.handle);
            return true;
        }
        return false;
    });
}

rhi::TextureHandle RenderGraphResourcePool::acquireTexture(rhi::IDevice& device,
                                                           const rhi::TextureDesc& desc, u64 frame,
                                                           u32 firstPass, u32 lastPass) {
    // Reuse a matching pooled texture whose lifetime in this frame strictly
    // ended before `firstPass` (aliasing!), or one unused so far this frame.
    const u32 slot = device.transientSlot();
    for (PooledTexture& entry : textures_) {
        if (entry.slot != slot || !textureDescMatches(entry.desc, desc)) {
            continue;
        }
        const bool freeThisFrame = entry.aliasedFrame != frame || entry.lastPassEnd < firstPass;
        if (freeThisFrame) {
            entry.aliasedFrame = frame;
            entry.lastPassEnd = lastPass;
            entry.lastUsedFrame = frame;
            return entry.handle;
        }
    }
    PooledTexture created;
    created.slot = slot;
    created.desc = desc;
    created.handle = device.createTexture(desc);
    created.lastUsedFrame = frame;
    created.aliasedFrame = frame;
    created.lastPassEnd = lastPass;
    textures_.push_back(created);
    return created.handle;
}

rhi::BufferHandle RenderGraphResourcePool::acquireBuffer(rhi::IDevice& device,
                                                         const rhi::BufferDesc& desc, u64 frame,
                                                         u32 firstPass, u32 lastPass) {
    const u32 slot = device.transientSlot();
    for (PooledBuffer& entry : buffers_) {
        if (entry.slot != slot || !bufferDescMatches(entry.desc, desc)) {
            continue;
        }
        const bool freeThisFrame = entry.aliasedFrame != frame || entry.lastPassEnd < firstPass;
        if (freeThisFrame) {
            entry.aliasedFrame = frame;
            entry.lastPassEnd = lastPass;
            entry.lastUsedFrame = frame;
            return entry.handle;
        }
    }
    PooledBuffer created;
    created.slot = slot;
    created.desc = desc;
    created.handle = device.createBuffer(desc);
    created.lastUsedFrame = frame;
    created.aliasedFrame = frame;
    created.lastPassEnd = lastPass;
    buffers_.push_back(created);
    return created.handle;
}

// =============================================================================
// RGPassResources & RGPassBuilder
// =============================================================================

rhi::TextureHandle RGPassResources::texture(RGTextureHandle handle) const {
    PHI_ASSERT(handle.valid() && handle.index < graph_->textures_.size(),
               "invalid RGTextureHandle");
    return graph_->textures_[handle.index].physicalHandle;
}

rhi::BufferHandle RGPassResources::buffer(RGBufferHandle handle) const {
    PHI_ASSERT(handle.valid() && handle.index < graph_->buffers_.size(),
               "invalid RGBufferHandle");
    return graph_->buffers_[handle.index].physicalHandle;
}

const rhi::TextureDesc& RGPassResources::textureDesc(RGTextureHandle handle) const {
    PHI_ASSERT(handle.valid() && handle.index < graph_->textures_.size(),
               "invalid RGTextureHandle");
    return graph_->textures_[handle.index].desc;
}

const rhi::BufferDesc& RGPassResources::bufferDesc(RGBufferHandle handle) const {
    PHI_ASSERT(handle.valid() && handle.index < graph_->buffers_.size(),
               "invalid RGBufferHandle");
    return graph_->buffers_[handle.index].desc;
}

RGTextureHandle RGPassBuilder::read(RGTextureHandle handle) {
    PHI_ASSERT(handle.valid() && handle.index < graph_->textures_.size(),
               "invalid RGTextureHandle in pass read");
    pushUnique(graph_->passes_[passIndex_].readTextures, handle.index);
    return handle;
}

RGTextureHandle RGPassBuilder::write(RGTextureHandle handle) {
    PHI_ASSERT(handle.valid() && handle.index < graph_->textures_.size(),
               "invalid RGTextureHandle in pass write");
    pushUnique(graph_->passes_[passIndex_].writeTextures, handle.index);
    return handle;
}

RGBufferHandle RGPassBuilder::read(RGBufferHandle handle) {
    PHI_ASSERT(handle.valid() && handle.index < graph_->buffers_.size(),
               "invalid RGBufferHandle in pass read");
    pushUnique(graph_->passes_[passIndex_].readBuffers, handle.index);
    return handle;
}

RGBufferHandle RGPassBuilder::write(RGBufferHandle handle) {
    PHI_ASSERT(handle.valid() && handle.index < graph_->buffers_.size(),
               "invalid RGBufferHandle in pass write");
    pushUnique(graph_->passes_[passIndex_].writeBuffers, handle.index);
    return handle;
}

void RGPassBuilder::sideEffect() {
    graph_->passes_[passIndex_].sideEffect = true;
}

// =============================================================================
// RenderGraph
// =============================================================================

void RenderGraph::reset() {
    textures_.clear();
    buffers_.clear();
    passes_.clear();
    edges_.clear();
    sortedPasses_.clear();
    barrierBeforePass_.clear();
    stats_ = {};
    compiled_ = false;
}

RGTextureHandle RenderGraph::createTexture(std::string name, const rhi::TextureDesc& desc) {
    const u32 index = static_cast<u32>(textures_.size());
    TextureNode node;
    node.name = std::move(name);
    node.desc = desc;
    if (node.desc.debugName.empty()) {
        node.desc.debugName = node.name;
    }
    textures_.push_back(std::move(node));
    return {index};
}

RGTextureHandle RenderGraph::importTexture(std::string name, rhi::TextureHandle handle,
                                           const rhi::TextureDesc& desc) {
    const u32 index = static_cast<u32>(textures_.size());
    TextureNode node;
    node.name = std::move(name);
    node.desc = desc;
    node.importedHandle = handle;
    node.physicalHandle = handle;
    node.imported = true;
    textures_.push_back(std::move(node));
    return {index};
}

RGBufferHandle RenderGraph::createBuffer(std::string name, const rhi::BufferDesc& desc) {
    const u32 index = static_cast<u32>(buffers_.size());
    BufferNode node;
    node.name = std::move(name);
    node.desc = desc;
    if (node.desc.debugName.empty()) {
        node.desc.debugName = node.name;
    }
    buffers_.push_back(std::move(node));
    return {index};
}

RGBufferHandle RenderGraph::importBuffer(std::string name, rhi::BufferHandle handle,
                                         const rhi::BufferDesc& desc) {
    const u32 index = static_cast<u32>(buffers_.size());
    BufferNode node;
    node.name = std::move(name);
    node.desc = desc;
    node.importedHandle = handle;
    node.physicalHandle = handle;
    node.imported = true;
    buffers_.push_back(std::move(node));
    return {index};
}

void RenderGraph::markOutput(RGTextureHandle handle) {
    PHI_ASSERT(handle.valid() && handle.index < textures_.size(), "invalid RGTextureHandle");
    textures_[handle.index].output = true;
}

void RenderGraph::markOutput(RGBufferHandle handle) {
    PHI_ASSERT(handle.valid() && handle.index < buffers_.size(), "invalid RGBufferHandle");
    buffers_[handle.index].output = true;
}

Result<> RenderGraph::compile() {
    compiled_ = false;
    sortedPasses_.clear();
    stats_ = {};
    const u32 passCount = static_cast<u32>(passes_.size());
    edges_.assign(passCount, {});
    std::vector<std::vector<u32>> reverseEdges(passCount);
    std::vector<u32> inDegree(passCount, 0);

    const auto addEdge = [&](u32 from, u32 to) {
        if (from == to) {
            return;
        }
        auto& adj = edges_[from];
        if (std::find(adj.begin(), adj.end(), to) == adj.end()) {
            adj.push_back(to);
            reverseEdges[to].push_back(from);
            ++inDegree[to];
        }
    };

    // Track per-resource hazards (RAW, WAR, WAW), plus order-independent
    // resolution when a consumer is declared before the sole producer.
    constexpr u32 kNoWriter = ~u32{0};
    struct HazardState {
        u32 lastWriter = kNoWriter;
        std::vector<u32> readersSinceWrite;
        std::vector<u32> preWriteReaders;
    };
    std::vector<HazardState> texHazards(textures_.size());
    std::vector<HazardState> bufHazards(buffers_.size());

    const auto processRead = [&](HazardState& state, u32 passIdx, bool imported) {
        if (state.lastWriter != kNoWriter) {
            addEdge(state.lastWriter, passIdx);
            state.readersSinceWrite.push_back(passIdx);
        } else if (!imported) {
            state.preWriteReaders.push_back(passIdx);
        } else {
            state.readersSinceWrite.push_back(passIdx);
        }
    };
    bool uninitializedRead = false;
    const auto processWrite = [&](HazardState& state, u32 passIdx) {
        if (!state.preWriteReaders.empty()) {
            // Consumers declared before the first writer depend on this writer.
            for (const u32 reader : state.preWriteReaders) {
                uninitializedRead |= passIdx == reader;
                addEdge(passIdx, reader);
            }
            // The next overwrite must wait for these readers too, even
            // when another dependency delays them past the first writer.
            state.readersSinceWrite.swap(state.preWriteReaders);
        } else if (!state.readersSinceWrite.empty()) {
            for (const u32 reader : state.readersSinceWrite) {
                addEdge(reader, passIdx);
            }
            state.readersSinceWrite.clear();
        } else if (state.lastWriter != kNoWriter) {
            addEdge(state.lastWriter, passIdx);
        }
        state.lastWriter = passIdx;
    };

    for (u32 p = 0; p < passCount; ++p) {
        const PassNode& pass = passes_[p];
        for (const u32 t : pass.readTextures) {
            processRead(texHazards[t], p, textures_[t].imported);
        }
        for (const u32 b : pass.readBuffers) {
            processRead(bufHazards[b], p, buffers_[b].imported);
        }
        for (const u32 t : pass.writeTextures) {
            processWrite(texHazards[t], p);
        }
        for (const u32 b : pass.writeBuffers) {
            processWrite(bufHazards[b], p);
        }
    }

    if (uninitializedRead) {
        return fail("render graph pass reads its own uninitialized transient output");
    }

    // A transient has no initial contents, even if a matching allocation
    // remains in the pool. Check after resolving forward declarations.
    const auto validate = [&](const auto& nodes, const auto& hazards) -> Result<> {
        for (usize i = 0; i < nodes.size(); ++i) {
            if (nodes[i].imported) {
                continue;
            }
            if (!hazards[i].preWriteReaders.empty() || (nodes[i].output && hazards[i].lastWriter == kNoWriter)) {
                return fail("render graph resource '{}' has no producer", nodes[i].name);
            }
        }
        return {};
    };
    if (auto result = validate(textures_, texHazards); !result) {
        return result;
    }
    if (auto result = validate(buffers_, bufHazards); !result) {
        return result;
    }

    // Topological sort (Kahn's algorithm, min-heap preserves declaration order tie-breaking).
    std::priority_queue<u32, std::vector<u32>, std::greater<>> ready;
    for (u32 p = 0; p < passCount; ++p) {
        if (inDegree[p] == 0) {
            ready.push(p);
        }
    }
    std::vector<u32> fullOrder;
    fullOrder.reserve(passCount);
    while (!ready.empty()) {
        const u32 p = ready.top();
        ready.pop();
        fullOrder.push_back(p);
        for (const u32 next : edges_[p]) {
            if (--inDegree[next] == 0) {
                ready.push(next);
            }
        }
    }
    if (fullOrder.size() != passCount) {
        compiled_ = false;
        return fail("render graph contains a dependency cycle");
    }

    // Dead-pass culling: reverse BFS from side-effect passes and passes
    // writing to imported or explicitly marked output resources.
    std::vector<u32> worklist;
    for (u32 p = 0; p < passCount; ++p) {
        PassNode& pass = passes_[p];
        pass.alive = pass.sideEffect;
        if (!pass.alive) {
            for (const u32 t : pass.writeTextures) {
                if (textures_[t].imported || textures_[t].output) {
                    pass.alive = true;
                    break;
                }
            }
        }
        if (!pass.alive) {
            for (const u32 b : pass.writeBuffers) {
                if (buffers_[b].imported || buffers_[b].output) {
                    pass.alive = true;
                    break;
                }
            }
        }
        if (pass.alive) {
            worklist.push_back(p);
        }
    }
    while (!worklist.empty()) {
        const u32 p = worklist.back();
        worklist.pop_back();
        for (const u32 dep : reverseEdges[p]) {
            if (!passes_[dep].alive) {
                passes_[dep].alive = true;
                worklist.push_back(dep);
            }
        }
    }

    // Filter sorted order to surviving passes only.
    sortedPasses_.clear();
    sortedPasses_.reserve(passCount);
    for (const u32 p : fullOrder) {
        if (passes_[p].alive) {
            sortedPasses_.push_back(p);
        }
    }

    // Compute exact [firstPass, lastPass] lifetimes in surviving execution order.
    for (TextureNode& tex : textures_) {
        tex.firstPass = ~u32{0};
        tex.lastPass = 0;
        if (!tex.imported) {
            tex.physicalHandle = {};
        }
    }
    for (BufferNode& buf : buffers_) {
        buf.firstPass = ~u32{0};
        buf.lastPass = 0;
        if (!buf.imported) {
            buf.physicalHandle = {};
        }
    }
    for (u32 execIdx = 0; execIdx < sortedPasses_.size(); ++execIdx) {
        const PassNode& pass = passes_[sortedPasses_[execIdx]];
        const auto touchTex = [this, execIdx](u32 t) {
            textures_[t].firstPass = std::min(textures_[t].firstPass, execIdx);
            textures_[t].lastPass = std::max(textures_[t].lastPass, execIdx);
        };
        const auto touchBuf = [this, execIdx](u32 b) {
            buffers_[b].firstPass = std::min(buffers_[b].firstPass, execIdx);
            buffers_[b].lastPass = std::max(buffers_[b].lastPass, execIdx);
        };
        for (const u32 t : pass.readTextures) touchTex(t);
        for (const u32 t : pass.writeTextures) touchTex(t);
        for (const u32 b : pass.readBuffers) touchBuf(b);
        for (const u32 b : pass.writeBuffers) touchBuf(b);
    }

    // A downstream pass outside this graph can still sample an exported
    // image or buffer. Do not alias its storage later in the same frame.
    for (auto& tex : textures_) {
        if (tex.output) tex.lastPass = ~u32{0};
    }
    for (auto& buf : buffers_) {
        if (buf.output) buf.lastPass = ~u32{0};
    }

    // Determine automatic compute barriers: if any predecessor edge comes from
    // a Compute pass, insert a computeBarrier() before the consumer pass.
    barrierBeforePass_.assign(sortedPasses_.size(), false);
    u32 barrierCount = 0;
    for (u32 execIdx = 0; execIdx < sortedPasses_.size(); ++execIdx) {
        const u32 p = sortedPasses_[execIdx];
        for (const u32 pred : reverseEdges[p]) {
            if (passes_[pred].alive && passes_[pred].type == RGPassType::Compute) {
                barrierBeforePass_[execIdx] = true;
                ++barrierCount;
                break;
            }
        }
    }

    stats_ = {};
    stats_.totalPasses = passCount;
    stats_.executedPasses = static_cast<u32>(sortedPasses_.size());
    stats_.culledPasses = passCount - stats_.executedPasses;
    for (const TextureNode& tex : textures_) {
        if (!tex.imported && tex.firstPass != ~u32{0}) {
            ++stats_.virtualTextures;
        }
    }
    for (const BufferNode& buf : buffers_) {
        if (!buf.imported && buf.firstPass != ~u32{0}) {
            ++stats_.virtualBuffers;
        }
    }
    stats_.insertedComputeBarriers = barrierCount;
    compiled_ = true;
    return {};
}

void RenderGraph::execute(rhi::IDevice& device, rhi::ICommandList& commands,
                          RenderGraphResourcePool& pool, u64 frameNumber) {
    PHI_ASSERT(compiled_, "RenderGraph::compile() must succeed before execute()");

    // Acquire physical resources in ascending firstPass order so greedy
    // interval aliasing maximizes reuse of non-overlapping lifetimes.
    std::vector<u32> texOrder;
    for (u32 i = 0; i < textures_.size(); ++i) {
        if (!textures_[i].imported && textures_[i].firstPass != ~u32{0}) {
            texOrder.push_back(i);
        }
    }
    std::sort(texOrder.begin(), texOrder.end(), [&](u32 a, u32 b) {
        return textures_[a].firstPass < textures_[b].firstPass;
    });
    std::unordered_set<u32> uniquePhysicalTextures;
    for (const u32 i : texOrder) {
        TextureNode& tex = textures_[i];
        tex.physicalHandle =
            pool.acquireTexture(device, tex.desc, frameNumber, tex.firstPass, tex.lastPass);
        uniquePhysicalTextures.insert(tex.physicalHandle.index);
    }

    std::vector<u32> bufOrder;
    for (u32 i = 0; i < buffers_.size(); ++i) {
        if (!buffers_[i].imported && buffers_[i].firstPass != ~u32{0}) {
            bufOrder.push_back(i);
        }
    }
    std::sort(bufOrder.begin(), bufOrder.end(), [&](u32 a, u32 b) {
        return buffers_[a].firstPass < buffers_[b].firstPass;
    });
    std::unordered_set<u32> uniquePhysicalBuffers;
    for (const u32 i : bufOrder) {
        BufferNode& buf = buffers_[i];
        buf.physicalHandle =
            pool.acquireBuffer(device, buf.desc, frameNumber, buf.firstPass, buf.lastPass);
        uniquePhysicalBuffers.insert(buf.physicalHandle.index);
    }

    stats_.physicalTextures = static_cast<u32>(uniquePhysicalTextures.size());
    stats_.physicalBuffers = static_cast<u32>(uniquePhysicalBuffers.size());

    const RGPassResources resources(*this);
    for (u32 execIdx = 0; execIdx < sortedPasses_.size(); ++execIdx) {
        if (barrierBeforePass_[execIdx]) {
            commands.computeBarrier();
        }
        const PassNode& pass = passes_[sortedPasses_[execIdx]];
        commands.beginDebugGroup(pass.name);
        if (pass.execute) {
            pass.execute(resources, commands);
        }
        commands.endDebugGroup();
    }
}

std::vector<std::string_view> RenderGraph::executionOrder() const {
    std::vector<std::string_view> names;
    names.reserve(sortedPasses_.size());
    for (const u32 p : sortedPasses_) {
        names.emplace_back(passes_[p].name);
    }
    return names;
}

std::string RenderGraph::toDot() const {
    std::string out = "digraph RenderGraph {\n";
    for (u32 p = 0; p < passes_.size(); ++p) {
        const PassNode& pass = passes_[p];
        const char* style = pass.alive ? "filled" : "dashed";
        const char* color = pass.alive ? (pass.type == RGPassType::Compute ? "#cce5ff" : "#d4edda") : "#f8d7da";
        out += std::format("  p{} [label=\"{}\", shape=box, style=\"{}\", fillcolor=\"{}\"];\n", p,
                           pass.name, style, color);
    }
    for (u32 from = 0; from < edges_.size(); ++from) {
        for (const u32 to : edges_[from]) {
            out += std::format("  p{} -> p{};\n", from, to);
        }
    }
    out += "}\n";
    return out;
}

}  // namespace phi::render
