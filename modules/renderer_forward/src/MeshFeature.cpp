#include "MeshFeature.hpp"

#include "ForwardRenderer.hpp"

#include <phi/assets/AssetManager.hpp>
#include <phi/scene/Components.hpp>

#include <algorithm>
#include <limits>
#include <array>
#include <bit>
#include <cstddef>
#include <cstring>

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

[[nodiscard]] Vec4 alphaParamsOf(const render::MaterialDesc& desc, u32 boneOffset = 0, u32 boneCount = 0) {
    // Negative alpha cutoffs are free on opaque surfaces. -2 enables
    // tangent-space parallax, -3 selects world-space rock mapping.
    const f32 opaque = desc.alphaMode == render::AlphaMode::Opaque
                         ? -1.0f - static_cast<f32>(desc.relief) : -1.0f;
    return Vec4(desc.alphaMode == render::AlphaMode::Mask ? desc.alphaCutoff : opaque,
                boneCount > 0 ? static_cast<f32>(boneOffset) : desc.windStrength,
                static_cast<f32>(boneCount), desc.subsurface);
}

[[nodiscard]] u64 opaqueKey(const GpuMaterial& material, render::MeshHandle mesh, bool skinned) {
    const u64 sided = material.desc.doubleSided ? (u64{1} << 63) : 0;
    const u64 skin = skinned ? (u64{1} << 62) : 0;
    const u64 mat = (u64{material.bindGroup.index} & 0x3FFFFFFFull) << 32;
    return sided | skin | mat | mesh.index;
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
    const auto zVertex = assets.load<assets::ShaderBinary>("engine:/shaders/depth.vert.spv");
    const auto zFragment = assets.load<assets::ShaderBinary>("engine:/shaders/depth.frag.spv");
    if (!zVertex || !zFragment) {
        return std::unexpected(!zVertex ? zVertex.error() : zFragment.error());
    }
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
    const auto skinnedVertexBinary =
        assets.load<assets::ShaderBinary>("engine:/shaders/skinned_mesh.vert.spv");
    if (!skinnedVertexBinary) {
        return std::unexpected(skinnedVertexBinary.error());
    }
    const auto skinnedShadowVertexBinary =
        assets.load<assets::ShaderBinary>("engine:/shaders/skinned_shadow.vert.spv");
    if (!skinnedShadowVertexBinary) {
        return std::unexpected(skinnedShadowVertexBinary.error());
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
        {{0, rhi::BindingType::StorageBuffer, rhi::ShaderStage::Vertex},
         {1, rhi::BindingType::StorageBuffer, rhi::ShaderStage::Vertex}},
        "forward.objects layout",
    });
    residents_.resize(device.framesInFlight());
    residentBuffers_.assign(device.framesInFlight(), ObjectBuffer{});
    objectBuffers_.assign(device.framesInFlight(), ObjectBuffer{});
    shadowObjectBuffers_.assign(device.framesInFlight(), ObjectBuffer{});
    desc.bindGroupLayouts = {context.frameLayout, renderer_->materialLayout(), objectLayout_};
    desc.colorFormats = {context.colorFormat};
    desc.depthFormat = context.depthFormat;
    desc.cullMode = rhi::CullMode::Back;
    desc.frontFace = rhi::FrontFace::CounterClockwise;
    if (renderer_->prepass()) {
        auto z = desc;
        z.colorWrite = false;
        z.vertexLayout.attributes.resize(1);
        z.vertexShader = device.createShader({rhi::ShaderStage::Vertex, (*zVertex)->words, "main", "depth.vert"});
        z.fragmentShader = device.createShader({rhi::ShaderStage::Fragment, (*zFragment)->words, "main", "depth.frag"});
        z.debugName = "opaque depth";
        depthPipeline_ = device.createGraphicsPipeline(z);
        device.destroyShader(z.vertexShader);
        device.destroyShader(z.fragmentShader);
        desc.depthCompare = rhi::CompareOp::LessOrEqual;
    }
    desc.debugName = "forward.meshes";
    opaquePipeline_ = device.createGraphicsPipeline(desc);

    desc.depthCompare = rhi::CompareOp::Less;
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

    // Skinned mesh pipelines (PBR color + shadows) using GpuSkinnedVertex layout.
    const rhi::ShaderHandle skinnedVertexShader = device.createShader(
        {rhi::ShaderStage::Vertex, (*skinnedVertexBinary)->words, "main", "skinned_mesh.vert"});
    const rhi::ShaderHandle skinnedShadowVertexShader = device.createShader(
        {rhi::ShaderStage::Vertex, (*skinnedShadowVertexBinary)->words, "main", "skinned_shadow.vert"});

    rhi::GraphicsPipelineDesc skinnedDesc = desc;
    skinnedDesc.vertexShader = skinnedVertexShader;
    skinnedDesc.fragmentShader = fragmentShader;
    skinnedDesc.vertexLayout.stride = sizeof(GpuSkinnedVertex);
    skinnedDesc.vertexLayout.attributes = {
        {0, rhi::VertexFormat::Float3, offsetof(GpuSkinnedVertex, base) + offsetof(assets::Vertex, position)},
        {1, rhi::VertexFormat::Float3, offsetof(GpuSkinnedVertex, base) + offsetof(assets::Vertex, normal)},
        {2, rhi::VertexFormat::Float2, offsetof(GpuSkinnedVertex, base) + offsetof(assets::Vertex, uv)},
        {3, rhi::VertexFormat::Float4, offsetof(GpuSkinnedVertex, base) + offsetof(assets::Vertex, tangent)},
        {4, rhi::VertexFormat::UInt4, offsetof(GpuSkinnedVertex, joints)},
        {5, rhi::VertexFormat::Float4, offsetof(GpuSkinnedVertex, weights)},
    };
    skinnedDesc.blend = rhi::BlendMode::Opaque;
    skinnedDesc.depthWrite = true;
    skinnedDesc.cullMode = rhi::CullMode::Back;
    skinnedDesc.debugName = "forward.meshes.skinned";
    skinnedOpaquePipeline_ = device.createGraphicsPipeline(skinnedDesc);

    skinnedDesc.cullMode = rhi::CullMode::None;
    skinnedDesc.debugName = "forward.meshes.skinned.double_sided";
    skinnedOpaqueDoubleSidedPipeline_ = device.createGraphicsPipeline(skinnedDesc);

    skinnedDesc.cullMode = rhi::CullMode::Back;
    skinnedDesc.blend = rhi::BlendMode::AlphaBlend;
    skinnedDesc.depthWrite = false;
    skinnedDesc.debugName = "forward.meshes.skinned.transparent";
    skinnedTransparentPipeline_ = device.createGraphicsPipeline(skinnedDesc);

    skinnedDesc.cullMode = rhi::CullMode::None;
    skinnedDesc.debugName = "forward.meshes.skinned.transparent.double_sided";
    skinnedTransparentDoubleSidedPipeline_ = device.createGraphicsPipeline(skinnedDesc);

    rhi::GraphicsPipelineDesc skinnedShadowDesc = shadowDesc;
    skinnedShadowDesc.vertexShader = skinnedShadowVertexShader;
    skinnedShadowDesc.fragmentShader = shadowFragmentShader;
    skinnedShadowDesc.vertexLayout.stride = sizeof(GpuSkinnedVertex);
    skinnedShadowDesc.vertexLayout.attributes = {
        {0, rhi::VertexFormat::Float3, offsetof(GpuSkinnedVertex, base) + offsetof(assets::Vertex, position)},
        {4, rhi::VertexFormat::UInt4, offsetof(GpuSkinnedVertex, joints)},
        {5, rhi::VertexFormat::Float4, offsetof(GpuSkinnedVertex, weights)},
    };
    skinnedShadowDesc.cullMode = rhi::CullMode::Front;
    skinnedShadowDesc.debugName = "forward.meshes.skinned.shadows";
    skinnedShadowPipeline_ = device.createGraphicsPipeline(skinnedShadowDesc);

    skinnedShadowDesc.cullMode = rhi::CullMode::None;
    skinnedShadowDesc.debugName = "forward.meshes.skinned.shadows.double_sided";
    skinnedShadowDoubleSidedPipeline_ = device.createGraphicsPipeline(skinnedShadowDesc);

    // The pipelines keep what they need from the shader modules.
    device.destroyShader(vertexShader);
    device.destroyShader(fragmentShader);
    device.destroyShader(shadowVertexShader);
    device.destroyShader(shadowFragmentShader);
    device.destroyShader(shadowMaskedVertexShader);
    device.destroyShader(shadowMaskedFragmentShader);
    device.destroyShader(skinnedVertexShader);
    device.destroyShader(skinnedShadowVertexShader);
    return {};
}

void MeshFeature::onDetach(rhi::IDevice& device) {
    for (const auto* buffers : {&objectBuffers_, &shadowObjectBuffers_, &residentBuffers_}) {
        for (const ObjectBuffer& slot : *buffers) {
            device.destroyBindGroup(slot.bindGroup);
            device.destroyBuffer(slot.buffer);
            device.destroyBuffer(slot.boneBuffer);
        }
    }
    residents_.clear();
    residentBuffers_.clear();
    objectBuffers_.clear();
    shadowObjectBuffers_.clear();
    device.destroyBindGroupLayout(objectLayout_);
    device.destroyPipeline(depthPipeline_);
    depthPipeline_ = {};
    device.destroyPipeline(opaquePipeline_);
    device.destroyPipeline(opaqueDoubleSidedPipeline_);
    device.destroyPipeline(transparentPipeline_);
    device.destroyPipeline(transparentDoubleSidedPipeline_);
    device.destroyPipeline(skinnedOpaquePipeline_);
    device.destroyPipeline(skinnedOpaqueDoubleSidedPipeline_);
    device.destroyPipeline(skinnedTransparentPipeline_);
    device.destroyPipeline(skinnedTransparentDoubleSidedPipeline_);
    device.destroyPipeline(shadowPipeline_);
    device.destroyPipeline(shadowDoubleSidedPipeline_);
    device.destroyPipeline(shadowMaskedPipeline_);
    device.destroyPipeline(skinnedShadowPipeline_);
    device.destroyPipeline(skinnedShadowDoubleSidedPipeline_);
    shadowPipeline_ = {};
    shadowDoubleSidedPipeline_ = {};
    shadowMaskedPipeline_ = {};
    skinnedShadowPipeline_ = {};
    skinnedShadowDoubleSidedPipeline_ = {};
    objectLayout_ = {};
    opaquePipeline_ = {};
    opaqueDoubleSidedPipeline_ = {};
    transparentPipeline_ = {};
    transparentDoubleSidedPipeline_ = {};
    skinnedOpaquePipeline_ = {};
    skinnedOpaqueDoubleSidedPipeline_ = {};
    skinnedTransparentPipeline_ = {};
    skinnedTransparentDoubleSidedPipeline_ = {};
    jobs_ = nullptr;
}

void MeshFeature::ensureObjectCapacity(rhi::IDevice& device, ObjectBuffer& slot, usize objectCount,
                                       usize boneCount) {
    const usize neededBones = std::max<usize>(boneCount, 1);
    const bool growObjects = slot.capacity < objectCount;
    const bool growBones = slot.boneCapacity < neededBones;
    if (!growObjects && !growBones && slot.bindGroup.valid()) {
        return;
    }
    // Released once the frames using them are done (deferred by the device).
    device.destroyBindGroup(slot.bindGroup);
    if (growObjects) {
        device.destroyBuffer(slot.buffer);
        slot.capacity = std::max<usize>(std::bit_ceil(objectCount), 256);
        rhi::BufferDesc bufferDesc;
        bufferDesc.size = slot.capacity * sizeof(ObjectData);
        bufferDesc.usage = rhi::BufferUsage::Storage;
        bufferDesc.memory = rhi::MemoryUsage::CpuToGpu;
        bufferDesc.debugName = "forward.objects";
        slot.buffer = device.createBuffer(bufferDesc);
    }
    if (growBones) {
        device.destroyBuffer(slot.boneBuffer);
        slot.boneCapacity = std::max<usize>(std::bit_ceil(neededBones), 64);
        rhi::BufferDesc boneDesc;
        boneDesc.size = slot.boneCapacity * sizeof(Mat4);
        boneDesc.usage = rhi::BufferUsage::Storage;
        boneDesc.memory = rhi::MemoryUsage::CpuToGpu;
        boneDesc.debugName = "forward.bones";
        slot.boneBuffer = device.createBuffer(boneDesc);
        const Mat4 identity(1.0f);
        device.writeBuffer(slot.boneBuffer, rhi::asBytes(identity));
    }

    rhi::BindGroupDesc groupDesc;
    groupDesc.layout = objectLayout_;
    rhi::BindGroupEntry objEntry;
    objEntry.binding = 0;
    objEntry.buffer = slot.buffer;
    rhi::BindGroupEntry boneEntry;
    boneEntry.binding = 1;
    boneEntry.buffer = slot.boneBuffer;
    groupDesc.entries = {objEntry, boneEntry};
    groupDesc.debugName = "forward.objects";
    slot.bindGroup = device.createBindGroup(groupDesc);
}

// Binding 1 holds compact visibility indices instead of a skeleton for these
// draws. Each slot owns its data until the corresponding GPU fence signals.
void MeshFeature::drawResidents(const render::RenderFrameContext& context, bool shadow) {
    const auto* storage = context.world->storage<render::InstancedMesh>();
    if (!storage || !storage->size()) {
        return;
    }
    const auto batches = storage->values();
    const auto* parents = context.world->storage<scene::WorldTransform>();
    auto& state = residents_[context.device.frameSlot()];
    auto& gpu = residentBuffers_[context.device.frameSlot()];
    if (state.frame != context.time.frame) {
        state.frame = context.time.frame;
        state.cursor = 0;
        state.batches.resize(batches.size());
        usize count = 0;
        for (const auto& b : batches) {
            if (b.resident) {
                count += b.instances.size();
            }
        }
        if (!count) {
            return;
        }
        const bool resized = gpu.capacity < count;
        // Room for all shadow views and both colour passes (window + screenshot).
        constexpr usize views = render::FrameUniforms::kShadowCascades + render::FrameUniforms::kShadowedSpots + 2;
        ensureObjectCapacity(context.device, gpu, count, (views * count + 15) / 16);
        usize first = 0;
        for (usize i = 0; i < batches.size(); ++i) {
            const auto& b = batches[i];
            auto& cache = state.batches[i];
            const auto* mesh = b.resident ? renderer_->mesh(b.mesh) : nullptr;
            if (!mesh || mesh->skinned || b.instances.empty()) {
                cache.transforms.clear();
                continue;
            }
            const auto& m = renderer_->materialOrDefault(b.material).desc;
            const auto* parent = parents ? parents->tryGet(storage->entities()[i]) : nullptr;
            const Mat4 world = parent ? parent->matrix : Mat4(1);
            const auto offset = first;
            first += b.instances.size();
            if (!resized && cache.offset == offset && cache.mesh == b.mesh && cache.distant == b.distantMesh &&
                cache.parent == world && cache.base == m.baseColor && cache.alpha == alphaParamsOf(m) &&
                cache.pbr == pbrParamsOf(m) && cache.emissive == emissiveAoOf(m) &&
                cache.transforms.size() == b.instances.size() &&
                std::memcmp(cache.transforms.data(), b.instances.data(), b.instances.size() * sizeof(Mat4)) == 0) {
                continue;
            }
            cache.parent = world;
            cache.mesh = b.mesh;
            cache.distant = b.distantMesh;
            cache.transforms = b.instances;
            cache.offset = offset;
            cache.base = m.baseColor;
            cache.pbr = pbrParamsOf(m);
            cache.emissive = emissiveAoOf(m);
            cache.alpha = alphaParamsOf(m);
            auto sphere = mesh->bounds;
            if (const auto* far = renderer_->mesh(b.distantMesh)) {
                sphere.radius = std::max(sphere.radius, glm::distance(far->bounds.center, sphere.center) + far->bounds.radius);
            }
            objects_.clear();
            cache.bounds.clear();
            Vec3 lower(std::numeric_limits<float>::max());
            Vec3 upper(-std::numeric_limits<float>::max());
            for (const auto& local : b.instances) {
                const auto model = world * local;
                auto bounds = render::transformSphere(sphere, model);
                bounds.radius += std::abs(m.windStrength) * 2.5f;
                lower = glm::min(lower, bounds.center - Vec3(bounds.radius));
                upper = glm::max(upper, bounds.center + Vec3(bounds.radius));
                cache.bounds.push_back(bounds);
                objects_.push_back({model, cache.base, cache.pbr, cache.emissive, cache.alpha});
            }
            cache.enclosing = {(lower + upper) * 0.5f, glm::length(upper - lower) * 0.5f};
            context.device.writeBuffer(gpu.buffer, rhi::asBytes(std::span<const ObjectData>(objects_)),
                                       offset * sizeof(ObjectData));
        }
    }
    if (!gpu.buffer.valid()) {
        return;
    }
    const render::Frustum frustum(context.camera.viewProjection);
    auto& cmd = context.commands;
    rhi::PipelineHandle pipeline;
    rhi::BindGroupHandle material;
    visible_.clear();
    for (usize i = 0; i < batches.size(); ++i) {
        const auto& b = batches[i];
        const auto& cache = state.batches[i];
        if (!b.resident || !b.visible || (shadow && !b.castShadows) || cache.transforms.empty() ||
            !frustum.intersects(cache.enclosing)) {
            continue;
        }
        const auto& mat = renderer_->materialOrDefault(b.material);
        if (mat.desc.alphaMode == render::AlphaMode::Blend) {
            continue;
        }
        const bool masked = mat.desc.alphaMode == render::AlphaMode::Mask;
        const bool both = mat.desc.doubleSided;
        const auto target = shadow ? (masked ? shadowMaskedPipeline_ : (both ? shadowDoubleSidedPipeline_ : shadowPipeline_))
                                   : (both ? opaqueDoubleSidedPipeline_ : opaquePipeline_);
        const auto* distant = b.lodDistance > 0 ? renderer_->mesh(b.distantMesh) : nullptr;
        // Classify once per view. Re-testing the entire batch for the second
        // LOD costs six extra plane tests for every fully visible sphere.
        const bool useLod = distant && !distant->skinned;
        const Vec3 eye = renderer_->eye();
        const float cutoff2 = b.lodDistance * b.lodDistance;
        const usize firstVisible = visible_.size();
        farVisible_.clear();
        for (usize j = 0; j < cache.bounds.size(); ++j) {
            const auto& sphere = cache.bounds[j];
            if (frustum.intersects(sphere)) {
                const Vec3 delta = sphere.center - eye;
                auto& indices = useLod && glm::dot(delta, delta) > cutoff2 ? farVisible_ : visible_;
                indices.push_back(static_cast<u32>(cache.offset + j));
            }
        }
        for (int level = 0; level <= int(!farVisible_.empty()); ++level) {
            const auto* mesh = level ? distant : renderer_->mesh(b.mesh);
            const usize begin = level ? visible_.size() : firstVisible;
            if (level) {
                visible_.insert(visible_.end(), farVisible_.begin(), farVisible_.end());
            }
            if (visible_.size() == begin) {
                continue;
            }
            if (pipeline != target) {
                pipeline = target;
                cmd.bindPipeline(pipeline);
                cmd.bindBindGroup(0, context.frameBindGroup);
                cmd.bindBindGroup(2, gpu.bindGroup);
                if (shadow) {
                    const std::array<u32, 4> push{context.shadowCascade, 0, 0, 0};
                    cmd.pushConstants(0, rhi::asBytes(push));
                }
                material = {};
            }
            if ((!shadow || masked) && material != mat.bindGroup) {
                material = mat.bindGroup;
                cmd.bindBindGroup(1, material);
            }
            cmd.bindVertexBuffer(mesh->vertexBuffer);
            cmd.bindIndexBuffer(mesh->indexBuffer, rhi::IndexType::UInt32);
            constexpr u32 indirectBit = 1u << 30; // shared with visible.glsl
            cmd.drawIndexed(mesh->indexCount, static_cast<u32>(visible_.size() - begin), 0, 0,
                            indirectBit | static_cast<u32>(state.cursor + begin));
        }
    }
    if (!visible_.empty()) {
        context.device.writeBuffer(gpu.boneBuffer, rhi::asBytes(std::span<const u32>(visible_)), state.cursor * sizeof(u32));
        state.cursor += visible_.size();
    }
}

void MeshFeature::render(const render::RenderFrameContext& context) {
    if (context.world == nullptr) {
        return;
    }
    const auto* renderers = context.world->storage<render::MeshRenderer>();
    const auto* transforms = context.world->storage<scene::WorldTransform>();
    const auto* instanced = context.world->storage<render::InstancedMesh>();
    const bool hasRenderers = renderers != nullptr && transforms != nullptr && renderers->size() > 0;
    const bool hasInstanced = instanced != nullptr && instanced->size() > 0;
    if (!hasRenderers && !hasInstanced) {
        return;
    }

    opaqueBucketLookup_.clear();
    opaqueBucketOrder_.clear();
    transparent_.clear();
    u32 activeBuckets = 0;
    usize opaqueCount = 0;

    u64 lastKey = ~u64{0};
    u32 lastBucket = 0;
    const auto addOpaque = [&](u64 key, const GpuMesh* mesh, const GpuMaterial& material, const Mat4* model,
                               const render::SkinnedMesh* skin) {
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
                bucket.skinned = mesh->skinned;
                bucket.models.clear();
                bucket.skins.clear();
                opaqueBucketOrder_.push_back(activeBuckets);
                ++activeBuckets;
            }
            bucketIndex = it->second;
            lastKey = key;
            lastBucket = bucketIndex;
        }
        OpaqueBucket& bucket = opaqueBuckets_[bucketIndex];
        bucket.models.push_back(model);
        if (bucket.skinned) {
            bucket.skins.push_back(skin);
        }
        ++opaqueCount;
    };

    const render::Frustum frustum(context.camera.viewProjection);
    const auto* lods = context.world->storage<render::LodGroup>();
    const auto* skins = context.world->storage<render::SkinnedMesh>();
    const std::span<const u32> entities = hasRenderers ? renderers->entities() : std::span<const u32>{};
    const std::span<const render::MeshRenderer> items =
        hasRenderers ? renderers->values() : std::span<const render::MeshRenderer>{};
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
                if (!mesh->skinned && !frustum.intersects(bounds)) {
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
                const render::SkinnedMesh* skin =
                    (mesh->skinned && skins != nullptr) ? skins->tryGet(entities[i]) : nullptr;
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
                                                 &material, &transform->matrix, skin, material.desc.doubleSided,
                                                 mesh->skinned});
                } else {
                    chunk.opaque.push_back(
                        {opaqueKey(material, meshHandle, mesh->skinned), mesh, &material, &transform->matrix, skin});
                }
            }
        });
        for (usize c = 0; c < chunkCount; ++c) {
            const CullChunk& chunk = cullChunks_[c];
            for (const OpaqueRef& ref : chunk.opaque) {
                addOpaque(ref.key, ref.mesh, *ref.material, ref.model, ref.skin);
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
            if (!mesh->skinned && !frustum.intersects(bounds)) {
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
            const render::SkinnedMesh* skin =
                (mesh->skinned && skins != nullptr) ? skins->tryGet(entities[i]) : nullptr;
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
                                        &material, &transform->matrix, skin, material.desc.doubleSided, mesh->skinned});
            } else {
                addOpaque(opaqueKey(material, meshHandle, mesh->skinned), mesh, material, &transform->matrix, skin);
            }
        }
    }

    if (hasInstanced) {
        const std::span<const u32> instEntities = instanced->entities();
        const std::span<const render::InstancedMesh> instItems = instanced->values();
        usize totalInst = 0;
        for (const render::InstancedMesh& batch : instItems) {
            if (batch.visible) {
                totalInst += batch.instances.size();
            }
        }
        instancedWorlds_.clear();
        instancedWorlds_.reserve(totalInst);
        for (usize i = 0; i < instEntities.size(); ++i) {
            const render::InstancedMesh& batch = instItems[i];
            if (!batch.visible || batch.instances.empty()) {
                continue;
            }
            const GpuMesh* mesh = renderer_->mesh(batch.mesh);
            if (mesh == nullptr) {
                continue;
            }
            const GpuMaterial& material = renderer_->materialOrDefault(batch.material);
            if (batch.resident && !mesh->skinned && material.desc.alphaMode != render::AlphaMode::Blend) {
                continue;
            }
            const scene::WorldTransform* parentTransform =
                transforms != nullptr ? transforms->tryGet(instEntities[i]) : nullptr;
            const bool hasParent = parentTransform != nullptr && parentTransform->matrix != Mat4(1.0f);
            const Mat4 parentMat = hasParent ? parentTransform->matrix : Mat4(1.0f);
            const u64 key = opaqueKey(material, batch.mesh, false);
            const bool isTransparent = material.desc.alphaMode == render::AlphaMode::Blend;
            for (const Mat4& localMat : batch.instances) {
                const Mat4* storedModel = &localMat;
                if (hasParent) {
                    const Mat4 worldMat = parentMat * localMat;
                    const render::BoundingSphere bounds = render::transformSphere(mesh->bounds, worldMat);
                    if (!frustum.intersects(bounds)) {
                        continue;
                    }
                    instancedWorlds_.push_back(worldMat);
                    storedModel = &instancedWorlds_.back();
                    if (isTransparent) {
                        const Vec3 offset = bounds.center - context.camera.position;
                        const f32 distSq = glm::dot(offset, offset);
                        transparent_.push_back({~u64{std::bit_cast<u32>(distSq)}, material.bindGroup, mesh,
                                                &material, storedModel, nullptr, material.desc.doubleSided, false});
                    } else {
                        addOpaque(key, mesh, material, storedModel, nullptr);
                    }
                } else {
                    const render::BoundingSphere bounds = render::transformSphere(mesh->bounds, localMat);
                    if (!frustum.intersects(bounds)) {
                        continue;
                    }
                    if (isTransparent) {
                        const Vec3 offset = bounds.center - context.camera.position;
                        const f32 distSq = glm::dot(offset, offset);
                        transparent_.push_back({~u64{std::bit_cast<u32>(distSq)}, material.bindGroup, mesh,
                                                &material, storedModel, nullptr, material.desc.doubleSided, false});
                    } else {
                        addOpaque(key, mesh, material, storedModel, nullptr);
                    }
                }
            }
        }
    }

    if (opaqueCount == 0 && transparent_.empty()) {
        drawResidents(context, false);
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
    bones_.clear();
    const auto appendBones = [&](const render::SkinnedMesh* skin) -> SkinSpan {
        if (skin == nullptr || skin->boneMatrices.empty()) {
            return {};
        }
        const u32 boneOffset = static_cast<u32>(bones_.size());
        const u32 boneCount = static_cast<u32>(skin->boneMatrices.size());
        bones_.insert(bones_.end(), skin->boneMatrices.begin(), skin->boneMatrices.end());
        return {boneOffset, boneCount};
    };

    ObjectData* out = objects_.data();
    for (const u32 bucketIndex : opaqueBucketOrder_) {
        const OpaqueBucket& bucket = opaqueBuckets_[bucketIndex];
        ObjectData* dst = out + bucket.instanceOffset;
        if (bucket.skinned) {
            for (usize i = 0; i < bucket.models.size(); ++i) {
                const SkinSpan span = appendBones(bucket.skins[i]);
                Vec4 alpha = bucket.alphaParams;
                alpha.y = static_cast<f32>(span.offset);
                alpha.z = static_cast<f32>(span.count);
                dst[i] = {*bucket.models[i], bucket.baseColor, bucket.pbrParams, bucket.emissiveAo, alpha};
            }
        } else if (jobs_ != nullptr && bucket.models.size() >= kParallelThreshold) {
            const std::span<const Mat4* const> models = bucket.models;
            jobs_->parallelFor(models.size(), kCullGrain, [&](usize begin, usize end) {
                for (usize i = begin; i < end; ++i) {
                    dst[i] = {*models[i], bucket.baseColor, bucket.pbrParams, bucket.emissiveAo, bucket.alphaParams};
                }
            });
        } else {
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
        const SkinSpan span = item.skinned ? appendBones(item.skin) : SkinSpan{};
        transparentOut[i] = {*item.model, desc.baseColor, pbrParamsOf(desc), emissiveAoOf(desc),
                             alphaParamsOf(desc, span.offset, span.count)};
    }

    ObjectBuffer& slot = objectBuffers_[context.device.frameSlot()];
    ensureObjectCapacity(context.device, slot, objects_.size(), bones_.size());
    context.device.writeBuffer(slot.buffer, rhi::asBytes(std::span<const ObjectData>(objects_)));
    if (!bones_.empty()) {
        context.device.writeBuffer(slot.boneBuffer, rhi::asBytes(std::span<const Mat4>(bones_)));
    }

    // Draw opaque and alpha-masked buckets (each bucket is one instanced draw)...
    rhi::ICommandList& commands = context.commands;
    // Reuse the exact sorted colour list and object buffer. Do not write
    // depth for cutouts, double-sided meshes, wind or animated geometry.
    if (depthPipeline_.valid()) {
        commands.beginDebugGroup("opaque depth");
        commands.bindPipeline(depthPipeline_);
        commands.bindBindGroup(0, context.frameBindGroup);
        commands.bindBindGroup(2, slot.bindGroup);
        for (u32 index : opaqueBucketOrder_) {
            const auto& b = opaqueBuckets_[index];
            if (b.skinned || b.doubleSided || b.alphaParams.x >= 0 || b.alphaParams.y > 0) {
                continue;
            }
            commands.bindVertexBuffer(b.mesh->vertexBuffer);
            commands.bindIndexBuffer(b.mesh->indexBuffer, rhi::IndexType::UInt32);
            commands.drawIndexed(b.mesh->indexCount, static_cast<u32>(b.models.size()), 0, 0, b.instanceOffset);
        }
        commands.endDebugGroup();
    }
    drawResidents(context, false);
    commands.beginDebugGroup("forward.meshes");
    if (!opaqueBucketOrder_.empty()) {
        rhi::PipelineHandle boundPipeline;
        rhi::BindGroupHandle boundMaterial;
        const GpuMesh* boundMesh = nullptr;
        for (const u32 bucketIndex : opaqueBucketOrder_) {
            const OpaqueBucket& bucket = opaqueBuckets_[bucketIndex];
            const u32 instanceCount = static_cast<u32>(bucket.models.size());
            const rhi::PipelineHandle targetPipeline =
                bucket.skinned ? (bucket.doubleSided ? skinnedOpaqueDoubleSidedPipeline_ : skinnedOpaquePipeline_)
                               : (bucket.doubleSided ? opaqueDoubleSidedPipeline_ : opaquePipeline_);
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
                   transparent_[end].skinned == first.skinned && transparent_[end].material == first.material &&
                   transparent_[end].mesh == first.mesh) {
                ++end;
            }
            const rhi::PipelineHandle targetPipeline =
                first.skinned
                    ? (first.doubleSided ? skinnedTransparentDoubleSidedPipeline_ : skinnedTransparentPipeline_)
                    : (first.doubleSided ? transparentDoubleSidedPipeline_ : transparentPipeline_);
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
    drawResidents(context, true);
    // Opaque and alpha-masked meshes, gathered once per frame (at the first
    // shadow view) and bucketed by (cull mode, [material], mesh)...
    if (context.firstShadowView) {
        shadowObjectsUsed_ = 0;
        shadowBonesUploaded_ = false;
        shadowBones_.clear();
        shadowBucketLookup_.clear();
        shadowBucketOrder_.clear();
        u32 activeBuckets = 0;

        const auto* renderers = context.world->storage<render::MeshRenderer>();
        const auto* transforms = context.world->storage<scene::WorldTransform>();
        const auto* lods = context.world->storage<render::LodGroup>();
        const auto* skins = context.world->storage<render::SkinnedMesh>();
        const auto* instanced = context.world->storage<render::InstancedMesh>();
        const bool hasRenderers = renderers != nullptr && transforms != nullptr && renderers->size() > 0;
        const bool hasInstanced = instanced != nullptr && instanced->size() > 0;
        if (hasRenderers || hasInstanced) {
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
            const std::span<const u32> entities =
                hasRenderers ? renderers->entities() : std::span<const u32>{};
            const std::span<const render::MeshRenderer> items =
                hasRenderers ? renderers->values() : std::span<const render::MeshRenderer>{};
            const usize count = entities.size();

            u64 lastKey = ~u64{0};
            u32 lastBucket = 0;
            const auto addShadow = [&](u64 key, const GpuMesh* mesh, const GpuMaterial& material,
                                       const Mat4* model, const render::SkinnedMesh* skin,
                                       const render::BoundingSphere& bounds) {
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
                        bucket.skinned = mesh->skinned;
                        bucket.alphaMasked = !mesh->skinned && material.desc.alphaMode == render::AlphaMode::Mask;
                        bucket.doubleSided = material.desc.doubleSided;
                        bucket.material = bucket.alphaMasked ? material.bindGroup : rhi::BindGroupHandle{};
                        bucket.baseAlpha = material.desc.baseColor.a;
                        bucket.alphaCutoff = bucket.alphaMasked ? material.desc.alphaCutoff : -1.0f;
                        bucket.windStrength = !mesh->skinned ? material.desc.windStrength : 0.0f;
                        bucket.bounds.clear();
                        bucket.models.clear();
                        bucket.skinSpans.clear();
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
                if (bucket.skinned) {
                    SkinSpan span{};
                    if (skin != nullptr && !skin->boneMatrices.empty()) {
                        span.offset = static_cast<u32>(shadowBones_.size());
                        span.count = static_cast<u32>(skin->boneMatrices.size());
                        shadowBones_.insert(shadowBones_.end(), skin->boneMatrices.begin(), skin->boneMatrices.end());
                    }
                    bucket.skinSpans.push_back(span);
                }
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
                        const render::SkinnedMesh* skin =
                            (mesh->skinned && skins != nullptr) ? skins->tryGet(entities[i]) : nullptr;
                        shadowGather_[i] = {shadowKey(material, shadowMesh), mesh, &material,
                                            &transform->matrix, skin,
                                            render::transformSphere(mesh->bounds, transform->matrix)};
                    }
                });
                for (usize i = 0; i < count; ++i) {
                    const ShadowCandidate& candidate = shadowGather_[i];
                    if (candidate.mesh != nullptr) {
                        addShadow(candidate.key, candidate.mesh, *candidate.material, candidate.model,
                                  candidate.skin, candidate.bounds);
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
                    const render::SkinnedMesh* skin =
                        (mesh->skinned && skins != nullptr) ? skins->tryGet(entities[i]) : nullptr;
                    addShadow(shadowKey(material, shadowMesh), mesh, material, &transform->matrix, skin,
                              render::transformSphere(mesh->bounds, transform->matrix));
                }
            }

            if (hasInstanced) {
                const std::span<const u32> instEntities = instanced->entities();
                const std::span<const render::InstancedMesh> instItems = instanced->values();
                usize totalInst = 0;
                for (const render::InstancedMesh& batch : instItems) {
                    if (batch.visible && batch.castShadows) {
                        totalInst += batch.instances.size();
                    }
                }
                instancedShadowWorlds_.clear();
                instancedShadowWorlds_.reserve(totalInst);
                for (usize i = 0; i < instEntities.size(); ++i) {
                    const render::InstancedMesh& batch = instItems[i];
                    if (!batch.visible || !batch.castShadows || batch.instances.empty()) {
                        continue;
                    }
                    const GpuMesh* mesh = renderer_->mesh(batch.mesh);
                    if (mesh == nullptr) {
                        continue;
                    }
                    const GpuMaterial& material = renderer_->materialOrDefault(batch.material);
                    if (material.desc.alphaMode == render::AlphaMode::Blend) {
                        continue;
                    }
                    if (batch.resident && !mesh->skinned) {
                        continue;
                    }
                    const scene::WorldTransform* parentTransform =
                        transforms != nullptr ? transforms->tryGet(instEntities[i]) : nullptr;
                    const bool hasParent = parentTransform != nullptr && parentTransform->matrix != Mat4(1.0f);
                    const Mat4 parentMat = hasParent ? parentTransform->matrix : Mat4(1.0f);
                    const u64 key = shadowKey(material, batch.mesh);
                    if (hasParent) {
                        for (const Mat4& localMat : batch.instances) {
                            const Mat4 worldMat = parentMat * localMat;
                            instancedShadowWorlds_.push_back(worldMat);
                            const Mat4* storedModel = &instancedShadowWorlds_.back();
                            addShadow(key, mesh, material, storedModel, nullptr,
                                      render::transformSphere(mesh->bounds, worldMat));
                        }
                    } else {
                        for (const Mat4& localMat : batch.instances) {
                            addShadow(key, mesh, material, &localMat, nullptr,
                                      render::transformSphere(mesh->bounds, localMat));
                        }
                    }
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
        for (usize i = 0; i < bounds.size(); ++i) {
            if (bucket.skinned || lightVolume.intersects(bounds[i])) {
                const SkinSpan span = bucket.skinned ? bucket.skinSpans[i] : SkinSpan{};
                const Vec4 alphaParams(bucket.alphaCutoff,
                                       bucket.skinned ? static_cast<f32>(span.offset) : bucket.windStrength,
                                       static_cast<f32>(span.count), 0.0f);
                objects_.push_back({*models[i], baseColor, Vec4(0.0f), Vec4(0.0f), alphaParams});
            }
        }
        if (objects_.size() > batchStart) {
            shadowBatches_.push_back({bucket.mesh, bucket.material, bucket.doubleSided, bucket.alphaMasked,
                                      bucket.skinned, static_cast<u32>(batchStart),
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
    ensureObjectCapacity(context.device, slot, shadowObjectsUsed_, shadowBones_.size());
    context.device.writeBuffer(slot.buffer, rhi::asBytes(std::span<const ObjectData>(objects_)),
                               first * sizeof(ObjectData));
    if (!shadowBonesUploaded_ && !shadowBones_.empty()) {
        context.device.writeBuffer(slot.boneBuffer, rhi::asBytes(std::span<const Mat4>(shadowBones_)));
        shadowBonesUploaded_ = true;
    }

    rhi::ICommandList& commands = context.commands;
    const std::array<u32, 4> cascade = {context.shadowCascade, 0, 0, 0};
    rhi::PipelineHandle boundPipeline;
    rhi::BindGroupHandle boundMaterial;
    const GpuMesh* boundMesh = nullptr;
    for (const ShadowBatch& batch : shadowBatches_) {
        const rhi::PipelineHandle targetPipeline =
            batch.skinned ? (batch.doubleSided ? skinnedShadowDoubleSidedPipeline_ : skinnedShadowPipeline_)
                          : (batch.alphaMasked
                                 ? shadowMaskedPipeline_
                                 : (batch.doubleSided ? shadowDoubleSidedPipeline_ : shadowPipeline_));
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
