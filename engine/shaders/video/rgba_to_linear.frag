#version 450
// =============================================================================
//  Aurea / shaders / video / rgba_to_linear.frag
//
//  Imagem RGBA → espaço de trabalho (linear, pré-multiplicado).
//
//  - Imagem importada: RGBA8 em sRGB, alfa reto. Enviada UMA vez; este passe
//    só roda quando a resolução de trabalho muda.
//  - Quadro de sequência de imagens (ImageSequence.hpp): RGBA8 ou RGBA16F,
//    sRGB ou linear (EXR), alfa reto, pré-multiplicado ou ignorado. Em redução
//    grande (4K no preview de 960 px), quatro amostras por pixel de saída,
//    como o vídeo (yuv_convert.glsl): sem elas a sequência cintila tocando.
// =============================================================================
#include "../common/bindings.glsl"
#include "../common/color.glsl"

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o_color;

layout(set = 0, binding = AUREA_TEX0) uniform sampler2D u_tex0;

layout(set = 0, binding = AUREA_PARAMS, std140) uniform Params {
    vec4 flags;   // x=a textura já é linear (0/1)  y=alfa já pré-multiplicado (0/1)
                  // z=ignorar o alfa (opaco, 0/1)  w=quatro amostras de redução (0/1)
    vec4 texel;   // xy=texel da fonte em uv  zw=pixel de saída em uv da fonte
} p;

vec4 straight_texel(ivec2 coord) {
    return premultiply(texelFetch(u_tex0, coord, 0));
}

vec4 bilinear_straight_alpha(vec2 uv) {
    const ivec2 size = textureSize(u_tex0, 0);
    const vec2 pos = uv * vec2(size) - 0.5;
    const vec2 base = floor(pos);
    const vec2 f = pos - base;
    const ivec2 lo = clamp(ivec2(base), ivec2(0), size - 1);
    const ivec2 hi = clamp(ivec2(base) + 1, ivec2(0), size - 1);
    return mix(mix(straight_texel(lo), straight_texel(ivec2(hi.x, lo.y)), f.x),
               mix(straight_texel(ivec2(lo.x, hi.y)), straight_texel(hi), f.x), f.y);
}

vec4 fetch(vec2 uv, bool straightAlpha) {
    // Premultiplicar ANTES de cada bilinear, inclusive nas quatro amostras
    // de redução. O RGB sob alfa zero vira um contorno repetido pelo Tile
    // se o sampler filtrar primeiro os texels de alfa reto.
    if (straightAlpha) return bilinear_straight_alpha(uv);
    const vec4 c = texture(u_tex0, uv);
    if (p.flags.z > 0.5) return vec4(c.rgb, 1.0);
    return p.flags.y > 0.5 ? c : premultiply(c);
}

void main() {
    const bool straightAlpha = p.flags.z < 0.5 && p.flags.y < 0.5 && p.texel.x > 0.0 && p.texel.y > 0.0;
    vec4 s;
    if (p.flags.w > 0.5) {
        const vec2 d = p.texel.zw * 0.25;
        const vec4 c = 0.25 * (fetch(v_uv + vec2(-d.x, -d.y), straightAlpha) + fetch(v_uv + vec2(d.x, -d.y), straightAlpha)
                             + fetch(v_uv + vec2(-d.x, d.y), straightAlpha) + fetch(v_uv + vec2(d.x, d.y), straightAlpha));
        s = unpremultiply(c);
    } else if (straightAlpha) {
        s = unpremultiply(bilinear_straight_alpha(v_uv));
    } else {
        s = texture(u_tex0, v_uv);
        if (p.flags.z > 0.5) s.a = 1.0;
        else if (p.flags.y > 0.5) s = unpremultiply(s);
    }
    // A curva sRGB vale sobre a cor reta: desfaz o alfa, decodifica, refaz.
    const vec3 lin = p.flags.x > 0.5 ? s.rgb : srgb_to_linear(s.rgb);
    o_color = premultiply(vec4(lin, s.a));
}
