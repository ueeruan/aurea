#version 450
// =============================================================================
//  Aurea / fx115_adjust.frag: lote "Ajuste" (FxAdjust.cpp), modo em p[0].x.
//
//  Cada fórmula foi medida contra imagens de teste, um parâmetro por vez
//  (build/reference/sapphire-2026.5/models_adjust.py); o código é do Aurea.
//  Contas em cor CODIFICADA (sRGB), alfa reto; luma 0,3125/0,5/0,1875.
//  u_tex1 = a entrada codificada e desfocada (só o modo 8 lê).
// =============================================================================
#include "fx115_common.glsl"

layout(set = 0, binding = AUREA_TEX1) uniform sampler2D u_tex1;

/// "Clarear escuros": soma `off` na proporção do que falta para o branco.
vec3 adj_offset(vec3 o, vec3 off) { return o + off * (vec3(1.0) - clamp(o, 0.0, 1.0)); }

/// Gira o matiz no hexágono HSV (valor e croma ficam).
vec3 adj_hue(vec3 c, float turns) {
    const float mx = max(c.r, max(c.g, c.b)), mn = min(c.r, min(c.g, c.b)), d = mx - mn;
    if (d < 1e-7) return c;
    float h;
    if (mx == c.r) h = mod((c.g - c.b) / d, 6.0);
    else if (mx == c.g) h = (c.b - c.r) / d + 2.0;
    else h = (c.r - c.g) / d + 4.0;
    h = mod(h + turns * 6.0, 6.0);
    const vec3 k = mod(vec3(5.0, 3.0, 1.0) + h, 6.0);
    return vec3(mx) - d * clamp(min(k, vec3(4.0) - k), 0.0, 1.0);
}

/// Degrau suave entre dois tons vizinhos, centrado no meio deles.
float adj_step(float l, float a, float b, float soft) {
    const float w = max((b - a) * soft, 1e-6);
    return clamp((l - (0.5 * (a + b) - 0.5 * w)) / w, 0.0, 1.0);
}

/// Etapa de tinta (medida): escuros = cor dos escuros + clarear; a rampa até os claros
/// (cor x escala) nunca desce — claros abaixo dos escuros deixam a saída nos escuros.
vec3 adj_tint(vec3 t, vec3 lights, vec3 darks, float scale, float offset) {
    const vec3 d = darks + vec3(offset);
    return d + max(lights * scale - d, vec3(0.0)) * t;
}

void main() {
    const int mode = int(u.p[0].x + 0.5);
    const vec2 uv = ae_in_uv();
    const vec4 s = ae_decode(textureLod(u_tex0, uv, 0.0));
    const vec3 c = s.rgb;
    float a = s.a;
    const float l = fx_luma(c);
    vec3 o = c;

    if (mode == 1) { // Monocromático: pesos normalizados, brilho, mistura
        o = vec3(dot(c, u.c[0].rgb) * u.p[1].x);
        o = mix(o, c, u.p[1].y);
    } else if (mode == 2) { // Gama por canal (de/para), escala e clarear escuros
        const vec3 g = pow(max(c, vec3(0.0)), u.p[1].rgb);
        o = g * u.p[2].rgb + u.p[3].rgb * (vec3(1.0) - g);
    } else if (mode == 3) { // Tingir: escuros e claros pelo valor de cada canal
        const vec3 v = fx_saturate(c, u.p[1].x);
        o = adj_tint(v, u.c[0].rgb, u.c[1].rgb, u.p[1].y, u.p[1].z);
    } else if (mode == 4) { // Inverter: luma e croma separados, canais, alfa
        const float lv = u.p[1].x > 0.5 ? 1.0 - l : l;
        const vec3 ch = (c - vec3(l)) * (u.p[1].y > 0.5 ? -1.0 : 1.0);
        o = vec3(lv) + ch;
        o = mix(o, vec3(1.0) - o, step(vec3(0.5), u.p[2].rgb));
        o = adj_tint(fx_saturate(o, u.p[1].z), u.c[0].rgb, u.c[1].rgb, u.p[1].w, u.p[3].y);
        if (u.p[2].w > 0.5) a = 1.0 - a;
        if (u.p[3].x > 0.5) o -= vec3(1.0 - a); // medido: a cor reta perde (1 − alfa)
    } else if (mode == 5) { // Duas cores pelo luma
        float f = clamp((l - (u.p[1].x - 0.5 * u.p[1].y)) / max(u.p[1].y, 1e-6), 0.0, 1.0);
        if (u.p[1].z > 0.5) f = 1.0 - f;
        o = mix(mix(u.c[0].rgb, u.c[1].rgb, f), c, u.p[1].w);
    } else if (mode == 6) { // Três ou quatro cores pelo luma
        const vec3 col[4] = vec3[4](u.c[0].rgb, u.c[1].rgb, u.c[2].rgb, u.p[2].rgb);
        const int n = int(u.p[4].w + 0.5);
        o = col[0];
        for (int i = 1; i < 4; ++i) {
            if (i >= n) break;
            o += (col[i] - col[i - 1]) * adj_step(l, u.p[3][i - 1], u.p[3][i], u.p[4][i - 1]);
        }
        o = mix(o, c, u.p[1].x);
    } else if (mode == 7) { // Limiar suave por canal
        const vec3 sw = max(u.p[2].rgb, vec3(1e-6));
        const vec3 lo = u.p[1].rgb * (vec3(1.0) - u.p[2].rgb);
        o = fx_saturate(clamp((c - lo) / sw, 0.0, 1.0), u.p[1].w);
    } else if (mode == 8) { // Pontos quentes: o quanto passa do limiar, na cor da fonte
        // Opacidade (medida com alfa): 0 tudo opaco e 2 "como pré-multiplicado" usam a cor
        // reta; 1 "normal" calcula sobre a cor pré-multiplicada e a devolve assim.
        const int op = int(u.p[2].z + 0.5);
        const vec4 t = textureLod(u_tex1, uv, 0.0);
        const vec3 straight = u.p[3].x > 0.5 ? fx_straight(t) : c;
        const vec3 b = op == 1 ? (u.p[3].x > 0.5 ? t.rgb : c * a) : straight;
        const vec3 over = max((b - u.p[1].rgb) / max(1.0 - u.p[1].w, 1e-6), vec3(0.0));
        const float sum = b.r + b.g + b.b;
        o = sum > 1e-6 ? b * ((over.r + over.g + over.b) / sum) : vec3(0.0);
        o = fx_saturate(o, u.p[2].x) * u.p[2].y;
        if (op == 0) a = 1.0;
        else if (op == 1) o = a > 1e-5 ? o / a : vec3(0.0);
    } else if (mode == 9) { // Matiz, saturação e brilho
        o = adj_hue(c, u.p[1].x);
        if (u.p[1].y > 0.5) o *= l / max(fx_luma(o), 1e-6);
        o = fx_saturate(o, u.p[1].z);
        o = o * u.p[1].w * u.c[0].rgb + u.p[2].x * (vec3(1.0) - o);
    } else if (mode == 10) { // Limitar croma e luma
        vec3 ch = c - vec3(l);
        const float m = max(ch.r, max(ch.g, ch.b)) - min(ch.r, min(ch.g, ch.b));
        if (m > u.p[1].x) ch *= u.p[1].x / max(m, 1e-6);
        const float k = (l > u.p[1].z ? u.p[1].z / max(l, 1e-6) : 1.0) * u.p[1].w;
        o = (vec3(l) + ch * u.p[1].y) * k;
    } else if (mode == 11) { // Trocar canais
        const float src[7] = float[7](c.r, c.g, c.b, a, l, 1.0, 0.0);
        vec4 v;
        for (int i = 0; i < 4; ++i) {
            const float x = src[clamp(int(u.p[1][i] + 0.5), 0, 6)] * u.p[2][i];
            v[i] = x + u.p[3][i] * (1.0 - clamp(x, 0.0, 1.0));
        }
        const float na = clamp(v.a, 0.0, 1.0);
        o = u.p[4].x > 0.5 ? v.rgb * na : v.rgb;
        o = mix(o, c, u.p[4].y);
        a = mix(na, a, u.p[4].y); // medido com alfa: mistura com o alfa da fonte
    } else if (mode == 12) { // Mostrar cores fora da faixa
        const float mx = max(c.r, max(c.g, c.b)), mn = min(c.r, min(c.g, c.b)), ch = mx - mn;
        // Folga de 1e-4: valores iguais ao limite (vindos de 8 bits) não contam como fora.
        const float e = 1e-4;
        const bool hi = mx > u.p[1].y + e || l > u.p[1].w + e || ch > u.p[2].y + e || any(greaterThan(c, u.c[1].rgb + e));
        const bool lo = mn < u.p[1].x - e || l < u.p[1].z - e || ch < u.p[2].x - e || any(lessThan(c, u.c[0].rgb - e));
        if (u.p[2].z > 0.5) {
            float m = (hi || lo) ? 1.0 : 0.0;
            if (u.p[2].w > 0.5) m = 1.0 - m;
            o = vec3(m);
        } else {
            o = hi ? u.c[2].rgb : (lo ? u.p[3].rgb : c);
        }
    }
    o_color = ae_encode(o, clamp(a, 0.0, 1.0));
}
