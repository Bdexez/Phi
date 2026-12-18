#pragma once

#include <phi/core/JobSystem.hpp>
#include <phi/render/Frustum.hpp>
#include <phi/render/Renderer.hpp>

#include <unordered_map>
#include <vector>

namespace phi::forward {

class ForwardRenderer;
struct GpuMesh;
struct GpuMaterial;

/// Built-in feature drawing every entity with a MeshRenderer and a
/// WorldTransform using physically-based Cook-Torrance GGX shading.
///
/// Visible meshes are gathered and culled against the view frustum (in parallel
/// on the job system for large scenes). Opaque and alpha-masked ones are drawn
/// first, grouped by cull mode, material, and mesh so each is bound once;
/// transparent ones follow, blended back to front. Per-object data goes to a
/// storage buffer, and each run sharing material and mesh is one instanced draw.
class MeshFeature final : public render::IRenderFeature {
public:
    explicit MeshFeature(const ForwardRenderer& renderer) : renderer_(&renderer) {}

    [[nodiscard]] std::string_view name() const override { return "forward.meshes"; }
    [[nodiscard]] i32 order() const override { return 0; }

    Result<> onAttach(const render::RenderSetupContext& context) override;
    void onDetach(rhi::IDevice& device) override;
    void render(const render::RenderFrameContext& context) override;
    /// Opaque and alpha-masked meshes cast shadows; transparent ones do not.
    void renderShadows(const render::RenderFrameContext& context) override;

private:
    /// One per instance, in the object storage buffer (set 2). Mirrors
    /// ObjectData in mesh.vert / shadow.vert / shadow_masked.vert (std430).
    struct ObjectData {
        Mat4 model;
        Vec4 baseColor;    // rgba
        Vec4 pbrParams;    // x: metallic, y: roughness, z: normalStrength, w: specular
        Vec4 emissiveAo;   // rgb: emissive, w: occlusionStrength
        Vec4 alphaParams;  // x: alphaCutoff (< 0 when not alpha-masked)
    };
    /// Opaque (or alpha-masked) instances sharing cull mode, material, and mesh.
    struct OpaqueBucket {
        u64 key = 0;
        rhi::BindGroupHandle material;
        const GpuMesh* mesh = nullptr;
        Vec4 baseColor{1.0f};
        Vec4 pbrParams{0.0f};
        Vec4 emissiveAo{0.0f};
        Vec4 alphaParams{-1.0f, 0.0f, 0.0f, 0.0f};
        bool doubleSided = false;
        bool skinned = false;
        u32 instanceOffset = 0;
        std::vector<const Mat4*> models;
        std::vector<const render::SkinnedMesh*> skins;  ///< Populated only when skinned is true.
    };
    struct OpaqueRef {
        u64 key = 0;
        const GpuMesh* mesh = nullptr;
        const GpuMaterial* material = nullptr;
        const Mat4* model = nullptr;
        const render::SkinnedMesh* skin = nullptr;
    };
    struct TransparentItem {
        u64 key = 0;
        rhi::BindGroupHandle material;
        const GpuMesh* mesh = nullptr;
        const GpuMaterial* gpuMaterial = nullptr;
        const Mat4* model = nullptr;
        const render::SkinnedMesh* skin = nullptr;
        bool doubleSided = false;
        bool skinned = false;
    };
    struct CullChunk {
        std::vector<OpaqueRef> opaque;
        std::vector<TransparentItem> transparent;
    };
    struct SkinSpan {
        u32 offset = 0;
        u32 count = 0;
    };
    /// Shadow-casting instances sharing cull mode and mesh (or material+mesh
    /// when alpha-masked), stored SoA so per-cascade frustum culling scans only
    /// 16-byte bounding spheres.
    struct ShadowMeshBucket {
        u64 key = 0;
        const GpuMesh* mesh = nullptr;
        rhi::BindGroupHandle material;  ///< Only set when alphaMasked is true.
        f32 baseAlpha = 1.0f;
        f32 alphaCutoff = -1.0f;
        f32 windStrength = 0.0f;
        bool doubleSided = false;
        bool alphaMasked = false;
        bool skinned = false;
        std::vector<render::BoundingSphere> bounds;
        std::vector<const Mat4*> models;
        std::vector<SkinSpan> skinSpans;  ///< Populated only when skinned is true.
    };
    struct ShadowCandidate {
        u64 key = 0;
        const GpuMesh* mesh = nullptr;
        const GpuMaterial* material = nullptr;
        const Mat4* model = nullptr;
        const render::SkinnedMesh* skin = nullptr;
        render::BoundingSphere bounds;
    };
    struct ShadowBatch {
        const GpuMesh* mesh = nullptr;
        rhi::BindGroupHandle material;
        bool doubleSided = false;
        bool alphaMasked = false;
        bool skinned = false;
        u32 firstInstance = 0;
        u32 instanceCount = 0;
    };
    /// Per frame in flight, so the CPU never rewrites what the GPU reads.
    struct ObjectBuffer {
        rhi::BufferHandle buffer;
        rhi::BufferHandle boneBuffer;
        rhi::BindGroupHandle bindGroup;
        usize capacity = 0;      ///< In objects.
        usize boneCapacity = 0;  ///< In bone matrices.
    };

    void ensureObjectCapacity(rhi::IDevice& device, ObjectBuffer& slot, usize objectCount,
                              usize boneCount);

    struct CachedBatch {
        Mat4 parent{1.0f};
        std::vector<Mat4> transforms;
        std::vector<render::BoundingSphere> bounds;
        render::MeshHandle mesh{};
        render::MeshHandle distant{};
        render::BoundingSphere enclosing{};
        Vec4 base{}, pbr{}, emissive{}, alpha{};
        usize offset = 0;
    };
    struct ResidentSlot {
        std::vector<CachedBatch> batches;
        usize cursor = 0;
        u64 frame = ~u64{0};
    };
    std::vector<ObjectBuffer> residentBuffers_;
    std::vector<ResidentSlot> residents_;
    std::vector<u32> visible_;
    std::vector<u32> farVisible_;
    void drawResidents(const render::RenderFrameContext& context, bool shadow);
    const ForwardRenderer* renderer_;
    JobSystem* jobs_ = nullptr;
    rhi::PipelineHandle depthPipeline_;
    rhi::PipelineHandle opaquePipeline_;
    rhi::PipelineHandle opaqueDoubleSidedPipeline_;
    rhi::PipelineHandle transparentPipeline_;
    rhi::PipelineHandle transparentDoubleSidedPipeline_;
    rhi::PipelineHandle skinnedOpaquePipeline_;
    rhi::PipelineHandle skinnedOpaqueDoubleSidedPipeline_;
    rhi::PipelineHandle skinnedTransparentPipeline_;
    rhi::PipelineHandle skinnedTransparentDoubleSidedPipeline_;
    rhi::PipelineHandle shadowPipeline_;
    rhi::PipelineHandle shadowDoubleSidedPipeline_;
    rhi::PipelineHandle shadowMaskedPipeline_;
    rhi::PipelineHandle skinnedShadowPipeline_;
    rhi::PipelineHandle skinnedShadowDoubleSidedPipeline_;
    rhi::BindGroupLayoutHandle objectLayout_;
    std::vector<ObjectBuffer> objectBuffers_;
    std::vector<ObjectBuffer> shadowObjectBuffers_;  ///< The shadow pass's own.

    // Reused across frames to avoid per-frame allocations.
    std::vector<CullChunk> cullChunks_;
    std::vector<OpaqueBucket> opaqueBuckets_;
    std::unordered_map<u64, u32> opaqueBucketLookup_;
    std::vector<u32> opaqueBucketOrder_;
    std::vector<TransparentItem> transparent_;
    std::vector<Mat4> instancedWorlds_;
    std::vector<Mat4> instancedShadowWorlds_;

    std::vector<ShadowCandidate> shadowGather_;
    std::vector<ShadowMeshBucket> shadowBuckets_;
    std::unordered_map<u64, u32> shadowBucketLookup_;
    std::vector<u32> shadowBucketOrder_;
    std::vector<ShadowBatch> shadowBatches_;

    std::vector<ObjectData> objects_;
    std::vector<Mat4> bones_;
    std::vector<Mat4> shadowBones_;
    usize shadowObjectsUsed_ = 0;  ///< This frame's, across shadow cascades.
    bool shadowBonesUploaded_ = false;
};

}  // namespace phi::forward
