#version 450
// =============================================================================
//  Aurea / shaders / effects / bend_arc.frag
//
//  Bend (2.0.0): curva a camada num arco. Dentro do alcance, a linha do meio vira
//  um arco de círculo com o ângulo pedido; fora dele a camada segue reta, na
//  direção em que o arco terminou. Tudo em pixels da camada.
// =============================================================================
#include "../common/bindings.glsl"

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o_color;

layout(set = 0, binding = AUREA_TEX0) uniform sampler2D u_tex0;

layout(set = 0, binding = AUREA_PARAMS, std140) uniform Params {
    vec4 outRect;    // região da saída (px da camada)
    vec4 inRect;     // região da entrada (px da camada)
    vec4 center;     // xy = centro, zw = direção do comprimento (unitária)
    vec4 arc;        // x = ângulo total (rad), y = comprimento curvado (px), z = mistura
    vec4 p2;
    vec4 footprint;  // xy = px da camada por texel da saída
    vec4 color;
} p;

vec4 source_at(vec2 local) {
    const vec2 axis = p.center.zw, side = vec2(-axis.y, axis.x);
    const vec2 point = p.center.xy + axis * local.x + side * local.y;
    return textureLod(u_tex0, (point - p.inRect.xy) / p.inRect.zw, 0.0);
}

void main() {
    const vec2 point = p.outRect.xy + v_uv * p.outRect.zw;
    const vec2 axis = p.center.zw, side = vec2(-axis.y, axis.x);
    const vec2 rel = point - p.center.xy;
    const vec2 q = vec2(dot(rel, axis), dot(rel, side));
    const float angle = p.arc.x, halfLength = 0.5 * p.arc.y;
    const float radius = p.arc.y / angle;            // com sinal: o lado para onde curva
    const float sgn = radius < 0.0 ? -1.0 : 1.0;
    const vec2 fromHub = vec2(q.x, radius - q.y);
    const float dist = length(fromHub);
    const float theta = atan(sgn * fromHub.x, sgn * fromHub.y);

    // O arco. `t` sai sem subtrair dois números grandes (curva quase reta = raio enorme).
    vec4 bent = vec4(0.0);
    const float halfAngle = 0.5 * abs(angle);
    if (abs(theta) <= halfAngle) {
        const float t = (2.0 * radius * q.y - dot(q, q)) / (radius + sgn * dist);
        const float s = theta * radius;
        // Do lado de dentro a imagem encolhe: mais leituras ao longo do comprimento.
        const float squeeze = abs(radius) / max(dist, 1e-3);
        const float foot = max(p.footprint.x, p.footprint.y);
        const int taps = clamp(int(ceil(squeeze - 0.25)), 1, 12);
        const float width = min(squeeze, 64.0) * foot;
        for (int i = 0; i < taps; ++i) {
            const float o = ((float(i) + 0.5) / float(taps) - 0.5) * width;
            bent += source_at(vec2(clamp(s + o, -halfLength, halfLength), t));
        }
        bent /= float(taps);
    }
    // As duas pontas retas: por baixo do arco quando a volta passa por cima delas.
    for (int i = 0; i < 2; ++i) {
        const float e = i == 0 ? 1.0 : -1.0;
        const float a = e * 0.5 * angle, c = cos(a), s = sin(a);
        const vec2 d = q - vec2(radius * s, radius * (1.0 - c));
        const float along = dot(d, vec2(c, s));
        if (along * e <= 0.0) continue;
        bent += source_at(vec2(along + e * halfLength, dot(d, vec2(-s, c)))) * (1.0 - bent.a);
    }
    o_color = mix(source_at(q), bent, p.arc.z);
}
