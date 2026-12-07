// =============================================================================
//  Aurea / shaders / effects / fx115_common.glsl
//
//  Peças do lote 1.1.5 (Fx115.cpp), de DogVision a DistortBlur. Cada efeito foi
//  especificado pela SAÍDA medida em imagens de teste (um parâmetro por vez);
//  a matemática e o código são do Aurea.
//
//  O lote trabalha em cor CODIFICADA (sRGB) pré-multiplicada: o passe "encode"
//  converte a entrada uma vez e os seguintes amostram essa imagem, para a
//  interpolação bilinear acontecer no mesmo espaço da referência.
// =============================================================================
#ifndef AUREA_FX115_COMMON_GLSL
#define AUREA_FX115_COMMON_GLSL

#include "ae_common.glsl"

float fx_luma(vec3 c) { return dot(c, vec3(0.3125, 0.5, 0.1875)); }
vec3 fx_saturate(vec3 c, float s) { const float l = fx_luma(c); return vec3(l) + s * (c - vec3(l)); }
vec3 fx_straight(vec4 p) { return p.a > 1e-5 ? p.rgb / p.a : vec3(0.0); }
/// Dois valores 0..1 em parte grossa (exata em meia precisão) + resto.
vec4 fx_split(vec2 v) { const vec2 hi = floor(v * 1024.0) / 1024.0; return vec4(hi, v - hi); }
/// Codificado pré-multiplicado → linear pré-multiplicado (a saída do motor).
vec4 fx_out(vec4 p) {
    const float a = clamp(p.a, 0.0, 1.0);
    return a > 1e-5 ? ae_encode(p.rgb / a, a) : vec4(0.0);
}

#ifdef FX115_SAMPLER
// Imagem codificada (u_tex0) e as três reduções 2x2 dela. Em Y os pares
// começam embaixo, então as caixas são contadas de baixo para cima.
layout(set = 0, binding = AUREA_TEX1) uniform sampler2D u_tex1;
layout(set = 0, binding = AUREA_TEX2) uniform sampler2D u_tex2;
layout(set = 0, binding = AUREA_TEX3) uniform sampler2D u_tex3;

// p[11]: x/y = borda X/Y (0 nenhuma, 1 repetir, 2 refletir), z = filtrar, w = reduções disponíveis.
vec4 fx_fetch(int level, vec2 uv) {
    if (level == 0) return textureLod(u_tex0, uv, 0.0);
    if (level == 1) return textureLod(u_tex1, uv, 0.0);
    if (level == 2) return textureLod(u_tex2, uv, 0.0);
    return textureLod(u_tex3, uv, 0.0);
}
/// Borda em texels. `side` desloca meio texel o eixo do espelho (medido: +x, -y).
/// `edge` = distância até a beira (negativa fora) quando não há borda.
float fx_wrap(float t, float size, float mode, float side, out float edge) {
    edge = 1e6;
    if (mode > 1.5) {
        float q = mod(t - 0.5 * side, 2.0 * size);
        if (q > size) q = 2.0 * size - q;
        return clamp(q + 0.5 * side, 0.5, size - 0.5);
    }
    if (mode > 0.5) return mod(t, size);
    edge = min(t, size - t);
    return clamp(t, 0.5, size - 0.5);
}
float fx_level(float s) {
    s = clamp(s, 1.0, 64.0);
    const float k = floor(log2(s) + 1e-4);
    return k + s / exp2(k) - 1.0;
}
/// Cobertura na beira sem borda: a rampa tem a largura da caixa de cada nível.
float fx_cover(float edge, float level) {
    const float k = floor(level + 1e-4), len = exp2(k);
    return mix(clamp(edge / len + 0.5, 0.0, 1.0), clamp(edge / (2.0 * len) + 0.5, 0.0, 1.0), clamp(level - k, 0.0, 1.0));
}
/// Pesos de um eixo: médias em caixas de 1, 2, 4 ou 8 texels alinhadas,
/// interpoladas entre caixas e entre níveis. No máximo 12 leituras (só onde a
/// imagem encolhe mais de 4 vezes num eixo e quase nada no outro).
int fx_axis(float x, float level, float size, bool tiled, out float pos[12], out float wei[12]) {
    for (int i = 0; i < 12; ++i) { pos[i] = x; wei[i] = 0.0; }
    const float base = min(floor(level + 1e-4), 3.0);
    const float f = base > 2.5 ? 0.0 : clamp(level - base, 0.0, 1.0);
    int n = 0;
    for (int k = 0; k < 2; ++k) {
        const float w = k == 0 ? 1.0 - f : f;
        if (w < 0.002) continue;
        const float a = base + float(k);
        if (a < 0.5) { pos[n] = x; wei[n] = w; ++n; continue; }
        const float len = exp2(a);
        const int reads = a < 1.5 ? 1 : (a < 2.5 ? 2 : 4);
        const float q = x / len - 0.5, i0 = floor(q), fr = q - i0, last = ceil(size / len) - 1.0;
        for (int b = 0; b < 2; ++b) {
            float box = i0 + float(b);
            if (!tiled) box = clamp(box, 0.0, last);
            const float bw = w * (b == 0 ? 1.0 - fr : fr);
            for (int r = 0; r < reads; ++r) { pos[n] = box * len + 1.0 + 2.0 * float(r); wei[n] = bw / float(reads); ++n; }
        }
    }
    return n;
}
/// Amostra sem filtro de encolhimento (px da camada).
vec4 fx_plain(vec2 px) {
    const vec2 size = 1.0 / u.texel.xy;
    vec2 t = (px - u.inRegion.xy) * u.texel.zw, edge;
    t.x = fx_wrap(t.x, size.x, u.p[11].x, 1.0, edge.x);
    t.y = fx_wrap(t.y, size.y, u.p[11].y, -1.0, edge.y);
    const vec2 c = clamp(edge + vec2(0.5), 0.0, 1.0);
    return textureLod(u_tex0, t * u.texel.xy, 0.0) * (c.x * c.y);
}
/// Amostra em px da camada; `s` = quanto a imagem encolhe em cada eixo da fonte.
vec4 fx_sample(vec2 px, vec2 s) {
    const vec2 size = 1.0 / u.texel.xy;
    vec2 t = (px - u.inRegion.xy) * u.texel.zw;
    vec2 edge;
    t.x = fx_wrap(t.x, size.x, u.p[11].x, 1.0, edge.x);
    t.y = fx_wrap(t.y, size.y, u.p[11].y, -1.0, edge.y);
    vec2 lod = u.p[11].z < 0.5 ? vec2(0.0) : vec2(fx_level(s.x), fx_level(s.y));
    const float c = fx_cover(edge.x, lod.x) * fx_cover(edge.y, lod.y);
    if (c <= 0.0) return vec4(0.0);
    if (max(lod.x, lod.y) < 0.004) return textureLod(u_tex0, t * u.texel.xy, 0.0) * c;
    const int down = int(min(floor(min(lod.x, lod.y) + 1e-4), u.p[11].w));
    const float unit = exp2(float(down));
    const vec2 ds = ceil(size / unit - 1e-3);
    lod -= vec2(float(down));
    float posX[12];
    float weiX[12];
    float posY[12];
    float weiY[12];
    const int nx = fx_axis(t.x / unit, lod.x, ds.x, u.p[11].x > 0.5 && u.p[11].x < 1.5, posX, weiX);
    const int ny = fx_axis((size.y - t.y) / unit, lod.y, ds.y, u.p[11].y > 0.5 && u.p[11].y < 1.5, posY, weiY);
    vec4 acc = vec4(0.0);
    for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i)
            acc += weiX[i] * weiY[j] * fx_fetch(down, vec2(posX[i], ds.y - posY[j]) / ds);
    return acc * c;
}
/// Encolhimento por eixo da fonte a partir das derivadas do mapa.
vec2 fx_scale(vec2 dx, vec2 dy) {
    const vec2 a = abs(dx), b = abs(dy);
    return max(a, b) + 0.5 * min(a, b);
}
#endif

#endif
