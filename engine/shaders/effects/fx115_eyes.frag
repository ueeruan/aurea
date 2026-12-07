#version 450
// Aurea / fx115_eyes.frag: olho de inseto, a imagem repetida em células.
// p[0].x: 0 retângulos, 1 hexágonos, 2 círculos (duas grades sobrepostas).
#define FX115_SAMPLER
#include "fx115_common.glsl"

// p[1] = (origem da grade, período px, altura relativa)
// p[2] = (cos/sen da grade, zoom total, largura da borda px)
// p[3] = (cos/sen de dentro vezes o zoom, sobreposição, raio px)
vec4 fx_cell(vec2 pos, vec2 cell) {
    const vec2 c = 0.5 * u.layer.xy, d = pos - cell;
    const vec2 q = vec2(d.x * u.p[3].x + d.y * u.p[3].y, d.y * u.p[3].x - d.x * u.p[3].y);
    return fx_plain(c + (cell - c) * u.p[2].z + q);
}

vec4 fx_hex(vec2 pos, vec2 origin, vec2 period) {
    const float k = 0.86602540378;
    // A altura relativa achata a tela depois do giro.
    const vec2 g = u.p[2].xy, flatten = vec2(1.0, u.p[1].w), p = (pos - origin) / flatten;
    const vec2 q = vec2(p.x * g.x + p.y * g.y, p.y * g.x - p.x * g.y) / period.x;
    vec2 n0 = vec2(0.0), n1 = vec2(0.0), n2 = vec2(0.0);
    vec3 dist = vec3(1e9);
    const float i0 = floor(q.x / k);
    for (int di = 0; di < 2; ++di) {
        const float i = i0 + float(di), off = 0.5 * mod(i, 2.0), j0 = floor(q.y - off);
        for (int dj = 0; dj < 2; ++dj) {
            const vec2 cell = vec2(i * k, j0 + float(dj) + off), e = q - cell;
            const float d = dot(e, e);
            if (d < dist.x) { dist = vec3(d, dist.x, dist.y); n2 = n1; n1 = n0; n0 = cell; }
            else if (d < dist.y) { dist = vec3(dist.x, d, dist.y); n2 = n1; n1 = cell; }
            else if (d < dist.z) { dist.z = d; n2 = cell; }
        }
    }
    const float f = 0.5 * u.p[1].z / u.p[2].w;
    const vec3 w = clamp(vec3(0.5) + f * vec3(min(dist.y, dist.z) - dist.x, min(dist.x, dist.z) - dist.y,
                                              min(dist.x, dist.y) - dist.z), 0.0, 1.0);
    vec4 acc = vec4(0.0);
    for (int n = 0; n < 3; ++n) {
        const float wn = n == 0 ? w.x : (n == 1 ? w.y : w.z);
        if (wn <= 0.0) continue;
        const vec2 e = (n == 0 ? n0 : (n == 1 ? n1 : n2)) * period.x;
        acc += wn * fx_cell(pos, origin + vec2(e.x * g.x - e.y * g.y, e.x * g.y + e.y * g.x) * flatten);
    }
    return acc / max(w.x + w.y + w.z, 1e-5);
}

vec4 fx_circles(vec2 pos, vec2 origin, vec2 period) {
    const vec2 ca = origin + floor((pos - origin) / period + 0.5) * period;
    const vec2 ob = origin + 0.5 * period, cb = ob + floor((pos - ob) / period + 0.5) * period;
    const vec2 rel = vec2(1.0, 1.0 / u.p[1].w);
    const float wa = clamp(1.0 - (length((pos - ca) * rel) - u.p[3].w) / u.p[2].w, 0.0, 1.0);
    const float wb = clamp(1.0 - (length((pos - cb) * rel) - u.p[3].w) / u.p[2].w, 0.0, 1.0);
    const vec4 a = wa > 0.0 ? fx_cell(pos, ca) : vec4(0.0);
    const vec4 b = wb > 0.0 ? fx_cell(pos, cb) : vec4(0.0);
    const int blend = int(u.p[3].z + 0.5);
    if (blend == 0) return (a * wa + b * wb) / max(wa + wb, 1.0);
    // Fora do círculo vale o neutro da mistura: preto ao clarear, branco ao escurecer.
    const float base = blend > 2 ? 1.0 : 0.0, alpha = min(mix(1.0, a.a, wa), mix(1.0, b.a, wb));
    const vec3 p = mix(vec3(base), a.rgb, wa), q = mix(vec3(base), b.rgb, wb);
    return vec4(blend == 1 ? p + q - p * q : (blend == 2 ? max(p, q) : (blend == 3 ? min(p, q) : p * q)), alpha);
}

void main() {
    const int mode = int(u.p[0].x + 0.5);
    const vec2 pos = ae_px(), origin = u.p[1].xy, period = vec2(u.p[1].z, u.p[1].z * u.p[1].w);
    vec4 c;
    if (mode == 0) c = fx_cell(pos, origin + floor((pos - origin) / period + 0.5) * period);
    else if (mode == 1) c = fx_hex(pos, origin, period);
    else c = fx_circles(pos, origin, period);
    o_color = fx_out(c);
}
