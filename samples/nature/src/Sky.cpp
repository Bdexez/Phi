#include "Sky.hpp"

#include "Noise.hpp"

#include <phi/assets/AssetManager.hpp>

#include <cmath>
#include <numbers>

namespace nature {

using namespace phi;

Lighting lightingAt(f32 hour) {
    constexpr f32 kPi = std::numbers::pi_v<f32>;
    Lighting lit;

    // The sun rises in the east (+X), crosses the south at 55 degrees and
    // sets in the west; the moon follows half a day behind.
    const f32 sunAngle = (hour - 6.0f) / 12.0f * kPi;
    const f32 noon = glm::radians(55.0f);
    const Vec3 toSun = glm::normalize(
        Vec3(std::cos(sunAngle), std::sin(sunAngle) * std::sin(noon), -std::sin(sunAngle) * std::cos(noon) + 0.15f));
    const f32 moonAngle = sunAngle + kPi + 0.35f;
    const f32 moonHigh = glm::radians(45.0f);
    const Vec3 toMoon = glm::normalize(Vec3(std::cos(moonAngle), std::sin(moonAngle) * std::sin(moonHigh),
                                            std::sin(moonAngle) * std::cos(moonHigh)));

    const f32 elevation = toSun.y;
    const f32 sunUp = smoothstep(-0.02f, 0.1f, elevation);
    const f32 golden = 1.0f - smoothstep(0.04f, 0.4f, elevation);
    const f32 night = 1.0f - smoothstep(-0.2f, 0.0f, elevation);
    lit.night = night;

    const Vec3 sunColor = glm::mix(Vec3(1.0f, 0.96f, 0.9f), Vec3(1.0f, 0.48f, 0.2f), golden);
    const f32 sunIntensity = 3.2f * sunUp;
    const f32 moonIntensity = 0.25f * night * smoothstep(-0.05f, 0.15f, toMoon.y);
    if (sunIntensity >= moonIntensity) {
        lit.light = render::DirectionalLight{.direction = -toSun, .color = sunColor, .intensity = sunIntensity};
    } else {
        lit.light = render::DirectionalLight{
            .direction = -toMoon, .color = Vec3(0.42f, 0.55f, 1.0f), .intensity = moonIntensity};
    }

    // Sky light: day blue, reddened at the golden hour, deep blue at night.
    const auto blend = [&](const Vec3& day, const Vec3& dusk, const Vec3& dark) {
        return glm::mix(glm::mix(day, dusk, golden), dark, night);
    };
    const Vec3 horizon = blend(Vec3(0.55f, 0.66f, 0.82f), Vec3(0.85f, 0.5f, 0.32f), Vec3(0.012f, 0.02f, 0.05f));
    lit.skyLight = render::SkyLight{
        .zenithColor = blend(Vec3(0.12f, 0.28f, 0.6f), Vec3(0.22f, 0.26f, 0.45f), Vec3(0.012f, 0.02f, 0.05f)),
        .horizonColor = horizon,
        .groundColor = blend(Vec3(0.1f, 0.1f, 0.06f), Vec3(0.12f, 0.08f, 0.05f), Vec3(0.01f, 0.01f, 0.012f)),
        .intensity = glm::mix(0.6f, 0.55f, night),
        .reflectionIntensity = glm::mix(0.8f, 0.5f, night)};

    // A morning mist lying in the low ground, thinning by mid-morning.
    const f32 mist = smoothstep(4.0f, 6.0f, hour) * (1.0f - smoothstep(8.0f, 10.0f, hour));
    lit.fog = render::ExponentialHeightFog{
        .inscatteringColor = horizon * glm::mix(0.9f, 1.1f, mist),
        .density = 0.0018f + 0.03f * mist,
        .heightFalloff = 0.1f + 0.3f * mist,
        .fogHeight = 0.0f,
        .startDistance = mist > 0.1f ? 2.0f : 10.0f,
        .maxOpacity = 0.92f,
        .directionalInscatteringColor = sunColor,
        .directionalInscatteringExponent = 6.0f,
        .directionalInscatteringIntensity = 0.35f * sunUp};

    lit.sky.sunDirection = Vec4(toSun, 0.0f);
    lit.sky.sunRadiance = Vec4(glm::mix(Vec3(1.0f), Vec3(1.0f, 0.85f, 0.7f), golden) * 14.0f *
                                   smoothstep(-0.25f, 0.0f, elevation),
                               0.0f);
    lit.sky.moonDirection = Vec4(toMoon, night);
    lit.sky.horizonColor = Vec4(0.012f, 0.02f, 0.04f, 1.0f);
    lit.sky.zenithColor = Vec4(0.002f, 0.004f, 0.012f, 1.0f);
    return lit;
}

Result<> SkyFeature::onAttach(const render::RenderSetupContext& context) {
    auto& assets = context.services.get<assets::AssetManager>();
    const auto vertexBinary = assets.load<assets::ShaderBinary>("app:/shaders/sky.vert.spv");
    if (!vertexBinary) {
        return std::unexpected(vertexBinary.error());
    }
    const auto fragmentBinary = assets.load<assets::ShaderBinary>("app:/shaders/sky.frag.spv");
    if (!fragmentBinary) {
        return std::unexpected(fragmentBinary.error());
    }
    rhi::IDevice& device = context.device;
    const rhi::ShaderHandle vertexShader =
        device.createShader({rhi::ShaderStage::Vertex, (*vertexBinary)->words, "main", "sky.vert"});
    const rhi::ShaderHandle fragmentShader =
        device.createShader({rhi::ShaderStage::Fragment, (*fragmentBinary)->words, "main", "sky.frag"});

    rhi::GraphicsPipelineDesc desc;
    desc.vertexShader = vertexShader;
    desc.fragmentShader = fragmentShader;
    desc.bindGroupLayouts = {context.frameLayout};
    desc.pushConstantSize = sizeof(SkyConstants);
    desc.pushConstantStages = rhi::ShaderStage::Fragment;
    desc.colorFormats = {context.colorFormat};
    desc.depthFormat = context.depthFormat;
    desc.cullMode = rhi::CullMode::None;
    desc.depthTest = false;
    desc.depthWrite = false;
    desc.debugName = "nature.sky";
    pipeline_ = device.createGraphicsPipeline(desc);
    device.destroyShader(vertexShader);
    device.destroyShader(fragmentShader);
    return {};
}

void SkyFeature::onDetach(rhi::IDevice& device) {
    device.destroyPipeline(pipeline_);
    pipeline_ = {};
}

void SkyFeature::render(const render::RenderFrameContext& context) {
    rhi::ICommandList& commands = context.commands;
    commands.beginDebugGroup("nature.sky");
    commands.bindPipeline(pipeline_);
    commands.bindBindGroup(0, context.frameBindGroup);
    commands.pushConstants(0, rhi::asBytes(constants));
    commands.draw(3);
    commands.endDebugGroup();
}

}  // namespace nature
