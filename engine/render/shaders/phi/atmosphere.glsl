// Physically-based Rayleigh + Mie single-scattering atmospheric sky model
// inspired by UE5 SkyAtmosphere (Hillaire / Bruneton planetary raymarch).
//
// Usage:
//   #extension GL_GOOGLE_include_directive : require
//   #include "phi/atmosphere.glsl"

#ifndef PHI_ATMOSPHERE_GLSL
#define PHI_ATMOSPHERE_GLSL

const float PHI_PLANET_RADIUS = 6360e3;       // Earth radius (meters)
const float PHI_ATMOS_RADIUS = 6460e3;        // Top of atmosphere (100 km)
const float PHI_RAYLEIGH_SCALE_H = 8000.0;    // Rayleigh scale height (meters)
const float PHI_MIE_SCALE_H = 1200.0;         // Mie aerosol scale height (meters)
const vec3 PHI_BETA_RAYLEIGH = vec3(5.8e-6, 13.5e-6, 33.1e-6);
const vec3 PHI_BETA_MIE = vec3(21e-6);

// Returns (tNear, tFar) for ray-sphere intersection centered at origin.
vec2 phiRaySphereIntersect(vec3 ro, vec3 rd, float radius) {
    float b = dot(ro, rd);
    float c = dot(ro, ro) - radius * radius;
    float d = b * b - c;
    if (d < 0.0) {
        return vec2(1e9, -1e9);
    }
    float s = sqrt(d);
    return vec2(-b - s, -b + s);
}

// Evaluates physically-based Rayleigh + Mie atmospheric sky radiance along unit
// `viewDir` for unit `sunDir` (pointing toward the sun) and `sunRadiance`.
vec3 phiEvaluateSkyAtmosphere(vec3 viewDir, vec3 sunDir, vec3 sunRadiance, vec3 groundAlbedo) {
    vec3 rayOrigin = vec3(0.0, PHI_PLANET_RADIUS + 100.0, 0.0);
    vec2 atmosHit = phiRaySphereIntersect(rayOrigin, viewDir, PHI_ATMOS_RADIUS);
    if (atmosHit.y <= 0.0) {
        return vec3(0.0);
    }
    vec2 planetHit = phiRaySphereIntersect(rayOrigin, viewDir, PHI_PLANET_RADIUS);
    bool hitGround = planetHit.x > 0.0;
    float tMax = hitGround ? planetHit.x : atmosHit.y;
    float tMin = max(atmosHit.x, 0.0);

    const int kViewSamples = 12;
    const int kSunSamples = 4;
    float stepSize = (tMax - tMin) / float(kViewSamples);

    float cosTheta = dot(viewDir, sunDir);
    float phaseR = 0.05968310366 * (1.0 + cosTheta * cosTheta);  // 3 / (16 * pi) * (1 + cos^2)
    const float g = 0.76;
    float g2 = g * g;
    float phaseM = 0.11936620732 * ((1.0 - g2) * (1.0 + cosTheta * cosTheta)) /
                   ((2.0 + g2) * pow(max(1.0 + g2 - 2.0 * g * cosTheta, 1e-4), 1.5));

    vec3 totalR = vec3(0.0);
    vec3 totalM = vec3(0.0);
    float optDepthR = 0.0;
    float optDepthM = 0.0;

    for (int i = 0; i < kViewSamples; ++i) {
        float t = tMin + (float(i) + 0.5) * stepSize;
        vec3 samplePos = rayOrigin + viewDir * t;
        float altitude = max(length(samplePos) - PHI_PLANET_RADIUS, 0.0);

        float hr = exp(-altitude / PHI_RAYLEIGH_SCALE_H) * stepSize;
        float hm = exp(-altitude / PHI_MIE_SCALE_H) * stepSize;
        optDepthR += hr;
        optDepthM += hm;

        // Optical depth toward the sun.
        vec2 sunHit = phiRaySphereIntersect(samplePos, sunDir, PHI_ATMOS_RADIUS);
        float sunStep = max(sunHit.y, 0.0) / float(kSunSamples);
        float sunOptR = 0.0;
        float sunOptM = 0.0;
        bool occluded = false;
        for (int j = 0; j < kSunSamples; ++j) {
            vec3 sunPos = samplePos + sunDir * ((float(j) + 0.5) * sunStep);
            float sunAlt = length(sunPos) - PHI_PLANET_RADIUS;
            if (sunAlt < 0.0) {
                occluded = true;
                break;
            }
            sunOptR += exp(-sunAlt / PHI_RAYLEIGH_SCALE_H) * sunStep;
            sunOptM += exp(-sunAlt / PHI_MIE_SCALE_H) * sunStep;
        }
        if (!occluded) {
            vec3 tau = PHI_BETA_RAYLEIGH * (optDepthR + sunOptR) +
                       PHI_BETA_MIE * 1.1 * (optDepthM + sunOptM);
            vec3 transmittance = exp(-tau);
            totalR += transmittance * hr;
            totalM += transmittance * hm;
        }
    }

    vec3 skyColor = sunRadiance * (totalR * PHI_BETA_RAYLEIGH * phaseR + totalM * PHI_BETA_MIE * phaseM);

    // Transmitted solar disc above the horizon.
    if (!hitGround) {
        vec3 viewTransmittance = exp(-(PHI_BETA_RAYLEIGH * optDepthR + PHI_BETA_MIE * 1.1 * optDepthM));
        float sunDisc = smoothstep(0.9994, 0.99985, cosTheta);
        skyColor += sunRadiance * viewTransmittance * sunDisc * 12.0;
    } else {
        vec3 viewTransmittance = exp(-(PHI_BETA_RAYLEIGH * optDepthR + PHI_BETA_MIE * 1.1 * optDepthM));
        float sunElev = max(sunDir.y, 0.0);
        skyColor += groundAlbedo * sunRadiance * sunElev * 0.25 * viewTransmittance;
    }
    return max(skyColor, vec3(0.0));
}

#endif
