#version 450
#extension GL_GOOGLE_include_directive : require
#include "phi/frame_uniforms.glsl"

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec2 inFlowDir;
layout(location = 2) in vec3 inWaterParams;  // x: depth (m), y: isPuddle (0..1), z: foamHint (0..1)

layout(location = 0) out vec3 outWorldPos;
layout(location = 1) out vec2 outFlowDir;
layout(location = 2) out vec3 outWaterParams;

void main() {
    vec3 pos = inPosition;
    float t = frame.timeAndExtent.x;
    // Very subtle vertical surface ripple on the flowing stream (stays flush with banks).
    float streamMask = (1.0 - inWaterParams.y) * smoothstep(0.03, 0.20, inWaterParams.x);
    float wave = sin(pos.x * 3.1 + pos.z * 2.4 - t * 2.6) * 0.004 +
                 cos(pos.x * 5.7 - pos.z * 4.3 - t * 3.8) * 0.0025;
    pos.y += wave * streamMask;

    outWorldPos = pos;
    outFlowDir = inFlowDir;
    outWaterParams = inWaterParams;
    gl_Position = frame.viewProjection * vec4(pos, 1.0);
}
