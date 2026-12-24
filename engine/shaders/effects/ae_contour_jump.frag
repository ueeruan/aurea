#version 450
// Contornos: saltos que dobram. Acham o líder de cada volta e a distância ao
// longo dela, sem ler nada na CPU. Coordenadas inteiras (< 2048: exatas).
#include "ae_common.glsl"
layout(set = 0, binding = AUREA_TEX1) uniform sampler2D u_tex1;

// p[0] = grade; p[1] = tamanho da célula (px), passo da inundação; p[11].w = etapa
const float kBase = 128.0;
bool before(vec2 a, vec2 b) { return a.y < b.y || (a.y == b.y && a.x < b.x); }
vec2 carry(vec2 d) { const float up = floor(d.y / kBase); return vec2(d.x + up, d.y - up * kBase); }
vec4 get0(vec2 at) { return texelFetch(u_tex0, ivec2(at + 0.5), 0); }
vec4 get1(vec2 at) { return texelFetch(u_tex1, ivec2(at + 0.5), 0); }

float segment(vec2 px, vec2 node) {
    const vec4 s = get1(node);
    if (s.x < 0.0) return 1e9;
    const vec2 cell = vec2(floor(node.x * 0.5), node.y);
    const vec2 a = (cell + s.xy) * u.p[1].xy, e = (s.zw - s.xy) * u.p[1].xy;
    return length(px - a - e * clamp(dot(px - a, e) / max(dot(e, e), 1e-8), 0.0, 1.0));
}

void main() {
    const vec2 self = floor(gl_FragCoord.xy);
    const int op = int(u.p[11].w + 0.5);
    if (op == 0) {                       // líder: o menor nó da volta (4 saltos por passe)
        vec4 c = get0(self);
        if (c.x < 0.0) { o_color = c; return; }
        for (int i = 0; i < 3; ++i) {
            const vec4 n = get0(c.xy);
            if (n.x < 0.0) break;
            if (before(n.zw, c.zw)) c.zw = n.zw;
            c.xy = n.xy;
        }
        o_color = c;
    } else if (op == 1) {                // corta a volta no líder; tex0 = ligação, tex1 = líderes
        const vec4 link = get0(self);
        if (link.x < 0.0) { o_color = vec4(-1.0); return; }
        o_color = vec4(link.xy == get1(self).zw ? vec2(-1.0) : link.xy, 0.0, 1.0);
    } else if (op == 2) {                // comprimento do próprio segmento; tex0 = corte, tex1 = pontas
        const vec4 c = get0(self), s = get1(self);
        o_color = vec4(c.xy, 0.0, s.x < 0.0 ? 0.0 : length((s.zw - s.xy) * u.p[1].xy) / u.p[1].x);
    } else if (op == 3) {                // distância até o fim da volta
        vec4 c = get0(self);
        for (int i = 0; i < 3; ++i) {
            if (c.x < 0.0) break;
            const vec4 n = get0(c.xy);
            c = vec4(n.xy, carry(c.zw + n.zw));
        }
        o_color = c;
    } else if (op == 4) {                // tex0 = distâncias, tex1 = líderes → (posição, total)
        const vec4 lead = get1(self);
        if (lead.x < 0.0) { o_color = vec4(-1.0); return; }
        const vec2 total = get0(lead.zw).zw, rest = get0(self).zw;
        vec2 s = total - rest;
        if (s.y < 0.0) s += vec2(-1.0, kBase);
        o_color = vec4(max(s, vec2(0.0)), total);
    } else if (op == 5) {                // semente da inundação; tex1 = pontas
        const vec2 node = vec2(self.x * 2.0, self.y);
        o_color = get1(node).x < 0.0 ? vec4(-1.0) : vec4(node, 0.0, 0.0);
    } else if (op == 6) {                // segmento mais perto do centro da célula
        const vec2 px = (self + 0.5) * u.p[1].xy;
        float best = 1e9;
        vec2 hit = vec2(-1.0);
        for (int i = 0; i < 9; ++i) {
            const vec2 at = self + u.p[1].z * vec2(float(i % 3 - 1), float(i / 3 - 1));
            if (at.x < 0.0 || at.y < 0.0 || at.x >= u.p[0].x || at.y >= u.p[0].y) continue;
            const vec4 c = get0(at);
            if (c.x < 0.0) continue;
            const float d = segment(px, c.xy);
            if (d < best) { best = d; hit = c.xy; }
        }
        o_color = vec4(hit, 0.0, 0.0);
    } else {                             // maior volta: 7 = por linha, 8 = todas
        float top = 0.0;
        const int n = int(op == 7 ? u.p[0].x * 2.0 : u.p[0].y);
        for (int i = 0; i < n; ++i) {
            const vec4 c = texelFetch(u_tex0, op == 7 ? ivec2(i, int(self.y)) : ivec2(0, i), 0);
            top = max(top, op == 7 ? (c.x < 0.0 ? 0.0 : c.z * kBase + c.w) : c.x);
        }
        o_color = vec4(top);
    }
}
