#version 450

// Maps the HDR scene color to the display range with UE5-style color grading,
// tone mapping (ACES / AgX / Reinhard / None), vignette, and chromatic aberration.
layout(push_constant) uniform TonemapConstants {
    vec4 settings;   // x: exposure, y: operator (0:none, 1:ACES, 2:AgX, 3:Reinhard), z: bloom, w: vignette
    vec4 grading;    // x: saturation, y: contrast, z: temperature, w: tint
    vec4 filterCA;   // rgb: colorFilter, w: chromaticAberration
    vec4 postExtra;  // x: ssaoIntensity, y: autoExposureEnabled (0 or 1), z: ssrIntensity, w: dofEnabled
    vec4 focus;      // projection [2][2], [3][2], focus distance and range in meters
} tonemap;

layout(set = 0, binding = 0) uniform sampler2D hdrScene;
layout(set = 0, binding = 1) uniform sampler2D bloom;  // half resolution
layout(set = 0, binding = 2) uniform sampler2D ssaoMap;  // half resolution R8Unorm
layout(std430, set = 0, binding = 3) readonly buffer ExposureBuffer {
    vec4 state;  // x: adaptedExposure, y: averageLuminance, z: initialized, w: targetExposure
} autoExposure;
layout(set = 0, binding = 4) uniform sampler2D ssrMap;  // half resolution RGBA16Float
layout(set = 0, binding = 5) uniform sampler2D dofMap;  // half resolution RGBA16Float (rgb=blur, a=CoC)

layout(set = 0, binding = 6) uniform sampler2D sceneDepth;
layout(location = 0) out vec4 outColor;

// ACES filmic curve, Narkowicz's fit: gentle toe, highlights roll off to
// white instead of clipping.
vec3 aces(vec3 x) {
    const float a = 2.51;
    const float b = 0.03;
    const float c = 2.43;
    const float d = 0.59;
    const float e = 0.14;
    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}

// AgX filmic tone mapping (Troy Sobotka / minimalist polynomial fit):
// desaturates intense highlights naturally without hue skew.
vec3 agxDefaultContrastApprox(vec3 x) {
    vec3 x2 = x * x;
    vec3 x4 = x2 * x2;
    return + 15.5     * x4 * x2
           - 40.14    * x4 * x
           + 31.96    * x4
           - 6.868    * x2 * x
           + 0.4298   * x2
           + 0.1191   * x
           - 0.00232;
}

vec3 agx(vec3 val) {
    const mat3 agxInset = mat3(
        0.842479062253094,  0.0423282422610123, 0.0423756549057051,
        0.0784335999999992, 0.878468636469772,  0.0784336,
        0.0792237451477643, 0.0791661274605434, 0.879142973793104);
    const mat3 agxOutset = mat3(
         1.19687900512017,   -0.0528968517574562, -0.0529716355144438,
        -0.0980208811401368,  1.15190312990417,   -0.0980434501171241,
        -0.0990297440797205, -0.0989611768448433,  1.15107367264116);
    const float minEv = -12.47393;
    const float maxEv = 4.026069;

    val = agxInset * max(val, vec3(1e-6));
    val = clamp(log2(val), minEv, maxEv);
    val = (val - minEv) / (maxEv - minEv);
    val = agxDefaultContrastApprox(val);
    val = agxOutset * val;
    // Outset lands in sRGB-encoded space; convert back to linear for sRGB RT output.
    val = clamp(val, 0.0, 1.0);
    return pow(val, vec3(2.2));
}

void main() {
    vec2 uv = gl_FragCoord.xy / vec2(textureSize(hdrScene, 0));
    vec4 hdr;
    if (tonemap.filterCA.w > 1e-5) {
        vec2 offset = (uv - vec2(0.5)) * tonemap.filterCA.w;
        float r = texture(hdrScene, clamp(uv + offset, vec2(0.0), vec2(1.0))).r;
        vec4 center = texture(hdrScene, uv);
        float b = texture(hdrScene, clamp(uv - offset, vec2(0.0), vec2(1.0))).b;
        hdr = vec4(r, center.g, b, center.a);
    } else {
        // Same size as the output: one texel per pixel, no filtering.
        hdr = texelFetch(hdrScene, ivec2(gl_FragCoord.xy), 0);
    }

    vec3 scene = mix(hdr.rgb, texture(bloom, uv).rgb, tonemap.settings.z);
    if (tonemap.postExtra.w > 0.5) {
        vec4 dof = texture(dofMap, uv);
        // The half-resolution blur can straddle a silhouette. Protect
        // in-focus pixels using their own depth, even for one-pixel details.
        float depth = texelFetch(sceneDepth, ivec2(gl_FragCoord.xy), 0).r;
        float distanceZ = tonemap.focus.y / min(depth + tonemap.focus.x, -1e-7);
        float offset = abs(distanceZ - tonemap.focus.z) / max(tonemap.focus.w, 0.05);
        scene = mix(scene, dof.rgb, min(dof.a, smoothstep(0.5, 1.0, offset)));
    }
    if (tonemap.postExtra.z > 1e-4) {
        vec4 ssr = texture(ssrMap, uv);
        scene += ssr.rgb * (ssr.a * tonemap.postExtra.z);
    }
    if (tonemap.postExtra.x > 1e-4) {
        vec3 effects = texture(ssaoMap, uv).rgb;
        scene *= mix(1.0, effects.r, tonemap.postExtra.x) * effects.g;
        scene += effects.b * vec3(1.0,0.66,0.30);
    }
    float effectiveExposure =
        tonemap.settings.x * (tonemap.postExtra.y > 0.5 ? autoExposure.state.x : 1.0);
    vec3 color = max(scene * effectiveExposure, vec3(0.0));

    // White balance (temperature & tint) and color filter.
    float temp = tonemap.grading.z;
    float tint = tonemap.grading.w;
    if (abs(temp) > 1e-4 || abs(tint) > 1e-4) {
        vec3 wb = vec3(1.0 + temp * 0.20 + tint * 0.06,
                       1.0 - tint * 0.12,
                       1.0 - temp * 0.20 + tint * 0.06);
        color *= max(wb, vec3(0.05));
    }
    color *= tonemap.filterCA.rgb;

    // Contrast around 18% mid-gray pivot.
    float contrast = tonemap.grading.y;
    if (abs(contrast - 1.0) > 1e-4) {
        color = vec3(0.18) * pow(max(color / 0.18, vec3(0.0)), vec3(contrast));
    }

    // Saturation (Rec.709 luminance).
    float saturation = tonemap.grading.x;
    if (abs(saturation - 1.0) > 1e-4) {
        float luma = dot(color, vec3(0.2126, 0.7152, 0.0722));
        color = max(mix(vec3(luma), color, saturation), vec3(0.0));
    }

    // Tone mapping operator.
    float op = tonemap.settings.y;
    if (op > 2.5) {
        color = color / (vec3(1.0) + color);  // Reinhard
    } else if (op > 1.5) {
        color = agx(color);
    } else if (op > 0.5) {
        color = aces(color);
    }

    // Filmic vignette.
    float vignette = tonemap.settings.w;
    if (vignette > 1e-4) {
        vec2 centered = uv * 2.0 - 1.0;
        float factor = clamp(1.0 - dot(centered, centered) * 0.5 * vignette, 0.0, 1.0);
        color *= factor;
    }

    // The output target is sRGB and always opaque display color.
    outColor = vec4(clamp(color, 0.0, 1.0), 1.0);
}
