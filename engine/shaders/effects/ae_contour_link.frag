#version 450
// Contornos: os segmentos de cada célula. Etapa 0 = pontas (0..1 da célula);
// etapa 1 = o segmento seguinte da volta. Até dois segmentos por célula.
#include "ae_common.glsl"

// p[0] = grade; p[11].w = etapa
float at(ivec2 p) { return texelFetch(u_tex0, clamp(p, ivec2(0), ivec2(u.p[0].xy) - 1), 0).r; }
vec4 corners(ivec2 c) { return vec4(at(c), at(c + ivec2(1, 0)), at(c + ivec2(1, 1)), at(c + ivec2(0, 1))); }
vec2 crossing(vec4 v, int edge) {
    if (edge == 0) return vec2(v.x / (v.x - v.y), 0.0);
    if (edge == 1) return vec2(1.0, v.y / (v.y - v.z));
    if (edge == 2) return vec2(1.0 - v.z / (v.z - v.w), 1.0);
    return vec2(0.0, 1.0 - v.w / (v.w - v.x));
}
/// Entrada do segmento `k` da célula (−1 = não existe). Entrada = o lado em
/// que a volta horária passa de fora para dentro.
int entry(vec4 v, int k) {
    const bool a = v.x > 0.0, b = v.y > 0.0, c = v.z > 0.0, d = v.w > 0.0;
    int found = 0;
    if (!a && b) { if (found == k) return 0; ++found; }
    if (!b && c) { if (found == k) return 1; ++found; }
    if (!c && d) { if (found == k) return 2; ++found; }
    if (!d && a) { if (found == k) return 3; ++found; }
    return -1;
}
int leave(vec4 v, int from) {
    const bool a = v.x > 0.0, b = v.y > 0.0, c = v.z > 0.0, d = v.w > 0.0;
    if (a == c && b == d && a != b) return (from + 1) % 4;   // sela: cada canto sozinho
    if (a && !b) return 0;
    if (b && !c) return 1;
    if (c && !d) return 2;
    return 3;
}

void main() {
    const ivec2 node = ivec2(gl_FragCoord.xy);
    const ivec2 cell = ivec2(node.x / 2, node.y);
    const int k = node.x - 2 * cell.x;
    o_color = vec4(-1.0);
    if (cell.x >= int(u.p[0].x) - 1 || cell.y >= int(u.p[0].y) - 1) return;
    const vec4 v = corners(cell);
    const int from = entry(v, k);
    if (from < 0) return;
    const int to = leave(v, from);
    if (u.p[11].w < 0.5) { o_color = vec4(crossing(v, from), crossing(v, to)); return; }
    const ivec2 next = cell + (to == 0 ? ivec2(0, -1) : to == 1 ? ivec2(1, 0) : to == 2 ? ivec2(0, 1) : ivec2(-1, 0));
    const int side = (to + 2) % 4;
    const vec4 nv = corners(next);
    const int nk = entry(nv, 0) == side ? 0 : 1;
    o_color = vec4(float(next.x * 2 + nk), float(next.y), vec2(node));
}
