#include "PostProcess.hpp"

#include <phi/core/Log.hpp>

#include <algorithm>
#include <utility>
#include <array>

namespace phi::forward {
namespace {

Result<rhi::ShaderHandle> loadShader(rhi::IDevice& device, assets::AssetManager& assets,
                                     rhi::ShaderStage stage, std::string_view name) {
    const auto binary = assets.load<assets::ShaderBinary>(std::string("engine:/shaders/") + std::string(name) + ".spv");
    if (!binary) {
        return std::unexpected(binary.error());
    }
    return device.createShader({stage, (*binary)->words, "main", std::string(name)});
}

}  // namespace

Result<> PostProcess::create(rhi::IDevice& device, assets::AssetManager& assets,
                             rhi::Format outputFormat, rhi::BindGroupLayoutHandle frameLayout,
                             Settings settings) {
    settings_ = settings;
    outputFormat_ = outputFormat;
    const auto fullscreen = loadShader(device, assets, rhi::ShaderStage::Vertex, "fullscreen.vert");
    const auto toneMap = loadShader(device, assets, rhi::ShaderStage::Fragment, "tonemap.frag");
    const auto down = loadShader(device, assets, rhi::ShaderStage::Fragment, "bloom_down.frag");
    const auto up = loadShader(device, assets, rhi::ShaderStage::Fragment, "bloom_up.frag");
    const auto ssao = loadShader(device, assets, rhi::ShaderStage::Fragment, "ssao.frag");
    const auto ssaoBlur = loadShader(device, assets, rhi::ShaderStage::Fragment, "ssao_blur.frag");
    const auto ssr = loadShader(device, assets, rhi::ShaderStage::Fragment, "ssr.frag");
    const auto dof = loadShader(device, assets, rhi::ShaderStage::Fragment, "dof.frag");
    const auto temporal = loadShader(device, assets, rhi::ShaderStage::Fragment, "temporal.frag");
    const auto fxaa = loadShader(device, assets, rhi::ShaderStage::Fragment, "fxaa.frag");
    const auto histBuild = loadShader(device, assets, rhi::ShaderStage::Compute, "histogram_build.comp");
    const auto histAdapt = loadShader(device, assets, rhi::ShaderStage::Compute, "histogram_adapt.comp");
    const std::array<const Result<rhi::ShaderHandle>*, 12> loaded = {
        &fullscreen, &temporal, &toneMap, &down, &up, &ssao, &ssaoBlur, &ssr, &dof, &fxaa, &histBuild, &histAdapt};
    for (const auto* shader : loaded) {
        if (!*shader) {
            for (const auto* other : loaded) {
                if (*other) {
                    device.destroyShader(**other);
                }
            }
            return std::unexpected(shader->error());
        }
    }

    sourceLayout_ = device.createBindGroupLayout({
        {{0, rhi::BindingType::CombinedTextureSampler, rhi::ShaderStage::Fragment}},
        "post source layout",
    });
    ssaoBlurLayout_ = device.createBindGroupLayout({
        {{0, rhi::BindingType::CombinedTextureSampler, rhi::ShaderStage::Fragment},
         {1, rhi::BindingType::CombinedTextureSampler, rhi::ShaderStage::Fragment}},
        "ssao blur layout",
    });
    toneMapLayout_ = device.createBindGroupLayout({
        {{0, rhi::BindingType::CombinedTextureSampler, rhi::ShaderStage::Fragment},
         {1, rhi::BindingType::CombinedTextureSampler, rhi::ShaderStage::Fragment},
         {2, rhi::BindingType::CombinedTextureSampler, rhi::ShaderStage::Fragment},
         {3, rhi::BindingType::StorageBuffer, rhi::ShaderStage::Fragment},
         {4, rhi::BindingType::CombinedTextureSampler, rhi::ShaderStage::Fragment},
         {5, rhi::BindingType::CombinedTextureSampler, rhi::ShaderStage::Fragment},
         {6, rhi::BindingType::CombinedTextureSampler, rhi::ShaderStage::Fragment}},
        "tonemap layout",
    });
    histogramBuildLayout_ = device.createBindGroupLayout({
        {{0, rhi::BindingType::CombinedTextureSampler, rhi::ShaderStage::Compute},
         {1, rhi::BindingType::StorageBuffer, rhi::ShaderStage::Compute}},
        "histogram build layout",
    });
    histogramAdaptLayout_ = device.createBindGroupLayout({
        {{0, rhi::BindingType::StorageBuffer, rhi::ShaderStage::Compute},
         {1, rhi::BindingType::StorageBuffer, rhi::ShaderStage::Compute}},
        "histogram adapt layout",
    });

    {
        rhi::BufferDesc histDesc;
        histDesc.size = 256 * sizeof(u32);
        histDesc.usage = rhi::BufferUsage::Storage;
        histDesc.memory = rhi::MemoryUsage::GpuOnly;
        histDesc.debugName = "auto exposure histogram";
        histogramBuffer_ = device.createBuffer(histDesc);
        const std::array<u32, 256> zeros{};
        device.writeBuffer(histogramBuffer_, rhi::asBytes(zeros));

        rhi::BufferDesc expDesc;
        expDesc.size = sizeof(Vec4);
        expDesc.usage = rhi::BufferUsage::Storage;
        expDesc.memory = rhi::MemoryUsage::GpuOnly;
        expDesc.debugName = "auto exposure state";
        exposureBuffer_ = device.createBuffer(expDesc);
        const Vec4 initialExposure(1.0f, 0.18f, 0.0f, 1.0f);
        device.writeBuffer(exposureBuffer_, rhi::asBytes(initialExposure));

        rhi::BindGroupDesc adaptGroup;
        adaptGroup.layout = histogramAdaptLayout_;
        rhi::BindGroupEntry histEntry;
        histEntry.binding = 0;
        histEntry.buffer = histogramBuffer_;
        rhi::BindGroupEntry expEntry;
        expEntry.binding = 1;
        expEntry.buffer = exposureBuffer_;
        adaptGroup.entries.push_back(histEntry);
        adaptGroup.entries.push_back(expEntry);
        adaptGroup.debugName = "histogram adapt inputs";
        histogramAdaptInputs_ = device.createBindGroup(adaptGroup);
    }

    rhi::SamplerDesc samplerDesc;
    samplerDesc.addressMode = rhi::AddressMode::ClampToEdge;
    samplerDesc.debugName = "post sampler";
    sampler_ = device.createSampler(samplerDesc);

    rhi::SamplerDesc depthSamplerDesc;
    depthSamplerDesc.minFilter = rhi::Filter::Nearest;
    depthSamplerDesc.magFilter = rhi::Filter::Nearest;
    depthSamplerDesc.addressMode = rhi::AddressMode::ClampToEdge;
    depthSamplerDesc.debugName = "post depth sampler";
    depthSampler_ = device.createSampler(depthSamplerDesc);

    rhi::GraphicsPipelineDesc desc;
    desc.vertexShader = *fullscreen;
    // No vertex layout: the triangle comes from gl_VertexIndex.
    desc.pushConstantSize = sizeof(Vec4);
    desc.pushConstantStages = rhi::ShaderStage::Fragment;
    desc.cullMode = rhi::CullMode::None;
    desc.depthTest = false;
    desc.depthWrite = false;

    desc.fragmentShader = *toneMap;
    desc.bindGroupLayouts = {toneMapLayout_};
    desc.colorFormats = {outputFormat};
    desc.pushConstantSize = sizeof(Vec4) * 5;
    desc.debugName = "tonemap";
    toneMapPipeline_ = device.createGraphicsPipeline(desc);

    desc.pushConstantSize = sizeof(Vec4);
    desc.fragmentShader = *fxaa;
    desc.bindGroupLayouts = {sourceLayout_};
    desc.debugName = "fxaa";
    fxaaPipeline_ = device.createGraphicsPipeline(desc);

    desc.fragmentShader = *temporal;
    desc.bindGroupLayouts = {ssaoBlurLayout_, sourceLayout_};
    desc.colorFormats = {kSceneFormat};
    desc.pushConstantSize = sizeof(Mat4) + sizeof(Vec4);
    desc.debugName = "temporal resolve";
    temporalPipeline_ = device.createGraphicsPipeline(desc);
    desc.pushConstantSize = sizeof(Vec4);
    desc.fragmentShader = *ssao;
    desc.bindGroupLayouts = {frameLayout, sourceLayout_};
    desc.colorFormats = {rhi::Format::RGBA8Unorm};
    desc.debugName = "ssao";
    ssaoPipeline_ = device.createGraphicsPipeline(desc);

    desc.fragmentShader = *ssaoBlur;
    desc.bindGroupLayouts = {ssaoBlurLayout_};
    desc.colorFormats = {rhi::Format::RGBA8Unorm};
    desc.debugName = "ssao.blur";
    ssaoBlurPipeline_ = device.createGraphicsPipeline(desc);

    desc.fragmentShader = *ssr;
    desc.bindGroupLayouts = {frameLayout, ssaoBlurLayout_};
    desc.colorFormats = {kSceneFormat};
    desc.debugName = "ssr";
    ssrPipeline_ = device.createGraphicsPipeline(desc);

    desc.fragmentShader = *dof;
    desc.bindGroupLayouts = {frameLayout, ssaoBlurLayout_};
    desc.colorFormats = {kSceneFormat};
    desc.debugName = "dof";
    dofPipeline_ = device.createGraphicsPipeline(desc);

    desc.bindGroupLayouts = {sourceLayout_};
    desc.colorFormats = {kSceneFormat};
    desc.fragmentShader = *down;
    desc.debugName = "bloom down";
    downPipeline_ = device.createGraphicsPipeline(desc);
    desc.fragmentShader = *up;
    desc.blend = rhi::BlendMode::Additive;  // onto the larger level
    desc.debugName = "bloom up";
    upPipeline_ = device.createGraphicsPipeline(desc);

    {
        rhi::ComputePipelineDesc buildDesc;
        buildDesc.computeShader = *histBuild;
        buildDesc.bindGroupLayouts = {histogramBuildLayout_};
        buildDesc.pushConstantSize = sizeof(Vec4);
        buildDesc.debugName = "auto exposure histogram build";
        histogramBuildPipeline_ = device.createComputePipeline(buildDesc);

        rhi::ComputePipelineDesc adaptDesc;
        adaptDesc.computeShader = *histAdapt;
        adaptDesc.bindGroupLayouts = {histogramAdaptLayout_};
        adaptDesc.pushConstantSize = sizeof(Vec4) * 2;
        adaptDesc.debugName = "auto exposure histogram adapt";
        histogramAdaptPipeline_ = device.createComputePipeline(adaptDesc);
    }

    for (const rhi::ShaderHandle shader :
         {*fullscreen, *temporal, *toneMap, *down, *up, *ssao, *ssaoBlur, *ssr, *dof, *fxaa, *histBuild, *histAdapt}) {
        device.destroyShader(shader);
    }
    return {};
}

void PostProcess::releaseTargets(rhi::IDevice& device) {
    ssaoGraph_.reset();
    for (const auto& slot : ssaoSlots_) device.destroyBindGroup(slot.group);
    ssaoSlots_.clear();
    if (ssaoPool_) {
        ssaoPool_->clear(device);
        ssaoPool_.reset();
    }
    ssaoFrame_ = {};
    // Releases are deferred by the device until in-flight frames are done.
    device.destroyBindGroup(std::exchange(histogramBuildInputs_, {}));
    device.destroyBindGroup(std::exchange(toneMapInputs_, {}));
    device.destroyBindGroup(std::exchange(toneMappedSource_, {}));
    device.destroyBindGroup(std::exchange(currentDepth_, {}));
    for (auto& h : history_) {
        device.destroyBindGroup(std::exchange(h.source, {}));
        device.destroyTexture(std::exchange(h.image, {}));
    }
    validHistory_ = false;
    device.destroyTexture(std::exchange(toneMapped_, {}));
    device.destroyBindGroup(std::exchange(ssaoBlurInputs_, {}));
    device.destroyBindGroup(std::exchange(ssrInputs_, {}));
    device.destroyTexture(std::exchange(ssrTarget_, {}));
    device.destroyBindGroup(std::exchange(dofInputs_, {}));
    device.destroyTexture(std::exchange(dofTarget_, {}));
    device.destroyBindGroup(std::exchange(depthSource_, {}));
    device.destroyTexture(std::exchange(ssaoBlurred_, {}));
    device.destroyTexture(std::exchange(ssaoRaw_, {}));
    device.destroyBindGroup(std::exchange(sceneSource_, {}));
    device.destroyTexture(std::exchange(scene_, {}));
    for (const BloomLevel& level : bloom_) {
        device.destroyBindGroup(level.source);
        device.destroyTexture(level.texture);
    }
    bloom_.clear();
    boundDepth_ = {};
}

void PostProcess::destroy(rhi::IDevice& device) {
    releaseTargets(device);
    device.destroyBindGroup(histogramAdaptInputs_);
    device.destroyBuffer(exposureBuffer_);
    device.destroyBuffer(histogramBuffer_);
    device.destroyPipeline(histogramBuildPipeline_);
    device.destroyPipeline(histogramAdaptPipeline_);
    device.destroyPipeline(toneMapPipeline_);
    device.destroyPipeline(temporalPipeline_);
    device.destroyPipeline(fxaaPipeline_);
    device.destroyPipeline(ssaoPipeline_);
    device.destroyPipeline(ssaoBlurPipeline_);
    device.destroyPipeline(ssrPipeline_);
    device.destroyPipeline(dofPipeline_);
    device.destroyPipeline(downPipeline_);
    device.destroyPipeline(upPipeline_);
    device.destroySampler(sampler_);
    device.destroySampler(depthSampler_);
    device.destroyBindGroupLayout(histogramBuildLayout_);
    device.destroyBindGroupLayout(histogramAdaptLayout_);
    device.destroyBindGroupLayout(sourceLayout_);
    device.destroyBindGroupLayout(ssaoBlurLayout_);
    device.destroyBindGroupLayout(toneMapLayout_);
    *this = PostProcess{};
}

rhi::BindGroupHandle PostProcess::sampling(rhi::IDevice& device, rhi::TextureHandle texture,
                                           rhi::SamplerHandle sampler) const {
    rhi::BindGroupDesc desc;
    desc.layout = sourceLayout_;
    rhi::BindGroupEntry entry;
    entry.binding = 0;
    entry.texture = texture;
    entry.sampler = sampler;
    desc.entries.push_back(entry);
    desc.debugName = "post source";
    return device.createBindGroup(desc);
}

rhi::TextureHandle PostProcess::sceneTarget(rhi::IDevice& device, Extent2D extent,
                                            rhi::TextureHandle depthTarget, bool wantBloom,
                                            bool wantSsao, bool wantSsr, bool wantDof, bool wantSharpen) {
    const bool needBloomAllocation = wantBloom && bloom_.empty();
    const bool needSsaoAllocation =
        wantSsao && (!ssaoBlurred_.valid() || boundDepth_ != depthTarget);
    const bool needSsrAllocation =
        wantSsr && (!ssrTarget_.valid() || boundDepth_ != depthTarget);
    const bool needDofAllocation =
        wantDof && (!dofTarget_.valid() || boundDepth_ != depthTarget);
    const bool needFinalPass = settings_.temporal || settings_.antialiasing || wantSharpen;
    const bool needFxaaAllocation = needFinalPass && !toneMapped_.valid();
    if ((!settings_.temporal || boundDepth_ == depthTarget) && scene_.valid() && sceneExtent_ == extent && !needBloomAllocation &&
        !needSsaoAllocation && !needSsrAllocation && !needDofAllocation && !needFxaaAllocation) {
        return scene_;
    }
    releaseTargets(device);

    rhi::TextureDesc desc;
    desc.format = kSceneFormat;
    desc.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::Sampled;
    desc.width = extent.width;
    desc.height = extent.height;
    desc.debugName = "hdr scene";
    scene_ = device.createTexture(desc);
    sceneExtent_ = extent;
    sceneSource_ = sampling(device, scene_, sampler_);

    const u32 levels = wantBloom ? kBloomLevels : 0;
    Extent2D size = extent;
    for (u32 level = 0; level < levels; ++level) {
        size = {std::max(size.width / 2, 1u), std::max(size.height / 2, 1u)};
        desc.width = size.width;
        desc.height = size.height;
        desc.debugName = "bloom level";
        const rhi::TextureHandle texture = device.createTexture(desc);
        bloom_.push_back({texture, size, sampling(device, texture, sampler_)});
    }

    if (wantSsao && depthTarget.valid()) {
        ssaoExtent_ = {(extent.width + 1) / 2, (extent.height + 1) / 2};
        rhi::TextureDesc aoDesc;
        aoDesc.width = ssaoExtent_.width;
        aoDesc.height = ssaoExtent_.height;
        aoDesc.format = rhi::Format::RGBA8Unorm;
        aoDesc.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::Sampled;
        aoDesc.debugName = "ssao blurred";
        ssaoBlurred_ = device.createTexture(aoDesc);
        depthSource_ = sampling(device, depthTarget, depthSampler_);
        boundDepth_ = depthTarget;

        if (settings_.ssaoGraph) buildSsaoGraph(device);
        if (!ssaoPool_) {
            aoDesc.debugName = "ssao raw";
            ssaoRaw_ = device.createTexture(aoDesc);
            ssaoBlurInputs_ = blurInputs(device, ssaoRaw_);
        }
    }

    if (wantSsr && depthTarget.valid()) {
        ssrExtent_ = {(extent.width + 1) / 2, (extent.height + 1) / 2};
        rhi::TextureDesc ssrDesc;
        ssrDesc.width = ssrExtent_.width;
        ssrDesc.height = ssrExtent_.height;
        ssrDesc.format = kSceneFormat;
        ssrDesc.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::Sampled;
        ssrDesc.debugName = "ssr target";
        ssrTarget_ = device.createTexture(ssrDesc);
        boundDepth_ = depthTarget;

        rhi::BindGroupDesc ssrGroup;
        ssrGroup.layout = ssaoBlurLayout_;
        rhi::BindGroupEntry colorEntry;
        colorEntry.binding = 0;
        colorEntry.texture = scene_;
        colorEntry.sampler = sampler_;
        rhi::BindGroupEntry depthEntry;
        depthEntry.binding = 1;
        depthEntry.texture = depthTarget;
        depthEntry.sampler = depthSampler_;
        ssrGroup.entries.push_back(colorEntry);
        ssrGroup.entries.push_back(depthEntry);
        ssrGroup.debugName = "ssr inputs";
        ssrInputs_ = device.createBindGroup(ssrGroup);
    }

    if (wantDof && depthTarget.valid()) {
        dofExtent_ = {(extent.width + 1) / 2, (extent.height + 1) / 2};
        rhi::TextureDesc dofDesc;
        dofDesc.width = dofExtent_.width;
        dofDesc.height = dofExtent_.height;
        dofDesc.format = kSceneFormat;
        dofDesc.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::Sampled;
        dofDesc.debugName = "dof target";
        dofTarget_ = device.createTexture(dofDesc);
        boundDepth_ = depthTarget;

        rhi::BindGroupDesc dofGroup;
        dofGroup.layout = ssaoBlurLayout_;
        rhi::BindGroupEntry colorEntry;
        colorEntry.binding = 0;
        colorEntry.texture = scene_;
        colorEntry.sampler = sampler_;
        rhi::BindGroupEntry depthEntry;
        depthEntry.binding = 1;
        depthEntry.texture = depthTarget;
        depthEntry.sampler = depthSampler_;
        dofGroup.entries.push_back(colorEntry);
        dofGroup.entries.push_back(depthEntry);
        dofGroup.debugName = "dof inputs";
        dofInputs_ = device.createBindGroup(dofGroup);
    }

    if (needFinalPass) {
        desc.width = extent.width;
        desc.height = extent.height;
        desc.format = outputFormat_;
        desc.debugName = "tone mapped";
        toneMapped_ = device.createTexture(desc);
        toneMappedSource_ = sampling(device, toneMapped_, sampler_);
        if (settings_.temporal) {
            boundDepth_ = depthTarget;
            currentDepth_ = blurInputs(device, toneMapped_);
            desc.format = kSceneFormat;
            desc.debugName = "temporal history";
            for (auto& h : history_) {
                h.image = device.createTexture(desc);
                h.source = sampling(device, h.image, sampler_);
            }
        }
    }

    rhi::BindGroupDesc inputs;
    inputs.layout = toneMapLayout_;
    rhi::BindGroupEntry sceneEntry;
    sceneEntry.binding = 0;
    sceneEntry.texture = scene_;
    sceneEntry.sampler = sampler_;
    rhi::BindGroupEntry bloomEntry = sceneEntry;
    bloomEntry.binding = 1;
    bloomEntry.texture = bloom_.empty() ? scene_ : bloom_.front().texture;
    rhi::BindGroupEntry ssaoEntry = sceneEntry;
    ssaoEntry.binding = 2;
    ssaoEntry.texture = ssaoBlurred_.valid() ? ssaoBlurred_ : scene_;
    rhi::BindGroupEntry exposureEntry;
    exposureEntry.binding = 3;
    exposureEntry.buffer = exposureBuffer_;
    rhi::BindGroupEntry ssrEntry = sceneEntry;
    ssrEntry.binding = 4;
    ssrEntry.texture = ssrTarget_.valid() ? ssrTarget_ : scene_;
    rhi::BindGroupEntry dofEntry = sceneEntry;
    dofEntry.binding = 5;
    dofEntry.texture = dofTarget_.valid() ? dofTarget_ : scene_;
    rhi::BindGroupEntry depthEntry = sceneEntry;
    depthEntry.binding = 6;
    if (depthTarget.valid()) {
        depthEntry.texture = depthTarget;
        depthEntry.sampler = depthSampler_;
    }
    inputs.entries.reserve(7);
    inputs.entries.push_back(sceneEntry);
    inputs.entries.push_back(bloomEntry);
    inputs.entries.push_back(ssaoEntry);
    inputs.entries.push_back(exposureEntry);
    inputs.entries.push_back(ssrEntry);
    inputs.entries.push_back(dofEntry);
    inputs.entries.push_back(depthEntry);
    inputs.debugName = "tonemap inputs";
    toneMapInputs_ = device.createBindGroup(inputs);

    rhi::BindGroupDesc histBuildGroup;
    histBuildGroup.layout = histogramBuildLayout_;
    rhi::BindGroupEntry histBufferEntry;
    histBufferEntry.binding = 1;
    histBufferEntry.buffer = histogramBuffer_;
    histBuildGroup.entries.push_back(sceneEntry);
    histBuildGroup.entries.push_back(histBufferEntry);
    histBuildGroup.debugName = "histogram build inputs";
    histogramBuildInputs_ = device.createBindGroup(histBuildGroup);
    return scene_;
}

void PostProcess::filter(rhi::ICommandList& commands, rhi::PipelineHandle pipeline,
                         rhi::BindGroupHandle source, Extent2D sourceExtent, const BloomLevel& target,
                         rhi::LoadOp load) const {
    const std::array<rhi::ColorAttachment, 1> attachments = {{
        {target.texture, load, rhi::StoreOp::Store, {0.0f, 0.0f, 0.0f, 1.0f}},
    }};
    commands.beginRendering({attachments, nullptr});
    commands.setViewport({0.0f, 0.0f, static_cast<f32>(target.extent.width),
                          static_cast<f32>(target.extent.height), 0.0f, 1.0f});
    commands.setScissor({0, 0, target.extent.width, target.extent.height});
    commands.bindPipeline(pipeline);
    commands.bindBindGroup(0, source);
    const Vec4 sizes(1.0f / static_cast<f32>(sourceExtent.width), 1.0f / static_cast<f32>(sourceExtent.height),
                     static_cast<f32>(target.extent.width), static_cast<f32>(target.extent.height));
    commands.pushConstants(0, rhi::asBytes(sizes));
    commands.draw(3);
    commands.endRendering();
}

rhi::BindGroupHandle PostProcess::blurInputs(rhi::IDevice& device, rhi::TextureHandle raw) const {
    rhi::BindGroupDesc blurGroup;
    blurGroup.layout = ssaoBlurLayout_;
    rhi::BindGroupEntry rawEntry;
    rawEntry.binding = 0;
    rawEntry.texture = raw;
    rawEntry.sampler = sampler_;
    rhi::BindGroupEntry depthEntry;
    depthEntry.binding = 1;
    depthEntry.texture = boundDepth_;
    depthEntry.sampler = depthSampler_;
    blurGroup.entries.push_back(rawEntry);
    blurGroup.entries.push_back(depthEntry);
    blurGroup.debugName = "ssao blur inputs";
    return device.createBindGroup(blurGroup);
}

void PostProcess::buildSsaoGraph(rhi::IDevice& device) {
    const auto depth = ssaoGraph_.importTexture("depth", boundDepth_, device.textureDesc(boundDepth_));
    auto rawDesc = device.textureDesc(ssaoBlurred_);
    rawDesc.debugName = "ssao raw";
    const auto raw = ssaoGraph_.createTexture("raw", rawDesc);
    const auto filtered = ssaoGraph_.importTexture("filtered", ssaoBlurred_, device.textureDesc(ssaoBlurred_));
    ssaoGraph_.addPass("ssao.raw", render::RGPassType::Graphics,
        [&](render::RGPassBuilder& pass) {
            pass.read(depth);
            pass.write(raw);
        },
        [this, raw](const render::RGPassResources& res, rhi::ICommandList& commands) {
            recordSsao(commands, res.texture(raw));
        });
    ssaoGraph_.addPass("ssao.bilateral", render::RGPassType::Graphics,
        [&](render::RGPassBuilder& pass) {
            pass.read(depth);
            pass.read(raw);
            pass.write(filtered);
        },
        [this, &device, raw, filtered](const render::RGPassResources& res, rhi::ICommandList& commands) {
            auto& slot = ssaoSlots_[device.transientSlot()];
            const auto texture = res.texture(raw);
            if (slot.raw != texture || !slot.group.valid()) {
                device.destroyBindGroup(slot.group);
                slot = {texture, blurInputs(device, texture)};
            }
            recordSsao(commands, res.texture(filtered), slot.group);
        });
    ssaoGraph_.markOutput(filtered);  // consumed by apply() outside the graph
    if (auto result = ssaoGraph_.compile(); !result) {
        log::error("renderer", "SSAO graph failed, using direct recording: {}", result.error().message);
        return;
    }
    ssaoSlots_.resize(device.framesInFlight());
    ssaoPool_ = std::make_unique<render::RenderGraphResourcePool>();
    const auto& stats = ssaoGraph_.stats();
    log::info("renderer", "SSAO graph: {} passes, {} culled, {} compute barriers, 2 imports, {} raw bytes per active slot",
              stats.executedPasses, stats.culledPasses, stats.insertedComputeBarriers,
              static_cast<u64>(ssaoExtent_.width) * ssaoExtent_.height);
}

void PostProcess::recordSsao(rhi::ICommandList& commands, rhi::TextureHandle target, rhi::BindGroupHandle blur) const {
    const std::array<rhi::ColorAttachment, 1> attachments = {{
        {target, rhi::LoadOp::DontCare, rhi::StoreOp::Store, {1.0f, 1.0f, 1.0f, 1.0f}},
    }};
    commands.beginRendering({attachments, nullptr});
    commands.setViewport({0.0f, 0.0f, static_cast<f32>(ssaoExtent_.width),
                          static_cast<f32>(ssaoExtent_.height), 0.0f, 1.0f});
    commands.setScissor({0, 0, ssaoExtent_.width, ssaoExtent_.height});
    if (blur.valid()) {
        commands.bindPipeline(ssaoBlurPipeline_);
        commands.bindBindGroup(0, blur);
        const Vec4 texel(1.0f / static_cast<f32>(ssaoExtent_.width),
                         1.0f / static_cast<f32>(ssaoExtent_.height), 0.0f, 0.0f);
        commands.pushConstants(0, rhi::asBytes(texel));
    } else {
        commands.bindPipeline(ssaoPipeline_);
        commands.bindBindGroup(0, ssaoFrame_);
        commands.bindBindGroup(1, depthSource_);
        const Vec4 params(ssaoRadius_, ssaoRadius_ * 0.04f, 1.0f / static_cast<f32>(sceneExtent_.width),
                          1.0f / static_cast<f32>(sceneExtent_.height));
        commands.pushConstants(0, rhi::asBytes(params));
    }
    commands.draw(3);
    commands.endRendering();
}

void PostProcess::prepare(rhi::IDevice& device, u64 frame, rhi::ICommandList& commands,
                          rhi::BindGroupHandle frameBindGroup, const render::PostProcessSettings& active,
                          f32 deltaSeconds) {
    if (active.autoExposure && histogramBuildPipeline_.valid() && histogramAdaptPipeline_.valid() &&
        histogramBuildInputs_.valid() && histogramAdaptInputs_.valid()) {
        constexpr f32 kMinLogLum = -8.0f;
        constexpr f32 kLogLumRange = 16.0f;
        commands.beginDebugGroup("auto_exposure");
        commands.bindPipeline(histogramBuildPipeline_);
        commands.bindBindGroup(0, histogramBuildInputs_);
        const Vec4 histParams(kMinLogLum, 1.0f / kLogLumRange, static_cast<f32>(sceneExtent_.width),
                              static_cast<f32>(sceneExtent_.height));
        commands.pushConstants(0, rhi::asBytes(histParams));
        commands.dispatch((sceneExtent_.width + 15u) / 16u, (sceneExtent_.height + 15u) / 16u, 1u);
        commands.computeBarrier();

        struct AdaptPush {
            Vec4 timing;
            Vec4 limits;
        };
        const AdaptPush adaptPush{
            Vec4(kMinLogLum, kLogLumRange, std::max(deltaSeconds, 0.0f),
                 std::max(active.exposureAdaptationSpeed, 0.0f)),
            Vec4(std::max(active.minExposure, 0.01f), std::max(active.maxExposure, 0.01f),
                 std::clamp(active.autoExposureKey, 0.01f, 1.0f), 0.0f),
        };
        commands.bindPipeline(histogramAdaptPipeline_);
        commands.bindBindGroup(0, histogramAdaptInputs_);
        commands.pushConstants(0, rhi::asBytes(adaptPush));
        commands.dispatch(1u, 1u, 1u);
        commands.computeBarrier();
        commands.endDebugGroup();
    }

    if (active.ssaoIntensity > 0.0f && ssaoBlurred_.valid()) {
        commands.beginDebugGroup("gtao+contact+shafts");
        ssaoFrame_ = frameBindGroup;
        ssaoRadius_ = std::clamp(active.ssaoRadius, 0.05f, 5.0f);
        if (ssaoPool_) {
            ssaoGraph_.execute(device, commands, *ssaoPool_, frame);
        } else {
            recordSsao(commands, ssaoRaw_);
            recordSsao(commands, ssaoBlurred_, ssaoBlurInputs_);
        }
        commands.endDebugGroup();
    }

    if (active.ssrIntensity > 0.0f && ssrTarget_.valid() && ssrInputs_.valid()) {
        commands.beginDebugGroup("ssr");
        const std::array<rhi::ColorAttachment, 1> attachments = {{
            {ssrTarget_, rhi::LoadOp::DontCare, rhi::StoreOp::Store, {0.0f, 0.0f, 0.0f, 0.0f}},
        }};
        commands.beginRendering({attachments, nullptr});
        commands.setViewport({0.0f, 0.0f, static_cast<f32>(ssrExtent_.width),
                              static_cast<f32>(ssrExtent_.height), 0.0f, 1.0f});
        commands.setScissor({0, 0, ssrExtent_.width, ssrExtent_.height});
        commands.bindPipeline(ssrPipeline_);
        commands.bindBindGroup(0, frameBindGroup);
        commands.bindBindGroup(1, ssrInputs_);
        const f32 maxDist = std::clamp(active.ssrMaxDistance, 1.0f, 100.0f);
        const Vec4 params(maxDist, 0.5f, 1.0f / static_cast<f32>(sceneExtent_.width),
                          1.0f / static_cast<f32>(sceneExtent_.height));
        commands.pushConstants(0, rhi::asBytes(params));
        commands.draw(3);
        commands.endRendering();
        commands.endDebugGroup();
    }

    if (active.dofMaxBlur > 0.0f && dofTarget_.valid() && dofInputs_.valid()) {
        commands.beginDebugGroup("dof");
        const std::array<rhi::ColorAttachment, 1> attachments = {{
            {dofTarget_, rhi::LoadOp::DontCare, rhi::StoreOp::Store, {0.0f, 0.0f, 0.0f, 0.0f}},
        }};
        commands.beginRendering({attachments, nullptr});
        commands.setViewport({0.0f, 0.0f, static_cast<f32>(dofExtent_.width),
                              static_cast<f32>(dofExtent_.height), 0.0f, 1.0f});
        commands.setScissor({0, 0, dofExtent_.width, dofExtent_.height});
        commands.bindPipeline(dofPipeline_);
        commands.bindBindGroup(0, frameBindGroup);
        commands.bindBindGroup(1, dofInputs_);
        const Vec4 params(std::clamp(active.dofFocusDistance, 0.1f, 500.0f),
                          std::clamp(active.dofFocusRange, 0.05f, 200.0f),
                          std::clamp(active.dofMaxBlur, 0.0f, 32.0f), 0.0f);
        commands.pushConstants(0, rhi::asBytes(params));
        commands.draw(3);
        commands.endRendering();
        commands.endDebugGroup();
    }

    if (active.bloomIntensity <= 0.0f || bloom_.empty()) {
        return;
    }
    commands.beginDebugGroup("bloom");
    filter(commands, downPipeline_, sceneSource_, sceneExtent_, bloom_[0], rhi::LoadOp::DontCare);
    for (usize level = 1; level < bloom_.size(); ++level) {
        filter(commands, downPipeline_, bloom_[level - 1].source, bloom_[level - 1].extent, bloom_[level],
               rhi::LoadOp::DontCare);
    }
    for (usize level = bloom_.size() - 1; level > 0; --level) {
        filter(commands, upPipeline_, bloom_[level].source, bloom_[level].extent, bloom_[level - 1],
               rhi::LoadOp::Load);
    }
    commands.endDebugGroup();
}

// Resolve once per frame. Presentation and a simultaneous capture both
// sample this same unsharpened history without advancing it a second time.
void PostProcess::resolve(rhi::ICommandList& commands, Extent2D extent, const render::PostProcessSettings& active,
                          const Mat4& projection, const Mat4& stableVP, Vec2 jitter, u64 frame) {
    toneMap(commands, toneMapped_, extent, active, projection);
    const bool reuse = validHistory_ && frame == lastFrame_ + 1;
    const u32 next = latest_ ^ 1u;
    const std::array<rhi::ColorAttachment, 1> attachments = {{
        {history_[next].image, rhi::LoadOp::DontCare, rhi::StoreOp::Store, {}},
    }};
    commands.beginDebugGroup("taa");
    commands.beginRendering({attachments, nullptr});
    commands.setViewport({0, 0, static_cast<f32>(extent.width), static_cast<f32>(extent.height), 0, 1});
    commands.setScissor({0, 0, extent.width, extent.height});
    commands.bindPipeline(temporalPipeline_);
    commands.bindBindGroup(0, currentDepth_);
    commands.bindBindGroup(1, reuse ? history_[latest_].source : toneMappedSource_);
    struct Constants { Mat4 reprojection; Vec4 params; };
    const Constants data{previousVP_ * glm::inverse(stableVP), Vec4(jitter, reuse ? 1.0f : 0.0f, 0)};
    commands.pushConstants(0, rhi::asBytes(data));
    commands.draw(3);
    commands.endRendering();
    commands.endDebugGroup();
    previousVP_ = stableVP;
    validHistory_ = true;
    lastFrame_ = frame;
    latest_ = next;
}

void PostProcess::apply(rhi::ICommandList& commands, rhi::TextureHandle output, Extent2D extent,
                        const render::PostProcessSettings& active, const Mat4& projection) const {
    const f32 sharpen = std::clamp(active.sharpen, 0.0f, 1.0f);
    const bool runFinalPass = (settings_.temporal || settings_.antialiasing || sharpen > 1e-4f) && toneMapped_.valid();
    if (!runFinalPass) {
        toneMap(commands, output, extent, active, projection);
        return;
    }
    if (!settings_.temporal) {
        toneMap(commands, toneMapped_, extent, active, projection);
    }

    const std::array<rhi::ColorAttachment, 1> attachments = {{
        {output, rhi::LoadOp::DontCare, rhi::StoreOp::Store, {0.0f, 0.0f, 0.0f, 1.0f}},
    }};
    commands.beginRendering({attachments, nullptr});
    commands.beginDebugGroup(settings_.temporal ? "cas" : "fxaa");
    commands.setViewport({0.0f, 0.0f, static_cast<f32>(extent.width),
                          static_cast<f32>(extent.height), 0.0f, 1.0f});
    commands.setScissor({0, 0, extent.width, extent.height});
    commands.bindPipeline(fxaaPipeline_);
    commands.bindBindGroup(0, settings_.temporal ? history_[latest_].source : toneMappedSource_);
    const Vec4 texel(1.0f / static_cast<f32>(extent.width), 1.0f / static_cast<f32>(extent.height),
                     sharpen, settings_.temporal ? -1.0f : (settings_.antialiasing ? 1.0f : 0.0f));
    commands.pushConstants(0, rhi::asBytes(texel));
    commands.draw(3);
    commands.endDebugGroup();
    commands.endRendering();
}

void PostProcess::toneMap(rhi::ICommandList& commands, rhi::TextureHandle output, Extent2D extent,
                          const render::PostProcessSettings& active, const Mat4& projection) const {
    const std::array<rhi::ColorAttachment, 1> attachments = {{
        {output, rhi::LoadOp::DontCare, rhi::StoreOp::Store, {0.0f, 0.0f, 0.0f, 1.0f}},
    }};
    commands.beginRendering({attachments, nullptr});
    commands.beginDebugGroup("tonemap");
    commands.setViewport({0.0f, 0.0f, static_cast<f32>(extent.width),
                          static_cast<f32>(extent.height), 0.0f, 1.0f});
    commands.setScissor({0, 0, extent.width, extent.height});
    commands.bindPipeline(toneMapPipeline_);
    commands.bindBindGroup(0, toneMapInputs_);
    // Mirrors TonemapConstants in tonemap.frag.
    struct TonemapPush {
        Vec4 settings;
        Vec4 grading;
        Vec4 filterCA;
        Vec4 postExtra;
        Vec4 focus;
    };
    const TonemapPush push{
        Vec4(std::max(active.exposure, 0.0f), static_cast<f32>(static_cast<u8>(active.toneMapper)),
             bloom_.empty() ? 0.0f : std::max(active.bloomIntensity, 0.0f),
             std::clamp(active.vignette, 0.0f, 1.0f)),
        Vec4(std::clamp(active.saturation, 0.0f, 3.0f), std::clamp(active.contrast, 0.0f, 3.0f),
             std::clamp(active.temperature, -1.0f, 1.0f), std::clamp(active.tint, -1.0f, 1.0f)),
        Vec4(active.colorFilter, std::clamp(active.chromaticAberration, 0.0f, 0.1f)),
        Vec4(ssaoBlurred_.valid() ? std::clamp(active.ssaoIntensity, 0.0f, 1.0f) : 0.0f,
             active.autoExposure ? 1.0f : 0.0f,
             ssrTarget_.valid() ? std::clamp(active.ssrIntensity, 0.0f, 1.0f) : 0.0f,
             (dofTarget_.valid() && active.dofMaxBlur > 0.0f) ? 1.0f : 0.0f),
        Vec4(projection[2][2], projection[3][2], active.dofFocusDistance, active.dofFocusRange),
    };
    commands.pushConstants(0, rhi::asBytes(push));
    commands.draw(3);
    commands.endDebugGroup();
    commands.endRendering();
}

}  // namespace phi::forward
