#version 450

layout(location = 0) in vec2 vUv;
layout(location = 1) in vec4 vColor;

layout(location = 0) out vec4 outColor;

void main() {
    float r2 = dot(vUv, vUv);
    if (r2 > 1.0) {
        discard;
    }
    float falloff = 1.0 - r2;
    float alpha = falloff * falloff * vColor.a;
    outColor = vec4(vColor.rgb, alpha);
}
