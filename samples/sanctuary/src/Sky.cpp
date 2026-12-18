#include "Sky.hpp"

#include "Noise.hpp"

#include <phi/assets/AssetManager.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <span>

namespace sanctuary {

using namespace phi;

AtmosphereRig goldenHourAtmosphere(f32 elevationDeg, f32 elapsedSeconds) {
    AtmosphereRig rig;
    const f32 elevRad = glm::radians(std::clamp(elevationDeg, 8.0f, 45.0f));
    // Azimuth from back-left (west-northwest behind the clearing gap), giving dramatic
    // 3/4 rim-lighting on the mossy archway, backlit foliage SSS, and dancing stream glints!
    const f32 azimuthRad = glm::radians(-142.0f);
    const f32 cosE = std::cos(elevRad);
    rig.toSun = glm::normalize(Vec3(std::cos(azimuthRad) * cosE, std::sin(elevRad), std::sin(azimuthRad) * cosE));

    // Rich warm golden-hour color temperature (~3800K) with deep sculptural contrast!
    const f32 warmth = 1.0f - smoothstep(10.0f, 30.0f, elevationDeg);
    const Vec3 sunColor = glm::mix(Vec3(1.0f, 0.88f, 0.70f), Vec3(1.0f, 0.50f, 0.20f), warmth);
    const f32 sunIntensity = glm::mix(5.6f, 4.9f, warmth * 0.35f);

    rig.sun = render::DirectionalLight{
        .direction = -rig.toSun,
        .color = sunColor,
        .intensity = sunIntensity,
        .ambient = Vec3(0.035f, 0.052f, 0.075f),
        .castShadows = true,
    };

    // Deep twilight-cobalt zenith + glowing apricot horizon IBL so shadows stay
    // lush, cool, and grounded while wet stones & water catch vibrant sky reflections!
    const Vec3 horizon = glm::mix(Vec3(0.58f, 0.64f, 0.74f), Vec3(0.95f, 0.52f, 0.24f), warmth);
    const Vec3 zenith = glm::mix(Vec3(0.10f, 0.24f, 0.55f), Vec3(0.11f, 0.19f, 0.42f), warmth);
    rig.skyLight = render::SkyLight{
        .zenithColor = zenith,
        .horizonColor = horizon,
        .groundColor = Vec3(0.038f, 0.055f, 0.028f),
        .intensity = 0.34f,
        .reflectionIntensity = 0.82f,
    };

    // Crisp foreground & sanctuary contrast, dreamy golden-hour mist in the woodland depth.
    rig.fog = render::ExponentialHeightFog{
        .inscatteringColor = glm::mix(horizon * 0.55f, Vec3(0.32f, 0.34f, 0.40f), 0.42f),
        .density = 0.0085f,
        .heightFalloff = 0.32f,
        .fogHeight = 0.45f,
        .startDistance = 11.5f,
        .maxOpacity = 0.72f,
        .directionalInscatteringColor = Vec3(1.0f, 0.66f, 0.28f),
        .directionalInscatteringExponent = 5.5f,
        .directionalInscatteringIntensity = 0.90f,
    };

    rig.sky.sunDirection = Vec4(rig.toSun, 0.52f);  // cloud coverage
    rig.sky.sunRadiance = Vec4(glm::mix(Vec3(1.0f, 0.96f, 0.88f), Vec3(1.0f, 0.78f, 0.52f), warmth) * 14.5f,
                               elapsedSeconds);
    rig.sky.warmGlow = Vec4(Vec3(0.85f, 0.42f, 0.18f) * (0.45f + 0.55f * warmth), 1.0f);
    return rig;
}

Result<> SanctuarySkyFeature::onAttach(const render::RenderSetupContext& context) {
    auto& assets = context.services.get<assets::AssetManager>();
    const auto vertBin = assets.load<assets::ShaderBinary>("app:/shaders/sky.vert.spv");
    if (!vertBin) {
        return std::unexpected(vertBin.error());
    }
    const auto fragBin = assets.load<assets::ShaderBinary>("app:/shaders/sky.frag.spv");
    if (!fragBin) {
        return std::unexpected(fragBin.error());
    }
    rhi::IDevice& device = context.device;
    const rhi::ShaderHandle vs = device.createShader({rhi::ShaderStage::Vertex, (*vertBin)->words, "main", "sky.vert"});
    const rhi::ShaderHandle fs = device.createShader({rhi::ShaderStage::Fragment, (*fragBin)->words, "main", "sky.frag"});

    rhi::GraphicsPipelineDesc desc;
    desc.vertexShader = vs;
    desc.fragmentShader = fs;
    desc.bindGroupLayouts = {context.frameLayout};
    desc.pushConstantSize = sizeof(SkyConstants);
    desc.pushConstantStages = rhi::ShaderStage::Fragment;
    desc.colorFormats = {context.colorFormat};
    desc.depthFormat = context.depthFormat;
    desc.cullMode = rhi::CullMode::None;
    // Early-Z sky: runs at order 40 after opaque meshes & terrain (sky.vert z = 0.999999),
    // skipping ~75-85% of sky fragment shading behind foreground geometry!
    desc.depthTest = true;
    desc.depthWrite = false;
    const auto capture = assets.load<assets::ShaderBinary>("app:/shaders/cube.frag.spv");
    const auto convolution = assets.load<assets::ShaderBinary>("app:/shaders/convolve.frag.spv");
    if (!capture || !convolution) {
        device.destroyShader(vs);
        device.destroyShader(fs);
        return fail("missing environment shaders");
    }
    desc.debugName = "sanctuary.sky";
    pipeline_ = device.createGraphicsPipeline(desc);
    device.destroyShader(fs);
    desc.depthTest = false;
    desc.depthFormat = rhi::Format::Undefined;
    desc.colorFormats = {rhi::Format::RGBA16Float};
    desc.fragmentShader = device.createShader({rhi::ShaderStage::Fragment, (*capture)->words,"main","cube"});
    desc.debugName = "sky radiance";
    capture_ = device.createGraphicsPipeline(desc);
    device.destroyShader(desc.fragmentShader);
    rhi::TextureDesc texture;
    texture.width = 192;
    texture.height = 32;
    texture.format = rhi::Format::RGBA16Float;
    texture.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::Sampled;
    cube_ = device.createTexture(texture);
    rhi::SamplerDesc sampler;
    sampler.addressMode = rhi::AddressMode::ClampToEdge;
    sampler_ = device.createSampler(sampler);
    layout_ = device.createBindGroupLayout({{{0, rhi::BindingType::CombinedTextureSampler, rhi::ShaderStage::Fragment}},
                                            "sky convolution"});
    source_ = device.createBindGroup({layout_, {{.binding=0,.buffer={},.texture=cube_,.sampler=sampler_}}, "sky source"});
    desc.bindGroupLayouts = {layout_};
    desc.pushConstantSize = 0;
    desc.fragmentShader = device.createShader({rhi::ShaderStage::Fragment, (*convolution)->words,"main","convolve"});
    desc.debugName = "split sum IBL";
    convolution_ = device.createGraphicsPipeline(desc);
    device.destroyShader(desc.fragmentShader);
    device.destroyShader(vs);
    bakedSun_ = Vec4(0);
    return {};
}

void SanctuarySkyFeature::bakeEnvironment(const render::RenderFrameContext& context, rhi::TextureHandle atlas) {
    // Animate clouds in the sky, but only invalidate reflections on lighting changes.
    if (bakedSun_ == constants.sunDirection && Vec3(bakedRadiance_) == Vec3(constants.sunRadiance)) {
        return;
    }
    bakedSun_ = constants.sunDirection;
    bakedRadiance_ = constants.sunRadiance;
    auto& cmd = context.commands;
    cmd.beginDebugGroup("sky convolution");
    for (bool filter : {false,true}) {
        const auto target = filter ? atlas : cube_;
        const auto desc = context.device.textureDesc(target);
        const std::array<rhi::ColorAttachment,1> color = {{{target, rhi::LoadOp::DontCare, rhi::StoreOp::Store, {}}}};
        cmd.beginRendering({color,nullptr});
        cmd.setViewport({0,0,static_cast<f32>(desc.width),static_cast<f32>(desc.height),0,1});
        cmd.setScissor({0,0,desc.width,desc.height});
        cmd.bindPipeline(filter ? convolution_ : capture_);
        cmd.bindBindGroup(0, filter ? source_ : context.frameBindGroup);
        if (!filter) {
            cmd.pushConstants(0, rhi::asBytes(constants));
        }
        cmd.draw(3);
        cmd.endRendering();
    }
    cmd.endDebugGroup();
}

void SanctuarySkyFeature::onDetach(rhi::IDevice& device) {
    device.destroyBindGroup(source_);
    device.destroyTexture(cube_);
    device.destroySampler(sampler_);
    device.destroyPipeline(capture_);
    device.destroyPipeline(convolution_);
    device.destroyBindGroupLayout(layout_);
    device.destroyPipeline(pipeline_);
    pipeline_ = {};
}

void SanctuarySkyFeature::render(const render::RenderFrameContext& context) {
    rhi::ICommandList& cmd = context.commands;
    cmd.beginDebugGroup("sanctuary.sky");
    cmd.bindPipeline(pipeline_);
    cmd.bindBindGroup(0, context.frameBindGroup);
    cmd.pushConstants(0, rhi::asBytes(constants));
    cmd.draw(3);
    cmd.endDebugGroup();
}

Result<> TerrainFeature::onAttach(const render::RenderSetupContext& context) {
    auto& assets = context.services.get<assets::AssetManager>();
    const auto vertBin = assets.load<assets::ShaderBinary>("app:/shaders/terrain.vert.spv");
    if (!vertBin) {
        return std::unexpected(vertBin.error());
    }
    const auto fragBin = assets.load<assets::ShaderBinary>("app:/shaders/terrain.frag.spv");
    if (!fragBin) {
        return std::unexpected(fragBin.error());
    }
    rhi::IDevice& device = context.device;
    const rhi::ShaderHandle vs =
        device.createShader({rhi::ShaderStage::Vertex, (*vertBin)->words, "main", "terrain.vert"});
    const rhi::ShaderHandle fs =
        device.createShader({rhi::ShaderStage::Fragment, (*fragBin)->words, "main", "terrain.frag"});

    rhi::BindGroupLayoutDesc layoutDesc;
    layoutDesc.debugName = "sanctuary.terrain textures";
    layoutDesc.entries.reserve(10);
    for (u32 i = 0; i < 10; ++i) {
        layoutDesc.entries.push_back({i, rhi::BindingType::CombinedTextureSampler, rhi::ShaderStage::Fragment});
    }
    textureLayout_ = device.createBindGroupLayout(layoutDesc);

    rhi::SamplerDesc clampDesc;
    clampDesc.addressMode = rhi::AddressMode::ClampToEdge;
    clampDesc.maxAnisotropy = 16.0f;
    clampDesc.debugName = "sanctuary.terrain clamp sampler";
    clampSampler_ = device.createSampler(clampDesc);

    rhi::SamplerDesc tileDesc;
    tileDesc.addressMode = rhi::AddressMode::Repeat;
    tileDesc.maxAnisotropy = 16.0f;
    tileDesc.debugName = "sanctuary.terrain tile sampler";
    tileSampler_ = device.createSampler(tileDesc);

    const auto uploadTex = [&](const assets::ImageData& img, rhi::Format fmt, const char* name) {
        rhi::TextureDesc td;
        td.width = img.width;
        td.height = img.height;
        td.format = fmt;
        td.usage = rhi::TextureUsage::Sampled;
        td.mipLevels = 0;  // full GPU-generated mipmap chain
        td.debugName = name;
        const rhi::TextureHandle h = device.createTexture(td);
        device.writeTexture(h, rhi::asBytes(img.pixels));
        return h;
    };

    textures_[0] = uploadTex(data_.splatMaps.splat, rhi::Format::RGBA8Unorm, "terrain.splat");
    textures_[1] = uploadTex(data_.splatMaps.macro, rhi::Format::RGBA8Srgb, "terrain.macro");
    for (usize i = 0; i < 4; ++i) {
        textures_[2 + i] = uploadTex(data_.layers[i].albedo, rhi::Format::RGBA8Srgb, "terrain.layer.albedo");
        textures_[6 + i] = uploadTex(data_.layers[i].detail, rhi::Format::RGBA8Unorm, "terrain.layer.detail");
    }

    rhi::BindGroupDesc groupDesc;
    groupDesc.layout = textureLayout_;
    groupDesc.entries.reserve(10);
    for (u32 i = 0; i < 10; ++i) {
        rhi::BindGroupEntry entry;
        entry.binding = i;
        entry.texture = textures_[i];
        entry.sampler = (i < 2) ? clampSampler_ : tileSampler_;
        groupDesc.entries.push_back(entry);
    }
    groupDesc.debugName = "sanctuary.terrain bind group";
    textureGroup_ = device.createBindGroup(groupDesc);

    rhi::GraphicsPipelineDesc desc;
    desc.vertexShader = vs;
    desc.fragmentShader = fs;
    desc.vertexLayout.stride = sizeof(assets::Vertex);
    desc.vertexLayout.attributes = {
        {0, rhi::VertexFormat::Float3, offsetof(assets::Vertex, position)},
        {1, rhi::VertexFormat::Float3, offsetof(assets::Vertex, normal)},
        {2, rhi::VertexFormat::Float2, offsetof(assets::Vertex, uv)},
        {3, rhi::VertexFormat::Float4, offsetof(assets::Vertex, tangent)},
    };
    desc.bindGroupLayouts = {context.frameLayout, textureLayout_};
    desc.pushConstantSize = sizeof(TerrainConstants);
    desc.pushConstantStages = rhi::ShaderStage::Fragment;
    desc.colorFormats = {context.colorFormat};
    desc.depthFormat = context.depthFormat;
    desc.cullMode = rhi::CullMode::Back;
    desc.frontFace = rhi::FrontFace::CounterClockwise;
    desc.depthTest = true;
    desc.depthWrite = true;
    desc.blend = rhi::BlendMode::Opaque;
    desc.debugName = "sanctuary.terrain";
    pipeline_ = device.createGraphicsPipeline(desc);
    device.destroyShader(vs);
    device.destroyShader(fs);

    if (!data_.mesh.vertices.empty() && !data_.mesh.indices.empty()) {
        rhi::BufferDesc vbDesc;
        vbDesc.size = data_.mesh.vertices.size() * sizeof(assets::Vertex);
        vbDesc.usage = rhi::BufferUsage::Vertex;
        vbDesc.memory = rhi::MemoryUsage::GpuOnly;
        vbDesc.debugName = "sanctuary.terrain vb";
        vertexBuffer_ = device.createBuffer(vbDesc);
        device.writeBuffer(vertexBuffer_, rhi::asBytes(std::span<const assets::Vertex>(data_.mesh.vertices)));

        rhi::BufferDesc ibDesc;
        ibDesc.size = data_.mesh.indices.size() * sizeof(u32);
        ibDesc.usage = rhi::BufferUsage::Index;
        ibDesc.memory = rhi::MemoryUsage::GpuOnly;
        ibDesc.debugName = "sanctuary.terrain ib";
        indexBuffer_ = device.createBuffer(ibDesc);
        device.writeBuffer(indexBuffer_, rhi::asBytes(std::span<const u32>(data_.mesh.indices)));
        indexCount_ = static_cast<u32>(data_.mesh.indices.size());
    }
    return {};
}

void TerrainFeature::onDetach(rhi::IDevice& device) {
    device.destroyBuffer(vertexBuffer_);
    device.destroyBuffer(indexBuffer_);
    device.destroyPipeline(pipeline_);
    device.destroyBindGroup(textureGroup_);
    for (rhi::TextureHandle& tex : textures_) {
        device.destroyTexture(tex);
        tex = {};
    }
    device.destroySampler(clampSampler_);
    device.destroySampler(tileSampler_);
    device.destroyBindGroupLayout(textureLayout_);
    vertexBuffer_ = {};
    indexBuffer_ = {};
    pipeline_ = {};
    textureGroup_ = {};
    clampSampler_ = {};
    tileSampler_ = {};
    textureLayout_ = {};
    indexCount_ = 0;
}

void TerrainFeature::render(const render::RenderFrameContext& context) {
    if (indexCount_ == 0 || !pipeline_.valid()) {
        return;
    }
    rhi::ICommandList& cmd = context.commands;
    cmd.beginDebugGroup("sanctuary.terrain");
    cmd.bindPipeline(pipeline_);
    cmd.bindBindGroup(0, context.frameBindGroup);
    cmd.bindBindGroup(1, textureGroup_);
    cmd.pushConstants(0, rhi::asBytes(constants));
    cmd.bindVertexBuffer(vertexBuffer_);
    cmd.bindIndexBuffer(indexBuffer_, rhi::IndexType::UInt32);
    cmd.drawIndexed(indexCount_);
    cmd.endDebugGroup();
}

Result<> WaterFeature::onAttach(const render::RenderSetupContext& context) {
    auto& assets = context.services.get<assets::AssetManager>();
    const auto vertBin = assets.load<assets::ShaderBinary>("app:/shaders/water.vert.spv");
    if (!vertBin) {
        return std::unexpected(vertBin.error());
    }
    const bool hdr = context.colorFormat == rhi::Format::RGBA16Float;
    const auto fragBin = assets.load<assets::ShaderBinary>(
        hdr ? "app:/shaders/water.frag.spv" : "app:/shaders/water_fallback.frag.spv");
    if (!fragBin) {
        return std::unexpected(fragBin.error());
    }
    rhi::IDevice& device = context.device;
    const rhi::ShaderHandle vs = device.createShader({rhi::ShaderStage::Vertex, (*vertBin)->words, "main", "water.vert"});
    const rhi::ShaderHandle fs = device.createShader({rhi::ShaderStage::Fragment, (*fragBin)->words, "main", "water.frag"});

    rhi::GraphicsPipelineDesc desc;
    desc.vertexShader = vs;
    desc.fragmentShader = fs;
    desc.vertexLayout.stride = sizeof(WaterVertex);
    desc.vertexLayout.attributes = {
        {0, rhi::VertexFormat::Float3, offsetof(WaterVertex, position)},
        {1, rhi::VertexFormat::Float2, offsetof(WaterVertex, flowDir)},
        {2, rhi::VertexFormat::Float3, offsetof(WaterVertex, params)},
    };
    desc.bindGroupLayouts = {context.frameLayout};
    if (hdr) {
        const auto fullscreen = assets.load<assets::ShaderBinary>("engine:/shaders/fullscreen.vert.spv");
        const auto snapshot = assets.load<assets::ShaderBinary>("app:/shaders/snapshot.frag.spv");
        if (!fullscreen || !snapshot) {
            device.destroyShader(vs);
            device.destroyShader(fs);
            return fail("missing water snapshot shaders");
        }
        const auto sampled = rhi::BindingType::CombinedTextureSampler;
        const auto fragment = rhi::ShaderStage::Fragment;
        inputLayout_ = device.createBindGroupLayout({{{0, sampled, fragment}, {1, sampled, fragment}}, "opaque inputs"});
        waterLayout_ = device.createBindGroupLayout({{{0, sampled, fragment}}, "water refraction"});
        desc.bindGroupLayouts.push_back(waterLayout_);
        rhi::SamplerDesc sampler;
        sampler.addressMode = rhi::AddressMode::ClampToEdge;
        linear_ = device.createSampler(sampler);
        sampler.minFilter = sampler.magFilter = rhi::Filter::Nearest;
        nearest_ = device.createSampler(sampler);
        rhi::GraphicsPipelineDesc copy;
        copy.vertexShader = device.createShader({rhi::ShaderStage::Vertex, (*fullscreen)->words, "main", "snapshot.vs"});
        copy.fragmentShader = device.createShader({fragment, (*snapshot)->words, "main", "snapshot.fs"});
        copy.bindGroupLayouts = {context.frameLayout, inputLayout_};
        copy.colorFormats = {context.colorFormat};
        copy.cullMode = rhi::CullMode::None;
        copy.depthTest = copy.depthWrite = false;
        snapshotPipeline_ = device.createGraphicsPipeline(copy);
        device.destroyShader(copy.vertexShader);
        device.destroyShader(copy.fragmentShader);
    }
    desc.pushConstantSize = sizeof(WaterConstants);
    desc.pushConstantStages = rhi::ShaderStage::Fragment;
    desc.colorFormats = {context.colorFormat};
    desc.depthFormat = context.depthFormat;
    desc.cullMode = rhi::CullMode::None;
    desc.depthTest = true;
    desc.depthWrite = true;
    desc.blend = rhi::BlendMode::Opaque;
    desc.debugName = "sanctuary.water";
    pipeline_ = device.createGraphicsPipeline(desc);
    device.destroyShader(vs);
    device.destroyShader(fs);

    if (!mesh_.vertices.empty() && !mesh_.indices.empty()) {
        rhi::BufferDesc vbDesc;
        vbDesc.size = mesh_.vertices.size() * sizeof(WaterVertex);
        vbDesc.usage = rhi::BufferUsage::Vertex;
        vbDesc.memory = rhi::MemoryUsage::GpuOnly;
        vbDesc.debugName = "sanctuary.water vb";
        vertexBuffer_ = device.createBuffer(vbDesc);
        device.writeBuffer(vertexBuffer_, rhi::asBytes(std::span<const WaterVertex>(mesh_.vertices)));

        rhi::BufferDesc ibDesc;
        ibDesc.size = mesh_.indices.size() * sizeof(u32);
        ibDesc.usage = rhi::BufferUsage::Index;
        ibDesc.memory = rhi::MemoryUsage::GpuOnly;
        ibDesc.debugName = "sanctuary.water ib";
        indexBuffer_ = device.createBuffer(ibDesc);
        device.writeBuffer(indexBuffer_, rhi::asBytes(std::span<const u32>(mesh_.indices)));
        indexCount_ = static_cast<u32>(mesh_.indices.size());
    }
    return {};
}

void WaterFeature::sampleScene(const render::RenderFrameContext& context, rhi::TextureHandle color,
                               rhi::TextureHandle depth) {
    auto& device = context.device;
    auto& cmd = context.commands;
    const auto size = context.extent;
    if (color_ != color || depth_ != depth) {
        device.destroyBindGroup(inputGroup_);
        device.destroyBindGroup(waterGroup_);
        device.destroyTexture(snapshot_);
        color_ = color;
        depth_ = depth;
        auto desc = device.textureDesc(color);
        desc.debugName = "refraction color and linear depth";
        snapshot_ = device.createTexture(desc);
        inputGroup_ = device.createBindGroup({inputLayout_,
            {{.binding=0, .buffer={}, .texture=color, .sampler=nearest_},
             {.binding=1, .buffer={}, .texture=depth, .sampler=nearest_}}, "refraction inputs"});
        waterGroup_ = device.createBindGroup({waterLayout_,
            {{.binding=0, .buffer={}, .texture=snapshot_, .sampler=linear_}}, "refraction snapshot"});
    }
    const std::array<rhi::ColorAttachment,1> target = {{{snapshot_, rhi::LoadOp::DontCare, rhi::StoreOp::Store, {}}}};
    cmd.beginDebugGroup("water snapshot");
    cmd.beginRendering({target, nullptr});
    cmd.setViewport({0,0,static_cast<f32>(size.width),static_cast<f32>(size.height),0,1});
    cmd.setScissor({0,0,size.width,size.height});
    cmd.bindPipeline(snapshotPipeline_);
    cmd.bindBindGroup(0, context.frameBindGroup);
    cmd.bindBindGroup(1, inputGroup_);
    cmd.draw(3);
    cmd.endRendering();
    cmd.endDebugGroup();
}

void WaterFeature::onDetach(rhi::IDevice& device) {
    device.destroyPipeline(snapshotPipeline_);
    device.destroyBindGroup(waterGroup_);
    device.destroyBindGroup(inputGroup_);
    device.destroyBindGroupLayout(inputLayout_);
    device.destroyBindGroupLayout(waterLayout_);
    device.destroyTexture(snapshot_);
    device.destroySampler(linear_);
    device.destroySampler(nearest_);
    snapshotPipeline_ = {};
    snapshot_ = color_ = depth_ = {};
    inputGroup_ = waterGroup_ = {};
    inputLayout_ = waterLayout_ = {};
    linear_ = nearest_ = {};
    device.destroyBuffer(vertexBuffer_);
    device.destroyBuffer(indexBuffer_);
    device.destroyPipeline(pipeline_);
    vertexBuffer_ = {};
    indexBuffer_ = {};
    pipeline_ = {};
    indexCount_ = 0;
}

void WaterFeature::render(const render::RenderFrameContext& context) {
    if (indexCount_ == 0 || !pipeline_.valid()) {
        return;
    }
    rhi::ICommandList& cmd = context.commands;
    cmd.beginDebugGroup("sanctuary.water");
    cmd.bindPipeline(pipeline_);
    if (waterGroup_.valid()) {
        cmd.bindBindGroup(1, waterGroup_);
    }
    cmd.bindBindGroup(0, context.frameBindGroup);
    cmd.pushConstants(0, rhi::asBytes(constants));
    cmd.bindVertexBuffer(vertexBuffer_);
    cmd.bindIndexBuffer(indexBuffer_, rhi::IndexType::UInt32);
    cmd.drawIndexed(indexCount_);
    cmd.endDebugGroup();
}

Result<> SunbeamFeature::onAttach(const render::RenderSetupContext& context) {
    auto& assets = context.services.get<assets::AssetManager>();
    const auto vertBin = assets.load<assets::ShaderBinary>("app:/shaders/sunbeam.vert.spv");
    if (!vertBin) {
        return std::unexpected(vertBin.error());
    }
    const auto fragBin = assets.load<assets::ShaderBinary>("app:/shaders/sunbeam.frag.spv");
    if (!fragBin) {
        return std::unexpected(fragBin.error());
    }
    rhi::IDevice& device = context.device;
    const rhi::ShaderHandle vs = device.createShader({rhi::ShaderStage::Vertex, (*vertBin)->words, "main", "sunbeam.vert"});
    const rhi::ShaderHandle fs = device.createShader({rhi::ShaderStage::Fragment, (*fragBin)->words, "main", "sunbeam.frag"});

    rhi::GraphicsPipelineDesc desc;
    desc.vertexShader = vs;
    desc.fragmentShader = fs;
    desc.vertexLayout.stride = sizeof(SunbeamVertex);
    desc.vertexLayout.attributes = {
        {0, rhi::VertexFormat::Float3, offsetof(SunbeamVertex, position)},
        {1, rhi::VertexFormat::Float3, offsetof(SunbeamVertex, normal)},
        {2, rhi::VertexFormat::Float2, offsetof(SunbeamVertex, uv)},
    };
    desc.bindGroupLayouts = {context.frameLayout};
    desc.pushConstantSize = sizeof(SunbeamConstants);
    desc.pushConstantStages = rhi::ShaderStage::Fragment;
    desc.colorFormats = {context.colorFormat};
    desc.depthFormat = context.depthFormat;
    desc.cullMode = rhi::CullMode::None;
    desc.depthTest = true;
    desc.depthWrite = false;
    desc.blend = rhi::BlendMode::Additive;
    desc.debugName = "sanctuary.sunbeams";
    pipeline_ = device.createGraphicsPipeline(desc);
    device.destroyShader(vs);
    device.destroyShader(fs);

    if (!mesh_.vertices.empty() && !mesh_.indices.empty()) {
        rhi::BufferDesc vbDesc;
        vbDesc.size = mesh_.vertices.size() * sizeof(SunbeamVertex);
        vbDesc.usage = rhi::BufferUsage::Vertex;
        vbDesc.memory = rhi::MemoryUsage::GpuOnly;
        vbDesc.debugName = "sanctuary.sunbeams vb";
        vertexBuffer_ = device.createBuffer(vbDesc);
        device.writeBuffer(vertexBuffer_, rhi::asBytes(std::span<const SunbeamVertex>(mesh_.vertices)));

        rhi::BufferDesc ibDesc;
        ibDesc.size = mesh_.indices.size() * sizeof(u32);
        ibDesc.usage = rhi::BufferUsage::Index;
        ibDesc.memory = rhi::MemoryUsage::GpuOnly;
        ibDesc.debugName = "sanctuary.sunbeams ib";
        indexBuffer_ = device.createBuffer(ibDesc);
        device.writeBuffer(indexBuffer_, rhi::asBytes(std::span<const u32>(mesh_.indices)));
        indexCount_ = static_cast<u32>(mesh_.indices.size());
    }
    return {};
}

void SunbeamFeature::onDetach(rhi::IDevice& device) {
    device.destroyBuffer(vertexBuffer_);
    device.destroyBuffer(indexBuffer_);
    device.destroyPipeline(pipeline_);
    vertexBuffer_ = {};
    indexBuffer_ = {};
    pipeline_ = {};
    indexCount_ = 0;
}

void SunbeamFeature::render(const render::RenderFrameContext& context) {
    if (!enabled || indexCount_ == 0 || !pipeline_.valid()) {
        return;
    }
    rhi::ICommandList& cmd = context.commands;
    cmd.beginDebugGroup("sanctuary.sunbeams");
    cmd.bindPipeline(pipeline_);
    cmd.bindBindGroup(0, context.frameBindGroup);
    cmd.pushConstants(0, rhi::asBytes(constants));
    cmd.bindVertexBuffer(vertexBuffer_);
    cmd.bindIndexBuffer(indexBuffer_, rhi::IndexType::UInt32);
    cmd.drawIndexed(indexCount_);
    cmd.endDebugGroup();
}

}  // namespace sanctuary
