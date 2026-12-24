#version 450
// Estatística do quadro para os ajustes automáticos: amostra 64x64, distribuição
// acumulada em 256 níveis e os pontos de corte. Só leitura exata (texelFetch).
#include "ae_common.glsl"

// p[0] = corte do preto, corte do branco (frações); p[11].w = etapa
const int kSide = 64;

void main() {
    const int op = int(u.p[11].w + 0.5);
    const ivec2 at = ivec2(gl_FragCoord.xy);
    if (op == 0) {
        o_color = ae_decode(texture(u_tex0, v_uv));
        return;
    }
    if (op == 1) {
        // Linha 0: fração <= nível. Linha 1: fração >= nível (as duas pontas
        // pequenas continuam exatas em meia precisão).
        const float level = float(at.x) / 255.0;
        const bool low = at.y == 0;
        vec4 hit = vec4(0.0);
        float total = 0.0;
        for (int i = 0; i < kSide * kSide; ++i) {
            const vec4 s = texelFetch(u_tex0, ivec2(i % kSide, i / kSide), 0);
            const vec4 v = vec4(s.rgb, ae_luma(s.rgb));
            const vec4 in_ = low ? step(v, vec4(level + 0.5 / 255.0)) : step(vec4(level - 0.5 / 255.0), v);
            hit += in_ * s.a;
            total += s.a;
        }
        o_color = total > 0.0 ? hit / total : vec4(low ? level : 1.0 - level);
        return;
    }
    // Quatro pontos: 0 preto, 1 branco, 2 mediana, 3 há pixels.
    vec4 black = vec4(0.0), white = vec4(1.0), median = vec4(0.5);
    vec4 gotBlack = vec4(0.0), gotWhite = vec4(0.0), gotMedian = vec4(0.0);
    for (int i = 0; i < 256; ++i) {
        const float up = float(i) / 255.0, down = 1.0 - up;
        const vec4 below = texelFetch(u_tex0, ivec2(i, 0), 0);
        const vec4 above = texelFetch(u_tex0, ivec2(255 - i, 1), 0);
        const vec4 b = (1.0 - gotBlack) * step(vec4(u.p[0].x + 1e-5), below);
        black = mix(black, vec4(up), b);
        gotBlack = max(gotBlack, b);
        const vec4 w = (1.0 - gotWhite) * step(vec4(u.p[0].y + 1e-5), above);
        white = mix(white, vec4(down), w);
        gotWhite = max(gotWhite, w);
        const vec4 m = (1.0 - gotMedian) * step(vec4(0.5), below);
        median = mix(median, vec4(up), m);
        gotMedian = max(gotMedian, m);
    }
    o_color = at.x == 0 ? black : at.x == 1 ? white : median;
}
