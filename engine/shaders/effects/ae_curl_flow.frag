#version 450
// Fluxo em redemoinho: cada pixel anda por um campo sem divergência.
#include "ae_common.glsl"

// p[0] = passo (px), passos, 1/escala, evolução (rad); p[1] = redemoinho, oitavas, suavidade, rastro
// p[2] = origem do ruído (0 gerado, 1 brilho), espelhar, ver (0 imagem, 1 fluxo), semente
// p[3] = deslocamento do ruído (px), deriva (px por passo)
vec2 spin(ivec2 cell, float time) {
    const uvec2 h = uvec2(cell + ivec2(32768)) ^ uvec2(uint(int(u.p[2].w)) * 747796405u);
    const float a = 6.2831853 * aurea_hash(h) + time * (0.6 + 0.8 * aurea_hash(h.yx + 91u));
    return vec2(cos(a), sin(a));
}
/// Gradiente do ruído de gradientes giratórios (derivada analítica).
vec2 slope(vec2 p, float time) {
    const ivec2 i = ivec2(floor(p));
    const vec2 f = fract(p);
    const vec2 w = f * f * f * (f * (f * 6.0 - 15.0) + 10.0), dw = 30.0 * f * f * (f * (f - 2.0) + 1.0);
    const vec2 g00 = spin(i, time), g10 = spin(i + ivec2(1, 0), time);
    const vec2 g01 = spin(i + ivec2(0, 1), time), g11 = spin(i + ivec2(1, 1), time);
    const float a = dot(g00, f), b = dot(g10, f - vec2(1.0, 0.0));
    const float c = dot(g01, f - vec2(0.0, 1.0)), d = dot(g11, f - vec2(1.0));
    const float k = a - b - c + d;
    return mix(mix(g00, g10, w.x), mix(g01, g11, w.x), w.y)
         + vec2(dw.x * ((b - a) + w.y * k), dw.y * ((c - a) + w.x * k));
}
float bright(vec2 px) { return ae_luma(clamp(ae_at_px(px).rgb, 0.0, 1.0)); }
vec2 field(vec2 px) {
    vec2 g = vec2(0.0);
    if (u.p[2].x > 0.5) {
        const float h = max(0.12 / max(u.p[0].z, 1e-5), ae_texel_px());
        g = 2.5 * vec2(bright(px + vec2(h, 0.0)) - bright(px - vec2(h, 0.0)),
                       bright(px + vec2(0.0, h)) - bright(px - vec2(0.0, h)));
    } else {
        vec2 p = (px - u.p[3].xy) * u.p[0].z;
        float amp = 1.0;
        for (int o = 0; o < int(u.p[1].y + 0.5); ++o) {
            g += amp * slope(p, u.p[0].w * (1.0 + 0.35 * float(o)));
            p = p * 1.93 + 17.3;
            amp *= u.p[1].z;
        }
    }
    // Redemoinho cheio = perpendicular ao gradiente; zero = desce a rampa.
    return vec2(g.y, -g.x) * u.p[1].x - g * (1.0 - abs(u.p[1].x));
}
vec4 look(vec2 px) {
    vec2 uv = ae_uv_of_px(px);
    if (u.p[2].y > 0.5) uv = 1.0 - abs(1.0 - mod(uv, 2.0));
    return texture(u_tex0, uv);
}

void main() {
    const vec2 start = ae_px();
    vec2 px = start;
    if (u.p[2].z > 0.5) {
        const vec2 v = field(px);
        o_color = vec4(clamp(0.5 + 0.35 * v, 0.0, 1.0), 0.5, 1.0);
        return;
    }
    const int steps = int(u.p[0].y + 0.5);
    vec4 trail = look(px);
    for (int i = 0; i < steps; ++i) {
        px -= field(px) * u.p[0].x + u.p[3].zw;
        if (u.p[1].w > 0.0) trail += look(px);
    }
    o_color = mix(look(px), trail / float(steps + 1), u.p[1].w);
}
