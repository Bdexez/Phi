#include "phi/frame_uniforms.glsl"
#include "phi/shadows.glsl"
#include "phi/environment.glsl"

#ifdef REFRACTION
layout(set=1, binding=0) uniform sampler2D opaqueScene;
#endif

layout(push_constant) uniform WaterConstants {
    vec4 params;  // x: rippleStrength, y: flowSpeed, z: clarity, w: rainDripIntensity
} water;

layout(location = 0) in vec3 inWorldPos;
layout(location = 1) in vec2 inFlowDir;
layout(location = 2) in vec3 inWaterParams;  // x: depth (m), y: isPuddle (0..1), z: foamHint (0..1)

layout(location = 0) out vec4 outColor;

float hash21(vec2 p) {
    p = fract(p * vec2(127.1, 311.7));
    p += dot(p, p + 34.53);
    return fract(p.x * p.y);
}

float noise2(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(hash21(i), hash21(i + vec2(1.0, 0.0)), f.x),
               mix(hash21(i + vec2(0.0, 1.0)), hash21(i + vec2(1.0, 1.0)), f.x), f.y);
}

// Analytical multi-octave ripple height for stream & post-rain puddles (flow basis hoisted).
float waterHeight(vec2 xz, vec2 flowDir, vec2 flowPerp, float t, float isPuddle) {
    float speed = water.params.y;
    float h = 0.0;
    float streamAmt = 1.0 - isPuddle;
    if (streamAmt > 0.01) {
        vec2 uvFlow = vec2(dot(xz, flowPerp), dot(xz, flowDir));
        h += (noise2(uvFlow * vec2(2.6, 1.7) - vec2(0.0, t * 1.15 * speed)) - 0.5) * 0.52;
        h += (noise2(uvFlow * vec2(5.4, 3.8) - vec2(t * 0.25, t * 1.95 * speed)) - 0.5) * 0.28;
        h += (noise2(uvFlow * vec2(11.5, 9.2) + vec2(t * 0.4, -t * 2.8 * speed)) - 0.5) * 0.16;
        h *= streamAmt;
    }

    // Post-rain puddles: glassy mirror with micro breeze ripples and occasional tree-drip rings.
    if (isPuddle > 0.01) {
        float breeze = (noise2(xz * 5.2 + vec2(t * 0.28, -t * 0.22)) - 0.5) * 0.14;
        vec2 cell = floor(xz * 1.45);
        vec2 local = fract(xz * 1.45) - 0.5;
        float seed = hash21(cell);
        float phase = fract(t * 0.35 + seed * 7.3);
        float d = length(local);
        float ring = sin((d - phase * 0.45) * 52.0) * exp(-d * 9.0) * (1.0 - phase) *
                     smoothstep(0.0, 0.06, phase) * water.params.w;
        h += (breeze + ring * 0.35) * isPuddle;
    }
    return h;
}

float distributionGGXPi(float ndoth, float a2) {
    float denom = ndoth * ndoth * (a2 - 1.0) + 1.0;
    return a2 / max(denom * denom, 1e-7);
}

float visibilitySmithGGX(float ndotv, float ndotl, float a2) {
    float ggxV = ndotl * sqrt(ndotv * ndotv * (1.0 - a2) + a2);
    float ggxL = ndotv * sqrt(ndotl * ndotl * (1.0 - a2) + a2);
    return 0.5 / max(ggxV + ggxL, 1e-5);
}

void main() {
    float t = frame.timeAndExtent.x;
    float depth = max(inWaterParams.x, 0.005);
    float isPuddle = clamp(inWaterParams.y, 0.0, 1.0);
    float foamHint = clamp(inWaterParams.z, 0.0, 1.0);

    // Hoist flow basis once across the 3 finite-difference ripple samples.
    vec2 flowDir = length(inFlowDir) > 1e-4 ? normalize(inFlowDir) : vec2(0.4, 0.9);
    vec2 flowPerp = vec2(-flowDir.y, flowDir.x);

    // Smooth multi-scale finite-difference ripple normal (crisp liquid waves, zero faceting).
    float eps = 0.035;
    float hC = waterHeight(inWorldPos.xz, flowDir, flowPerp, t, isPuddle);
    float hX = waterHeight(inWorldPos.xz + vec2(eps, 0.0), flowDir, flowPerp, t, isPuddle);
    float hZ = waterHeight(inWorldPos.xz + vec2(0.0, eps), flowDir, flowPerp, t, isPuddle);
    float strength = water.params.x * mix(1.45, 0.30, isPuddle);
    vec3 normal = normalize(vec3((hC - hX) / eps * strength, 1.0, (hC - hZ) / eps * strength));

    vec3 toCamera = normalize(frame.cameraPosition.xyz - inWorldPos);
    vec3 toSun = normalize(-frame.lightDirection.xyz);
    float ndotv = max(dot(normal, toCamera), 1e-4);
    float sunShadow = phiSunShadow(inWorldPos, vec3(0.0, 1.0, 0.0));

    // Physically grounded Schlick Fresnel for clear woodland water (F0 = 0.02).
    // Keeps steep angles translucent so the mossy pebble bed shows through,
    // while grazing angles act as a rich dark mirror reflecting canopy & golden sky!
    float fresnel = 0.02 + 0.98 * pow(1.0 - ndotv, 5.0);
    fresnel = clamp(fresnel * mix(0.88, 1.05, isPuddle), 0.02, 0.92);

    // Rich golden-hour sky + woodland canopy reflection (luminous liquid mirror, never milky!).
    vec3 reflDir = reflect(-toCamera, normal);
    float roughness = mix(0.032, 0.012, isPuddle);
    vec3 skyRefl = phiSampleSkyEnvironment(reflDir, roughness) * (frame.skyHorizon.w * 1.05);
    float sunAlign = max(dot(reflDir, toSun), 0.0);
    skyRefl += frame.lightColor.rgb * (pow(sunAlign, 14.0) * 0.35 + pow(sunAlign, 90.0) * 1.65);

    // Lush dark emerald-gold woodland tree canopy reflection framing the edges of the stream.
    float canopyNoise = noise2(reflDir.xz * 4.2 + inWorldPos.xz * 0.10);
    float canopyDetail = noise2(reflDir.xz * 11.0 - inWorldPos.xz * 0.18);
    float canopyBand = smoothstep(0.00, 0.09, reflDir.y) * (1.0 - smoothstep(0.15, 0.50, reflDir.y));
    float skyOpening = smoothstep(0.05, 0.72, dot(normalize(vec3(reflDir.x, 0.0, reflDir.z)),
                                                  normalize(vec3(toSun.x, 0.0, toSun.z))));
    float canopyMask = canopyBand * smoothstep(0.32, 0.72, canopyNoise * 0.72 + canopyDetail * 0.28) *
                       (1.0 - skyOpening * 0.65);
    vec3 canopyColor = mix(vec3(0.014, 0.034, 0.015), vec3(0.11, 0.12, 0.034), canopyDetail * (0.45 + 0.55 * sunShadow));
    vec3 envRefl = mix(skyRefl, canopyColor, canopyMask * 0.68);
    envRefl *= mix(0.68, 1.0, sunShadow);

    // Underwater riverbed: mossy river stones, warm wet pebbles & refracted sunlit caustics.
    vec2 refractedXZ = inWorldPos.xz + normal.xz * min(depth * 0.55, 0.22);
    float pebble = noise2(refractedXZ * 8.5);
    float fine = noise2(refractedXZ * 24.0);
    vec3 stoneBed = mix(vec3(0.032, 0.028, 0.020), vec3(0.085, 0.072, 0.048), pebble * 0.7 + fine * 0.3);
    vec3 mossBed = vec3(0.028, 0.058, 0.018);
    vec3 bedAlbedo = mix(stoneBed, mossBed, smoothstep(0.45, 0.80, noise2(refractedXZ * 2.2)));
    // Puddles sit over darker damp forest humus / wet stone.
    bedAlbedo = mix(bedAlbedo, vec3(0.022, 0.020, 0.016), isPuddle * 0.75);

    // Subtle sunlit caustics dancing on the shallow stream bed.
    float caust1 = noise2(refractedXZ * 5.2 - inFlowDir * t * 1.4);
    float caust2 = noise2(refractedXZ * 7.8 + vec2(t * 0.9, -t * 1.1));
    float caustics = pow(clamp(1.0 - abs(caust1 - caust2) * 3.2, 0.0, 1.0), 3.0) *
                     (1.0 - isPuddle) * sunShadow * exp(-depth * 2.5);

    vec3 bedLit = bedAlbedo * (frame.skyHorizon.rgb * 0.22 +
                               frame.lightColor.rgb * (0.45 * sunShadow + caustics * 1.35));

    // Beer-Lambert optical absorption through clear woodland stream water.
#ifdef REFRACTION
    vec2 screen = gl_FragCoord.xy / frame.timeAndExtent.zw;
    float surfaceZ = -(frame.view * vec4(inWorldPos,1)).z;
    vec4 bed = texture(opaqueScene, screen);
    float gap = max(bed.a - surfaceZ, 0.0);
    vec2 distortion = (mat3(frame.view)*vec3(normal.x,0,normal.z)).xy * vec2(1,-1);
    vec2 offset = distortion * min(0.06, gap * 0.18 / max(surfaceZ,0.25));
    vec4 warped = texture(opaqueScene,screen + offset);
    // Reject foreground silhouettes and discontinuities at the banks.
    float valid = smoothstep(0.01,0.08,warped.a-surfaceZ) * (1.0-smoothstep(0.3,1.3,abs(warped.a-bed.a)));
    bed = mix(bed,warped,valid);
    depth = min(3.0, max(0.0,bed.a-surfaceZ));
    bedLit = mix(bedLit,bed.rgb,0.84);
#endif
    vec3 absorption = exp(-depth * water.params.z * vec3(2.8, 1.45, 1.95));
    vec3 deepTint = vec3(0.012, 0.028, 0.022) * (0.5 + 0.5 * sunShadow);
    vec3 refracted = mix(deepTint, bedLit, absorption);

    // Direct GGX sun specular sparkle on moving water ripples.
    vec3 sunSpec = vec3(0.0);
    float ndotl = max(dot(normal, toSun), 0.0);
    if (ndotl > 0.0 && sunShadow > 0.001) {
        vec3 H = normalize(toSun + toCamera);
        float ndoth = max(dot(normal, H), 0.0);
        float vdoth = max(dot(toCamera, H), 0.0);
        float alpha = roughness * roughness;
        float a2 = alpha * alpha;
        float F = 0.02 + 0.98 * pow(1.0 - vdoth, 5.0);
        float D = distributionGGXPi(ndoth, a2);
        float V = visibilitySmithGGX(ndotv, ndotl, a2);
        sunSpec = frame.lightColor.rgb * sunShadow * (D * V * F * ndotl) * 1.15;
    }

    // Soft shoreline edge darkening where water gets razor-thin (< 3cm) so puddles & banks blend seamlessly.
    float edgeWet = smoothstep(0.005, 0.045, depth);
    vec3 color = mix(bedLit * 0.75, mix(refracted, envRefl, fresnel) + sunSpec, edgeWet);

    // Subtle white-gold aerated ripple foam near stepping stones and fast shallow riffles.
    float foamNoise = noise2(inWorldPos.xz * 15.0 - inFlowDir * t * 1.8);
    float foam = smoothstep(0.50, 0.94, foamHint * (0.65 + 0.55 * foamNoise)) * (1.0 - isPuddle) * edgeWet;
    vec3 foamColor = vec3(0.62, 0.64, 0.60) * (frame.skyHorizon.rgb * 0.25 + frame.lightColor.rgb * sunShadow * 0.45);
    color = mix(color, foamColor, foam * 0.42);

    color = phiApplyHeightFog(color, inWorldPos);
    outColor = vec4(color, 1.0);
}
