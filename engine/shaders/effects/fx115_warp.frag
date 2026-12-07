#version 450
// Aurea / fx115_warp.frag: deformações do lote 1.1.5 (modo em p[0].x).
// 0 WarpWaves2, 1 WarpPuddle, 2 StretchFrameEdges, 3 KaleidoRadial, 4 WarpPuff.
#define FX115_SAMPLER
#include "fx115_common.glsl"

layout(set = 0, binding = AUREA_TEX4) uniform sampler2D u_tex4;

float fx_ease(float t) { return 0.5 - 0.5 * cos(3.14159265359 * clamp(t, 0.0, 1.0)); }

vec2 fx_waves(vec2 pos) {
    // p[1]/p[3] = (direção da onda, frequência por px, fase); p[2]/p[4] = (direção do desvio, amplitude px)
    const vec2 c = 0.5 * u.layer.xy;
    const vec2 p = (pos - c) * u.p[0].y;
    const float a = u.p[2].z * sin(AUREA_TAU * (u.p[1].z * dot(p, u.p[1].xy) - u.p[1].w));
    const float b = u.p[4].z * sin(AUREA_TAU * (u.p[3].z * dot(p, u.p[3].xy) - u.p[3].w));
    return c + p + a * u.p[2].xy + b * u.p[4].xy;
}
vec2 fx_puddle(vec2 pos) {
    // A distância aproxima pelo centro da camada; a onda nasce no centro da poça.
    const vec2 c = 0.5 * u.layer.xy, p = (pos - u.p[1].xy) * u.p[0].y, r = u.p[1].zw;
    const vec2 q = vec2(p.x * r.x + p.y * r.y, (p.y * r.x - p.x * r.y) / u.p[2].x);
    const float d = length(q);
    const float env = fx_ease((d - u.p[3].x) / u.p[3].y + 0.5) * fx_ease((u.p[3].z - d) / u.p[3].w + 0.5);
    const float k = u.p[2].y * env * sin(AUREA_TAU * (u.p[2].z * d - u.p[2].w));
    return c + (pos - c) * u.p[0].y + k * p / max(length(p), 1e-5);
}
vec2 fx_stretch(vec2 pos) {
    const float hw = 0.5 * u.layer.x, n = (pos.x - hw) / hw, m = abs(n);
    const float q = u.p[1].x, cw = u.p[1].y, span = u.p[1].z, a = u.p[1].w;
    float s = q * m;
    if (m > cw) {
        const float t = (m - cw) / span, s0 = q * cw;
        const float g = t <= 1.0 ? a * t + (1.0 - a) * t * t : 1.0 + (2.0 - a) * (t - 1.0);
        s = s0 + (1.0 - s0) * g;
    }
    return vec2(hw + (n < 0.0 ? -s : s) * hw - u.p[2].x * hw, pos.y);
}
vec2 fx_puff(vec2 pos) {
    const vec2 t = (pos - u.inRegion.xy) * u.texel.zw;
    vec2 g = textureLod(u_tex4, t * u.p[2].xy, 0.0).rg;
    if (u.p[2].z > 0.5) {
        const vec2 at = floor(t), last = 1.0 / u.texel.xy - vec2(1.0);
        if (at.x < 0.5 || at.x > last.x - 0.5) g.x *= 2.0;
        if (at.y < 0.5 || at.y > last.y - 0.5) g.y *= 2.0;
    }
    return pos + vec2(g.x * u.p[1].x - g.y * u.p[1].y, g.x * u.p[1].y + g.y * u.p[1].x);
}
vec2 fx_kaleido(vec2 pos) {
    // p[1] = (centro, giro da roda, zoom); p[2] = (fatia, giro de dentro, quantidade); p[3].xy = desvio
    const vec2 p = pos - u.p[1].xy;
    const float ang = atan(p.y, p.x), wedge = u.p[2].x;
    const float base = u.p[1].z + wedge * floor((ang - u.p[1].z) / wedge + 0.5);
    const float a = u.p[2].y - abs(ang - base);
    return mix(pos, 0.5 * u.layer.xy + u.p[1].w * length(p) * vec2(cos(a), sin(a)) - u.p[3].xy, u.p[2].z);
}
vec2 fx_map(int mode, vec2 pos) {
    if (mode == 0) return fx_waves(pos);
    if (mode == 1) return fx_puddle(pos);
    if (mode == 2) return fx_stretch(pos);
    if (mode == 3) return fx_kaleido(pos);
    return fx_puff(pos);
}

void main() {
    const int mode = int(u.p[0].x + 0.5);
    const vec2 pos = ae_px(), src = fx_map(mode, pos);
    vec2 scale = vec2(1.0);
    if (u.p[11].z > 0.5) {
        // Encolhimento medido entre os dois texels vizinhos (na beira, entre um vizinho e o próprio).
        const vec2 h = vec2(ae_texel_px()), first = u.inRegion.xy + 0.5 * h, last = first + (1.0 / u.texel.xy - vec2(1.0)) * h;
        const vec2 hi = min(pos + h, last), lo = max(pos - h, first);
        vec2 len = max(hi - lo, 0.5 * h);
        if (mode == 3) len.y = 2.0 * h.y;
        vec2 dx = fx_map(mode, vec2(hi.x, pos.y)) - fx_map(mode, vec2(lo.x, pos.y));
        vec2 dy = fx_map(mode, vec2(pos.x, hi.y)) - fx_map(mode, vec2(pos.x, lo.y));
        // WarpPuff: só a variação do desvio conta para o filtro (medido).
        if (mode == 4) { dx.x -= hi.x - lo.x; dy.y -= hi.y - lo.y; }
        scale = fx_scale(dx / len.x, dy / len.y);
    }
    vec4 c = fx_sample(src, scale);
    if (mode == 2 && u.p[11].x < 0.5) { // sem borda, a coluna da beira escurece além da transparência (medido)
        const float t = (src.x - u.inRegion.x) * u.texel.z;
        c.rgb *= clamp(min(t, 1.0 / u.texel.x - t) + 0.5, 0.0, 1.0);
    }
    o_color = fx_out(c);
}
