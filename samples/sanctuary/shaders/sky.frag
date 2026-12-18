#version 450
#extension GL_GOOGLE_include_directive : require
#include "sky.glsl"
void main() {
    vec4 farPoint = frame.inverseViewProjection * vec4(inNdc, 1.0, 1.0);
    vec3 dir = normalize(farPoint.xyz / farPoint.w - frame.cameraPosition.xyz);
    outColor = vec4(skyRadiance(dir),1);
}
