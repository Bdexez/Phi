#include "VulkanCommandList.hpp"

#include "VulkanDevice.hpp"

#include <array>

namespace phi::vulkan {

void CommandList::resetCachedBindings() {
    boundPipeline_ = nullptr;
    boundPipelineHandle_ = {};
    boundPipelineLayout_ = VK_NULL_HANDLE;
    boundBindPoint_ = VK_PIPELINE_BIND_POINT_GRAPHICS;
    boundBindGroups_.fill({});
    boundVertexBuffer_ = {};
    boundVertexOffset_ = 0;
    boundIndexBuffer_ = {};
    boundIndexType_ = rhi::IndexType::UInt32;
    boundIndexOffset_ = 0;
}

void CommandList::begin(VkCommandBuffer commandBuffer) {
    commandBuffer_ = commandBuffer;
    resetCachedBindings();
    colorTargets_.clear();
    storageTargets_.clear();
    stats_ = {};
    rendering_ = false;
}

void CommandList::end() {
    PHI_ASSERT(!rendering_, "endFrame called inside a rendering scope");
    commandBuffer_ = VK_NULL_HANDLE;
    resetCachedBindings();
}

void CommandList::beginRendering(const rhi::RenderingDesc& desc) {
    PHI_ASSERT(!rendering_, "beginRendering called twice");
    PHI_ASSERT(!desc.colorAttachments.empty() || desc.depthAttachment != nullptr,
                "beginRendering needs at least one attachment");

    // Any storage texture written by compute that can also be sampled returns
    // to SHADER_READ_ONLY_OPTIMAL before entering the dynamic rendering scope.
    for (const rhi::TextureHandle handle : storageTargets_) {
        Texture* texture = device_->texture(handle);
        if (texture != nullptr && !texture->swapchainImage &&
            hasFlag(texture->desc.usage, rhi::TextureUsage::Sampled)) {
            device_->transition(commandBuffer_, *texture, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        }
    }
    storageTargets_.clear();

    constexpr usize kMaxColorAttachments = 8;
    PHI_ASSERT(desc.colorAttachments.size() <= kMaxColorAttachments);
    std::array<VkRenderingAttachmentInfo, kMaxColorAttachments> colors{};
    VkExtent2D extent{};
    colorTargets_.clear();
    depthTarget_ = {};

    for (usize i = 0; i < desc.colorAttachments.size(); ++i) {
        const rhi::ColorAttachment& attachment = desc.colorAttachments[i];
        Texture* texture = device_->texture(attachment.texture);
        PHI_ASSERT(texture != nullptr, "invalid color attachment");
        device_->transition(commandBuffer_, *texture, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);

        VkRenderingAttachmentInfo& info = colors[i];
        info.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        info.imageView = texture->view;
        info.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        info.loadOp = toVkLoadOp(attachment.loadOp);
        info.storeOp = toVkStoreOp(attachment.storeOp);
        info.clearValue.color = {{attachment.clearColor[0], attachment.clearColor[1],
                                  attachment.clearColor[2], attachment.clearColor[3]}};

        extent = {texture->desc.width, texture->desc.height};
        colorTargets_.push_back(attachment.texture);
    }

    VkRenderingAttachmentInfo depth{};
    bool depthHasStencil = false;
    if (desc.depthAttachment != nullptr) {
        Texture* texture = device_->texture(desc.depthAttachment->texture);
        PHI_ASSERT(texture != nullptr, "invalid depth attachment");
        device_->transition(commandBuffer_, *texture,
                            VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);

        depth.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        depth.imageView = texture->view;
        depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        depth.loadOp = toVkLoadOp(desc.depthAttachment->loadOp);
        depth.storeOp = toVkStoreOp(desc.depthAttachment->storeOp);
        depth.clearValue.depthStencil = {desc.depthAttachment->clearDepth, 0};

        depthHasStencil = rhi::hasStencil(texture->desc.format);
        extent = {texture->desc.width, texture->desc.height};
        depthTarget_ = desc.depthAttachment->texture;
    }

    VkRenderingInfo info{};
    info.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    info.renderArea = {{0, 0}, extent};
    info.layerCount = 1;
    info.colorAttachmentCount = static_cast<u32>(desc.colorAttachments.size());
    info.pColorAttachments = colors.data();
    info.pDepthAttachment = desc.depthAttachment != nullptr ? &depth : nullptr;
    info.pStencilAttachment = depthHasStencil ? &depth : nullptr;
    vkCmdBeginRendering(commandBuffer_, &info);
    rendering_ = true;
    resetCachedBindings();
}

void CommandList::endRendering() {
    PHI_ASSERT(rendering_, "endRendering without beginRendering");
    vkCmdEndRendering(commandBuffer_);
    rendering_ = false;
    resetCachedBindings();

    // Render targets that can be sampled (color or depth, e.g. a shadow map)
    // go back to a shader-readable state so later passes can bind them
    // without any explicit state management.
    const auto makeReadable = [&](rhi::TextureHandle handle) {
        Texture* texture = device_->texture(handle);
        if (texture != nullptr && !texture->swapchainImage &&
            hasFlag(texture->desc.usage, rhi::TextureUsage::Sampled)) {
            device_->transition(commandBuffer_, *texture, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        }
    };
    for (const rhi::TextureHandle handle : colorTargets_) {
        makeReadable(handle);
    }
    makeReadable(depthTarget_);
    colorTargets_.clear();
    depthTarget_ = {};
}

void CommandList::setViewport(const rhi::Viewport& viewport) {
    const VkViewport vkViewport{viewport.x,     viewport.y,        viewport.width,
                                viewport.height, viewport.minDepth, viewport.maxDepth};
    vkCmdSetViewport(commandBuffer_, 0, 1, &vkViewport);
}

void CommandList::clearDepthRect(const rhi::Rect& rect, f32 depth) {
    VkClearAttachment attachment{};
    attachment.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
    attachment.clearValue.depthStencil.depth = depth;
    const VkClearRect area{{{rect.x, rect.y}, {rect.width, rect.height}}, 0, 1};
    vkCmdClearAttachments(commandBuffer_, 1, &attachment, 1, &area);
}

void CommandList::setScissor(const rhi::Rect& scissor) {
    const VkRect2D rect{{scissor.x, scissor.y}, {scissor.width, scissor.height}};
    vkCmdSetScissor(commandBuffer_, 0, 1, &rect);
}

void CommandList::bindPipeline(rhi::PipelineHandle handle) {
    if (handle == boundPipelineHandle_ && boundPipeline_ != nullptr) {
        return;
    }
    const Pipeline* pipeline = device_->pipeline(handle);
    PHI_ASSERT(pipeline != nullptr, "invalid pipeline");
    vkCmdBindPipeline(commandBuffer_, pipeline->bindPoint, pipeline->handle);
    if (pipeline->layout != boundPipelineLayout_ || pipeline->bindPoint != boundBindPoint_) {
        boundBindGroups_.fill({});
        boundPipelineLayout_ = pipeline->layout;
        boundBindPoint_ = pipeline->bindPoint;
    }
    boundPipeline_ = pipeline;
    boundPipelineHandle_ = handle;
    ++stats_.pipelineBinds;
}

void CommandList::bindBindGroup(u32 setIndex, rhi::BindGroupHandle handle) {
    PHI_ASSERT(boundPipeline_ != nullptr, "bind a pipeline before its bind groups");
    const BindGroup* group = device_->bindGroup(handle);
    PHI_ASSERT(group != nullptr, "invalid bind group");
    if (!rendering_) {
        for (const auto& [texHandle, expectedLayout] : group->boundTextures) {
            if (Texture* texture = device_->texture(texHandle)) {
                device_->transition(commandBuffer_, *texture, expectedLayout);
                if (expectedLayout == VK_IMAGE_LAYOUT_GENERAL) {
                    storageTargets_.push_back(texHandle);
                }
            }
        }
    }
    if (setIndex < boundBindGroups_.size() && boundBindGroups_[setIndex] == handle) {
        return;
    }
    vkCmdBindDescriptorSets(commandBuffer_, boundPipeline_->bindPoint,
                            boundPipeline_->layout, setIndex, 1, &group->handle, 0, nullptr);
    if (setIndex < boundBindGroups_.size()) {
        boundBindGroups_[setIndex] = handle;
    }
    ++stats_.bindGroupBinds;
}

void CommandList::bindVertexBuffer(rhi::BufferHandle handle, u64 offset) {
    if (handle == boundVertexBuffer_ && offset == boundVertexOffset_) {
        return;
    }
    const Buffer* buffer = device_->buffer(handle);
    PHI_ASSERT(buffer != nullptr, "invalid vertex buffer");
    const VkDeviceSize vkOffset = offset;
    vkCmdBindVertexBuffers(commandBuffer_, 0, 1, &buffer->handle, &vkOffset);
    boundVertexBuffer_ = handle;
    boundVertexOffset_ = offset;
    ++stats_.bufferBinds;
}

void CommandList::bindIndexBuffer(rhi::BufferHandle handle, rhi::IndexType type, u64 offset) {
    if (handle == boundIndexBuffer_ && type == boundIndexType_ && offset == boundIndexOffset_) {
        return;
    }
    const Buffer* buffer = device_->buffer(handle);
    PHI_ASSERT(buffer != nullptr, "invalid index buffer");
    vkCmdBindIndexBuffer(commandBuffer_, buffer->handle, offset,
                         type == rhi::IndexType::UInt16 ? VK_INDEX_TYPE_UINT16
                                                        : VK_INDEX_TYPE_UINT32);
    boundIndexBuffer_ = handle;
    boundIndexType_ = type;
    boundIndexOffset_ = offset;
    ++stats_.bufferBinds;
}

void CommandList::pushConstants(u32 offset, std::span<const std::byte> data) {
    PHI_ASSERT(boundPipeline_ != nullptr, "bind a pipeline before pushing constants");
    PHI_ASSERT(boundPipeline_->pushConstantStages != 0,
                "the bound pipeline declares no push constants");
    vkCmdPushConstants(commandBuffer_, boundPipeline_->layout, boundPipeline_->pushConstantStages,
                       offset, static_cast<u32>(data.size()), data.data());
}

void CommandList::draw(u32 vertexCount, u32 instanceCount, u32 firstVertex, u32 firstInstance) {
    vkCmdDraw(commandBuffer_, vertexCount, instanceCount, firstVertex, firstInstance);
    ++stats_.drawCalls;
    stats_.instances += instanceCount;
    stats_.triangles += static_cast<u64>(vertexCount / 3) * instanceCount;
}

void CommandList::drawIndexed(u32 indexCount, u32 instanceCount, u32 firstIndex, i32 vertexOffset,
                              u32 firstInstance) {
    vkCmdDrawIndexed(commandBuffer_, indexCount, instanceCount, firstIndex, vertexOffset,
                     firstInstance);
    ++stats_.drawCalls;
    stats_.instances += instanceCount;
    stats_.triangles += static_cast<u64>(indexCount / 3) * instanceCount;
}

void CommandList::drawIndirect(rhi::BufferHandle indirectBuffer, u64 offset, u32 drawCount,
                               u32 stride) {
    PHI_ASSERT(rendering_, "drawIndirect outside of a rendering scope");
    const Buffer* buffer = device_->buffer(indirectBuffer);
    PHI_ASSERT(buffer != nullptr, "invalid indirect draw buffer");
    vkCmdDrawIndirect(commandBuffer_, buffer->handle, offset, drawCount, stride);
    stats_.drawCalls += drawCount;
}

void CommandList::drawIndexedIndirect(rhi::BufferHandle indirectBuffer, u64 offset, u32 drawCount,
                                      u32 stride) {
    PHI_ASSERT(rendering_, "drawIndexedIndirect outside of a rendering scope");
    const Buffer* buffer = device_->buffer(indirectBuffer);
    PHI_ASSERT(buffer != nullptr, "invalid indirect draw buffer");
    vkCmdDrawIndexedIndirect(commandBuffer_, buffer->handle, offset, drawCount, stride);
    stats_.drawCalls += drawCount;
}

void CommandList::dispatch(u32 groupCountX, u32 groupCountY, u32 groupCountZ) {
    PHI_ASSERT(!rendering_, "dispatch called inside a rendering scope");
    PHI_ASSERT(boundPipeline_ != nullptr &&
                   boundPipeline_->bindPoint == VK_PIPELINE_BIND_POINT_COMPUTE,
               "dispatch requires a bound compute pipeline");
    vkCmdDispatch(commandBuffer_, groupCountX, groupCountY, groupCountZ);
    ++stats_.dispatches;
}

void CommandList::dispatchIndirect(rhi::BufferHandle indirectBuffer, u64 offset) {
    PHI_ASSERT(!rendering_, "dispatchIndirect called inside a rendering scope");
    PHI_ASSERT(boundPipeline_ != nullptr &&
                   boundPipeline_->bindPoint == VK_PIPELINE_BIND_POINT_COMPUTE,
               "dispatchIndirect requires a bound compute pipeline");
    const Buffer* buffer = device_->buffer(indirectBuffer);
    PHI_ASSERT(buffer != nullptr, "invalid indirect dispatch buffer");
    vkCmdDispatchIndirect(commandBuffer_, buffer->handle, offset);
    ++stats_.dispatches;
}

void CommandList::computeBarrier() {
    PHI_ASSERT(!rendering_, "computeBarrier called inside a rendering scope");
    VkMemoryBarrier2 barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
    // A previous frame may still be fetching particles from the shared SSBO.
    barrier.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT;
    barrier.srcAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT;
    barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    barrier.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT |
                            VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT |
                            VK_ACCESS_2_TRANSFER_READ_BIT;
    VkDependencyInfo dependency{};
    dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dependency.memoryBarrierCount = 1;
    dependency.pMemoryBarriers = &barrier;
    vkCmdPipelineBarrier2(commandBuffer_, &dependency);
}

void CommandList::beginDebugGroup(std::string_view name) {
    device_->beginDebugLabel(commandBuffer_, name);
    device_->beginTimedSpan(name);
}

void CommandList::endDebugGroup() {
    device_->endTimedSpan();
    device_->endDebugLabel(commandBuffer_);
}

}  // namespace phi::vulkan
