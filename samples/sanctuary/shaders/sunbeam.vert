#version 450
#extension GL_GOOGLE_include_directive : require
#include "phi/frame_uniforms.glsl"

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUv;  // x: across shaft (0..1), y: along shaft (0=top canopy, 1=ground)

layout(location = 0) out vec3 outWorldPos;
layout(location = 1) out vec3 outWorldNormal;
layout(location = 2) out vec2 outUv;

void main() {
    outWorldPos = inPosition;
    outWorldNormal = inNormal;
    outUv = inUv;
    gl_Position = frame.viewProjection * vec4(inPosition, 1.0);
}
