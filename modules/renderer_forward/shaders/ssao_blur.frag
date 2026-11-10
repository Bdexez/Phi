#version 450

// Depth-aware bilateral blur for half-resolution SSAO.
layout(set = 0, binding = 0) uniform sampler2D ssaoRaw;
layout(set = 0, binding = 1) uniform sampler2D depthTexture;

layout(push_constant) uniform BlurConstants {
    vec4 texelSize;  // xy: 1 / ssaoExtent
} blur;

layout(location = 0) out float outAo;

void main() {
    vec2 uv = gl_FragCoord.xy * blur.texelSize.xy;
    float centerDepth = texture(depthTexture, uv).r;
    if (centerDepth >= 0.99999) {
        outAo = 1.0;
        return;
    }

    float sum = 0.0;
    float weightSum = 0.0;
    for (int y = -2; y <= 2; ++y) {
        for (int x = -2; x <= 2; ++x) {
            vec2 sampleUv = clamp(uv + vec2(x, y) * blur.texelSize.xy, vec2(0.0), vec2(1.0));
            float sampleAo = texture(ssaoRaw, sampleUv).r;
            float sampleDepth = texture(depthTexture, sampleUv).r;
            float spatial = exp(-float(x * x + y * y) * 0.18);
            float depthDiff = abs(sampleDepth - centerDepth);
            float bilateral = exp(-depthDiff * 2500.0);
            float w = spatial * bilateral;
            sum += sampleAo * w;
            weightSum += w;
        }
    }
    outAo = weightSum > 1e-5 ? (sum / weightSum) : texture(ssaoRaw, uv).r;
}
