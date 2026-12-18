#version 450
#extension GL_GOOGLE_include_directive : require
#include "phi/frame_uniforms.glsl"
#include "phi/atmosphere.glsl"

// Mirrors SkyConstants in SkyFeature.hpp.
layout(push_constant) uniform SkyConstants {
    vec4 horizonColor;   // rgb: night sky at the horizon
    vec4 zenithColor;    // rgb: night sky overhead
    vec4 sunDirection;   // xyz: toward the sun
    vec4 sunRadiance;    // rgb: drives the scattering (0 once the sun is well down)
    vec4 moonDirection;  // xyz: toward the moon, w: how much it is night (0..1)
    vec4 params;         // x: seconds, for twinkling
} sky;

layout(location = 0) in vec2 inNdc;
layout(location = 0) out vec4 outColor;

float hash13(vec3 p) {
    p = fract(p * 0.1031);
    p += dot(p, p.zyx + 31.32);
    return fract((p.x + p.y) * p.z);
}

vec3 hash33(vec3 p) {
    p = fract(p * vec3(0.1031, 0.1030, 0.0973));
    p += dot(p, p.yxz + 33.33);
    return fract((p.xxy + p.yxx) * p.zyx);
}

// A star in about one cell of the sky out of sixty, each its own brightness,
// twinkling.
float stars(vec3 direction) {
    vec3 p = direction * 260.0;
    vec3 cell = floor(p);
    float h = hash13(cell);
    if (h < 0.983) {
        return 0.0;
    }
    vec3 center = cell + 0.5 + (hash33(cell) - 0.5) * 0.6;
    float brightness = (h - 0.983) / 0.017;
    float twinkle = 0.65 + 0.35 * sin(sky.params.x * (2.0 + 3.0 * brightness) + h * 917.0);
    return smoothstep(0.4, 0.0, length(p - center)) * brightness * brightness * twinkle;
}

void main() {
    vec4 farPoint = frame.inverseViewProjection * vec4(inNdc, 1.0, 1.0);
    vec3 direction = normalize(farPoint.xyz / farPoint.w - frame.cameraPosition.xyz);
    vec3 sunDir = normalize(sky.sunDirection.xyz);
    vec3 moonDir = normalize(sky.moonDirection.xyz);
    float night = sky.moonDirection.w;

    // Rayleigh + Mie scattering: blue by day, reddening as the sun sets,
    // fading through twilight.
    vec3 color = phiEvaluateSkyAtmosphere(direction, sunDir, sky.sunRadiance.rgb, vec3(0.08, 0.07, 0.05));

    // The night sky's own glow, darker overhead.
    float up = max(direction.y, 0.0);
    color += mix(sky.horizonColor.rgb, sky.zenithColor.rgb, sqrt(up)) * night;

    // The sun's disc and halo, reddened like the light it gives.
    float towardSun = dot(direction, sunDir);
    vec3 sunTint = sky.sunRadiance.rgb / max(max(sky.sunRadiance.r, sky.sunRadiance.g), 1e-3);
    float sunVisible = smoothstep(-0.02, 0.02, direction.y) * (1.0 - night);
    color += sunTint * (smoothstep(0.99955, 0.99975, towardSun) * 60.0 + pow(max(towardSun, 0.0), 600.0) * 3.0) * sunVisible;

    // The moon and the stars, at night.
    float towardMoon = dot(direction, moonDir);
    float above = smoothstep(-0.01, 0.08, direction.y);
    color += vec3(0.85, 0.9, 1.0) * (smoothstep(0.9993, 0.9996, towardMoon) * 1.2 + pow(max(towardMoon, 0.0), 300.0) * 0.06) * night * above;
    color += vec3(0.9, 0.95, 1.0) * stars(direction) * 1.4 * night * above;

    outColor = vec4(color, 1.0);
}
