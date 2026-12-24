#version 450
// Contornos luminosos: traço em segmentos que correm pela volta.
#include "ae_common.glsl"
layout(set = 0, binding = AUREA_TEX1) uniform sampler2D u_tex1;   // segmento mais perto (por célula)
layout(set = 0, binding = AUREA_TEX2) uniform sampler2D u_tex2;   // pontas
layout(set = 0, binding = AUREA_TEX3) uniform sampler2D u_tex3;   // posição e total
layout(set = 0, binding = AUREA_TEX4) uniform sampler2D u_tex4;   // maior volta (1x1)

// p[0] = grade, célula (px); p[1] = segmentos, comprimento, giro (voltas), semente (−1 = sem sorteio)
// p[2] = agrupados, menos nas voltas menores, espessura, dureza
// p[3] = opacidade no início, no meio, no fim, posição do meio
// p[4] = mistura (0 sobre, 1 transparente, 2 atrás, 3 máscara), menor volta (px), ignora a moldura
// p[5].xy = origem da grade (px); c[0] = cor
void main() {
    const vec2 px = ae_px();
    const vec2 cellPx = u.p[0].zw;
    const vec2 grid = (px - u.p[5].xy) / cellPx + 1.0;
    const vec2 base = floor(grid), at = grid * cellPx;
    float best = 1e9, along = 0.0;
    vec2 hit = vec2(-1.0);
    for (int i = 0; i < 9; ++i) {
        const vec2 cell = clamp(base + vec2(float(i % 3 - 1), float(i / 3 - 1)), vec2(0.0), u.p[0].xy - 1.0);
        const vec4 near_ = texelFetch(u_tex1, ivec2(cell), 0);
        if (near_.x < 0.0) continue;
        for (int k = 0; k < 2; ++k) {
            const vec2 node = vec2(floor(near_.x * 0.5) * 2.0 + float(k), near_.y);
            const vec4 s = texelFetch(u_tex2, ivec2(node + 0.5), 0);
            if (s.x < 0.0) continue;
            const vec2 owner = vec2(floor(node.x * 0.5), node.y);
            if (u.p[4].z > 0.5 && (owner.x < 0.5 || owner.y < 0.5 || owner.x > u.p[0].x - 2.5 || owner.y > u.p[0].y - 2.5)) continue;
            const vec2 a = (owner + s.xy) * cellPx, e = (s.zw - s.xy) * cellPx;
            const float t = clamp(dot(at - a, e) / max(dot(e, e), 1e-8), 0.0, 1.0);
            const float d = length(at - a - e * t);
            if (d < best) { best = d; hit = node; along = t * length(e) / cellPx.x; }
        }
    }
    float ink = 0.0;
    if (hit.x >= 0.0) {
        const vec4 arc = texelFetch(u_tex3, ivec2(hit + 0.5), 0);
        const float total = max(arc.z * 128.0 + arc.w, 1e-3);
        const float pos = clamp((arc.x * 128.0 + arc.y + along) / total, 0.0, 1.0);
        if (total * cellPx.x >= u.p[4].y) {
            float count = max(u.p[1].x, 1.0);
            if (u.p[2].y > 0.5) count = max(floor(count * total / max(texelFetch(u_tex4, ivec2(0), 0).r, total) + 0.5), 1.0);
            float turn = u.p[1].z;
            if (u.p[1].w >= 0.0) {
                // Cada volta (pelo comprimento dela) começa num ponto sorteado.
                turn += ae_hash(vec2(floor(total * 4.0), 7.0), u.p[1].w);
            }
            const float len = u.p[1].y;
            const float loop = fract(pos - turn);
            const float cells = u.p[2].x > 0.5 ? loop * count / max(len, 1e-3) : loop * count;
            const float index = floor(cells);
            float f = cells - index;
            float visible = 1.0;
            if (u.p[2].x > 0.5) visible = index < count ? 1.0 : 0.0;
            else { visible = f <= len ? 1.0 : 0.0; f /= max(len, 1e-3); }
            f = clamp(f, 0.0, 1.0);
            const float m = clamp(u.p[3].w, 0.001, 0.999);
            const float alpha = f < m ? mix(u.p[3].x, u.p[3].y, f / m) : mix(u.p[3].y, u.p[3].z, (f - m) / (1.0 - m));
            const float half_ = 0.5 * u.p[2].z, aa = 0.75 * ae_texel_px();
            const float inner = min(half_ * u.p[2].w, half_ - aa);
            ink = visible * alpha * (1.0 - smoothstep(max(inner, -aa), half_ + aa, best));
        }
    }
    ink *= u.c[0].a;
    const vec4 src = texture(u_tex0, ae_in_uv());
    const vec4 pen = vec4(u.c[0].rgb * ink, ink);
    const int mode = int(u.p[4].x + 0.5);
    if (mode == 1) o_color = pen;
    else if (mode == 2) o_color = src + pen * (1.0 - src.a);
    else if (mode == 3) o_color = src * ink;
    else o_color = pen + src * (1.0 - ink);
}
