#version 450
#extension GL_GOOGLE_include_directive : require
#include "phi/frame_uniforms.glsl"

// Half-resolution Cinematic Depth of Field (Circle-of-Confusion Poisson bokeh gather).
layout(set = 1, binding = 0) uniform sampler2D hdrScene;
layout(set = 1, binding = 1) uniform sampler2D depthTexture;

layout(push_constant) uniform DofConstants {
    vec4 params;  // x: focusDistance, y: focusRange, z: maxBlurPixels, w: unused
} dof;

layout(location = 0) out vec4 outDof;

const vec2 kPoisson12[12] = vec2[12](
    vec2(-0.326212, -0.405810),
    vec2(-0.840144, -0.073580),
    vec2(-0.695914,  0.457137),
    vec2(-0.203345,  0.620716),
    vec2( 0.962340, -0.194983),
    vec2( 0.473434, -0.480026),
    vec2( 0.519456,  0.767022),
    vec2( 0.185461, -0.893124),
    vec2( 0.507431,  0.064425),
    vec2( 0.896420,  0.412458),
    vec2(-0.321940, -0.932615),
    vec2(-0.791559, -0.597710)
);

float linearViewDepth(vec2 uv) {
    float d = texture(depthTexture, uv).r;
    if (d >= 0.99999) {
        return 1000.0;
    }
    if (frame.projection[2][3] < -0.5) {
        return max(frame.projection[3][2] / (d + frame.projection[2][2]), 0.0);
    }
    vec4 clip = vec4(uv * 2.0 - 1.0, d, 1.0);
    vec4 world = frame.inverseViewProjection * clip;
    world.xyz /= world.w;
    vec3 viewPos = (frame.view * vec4(world.xyz, 1.0)).xyz;
    return max(-viewPos.z, 0.0);
}

void main() {
    vec2 fullSize = vec2(textureSize(hdrScene, 0));
    vec2 texel = vec2(1.0) / max(fullSize, vec2(1.0));
    vec2 uv = clamp(gl_FragCoord.xy * texel * 2.0, vec2(0.0), vec2(1.0));

    float focusDist = max(dof.params.x, 0.1);
    float focusRange = max(dof.params.y, 0.05);
    float maxBlur = max(dof.params.z, 0.0);

    float centerDepth = linearViewDepth(uv);
    float centerCoc = smoothstep(0.5, 1.0, abs(centerDepth - focusDist) / focusRange);

    // Match nearest depth samples at edges. Bilinear color would leak an
    // adjacent sharp foreground pixel into the background gather.
    vec3 centerColor = texelFetch(hdrScene, min(ivec2(uv * fullSize), ivec2(fullSize) - 1), 0).rgb;
    if (centerCoc <= 0.01 || maxBlur <= 0.01) {
        outDof = vec4(centerColor, 0.0);
        return;
    }

    vec3 accum = centerColor;
    float weightSum = 1.0;
    vec2 radiusUv = texel * (maxBlur * centerCoc);

    for (int i = 0; i < 12; ++i) {
        vec2 sampleUv = clamp(uv + kPoisson12[i] * radiusUv, vec2(0.0), vec2(1.0));
        float sampleDepth = linearViewDepth(sampleUv);
        float sampleCoc = smoothstep(0.5, 1.0, abs(sampleDepth - focusDist) / focusRange);
        // Prevent crisp foreground objects from bleeding heavily onto blurred backgrounds,
        // while allowing out-of-focus foregrounds to blur smoothly over background.
        float w = (sampleDepth >= centerDepth) ? 1.0 : sampleCoc;
        w = max(w, 0.15 * sampleCoc);
        accum += texelFetch(hdrScene, clamp(ivec2(sampleUv * fullSize), ivec2(0), ivec2(fullSize) - 1), 0).rgb * w;
        weightSum += w;
    }

    outDof = vec4(accum / weightSum, centerCoc);
}
