#version 450
#extension GL_GOOGLE_include_directive : require
#include "phi/frame_uniforms.glsl"

struct GpuParticle {
    vec4 posAge;
    vec4 velLife;
};

layout(set = 1, binding = 0, std430) readonly buffer ParticleBuffer {
    GpuParticle particles[];
};

layout(set = 1, binding = 1, std140) uniform GpuParticleParams {
    vec4 originDt;
    vec4 spawnExtentsTime;
    vec4 initVelSpread;
    vec4 gravityDrag;
    vec4 lifeTurbCount;
    vec4 startColor;
    vec4 endColor;
    vec4 sizeParams;
} params;

layout(location = 0) out vec2 vUv;
layout(location = 1) out vec4 vColor;

const vec2 kQuadCorners[6] = vec2[6](
    vec2(-1.0, -1.0),
    vec2( 1.0, -1.0),
    vec2( 1.0,  1.0),
    vec2(-1.0, -1.0),
    vec2( 1.0,  1.0),
    vec2(-1.0,  1.0)
);

void main() {
    GpuParticle p = particles[gl_InstanceIndex];
    float life = max(p.velLife.w, 1e-4);
    float t = clamp(p.posAge.w / life, 0.0, 1.0);

    float size = mix(params.sizeParams.x, params.sizeParams.y, t);
    vec2 corner = kQuadCorners[gl_VertexIndex];

    // Camera right and up in world space from view matrix rows 0 and 1.
    vec3 camRight = vec3(frame.view[0][0], frame.view[1][0], frame.view[2][0]);
    vec3 camUp    = vec3(frame.view[0][1], frame.view[1][1], frame.view[2][1]);
    vec3 worldPos = p.posAge.xyz + (camRight * corner.x + camUp * corner.y) * size;

    vUv = corner;
    vColor = mix(params.startColor, params.endColor, t);
    gl_Position = frame.viewProjection * vec4(worldPos, 1.0);
}
