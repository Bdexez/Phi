#version 450
#extension GL_GOOGLE_include_directive : require
#include "sky.glsl"
#include "phi/cube.glsl"
void main() {
    vec3 dir = cubeDirection((inNdc*0.5+0.5)*vec2(6,1));
    vec3 radiance = mix(frame.skyGround.rgb, skyRadiance(dir), smoothstep(-0.16,0.01,dir.y));
    outColor = vec4(min(radiance,vec3(6)),1);
}
