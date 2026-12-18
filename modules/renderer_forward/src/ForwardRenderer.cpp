#include "ForwardRenderer.hpp"

#include <phi/render/DebugDraw.hpp>

#include "MeshFeature.hpp"
#include "ParticleFeature.hpp"

#include <phi/assets/AssetManager.hpp>
#include <phi/assets/Image.hpp>
#include <phi/core/Log.hpp>
#include <phi/render/CameraShake.hpp>
#include <phi/render/Model.hpp>
#include <phi/render/PostProcess.hpp>
#include <phi/render/Shadows.hpp>
#include <phi/scene/Scene.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <utility>

namespace phi::forward {

ForwardRenderer::ForwardRenderer(Engine& engine, rhi::IDevice& device)
    : engine_(engine), device_(device) {}

ForwardRenderer::~ForwardRenderer() {
    shutdown();
}

// =============================================================================
// Lifecycle
// =============================================================================

Result<> ForwardRenderer::initialize() {
    const Config& config = engine_.config();
    prepass_ = config.getBool("renderer.depth_prepass", false);
    fallbackExtent_ = {
        static_cast<u32>(std::clamp<i64>(config.getInt("renderer.width", 1280), 1, 16384)),
        static_cast<u32>(std::clamp<i64>(config.getInt("renderer.height", 720), 1, 16384)),
    };

    // --- Output: a swapchain when there is a real window, offscreen otherwise --
    auto* windows = engine_.services().tryGet<platform::IWindowSystem>();
    window_ = windows != nullptr ? windows->primaryWindow() : nullptr;
    if (window_ != nullptr && !windows->isHeadless()) {
        const auto swapchain =
            device_.createSwapchain({window_, config.getBool("renderer.vsync", true)});
        if (!swapchain) {
            return fail("cannot create the swapchain: {}", swapchain.error().message);
        }
        swapchain_ = *swapchain;
        colorFormat_ = device_.swapchainFormat(swapchain_);
    } else {
        log::info("renderer", "no presentable window: rendering offscreen");
    }
    initialized_ = true;

    // --- Shadow map -------------------------------------------------------------------
    screenEffects_ = (config.getBool("renderer.volumetric", false) ? 1.0f : 0.0f) +
                     (config.getBool("renderer.contact_shadows", false) ? 2.0f : 0.0f);
    cacheFar_ = config.getBool("renderer.cache_far_shadows", false);
    shadowsEnabled_ = config.getBool("renderer.shadows", true);
    shadowMapSize_ =
        shadowsEnabled_
            ? static_cast<u32>(std::clamp<i64>(config.getInt("renderer.shadow_map_size", 1024), 64, 4096))
            : 1;
    shadowDistance_ =
        static_cast<f32>(std::clamp(config.getFloat("renderer.shadow_distance", 100.0), 1.0, 1000.0));
    rhi::TextureDesc shadowDesc;
    shadowDesc.width = shadowMapSize_ * 4;  // 4 x 2: the sun's cascades, then spot lights'
    shadowDesc.height = shadowMapSize_ * 2;
    shadowDesc.format = shadowFormat_;
    shadowDesc.usage = rhi::TextureUsage::DepthStencilAttachment | rhi::TextureUsage::Sampled;
    shadowDesc.debugName = "shadow map";
    shadowMap_ = device_.createTexture(shadowDesc);
    rhi::SamplerDesc shadowSamplerDesc;
    shadowSamplerDesc.addressMode = rhi::AddressMode::ClampToEdge;
    shadowSamplerDesc.compare = true;
    shadowSamplerDesc.compareOp = rhi::CompareOp::LessOrEqual;
    shadowSamplerDesc.debugName = "shadow sampler";
    shadowSampler_ = device_.createSampler(shadowSamplerDesc);

    // --- Frame constants, shadow map, and Forward+ light grid (set 0) ---------------
    // Six faces across, five GGX bands, one diffuse band and a BRDF LUT.
    rhi::TextureDesc probe;
    const bool enableProbe = config.getBool("renderer.environment_map", false);
    probe.width = enableProbe ? 192 : 1;
    probe.height = enableProbe ? 224 : 1;
    probe.format = rhi::Format::RGBA16Float;
    probe.usage = rhi::TextureUsage::Sampled | rhi::TextureUsage::ColorAttachment;
    probe.debugName = "environment cube atlas";
    environment_ = device_.createTexture(probe);
    rhi::SamplerDesc envSampler;
    envSampler.addressMode = rhi::AddressMode::ClampToEdge;
    environmentSampler_ = device_.createSampler(envSampler);
    frameLayout_ = device_.createBindGroupLayout({
        {{0, rhi::BindingType::UniformBuffer,
          rhi::ShaderStage::Vertex | rhi::ShaderStage::Fragment},
         {1, rhi::BindingType::CombinedTextureSampler, rhi::ShaderStage::Fragment},
         {2, rhi::BindingType::StorageBuffer, rhi::ShaderStage::Fragment},
         {3, rhi::BindingType::StorageBuffer, rhi::ShaderStage::Fragment},
         {4, rhi::BindingType::StorageBuffer, rhi::ShaderStage::Fragment},
         {5, rhi::BindingType::CombinedTextureSampler, rhi::ShaderStage::Fragment}},
        "frame layout",
    });
    clusterCullLayout_ = device_.createBindGroupLayout({
        {{0, rhi::BindingType::StorageBuffer, rhi::ShaderStage::Compute},
         {1, rhi::BindingType::StorageBuffer, rhi::ShaderStage::Compute},
         {2, rhi::BindingType::StorageBuffer, rhi::ShaderStage::Compute},
         {3, rhi::BindingType::UniformBuffer, rhi::ShaderStage::Compute}},
        "cluster cull layout",
    });
    {
        auto& assets = engine_.services().get<assets::AssetManager>();
        const auto clusterShaderBin =
            assets.load<assets::ShaderBinary>("engine:/shaders/cluster_cull.comp.spv");
        if (!clusterShaderBin) {
            return std::unexpected(clusterShaderBin.error());
        }
        const rhi::ShaderHandle clusterShader = device_.createShader(
            {rhi::ShaderStage::Compute, (*clusterShaderBin)->words, "main", "cluster_cull.comp"});
        rhi::ComputePipelineDesc cullDesc;
        cullDesc.computeShader = clusterShader;
        cullDesc.bindGroupLayouts = {clusterCullLayout_};
        cullDesc.debugName = "forward.cluster_cull";
        clusterCullPipeline_ = device_.createComputePipeline(cullDesc);
        device_.destroyShader(clusterShader);
    }

    for (u32 slot = 0; slot < device_.framesInFlight(); ++slot) {
        rhi::BufferDesc bufferDesc;
        bufferDesc.size = sizeof(render::FrameUniforms);
        bufferDesc.usage = rhi::BufferUsage::Uniform;
        bufferDesc.memory = rhi::MemoryUsage::CpuToGpu;
        bufferDesc.debugName = "frame uniforms";
        frameBuffers_.push_back(device_.createBuffer(bufferDesc));

        rhi::BufferDesc lightsDesc;
        lightsDesc.size = render::FrameUniforms::kMaxClusteredPointLights * sizeof(render::ClusteredPointLight);
        lightsDesc.usage = rhi::BufferUsage::Storage;
        lightsDesc.memory = rhi::MemoryUsage::CpuToGpu;
        lightsDesc.debugName = "clustered point lights";
        clusteredLightBuffers_.push_back(device_.createBuffer(lightsDesc));

        rhi::BufferDesc countsDesc;
        countsDesc.size = render::FrameUniforms::kClusterCount * sizeof(u32);
        countsDesc.usage = rhi::BufferUsage::Storage;
        countsDesc.memory = rhi::MemoryUsage::GpuOnly;
        countsDesc.debugName = "cluster light counts";
        clusterCountBuffers_.push_back(device_.createBuffer(countsDesc));

        rhi::BufferDesc indicesDesc;
        indicesDesc.size =
            static_cast<u64>(render::FrameUniforms::kClusterCount) * render::FrameUniforms::kMaxLightsPerCluster *
            sizeof(u32);
        indicesDesc.usage = rhi::BufferUsage::Storage;
        indicesDesc.memory = rhi::MemoryUsage::GpuOnly;
        indicesDesc.debugName = "cluster light indices";
        clusterIndexBuffers_.push_back(device_.createBuffer(indicesDesc));

        rhi::BufferDesc cullUniformDesc;
        cullUniformDesc.size = sizeof(ClusterCullUniforms);
        cullUniformDesc.usage = rhi::BufferUsage::Uniform;
        cullUniformDesc.memory = rhi::MemoryUsage::CpuToGpu;
        cullUniformDesc.debugName = "cluster cull uniforms";
        clusterCullUniformBuffers_.push_back(device_.createBuffer(cullUniformDesc));

        rhi::BindGroupDesc groupDesc;
        groupDesc.layout = frameLayout_;
        rhi::BindGroupEntry uniforms;
        uniforms.binding = 0;
        uniforms.buffer = frameBuffers_.back();
        rhi::BindGroupEntry shadows;
        shadows.binding = 1;
        shadows.texture = shadowMap_;
        shadows.sampler = shadowSampler_;
        rhi::BindGroupEntry lightsEntry;
        lightsEntry.binding = 2;
        lightsEntry.buffer = clusteredLightBuffers_.back();
        rhi::BindGroupEntry countsEntry;
        countsEntry.binding = 3;
        countsEntry.buffer = clusterCountBuffers_.back();
        rhi::BindGroupEntry indicesEntry;
        indicesEntry.binding = 4;
        indicesEntry.buffer = clusterIndexBuffers_.back();
        groupDesc.entries = {uniforms, shadows, lightsEntry, countsEntry, indicesEntry};
        groupDesc.entries.push_back({.binding=5, .buffer={}, .texture=environment_, .sampler=environmentSampler_});
        groupDesc.debugName = "frame bind group";
        frameBindGroups_.push_back(device_.createBindGroup(groupDesc));

        rhi::BindGroupDesc cullGroupDesc;
        cullGroupDesc.layout = clusterCullLayout_;
        rhi::BindGroupEntry cullLights;
        cullLights.binding = 0;
        cullLights.buffer = clusteredLightBuffers_.back();
        rhi::BindGroupEntry cullCounts;
        cullCounts.binding = 1;
        cullCounts.buffer = clusterCountBuffers_.back();
        rhi::BindGroupEntry cullIndices;
        cullIndices.binding = 2;
        cullIndices.buffer = clusterIndexBuffers_.back();
        rhi::BindGroupEntry cullUniforms;
        cullUniforms.binding = 3;
        cullUniforms.buffer = clusterCullUniformBuffers_.back();
        cullGroupDesc.entries = {cullLights, cullCounts, cullIndices, cullUniforms};
        cullGroupDesc.debugName = "cluster cull bind group";
        clusterCullBindGroups_.push_back(device_.createBindGroup(cullGroupDesc));
    }

    // --- Material resources (set 1) --------------------------------------------------
    materialLayout_ = device_.createBindGroupLayout({
        {{0, rhi::BindingType::CombinedTextureSampler, rhi::ShaderStage::Fragment},
         {1, rhi::BindingType::CombinedTextureSampler, rhi::ShaderStage::Fragment},
         {2, rhi::BindingType::CombinedTextureSampler, rhi::ShaderStage::Fragment},
         {3, rhi::BindingType::CombinedTextureSampler, rhi::ShaderStage::Fragment},
         {4, rhi::BindingType::CombinedTextureSampler, rhi::ShaderStage::Fragment}},
        "material layout",
    });
    rhi::SamplerDesc samplerDesc;
    samplerDesc.maxAnisotropy =
        static_cast<f32>(std::clamp(config.getFloat("renderer.anisotropy", 16.0), 1.0, 16.0));
    samplerDesc.debugName = "default sampler";
    defaultSampler_ = device_.createSampler(samplerDesc);
    whiteTexture_ = createTexture(assets::makeSolidImage(1, 1, {255, 255, 255, 255}));
    // Tangent-space (0, 0, 1): leaves the surface normal as it is.
    flatNormalTexture_ = createTexture(assets::makeSolidImage(1, 1, {128, 128, 255, 255}),
                                       render::TextureColorSpace::Linear);
    defaultMaterial_ = createMaterial({});

    // --- Post-processing ----------------------------------------------------------------
    hdr_ = config.getBool("renderer.hdr", true);
    if (hdr_) {
        PostProcess::Settings settings;
        settings.defaults.exposure =
            static_cast<f32>(std::max(config.getFloat("renderer.exposure", 1.0), 0.0));
        const std::string tonemap = config.getString("renderer.tonemap", "aces");
        if (tonemap == "none") {
            settings.defaults.toneMapper = render::ToneMapper::None;
        } else if (tonemap == "agx") {
            settings.defaults.toneMapper = render::ToneMapper::AgX;
        } else if (tonemap == "reinhard") {
            settings.defaults.toneMapper = render::ToneMapper::Reinhard;
        } else {
            if (tonemap != "aces") {
                log::warn("renderer", "unknown renderer.tonemap '{}'; using 'aces'", tonemap);
            }
            settings.defaults.toneMapper = render::ToneMapper::Aces;
        }
        const std::string antialiasing = config.getString("renderer.antialiasing", "fxaa");
        if (antialiasing != "taa" && antialiasing != "fxaa" && antialiasing != "none") {
            log::warn("renderer", "unknown renderer.antialiasing '{}'; using 'fxaa'", antialiasing);
        }
        settings.temporal = antialiasing == "taa";
        settings.antialiasing = !settings.temporal && antialiasing != "none";
        settings.defaults.bloomIntensity =
            config.getBool("renderer.bloom", true)
                ? static_cast<f32>(std::clamp(config.getFloat("renderer.bloom_intensity", 0.04), 0.0, 1.0))
                : 0.0f;
        settings.ssaoGraph = config.getBool("renderer.ssao_graph", false);
        settings.defaults.ssaoIntensity =
            config.getBool("renderer.ssao", false)
                ? static_cast<f32>(std::clamp(config.getFloat("renderer.ssao_intensity", 0.5), 0.0, 1.0))
                : 0.0f;
        settings.defaults.ssaoRadius =
            static_cast<f32>(std::clamp(config.getFloat("renderer.ssao_radius", 0.5), 0.05, 5.0));
        if (const auto created = postProcess_.create(
                device_, engine_.services().get<assets::AssetManager>(), colorFormat_, frameLayout_, settings);
            !created) {
            return created;
        }
    }

    if (const auto created = overlay_.create(device_, engine_.services().get<assets::AssetManager>(), colorFormat_);
        !created) {
        return created;
    }

    // --- Projected decals (UE5 UDecalComponent) ----------------------------------------
    {
        auto& assets = engine_.services().get<assets::AssetManager>();
        const auto decalVertBin = assets.load<assets::ShaderBinary>("engine:/shaders/decal.vert.spv");
        if (!decalVertBin) {
            return std::unexpected(decalVertBin.error());
        }
        const auto decalFragBin = assets.load<assets::ShaderBinary>("engine:/shaders/decal.frag.spv");
        if (!decalFragBin) {
            return std::unexpected(decalFragBin.error());
        }
        decalPassLayout_ = device_.createBindGroupLayout({
            {{0, rhi::BindingType::StorageBuffer, rhi::ShaderStage::Vertex | rhi::ShaderStage::Fragment},
             {1, rhi::BindingType::CombinedTextureSampler, rhi::ShaderStage::Fragment}},
            "decal pass layout",
        });
        decalTextureLayout_ = device_.createBindGroupLayout({
            {{0, rhi::BindingType::CombinedTextureSampler, rhi::ShaderStage::Fragment}},
            "decal texture layout",
        });
        rhi::SamplerDesc depthSamp;
        depthSamp.minFilter = rhi::Filter::Nearest;
        depthSamp.magFilter = rhi::Filter::Nearest;
        depthSamp.addressMode = rhi::AddressMode::ClampToEdge;
        depthSamp.debugName = "decal depth sampler";
        decalDepthSampler_ = device_.createSampler(depthSamp);

        const rhi::ShaderHandle dv = device_.createShader(
            {rhi::ShaderStage::Vertex, (*decalVertBin)->words, "main", "decal.vert"});
        const rhi::ShaderHandle df = device_.createShader(
            {rhi::ShaderStage::Fragment, (*decalFragBin)->words, "main", "decal.frag"});
        rhi::GraphicsPipelineDesc decalDesc;
        decalDesc.vertexShader = dv;
        decalDesc.fragmentShader = df;
        decalDesc.vertexLayout.stride = sizeof(assets::Vertex);
        decalDesc.vertexLayout.attributes = {
            {0, rhi::VertexFormat::Float3, offsetof(assets::Vertex, position)},
        };
        decalDesc.bindGroupLayouts = {frameLayout_, decalPassLayout_, decalTextureLayout_};
        decalDesc.colorFormats = {hdr_ ? PostProcess::kSceneFormat : colorFormat_};
        decalDesc.depthTest = false;
        decalDesc.depthWrite = false;
        decalDesc.cullMode = rhi::CullMode::Front;  // back faces: works when camera is inside box
        decalDesc.frontFace = rhi::FrontFace::CounterClockwise;
        decalDesc.blend = rhi::BlendMode::AlphaBlend;
        decalDesc.debugName = "forward.decals";
        decalPipeline_ = device_.createGraphicsPipeline(decalDesc);
        device_.destroyShader(dv);
        device_.destroyShader(df);

        decalCubeMesh_ = createMesh(assets::makeCube(1.0f));
        decalSlots_.assign(device_.framesInFlight(), DecalSlot{});
    }

    // --- GPU compute particles (UE5 Niagara GPU Sim foundation) ------------------------
    {
        auto& assets = engine_.services().get<assets::AssetManager>();
        const auto compBin = assets.load<assets::ShaderBinary>("engine:/shaders/gpu_particles.comp.spv");
        if (!compBin) {
            return std::unexpected(compBin.error());
        }
        const auto vertBin = assets.load<assets::ShaderBinary>("engine:/shaders/gpu_particle.vert.spv");
        if (!vertBin) {
            return std::unexpected(vertBin.error());
        }
        const auto fragBin = assets.load<assets::ShaderBinary>("engine:/shaders/gpu_particle.frag.spv");
        if (!fragBin) {
            return std::unexpected(fragBin.error());
        }

        gpuParticleLayout_ = device_.createBindGroupLayout({
            {{0, rhi::BindingType::StorageBuffer, rhi::ShaderStage::Compute | rhi::ShaderStage::Vertex},
             {1, rhi::BindingType::UniformBuffer, rhi::ShaderStage::Compute | rhi::ShaderStage::Vertex}},
            "gpu particle layout",
        });

        const rhi::ShaderHandle cs = device_.createShader(
            {rhi::ShaderStage::Compute, (*compBin)->words, "main", "gpu_particles.comp"});
        rhi::ComputePipelineDesc compDesc;
        compDesc.computeShader = cs;
        compDesc.bindGroupLayouts = {gpuParticleLayout_};
        compDesc.debugName = "forward.gpu_particles.sim";
        gpuParticleComputePipeline_ = device_.createComputePipeline(compDesc);
        device_.destroyShader(cs);

        const rhi::ShaderHandle vs = device_.createShader(
            {rhi::ShaderStage::Vertex, (*vertBin)->words, "main", "gpu_particle.vert"});
        const rhi::ShaderHandle fs = device_.createShader(
            {rhi::ShaderStage::Fragment, (*fragBin)->words, "main", "gpu_particle.frag"});

        rhi::GraphicsPipelineDesc pDesc;
        pDesc.vertexShader = vs;
        pDesc.fragmentShader = fs;
        pDesc.bindGroupLayouts = {frameLayout_, gpuParticleLayout_};
        pDesc.colorFormats = {hdr_ ? PostProcess::kSceneFormat : colorFormat_};
        pDesc.depthFormat = depthFormat_;
        pDesc.depthTest = true;
        pDesc.depthWrite = false;
        pDesc.cullMode = rhi::CullMode::None;
        pDesc.blend = rhi::BlendMode::AlphaBlend;
        pDesc.debugName = "forward.gpu_particles.blended";
        gpuParticleBlendedPipeline_ = device_.createGraphicsPipeline(pDesc);

        pDesc.blend = rhi::BlendMode::Additive;
        pDesc.debugName = "forward.gpu_particles.additive";
        gpuParticleAdditivePipeline_ = device_.createGraphicsPipeline(pDesc);

        device_.destroyShader(vs);
        device_.destroyShader(fs);
    }

    // --- Built-in features -------------------------------------------------------------
    if (const auto added = addFeature(std::make_unique<MeshFeature>(*this)); !added) {
        return added;
    }
    if (const auto added = addFeature(std::make_unique<ParticleFeature>()); !added) {
        return added;
    }
    registerConsoleVariables();
    return {};
}

void ForwardRenderer::shutdown() {
    if (!initialized_) {
        return;
    }
    initialized_ = false;
    unregisterConsoleVariables();
    device_.waitIdle();

    for (auto& feature : features_) {
        feature->onDetach(device_);
    }
    features_.clear();

    materials_.forEach([this](render::MaterialHandle, GpuMaterial& material) {
        device_.destroyBindGroup(material.bindGroup);
    });
    materials_.clear();
    textures_.forEach([this](render::TextureHandle, rhi::TextureHandle& texture) {
        device_.destroyTexture(texture);
    });
    textures_.clear();
    meshes_.forEach([this](render::MeshHandle, GpuMesh& mesh) {
        device_.destroyBuffer(mesh.vertexBuffer);
        device_.destroyBuffer(mesh.indexBuffer);
    });
    meshes_.clear();

    for (const rhi::BindGroupHandle group : frameBindGroups_) {
        device_.destroyBindGroup(group);
    }
    for (const rhi::BufferHandle buffer : frameBuffers_) {
        device_.destroyBuffer(buffer);
    }
    for (const rhi::BindGroupHandle group : clusterCullBindGroups_) {
        device_.destroyBindGroup(group);
    }
    for (const rhi::BufferHandle buffer : clusteredLightBuffers_) {
        device_.destroyBuffer(buffer);
    }
    for (const rhi::BufferHandle buffer : clusterCountBuffers_) {
        device_.destroyBuffer(buffer);
    }
    for (const rhi::BufferHandle buffer : clusterIndexBuffers_) {
        device_.destroyBuffer(buffer);
    }
    for (const rhi::BufferHandle buffer : clusterCullUniformBuffers_) {
        device_.destroyBuffer(buffer);
    }
    device_.destroyPipeline(clusterCullPipeline_);
    device_.destroyBindGroupLayout(clusterCullLayout_);
    clusterCullBindGroups_.clear();
    clusteredLightBuffers_.clear();
    clusterCountBuffers_.clear();
    clusterIndexBuffers_.clear();
    clusterCullUniformBuffers_.clear();
    frameBindGroups_.clear();
    frameBuffers_.clear();

    for (const DecalSlot& slot : decalSlots_) {
        device_.destroyBindGroup(slot.bindGroup);
        device_.destroyBuffer(slot.buffer);
    }
    decalSlots_.clear();
    for (const auto& [_, group] : decalTextureGroups_) {
        device_.destroyBindGroup(group);
    }
    decalTextureGroups_.clear();
    device_.destroyPipeline(decalPipeline_);
    device_.destroySampler(decalDepthSampler_);
    device_.destroyBindGroupLayout(decalPassLayout_);
    device_.destroyBindGroupLayout(decalTextureLayout_);
    decalCubeMesh_ = {};

    for (const auto& [_, st] : gpuParticleStates_) {
        for (auto& slot : st.slots) {
            device_.destroyBindGroup(slot.bindGroup);
            device_.destroyBuffer(slot.paramsBuffer);
        }
        device_.destroyBuffer(st.particleBuffer);
    }
    gpuParticleStates_.clear();
    device_.destroyPipeline(gpuParticleComputePipeline_);
    device_.destroyPipeline(gpuParticleBlendedPipeline_);
    device_.destroyPipeline(gpuParticleAdditivePipeline_);
    device_.destroyBindGroupLayout(gpuParticleLayout_);

    postProcess_.destroy(device_);
    overlay_.destroy(device_);
    device_.destroySampler(defaultSampler_);
    device_.destroySampler(shadowSampler_);
    device_.destroyTexture(environment_);
    device_.destroySampler(environmentSampler_);
    device_.destroyTexture(shadowMap_);
    device_.destroyBindGroupLayout(materialLayout_);
    device_.destroyBindGroupLayout(frameLayout_);
    device_.destroyTexture(depthTarget_);
    device_.destroyTexture(captureTarget_);
    device_.destroySwapchain(swapchain_);
    swapchain_ = {};
}

render::RenderSetupContext ForwardRenderer::setupContext() {
    // With HDR, features draw the scene in 16-bit float; only the post pass
    // writes the output.
    return render::RenderSetupContext{device_,      engine_.services(),
                                      hdr_ ? PostProcess::kSceneFormat : colorFormat_,
                                      depthFormat_, shadowFormat_,      frameLayout_};
}

// =============================================================================
// Resources
// =============================================================================

render::MeshHandle ForwardRenderer::createMesh(const assets::MeshData& mesh) {
    if (mesh.vertices.empty() || mesh.indices.empty()) {
        log::warn("renderer", "createMesh called with an empty mesh");
        return {};
    }

    GpuMesh gpuMesh;
    gpuMesh.indexCount = static_cast<u32>(mesh.indices.size());
    gpuMesh.bounds = render::computeBoundingSphere(mesh);
    gpuMesh.skinned = mesh.skinned();

    rhi::BufferDesc vertexDesc;
    vertexDesc.usage = rhi::BufferUsage::Vertex;
    if (gpuMesh.skinned) {
        std::vector<GpuSkinnedVertex> skinnedVertices(mesh.vertices.size());
        for (usize i = 0; i < mesh.vertices.size(); ++i) {
            skinnedVertices[i].base = mesh.vertices[i];
            skinnedVertices[i].joints = mesh.skinning[i].joints;
            skinnedVertices[i].weights = mesh.skinning[i].weights;
        }
        vertexDesc.size = skinnedVertices.size() * sizeof(GpuSkinnedVertex);
        vertexDesc.debugName = "skinned mesh vertices";
        gpuMesh.vertexBuffer = device_.createBuffer(vertexDesc);
        device_.writeBuffer(gpuMesh.vertexBuffer, rhi::asBytes(std::span<const GpuSkinnedVertex>(skinnedVertices)));
    } else {
        vertexDesc.size = mesh.vertices.size() * sizeof(assets::Vertex);
        vertexDesc.debugName = "mesh vertices";
        gpuMesh.vertexBuffer = device_.createBuffer(vertexDesc);
        device_.writeBuffer(gpuMesh.vertexBuffer, rhi::asBytes(mesh.vertices));
    }

    rhi::BufferDesc indexDesc;
    indexDesc.size = mesh.indices.size() * sizeof(u32);
    indexDesc.usage = rhi::BufferUsage::Index;
    indexDesc.debugName = "mesh indices";
    gpuMesh.indexBuffer = device_.createBuffer(indexDesc);
    device_.writeBuffer(gpuMesh.indexBuffer, rhi::asBytes(mesh.indices));

    return meshes_.insert(gpuMesh);
}

void ForwardRenderer::destroyMesh(render::MeshHandle handle) {
    if (const auto mesh = meshes_.take(handle)) {
        device_.destroyBuffer(mesh->vertexBuffer);
        device_.destroyBuffer(mesh->indexBuffer);
    }
}

render::TextureHandle ForwardRenderer::createTexture(const assets::ImageData& image,
                                                     render::TextureColorSpace colorSpace) {
    if (!image.valid()) {
        log::warn("renderer", "createTexture called with an invalid image");
        return {};
    }
    rhi::TextureDesc desc;
    desc.width = image.width;
    desc.height = image.height;
    desc.format = colorSpace == render::TextureColorSpace::Srgb ? rhi::Format::RGBA8Srgb
                                                                 : rhi::Format::RGBA8Unorm;
    desc.usage = rhi::TextureUsage::Sampled;
    desc.mipLevels = 0;  // full chain, generated on upload
    desc.debugName = "texture";
    const rhi::TextureHandle texture = device_.createTexture(desc);
    device_.writeTexture(texture, rhi::asBytes(image.pixels));
    return textures_.insert(texture);
}

void ForwardRenderer::destroyTexture(render::TextureHandle handle) {
    if (handle == whiteTexture_ || handle == flatNormalTexture_) {
        return;
    }
    const auto texture = textures_.take(handle);
    if (!texture) {
        return;
    }
    const u64 texKey = (static_cast<u64>(texture->generation) << 32) | texture->index;
    if (const auto it = decalTextureGroups_.find(texKey); it != decalTextureGroups_.end()) {
        device_.destroyBindGroup(it->second);
        decalTextureGroups_.erase(it);
    }
    // Materials sampling the texture would keep a dangling descriptor: they
    // fall back to the default texture. Their old bind groups, like the
    // texture itself, are released once in-flight frames are done with them.
    materials_.forEach([&](render::MaterialHandle, GpuMaterial& material) {
        bool affected = false;
        for (render::TextureHandle* slot :
             {&material.desc.albedo, &material.desc.normalMap, &material.desc.metallicRoughnessMap,
              &material.desc.occlusionMap, &material.desc.emissiveMap}) {
            if (*slot == handle) {
                *slot = {};
                affected = true;
            }
        }
        if (affected) {
            device_.destroyBindGroup(material.bindGroup);
            material.bindGroup = createMaterialBindGroup(material.desc);
        }
    });
    device_.destroyTexture(*texture);
}

rhi::BindGroupHandle ForwardRenderer::createMaterialBindGroup(const render::MaterialDesc& desc) {
    const auto textureOr = [&](render::TextureHandle handle, render::TextureHandle fallback) {
        if (const rhi::TextureHandle* texture = textures_.get(handle)) {
            return *texture;
        }
        const rhi::TextureHandle* fallbackTexture = textures_.get(fallback);
        PHI_ASSERT(fallbackTexture != nullptr, "default renderer texture is missing");
        return fallbackTexture != nullptr ? *fallbackTexture : rhi::TextureHandle{};
    };

    rhi::BindGroupDesc groupDesc;
    groupDesc.layout = materialLayout_;
    const std::array<std::pair<render::TextureHandle, render::TextureHandle>, 5> bindings = {{
        {desc.albedo, whiteTexture_},
        {desc.normalMap, flatNormalTexture_},
        {desc.metallicRoughnessMap, whiteTexture_},
        {desc.occlusionMap, whiteTexture_},
        {desc.emissiveMap, whiteTexture_},
    }};
    groupDesc.entries.reserve(bindings.size());
    for (u32 binding = 0; binding < bindings.size(); ++binding) {
        rhi::BindGroupEntry entry;
        entry.binding = binding;
        entry.texture = textureOr(bindings[binding].first, bindings[binding].second);
        entry.sampler = defaultSampler_;
        groupDesc.entries.push_back(entry);
    }
    groupDesc.debugName = "material";
    return device_.createBindGroup(groupDesc);
}

render::MaterialHandle ForwardRenderer::createMaterial(const render::MaterialDesc& desc) {
    GpuMaterial material;
    material.desc = desc;
    for (render::TextureHandle* slot :
         {&material.desc.albedo, &material.desc.normalMap, &material.desc.metallicRoughnessMap,
          &material.desc.occlusionMap, &material.desc.emissiveMap}) {
        if (!textures_.contains(*slot)) {
            *slot = {};  // invalid or stale: fallback to default texture
        }
    }
    const auto sanitizeUnit = [](f32 value, f32 fallback) {
        return std::isfinite(value) ? std::clamp(value, 0.0f, 1.0f) : fallback;
    };
    material.desc.metallic = sanitizeUnit(material.desc.metallic, 0.0f);
    material.desc.roughness = sanitizeUnit(material.desc.roughness, 0.5f);
    material.desc.specular = sanitizeUnit(material.desc.specular, 0.5f);
    material.desc.occlusionStrength = sanitizeUnit(material.desc.occlusionStrength, 1.0f);
    material.desc.subsurface = sanitizeUnit(material.desc.subsurface, 0.0f);
    material.desc.windStrength =
        std::isfinite(material.desc.windStrength) ? std::clamp(material.desc.windStrength, 0.0f, 4.0f) : 0.0f;
    material.desc.alphaCutoff = sanitizeUnit(material.desc.alphaCutoff, 0.5f);
    material.desc.normalStrength = std::isfinite(material.desc.normalStrength) ? material.desc.normalStrength : 1.0f;
    material.desc.alphaMode = desc.effectiveAlphaMode();
    material.desc.transparent = material.desc.alphaMode == render::AlphaMode::Blend;
    material.bindGroup = createMaterialBindGroup(material.desc);
    return materials_.insert(material);
}

void ForwardRenderer::destroyMaterial(render::MaterialHandle handle) {
    if (handle == defaultMaterial_) {
        return;
    }
    if (const auto material = materials_.take(handle)) {
        device_.destroyBindGroup(material->bindGroup);
    }
}

const GpuMaterial& ForwardRenderer::materialOrDefault(render::MaterialHandle handle) const {
    if (const GpuMaterial* material = materials_.get(handle)) {
        return *material;
    }
    return *materials_.get(defaultMaterial_);
}

Result<> ForwardRenderer::addFeature(std::unique_ptr<render::IRenderFeature> feature) {
    if (feature == nullptr) {
        return fail("cannot add a null render feature");
    }
    const std::string_view name = feature->name();
    const bool duplicate = std::any_of(features_.begin(), features_.end(),
                                       [name](const auto& f) { return f->name() == name; });
    if (duplicate) {
        return fail("a render feature named '{}' is already attached", name);
    }
    if (const auto attached = feature->onAttach(setupContext()); !attached) {
        return fail("render feature '{}' failed to attach: {}", name, attached.error().message);
    }

    // Keep features sorted by order; equal orders keep insertion order.
    const auto position = std::upper_bound(
        features_.begin(), features_.end(), feature->order(),
        [](i32 order, const auto& existing) { return order < existing->order(); });
    features_.insert(position, std::move(feature));
    return {};
}

Result<> ForwardRenderer::reloadShaders() {
    device_.waitIdle();  // nothing in flight may use the pipelines
    auto& assets = engine_.services().get<assets::AssetManager>();
    assets.clearCache();  // read the shader files again

    if (hdr_) {
        const PostProcess::Settings settings = postProcess_.settings();
        postProcess_.destroy(device_);  // its targets are recreated next frame
        if (auto created = postProcess_.create(device_, assets, colorFormat_, frameLayout_, settings); !created) {
            return fail("post-processing shaders failed to reload: {}", created.error().message);
        }
    }
    overlay_.destroy(device_);
    if (auto created = overlay_.create(device_, assets, colorFormat_); !created) {
        return fail("overlay shaders failed to reload: {}", created.error().message);
    }

    Result<> first;
    for (auto it = features_.begin(); it != features_.end();) {
        (*it)->onDetach(device_);
        if (auto attached = (*it)->onAttach(setupContext()); !attached) {
            log::error("renderer", "render feature '{}' removed: {}", (*it)->name(), attached.error().message);
            if (first) {
                first = fail("render feature '{}' failed to reload: {}", (*it)->name(), attached.error().message);
            }
            it = features_.erase(it);
        } else {
            ++it;
        }
    }
    if (first) {
        log::info("renderer", "shaders reloaded");
    }
    return first;
}

bool ForwardRenderer::removeFeature(std::string_view name) {
    const auto it = std::find_if(features_.begin(), features_.end(),
                                 [name](const auto& f) { return f->name() == name; });
    if (it == features_.end()) {
        return false;
    }
    (*it)->onDetach(device_);
    features_.erase(it);
    return true;
}

// =============================================================================
// Frame
// =============================================================================

Extent2D ForwardRenderer::targetExtent() const {
    return window_ != nullptr ? window_->framebufferSize() : fallbackExtent_;
}

void ForwardRenderer::ensureDepthTarget(Extent2D extent) {
    if (depthTarget_.valid() && depthExtent_ == extent) {
        return;
    }
    device_.destroyTexture(depthTarget_);  // release is deferred by the device
    rhi::TextureDesc desc;
    desc.width = extent.width;
    desc.height = extent.height;
    desc.format = depthFormat_;
    desc.usage = rhi::TextureUsage::DepthStencilAttachment | rhi::TextureUsage::Sampled;
    desc.debugName = "depth target";
    depthTarget_ = device_.createTexture(desc);
    depthExtent_ = extent;
}

void ForwardRenderer::ensureCaptureTarget(Extent2D extent) {
    if (captureTarget_.valid() && captureExtent_ == extent) {
        return;
    }
    device_.destroyTexture(captureTarget_);
    rhi::TextureDesc desc;
    desc.width = extent.width;
    desc.height = extent.height;
    // Same format as the swapchain so features need a single pipeline variant.
    desc.format = colorFormat_;
    desc.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::TransferSrc;
    desc.debugName = "capture target";
    captureTarget_ = device_.createTexture(desc);
    captureExtent_ = extent;
}

render::DirectionalLight ForwardRenderer::findSun(const ecs::World* activeWorld) {
    render::DirectionalLight light;  // defaults when the scene has none
    if (activeWorld != nullptr) {
        activeWorld->view<const render::DirectionalLight>().each(
            [&light](const render::DirectionalLight& candidate) { light = candidate; });
    }
    return light;
}

void ForwardRenderer::updateShadowView(const render::CameraData& camera) {
    shadowsThisFrame_ = shadowsEnabled_ && sun_.castShadows;
    if (!shadowsThisFrame_) {
        return;
    }
    // Near plane of the camera, recovered from its projection (z = 0 there).
    const f32 nearPlane = camera.projection[3][2] / -camera.projection[2][2];
    cascadeSplits_ = render::cascadeSplits(std::max(nearPlane, 0.01f), shadowDistance_,
                                           render::FrameUniforms::kShadowCascades);
    for (usize cascade = 0; cascade < cascades_.size(); ++cascade) {
        if (retainFar_ && cascade >= 2) {
            continue;  // Keep the exact matrix used to render the retained tile.
        }
        cascades_[cascade] = render::fitDirectionalShadow(
            camera, sun_.direction, cascade == 0 ? 0.0f : cascadeSplits_[cascade - 1],
            cascadeSplits_[cascade], shadowMapSize_);
    }
}

void ForwardRenderer::renderShadowPass(rhi::ICommandList& commands, ecs::World* activeWorld,
                                       const FrameTime& time) {
    // Runs even without shadows: clearing keeps the map in a valid state for
    // the frame bind group that references it.
    // The group spans the whole pass, so GPU timings include the clear.
    commands.beginDebugGroup("shadows");
    const rhi::DepthAttachment depth{shadowMap_, retainFar_ ? rhi::LoadOp::Load : rhi::LoadOp::Clear, rhi::StoreOp::Store, 1.0f};
    commands.beginRendering({{}, &depth});
    bool first = true;
    // Each view draws into its cell of the 4 x 2 atlas: the sun's cascades
    // in the first row, spot lights' in the second.
    const auto renderView = [&](u32 view, const render::CameraData& camera) {
        const u32 x = (view % 4u) * shadowMapSize_;
        const u32 y = (view / 4u) * shadowMapSize_;
        if (retainFar_) {
            commands.clearDepthRect({static_cast<i32>(x), static_cast<i32>(y), shadowMapSize_, shadowMapSize_}, 1.0f);
        }
        commands.setViewport({static_cast<f32>(x), static_cast<f32>(y), static_cast<f32>(shadowMapSize_),
                              static_cast<f32>(shadowMapSize_), 0.0f, 1.0f});
        commands.setScissor({static_cast<i32>(x), static_cast<i32>(y), shadowMapSize_, shadowMapSize_});
        render::RenderFrameContext context{
            device_,
            commands,
            activeWorld,
            camera,
            {shadowMapSize_, shadowMapSize_},
            frameBindGroups_[device_.frameSlot()],
            time,
            view,
        };
        context.firstShadowView = first;
        first = false;
        for (const auto& feature : features_) {
            feature->renderShadows(context);
        }
    };
    if (shadowsThisFrame_) {
        for (u32 cascade = 0; cascade < cascades_.size(); ++cascade) {
            if (!retainFar_ || cascade < 2) {
                renderView(cascade, cascades_[cascade]);
            }
        }
    }
    for (u32 spot = 0; spot < spotShadowViews_.size(); ++spot) {
        renderView(render::FrameUniforms::kShadowCascades + spot, spotShadowViews_[spot]);
    }
    commands.endRendering();
    commands.endDebugGroup();
}

void ForwardRenderer::updateFrameUniforms(const ecs::World* activeWorld, const render::CameraData& camera,
                                          const render::Camera& lens, Extent2D extent, const FrameTime& time) {
    const render::DirectionalLight& light = sun_;

    render::FrameUniforms uniforms;
    uniforms.view = camera.view;
    uniforms.projection = camera.projection;
    uniforms.viewProjection = camera.viewProjection;
    uniforms.inverseViewProjection = glm::inverse(camera.viewProjection);
    uniforms.cameraPosition = Vec4(camera.position, 1.0f);
    const f32 directionLength = glm::length(light.direction);
    uniforms.lightDirection = Vec4(
        directionLength > 0.0f ? light.direction / directionLength : Vec3(0.0f, -1.0f, 0.0f), 0.0f);
    uniforms.lightColor = Vec4(light.color * light.intensity, 1.0f);
    uniforms.ambientColor = Vec4(light.ambient, 1.0f);
    if (shadowsThisFrame_) {
        for (usize cascade = 0; cascade < cascades_.size(); ++cascade) {
            const render::CameraData& view = cascades_[cascade];
            uniforms.shadowCascades[cascade] = view.viewProjection;
            uniforms.cascadeSplits[static_cast<glm::length_t>(cascade)] = cascadeSplits_[cascade];
            // Biases scale with the size of the cascade's texels in the world.
            const f32 texelWorld = 2.0f / (view.projection[0][0] * static_cast<f32>(shadowMapSize_));
            const f32 depthRange = 1.0f / std::abs(view.projection[2][2]);
            uniforms.cascadeBiases[cascade] = Vec4(texelWorld / depthRange, 1.5f * texelWorld, 0.0f, 0.0f);
        }
    }
    uniforms.shadowParams = Vec4(shadowsThisFrame_ ? 1.0f : 0.0f, 1.0f / static_cast<f32>(shadowMapSize_ * 4),
                                 1.0f / static_cast<f32>(shadowMapSize_ * 2), screenEffects_ + (useEnvironment_ ? 4.0f : 0.0f));
    uniforms.timeAndExtent =
        Vec4(static_cast<f32>(time.elapsed), static_cast<f32>(time.delta),
             static_cast<f32>(extent.width), static_cast<f32>(extent.height));

    // Point lights: gather up to kMaxClusteredPointLights (1024) for Forward+
    // clustered culling, keeping the closest to the camera when over budget.
    pointLights_.clear();
    if (activeWorld != nullptr) {
        activeWorld->view<const render::PointLight, const scene::WorldTransform>().each(
            [&](const render::PointLight& pointLight, const scene::WorldTransform& transform) {
                const Vec3 position(transform.matrix[3]);
                pointLights_.push_back({position, &pointLight,
                                        glm::length(position - camera.position) - pointLight.range});
            });
    }
    constexpr usize kMaxClustered = render::FrameUniforms::kMaxClusteredPointLights;
    if (pointLights_.size() > kMaxClustered) {
        std::ranges::nth_element(pointLights_, pointLights_.begin() + kMaxClustered, {},
                                 &PointLightCandidate::distance);
        pointLights_.resize(kMaxClustered);
    }
    clusteredLights_.resize(pointLights_.size());
    for (usize i = 0; i < pointLights_.size(); ++i) {
        const PointLightCandidate& candidate = pointLights_[i];
        clusteredLights_[i].positionRange =
            Vec4(candidate.position, std::max(candidate.light->range, 1e-3f));
        clusteredLights_[i].color = Vec4(candidate.light->color * candidate.light->intensity, 1.0f);
    }
    clusteredLightCount_ = static_cast<u32>(clusteredLights_.size());

    // Also fill the legacy 16-light uniform array for custom features that read FrameUniforms directly.
    const usize legacyCount = std::min<usize>(pointLights_.size(), render::FrameUniforms::kMaxPointLights);
    for (usize i = 0; i < legacyCount; ++i) {
        uniforms.pointLightPositions[i] = clusteredLights_[i].positionRange;
        uniforms.pointLightColors[i] = clusteredLights_[i].color;
    }
    uniforms.pointLightCount.x = static_cast<f32>(legacyCount);

    const f32 zNear = std::isfinite(lens.nearPlane) ? std::max(lens.nearPlane, 1e-3f) : 0.1f;
    const f32 zFar = std::isfinite(lens.farPlane) ? std::max(lens.farPlane, zNear + 1.0f) : 500.0f;
    const f32 clusterScale =
        static_cast<f32>(render::FrameUniforms::kClusterGridZ) / std::log2(zFar / zNear);
    uniforms.clusterParams = Vec4(zNear, zFar, static_cast<f32>(clusteredLightCount_), clusterScale);

    const u32 slot = device_.frameSlot();
    if (!clusteredLights_.empty()) {
        device_.writeBuffer(clusteredLightBuffers_[slot],
                            rhi::asBytes(std::span<const render::ClusteredPointLight>(clusteredLights_)));
        ClusterCullUniforms cullUniforms;
        cullUniforms.view = camera.view;
        cullUniforms.inverseProjection = glm::inverse(camera.projection);
        cullUniforms.params = Vec4(zNear, zFar, static_cast<f32>(clusteredLightCount_), 0.0f);
        device_.writeBuffer(clusterCullUniformBuffers_[slot], rhi::asBytes(cullUniforms));
    }

    // Spot lights, chosen the same way.
    spotLights_.clear();
    spotShadowViews_.clear();
    if (activeWorld != nullptr) {
        activeWorld->view<const render::SpotLight, const scene::WorldTransform>().each(
            [&](const render::SpotLight& spot, const scene::WorldTransform& transform) {
                const Vec3 position(transform.matrix[3]);
                spotLights_.push_back({position, glm::normalize(-Vec3(transform.matrix[2])), &spot,
                                       glm::length(position - camera.position) - spot.range});
            });
    }
    constexpr usize kMaxSpots = render::FrameUniforms::kMaxSpotLights;
    if (spotLights_.size() > kMaxSpots) {
        std::ranges::nth_element(spotLights_, spotLights_.begin() + kMaxSpots, {},
                                 &SpotLightCandidate::distance);
        spotLights_.resize(kMaxSpots);
    }
    for (usize i = 0; i < spotLights_.size(); ++i) {
        const SpotLightCandidate& candidate = spotLights_[i];
        const render::SpotLight& spot = *candidate.light;
        const f32 outer = std::clamp(spot.outerAngle, 1e-3f, glm::radians(89.0f));
        const f32 inner = std::clamp(spot.innerAngle, 0.0f, outer - 1e-3f);
        uniforms.spotLightPositions[i] = Vec4(candidate.position, std::max(spot.range, 1e-3f));
        uniforms.spotLightDirections[i] = Vec4(candidate.direction, std::cos(outer));
        uniforms.spotLightColors[i] = Vec4(spot.color * spot.intensity, std::cos(inner));

        // A shadow for the closest few that ask: a perspective view down
        // the cone, as wide as its outer edge.
        uniforms.spotShadowParams[i] = Vec4(-1.0f, 0.0f, 0.0f, 0.0f);
        if (!shadowsEnabled_ || !spot.castShadows || spotShadowViews_.size() >= render::FrameUniforms::kShadowedSpots) {
            continue;
        }
        const Vec3 up = std::abs(candidate.direction.y) > 0.99f ? Vec3(1.0f, 0.0f, 0.0f) : Vec3(0.0f, 1.0f, 0.0f);
        const Mat4 world = glm::inverse(glm::lookAt(candidate.position, candidate.position + candidate.direction, up));
        render::Camera spotLens;
        spotLens.verticalFov = std::min(2.0f * outer + glm::radians(2.0f), glm::radians(170.0f));
        spotLens.nearPlane = std::clamp(spot.range * 0.005f, 0.02f, 0.5f);
        spotLens.farPlane = std::max(spot.range, spotLens.nearPlane * 2.0f);
        const render::CameraData view = render::makeCameraData(world, spotLens, 1.0f);
        const auto index = static_cast<u32>(spotShadowViews_.size());
        uniforms.spotShadows[index] = view.viewProjection;
        // One texel spans 2 tan(fov / 2) / size per unit of distance.
        const f32 texelPerMeter = 2.0f * std::tan(spotLens.verticalFov * 0.5f) / static_cast<f32>(shadowMapSize_);
        uniforms.spotShadowParams[i] = Vec4(static_cast<f32>(index), 2e-4f, 1.5f * texelPerMeter, 0.0f);
        spotShadowViews_.push_back(view);
    }
    uniforms.pointLightCount.y = static_cast<f32>(spotLights_.size());

    // SkyLight IBL (first SkyLight component in the active scene, if any).
    if (activeWorld != nullptr) {
        const auto sanitizeNonNeg = [](f32 value, f32 fallback) {
            return std::isfinite(value) ? std::max(value, 0.0f) : fallback;
        };
        const auto sanitizeColor = [](const Vec3& color) {
            return Vec3(std::isfinite(color.r) ? std::max(color.r, 0.0f) : 0.0f,
                        std::isfinite(color.g) ? std::max(color.g, 0.0f) : 0.0f,
                        std::isfinite(color.b) ? std::max(color.b, 0.0f) : 0.0f);
        };
        bool foundSky = false;
        activeWorld->view<const render::SkyLight>().each([&](const render::SkyLight& sky) {
            if (foundSky) {
                return;
            }
            foundSky = true;
            uniforms.skyZenith = Vec4(sanitizeColor(sky.zenithColor), sanitizeNonNeg(sky.intensity, 1.0f));
            uniforms.skyHorizon =
                Vec4(sanitizeColor(sky.horizonColor), sanitizeNonNeg(sky.reflectionIntensity, 1.0f));
            uniforms.skyGround = Vec4(sanitizeColor(sky.groundColor), 1.0f);
        });

        bool foundFog = false;
        activeWorld->view<const render::ExponentialHeightFog>().each([&](const render::ExponentialHeightFog& fog) {
            if (foundFog) {
                return;
            }
            foundFog = true;
            const f32 density = sanitizeNonNeg(fog.density, 0.0f);
            const f32 falloff = sanitizeNonNeg(fog.heightFalloff, 0.2f);
            const f32 height = std::isfinite(fog.fogHeight) ? fog.fogHeight : 0.0f;
            const f32 startDist = sanitizeNonNeg(fog.startDistance, 0.0f);
            const f32 maxOpacity =
                std::isfinite(fog.maxOpacity) ? std::clamp(fog.maxOpacity, 0.0f, 1.0f) : 1.0f;
            const f32 sunIntensity = sanitizeNonNeg(fog.directionalInscatteringIntensity, 0.0f);
            const f32 sunExponent =
                std::isfinite(fog.directionalInscatteringExponent) ? std::max(fog.directionalInscatteringExponent, 1.0f)
                                                                   : 4.0f;
            uniforms.fogColor = Vec4(sanitizeColor(fog.inscatteringColor), density);
            uniforms.fogParams = Vec4(falloff, height, startDist, maxOpacity);
            uniforms.fogSunColor = Vec4(sanitizeColor(fog.directionalInscatteringColor) * sunIntensity, sunExponent);
        });
    }

    device_.writeBuffer(frameBuffers_[device_.frameSlot()], rhi::asBytes(uniforms));
}

void ForwardRenderer::cullClusteredLights(rhi::ICommandList& commands) {
    if (clusteredLightCount_ == 0 || !clusterCullPipeline_.valid()) {
        return;
    }
    commands.beginDebugGroup("cluster_cull");
    commands.bindPipeline(clusterCullPipeline_);
    commands.bindBindGroup(0, clusterCullBindGroups_[device_.frameSlot()]);
    // Grid is 16 x 9 x 24, workgroup is 4 x 3 x 4 -> 4 x 3 x 6 groups.
    commands.dispatch(render::FrameUniforms::kClusterGridX / 4u,
                      render::FrameUniforms::kClusterGridY / 3u,
                      render::FrameUniforms::kClusterGridZ / 4u);
    commands.computeBarrier();
    commands.endDebugGroup();
}

void ForwardRenderer::simulateGpuParticles(rhi::ICommandList& commands, ecs::World* activeWorld,
                                           const FrameTime& time) {
    if (activeWorld == nullptr || !gpuParticleComputePipeline_.valid()) {
        return;
    }

    constexpr u32 kMaxGpuParticles = 65536u;
    constexpr usize kParticleStride = sizeof(Vec4) * 2;  // posAge + velLife

    bool dispatchedAny = false;
    activeWorld->view<const render::GpuParticleEmitter, const scene::WorldTransform>().each(
        [&](ecs::Entity entity, const render::GpuParticleEmitter& emitter,
            const scene::WorldTransform& transform) {
            if (!emitter.active || emitter.count == 0) {
                return;
            }
            const u32 count = std::clamp(emitter.count, 1u, kMaxGpuParticles);
            const u64 key = (static_cast<u64>(entity.generation) << 32) | entity.index;
            auto& st = gpuParticleStates_[key];
            if (st.capacity < count || !st.particleBuffer.valid()) {
                for (auto& slot : st.slots) {
                    device_.destroyBindGroup(slot.bindGroup);
                }
                device_.destroyBuffer(st.particleBuffer);
                st.slots.resize(device_.framesInFlight());
                st.capacity = count;
                st.particleBuffer = device_.createBuffer({
                    static_cast<usize>(count) * kParticleStride,
                    rhi::BufferUsage::Storage,
                    rhi::MemoryUsage::CpuToGpu,
                    "gpu particle ssbo",
                });
                // Zero-initialize so velLife.w == 0 triggers first-frame spawn in compute.
                std::vector<std::byte> zeros(static_cast<usize>(count) * kParticleStride, std::byte{0});
                device_.writeBuffer(st.particleBuffer, zeros);
                for (auto& slot : st.slots) {
                    if (!slot.paramsBuffer.valid()) {
                        slot.paramsBuffer = device_.createBuffer({
                            sizeof(GpuParticleSimUniforms), rhi::BufferUsage::Uniform,
                            rhi::MemoryUsage::CpuToGpu, "gpu particle params",
                        });
                    }
                    slot.bindGroup = device_.createBindGroup({
                        gpuParticleLayout_,
                        {rhi::BindGroupEntry{.binding = 0, .buffer = st.particleBuffer, .texture = {}, .sampler = {}},
                         rhi::BindGroupEntry{.binding = 1, .buffer = slot.paramsBuffer, .texture = {}, .sampler = {}}},
                        "gpu particle bind group",
                    });
                }
            }

            st.activeCount = count;
            st.additive = emitter.additive;

            const Vec3 origin = Vec3(transform.matrix[3]);
            const f32 dt = std::clamp(static_cast<f32>(time.delta), 0.001f, 0.1f);
            const f32 elapsed = static_cast<f32>(time.elapsed);
            GpuParticleSimUniforms u{};
            u.originDt = Vec4(origin, dt);
            u.spawnExtentsTime = Vec4(glm::max(emitter.spawnExtents, Vec3(0.0f)), elapsed);
            u.initVelSpread = Vec4(emitter.initialVelocity, std::max(emitter.velocitySpread, 0.0f));
            u.gravityDrag = Vec4(emitter.gravity, std::max(emitter.drag, 0.0f));
            u.lifeTurbCount = Vec4(std::max(emitter.minLifetime, 0.05f),
                                   std::max(emitter.maxLifetime, emitter.minLifetime),
                                   std::max(emitter.turbulence, 0.0f),
                                   static_cast<f32>(count));
            u.startColor = emitter.startColor;
            u.endColor = emitter.endColor;
            u.sizeParams = Vec4(std::max(emitter.startSize, 0.001f),
                                std::max(emitter.endSize, 0.0f), 0.0f, 0.0f);
            auto& current = st.slots[device_.frameSlot()];
            device_.writeBuffer(current.paramsBuffer, rhi::asBytes(u));

            if (!dispatchedAny) {
                commands.beginDebugGroup("gpu_particles_sim");
                commands.computeBarrier(); // previous vertex reads before this simulation writes
                commands.bindPipeline(gpuParticleComputePipeline_);
                dispatchedAny = true;
            }
            commands.bindBindGroup(0, current.bindGroup);
            commands.dispatch((count + 63u) / 64u, 1u, 1u);
        });

    if (dispatchedAny) {
        commands.computeBarrier();
        commands.endDebugGroup();
    }
}

void ForwardRenderer::renderScene(rhi::ICommandList& commands, rhi::TextureHandle target,
                                  Extent2D extent, ecs::World* activeWorld,
                                  const render::CameraData& camera, const FrameTime& time) {
    const std::array<rhi::ColorAttachment, 1> colorAttachments = {{
        {target, rhi::LoadOp::Clear, rhi::StoreOp::Store,
         {clearColor_.r, clearColor_.g, clearColor_.b, clearColor_.a}},
    }};
    const rhi::DepthAttachment depthAttachment{depthTarget_, rhi::LoadOp::Clear,
                                               rhi::StoreOp::Store, 1.0f};

    commands.beginDebugGroup("scene");  // around the pass: timings include clears
    commands.beginRendering({colorAttachments, &depthAttachment});
    commands.setViewport({0.0f, 0.0f, static_cast<f32>(extent.width),
                          static_cast<f32>(extent.height), 0.0f, 1.0f});
    commands.setScissor({0, 0, extent.width, extent.height});

    const render::RenderFrameContext context{
        device_,
        commands,
        activeWorld,
        camera,
        extent,
        frameBindGroups_[device_.frameSlot()],
        time,
    };
    for (const auto& feature : features_) {
        if (hdr_ && feature->needsSceneInputs()) {
            commands.endRendering();
            feature->sampleScene(context, target, depthTarget_);
            auto color = colorAttachments;
            color[0].loadOp = rhi::LoadOp::Load;
            auto depth = depthAttachment;
            depth.loadOp = rhi::LoadOp::Load;
            commands.beginRendering({color, &depth});
            commands.setViewport({0, 0, static_cast<f32>(extent.width), static_cast<f32>(extent.height), 0, 1});
            commands.setScissor({0, 0, extent.width, extent.height});
        }
        feature->render(context);
    }
    commands.endRendering();  // leaves a sampled (HDR) target readable
    commands.endDebugGroup();
}

void ForwardRenderer::renderDecals(rhi::ICommandList& commands, rhi::TextureHandle target,
                                   Extent2D extent, ecs::World* activeWorld) {
    if (activeWorld == nullptr || !decalPipeline_.valid() || !depthTarget_.valid()) {
        return;
    }
    const GpuMesh* cube = meshes_.get(decalCubeMesh_);
    if (cube == nullptr) {
        return;
    }

    struct DecalItem {
        i32 sortOrder = 0;
        u32 entityIndex = 0;
        rhi::TextureHandle texture;
        GpuDecalData gpu;
    };
    std::vector<DecalItem> items;
    const rhi::TextureHandle* fallbackWhite = textures_.get(whiteTexture_);
    if (fallbackWhite == nullptr) {
        return;
    }
    activeWorld->view<const render::Decal, const scene::WorldTransform>().each(
        [&](ecs::Entity entity, const render::Decal& decal, const scene::WorldTransform& transform) {
            if (!decal.visible || decal.opacity <= 1e-4f) {
                return;
            }
            const rhi::TextureHandle* tex = textures_.get(decal.texture);
            DecalItem item;
            item.sortOrder = decal.sortOrder;
            item.entityIndex = entity.index;
            item.texture = tex != nullptr ? *tex : *fallbackWhite;
            item.gpu.model = transform.matrix;
            item.gpu.inverseModel = glm::inverse(transform.matrix);
            item.gpu.color = Vec4(decal.color.r, decal.color.g, decal.color.b,
                                  std::clamp(decal.color.a * decal.opacity, 0.0f, 1.0f));
            item.gpu.params = Vec4(std::clamp(decal.fade, 0.001f, 0.5f), 0.0f, 0.0f, 0.0f);
            items.push_back(item);
        });
    if (items.empty()) {
        return;
    }
    std::sort(items.begin(), items.end(), [](const DecalItem& a, const DecalItem& b) {
        if (a.sortOrder != b.sortOrder) {
            return a.sortOrder < b.sortOrder;
        }
        return a.entityIndex < b.entityIndex;
    });

    decalUpload_.resize(items.size());
    for (usize i = 0; i < items.size(); ++i) {
        decalUpload_[i] = items[i].gpu;
    }

    DecalSlot& slot = decalSlots_[device_.frameSlot()];
    const bool grow = slot.capacity < decalUpload_.size();
    if (grow || slot.boundDepth != depthTarget_ || !slot.bindGroup.valid()) {
        device_.destroyBindGroup(slot.bindGroup);
        if (grow) {
            device_.destroyBuffer(slot.buffer);
            slot.capacity = std::max<usize>(std::bit_ceil(decalUpload_.size()), 64);
            rhi::BufferDesc desc;
            desc.size = slot.capacity * sizeof(GpuDecalData);
            desc.usage = rhi::BufferUsage::Storage;
            desc.memory = rhi::MemoryUsage::CpuToGpu;
            desc.debugName = "forward.decals";
            slot.buffer = device_.createBuffer(desc);
        }
        rhi::BindGroupDesc groupDesc;
        groupDesc.layout = decalPassLayout_;
        rhi::BindGroupEntry bufEntry;
        bufEntry.binding = 0;
        bufEntry.buffer = slot.buffer;
        rhi::BindGroupEntry depthEntry;
        depthEntry.binding = 1;
        depthEntry.texture = depthTarget_;
        depthEntry.sampler = decalDepthSampler_;
        groupDesc.entries = {bufEntry, depthEntry};
        groupDesc.debugName = "forward.decals pass";
        slot.bindGroup = device_.createBindGroup(groupDesc);
        slot.boundDepth = depthTarget_;
    }
    device_.writeBuffer(slot.buffer, rhi::asBytes(std::span<const GpuDecalData>(decalUpload_)));

    const auto textureGroupFor = [&](rhi::TextureHandle tex) -> rhi::BindGroupHandle {
        const u64 key = (static_cast<u64>(tex.generation) << 32) | tex.index;
        if (const auto it = decalTextureGroups_.find(key); it != decalTextureGroups_.end()) {
            return it->second;
        }
        rhi::BindGroupDesc desc;
        desc.layout = decalTextureLayout_;
        rhi::BindGroupEntry entry;
        entry.binding = 0;
        entry.texture = tex;
        entry.sampler = defaultSampler_;
        desc.entries = {entry};
        desc.debugName = "decal texture";
        const rhi::BindGroupHandle created = device_.createBindGroup(desc);
        decalTextureGroups_.emplace(key, created);
        return created;
    };

    const std::array<rhi::ColorAttachment, 1> colorAttachments = {{
        {target, rhi::LoadOp::Load, rhi::StoreOp::Store, {0.0f, 0.0f, 0.0f, 1.0f}},
    }};
    commands.beginDebugGroup("decals");
    commands.beginRendering({colorAttachments, nullptr});
    commands.setViewport({0.0f, 0.0f, static_cast<f32>(extent.width),
                          static_cast<f32>(extent.height), 0.0f, 1.0f});
    commands.setScissor({0, 0, extent.width, extent.height});
    commands.bindPipeline(decalPipeline_);
    commands.bindBindGroup(0, frameBindGroups_[device_.frameSlot()]);
    commands.bindBindGroup(1, slot.bindGroup);
    commands.bindVertexBuffer(cube->vertexBuffer);
    commands.bindIndexBuffer(cube->indexBuffer, rhi::IndexType::UInt32);

    rhi::TextureHandle boundTex;
    for (usize begin = 0; begin < items.size();) {
        usize end = begin + 1;
        while (end < items.size() && items[end].texture == items[begin].texture) {
            ++end;
        }
        if (items[begin].texture != boundTex) {
            commands.bindBindGroup(2, textureGroupFor(items[begin].texture));
            boundTex = items[begin].texture;
        }
        commands.drawIndexed(cube->indexCount, static_cast<u32>(end - begin), 0, 0,
                             static_cast<u32>(begin));
        begin = end;
    }
    commands.endRendering();
    commands.endDebugGroup();
}

void ForwardRenderer::renderGpuParticles(rhi::ICommandList& commands, rhi::TextureHandle target,
                                         Extent2D extent, ecs::World* activeWorld) {
    if (activeWorld == nullptr || !gpuParticleBlendedPipeline_.valid() ||
        !gpuParticleAdditivePipeline_.valid() || !depthTarget_.valid()) {
        return;
    }

    struct DrawItem {
        rhi::BindGroupHandle bindGroup;
        u32 count = 0;
        bool additive = true;
    };
    std::vector<DrawItem> draws;
    activeWorld->view<const render::GpuParticleEmitter>().each(
        [&](ecs::Entity entity, const render::GpuParticleEmitter& emitter) {
            if (!emitter.active || emitter.count == 0) {
                return;
            }
            const u64 key = (static_cast<u64>(entity.generation) << 32) | entity.index;
            const auto it = gpuParticleStates_.find(key);
            if (it != gpuParticleStates_.end() && it->second.activeCount > 0 &&
                it->second.slots[device_.frameSlot()].bindGroup.valid()) {
                draws.push_back({it->second.slots[device_.frameSlot()].bindGroup, it->second.activeCount, it->second.additive});
            }
        });
    if (draws.empty()) {
        return;
    }

    const std::array<rhi::ColorAttachment, 1> colorAttachments = {{
        {target, rhi::LoadOp::Load, rhi::StoreOp::Store, {}},
    }};
    const rhi::DepthAttachment depthAttachment{depthTarget_, rhi::LoadOp::Load,
                                               rhi::StoreOp::Store, 1.0f};

    commands.beginDebugGroup("gpu_particles");
    commands.beginRendering({colorAttachments, &depthAttachment});
    commands.setViewport({0.0f, 0.0f, static_cast<f32>(extent.width),
                          static_cast<f32>(extent.height), 0.0f, 1.0f});
    commands.setScissor({0, 0, extent.width, extent.height});

    for (const bool additivePass : {false, true}) {
        bool bound = false;
        for (const DrawItem& item : draws) {
            if (item.additive != additivePass) {
                continue;
            }
            if (!bound) {
                commands.bindPipeline(additivePass ? gpuParticleAdditivePipeline_
                                                   : gpuParticleBlendedPipeline_);
                commands.bindBindGroup(0, frameBindGroups_[device_.frameSlot()]);
                bound = true;
            }
            commands.bindBindGroup(1, item.bindGroup);
            commands.draw(6u, item.count, 0u, 0u);
        }
    }

    commands.endRendering();
    commands.endDebugGroup();
}

void ForwardRenderer::renderFrame(const FrameTime& time) {
    rhi::ICommandList& commands = device_.beginFrame();

    // Where this frame goes: the window's backbuffer, or the offscreen target.
    rhi::TextureHandle target;
    if (swapchain_.valid()) {
        target = device_.acquireSwapchainTexture(swapchain_);
    } else if (const Extent2D size = targetExtent(); size.width > 0 && size.height > 0) {
        ensureCaptureTarget(size);
        target = captureTarget_;
    }

    const bool capture = !screenshotPath_.empty();
    bool captured = false;
    if (target.valid()) {
        const rhi::TextureDesc targetDesc = device_.textureDesc(target);
        extent_ = {targetDesc.width, targetDesc.height};
        ensureDepthTarget(extent_);

        // Resolve the active world once for the entire frame.
        auto* scenes = engine_.services().tryGet<scene::SceneManager>();
        ecs::World* activeWorld =
            scenes != nullptr && scenes->active() != nullptr ? &scenes->active()->world() : nullptr;
        if (activeWorld != nullptr) {
            render::updateSkinnedMeshes(*activeWorld);
        }

        // Camera: the scene's primary camera, or a default vantage point.
        const f32 aspect = static_cast<f32>(extent_.width) / static_cast<f32>(extent_.height);
        render::Camera activeLens{};
        render::CameraData camera = render::makeCameraData(
            glm::inverse(glm::lookAt(Vec3(0.0f, 2.0f, 6.0f), Vec3(0.0f), Vec3(0.0f, 1.0f, 0.0f))),
            activeLens, aspect);
        if (activeWorld != nullptr) {
            // Several primary cameras: the lowest entity slot wins, whatever
            // order the components are stored in.
            u32 chosen = ecs::Entity::kInvalidIndex;
            activeWorld->view<const render::Camera, const scene::WorldTransform>().each(
                [&](ecs::Entity entity, const render::Camera& candidate,
                    const scene::WorldTransform& transform) {
                    if (candidate.primary && entity.index < chosen) {
                        const auto* shake = std::as_const(*activeWorld).tryGet<render::CameraShake>(entity);
                        camera = render::makeCameraData(
                            shake != nullptr ? render::applyCameraShake(transform.matrix, *shake) : transform.matrix,
                            candidate, aspect);
                        activeLens = candidate;
                        chosen = entity.index;
                    }
                });
        }

        eye_ = camera.position;
        sun_ = findSun(activeWorld);
        // Opt in for scenes with slow distant motion. Refresh both far
        // tiles at least every fourth frame, immediately after a camera cut,
        // projection/range change, world switch or change of sun direction.
        retainFar_ = cacheFar_ && shadowsThisFrame_ && shadowsEnabled_ && sun_.castShadows &&
                     activeWorld == shadowWorld_ && cachedSun_ == sun_.direction &&
                     camera.projection == cachedProjection_ && cachedRange_ == shadowDistance_ &&
                     glm::distance(camera.position, cachedEye_) < 0.18f && shadowTick_ < 3;
        for (int axis = 0; axis < 3 && retainFar_; ++axis) {
            retainFar_ = glm::distance(Vec3(camera.view[axis]), Vec3(cachedView_[axis])) < 0.006f;
        }
        if (!retainFar_) {
            shadowWorld_ = activeWorld;
            cachedSun_ = sun_.direction;
            cachedEye_ = camera.position;
            cachedView_ = camera.view;
            cachedProjection_ = camera.projection;
            cachedRange_ = shadowDistance_;
            shadowTick_ = 0;
        } else {
            ++shadowTick_;
        }
        updateShadowView(camera);
        const Mat4 stableVP = camera.viewProjection;
        Vec2 jitter(0);
        if (hdr_ && postProcess_.settings().temporal) {
            // Halton(2,3) centred in a pixel, before NDC conversion.
            const auto radical = [](u32 i, u32 base) {
                f32 value = 0, scale = 1;
                for (; i; i /= base) {
                    scale /= static_cast<f32>(base);
                    value += scale * static_cast<f32>(i % base);
                }
                return value - 0.5f;
            };
            const u32 i = static_cast<u32>(time.frame % 16) + 1;
            jitter = Vec2(radical(i, 2), radical(i, 3)) / Vec2(extent_.width, extent_.height);
            auto shift = Mat4(1);
            shift[3] = Vec4(jitter * 2.0f, 0, 1);
            camera.projection = shift * camera.projection;
            camera.viewProjection = camera.projection * camera.view;
        }
        const auto provider = std::ranges::find_if(features_, [](const auto& feature) {
            return feature->providesEnvironment();
        });
        useEnvironment_ = provider != features_.end() && device_.textureDesc(environment_).width > 1;
        updateFrameUniforms(activeWorld, camera, activeLens, extent_, time);
        renderShadowPass(commands, activeWorld, time);
        if (useEnvironment_) {
            (*provider)->bakeEnvironment({device_, commands, activeWorld, camera, extent_,
                                           frameBindGroups_[device_.frameSlot()], time}, environment_);
        } else if (!environmentReady_) {
            const std::array<rhi::ColorAttachment,1> clear = {{{environment_, rhi::LoadOp::Clear,
                                                              rhi::StoreOp::Store, {}}}};
            commands.beginRendering({clear, nullptr});
            commands.endRendering();
        }
        environmentReady_ = true;
        cullClusteredLights(commands);
        simulateGpuParticles(commands, activeWorld, time);
        // Swapchain images cannot be read back once presented: when rendering
        // to a window, a capture also goes to the capture target, through the
        // post pass with HDR, or by drawing the scene a second time without.
        const bool extraCapture = capture && swapchain_.valid();
        if (extraCapture) {
            ensureCaptureTarget(extent_);
        }
        if (hdr_) {
            const render::PostProcessSettings postSettings =
                activeWorld != nullptr
                    ? render::blendPostProcessVolumes(*activeWorld, camera.position, postProcess_.settings().defaults)
                    : postProcess_.settings().defaults;
            const rhi::TextureHandle hdrTarget = postProcess_.sceneTarget(
                device_, extent_, depthTarget_, postSettings.bloomIntensity > 0.0f,
                postSettings.ssaoIntensity > 0.0f, postSettings.ssrIntensity > 0.0f,
                postSettings.dofMaxBlur > 0.0f, postSettings.sharpen > 1e-4f);
            renderScene(commands, hdrTarget, extent_, activeWorld, camera, time);
            renderDecals(commands, hdrTarget, extent_, activeWorld);
            renderGpuParticles(commands, hdrTarget, extent_, activeWorld);
            postProcess_.prepare(device_, time.frame, commands, frameBindGroups_[device_.frameSlot()], postSettings,
                                 static_cast<f32>(time.delta));
            if (postProcess_.settings().temporal) {
                postProcess_.resolve(commands, extent_, postSettings, camera.projection, stableVP, jitter, time.frame);
            }
            postProcess_.apply(commands, target, extent_, postSettings, camera.projection);
            if (extraCapture) {
                postProcess_.apply(commands, captureTarget_, extent_, postSettings, camera.projection);
            }
        } else {
            renderScene(commands, target, extent_, activeWorld, camera, time);
            renderDecals(commands, target, extent_, activeWorld);
            renderGpuParticles(commands, target, extent_, activeWorld);
            if (extraCapture) {
                renderScene(commands, captureTarget_, extent_, activeWorld, camera, time);
                renderDecals(commands, captureTarget_, extent_, activeWorld);
                renderGpuParticles(commands, captureTarget_, extent_, activeWorld);
            }
        }
        // Overlay lines last, on the finished image.
        if (const auto* debug = engine_.services().tryGet<render::DebugDraw>()) {
            overlay_.upload(device_, debug->overlayTriangles(), debug->overlayVertices(), debug->overlayBatches());
            overlay_.draw(commands, target, extent_);
            if (extraCapture) {
                overlay_.draw(commands, captureTarget_, extent_);
            }
        }
        captured = capture;
    }

    device_.endFrame();

    if (captured) {
        saveCapture(screenshotPath_);
        screenshotPath_.clear();
    }
}

void ForwardRenderer::saveCapture(const std::filesystem::path& path) {
    assets::ImageData image;
    image.width = captureExtent_.width;
    image.height = captureExtent_.height;
    image.pixels = device_.readTexture(captureTarget_);  // waits for the GPU

    const auto written = assets::writePng(path, image);
    if (written) {
        log::info("renderer", "screenshot saved to {}", path.string());
    } else {
        log::error("renderer", "screenshot failed: {}", written.error().message);
    }
    engine_.events().publish(render::ScreenshotSaved{path, written.has_value()});
}

}  // namespace phi::forward
