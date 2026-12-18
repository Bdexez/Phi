#version 450
#extension GL_GOOGLE_include_directive : require
#include "phi/frame_uniforms.glsl"

// Half-resolution Screen-Space Ambient Occlusion (UE5-style hemisphere AO with
// Interleaved Gradient Noise rotation and depth-edge normal reconstruction).
layout(set = 1, binding = 0) uniform sampler2D depthTexture;

layout(push_constant) uniform SsaoConstants {
    vec4 params;  // x: radius, y: bias, z: 1/depthWidth, w: 1/depthHeight
} ssao;

layout(location = 0) out float outAo;

const float kTwoPi = 6.28318530718;

vec3 reconstructViewPos(vec2 uv, float depth) {
    if (frame.projection[2][3] < -0.5) {
        float viewZ = -frame.projection[3][2] / (depth + frame.projection[2][2]);
        vec2 ndc = uv * 2.0 - 1.0;
        float invNegZ = -viewZ;
        return vec3((ndc.x + frame.projection[2][0]) * invNegZ / frame.projection[0][0],
                    (ndc.y + frame.projection[2][1]) * invNegZ / frame.projection[1][1],
                    viewZ);
    }
    vec4 clip = vec4(uv * 2.0 - 1.0, depth, 1.0);
    vec4 world = frame.inverseViewProjection * clip;
    world.xyz /= world.w;
    return (frame.view * vec4(world.xyz, 1.0)).xyz;
}

float interleavedGradientNoise(vec2 pixel) {
    return fract(52.9829189 * fract(dot(pixel, vec2(0.06711056, 0.00583715))));
}

void main() {
    vec2 outSize = vec2(1.0) / max(ssao.params.zw, vec2(1e-6));
    // Half-res pixel maps to UV across the full depth buffer.
    vec2 uv = gl_FragCoord.xy * ssao.params.zw * 2.0;
    uv = clamp(uv, vec2(0.0), vec2(1.0));

    float depth = texture(depthTexture, uv).r;
    if (depth >= 0.99999) {
        outAo = 1.0;  // sky / far plane
        return;
    }

    vec3 viewPos = reconstructViewPos(uv, depth);
    vec2 texel = ssao.params.zw;

    // Edge-preserving normal reconstruction from closest depth neighbors.
    float dL = texture(depthTexture, uv - vec2(texel.x, 0.0)).r;
    float dR = texture(depthTexture, uv + vec2(texel.x, 0.0)).r;
    float dU = texture(depthTexture, uv - vec2(0.0, texel.y)).r;
    float dD = texture(depthTexture, uv + vec2(0.0, texel.y)).r;

    vec3 pL = reconstructViewPos(uv - vec2(texel.x, 0.0), dL);
    vec3 pR = reconstructViewPos(uv + vec2(texel.x, 0.0), dR);
    vec3 pU = reconstructViewPos(uv - vec2(0.0, texel.y), dU);
    vec3 pD = reconstructViewPos(uv + vec2(0.0, texel.y), dD);

    vec3 dx = abs(pR.z - viewPos.z) < abs(viewPos.z - pL.z) ? (pR - viewPos) : (viewPos - pL);
    vec3 dy = abs(pD.z - viewPos.z) < abs(viewPos.z - pU.z) ? (pD - viewPos) : (viewPos - pU);
    vec3 normal = normalize(cross(dy, dx));
    if (dot(normal, -viewPos) < 0.0) {
        normal = -normal;
    }

    // Orthonormal tangent frame around the reconstructed view-space normal.
    vec3 upAxis = abs(normal.z) < 0.99 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);
    vec3 tangent = normalize(cross(upAxis, normal));
    vec3 bitangent = cross(normal, tangent);

    float radius = ssao.params.x;
    float bias = ssao.params.y;
    float angleOffset = interleavedGradientNoise(gl_FragCoord.xy) * kTwoPi;

    // 16-tap Fibonacci / Vogel hemisphere kernel.
    const int kSamples = 16;
    float occlusion = 0.0;
    for (int i = 0; i < kSamples; ++i) {
        float fi = (float(i) + 0.5) / float(kSamples);
        float theta = float(i) * 2.39996323 + angleOffset;  // golden angle
        float sinPhi = sqrt(fi);
        float cosPhi = sqrt(max(1.0 - fi, 0.05));
        vec3 localDir = vec3(cos(theta) * sinPhi, sin(theta) * sinPhi, cosPhi);
        // Bias sample radii closer to the center for crisp contact occlusion.
        float distScale = mix(0.1, 1.0, fi * fi);
        vec3 samplePos = viewPos + (tangent * localDir.x + bitangent * localDir.y + normal * localDir.z) * (radius * distScale);

        vec2 sampleUv;
        if (frame.projection[2][3] < -0.5) {
            if (samplePos.z >= -1e-4) {
                continue;
            }
            float invW = 1.0 / (-samplePos.z);
            sampleUv = vec2(samplePos.x * frame.projection[0][0] * invW - frame.projection[2][0],
                            samplePos.y * frame.projection[1][1] * invW - frame.projection[2][1]) * 0.5 + 0.5;
        } else {
            vec4 proj = frame.projection * vec4(samplePos, 1.0);
            if (proj.w <= 0.0) {
                continue;
            }
            sampleUv = (proj.xy / proj.w) * 0.5 + 0.5;
        }
        if (any(lessThan(sampleUv, vec2(0.0))) || any(greaterThan(sampleUv, vec2(1.0)))) {
            continue;
        }
        float sampleDepth = texture(depthTexture, sampleUv).r;
        vec3 occluderPos = reconstructViewPos(sampleUv, sampleDepth);

        float rangeCheck = smoothstep(0.0, 1.0, radius / max(abs(viewPos.z - occluderPos.z), 1e-4));
        // View space looks down -Z: larger (less negative) Z is closer to the camera.
        float blocked = (occluderPos.z >= samplePos.z + bias) ? 1.0 : 0.0;
        occlusion += blocked * rangeCheck;
    }

    float ao = 1.0 - (occlusion / float(kSamples));
    outAo = clamp(ao * ao, 0.0, 1.0);
}
