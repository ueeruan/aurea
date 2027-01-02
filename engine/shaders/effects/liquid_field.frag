#version 450
// Liquid Glass — campo de distância de uma forma qualquer (máscara, texto),
// por saltos. Cada texel guarda o VETOR até a borda mais próxima, em texels:
// meia precisão basta porque o vetor é curto. Modos: 0 semente pela cobertura,
// 1 salto, 2 distância com sinal (px da camada), 3 semente pela distância
// crescida (o fechamento que junta formas vizinhas), 4 distância do fechamento.
#include "../common/bindings.glsl"
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o_color;
layout(set = 0, binding = AUREA_TEX0) uniform sampler2D u_tex0;
layout(set = 0, binding = AUREA_PARAMS, std140) uniform Params {
    vec4 size;    // texels e 1/texels do campo
    vec4 mode;    // modo, salto, limite (texels), px da camada por texel
    vec4 region;  // px da camada
    vec4 maskX;   // px da camada -> uv da forma
    vec4 maskY;
    vec4 pick;    // canal da cobertura
    vec4 grow;    // quanto cresce (px da camada)
} p;
const float kFar = 512.0;
float cover(vec2 uv) {
    vec2 q = p.region.xy + uv * p.region.zw;
    vec2 m = vec2(dot(p.maskX.xyz, vec3(q, 1.0)), dot(p.maskY.xyz, vec3(q, 1.0)));
    vec2 ok = step(vec2(0.0), m) * step(m, vec2(1.0));
    return clamp(dot(textureLod(u_tex0, m, 0.0), p.pick), 0.0, 1.0) * ok.x * ok.y;
}
float amount(vec2 uv) {
    if (p.mode.x > 2.5) {
        float d = textureLod(u_tex0, clamp(uv, p.size.zw * 0.5, 1.0 - p.size.zw * 0.5), 0.0).x;
        return clamp(0.5 - (d - p.grow.x) / p.mode.w, 0.0, 1.0);
    }
    vec2 s = 0.25 * p.size.zw;
    return 0.25 * (cover(uv + vec2(-s.x, -s.y)) + cover(uv + vec2(s.x, -s.y)) + cover(uv + vec2(-s.x, s.y)) + cover(uv + s));
}
void main() {
    int mode = int(p.mode.x + 0.5);
    vec2 px = p.size.zw;
    if (mode == 1) {
        vec4 best = textureLod(u_tex0, v_uv, 0.0);
        float len = dot(best.xy, best.xy);
        for (int y = -1; y <= 1; ++y) for (int x = -1; x <= 1; ++x) {
            if (x == 0 && y == 0) continue;
            vec2 o = vec2(x, y) * p.mode.y, uv = v_uv + o * px;
            if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) continue;
            vec2 c = textureLod(u_tex0, uv, 0.0).xy + o;
            float l = dot(c, c);
            if (l < len) { len = l; best.xy = c; }
        }
        o_color = best;
        return;
    }
    if (mode == 2 || mode == 4) {
        vec4 s = textureLod(u_tex0, v_uv, 0.0);
        float d = min(length(s.xy), p.mode.z) * (s.z > 0.5 ? -1.0 : 1.0) * p.mode.w + (mode == 4 ? p.grow.x : 0.0);
        o_color = vec4(d, d, 0.0, 1.0);
        return;
    }
    float a = amount(v_uv);
    float l = amount(v_uv - vec2(px.x, 0.0)), r = amount(v_uv + vec2(px.x, 0.0));
    float t = amount(v_uv - vec2(0.0, px.y)), b = amount(v_uv + vec2(0.0, px.y));
    vec2 off = vec2(kFar);
    bool in0 = a > 0.5;
    if ((l > 0.5) != in0 || (r > 0.5) != in0 || (t > 0.5) != in0 || (b > 0.5) != in0) {
        vec2 g = 0.5 * vec2(r - l, b - t);
        float n = dot(g, g);
        off = n > 1e-4 ? clamp((0.5 - a) * g / n, vec2(-1.0), vec2(1.0)) : vec2(0.0);
    }
    o_color = vec4(off, a, 1.0);
}
