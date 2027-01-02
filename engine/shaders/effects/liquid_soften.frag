#version 450
// Liquid Glass — desfoques do fundo. Redução por média de quatro leituras
// (modo 0) ou gaussiana separável com pares de leituras (modo 1). No campo de
// distância (modo 2) só o canal G é amaciado: o R guarda a distância nítida.
#include "../common/bindings.glsl"
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o_color;
layout(set = 0, binding = AUREA_TEX0) uniform sampler2D u_tex0;
layout(set = 0, binding = AUREA_PARAMS, std140) uniform Params {
    vec4 map;     // uv da saída -> uv da entrada
    vec4 step;    // passo em uv, sigma em texels, modo
} p;
void main() {
    vec2 uv = v_uv * p.map.xy + p.map.zw;
    if (p.step.w < 0.5) {
        vec2 s = p.step.xy;
        o_color = 0.25 * (textureLod(u_tex0, uv + vec2(-s.x, -s.y), 0.0) + textureLod(u_tex0, uv + vec2(s.x, -s.y), 0.0)
                        + textureLod(u_tex0, uv + vec2(-s.x, s.y), 0.0) + textureLod(u_tex0, uv + s, 0.0));
        return;
    }
    vec4 center = textureLod(u_tex0, uv, 0.0), sum = center;
    float k = -0.5 / max(p.step.z * p.step.z, 1e-4), total = 1.0;
    for (int i = 0; i < 7; ++i) {
        float a = float(2 * i + 1), b = a + 1.0;
        float wa = exp(k * a * a), wb = exp(k * b * b), w = wa + wb;
        if (w < 0.002) break;
        vec2 o = p.step.xy * ((a * wa + b * wb) / w);
        sum += w * (textureLod(u_tex0, uv + o, 0.0) + textureLod(u_tex0, uv - o, 0.0));
        total += 2.0 * w;
    }
    sum /= total;
    o_color = p.step.w > 1.5 ? vec4(center.x, sum.y, center.zw) : sum;
}
