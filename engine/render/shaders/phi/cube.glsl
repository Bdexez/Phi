// Face-local addressing for the six 32x32 faces packed in one atlas row.
vec3 cubeDirection(vec2 cell) {
    int face = int(floor(cell.x));
    vec2 p = fract(cell)*2.0-1.0;
    vec3 d = face<2 ? vec3(1,p) : face<4 ? vec3(p.x,1,p.y) : vec3(p,1);
    return normalize((face&1)==0 ? d : -d);
}
vec2 cubeAddress(vec3 d) {
    vec3 a = abs(d);
    int i = a.x>=max(a.y,a.z) ? 0 : (a.y>=a.z ? 1 : 2);
    vec2 p = (i==0 ? d.yz : i==1 ? d.xz : d.xy) / d[i];
    float face = float(2*i+int(d[i]<0));
    return vec2(face,0)+clamp(p*0.5+0.5,0.5/32.0,31.5/32.0);
}
