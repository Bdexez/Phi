#pragma once

// The sky and the hour: where the sun and the moon are, the light they give,
// the sky's color, the fog, all from the time of day.

#include <phi/render/Components.hpp>
#include <phi/render/Renderer.hpp>

namespace nature {

/// Mirrors SkyConstants in sky.frag.
struct SkyConstants {
    phi::Vec4 horizonColor{0.0f};
    phi::Vec4 zenithColor{0.0f};
    phi::Vec4 sunDirection{0.0f, 1.0f, 0.0f, 0.0f};
    phi::Vec4 sunRadiance{0.0f};
    phi::Vec4 moonDirection{0.0f, 1.0f, 0.0f, 0.0f};
    phi::Vec4 params{0.0f};
};

/// Everything the time of day decides.
struct Lighting {
    phi::render::DirectionalLight light;  ///< The sun by day, the moon by night.
    phi::render::SkyLight skyLight;
    phi::render::ExponentialHeightFog fog;
    SkyConstants sky;
    phi::f32 night = 0.0f;  ///< 0 in daylight, 1 in the dead of night.
};

/// `hour` in [0, 24): sunrise near 6, noon at 12, sunset near 18.
[[nodiscard]] Lighting lightingAt(phi::f32 hour);

/// The sky, drawn behind everything from the constants the application
/// gives it each frame. Uses only the public RHI and render interfaces.
class SkyFeature final : public phi::render::IRenderFeature {
public:
    [[nodiscard]] std::string_view name() const override { return "nature.sky"; }
    [[nodiscard]] phi::i32 order() const override { return -100; }

    phi::Result<> onAttach(const phi::render::RenderSetupContext& context) override;
    void onDetach(phi::rhi::IDevice& device) override;
    void render(const phi::render::RenderFrameContext& context) override;

    SkyConstants constants;

private:
    phi::rhi::PipelineHandle pipeline_;
};

}  // namespace nature
