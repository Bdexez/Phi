#ifndef PHI_RELIEF_GLSL
#define PHI_RELIEF_GLSL
// March from the top of a local height field, interpolate the last crossing.
// Use gradients of the undisplaced surface across divergent ray lengths.
vec2 phiParallax(sampler2D heights, vec4 channel, vec2 uv, vec2 ray, vec2 dx, vec2 dy) {
    float prev = 1.0-dot(textureGrad(heights,uv,dx,dy),channel);
    for (int i=1; i<=12; ++i) {
        float t = float(i)/12.0;
        float gap = 1.0-dot(textureGrad(heights,uv-ray*t,dx,dy),channel)-t;
        if (gap<=0.0) {
            float hit = t + gap / max(1e-6,prev-gap) / 12.0;
            return uv-ray*hit;
        }
        prev = gap;
    }
    return uv-ray;
}

vec3 phiWeights(vec3 n) {
    vec3 w = pow(abs(n),vec3(5));
    return w/max(dot(w,vec3(1)),1e-6);
}

vec4 phiRock(sampler2D tex, vec3 p, vec3 w) {
    return texture(tex,p.zy)*w.x + texture(tex,p.xz)*w.y + texture(tex,p.xy)*w.z;
}
#endif
