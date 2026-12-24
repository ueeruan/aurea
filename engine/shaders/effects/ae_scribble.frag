#version 450
// Rabisco: linhas à mão que preenchem a forma da camada.
#include "ae_common.glsl"

// p[0] = ângulo, espessura, espaçamento, variação do espaçamento
// p[1] = curvas, variação das curvas, avanço além da borda (px), variação
// p[2] = início, fim, semente do instante A, semente do instante B
// p[3] = mistura A→B, opacidade, composição (0 sobre, 1 transparente, 2 revelar)
// c[0] = cor
float rnd(float row, float seed, float k) { return ae_hash(vec2(row + 4096.0, k * 17.0), seed) * 2.0 - 1.0; }
float rnd2(float row, float k) { return mix(rnd(row, u.p[2].z, k), rnd(row, u.p[2].w, k), u.p[3].x); }

void main() {
    const vec2 px = ae_px(), size = ae_layer_size(), mid = 0.5 * size;
    const float cs = cos(u.p[0].x), sn = sin(u.p[0].x);
    const vec2 q = mat2(cs, -sn, sn, cs) * (px - mid);
    const float space = max(u.p[0].z, 1.0), half_ = 0.5 * u.p[0].y;
    const vec2 ext = 0.5 * (mat2(abs(cs), abs(sn), abs(sn), abs(cs)) * size);
    const float rows = max(ceil(2.0 * ext.y / space), 1.0);
    const float aa = 0.75 * ae_texel_px();
    const float base = floor((q.y + ext.y) / space);
    float ink = 0.0;
    for (int i = -3; i <= 3; ++i) {
        const float row = base + float(i);
        if (row < 0.0 || row >= rows) continue;
        const bool back = mod(row, 2.0) > 0.5;
        const float s = clamp(q.x / max(ext.x, 1.0) * 0.5 + 0.5, 0.0, 1.0);
        // Vai e vem: a linha seguinte começa onde esta terminou.
        const float order = (row + (back ? 1.0 - s : s)) / rows;
        if (order < u.p[2].x || order > u.p[2].y) continue;
        const float slant = (back ? 0.5 - s : s - 0.5) * space;
        const float bend = u.p[1].x + u.p[1].y * rnd2(row, 3.0);
        const float phase = 6.2831853 * (s * (1.5 + 0.75 * abs(rnd2(row, 4.0))) + rnd2(row, 5.0));
        const float line = (row + 0.5) * space - ext.y + slant + u.p[0].w * space * rnd2(row, 1.0)
                         + bend * space * sin(phase);
        const float d = abs(q.y - line);
        if (d > half_ + aa) continue;
        // A tinta existe onde o EIXO da linha está dentro da forma: a ponta
        // passa um pouco da borda, como caneta.
        const vec2 axis = mid + mat2(cs, sn, -sn, cs) * vec2(q.x, line);
        const float over = u.p[1].z + u.p[1].w * rnd2(row, 6.0);
        const vec2 dir = vec2(cs, sn) * over;
        float in_ = ae_at_px(axis).a;
        const float ahead = ae_at_px(axis + dir).a, behind = ae_at_px(axis - dir).a;
        in_ = over >= 0.0 ? max(in_, max(ahead, behind)) : min(in_, min(ahead, behind));
        ink = max(ink, (1.0 - smoothstep(half_ - aa, half_ + aa, d)) * smoothstep(0.35, 0.65, in_));
    }
    ink *= u.p[3].y;
    const vec4 src = texture(u_tex0, ae_in_uv());
    const int mode = int(u.p[3].z + 0.5);
    const vec4 pen = vec4(u.c[0].rgb * ink, ink);
    if (mode == 1) o_color = pen;
    else if (mode == 2) o_color = src * ink;
    else o_color = pen + src * (1.0 - ink);
}
