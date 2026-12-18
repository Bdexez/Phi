#pragma once

#include <phi/core/Handle.hpp>
#include <phi/core/Math.hpp>
#include <phi/ecs/Entity.hpp>

#include <vector>

namespace phi::render {

// Handles to resources owned by the renderer service.
using MeshHandle = Handle<struct MeshTag>;
using TextureHandle = Handle<struct TextureTag>;
using MaterialHandle = Handle<struct MaterialTag>;

// --- ECS components understood by renderers -----------------------------------
// They are plain data: any renderer module can interpret them, and gameplay
// code never depends on a particular renderer.

/// Perspective camera. The view is taken from the entity's WorldTransform
/// (looking down -Z). Among cameras flagged `primary`, the first one created
/// is used (strictly: the one in the lowest entity slot).
struct Camera {
    f32 verticalFov = glm::radians(60.0f);
    f32 nearPlane = 0.1f;
    f32 farPlane = 500.0f;
    bool primary = true;
};

/// Draws a mesh with a material at the entity's WorldTransform.
struct MeshRenderer {
    MeshHandle mesh;
    MaterialHandle material;
    bool visible = true;
};

/// GPU-instanced static mesh batch (UE5 UInstancedStaticMeshComponent / Foliage).
/// Renders all `instances` transforms of `mesh`/`material` in a single GPU instanced
/// draw call with per-instance frustum culling and optional shadow casting.
struct InstancedMesh {
    MeshHandle mesh;
    MaterialHandle material;
    std::vector<Mat4> instances;
    bool visible = true;
    bool castShadows = true;
    /// Cache unskinned opaque/cutout instances. Edits are detected on slot reuse.
    bool resident = false;
    MeshHandle distantMesh{};
    f32 lodDistance = 0.0f;
};

/// UE5-style projected box decal (UDecalComponent). Projects `texture` (or
/// solid white when invalid) onto scene geometry inside the entity's oriented
/// unit box [-0.5, +0.5]^3 scaled by its Transform, using depth-buffer
/// world-position reconstruction. Local XZ is the UV plane; local Y is depth.
struct Decal {
    TextureHandle texture;
    Vec4 color{1.0f};
    f32 opacity = 1.0f;
    f32 fade = 0.1f;
    i32 sortOrder = 0;
    bool visible = true;
};

/// Skeletal skinning state attached alongside MeshRenderer on a skinned entity
/// (UE5 USkeletalMeshComponent skinning palette).
struct SkinnedMesh {
    /// Joint index -> ECS joint entity driving that bone's WorldTransform.
    std::vector<ecs::Entity> joints;
    /// Mesh-to-joint-bind inverse bind matrices (one per joint).
    std::vector<Mat4> inverseBindMatrices;
    /// Skinning matrix palette uploaded to the GPU each frame:
    ///   inverse(meshWorld) * jointWorld[j] * inverseBindMatrices[j].
    /// Updated automatically by updateSkinnedMeshes(world) when `joints` is
    /// non-empty, or populated directly for procedural skeletons.
    std::vector<Mat4> boneMatrices;
};

/// One detail level inside a LodGroup (UE5 StaticMesh LOD screen size).
struct LodLevel {
    MeshHandle mesh;
    /// Minimum projected screen height fraction in [0, 1+] to select this level.
    f32 minScreenSize = 0.0f;
};

/// Multi-LOD mesh list attached alongside MeshRenderer. Levels are ordered
/// finest-to-coarsest (descending `minScreenSize`). When present, the renderer
/// selects the finest valid level whose `minScreenSize <= screenSize * lodBias`,
/// falling back to the coarsest valid level at great distance.
struct LodGroup {
    std::vector<LodLevel> levels;
    /// Multiplies computed screen size (> 1 prefers higher detail, < 1 lower).
    f32 lodBias = 1.0f;
    /// Optional explicit LOD index used for shadow passes (-1 uses MeshRenderer::mesh).
    i32 shadowLod = -1;
};

/// Omnidirectional light at the entity's WorldTransform position. It fades
/// with the inverse square of the distance and reaches zero at `range`.
struct PointLight {
    Vec3 color{1.0f};
    f32 intensity = 1.0f;
    f32 range = 10.0f;
};

/// Cone of light from the entity's WorldTransform position, shining down
/// its local -Z axis (like a camera). Full strength inside `innerAngle` of
/// the axis, fading to nothing at `outerAngle` (half-angles, radians); it
/// fades with distance like a PointLight.
struct SpotLight {
    Vec3 color{1.0f};
    f32 intensity = 1.0f;
    f32 range = 15.0f;
    f32 innerAngle = glm::radians(20.0f);
    f32 outerAngle = glm::radians(30.0f);
    /// Opaque meshes block it, from up to FrameUniforms::kShadowedSpots
    /// spot lights (the closest): each costs one more pass over the casters.
    bool castShadows = false;
};

/// Sun-like light. `direction` is the direction the light travels in.
struct DirectionalLight {
    Vec3 direction{-0.4f, -1.0f, -0.3f};
    Vec3 color{1.0f};
    f32 intensity = 1.0f;
    Vec3 ambient{0.08f};
    /// Opaque meshes near the camera block this light (when the renderer
    /// has shadows enabled).
    bool castShadows = true;
};

/// Environment sky light providing hemisphere diffuse irradiance and
/// physically-based glossy sky/ground reflections (UE5 SkyLight IBL).
/// When present in the active scene, it replaces DirectionalLight::ambient.
struct SkyLight {
    Vec3 zenithColor{0.18f, 0.36f, 0.72f};
    Vec3 horizonColor{0.62f, 0.74f, 0.88f};
    Vec3 groundColor{0.12f, 0.10f, 0.08f};
    /// Scales diffuse hemisphere irradiance (0 disables sky diffuse).
    f32 intensity = 1.0f;
    /// Scales glossy environment specular reflections (0 disables IBL specular).
    f32 reflectionIntensity = 1.0f;
};

/// Exponential height-based atmospheric fog (UE5 ExponentialHeightFog).
/// Fog density decays exponentially with world altitude above `fogHeight`,
/// with optional directional sun inscattering.
struct ExponentialHeightFog {
    Vec3 inscatteringColor{0.58f, 0.68f, 0.82f};
    /// Base fog density at `fogHeight` (0 disables fog).
    f32 density = 0.015f;
    /// Exponential height falloff rate (higher hugs low altitudes more tightly).
    f32 heightFalloff = 0.2f;
    /// World-space Y height where `density` is evaluated.
    f32 fogHeight = 0.0f;
    /// Distance from the camera before fog begins accumulating.
    f32 startDistance = 0.0f;
    /// Maximum fog opacity in [0, 1].
    f32 maxOpacity = 1.0f;
    /// Warm/colored inscattering glow toward the sun's direction.
    Vec3 directionalInscatteringColor{1.0f, 0.9f, 0.7f};
    f32 directionalInscatteringExponent = 4.0f;
    f32 directionalInscatteringIntensity = 0.25f;
};

/// Filmic tone mapping operators supported by the post-process pipeline.
enum class ToneMapper : u8 {
    None = 0,      ///< Linear clamp to [0, 1].
    Aces = 1,      ///< ACES filmic curve (Narkowicz fit).
    AgX = 2,       ///< AgX filmic curve with natural highlight desaturation.
    Reinhard = 3,  ///< Simple Reinhard roll-off x / (1 + x).
};

/// Post-processing and color grading parameters (UE5 FPostProcessSettings).
struct PostProcessSettings {
    f32 exposure = 1.0f;
    f32 bloomIntensity = 0.04f;
    ToneMapper toneMapper = ToneMapper::Aces;
    /// Radial darkening near screen corners in [0, 1] (0 = off).
    f32 vignette = 0.0f;
    /// Radial RGB fringe offset near edges (0 = off).
    f32 chromaticAberration = 0.0f;
    /// Color saturation multiplier (1 = neutral, 0 = grayscale).
    f32 saturation = 1.0f;
    /// Contrast around 0.18 mid-gray (1 = neutral).
    f32 contrast = 1.0f;
    /// White balance temperature shift in [-1, 1] (-1 cool, +1 warm).
    f32 temperature = 0.0f;
    /// White balance green-magenta tint shift in [-1, 1].
    f32 tint = 0.0f;
    /// Multiplicative color filter / tint (white = neutral).
    Vec3 colorFilter{1.0f};
    /// Screen-space ambient occlusion strength in [0, 1] (0 = disabled).
    f32 ssaoIntensity = 0.0f;
    /// Screen-space ambient occlusion sampling radius in world meters.
    f32 ssaoRadius = 0.5f;
    /// Compute-shader luminance histogram eye adaptation (UE5 Auto Exposure).
    bool autoExposure = false;
    /// Minimum linear exposure multiplier when autoExposure is enabled.
    f32 minExposure = 0.25f;
    /// Maximum linear exposure multiplier when autoExposure is enabled.
    f32 maxExposure = 4.0f;
    /// Temporal adaptation speed (rate per second; <= 0 snaps immediately).
    f32 exposureAdaptationSpeed = 3.0f;
    /// Target middle-gray key value (default 0.18 = 18% gray).
    f32 autoExposureKey = 0.18f;
    /// Screen-space reflections strength in [0, 1] (0 = disabled).
    f32 ssrIntensity = 0.0f;
    /// Maximum view-space raymarch distance for SSR in meters.
    f32 ssrMaxDistance = 15.0f;
    /// Cinematic Depth of Field focal plane distance in meters.
    f32 dofFocusDistance = 10.0f;
    /// Depth range around `dofFocusDistance` that remains in focus (meters).
    f32 dofFocusRange = 5.0f;
    /// Maximum bokeh blur radius in pixels (0 = DoF disabled).
    f32 dofMaxBlur = 0.0f;
    /// Contrast Adaptive Sharpening (CAS) intensity in [0, 1] (0 = disabled).
    f32 sharpen = 0.0f;
};

/// UE5-style post-processing volume. Unbound volumes apply everywhere; bounded
/// volumes apply inside their oriented box (`extents` half-extents around the
/// entity's WorldTransform) and blend smoothly across `blendRadius` meters.
/// Overlapping volumes are blended in ascending `priority` order.
struct PostProcessVolume {
    PostProcessSettings settings;
    Vec3 extents{10.0f};
    f32 blendRadius = 2.0f;
    f32 blendWeight = 1.0f;
    f32 priority = 0.0f;
    bool unbound = true;
    bool enabled = true;
};

/// GPU compute-simulated particle emitter (UE5 Niagara GPU Sim foundation).
/// Simulates particles in a compute shader (gravity, drag, curl turbulence,
/// lifetime respawn) and renders them as instanced camera-facing billboards.
struct GpuParticleEmitter {
    u32 count = 2048;             ///< Particle count (clamped to [1, 65536]).
    Vec3 spawnExtents{0.5f};      ///< Spawn box half-extents around WorldTransform.
    Vec3 initialVelocity{0.0f, 2.0f, 0.0f};
    f32 velocitySpread = 0.8f;    ///< Random velocity jitter magnitude.
    Vec3 gravity{0.0f, -4.0f, 0.0f};
    f32 drag = 0.25f;             ///< Linear velocity damping per second.
    f32 turbulence = 0.6f;        ///< Procedural curl-like turbulence strength.
    f32 minLifetime = 1.0f;
    f32 maxLifetime = 2.5f;
    f32 startSize = 0.15f;
    f32 endSize = 0.02f;
    Vec4 startColor{1.0f, 0.7f, 0.2f, 1.0f};
    Vec4 endColor{1.0f, 0.1f, 0.0f, 0.0f};
    bool additive = true;
    bool active = true;
};

}  // namespace phi::render
