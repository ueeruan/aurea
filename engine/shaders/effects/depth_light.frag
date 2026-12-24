#version 450
// =============================================================================
//  Aurea / shaders / effects / depth_light.frag
//
//  Luz 3D (IA) — 1.1.6 "Cena 3D". Reilumina a foto ou o vídeo como uma malha
//  3D de verdade (o relevo do mapa de profundidade, como o Mir 3 no After
//  Effects ou o Displace + Point Light do Blender): a cena fica no escuro e
//  uma luz pontual EM 3D (x, y e distância) acende só o que está perto dela.
//    * normal da superfície pela profundidade da IA (duas escalas) + detalhe
//      fino tirado da textura da própria imagem;
//    * difusa Lambert com queda pela distância 3D até a luz;
//    * reflexo especular Blinn-Phong com Fresnel;
//    * sombra projetada: o raio do ponto até a luz anda sobre o relevo e o que
//      fica acima dele bloqueia (penumbra pela folga);
//    * oclusão de ambiente nos cantos (vales do relevo);
//    * contraluz quando a luz passa atrás do sujeito;
//    * halo da lâmpada no ar, escondido quando ela está atrás de algo;
//    * segunda luz opcional (cor de recorte).
//  u_tex1 = disparidade 256² (R, maior = perto), limites em p3.zw.
// =============================================================================
#include "../common/bindings.glsl"
#include "common.glsl"

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o_color;

layout(set = 0, binding = AUREA_TEX0) uniform sampler2D u_tex0;   // a camada
layout(set = 0, binding = AUREA_TEX1) uniform sampler2D u_tex1;   // a disparidade 256²

layout(set = 0, binding = AUREA_PARAMS, std140) uniform Params {
    vec4 uvMap;
    vec4 texel;
    vec4 l1;      // luz 1: px da camada xy, perto (z, 0 fundo .. 1 frente), intensidade
    vec4 c1;      // cor da luz 1 (linear), w = alcance (px)
    vec4 l2;      // luz 2: xy, perto, intensidade (0 = desligada)
    vec4 c2;      // cor da luz 2, w = alcance (px)
    vec4 p2;      // região da imagem (px da camada)
    vec4 p3;      // tamanho natural do mapa (px) xy, lo, hi
    vec4 amb;     // cor do ambiente × quantidade (linear), w = oclusão (0..1)
    vec4 surf;    // relevo (px de altura no perto = 1), especular, brilho (expoente), detalhe da textura
    vec4 shade;   // sombras (0..1), suavidade (0..1), contraluz (0..1), passos da sombra
    vec4 halo;    // halo (0..1), tamanho do halo (px), só a luz, 1 = há mapa
    vec4 flags;   // inverter profundidade, 1 = mapa de outra camada, -, -
    vec4 lines;   // mapa de outra camada: linhas (x, y) do ponto → px da fonte
    vec4 offset;  // xy = deslocamento das linhas
} p;

vec2 layer_px(vec2 uv) { return p.p2.xy + uv * p.p2.zw; }

float hash12(vec2 q) {
    vec3 a = fract(vec3(q.xyx) * 0.1031);
    a += dot(a, a.yzx + 33.33);
    return fract((a.x + a.y) * a.z);
}

/// Quão perto (0 longe .. 1 perto) está o que a camada mostra no px.
float near_at(vec2 px) {
    if (p.halo.w < 0.5) return 0.5;
    if (p.flags.y > 0.5) px = vec2(dot(p.lines.xy, px) + p.offset.x, dot(p.lines.zw, px) + p.offset.y);
    vec2 uv = clamp(px / max(p.p3.xy, vec2(1.0)), vec2(0.0), vec2(1.0));
    float d = texture(u_tex1, uv).r;
    float n = clamp((d - p.p3.z) / max(p.p3.w - p.p3.z, 1e-5), 0.0, 1.0);
    return p.flags.x > 0.5 ? 1.0 - n : n;
}

float luma_at(vec2 uv) {
    vec4 c = unpremultiply(texture(u_tex0, clamp(uv, vec2(0.0), vec2(1.0)) * p.uvMap.xy + p.uvMap.zw));
    return aurea_luma(c.rgb) * c.a;
}

/// Normal da malha (z para a câmera). O mapa é 256²: a derivada em duas
/// escalas tira o degrau sem perder a forma; o detalhe vem da textura.
vec3 surface_normal(vec2 px, float h) {
    float e1 = max(max(p.p3.x, p.p3.y) / 256.0 * 1.5, 1.0);
    float e2 = e1 * 3.0;
    vec2 g1 = vec2(near_at(px + vec2(e1, 0.0)) - near_at(px - vec2(e1, 0.0)),
                   near_at(px + vec2(0.0, e1)) - near_at(px - vec2(0.0, e1))) / (2.0 * e1);
    vec2 g2 = vec2(near_at(px + vec2(e2, 0.0)) - near_at(px - vec2(e2, 0.0)),
                   near_at(px + vec2(0.0, e2)) - near_at(px - vec2(0.0, e2))) / (2.0 * e2);
    vec2 g = mix(g2, g1, 0.45) * h;
    if (p.surf.w > 0.0) {
        // Detalhe fino (bump pela luminância): dobras da roupa, fios, poros.
        vec2 t = p.texel.xy * 1.5;
        vec2 gb = vec2(luma_at(v_uv + vec2(t.x, 0.0)) - luma_at(v_uv - vec2(t.x, 0.0)),
                       luma_at(v_uv + vec2(0.0, t.y)) - luma_at(v_uv - vec2(0.0, t.y)));
        g += gb * p.surf.w * 2.2;
    }
    return normalize(vec3(-g, 1.0));
}

/// Sombra projetada: o raio sai do ponto da malha e anda até a luz; o relevo
/// acima do raio bloqueia. Folga pequena = penumbra (luz de área).
float cast_shadow(vec3 P, vec3 L, float h, float steps, float jitter) {
    if (p.shade.x <= 0.0 || p.halo.w < 0.5) return 1.0;
    float lit = 1.0;
    float soft = mix(0.004, 0.06, p.shade.y) * h + 1.0;
    int n = int(clamp(steps, 4.0, 48.0));
    for (int i = 1; i <= 48; ++i) {
        if (i > n) break;
        float t = (float(i) - 0.5 + jitter) / float(n + 1);
        vec3 q = mix(P, L, t);
        float above = near_at(q.xy) * h - q.z;           // relevo acima do raio
        float block = smoothstep(0.0, soft, above - 0.012 * h);
        lit = min(lit, 1.0 - block * (1.0 - t * 0.35));   // perto da luz pesa menos
        if (lit < 0.02) break;
    }
    return mix(1.0, lit, p.shade.x);
}

/// Oclusão de ambiente pelo relevo: um vale (vizinhos mais à frente) recebe
/// menos luz do ambiente.
float ambient_occlusion(vec2 px, float near) {
    if (p.amb.w <= 0.0 || p.halo.w < 0.5) return 1.0;
    float r = 0.018 * length(p.p2.zw);
    float sum = 0.0;
    for (int i = 0; i < 8; ++i) {
        float a = float(i) * 0.7854 + 0.3;
        vec2 d = vec2(cos(a), sin(a));
        sum += max(near_at(px + d * r) - near, 0.0) + 0.6 * max(near_at(px + d * r * 2.6) - near, 0.0);
    }
    return 1.0 - p.amb.w * clamp(sum * 0.55, 0.0, 0.85);
}

struct Lit { vec3 diffuse; vec3 spec; vec3 rim; };

Lit shade_light(vec4 L, vec4 C, vec2 px, float near, vec3 n, float h, float steps, float jitter) {
    Lit r;
    r.diffuse = vec3(0.0); r.spec = vec3(0.0); r.rim = vec3(0.0);
    if (L.w <= 0.0) return r;
    vec3 P = vec3(px, near * h);
    vec3 Lp = vec3(L.xy, L.z * h);
    vec3 l = Lp - P;
    float dl = length(l);
    vec3 ld = l / max(dl, 1e-3);
    float att = 1.0 / (1.0 + (dl * dl) / max(C.w * C.w, 1.0));
    att *= smoothstep(C.w * 3.2, C.w * 1.2, dl);          // some no alcance
    float ndl = max((dot(n, ld) + 0.08) / 1.08, 0.0);
    float sh = ndl > 0.0 ? cast_shadow(P, Lp, h, steps, jitter) : 0.0;
    float k = L.w * att;
    r.diffuse = C.rgb * (ndl * sh * k);
    // Blinn-Phong com Fresnel (Schlick): o brilho molhado da pele e do metal.
    vec3 hv = normalize(ld + vec3(0.0, 0.0, 1.0));
    float ndh = max(dot(n, hv), 0.0);
    float fres = 0.04 + 0.96 * pow(1.0 - clamp(dot(hv, vec3(0.0, 0.0, 1.0)), 0.0, 1.0), 5.0);
    float norm = (p.surf.z + 8.0) / 25.0;
    r.spec = C.rgb * (pow(ndh, p.surf.z) * norm * (0.6 + 1.2 * fres) * p.surf.y * sh * k * step(0.0, dot(n, ld)));
    // Contraluz: a luz atrás do sujeito acende a borda virada para ela.
    if (p.shade.z > 0.0 && L.z < near + 0.05) {
        vec2 towards = normalize(ld.xy + vec2(1e-5));
        float reach = 0.012 * length(p.p2.zw);
        float drop = max(near - near_at(px + towards * reach), near - near_at(px + towards * reach * 2.4));
        float rim = smoothstep(0.05, 0.25, drop) * smoothstep(-0.2, 0.3, near - L.z);
        r.rim = C.rgb * rim * k * p.shade.z * 1.6;
    }
    return r;
}

/// Halo da lâmpada no ar (como a luz do Optical Flares sobre o Point Light):
/// some atrás do que está na frente dela.
vec3 halo_of(vec4 L, vec4 C, vec2 px) {
    if (L.w <= 0.0 || p.halo.x <= 0.0) return vec3(0.0);
    float size = max(p.halo.y, 1.0);
    float d = length(px - L.xy);
    float g = exp(-(d * d) / (0.16 * size * size)) * 1.2 + exp(-d / (size * 1.6)) * 0.3;
    float hidden = p.halo.w > 0.5 ? smoothstep(0.02, 0.12, near_at(L.xy) - L.z) : 0.0;
    return C.rgb * g * p.halo.x * L.w * 0.5 * (1.0 - hidden * 0.92);
}

vec3 soft_knee(vec3 x) {
    const float k = 0.8;
    vec3 over = max(x - k, vec3(0.0));
    return min(x, vec3(k)) + (1.0 - k) * (1.0 - exp(-over / (1.0 - k)));
}

void main() {
    const vec4 base = texture(u_tex0, v_uv * p.uvMap.xy + p.uvMap.zw);
    const vec4 c = unpremultiply(base);
    const vec2 px = layer_px(v_uv);
    const float near = near_at(px);
    const float h = p.surf.x;
    const vec3 n = surface_normal(px, h);
    const float jitter = hash12(gl_FragCoord.xy);

    Lit a = shade_light(p.l1, p.c1, px, near, n, h, p.shade.w, jitter);
    Lit b = shade_light(p.l2, p.c2, px, near, n, h, max(p.shade.w * 0.5, 6.0), jitter);
    const float ao = ambient_occlusion(px, near);

    vec3 albedo = max(c.rgb, vec3(0.0));
    vec3 ambient = p.amb.rgb * ao;
    vec3 direct = a.diffuse + b.diffuse;
    vec3 spec = a.spec + b.spec;
    vec3 rim = (a.rim + b.rim) * (albedo * 0.9 + vec3(0.12));
    vec3 air = halo_of(p.l1, p.c1, px) + halo_of(p.l2, p.c2, px);

    if (p.halo.z > 0.5) {
        // Só a luz: o que a luz acrescenta, para somar (Adicionar/Tela) por cima.
        vec3 only = albedo * direct + spec + rim;
        only = only * c.a + air;
        o_color = vec4(soft_knee(only), clamp(max(aurea_luma(only), c.a * 0.0), 0.0, 1.0));
        return;
    }
    vec3 lit = albedo * (ambient + direct) + spec + rim;
    lit = soft_knee(lit);
    // Halo no ar por cima (premultiplicado pela camada: some fora dela).
    vec3 outc = lit * c.a + air * max(c.a, 0.0);
    o_color = vec4(outc, base.a);
}
