#include "MeshFeature.hpp"

#include "ForwardRenderer.hpp"

#include <phi/assets/AssetManager.hpp>
#include <phi/scene/Components.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>

namespace phi::forward {

namespace {

constexpr usize kParallelThreshold = 2048;
constexpr usize kCullGrain = 2048;

[[nodiscard]] Vec4 pbrParamsOf(const render::MaterialDesc& desc) {
    return Vec4(desc.metallic, desc.roughness,
                desc.normalMap.valid() ? desc.normalStrength : 0.0f, desc.specular);
}

[[nodiscard]] Vec4 emissiveAoOf(const render::MaterialDesc& desc) {
    return Vec4(desc.emissive, desc.occlusionMap.valid() ? desc.occlusionStrength : 0.0f);
}

[[nodiscard]] Vec4 alphaParamsOf(const render::MaterialDesc& desc) {
    return Vec4(desc.alphaMode == render::AlphaMode::Mask ? desc.alphaCutoff : -1.0f, 0.0f, 0.0f, 0.0f);
}

[[nodiscard]] u64 opaqueKey(const GpuMaterial& material, render::MeshHandle mesh) {
    const u64 sided = material.desc.doubleSided ? (u64{1} << 63) : 0;
    const u64 mat = (u64{material.bindGroup.index} & 0x7FFFFFFFull) << 32;
    return sided | mat | mesh.index;
}

[[nodiscard]] u64 shadowKey(const GpuMaterial& material, render::MeshHandle mesh) {
    if (material.desc.alphaMode == render::AlphaMode::Mask) {
        // Masked casters group after opaque casters (bit 63 set), keyed by material + mesh.
        return (u64{1} << 63) | ((u64{material.bindGroup.index} & 0x7FFFFFFFull) << 32) | mesh.index;
    }
    const u64 sided = material.desc.doubleSided ? (u64{1} << 62) : 0;
    return sided | mesh.index;
}

}  // namespace

Result<> MeshFeature::onAttach(const render::RenderSetupContext& context) {
    jobs_ = context.services.tryGet<JobSystem>();
    auto& assets = context.services.get<assets::AssetManager>();
    const auto vertexBinary = assets.load<assets::ShaderBinary>("engine:/shaders/mesh.vert.spv");
    if (!vertexBinary) {
        return std::unexpected(vertexBinary.error());
    }
    const auto fragmentBinary = assets.load<assets::ShaderBinary>("engine:/shaders/mesh.frag.spv");
    if (!fragmentBinary) {
        return std::unexpected(fragmentBinary.error());
    }
    const auto shadowVertexBinary = assets.load<assets::ShaderBinary>("engine:/shaders/shadow.vert.spv");
    if (!shadowVertexBinary) {
        return std::unexpected(shadowVertexBinary.error());
    }
    const auto shadowFragmentBinary =
        assets.load<assets::ShaderBinary>("engine:/shaders/shadow.frag.spv");
    if (!shadowFragmentBinary) {
        return std::unexpected(shadowFragmentBinary.error());
    }
    const auto shadowMaskedVertexBinary =
        assets.load<assets::ShaderBinary>("engine:/shaders/shadow_masked.vert.spv");
    if (!shadowMaskedVertexBinary) {
        return std::unexpected(shadowMaskedVertexBinary.error());
    }
    const auto shadowMaskedFragmentBinary =
        assets.load<assets::ShaderBinary>("engine:/shaders/shadow_masked.frag.spv");
    if (!shadowMaskedFragmentBinary) {
        return std::unexpected(shadowMaskedFragmentBinary.error());
    }

    rhi::IDevice& device = context.device;
    const rhi::ShaderHandle vertexShader =
        device.createShader({rhi::ShaderStage::Vertex, (*vertexBinary)->words, "main", "mesh.vert"});
    const rhi::ShaderHandle fragmentShader = device.createShader(
        {rhi::ShaderStage::Fragment, (*fragmentBinary)->words, "main", "mesh.frag"});

    rhi::GraphicsPipelineDesc desc;
    desc.vertexShader = vertexShader;
    desc.fragmentShader = fragmentShader;
    desc.vertexLayout.stride = sizeof(assets::Vertex);
    desc.vertexLayout.attributes = {
        {0, rhi::VertexFormat::Float3, offsetof(assets::Vertex, position)},
        {1, rhi::VertexFormat::Float3, offsetof(assets::Vertex, normal)},
        {2, rhi::VertexFormat::Float2, offsetof(assets::Vertex, uv)},
        {3, rhi::VertexFormat::Float4, offsetof(assets::Vertex, tangent)},
    };
    objectLayout_ = device.createBindGroupLayout({
        {{0, rhi::BindingType::StorageBuffer, rhi::ShaderStage::Vertex}},
        "forward.objects layout",
    });
    objectBuffers_.assign(device.framesInFlight(), ObjectBuffer{});
    shadowObjectBuffers_.assign(device.framesInFlight(), ObjectBuffer{});
    desc.bindGroupLayouts = {context.frameLayout, renderer_->materialLayout(), objectLayout_};
    desc.colorFormats = {context.colorFormat};
    desc.depthFormat = context.depthFormat;
    desc.cullMode = rhi::CullMode::Back;
    desc.frontFace = rhi::FrontFace::CounterClockwise;
    desc.debugName = "forward.meshes";
    opaquePipeline_ = device.createGraphicsPipeline(desc);

    desc.cullMode = rhi::CullMode::None;
    desc.debugName = "forward.meshes.double_sided";
    opaqueDoubleSidedPipeline_ = device.createGraphicsPipeline(desc);

    // Transparent surfaces blend over what is behind them and must not hide
    // the transparent surfaces drawn after them.
    desc.cullMode = rhi::CullMode::Back;
    desc.blend = rhi::BlendMode::AlphaBlend;
    desc.depthWrite = false;
    desc.debugName = "forward.meshes.transparent";
    transparentPipeline_ = device.createGraphicsPipeline(desc);

    desc.cullMode = rhi::CullMode::None;
    desc.debugName = "forward.meshes.transparent.double_sided";
    transparentDoubleSidedPipeline_ = device.createGraphicsPipeline(desc);

    // Shadow casters: depth only, into the shadow map. Back faces (as seen
    // from the light) are drawn so lit surfaces do not shadow themselves.
    const rhi::ShaderHandle shadowVertexShader = device.createShader(
        {rhi::ShaderStage::Vertex, (*shadowVertexBinary)->words, "main", "shadow.vert"});
    const rhi::ShaderHandle shadowFragmentShader = device.createShader(
        {rhi::ShaderStage::Fragment, (*shadowFragmentBinary)->words, "main", "shadow.frag"});
    rhi::GraphicsPipelineDesc shadowDesc = desc;
    shadowDesc.vertexShader = shadowVertexShader;
    shadowDesc.fragmentShader = shadowFragmentShader;
    shadowDesc.vertexLayout.attributes = {
        {0, rhi::VertexFormat::Float3, offsetof(assets::Vertex, position)},
    };
    shadowDesc.colorFormats = {};
    shadowDesc.depthFormat = context.shadowFormat;
    shadowDesc.blend = rhi::BlendMode::Opaque;
    shadowDesc.depthWrite = true;
    shadowDesc.cullMode = rhi::CullMode::Front;
    shadowDesc.pushConstantSize = sizeof(u32) * 4;  // the cascade index (shadow.vert)
    shadowDesc.pushConstantStages = rhi::ShaderStage::Vertex;
    shadowDesc.debugName = "forward.meshes.shadows";
    shadowPipeline_ = device.createGraphicsPipeline(shadowDesc);

    shadowDesc.cullMode = rhi::CullMode::None;
    shadowDesc.debugName = "forward.meshes.shadows.double_sided";
    shadowDoubleSidedPipeline_ = device.createGraphicsPipeline(shadowDesc);

    // Alpha-masked shadow casters sample the material's albedo alpha.
    const rhi::ShaderHandle shadowMaskedVertexShader = device.createShader(
        {rhi::ShaderStage::Vertex, (*shadowMaskedVertexBinary)->words, "main", "shadow_masked.vert"});
    const rhi::ShaderHandle shadowMaskedFragmentShader = device.createShader(
        {rhi::ShaderStage::Fragment, (*shadowMaskedFragmentBinary)->words, "main", "shadow_masked.frag"});
    rhi::GraphicsPipelineDesc maskedShadowDesc = shadowDesc;
    maskedShadowDesc.vertexShader = shadowMaskedVertexShader;
    maskedShadowDesc.fragmentShader = shadowMaskedFragmentShader;
    maskedShadowDesc.vertexLayout.attributes = {
        {0, rhi::VertexFormat::Float3, offsetof(assets::Vertex, position)},
        {2, rhi::VertexFormat::Float2, offsetof(assets::Vertex, uv)},
    };
    maskedShadowDesc.cullMode = rhi::CullMode::None;
    maskedShadowDesc.debugName = "forward.meshes.shadows.masked";
    shadowMaskedPipeline_ = device.createGraphicsPipeline(maskedShadowDesc);

    // The pipelines keep what they need from the shader modules.
    device.destroyShader(vertexShader);
    device.destroyShader(fragmentShader);
    device.destroyShader(shadowVertexShader);
    device.destroyShader(shadowFragmentShader);
    device.destroyShader(shadowMaskedVertexShader);
    device.destroyShader(shadowMaskedFragmentShader);
    return {};
}

void MeshFeature::onDetach(rhi::IDevice& device) {
    for (const auto* buffers : {&objectBuffers_, &shadowObjectBuffers_}) {
        for (const ObjectBuffer& slot : *buffers) {
            device.destroyBindGroup(slot.bindGroup);
            device.destroyBuffer(slot.buffer);
        }
    }
    objectBuffers_.clear();
    shadowObjectBuffers_.clear();
    device.destroyBindGroupLayout(objectLayout_);
    device.destroyPipeline(opaquePipeline_);
    device.destroyPipeline(opaqueDoubleSidedPipeline_);
    device.destroyPipeline(transparentPipeline_);
    device.destroyPipeline(transparentDoubleSidedPipeline_);
    device.destroyPipeline(shadowPipeline_);
    device.destroyPipeline(shadowDoubleSidedPipeline_);
    device.destroyPipeline(shadowMaskedPipeline_);
    shadowPipeline_ = {};
    shadowDoubleSidedPipeline_ = {};
    shadowMaskedPipeline_ = {};
    objectLayout_ = {};
    opaquePipeline_ = {};
    opaqueDoubleSidedPipeline_ = {};
    transparentPipeline_ = {};
    transparentDoubleSidedPipeline_ = {};
    jobs_ = nullptr;
}

void MeshFeature::ensureObjectCapacity(rhi::IDevice& device, ObjectBuffer& slot, usize count) {
    if (slot.capacity >= count) {
        return;
    }
    // Released once the frames using them are done (deferred by the device).
    device.destroyBindGroup(slot.bindGroup);
    device.destroyBuffer(slot.buffer);

    slot.capacity = std::max<usize>(std::bit_ceil(count), 256);
    rhi::BufferDesc bufferDesc;
    bufferDesc.size = slot.capacity * sizeof(ObjectData);
    bufferDesc.usage = rhi::BufferUsage::Storage;
    bufferDesc.memory = rhi::MemoryUsage::CpuToGpu;
    bufferDesc.debugName = "forward.objects";
    slot.buffer = device.createBuffer(bufferDesc);

    rhi::BindGroupDesc groupDesc;
    groupDesc.layout = objectLayout_;
    rhi::BindGroupEntry entry;
    entry.binding = 0;
    entry.buffer = slot.buffer;
    groupDesc.entries.push_back(entry);
    groupDesc.debugName = "forward.objects";
    slot.bindGroup = device.createBindGroup(groupDesc);
}

void MeshFeature::render(const render::RenderFrameContext& context) {
    if (context.world == nullptr) {
        return;
    }
    const auto* renderers = context.world->storage<render::MeshRenderer>();
    const auto* transforms = context.world->storage<scene::WorldTransform>();
    if (renderers == nullptr || transforms == nullptr || renderers->size() == 0) {
        return;
    }

    opaqueBucketLookup_.clear();
    opaqueBucketOrder_.clear();
    transparent_.clear();
    u32 activeBuckets = 0;
    usize opaqueCount = 0;

    u64 lastKey = ~u64{0};
    u32 lastBucket = 0;
    const auto addOpaque = [&](u64 key, const GpuMesh* mesh, const GpuMaterial& material, const Mat4* model) {
        u32 bucketIndex = lastBucket;
        if (key != lastKey) {
            const auto [it, inserted] = opaqueBucketLookup_.emplace(key, activeBuckets);
            if (inserted) {
                if (activeBuckets == opaqueBuckets_.size()) {
                    opaqueBuckets_.emplace_back();
                }
                OpaqueBucket& bucket = opaqueBuckets_[activeBuckets];
                bucket.key = key;
                bucket.material = material.bindGroup;
                bucket.mesh = mesh;
                bucket.baseColor = material.desc.baseColor;
                bucket.pbrParams = pbrParamsOf(material.desc);
                bucket.emissiveAo = emissiveAoOf(material.desc);
                bucket.alphaParams = alphaParamsOf(material.desc);
                bucket.doubleSided = material.desc.doubleSided;
                bucket.models.clear();
                opaqueBucketOrder_.push_back(activeBuckets);
                ++activeBuckets;
            }
            bucketIndex = it->second;
            lastKey = key;
            lastBucket = bucketIndex;
        }
        opaqueBuckets_[bucketIndex].models.push_back(model);
        ++opaqueCount;
    };

    const render::Frustum frustum(context.camera.viewProjection);
    const auto* lods = context.world->storage<render::LodGroup>();
    const std::span<const u32> entities = renderers->entities();
    const std::span<const render::MeshRenderer> items = renderers->values();
    const usize count = entities.size();

    if (jobs_ != nullptr && count >= kParallelThreshold) {
        const usize chunkCount = (count + kCullGrain - 1) / kCullGrain;
        if (cullChunks_.size() < chunkCount) {
            cullChunks_.resize(chunkCount);
        }
        jobs_->parallelFor(count, kCullGrain, [&](usize begin, usize end) {
            CullChunk& chunk = cullChunks_[begin / kCullGrain];
            chunk.opaque.clear();
            chunk.transparent.clear();
            render::MeshHandle lastMeshHandle;
            const GpuMesh* lastMesh = nullptr;
            render::MaterialHandle lastMatHandle;
            const GpuMaterial* lastMat = nullptr;
            for (usize i = begin; i < end; ++i) {
                const render::MeshRenderer& renderable = items[i];
                if (!renderable.visible) {
                    continue;
                }
                const scene::WorldTransform* transform = transforms->tryGet(entities[i]);
                if (transform == nullptr) {
                    continue;
                }
                render::MeshHandle meshHandle = renderable.mesh;
                const GpuMesh* mesh =
                    meshHandle == lastMeshHandle ? lastMesh : renderer_->mesh(meshHandle);
                lastMeshHandle = meshHandle;
                lastMesh = mesh;
                if (mesh == nullptr) {
                    continue;
                }
                const render::BoundingSphere bounds = render::transformSphere(mesh->bounds, transform->matrix);
                if (!frustum.intersects(bounds)) {
                    continue;
                }
                if (lods != nullptr) {
                    if (const render::LodGroup* lodGroup = lods->tryGet(entities[i])) {
                        const render::MeshHandle lodHandle =
                            render::selectLodMesh(*lodGroup, bounds, context.camera, meshHandle);
                        if (lodHandle != meshHandle) {
                            if (const GpuMesh* lodMesh = renderer_->mesh(lodHandle)) {
                                meshHandle = lodHandle;
                                mesh = lodMesh;
                            }
                        }
                    }
                }
                const GpuMaterial& material =
                    (lastMat != nullptr && renderable.material == lastMatHandle)
                        ? *lastMat
                        : renderer_->materialOrDefault(renderable.material);
                lastMatHandle = renderable.material;
                lastMat = &material;
                if (material.desc.alphaMode == render::AlphaMode::Blend) {
                    const Vec3 offset = bounds.center - context.camera.position;
                    const f32 distanceSquared = glm::dot(offset, offset);
                    chunk.transparent.push_back({~u64{std::bit_cast<u32>(distanceSquared)}, material.bindGroup, mesh,
                                                 &material, &transform->matrix, material.desc.doubleSided});
                } else {
                    chunk.opaque.push_back({opaqueKey(material, meshHandle), mesh, &material, &transform->matrix});
                }
            }
        });
        for (usize c = 0; c < chunkCount; ++c) {
            const CullChunk& chunk = cullChunks_[c];
            for (const OpaqueRef& ref : chunk.opaque) {
                addOpaque(ref.key, ref.mesh, *ref.material, ref.model);
            }
            if (!chunk.transparent.empty()) {
                transparent_.insert(transparent_.end(), chunk.transparent.begin(), chunk.transparent.end());
            }
        }
    } else {
        render::MeshHandle lastMeshHandle;
        const GpuMesh* lastMesh = nullptr;
        render::MaterialHandle lastMatHandle;
        const GpuMaterial* lastMat = nullptr;
        for (usize i = 0; i < count; ++i) {
            const render::MeshRenderer& renderable = items[i];
            if (!renderable.visible) {
                continue;
            }
            const scene::WorldTransform* transform = transforms->tryGet(entities[i]);
            if (transform == nullptr) {
                continue;
            }
            render::MeshHandle meshHandle = renderable.mesh;
            const GpuMesh* mesh =
                meshHandle == lastMeshHandle ? lastMesh : renderer_->mesh(meshHandle);
            lastMeshHandle = meshHandle;
            lastMesh = mesh;
            if (mesh == nullptr) {
                continue;  // destroyed or never assigned
            }
            const render::BoundingSphere bounds = render::transformSphere(mesh->bounds, transform->matrix);
            if (!frustum.intersects(bounds)) {
                continue;  // outside the view
            }
            if (lods != nullptr) {
                if (const render::LodGroup* lodGroup = lods->tryGet(entities[i])) {
                    const render::MeshHandle lodHandle =
                        render::selectLodMesh(*lodGroup, bounds, context.camera, meshHandle);
                    if (lodHandle != meshHandle) {
                        if (const GpuMesh* lodMesh = renderer_->mesh(lodHandle)) {
                            meshHandle = lodHandle;
                            mesh = lodMesh;
                        }
                    }
                }
            }
            const GpuMaterial& material =
                (lastMat != nullptr && renderable.material == lastMatHandle)
                    ? *lastMat
                    : renderer_->materialOrDefault(renderable.material);
            lastMatHandle = renderable.material;
            lastMat = &material;
            if (material.desc.alphaMode == render::AlphaMode::Blend) {
                // Back to front: larger distances first. A non-negative float
                // orders like its bit pattern, so the complement sorts it
                // descending.
                const Vec3 offset = bounds.center - context.camera.position;
                const f32 distanceSquared = glm::dot(offset, offset);
                transparent_.push_back({~u64{std::bit_cast<u32>(distanceSquared)}, material.bindGroup, mesh,
                                        &material, &transform->matrix, material.desc.doubleSided});
            } else {
                addOpaque(opaqueKey(material, meshHandle), mesh, material, &transform->matrix);
            }
        }
    }

    if (opaqueCount == 0 && transparent_.empty()) {
        return;
    }

    // Sort only the distinct opaque (cull mode, material, mesh) buckets and the transparent instances.
    std::sort(opaqueBucketOrder_.begin(), opaqueBucketOrder_.end(),
              [this](u32 a, u32 b) { return opaqueBuckets_[a].key < opaqueBuckets_[b].key; });
    std::sort(transparent_.begin(), transparent_.end(),
              [](const TransparentItem& a, const TransparentItem& b) { return a.key < b.key; });

    // Compute per-bucket instance offsets and lay out ObjectData directly into objects_.
    u32 offset = 0;
    for (const u32 bucketIndex : opaqueBucketOrder_) {
        opaqueBuckets_[bucketIndex].instanceOffset = offset;
        offset += static_cast<u32>(opaqueBuckets_[bucketIndex].models.size());
    }
    objects_.resize(opaqueCount + transparent_.size());
    ObjectData* out = objects_.data();
    if (jobs_ != nullptr && opaqueCount >= kParallelThreshold) {
        for (const u32 bucketIndex : opaqueBucketOrder_) {
            const OpaqueBucket& bucket = opaqueBuckets_[bucketIndex];
            const std::span<const Mat4* const> models = bucket.models;
            ObjectData* dst = out + bucket.instanceOffset;
            if (models.size() >= kParallelThreshold) {
                jobs_->parallelFor(models.size(), kCullGrain, [&](usize begin, usize end) {
                    for (usize i = begin; i < end; ++i) {
                        dst[i] = {*models[i], bucket.baseColor, bucket.pbrParams, bucket.emissiveAo,
                                  bucket.alphaParams};
                    }
                });
            } else {
                for (usize i = 0; i < models.size(); ++i) {
                    dst[i] = {*models[i], bucket.baseColor, bucket.pbrParams, bucket.emissiveAo, bucket.alphaParams};
                }
            }
        }
    } else {
        for (const u32 bucketIndex : opaqueBucketOrder_) {
            const OpaqueBucket& bucket = opaqueBuckets_[bucketIndex];
            ObjectData* dst = out + bucket.instanceOffset;
            for (usize i = 0; i < bucket.models.size(); ++i) {
                dst[i] = {*bucket.models[i], bucket.baseColor, bucket.pbrParams, bucket.emissiveAo,
                          bucket.alphaParams};
            }
        }
    }
    ObjectData* transparentOut = out + opaqueCount;
    for (usize i = 0; i < transparent_.size(); ++i) {
        const TransparentItem& item = transparent_[i];
        const render::MaterialDesc& desc = item.gpuMaterial->desc;
        transparentOut[i] = {*item.model, desc.baseColor, pbrParamsOf(desc), emissiveAoOf(desc), alphaParamsOf(desc)};
    }

    ObjectBuffer& slot = objectBuffers_[context.device.frameSlot()];
    ensureObjectCapacity(context.device, slot, objects_.size());
    context.device.writeBuffer(slot.buffer, rhi::asBytes(std::span<const ObjectData>(objects_)));

    // Draw opaque and alpha-masked buckets (each bucket is one instanced draw)...
    rhi::ICommandList& commands = context.commands;
    commands.beginDebugGroup("forward.meshes");
    if (!opaqueBucketOrder_.empty()) {
        rhi::PipelineHandle boundPipeline;
        rhi::BindGroupHandle boundMaterial;
        const GpuMesh* boundMesh = nullptr;
        for (const u32 bucketIndex : opaqueBucketOrder_) {
            const OpaqueBucket& bucket = opaqueBuckets_[bucketIndex];
            const u32 instanceCount = static_cast<u32>(bucket.models.size());
            const rhi::PipelineHandle targetPipeline =
                bucket.doubleSided ? opaqueDoubleSidedPipeline_ : opaquePipeline_;
            if (targetPipeline != boundPipeline) {
                commands.bindPipeline(targetPipeline);
                commands.bindBindGroup(0, context.frameBindGroup);
                commands.bindBindGroup(2, slot.bindGroup);
                boundPipeline = targetPipeline;
                boundMaterial = {};
            }
            if (bucket.material != boundMaterial) {
                commands.bindBindGroup(1, bucket.material);
                boundMaterial = bucket.material;
            }
            if (bucket.mesh != boundMesh) {
                commands.bindVertexBuffer(bucket.mesh->vertexBuffer);
                commands.bindIndexBuffer(bucket.mesh->indexBuffer, rhi::IndexType::UInt32);
                boundMesh = bucket.mesh;
            }
            commands.drawIndexed(bucket.mesh->indexCount, instanceCount, 0, 0, bucket.instanceOffset);
        }
    }

    // ...and transparent instances (merging consecutive runs sharing pipeline, material, and mesh).
    if (!transparent_.empty()) {
        rhi::PipelineHandle boundPipeline;
        rhi::BindGroupHandle boundMaterial;
        const GpuMesh* boundMesh = nullptr;
        const u32 baseOffset = static_cast<u32>(opaqueCount);
        for (usize begin = 0; begin < transparent_.size();) {
            const TransparentItem& first = transparent_[begin];
            usize end = begin + 1;
            while (end < transparent_.size() && transparent_[end].doubleSided == first.doubleSided &&
                   transparent_[end].material == first.material && transparent_[end].mesh == first.mesh) {
                ++end;
            }
            const rhi::PipelineHandle targetPipeline =
                first.doubleSided ? transparentDoubleSidedPipeline_ : transparentPipeline_;
            if (targetPipeline != boundPipeline) {
                commands.bindPipeline(targetPipeline);
                commands.bindBindGroup(0, context.frameBindGroup);
                commands.bindBindGroup(2, slot.bindGroup);
                boundPipeline = targetPipeline;
                boundMaterial = {};
            }
            if (first.material != boundMaterial) {
                commands.bindBindGroup(1, first.material);
                boundMaterial = first.material;
            }
            if (first.mesh != boundMesh) {
                commands.bindVertexBuffer(first.mesh->vertexBuffer);
                commands.bindIndexBuffer(first.mesh->indexBuffer, rhi::IndexType::UInt32);
                boundMesh = first.mesh;
            }
            commands.drawIndexed(first.mesh->indexCount, static_cast<u32>(end - begin), 0, 0,
                                 baseOffset + static_cast<u32>(begin));
            begin = end;
        }
    }
    commands.endDebugGroup();
}

void MeshFeature::renderShadows(const render::RenderFrameContext& context) {
    if (context.world == nullptr) {
        return;
    }
    // Opaque and alpha-masked meshes, gathered once per frame (at the first
    // shadow view) and bucketed by (cull mode, [material], mesh)...
    if (context.firstShadowView) {
        shadowObjectsUsed_ = 0;
        shadowBucketLookup_.clear();
        shadowBucketOrder_.clear();
        u32 activeBuckets = 0;

        const auto* renderers = context.world->storage<render::MeshRenderer>();
        const auto* transforms = context.world->storage<scene::WorldTransform>();
        const auto* lods = context.world->storage<render::LodGroup>();
        if (renderers != nullptr && transforms != nullptr && renderers->size() > 0) {
            const auto shadowMeshHandleOf = [&](u32 entityIndex, render::MeshHandle fallback) {
                if (lods != nullptr) {
                    if (const render::LodGroup* group = lods->tryGet(entityIndex)) {
                        if (group->shadowLod >= 0 &&
                            static_cast<usize>(group->shadowLod) < group->levels.size() &&
                            group->levels[static_cast<usize>(group->shadowLod)].mesh.valid()) {
                            return group->levels[static_cast<usize>(group->shadowLod)].mesh;
                        }
                    }
                }
                return fallback;
            };
            const std::span<const u32> entities = renderers->entities();
            const std::span<const render::MeshRenderer> items = renderers->values();
            const usize count = entities.size();

            u64 lastKey = ~u64{0};
            u32 lastBucket = 0;
            const auto addShadow = [&](u64 key, const GpuMesh* mesh, const GpuMaterial& material,
                                       const Mat4* model, const render::BoundingSphere& bounds) {
                u32 bucketIndex = lastBucket;
                if (key != lastKey) {
                    const auto [it, inserted] = shadowBucketLookup_.emplace(key, activeBuckets);
                    if (inserted) {
                        if (activeBuckets == shadowBuckets_.size()) {
                            shadowBuckets_.emplace_back();
                        }
                        ShadowMeshBucket& bucket = shadowBuckets_[activeBuckets];
                        bucket.key = key;
                        bucket.mesh = mesh;
                        bucket.alphaMasked = material.desc.alphaMode == render::AlphaMode::Mask;
                        bucket.doubleSided = material.desc.doubleSided;
                        bucket.material = bucket.alphaMasked ? material.bindGroup : rhi::BindGroupHandle{};
                        bucket.baseAlpha = material.desc.baseColor.a;
                        bucket.alphaCutoff = bucket.alphaMasked ? material.desc.alphaCutoff : -1.0f;
                        bucket.bounds.clear();
                        bucket.models.clear();
                        shadowBucketOrder_.push_back(activeBuckets);
                        ++activeBuckets;
                    }
                    bucketIndex = it->second;
                    lastKey = key;
                    lastBucket = bucketIndex;
                }
                ShadowMeshBucket& bucket = shadowBuckets_[bucketIndex];
                bucket.bounds.push_back(bounds);
                bucket.models.push_back(model);
            };

            if (jobs_ != nullptr && count >= kParallelThreshold) {
                shadowGather_.resize(count);
                jobs_->parallelFor(count, kCullGrain, [&](usize begin, usize end) {
                    render::MeshHandle lastMeshHandle;
                    const GpuMesh* lastMesh = nullptr;
                    render::MaterialHandle lastMatHandle;
                    const GpuMaterial* lastMat = nullptr;
                    for (usize i = begin; i < end; ++i) {
                        const render::MeshRenderer& renderable = items[i];
                        if (!renderable.visible) {
                            shadowGather_[i].mesh = nullptr;
                            continue;
                        }
                        const scene::WorldTransform* transform = transforms->tryGet(entities[i]);
                        if (transform == nullptr) {
                            shadowGather_[i].mesh = nullptr;
                            continue;
                        }
                        const render::MeshHandle shadowMesh = shadowMeshHandleOf(entities[i], renderable.mesh);
                        const GpuMesh* mesh =
                            shadowMesh == lastMeshHandle ? lastMesh : renderer_->mesh(shadowMesh);
                        lastMeshHandle = shadowMesh;
                        lastMesh = mesh;
                        if (mesh == nullptr) {
                            shadowGather_[i].mesh = nullptr;
                            continue;
                        }
                        const GpuMaterial& material =
                            (lastMat != nullptr && renderable.material == lastMatHandle)
                                ? *lastMat
                                : renderer_->materialOrDefault(renderable.material);
                        lastMatHandle = renderable.material;
                        lastMat = &material;
                        if (material.desc.alphaMode == render::AlphaMode::Blend) {
                            shadowGather_[i].mesh = nullptr;
                            continue;
                        }
                        shadowGather_[i] = {shadowKey(material, shadowMesh), mesh, &material,
                                            &transform->matrix,
                                            render::transformSphere(mesh->bounds, transform->matrix)};
                    }
                });
                for (usize i = 0; i < count; ++i) {
                    const ShadowCandidate& candidate = shadowGather_[i];
                    if (candidate.mesh != nullptr) {
                        addShadow(candidate.key, candidate.mesh, *candidate.material, candidate.model,
                                  candidate.bounds);
                    }
                }
            } else {
                render::MeshHandle lastMeshHandle;
                const GpuMesh* lastMesh = nullptr;
                render::MaterialHandle lastMatHandle;
                const GpuMaterial* lastMat = nullptr;
                for (usize i = 0; i < count; ++i) {
                    const render::MeshRenderer& renderable = items[i];
                    if (!renderable.visible) {
                        continue;
                    }
                    const scene::WorldTransform* transform = transforms->tryGet(entities[i]);
                    if (transform == nullptr) {
                        continue;
                    }
                    const render::MeshHandle shadowMesh = shadowMeshHandleOf(entities[i], renderable.mesh);
                    const GpuMesh* mesh =
                        shadowMesh == lastMeshHandle ? lastMesh : renderer_->mesh(shadowMesh);
                    lastMeshHandle = shadowMesh;
                    lastMesh = mesh;
                    if (mesh == nullptr) {
                        continue;
                    }
                    const GpuMaterial& material =
                        (lastMat != nullptr && renderable.material == lastMatHandle)
                            ? *lastMat
                            : renderer_->materialOrDefault(renderable.material);
                    lastMatHandle = renderable.material;
                    lastMat = &material;
                    if (material.desc.alphaMode == render::AlphaMode::Blend) {
                        continue;
                    }
                    addShadow(shadowKey(material, shadowMesh), mesh, material, &transform->matrix,
                              render::transformSphere(mesh->bounds, transform->matrix));
                }
            }
            std::sort(shadowBucketOrder_.begin(), shadowBucketOrder_.end(),
                      [this](u32 a, u32 b) { return shadowBuckets_[a].key < shadowBuckets_[b].key; });
        }
    }

    if (shadowBucketOrder_.empty()) {
        return;
    }

    // ...then each cascade culls the compact bounding-sphere arrays directly
    // into the upload buffer, already grouped by pipeline and mesh.
    objects_.clear();
    shadowBatches_.clear();
    const render::Frustum lightVolume(context.camera.viewProjection);
    for (const u32 bucketIndex : shadowBucketOrder_) {
        const ShadowMeshBucket& bucket = shadowBuckets_[bucketIndex];
        const usize batchStart = objects_.size();
        const std::span<const render::BoundingSphere> bounds = bucket.bounds;
        const std::span<const Mat4* const> models = bucket.models;
        const Vec4 baseColor(0.0f, 0.0f, 0.0f, bucket.baseAlpha);
        const Vec4 alphaParams(bucket.alphaCutoff, 0.0f, 0.0f, 0.0f);
        for (usize i = 0; i < bounds.size(); ++i) {
            if (lightVolume.intersects(bounds[i])) {
                objects_.push_back({*models[i], baseColor, Vec4(0.0f), Vec4(0.0f), alphaParams});
            }
        }
        if (objects_.size() > batchStart) {
            shadowBatches_.push_back({bucket.mesh, bucket.material, bucket.doubleSided, bucket.alphaMasked,
                                      static_cast<u32>(batchStart),
                                      static_cast<u32>(objects_.size() - batchStart)});
        }
    }
    if (shadowBatches_.empty()) {
        return;
    }

    // The shadow views of a frame share the buffer: each writes after the
    // previous one, so none overwrites what an earlier draw still reads.
    const usize first = shadowObjectsUsed_;
    shadowObjectsUsed_ += objects_.size();
    ObjectBuffer& slot = shadowObjectBuffers_[context.device.frameSlot()];
    ensureObjectCapacity(context.device, slot, shadowObjectsUsed_);
    context.device.writeBuffer(slot.buffer, rhi::asBytes(std::span<const ObjectData>(objects_)),
                               first * sizeof(ObjectData));

    rhi::ICommandList& commands = context.commands;
    const std::array<u32, 4> cascade = {context.shadowCascade, 0, 0, 0};
    rhi::PipelineHandle boundPipeline;
    rhi::BindGroupHandle boundMaterial;
    const GpuMesh* boundMesh = nullptr;
    for (const ShadowBatch& batch : shadowBatches_) {
        const rhi::PipelineHandle targetPipeline =
            batch.alphaMasked ? shadowMaskedPipeline_
                              : (batch.doubleSided ? shadowDoubleSidedPipeline_ : shadowPipeline_);
        if (targetPipeline != boundPipeline) {
            commands.bindPipeline(targetPipeline);
            commands.bindBindGroup(0, context.frameBindGroup);
            commands.bindBindGroup(2, slot.bindGroup);
            commands.pushConstants(0, rhi::asBytes(cascade));
            boundPipeline = targetPipeline;
            boundMaterial = {};
        }
        if (batch.alphaMasked && batch.material != boundMaterial) {
            commands.bindBindGroup(1, batch.material);
            boundMaterial = batch.material;
        }
        if (batch.mesh != boundMesh) {
            commands.bindVertexBuffer(batch.mesh->vertexBuffer);
            commands.bindIndexBuffer(batch.mesh->indexBuffer, rhi::IndexType::UInt32);
            boundMesh = batch.mesh;
        }
        commands.drawIndexed(batch.mesh->indexCount, batch.instanceCount, 0, 0,
                             static_cast<u32>(first) + batch.firstInstance);
    }
}

}  // namespace phi::forward
