#version 450
// Desfoque guiado: o brilho de outra camada escolhe quanto cada pixel borra.
#include "ae_common.glsl"
layout(set = 0, binding = AUREA_TEX1) uniform sampler2D u_tex1;   // 1/4 do máximo
layout(set = 0, binding = AUREA_TEX2) uniform sampler2D u_tex2;   // 1/2 do máximo
layout(set = 0, binding = AUREA_TEX3) uniform sampler2D u_tex3;   // máximo
layout(set = 0, binding = AUREA_TEX4) uniform sampler2D u_tex4;   // mapa

// p[0] = inverter, esticar, há mapa; p[1].xy = tamanho do mapa (px)
void main() {
    const vec2 uv = ae_in_uv(), px = ae_px(), size = ae_layer_size();
    vec4 m;
    if (u.p[0].z < 0.5) m = texture(u_tex0, uv);
    else {
        const vec2 at = u.p[0].y > 0.5 ? px / size : (px - 0.5 * size) / max(u.p[1].xy, vec2(1.0)) + 0.5;
        const vec2 in_ = step(vec2(0.0), at) * step(at, vec2(1.0));
        m = texture(u_tex4, at) * in_.x * in_.y;
    }
    float k = clamp(ae_luma(clamp(aurea_linear_to_srgb(max(m.rgb, vec3(0.0))), 0.0, 1.0)), 0.0, 1.0);
    if (u.p[0].x > 0.5) k = 1.0 - k;
    vec4 a, b;
    float t;
    if (k < 0.25)     { a = texture(u_tex0, uv); b = texture(u_tex1, uv); t = k * 4.0; }
    else if (k < 0.5) { a = texture(u_tex1, uv); b = texture(u_tex2, uv); t = (k - 0.25) * 4.0; }
    else              { a = texture(u_tex2, uv); b = texture(u_tex3, uv); t = (k - 0.5) * 2.0; }
    o_color = mix(a, b, t);
}
