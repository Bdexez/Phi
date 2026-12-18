#version 450
#extension GL_GOOGLE_include_directive : require
#include "phi/frame_uniforms.glsl"
#include "phi/shadows.glsl"
#include "phi/relief.glsl"
#include "phi/environment.glsl"

layout(set = 1, binding = 0) uniform sampler2D albedoTexture;
layout(set = 1, binding = 1) uniform sampler2D normalTexture;             // tangent space, Y up
layout(set = 1, binding = 2) uniform sampler2D metallicRoughnessTexture;  // glTF: G=roughness, B=metallic
layout(set = 1, binding = 3) uniform sampler2D occlusionTexture;          // R=AO
layout(set = 1, binding = 4) uniform sampler2D emissiveTexture;           // sRGB RGB

layout(location = 0) in vec3 inWorldPosition;
layout(location = 1) in vec3 inWorldNormal;
layout(location = 2) in vec2 inUv;
layout(location = 3) flat in vec4 inBaseColor;
layout(location = 4) flat in vec4 inPbrParams;   // x: metallic, y: roughness, z: normalStrength, w: specular
layout(location = 5) flat in vec4 inEmissiveAo;  // rgb: emissive, w: occlusionStrength
layout(location = 6) in vec4 inWorldTangent;     // w: bitangent sign
layout(location = 7) flat in vec2 inAlphaSubsurface;  // x: alphaCutoff, y: subsurface translucency

layout(location = 0) out vec4 outColor;

// GGX / Trowbridge-Reitz normal distribution, scaled by PI to match
// PI-normalized engine light intensities (a unit light on a matte white
// surface head-on yields 1.0 linear radiance, matching UE5's artistic scale).
float distributionGGXPi(float ndoth, float a2) {
    float denom = ndoth * ndoth * (a2 - 1.0) + 1.0;
    return a2 / max(denom * denom, 1e-7);
}

// Height-correlated Smith-GGX visibility term: G / (4 * NdotV * NdotL)
// (Heitz 2014 / UE5 Vis_SmithJoint).
float visibilitySmithGGX(float ndotv, float ndotl, float a2) {
    float ggxV = ndotl * sqrt(ndotv * ndotv * (1.0 - a2) + a2);
    float ggxL = ndotv * sqrt(ndotl * ndotl * (1.0 - a2) + a2);
    return 0.5 / max(ggxV + ggxL, 1e-5);
}

// Schlick Fresnel with UE5 grazing micro-occlusion (F90 drops to 0 when F0 is 0).
vec3 fresnelSchlick(float vdoth, vec3 f0) {
    float f90 = clamp(dot(f0, vec3(50.0 * 0.33)), 0.0, 1.0);
    float t = 1.0 - vdoth;
    float t2 = t * t;
    return f0 + (vec3(f90) - f0) * (t2 * t2 * t);
}

// Cook-Torrance GGX response to one light, in linear space.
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

// Inverse-square falloff, windowed so it reaches zero at `range`.
float distanceFalloff(vec3 toLight, float range) {
    float distanceSquared = dot(toLight, toLight);
    float ratio = distanceSquared / (range * range);
    float window = clamp(1.0 - ratio * ratio, 0.0, 1.0);
    return window * window / max(distanceSquared, 1e-4);
}

void main() {
    vec3 toCamera = normalize(frame.cameraPosition.xyz - inWorldPosition);
    float faceSign = gl_FrontFacing ? 1.0 : -1.0;
    vec3 geometric = normalize(inWorldNormal) * faceSign;
    vec2 uv = inUv;
    vec2 dx = dFdx(uv), dy = dFdy(uv);
    float reliefShadow = 1.0;
    bool rock = inAlphaSubsurface.x < -2.5;
    vec3 p = inWorldPosition * 0.63;
    vec3 weights = phiWeights(geometric);
    if (!rock && inAlphaSubsurface.x < -1.5) {
        float strength = 0.014*(1.0-smoothstep(5.0,13.0,distance(inWorldPosition,frame.cameraPosition.xyz)));
        vec3 t = inWorldTangent.xyz - geometric*dot(geometric,inWorldTangent.xyz);
        if (strength > 0.0001 && dot(t,t)>1e-7) {
            t = normalize(t);
            vec3 b = cross(geometric,t)*inWorldTangent.w;
            vec2 ray = vec2(dot(toCamera,t),dot(toCamera,b))*strength/max(dot(toCamera,geometric),0.28);
            uv = phiParallax(metallicRoughnessTexture,vec4(1,0,0,0),uv,ray,dx,dy);
            vec3 sun = -frame.lightDirection.xyz;
            float nl = dot(sun,geometric);
            if (nl>0.0) {
                vec2 stepUV = vec2(dot(sun,t),dot(sun,b))*strength/(4.0*max(nl,0.2));
                float h = textureGrad(metallicRoughnessTexture,uv,dx,dy).r;
                for (int i=1;i<=3;++i) {
                    float obstacle = textureGrad(metallicRoughnessTexture,uv+float(i)*stepUV,dx,dy).r;
                    reliefShadow -= 0.16*smoothstep(0.0,0.18,obstacle-h-float(i)*0.25);
                }
            }
        }
    }
    vec4 albedo = (rock ? phiRock(albedoTexture,p,weights) : textureGrad(albedoTexture,uv,dx,dy)) * inBaseColor;
    if (inAlphaSubsurface.x >= 0.0 && albedo.a < inAlphaSubsurface.x) {
        discard;
    }

    // Tangent-space normal map, applied on the interpolated surface frame.
    // Back faces of double-sided materials flip the geometric normal.
    vec3 normal = geometric;
    if (rock && abs(inPbrParams.z)>1e-4) {
        vec2 x = texture(normalTexture,p.zy).xy*2.0-1.0;
        vec2 y = texture(normalTexture,p.xz).xy*2.0-1.0;
        vec2 z = texture(normalTexture,p.xy).xy*2.0-1.0;
        vec3 slope = weights.x*vec3(0,x.y,x.x)+weights.y*vec3(y.x,0,y.y)+weights.z*vec3(z,0);
        normal = normalize(geometric + (slope-geometric*dot(slope,geometric))*inPbrParams.z);
    } else if (abs(inPbrParams.z) > 1e-4) {
        vec3 tangent = inWorldTangent.xyz - geometric * dot(geometric, inWorldTangent.xyz);
        if (dot(tangent, tangent) > 1e-12) {
            vec3 bumped = textureGrad(normalTexture,uv,dx,dy).xyz * 2.0 - 1.0;
            bumped.xy *= inPbrParams.z;
            tangent = normalize(tangent);
            vec3 bitangent = cross(geometric, tangent) * inWorldTangent.w;
            normal = normalize(tangent * bumped.x + bitangent * bumped.y + geometric * bumped.z);
        }
    }
    // Sample PBR material maps (skip unused occlusion / emissive taps).
    vec4 mrSample = (rock ? phiRock(metallicRoughnessTexture,p,weights) : textureGrad(metallicRoughnessTexture,uv,dx,dy));
    float metallic = clamp(inPbrParams.x * mrSample.b, 0.0, 1.0);
    float perceptualRoughness = clamp(inPbrParams.y * mrSample.g, 0.045, 1.0);
    float alpha = perceptualRoughness * perceptualRoughness;
    float a2 = alpha * alpha;
    float ao = inEmissiveAo.w > 1e-4 ? mix(1.0, (rock ? phiRock(occlusionTexture,p,weights) : textureGrad(occlusionTexture,uv,dx,dy)).r, inEmissiveAo.w) : 1.0;
    vec3 emissive = dot(inEmissiveAo.rgb, inEmissiveAo.rgb) > 1e-8
                        ? inEmissiveAo.rgb * texture(emissiveTexture, inUv).rgb
                        : vec3(0.0);

    // UE5 ComputeF0: dielectric reflectance is 0.08 * Specular (0.04 at default 0.5).
    vec3 f0 = mix(vec3(0.08 * inPbrParams.w), albedo.rgb, metallic);
    vec3 diffuseColor = albedo.rgb * (1.0 - metallic);

    // Indirect environment lighting (SkyLight IBL when active, else flat ambient).
    vec3 color = phiSkyLightIbl(diffuseColor, f0, perceptualRoughness, metallic, ao, normal, toCamera);

    // Directional sun light + cascaded shadow maps.
    vec3 toSun = normalize(-frame.lightDirection.xyz);
    float sunShadow = phiSunShadow(inWorldPosition, geometric) * reliefShadow;
    vec3 sunRadiance = frame.lightColor.rgb * sunShadow;
    color += shadePbr(diffuseColor, f0, a2, normal, toCamera, toSun, sunRadiance);

    // Foliage / thin-surface subsurface translucency (view-dependent backlit glow + soft wrap).
    float subsurface = inAlphaSubsurface.y;
    if (subsurface > 0.001) {
        vec3 backDir = normalize(toSun + normal * 0.45);
        float backScatter = pow(clamp(dot(toCamera, -backDir), 0.0, 1.0), 3.5);
        float wrap = max(0.0, (-dot(normal, toSun) * 0.6 + 0.4));
        vec3 transmissionTint = pow(max(diffuseColor, vec3(0.001)), vec3(0.85)) * vec3(1.18, 1.25, 0.65);
        color += transmissionTint * sunRadiance * subsurface * (backScatter * 1.15 + wrap * 0.22);
    }

    // Point lights via Forward+ 3D froxel cluster grid (up to 1024 dynamic lights).
    if (frame.clusterParams.z > 0.5) {
        float viewDepth = max(-(frame.view * vec4(inWorldPosition, 1.0)).z, frame.clusterParams.x);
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
            vec3 toLight = posRange.xyz - inWorldPosition;
            float attenuation = distanceFalloff(toLight, posRange.w);
            if (attenuation > 0.0) {
                color += shadePbr(diffuseColor, f0, a2, normal, toCamera, normalize(toLight),
                                  phiClusteredLights[lightIdx].color.rgb * attenuation);
            }
        }
    }

    // Spot lights + spot shadows.
    int spotLights = int(frame.pointLightCount.y);
    for (int i = 0; i < spotLights; ++i) {
        vec3 toLight = frame.spotLightPositions[i].xyz - inWorldPosition;
        vec3 direction = normalize(toLight);
        // Smooth edge between the inner and outer cones.
        float cone = smoothstep(frame.spotLightDirections[i].w, frame.spotLightColors[i].w,
                                dot(-direction, frame.spotLightDirections[i].xyz));
        float attenuation = cone * distanceFalloff(toLight, frame.spotLightPositions[i].w);
        if (attenuation > 0.0) {
            attenuation *= phiSpotShadow(i, inWorldPosition, geometric);
        }
        if (attenuation > 0.0) {
            color += shadePbr(diffuseColor, f0, a2, normal, toCamera, direction,
                              frame.spotLightColors[i].rgb * attenuation);
        }
    }
    vec3 lit = phiApplyHeightFog(color + emissive, inWorldPosition);
    // Alpha-masked cutouts that survive discard are fully opaque; blended materials keep albedo.a.
    float outAlpha = inAlphaSubsurface.x >= 0.0 ? 1.0 : albedo.a;
    outColor = vec4(lit, outAlpha);
}
