#pragma once

#include <phi/core/Handle.hpp>
#include <phi/core/Math.hpp>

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

}  // namespace phi::render
