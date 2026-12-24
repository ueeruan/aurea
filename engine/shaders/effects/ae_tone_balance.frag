#version 450
// Equilíbrio de cor por faixa tonal e supressor de vazamento de cor.
#include "ae_common.glsl"

// Equilíbrio: p[0..2].rgb = sombras, meios-tons, realces (−1..1); p[3].x = preservar luminosidade
// Vazamento: p[0] = método, força, tolerância, dessaturar; p[1] = alcance, correção da cor, correção do brilho; c[0] = chave
vec3 balance(vec3 c) {
    const float y = ae_luma(c);
    const float ws = 1.0 - smoothstep(0.0, 0.65, y), wh = smoothstep(0.35, 1.0, y);
    const float wm = clamp(1.0 - abs(2.0 * y - 1.0), 0.0, 1.0);
    vec3 r = clamp(c + 0.5 * (u.p[0].rgb * ws + u.p[1].rgb * wm + u.p[2].rgb * wh), 0.0, 1.0);
    if (u.p[3].x > 0.5) r = clamp(r + (y - ae_luma(r)), 0.0, 1.0);
    return r;
}

vec3 spill(vec3 c) {
    const vec3 key = aurea_linear_to_srgb(max(u.c[0].rgb, vec3(0.0)));
    const int k = key.g >= key.r && key.g >= key.b ? 1 : key.b >= key.r ? 2 : 0;
    const float a = c[(k + 1) % 3], b = c[(k + 2) % 3];
    const bool ultra = u.p[0].x > 0.5;
    const float limit = ultra ? mix(max(a, b), min(a, b), u.p[1].x) : mix(max(a, b), 0.5 * (a + b), 0.5);
    float over = c[k] - limit;
    if (ultra) over -= u.p[0].z * 0.5;
    over = max(over, 0.0) * u.p[0].y;
    if (over <= 0.0) return c;
    const float before = ae_luma(c);
    vec3 r = c;
    r[k] -= over;
    if (ultra) {
        // A cor tirada volta aos outros dois canais, e o brilho perdido volta por igual.
        r[(k + 1) % 3] += over * 0.5 * u.p[1].y;
        r[(k + 2) % 3] += over * 0.5 * u.p[1].y;
        r = mix(r, vec3(ae_luma(r)), min(over * 3.0, 1.0) * u.p[0].w);
        r += (before - ae_luma(r)) * u.p[1].z;
    }
    return clamp(r, 0.0, 1.0);
}

void main() {
    const vec4 src = texture(u_tex0, ae_in_uv());
    const vec4 e = ae_decode(src);
    if (e.a <= 0.0) { o_color = src; return; }
    o_color = ae_encode(u.p[11].w < 0.5 ? balance(e.rgb) : spill(e.rgb), e.a);
}
