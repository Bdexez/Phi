#version 450
#extension GL_GOOGLE_include_directive : require
#include "phi/frame_uniforms.glsl"

// Per-object data, one entry per instance. Mirrors ObjectData in MeshFeature.hpp.
struct ObjectData {
    mat4 model;
    vec4 baseColor;    // rgba
    vec4 pbrParams;    // x: metallic, y: roughness, z: normalStrength, w: specular (UE5 0..1)
    vec4 emissiveAo;   // rgb: emissive factor, w: occlusionStrength
    vec4 alphaParams;  // x: alphaCutoff, y: boneOffset (u32 bits), z: boneCount (u32 bits), w: subsurface
};

layout(std430, set = 2, binding = 0) readonly buffer Objects {
    ObjectData objects[];
};

layout(std430, set = 2, binding = 1) readonly buffer Bones {
    mat4 boneMatrices[];
};

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUv;
layout(location = 3) in vec4 inTangent;
layout(location = 4) in uvec4 inJoints;
layout(location = 5) in vec4 inWeights;

layout(location = 0) out vec3 outWorldPosition;
layout(location = 1) out vec3 outWorldNormal;
layout(location = 2) out vec2 outUv;
layout(location = 3) flat out vec4 outBaseColor;
layout(location = 4) flat out vec4 outPbrParams;
layout(location = 5) flat out vec4 outEmissiveAo;
layout(location = 6) out vec4 outWorldTangent;
layout(location = 7) flat out vec2 outAlphaSubsurface;

mat4 computeSkinMatrix(uint boneOffset, uint boneCount) {
    float weightSum = inWeights.x + inWeights.y + inWeights.z + inWeights.w;
    if (boneCount == 0u || weightSum < 1e-4) {
        return mat4(1.0);
    }
    uint maxJoint = boneCount - 1u;
    return inWeights.x * boneMatrices[boneOffset + min(inJoints.x, maxJoint)]
         + inWeights.y * boneMatrices[boneOffset + min(inJoints.y, maxJoint)]
         + inWeights.z * boneMatrices[boneOffset + min(inJoints.z, maxJoint)]
         + inWeights.w * boneMatrices[boneOffset + min(inJoints.w, maxJoint)];
}

void main() {
    ObjectData object = objects[gl_InstanceIndex];
    uint boneOffset = uint(max(object.alphaParams.y, 0.0) + 0.5);
    uint boneCount = uint(max(object.alphaParams.z, 0.0) + 0.5);
    mat4 worldMat = object.model * computeSkinMatrix(boneOffset, boneCount);

    vec4 worldPosition = worldMat * vec4(inPosition, 1.0);
    outWorldPosition = worldPosition.xyz;

    mat3 linear = mat3(worldMat);
    mat3 cofactor = mat3(cross(linear[1], linear[2]),
                         cross(linear[2], linear[0]),
                         cross(linear[0], linear[1]));
    float handedness = dot(linear[0], cofactor[0]) < 0.0 ? -1.0 : 1.0;
    outWorldNormal = cofactor * inNormal * handedness;
    outWorldTangent = vec4(linear * inTangent.xyz, inTangent.w * handedness);
    outUv = inUv;
    outBaseColor = object.baseColor;
    outPbrParams = object.pbrParams;
    outEmissiveAo = object.emissiveAo;
    outAlphaSubsurface = vec2(object.alphaParams.x, object.alphaParams.w);
    gl_Position = frame.viewProjection * worldPosition;
}
