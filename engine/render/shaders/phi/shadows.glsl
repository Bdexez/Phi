// Sun and spot light shadows, for shaders that include frame_uniforms.glsl.
//
// Usage:
//   #include "phi/frame_uniforms.glsl"
//   #include "phi/shadows.glsl"
//   float lit = phiSunShadow(worldPosition, normalize(worldNormal));
//   float spotLit = phiSpotShadow(spotIndex, worldPosition, normalize(worldNormal));

#ifndef PHI_SHADOWS_GLSL
#define PHI_SHADOWS_GLSL

// Rotate the Vogel disk independently per pixel. Clamp each bilinear
// footprint to its atlas cell, including the outer cascade transition.
float phiAtlasShadow(int cell, vec2 uv, float reference, float radius) {
    vec2 texel = frame.shadowParams.yz;
    vec2 size = vec2(0.25, 0.5);
    vec2 corner = vec2(cell % 4, cell / 4) * size;
    float angle = 6.2831853 * fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
    vec2 dir = vec2(cos(angle), sin(angle));
    mat2 rotate = mat2(-0.737369, 0.67549, -0.67549, -0.737369);
    float sum = 0.0;
    for (int i = 0; i < 8; ++i) {
        vec2 tap = corner + uv * size + dir * (radius * sqrt((float(i)+0.5)/8.0)) * texel;
        tap = clamp(tap, corner + 0.5*texel, corner + size - 0.5*texel);
        sum += textureLod(phiShadowMap, vec3(tap, reference), 0.0);
        dir = rotate * dir;
    }
    return sum * 0.125;
}

// Shadow from one cascade: 1 where the sun reaches `position`, 0 in full
// shadow; 1 outside the cascade's volume.
float phiCascadeShadow(int cascade, vec3 position, vec3 normal) {
    // Offsetting along the normal keeps surfaces from shadowing themselves.
    vec4 bias = frame.cascadeBiases[cascade];
    vec4 clip = frame.shadowCascades[cascade] * vec4(position + normal * bias.y, 1.0);
    vec3 ndc = clip.xyz / clip.w;
    vec2 uv = ndc.xy * 0.5 + 0.5;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0))) || ndc.z > 1.0) {
        return 1.0;
    }
    float radius = 1.15 + 1.3 * smoothstep(1.0, 40.0, distance(position, frame.cameraPosition.xyz));
    return phiAtlasShadow(cascade, uv, ndc.z - bias.x, radius);
}

// Shadow of spot light `spot` at `position`: 1 lit (or no shadow for this
// light), 0 in full shadow.
float phiSpotShadow(int spot, vec3 position, vec3 normal) {
    vec4 params = frame.spotShadowParams[spot];
    if (params.x < 0.0) {
        return 1.0;
    }
    int index = int(params.x);
    // Texels grow with the distance to the light, and so does the offset.
    float distance = length(frame.spotLightPositions[spot].xyz - position);
    vec4 clip = frame.spotShadows[index] * vec4(position + normal * (params.z * distance), 1.0);
    if (clip.w <= 0.0) {
        return 1.0;
    }
    vec3 ndc = clip.xyz / clip.w;
    vec2 uv = ndc.xy * 0.5 + 0.5;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0))) || ndc.z > 1.0) {
        return 1.0;
    }
    return phiAtlasShadow(PHI_SHADOW_CASCADES + index, uv, ndc.z - params.y, 1.45);
}

// 1 where the sun reaches `position`, 0 in full shadow. The nearest cascade
// covering the point is used; over the last tenth of a cascade's range it
// blends into the next one, so the change of resolution leaves no seam, and
// the last one fades out toward the shadow distance instead of ending in a
// line.
float phiSunShadow(vec3 position, vec3 normal) {
    if (frame.shadowParams.x == 0.0) {
        return 1.0;
    }
    float viewDepth = -(frame.view * vec4(position, 1.0)).z;
    int cascade = 0;
    while (cascade < PHI_SHADOW_CASCADES && viewDepth > frame.cascadeSplits[cascade]) {
        ++cascade;
    }
    if (cascade == PHI_SHADOW_CASCADES) {
        return 1.0;  // beyond the shadow distance
    }

    float shadow = phiCascadeShadow(cascade, position, normal);
    float near = cascade == 0 ? 0.0 : frame.cascadeSplits[cascade - 1];
    float far = frame.cascadeSplits[cascade];
    float band = (far - near) * 0.1;
    float blend = clamp((viewDepth - (far - band)) / max(band, 1e-4), 0.0, 1.0);
    if (blend > 0.0) {
        float next = cascade + 1 < PHI_SHADOW_CASCADES ? phiCascadeShadow(cascade + 1, position, normal) : 1.0;
        shadow = mix(shadow, next, blend);
    }
    return shadow;
}

#endif
