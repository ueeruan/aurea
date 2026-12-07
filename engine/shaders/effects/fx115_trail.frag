#version 450
// Aurea / fx115_trail.frag
// p[0].x: 0 WarpChroma (passos coloridos entre duas poses),
//         1 DistortBlur (média ao longo do gradiente da própria imagem).
#define FX115_SAMPLER
#include "fx115_common.glsl"

layout(set = 0, binding = AUREA_TEX4) uniform sampler2D u_tex4;

/// Rastro comprido: passos maiores que um texel leem as reduções (no máximo duas leituras).
vec4 fx_far(vec2 px, float level) {
    if (level < 0.004) return fx_plain(px);
    const vec2 size = 1.0 / u.texel.xy;
    vec2 t = (px - u.inRegion.xy) * u.texel.zw, edge;
    t.x = fx_wrap(t.x, size.x, u.p[11].x, 1.0, edge.x);
    t.y = fx_wrap(t.y, size.y, u.p[11].y, -1.0, edge.y);
    const vec2 c = clamp(edge + vec2(0.5), 0.0, 1.0);
    const float k = floor(level), f = level - k;
    vec4 acc = vec4(0.0);
    for (int i = 0; i < 2; ++i) {
        const float w = i == 0 ? 1.0 - f : f, unit = exp2(k + float(i));
        if (w < 0.002) continue;
        const vec2 ds = ceil(size / unit - 1e-3);
        acc += w * fx_fetch(int(k) + i, vec2(t.x / (unit * ds.x), 1.0 - (size.y - t.y) / (unit * ds.y)));
    }
    return acc * (c.x * c.y);
}

void main() {
    const vec2 pos = ae_px();
    vec4 acc = vec4(0.0);
    if (u.p[0].x < 0.5) {
        // p[1]/p[2] = matriz e p[3] = posição da pose inicial/final; p[4].xy = centro
        const int n = int(u.p[0].y + 0.5);
        const vec2 p = pos - u.p[4].xy;
        const vec2 from = vec2(dot(p, u.p[1].xy), dot(p, u.p[1].zw)) + u.p[3].xy;
        const vec2 to = vec2(dot(p, u.p[2].xy), dot(p, u.p[2].zw)) + u.p[3].zw;
        for (int i = 0; i < n; ++i) {
            const float t = float(i) / float(n - 1), h = min(t, 1.0 - t);
            const float mid = sqrt(h / (1.0 - h)), end = sqrt(max((1.0 - 2.0 * h) / (1.0 - h), 0.0));
            const vec3 w = (t < 0.5 ? end : 0.0) * u.c[0].rgb + mid * u.c[1].rgb + (t > 0.5 ? end : 0.0) * u.c[2].rgb;
            const vec2 src = mix(pos, mix(from, to, t), u.p[0].z);
            vec2 scale = vec2(1.0);
            if (u.p[11].z > 0.5) {
                const vec4 m = mix(u.p[1], u.p[2], t) * u.p[0].z + vec4(1.0, 0.0, 0.0, 1.0) * (1.0 - u.p[0].z);
                scale = fx_scale(m.xz, m.yw);
            }
            const vec4 s = fx_sample(src, scale);
            acc += vec4(s.rgb * w, s.a / float(n));
        }
        acc.rgb = min(acc.rgb, vec3(acc.a));
    } else {
        // p[0] = (modo, desfoque, deformação, teto de leituras); p[1].xy = giro; p[3].xy = peso X/Y
        const vec2 t = (pos - u.inRegion.xy) * u.texel.zw;
        vec2 g = textureLod(u_tex4, t * u.p[2].xy, 0.0).rg;
        if (u.p[2].z > 0.5) {
            const vec2 at = floor(t), last = 1.0 / u.texel.xy - vec2(1.0);
            if (at.x < 0.5 || at.x > last.x - 0.5) g.x *= 2.0;
            if (at.y < 0.5 || at.y > last.y - 0.5) g.y *= 2.0;
        }
        g *= u.p[3].xy;
        const vec2 d = vec2(g.x * u.p[1].x - g.y * u.p[1].y, g.x * u.p[1].y + g.y * u.p[1].x);
        const float len = max(abs(d.x), abs(d.y)) * u.texel.z;
        if (u.p[0].y <= 0.0 || len < 1e-4) {
            acc = fx_plain(pos + d * u.p[0].z);
        } else {
            // Trecho [meio - metade, meio + metade] mais meio texel de cada lado,
            // lido de texel em texel no eixo maior: as pontas pesam pela cobertura.
            const float mid = len * u.p[0].z, full = len * u.p[0].y + 1.0, gap = max(full / u.p[0].w, 1.0);
            const float lo = (mid - 0.5 * full) / gap, hi = (mid + 0.5 * full) / gap, first = floor(lo + 0.5);
            const vec2 stepPx = d * (gap / len);
            const float level = min(log2(gap), u.p[11].w);
            float total = 0.0;
            for (int i = 0; i < 100; ++i) {
                const float k = first + float(i);
                const float w = min(hi, k + 0.5) - max(lo, k - 0.5);
                if (k - 0.5 >= hi) break;
                if (w <= 0.0) continue;
                acc += w * fx_far(pos + stepPx * k, level);
                total += w;
            }
            acc /= max(total, 1e-5);
        }
    }
    o_color = fx_out(acc);
}
