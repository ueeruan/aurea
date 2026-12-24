#version 450
// Contornos: valor do canal escolhido nos cantos da grade (>= 0 = dentro).
#include "ae_common.glsl"

// p[0] = grade (cantos); p[1] = canal, limiar, inverter
void main() {
    const vec2 at = floor(gl_FragCoord.xy);
    // A moldura fica fora da camada: todo contorno se fecha.
    if (at.x < 0.5 || at.y < 0.5 || at.x > u.p[0].x - 1.5 || at.y > u.p[0].y - 1.5) { o_color = vec4(-0.5); return; }
    const vec2 uv = (at - 1.0) / max(u.p[0].xy - 3.0, vec2(1.0));
    const vec4 e = ae_decode(texture(u_tex0, uv));
    const int ch = int(u.p[1].x + 0.5);
    float v = ch == 0 ? e.a : ch == 1 ? ae_luma(e.rgb) * e.a : ch == 2 ? e.r * e.a : ch == 3 ? e.g * e.a : e.b * e.a;
    v -= clamp(u.p[1].y, 0.004, 0.996);
    if (u.p[1].z > 0.5) v = -v;
    if (abs(v) < 1e-4) v = v < 0.0 ? -1e-4 : 1e-4;
    o_color = vec4(v);
}
