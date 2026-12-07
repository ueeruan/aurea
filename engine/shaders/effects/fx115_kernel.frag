#version 450
// Aurea / fx115_kernel.frag: convolução separável do lote 1.1.5.
// O núcleo (três caixas ímpares seguidas) e a derivada dele chegam prontos do
// C++. As bordas refletem (amostrador espelhado). A derivada dobra no primeiro
// e no último texel, como a referência medida.
#include "../common/bindings.glsl"

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o_color;

layout(set = 0, binding = AUREA_TEX0) uniform sampler2D u_tex0;
layout(set = 0, binding = AUREA_TEX1) uniform sampler2D u_tex1;

layout(set = 0, binding = AUREA_PARAMS, std140) uniform Params {
    vec4 dir;      // xy = passo em uv, z = peso central, w = leituras de cada lado
    vec4 mode;     // x = modo, y = ganho, z = dobrar na borda, w = limiar
    vec4 size;     // xy = texels, zw = direção da luz
    vec4 tap[128]; // x = distância, y = peso, z = peso da derivada
} u;

const vec3 kLuma = vec3(0.3125, 0.5, 0.1875);

/// Parte grossa + resto: a derivada de um luma em meia precisão sai em degraus.
vec2 fx_part(float v) { const float hi = floor(v * 1024.0) / 1024.0; return vec2(hi, v - hi); }

// 0 desfoque | 1 derivada | 2 luma: (derivada, desfoque em duas partes) | 3 luma: campo (x, y)
// 4 força do gradiente por canal | 5 gradiente na direção da luz
// 6 desfoque de dois valores guardados em parte grossa + resto
void main() {
    const int mode = int(u.mode.x + 0.5);
    const int n = int(u.dir.w + 0.5);
    const bool pair = mode == 4 || mode == 5;
    vec4 a = textureLod(u_tex0, v_uv, 0.0) * u.dir.z;
    vec4 b = pair ? textureLod(u_tex1, v_uv, 0.0) * u.dir.z : vec4(0.0);
    vec4 d = vec4(0.0);
    for (int i = 0; i < n; ++i) {
        const vec4 t = u.tap[i];
        const vec2 o = u.dir.xy * t.x;
        const vec4 p = textureLod(u_tex0, v_uv + o, 0.0);
        const vec4 m = textureLod(u_tex0, v_uv - o, 0.0);
        a += t.y * (p + m);
        d += t.z * (p - m);
        if (pair) b += t.y * (textureLod(u_tex1, v_uv + o, 0.0) + textureLod(u_tex1, v_uv - o, 0.0));
    }
    if (u.mode.z > 0.5) {
        const bool x = u.dir.x > 0.0;
        const float at = floor(x ? v_uv.x * u.size.x : v_uv.y * u.size.y);
        const float last = (x ? u.size.x : u.size.y) - 1.0;
        if (at < 0.5 || at > last - 0.5) d *= 2.0;
    }
    if (mode == 0) o_color = a;
    else if (mode == 1) o_color = d * u.mode.y;
    else if (mode == 2) o_color = vec4(dot(d.rgb, kLuma) * u.mode.y, fx_part(dot(a.rgb, kLuma)), 1.0);
    else if (mode == 3) o_color = vec4(a.r, (d.g + d.b) * u.mode.y, 0.0, 1.0);
    else if (mode == 4) {
        const vec3 gy = d.rgb * u.mode.y;
        o_color = vec4(clamp(sqrt(b.rgb * b.rgb + gy * gy) - vec3(u.mode.w), u.size.w, u.size.z), 1.0);
    } else if (mode == 6) {
        const vec2 v = a.rg + a.ba, hi = floor(v * 1024.0) / 1024.0;
        o_color = vec4(hi, v - hi);
    } else {
        o_color = vec4(-(b.rgb * u.size.z + d.rgb * (u.mode.y * u.size.w)), 1.0);
    }
}
