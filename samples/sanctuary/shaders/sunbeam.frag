#version 450
#extension GL_GOOGLE_include_directive : require
#include "phi/frame_uniforms.glsl"

layout(push_constant) uniform SunbeamConstants {
    vec4 colorIntensity;  // rgb: warm golden tint, w: overall intensity
} beam;

layout(location = 0) in vec3 inWorldPos;
layout(location = 1) in vec3 inWorldNormal;
layout(location = 2) in vec2 inUv;

layout(location = 0) out vec4 outColor;

float hash21(vec2 p) {
    p = fract(p * vec2(127.1, 311.7));
    p += dot(p, p + 19.19);
    return fract(p.x * p.y);
}

float noise2(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(hash21(i), hash21(i + vec2(1.0, 0.0)), f.x),
               mix(hash21(i + vec2(0.0, 1.0)), hash21(i + vec2(1.0, 1.0)), f.x), f.y);
}

void main() {
    vec3 toCamera = normalize(frame.cameraPosition.xyz - inWorldPos);
    float dist = length(frame.cameraPosition.xyz - inWorldPos);
    float t = frame.timeAndExtent.x;

    // Smooth grazing fade so volumetric cylinders/cards never show hard silhouettes.
    float facing = pow(abs(dot(normalize(inWorldNormal), toCamera)), 1.75);
    float across = sin(clamp(inUv.x, 0.0, 1.0) * 3.14159265);
    across = pow(max(across, 0.0), 1.6);
    float along = smoothstep(0.0, 0.22, inUv.y) * smoothstep(1.0, 0.12, inUv.y);
    float nearFade = smoothstep(1.8, 5.5, dist);

    // Subtle drifting humid mist streaks inside the golden shaft.
    float wisp = 0.62 + 0.38 * noise2(vec2(inUv.x * 5.0 + t * 0.06, inUv.y * 3.5 - t * 0.09));
    float streak = 0.72 + 0.28 * sin(inUv.x * 18.85 + noise2(inUv * 3.0) * 2.0);

    // Stronger forward Mie scatter when looking slightly toward the sun.
    vec3 toSun = normalize(-frame.lightDirection.xyz);
    float mie = 0.55 + 0.65 * pow(max(dot(-toCamera, toSun), 0.0), 2.5);

    float strength = facing * across * along * nearFade * wisp * streak * mie * beam.colorIntensity.w;
    outColor = vec4(beam.colorIntensity.rgb * strength, 0.0);
}
