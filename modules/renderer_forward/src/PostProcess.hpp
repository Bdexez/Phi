#pragma once

#include <phi/assets/AssetManager.hpp>
#include <phi/core/Math.hpp>
#include <phi/core/Result.hpp>
#include <phi/render/Components.hpp>
#include <phi/render/RenderGraph.hpp>
#include <phi/rhi/Device.hpp>

#include <array>
#include <memory>
#include <vector>

namespace phi::forward {

/// Post-processing of the forward renderer: holds the HDR target the scene
/// is drawn into, builds bloom and optional SSAO from it, applies exposure,
/// color grading, vignette, and tone mapping (ACES / AgX / Reinhard / None),
/// and smooths edges with FXAA into the display (or capture) target.
class PostProcess {
public:
    /// Format of the HDR scene target.
    static constexpr rhi::Format kSceneFormat = rhi::Format::RGBA16Float;

    struct Settings {
        render::PostProcessSettings defaults;
        /// FXAA after tone mapping.
        bool antialiasing = true;
        bool temporal = false;
        bool ssaoGraph = false;
    };

    /// `outputFormat`: that of every target apply() writes to.
    Result<> create(rhi::IDevice& device, assets::AssetManager& assets, rhi::Format outputFormat,
                    rhi::BindGroupLayoutHandle frameLayout, Settings settings);
    void destroy(rhi::IDevice& device);
    [[nodiscard]] const Settings& settings() const { return settings_; }
    /// Changes the settings while running (console variables); targets the
    /// new ones need are made by the next sceneTarget().
    void setSettings(const Settings& settings) { settings_ = settings; }

    /// The HDR target to draw the scene into, (re)created at `extent`.
    [[nodiscard]] rhi::TextureHandle sceneTarget(rhi::IDevice& device, Extent2D extent,
                                                 rhi::TextureHandle depthTarget, bool wantBloom,
                                                 bool wantSsao, bool wantSsr = false,
                                                 bool wantDof = false, bool wantSharpen = false);
    /// Builds bloom, SSAO, and optional auto-exposure histogram from the scene/depth targets;
    /// once per frame after the scene pass.
    void prepare(rhi::IDevice& device, u64 frame, rhi::ICommandList& commands,
                 rhi::BindGroupHandle frameBindGroup,
                 const render::PostProcessSettings& active, f32 deltaSeconds);
    /// Tone maps and grades the scene target into `output`, which has the same extent.
    void resolve(rhi::ICommandList& commands, Extent2D extent, const render::PostProcessSettings& active,
                 const Mat4& projection, const Mat4& stableVP, Vec2 jitter, u64 frame);
    void apply(rhi::ICommandList& commands, rhi::TextureHandle output, Extent2D extent,
               const render::PostProcessSettings& active, const Mat4& projection) const;

private:
    static constexpr u32 kBloomLevels = 6;

    struct BloomLevel {
        rhi::TextureHandle texture;
        Extent2D extent;
        rhi::BindGroupHandle source;  ///< Samples this level.
    };

    [[nodiscard]] rhi::BindGroupHandle sampling(rhi::IDevice& device, rhi::TextureHandle texture,
                                                rhi::SamplerHandle sampler) const;
    void filter(rhi::ICommandList& commands, rhi::PipelineHandle pipeline, rhi::BindGroupHandle source,
                Extent2D sourceExtent, const BloomLevel& target, rhi::LoadOp load) const;
    void toneMap(rhi::ICommandList& commands, rhi::TextureHandle output, Extent2D extent,
                 const render::PostProcessSettings& active, const Mat4& projection) const;
    void releaseTargets(rhi::IDevice& device);

    void buildSsaoGraph(rhi::IDevice& device);
    rhi::BindGroupHandle blurInputs(rhi::IDevice& device, rhi::TextureHandle raw) const;
    void recordSsao(rhi::ICommandList& commands, rhi::TextureHandle target, rhi::BindGroupHandle blur = {}) const;

    // Depth and filtered output are imported. Raw occlusion belongs to
    // the graph pool and its descriptor must follow the resolved handle.
    struct SlotInputs {
        rhi::TextureHandle raw;
        rhi::BindGroupHandle group;
    };
    std::vector<SlotInputs> ssaoSlots_;
    render::RenderGraph ssaoGraph_;
    std::unique_ptr<render::RenderGraphResourcePool> ssaoPool_;
    rhi::BindGroupHandle ssaoFrame_;
    f32 ssaoRadius_ = 0.5f;

    Settings settings_;
    rhi::TextureHandle scene_;
    Extent2D sceneExtent_;
    rhi::TextureHandle boundDepth_;
    rhi::BindGroupHandle sceneSource_;  ///< Samples the scene (bloom input).
    std::vector<BloomLevel> bloom_;
    rhi::TextureHandle ssaoRaw_;
    rhi::TextureHandle ssaoBlurred_;
    Extent2D ssaoExtent_;
    rhi::TextureHandle ssrTarget_;
    Extent2D ssrExtent_;
    rhi::BindGroupHandle ssrInputs_;
    rhi::TextureHandle dofTarget_;
    Extent2D dofExtent_;
    rhi::BindGroupHandle dofInputs_;
    rhi::BindGroupHandle depthSource_;
    rhi::BindGroupHandle ssaoBlurInputs_;
    rhi::BindGroupLayoutHandle sourceLayout_;    ///< One sampled texture.
    rhi::BindGroupLayoutHandle ssaoBlurLayout_;  ///< Raw SSAO + depth.
    rhi::BindGroupLayoutHandle toneMapLayout_;   ///< Scene, bloom, SSAO, and auto-exposure buffer.
    rhi::BindGroupHandle toneMapInputs_;
    rhi::BindGroupLayoutHandle histogramBuildLayout_;  ///< HDR scene + histogram SSBO.
    rhi::BindGroupLayoutHandle histogramAdaptLayout_;  ///< Histogram SSBO + exposure SSBO.
    rhi::BufferHandle histogramBuffer_;
    rhi::BufferHandle exposureBuffer_;
    rhi::BindGroupHandle histogramBuildInputs_;
    rhi::BindGroupHandle histogramAdaptInputs_;
    rhi::PipelineHandle histogramBuildPipeline_;
    rhi::PipelineHandle histogramAdaptPipeline_;
    rhi::Format outputFormat_ = rhi::Format::Undefined;
    rhi::TextureHandle toneMapped_;  ///< FXAA input, in the output format.
    rhi::BindGroupHandle toneMappedSource_;
    struct History {
        rhi::TextureHandle image;
        rhi::BindGroupHandle source;
    };
    std::array<History, 2> history_{};
    rhi::BindGroupHandle currentDepth_;
    rhi::PipelineHandle temporalPipeline_;
    Mat4 previousVP_{1.0f};
    u64 lastFrame_ = 0;
    bool validHistory_ = false;
    u32 latest_ = 0;
    rhi::PipelineHandle fxaaPipeline_;
    rhi::PipelineHandle ssaoPipeline_;
    rhi::PipelineHandle ssaoBlurPipeline_;
    rhi::PipelineHandle ssrPipeline_;
    rhi::PipelineHandle dofPipeline_;
    rhi::SamplerHandle sampler_;       ///< Bilinear, clamped.
    rhi::SamplerHandle depthSampler_;  ///< Nearest, clamped.
    rhi::PipelineHandle downPipeline_;
    rhi::PipelineHandle upPipeline_;
    rhi::PipelineHandle toneMapPipeline_;
};

}  // namespace phi::forward
