#version 450
// Ondas de rádio: formas que nascem num ponto, crescem e somem.
#include "ae_common.glsl"
layout(set = 0, binding = AUREA_TEX1) uniform sampler2D u_tex1;   // 3 x ondas (RGBA32F)

// p[0] = ondas, perfil, fundo (0 sobre a camada, 1 transparente)
// Linha i: (centro.xy, raio, giro), cor (reta, com a opacidade), (largura, lados, estrela, curva)
float shape_distance(vec2 d, float radius, float turn, vec3 form) {
    const float r = length(d);
    const float circle = r - radius;
    if (form.x > 63.5) return circle;
    const float half_ = 3.14159265 / max(form.x, 3.0);
    const float a = abs(mod(atan(d.y, d.x) - turn + half_, 2.0 * half_) - half_);
    const vec2 q = r * vec2(cos(a), sin(a));
    const vec2 v0 = vec2(radius, 0.0);
    const vec2 v1 = radius * cos(half_) * (1.0 + form.y) * vec2(cos(half_), sin(half_));
    const vec2 e = v1 - v0, w = q - v0;
    const vec2 n = w - e * clamp(dot(w, e) / max(dot(e, e), 1e-6), 0.0, 1.0);
    const float s = e.x * w.y - e.y * w.x;
    return mix((s > 0.0 ? -1.0 : 1.0) * length(n), circle, form.z);
}

void main() {
    const vec2 px = ae_px();
    const float aa = 0.75 * ae_texel_px();
    const int count = int(u.p[0].x + 0.5), profile = int(u.p[0].y + 0.5);
    vec4 acc = vec4(0.0);
    for (int i = 0; i < count; ++i) {
        const vec4 g = texelFetch(u_tex1, ivec2(0, i), 0);
        const vec4 f = texelFetch(u_tex1, ivec2(2, i), 0);
        const vec2 d = px - g.xy;
        const float half_ = 0.5 * f.x;
        const float dist = abs(shape_distance(d, g.z, g.w, f.yzw));
        if (dist > half_ + aa) continue;
        const float x = clamp(dist / max(half_, 1e-3), 0.0, 1.0);
        float k = 1.0 - smoothstep(half_ - aa, half_ + aa, dist);
        if (profile == 1) k *= 1.0 - x;                         // triângulo
        else if (profile == 2) k *= exp(-4.5 * x * x);          // gaussiano
        else if (profile == 3) k *= 0.5 + 0.5 * cos(3.14159265 * x); // seno
        const vec4 c = texelFetch(u_tex1, ivec2(1, i), 0);
        k *= c.a;
        acc = vec4(c.rgb * k, k) + acc * (1.0 - k);
    }
    const vec4 src = texture(u_tex0, ae_in_uv());
    o_color = u.p[0].z > 0.5 ? acc : acc + src * (1.0 - acc.a);
}
