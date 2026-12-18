#version 450
#extension GL_GOOGLE_include_directive : require
#include "phi/frame_uniforms.glsl"

// Per-object data, one entry per instance. Mirrors ObjectData in MeshFeature.hpp.
struct ObjectData {
    mat4 model;
    vec4 baseColor;    // rgba
    vec4 pbrParams;    // x: metallic, y: roughness, z: normalStrength, w: specular (UE5 0..1)
    vec4 emissiveAo;   // rgb: emissive factor, w: occlusionStrength
    vec4 alphaParams;  // x: alphaCutoff (< 0 when not alpha-masked), w: subsurface translucency
};

layout(std430, set = 2, binding = 0) readonly buffer Objects {
    ObjectData objects[];
};

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUv;
layout(location = 3) in vec4 inTangent;  // xyz: +U direction, w: bitangent sign

layout(location = 0) out vec3 outWorldPosition;
layout(location = 1) out vec3 outWorldNormal;
layout(location = 2) out vec2 outUv;
layout(location = 3) flat out vec4 outBaseColor;
layout(location = 4) flat out vec4 outPbrParams;
layout(location = 5) flat out vec4 outEmissiveAo;
layout(location = 6) out vec4 outWorldTangent;  // w: bitangent sign
layout(location = 7) flat out vec2 outAlphaSubsurface;

#include "visible.glsl"

void main() {
    // gl_InstanceIndex includes the draw's first instance.
    ObjectData object = objects[objectIndex()];

    vec4 worldPosition = object.model * vec4(inPosition, 1.0);
    // GPU foliage wind sway (static meshes: alphaParams.z == 0, alphaParams.y == windStrength).
    float wind = object.alphaParams.y;
    if (object.alphaParams.z < 0.5 && wind > 0.001) {
        float t = frame.timeAndExtent.x;
        float flex = clamp(max(inPosition.y, 0.0), 0.0, 2.2) * 0.55;
        flex *= flex;
        vec3 basePos = object.model[3].xyz;
        float phase = basePos.x * 0.37 + basePos.z * 0.29;
        float gust = 0.65 + 0.35 * sin(t * 0.55 + basePos.x * 0.08 + basePos.z * 0.06);
        float swayX = sin(t * 1.45 + phase) * 0.72 + sin(t * 2.85 + phase * 1.7 + inPosition.y * 0.9) * 0.28;
        float swayZ = cos(t * 1.18 + phase * 1.3) * 0.68 + sin(t * 2.35 + phase * 0.8 + inPosition.x * 1.4) * 0.32;
        float flutter = sin(t * 4.6 + worldPosition.x * 2.7 + worldPosition.z * 2.3 + worldPosition.y * 1.9) * 0.14;
        worldPosition.x += (swayX + flutter) * wind * flex * gust;
        worldPosition.z += (swayZ - flutter * 0.7) * wind * flex * gust;
        worldPosition.y -= abs(swayX) * wind * flex * 0.06;
    }
    outWorldPosition = worldPosition.xyz;
    // Normals transform by the inverse-transpose of the model matrix, which
    // keeps them perpendicular under non-uniform scale. The cofactor matrix
    // equals it times the determinant: three cross products instead of a
    // 4x4 inverse per vertex. The fragment shader normalizes, so only the
    // determinant's sign (mirroring) has to be applied.
    mat3 linear = mat3(object.model);
    mat3 cofactor = mat3(cross(linear[1], linear[2]),
                         cross(linear[2], linear[0]),
                         cross(linear[0], linear[1]));
    float handedness = dot(linear[0], cofactor[0]) < 0.0 ? -1.0 : 1.0;
    outWorldNormal = cofactor * inNormal * handedness;
    // Tangents lie in the surface: they transform like positions. Mirroring
    // flips the bitangent.
    outWorldTangent = vec4(linear * inTangent.xyz, inTangent.w * handedness);
    outUv = inUv;
    outBaseColor = object.baseColor;
    outPbrParams = object.pbrParams;
    outEmissiveAo = object.emissiveAo;
    outAlphaSubsurface = vec2(object.alphaParams.x, object.alphaParams.w);
    gl_Position = frame.viewProjection * worldPosition;
}
