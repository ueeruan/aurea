#version 450
#include "../common/bindings.glsl"
layout(location=0) in vec2 v_uv;
layout(location=0) out vec4 o_color;
layout(set=0,binding=AUREA_TEX0) uniform sampler2D u_tex0;
layout(set=0,binding=AUREA_PARAMS,std140) uniform Params {
    vec4 uvMap; vec4 texel; vec4 p0; vec4 p1; vec4 p2; vec4 p3; vec4 color;
} p;
vec4 cameraFlight() {
    vec3 point = vec3(v_uv, 1.0);
    float w = dot(p.p2.xyz, point);
    if (abs(w) < 0.00001) return texture(u_tex0, v_uv);
    vec2 uv = vec2(dot(p.p0.xyz, point), dot(p.p1.xyz, point)) / w;
    int taps = clamp(int(p.texel.z), 1, 25);
    vec4 color = vec4(0.0);
    for (int i = 0; i < taps; ++i) {
        float phase = taps == 1 ? 0.0 : 2.0 * float(i) / float(taps - 1) - 1.0;
        vec2 q = (uv + p.texel.xy * phase - p.p3.xy) / p.p3.zw;
        vec2 cell = floor(q + 0.5);
        vec2 local = q - cell;
        if (p.color.x > 0.5) local *= 1.0 - 2.0 * mod(abs(cell), 2.0);
        color += texture(u_tex0, 0.5 + local * p.color.yz);
    }
    return color / float(taps);
}
void main() {
    if (p.p0.w > 1.5) {
        o_color = cameraFlight();
        return;
    }
    vec3 point=vec3(p.uvMap.xy+v_uv*p.uvMap.zw,1.0);
    float z=dot(p.p2.xyz,point);
    if(p.p2.w<0.5 || abs(z)<0.000001){o_color=vec4(0);return;}
    vec2 unit=vec2(dot(p.p0.xyz,point),dot(p.p1.xyz,point))/z;
    vec2 uv=(unit*p.color.xy-p.p3.xy)/p.p3.zw;
    if (p.p0.w > 0.5 && p.color.z < 0.5) {
        vec2 signedDistance = min(unit, 1.0 - unit);
        vec2 footprint = max(length(vec2(1.0)) * max(abs(dFdx(unit)), abs(dFdy(unit))), vec2(1e-5));
        vec2 coverage = clamp(0.5 + signedDistance / footprint, 0.0, 1.0);
        o_color = texture(u_tex0, clamp(uv, 0.0, 1.0)) * (coverage.x * coverage.y);
        return;
    }
    // color.z = 1: parede do Motion Tile — o plano continua além da caixa.
    bool outsideBox=p.color.z<0.5&&(any(lessThan(unit,vec2(0)))||any(greaterThan(unit,vec2(1))));
    if(outsideBox||(p.color.z>0.5&&z*p.color.w<=0.0)||
       any(lessThan(uv,vec2(0)))||any(greaterThan(uv,vec2(1)))){o_color=vec4(0);return;}
    o_color=texture(u_tex0,uv);
}
