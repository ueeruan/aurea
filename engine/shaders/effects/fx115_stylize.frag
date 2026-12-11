#version 450
// =============================================================================
//  Aurea / fx115_stylize.frag: efeitos de pixel dos lotes Estilizar e seguintes
//  (FxStylize.cpp), modo em p[0].x. Cor CODIFICADA reta; a saída volta para o
//  linear pré-multiplicado do motor.
//
//  1 solarizar   2 bleach bypass   3 pseudocor   4 vinheta   5 mosaico
//
//  Especificação pelo comportamento medido numa imagem de rampas (cinza, matiz e
//  blocos de cor) e em imagens de teste no After Effects (LOTE_STYLIZE1.md).
// =============================================================================
#include "fx115_common.glsl"

layout(set = 0, binding = AUREA_TEX1) uniform sampler2D u_tex1;

vec3 sty_hsv(vec3 c) { // h em ciclos
    const vec4 K = vec4(0.0, -1.0 / 3.0, 2.0 / 3.0, -1.0);
    const vec4 p = mix(vec4(c.bg, K.wz), vec4(c.gb, K.xy), step(c.b, c.g));
    const vec4 q = mix(vec4(p.xyw, c.r), vec4(c.r, p.yzx), step(p.x, c.r));
    const float d = q.x - min(q.w, q.y);
    return vec3(abs(q.z + (q.w - q.y) / (6.0 * d + 1e-10)), d / (q.x + 1e-10), q.x);
}
vec3 sty_rgb(vec3 hsv) {
    const vec3 p = abs(fract(hsv.xxx + vec3(1.0, 2.0 / 3.0, 1.0 / 3.0)) * 6.0 - 3.0);
    return hsv.z * mix(vec3(1.0), clamp(p - 1.0, 0.0, 1.0), hsv.y);
}
vec3 sty_tone(vec3 c, float scaleLights, float offsetDarks) { return c * scaleLights + offsetDarks * (vec3(1.0) - c); }

void main() {
    const int mode = int(u.p[0].x + 0.5);
    const vec2 uv = ae_in_uv();
    const vec4 s = ae_decode(textureLod(u_tex0, uv, 0.0)); // reta codificada
    vec3 c = s.rgb;
    const float l = fx_luma(c);

    if (mode == 1) { // solarizar: p[1] = (limiar, saturação, inverter, brilho); p[2].x = clarear escuros
        const float t = u.p[1].x;
        // Medido: dobra no limiar (abaixo v + 1 − 2t, acima 1 − v); inverter troca o lado invertido.
        const vec3 below = vec3(lessThan(c, vec3(t)));
        // Pico = max(t, 1 − t): abaixo v + (pico − t), acima pico + t − v (medido em t = 0,3/0,5/0,6/0,8).
        const float peak = max(t, 1.0 - t);
        vec3 f = u.p[1].z > 0.5 ? mix(c, vec3(1.0) - c + vec3(2.0 * t - 1.0), below)
                                : mix(vec3(peak + t) - c, c + vec3(peak - t), below);
        f *= u.p[1].w;
        f = vec3(fx_luma(f)) + u.p[1].y * (f - vec3(fx_luma(f)));
        c = f + u.p[2].x * (vec3(1.0) - f);
    } else if (mode == 2) { // bleach: p[1] = (quantidade, saturação, escala das luzes, clarear escuros); c[0] = escala da cor
        // Medido: a cor vezes o luma (5/8/3), misturada pela quantidade.
        vec3 b = mix(c, c * l, u.p[1].x);
        b = vec3(fx_luma(b)) + u.p[1].y * (b - vec3(fx_luma(b)));
        c = sty_tone(b, u.p[1].z, u.p[1].w) * u.c[0].rgb;
    } else if (mode == 3) { // pseudocor: p[1] = (frequência, deslocar matiz, saturação, brilho); p[2] = (pelo brilho, ganho, mistura)
        const float h = fract(u.p[1].x * l - u.p[1].y);
        const float v = mix(1.0, u.p[2].y * l, u.p[2].x) * u.p[1].w;
        c = mix(sty_rgb(vec3(h, clamp(u.p[1].z, 0.0, 1.0), clamp(v, 0.0, 1.0))), c, u.p[2].z);
    } else if (mode == 4) { // vinheta: p[1] = (centro px, raio interno, largura); p[2] = (altura rel., largura rel., giro rad, quadrado)
        // p[3] = cor rgb + opacidade; p[4] = (combinar, brilho da fonte, curva)
        const vec2 L = u.layer.xy;
        vec2 d = (ae_px() - u.p[1].xy) / (0.5 * L.x);
        const float cs = cos(u.p[2].z), sn = sin(u.p[2].z);
        d = vec2(cs * d.x + sn * d.y, -sn * d.x + cs * d.y) / max(u.p[2].yx, vec2(1e-4));
        const float pw = 2.0 / max(1.0 - 0.95 * clamp(u.p[2].w, 0.0, 1.0), 0.05);
        const float rho = pow(pow(abs(d.x), pw) + pow(abs(d.y), pw), 1.0 / pw);
        const float t = clamp((rho - u.p[1].z) / max(u.p[1].w, 1e-4), 0.0, 1.0);
        const float m = t * t * (3.0 - 2.0 * t) * u.p[3].w;
        const vec3 src = c * u.p[4].y, col = u.p[3].rgb;
        const int comb = int(u.p[4].x + 0.5);
        if (comb == 0) c = mix(src, col, m);
        else if (comb == 1) c = src * mix(vec3(1.0), col, m);
        else if (comb == 2) c = src + col * m;
        else if (comb == 3) c = vec3(1.0) - (vec3(1.0) - src) * (vec3(1.0) - col * m);
        else if (comb == 4) c = src - (vec3(1.0) - col) * m;
        // Medido: "só a vinheta" mostra a máscara (preto dentro, branco na borda).
        else if (comb == 5) { o_color = fx_out(vec4(vec3(m), 1.0)); return; }
        else { o_color = fx_out(vec4(vec3(1.0 - m), 1.0)); return; }
    } else if (mode == 5) { // mosaico: p[1] = (largura do bloco px, altura, deslocar x, y px); p[2] = (suavizar, mistura)
        const vec2 L = u.layer.xy, b = max(u.p[1].xy, vec2(0.5));
        const vec2 q = (ae_px() - 0.5 * L - u.p[1].zw) / b;
        // Medido: grade presa ao centro da camada; cada bloco mostra a cor do seu centro.
        const vec2 cell = floor(q);
        vec4 t = ae_decode(textureLod(u_tex0, ae_uv_of_px((cell + 0.5) * b + 0.5 * L + u.p[1].zw), 0.0));
        if (u.p[2].x > 0.0) {
            // Suavizar: mistura com a média do bloco (4×4 amostras), medido mais perto que interpolar centros.
            vec4 avg = vec4(0.0);
            for (int j = 0; j < 4; ++j)
                for (int i = 0; i < 4; ++i)
                    avg += ae_decode(textureLod(u_tex0, ae_uv_of_px((cell + (vec2(i, j) + 0.5) / 4.0) * b + 0.5 * L + u.p[1].zw), 0.0));
            t = mix(t, avg / 16.0, clamp(u.p[2].x, 0.0, 1.0));
        }
        c = mix(t.rgb, c, u.p[2].y);
        o_color = fx_out(vec4(clamp(c, 0.0, 1.0) * mix(t.a, s.a, u.p[2].y), mix(t.a, s.a, u.p[2].y)));
        return;
    }
    else if (mode == 6) { // bordas, acabamento: tex0 = bordas (codificadas); c[0] = pesos rgb; p[1] = (efeito 0 cor 1 mono 2 croma, saturação)
        c = c * u.c[0].rgb;
        const float y = fx_luma(c);
        const int fx = int(u.p[1].x + 0.5);
        if (fx == 1) c = vec3(y);
        else if (fx == 2) c = c - vec3(y) + vec3(0.5);
        c = vec3(fx_luma(c)) + u.p[1].y * (c - vec3(fx_luma(c)));
        const float a = textureLod(u_tex1, uv, 0.0).a;
        o_color = fx_out(vec4(clamp(c, 0.0, 1.0) * a, a));
        return;
    }
    o_color = fx_out(vec4(clamp(c, 0.0, 1.0) * s.a, s.a));
}
