#version 450
// Níveis, contraste e cor automáticos; equalizar.
#include "ae_common.glsl"
layout(set = 0, binding = AUREA_TEX1) uniform sampler2D u_tex1;   // distribuição (256x2)
layout(set = 0, binding = AUREA_TEX2) uniform sampler2D u_tex2;   // pontos (4x1)

// p[1] = modo (0 níveis, 1 contraste, 2 cor, 3 equalizar), quantidade, tons neutros, tipo do equalizar
float cdf(float v, int channel) {
    const float x = clamp(v, 0.0, 1.0) * 255.0;
    const int i = int(floor(x));
    const vec4 a = texelFetch(u_tex1, ivec2(i, 0), 0);
    const vec4 b = texelFetch(u_tex1, ivec2(min(i + 1, 255), 0), 0);
    return mix(a[channel], b[channel], fract(x));
}
/// Distribui de ponta a ponta: o nível mais escuro presente vai a 0.
float spread(float v, int channel) {
    const vec4 first = texelFetch(u_tex2, ivec2(0, 0), 0);
    const float base = cdf(first[channel], channel);
    return base > 0.999 ? v : clamp((cdf(v, channel) - base) / (1.0 - base), 0.0, 1.0);
}

void main() {
    const vec4 src = texture(u_tex0, ae_in_uv());
    const vec4 e = ae_decode(src);
    if (e.a <= 0.0) { o_color = src; return; }
    const int mode = int(u.p[1].x + 0.5);
    vec3 c = e.rgb;
    if (mode < 3) {
        const vec4 b = texelFetch(u_tex2, ivec2(0, 0), 0);
        const vec4 w = texelFetch(u_tex2, ivec2(1, 0), 0);
        const vec4 m = texelFetch(u_tex2, ivec2(2, 0), 0);
        vec3 lo = b.rgb, hi = w.rgb;
        if (mode == 1) {
            lo = vec3(min(b.r, min(b.g, b.b)));
            hi = vec3(max(w.r, max(w.g, w.b)));
        }
        const vec3 span = max(hi - lo, vec3(1.0 / 255.0));
        // Canal de um valor só não tem o que esticar.
        const vec3 flat_ = step(hi - lo, vec3(1.5 / 255.0));
        c = mix(clamp((c - lo) / span, 0.0, 1.0), c, flat_);
        if (mode == 2 && u.p[1].z > 0.5) {
            const vec3 mid = clamp(mix((m.rgb - lo) / span, m.rgb, flat_), 0.02, 0.98);
            const float target = clamp(dot(mid, vec3(1.0 / 3.0)), 0.02, 0.98);
            c = pow(c, clamp(vec3(log(target)) / log(mid), vec3(0.25), vec3(4.0)));
        }
    } else {
        const int kind = int(u.p[1].w + 0.5);
        if (kind == 0) c = vec3(spread(c.r, 0), spread(c.g, 1), spread(c.b, 2));
        else if (kind == 1) {
            const float y = ae_luma(c);
            c = clamp(c + (spread(y, 3) - y), 0.0, 1.0);
        } else c = vec3(spread(c.r, 3), spread(c.g, 3), spread(c.b, 3));
    }
    o_color = mix(src, ae_encode(c, e.a), u.p[1].y);
}
