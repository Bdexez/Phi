#version 450

// Fast approximate anti-aliasing (Timothy Lottes' FXAA) + optional Contrast
// Adaptive Sharpening (AMD FidelityFX CAS) in a single pass over the tone-mapped image.
layout(push_constant) uniform Constants {
    vec4 texel;  // xy: one texel in UV, z: CAS sharpen [0..1], w: FXAA enable (>0.5)
} constants;

layout(set = 0, binding = 0) uniform sampler2D image;

layout(location = 0) out vec4 outColor;

// Perceptual luma: the input is linear (sampled from an sRGB image).
float luma(vec3 color) {
    return sqrt(dot(color, vec3(0.299, 0.587, 0.114)));
}

void main() {
    vec2 uv = gl_FragCoord.xy * constants.texel.xy;
    vec4 center = texture(image, uv);
    vec3 color = center.rgb;

    if (constants.texel.w > 0.5) {
        float lumaM = luma(color);
        float lumaNW = luma(textureOffset(image, uv, ivec2(-1, -1)).rgb);
        float lumaNE = luma(textureOffset(image, uv, ivec2(1, -1)).rgb);
        float lumaSW = luma(textureOffset(image, uv, ivec2(-1, 1)).rgb);
        float lumaSE = luma(textureOffset(image, uv, ivec2(1, 1)).rgb);
        float lumaMin = min(lumaM, min(min(lumaNW, lumaNE), min(lumaSW, lumaSE)));
        float lumaMax = max(lumaM, max(max(lumaNW, lumaNE), max(lumaSW, lumaSE)));
        if (lumaMax - lumaMin >= max(0.0312, lumaMax * 0.125)) {
            // Edge direction, scaled so the blur reaches up to 8 texels along it.
            vec2 direction = vec2(-((lumaNW + lumaNE) - (lumaSW + lumaSE)),
                                  (lumaNW + lumaSW) - (lumaNE + lumaSE));
            float reduce = max((lumaNW + lumaNE + lumaSW + lumaSE) * 0.03125, 1.0 / 128.0);
            float scale = 1.0 / (min(abs(direction.x), abs(direction.y)) + reduce);
            direction = clamp(direction * scale, vec2(-8.0), vec2(8.0)) * constants.texel.xy;

            vec3 inner = 0.5 * (texture(image, uv + direction * (1.0 / 3.0 - 0.5)).rgb +
                                texture(image, uv + direction * (2.0 / 3.0 - 0.5)).rgb);
            vec3 outer = inner * 0.5 + 0.25 * (texture(image, uv - direction * 0.5).rgb +
                                               texture(image, uv + direction * 0.5).rgb);
            // The wider blur may cross into another edge: keep the narrow one then.
            float lumaOuter = luma(outer);
            color = (lumaOuter < lumaMin || lumaOuter > lumaMax) ? inner : outer;
        }
    }

    // Contrast Adaptive Sharpening (FidelityFX CAS) on the anti-aliased result.
    // Works in perceptual (sqrt) domain to avoid dark halos on high-contrast edges.
    float sharpen = constants.texel.z;
    if (sharpen > 0.001) {
        vec3 n = sqrt(max(textureOffset(image, uv, ivec2(0, -1)).rgb, vec3(0.0)));
        vec3 s = sqrt(max(textureOffset(image, uv, ivec2(0, 1)).rgb, vec3(0.0)));
        vec3 w = sqrt(max(textureOffset(image, uv, ivec2(-1, 0)).rgb, vec3(0.0)));
        vec3 e = sqrt(max(textureOffset(image, uv, ivec2(1, 0)).rgb, vec3(0.0)));
        vec3 c = sqrt(max(color, vec3(0.0)));

        vec3 mn = min(c, min(min(n, s), min(w, e)));
        vec3 mx = max(c, max(max(n, s), max(w, e)));
        // Adaptive sharpening weight: peaks on mid-contrast texture detail, backs off on hard edges.
        vec3 amp = clamp(min(mn, 1.0 - mx) / max(mx, vec3(1e-5)), vec3(0.0), vec3(1.0));
        amp = sqrt(amp);
        float peak = -mix(0.0, 0.14, sharpen);
        vec3 weight = amp * peak;
        vec3 sharpened = clamp(((n + s + w + e) * weight + c) / max(1.0 + 4.0 * weight, vec3(1e-4)),
                               vec3(0.0), vec3(1.0));
        color = sharpened * sharpened;
    }

    outColor = vec4(color, constants.texel.w < 0.0 ? 1.0 : center.a);
}
