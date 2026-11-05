#version 450

layout(set = 1, binding = 0) uniform sampler2D albedoTexture;

layout(location = 0) in vec2 inUv;
layout(location = 1) flat in float inBaseAlpha;
layout(location = 2) flat in float inAlphaCutoff;

void main() {
    float alpha = texture(albedoTexture, inUv).a * inBaseAlpha;
    if (alpha < inAlphaCutoff) {
        discard;
    }
}
