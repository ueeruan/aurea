#version 450
// Aurea / fx115_color.frag: passes de cor do lote 1.1.5 (modo em p[0].x).
#include "fx115_common.glsl"

layout(set = 0, binding = AUREA_TEX1) uniform sampler2D u_tex1;
layout(set = 0, binding = AUREA_TEX2) uniform sampler2D u_tex2;

/// Brilho e realce dos escuros: preto vira `off`, branco vira `gain`.
vec3 fx_levels(vec3 c, float gain, float off) { return c * (gain - off) + vec3(off); }

void main() {
    const int mode = int(u.p[0].x + 0.5);
    const vec2 uv = ae_in_uv();
    if (mode == 1) { // redução 2x2: pares a partir da esquerda e de BAIXO (altura ímpar sobra em cima)
        const ivec2 size = textureSize(u_tex0, 0), last = size - ivec2(1);
        const ivec2 at = ivec2(v_uv * u.p[0].yz) * 2 - ivec2(0, size.y - (size.y / 2) * 2), top = ivec2(0);
        o_color = 0.25 * (texelFetch(u_tex0, clamp(at, top, last), 0) + texelFetch(u_tex0, clamp(at + ivec2(1, 0), top, last), 0)
                        + texelFetch(u_tex0, clamp(at + ivec2(0, 1), top, last), 0) + texelFetch(u_tex0, clamp(at + ivec2(1, 1), top, last), 0));
        return;
    }
    const vec4 raw = textureLod(u_tex0, uv, 0.0);
    if (mode == 2) { // luzes acima do limiar, na cor da fonte
        const vec3 over = max(raw.rgb - u.c[0].rgb * raw.a, vec3(0.0));
        const float sum = raw.r + raw.g + raw.b;
        o_color = vec4(sum > 1e-6 ? 4.0 * raw.rgb * ((over.r + over.g + over.b) / sum) : vec3(0.0), raw.a);
        return;
    }
    const vec4 s = ae_decode(raw);
    const vec3 src = s.rgb;
    if (mode == 0) {
        o_color = vec4(src * s.a, s.a);
        // Zebras: dois valores em duas partes exatas cada (a onda amplia o erro da meia precisão).
        if (u.p[1].x > 0.5) {
            const vec2 v = u.p[1].x > 2.5 ? o_color.ba : (u.p[1].x > 1.5 ? o_color.rg : vec2(fx_luma(o_color.rgb), s.a));
            o_color = fx_split(v);
        }
        return;
    }
    const vec4 t1 = textureLod(u_tex1, uv, 0.0);
    const vec4 t2 = textureLod(u_tex2, uv, 0.0);
    vec3 c = src;
    if (mode == 3) { // DogVision: três canais viram dois grupos
        const vec3 m1 = u.c[0].rgb, m2 = u.c[1].rgb, w = u.c[2].rgb;
        const vec3 a = u.p[2].x > 0.5 ? fx_straight(t1) : src;
        const vec3 b = u.p[2].y > 0.5 ? fx_straight(t2) : src;
        c = m1 * (dot(a * w, m1) / (m1.r + m1.g + m1.b)) + m2 * (dot(b * w, m2) / (m2.r + m2.g + m2.b));
        c = mix(c, src, u.p[1].x);
        c = fx_levels(fx_saturate(c, u.p[1].z), u.p[1].y, u.p[1].w);
    } else if (mode == 4) { // VintageColor2Strip: dois filtros, dois corantes
        const float r = dot(src, u.c[0].rgb), g = dot(src, u.c[1].rgb);
        c = vec3(1.0) - (vec3(1.0) - r * u.c[2].rgb) * (vec3(1.0) - g * u.p[2].rgb);
        c = mix(src, fx_levels(fx_saturate(c, u.p[1].z), u.p[1].y, u.p[1].w), u.p[1].x);
    } else if (mode == 5) { // VintageColor3Strip: cada tira desconta as outras duas
        const vec3 h = src - 0.5 * (src.gbr + src.brg);
        c = src * (vec3(1.0) - h.gbr) * (vec3(1.0) - h.brg) * (1.0 - u.p[2].x * (1.0 - src.g));
        c = fx_saturate(mix(src, c, u.p[1].x), u.p[1].z) * (u.p[1].y * u.c[0].rgb - vec3(u.p[1].w)) + vec3(u.p[1].w);
    } else if (mode == 6 || mode == 7) { // Zebrafy (luma) e ZebrafyColor (por canal)
        vec3 v = mode == 6 ? vec3(fx_luma(src)) : src;
        if (u.p[2].x > 0.5) {
            const vec2 a = t1.rg + t1.ba, b = t2.rg + t2.ba;
            v = fx_straight(mode == 6 ? vec4(a.xxx, a.y) : vec4(a, b));
        }
        c = vec3(0.5) + 0.5 * sin(AUREA_TAU * u.p[3].xyz * (v - u.p[4].xyz));
        c = fx_saturate(c * u.c[0].rgb, u.p[1].z);
        c = c * mix(vec3(1.0), min(v * u.p[2].z, vec3(1.0)), u.p[2].y) + vec3(u.p[1].w);
        c = mix(c, src, u.p[1].x);
    } else if (mode == 8) { // BandPass: diferença de dois desfoques
        const vec3 a = u.p[2].x > 0.5 ? fx_straight(t1) : src;
        const vec3 b = u.p[2].y > 0.5 ? fx_straight(t2) : src;
        c = fx_saturate(a - b, u.p[1].z) * u.p[1].y + vec3(u.p[1].w);
    } else if (mode == 9) { // GlowOrthicon: halo escuro em volta das luzes
        const vec3 dark = max(t1.rgb - u.p[1].y * t2.rgb, vec3(0.0)) * u.c[1].rgb * u.p[1].x;
        o_color = fx_out(vec4(max(src * s.a - dark, vec3(0.0)), s.a));
        return;
    } else if (mode == 10) { // EdgeColorize: uma cor para cada lado
        const vec2 g = vec2(t1.r * u.p[1].x + t1.g * u.p[1].y, t1.g * u.p[1].x - t1.r * u.p[1].y) * u.p[1].z;
        const vec4 m = max(vec4(g.y, -g.x, -g.y, g.x), vec4(0.0)); // cima, direita, baixo, esquerda
        c = u.c[0].rgb * (1.0 - (m.x + m.y + m.z + m.w))
          + m.x * u.c[1].rgb + m.y * u.c[2].rgb + m.z * u.p[2].rgb + m.w * u.p[3].rgb;
    } else { // 11 EdgesInDirection, 12 EdgeDetectDouble
        c = mode == 11 && u.p[1].x > 0.5 ? abs(t1.rgb) : t1.rgb;
        c = fx_saturate(c, u.p[1].z) + u.c[0].rgb;
    }
    o_color = ae_encode(c, s.a);
}
