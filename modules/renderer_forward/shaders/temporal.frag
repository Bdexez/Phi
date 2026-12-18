#version 450
layout(set=0,binding=0) uniform sampler2D currentImage;
layout(set=0,binding=1) uniform sampler2D depthImage;
layout(set=1,binding=0) uniform sampler2D history;
layout(push_constant) uniform Constants { mat4 reprojection; vec4 params; } taa;
layout(location=0) out vec4 result;

vec3 toYCoCg(vec3 c) {
    return vec3(dot(c,vec3(0.25,0.5,0.25)), (c.r-c.b)*0.5, (2*c.g-c.r-c.b)*0.25);
}
vec3 toRGB(vec3 c) { return vec3(c.x+c.y-c.z,c.x+c.z,c.x-c.y-c.z); }
float encodeDepth(float d) { return log2(max(1.0-d, 1e-6)); }

void main() {
    ivec2 size = textureSize(currentImage,0);
    vec2 uv = gl_FragCoord.xy / vec2(size);
    vec2 sampleUv = uv + taa.params.xy;
    float depth = texture(depthImage,sampleUv).r;
    // Keep the jittered subpixel measurement. A fully bilinear undo of
    // jitter every frame irreversibly blurs stone joints and narrow leaves.
    vec3 native = texelFetch(currentImage,ivec2(gl_FragCoord.xy),0).rgb;
    vec3 current = toYCoCg(mix(native,texture(currentImage,sampleUv).rgb,0.25));
    vec4 prev = taa.reprojection * vec4(uv*2.0-1.0,depth,1);
    vec3 ndc = prev.xyz / max(prev.w,1e-6);
    vec2 oldUv = ndc.xy*0.5+0.5;
    result = vec4(toRGB(current),encodeDepth(depth));
    if (taa.params.z < 0.5 || prev.w <= 0 || any(greaterThan(abs(ndc.xy),vec2(1))) ||
        ndc.z < 0 || ndc.z > 1.00001) return;
    vec4 old = textureLod(history,oldUv,0);
    float dz = abs(old.a - encodeDepth(ndc.z));
    if (dz > 0.16) return;
    vec3 lo = current, hi = current;
    vec3 sum = vec3(0), sum2 = vec3(0);
    for (int y=-1; y<=1; ++y) for (int x=-1; x<=1; ++x) {
        ivec2 p = clamp(ivec2(gl_FragCoord.xy)+ivec2(x,y),ivec2(0),size-1);
        vec3 c = toYCoCg(texelFetch(currentImage,p,0).rgb);
        lo = min(lo,c);
        hi = max(hi,c);
        sum += c;
        sum2 += c*c;
    }
    vec3 mean = sum/9.0;
    vec3 sigma = sqrt(max(sum2/9.0-mean*mean,vec3(0)));
    vec3 h = toYCoCg(old.rgb);
    float reactive = smoothstep(0.055,0.30,abs(current.x-h.x));
    h = clamp(h,max(lo,mean-1.25*sigma),min(hi,mean+1.25*sigma));
    float motion = length((uv-oldUv)*vec2(size));
    float weight = mix(0.88,0.32,reactive) * exp2(-motion*0.08) * (1.0-smoothstep(0.035,0.16,dz));
    result.rgb = clamp(toRGB(mix(current,h,weight)),0.0,1.0);
}
