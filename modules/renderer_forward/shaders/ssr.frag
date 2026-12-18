#version 450
#extension GL_GOOGLE_include_directive : require
#include "phi/frame_uniforms.glsl"

// Half-resolution Screen-Space Reflections (depth-buffer view-space raymarching
// with binary search refinement, Schlick Fresnel, and screen-edge fade).
layout(set = 1, binding = 0) uniform sampler2D hdrScene;
layout(set = 1, binding = 1) uniform sampler2D depthTexture;

layout(push_constant) uniform SsrConstants {
    vec4 params;  // x: maxDistance, y: thickness, z: 1/depthWidth, w: 1/depthHeight
} ssr;

layout(location = 0) out vec4 outReflection;

vec3 reconstructViewPos(vec2 uv, float depth) {
    if (frame.projection[2][3] < -0.5) {
        float viewZ = -frame.projection[3][2] / (depth + frame.projection[2][2]);
        vec2 ndc = uv * 2.0 - 1.0;
        float invNegZ = -viewZ;
        return vec3((ndc.x + frame.projection[2][0]) * invNegZ / frame.projection[0][0],
                    (ndc.y + frame.projection[2][1]) * invNegZ / frame.projection[1][1],
                    viewZ);
    }
    vec4 clip = vec4(uv * 2.0 - 1.0, depth, 1.0);
    vec4 world = frame.inverseViewProjection * clip;
    world.xyz /= world.w;
    return (frame.view * vec4(world.xyz, 1.0)).xyz;
}

void main() {
    vec2 uv = clamp(gl_FragCoord.xy * ssr.params.zw * 2.0, vec2(0.0), vec2(1.0));
    float depth = texture(depthTexture, uv).r;
    if (depth >= 0.99999) {
        outReflection = vec4(0.0);
        return;
    }

    vec3 viewPos = reconstructViewPos(uv, depth);
    vec2 texel = ssr.params.zw;

    // Edge-preserving view-space normal reconstruction from closest depth neighbors.
    float dL = texture(depthTexture, uv - vec2(texel.x, 0.0)).r;
    float dR = texture(depthTexture, uv + vec2(texel.x, 0.0)).r;
    float dU = texture(depthTexture, uv - vec2(0.0, texel.y)).r;
    float dD = texture(depthTexture, uv + vec2(0.0, texel.y)).r;

    vec3 pL = reconstructViewPos(uv - vec2(texel.x, 0.0), dL);
    vec3 pR = reconstructViewPos(uv + vec2(texel.x, 0.0), dR);
    vec3 pU = reconstructViewPos(uv - vec2(0.0, texel.y), dU);
    vec3 pD = reconstructViewPos(uv + vec2(0.0, texel.y), dD);

    vec3 dx = abs(pR.z - viewPos.z) < abs(viewPos.z - pL.z) ? (pR - viewPos) : (viewPos - pL);
    vec3 dy = abs(pD.z - viewPos.z) < abs(viewPos.z - pU.z) ? (pD - viewPos) : (viewPos - pU);
    vec3 normal = normalize(cross(dy, dx));
    vec3 viewDir = normalize(-viewPos);
    if (dot(normal, viewDir) < 0.0) {
        normal = -normal;
    }

    vec3 reflDir = normalize(reflect(-viewDir, normal));
    // Skip rays pointing sharply back toward the camera.
    if (reflDir.z > 0.65) {
        outReflection = vec4(0.0);
        return;
    }

    const int kSteps = 32;
    float maxDist = max(ssr.params.x, 1.0);
    float thickness = max(ssr.params.y, 0.05);
    float stepLen = maxDist / float(kSteps);

    vec3 origin = viewPos + normal * 0.03;
    vec3 rayPos = origin;
    vec3 prevPos = rayPos;
    bool hit = false;
    vec2 hitUv = vec2(0.0);
    float hitDist = 0.0;

    for (int i = 1; i <= kSteps; ++i) {
        prevPos = rayPos;
        rayPos = origin + reflDir * (float(i) * stepLen);
        if (rayPos.z >= -0.05) {
            break;
        }
        vec4 proj = frame.projection * vec4(rayPos, 1.0);
        if (proj.w <= 0.0) {
            break;
        }
        vec2 sampleUv = (proj.xy / proj.w) * 0.5 + 0.5;
        if (any(lessThan(sampleUv, vec2(0.0))) || any(greaterThan(sampleUv, vec2(1.0)))) {
            break;
        }
        float sampleDepth = texture(depthTexture, sampleUv).r;
        if (sampleDepth >= 0.99999) {
            continue;
        }
        vec3 scenePos = reconstructViewPos(sampleUv, sampleDepth);
        // View space looks down -Z: ray is behind the surface when rayPos.z <= scenePos.z.
        float delta = scenePos.z - rayPos.z;
        // The ray can cross a thin surface and end farther behind it than
        // thickness, especially for long rays. Test the swept depth interval,
        // then reject discontinuities against the original thickness.
        float sweptDepth = max(prevPos.z - rayPos.z, 0.0);
        if (delta > 0.0 && delta < thickness + sweptDepth) {
            float refinedDelta = delta;
            vec3 lo = prevPos;
            vec3 hi = rayPos;
            vec2 refinedUv = sampleUv;
            for (int b = 0; b < 4; ++b) {
                vec3 mid = 0.5 * (lo + hi);
                vec4 mp = frame.projection * vec4(mid, 1.0);
                vec2 mUv = (mp.xy / mp.w) * 0.5 + 0.5;
                float md = texture(depthTexture, clamp(mUv, vec2(0.0), vec2(1.0))).r;
                vec3 mScene = reconstructViewPos(mUv, md);
                if (mScene.z - mid.z > 0.0) {
                    hi = mid;
                    refinedUv = mUv;
                    refinedDelta = mScene.z - mid.z;
                } else {
                    lo = mid;
                }
            }
            if (refinedDelta > thickness) {
                continue;
            }
            hit = true;
            hitUv = clamp(refinedUv, vec2(0.0), vec2(1.0));
            hitDist = length(hi - origin);
            break;
        }
    }

    if (!hit) {
        outReflection = vec4(0.0);
        return;
    }

    vec2 edge = smoothstep(vec2(0.0), vec2(0.1), hitUv) * (1.0 - smoothstep(vec2(0.9), vec2(1.0), hitUv));
    float edgeFade = edge.x * edge.y;
    float distFade = 1.0 - smoothstep(maxDist * 0.65, maxDist, hitDist);
    float ndotv = clamp(dot(normal, viewDir), 0.0, 1.0);
    float fresnel = mix(0.25, 1.0, pow(1.0 - ndotv, 5.0));

    vec3 reflectedColor = texture(hdrScene, hitUv).rgb;
    float confidence = clamp(edgeFade * distFade * fresnel, 0.0, 1.0);
    outReflection = vec4(reflectedColor, confidence);
}
