#version 450
// Pincel: cápsulas entre amostras do traço, em blocos com caixa.
#include "ae_common.glsl"
layout(set = 0, binding = AUREA_TEX1) uniform sampler2D u_tex1;   // 35 x blocos (RGBA32F)

// p[0] = blocos, estilo (0 sobre, 1 transparente, 2 revelar), pontos soltos
// Bloco: caixa; 17 x (xy, raio, dureza); 17 x cor reta com opacidade (alfa < 0 = não liga ao próximo)
const int kDabs = 16;

float coverage(float dist, float radius, float hard, float aa) {
    const float r = max(radius, 0.01);
    const float inner = min(r * hard, r - aa);
    return 1.0 - smoothstep(max(inner, -aa), r + aa, dist);
}

void main() {
    const vec2 px = ae_px();
    const float aa = 0.75 * ae_texel_px();
    const int blocks = int(u.p[0].x + 0.5);
    const bool dots = u.p[0].z > 0.5;
    float best = 0.0;
    vec3 color = vec3(0.0);
    for (int b = 0; b < blocks; ++b) {
        const vec4 box = texelFetch(u_tex1, ivec2(0, b), 0);
        if (any(lessThan(px, box.xy - aa)) || any(greaterThan(px, box.zw + aa))) continue;
        vec4 a = texelFetch(u_tex1, ivec2(1, b), 0);
        for (int i = 0; i < kDabs; ++i) {
            const vec4 n = texelFetch(u_tex1, ivec2(2 + i, b), 0);
            const vec4 c = texelFetch(u_tex1, ivec2(18 + i, b), 0);
            float t = 0.0;
            const vec2 e = n.xy - a.xy;
            if (!dots && c.a >= 0.0) t = clamp(dot(px - a.xy, e) / max(dot(e, e), 1e-6), 0.0, 1.0);
            const vec4 m = mix(a, n, t);
            const float k = coverage(length(px - m.xy), m.z, m.w, aa) * min(abs(c.a), 1.0);
            // O traço mais novo fica por cima quando empata.
            if (k > 0.0 && k >= best - 0.002) { best = max(best, k); color = c.rgb; }
            a = n;
        }
    }
    const vec4 src = texture(u_tex0, ae_in_uv());
    const int style = int(u.p[0].y + 0.5);
    const vec4 ink = vec4(color * best, best);
    if (style == 1) o_color = ink;
    else if (style == 2) o_color = src * best;
    else o_color = ink + src * (1.0 - best);
}
