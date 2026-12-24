#version 450
// Sombras e realces: o ganho de cada pixel vem do brilho da VIZINHANÇA.
#include "ae_common.glsl"
layout(set = 0, binding = AUREA_TEX1) uniform sampler2D u_tex1;   // vizinhança das sombras
layout(set = 0, binding = AUREA_TEX2) uniform sampler2D u_tex2;   // vizinhança dos realces
layout(set = 0, binding = AUREA_TEX3) uniform sampler2D u_tex3;   // pontos (4x1)

// p[1] = sombras, realces, automático, mistura; p[2] = largura tonal (sombras, realces),
// correção de cor, contraste dos meios-tons; p[3].x = usa os cortes
void main() {
    const vec2 uv = ae_in_uv();
    const vec4 src = texture(u_tex0, uv);
    const vec4 e = ae_decode(src);
    if (e.a <= 0.0) { o_color = src; return; }
    float up = u.p[1].x, down = u.p[1].y;
    if (u.p[1].z > 0.5) {
        const float mid = texelFetch(u_tex3, ivec2(2, 0), 0).a;
        up = clamp((0.55 - mid) * 1.6, 0.0, 0.8);
        down = clamp((mid - 0.6) * 1.6, 0.0, 0.8);
    }
    const float y = max(ae_luma(e.rgb), 1e-4);
    const float nearS = ae_luma(ae_decode(texture(u_tex1, uv)).rgb);
    const float nearH = ae_luma(ae_decode(texture(u_tex2, uv)).rgb);
    const float ws = 1.0 - smoothstep(0.0, max(u.p[2].x, 0.01), nearS);
    const float wh = smoothstep(1.0 - max(u.p[2].y, 0.01), 1.0, nearH);
    float t = y;
    t = mix(t, 1.0 - pow(1.0 - min(t, 1.0), 1.0 + 1.5 * up), min(ws * up * 1.4, 1.0));
    t = mix(t, pow(t, 1.0 + 1.5 * down), min(wh * down * 1.4, 1.0));
    const float moved = abs(t - y);
    t = clamp(0.5 + (t - 0.5) * (1.0 + u.p[2].w * (1.0 - abs(2.0 * t - 1.0))), 0.0, 1.0);
    vec3 c = e.rgb * (t / y);
    c = mix(vec3(t), c, 1.0 + u.p[2].z * min(moved * 4.0, 1.0));
    if (u.p[3].x > 0.5) {
        const float b = texelFetch(u_tex3, ivec2(0, 0), 0).a, w = texelFetch(u_tex3, ivec2(1, 0), 0).a;
        if (w - b > 1.5 / 255.0) c = (c - b) / (w - b);
    }
    o_color = mix(ae_encode(c, e.a), src, u.p[1].w);
}
