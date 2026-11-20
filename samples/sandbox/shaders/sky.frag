#version 450
#extension GL_GOOGLE_include_directive : require
#include "phi/frame_uniforms.glsl"
#include "phi/atmosphere.glsl"

layout(push_constant) uniform SkyConstants {
    vec4 horizonColor;
    vec4 zenithColor;
    vec4 groundColor;
} sky;

layout(location = 0) in vec2 inNdc;
layout(location = 0) out vec4 outColor;

void main() {
    // Rebuild the view ray of this pixel from the inverse view-projection.
    vec4 farPoint = frame.inverseViewProjection * vec4(inNdc, 1.0, 1.0);
    vec3 direction = normalize(farPoint.xyz / farPoint.w - frame.cameraPosition.xyz);
    vec3 sunDir = normalize(-frame.lightDirection.xyz);

    // Physically-based Rayleigh + Mie atmospheric scattering blended gently
    // with the artistic horizon/ground palette for night/twilight continuity.
    vec3 physicalSky = phiEvaluateSkyAtmosphere(direction, sunDir, frame.lightColor.rgb * 14.0, sky.groundColor.rgb);

    float height = direction.y;
    vec3 artisticSky = height >= 0.0
        ? mix(sky.horizonColor.rgb, sky.zenithColor.rgb, pow(height, 0.5))
        : mix(sky.horizonColor.rgb, sky.groundColor.rgb, pow(-height, 0.35));

    float dayFactor = smoothstep(-0.1, 0.15, sunDir.y);
    vec3 color = mix(artisticSky * 0.25, physicalSky, dayFactor);
    outColor = vec4(color, 1.0);
}
