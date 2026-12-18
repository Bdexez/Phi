#version 450
#extension GL_GOOGLE_include_directive : require
#include "phi/cube.glsl"
layout(location=0) in vec2 inNdc;
layout(location=0) out vec4 result;
layout(set=0,binding=0) uniform sampler2D radiance;
const uint count = 64;
vec3 sampleSky(vec3 d) { return textureLod(radiance,cubeAddress(d)/vec2(6,1),0).rgb; }
float smith(float n, float k) { return n / (n*(1-k)+k); }

void main() {
    vec2 cell = (inNdc*0.5+0.5)*vec2(6,7);
    int band = int(floor(cell.y));
    bool lut = band == 6;
    if (lut && cell.x >= 1.0) { result = vec4(0); return; }
    vec3 n = lut ? vec3(0,0,1) : cubeDirection(cell);
    if (band==0) { result=vec4(sampleSky(n),1); return; }
    float rough = lut ? fract(cell.y) : min(1.0,float(band)/4.0);
    float nv = lut ? max(0.001,cell.x) : 1.0;
    vec3 v = vec3(sqrt(max(0.0,1.0-nv*nv)),0,nv);
    vec3 x = normalize(cross(abs(n.z)<0.99 ? vec3(0,0,1) : vec3(1,0,0),n));
    mat3 basis = mat3(x,cross(n,x),n);
    vec3 total = vec3(0);
    float weight = 0;
    float alpha = rough*rough;
    for (uint i=0; i<count; ++i) {
        float phi = 6.2831853 * float(i)/float(count);
        float u = float(bitfieldReverse(i))*2.3283064365386963e-10;
        float z = sqrt((1.0-u)/(1.0+(alpha*alpha-1.0)*u));
        vec3 h = vec3(vec2(cos(phi),sin(phi))*sqrt(max(0.0,1.0-z*z)),z);
        // Diffuse uses cosine-weighted directions; specular samples GGX half vectors.
        vec3 l = band==5 ? h : reflect(-v,h);
        if (l.z<=0) continue;
        if (lut) {
            float vh = max(dot(v,h),0.0);
            float k = alpha * 0.5;
            float visibility = smith(nv,k)*smith(l.z,k)*vh / max(nv*h.z,1e-5);
            float f = pow(max(1.0-vh,0.0),5.0);
            total.rg += vec2(1.0-f,f)*visibility;
        } else {
            float w = band==5 ? 1.0 : l.z;
            total += sampleSky(basis*l)*w;
            weight += w;
        }
    }
    result = vec4(total/(lut ? float(count) : max(weight,1e-5)),1);
}
