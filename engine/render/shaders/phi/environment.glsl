// UE5-inspired SkyLight procedural IBL and ExponentialHeightFog utilities,
// for shaders that include phi/frame_uniforms.glsl.
//
// Usage:
//   #include "phi/frame_uniforms.glsl"
//   #include "phi/environment.glsl"

#ifndef PHI_ENVIRONMENT_GLSL
#define PHI_ENVIRONMENT_GLSL

#include "phi/cube.glsl"
layout(set=0,binding=5) uniform sampler2D phiEnvironment;
bool phiHasProbe() { return (int(frame.shadowParams.w) & 4) != 0; }
vec3 phiBand(vec3 dir, float band) {
    return textureLod(phiEnvironment,(cubeAddress(dir)+vec2(0,band))/vec2(6,7),0).rgb;
}

// Evaluates the analytical sky/ground hemisphere along a unit direction,
// blurred smoothly according to roughness in [0, 1].
vec3 phiSampleSkyEnvironment(vec3 direction, float roughness) {
    if (phiHasProbe()) {
        float level = clamp(roughness * 4.0,0.0,4.0);
        return mix(phiBand(direction,floor(level)),phiBand(direction,ceil(level)),fract(level));
    }
    float y = clamp(direction.y, -1.0, 1.0);
    // Sharp horizon gradient for smooth mirrors, softer hemisphere blend for rough surfaces.
    float skyExp = mix(0.45, 1.0, roughness);
    float groundExp = mix(0.35, 1.0, roughness);
    vec3 sharp = y >= 0.0
        ? mix(frame.skyHorizon.rgb, frame.skyZenith.rgb, pow(y, skyExp))
        : mix(frame.skyHorizon.rgb, frame.skyGround.rgb, pow(-y, groundExp));
    vec3 average = (frame.skyZenith.rgb + frame.skyHorizon.rgb * 2.0 + frame.skyGround.rgb) * 0.25;
    vec3 env = mix(sharp, average, roughness * roughness * 0.65);

    // Subtle sun lobe reflected in smooth surfaces.
    vec3 toSun = normalize(-frame.lightDirection.xyz);
    float sunDot = max(dot(direction, toSun), 0.0);
    float lobePower = mix(256.0, 4.0, roughness);
    float lobeScale = mix(0.35, 0.02, roughness);
    env += frame.lightColor.rgb * pow(sunDot, lobePower) * lobeScale;
    return env;
}

// Brian Karis (UE4/UE5) analytical split-sum environment BRDF approximation.
vec3 phiEnvBrdfApprox(vec3 specularColor, float roughness, float ndotv) {
    const vec4 c0 = vec4(-1.0, -0.0275, -0.572, 0.022);
    const vec4 c1 = vec4(1.0, 0.0425, 1.04, -0.04);
    vec4 r = roughness * c0 + c1;
    float a004 = min(r.x * r.x, exp2(-9.28 * ndotv)) * r.x + r.y;
    vec2 ab = vec2(-1.04, 1.04) * a004 + r.zw;
    // Grazing micro-occlusion when F0 is 0 (UE5 Specular = 0).
    float f90 = clamp(dot(specularColor, vec3(50.0 * 0.33)), 0.0, 1.0);
    return max(specularColor * ab.x + f90 * ab.y, vec3(0.0));
}

// Evaluates indirect diffuse + specular lighting from SkyLight (when active)
// or falls back to flat DirectionalLight::ambient.
vec3 phiSkyLightIbl(vec3 diffuseColor, vec3 f0, float roughness, float metallic, float ao,
                    vec3 normal, vec3 toCamera) {
    if (frame.skyGround.w < 0.5) {
        return (diffuseColor + f0 * (0.25 * metallic)) * frame.ambientColor.rgb * ao;
    }

    float ndotv = max(dot(normal, toCamera), 1e-4);
    vec3 envBrdf = phiEnvBrdfApprox(f0, roughness, ndotv);

    // Diffuse hemisphere irradiance from normal direction.
    float upFactor = normal.y * 0.5 + 0.5;
    vec3 lower = mix(frame.skyGround.rgb, frame.skyHorizon.rgb, clamp(upFactor * 2.0, 0.0, 1.0));
    vec3 upper = mix(frame.skyHorizon.rgb, frame.skyZenith.rgb, clamp((upFactor - 0.5) * 2.0, 0.0, 1.0));
    vec3 irradiance = mix(lower, upper, step(0.5, upFactor));
    if (phiHasProbe()) {
        irradiance = phiBand(normal,5);
        vec2 uv = (clamp(vec2(ndotv,roughness),0.0,1.0)*31.0+vec2(0.5,192.5))/vec2(192,224);
        vec2 brdf = textureLod(phiEnvironment,uv,0).rg;
        envBrdf = f0 * brdf.x + brdf.y;
    }
    vec3 kD = max(vec3(1.0) - envBrdf, vec3(0.0)) * (1.0 - metallic);
    vec3 diffuseIbl = kD * diffuseColor * irradiance * frame.skyZenith.w * ao;

    // Specular environment reflection along R, modulated by Lagarde specular AO.
    vec3 reflected = reflect(-toCamera, normal);
    vec3 prefiltered = phiSampleSkyEnvironment(reflected, roughness);
    float specAo = clamp(pow(ndotv + ao, exp2(-16.0 * roughness - 1.0)) - 1.0 + ao, 0.0, 1.0);
    vec3 specularIbl = prefiltered * envBrdf * frame.skyHorizon.w * specAo;

    return diffuseIbl + specularIbl;
}

// Analytical ExponentialHeightFog line integral (UE5 ExponentialHeightFog).
vec3 phiApplyHeightFog(vec3 color, vec3 worldPosition) {
    float density = frame.fogColor.w;
    if (density <= 0.0) {
        return color;
    }
    vec3 cameraToPoint = worldPosition - frame.cameraPosition.xyz;
    float distance = length(cameraToPoint);
    float startDistance = frame.fogParams.z;
    if (distance <= startDistance) {
        return color;
    }
    vec3 viewDir = cameraToPoint / max(distance, 1e-5);
    float effectiveDistance = distance - startDistance;
    float startY = frame.cameraPosition.y + viewDir.y * startDistance;
    float deltaY = viewDir.y * effectiveDistance;
    float falloff = frame.fogParams.x;
    float fogHeight = frame.fogParams.y;

    float heightExponent = clamp(falloff * (startY - fogHeight), -80.0, 80.0);
    float startDensity = density * exp(-heightExponent);

    float lineIntegral;
    float falloffDelta = falloff * deltaY;
    if (abs(falloffDelta) > 1e-4) {
        lineIntegral = startDensity * ((1.0 - exp(-clamp(falloffDelta, -80.0, 80.0))) / falloffDelta) * effectiveDistance;
    } else {
        lineIntegral = startDensity * effectiveDistance;
    }

    float fogAmount = clamp(1.0 - exp(-max(lineIntegral, 0.0)), 0.0, frame.fogParams.w);
    vec3 toSun = normalize(-frame.lightDirection.xyz);
    float sunFactor = pow(max(dot(viewDir, toSun), 0.0), max(frame.fogSunColor.w, 1.0));
    vec3 inscatter = frame.fogColor.rgb + frame.fogSunColor.rgb * sunFactor;
    return mix(color, inscatter, fogAmount);
}

#endif
