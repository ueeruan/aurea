#version 450
// =============================================================================
//  Aurea / fx115_blur.frag: lote Desfoque (FxBlur.cpp), modo em p[0].x.
//
//  1 preparar  : entrada → cor CODIFICADA na forma que o efeito desfoca
//  2 acabamento: junta a fonte e até 4 imagens desfocadas (canal por canal)
//  3 em linha  : núcleo ao longo de uma direção, borda escolhida
//  4 mediana   : janela retangular por canal, seleção exata
//
//  Especificação pelo comportamento medido (build/reference/sapphire-2026.5,
//  models_blur.py e effects_blur.py); as contas são do Aurea.
// =============================================================================
#include "fx115_common.glsl"

layout(set = 0, binding = AUREA_TEX1) uniform sampler2D u_tex1;
layout(set = 0, binding = AUREA_TEX2) uniform sampler2D u_tex2;
layout(set = 0, binding = AUREA_TEX3) uniform sampler2D u_tex3;
layout(set = 0, binding = AUREA_TEX4) uniform sampler2D u_tex4;

// Forma da cor: 0 pré-multiplicada (opacidade "normal"), 1 reta ("como
// pré-multiplicado"), 2 reta com alfa 1 ("tudo opaco").
vec4 blur_form(vec4 s, int form) {
    if (form == 0) return vec4(s.rgb * s.a, s.a);
    if (form == 1) return s.a > 1e-5 ? s : vec4(0.0);
    return vec4(s.rgb, 1.0);
}

vec4 blur_pick(vec4 t[4], vec4 which) {
    vec4 o;
    for (int c = 0; c < 4; ++c) o[c] = t[clamp(int(which[c] + 0.5), 0, 3)][c];
    return o;
}

// --- 3: em linha -------------------------------------------------------------
// Coordenada em índices de texel (centro do texel i = i). Borda: 1 transparente
// (fora de [0, n−1] vale 0), 2 repete a beira, 3 espelha no centro do texel da
// beira (d c b | a b c d). Espelhar a coordenada e depois interpolar dá o mesmo
// que interpolar a imagem estendida, porque a extensão é simétrica.
// Texels da camada dentro da textura atual: xy = primeiro texel, zw = quantos.
// A entrada pode trazer margem em volta; a borda medida é a da camada.
vec4 layer_texels(vec2 size) {
    const vec2 scale = size / max(u.inRegion.zw, vec2(1e-4));
    const vec2 first = floor(-u.inRegion.xy * scale + 0.5);
    const vec2 count = max(floor(u.layer.xy * scale + 0.5), vec2(1.0));
    return vec4(first, count);
}
float line_edge(float t, float n, int edge, inout bool outside) {
    if (edge == 1) { if (t < 0.0 || t > n - 1.0) outside = true; return clamp(t, 0.0, n - 1.0); }
    if (edge == 3 && n > 1.5) {
        const float period = 2.0 * (n - 1.0);
        float m = mod(t, period);
        if (m > n - 1.0) m = period - m;
        return m;
    }
    return clamp(t, 0.0, n - 1.0);
}
vec4 line_at(vec2 t, vec2 size, int edge) {
    bool outside = false;
    const vec4 L = layer_texels(size);
    const vec2 q = L.xy + vec2(line_edge(t.x - L.x, L.z, edge, outside), line_edge(t.y - L.y, L.w, edge, outside));
    return outside ? vec4(0.0) : textureLod(u_tex0, (clamp(q, vec2(0.0), size - 1.0) + 0.5) / size, 0.0);
}
float line_weight(float i, float h, int filt, float bias) {
    const float u = abs(i) / h;
    float w;
    if (filt == 1) w = clamp(h + 0.5 - abs(i), 0.0, 1.0);
    else if (filt == 2) w = max(1.0 - u, 0.0);
    else w = u <= 0.5 ? 1.0 - 2.0 * u * u : (u < 1.0 ? 2.0 * (1.0 - u) * (1.0 - u) : 0.0);
    return w * max(1.0 + (2.0 * bias - 1.0) * (i / h), 0.0);
}
// line: xy = passo por amostra (texels), z = meia-largura (amostras), w = amostras de cada lado.
// Medido: as amostras ficam em passos inteiros; deslocar move o centro dos pesos (center, em amostras).
vec4 line_blur(vec2 at, vec2 size, vec4 line, float center, int filt, float bias, int edge) {
    if (line.z <= 1e-6) return line_at(at, size, edge);
    // Só onde o peso pode ser > 0: em volta do centro, meia-largura + 1 de cada lado.
    // O custo fica preso à largura, não ao deslocamento (que pode ir a ±32767).
    const int n = min(int(line.w + 0.5), 2048);
    const int c = int(floor(clamp(center, -65536.0, 65536.0) + 0.5));
    vec4 sum = vec4(0.0);
    float total = 0.0;
    for (int i = c - n; i <= c + n; ++i) {
        const float w = line_weight(float(i) - center, line.z, filt, bias);
        if (w <= 0.0) continue;
        sum += w * line_at(at - float(i) * line.xy, size, edge);
        total += w;
    }
    return total > 0.0 ? sum / total : line_at(at, size, edge);
}

// --- 4: mediana -------------------------------------------------------------
const int kMedianSide = 4;  // janela de até 9 x 9 nesta resolução (o C++ reduz antes)

void main() {
    const int mode = int(u.p[0].x + 0.5);
    const vec2 uv = ae_in_uv();

    if (mode == 1) { // preparar
        vec4 s = blur_form(ae_decode(textureLod(u_tex0, uv, 0.0)), int(u.p[1].x + 0.5));
        const int shape = int(u.p[1].y + 0.5); // 1 luma nos três canais, 2 croma + luma (alfa guarda o luma)
        const float l = fx_luma(s.rgb);
        if (shape == 1) s.rgb = vec3(l);
        else if (shape == 2) s = vec4(s.rgb - vec3(l), l);
        o_color = s;
        return;
    }

    if (mode == 3) { // em linha: canal a canal quando vermelho, verde e azul diferem
        const vec2 size = vec2(textureSize(u_tex0, 0));
        const vec2 at = floor(v_uv * size);
        const int filt = int(u.p[7].x + 0.5), edge = int(u.p[7].z + 0.5);
        const float bias = u.p[7].y;
        const vec4 r = line_blur(at, size, u.p[1], u.p[4].x, filt, bias, edge);
        if (u.p[7].w < 0.5) { o_color = r; return; }
        const vec4 g = line_blur(at, size, u.p[2], u.p[5].x, filt, bias, edge);
        const vec4 b = line_blur(at, size, u.p[3], u.p[6].x, filt, bias, edge);
        o_color = vec4(r.r, g.g, b.b, r.a); // medido: o alfa segue o vermelho
        return;
    }

    if (mode == 4) { // mediana; p[1] = meia-janela X por canal, p[2] = Y
        const ivec2 size = textureSize(u_tex0, 0);
        const ivec2 at = ivec2(v_uv * vec2(size));
        const vec4 L = layer_texels(vec2(size));
        const ivec2 first = ivec2(L.xy), n = ivec2(L.zw);
        const ivec4 hx = ivec4(clamp(u.p[1] + 0.5, 0.0, float(kMedianSide)));
        const ivec4 hy = ivec4(clamp(u.p[2] + 0.5, 0.0, float(kMedianSide)));
        const int mx = max(max(hx.x, hx.y), max(hx.z, hx.w)), my = max(max(hy.x, hy.y), max(hy.z, hy.w));
        vec4 v[(2 * kMedianSide + 1) * (2 * kMedianSide + 1)];
        int count = 0;
        for (int dy = -my; dy <= my; ++dy)
            for (int dx = -mx; dx <= mx; ++dx)
            {
                // Medido: a janela é cortada na borda da camada (sem espelho); fora dela não conta.
                const ivec2 q = at + ivec2(dx, dy) - first;
                const bool inside = all(greaterThanEqual(q, ivec2(0))) && all(lessThan(q, n));
                v[count++] = inside ? texelFetch(u_tex0, clamp(first + q, ivec2(0), size - 1), 0) : vec4(4.0);
            }
        // Amostras dentro da camada em cada canal; a mediana é a de baixo (posto (n − 1) / 2).
        const ivec2 rel = at - first;
        const ivec4 cx = min(ivec4(rel.x) + hx, ivec4(n.x - 1)) - max(ivec4(rel.x) - hx, ivec4(0)) + 1;
        const ivec4 cy = min(ivec4(rel.y) + hy, ivec4(n.y - 1)) - max(ivec4(rel.y) - hy, ivec4(0)) + 1;
        const vec4 need = vec4((max(cx, ivec4(1)) * max(cy, ivec4(1)) - 1) / 2 + 1);
        vec4 lo = vec4(-1.0), hi = vec4(2.0);
        for (int it = 0; it < 22; ++it) {
            const vec4 mid = 0.5 * (lo + hi);
            vec4 below = vec4(0.0);
            int k = 0;
            for (int dy = -my; dy <= my; ++dy)
                for (int dx = -mx; dx <= mx; ++dx) {
                    const vec4 in_window = vec4(lessThanEqual(ivec4(abs(dx)), hx)) * vec4(lessThanEqual(ivec4(abs(dy)), hy));
                    below += in_window * vec4(lessThanEqual(v[k++], mid));
                }
            const bvec4 enough = greaterThanEqual(below, need);
            hi = mix(hi, mid, vec4(enough));
            lo = mix(mid, lo, vec4(enough));
        }
        // O menor valor acima de `lo` é a mediana (a faixa final é menor que um nível).
        vec4 best = vec4(3.0);
        int k = 0;
        for (int dy = -my; dy <= my; ++dy)
            for (int dx = -mx; dx <= mx; ++dx) {
                const bvec4 in_window = bvec4(vec4(lessThanEqual(ivec4(abs(dx)), hx)) * vec4(lessThanEqual(ivec4(abs(dy)), hy)));
                const vec4 x = v[k++];
                for (int c = 0; c < 4; ++c)
                    if (in_window[c] && x[c] > lo[c]) best[c] = min(best[c], x[c]);
            }
        o_color = best;
        return;
    }

    // --- 2: acabamento ---------------------------------------------------------
    // p[1]: x = tipo (0 tom, 1 croma, 2 foco suave), y = forma, z = mistura com o original, w = brilho
    // p[2]/p[4]: textura de cada canal (0..3) para as duas leituras, p[5] = fração entre elas por canal
    // p[3]: alfa = (a·escala + clarear·(1 − a)) misturado com o original, vezes w
    //   x = escala, y = clarear, z = mistura, w = multiplicador
    // c[0].rgb = ganho por canal, c[1].rgb = clarear por canal
    // p[6]: x = escala do croma, y = escala do luma, z = somar, w = misturar com o desfocado
    const vec4 src = ae_decode(textureLod(u_tex0, uv, 0.0));
    const int form = int(u.p[1].y + 0.5);
    const vec4 x = blur_form(src, form);
    const vec4 t[4] = vec4[4](textureLod(u_tex1, uv, 0.0), textureLod(u_tex2, uv, 0.0), textureLod(u_tex3, uv, 0.0),
                              textureLod(u_tex4, uv, 0.0));
    const vec4 b = mix(blur_pick(t, u.p[2]), blur_pick(t, u.p[4]), u.p[5]);
    const int kind = int(u.p[1].x + 0.5);
    const float m = u.p[1].z;
    vec3 o;
    float al;
    if (kind == 1) { // croma e luma desfocados separados
        o = b.a * u.p[6].y + b.rgb * u.p[6].x + vec3(u.p[6].z);
        o = mix(o, x.rgb, m);
        al = x.a;
    } else if (kind == 2) { // foco suave: média geométrica com o desfocado
        const vec3 g = sqrt(max(x.rgb * b.rgb, vec3(0.0)));
        o = mix(mix(g, b.rgb, u.p[6].w), x.rgb, m);
        o = o * u.p[1].w + u.c[1].rgb * (vec3(1.0) - o);
        al = x.a;
    } else {
        o = b.rgb * u.c[0].rgb + u.c[1].rgb * (vec3(1.0) - b.rgb);
        o = mix(o, x.rgb, m);
        const float ab = b.a * u.p[3].x + u.p[3].y * (1.0 - b.a);
        al = mix(ab, x.a, u.p[3].z) * u.p[3].w;
    }
    o = clamp(o, 0.0, 1.0);
    if (form == 2) { o_color = ae_encode(o, 1.0); return; }
    al = clamp(al, 0.0, 1.0);
    // Pré-multiplicada: a cor não passa do alfa. Reta: multiplica pelo alfa.
    o_color = fx_out(vec4(form == 0 ? min(o, vec3(al)) : o * al, al));
}
