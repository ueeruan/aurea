// =============================================================================
//  Aurea / fx115_stylize.glsl: efeitos de pixel dos lotes Estilizar e seguintes.
//  Cor CODIFICADA reta; a saída volta para o linear pré-multiplicado do motor.
//
//  Este arquivo é o corpo comum: quem compila é effects/stylize/<efeito>.frag, que define
//  STY_MODE (o modo abaixo) e, nos modos com mais de um efeito, STY_KIND (o tipo). Os dois
//  são constantes, então cada pipeline leva só o código do seu efeito. NUNCA voltar a
//  escolher modo ou tipo por uniform: o shader único tinha 75 mil instruções e 435 laços, e o
//  compilador da Mali levava segundos e centenas de MB nele (Wipe Clock, 1.2.x).
//
//  1 solarizar   2 bleach bypass   3 pseudocor   4 vinheta   5 mosaico   6 bordas
//  10 cortinas (FxWipe.cpp; u_tex1 = camada de fundo)   11 dissolver
//  12 dissoluções por pixel e 13 com deformação (FxDissolve.cpp; u_tex2 = frente já desfocada)
//  14 gradientes, grade e forma (FxRender.cpp)   15 transições de movimento (FxMotionTransition.cpp)
//  16 relevo, posterizar, difusão e neblina (FxStylize3.cpp)   17 meio-tom, linhas e grão (FxStylize4.cpp)
//  18 composição: Layer, MathOps, MatteOps, ZComp, EdgeFlash (FxComposite.cpp; u_tex3 = profundidade de A)
//  19 a 22 tempo (FxTime.cpp)   23 a 27 luz (FxLight.cpp)   28 e 29 faixas e cortes (FxStrip.cpp)
//  30 nuvens (FxClouds.cpp)   31 texturas (FxTexture.cpp)
//
//  Especificação pelo comportamento medido numa imagem de rampas (cinza, matiz e
//  blocos de cor) e em imagens de teste no After Effects (LOTE_STYLIZE1.md).
// =============================================================================
#ifndef STY_MODE
#error "defina STY_MODE (effects/stylize/*.frag)"
#endif
#ifndef STY_KIND
#define STY_KIND 0 // modo de um efeito só
#endif
#extension GL_EXT_control_flow_attributes : require

#include "fx115_common.glsl"

layout(set = 0, binding = AUREA_TEX1) uniform sampler2D u_tex1;
layout(set = 0, binding = AUREA_TEX2) uniform sampler2D u_tex2;
layout(set = 0, binding = AUREA_TEX3) uniform sampler2D u_tex3;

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

// --- Cortinas (modo 10, FxWipe.cpp) ----------------------------------------------
// Campo de troca m ∈ [0, 1]: o pixel passa para o fundo quando o progresso passa de m.
vec2 wp_rot(vec2 v, float a) { const float c = cos(a), s = sin(a); return vec2(v.x * c + v.y * s, -v.x * s + v.y * c); }
float wp_tri(float t) { return 2.0 * abs(t - floor(t) - 0.5); }
float wp_hash(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
/// Ruído de gradiente 2D (−1..1 → 0..1), sem os contornos quadrados do ruído de valor; z = semente.
float wp_gnoise(vec3 p) {
    const vec2 i = floor(p.xy), f = fract(p.xy), w = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    float r[4];
    for (int k = 0; k < 4; ++k) {
        const vec2 o = vec2(float(k & 1), float(k >> 1));
        const float a = 6.2831853 * wp_hash(i + o + vec2(37.0, 17.0) * p.z);
        r[k] = dot(vec2(cos(a), sin(a)), f - o);
    }
    return 0.5 + 0.7 * mix(mix(r[0], r[1], w.x), mix(r[2], r[3], w.x), w.y);
}
float wp_noise(vec3 p) {
    const vec3 i = floor(p), f = fract(p), w = f * f * (3.0 - 2.0 * f);
    float n[8];
    for (int k = 0; k < 8; ++k) {
        const vec3 o = vec3(float(k & 1), float((k >> 1) & 1), float((k >> 2) & 1));
        n[k] = wp_hash((i.xy + o.xy) + 17.0 * (i.z + o.z));
    }
    return mix(mix(mix(n[0], n[1], w.x), mix(n[2], n[3], w.x), w.y), mix(mix(n[4], n[5], w.x), mix(n[6], n[7], w.x), w.y), w.z);
}
// --- Texturas (modo 31, FxTexture.cpp) ---------------------------------------------
float tp(int i) { // 52 números em p[1..11] e c[0..1]; nos efeitos grandes (p[0].x = 31,25) a partir do 48º na textura u_tex3
    const int d0 = fract(u.p[0].x) > 0.1 ? 48 : 52;
    if (i >= d0) { const int d = i - d0; return texelFetch(u_tex3, ivec2(d >> 2, 0), 0)[d & 3]; }
    const int k = i + 4, j = k >> 2; return j < 12 ? u.p[j][k & 3] : u.c[min(j - 12, 1)][k & 3];
}
vec2 tpt(int i) { return vec2(tp(i), tp(i + 1)); }
vec3 tc(int i) { return vec3(tp(i), tp(i + 1), tp(i + 2)); }
/// Soma de oitavas de ruído de gradiente em volta de 0 (a 1ª com amplitude 1, as outras × ganho).
float tx_fbm(vec2 q, int oct, float gain, float seed) {
    float n = 0.0, a = 1.0, s = 1.0;
    for (int o = 0; o < 12; ++o) {
        if (o >= oct) break;
        n += a * (wp_gnoise(vec3(q * s, seed + float(o) * 1.7)) - 0.5);
        a *= gain; s *= 2.0;
    }
    return n;
}
/// Zap: desvio perpendicular em s ∈ [0, 1] — curva larga (presa nas pontas) e rugas em duas oitavas (cyc ondas no caminho).
float zp_off(float s, float tot, float sd, float wig, float curvePx, float wrinklePx, float cyc) {
    const float env = sin(3.14159265 * clamp(s, 0.0, 1.0)), env2 = clamp(min(s, 1.0 - s) * 24.0, 0.0, 1.0);
    return env * curvePx * (wp_gnoise(vec3(s * 2.6, wig * 0.4, sd)) - 0.5)
         + env2 * wrinklePx * ((wp_gnoise(vec3(s * cyc, wig * 1.7, sd + 3.0)) - 0.5) + 0.5 * (wp_gnoise(vec3(s * cyc * 2.238, wig * 2.9, sd + 5.0)) - 0.5));
}
/// Zap: ponto do caminho em s ∈ [0, 1] (Catmull-Rom pelos pontos) com o desvio da curva e das rugas; tg = direção.
vec2 zp_path(vec2 P[6], int np, float s, float tot, float sd, float wig, out vec2 tg) {
    const int segs = max(np - 1, 1);
    const float fs = clamp(s, 0.0, 1.0) * float(segs);
    const int sg = min(int(fs), segs - 1);
    const float t = fs - float(sg);
    const vec2 p0 = P[max(sg - 1, 0)], p1 = P[sg], p2 = P[min(sg + 1, np - 1)], p3 = P[min(sg + 2, np - 1)];
    const vec2 c = 0.5 * (2.0 * p1 + (p2 - p0) * t + (2.0 * p0 - 5.0 * p1 + 4.0 * p2 - p3) * t * t + (3.0 * p1 - p0 - 3.0 * p2 + p3) * t * t * t);
    const vec2 d = 0.5 * ((p2 - p0) + 2.0 * (2.0 * p0 - 5.0 * p1 + 4.0 * p2 - p3) * t + 3.0 * (3.0 * p1 - p0 - 3.0 * p2 + p3) * t * t);
    tg = normalize(d + vec2(1e-5, 0.0));
    return c + vec2(-tg.y, tg.x) * zp_off(s, tot, sd, wig, tp(26) * tot, tp(25) * 0.06 * tot, 21.0);
}
float tx_bump(vec2 q, int oct, float seed, float thr, float smooth_) {
    const float n = 0.5 + 1.2 * tx_fbm(q, oct, 0.55, seed * 31.0);
    const float x = n - thr, s = 0.02 + smooth_ * 0.3;
    return thr > 0.0 ? 0.5 * (x + sqrt(x * x + s * s)) : n;
}
/// Dissolução (c[2].w ≥ 0): o fundo (u_tex2) centrado sobre a camada, c[0] = (tem fundo, mistura, tamanho do fundo).
vec4 tx_bgd(vec2 p) {
    if (u.c[0].x < 0.5) return vec4(0.0);
    const vec2 ls = ae_layer_size(), os = max(u.c[0].zw, vec2(1.0));
    return ae_decode(textureLod(u_tex2, (p - ls * 0.5 + os * 0.5) / os, 0.0));
}
/// A entrada no pixel p; nas dissoluções, a mistura pré-multiplicada da frente com o fundo.
vec4 tx_src(vec2 p) {
    const vec4 a = ae_decode(ae_at_px(p));
    if (u.c[2].w < 0.0) return a;
    const vec4 b = tx_bgd(p);
    const float w = u.c[0].y, al = mix(a.a, b.a, w);
    return vec4((a.rgb * a.a * (1.0 - w) + b.rgb * b.a * w) / max(al, 1e-5), al);
}
/// Força de borda (Sobel na luminância codificada) com passo r px.
float tx_edge(vec2 p, float r) {
    float l[9];
    for (int k = 0; k < 9; ++k) l[k] = ae_luma(tx_src(p + r * vec2(float(k % 3 - 1), float(k / 3 - 1))).rgb);
    const float gx = (l[2] + 2.0 * l[5] + l[8]) - (l[0] + 2.0 * l[3] + l[6]);
    const float gy = (l[6] + 2.0 * l[7] + l[8]) - (l[0] + 2.0 * l[1] + l[2]);
    return length(vec2(gx, gy)) * 0.25;
}
/// Lente desfocada (u_tex1, uv da entrada × c[1].xy + c[1].zw): luminância no pixel p.
float tx_lens(vec2 p) { return ae_luma(ae_decode(textureLod(u_tex1, ae_uv_of_px(p) * u.c[1].xy + u.c[1].zw, 0.0)).rgb); }
/// Borda do AE por eixo: 1 nada (transparente), 2 repetir, 3 refletir, 4 esticar a borda.
float tx_wrap1(float x, float m, float n) {
    if (m > 3.5) return clamp(x, 0.0, n - 0.5);
    if (m > 2.5) { const float t = mod(x, 2.0 * n); return t < n ? t : 2.0 * n - t; }
    if (m > 1.5) return mod(x, n);
    return x;
}
vec2 tx_wrap(vec2 p, vec2 m, vec2 L) { return vec2(tx_wrap1(p.x, m.x, L.x), tx_wrap1(p.y, m.y, L.y)); }
/// Traços de pincel (AutoPaint/CartoonPaint): células de W/freq, cada uma com um traço na cor da origem, alinhado às bordas
/// conforme align; estilo 0 Van Gogh, 1 pelos (longos e finos), 2 pontilhar (discos). inner = 1 no meio do traço.
vec3 tx_paint(vec2 px, float freq, float slen, float align, float seed, float jit, int style, out float inner) {
    const vec2 L = ae_layer_size();
    const float cs = L.x / max(freq * 1.4, 1.0);
    const float js = jit > 0.5 ? floor(u.p[0].z * 30.0 / jit) : 0.0;
    float hl = 0.9 * cs * exp2(slen / 10.0 + 0.5), hw = 0.3 * cs;
    if (style == 1) { hl *= 1.8; hw *= 0.45; }
    if (style == 2) { hl = 0.75 * cs; hw = 0.75 * cs; }
    const vec2 gi = floor(px / cs);
    float best = -1.0;
    vec2 bo = px;
    inner = 0.0;
    const int R = int(clamp(ceil(hl / cs), 1.0, 4.0));
    for (int j = -4; j <= 4; ++j) for (int i = -4; i <= 4; ++i) {
        if (abs(i) > R || abs(j) > R) continue;
        const vec2 g = gi + vec2(float(i), float(j));
        const vec2 o = (g + vec2(wp_hash(g + 3.1 * seed + js), wp_hash(g.yx + 7.7 + js))) * cs;
        const float h4 = wp_hash(g.yx + 41.0 + seed);
        const float e = max(cs, 1.5);
        const vec2 gr = vec2(ae_luma(tx_src(o + vec2(e, 0.0)).rgb) - ae_luma(tx_src(o - vec2(e, 0.0)).rgb), ae_luma(tx_src(o + vec2(0.0, e)).rgb) - ae_luma(tx_src(o - vec2(0.0, e)).rgb));
        const float ga = atan(gr.y, gr.x) + 1.5707963;
        const float th = mix(ga, 6.2831853 * wp_hash(g + 19.3 + js), (1.0 - align) * 0.35 + 0.65 * (1.0 - clamp(length(gr) * 12.0, 0.0, 1.0)));
        const vec2 l = wp_rot(px - o, th);
        const float u2 = l.x / hl;
        if (abs(u2) >= 1.0) continue;
        const float wv = style == 1 ? hw * (1.0 - abs(u2)) : hw * sqrt(1.0 - u2 * u2);
        if (abs(l.y) < wv && h4 > best) { best = h4; bo = o; inner = 1.0 - abs(l.y) / max(wv, 1e-3); }
    }
    return tx_src(bo).rgb;
}
// --- Espaços de cor (OCIOTransform): 0 sRGB, 1 linear sRGB, 2 Rec.709, 3 linear Rec.2020, 4 Display P3, 5 ACEScg, 6 ACES2065-1, 7 ACEScct, 8 Cineon
// O valor na entrada é sRGB codificado (como o resto do shader); cada espaço diz a transferência e as primárias.
float oc_srgb_eotf(float v) { return v <= 0.04045 ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4); }
float oc_srgb_oetf(float v) { return v <= 0.0031308 ? v * 12.92 : 1.055 * pow(max(v, 0.0), 1.0 / 2.4) - 0.055; }
float oc_709_eotf(float v) { return v < 0.081 ? v / 4.5 : pow((v + 0.099) / 1.099, 1.0 / 0.45); }
float oc_709_oetf(float v) { return v < 0.018 ? v * 4.5 : 1.099 * pow(max(v, 0.0), 0.45) - 0.099; }
float oc_cct_dec(float v) { return v <= 0.155251141552511 ? (v - 0.0729055341958355) / 10.5402377416545 : exp2(v * 17.52 - 9.72); }
float oc_cct_enc(float v) { return v <= 0.0078125 ? 10.5402377416545 * v + 0.0729055341958355 : (log2(max(v, 1e-10)) + 9.72) / 17.52; }
float oc_cin_dec(float v) { return (pow(10.0, (v * 1023.0 - 685.0) / 300.0) - 0.0108) / (1.0 - 0.0108); }
float oc_cin_enc(float v) { return (685.0 + 300.0 * log(max(v * (1.0 - 0.0108) + 0.0108, 1e-6)) / log(10.0)) / 1023.0; }
vec3 oc_decode(vec3 c, int s) {
    vec3 r;
    for (int i = 0; i < 3; ++i) {
        const float v = c[i];
        r[i] = (s == 0 || s == 4) ? oc_srgb_eotf(v) : s == 2 ? oc_709_eotf(v) : s == 7 ? oc_cct_dec(v) : s == 8 ? oc_cin_dec(v) : v;
    }
    return r;
}
vec3 oc_encode(vec3 c, int s) {
    vec3 r;
    for (int i = 0; i < 3; ++i) {
        const float v = c[i];
        r[i] = (s == 0 || s == 4) ? oc_srgb_oetf(v) : s == 2 ? oc_709_oetf(v) : s == 7 ? oc_cct_enc(v) : s == 8 ? oc_cin_enc(v) : v;
    }
    return r;
}
mat3 oc_rgb2xyz(int s) {
    if (s == 3) return mat3(0.6369580, 0.2627002, 0.0, 0.1446169, 0.6779981, 0.0280727, 0.1688810, 0.0593017, 1.0609851);
    if (s == 4) return mat3(0.4865709, 0.2289746, 0.0, 0.2656677, 0.6917385, 0.0451134, 0.1982173, 0.0792869, 1.0439444);
    if (s == 5 || s == 7) return mat3(0.6624542, 0.2722287, -0.0055746, 0.1340042, 0.6740818, 0.0040607, 0.1561877, 0.0536895, 1.0103391);
    if (s == 6) return mat3(0.9525524, 0.3439664, 0.0, 0.0, 0.7281661, 0.0, 0.0000937, -0.0721325, 1.0088252);
    return mat3(0.4123908, 0.2126390, 0.0193308, 0.3575843, 0.7151687, 0.1191948, 0.1804808, 0.0721923, 0.9505322); // sRGB / Rec.709 / Cineon
}
// Bradford D65 → D60 (branco do ACES), como o OCIO faz entre sRGB e ACES.
const mat3 OC_D65_D60 = mat3(1.01303, 0.00769, -0.00284, 0.00610, 0.99816, 0.00468, -0.01497, -0.00503, 0.92450);
vec3 oc_to_xyz(vec3 c, int s) { const vec3 x = oc_rgb2xyz(s) * c; return (s >= 5 && s <= 7) ? inverse(OC_D65_D60) * x : x; }
vec3 oc_from_xyz(vec3 c, int s) { const vec3 x = (s >= 5 && s <= 7) ? OC_D65_D60 * c : c; return inverse(oc_rgb2xyz(s)) * x; }
vec3 tx_two(float v, float b1, vec3 c1, vec3 c0, float off0) { return c0 + off0 + (c1 * b1 - c0 - off0) * v; }
/// Ladrilhos de hexágono de topo plano (circunraio s): ponto relativo ao centro mais próximo e índice dele.
vec2 wp_hex_local(vec2 q, float s, out vec2 cell) {
    const float a = 1.5 * s, b = 1.7320508 * s;
    const float i0 = floor(q.x / a);
    float best = 1e9;
    vec2 rel = q;
    cell = vec2(0.0);
    for (int di = -1; di <= 2; ++di) {
        const float i = i0 + float(di);
        const float off = mod(i, 2.0) * 0.5 * b;
        const float j0 = floor((q.y - off) / b);
        for (int dj = -1; dj <= 2; ++dj) {
            const float j = j0 + float(dj);
            const vec2 c = vec2(i * a, j * b + off);
            const vec2 d = abs(q - c);
            const float h = max(d.y, 0.8660254 * d.x + 0.5 * d.y);
            if (h < best) { best = h; rel = q - c; cell = vec2(i, j); }
        }
    }
    return rel;
}
/// Lados do hexágono girados de `mu` (cada setor usa só o próprio lado; `f` gira a fronteira dos setores).
float wp_hex_sector(vec2 q, float s, float mu, float f) {
    vec2 cell;
    const vec2 r = wp_hex_local(q, s, cell);
    const float k = floor((atan(r.y, r.x) - 0.5235988 - f * mu) / 1.0471976 + 0.5);
    const float t = 0.5235988 + 1.0471976 * k + mu;
    return dot(r, vec2(cos(t), sin(t))) / (0.8660254 * s * cos(mu));
}
#define WFX_K 1.65
float wp_field(int kind, vec2 p, vec2 L) {
    const vec2 C = u.p[2].xy;
    const float relw = u.p[2].w;
    if (kind == 0) { // círculo
        const vec2 q = wp_rot(p - C, u.p[2].z);
        return 1.0 - length(vec2(q.x / relw, q.y)) / u.c[0].z;
    }
    if (kind == 1) { // retângulo
        const vec2 q = wp_rot(p - C, u.p[3].x);
        return 1.0 - max(abs(q.x) / relw, abs(q.y)) / u.c[0].z;
    }
    if (kind == 3) return (wp_rot(p - 0.5 * L, u.p[3].x).x - u.c[0].x) / max(u.c[0].y - u.c[0].x, 1e-4); // linha
    if (kind == 4 || kind == 5) { // cunha, cunha dupla
        const vec2 q = wp_rot(p - 0.5 * L, u.p[3].x);
        const float f = (u.p[3].z > 0.5 ? -abs(q.x) : q.x) + u.p[3].y * abs(q.y);
        return (f - u.c[0].x) / max(u.c[0].y - u.c[0].x, 1e-4);
    }
    if (kind == 6) { // quatro cunhas
        const vec2 q = wp_rot(p - 0.5 * L, u.p[3].x);
        const float a = abs(q.x) / u.p[3].y, b = abs(q.y);
        return 1.0 - (max(a, b) - min(a, b)) / u.c[0].y;
    }
    if (kind == 7) { // estrela: polígono de pontas, raio interno 1 (medido: interno = cos(π/n)/(1 + ponta))
        const vec2 q = wp_rot(vec2((p.x - C.x) / relw, p.y - C.y), u.p[3].x);
        const float h = 3.14159265 / u.p[3].y;
        const float th = mod(atan(q.x, -q.y), 2.0 * h), ph = min(th, 2.0 * h - th);
        const float R = 1.0 / u.p[3].z;
        const float rho = R * sin(h) / (R * sin(ph) + sin(h - ph));
        return 1.0 - length(q) / (rho * u.c[0].z);
    }
    if (kind == 8 || kind == 9 || kind == 10 || kind == 12) { // xadrez, listras, pontos, ladrilhos
        vec2 q = p - u.c[1].xy;
        q.x /= relw;
        q = wp_rot(q, u.p[3].x);
        q.x /= u.p[3].z;
        const float c = u.p[3].y;
        if (kind == 9) return wp_tri(q.x / c - u.p[3].w);
        if (kind == 8) return max(wp_tri(q.x / c), wp_tri(q.y / c));
        if (kind == 10) { const vec2 f = q / c - floor(q / c + 0.5); return length(f) / 0.70710678; }
        const int shape = int(u.c[1].z + 0.5);
        const float s = c / 1.7320508;
        if (shape == 1) { // triângulos de lado c
            float b[3];
            for (int k = 0; k < 3; ++k) {
                const float t = radians(120.0 + 120.0 * float(k));
                b[k] = dot(q, vec2(cos(t), sin(t))) / (0.8660254 * c);
                b[k] -= floor(b[k]);
            }
            const bool up = b[0] + b[1] + b[2] < 1.5;
            return up ? 1.0 - 3.0 * min(min(b[0], b[1]), b[2]) : 1.0 - 3.0 * min(min(1.0 - b[0], 1.0 - b[1]), 1.0 - b[2]);
        }
        if (shape == 2) { // losangos: cada hexágono em três, origem num vértice
            vec2 cell;
            const vec2 r = wp_hex_local(q + vec2(s, 0.0), s, cell);
            const float th = degrees(atan(r.y, r.x));
            const float k = floor(mod(th, 360.0) / 120.0);
            const float mid = radians(60.0 + 120.0 * k);
            const vec2 dir = vec2(cos(mid), sin(mid));
            const float a = dot(r, dir) - 0.5 * s, bb = dot(r, vec2(-dir.y, dir.x));
            return abs(a) / (0.5 * s) + abs(bb) / (0.8660254 * s);
        }
        // Estrelas: lados girados 25° com a fronteira dos setores em −μ/2 (ajuste do campo medido, erro ~7 %).
        const float mu = u.c[1].w + (shape == 3 ? radians(25.0) : 0.0);
        if (abs(mu) < 1e-4) { vec2 cell; const vec2 d = abs(wp_hex_local(q, s, cell)); return max(d.y, 0.8660254 * d.x + 0.5 * d.y) / (0.8660254 * s); }
        return wp_hex_sector(q, s, mu, shape == 3 ? -0.5 : 0.0) / u.c[2].x;
    }
    if (kind == 11) { // anéis
        vec2 q = wp_rot(p - C, u.p[2].z);
        q.x /= relw;
        // Bojo medido: b > 0 → s(1 − b + b·s); b < 0 → s^(2^b), s = raio ÷ meia largura.
        const float Rn = 0.5 * L.x, s0 = length(q) / Rn, b = u.p[3].z;
        const float r = Rn * (b >= 0.0 ? s0 * (1.0 - b + b * s0) : pow(s0, exp2(b)));
        float m = wp_tri(r / u.p[3].x - u.p[3].y);
        const float rg = u.p[3].w;
        if (rg != 0.0) { const float G = clamp(length(p - C) / u.c[0].z, 0.0, 1.0); m = (m + abs(rg) * (rg > 0.0 ? G : 1.0 - G)) / (1.0 + abs(rg)); }
        return m;
    }
    // 15–20: cortinas de ruído (ruído próprio do Aurea, com a mesma escala e o mesmo ritmo de revelação medidos)
    if (kind >= 15 && kind <= 18) {
        // p[3] = (célula px, esticar X, oitavas, semente); c[1] = (deslocamento px, comprimento das tramas)
        const vec2 q = (p - u.c[1].xy) / max(u.p[3].x, 1e-3);
        float n = 0.0, a = 0.5, nn = 0.0;
        if (kind == 17) { // células: distância ao ponto sorteado mais perto (os discos crescem)
            vec2 Q = vec2(q.x / max(u.p[3].y, 1e-3), q.y), ci = floor(Q);
            float best = 9.0;
            for (int yy = -1; yy <= 1; ++yy)
                for (int xx = -1; xx <= 1; ++xx) {
                    const vec2 c = ci + vec2(xx, yy);
                    for (int k = 0; k < 3; ++k) {
                        if (float(k) >= u.p[3].z) break;
                        const vec2 pt = c + vec2(wp_hash(c + 1.7 * float(k) + u.p[3].w * 31.0), wp_hash(c + 5.3 * float(k) + u.p[3].w * 57.0));
                        best = min(best, length(Q - pt));
                    }
                }
            return clamp(sqrt(best / 0.9), 0.0, 1.0); // medido: o raio dos discos cresce com t² (um ponto por célula)
        }
        vec2 Q = vec2(q.x / max(u.p[3].y, 1e-3), q.y);
        if (kind == 18) { // tramas: ruído esticado na horizontal e na vertical, a menor das duas
            float h = 0.0, v = 0.0;
            for (int o = 0; o < 8; ++o) {
                if (float(o) >= u.p[3].z) break;
                const float s = exp2(float(o));
                h += a * wp_gnoise(vec3(Q.x * s / max(u.c[1].z, 1e-3), Q.y * s, u.p[3].w * 17.0 + float(o)));
                v += a * wp_gnoise(vec3(Q.x * s, Q.y * s / max(u.c[1].z, 1e-3), u.p[3].w * 23.0 + float(o) + 5.0));
                nn += a; a *= 0.5;
            }
            return clamp(0.5 + 1.7 * (min(h, v) / max(nn, 1e-4) - 0.46), 0.0, 1.0);
        }
        for (int o = 0; o < 8; ++o) {
            if (float(o) >= u.p[3].z) break;
            const float s = exp2(float(o));
            n += a * wp_gnoise(vec3(Q * s, u.p[3].w * 17.0 + float(o)));
            nn += a; a *= 0.5;
        }
        // Distribuição do ruído ajustada para casar a fração revelada medida (10 % → 0, 50 % → ~0,46, 90 % → 1).
        return clamp(0.5 + 1.4 * (n / max(nn, 1e-4) - 0.5) + (kind == 16 ? 0.08 : 0.0), 0.0, 1.0);
    }
    if (kind == 21 || kind == 22) { // fluxo (21) / plasma (22): p[3] = (célula, X relativa, oitavas, semente), c[1].xy = deslocamento
        vec2 q = (p - u.c[1].xy) / max(u.p[3].x, 1e-3);
        q.x *= u.p[3].y;
        const int oc = int(u.p[3].z + 0.5);
        if (kind == 21) { // c[0] = (bolhas, suavidade, giro), c[1].zw = mudança acumulada
            q += u.c[1].zw;
            const vec2 w = vec2(tx_fbm(q, oc, 0.5, u.p[3].w * 19.0 + 2.0), tx_fbm(q + 5.2, oc, 0.5, u.p[3].w * 19.0 + 6.0));
            const float n = tx_fbm(q + wp_rot(w, u.c[0].z) * u.c[0].x * 2.5, oc + 1, 0.5, u.p[3].w * 19.0 + 9.0);
            return clamp(0.46 + WFX_K * n / (1.0 + u.c[0].y / 60.0), 0.0, 1.0); // medido: 50 % revela 0,61
        }
        // c[0] = (camadas, fase, degradê do plasma, ângulo)
        const float n = tx_fbm(q, oc, 0.5, u.p[3].w * 29.0) + u.c[0].z * dot((p - 0.5 * L) / L.x, vec2(cos(u.c[0].w), sin(u.c[0].w)));
        return fract(n * u.c[0].x * 0.5 + u.c[0].y);
    }
    if (kind == 19 || kind == 20) {
        // pontilhar (19): células de Voronoi com atraso sorteado; bolhas (20): frente deformada por ruído.
        // p[3] = (ângulo, célula px, largura da frente px, semente/bolha); c[0] = faixa da linha
        const float E2 = u.p[3].z, span2 = max(u.c[0].y - u.c[0].x, 1e-4);
        if (kind == 19) {
            const float c = max(u.p[3].y, 1e-3);
            const vec2 Q = (p - 0.5 * L) / c, ci = floor(Q);
            float best = 9.0;
            vec2 bc = ci;
            for (int yy = -1; yy <= 1; ++yy)
                for (int xx = -1; xx <= 1; ++xx) {
                    const vec2 cc = ci + vec2(xx, yy);
                    const vec2 pt = cc + vec2(wp_hash(cc + u.p[3].w * 31.0), wp_hash(cc + 7.1 + u.p[3].w * 57.0));
                    const float dd = length(Q - pt);
                    if (dd < best) { best = dd; bc = pt; }
                }
            const float g = wp_rot(bc * c, u.p[3].x).x - u.c[0].x;
            return (g + E2 * wp_hash(floor(bc * 7.0) + 11.3 + u.p[3].w)) / (span2 + E2);
        }
        const vec2 w = vec2(wp_gnoise(vec3(p / max(u.p[3].y, 1e-3), 3.3)), wp_gnoise(vec3(p / max(u.p[3].y, 1e-3), 9.1))) - 0.5;
        const float g = wp_rot(p + w * u.p[3].w * u.p[3].y * 2.0 - 0.5 * L, u.p[3].x).x - u.c[0].x;
        return (g + 0.5 * E2) / (span2 + E2);
    }
    // 13 pixelar, 14 difusa: frente na direção do ângulo com atraso aleatório (largura da frente em px)
    const float E = u.p[3].z, span = max(u.c[0].y - u.c[0].x, 1e-4);
    if (kind == 13) {
        const vec2 bs = vec2(u.p[3].y * relw, u.p[3].y);
        const vec2 cell = floor((p - 0.5 * L) / bs);
        const vec2 ctr = (cell + 0.5) * bs;
        const float g = wp_rot(ctr, u.p[3].x).x - u.c[0].x;
        return (g + E * wp_hash(cell + 13.7 * u.p[3].w)) / (span + E);
    }
    const vec2 j = (vec2(wp_hash(floor(p) + 3.1), wp_hash(floor(p) + 7.9)) - 0.5) * u.p[3].w;
    const float g = wp_rot(p + j - 0.5 * L, u.p[3].x).x - u.c[0].x;
    return (g + E * wp_hash(floor(p) + 11.3)) / (span + E);
}
float wp_m(int kind, vec2 p, vec2 L) {
    float m = wp_field(kind, p, L);
    if (u.p[1].w > 0.5) m = 1.0 - m;
    if (kind >= 8 && kind <= 12) m = 0.025 + 0.95 * m; // padrões: medido, começam e terminam 2,5 % antes
    const float ga = u.p[8].w;
    if (ga != 0.0) {
        const float G = clamp((dot(p - 0.5 * L, u.p[9].xy) - u.p[9].z) / max(u.p[9].w - u.p[9].z, 1e-4), 0.0, 1.0);
        m = (m + 2.0 * abs(ga) * (ga > 0.0 ? G : 1.0 - G)) / (1.0 + 2.0 * abs(ga));
    }
    return m;
}
/// Distância (px, positiva = primeiro plano fica) da borda do relógio no progresso t.
float wp_clock(vec2 p, float t) {
    const vec2 d = p - u.p[2].xy;
    float th = atan(d.x, -d.y);
    if (u.p[3].z > 0.5) th = -th;
    const float a0 = u.p[3].x, a1 = u.p[3].y, TAU = 6.2831853;
    const float s = a0 + (a1 - a0) * t, span = TAU * t;
    const float q = mod(th - s, TAU);
    const float ang = q < span ? -min(q, span - q) : min(q - span, TAU - q);
    return length(d) * sin(clamp(ang, -1.5707963, 1.5707963));
}
/// Pixelar e difusa: de onde vem a cor do primeiro plano. Pixelar mostra a cor do centro do bloco perto da frente;
/// difusa espalha os pixels tanto mais quanto mais avançada a transição (medido: a 50 % a imagem quase some).
vec2 wp_random_src(int kind, vec2 px, vec2 L, float m, float t) {
    if (kind == 13) {
        const vec2 bs = vec2(u.p[3].y * u.p[2].w, u.p[3].y);
        const vec2 c = (floor((px - 0.5 * L) / bs) + 0.5) * bs + 0.5 * L;
        return m < t + 0.12 ? c : px;
    }
    const vec2 j = vec2(wp_hash(floor(px) + 5.3), wp_hash(floor(px) + 9.1)) - 0.5;
    return px + j * u.p[3].w * 2.0 * t;
}

// --- Dissoluções entre duas camadas (modos 12 e 13, FxDissolve.cpp) -------------------
/// Borda por eixo (p[11]: 0 nenhuma, 1 repetir, 2 refletir); `outside` = fora sem borda.
vec2 ds_wrap(vec2 px, vec2 L, out bool outside) {
    outside = false;
    vec2 q = px;
    for (int k = 0; k < 2; ++k) {
        const float m = k == 0 ? u.p[11].x : u.p[11].y, size = L[k];
        if (m > 1.5) { const float r = mod(q[k], 2.0 * size); q[k] = r > size ? 2.0 * size - r : r; }
        else if (m > 0.5) q[k] = mod(q[k], size);
        else if (q[k] < 0.0 || q[k] > size) outside = true;
        if (m > 0.5) q[k] = clamp(q[k], 0.5, size - 0.5); // sem amostrar a borda transparente do sampler
    }
    return q;
}
/// Frente em cor codificada pré-multiplicada (já desfocada em u_tex2 quando p[0].z = 1).
vec4 ds_fg(vec2 px) {
    if (u.p[0].z > 0.5) return textureLod(u_tex2, ae_uv_of_px(px), 0.0);
    vec4 f = ae_decode(textureLod(u_tex0, ae_uv_of_px(px), 0.0));
    if (u.p[0].w < 0.5) f.a = 1.0;
    return vec4(f.rgb * f.a, f.a);
}
vec4 ds_bg(vec2 px) {
    if (u.p[10].x < 0.5) return vec4(0.0);
    const vec2 ls = ae_layer_size(), os = max(u.p[10].zw, vec2(1.0));
    const vec4 b = textureLod(u_tex1, (px - ls * 0.5 + os * 0.5) / os, 0.0);
    if (u.p[0].z > 0.5) return b;
    const vec4 d = ae_decode(b);
    return vec4(d.rgb * d.a, d.a);
}
vec4 ds_fg_at(vec2 px, vec2 L) { bool o; const vec2 q = ds_wrap(px, L, o); return o ? vec4(0.0) : ds_fg(q); }
vec4 ds_bg_at(vec2 px, vec2 L) { bool o; const vec2 q = ds_wrap(px, L, o); return o ? vec4(0.0) : ds_bg(q); }
float ds_luma(vec4 c) { return fx_luma(c.a > 1e-5 ? c.rgb / c.a : vec3(0.0)); }
/// Padrão da luma (medido): diferença, (subtrair + 1)/2, 1 − luma(a·b), 1 − luma(tela), frente, 1 − fundo.
float ds_pattern(vec2 px) {
    const vec4 f = ds_fg(px), b = ds_bg(px);
    const vec3 fs = f.a > 1e-5 ? f.rgb / f.a : vec3(0.0), bs = b.a > 1e-5 ? b.rgb / b.a : vec3(0.0);
    const float fl = fx_luma(fs), bl = fx_luma(bs);
    const int use = int(u.p[2].y + 0.5);
    // Medido: multiplicar e tela usam a luma da cor combinada.
    const float p = use == 0 ? abs(fl - bl) : use == 1 ? 0.5 * (fl - bl + 1.0) : use == 2 ? 1.0 - fx_luma(fs * bs)
                  : use == 3 ? 1.0 - fx_luma(vec3(1.0) - (vec3(1.0) - fs) * (vec3(1.0) - bs)) : use == 4 ? fl : 1.0 - bl;
    return u.p[2].z > 0.5 ? 1.0 - p : p;
}
float ds_fbm(vec2 q, float oct, float seed) {
    float v = 0.0, a = 0.5, n = 0.0;
    for (int i = 0; i < 8; ++i) {
        if (float(i) >= oct) break;
        v += a * wp_noise(vec3(q, seed * 17.0 + float(i) * 3.1));
        n += a;
        q *= 2.0;
        a *= 0.5;
    }
    return v / max(n, 1e-4);
}
/// De onde vem a amostra de uma camada deformada com força k (otherIsBg: a outra camada, para distorcer).
vec2 ds_warp(int kind, vec2 px, float k, vec2 L, bool otherIsBg) {
    if (kind == 6) { // ondas (as da deformação medida: período L/(2 freq))
        const float w = dot(px - 0.5 * L, u.p[2].xy);
        return px + u.p[3].z * k * sin(6.2831853 * w / u.p[2].z + u.p[2].w) * u.p[3].xy;
    }
    if (kind == 7) { // vórtice: giro = −força 1,009 (L/2)/maxsuave(r, 1,124 raio interno) graus
        const vec2 C = u.p[2].xy, d = px - C;
        const float soft = pow(pow(length(d), 4.5) + pow(1.124 * u.p[2].w, 4.5), 1.0 / 4.5);
        const float a = -u.p[2].z * k * 1.009 * 0.5 * L.x / soft * 0.017453293 + u.p[3].x * k;
        return C + wp_rot(d, -a);
    }
    if (kind == 10) { // poça: ondas circulares numa elipse, entre os raios interno e externo
        vec2 d = wp_rot(px - u.p[2].xy, u.p[3].x);
        d.y /= u.p[2].w;
        const float r = length(d);
        const float env = smoothstep(u.p[4].x, u.p[4].x + u.p[4].y, r) * (1.0 - smoothstep(u.p[4].z - u.p[4].w, u.p[4].z, r));
        // Medido: a fase anda com a curva da transição (velocidade da fase × curva).
        vec2 dd = r > 1e-3 ? d / r * (u.p[3].z * k * env * sin(6.2831853 * r / u.p[2].z + u.p[3].y - u.p[5].x * u.p[1].z)) : vec2(0.0);
        dd.y *= u.p[2].w;
        return px + wp_rot(dd, -u.p[3].x);
    }
    if (kind == 8) { // bolhas: gradiente de um ruído (padrão do Aurea)
        const vec2 cs = vec2(u.p[2].x, u.p[2].x / u.p[2].y);
        const vec2 q = px / cs;
        const float gx = ds_fbm(q + vec2(0.05, 0.0), u.p[2].z, u.p[2].w) - ds_fbm(q - vec2(0.05, 0.0), u.p[2].z, u.p[2].w);
        const float gy = ds_fbm(q + vec2(0.0, 0.05), u.p[2].z, u.p[2].w) - ds_fbm(q - vec2(0.0, 0.05), u.p[2].z, u.p[2].w);
        return px + u.p[3].z * k * vec2(gx, gy) / 0.1;
    }
    // 9 distorcer: gradiente da luma da OUTRA camada, médio num anel do tamanho da suavidade, girado
    const float h = u.p[2].x;
    vec2 g = vec2(0.0);
    for (int i = 0; i < 8; ++i) {
        const vec2 dir = vec2(cos(float(i) * 0.785398), sin(float(i) * 0.785398));
        for (int j = 1; j <= 2; ++j) {
            const vec2 q = px + dir * h * float(j);
            g += dir * (otherIsBg ? ds_luma(ds_bg(q)) : ds_luma(ds_fg(q)));
        }
    }
    return px + u.p[3].z * k * wp_rot(g / 8.0, -u.p[2].y);
}


// --- Composição (modo 18, FxComposite.cpp) ----------------------------------------------
vec3 cp_tone(vec3 c, vec4 t) {
    c = c * t.x + t.y * (vec3(1.0) - c);
    return vec3(fx_luma(c)) + t.z * (c - vec3(fx_luma(c)));
}
vec3 cp_hue(vec3 c, float a) {
    if (abs(a) < 1e-6) return c;
    vec3 h = sty_hsv(clamp(c, 0.0, 1.0));
    h.x = fract(h.x + a / 6.2831853);
    return sty_rgb(h);
}
float cp_lum(vec3 c) { return dot(c, vec3(0.3125, 0.5, 0.1875)); }
vec3 cp_setlum(vec3 c, float l) {
    c += l - cp_lum(c);
    const float L2 = cp_lum(c), n = min(min(c.r, c.g), c.b), x = max(max(c.r, c.g), c.b);
    if (n < 0.0) c = L2 + (c - L2) * L2 / max(L2 - n, 1e-6);
    if (x > 1.0) c = L2 + (c - L2) * (1.0 - L2) / max(x - L2, 1e-6);
    return c;
}
float cp_sat(vec3 c) { return max(max(c.r, c.g), c.b) - min(min(c.r, c.g), c.b); }
vec3 cp_setsat(vec3 c, float s) {
    const float mx = max(max(c.r, c.g), c.b), mn = min(min(c.r, c.g), c.b);
    return mx - mn > 1e-6 ? (c - mn) * s / (mx - mn) : vec3(0.0);
}
/// Modos de mesclagem do Layer (a = frente, b = fundo), medidos (divisões presas em 1/255).
vec3 cp_blend(int m, vec3 a, vec3 b) {
    const vec3 one = vec3(1.0);
    if (m == 2) return a * b;
    if (m == 3) return one - (one - a) * (one - b);
    if (m == 4) return mix(2.0 * a * b, one - 2.0 * (one - a) * (one - b), step(0.5, b));
    if (m == 5) {
        const vec3 d = mix(((16.0 * b - 12.0) * b + 4.0) * b, sqrt(b), step(0.25, b));
        return mix(b - (one - 2.0 * a) * b * (one - b), b + (2.0 * a - one) * (d - b), step(0.5, a));
    }
    if (m == 6) return mix(2.0 * a * b, one - 2.0 * (one - a) * (one - b), step(0.5, a));
    if (m == 7) return min(one, b / max(one - a, vec3(1.0 / 255.0)));
    if (m == 8) return mix(one - min(one, (one - b) / max(a, vec3(1e-6))), one, step(1.0, b));
    if (m == 9) return min(a, b);
    if (m == 10) return max(a, b);
    if (m == 11 || m == 19) return a + b;
    if (m == 12) return b - a;
    if (m == 13) return abs(a - b);
    if (m == 14) return a + b - 2.0 * a * b;
    if (m == 15) return cp_setlum(cp_setsat(a, cp_sat(b)), cp_lum(b));
    if (m == 16) return cp_setlum(cp_setsat(b, cp_sat(a)), cp_lum(b));
    if (m == 17) return cp_setlum(a, cp_lum(b));
    if (m == 18) return cp_setlum(b, cp_lum(a));
    if (m == 20) return a + b - one;
    if (m == 21) return b + 2.0 * a - one;
    if (m == 22) return mix(one - min(one, (one - b) / max(2.0 * a, vec3(1e-6))), min(one, b / max(2.0 * (one - a), vec3(1e-6))), step(0.5, a));
    if (m == 23) return mix(min(b, 2.0 * a), max(b, 2.0 * a - one), step(0.5, a));
    return a;
}
/// As 17 operações do MathOps (cor codificada, A e B), medidas.
vec3 cp_math(int op, vec3 a, vec3 b) {
    const ivec3 ia = ivec3(round(clamp(a, 0.0, 1.0) * 255.0)), ib = ivec3(round(clamp(b, 0.0, 1.0) * 255.0));
    if (op == 0) return a + b;
    if (op == 1) return a - b;
    if (op == 2) return a * b;
    if (op == 3) return a / max(b, vec3(1.0 / 255.0));
    if (op == 4) return vec3(1.0) - (vec3(1.0) - a) * (vec3(1.0) - b);
    if (op == 5) return 0.5 * (a + b);
    if (op == 6) return mix(2.0 * a * b, vec3(1.0) - 2.0 * (vec3(1.0) - a) * (vec3(1.0) - b), step(0.5, b));
    if (op == 7) return min(a, b);
    if (op == 8) return max(a, b);
    if (op == 9) return abs(a - b);
    if (op == 10) return vec3(1.0) - abs(vec3(1.0) - (a + b));
    if (op == 11) return vec3(ia ^ ib) / 255.0;
    if (op == 12) return vec3(ia & ib) / 255.0;
    if (op == 13) return vec3(ia | ib) / 255.0;
    if (op == 14) return mod(a, max(b, vec3(1.0 / 255.0)));
    if (op == 15) return a; // arredondar: aproximado (medido igual à frente nos tons puros)
    return min(a, b); // 16 rebater: aproximado
}

vec4 wp_background(vec2 px) {
    if (u.p[10].x < 0.5) return vec4(0.0);
    const vec2 ls = ae_layer_size(), os = max(u.p[10].zw, vec2(1.0));
    const vec4 b = ae_decode(texture(u_tex1, (px - ls * 0.5 + os * 0.5) / os));
    return vec4(b.rgb * b.a, b.a);
}

#if STY_MODE == 31
// --- Preparo (FxTexture.cpp, passe "texture-preparo") -------------------------------
/// Posição em px em meia precisão sem perder a fração: parte em múltiplos de 4 + resto.
vec4 tx_pack(vec2 p) { const vec2 h = floor(p * 0.25); return vec4(h, p - 4.0 * h); }
vec2 tx_unpack(vec4 t) { return t.xy * 4.0 + t.zw; }
// Os ramos dos outros tipos continuam no arquivo (e saem na otimização): aqui só para eles compilarem.
#if STY_KIND != 40
float tx_edge_map(vec2 p) { return 0.0; }
#endif
#if STY_KIND != 43
vec4 tx_lit(vec2 p) { return vec4(0.0); }
#endif
#if STY_KIND != 50
int zp_count(float tot) { return 24; }
#endif
#if STY_KIND == 40
// A luminância pronta, em luz linear: a mistura entre texels é a da imagem, e a codificação vem depois dela.
// A borda é medida em cada ponto do raio, no passo pedido (meio px pega riscos de um pixel).
vec4 tx_prepare() {
    const float l = clamp(ae_luma(tx_src(ae_px()).rgb), 0.0, 1.0);
    return vec4(l <= 0.04045 ? l / 12.92 : pow((l + 0.055) / 1.055, 2.4));
}
vec4 tx_enc(vec4 l) { return mix(1.055 * pow(max(l, vec4(1e-7)), vec4(1.0 / 2.4)) - 0.055, l * 12.92, step(l, vec4(0.0031308))); }
float tx_edge_map(vec2 p) {
    const vec2 at = ae_uv_of_px(p), r = ae_uv_of_px(p + vec2(max(0.25 * tp(19), 0.5))) - at;
    // x = a (cima esq.), y = b (cima dir.), z = c (baixo esq.), w = d (baixo dir.); lados = cima, baixo, esq., dir.
    const vec4 k = tx_enc(vec4(textureLod(u_tex3, at - r, 0.0).r, textureLod(u_tex3, at + vec2(r.x, -r.y), 0.0).r,
                               textureLod(u_tex3, at + vec2(-r.x, r.y), 0.0).r, textureLod(u_tex3, at + r, 0.0).r));
    const vec4 s = tx_enc(vec4(textureLod(u_tex3, at - vec2(0.0, r.y), 0.0).r, textureLod(u_tex3, at + vec2(0.0, r.y), 0.0).r,
                               textureLod(u_tex3, at - vec2(r.x, 0.0), 0.0).r, textureLod(u_tex3, at + vec2(r.x, 0.0), 0.0).r));
    const float edge = length(vec2(k.y + k.w - k.x - k.z + 2.0 * (s.w - s.z), k.z + k.w - k.x - k.y + 2.0 * (s.y - s.x))) * 0.25;
    return clamp(edge * 1.5 * tp(20), 0.0, 1.0);
}
#elif STY_KIND == 43
vec4 tx_lit(vec2 p) {
    const vec4 s4 = tx_src(p);
    vec3 cc = pow(max(s4.rgb, vec3(0.0)), vec3(max(tp(12), 0.1)));
    cc += tp(13) * max(cc - tp(14), vec3(0.0));
    return vec4(cc * s4.a, s4.a);
}
// p[0].y = −d: cada texel do mapa é a média de d × d texels da entrada.
vec4 tx_prepare() {
    const float d = -u.p[0].y;
    if (d < 1.5) return tx_lit(ae_px());
    const float o = 0.25 * d * ae_texel_px();
    const vec2 at = ae_px();
    return 0.25 * (tx_lit(at + vec2(-o, -o)) + tx_lit(at + vec2(o, -o)) + tx_lit(at + vec2(-o, o)) + tx_lit(at + vec2(o, o)));
}
#elif STY_KIND == 46
// 256 × 2: linha 0 = centro na tela, linha 1 = (cor × brilho, raio).
vec4 tx_prepare() {
    const ivec2 cell = ivec2(floor(v_uv * vec2(256.0, 2.0)));
    const vec2 L = ae_layer_size();
    const float T = u.p[0].z;
    const float f0 = 0.5 * L.x / tan(0.5 * radians(max(tp(12), 1.0)));
    const float near = max(tp(10), 0.1), depth = max(tp(11), 1.0);
    const float fk = float(cell.x) + tp(14) * 101.0;
    const vec3 p0 = vec3(wp_hash(vec2(fk, 1.1)) - 0.5, wp_hash(vec2(fk, 2.3)) - 0.5, wp_hash(vec2(fk, 3.7)));
    const float zz = near + p0.z * depth;
    vec2 xy = p0.xy * L / f0 * zz * 1.2;
    const float da = tp(18) + radians(tp(19) * (wp_hash(vec2(fk, 4.4)) - 0.5) * 2.0);
    const float sp = tp(16) + tp(17) * (wp_hash(vec2(fk, 5.5)) - 0.5) * 2.0;
    xy += vec2(cos(da), sin(da)) * sp * T * tp(15) * 0.5 * zz / f0;
    const float tt = T * tp(23) + fk * 0.37;
    xy += vec2(tp(24) + tp(25) * (wp_hash(vec2(fk, 6.6)) - 0.5), tp(26) + tp(27) * (wp_hash(vec2(fk, 7.7)) - 0.5))
        * (vec2(wp_gnoise(vec3(tt, fk, 1.0)), wp_gnoise(vec3(fk, tt, 2.0))) - 0.5) * 2.0 * zz / f0;
    const vec2 sc = 0.5 * L + xy * f0 / zz;
    if (cell.y == 0) return tx_pack(mod(sc + 0.25 * L, 1.5 * L) - 0.25 * L);
    const float fadeN = clamp((zz - near) / max(tp(13), 1e-3), 0.0, 1.0);
    const float br = tp(2) * (1.0 - tp(8) * wp_hash(vec2(fk, 8.8))) * fadeN * (1.0 + tp(31) * (wp_gnoise(vec3(T * tp(32) * 0.1, fk, 3.0)) - 0.5));
    const vec3 hc = tc(3) * mix(vec3(1.0), 0.5 + vec3(wp_hash(vec2(fk, 9.1)), wp_hash(vec2(fk, 9.2)), wp_hash(vec2(fk, 9.3))), tp(6));
    return vec4(hc * br, max(tp(1) * near / zz * 0.06, 0.5));
}
#elif STY_KIND == 51
// 200 × 2: linha 0 = centro, linha 1 = (cor × brilho, raio).
vec4 tx_prepare() {
    const ivec2 cell = ivec2(floor(v_uv * vec2(200.0, 2.0)));
    const vec2 L = ae_layer_size();
    const float T = u.p[0].z, sd = tp(35) * 97.0 + float(cell.x) * 1.618;
    float R = tp(7) * (1.0 + tp(9) * (wp_hash(vec2(sd, 7.3)) - 0.5) * 2.0);
    R *= 1.0 + tp(15) * (wp_gnoise(vec3(T * tp(14), 8.3, sd)) - 0.5) * 2.0;
    R = max(R, 0.5);
    if (cell.y == 0) {
        const vec2 shift = (vec2(tp(19), tp(20)) + vec2(tp(17), tp(18)) * T) * L;
        vec2 c = vec2(wp_hash(vec2(sd, 3.1)), wp_hash(vec2(sd, 5.7))) * L;
        const float dt = T * tp(12), dsm = mix(1.0, 0.5, tp(16));
        c += tp(13) * R * (vec2(wp_gnoise(vec3(dt * dsm, 0.37, sd)), wp_gnoise(vec3(dt * dsm, 4.1, sd))) - 0.5) * 2.0;
        return tx_pack(mod(c + shift, L));
    }
    float b = tp(0) * 0.15 * max(1.0 + tp(6) * (wp_hash(vec2(sd, 9.1)) - 0.5), 0.0); // a média não muda com Vary Brightness (medido)
    const float fl = mix(sin(6.2831853 * (T * tp(33) + wp_hash(vec2(sd, 11.0)))), (wp_gnoise(vec3(T * tp(33) * 2.0, 6.1, sd)) - 0.5) * 2.0, tp(34));
    b *= max(1.0 + tp(32) * fl, 0.0);
    vec3 cc = tc(1);
    if (tp(4) > 0.0 || tp(5) > 0.0) {
        vec3 h = sty_hsv(cc);
        h.x = fract(h.x + tp(4) * (wp_hash(vec2(sd, 13.0)) - 0.5));
        h.y *= 1.0 - tp(5) * wp_hash(vec2(sd, 15.0));
        cc = sty_rgb(h);
    }
    return vec4(cc * b, R);
}
#elif STY_KIND == 49
// Uma linha por raio: 0..96 pontos do caminho, 97 = (meia largura, ponta), 98..233 galhos (17 pontos cada),
// 234..245 círculos que envolvem 8 trechos do caminho, 246..253 os dos galhos.
struct ZapPath { vec2 Q[6]; int np; float tot, sd, wig, s0, s1; };
ZapPath zp_setup(int b) {
    ZapPath z;
    vec2 P[6];
    int np = 0;
    for (int k = 0; k < 6; ++k) P[k] = vec2(0.0);
    P[np++] = tpt(1);
    for (int k = 0; k < 4; ++k) if (tp(3 + 3 * k) > 0.5) P[np++] = tpt(4 + 3 * k);
    P[np++] = tpt(15);
    float tot = 0.0;
    for (int k = 1; k < 6; ++k) if (k < np) tot += length(P[k] - P[k - 1]);
    const float T = u.p[0].z, Tz = tp(23) > 0.5 ? floor(T * 30.0 / tp(23)) * tp(23) / 30.0 : T;
    z.np = np; z.tot = max(tot, 1.0); z.wig = tp(21) + Tz * tp(22);
    z.sd = tp(24) * 31.0 + float(b) * 7.13;
    z.s0 = tp(43); z.s1 = min(tp(43) + tp(44), 1.0);
    P[np - 1] += tp(17) * (vec2(wp_hash(vec2(z.sd, 1.0)), wp_hash(vec2(z.sd, 2.0))) - 0.5) * 2.0;
    z.Q = P;
    return z;
}
vec2 zp_trunk(ZapPath z, int j) { vec2 tg; return zp_path(z.Q, z.np, mix(z.s0, z.s1, float(j) / 96.0), z.tot, z.sd, z.wig, tg); }
vec2 zp_branch(ZapPath z, int g, int q) {
    vec2 tg;
    const float so = mix(z.s0, z.s1, 0.08 + 0.84 * wp_hash(vec2(z.sd + 11.0, float(g))));
    const vec2 o = zp_path(z.Q, z.np, so, z.tot, z.sd, z.wig, tg);
    if (q == 0) return o;
    const float sgn = wp_hash(vec2(z.sd, float(g) + 20.0)) > 0.5 ? 1.0 : -1.0;
    const vec2 bd = wp_rot(tg, radians(tp(28)) * sgn * (0.6 + 0.4 * wp_hash(vec2(z.sd, float(g) + 40.0))));
    const float hb = wp_hash(vec2(z.sd, float(g) + 30.0));
    const float bl = tp(29) * z.tot * 0.45 * (0.25 + 0.75 * hb * hb), u2 = float(q) / 16.0;
    const float wr = tp(25) * 0.06 * z.tot * (wp_gnoise(vec3(u2 * 6.0, z.wig * 1.7, z.sd + float(g) * 3.1)) - 0.5) * u2
                   + tp(26) * 0.25 * bl * (wp_gnoise(vec3(u2 * 1.5, z.wig * 0.4, z.sd + float(g) * 5.3)) - 0.5);
    return o + bd * bl * u2 + vec2(-bd.y, bd.x) * wr;
}
vec4 tx_prepare() {
    const ivec2 cell = ivec2(floor(v_uv * vec2(254.0, 8.0)));
    const ZapPath z = zp_setup(cell.y);
    const int c = cell.x;
    if (c <= 96) return tx_pack(zp_trunk(z, c));
    if (c == 97) {
        const float hw = 0.42 * tp(18) * (1.0 - tp(19) * wp_hash(vec2(z.sd, 3.0)));
        // ponta: afina em linha reta nos últimos End Pointiness·comprimento
        const float tipk = float(max(z.np - 1, 1)) * length(z.Q[z.np - 1] - z.Q[max(z.np - 2, 0)]) / max(1.25 * tp(20) * z.tot, 1e-3);
        return vec4(hw, min(tipk, 60000.0), 0.0, 1.0);
    }
    if (c < 234) return tx_pack(zp_branch(z, (c - 98) / 17, (c - 98) % 17));
    vec2 lo = vec2(1e9), hi = vec2(-1e9);
    const int n = c < 246 ? 8 : 16;
    for (int k = 0; k <= 16; ++k) {
        if (k > n) break;
        const vec2 p = c < 246 ? zp_trunk(z, (c - 234) * 8 + k) : zp_branch(z, c - 246, k);
        lo = min(lo, p); hi = max(hi, p);
    }
    const vec2 h = tx_pack(0.5 * (lo + hi)).xy;
    return vec4(h, 0.5 * length(hi - lo) + 6.5, 1.0); // centro em múltiplos de 4 px, folga no raio
}
#elif STY_KIND == 50
// Uma linha por raio: 0 = fim, 1..64 = 16 galhos de 4 (origem; direção e comprimento; 6 desvios),
// 65.. = desvio do caminho a cada ~2 px, três por texel.
const int kZapCols = 748;
int zp_count(float tot) { return int(clamp(ceil(tot * 0.5), 24.0, 2046.0)); }
vec4 tx_prepare() {
    const ivec2 cell = ivec2(floor(v_uv * vec2(float(kZapCols), 64.0)));
    const vec2 L = ae_layer_size(), S = tpt(1);
    const float T = u.p[0].z, env = max(u.c[2].w, 0.0);
    const float tri = 2.0 * asin(clamp(env, 0.0, 1.0)) / 3.14159265;
    const float cpx = 0.3 * L.x, wpx = 0.07 * L.x, sEnd = tp(22) + tp(23) * tri, blm = 0.15 * L.x * tri;
    const int b = cell.y;
    const float sd = tp(24) * 31.0 + float(b) * 7.13;
    // fins em volta do End XY: ângulos espalhados pelo ângulo de ouro (com sorteio) e distância sorteada até Vary Endpoint
    const float th = float(b) * 2.3999632 + tp(24) * 6.2831853 + 0.9 * wp_hash(vec2(sd, 1.0));
    const vec2 Eb = tpt(3) + tp(5) * (0.15 + 0.85 * wp_hash(vec2(sd, 2.0))) * vec2(cos(th), sin(th));
    if (cell.x == 0) return tx_pack(Eb);
    const float tot = max(length(Eb - S), 1.0), cyc = tot * 14.2 / L.x;
    const vec2 dir = (Eb - S) / tot, nrm = vec2(-dir.y, dir.x);
    if (cell.x <= 64) {
        const int g = (cell.x - 1) >> 2, part = (cell.x - 1) & 3;
        if (part == 0) {
            const float so = mix(tp(22), sEnd, 0.05 + 0.9 * wp_hash(vec2(sd + 11.0, float(g))));
            return tx_pack(S + dir * so * tot + nrm * zp_off(so, tot, sd, T, cpx, wpx, cyc));
        }
        if (part == 1) {
            const float sgn = wp_hash(vec2(sd, float(g) + 20.0)) > 0.5 ? 1.0 : -1.0;
            return vec4(wp_rot(dir, sgn * (0.5 + 0.6 * wp_hash(vec2(sd, float(g) + 40.0)))), blm * (0.3 + 0.7 * wp_hash(vec2(sd, float(g) + 30.0))), 1.0);
        }
        vec4 w = vec4(0.0);
        for (int k = 0; k < 3; ++k) w[k] = wpx * 0.6 * (wp_gnoise(vec3(float((part - 2) * 3 + k + 1) / 6.0 * 3.0, T, sd + float(g) * 3.1)) - 0.5);
        return w;
    }
    const int n = zp_count(tot), i = (cell.x - 65) * 3;
    vec3 o = vec3(0.0);
    for (int k = 0; k < 3; ++k) o[k] = zp_off(float(min(i + k, n)) / float(n), tot, sd, T, cpx, wpx, cyc);
    const float h = floor(o.x * 0.25);
    return vec4(h, o.x - 4.0 * h, o.y - o.x, o.z - o.x);
}
#endif
#endif

void main() {
    const int mode = STY_MODE;
#if STY_MODE == 19
    { // Tempo (FxTime.cpp): Flicker = ganho por canal deste quadro em p[1].xyz (cor codificada reta)
        vec4 f = ae_decode(textureLod(u_tex0, ae_in_uv(), 0.0));
        o_color = fx_out(vec4(clamp(f.rgb * u.p[1].xyz, 0.0, 1.0) * f.a, f.a));
        return;
    }
#endif
#if STY_MODE == 20
    { // Tempo 2 (FxTime.cpp): média da cor reta num retângulo ou sob um fosco → alvo 1×1 (rgb, luma)
        // p[0].y = fonte (0 a entrada, 1 a camada de referência em u_tex1); p[1] = retângulo em px da camada;
        // p[2] = (fosco ligado, usar alfa, inverter); fosco em u_tex2; p[10].zw / p[11].zw = tamanhos das outras camadas.
        const vec2 L = ae_layer_size();
        const bool other = u.p[0].y > 0.5, matte = u.p[2].x > 0.5;
        const vec2 lo = matte ? vec2(0.0) : min(u.p[1].xy, u.p[1].zw), hi = matte ? L : max(u.p[1].xy, u.p[1].zw);
        vec3 sum = vec3(0.0);
        float wsum = 0.0;
        const int N = 48;
        for (int j = 0; j < N; ++j)
            for (int i = 0; i < N; ++i) {
                const vec2 px = mix(lo, hi, (vec2(i, j) + 0.5) / float(N));
                vec4 c;
                if (other) { const vec2 os = max(u.p[10].zw, vec2(1.0)); c = ae_decode(textureLod(u_tex1, (px - L * 0.5 + os * 0.5) / os, 0.0)); }
                else c = ae_decode(textureLod(u_tex0, ae_uv_of_px(px), 0.0));
                float w = 1.0;
                if (matte) {
                    const vec2 ms = max(u.p[11].zw, vec2(1.0));
                    const vec4 m = ae_decode(textureLod(u_tex2, (px - L * 0.5 + ms * 0.5) / ms, 0.0));
                    w = u.p[2].y > 0.5 ? m.a : fx_luma(m.rgb) * m.a;
                    if (u.p[2].z > 0.5) w = 1.0 - w;
                }
                sum += c.rgb * w;
                wsum += w;
            }
        const vec3 mean = sum / max(wsum, 1e-6);
        o_color = vec4(mean, fx_luma(mean));
        return;
    }
#endif
#if STY_MODE == 23
    { // Iluminação (FxLight.cpp): limiar do brilho → cor CRUA codificada pré-multiplicada (para desfocar)
        // p[1] = (limiar, do alfa); p[2].rgb = cor somada ao limiar. Medido: o excesso somado, redistribuído pela cor.
        vec4 f = ae_decode(textureLod(u_tex0, ae_in_uv(), 0.0));
        if (u.p[0].w < 0.5) f.a = 1.0;
        const float t = u.p[1].x;
        const vec3 ex = max(f.rgb - (vec3(t) + u.p[2].rgb), 0.0);
        const float sum = f.r + f.g + f.b;
        vec3 th = sum > 1e-5 ? f.rgb * (ex.r + ex.g + ex.b) / ((1.0 - t) * sum) : vec3(0.0);
        if (u.p[1].z > 0.5) th = max(vec3(t) - f.rgb, 0.0) / max(t, 1e-4); // GlowDarks: o quanto falta para o limiar, canal a canal
        th = mix(th, vec3(max(f.a - t, 0.0) / (1.0 - t)), u.p[1].y);
        o_color = vec4(th * f.a, f.a);
        return;
    }
#endif
#if STY_MODE == 24
    { // Iluminação: juntar o brilho (u_tex1..3 = desfoques R, G, B crus, uv·p[5].xy + p[5].zw) com a fonte
        // p[0].y = 1 mostrar o limiar; p[1] = (cor × brilho, juntar 0..4); p[2] = (afetar alfa, sob a fonte, opacidade da fonte, -)
        vec4 f = ae_decode(textureLod(u_tex0, ae_in_uv(), 0.0));
        if (u.p[0].w < 0.5) f.a = 1.0;
        const vec2 uv = ae_in_uv() * u.p[5].xy + u.p[5].zw;
        vec3 g = vec3(textureLod(u_tex1, uv, 0.0).r, textureLod(u_tex2, uv, 0.0).g, textureLod(u_tex3, uv, 0.0).b);
        if (u.p[0].y > 0.5) { o_color = fx_out(vec4(clamp(g, 0.0, 1.0), 1.0)); return; }
        if (u.p[0].z > 0.5) { // GlowDarks: a escuridão desfocada apaga a fonte (medido: v·(1 − 2·escuridão·d))
            const float sa0 = f.a * u.p[2].z;
            const vec3 r0 = f.rgb * max(1.0 - 2.0 * u.p[1].x * g, vec3(0.0));
            o_color = fx_out(vec4(clamp(r0, 0.0, 1.0) * sa0, sa0));
            return;
        }
        g *= u.p[1].rgb;
        if (u.p[3].x > 0.0) { // GlowNoise: o brilho já desfocado modulado por ruído (célula = largura ÷ frequência)
            const vec2 q = (ae_px() + u.p[4].xy) / max(u.p[3].y, 0.5) * vec2(1.0, u.p[3].z);
            g *= max(0.0, 1.0 + 0.8 * u.p[3].x * (ds_fbm(q, u.p[3].w, u.p[4].z) - 0.5)); // medido: ±24 % com amplitude 1
        }
        const float sa = f.a * u.p[2].z;
        const vec3 s = f.rgb;
        const int cb = int(u.p[1].w + 0.5);
        vec3 r;
        if (cb == 0) r = s * g;
        else if (cb == 1) r = s + g;
        else if (cb == 3) r = abs(s - g);
        else if (cb == 4) r = cp_blend(4, clamp(g, 0.0, 1.0), s);
        else r = 1.0 - (1.0 - s) * (1.0 - clamp(g, 0.0, 1.0));
        // Onde a fonte é transparente o brilho aparece sozinho (somado ao nada).
        r = mix(g, r, sa);
        if (u.p[2].y > 0.0) r = mix(r, mix(r, s, sa), u.p[2].y);
        const float a = clamp(max(sa, max(max(g.r, g.g), g.b) * u.p[2].x), 0.0, 1.0);
        o_color = fx_out(vec4(clamp(r, 0.0, 1.0) * a, a));
        return;
    }
#endif
#if STY_MODE == 31
#if STY_KIND == 40 || STY_KIND == 43 || STY_KIND == 46 || STY_KIND == 49 || STY_KIND == 50 || STY_KIND == 51
    // Passe de preparo (p[0].y = −1, FxTexture.cpp): o que não depende do pixel final é calculado uma vez
    // (mapa de bordas, mistura já decodificada, posição das partículas, caminho dos raios) e só lido depois.
    if (u.p[0].y < -0.5) { o_color = tx_prepare(); return; }
#endif
    { // Renderizar 4 (FxTexture.cpp): texturas — o tipo é STY_KIND; parâmetros em ordem a partir de p[1] (índices em tex_spec.py)
        vec4 f = ae_decode(textureLod(u_tex0, ae_in_uv(), 0.0));
        if (u.p[0].w < 0.5) f.a = 1.0;
        if (u.c[2].w >= 0.0) f = tx_src(ae_px()); // dissolução: a frente misturada ao fundo
        const int kind = STY_KIND;
        const float T = u.p[0].z;
        const vec2 L = ae_layer_size(), px = ae_px();
        vec3 col = vec3(0.0);
        float beam = 0.0;
        if (kind == 0) { // Cells: bordas claras entre células de Voronoi, centro escuro
            const float cell = L.x / max(tp(0) * 0.95, 0.01);
            vec2 q = (px - tpt(5)) / cell;
            q.x *= tp(1);
            const float th = tp(3) + tp(4) * 0.0174533 * T;
            const vec2 ip = floor(q);
            float d1 = 9.0, d2 = 9.0;
            // Sem desenrolar: desenrolado, o driver reassocia c + semente e o hash (sensível ao último bit) sorteia outras células.
            [[dont_unroll]] for (int j = -2; j <= 2; ++j) [[dont_unroll]] for (int i = -2; i <= 2; ++i) {
                const vec2 c = ip + vec2(float(i), float(j));
                const float h1 = wp_hash(c + 13.7 * tp(2)), h2 = wp_hash(c.yx + 7.1 + 5.3 * tp(2));
                const vec2 o = c + 0.5 + 0.42 * h2 * vec2(cos(th + 6.2831853 * h1), sin(th + 6.2831853 * h1));
                const float d = length(q - o);
                if (d < d1) { d2 = d1; d1 = d; } else if (d < d2) d2 = d;
            }
            float v = 1.0 - pow(clamp((d2 - d1) * 1.15, 0.0, 1.0), 1.4);
            if (tp(15) > 0.5) v = 1.0 - v;
            col = tx_two(v, tp(7), tc(8), tc(11), tp(14));
        } else if (kind == 1) { // Spots: manchas suaves espalhadas, contorno torcido por um ruído
            const float cell = L.x / max(tp(0) * 1.5, 0.01);
            const vec2 wq = (px + vec2(tp(7), tp(8)) + vec2(tp(9), tp(10)) * T) / (L.x / max(tp(4) * 2.0, 0.01));
            vec2 q = (px - tpt(5)) / cell;
            const vec2 sq = q * 0.9 * max(tp(4), 0.05) + wq;
            q += tp(3) * 2.4 * vec2(wp_gnoise(vec3(sq, 3.0)) - 0.5, wp_gnoise(vec3(sq, 9.0)) - 0.5);
            const vec2 ip = floor(q);
            float v = 0.0;
            for (int j = -1; j <= 1; ++j) for (int i = -1; i <= 1; ++i) {
                const vec2 c = ip + vec2(float(i), float(j));
                const float h1 = wp_hash(c + 11.0 * tp(2)), h2 = wp_hash(c.yx + 3.0 + 7.0 * tp(2)), h3 = wp_hash(c + 29.0 + tp(2));
                const vec2 o = c + vec2(h1, h2);
                const float r = 0.32 * tp(1) * (0.6 + 0.8 * h3);
                v = max(v, 1.0 - smoothstep(0.3 * r, r, length(q - o)));
            }
            if (tp(19) > 0.5) v = 1.0 - v;
            col = tx_two(v, tp(11), tc(12), tc(15), tp(18));
        } else if (kind == 2) { // Ridges: fractal de cristas (1 − |ruído|), dobrado no limiar de inversão
            const float cell = L.x / max(tp(0) * 3.0, 0.01);
            vec2 q = (px + vec2(tp(9), tp(10)) + vec2(tp(11), tp(12)) * T) / cell * vec2(tp(1), tp(2));
            float v = 0.0, a = 1.0, s = 1.0, na = 0.0;
            const int ro = int(clamp(tp(6), 1.0, 10.0) + 0.5);
            for (int o = 0; o < 10; ++o) {
                if (o >= ro) break;
                const float n = tx_fbm(q * s, int(tp(3) + 0.5), tp(4), tp(22) * 31.0 + float(o) * 7.0 + T * tp(5) * 0.1);
                const float r = 1.0 - abs(2.0 * n);
                v += a * r * r; na += a; a *= tp(8); s *= tp(7);
            }
            v /= max(na, 1e-4);
            if (v > tp(19)) v = 2.0 * tp(19) - v;
            v = clamp(v * 0.9, 0.0, 1.0);
            col = sty_tone(mix(tc(13), tc(16), v), tp(20), tp(21));
        } else if (kind == 3) { // Folded: ruído arrastado por uma dobra grande, vincos onde o mapa se dobra
            const float cell = L.x / max(tp(0), 0.01), fcell = L.x / max(tp(5), 0.01);
            const vec2 fq = (px + vec2(tp(9), tp(10)) + vec2(tp(11), tp(12)) * T) / fcell;
            const int fo = int(tp(6) + 0.5);
            const vec2 d = tp(4) * 2.0 * vec2(tx_fbm(fq, fo, 0.5, tp(3) * 13.0 + 1.0), tx_fbm(fq, fo, 0.5, tp(3) * 13.0 + 4.0));
            vec2 q = (px - tpt(7) + d) / cell;
            q.x *= tp(1);
            const float n = tx_fbm(q, int(tp(2) + 0.5), 0.5, tp(3) * 17.0) + 0.35 * dot(d, vec2(1.0)) / max(tp(4), 1.0);
            const float v = 0.62 - 0.4 * wp_tri(0.5 + n * (0.6 + tp(4) / 40.0));
            col = tx_two(v, tp(13), tc(14), tc(17), tp(20));
        } else if (kind == 4) { // Flux: ruído torcido por ele mesmo, fios claros sobre a cor 0
            const float cell = L.x / max(tp(0), 0.01);
            vec2 q = (px - tpt(4)) / cell;
            q.x *= tp(1);
            q += vec2(tp(10), tp(11)) * tp(9) * T;
            const int oc = int(tp(2) + 0.5);
            const vec2 w = vec2(tx_fbm(q, oc, 0.5, tp(3) * 19.0 + 2.0), tx_fbm(q + 5.2, oc, 0.5, tp(3) * 19.0 + 6.0));
            const vec2 ww = wp_rot(w, tp(8)) * tp(6) * 2.5;
            const float n = tx_fbm(q + ww, oc + 1, 0.5, tp(3) * 19.0 + 9.0);
            const float sm = 1.0 + tp(7) / 60.0;
            float v = clamp(0.5 + 3.2 * n / sm, 0.0, 1.0);
            v = pow(v, 1.6);
            col = tx_two(v, tp(12), tc(13), tc(16), tp(19));
        } else if (kind == 5) { // Loops: curvas de nível do ruído como linhas finas brilhantes
            const float cell = L.x / max(tp(0), 0.01);
            const vec2 q0 = (px - tpt(9)) / cell * vec2(tp(1), 1.0);
            const float ph0 = tp(3) + tp(4) * T;
            const float n = tx_fbm(q0, 2, 0.5, tp(5) * 23.0), nx = tx_fbm(q0 + vec2(1.0 / cell, 0.0), 2, 0.5, tp(5) * 23.0),
                        ny = tx_fbm(q0 + vec2(0.0, 1.0 / cell), 2, 0.5, tp(5) * 23.0);
            const float g = max(length(vec2(nx - n, ny - n)), 1e-5);
            const int cl = int(tp(39) + 0.5);
            vec3 acc = vec3(0.0); // Juntar os laços como no AE: Somar, Tela, Diferença, Compor
            for (int k = 0; k < 3; ++k) {
                const float lf = tp(2) * tp(20 + k);
                if (lf <= 0.0) continue;
                const float ph = n * lf * 1.8 + ph0;
                const float dpx = abs(fract(ph + 0.5) - 0.5) / (g * lf * 1.8);
                const float w = max(tp(6) + tp(23 + k), 0.0) * 10.0, s = tp(7) * 10.0 + 0.5;
                const float line = (1.0 - smoothstep(w * 0.5, w * 0.5 + 1.0, dpx)) * 0.75 + 0.3 * exp(-dpx / s);
                const vec3 c = line * tp(26 + k) * tc(29 + 3 * k);
                if (cl == 0) acc += c; else if (cl == 1) acc = 1.0 - (1.0 - acc) * (1.0 - clamp(c, 0.0, 1.0)); else if (cl == 2) acc = abs(acc - c); else acc = c + acc * (1.0 - clamp(fx_luma(c), 0.0, 1.0));
            }
            float v = clamp(fx_luma(acc), 0.0, 1.0);
            if (tp(38) > 0.5) { acc = 1.0 - acc; v = 1.0 - v; }
            col = tc(15) + tp(18) + (tc(12) * tp(11) - tc(15)) * acc;
            col = vec3(fx_luma(col)) + tp(19) * (col - vec3(fx_luma(col)));
        } else if (kind == 6) { // Plasma: linhas no limiar das camadas do ruído com brilho largo por canal
            const float cell = L.x / max(tp(0), 0.01);
            const vec2 q = (px - tpt(8)) / cell * vec2(tp(1), 1.0);
            const int oc = int(tp(2) + 0.5);
            const vec2 gr = vec2(tp(4), tp(5)) / cell;
            const float n = tx_fbm(q, oc, 0.5, tp(3) * 29.0) + dot(q, gr) * cell / L.x * 4.0;
            const float nx = tx_fbm(q + vec2(1.0 / cell, 0.0), oc, 0.5, tp(3) * 29.0) + dot(q + vec2(1.0 / cell, 0.0), gr) * cell / L.x * 4.0;
            const float ny = tx_fbm(q + vec2(0.0, 1.0 / cell), oc, 0.5, tp(3) * 29.0) + dot(q + vec2(0.0, 1.0 / cell), gr) * cell / L.x * 4.0;
            const float g = max(length(vec2(nx - n, ny - n)), 1e-5) * tp(6) * 2.0;
            const float ph = n * tp(6) * 2.0 + tp(10) + tp(11) * T;
            const float dpx = abs(fract(ph - tp(7) + 0.5) - 0.5) / g;
            const float core = exp(-dpx * dpx / 5.0);
            const vec3 gw = max(vec3(tp(21), tp(22), tp(23)), vec3(1e-3)) * 8.0 / max(tp(20) / 240.0, 1e-3);
            col = core * tp(12) * tc(13) + tp(16) * 0.1 * tc(17) * exp(-dpx * gw / 15.0) * vec3(1.0, 0.45, 0.3);
        } else if (kind == 7) { // Micro: ruído fino de muitas oitavas cortado no limiar
            const float cell = L.x / max(tp(0), 0.01);
            const vec2 q = (px + vec2(tp(6), tp(7)) + vec2(tp(8), tp(9)) * T) / cell * 3.0 * vec2(tp(1), 1.0) + 0.37;
            const float n = tx_fbm(q, int(tp(2) + 0.5), max(tp(4), 0.01) * 1.25, tp(3) * 37.0 + T * tp(5) * 0.1);
            const float mask = smoothstep(tp(10) * 0.3, tp(10) * 0.3 + 0.3, 0.5 + 2.0 * tx_fbm(q * 0.25, 3, 0.5, tp(3) * 37.0 + 5.0));
            const float fil = pow(clamp(1.0 - abs(n) * 3.5, 0.0, 1.0), 4.0);
            float v = 0.32 * fil * mask;
            col = tx_two(v, tp(11), tc(12), tc(15), tp(18));
        } else if (kind == 8) { // NoiseEmboss: relevo de ruído iluminado de um lado
            const float cell = L.x / max(tp(0), 0.01);
            const vec2 q = (px - tpt(7)) / cell * vec2(tp(1), 1.0);
            const int oc = int(tp(2) + 0.5);
            const float e = 1.5 / cell;
            const float h = tx_bump(q, oc, tp(3), tp(5), tp(6));
            const vec2 gd = vec2(tx_bump(q + vec2(e, 0.0), oc, tp(3), tp(5), tp(6)) - h, tx_bump(q + vec2(0.0, e), oc, tp(3), tp(5), tp(6)) - h) / 1.5;
            const vec3 nrm = normalize(vec3(-gd * tp(4) * 40.0, 1.0));
            const vec2 ld = normalize(tpt(9) - 0.5 * L + vec2(1e-4));
            const vec3 lv = normalize(vec3(ld.x, -ld.y, 1.0));
            const float dif = max(dot(nrm, vec3(lv.x, -lv.y, lv.z)), 0.0);
            const vec3 hv = normalize(vec3(lv.x, -lv.y, lv.z) + vec3(0.0, 0.0, 1.0));
            const float sp = pow(max(dot(nrm, hv), 0.0), 4.0 + 60.0 * tp(12)) * tp(11);
            col = tc(14) * tp(13) * (0.25 + 0.9 * dif * dif) + sp * tc(17);
        } else if (kind == 9) { // Weave: tramas esticadas na horizontal e na vertical, a mais clara por cima
            const float cell = L.x / max(tp(0) * 2.5, 0.01);
            const vec2 q = (px - tpt(9) + vec2(tp(11), tp(12)) * T) / cell;
            const float hn = tx_fbm(vec2((q.x + tp(3) * T / cell) * tp(1), q.y), int(tp(2) + 0.5), 0.5, tp(8) * 41.0);
            const float vn = tx_fbm(vec2(q.x, (q.y + tp(7) * T / cell) * tp(5)) * vec2(tp(4), 1.0), int(tp(6) + 0.5), 0.5, tp(8) * 41.0 + 11.0);
            const float k = 0.7 + 0.7 * tp(13);
            const float hv = clamp(0.5 + k * hn, 0.0, 1.0), vv = clamp(0.5 + k * vn, 0.0, 1.0);
            const float v = 0.15 + 0.85 * max(hv, vv);
            col = tx_two(v, tp(15), tc(16), tc(19), tp(22));
        } else if (kind == 10) { // Tiles: rede hexagonal de lado W/f, quadrados nos vértices e no meio das arestas (medido no AE)
            const float a = L.x / max(tp(1), 0.01), h3 = 0.8660254 * a;
            vec2 p = wp_rot(px - tpt(5), tp(2));
            p.x /= max(tp(3), 0.01);
            const vec2 pr = p / vec2(L.x, L.x);
            const float m = tp(7) + tp(8) * T + tp(9) * dot(pr, vec2(cos(tp(10)), sin(tp(10)))) + tp(11) * length(pr);
            const float mw = 0.5 - 0.5 * cos(6.2831853 * m);
            const float sz = max(tp(0) + tp(12) * dot(pr, vec2(cos(tp(13)), sin(tp(13)))) + tp(14) * length(pr), 0.0);
            const float hs = (0.338 + 0.056 * sz) * a * max(tp(0) + tp(12) * dot(pr, vec2(cos(tp(13)), sin(tp(13)))) + tp(14) * length(pr), 0.0);
            const vec2 r = p - vec2(h3, 0.0);
            const float j0 = floor(r.x / h3), i0 = floor((r.y - j0 * 0.5 * a) / a);
            float d = 1e9;
            for (int dj = -1; dj <= 2; ++dj) for (int di = -1; di <= 2; ++di) {
                const float j = j0 + float(dj), i = i0 + float(di);
                const vec2 P = vec2(h3, 0.0) + vec2(j * h3, i * a + j * 0.5 * a);
                for (int e = 0; e < 4; ++e) {
                    if (e == 1) continue; // a aresta vertical não tem quadrado no AE
                    const vec2 off = e == 0 ? vec2(0.0) : e == 1 ? vec2(0.0, 0.5 * a) : e == 2 ? vec2(0.5 * h3, 0.25 * a) : vec2(0.5 * h3, -0.25 * a);
                    const float ang = e == 0 ? 0.7853982 : e == 1 ? 2.3561945 : e == 2 ? 1.3089969 : 0.2617994; // aresta + 45°
                    const vec2 l = wp_rot(p - P - off, ang);
                    const float sq = max(abs(l.x), abs(l.y)) - hs, ci = length(l) - hs * 1.128;
                    d = min(d, mix(sq, ci, mw));
                }
            }
            vec3 v;
            for (int c = 0; c < 3; ++c) {
                const float w = max(tp(15) * tp(16 + c) * 0.5, 0.7);
                v[c] = clamp(0.5 - d / w, 0.0, 1.0);
            }
            if (tp(19) > 0.5) v = 1.0 - v;
            col = tc(24) + tp(27) + (tc(21) * tp(20) - tc(24) - tp(27)) * v;
        } else if (kind == 11) { // ChromaSpiral: ruído aproximado do centro em passos girados, cada passo com uma cor do arco-íris
            const float cell = L.x / max(tp(0) * 2.0, 0.01);
            const vec2 c = tpt(5);
            const int N = int(clamp(tp(9), 1.0, 64.0) + 0.5);
            vec3 acc = vec3(0.0), wsum = vec3(0.0);
            for (int k = 0; k < 64; ++k) {
                if (k >= N) break;
                const float t = N > 1 ? float(k) / float(N - 1) : 0.0;
                const vec2 q = (wp_rot(px - c, tp(8) * 0.0174533 * t) * pow(max(tp(7), 0.01), t) + vec2(tp(2), tp(3))) / cell;
                const float n = clamp(0.5 + 1.1 * tx_fbm(q, int(tp(1) + 0.5), 0.5, tp(4) * 43.0), 0.0, 1.0);
                const vec3 w = sty_rgb(vec3(t * 0.85, 0.6, 1.0));
                acc += n * w; wsum += w;
            }
            col = acc / max(wsum, vec3(1e-4)) * tc(11) * tp(10) + tp(14);
        } else if (kind == 12) { // NoisePaint: traços curtos com a cor de um ruído colorido, por cima uns dos outros
            const float cn = L.x / max(tp(0) * 2.0, 0.01), cs = L.x / max(tp(6), 0.01);
            const float js = tp(11) > 0.5 ? floor(T * 30.0 / tp(11)) : 0.0;
            const float hl = 1.5 * cs * exp2(tp(7) / 10.0 + 0.5), hw = 0.38 * cs;
            const vec2 gi = floor(px / cs);
            float best = -1.0;
            vec2 bo = px;
            float inner = 0.0;
            const int R = int(clamp(ceil(hl / cs), 1.0, 4.0));
            for (int j = -4; j <= 4; ++j) for (int i = -4; i <= 4; ++i) {
                if (abs(i) > R || abs(j) > R) continue;
                const vec2 g = gi + vec2(float(i), float(j));
                const float h1 = wp_hash(g + 3.1 * tp(3) + js), h2 = wp_hash(g.yx + 7.7 + js), h3 = wp_hash(g + 19.3 + js), h4 = wp_hash(g.yx + 41.0 + tp(3));
                const vec2 o = (g + vec2(h1, h2)) * cs;
                const vec2 nq = (o + vec2(tp(4), tp(5))) / cn * vec2(tp(1), 1.0);
                const float na = 6.2831853 * (wp_gnoise(vec3(nq * 0.5, tp(3) * 13.0 + 70.0)) - 0.5) * 2.0;
                const float th = mix(6.2831853 * h3, na, tp(8));
                const vec2 l = wp_rot(px - o, th);
                const float u2 = l.x / hl;
                if (abs(u2) >= 1.0) continue;
                const float wv = hw * sqrt(1.0 - u2 * u2);
                if (abs(l.y) < wv && h4 > best) { best = h4; bo = o; inner = 1.0 - abs(l.y) / wv; }
            }
            const vec2 nq = (bo + vec2(tp(4), tp(5))) / cn * vec2(tp(1), 1.0);
            const int oc = int(tp(2) + 0.5);
            vec3 c3 = clamp(0.5 + 1.3 * vec3(tx_fbm(nq, oc, 0.5, tp(3) * 13.0), tx_fbm(nq, oc, 0.5, tp(3) * 13.0 + 5.0), tx_fbm(nq, oc, 0.5, tp(3) * 13.0 + 9.0)), 0.0, 1.0);
            c3 = vec3(fx_luma(c3)) + tp(16) * (c3 - vec3(fx_luma(c3)));
            const float sh = 1.0 - 0.2 * tp(9) * (1.0 - smoothstep(0.0, max(tp(10), 0.01) * 3.0, inner));
            col = c3 * sh * tc(13) * tp(12) + tp(17);
        } else if (kind == 13) { // Neurons: núcleos com braços finos ondulados e brilho por canal
            const float cell = L.x / max(tp(0), 0.01);
            vec2 q = (px - tpt(7)) / cell * vec2(tp(1), 1.0) + vec2(tp(12), tp(13)) * tp(11) * T;
            const vec2 wq = q * tp(16);
            const int wo = int(tp(17) + 0.5);
            q += tp(15) * 3.0 * vec2(tx_fbm(wq, wo, 0.5, tp(6) * 7.0 + 1.0), tx_fbm(wq, wo, 0.5, tp(6) * 7.0 + 3.0));
            const vec2 ip = floor(q);
            float core = 0.0;
            vec3 glow = vec3(0.0);
            const vec3 gk = 1.0 / max(vec3(tp(28), tp(29), tp(30)) * tp(27), vec3(0.02));
            for (int j = -1; j <= 1; ++j) for (int i = -1; i <= 1; ++i) {
                const vec2 c = ip + vec2(float(i), float(j));
                const vec2 o = c + vec2(wp_hash(c + 5.0 * tp(6)), wp_hash(c.yx + 9.0 + 3.0 * tp(6)));
                const vec2 dv = q - o;
                const float r = length(dv), th = atan(dv.y, dv.x);
                const float ph = tp(9) + tp(10) * T + wp_hash(c + 77.0);
                const float arm = pow(0.5 + 0.5 * cos(tp(2) * (th + tp(14) * r) + 6.2831853 * ph), 20.0 + 80.0 / max(tp(4), 0.05));
                const float fall = exp(-r * 1.3 / max(tp(5) + 0.4, 0.05));
                const float soma = exp(-r * r * 160.0);
                const float s = arm * fall * (1.0 + tp(3)) + soma;
                core += s;
                glow += exp(-r * 6.0 * gk) * 0.18;
            }
            col = clamp(core, 0.0, 2.0) * tp(19) * mix(tc(20), tc(24), 0.7) + tp(23) * tc(24) * glow * 0.25;
        } else if (kind == 14) { // Caustics: rede de luz focada (bordas de Voronoi torcidas que andam), tingida entre a cor 0 e a 1
            const float cell = L.x / max(tp(3) * 2.4, 0.01);
            vec2 q = (px - tpt(5)) / cell;
            const float tt = tp(7) * T * 0.25;
            const int oc = int(clamp(tp(4), 1.0, 6.0) + 0.5);
            q += 0.5 * vec2(tx_fbm(q * 0.6 + tt, oc, 0.5, tp(8) * 23.0 + 1.0), tx_fbm(q * 0.6 - tt, oc, 0.5, tp(8) * 23.0 + 4.0));
            const vec2 ip = floor(q);
            float d1 = 9.0, d2 = 9.0;
            for (int j = -1; j <= 1; ++j) for (int i = -1; i <= 1; ++i) {
                const vec2 c = ip + vec2(float(i), float(j));
                const float h = wp_hash(c + 9.0 * tp(8));
                const vec2 o = c + 0.5 + 0.4 * vec2(sin(6.2831853 * h + tt * 2.0), cos(6.2831853 * wp_hash(c.yx + 3.0) + tt * 1.7));
                const float d = length(q - o);
                if (d < d1) { d2 = d1; d1 = d; } else if (d < d2) d2 = d;
            }
            const float e = d2 - d1;
            const float w = 0.012 + tp(2) * 1.2;
            float v = exp(-e * tp(0) * 0.3 / (1.0 + w * 10.0)) * 0.7 + exp(-e * e / (w * w + 1e-4)) * 0.45;
            v = clamp(v * tp(1) * 0.5, 0.0, 1.0);
            col = tc(14) + tp(17) + (tc(11) * tp(10) * 2.0 - tc(14) - tp(17)) * v;
        } else if (kind == 15) { // LaserBeam: segmento do início ao fim, núcleo e borda com perfil suave, somado à imagem
            const vec2 a0 = tpt(0) + vec2(tp(4), tp(5)), b0 = tpt(2) + vec2(tp(4), tp(5));
            const vec2 ab = b0 - a0;
            const float len2 = max(dot(ab, ab), 1e-4);
            const float s = dot(px - a0, ab) / len2;
            const float sc = clamp(s, 0.0, 1.0);
            const float dist = length(px - (a0 + ab * sc));
            const float hw = max(tp(8) * 0.22, 0.3);
            const float soft = max(tp(17), 0.05);
            const float prof = exp(-pow(dist / hw, 2.0) / soft);
            const float endf = smoothstep(0.0, 0.02, s) * smoothstep(1.0, 0.98, s);
            const float fade = mix(1.0, sc, tp(18)) * mix(1.0, 1.0 - sc, tp(19));
            const float brk = 1.0 - tp(25) * step(0.5, wp_gnoise(vec3(s * sqrt(len2) / 6.0, T * 8.0, tp(30) * 11.0))) * 0.0;
            const float atm = 1.0 + tp(27) * (wp_gnoise(vec3(px / (L.x / max(tp(28), 0.1)) + T * tp(31) * 0.2, tp(30) * 17.0)) - 0.5) * 2.0;
            const float coreW = clamp(prof * prof * prof * tp(15), 0.0, 1.0);
            const vec3 lc = mix(tc(12), tc(9), coreW);
            col = lc * prof * endf * fade * brk * atm * tp(16);
            beam = clamp(prof * endf * fade, 0.0, 1.0) * (tp(32) > 0.5 ? 1.0 : 0.0);
        } else if (kind == 19) { // TileScramble: cada ladrilho mostra a imagem deslocada por um ruído que anda com o tempo
            const float tw = L.x / max(tp(3) * 2.0, 0.01);
            const vec2 ts = vec2(tw * tp(4), tw * tp(5));
            const vec2 p = px - tpt(6);
            const vec2 t = floor(p / max(ts, vec2(0.5)));
            const float z = T * tp(0) + tp(10) * 13.0;
            vec2 o = vec2(wp_gnoise(vec3(t * 0.731 + 0.37, z)), wp_gnoise(vec3(t * 0.731 + 5.11, z + 3.0))) - 0.5;
            o = wp_rot(o * 2.0 * vec2(tp(1), tp(2)), tp(8)) * ts * tp(9) * 1.4;
            vec2 sp = px + o;
            if (tp(11) > 0.5) sp = mod(sp, L);
            vec4 s4 = tx_src(sp);
            if (u.c[2].w >= 0.0) { // DissolveTiles: cada ladrilho troca da frente para o fundo num instante sorteado
                const vec4 fa = ae_decode(ae_at_px(sp)), fb = tx_bgd(sp);
                const float wt = clamp((u.c[0].y - 0.6 * wp_hash(t + 3.7 + tp(10) * 7.0)) / 0.4, 0.0, 1.0), al = mix(fa.a, fb.a, wt);
                s4 = vec4((fa.rgb * fa.a * (1.0 - wt) + fb.rgb * fb.a * wt) / max(al, 1e-5), al);
            }
            f = s4;
            col = s4.rgb;
        } else if (kind == 20) { // UltraGrain: grão por canal, mais forte nos tons do meio (pesos por faixa de luminância)
            const vec3 src = f.rgb;
            const vec3 bl = vec3(tp(6), tp(7), tp(8)) * tp(2);
            const vec3 am = vec3(tp(3), tp(4), tp(5)) * tp(0);
            const vec3 mid = vec3(tp(12), tp(13), tp(14));
            const float fr = T * 30.0;
            vec3 g;
            for (int c = 0; c < 3; ++c) {
                const float cs = c == 0 || tp(15) > 0.5 ? 0.0 : float(c);
                const float sc = max(tp(1) * (1.0 + 1.3 * bl[c]), 0.2);
                g[c] = (wp_gnoise(vec3(px / sc, tp(16) * 31.0 + floor(fr) * 7.13 + cs * 17.0)) - 0.5) * 2.0;
                const float x = src[c];
                const float w = x < mid[c] ? mix(tp(9), tp(10), x / max(mid[c], 1e-3)) : mix(tp(10), tp(11), (x - mid[c]) / max(1.0 - mid[c], 1e-3));
                g[c] *= w * am[c] * 0.022;
            }
            col = src + g;
        } else if (kind == 21) { // Etching: dois jogos de linhas cuja largura cresce com o escuro, mais bordas da imagem
            const float v = ae_luma(f.rgb);
            const vec2 p = px - tpt(6);
            const float wv = tp(17) * 4.0 * sin(6.2831853 * tp(18) * (p.x + p.y) / L.x);
            const float sh = max(tp(8), 0.1);
            float ink = 0.0;
            for (int k = 0; k < 2; ++k) {
                const float ang = tp(3) + tp(4 + k);
                const float per = L.x / max(1.6 * tp(0) * tp(1 + k), 0.01);
                const float uu = dot(p, vec2(-sin(ang), cos(ang))) / per + wv + tp(19) * 6.0 * (v - 0.5);
                const float tri = abs(fract(uu) - 0.5) * 2.0;
                const float dk = k == 0 ? clamp(1.1 - v + tp(9), 0.0, 1.0) : clamp((0.68 - v) * 1.5 + tp(9), 0.0, 1.0);
                ink = max(ink, clamp((dk - tri) * sh * 0.5 + 0.5, 0.0, 1.0) * step(0.02, dk));
            }
            const float e = tx_edge(px, 1.0 + tp(23));
            ink = max(ink, smoothstep(tp(22), tp(22) + 1.0 / max(tp(24), 0.1), e * tp(21) * 4.0));
            col = mix(tc(11), tc(14), ink);
        } else if (kind == 22) { // Sketch: contornos coloridos da imagem sobre um papel cinza, com traços curtos
            const float r = 1.0 + tp(10) * 25.0;
            const float e = tx_edge(px, r);
            const float cell = L.x / max(tp(1), 0.01);
            const float js = tp(6) > 0.5 ? floor(T * 30.0 / tp(6)) : 0.0;
            const float ang = mix(6.2831853 * wp_hash(floor(px / cell) + tp(5) * 7.0 + js), 0.7853982, tp(3));
            const float stroke = 0.5 + 0.5 * sin(6.2831853 * dot(px, vec2(cos(ang), sin(ang))) / max(cell * 0.35, 1.0));
            const float line = clamp(smoothstep(0.03, 0.22, e) * (0.7 + tp(11) * 1.4), 0.0, 1.0);
            const vec3 paper = mix(tc(7), f.rgb, 0.14) * (1.0 - 0.1 * stroke * tp(11)) + 0.03;
            col = mix(paper, f.rgb * 0.9, line);
        } else if (kind >= 23 && kind <= 27) { // Distorcer 2: lente da própria imagem desfocada (u_tex1) ou ruído; desloca a amostra
            const int base = kind == 23 ? 6 : kind == 24 ? 18 : kind == 25 ? 8 : kind == 26 ? 11 : 17; // Wrap X; Wrap Y, Filtrar, Opacidade, cortes vêm depois
            const vec4 crop = vec4(tp(base + 4), tp(base + 5), tp(base + 6), tp(base + 7));
            const bool inside = px.x >= crop.x && px.x <= L.x - crop.y && px.y >= crop.z && px.y <= L.y - crop.w;
            const vec2 wm = vec2(tp(base), tp(base + 1));
            vec2 d = vec2(0.0);
            if (kind <= 25) {
                const float amt = tp(0), blr = tp(kind == 23 ? 2 : 1), rot = tp(kind == 23 ? 3 : 2);
                const vec2 rel = kind == 23 ? vec2(tp(4), tp(5)) : kind == 24 ? vec2(tp(16), tp(17)) : vec2(tp(6), tp(7));
                const float s = max(1.0, 0.25 * blr); // passo largo: a lente desfocada é lisa e o passo curto amplifica o arredondamento
                const vec2 g = vec2(tx_lens(px + vec2(s, 0.0)) - tx_lens(px - vec2(s, 0.0)), tx_lens(px + vec2(0.0, s)) - tx_lens(px - vec2(0.0, s))) / (2.0 * s);
                // Medido no AE (degradê): desloca Quantidade × 255 × inclinação × (1 + 0,375 × desfoque da lente), no sentido da inclinação.
                d = wp_rot(g * amt * 255.0 * (1.0 + 0.375 * blr), -rot) * rel;
            } else {
                for (int k = 0; k < 2; ++k) {
                    if (kind == 26 && k == 1) break;
                    const int o = kind == 26 ? 0 : 8 * k;
                    const float amp = tp(o), fr = tp(o + 1), zd = tp(kind == 26 ? 10 : 16);
                    const int oc = int(tp(kind == 26 ? 3 : o + 2) + 0.5);
                    const float sd = tp(kind == 26 ? 4 : o + 3);
                    const vec2 sh = kind == 26 ? vec2(tp(6), tp(7)) + vec2(tp(8), tp(9)) * T : vec2(tp(o + 4), tp(o + 5)) + vec2(tp(o + 6), tp(o + 7)) * T;
                    const float cell = L.x / max(fr * zd * 2.0, 0.01);
                    vec2 q = (px + sh) / cell;
                    if (kind == 26) q.x *= tp(2);
                    const float e = 0.05;
                    const float nx = tx_fbm(q + vec2(e, 0.0), oc, 0.5, sd * 31.0) - tx_fbm(q - vec2(e, 0.0), oc, 0.5, sd * 31.0);
                    const float ny = tx_fbm(q + vec2(0.0, e), oc, 0.5, sd * 31.0) - tx_fbm(q - vec2(0.0, e), oc, 0.5, sd * 31.0);
                    vec2 dk = vec2(nx, ny) / (2.0 * e) * amp * 24.0 * sqrt(cell / 8.0) * (kind == 27 ? 0.6 : 1.0);
                    if (kind == 26) dk = wp_rot(dk, -tp(5));
                    d += dk;
                }
            }
            if (!inside) d = vec2(0.0);
            if (kind == 25) {
                for (int c = 0; c < 3; ++c) col[c] = tx_src(tx_wrap(px + d * tp(3 + c), wm, L))[c];
                f.a = tx_src(tx_wrap(px + d * tp(4), wm, L)).a;
            } else if (kind == 24) {
                const int N = int(clamp(tp(5), 2.0, 32.0) + 0.5);
                vec3 acc = vec3(0.0), nw = vec3(0.0);
                float aa = 0.0;
                for (int k = 0; k < 32; ++k) {
                    if (k >= N) break;
                    const float t = float(k) / float(N - 1);
                    const vec3 cw = t < 0.5 ? mix(tc(6), tc(9), 2.0 * t) : mix(tc(9), tc(12), 2.0 * t - 1.0);
                    const vec4 s4 = tx_src(tx_wrap(px + d * mix(tp(3), tp(4), t), wm, L));
                    acc += s4.rgb * cw; nw += cw; aa += s4.a;
                }
                col = acc / max(nw, vec3(1e-4));
                col = mix(col, col * (fx_luma(f.rgb) / max(fx_luma(col), 1e-4)), tp(15));
                f.a = aa / float(N);
            } else {
                const vec4 s4 = tx_src(tx_wrap(px + d, wm, L));
                col = s4.rgb; f.a = s4.a;
            }
        } else if (kind == 28) { // SpotLight (medido no AE): cone de meio-ângulo = abertura/2, borda 1 − smoothstep(meio·(1 − suavidade), meio),
            // queda (W/2 ÷ distância)^potência; a luz multiplica a imagem (Juntar = Multiplicar) com o ambiente por baixo
            vec3 acc = vec3(0.0);
            const vec2 allShift = vec2(tp(40), tp(41)), aimShift = vec2(tp(38), tp(39));
            for (int k = 0; k < 2; ++k) {
                const int o = 15 * k;
                if (tp(o) < 0.5) continue;
                const vec3 P = vec3(tpt(o + 6) + allShift, max(tp(o + 8), 1.0));
                const vec3 A = vec3(tpt(o + 9) + allShift + aimShift, 0.0);
                const vec3 D = normalize(A - P);
                const vec3 V = vec3(px, 0.0) - P;
                const float dist = length(V);
                const float ang = degrees(acos(clamp(dot(V / dist, D), -1.0, 1.0)));
                const float half_ = 0.5 * tp(o + 12);
                const float cone = 1.0 - smoothstep(half_ * (1.0 - clamp(tp(o + 13), 0.0, 1.0)), half_ + 1e-4, ang);
                const float fall = pow(0.5 * L.x / max(dist, 1e-3), tp(o + 14));
                acc += tp(o + 2) * tc(o + 3) * cone * fall;
            }
            col = tp(30) * tc(31) + tp(34) * tc(35) * acc;
        } else if (kind == 29) { // DropShadow: alfa desfocado (u_tex1) deslocado, colorido, por baixo da frente
            const vec2 sp = px - vec2(tp(5), tp(6));
            const float rb = max(tp(4), 0.5);
            // Fora da camada não há fonte (o AE não repete a borda): a sombra cai como um degrau desfocado.
            const vec4 ed = smoothstep(vec4(-rb), vec4(rb), vec4(sp, L - sp));
            const float sa = textureLod(u_tex1, ae_uv_of_px(sp) * u.c[1].xy + u.c[1].zw, 0.0).a * tp(3) * ed.x * ed.y * ed.z * ed.w;
            const float fa = f.a * tp(7);
            col = (f.rgb * fa + tc(0) * sa * (1.0 - fa)) / max(fa + sa * (1.0 - fa), 1e-4);
            f.a = fa + sa * (1.0 - fa);
        } else if (kind == 33) { // Cartoon: cores alisadas (entrada desfocada em u_tex1), posterização opcional e contornos nas bordas
            vec3 c = ae_decode(textureLod(u_tex1, ae_uv_of_px(px) * u.c[1].xy + u.c[1].zw, 0.0)).rgb;
            if (tp(9) > 0.0) {
                const float lv = mix(24.0, 2.0, tp(9));
                const vec3 x = c * lv + tp(11);
                const vec3 fl = floor(x), fr = fract(x);
                c = (fl + smoothstep(0.5 - 0.5 * tp(10), 0.5 + 0.5 * tp(10) + 1e-4, fr) - tp(11)) / lv;
            }
            c = vec3(fx_luma(c)) + tp(12) * (c - vec3(fx_luma(c)));
            c = tc(17) + (tc(14) - tc(17)) * sty_tone(c, tp(13), tp(20));
            const float e = tx_edge(px, max(0.25 * tp(0), 0.5)) * tp(1);
            const float ink = smoothstep(tp(2) * 1.2, tp(2) * 1.2 + 0.12 + 0.2 * tp(6), e);
            col = mix(mix(c, tc(3), ink), f.rgb, tp(21));
        } else if (kind == 34) { // RomanTile: Voronoi de ladrilhos com a cor da origem no centro, rejunte texturizado e relevo iluminado
            const float cs = max(tp(0) * 0.9, 2.0);
            const vec2 q = (px - tpt(3)) / cs;
            const vec2 ip = floor(q);
            float d1 = 9.0, d2 = 9.0;
            vec2 best = ip;
            for (int j = -1; j <= 1; ++j) for (int i = -1; i <= 1; ++i) {
                vec2 c = ip + vec2(float(i), float(j));
                if (int(tp(1) + 0.5) == 1) c.x += 0.5 * mod(c.y, 2.0);
                const vec2 o = c + 0.5 + tp(2) * (vec2(wp_hash(c + tp(30) * 9.0), wp_hash(c.yx + 3.7 + tp(30) * 5.0)) - 0.5);
                const float d = length(q - o);
                if (d < d1) { d2 = d1; d1 = d; best = o; } else if (d < d2) d2 = d;
            }
            const float edge = d2 - d1; // 0 na junta
            vec3 avg = vec3(0.0); // a cor do ladrilho é a média da origem sobre ele (medido: cores apagadas, ladrilho liso)
            for (int b = -1; b <= 1; ++b) for (int a = -1; a <= 1; ++a) avg += tx_src((best + vec2(float(a), float(b)) * 0.3) * cs + tpt(3)).rgb;
            const vec3 tileC = mix(tx_src(px).rgb, avg / 9.0, 0.8 + 0.2 * tp(11));
            const float tex = 1.0 + tp(7) * 0.12 * (wp_gnoise(vec3(px / max(L.x / max(tp(6), 0.1), 0.5), tp(30) * 11.0)) - 0.5);
            const float gw = max(tp(16) * 0.9, 0.01);
            const float h = smoothstep(gw * 0.5, gw * 0.5 + (1.0 - tp(5)) * 0.4 + 0.02, edge);
            const vec2 ld = normalize(tpt(21) - px + vec2(1e-3));
            const float slope = (1.0 - smoothstep(0.0, 0.25 + gw, edge)) * tp(8);
            const vec2 nd = normalize(q - best + vec2(1e-4));
            const float lit = clamp(1.0 + 0.5 * slope * dot(nd, ld) * tp(23), 0.0, 2.0);
            const vec3 tile = mix(f.rgb, 0.9 * tileC * tex * mix(vec3(1.0), 2.0 * tc(24) * lit, 0.5), tp(9));
            const float gn = 1.0 + tp(18) * 0.3 * tx_fbm(px / max(L.x / max(tp(17), 0.1), 0.5), int(tp(19) + 0.5), 0.5, tp(30) * 7.0);
            const vec3 grout = mix(f.rgb * tp(29), tc(13) * gn, tp(20));
            col = mix(grout, tile, h);
        } else if (kind == 35) { // Crosshatch: quatro faixas de luminância, cada uma com mais direções de traços curtos
            const float v = ae_luma(f.rgb) - tp(11);
            const float per = L.x / max(tp(0), 1.0);
            const float mt = max(tp(12), 1e-3);
            float ink = 0.0;
            for (int k = 0; k < 3; ++k) {
                const float thr = k == 0 ? tp(10) : k == 1 ? tp(9) : tp(8);
                const float on = 1.0 - smoothstep(thr - mt, thr + mt, v);
                if (on <= 0.0) continue;
                const float ang = tp(4) + float(k) * 1.0471976;
                const vec2 r = wp_rot(px - tpt(5), ang);
                const float row = floor(r.y / per);
                const float seg = max(tp(1), 0.5);
                const float off = wp_hash(vec2(row, float(k) + tp(40) * 7.0)) * seg + tp(7) * T * 10.0 * wp_hash(vec2(row + 3.0, float(k)));
                const float along = fract((r.x + off) / seg);
                const float dash = smoothstep(0.0, 0.08, along) * smoothstep(1.0, 0.85, along);
                const float sw = 0.05 + 0.3 * tp(3);
                const float line = 1.0 - smoothstep(0.5 - sw, 0.5 + sw, abs(fract(r.y / per) - 0.5) * 2.0);
                ink = max(ink, on * dash * line);
            }
            ink = clamp(ink * tp(2) * 1.6, 0.0, 1.0);
            const vec3 back = int(tp(29) + 0.5) == 1 ? tc(30) : f.rgb;
            const vec3 sc = mix(tc(14), f.rgb * tc(14), tp(13));
            vec3 c = mix(back, sc, ink);
            c = vec3(fx_luma(c)) + tp(33) * (c - vec3(fx_luma(c)));
            c = sty_tone(c, tp(34), tp(35)) * tc(36);
            col = mix(c, f.rgb, tp(39));
        } else if (kind == 36 || kind == 37) { // AutoPaint / CartoonPaint: traços com a cor da origem, alinhados às bordas
            const int o = kind == 36 ? 1 : 8; // Frequência … Tremer a cada quadros
            const int style = kind == 36 ? int(tp(0) + 0.5) : 0;
            float inner;
            vec3 c = tx_paint(px, tp(o), tp(o + 1), tp(o + 2), tp(o + 4), tp(o + 5), style, inner);
            c = mix(c, tx_src(px).rgb, 0.0);
            if (kind == 36) {
                c *= 1.0 - 0.12 * tp(7) * (1.0 - smoothstep(0.0, max(tp(8), 0.01) * 3.0, inner));
                col = mix(c, f.rgb, tp(10));
            } else {
                if (tp(14) > 0.0) {
                    const float lv = mix(24.0, 2.0, tp(14));
                    const vec3 x = c * lv + tp(16);
                    c = (floor(x) + smoothstep(0.5 - 0.5 * tp(15), 0.5 + 0.5 * tp(15) + 1e-4, fract(x)) - tp(16)) / lv;
                }
                c = vec3(fx_luma(c)) + tp(17) * (c - vec3(fx_luma(c)));
                c = tc(23) + (tc(20) - tc(23)) * sty_tone(c, tp(18), tp(19));
                const float e = tx_edge(px, max(0.25 * tp(0), 0.5)) * tp(1);
                col = mix(c, tc(3), smoothstep(tp(2) * 1.2, tp(2) * 1.2 + 0.12 + 0.2 * tp(6), e));
            }
        } else if (kind == 38) { // Flashbulbs: flashes redondos sorteados por quadro, que somem em alguns quadros
            const float fr = floor(T * 30.0 / max(tp(8), 1.0));
            vec3 acc = vec3(0.0);
            const int n = int(clamp(tp(2), 0.0, 24.0) + 0.5);
            for (int age = 0; age < 3; ++age) {
                const float fa = fr - float(age);
                const float wa = age == 0 ? 1.0 : pow(clamp(tp(9), 0.0, 1.0), float(age));
                if (wa < 1e-3) continue;
                for (int k = 0; k < 24; ++k) {
                    if (k >= n) break;
                    const vec2 h = vec2(wp_hash(vec2(fa, float(k)) + tp(12) * 13.0), wp_hash(vec2(float(k), fa) + 7.7 + tp(12) * 5.0));
                    if (wp_hash(vec2(fa + 3.1, float(k))) < tp(3) * 0.5) continue;
                    vec2 c = h * L;
                    if (tp(15) > 0.5) c.y = L.y - c.y;
                    const vec2 r = max(vec2(tp(4) * tp(5), tp(4) * tp(6)) * (1.0 - 0.5 * tp(3) * wp_hash(vec2(fa, float(k) + 9.0))), vec2(1.0));
                    const float d = length((px - c) / r);
                    const float b = tp(0) * (1.0 - tp(1) * wp_hash(vec2(fa + 5.0, float(k))));
                    acc += vec3(b * wa * pow(max(1.0 - d, 0.0), tp(7)));
                }
            }
            col = acc;
            if (tp(13) > 0.0) f.a = max(f.a, clamp(max(acc.r, max(acc.g, acc.b)) * tp(13), 0.0, 1.0));
        } else if (kind == 39) { // ParallaxStrips: faixas de vidro sorteadas que deslocam a imagem dentro delas e andam com o tempo
            const vec2 c0 = 0.5 * L;
            const vec2 pr = wp_rot(px - c0, tp(7)) + c0;
            const float amt = int(tp(0) + 0.5) == 1 ? tp(1) : 1.0;
            vec2 sp = px;
            const int n = int(clamp(tp(2), 1.0, 64.0) + 0.5);
            for (int k = 0; k < 64; ++k) {
                if (k >= n) break;
                const float fk = float(k) + tp(20) * 17.0;
                const float w = tp(3) * L.x * (1.0 + tp(5) * (2.0 * wp_hash(vec2(fk, 1.3)) - 1.0)) / max(tp(15), 0.05);
                const float h = tp(17) > 0.5 ? 2.0 * L.y : w * tp(4) * (1.0 + tp(6) * (2.0 * wp_hash(vec2(fk, 2.7)) - 1.0));
                const float spd = tp(9) * (1.0 + tp(10) * (2.0 * wp_hash(vec2(fk, 4.1)) - 1.0)) * (0.5 + wp_hash(vec2(fk, 5.9)));
                vec2 c = vec2(wp_hash(vec2(fk, 7.7)), wp_hash(vec2(fk, 9.3))) * (L + vec2(w, h)) - 0.5 * vec2(w, h);
                c.x = mod(c.x + spd * T * L.x * 0.25 + tp(13), L.x + w) - 0.5 * w;
                c.y += tp(14);
                const vec2 d = pr - c;
                if (abs(d.x) > 0.5 * w || abs(d.y) > 0.5 * h) continue;
                const float sh = tp(11) * (1.0 + tp(12) * (2.0 * wp_hash(vec2(fk, 11.1)) - 1.0)) * (wp_hash(vec2(fk, 13.3)) - 0.5) * 2.0;
                vec2 off = wp_rot(vec2(sh * w * 1.25 + d.x * (tp(8) * 0.08), 0.0), -tp(7));
                if (tp(21) > 0.5 && wp_hash(vec2(fk, 15.0)) > 0.5) off.x += -2.0 * d.x;
                sp = px + off * amt;
            }
            const vec4 s4 = tx_src(tx_wrap(sp, vec2(tp(19)), L));
            col = s4.rgb; f.a = s4.a;
        } else if (kind == 40) { // EdgeRays: bordas da imagem espalhadas em raios a partir do centro (média ao longo do raio)
            const vec2 c = tpt(0);
            const vec3 lenC = tp(3) * vec3(tp(4), tp(5), tp(6));
            const vec2 dv = px - c;
            const float ang = atan(dv.y, dv.x);
            const vec2 sq = vec2(ang * tp(23) / 6.2831853, 0.0) + (vec2(tp(25), tp(26)) + vec2(tp(27), tp(28)) * T) / L.x;
            const float shim = 1.0 + tp(22) * (wp_gnoise(vec3(sq.x, sq.y, tp(24) * 13.0)) - 0.5) * 2.0;
            vec3 acc = vec3(0.0);
            const float lm = max(lenC.x, max(lenC.y, lenC.z));
            for (int k = 0; k < 32; ++k) {
                const float s = (float(k) + 0.5) / 32.0 * lm;
                const vec2 q = c + dv * (1.0 - s);
                acc += tx_edge_map(q) * step(vec3(s), lenC);
            }
            acc /= 32.0;
            const vec3 rays = acc * tp(8) * 0.6 * max(shim, 0.0) * tc(12);
            const int show = int(tp(18) + 0.5);
            const float so = tp(36);
            if (show == 1) col = vec3(clamp(tx_edge(px, max(0.25 * tp(19), 0.5)) * 4.0 * tp(20), 0.0, 1.0));
            else if (show == 2) col = rays;
            else col = f.rgb * so + rays;
            if (tp(33) > 0.0) f.a = max(f.a, clamp(max(rays.r, max(rays.g, rays.b)) * tp(33), 0.0, 1.0));
        } else if (kind == 41) { // Streaks: claros arrastados em rastros entre a transformação inicial e a final
            const vec2 c = tpt(0);
            const float t = tp(12);
            vec3 acc = vec3(0.0);
            float wsum = 0.0;
            for (int k = 0; k < 32; ++k) {
                const float a = (float(k) + 0.5) / 32.0;
                const float z = mix(tp(2), tp(6), a), r = mix(tp(3), tp(7), a);
                const vec2 sh = mix(vec2(tp(4), tp(5)), vec2(tp(8), tp(9)), a);
                const vec2 q = c + wp_rot(px - c - sh, -r) * z;
                const float w = max(1.0 + tp(10) * (2.0 * a - 1.0), 0.0);
                const vec3 sc = tx_src(tx_wrap(q, vec2(tp(20)), L)).rgb + tc(13);
                acc += w * max(sc - t, vec3(0.0)); // energia preservada: os claros saem da fonte e voltam como rastro
                wsum += w;
            }
            const vec3 streak = acc / max(wsum, 1e-4) * tp(11);
            const vec3 br = max(f.rgb + tc(13) - t, vec3(0.0));
            const vec3 dark = f.rgb - br;
            const vec3 base = dark * tp(16) + br * tp(17);
            col = (int(tp(19) + 0.5) == 1 ? 1.0 - (1.0 - base) * (1.0 - clamp(streak, 0.0, 1.0)) : base + streak) * tp(18);
            if (tp(23) > 0.0) f.a = max(f.a, clamp(max(streak.r, max(streak.g, streak.b)) * tp(23), 0.0, 1.0));
        } else if (kind == 42) { // DissolveShake: a mistura tremida (deslocamento, zoom e giro por ruído e onda), com rastro de movimento
            const float env = max(u.c[2].w, 0.0);
            const float A = tp(0) / 3.0 * env, fq = tp(1) * 0.1;
            vec4 acc = vec4(0.0);
            const int ns = tp(2) > 0.5 ? 6 : 1;
            for (int j = 0; j < 6; ++j) {
                if (j >= ns) break;
                const float tt = T - (ns > 1 ? float(j) / float(ns - 1) * tp(3) / 30.0 * 4.0 : 0.0);
                float g[4];
                for (int a = 0; a < 4; ++a) {
                    const int o = 7 + 5 * a;
                    g[a] = tp(o) * (wp_gnoise(vec3(tt * fq * tp(o + 1) * 3.0 + 0.37 + float(a) * 0.29, float(a) * 7.3 + 0.61, tp(4) * 13.0)) - 0.5) * 2.0
                         + tp(o + 2) * sin(6.2831853 * (tt * tp(o + 3) + tp(o + 4)));
                }
                const vec2 c0 = 0.5 * L;
                vec3 cj;
                float aj = 0.0;
                for (int ch = 0; ch < 3; ++ch) {
                    const float ca = tp(27 + ch) * (1.0 + tp(33) * (wp_gnoise(vec3(tt * tp(34), float(ch) * 3.1, 5.0)) - 0.5));
                    const vec2 off = vec2(g[0], g[1]) * A * 1.5 * ca;
                    const float zz = 1.0 + g[2] * A * 0.002 * ca, rr = g[3] * A * 0.0174533 * ca;
                    const vec2 q = c0 + wp_rot(px - c0 - off, rr) / zz;
                    const vec4 s4 = tx_src(tx_wrap(q, vec2(tp(5), tp(6)), L));
                    cj[ch] = s4[ch] * s4.a;
                    aj += s4.a / 3.0;
                }
                acc += vec4(cj, aj);
            }
            acc /= float(ns);
            col = acc.rgb / max(acc.a, 1e-5); f.a = acc.a;
        } else if (kind == 43) { // DissolveDefocus: disco de amostras da mistura, raio que cresce até o meio da transição
            const float env = max(u.c[2].w, 0.0);
            const float r = tp(0) * env * env * env * env * mix(tp(1), tp(2), u.c[0].y);
            const float gm = max(tp(12), 0.1);
            vec4 acc = vec4(0.0);
            const float jit = 6.2831853 * wp_hash(floor(px) + 0.5); // giro por pixel: o padrão das amostras vira grão fino
            for (int i = 0; i < 96; ++i) {
                const float rr = sqrt((float(i) + 0.5) / 96.0) * r;
                const float th = float(i) * 2.3999632 + tp(6) + jit;
                const vec2 q = px + vec2(cos(th), sin(th) * tp(3)) * rr;
                const vec2 at = tx_wrap(q, vec2(tp(16)), L), muv = ae_uv_of_px(at);
                // Fora da região só a conta direta sabe o que há (o fundo acaba, a frente repete a beira).
                acc += all(greaterThanEqual(muv, vec2(0.0))) && all(lessThanEqual(muv, vec2(1.0))) ? textureLod(u_tex3, muv, 0.0) : tx_lit(at);
            }
            acc /= 96.0;
            col = pow(max(acc.rgb / max(acc.a, 1e-5), vec3(0.0)), vec3(1.0 / gm)) * tp(15); f.a = acc.a;
        } else if (kind == 44) { // OCIOTransform: de um espaço de cor para outro (transferência → linear → primárias via XYZ → transferência)
            const int fromS = int(tp(int(tp(2) + 0.5) == 1 ? 1 : 0) + 0.5), toS = int(tp(int(tp(2) + 0.5) == 1 ? 0 : 1) + 0.5);
            col = oc_encode(oc_from_xyz(oc_to_xyz(oc_decode(f.rgb, fromS), fromS), toS), toS);
        } else if (kind == 45) { // NightSky: campo de estrelas sorteadas por magnitude (céu próprio do Aurea, que gira com azimute/altura/data), cintilar e clarões
            const float fov = max(tp(8), 1.0);
            const float pxDeg = L.x / fov;
            // o céu anda com o azimute, a altura e a hora do dia (15° por hora) — sem catálogo de estrelas
            const float days = tp(9) * 365.25 + tp(10) * 30.44 + tp(11) + (tp(12) + tp(13) / 60.0 - tp(2)) / 24.0;
            const vec2 sky = vec2(tp(7) + tp(1) + fract(days) * 360.0, -tp(6) + tp(0)) * pxDeg;
            const vec2 q = px + sky;
            const float cs = 6.0;
            const vec2 ip = floor(q / cs);
            vec3 acc = vec3(0.0);
            const float lim = tp(14);
            for (int j = -3; j <= 3; ++j) for (int i = -3; i <= 3; ++i) {
                const vec2 c = ip + vec2(float(i), float(j));
                const float hm = wp_hash(c + tp(39) * 17.0 + float(int(tp(3) + 0.5)) * 3.1);
                const float mag = 13.0 * sqrt(hm) - 1.5; // muitas fracas, poucas fortes
                if (mag > lim) continue;
                const vec2 o = (c + vec2(wp_hash(c.yx + 1.3), wp_hash(c + 9.7))) * cs;
                const vec2 d = q - o;
                const float lum = tp(5) * min(pow(10.0, -0.4 * (mag - 1.0)) * 1.5, 3.0);
                const float tw = 1.0 + tp(32) * (mag > (1.0 - tp(34)) * lim ? 0.4 : 0.15) * sin(6.2831853 * (T * tp(33) + wp_hash(c + 5.5)))
                               + tp(35) * 0.2 * (wp_hash(c + floor(T * tp(36))) - 0.5);
                const float sz = max(tp(4) * 0.08 * (1.0 - tp(15) * mag / max(lim, 0.1)), 0.35);
                const vec3 tint = mix(vec3(1.0), mix(vec3(1.0, 0.82, 0.65), vec3(0.75, 0.85, 1.0), wp_hash(c + 2.2)), clamp(tp(16), 0.0, 1.0) * 0.5);
                acc += tint * lum * tw * exp(-dot(d, d) / (sz * sz));
                if (mag < tp(25)) { // clarão das mais fortes
                    const vec2 dg = wp_rot(d, tp(23)) / vec2(1.0, max(tp(19), 0.05));
                    acc += tc(20) * tp(17) * lum * 0.06 * exp(-length(dg) / max(tp(18) * 0.25, 0.5));
                }
                if (mag < tp(31) && tp(28) > 0.5) { // riscos
                    const float a = atan(d.y, d.x) - tp(29);
                    const float nn = floor(tp(28) + 0.5);
                    const float ray = pow(abs(cos(0.5 * nn * a)), 40.0 * mix(1.0, 0.5, tp(30)));
                    acc += tc(20) * tp(27) * lum * 0.4 * ray * exp(-length(d) / max(tp(26) * tp(24) * 0.5, 0.5));
                }
            }
            col = acc;
        } else if (kind == 46) { // Dust: partículas numa caixa 3D, derivando e com turbulência, projetadas pela câmera
            vec3 acc = vec3(0.0);
            const int n = int(clamp(tp(0), 0.0, 256.0) + 0.5);
            const float soft = max(tp(9), 0.02), far = 1.5 * max(tp(1) * 0.06, 0.5);
            for (int k = 0; k < 256; ++k) {
                if (k >= n) break;
                const vec2 d2 = px - tx_unpack(texelFetch(u_tex3, ivec2(k, 0), 0));
                if (dot(d2, d2) > far * far) continue;
                const vec4 look = texelFetch(u_tex3, ivec2(k, 1), 0); // cor × brilho, raio
                const float d = length(d2) / look.w;
                if (d > 1.5) continue;
                acc += look.rgb * (1.0 - smoothstep(1.0 - soft, 1.0 + soft, d));
            }
            col = acc;
        } else if (kind == 47) { // LightLeak: até 3 elementos (elipses com gradiente centro→meio→fora, borda logística, torcidas por ruído)
            // Medido no AE: o elemento fica em Center − direção·W/2 e anda ao longo do ângulo; raio = Size·W/2; Rel Height estica no eixo
            // perpendicular; borda 1/(1 + exp((d − 1,08)/(0,3·Suavidade))).
            vec3 leak = vec3(0.0);
            const vec2 rm = tp(13) * 0.05 * L * (vec2(wp_gnoise(vec3(T * tp(14) * 0.3 + 0.37, 1.0, tp(15) * 9.0)), wp_gnoise(vec3(T * tp(14) * 0.3 + 0.61, 2.0, tp(15) * 9.0))) - 0.5) * 2.0;
            for (int k = 0; k < 3; ++k) {
                const int b = 22 + 24 * k;
                if (tp(b) < 0.5) continue;
                const vec2 ctr = (b + 6 >= 52 ? tpt(b + 6) * L : tpt(b + 6)) + vec2(tp(9), tp(10)) + rm;
                const vec2 dir = vec2(cos(tp(b + 5)), sin(tp(b + 5)));
                const vec2 pos = ctr - dir * 0.5 * L.x + dir * tp(b + 4) * tp(8) * T * 0.1 * L.x;
                const float r = max(tp(b + 1) * 0.5 * L.x, 1.0);
                vec2 l = (px - pos) / vec2(r, r * max(tp(b + 2), 0.01)); // medido: a altura relativa estica no eixo Y da tela
                const vec2 nq = l * tp(b + 20) * vec2(1.0, tp(b + 21)) + vec2(0.0, T * tp(b + 23) * 0.3);
                const int oc = 1 + int(tp(b + 22) * 4.0);
                l += tp(b + 19) * 1.6 * vec2(tx_fbm(nq, oc, 0.5, tp(15) * 11.0 + float(k) * 3.0), tx_fbm(nq + 7.3, oc, 0.5, tp(15) * 11.0 + float(k) * 3.0 + 1.0));
                const float d = length(l);
                const float mp = clamp(tp(b + 17), 0.01, 0.99);
                const vec3 cIn = mix(tc(b + 14), tc(b + 11), clamp((d + 0.3) / (mp + 0.3), 0.0, 1.0));
                const vec3 cc = d < mp ? cIn : mix(tc(b + 11), tc(b + 8), clamp((d - mp) / (1.0 - mp), 0.0, 1.0));
                const float edge = 1.0 / (1.0 + exp((d - 1.08) / max(0.3 * tp(b + 18), 0.01)));
                leak += cc * edge * tp(b + 3);
            }
            const float fl = 1.0 + tp(11) * (wp_gnoise(vec3(T * tp(12) * 0.5 + 0.37, 3.0, tp(15) * 5.0)) - 0.5) * 2.0;
            leak *= fl;
            // brilho: os claros da imagem desfocada (u_tex1, raio = largura do brilho) acima do limiar se somam à luz
            const vec3 gsrc = ae_decode(textureLod(u_tex1, ae_uv_of_px(px) * u.c[1].xy + u.c[1].zw, 0.0)).rgb;
            leak += tp(19) * 0.5 * max(gsrc - tp(21), vec3(0.0)) / max(1.0 - tp(21), 0.05) * fl;
            vec3 hsv = sty_hsv(clamp(leak, 0.0, 1.0));
            hsv.x = fract(hsv.x + tp(5)); hsv.y = clamp(hsv.y * tp(6), 0.0, 1.0);
            leak = mix(leak, sty_rgb(hsv) * max(max(leak.r, max(leak.g, leak.b)), 1.0), step(0.001, abs(tp(5)) + abs(tp(6) - 1.0)));
            leak = pow(max(sty_tone(leak, tp(0), tp(1)), vec3(0.0)), vec3(1.0 / max(tp(7), 0.1))) * tc(2);
            // medido: sobre a imagem o AE soma mais luz que a tela do "só a luz" (≈ +0,06 por igual) — o brilho geral do vazamento
            if (int(u.c[2].x + 0.5) != 0) leak = leak * 1.6 + 0.04 * tp(19);
            col = leak;
            if (tp(18) > 0.0) f.a = max(f.a, clamp(max(leak.r, max(leak.g, leak.b)) * tp(18), 0.0, 1.0));
        } else if (kind == 48) { // Aurora: faixa de luz ao longo de uma curva (início, pontos ligados, fim), espalhada em raios por um ruído
            vec2 P[6];
            int np = 0;
            P[np++] = tpt(1);
            for (int k = 1; k <= 4; ++k) if (tp(4 * k) > 0.5) P[np++] = tpt(4 * k + 1);
            P[np++] = tpt(20);
            const vec2 nq = vec2(px.x * tp(38), px.y) * tp(37) / L.x + vec2(tp(39), tp(40)) * T;
            const int oc = int(clamp(tp(34), 1.0, 8.0) + 0.5);
            const vec2 nq2 = vec2(px.x, px.y * 0.2) * tp(37) / L.x + vec2(tp(39), tp(40)) * T;
            vec2 q = px + tp(35) * L.x * 0.22 * vec2(0.3 * tx_fbm(nq2 + 3.7, oc, 0.5, tp(50) * 13.0), tp(36) * tx_fbm(nq2, oc, 0.5, tp(50) * 13.0 + 2.0)) * 2.0;
            // ponto mais perto na curva (Catmull-Rom, 10 trechos por segmento)
            float best = 1e9, bu = 0.0, total = 0.0;
            vec2 bd = vec2(1e4);
            const int segs = np - 1;
            for (int sgi = 0; sgi < 5; ++sgi) {
                if (sgi >= segs) break;
                const vec2 p0 = P[max(sgi - 1, 0)], p1 = P[sgi], p2 = P[sgi + 1], p3 = P[min(sgi + 2, np - 1)];
                vec2 prev = p1;
                for (int j = 1; j <= 10; ++j) {
                    const float tt = float(j) / 10.0;
                    const vec2 c = 0.5 * (2.0 * p1 + (p2 - p0) * tt + (2.0 * p0 - 5.0 * p1 + 4.0 * p2 - p3) * tt * tt + (3.0 * p1 - p0 - 3.0 * p2 + p3) * tt * tt * tt);
                    const vec2 ab = c - prev;
                    const float h = clamp(dot(q - prev, ab) / max(dot(ab, ab), 1e-4), 0.0, 1.0);
                    const vec2 dv = q - (prev + ab * h);
                    const float dd = dot(dv, dv);
                    if (dd < best) { best = dd; bd = dv; bu = (float(sgi) + (float(j - 1) + h) / 10.0) / float(max(segs, 1)); }
                    prev = c;
                }
            }
            const float r = max(tp(30) * L.x * 0.19, 0.5);
            const float sy = 1.0 + tp(33) * tp(32) * 2.5 * min(tp(35), 1.0); // com giro, a suavidade estica na vertical (raios)
            const float inten = exp(-dot(bd / vec2(r, r * sy), bd / vec2(r, r * sy)));
            const vec3 cc = mix(tc(23), tc(26), fract(clamp(bu, 0.0, 1.0) * 0.999 + tp(29) * 0.1));
            const float lit = tp(47) + tp(41) * exp(-pow(length(px - tpt(42)) / max(tp(48) * L.x * 0.15, 1.0), max(tp(49), 0.1) * 0.5));
            const float rn = wp_gnoise(vec3(px.x * tp(37) * tp(38) * 2.5 / L.x + tp(39) * T, px.y * 0.01, tp(50) * 7.0));
            const float rays = mix(1.0, 0.6 * (0.2 + 3.0 * rn * rn), min(tp(35), 1.0)); // raios finos
            const vec3 aur = cc * inten * rays * tp(31) * 2.0 * lit * mix(vec3(1.0), tc(44), 0.5);
            col = aur;
            if (tp(53) > 0.0) f.a = max(f.a, clamp(max(aur.r, max(aur.g, aur.b)) * tp(53), 0.0, 1.0));
        } else if (kind == 49) { // Zap: raios pelo caminho (início, pontos ligados, fim) com curva e rugas, galhos, brilho gaussiano por canal
            // σ por canal medido no AE: Glow Width·canal/2,63; o brilho é o núcleo desfocado (energia = 2·meia largura)
            const vec3 sg = max(tp(34) * vec3(tp(35), tp(36), tp(37)) / 2.63, vec3(0.5));
            const vec3 ig = 1.0 / (2.0 * sg * sg);
            float core = 0.0;
            vec3 glow = vec3(0.0);
            const float s0 = tp(43), s1 = min(tp(43) + tp(44), 1.0);
            const int nb = int(clamp(tp(0), 1.0, 8.0) + 0.5);
            const int nbr = int(clamp(tp(27) * 2.0, 0.0, 8.0) + 0.5);
            // Os pontos vêm do preparo (u_tex1). Um grupo de trechos cujo círculo já não pode clarear mais este pixel é pulado.
            for (int b = 0; b < 8; ++b) {
                if (b >= nb) break;
                const vec2 look = texelFetch(u_tex1, ivec2(97, b), 0).xy;
                const float hw = look.x, tipk = look.y;
                for (int group = 0; group < 12 + nbr; ++group) {
                    const bool trunk = group < 12;
                    const float wide = trunk ? hw : hw * 0.5;
                    const vec4 ring = texelFetch(u_tex1, ivec2(234 + group, b), 0);
                    const float away = max(length(px - ring.xy * 4.0) - ring.z, 0.0);
                    if (away > wide + 0.5 && all(lessThanEqual(2.0 * wide * exp(-away * away * ig) / (sg * 2.5066), max(glow, vec3(1e-6))))) continue;
                    const int first = trunk ? group * 8 : 98 + (group - 12) * 17, steps = trunk ? 8 : 16;
                    vec2 prev = tx_unpack(texelFetch(u_tex1, ivec2(first, b), 0));
                    for (int q = 1; q <= steps; ++q) {
                        const vec2 cur = tx_unpack(texelFetch(u_tex1, ivec2(first + q, b), 0));
                        const vec2 ab = cur - prev;
                        const float h = clamp(dot(px - prev, ab) / max(dot(ab, ab), 1e-4), 0.0, 1.0);
                        const float d = length(px - prev - ab * h);
                        float w, gain = 1.0;
                        if (trunk) w = hw * clamp((1.0 - mix(s0, s1, (float(first + q - 1) + h) / 96.0)) * tipk, 0.0, 1.0);
                        else { w = wide * (1.0 - (float(q - 1) + h) / 16.0); gain = min(1.0, w * 2.0 + 0.3); } // galhos finos, afinando até a ponta
                        core = max(core, clamp(w + 0.5 - d, 0.0, 1.0) * gain);
                        glow = max(glow, 2.0 * w * exp(-d * d * ig) / (sg * 2.5066));
                        prev = cur;
                    }
                }
            }
            float atm = 1.0;
            if (tp(47) > 0.0) atm = max(0.0, 1.0 + tp(47) * 2.0 * tx_fbm(px * tp(48) / L.x + vec2(0.0, T * tp(51) * 0.2), int(2.0 + tp(49) * 5.0), 0.5, tp(50) * 13.0));
            const vec3 zap = (core * tp(39) * tc(40) + 0.8 * tp(30) * tc(31) * glow) * atm;
            col = zap;
            if (tp(38) > 0.0) f.a = max(f.a, clamp(max(zap.r, max(zap.g, zap.b)) * tp(38), 0.0, 1.0));
        } else if (kind == 50) { // DissolveZap: raios do início para fins sorteados longe (Vary Endpoint), mais raios no meio da transição, clarão do fundo na troca
            const float env = max(u.c[2].w, 0.0), mw = u.c[0].y;
            const vec4 s4 = tx_src(px);
            const vec2 S = tpt(1);
            const float tri = 2.0 * asin(clamp(env, 0.0, 1.0)) / 3.14159265; // 1 − |2t − 1|: raios, comprimento e galhos crescem até o meio
            const int nb = env > 0.0 ? int(clamp(ceil(tp(0) * tri), 1.0, 64.0)) : 0; // contagem medida no AE: 4, 7, 12, 17 raios a 5, 10, 20, 30%
            const float hw = 0.42 * tp(6), sgz = max(tp(16) / 2.63, 0.5), igz = 1.0 / (2.0 * sgz * sgz);
            const float cpx = 0.3 * L.x, wpx = 0.07 * L.x; // curva e rugas em pixels (onda das rugas ≈ 18 px a 256)
            const float sEnd = tp(22) + tp(23) * tri;
            const int nbr = int(clamp(tp(7) * tri * tri * 4.0, 0.0, 16.0));
            const float blm = 0.15 * L.x * tri;
            const float reach = cpx * 0.5 + wpx + hw + 3.0 * sgz + 2.0 + blm;
            float core = 0.0, glw = 0.0;
            for (int b = 0; b < 64; ++b) {
                if (b >= nb) break;
                const vec2 Eb = tx_unpack(texelFetch(u_tex3, ivec2(0, b), 0));
                const float tot = max(length(Eb - S), 1.0);
                const vec2 dir = (Eb - S) / tot, nrm = vec2(-dir.y, dir.x);
                const float al = dot(px - S, dir), cr = dot(px - S, nrm);
                if (abs(cr) > reach || al < -reach || al > tot + reach) continue;
                if (abs(cr) <= reach - blm) {
                    // janela de ±24 px em volta da projeção do pixel na reta; os desvios vêm do preparo, a cada ~2 px
                    const int n = zp_count(tot);
                    const float sp = tot / float(n);
                    const int j0 = int(clamp(floor((al - 24.0) / sp), 0.0, float(n))), j1 = min(int(clamp(ceil((al + 24.0) / sp), 0.0, float(n))), j0 + 48);
                    vec4 pack = texelFetch(u_tex3, ivec2(65 + j0 / 3, b), 0);
                    vec2 prev = vec2(0.0); // no sistema do raio: (ao longo, desvio)
                    for (int j = j0; j <= j1; ++j) {
                        const int part = j % 3;
                        if (part == 0) pack = texelFetch(u_tex3, ivec2(65 + j / 3, b), 0);
                        const float base = pack.x * 4.0 + pack.y;
                        const vec2 cur = vec2(float(j) * sp, part == 0 ? base : base + pack[part + 1]);
                        const float s = cur.x / tot;
                        if (j > j0 && s >= tp(22) && s <= sEnd) {
                            const vec2 ab = cur - prev, rel = vec2(al, cr) - prev;
                            const float h = clamp(dot(rel, ab) / max(dot(ab, ab), 1e-4), 0.0, 1.0);
                            const float d = length(rel - ab * h);
                            core = max(core, clamp(hw + 0.5 - d, 0.0, 1.0));
                            glw = max(glw, 2.0 * hw * exp(-d * d * igz) / (sgz * 2.5066));
                        }
                        prev = cur;
                    }
                }
                // galhos curtos e pontudos que nascem e crescem perto do meio da transição
                for (int g = 0; g < 16; ++g) {
                    if (g >= nbr) break;
                    const vec2 o = tx_unpack(texelFetch(u_tex3, ivec2(1 + 4 * g, b), 0));
                    if (length(px - o) > blm + hw + 3.0 * sgz + 2.0) continue;
                    const vec3 way = texelFetch(u_tex3, ivec2(2 + 4 * g, b), 0).xyz; // direção, comprimento
                    vec2 bp = o;
                    for (int q = 1; q <= 6; ++q) {
                        const float side = texelFetch(u_tex3, ivec2(3 + 4 * g + (q - 1) / 3, b), 0)[(q - 1) % 3];
                        const vec2 bn = o + way.xy * way.z * (float(q) / 6.0) + vec2(-way.y, way.x) * side;
                        const vec2 ab2 = bn - bp;
                        const float h2 = clamp(dot(px - bp, ab2) / max(dot(ab2, ab2), 1e-4), 0.0, 1.0);
                        const float d2 = length(px - bp - ab2 * h2);
                        const float w2 = hw * 0.7 * (1.0 - (float(q - 1) + h2) / 6.0);
                        core = max(core, clamp(w2 + 0.5 - d2, 0.0, 1.0));
                        glw = max(glw, 2.0 * w2 * exp(-d2 * d2 * igz) / (sgz * 2.5066));
                        bp = bn;
                    }
                }
            }
            // clarão do fundo: a entrada desfocada (u_tex1, Bg Glow Width) só durante a troca da frente pelo fundo
            const float pulse = 1.0 - abs(2.0 * mw - 1.0);
            vec3 gsrc = vec3(0.0);
            if (pulse > 0.0 && tp(17) > 0.0) {
                const vec4 bf = ae_decode(textureLod(u_tex1, ae_uv_of_px(px) * u.c[1].xy + u.c[1].zw, 0.0));
                gsrc = mix(bf.rgb, tx_bgd(px).rgb * tx_bgd(px).a, mw);
            }
            const vec3 zg = 2.1 * tp(12) * tri * tri * tc(13) * glw; // o brilho dos raios cresce ∝ tri² (medido a 10, 25 e 40%)
            col = mix(s4.rgb, tp(8) * tc(9), core) + zg + tp(17) * pulse * tc(18) * gsrc;
            f.a = s4.a;
            if (tp(25) > 0.0) f.a = max(f.a, clamp(max(core, max(zg.r, max(zg.g, zg.b))) * tp(25), 0.0, 1.0));
        } else if (kind == 51) { // BokehLights: luzes desfocadas (polígono de raio = Size com vértice para cima, borda 1 − bokeh·(r/R)^1,5), em cor codificada
            const int n = int(clamp(tp(11), 0.0, 200.0) + 0.5);
            const int sh = int(tp(23) + 0.5);
            const float nsd = sh == 0 ? 0.0 : float(sh + 2);
            const float sw = tp(10) * 1.2 + 0.5;
            vec3 acc = vec3(0.0);
            for (int i = 0; i < 200; ++i) {
                if (i >= n) break;
                const float sd = tp(35) * 97.0 + float(i) * 1.618;
                const vec4 look = texelFetch(u_tex3, ivec2(i, 1), 0); // cor × brilho, raio
                const float R = look.w;
                const vec2 c = tx_unpack(texelFetch(u_tex3, ivec2(i, 0), 0));
                vec2 q = px - c;
                q.y /= max(tp(8), 0.05);
                const float reach = R + sw * 2.0 + 1.0;
                if (dot(q, q) > reach * reach) continue;
                q = wp_rot(q, tp(25));
                const float rr = length(q);
                float edge = R;
                if (nsd > 0.0) {
                    const float seg = 6.2831853 / nsd, th = atan(q.x, q.y); // y do shader cresce para cima: vértice no alto
                    edge = mix(R * cos(3.14159265 / nsd) / cos(mod(th, seg) - seg * 0.5), R, tp(24));
                }
                const float cov = clamp((edge - rr) / sw + 0.5, 0.0, 1.0);
                const float rn = pow(clamp(rr / max(edge, 1e-3), 0.0, 1.0), 1.5);
                float prof = tp(26) >= 0.0 ? 1.0 - tp(26) * rn : 1.0 + tp(26) * (1.0 - rn);
                prof *= 1.0 - tp(27) * 0.08 * wp_gnoise(vec3(q.x / R * tp(28) * 0.5 * tp(29), q.y / R * tp(28) * 0.5, sd + 2.0));
                acc += cov * prof * look.rgb;
            }
            // a cor da imagem (desfocada por Smooth Source Color) multiplica a das luzes (medido com Use Source Color 1)
            acc *= mix(vec3(1.0), ae_decode(textureLod(u_tex1, ae_uv_of_px(px) * u.c[1].xy + u.c[1].zw, 0.0)).rgb, tp(21));
            col = acc;
            if (tp(37) > 0.0) f.a = max(f.a, clamp(max(acc.r, max(acc.g, acc.b)) * tp(37), 0.0, 1.0));
        } else if (kind == 52 || kind == 53) { // Sparkles: pontos de ruído acima de 1 − Density viram estrelas de 4 raios que se apagam em linha reta (medido)
            // 53 = SparklesColor: as mesmas faíscas com 0,52× de brilho e um tom sorteado por faísca (Color Variation, medido)
            const float cvar = kind == 53 ? tp(29) : 0.0;
            const float cs = L.x / max(tp(0), 0.5);
            const vec2 q0 = px - (tpt(19) - 0.5 * L) - vec2(tp(21), tp(22)) * T;
            const float tk = length(vec2(tp(23), tp(24))) * T / cs * 0.15, tk0 = floor(tk), tkf = tp(27) > 0.5 ? smoothstep(0.0, 1.0, fract(tk)) : step(0.5, fract(tk));
            const float thr = 1.0 - tp(1);
            const vec3 sch = vec3(tp(16), tp(17), tp(18));
            const bool swp = tp(28) > 0.5;
            const float ig = 1.0 / (2.0 * pow(0.15 * cs, 2.0)), ca = pow(cs / 10.24, 2.0); // espessura e energia crescem com a célula (medido em Frequency 8)
            vec3 acc = vec3(0.0), core = vec3(0.0);
            for (int dI = 0; dI < 4; ++dI) {
                vec2 dir = vec2(1.0, 0.0);
                float sz = tp(12), br = tp(7);
                if (dI == 1) { dir = vec2(0.0, 1.0); sz = tp(13); br = tp(8); }
                else if (dI == 2) { dir = (swp ? vec2(1.0, -1.0) : vec2(1.0, 1.0)) * 0.70710678; sz = tp(14); br = tp(9); }
                else if (dI == 3) { dir = (swp ? vec2(1.0, 1.0) : vec2(1.0, -1.0)) * 0.70710678; sz = tp(15); br = tp(10); }
                if (br <= 0.0 || sz <= 0.0 || tp(11) <= 0.0) continue;
                const vec3 lam = max(tp(11) * sz * sch * 0.8, vec3(0.5)); // raio em linha reta até zerar em 0,8·Size·direção·canal (medido)
                const float R = max(lam.r, max(lam.g, lam.b));
                const vec2 stepv = dI < 2 ? dir * cs : dir * cs * 1.41421356;
                const int ns = int(min(R / length(stepv), 48.0));
                // anda pelas células que a linha do pixel cruza (e as vizinhas de lado): cada ponto entra uma vez
                for (int k = -48; k <= 48; ++k) {
                    if (k < -ns || k > ns) continue;
                    const vec2 cell = floor((q0 + stepv * float(k)) / cs);
                    for (int m = -1; m <= 1; ++m) {
                        const vec2 cid = cell + (dI == 0 ? vec2(0.0, float(m)) : vec2(float(m), 0.0));
                        const vec2 hs = cid + tp(2) * 7.0;
                        // gaussiana por célula (Box-Muller), média 0,175 e desvio 0,15: ~12% das células acendem no padrão e a soma por Density bate com o AE (×5,5 de 0,5 a 0,6, ×2 até 0,65)
                        const float v0 = sqrt(-2.0 * log(max(wp_hash(hs + tk0 * 3.7), 1e-6))) * cos(6.2831853 * wp_hash(hs.yx + tk0 * 3.7 + 1.3));
                        const float v1 = sqrt(-2.0 * log(max(wp_hash(hs + tk0 * 3.7 + 3.7), 1e-6))) * cos(6.2831853 * wp_hash(hs.yx + tk0 * 3.7 + 5.0));
                        const float a = 0.175 + 0.15 * clamp(mix(v0, v1, tkf), -3.0, 3.0) - thr;
                        if (a <= 0.0) continue;
                        const vec2 pp = (cid + vec2(wp_hash(hs + 9.1), wp_hash(hs.yx + 3.1))) * cs;
                        const vec2 dv = pp - q0;
                        const float t = dot(dv, dir), pe = dv.x * dir.y - dv.y * dir.x;
                        // tom da faísca: soma dos canais mantida (o brilho médio não muda com a variação); a força cresce com Variation² (medido: 0,5 dá ~¼ do espalhamento de 1)
                        const vec3 a5 = a * (cvar > 0.0 ? max(1.0 + cvar * cvar * 0.23 * cos(6.2831853 * wp_hash(hs + 17.3) - vec3(0.0, 2.0943951, 4.1887902)), vec3(0.0)) : vec3(1.0));
                        acc += br * a5 * exp(-pe * pe * ig) * max(1.0 - abs(t) / lam, 0.0) * 2.0 / lam; // energia do raio conservada: as diagonais (mais curtas) saem mais fortes
                        if (dI == 0) core += a5 * exp(-dot(dv, dv) * ig);
                    }
                }
            }
            const vec3 spk = max(tp(3) * ca * tc(4) * (kind == 53 ? 0.52 : 1.0) * (43.0 * acc + 0.15 * core), vec3(0.0));
            col = 1.0 - (1.0 - f.rgb * u.c[2].z) * (1.0 - clamp(spk, 0.0, 1.0));
            if (tp(25) > 0.0) f.a = max(f.a, clamp(max(spk.r, max(spk.g, spk.b)) * tp(25), 0.0, 1.0));
        }
        const vec3 bg = f.rgb * u.c[2].z;
        const int cb = int(u.c[2].x + 0.5);
        vec3 r = col;
        if (cb == 1) r = bg * col;
        else if (cb == 2) r = bg + col;
        else if (cb == 3) r = 1.0 - (1.0 - bg) * (1.0 - clamp(col, 0.0, 1.0));
        else if (cb == 4) r = abs(bg - col);
        else if (cb == 5) r = cp_blend(4, clamp(col, 0.0, 1.0), bg);
        float a = u.c[2].y > 0.5 ? f.a : 1.0;
        if (kind == 15) a = max(a, beam);
        o_color = fx_out(vec4(clamp(r, 0.0, 1.0) * a, a));
        return;
    }
#endif
#if STY_MODE == 30
    { // Renderizar 3 (FxClouds.cpp): nuvens — p[0].y = variante 0 Clouds, 1 ColorSmooth, 2 MultColor, 3 Psyko, 4 Vortex, 5 Perspective
        // p[1] = (célula px, esticar X, oitavas, semente); p[2] = deslocamento px (xy), centro (zw); p[3..8] = cores e variante
        vec4 f = ae_decode(textureLod(u_tex0, ae_in_uv(), 0.0));
        if (u.p[0].w < 0.5) f.a = 1.0;
        const int v = STY_KIND;
        const vec2 L = ae_layer_size(), px = ae_px();
        vec2 q = px - u.p[2].zw;
        float fade = 1.0;
        if (v == 4) { // vórtice: giro que cai com a distância, plano inclinado pela latitude
            q.y /= max(cos(u.p[6].y), 0.05);
            const float r = length(q) / L.x;
            const float ang = u.p[6].x / (r + max(u.p[6].z, 1e-3)) * 0.45 + u.p[6].w;
            q = wp_rot(q, ang);
        } else if (v == 5) { // plano visto por uma câmera: latitude 0 = de frente; negativa põe o horizonte embaixo
            // Medido no AE: com −60° o horizonte cai 58 px abaixo do centro num quadro de 256 → foco ≈ 0,39 × largura.
            const float lat = u.p[6].y, fo = 0.39 * L.x;
            const vec2 nv = (px - 0.5 * L) / fo;
            float den = cos(lat) + nv.y * sin(lat);
            den = sign(den + 1e-6) * max(abs(den), 1e-3); // além do horizonte o plano se repete espelhado, denso como no AE
            const float t = cos(lat) / den, zd = max(u.p[6].x, 0.01) * fo;
            q = vec2(nv.x * t, nv.y * t * cos(lat) - (t - 1.0) * sin(lat)) * zd;
        }
        q = (q + u.p[2].xy) / max(u.p[1].x, 1e-3);
        vec3 n3;
        const int oct = int(u.p[1].z + 0.5);
        for (int c = 0; c < 3; ++c) {
            if (c > 0 && v != 1) { n3[c] = n3[0]; continue; }
            float n = 0.0, a = 1.0;
            for (int o = 0; o < 10; ++o) {
                if (o >= oct) break;
                const float s = exp2(float(o));
                // Medido: todas as oitavas esticadas em X (riscos finos horizontais).
                const vec2 qo = vec2(q.x / max(u.p[1].y, 1e-3), q.y);
                n += a * (wp_gnoise(vec3(qo * s, u.p[1].w * 17.0 + float(o) + 41.0 * float(c))) - 0.5);
                a *= 0.5;
            }
            // Medido: soma sem normalizar, desvio 0,121·√(Σ 0,25^o) (0,121 com uma oitava, 0,141 com quatro ou mais).
            n3[c] = 0.5 + u.p[3].w * (v == 5 ? 1.18 : 1.0) * n; // a perspectiva sai 18 % mais contrastada no AE
        }
        vec3 col;
        if (v == 1) { // cores lisas: um ruído por canal
            col = n3 * u.p[4].rgb * u.p[4].w + vec3(u.p[5].w);
            col = vec3(fx_luma(col)) + u.p[5].x * (col - vec3(fx_luma(col)));
        } else if (v == 3) { // psico: bandas de cor pela fase
            col = 0.5 + 0.5 * cos(6.2831853 * (u.p[5].xyz * u.p[5].w * 1.0 * (n3.x - 0.5) + u.p[6].x));
            col = col * u.p[4].rgb * u.p[4].w + vec3(u.p[7].x);
            col = vec3(fx_luma(col)) + u.p[7].y * (col - vec3(fx_luma(col)));
        } else {
            col = u.p[5].rgb + (u.p[4].rgb * u.p[4].w - u.p[5].rgb) * n3;
            if (v == 2) { // cor multiplicada por um segundo ruído de cor
                vec3 cn;
                for (int c = 0; c < 3; ++c) {
                    const vec2 qc = (px + u.p[2].xy) / max(u.p[7].x, 1e-3) * vec2(u.p[7].y, 1.0);
                    cn[c] = wp_gnoise(vec3(qc, u.p[7].w * 19.0 + 7.0 * float(c)));
                }
                // Medido: com Quantidade 0,5 a média cai de 0,54 para 0,42 (multiplica por ~0,75).
                col *= mix(vec3(1.0), clamp(0.5 + 1.2 * (cn - 0.5), 0.0, 1.0) * u.p[8].rgb, u.p[7].z);
            }
        }
        col *= fade;
        const vec3 bg = f.rgb * u.p[8].w;
        const int cb = int(u.p[3].x + 0.5);
        vec3 r = col;
        if (cb == 1) r = bg * col;
        else if (cb == 2) r = bg + col;
        else if (cb == 3) r = 1.0 - (1.0 - bg) * (1.0 - clamp(col, 0.0, 1.0));
        else if (cb == 4) r = abs(bg - col);
        else if (cb == 5) r = cp_blend(4, clamp(col, 0.0, 1.0), bg);
        const float a = u.p[3].y > 0.5 ? f.a : 1.0;
        o_color = fx_out(vec4(clamp(r, 0.0, 1.0) * a, a));
        return;
    }
#endif
#if STY_MODE == 29
    { // FlutterCut (FxStrip.cpp): p[1].x = 0 saída, 1 entrada (u_tex1, tamanho p[10].zw), 2/3 cor p[2]; p[1].y = inverter
        const int what = int(u.p[1].x + 0.5);
        vec4 r;
        if (what == 0) r = ae_decode(textureLod(u_tex0, ae_in_uv(), 0.0));
        else if (what == 1) {
            const vec2 L = ae_layer_size(), os = max(u.p[10].zw, vec2(1.0));
            r = u.p[10].x > 0.5 ? ae_decode(textureLod(u_tex1, (ae_px() - L * 0.5 + os * 0.5) / os, 0.0)) : vec4(0.0);
        } else r = vec4(u.p[2].rgb, 1.0);
        if (u.p[1].y > 0.5) r.rgb = 1.0 - r.rgb;
        o_color = fx_out(vec4(clamp(r.rgb, 0.0, 1.0) * r.a, r.a));
        return;
    }
#endif
#if STY_MODE == 28
    { // Faixas que deslizam (FxStrip.cpp): StripSlide e StripSlideTransition
        // p[1] = (ângulo rad, largura da faixa px, deslocamento das fronteiras px, duração de cada faixa = 1/velocidade)
        // p[2] = (progresso, partida lenta, ordem 0..4, semente); p[3] = (estilo 0 sair/1 entrar/2 lado a lado, sortear tamanho, -, -)
        // u_tex1 = a outra camada (tamanho p[10].zw; p[10].x = existe)
        const vec2 L = ae_layer_size(), px = ae_px(), c = L * 0.5;
        const float ang = u.p[1].x, S = max(u.p[1].y, 0.5), D = clamp(u.p[1].w, 1e-3, 1.0);
        const vec2 q = wp_rot(px - c, ang);   // medido: 90° = faixas em pé, a primeira à direita, subindo
        const float ca = abs(cos(ang)), sa = abs(sin(ang));
        const float Lu = L.x * ca + L.y * sa, Lv = L.x * sa + L.y * ca;
        const float v = q.y - u.p[1].z;
        const float mMin = floor((-0.5 * Lv - u.p[1].z) / S) + 1.0, mMax = floor((0.5 * Lv - u.p[1].z) / S) + 1.0;
        const float m = floor(v / S) + 1.0;
        const float N = mMax - mMin + 1.0;
        const int order = int(u.p[2].z + 0.5);
        float rank, maxRank = N - 1.0;
        if (order == 1) rank = mMax - m;
        else if (order == 3 || order == 4) {
            const float j = m <= 0.0 ? -m : m - 1.0;
            rank = 2.0 * j + (m <= 0.0 ? 0.0 : 1.0);
            const float jt = -mMin, jb = mMax - 1.0;
            maxRank = max(2.0 * jt, 2.0 * jb + 1.0);
            if (order == 4) rank = maxRank - rank;
        } else if (order == 2) {
            const float h = wp_hash(vec2(m, u.p[2].w * 97.0));
            rank = 0.0;
            for (float k = mMin; k <= mMax; k += 1.0) rank += step(wp_hash(vec2(k, u.p[2].w * 97.0)), h - 1e-7);
        } else rank = m - mMin;
        const float delta = maxRank > 0.0 ? (1.0 - D) / maxRank : 0.0;
        float t = clamp((u.p[2].x - rank * delta) / D, 0.0, 1.0);
        // A mesma curva lenta medida das transições: aceleração constante até a.
        const float a = clamp(u.p[2].y, 0.0, 2.0) * 0.5;
        if (a > 1e-4) { const float vv = 1.0 / (1.0 - 0.5 * a); t = t < a ? vv * t * t / (2.0 * a) : vv * (0.5 * a + t - a); }
        const float d = min(t, 1.0) * Lu;
        const int style = int(u.p[3].x + 0.5);
        const bool has = u.p[10].x > 0.5;
        const vec2 os = max(u.p[10].zw, vec2(1.0));
        vec4 res = vec4(0.0);
        vec4 f = vec4(0.0);
        if (style != 1) { // a frente sai pela esquerda (no eixo da faixa)
            const vec2 sp = c + wp_rot(q + vec2(d, 0.0), -ang);
            if (all(greaterThanEqual(sp, vec2(0.0))) && all(lessThan(sp, L))) f = ae_decode(textureLod(u_tex0, ae_uv_of_px(sp), 0.0));
        } else f = ae_decode(textureLod(u_tex0, ae_in_uv(), 0.0));
        if (u.p[0].w < 0.5 && f.a > 0.0) f.a = 1.0;
        vec4 b = vec4(0.0);
        if (has) {
            if (style == 0) b = ae_decode(textureLod(u_tex1, (px - c + os * 0.5) / os, 0.0));
            else { // a outra entra pela direita, logo atrás
                const vec2 sp = c + wp_rot(q - vec2(Lu - d, 0.0), -ang);
                if (all(greaterThanEqual(sp, vec2(0.0))) && all(lessThan(sp, L))) b = ae_decode(textureLod(u_tex1, (sp - c + os * 0.5) / os, 0.0));
            }
        }
        // Entrar: a outra por cima; sair/lado a lado: a frente por cima.
        const vec4 top = style == 1 ? b : f, under = style == 1 ? f : b;
        const float A = top.a + under.a * (1.0 - top.a);
        res = vec4(A > 1e-5 ? (top.rgb * top.a + under.rgb * under.a * (1.0 - top.a)) / A : vec3(0.0), A);
        o_color = fx_out(vec4(clamp(res.rgb, 0.0, 1.0) * res.a, res.a));
        return;
    }
#endif
#if STY_MODE == 27
    { // DissolveGlow (FxLight.cpp): mix(frente + brilho_f, fundo + brilho_b, m); u_tex1 = fundo no plano, u_tex2/u_tex3 = brilhos crus
        // p[0].y = há fundo; p[1] = (cor × brilho da saída, m); p[2].rgb = cor × brilho da entrada
        vec4 f = ae_decode(textureLod(u_tex0, ae_in_uv(), 0.0));
        if (u.p[0].w < 0.5) f.a = 1.0;
        vec4 b = u.p[0].y > 0.5 ? ae_decode(textureLod(u_tex1, ae_in_uv(), 0.0)) : vec4(0.0);
        const vec2 uv = ae_in_uv() * u.p[5].xy + u.p[5].zw;
        const vec3 gf = textureLod(u_tex2, uv, 0.0).rgb * u.p[1].rgb;
        const vec3 gb = u.p[0].y > 0.5 ? textureLod(u_tex3, uv, 0.0).rgb * u.p[2].rgb : vec3(0.0);
        const float m = u.p[1].w;
        // Medido: o clarão entra por TELA em cada lado (cor reta), depois a mistura.
        const vec3 fs = 1.0 - (1.0 - f.rgb) * (1.0 - gf), bs = 1.0 - (1.0 - b.rgb) * (1.0 - gb);   // sem prender: a mistura vem antes do corte
        const vec4 F = vec4(mix(gf, fs, f.a) * max(f.a, 0.0), f.a), B = vec4(mix(gb, bs, b.a) * max(b.a, 0.0), b.a);
        vec4 r = mix(F, B, m);
        const float a = clamp(max(r.a, max(max(r.r, r.g), r.b)), 0.0, 1.0);
        o_color = fx_out(vec4(clamp(r.rgb, 0.0, 1.0), a));
        return;
    }
#endif
#if STY_MODE == 26
    { // Iluminação (GlowRings): canal p[1].x do anel = max(desfoque externo − interno, 0) (u_tex1, u_tex2), sobre o acumulado (u_tex3)
        const vec2 uv = ae_in_uv() * u.p[5].xy + u.p[5].zw;
        vec4 acc = u.p[1].y > 0.5 ? textureLod(u_tex3, ae_in_uv(), 0.0) : vec4(0.0);
        const int c = int(u.p[1].x + 0.5);
        acc[c] = max(textureLod(u_tex1, uv, 0.0)[c] - (u.p[1].z > 0.5 ? 0.0 : textureLod(u_tex2, uv, 0.0)[c]), 0.0); // z: só copiar o canal
        acc.a = 1.0;
        o_color = acc;
        return;
    }
#endif
#if STY_MODE == 25
    { // Iluminação: a fonte (× opacidade p[2].z) sobre o fundo (u_tex1 × p[2].w; tamanho p[10].zw)
        vec4 f = ae_decode(textureLod(u_tex0, ae_in_uv(), 0.0));
        if (u.p[0].w < 0.5) f.a = 1.0;
        const vec2 L = ae_layer_size(), os = max(u.p[10].zw, vec2(1.0));
        const vec4 b = ae_decode(textureLod(u_tex1, (ae_px() - L * 0.5 + os * 0.5) / os, 0.0));
        const float fa = f.a * u.p[2].z;
        const float a = fa + b.a * (1.0 - fa);
        const vec3 r = a > 1e-5 ? (f.rgb * fa + b.rgb * u.p[2].w * b.a * (1.0 - fa)) / a : vec3(0.0);
        o_color = fx_out(vec4(clamp(r, 0.0, 1.0) * a, a));
        return;
    }
#endif
#if STY_MODE == 22
    { // Tempo 3 (FxTime.cpp): MotionDetect — u_tex1 = a camada N quadros antes (uv = uv·p[5].xy + p[5].zw)
        // p[1] = (brilho, clarear escuros, saturação, movimento 0 tudo/1 mais claro/2 mais escuro); p[2].x = juntar (0..6), y = 1 há passado
        vec4 f = ae_decode(textureLod(u_tex0, ae_in_uv(), 0.0));
        if (u.p[0].w < 0.5) f.a = 1.0;
        const vec4 q = u.p[2].y > 0.5 ? ae_decode(textureLod(u_tex1, ae_in_uv() * u.p[5].xy + u.p[5].zw, 0.0)) : f;
        const int mv = int(u.p[1].w + 0.5);
        vec3 d = mv == 1 ? max(f.rgb - q.rgb, 0.0) : mv == 2 ? max(q.rgb - f.rgb, 0.0) : abs(f.rgb - q.rgb);
        d = d * u.p[1].x + u.p[1].y * (1.0 - d);
        d = vec3(fx_luma(d)) + u.p[1].z * (d - vec3(fx_luma(d)));
        const int cb = int(u.p[2].x + 0.5);
        vec3 r = d;
        if (cb == 1) r = f.rgb * d;
        else if (cb == 2) r = f.rgb + d;
        else if (cb == 3) r = 1.0 - (1.0 - f.rgb) * (1.0 - d);
        else if (cb == 4) r = abs(f.rgb - d);
        else if (cb == 5) r = cp_blend(4, d, f.rgb);
        else if (cb == 6) r = f.rgb - d;
        const float a = u.p[2].z > 0.5 ? f.a : 1.0;
        o_color = fx_out(vec4(clamp(r, 0.0, 1.0) * a, a));
        return;
    }
#endif
#if STY_MODE == 21
    { // Tempo 2: ganho pela média (u_tex3, 1×1): p[3].x = 0 manter luma, 1 manter cor, 2 casar luma, 3 casar cor; p[4] = nível/cor
        vec4 f = ae_decode(textureLod(u_tex0, ae_in_uv(), 0.0));
        if (u.p[0].w < 0.5) f.a = 1.0;
        const vec4 s = texelFetch(u_tex3, ivec2(0), 0);
        const int k = int(u.p[3].x + 0.5);
        vec3 g;
        if (k == 0) g = vec3(u.p[4].w / max(s.w, 1e-4));
        else if (k == 1) g = u.p[4].xyz / max(s.rgb, vec3(1e-4));
        else if (k == 2) g = vec3(s.w / max(u.p[4].w, 1e-4));
        else g = s.rgb / max(u.p[4].xyz, vec3(1e-4));
        o_color = fx_out(vec4(clamp(f.rgb * g, 0.0, 1.0) * f.a, f.a));
        return;
    }
#endif
#if STY_MODE == 18
    { // Composição (FxComposite.cpp): p[0].y = efeito; u_tex1 = outra camada
        const vec2 px = ae_px(), L = ae_layer_size();
        const int kind = STY_KIND;
        vec4 f = ae_decode(textureLod(u_tex0, ae_in_uv(), 0.0)); // reta codificada
        if (u.p[0].w < 0.5) f.a = 1.0;
        vec4 b = vec4(0.0);
        if (u.p[10].x > 0.5) { const vec2 os = max(u.p[10].zw, vec2(1.0)); b = ae_decode(textureLod(u_tex1, (px - L * 0.5 + os * 0.5) / os, 0.0)); }
        if (kind == 0) { // MathOps (as 17 operações; no modo Normal valem também para o alfa)
            if (u.p[1].y > 0.5) { const vec4 t = f; f = b; b = t; }
            const vec3 A = cp_tone(f.rgb, u.p[2]), B = cp_tone(b.rgb, u.p[3]);
            const int op = int(u.p[1].x + 0.5);
            vec3 r = cp_math(op, A, B);
            const float a = u.p[0].w < 0.5 ? 1.0 : clamp(cp_math(op, vec3(f.a), vec3(b.a)).x, 0.0, 1.0);
            r = cp_tone(clamp(r, 0.0, 1.0), u.p[4]);
            o_color = fx_out(vec4(clamp(r, 0.0, 1.0) * a, a));
            return;
        }
        if (kind == 1) { // Layer: modo de mesclagem com a frente por cima do fundo
            if (u.p[1].y > 0.5) { const vec4 t = f; f = b; b = t; }
            const int md = int(u.p[1].x + 0.5);
            vec3 F = cp_hue(cp_tone(f.rgb, u.p[2]), u.p[2].w), B = cp_hue(cp_tone(b.rgb, u.p[3]), u.p[3].w);
            float af = f.a * u.p[1].z;
            if (int(u.p[1].w + 0.5) == 2) af = u.p[1].z;
            vec3 r;
            float a;
            if (md == 1) { const bool take = wp_hash(floor(px) + 0.77) < af; r = take ? F : B; a = take ? 1.0 : b.a; }
            else {
                const vec3 m = cp_blend(md, F, B);
                // Frente por cima: onde o fundo existe, a cor mesclada; onde não, a própria frente.
                const vec3 top = mix(F, m, b.a);
                a = af + b.a * (1.0 - af);
                r = a > 1e-5 ? (top * af + B * b.a * (1.0 - af)) / a : vec3(0.0);
            }
            r = cp_hue(cp_tone(clamp(r, 0.0, 1.0), u.p[4]), u.p[4].w);
            o_color = fx_out(vec4(clamp(r, 0.0, 1.0) * a, a));
            return;
        }
        if (kind == 2) { // MatteOps: fosco suavizado (u_tex2) com o limiar deslocado para crescer/encolher; ruído na borda
            const vec4 sp = textureLod(u_tex2, ae_in_uv(), 0.0);
            float ms = u.p[1].y > 0.5 ? sp.a : fx_luma(fx_straight(sp)) * sp.a;
            if (u.p[1].z > 0.5) ms = 1.0 - ms;
            float m = smoothstep(0.0, 1.0, clamp((ms - (0.5 - 0.5 * u.p[1].x)) * 2.0 + 0.5, 0.0, 1.0));
            if (u.p[2].x > 0.0) {
                const float edge = clamp(1.0 - abs(ms - 0.5) * 2.0 * max(u.p[3].x, 1.0) / 5.0, 0.0, 1.0);
                m = clamp(m + u.p[2].x * (ds_fbm(px / max(u.p[2].y, 0.5) * vec2(u.p[3].y, 1.0), u.p[2].z, u.p[2].w + u.p[3].z * 0.37) - 0.5) * 2.0 * edge, 0.0, 1.0);
            }
            const int outMode = int(u.p[1].w + 0.5);
            vec4 r;
            if (outMode == 0) r = vec4(vec3(m), 1.0);
            else if (outMode == 3) r = vec4(vec3(m), m);
            else if (outMode == 4) { const float a = m + b.a * (1.0 - m); r = vec4(a > 1e-5 ? (f.rgb * m + b.rgb * b.a * (1.0 - m)) / a : vec3(0.0), a); }
            else r = vec4(f.rgb, m);
            o_color = fx_out(vec4(clamp(r.rgb, 0.0, 1.0) * r.a, r.a));
            return;
        }
        if (kind == 3) { // ZComp: quem está mais perto (menor profundidade, ou maior se invertido) fica por cima
            const float zb = u.p[1].w > 0.5 ? fx_luma(ae_decode(textureLod(u_tex2, (px - L * 0.5 + u.p[5].xy * 0.5) / max(u.p[5].xy, vec2(1.0)), 0.0)).rgb) : 1.0;
            const float za = u.p[1].z > 0.5 ? fx_luma(ae_decode(textureLod(u_tex3, (px - L * 0.5 + u.p[5].zw * 0.5) / max(u.p[5].zw, vec2(1.0)), 0.0)).rgb) : 0.0;
            float d = zb - za;
            if (u.p[1].y > 0.5) d = -d;
            const float w = u.p[1].x > 0.0 ? smoothstep(-u.p[1].x, u.p[1].x, d) : step(0.0, d); // 1 = A por cima
            const vec4 Ap = vec4(f.rgb * f.a, f.a), Bp = vec4(b.rgb * b.a, b.a);
            const vec4 aOver = Ap + Bp * (1.0 - Ap.a), bOver = Bp + Ap * (1.0 - Bp.a);
            o_color = fx_out(mix(bOver, aOver, w));
            return;
        }
        // 4 EdgeFlash: o brilho da frente (fosco suavizado) acende o fundo perto da borda; a frente compõe por cima
        const vec4 sp = textureLod(u_tex2, ae_in_uv(), 0.0);
        const vec3 F = cp_tone(f.rgb, u.p[2]), B = cp_tone(b.rgb, u.p[3]);
        const vec3 glowF = fx_straight(sp) * sp.a;
        const vec3 Bl = clamp(B + u.p[1].y * glowF * (1.0 - f.a), 0.0, 1.0);
        const vec3 Fl = clamp(F + u.p[1].x * B * (1.0 - sp.a) * f.a, 0.0, 1.0);
        const int outMode = int(u.p[1].z + 0.5);
        vec4 r = outMode == 0 ? vec4(Fl, f.a) : outMode == 1 ? vec4(Bl, b.a) : vec4(mix(Bl, Fl, f.a), f.a + b.a * (1.0 - f.a));
        o_color = fx_out(vec4(clamp(r.rgb, 0.0, 1.0) * r.a, r.a));
        return;
    }
#endif
#if STY_MODE == 17
    { // Estilizar 4 (FxStylize4.cpp): p[0].y = efeito; u_tex2 = fonte suavizada (codificada)
        const vec2 px = ae_px(), L = ae_layer_size();
        const int kind = STY_KIND;
        vec4 src = ae_decode(textureLod(u_tex0, ae_in_uv(), 0.0));
        if (u.p[0].w < 0.5) src.a = 1.0;
        const vec3 v = fx_straight(textureLod(u_tex2, ae_in_uv(), 0.0));
        vec3 res;
        if (kind == 0) { // meio-tom: distância ao centro da célula < 1,04(1 − luma) − 0,17
            vec2 q = wp_rot(px - 0.5 * L, u.p[1].y);
            q.x /= u.p[1].z;
            const float K = u.p[1].w;
            const int var = int(u.p[4].w + 0.5);
            const bool white = u.p[2].x > 0.5;
            #define S4_DOT(lum, sh) { \
                const vec2 f = q / u.p[1].x - u.p[2].zw - (sh); \
                const float dist = length(f - floor(f + 0.5)); \
                const float l = clamp((lum) + u.p[2].y, 0.0, 1.0); \
                float m; \
                if (var == 2) { const float r = dist * u.p[6].z / 0.70710678 + u.p[6].w; m = clamp(0.5 - K * (2.0 * abs(fract(r) - 0.5) - l), 0.0, 1.0); } \
                else m = clamp(0.5 + K * (dist - (1.04 * (white ? l : 1.0 - l) - 0.17)), 0.0, 1.0); \
                dot_ = white ? 1.0 - m : m; }
            if (var == 1) { // cor: CMY (tinta escura) ou RGB (pontos claros), cada canal com o seu deslocamento
                vec3 w;
                float dot_;
                const vec2 shs[3] = vec2[3](u.p[5].xy, u.p[5].zw, u.p[6].xy);
                for (int k = 0; k < 3; ++k) {
                    S4_DOT(v[k], shs[k])
                    w[k] = dot_;
                }
                res = w;
                res = vec3(fx_luma(res)) + u.p[3].w * (res - vec3(fx_luma(res)));
            } else {
                float dot_;
                S4_DOT(fx_luma(v), vec2(0.0))
                res = mix(u.p[4].rgb, u.p[3].rgb, dot_);
            }
        } else if (kind == 1) { // linhas: média luma^gama, forma 1 + clamp(−nitidez·sen(2π·y/P))
            const vec2 q = wp_rot(px - 0.5 * L, u.p[1].y);
            const float P = max(u.p[1].x, 1e-3);
            // Prévia reduzida: a onda é filtrada pelo texel a mais (média de dois texels), sem serrilhar; resolução cheia fica igual.
            const float wex = max(ae_texel_px() - 1.0, 0.0) / P;
            const float filt = max(cos(3.14159265 * min(wex, 0.5)), 0.0);
            const float lineNoise = (wp_hash(vec2(floor(q.y / P * u.p[5].w), u.p[6].w)) - 0.5) * u.p[5].z;
            if (u.p[2].w > 0.5) {
                // Medido: média = luma^gama; a onda vai até onde cabe entre 0 e 1 (amplitude min(m, 1 − m)).
                const float mm = clamp(pow(max(fx_luma(v), 0.0), u.p[5].x), 0.0, 1.0);
                const float t = (mm + filt * min(mm, 1.0 - mm) * clamp(-u.p[1].z * sin(6.2831853 * (q.y / P - u.p[1].w)), -1.0, 1.0)) * u.p[3].w + u.p[4].w + lineNoise;
                res = mix(u.p[4].rgb, u.p[3].rgb, t);
            } else {
                for (int k = 0; k < 3; ++k) {
                    const float mm = clamp(pow(max(v[k], 0.0), u.p[5].x), 0.0, 1.0);
                    res[k] = (mm + filt * min(mm, 1.0 - mm) * clamp(-u.p[1].z * sin(6.2831853 * (q.y / P - u.p[1].w + u.p[2][k])), -1.0, 1.0)) * u.p[3].w * u.p[3][k]
                           + u.p[4].w + lineNoise;
                }
                res = vec3(fx_luma(res)) + u.p[5].y * (res - vec3(fx_luma(res)));
            }
        } else { // grão: ruído próprio (cor por canal e cinza), muda a cada quadro
            const float seed = u.p[4].x * 37.0 + u.p[4].y * 1.618;
            vec3 n;
            for (int k = 0; k < 3; ++k) n[k] = ds_fbm(px / max(u.p[2].x * u.p[2][1 + k], 0.5), u.p[3].x, seed + float(k) * 5.3) - 0.5;
            const float bw = ds_fbm(px / max(u.p[3].z, 0.5), u.p[3].w, seed + 19.7) - 0.5;
            res = src.rgb + 2.0 * n * u.p[1].w * u.p[1].xyz + vec3(2.0 * bw * u.p[3].y);
        }
        o_color = fx_out(vec4(clamp(res, 0.0, 1.0) * src.a, src.a));
        return;
    }
#endif
#if STY_MODE == 16
    { // Estilizar 3 (FxStylize3.cpp): p[0].y = efeito
        const vec2 px = ae_px(), L = ae_layer_size();
        const int kind = STY_KIND;
        vec4 src = ae_decode(textureLod(u_tex0, ae_in_uv(), 0.0));
        if (u.p[0].w < 0.5) src.a = 1.0;
        if (kind == 0) { // relevo: Lambert com a luma suavizada (u_tex2); variações com reflexo e distorção
            const vec2 h = vec2(ae_texel_px());
            vec2 os = max(u.p[10].zw, vec2(1.0));
            #define S3_LUMA(q) fx_luma(fx_straight(textureLod(u_tex2, u.p[10].x > 0.5 ? ((q) - L * 0.5 + os * 0.5) / os : ae_uv_of_px(q), 0.0)))
            const float thr = u.p[3].w;
            const float lx1 = max(S3_LUMA(px + vec2(h.x, 0.0)) - thr, 0.0), lx0 = max(S3_LUMA(px - vec2(h.x, 0.0)) - thr, 0.0);
            const float ly1 = max(S3_LUMA(px + vec2(0.0, h.y)) - thr, 0.0), ly0 = max(S3_LUMA(px - vec2(0.0, h.y)) - thr, 0.0);
            const vec2 g = vec2(lx1 - lx0, ly1 - ly0) / (2.0 * h);
            const vec3 n = normalize(vec3(-u.p[1].w * g, 1.0));
            const vec3 Ld = u.p[1].xyz;
            const float sh = max(dot(n, Ld), 0.0);
            const int v = int(u.p[4].z + 0.5);
            vec3 base = src.rgb;
            float a = src.a;
            if (v >= 2) { // distorcer: amostra deslocada pela inclinação; vidro separa os canais
                const vec2 off = u.p[3].z * g * 80.0;
                const vec4 s0 = ae_decode(textureLod(u_tex0, ae_uv_of_px(px + off), 0.0));
                base = s0.rgb;
                a = s0.a;
                if (v == 3) {
                    base.r = ae_decode(textureLod(u_tex0, ae_uv_of_px(px + off * (1.0 + u.p[4].x)), 0.0)).r;
                    base.b = ae_decode(textureLod(u_tex0, ae_uv_of_px(px + off * (1.0 + u.p[4].y)), 0.0)).b;
                }
            }
            // As variações com reflexo normalizam a luz: o plano fica com o brilho da fonte.
            vec3 c = base * u.p[2].rgb * u.p[2].w * (v >= 1 ? sqrt(sh) : sh); // medido: no plano 0,66 = √(altura da luz)
            if (v >= 1) { // reflexo especular
                const vec3 H = normalize(Ld + vec3(0.0, 0.0, 1.0));
                c += u.p[2].rgb * u.p[3].x * pow(max(dot(n, H), 0.0), 20.0 / (u.p[3].y * u.p[3].y));
            }
            o_color = fx_out(vec4(clamp(c, 0.0, 1.0) * a, a));
            return;
        }
        if (kind == 1) { // posterizar: múltiplo do passo mais próximo (por canal, ou só a luma com a croma por cima)
            vec4 sm = textureLod(u_tex2, ae_in_uv(), 0.0);
            const vec3 v = fx_straight(sm);
            const float st = u.p[1].x, w = 0.5 * u.p[1].z;
            vec3 q;
            if (u.p[1].y > 0.5) {
                const float l = fx_luma(v), x = l / st + u.p[2].x;
                const float ql = (floor(x) + smoothstep(0.5 - w, 0.5 + w + 1e-4, fract(x)) - u.p[2].x) * st;
                q = v - vec3(l) + vec3(ql);
            } else {
                const vec3 x = v / st + u.p[2].xyz;
                q = (floor(x) + smoothstep(vec3(0.5 - w), vec3(0.5 + w + 1e-4), fract(x)) - u.p[2].xyz) * st;
            }
            q = q * u.p[3].x + u.p[3].y * (vec3(1.0) - q);
            q = vec3(fx_luma(q)) + u.p[3].z * (q - vec3(fx_luma(q)));
            o_color = fx_out(vec4(clamp(q, 0.0, 1.0) * src.a, src.a));
            return;
        }
        if (kind == 2) { // difusão: cada pixel vem de um ponto aleatório até a distância pedida
            const vec2 j = vec2(wp_hash(floor(px) + 3.7 + u.p[1].z * 0.13), wp_hash(floor(px) + 9.2 + u.p[1].z * 0.29)) - 0.5;
            bool o;
            const vec2 q = ds_wrap(px + 2.0 * j * u.p[1].xy, L, o);
            const vec4 s = o ? vec4(0.0) : ae_decode(textureLod(u_tex0, ae_uv_of_px(q), 0.0));
            o_color = fx_out(vec4(s.rgb * s.a, s.a));
            return;
        }
        // 3 neblina pela profundidade (luma ou alfa da outra camada)
        float z = 0.0;
        if (u.p[10].x > 0.5) {
            const vec2 os = max(u.p[10].zw, vec2(1.0));
            const vec4 zb = ae_decode(textureLod(u_tex1, (px - L * 0.5 + os * 0.5) / os, 0.0));
            z = u.p[2].w > 0.5 ? zb.a : fx_luma(zb.rgb);
        }
        if (u.p[1].w > 0.5) z = 1.0 - z; // perto = branco
        const float fog = u.p[1].z > 0.5 ? clamp((z - u.p[1].x) / max(u.p[1].y - u.p[1].x, 1e-4), 0.0, 1.0) : 1.0 - exp(-u.p[1].y * z * 4.0);
        const vec3 c = mix(src.rgb, u.p[2].rgb, fog);
        o_color = fx_out(vec4(clamp(c, 0.0, 1.0) * src.a, src.a));
        return;
    }
#endif
#if STY_MODE == 15
    { // transições de movimento (FxMotionTransition.cpp): p[0].y = efeito
        const vec2 px = ae_px(), L = ae_layer_size();
        const int kind = STY_KIND;
        if (kind == 0) { // SwishPan: a camada sai deslizando L × curva, o fundo entra do outro lado
            const float c = u.p[1].x, ov = u.p[1].w;
            const vec2 dir = u.p[1].yz, span = dir * L;
            const vec4 f = ds_fg_at(px + span * c, L);
            const vec4 b = ds_bg_at(px - span * (1.0 - c) * (1.0 - ov), L);
            // Onde as duas se sobrepõem, somam em tela.
            o_color = fx_out(f + b - f * b);
            return;
        }
        if (kind == 1) { // CardFlip: carta girando; frente = camada, verso = fundo (espelhado)
            const float th = u.p[1].x, f = u.p[1].z;
            vec2 d = px - 0.5 * L - u.p[2].xy;
            if (u.p[1].y > 0.5) d = d.yx;
            const float cs = cos(th), sn = sin(th);
            const float den = f * cs + d.x * sn;
            vec4 r = vec4(0.0);
            if (abs(den) > 1e-4) {
                const float x = d.x * f / den;
                const float y = d.y * (f - x * sn) / f;
                if (f - x * sn > 0.0) {
                    vec2 q = u.p[1].y > 0.5 ? vec2(y, x) : vec2(x, y);
                    const bool front = cos(th) >= 0.0;
                    if (!front) { if (u.p[1].y > 0.5) q.y = -q.y; else q.x = -q.x; }
                    const vec2 sp = q + 0.5 * L;
                    if (all(greaterThanEqual(sp, vec2(0.0))) && all(lessThanEqual(sp, L))) r = front ? ds_fg(sp) : ds_bg(sp);
                }
            }
            o_color = fx_out(r);
            return;
        }
        // Swish3D: cada camada com giro, escala, cisalhamento, deslocamento e aproximação (p[2..5]); virar/inclinar em perspectiva
        vec4 res[2];
        for (int side = 0; side < 2; ++side) {
            const vec4 a = u.p[2 + 2 * side], s = u.p[3 + 2 * side];
            const float amt = side == 0 ? u.p[7].x : u.p[7].y;
            vec2 d = px - u.p[6].xy - a.zw;
            // Virar (eixo vertical) e inclinar (eixo horizontal) em perspectiva, foco = L/(2·perspectiva).
            const float F = u.p[7].z, sw = u.p[6].z * amt, tl = u.p[6].w * amt;
            if (abs(sw) > 1e-5) { const float den = F * cos(sw) + d.x * sin(sw); d = vec2(d.x * F / den, d.y * (F - d.x * F / den * sin(sw)) / F); }
            if (abs(tl) > 1e-5) { const float den = F * cos(tl) + d.y * sin(tl); d = vec2(d.x * (F - d.y * F / den * sin(tl)) / F, d.y * F / den); }
            d = wp_rot(d, -a.y);
            d = vec2(d.x - s.z * d.y, d.y - s.w * d.x) / s.xy;
            d *= a.x;
            const vec2 q = u.p[6].xy + d;
            res[side] = side == 0 ? ds_fg_at(q, L) : ds_bg_at(q, L);
        }
        const float w = u.p[1].x;
        const int fade = int(u.p[1].z + 0.5);
        vec4 r = fade == 0 ? mix(res[0], res[1], w) : fade == 1 ? res[0] * (1.0 - w) + res[1] * (1.0 - res[0].a * (1.0 - w))
                           : res[1] * w + res[0] * (1.0 - res[1].a * w);
        r.rgb *= u.p[1].y;
        o_color = fx_out(r);
        return;
    }
#endif
#if STY_MODE == 14
    { // Renderizar 1 (FxRender.cpp): p[0].y = efeito, z = combinar, w = opacidade da entrada; p[11].x = opacidade da saída
        const vec2 px = ae_px(), L = ae_layer_size();
        const int kind = STY_KIND, comb = int(u.p[0].z + 0.5);
        vec4 src = ae_decode(textureLod(u_tex0, ae_in_uv(), 0.0));
        if (u.p[0].w < 0.5) src.a = 1.0;
        vec3 res;
        float alpha = u.p[11].x > 0.5 ? src.a : 1.0;
        if (kind <= 2) {
            vec3 g;
            float bgB;
            if (kind == 2) { // vários pontos: média ponderada 1/(d² + raio²)
                vec3 acc = vec3(0.0);
                float ws = 0.0;
                for (int i = 0; i < 6; ++i) {
                    const vec4 pt = u.p[1 + i];
                    const vec4 col = i < 3 ? u.c[i] : u.p[7 + (i - 3)];
                    if (col.a < 0.5) continue;
                    const vec2 d = px - pt.xy;
                    const float w = pt.w * pt.w / (dot(d, d) + u.p[10].y * u.p[10].y) * pt.z * pt.z;
                    acc += w * col.rgb;
                    ws += w;
                }
                g = ws > 0.0 ? acc / ws : vec3(0.0);
                bgB = u.p[10].x;
            } else {
                float t;
                if (kind == 0) {
                    const vec2 a = u.p[1].xy, d = u.p[1].zw - a;
                    t = clamp(dot(px - a, d) / max(dot(d, d), 1e-6), 0.0, 1.0);
                } else {
                    vec2 q = wp_rot(px - u.p[1].xy, u.p[5].z);
                    q /= u.p[5].xy;
                    t = clamp((length(q) - u.p[1].z) / max(u.p[1].w - u.p[1].z, 1e-4), 0.0, 1.0);
                }
                t = mix(t, 0.5 - 0.5 * cos(3.14159265 * t), u.p[4].z); // curva suave medida = cosseno
                g = mix(u.p[2].rgb, u.p[3].rgb, t) * u.p[4].x + (wp_hash(floor(px)) - 0.5) * u.p[4].y * 0.1;
                bgB = u.p[4].w;
            }
            const vec3 b = src.rgb * bgB;
            res = comb == 0 ? g : comb == 1 ? b * g : comb == 2 ? b + g : comb == 3 ? vec3(1.0) - (vec3(1.0) - b) * (vec3(1.0) - g)
                : comb == 4 ? abs(b - g) : mix(2.0 * b * g, vec3(1.0) - 2.0 * (vec3(1.0) - b) * (vec3(1.0) - g), step(0.5, b));
        } else if (kind == 3) { // grade num plano, com linhas principais a cada N
            vec2 q = px;
            if (abs(u.p[4].x) + abs(u.p[4].y) + abs(u.p[4].z) > 1e-6) {
                const float F = u.p[4].w, D = u.p[5].x;
                vec3 v = vec3(px - 0.5 * L, F);
                v.xy = wp_rot(v.xy, u.p[4].z);
                const float cl = cos(u.p[4].x), sl = sin(u.p[4].x);
                v = vec3(v.x, cl * v.y - sl * v.z, sl * v.y + cl * v.z);
                v.xy = wp_rot(v.xy, u.p[4].y);
                q = v.z > 1e-4 ? v.xy * (D / v.z) + 0.5 * L : vec2(-1e6);
            } else q = (px - 0.5 * L) * (u.p[5].x / u.p[4].w) + 0.5 * L;
            const vec2 cell = u.p[1].zw, g = (q - u.p[1].xy) / cell;
            const vec2 fr = abs(g - floor(g + 0.5)) * cell; // distância (px do plano) até a linha mais próxima
            // Medido: as linhas principais contam a partir da borda da grade (índice + caixas/2).
            const vec2 major = mod(floor(g + 0.5) + 0.5 * u.p[5].zw, u.p[2].z);
            const float wx = u.p[2].x * (abs(major.x) < 0.5 ? u.p[2].w : 1.0), wy = u.p[2].y * (abs(major.y) < 0.5 ? u.p[2].w : 1.0);
            const float m = q.x < -1e5 ? 0.0 : max(clamp(0.5 * wx - fr.x + 0.5, 0.0, 1.0), clamp(0.5 * wy - fr.y + 0.5, 0.0, 1.0)) * u.p[3].w;
            const vec3 b = src.rgb * u.p[5].y, c = u.p[3].rgb;
            if (comb == 0) res = mix(b, c, clamp(m, 0.0, 1.0));
            else if (comb == 1) res = b + c * m - 2.0 * b * c * m;
            else { res = c; alpha = clamp(m, 0.0, 1.0); }
        } else { // forma: 2n vértices (interno = p[2].z), arredondar mistura com a elipse, redemoinho gira com o raio
            vec2 q = wp_rot(px - u.p[1].xy, u.p[3].y);
            q /= u.p[2].xy;
            q = wp_rot(q, u.p[3].z);
            const float r = length(q), n = u.p[1].w, h = 3.14159265 / n;
            float th = atan(q.x, -q.y) + u.p[3].x * 3.14159265 * r / max(u.p[1].z, 1e-3);
            th = mod(th, 2.0 * h);
            const float ph = min(th, 2.0 * h - th), k = u.p[2].z;
            const float rho = k * sin(h) / (sin(ph) + k * sin(h - ph));
            const float f = mix(r / rho, r, u.p[2].w);
            // Medido: o desfoque é uma rampa suave de ± desfoque em volta da borda.
            const float bw = max(u.p[3].w, 0.5);
            const float m = smoothstep(u.p[1].z + bw, u.p[1].z - bw, f);
            const vec3 b = src.rgb * u.p[6].x, c1 = u.p[4].rgb * u.p[4].w, c0 = u.p[5].rgb + vec3(u.p[5].w);
            const vec3 sh = mix(c0, c1, m);
            if (comb == 6) res = mix(b, c1, m);
            else res = comb == 0 ? sh : comb == 1 ? b * sh : comb == 2 ? b + sh : comb == 3 ? vec3(1.0) - (vec3(1.0) - b) * (vec3(1.0) - sh)
                     : comb == 4 ? abs(b - sh) : mix(2.0 * b * sh, vec3(1.0) - 2.0 * (vec3(1.0) - b) * (vec3(1.0) - sh), step(0.5, b));
        }
        o_color = fx_out(vec4(clamp(res, 0.0, 1.0) * alpha, alpha));
        return;
    }
#endif
#if STY_MODE == 12 || STY_MODE == 13
    {
        const vec2 px = ae_px(), L = ae_layer_size();
        const int kind = STY_KIND;
        const float t = u.p[1].y;
        if (mode == 13) {
            const float e = u.p[1].z;
            const float fromK = kind == 9 ? u.p[2].z : 1.0;
            const vec4 f = ds_fg_at(ds_warp(kind, px, e * fromK, L, true), L);
            const vec4 b = ds_bg_at(ds_warp(kind, px, (1.0 - e) * u.p[3].w, L, false), L);
            o_color = fx_out(mix(f, b, e));
            return;
        }
        const vec4 fg = ds_fg(px), bg = ds_bg(px);
        vec4 r;
        if (kind == 0) { // luma: peso = clamp((t(1 + s) − p)/s); suavizar = gaussiano σ = 0,4 × valor
            float p = ds_pattern(px);
            const float sg = u.p[2].w;
            if (sg > 0.3) {
                float acc = p, wsum = 1.0;
                for (int i = 0; i < 12; ++i) {
                    const float ring = i < 8 ? 1.0 : 2.0;
                    const float ang = i < 8 ? float(i) * 0.785398 : float(i - 8) * 1.570796 + 0.785398;
                    const float w = exp(-0.5 * ring * ring);
                    acc += w * ds_pattern(px + ring * sg * vec2(cos(ang), sin(ang)));
                    wsum += w;
                }
                p = acc / wsum;
            }
            const float s = u.p[2].x;
            r = mix(fg, bg, clamp((t * (1.0 + s) - p) / s, 0.0, 1.0));
        } else if (kind == 1) { // filme
            const float g = u.p[2].x;
            r = pow(max(pow(max(fg, vec4(0.0)), vec4(g)) * (1.0 - t) + pow(max(bg, vec4(0.0)), vec4(g)) * t, vec4(0.0)), vec4(1.0 / g));
            r.a = mix(fg.a, bg.a, t);
        } else if (kind == 2) { // estática: cada pixel troca num instante aleatório (muda a cada quadro)
            r = wp_hash(floor(px) + vec2(0.618, 0.414) * u.p[1].w) < t ? bg : fg;
        } else if (kind == 3) { // salpicos: ruído de célula largura ÷ frequência
            const vec2 cs = 0.5 * vec2(u.p[2].x, u.p[2].x / u.p[2].y);
            const float n = ds_fbm(px / cs, u.p[2].z, u.p[2].w);
            const float s = max(u.p[3].x, 0.002);
            r = mix(fg, bg, clamp((t * (1.0 + s) - n) / s, 0.0, 1.0));
        } else if (kind == 4) { // difusa: pixels espalhados até a distância máxima
            const vec2 j1 = vec2(wp_hash(floor(px) + 1.3), wp_hash(floor(px) + 4.7)) - 0.5;
            const vec2 j2 = vec2(wp_hash(floor(px) + 8.1), wp_hash(floor(px) + 2.9)) - 0.5;
            const vec4 f = ds_fg_at(px + 2.0 * j1 * u.p[2].xy * t, L), b = ds_bg_at(px + 2.0 * j2 * u.p[2].xy * (1.0 - t), L);
            r = wp_hash(floor(px) + 6.6) < t ? b : f;
        } else r = mix(fg, bg, t); // 5 desfoque (as duas já desfocadas)
        o_color = fx_out(r);
        return;
    }
#endif
#if STY_MODE == 10 || STY_MODE == 11
    {
        const vec2 px = ae_px(), L = ae_layer_size();
        vec4 f = ae_decode(textureLod(u_tex0, ae_in_uv(), 0.0));
        if (u.p[0].w < 0.5) f.a = 1.0; // tudo opaco
        vec4 fg = vec4(f.rgb * f.a, f.a);
        const vec4 bg = wp_background(px);
        if (mode == 11) { o_color = fx_out(mix(bg, fg, u.p[1].x)); return; }
        const int kind = STY_KIND;
        const float t = u.p[1].y;
        const vec2 pxs = vec2(length(dFdx(px)), length(dFdy(px)));
        float d, m = 0.0;
        if (kind == 2) d = wp_clock(px, t);
        else {
            // O campo no pixel (k = 0) e nos quatro vizinhos num laço só: cinco chamadas soltas viravam cinco cópias do ruído
            // no pipeline. Inclinação pelo maior lado (nas cristas e vales dos padrões a diferença central se anula).
            const vec2 h = max(pxs, vec2(1e-3));
            float gx = 0.0, gy = 0.0;
            if (kind == 13 || kind == 14 || kind == 19) m = wp_m(kind, px, L); // corte seco: não usam a inclinação
            else [[dont_unroll]] for (int k = 0; k < 5; ++k) {
                const vec2 o = k == 1 ? vec2(h.x, 0.0) : k == 2 ? vec2(-h.x, 0.0) : k == 3 ? vec2(0.0, h.y) : k == 4 ? vec2(0.0, -h.y) : vec2(0.0);
                const float f = wp_m(kind, px + o, L);
                if (k == 0) m = f;
                else if (k < 3) gx = max(gx, abs(f - m));
                else gy = max(gy, abs(f - m));
            }
            if (kind == 19) d = m > t ? 1e4 : -1e4; // pontilhar: corte seco por célula
            else if (kind == 13 || kind == 14) {
                d = m > t ? 1e4 : -1e4;
                vec4 g = ae_decode(textureLod(u_tex0, ae_uv_of_px(wp_random_src(kind, px, L, m, t)), 0.0));
                if (u.p[0].w < 0.5) g.a = 1.0;
                fg = vec4(g.rgb * g.a, g.a);
            }
            else d = (m - t) / max(length(vec2(gx, gy) / h), 1e-6);
        }
        if (u.p[1].z > 0.5) d = -d; // entrar do fundo: o primeiro plano aparece onde m < t
        float keep = clamp(0.5 + d / max(2.0 * u.p[4].x, pxs.x), 0.0, 1.0);
        if (kind == 16) keep = clamp(0.5 + (m - t) / 0.3, 0.0, 1.0); // nuvens: troca suave pelo próprio ruído
        if (kind == 20) { // bolhas: frente larga (a largura da frente em px)
            const float sp = max(u.c[0].y - u.c[0].x, 1e-4), E = max(u.p[3].z, 1.0);
            keep = clamp(0.5 + (m - t) * (sp + E) / E, 0.0, 1.0);
        }
        if (t <= 0.0) keep = u.p[1].z > 0.5 ? 0.0 : 1.0;
        if (t >= 1.0) keep = u.p[1].z > 0.5 ? 1.0 : 0.0;
        vec4 r = mix(bg, fg, keep);
        const float w = u.p[4].y;
        if (w > 0.0 && t > 0.0 && t < 1.0) {
            // Medido: faixa centrada na troca; deslocar +1 leva 3,5 % da largura para o fundo, −1 leva 10,5 % para dentro.
            // A suavidade da faixa encolhe as duas beiras em meia suavidade.
            const float sh = u.p[4].w, bs = max(u.p[4].z, pxs.x);
            const float dc = w * (-0.07 * sh + 0.035 * sh * sh);
            const float band = clamp((0.5 * w - 0.5 * u.p[4].z - abs(d - dc)) / bs + 0.5, 0.0, 1.0) * u.p[5].w;
            r = mix(r, vec4(u.p[5].rgb, 1.0), band);
        }
        const float glow = u.p[6].x;
        if (glow > 0.0 && t > 0.0 && t < 1.0) {
            // Linha da troca desfocada: área 2,33 px por unidade de brilho, σ por canal; ruído que ferve com o tempo.
            const float nz = max(0.0, 1.0 + u.p[6].z * (2.0 * wp_noise(vec3(px / L.x * u.p[6].w, u.p[7].w)) - 1.0));
            vec3 gl;
            for (int k = 0; k < 3; ++k) {
                const float sg = max(u.p[6].y * u.p[8][k], 0.5);
                gl[k] = glow * 2.33 / (sg * 2.5066283) * exp(-d * d / (2.0 * sg * sg));
            }
            gl = clamp(gl * u.p[7].rgb * nz, 0.0, 1.0);
            const float ga = max(gl.r, max(gl.g, gl.b));
            r = vec4(r.rgb + gl - r.rgb * gl, r.a + ga - r.a * ga);
        }
        o_color = fx_out(r);
        return;
    }
#endif
#if STY_MODE <= 6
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
#endif
}
