#version 450
// =============================================================================
//  Aurea / shaders / scene3d / post / glass_backdrop.frag
//
//  Os níveis do fundo que o vidro desvia: modo 0 copia (e monta o atlas), modo 1
//  reduz pela metade com um desfoque de 13 leituras (Jimenez, 2014), modo 2 soma
//  à cena as camadas 2D, que o passe grava já na cor de exibição.
// =============================================================================
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o_color;

#include "../../common/bindings.glsl"
#include "../common/hdr.glsl"
layout(set = 0, binding = AUREA_TEX0) uniform sampler2D t_src;
layout(set = 0, binding = AUREA_TEX1) uniform sampler2D t_display;
layout(set = 0, binding = AUREA_PARAMS, std140) uniform Params {
    vec4 cfg;   // x = modo, yz = 1/tamanho da fonte
} p;

void main() {
    if (p.cfg.x < 0.5) {
        o_color = textureLod(t_src, v_uv, 0.0);
        return;
    }
    if (p.cfg.x > 1.5) {
        vec4 scene = textureLod(t_src, v_uv, 0.0);
        vec3 shown = textureLod(t_display, v_uv, 0.0).rgb;
        o_color = vec4(aurea_hdr_encode(aurea_hdr_decode(scene.rgb) + pow(max(shown, vec3(0.0)), vec3(2.2))), scene.a);
        return;
    }
    vec2 t = p.cfg.yz;
    vec4 sum = textureLod(t_src, v_uv, 0.0) * 0.125;
    for (int k = 0; k < 4; ++k) {
        vec2 o = vec2((k & 1) == 0 ? -1.0 : 1.0, k < 2 ? -1.0 : 1.0);
        vec2 e = k == 0 ? vec2(-2.0, 0.0) : k == 1 ? vec2(2.0, 0.0) : k == 2 ? vec2(0.0, -2.0) : vec2(0.0, 2.0);
        sum += textureLod(t_src, v_uv + o * t, 0.0) * 0.125;
        sum += textureLod(t_src, v_uv + 2.0 * o * t, 0.0) * 0.03125;
        sum += textureLod(t_src, v_uv + e * t, 0.0) * 0.0625;
    }
    o_color = sum;
}
