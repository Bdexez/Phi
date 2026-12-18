#version 450
#extension GL_GOOGLE_include_directive : require
#include "phi/frame_uniforms.glsl"
#include "phi/atmosphere.glsl"

// Golden-hour post-rain atmospheric sky with physical Rayleigh/Mie scattering
// and soft sunlit cumulus/cirrus cloud layers.
layout(push_constant) uniform SkyConstants {
    vec4 sunDirection;   // xyz: unit vector toward sun, w: cloud coverage
    vec4 sunRadiance;    // rgb: physical sun radiance, w: elapsed time
    vec4 warmGlow;       // rgb: golden-hour horizon haze tint, w: cloud speed
} sky;

layout(location = 0) in vec2 inNdc;
layout(location = 0) out vec4 outColor;

float hash21(vec2 p) {
    p = fract(p * vec2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return fract(p.x * p.y);
}

float noise2(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    float a = hash21(i);
    float b = hash21(i + vec2(1.0, 0.0));
    float c = hash21(i + vec2(0.0, 1.0));
    float d = hash21(i + vec2(1.0, 1.0));
    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}

float fbm(vec2 p) {
    float sum = 0.0;
    float amp = 0.5;
    mat2 rot = mat2(0.80, -0.60, 0.60, 0.80);
    for (int i = 0; i < 5; ++i) {
        sum += amp * noise2(p);
        p = rot * p * 2.04 + vec2(17.3, 9.2);
        amp *= 0.5;
    }
    return sum;
}

void main() {
    vec4 farPoint = frame.inverseViewProjection * vec4(inNdc, 1.0, 1.0);
    vec3 dir = normalize(farPoint.xyz / farPoint.w - frame.cameraPosition.xyz);
    vec3 sunDir = normalize(sky.sunDirection.xyz);
    float t = sky.sunRadiance.w;

    // Physical Rayleigh + Mie sky scattering.
    vec3 color = phiEvaluateSkyAtmosphere(dir, sunDir, sky.sunRadiance.rgb, vec3(0.05, 0.055, 0.035));

    // Soft post-rain golden horizon haze.
    float horizon = pow(1.0 - clamp(abs(dir.y), 0.0, 1.0), 4.0);
    float sunAlign = max(dot(dir, sunDir), 0.0);
    color += sky.warmGlow.rgb * horizon * (0.35 + 0.85 * pow(sunAlign, 3.0));

    // Sun disc + warm golden Mie corona.
    float sunVis = smoothstep(-0.02, 0.03, dir.y);
    vec3 sunTint = sky.sunRadiance.rgb / max(max(sky.sunRadiance.r, sky.sunRadiance.g), 1e-3);
    color += sunTint * (smoothstep(0.99945, 0.99972, sunAlign) * 48.0 +
                        pow(sunAlign, 180.0) * 3.8 +
                        pow(sunAlign, 14.0) * 0.42) * sunVis;

    // Post-rain drifting golden-hour clouds on upper hemisphere.
    if (dir.y > 0.015) {
        float altitude = max(dir.y, 0.045);
        vec2 wind = vec2(0.018, 0.007) * t * sky.warmGlow.w;
        vec2 uv1 = dir.xz / (altitude + 0.14) * 0.85 + wind;
        vec2 uv2 = dir.xz / (altitude + 0.22) * 1.9 - wind * 0.6;

        float base = fbm(uv1);
        float detail = fbm(uv2 + vec2(base * 1.4, -base * 0.9));
        float shape = base * 0.72 + detail * 0.28;
        float coverage = sky.sunDirection.w;
        float cloud = smoothstep(0.48 - coverage * 0.14, 0.78, shape);

        // Directional self-shadowing sample stepped toward the sun.
        vec2 sunStep = sunDir.xz / max(sunDir.y + 0.25, 0.25) * 0.16;
        float toward = fbm(uv1 + sunStep);
        float litEdge = clamp(1.0 - (toward - base) * 2.4, 0.0, 1.0);

        // Warm amber-gold lit cloud bottoms + cool lavender-slate cloud tops.
        vec3 cloudShadow = vec3(0.16, 0.17, 0.27) * (0.7 + 0.3 * altitude);
        vec3 cloudLit = mix(vec3(1.15, 0.74, 0.45), vec3(1.85, 1.08, 0.52), pow(sunAlign, 2.5));
        float silverLining = pow(sunAlign, 7.0) * (1.0 - cloud * 0.55) * 1.6;
        vec3 cloudColor = mix(cloudShadow, cloudLit, clamp(litEdge * 0.85 + 0.12, 0.0, 1.0)) +
                          sunTint * silverLining;

        // Fade clouds gently into horizon mist so there is no hard edge.
        float horizonFade = smoothstep(0.015, 0.16, dir.y);
        color = mix(color, cloudColor, cloud * horizonFade * 0.88);
    }

    // Blend smoothly with height fog color right at the horizon.
    float lowMist = smoothstep(0.10, -0.02, dir.y);
    vec3 mistColor = frame.fogColor.rgb + frame.fogSunColor.rgb * pow(sunAlign, max(frame.fogSunColor.w, 1.0));
    color = mix(color, mistColor, lowMist * 0.72);

    outColor = vec4(color, 1.0);
}
