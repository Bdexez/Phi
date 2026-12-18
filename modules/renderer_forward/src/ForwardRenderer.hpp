#pragma once

#include "Overlay.hpp"
#include "PostProcess.hpp"

#include <phi/core/Console.hpp>
#include <phi/core/Engine.hpp>
#include <phi/core/Handle.hpp>
#include <phi/platform/Window.hpp>
#include <phi/render/Frustum.hpp>
#include <phi/render/Renderer.hpp>
#include <phi/rhi/Device.hpp>

#include <array>
#include <filesystem>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace phi::forward {

struct GpuSkinnedVertex {
    assets::Vertex base;
    std::array<u32, 4> joints{0, 0, 0, 0};
    Vec4 weights{0.0f, 0.0f, 0.0f, 0.0f};
};

struct GpuMesh {
    rhi::BufferHandle vertexBuffer;
    rhi::BufferHandle indexBuffer;
    u32 indexCount = 0;
    render::BoundingSphere bounds;  ///< In mesh space, for culling.
    bool skinned = false;
};

struct GpuMaterial {
    render::MaterialDesc desc;
    /// Set 1: albedo (0), normal (1), metallicRoughness (2), occlusion (3), emissive (4).
    rhi::BindGroupHandle bindGroup;
};

/// Single-pass forward renderer written purely against the RHI: it runs
/// unchanged on any backend module, with or without a window.
///
/// Frame: a depth-only shadow pass for the sun, then one color + depth pass
/// in which every render feature draws, in order, into an HDR (16-bit float)
/// target, and finally a full-screen pass that applies exposure and tone
/// mapping into the output. The renderer owns the frame constants and shadow
/// map (set 0) and the mesh, texture and material resources; what gets
/// drawn is decided by features.
///
/// Configuration:
///   renderer.hdr                HDR target and post pass (default true); when
///                               off, features draw straight into the output
///   renderer.exposure           scales the scene's light (default 1)
///   renderer.tonemap            "aces" (default) or "none" (clamp)
///   renderer.bloom              glow around bright light (default true)
///   renderer.bloom_intensity    share of the glow in the image (default 0.04)
///   renderer.antialiasing       "fxaa" (default) or "none"
///   renderer.shadows            directional shadows (default true)
///   renderer.shadow_map_size    texels per side of each of the 4 cascades
///                               (default 1024; the atlas is twice that)
///   renderer.shadow_distance    shadows are drawn up to this distance from
///                               the camera (default 100)
///   renderer.ssao, ssr, dof, auto_exposure, vignette, saturation, contrast,
///   chromatic_aberration, ssao_intensity, ssao_radius, ssr_intensity,
///   ssr_max_distance, dof_focus_distance, dof_focus_range, dof_max_blur
///                               startup values of the matching r.* CVars
///
/// Every setting above but hdr, shadow_map_size and anisotropy is also a
/// console variable (r.exposure, r.tonemap, r.bloom, r.ssao, r.fxaa,
/// r.shadows...; "help r." lists them), applied from the next frame.
class ForwardRenderer final : public render::IRenderer {
public:
    ForwardRenderer(Engine& engine, rhi::IDevice& device);
    ~ForwardRenderer() override;

    Result<> initialize();
    void shutdown();
    void renderFrame(const FrameTime& time);

    // --- render::IRenderer -----------------------------------------------------
    [[nodiscard]] render::MeshHandle createMesh(const assets::MeshData& mesh) override;
    void destroyMesh(render::MeshHandle mesh) override;
    [[nodiscard]] std::optional<render::BoundingSphere> meshBounds(
        render::MeshHandle mesh) const override {
        const GpuMesh* found = meshes_.get(mesh);
        return found != nullptr ? std::optional(found->bounds) : std::nullopt;
    }
    [[nodiscard]] render::TextureHandle createTexture(
        const assets::ImageData& image,
        render::TextureColorSpace colorSpace = render::TextureColorSpace::Srgb) override;
    void destroyTexture(render::TextureHandle texture) override;
    [[nodiscard]] render::MaterialHandle createMaterial(const render::MaterialDesc& desc) override;
    void destroyMaterial(render::MaterialHandle material) override;
    Result<> addFeature(std::unique_ptr<render::IRenderFeature> feature) override;
    Result<> reloadShaders() override;
    bool removeFeature(std::string_view name) override;
    void setClearColor(const Vec4& color) override { clearColor_ = color; }
    [[nodiscard]] Extent2D renderExtent() const override { return extent_; }
    void requestScreenshot(const std::filesystem::path& path) override { screenshotPath_ = path; }

    [[nodiscard]] bool prepass() const { return prepass_; }
    [[nodiscard]] Vec3 eye() const { return eye_; }

    // --- Used by the built-in mesh feature ----------------------------------------
    [[nodiscard]] const GpuMesh* mesh(render::MeshHandle handle) const {
        return meshes_.get(handle);
    }
    /// Falls back to the default (white) material for invalid handles.
    [[nodiscard]] const GpuMaterial& materialOrDefault(render::MaterialHandle handle) const;
    [[nodiscard]] rhi::BindGroupLayoutHandle materialLayout() const { return materialLayout_; }

private:
    bool prepass_ = false;
    Vec3 eye_{0.0f};
    [[nodiscard]] Extent2D targetExtent() const;
    void ensureDepthTarget(Extent2D extent);
    void ensureCaptureTarget(Extent2D extent);
    void updateFrameUniforms(const ecs::World* activeWorld, const render::CameraData& camera,
                             const render::Camera& lens, Extent2D extent, const FrameTime& time);
    void cullClusteredLights(rhi::ICommandList& commands);
    void simulateGpuParticles(rhi::ICommandList& commands, ecs::World* activeWorld,
                              const FrameTime& time);
    [[nodiscard]] static render::DirectionalLight findSun(const ecs::World* activeWorld);
    /// Fits the sun's shadow volume around the camera's nearby view.
    void updateShadowView(const render::CameraData& camera);
    void renderShadowPass(rhi::ICommandList& commands, ecs::World* activeWorld, const FrameTime& time);
    /// Features draw the scene into `target` (the HDR target, or the output
    /// without HDR).
    void renderScene(rhi::ICommandList& commands, rhi::TextureHandle target, Extent2D extent,
                     ecs::World* activeWorld, const render::CameraData& camera, const FrameTime& time);
    void renderDecals(rhi::ICommandList& commands, rhi::TextureHandle target, Extent2D extent,
                      ecs::World* activeWorld);
    void renderGpuParticles(rhi::ICommandList& commands, rhi::TextureHandle target, Extent2D extent,
                            ecs::World* activeWorld);
    void saveCapture(const std::filesystem::path& path);
    [[nodiscard]] rhi::BindGroupHandle createMaterialBindGroup(const render::MaterialDesc& desc);
    [[nodiscard]] render::RenderSetupContext setupContext();
    /// r.* console variables (ConsoleVariables.cpp), when a Console service
    /// exists: registered at the end of initialize(), removed by shutdown().
    void registerConsoleVariables();
    void unregisterConsoleVariables();
    void applyConsoleVariables();

    Engine& engine_;
    rhi::IDevice& device_;
    Console* console_ = nullptr;
    std::vector<std::string> cvarNames_;
    platform::IWindow* window_ = nullptr;  ///< Null when no window system is loaded.

    // Output
    rhi::SwapchainHandle swapchain_;  ///< Invalid when rendering offscreen.
    rhi::TextureHandle depthTarget_;
    rhi::TextureHandle captureTarget_;  ///< Offscreen color target (headless, screenshots).
    Extent2D depthExtent_;
    Extent2D captureExtent_;
    Extent2D extent_;
    Extent2D fallbackExtent_{1280, 720};
    rhi::Format colorFormat_ = rhi::Format::RGBA8Srgb;  ///< Of the output.
    rhi::Format depthFormat_ = rhi::Format::D32Float;
    Vec4 clearColor_{0.02f, 0.02f, 0.03f, 1.0f};
    std::filesystem::path screenshotPath_;

    // Post-processing
    PostProcess postProcess_;
    Overlay overlay_;
    bool hdr_ = true;

    // Shadows. The map always exists (1x1 when shadows are off) because the
    // frame bind groups reference it.
    rhi::TextureHandle shadowMap_;
    rhi::SamplerHandle shadowSampler_;
    rhi::Format shadowFormat_ = rhi::Format::D32Float;
    u32 shadowMapSize_ = 1024;  ///< Per cascade; the atlas is 2 x 2 cascades.
    f32 shadowDistance_ = 100.0f;
    f32 screenEffects_ = 0;
    rhi::TextureHandle environment_;
    rhi::SamplerHandle environmentSampler_;
    bool environmentReady_ = false;
    bool useEnvironment_ = false;
    bool cacheFar_ = false;
    bool retainFar_ = false;
    u32 shadowTick_ = 0;
    const ecs::World* shadowWorld_ = nullptr;
    Vec3 cachedSun_{0.0f};
    Vec3 cachedEye_{0.0f};
    Mat4 cachedView_{1.0f};
    Mat4 cachedProjection_{1.0f};
    f32 cachedRange_ = 0;
    bool shadowsEnabled_ = true;
    render::DirectionalLight sun_;    ///< This frame's.
    std::array<render::CameraData, render::FrameUniforms::kShadowCascades> cascades_{};  ///< This frame's.
    std::vector<f32> cascadeSplits_;
    bool shadowsThisFrame_ = false;

    // Frame constants: one buffer + bind group per frame in flight, so the CPU
    // never rewrites data the GPU is still reading.
    rhi::BindGroupLayoutHandle frameLayout_;
    std::vector<rhi::BufferHandle> frameBuffers_;
    std::vector<rhi::BindGroupHandle> frameBindGroups_;

    // Forward+ 3D froxel clustered point light culling (16 x 9 x 24 clusters, up to 1024 lights).
    struct ClusterCullUniforms {
        Mat4 view{1.0f};
        Mat4 inverseProjection{1.0f};
        Vec4 params{0.1f, 500.0f, 0.0f, 0.0f};  // x: zNear, y: zFar, z: lightCount
    };
    rhi::BindGroupLayoutHandle clusterCullLayout_;
    rhi::PipelineHandle clusterCullPipeline_;
    std::vector<rhi::BufferHandle> clusteredLightBuffers_;
    std::vector<rhi::BufferHandle> clusterCountBuffers_;
    std::vector<rhi::BufferHandle> clusterIndexBuffers_;
    std::vector<rhi::BufferHandle> clusterCullUniformBuffers_;
    std::vector<rhi::BindGroupHandle> clusterCullBindGroups_;
    std::vector<render::ClusteredPointLight> clusteredLights_;  ///< Reused across frames.
    u32 clusteredLightCount_ = 0;

    // Projected decals (UE5 UDecalComponent pass after scene depth).
    struct GpuDecalData {
        Mat4 model{1.0f};
        Mat4 inverseModel{1.0f};
        Vec4 color{1.0f};
        Vec4 params{0.1f, 0.0f, 0.0f, 0.0f};
    };
    struct DecalSlot {
        rhi::BufferHandle buffer;
        rhi::BindGroupHandle bindGroup;
        rhi::TextureHandle boundDepth;
        usize capacity = 0;
    };
    rhi::BindGroupLayoutHandle decalPassLayout_;     ///< Set 1: Decals SSBO + depthMap.
    rhi::BindGroupLayoutHandle decalTextureLayout_;  ///< Set 2: decalTexture.
    rhi::SamplerHandle decalDepthSampler_;
    rhi::PipelineHandle decalPipeline_;
    render::MeshHandle decalCubeMesh_;
    std::vector<DecalSlot> decalSlots_;
    std::unordered_map<u64, rhi::BindGroupHandle> decalTextureGroups_;
    std::vector<GpuDecalData> decalUpload_;

    // GPU compute particles (UE5 Niagara GPU Sim foundation).
    struct GpuParticleSimUniforms {
        Vec4 originDt{0.0f};
        Vec4 spawnExtentsTime{0.0f};
        Vec4 initVelSpread{0.0f};
        Vec4 gravityDrag{0.0f};
        Vec4 lifeTurbCount{0.0f};
        Vec4 startColor{1.0f};
        Vec4 endColor{0.0f};
        Vec4 sizeParams{0.15f, 0.02f, 0.0f, 0.0f};
    };
    struct GpuParticleState {
        rhi::BufferHandle particleBuffer;
        struct Slot {
            rhi::BufferHandle paramsBuffer;
            rhi::BindGroupHandle bindGroup;
        };
        std::vector<Slot> slots;
        u32 capacity = 0;
        u32 activeCount = 0;
        bool additive = true;
    };
    rhi::BindGroupLayoutHandle gpuParticleLayout_;
    rhi::PipelineHandle gpuParticleComputePipeline_;
    rhi::PipelineHandle gpuParticleBlendedPipeline_;
    rhi::PipelineHandle gpuParticleAdditivePipeline_;
    std::unordered_map<u64, GpuParticleState> gpuParticleStates_;

    // Scene resources
    rhi::BindGroupLayoutHandle materialLayout_;
    rhi::SamplerHandle defaultSampler_;
    render::TextureHandle whiteTexture_;
    render::TextureHandle flatNormalTexture_;  ///< For materials without a normal map.
    render::MaterialHandle defaultMaterial_;
    HandlePool<GpuMesh, render::MeshTag> meshes_;
    HandlePool<rhi::TextureHandle, render::TextureTag> textures_;
    HandlePool<GpuMaterial, render::MaterialTag> materials_;

    std::vector<std::unique_ptr<render::IRenderFeature>> features_;
    bool initialized_ = false;

    struct PointLightCandidate {
        Vec3 position;
        const render::PointLight* light;
        f32 distance;  ///< From the camera, minus the light's range.
    };
    std::vector<PointLightCandidate> pointLights_;  ///< Reused across frames.
    struct SpotLightCandidate {
        Vec3 position;
        Vec3 direction;
        const render::SpotLight* light;
        f32 distance;  ///< From the camera, minus the light's range.
    };
    std::vector<SpotLightCandidate> spotLights_;  ///< Reused across frames.
    std::vector<render::CameraData> spotShadowViews_;  ///< This frame's, at most kShadowedSpots.
};

}  // namespace phi::forward
