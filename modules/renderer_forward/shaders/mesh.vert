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
#include "wind.glsl"

void main() {
    // gl_InstanceIndex includes the draw's first instance.
    ObjectData object = objects[objectIndex()];

    vec4 worldPosition = phiWindPosition(object, inPosition);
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
