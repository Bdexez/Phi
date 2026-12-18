#pragma once

// Golden-hour lighting rig (15°-20° low warm sun + SkyLight IBL + HeightFog)
// and custom render features:
//   - TerrainFeature          (order   +5): Splatmapped multi-layer tiled PBR terrain
//   - SanctuarySkyFeature     (order  +40): Early-Z Rayleigh/Mie sky + golden-lit clouds
//   - WaterFeature            (order  +50): Animated stream & rain puddles
//   - SunbeamFeature          (order  +80): Volumetric golden light shafts

#include "Meshes.hpp"
#include "Terrain.hpp"
#include "Textures.hpp"

#include <phi/render/Components.hpp>
#include <phi/render/Renderer.hpp>

#include <array>

namespace sanctuary {

using phi::f32;
using phi::i32;
using phi::u32;
using phi::Vec3;
using phi::Vec4;

struct SkyConstants {
    Vec4 sunDirection{0.0f};  ///< xyz: toward sun, w: cloud coverage
    Vec4 sunRadiance{0.0f};   ///< rgb: sun radiance, w: elapsed time
    Vec4 warmGlow{0.0f};      ///< rgb: horizon golden haze, w: cloud drift speed
};

struct WaterConstants {
    Vec4 params{0.042f, 1.0f, 1.15f, 0.85f};  ///< rippleStrength, flowSpeed, clarity, rainDripIntensity
};

struct SunbeamConstants {
    Vec4 colorIntensity{1.0f, 0.72f, 0.30f, 0.24f};
};

struct AtmosphereRig {
    phi::render::DirectionalLight sun;
    phi::render::SkyLight skyLight;
    phi::render::ExponentialHeightFog fog;
    SkyConstants sky;
    Vec3 toSun{0.0f};
};

/// Computes physically-grounded Golden Hour lighting at `elevationDeg` (default 17.5°).
[[nodiscard]] AtmosphereRig goldenHourAtmosphere(f32 elevationDeg, f32 elapsedSeconds);

struct TerrainConstants {
    Vec4 tiling{0.45f, 0.13f, 1.30f, 0.08f};  ///< closeTileScale, farTileScale, normalStrength, wetRoughness
};

struct TerrainRenderData {
    phi::assets::MeshData mesh;
    Clearing::SplatMaps splatMaps;
    std::array<TerrainDetailLayer, 4> layers;
};

class TerrainFeature final : public phi::render::IRenderFeature {
public:
    explicit TerrainFeature(TerrainRenderData data) : data_(std::move(data)) {}

    TerrainConstants constants;

    [[nodiscard]] std::string_view name() const override { return "sanctuary.terrain"; }
    [[nodiscard]] i32 order() const override { return 5; }

    phi::Result<> onAttach(const phi::render::RenderSetupContext& context) override;
    void onDetach(phi::rhi::IDevice& device) override;
    void render(const phi::render::RenderFrameContext& context) override;

private:
    TerrainRenderData data_;
    phi::rhi::BindGroupLayoutHandle textureLayout_;
    phi::rhi::BindGroupHandle textureGroup_;
    phi::rhi::SamplerHandle clampSampler_;
    phi::rhi::SamplerHandle tileSampler_;
    std::array<phi::rhi::TextureHandle, 10> textures_{};
    phi::rhi::PipelineHandle pipeline_;
    phi::rhi::BufferHandle vertexBuffer_;
    phi::rhi::BufferHandle indexBuffer_;
    u32 indexCount_ = 0;
};

class SanctuarySkyFeature final : public phi::render::IRenderFeature {
public:
    SkyConstants constants;
    [[nodiscard]] bool providesEnvironment() const override { return true; }
    void bakeEnvironment(const phi::render::RenderFrameContext&, phi::rhi::TextureHandle) override;

    [[nodiscard]] std::string_view name() const override { return "sanctuary.sky"; }
    [[nodiscard]] i32 order() const override { return 40; }

    phi::Result<> onAttach(const phi::render::RenderSetupContext& context) override;
    void onDetach(phi::rhi::IDevice& device) override;
    void render(const phi::render::RenderFrameContext& context) override;

private:
    phi::rhi::PipelineHandle pipeline_, capture_, convolution_;
    phi::rhi::TextureHandle cube_;
    phi::rhi::SamplerHandle sampler_;
    phi::rhi::BindGroupHandle source_;
    phi::rhi::BindGroupLayoutHandle layout_;
    Vec4 bakedSun_{0.0f};
    Vec4 bakedRadiance_{0.0f};
};

class WaterFeature final : public phi::render::IRenderFeature {
public:
    explicit WaterFeature(WaterMeshData mesh) : mesh_(std::move(mesh)) {}

    WaterConstants constants;
    [[nodiscard]] bool needsSceneInputs() const override { return snapshotPipeline_.valid(); }
    void sampleScene(const phi::render::RenderFrameContext&, phi::rhi::TextureHandle, phi::rhi::TextureHandle) override;

    [[nodiscard]] std::string_view name() const override { return "sanctuary.water"; }
    [[nodiscard]] i32 order() const override { return 50; }

    phi::Result<> onAttach(const phi::render::RenderSetupContext& context) override;
    void onDetach(phi::rhi::IDevice& device) override;
    void render(const phi::render::RenderFrameContext& context) override;

private:
    phi::rhi::TextureHandle snapshot_, color_, depth_;
    phi::rhi::BindGroupLayoutHandle inputLayout_, waterLayout_;
    phi::rhi::BindGroupHandle inputGroup_, waterGroup_;
    phi::rhi::SamplerHandle linear_, nearest_;
    phi::rhi::PipelineHandle snapshotPipeline_;
    WaterMeshData mesh_;
    phi::rhi::PipelineHandle pipeline_;
    phi::rhi::BufferHandle vertexBuffer_;
    phi::rhi::BufferHandle indexBuffer_;
    u32 indexCount_ = 0;
};

class SunbeamFeature final : public phi::render::IRenderFeature {
public:
    explicit SunbeamFeature(SunbeamMeshData mesh) : mesh_(std::move(mesh)) {}

    SunbeamConstants constants;
    bool enabled = true;

    [[nodiscard]] std::string_view name() const override { return "sanctuary.sunbeams"; }
    [[nodiscard]] i32 order() const override { return 80; }

    phi::Result<> onAttach(const phi::render::RenderSetupContext& context) override;
    void onDetach(phi::rhi::IDevice& device) override;
    void render(const phi::render::RenderFrameContext& context) override;

private:
    SunbeamMeshData mesh_;
    phi::rhi::PipelineHandle pipeline_;
    phi::rhi::BufferHandle vertexBuffer_;
    phi::rhi::BufferHandle indexBuffer_;
    u32 indexCount_ = 0;
};

}  // namespace sanctuary
