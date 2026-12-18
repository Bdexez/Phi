#version 450
#extension GL_GOOGLE_include_directive : require
#include "phi/frame_uniforms.glsl"

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUv;
layout(location = 3) in vec4 inTangent;

layout(location = 0) out vec3 outWorldPos;
layout(location = 1) out vec3 outWorldNormal;
layout(location = 2) out vec2 outMacroUv;
layout(location = 3) out vec4 outWorldTangent;

void main() {
    outWorldPos = inPosition;
    outWorldNormal = inNormal;
    outMacroUv = inUv;
    outWorldTangent = inTangent;
    gl_Position = frame.viewProjection * vec4(inPosition, 1.0);
}
