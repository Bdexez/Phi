// Per-frame constants provided by every phi renderer as set 0, binding 0.
// Mirrors phi::render::FrameUniforms (engine/render/include/phi/render/Renderer.hpp).
//
// Usage:
//   #extension GL_GOOGLE_include_directive : require
//   #include "phi/frame_uniforms.glsl"

#ifndef PHI_FRAME_UNIFORMS_GLSL
#define PHI_FRAME_UNIFORMS_GLSL

#define PHI_MAX_POINT_LIGHTS 16
#define PHI_MAX_CLUSTERED_POINT_LIGHTS 1024
#define PHI_CLUSTER_X 16u
#define PHI_CLUSTER_Y 9u
#define PHI_CLUSTER_Z 24u
#define PHI_MAX_LIGHTS_PER_CLUSTER 64u
#define PHI_SHADOW_CASCADES 4
#define PHI_MAX_SPOT_LIGHTS 8
#define PHI_SHADOWED_SPOT_LIGHTS 4

layout(set = 0, binding = 0) uniform FrameUniforms {
    mat4 view;
    mat4 projection;
    mat4 viewProjection;
    mat4 inverseViewProjection;
    vec4 cameraPosition;  // xyz
    vec4 lightDirection;  // xyz, normalized, direction the light travels in
    vec4 lightColor;      // rgb, premultiplied by intensity
    vec4 ambientColor;    // rgb
    vec4 timeAndExtent;   // elapsed seconds, delta seconds, width, height
    mat4 shadowCascades[PHI_SHADOW_CASCADES];  // world to each cascade's clip space
    vec4 cascadeSplits;  // far view distance of each cascade
    vec4 cascadeBiases[PHI_SHADOW_CASCADES];  // x: depth bias, y: normal offset
    vec4 shadowParams;  // x: sun shadows on, y / z: atlas texel size in U / V
    vec4 pointLightCount;  // x: point lights below, y: spot lights
    vec4 pointLightPositions[PHI_MAX_POINT_LIGHTS];  // xyz: world position, w: range
    vec4 pointLightColors[PHI_MAX_POINT_LIGHTS];     // rgb, premultiplied by intensity
    vec4 spotLightPositions[PHI_MAX_SPOT_LIGHTS];    // xyz: world position, w: range
    vec4 spotLightDirections[PHI_MAX_SPOT_LIGHTS];   // xyz: unit axis, w: cos(outer angle)
    vec4 spotLightColors[PHI_MAX_SPOT_LIGHTS];       // rgb premultiplied, w: cos(inner angle)
    mat4 spotShadows[PHI_SHADOWED_SPOT_LIGHTS];      // world to each spot shadow's clip space
    vec4 spotShadowParams[PHI_MAX_SPOT_LIGHTS];      // x: shadow index or -1, y: depth bias, z: normal offset / m
    vec4 skyZenith;    // rgb: zenith color, w: diffuse intensity
    vec4 skyHorizon;   // rgb: horizon color, w: specular reflection intensity
    vec4 skyGround;    // rgb: ground color, w: 1 when SkyLight active, 0 otherwise
    vec4 fogColor;     // rgb: inscattering color, w: density (0 = disabled)
    vec4 fogParams;    // x: heightFalloff, y: fogHeight, z: startDistance, w: maxOpacity
    vec4 fogSunColor;    // rgb: directional inscattering color * intensity, w: exponent
    vec4 clusterParams;  // x: nearPlane, y: farPlane, z: clusteredPointLightCount, w: Z / log2(far/near)
} frame;

struct PhiClusteredPointLight {
    vec4 positionRange;  // xyz: world position, w: range
    vec4 color;          // rgb: color * intensity
};

// World to clip space of a shadow view: the sun's cascades, then spot
// lights' shadows.
mat4 phiShadowView(uint view) {
    return view < PHI_SHADOW_CASCADES ? frame.shadowCascades[view] : frame.spotShadows[view - PHI_SHADOW_CASCADES];
}

// Depth of the shadow casters, read with comparison (see phi/shadows.glsl):
// a 4 x 2 atlas, the sun's cascades in the first row, spot lights' in the
// second.
layout(set = 0, binding = 1) uniform sampler2DShadow phiShadowMap;

// Forward+ clustered light buffers (filled each frame by cluster_cull.comp).
layout(std430, set = 0, binding = 2) readonly buffer PhiClusteredLights {
    PhiClusteredPointLight phiClusteredLights[];
};
layout(std430, set = 0, binding = 3) readonly buffer PhiClusterLightCounts {
    uint phiClusterLightCounts[];
};
layout(std430, set = 0, binding = 4) readonly buffer PhiClusterLightIndices {
    uint phiClusterLightIndices[];
};

#endif
