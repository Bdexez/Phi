#version 450
#extension GL_GOOGLE_include_directive : require
#include "phi/frame_uniforms.glsl"

struct DecalData {
    mat4 model;
    mat4 inverseModel;
    vec4 color;   // rgb: tint, a: opacity
    vec4 params;  // x: depth fade in [0, 0.5]
};

layout(std430, set = 1, binding = 0) readonly buffer Decals {
    DecalData decals[];
};

layout(set = 1, binding = 1) uniform sampler2D depthMap;
layout(set = 2, binding = 0) uniform sampler2D decalTexture;

layout(location = 0) flat in uint inDecalIndex;

layout(location = 0) out vec4 outColor;

void main() {
    vec2 uv = gl_FragCoord.xy / max(frame.timeAndExtent.zw, vec2(1.0));
    float depth = texture(depthMap, uv).r;
    if (depth >= 0.999999) {
        discard;
    }

    // Reconstruct world-space position from screen UV and Vulkan [0, 1] depth.
    vec2 ndc = uv * 2.0 - 1.0;
    vec4 worldH = frame.inverseViewProjection * vec4(ndc, depth, 1.0);
    vec3 worldPos = worldH.xyz / worldH.w;

    DecalData decal = decals[inDecalIndex];
    vec3 localPos = (decal.inverseModel * vec4(worldPos, 1.0)).xyz;
    if (abs(localPos.x) > 0.5 || abs(localPos.y) > 0.5 || abs(localPos.z) > 0.5) {
        discard;
    }

    vec2 decalUv = localPos.xz + vec2(0.5);
    vec4 tex = texture(decalTexture, decalUv);

    float fadeWidth = clamp(decal.params.x, 0.001, 0.5);
    float edgeY = smoothstep(0.5, 0.5 - fadeWidth, abs(localPos.y));
    float alpha = clamp(tex.a * decal.color.a * edgeY, 0.0, 1.0);
    if (alpha < 1e-4) {
        discard;
    }

    outColor = vec4(tex.rgb * decal.color.rgb, alpha);
}
