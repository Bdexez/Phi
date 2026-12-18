#version 450
#extension GL_GOOGLE_include_directive : require
#include "phi/frame_uniforms.glsl"

// Half-resolution horizon integration, contact rays and scattering (with
// Interleaved Gradient Noise rotation and depth-edge normal reconstruction).
layout(set = 1, binding = 0) uniform sampler2D depthTexture;

layout(push_constant) uniform SsaoConstants {
    vec4 params;  // x: radius, y: bias, z: 1/depthWidth, w: 1/depthHeight
} ssao;

layout(location = 0) out vec4 outAo;

const float kTwoPi = 6.28318530718;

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

float interleavedGradientNoise(vec2 pixel) {
    return fract(52.9829189 * fract(dot(pixel, vec2(0.06711056, 0.00583715))));
}

// One comparison per segment, using the same atlas and matrices as the PBR pass.
float shaft(vec3 ray, float noise) {
    if ((int(frame.shadowParams.w) & 1) == 0 || frame.shadowParams.x == 0.0 ||
        frame.fogColor.w <= 0.0 || dot(frame.fogSunColor.rgb, vec3(1)) <= 0.0) return 0.0;
    float stepLen = min(length(ray), 40.0) / 16.0;
    vec3 dir = transpose(mat3(frame.view)) * normalize(ray);
    float sum = 0.0;
    float transmittance = 1.0;
    for (int i = 0; i < 16; ++i) {
        float t = (float(i) + noise) * stepLen;
        vec3 p = frame.cameraPosition.xyz + dir * t;
        float z = -normalize(ray).z * t;
        int c = int(z > frame.cascadeSplits.x) + int(z > frame.cascadeSplits.y) + int(z > frame.cascadeSplits.z);
        if (z > frame.cascadeSplits.w) break;
        vec3 q = (frame.shadowCascades[c] * vec4(p,1)).xyz;
        if (any(greaterThan(abs(q.xy), vec2(0.999))) || q.z < 0.0 || q.z > 1.0) continue;
        vec2 uv = (q.xy * 0.5 + 0.5 + vec2(c,0)) * vec2(0.25,0.5);
        float lit = textureLod(phiShadowMap, vec3(uv, q.z - frame.cascadeBiases[c].x), 0.0);
        float density = frame.fogColor.w * exp(clamp((frame.fogParams.y - p.y)*frame.fogParams.x, -6.0, 1.0));
        float scatter = 1.0 - exp(-stepLen * density);
        sum += lit * scatter * transmittance;
        transmittance *= 1.0 - scatter;
    }
    float mu = max(0.0, -dot(dir, frame.lightDirection.xyz));
    return sum * (0.32 + 3.8 * pow(mu, 5.0)) * frame.fogSunColor.r;
}

float contacts(vec3 pos, vec3 n, float noise) {
    if ((int(frame.shadowParams.w) & 2) == 0 || frame.shadowParams.x == 0.0 || pos.z < -32.0) return 1.0;
    vec3 light = mat3(frame.view) * -frame.lightDirection.xyz;
    if (dot(n, light) < 0.03) return 1.0;
    for (int i = 0; i < 10; ++i) {
        float dist = (float(i) + 0.5 + noise) * 0.035;
        vec3 v = pos + n * 0.012 + light * dist;
        vec4 clip = frame.projection * vec4(v,1);
        vec2 uv = clip.xy / max(clip.w, 1e-5) * 0.5 + 0.5;
        if (any(greaterThan(abs(uv - 0.5), vec2(0.5)))) break;
        float dz = reconstructViewPos(uv, textureLod(depthTexture,uv,0).r).z - v.z;
        if (dz > 0.016 && dz < 0.095) return 0.56 + dist;
    }
    return 1.0;
}

void main() {
    vec2 uv = gl_FragCoord.xy / ceil(frame.timeAndExtent.zw * 0.5);
    float depth = texture(depthTexture, uv).r;
    float noise = interleavedGradientNoise(gl_FragCoord.xy);
    float rays = shaft(reconstructViewPos(uv, min(depth, 0.99999)), noise);
    if (depth >= 0.99999) {
        outAo = vec4(1,1,rays,1);
        return;
    }
    vec3 viewPos = reconstructViewPos(uv, depth);
    vec2 texel = ssao.params.zw;

    // Edge-preserving normal reconstruction from closest depth neighbors.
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
    if (dot(normal, -viewPos) < 0.0) {
        normal = -normal;
    }

    // Project the normal onto three slices through the eye and integrate
    // cos(theta - n) * abs(sin(theta)) between the two visible horizons.
    vec3 eye = normalize(-viewPos);
    float radius = ssao.params.x;
    float pixelRadius = max(3.0, 0.5 * abs(frame.projection[1][1]) * radius /
                            (texel.y * max(0.01, (frame.projection * vec4(viewPos, 1)).w)));
    float visibility = 0.0;
    for (int k = 0; k < 3; ++k) {
        float angle = (float(k) + noise) * kTwoPi / 6.0;
        vec2 dir = vec2(cos(angle), sin(angle));
        vec3 axis = normalize(cross(eye, vec3(dir.x, -dir.y, 0)));
        vec3 tangent = cross(axis, eye);
        vec3 projected = normal - axis * dot(normal,axis);
        float len = max(1e-5, length(projected));
        float cosN = clamp(dot(projected,eye) / len, 0.0, 1.0);
        float n = acos(cosN) * sign(dot(projected,tangent));
        for (int side = -1; side <= 1; side += 2) {
            float horizon = -1.0;
            for (int stepNo = 0; stepNo < 4; ++stepNo) {
                float t = (float(stepNo) + 0.55 + 0.4*noise) * 0.25;
                vec2 at = uv + round(dir * float(side) * (1.0 + t*t*pixelRadius)) * texel;
                if (any(greaterThan(abs(at - 0.5), vec2(0.5)))) continue;
                vec3 delta = reconstructViewPos(at, textureLod(depthTexture,at,0).r) - viewPos;
                float r2 = max(dot(delta,delta), 1e-8);
                float h = (dot(delta,eye) - ssao.params.y*0.25) * inversesqrt(r2);
                horizon = max(horizon, mix(h, -1.0, smoothstep(0.15,1.0,r2/(radius*radius))));
            }
            float h = n + float(side) * clamp(acos(clamp(horizon,-1.0,1.0))-float(side)*n, -1.5707963, 1.5707963);
            visibility += len * (cosN + 2.0*h*sin(n) - cos(2.0*h - n)) * 0.25;
        }
    }
    float ao = clamp(visibility / 3.0, 0.0, 1.0);
    outAo = vec4(ao*ao, contacts(viewPos,normal,noise), rays, 1);
}
