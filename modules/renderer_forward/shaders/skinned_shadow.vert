#version 450
#extension GL_GOOGLE_include_directive : require
#include "phi/frame_uniforms.glsl"

// Depth-only skinned shadow pass: same object & bone buffer layouts as skinned_mesh.vert.
struct ObjectData {
    mat4 model;
    vec4 baseColor;
    vec4 pbrParams;
    vec4 emissiveAo;
    vec4 alphaParams;  // x: alphaCutoff, y: boneOffset (u32 bits), z: boneCount (u32 bits)
};

layout(std430, set = 2, binding = 0) readonly buffer Objects {
    ObjectData objects[];
};

layout(std430, set = 2, binding = 1) readonly buffer Bones {
    mat4 boneMatrices[];
};

layout(push_constant) uniform ShadowConstants {
    uvec4 cascade;  // x: the shadow view this pass renders (see phiShadowView)
} shadow;

layout(location = 0) in vec3 inPosition;
layout(location = 4) in uvec4 inJoints;
layout(location = 5) in vec4 inWeights;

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
    gl_Position = phiShadowView(shadow.cascade.x) * worldMat * vec4(inPosition, 1.0);
}
