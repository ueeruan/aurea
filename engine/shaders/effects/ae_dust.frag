#version 450
// Poeira e riscos: mediana em dois passes; só troca o pixel que destoa.
#include "ae_common.glsl"
layout(set = 0, binding = AUREA_TEX1) uniform sampler2D u_tex1;   // original (última etapa)

// p[0] = passo (texels), limiar (0..1), no alfa; p[11].w = 0 horizontal, 1 vertical + decisão
void sort2(inout vec4 a, inout vec4 b) { const vec4 t = min(a, b); b = max(a, b); a = t; }

void main() {
    const bool last = u.p[11].w > 0.5;
    const vec2 stepUv = (last ? vec2(0.0, u.texel.y) : vec2(u.texel.x, 0.0)) * u.p[0].x;
    const vec2 uv = ae_in_uv();
    vec4 v[9];
    for (int i = 0; i < 9; ++i) v[i] = texture(u_tex0, uv + stepUv * float(i - 4));
    // Rede mínima para a mediana de nove.
    sort2(v[1], v[2]); sort2(v[4], v[5]); sort2(v[7], v[8]);
    sort2(v[0], v[1]); sort2(v[3], v[4]); sort2(v[6], v[7]);
    sort2(v[1], v[2]); sort2(v[4], v[5]); sort2(v[7], v[8]);
    v[3] = max(v[0], v[3]); v[5] = min(v[5], v[8]); sort2(v[4], v[7]);
    v[6] = max(v[3], v[6]); v[4] = max(v[1], v[4]); v[2] = min(v[2], v[5]);
    v[4] = min(v[4], v[7]); sort2(v[4], v[2]); v[4] = max(v[6], v[4]);
    v[4] = min(v[4], v[2]);
    if (!last) { o_color = v[4]; return; }
    const vec4 src = texture(u_tex1, uv);
    vec4 med = v[4];
    if (u.p[0].z < 0.5) med = vec4(unpremultiply(med).rgb * src.a, src.a);
    const vec4 a = ae_decode(src), b = ae_decode(med);
    const vec3 d = abs(a.rgb - b.rgb);
    const float diff = max(max(d.r, max(d.g, d.b)), u.p[0].z > 0.5 ? abs(a.a - b.a) : 0.0);
    o_color = diff > u.p[0].y ? med : src;
}
