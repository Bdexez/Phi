#version 450
#extension GL_GOOGLE_include_directive : require
#include "phi/frame_uniforms.glsl"

// Alpha-masked shadow pass: passes UV and cutoff to shadow_masked.frag.
struct ObjectData {
    mat4 model;
    vec4 baseColor;
    vec4 pbrParams;
    vec4 emissiveAo;
    vec4 alphaParams;
};

layout(std430, set = 2, binding = 0) readonly buffer Objects {
    ObjectData objects[];
};

layout(push_constant) uniform ShadowConstants {
    uvec4 cascade;  // x: the shadow view this pass renders (see phiShadowView)
} shadow;

layout(location = 0) in vec3 inPosition;
layout(location = 2) in vec2 inUv;

layout(location = 0) out vec2 outUv;
layout(location = 1) flat out float outBaseAlpha;
layout(location = 2) flat out float outAlphaCutoff;

#include "visible.glsl"

void main() {
    ObjectData object = objects[objectIndex()];
    vec4 worldPosition = object.model * vec4(inPosition, 1.0);
    float wind = object.alphaParams.y;
    if (object.alphaParams.z < 0.5 && wind > 0.001) {
        float t = frame.timeAndExtent.x;
        float flex = clamp(max(inPosition.y, 0.0), 0.0, 2.2) * 0.55;
        flex *= flex;
        vec3 basePos = object.model[3].xyz;
        float phase = basePos.x * 0.37 + basePos.z * 0.29;
        float swayX = sin(t * 1.45 + phase) * 0.78;
        float swayZ = cos(t * 1.18 + phase * 1.3) * 0.72;
        worldPosition.x += swayX * wind * flex;
        worldPosition.z += swayZ * wind * flex;
    }
    outUv = inUv;
    outBaseAlpha = object.baseColor.a;
    outAlphaCutoff = object.alphaParams.x;
    gl_Position = phiShadowView(shadow.cascade.x) * worldPosition;
}
