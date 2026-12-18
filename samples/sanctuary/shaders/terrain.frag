#version 450
#extension GL_GOOGLE_include_directive : require
#include "phi/frame_uniforms.glsl"
#include "phi/shadows.glsl"
#include "phi/relief.glsl"
#include "phi/environment.glsl"

// Splatmapped multi-layer tiled PBR terrain shader:
//   - Set 1, binding 0: Splat + Wetness map (R=moss, G=grass, B=pebbles/rock, A=wetness)
//   - Set 1, binding 1: Macro variation + AO (RGB=biome tint variation, A=macro AO)
//   - Set 1, bindings 2..5: Tiled 1024x1024 layer albedos (sRGB, A=micro AO)
//       0: Damp forest earth / humus & leaf litter
//       1: Velvety emerald woodland moss
//       2: Crisp meadow grass & woodland turf
//       3: Rounded wet river pebbles & stratified rock
//   - Set 1, bindings 6..9: Tiled 1024x1024 layer detail maps (Linear: RG=normal XY, B=roughness, A=height)
layout(set = 1, binding = 0) uniform sampler2D splatMap;
layout(set = 1, binding = 1) uniform sampler2D macroMap;

layout(set = 1, binding = 2) uniform sampler2D layerAlbedo0;
layout(set = 1, binding = 3) uniform sampler2D layerAlbedo1;
layout(set = 1, binding = 4) uniform sampler2D layerAlbedo2;
layout(set = 1, binding = 5) uniform sampler2D layerAlbedo3;

layout(set = 1, binding = 6) uniform sampler2D layerDetail0;
layout(set = 1, binding = 7) uniform sampler2D layerDetail1;
layout(set = 1, binding = 8) uniform sampler2D layerDetail2;
layout(set = 1, binding = 9) uniform sampler2D layerDetail3;

layout(push_constant) uniform TerrainConstants {
    vec4 tiling;  // x: closeTileScale, y: farTileScale, z: normalStrength, w: wetRoughness
} terrain;

layout(location = 0) in vec3 inWorldPos;
layout(location = 1) in vec3 inWorldNormal;
layout(location = 2) in vec2 inMacroUv;
layout(location = 3) in vec4 inWorldTangent;

layout(location = 0) out vec4 outColor;

float distributionGGXPi(float ndoth, float a2) {
    float denom = ndoth * ndoth * (a2 - 1.0) + 1.0;
    return a2 / max(denom * denom, 1e-7);
}

float visibilitySmithGGX(float ndotv, float ndotl, float a2) {
    float ggxV = ndotl * sqrt(ndotv * ndotv * (1.0 - a2) + a2);
    float ggxL = ndotv * sqrt(ndotl * ndotl * (1.0 - a2) + a2);
    return 0.5 / max(ggxV + ggxL, 1e-5);
}

vec3 fresnelSchlick(float vdoth, vec3 f0) {
    float f90 = clamp(dot(f0, vec3(50.0 * 0.33)), 0.0, 1.0);
    float t = 1.0 - vdoth;
    float t2 = t * t;
    return f0 + (vec3(f90) - f0) * (t2 * t2 * t);
}

vec3 shadePbr(vec3 diffuseColor, vec3 f0, float a2, vec3 normal, vec3 toCamera, vec3 toLight, vec3 radiance) {
    float ndotl = max(dot(normal, toLight), 0.0);
    if (ndotl <= 0.0) {
        return vec3(0.0);
    }
    float ndotv = max(dot(normal, toCamera), 1e-4);
    vec3 halfVector = normalize(toLight + toCamera);
    float ndoth = max(dot(normal, halfVector), 0.0);
    float vdoth = max(dot(toCamera, halfVector), 0.0);

    vec3 F = fresnelSchlick(vdoth, f0);
    float D = distributionGGXPi(ndoth, a2);
    float V = visibilitySmithGGX(ndotv, ndotl, a2);
    vec3 specular = D * V * F;
    vec3 diffuse = (vec3(1.0) - F) * diffuseColor;
    return radiance * (diffuse + specular) * ndotl;
}

float distanceFalloff(vec3 toLight, float range) {
    float distanceSquared = dot(toLight, toLight);
    float ratio = distanceSquared / (range * range);
    float window = clamp(1.0 - ratio * ratio, 0.0, 1.0);
    return window * window / max(distanceSquared, 1e-4);
}

void main() {
    vec3 geometric = normalize(inWorldNormal);
    vec3 toCameraVec = frame.cameraPosition.xyz - inWorldPos;
    float camDist = length(toCameraVec);
    vec3 toCamera = toCameraVec / max(camDist, 1e-4);

    vec4 splat = texture(splatMap, inMacroUv);
    vec4 macro = texture(macroMap, inMacroUv);

    // Base splat weights: 0=humus/earth, 1=moss, 2=grass, 3=pebbles/rock.
    float w1 = splat.r;
    float w2 = splat.g;
    float w3 = splat.b;
    // Expose damp rock/pebbles on steeper terrain slopes as well.
    float slope = 1.0 - clamp(geometric.y, 0.0, 1.0);
    w3 = max(w3, smoothstep(0.18, 0.42, slope) * 0.92);
    float wSum123 = w1 + w2 + w3;
    float w0 = max(1.0 - wSum123, 0.0);
    float normBase = w0 + wSum123;
    w0 /= max(normBase, 1e-4);
    w1 /= max(normBase, 1e-4);
    w2 /= max(normBase, 1e-4);
    w3 /= max(normBase, 1e-4);

    // High-frequency tiled UVs (~0.21 cm/texel near camera) + subtle rotated far-tile blend
    // to eliminate macro tiling artifacts on distant slopes.
    vec2 uvClose = inWorldPos.xz * terrain.tiling.x;
    vec2 dx = dFdx(uvClose), dy = dFdy(uvClose);
    float relief = (1.0-smoothstep(3.0,10.0,camDist))*smoothstep(0.55,0.9,geometric.y);
    if (relief > 0.01) {
        vec2 ray = toCamera.xz*0.009*relief/max(toCamera.y,0.27);
        if (w3 > 0.35) {
            uvClose = phiParallax(layerDetail3,vec4(0,0,0,1),uvClose*1.18,ray*1.18,dx*1.18,dy*1.18)/1.18;
        } else {
            uvClose = phiParallax(layerDetail0,vec4(0,0,0,1),uvClose,ray,dx,dy);
        }
    }
    const mat2 kFarRot = mat2(0.80, -0.60, 0.60, 0.80);
    vec2 uvFar = (kFarRot * inWorldPos.xz) * terrain.tiling.y;
    float farBlend = smoothstep(14.0, 42.0, camDist) * 0.55;

    // Sample only active layers to save texture bandwidth!
    vec4 a0 = vec4(0.0); vec4 d0 = vec4(0.5, 0.5, 0.8, 0.0);
    vec4 a1 = vec4(0.0); vec4 d1 = vec4(0.5, 0.5, 0.8, 0.0);
    vec4 a2 = vec4(0.0); vec4 d2 = vec4(0.5, 0.5, 0.8, 0.0);
    vec4 a3 = vec4(0.0); vec4 d3 = vec4(0.5, 0.5, 0.5, 0.0);

    if (w0 > 0.01) {
        a0 = texture(layerAlbedo0, uvClose);
        d0 = texture(layerDetail0, uvClose);
        if (farBlend > 0.01) {
            a0 = mix(a0, texture(layerAlbedo0, uvFar), farBlend);
            d0 = mix(d0, texture(layerDetail0, uvFar), farBlend * 0.65);
        }
    }
    if (w1 > 0.01) {
        a1 = texture(layerAlbedo1, uvClose * 1.12);
        d1 = texture(layerDetail1, uvClose * 1.12);
        if (farBlend > 0.01) {
            a1 = mix(a1, texture(layerAlbedo1, uvFar * 1.12), farBlend);
            d1 = mix(d1, texture(layerDetail1, uvFar * 1.12), farBlend * 0.65);
        }
    }
    if (w2 > 0.01) {
        a2 = texture(layerAlbedo2, uvClose * 0.92);
        d2 = texture(layerDetail2, uvClose * 0.92);
        if (farBlend > 0.01) {
            a2 = mix(a2, texture(layerAlbedo2, uvFar * 0.92), farBlend);
            d2 = mix(d2, texture(layerDetail2, uvFar * 0.92), farBlend * 0.65);
        }
    }
    if (w3 > 0.01) {
        a3 = texture(layerAlbedo3, uvClose * 1.18);
        d3 = texture(layerDetail3, uvClose * 1.18);
        if (slope > 0.08) {
            vec3 pos = inWorldPos * terrain.tiling.x * 1.18;
            vec3 weights = phiWeights(geometric);
            a3 = phiRock(layerAlbedo3,pos,weights);
            d3 = phiRock(layerDetail3,pos,weights);
        }
        if (farBlend > 0.01 && slope <= 0.08) {
            a3 = mix(a3, texture(layerAlbedo3, uvFar * 1.18), farBlend);
            d3 = mix(d3, texture(layerDetail3, uvFar * 1.18), farBlend * 0.65);
        }
    }

    // Height-based splat blending: crisp pebbles & moss cushions interlock sharply instead of mushy linear fades!
    float h0 = w0 > 0.01 ? (w0 + d0.a * 0.42) : -1.0;
    float h1 = w1 > 0.01 ? (w1 + d1.a * 0.42) : -1.0;
    float h2 = w2 > 0.01 ? (w2 + d2.a * 0.36) : -1.0;
    float h3 = w3 > 0.01 ? (w3 + d3.a * 0.48) : -1.0;
    float maxH = max(max(h0, h1), max(h2, h3));
    const float kDepth = 0.20;
    float b0 = max(h0 - (maxH - kDepth), 0.0) * step(0.01, w0);
    float b1 = max(h1 - (maxH - kDepth), 0.0) * step(0.01, w1);
    float b2 = max(h2 - (maxH - kDepth), 0.0) * step(0.01, w2);
    float b3 = max(h3 - (maxH - kDepth), 0.0) * step(0.01, w3);
    float bSum = max(b0 + b1 + b2 + b3, 1e-4);
    b0 /= bSum; b1 /= bSum; b2 /= bSum; b3 /= bSum;

    vec3 albedo = a0.rgb * b0 + a1.rgb * b1 + a2.rgb * b2 + a3.rgb * b3;
    float microAo = a0.a * b0 + a1.a * b1 + a2.a * b2 + a3.a * b3;
    vec2 normXY = (d0.rg * b0 + d1.rg * b1 + d2.rg * b2 + d3.rg * b3) * 2.0 - 1.0;
    float roughness = d0.b * b0 + d1.b * b1 + d2.b * b2 + d3.b * b3;
    float microH = d0.a * b0 + d1.a * b1 + d2.a * b2 + d3.a * b3;

    // Modulate with subtle macro biome tinting (centered at ~0.5 linear -> 0.72..1.28) to break repetition.
    vec3 macroTint = mix(vec3(0.76), vec3(1.26), macro.rgb);
    albedo *= macroTint;

    // Physical post-rain wetness: water gathers in micro-crevices, darkens porous soil/stone,
    // flattens pooled micro-normals, and drops roughness for glistening golden reflections!
    float wetness = clamp(splat.a + (1.0 - microH) * splat.a * 0.25, 0.0, 1.0);
    float pond = smoothstep(0.73,0.98,wetness-0.18*microH)*smoothstep(0.93,0.995,geometric.y);
    float absorbed = smoothstep(0.12,0.88,wetness+0.08*(1.0-microH));
    albedo *= mix(1.0,0.46,absorbed);
    normXY *= 1.0-pond*0.95;
    roughness = mix(roughness, terrain.tiling.w + 0.06 * microH, wetness * (1.0 - b1 * 0.35));
    float perceptualRoughness = mix(clamp(roughness, 0.05, 0.96),0.055,pond);

    // Reconstruct tangent-space normal and transform to world space.
    normXY *= 0.80 * terrain.tiling.z * mix(1.0, 0.62, wetness * smoothstep(0.55, 0.95, wetness));
    float normZ = sqrt(max(1.0 - dot(normXY, normXY), 0.04));
    vec3 tangent = inWorldTangent.xyz - geometric * dot(geometric, inWorldTangent.xyz);
    vec3 normal = geometric;
    if (dot(tangent, tangent) > 1e-12) {
        tangent = normalize(tangent);
        vec3 bitangent = cross(geometric, tangent) * inWorldTangent.w;
        normal = normalize(tangent * normXY.x + bitangent * normXY.y + geometric * normZ);
    }

    float ao = clamp(microAo * mix(0.65, 1.0, macro.a), 0.25, 1.0);
    float alpha = perceptualRoughness * perceptualRoughness;
    // Limit highlights from subpixel normal variations on damp gravel.
    // Flat puddles keep their sharp sky reflection.
    vec3 gx = dFdx(normal), gy = dFdy(normal);
    float variance = min(0.045, 0.18 * (dot(gx,gx) + dot(gy,gy)));
    float roughA2 = min(1.0, alpha * alpha + variance);
    perceptualRoughness = sqrt(sqrt(roughA2));
    // Wet surfaces have slightly elevated dielectric Fresnel reflectance.
    float specLevel = mix(0.50, 0.56, wetness);
    vec3 f0 = vec3(0.08 * specLevel);

    // SkyLight IBL + directional sun + 4-cascade CSM shadows.
    vec3 color = phiSkyLightIbl(albedo, f0, perceptualRoughness, 0.0, ao, normal, toCamera);
    vec3 toSun = normalize(-frame.lightDirection.xyz);
    float sunShadow = phiSunShadow(inWorldPos, geometric);
    vec3 sunRadiance = frame.lightColor.rgb * sunShadow;
    color += shadePbr(albedo, f0, roughA2, normal, toCamera, toSun, sunRadiance);

    // Forward+ clustered point lights.
    if (frame.clusterParams.z > 0.5) {
        float viewDepth = max(-(frame.view * vec4(inWorldPos, 1.0)).z, frame.clusterParams.x);
        uint xTile = clamp(uint(gl_FragCoord.x / max(frame.timeAndExtent.z, 1.0) * float(PHI_CLUSTER_X)),
                           0u, PHI_CLUSTER_X - 1u);
        uint yTile = clamp(uint(gl_FragCoord.y / max(frame.timeAndExtent.w, 1.0) * float(PHI_CLUSTER_Y)),
                           0u, PHI_CLUSTER_Y - 1u);
        uint zSlice = clamp(uint(log2(viewDepth / frame.clusterParams.x) * frame.clusterParams.w),
                            0u, PHI_CLUSTER_Z - 1u);
        uint clusterIdx = (zSlice * PHI_CLUSTER_Y + yTile) * PHI_CLUSTER_X + xTile;
        uint count = min(phiClusterLightCounts[clusterIdx], PHI_MAX_LIGHTS_PER_CLUSTER);
        uint baseOffset = clusterIdx * PHI_MAX_LIGHTS_PER_CLUSTER;
        for (uint k = 0u; k < count; ++k) {
            uint lightIdx = phiClusterLightIndices[baseOffset + k];
            vec4 posRange = phiClusteredLights[lightIdx].positionRange;
            vec3 toLight = posRange.xyz - inWorldPos;
            float attenuation = distanceFalloff(toLight, posRange.w);
            if (attenuation > 0.0) {
                color += shadePbr(albedo, f0, roughA2, normal, toCamera, normalize(toLight),
                                  phiClusteredLights[lightIdx].color.rgb * attenuation);
            }
        }
    }

    vec3 lit = phiApplyHeightFog(color, inWorldPos);
    outColor = vec4(lit, 1.0);
}
