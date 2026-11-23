#version 450
#extension GL_GOOGLE_include_directive : require
#include "phi/frame_uniforms.glsl"

// Projected decal volume vertex shader: renders back faces of a unit cube
// [-0.5, +0.5]^3 transformed by the decal's WorldTransform so decals work
// even when the camera sits inside the decal box.
struct DecalData {
    mat4 model;
    mat4 inverseModel;
    vec4 color;   // rgb: tint, a: opacity
    vec4 params;  // x: depth fade in [0, 0.5]
};

layout(std430, set = 1, binding = 0) readonly buffer Decals {
    DecalData decals[];
};

layout(location = 0) in vec3 inPosition;

layout(location = 0) flat out uint outDecalIndex;

void main() {
    outDecalIndex = gl_InstanceIndex;
    vec4 worldPos = decals[gl_InstanceIndex].model * vec4(inPosition, 1.0);
    gl_Position = frame.viewProjection * worldPos;
}
