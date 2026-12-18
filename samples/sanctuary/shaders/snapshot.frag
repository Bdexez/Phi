#version 450
#extension GL_GOOGLE_include_directive : require
#include "phi/frame_uniforms.glsl"
layout(set=1,binding=0) uniform sampler2D scene;
layout(set=1,binding=1) uniform sampler2D depth;
layout(location=0) out vec4 snapshot;
void main() {
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    float d = texelFetch(depth,pixel,0).r;
    float z = frame.projection[3][2] / (d+frame.projection[2][2]);
    snapshot = vec4(texelFetch(scene,pixel,0).rgb, clamp(z,0.0,65000.0));
}
