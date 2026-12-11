#version 450
// =============================================================================
//  Aurea / fx115_warp2.frag: lote Distorcer 1 (FxDistort.cpp), modo em p[0].x.
//  0 transformar (perspectiva + 2D)   1 projetiva (pino de cantos)
//  2 polar   3 vórtice   4 ondas   5 olho de peixe   6 lupa
//
//  Especificação pelo comportamento medido numa imagem de coordenadas (vermelho
//  = x, verde = y) no After Effects: cada saída diz de onde a amostra vem
//  (build/reference/sapphire-2026.5/LOTE_DISTORT1.md). As contas são do Aurea.
// =============================================================================
#define FX115_SAMPLER
#include "fx115_common.glsl"

const float kDeg = 0.017453292519943295;

vec2 rot2(vec2 v, float a) { const float c = cos(a), s = sin(a); return vec2(c * v.x - s * v.y, s * v.x + c * v.y); }

vec2 fx_map(int mode, vec2 pos) {
    const vec2 L = u.layer.xy;
    if (mode == 0) {
        // p[1] = (S.xy, centro.xy); p[2] = e1.xyz, distância do olho; p[3] = e2.xyz, perspectiva ligada
        // p[4] = matriz 2D (linha 1, linha 2) aplicada no plano.
        vec2 d = pos - u.p[1].xy;
        if (u.p[3].w > 0.5) {
            const float fe = u.p[2].w;
            const vec3 e1 = u.p[2].xyz, e2 = u.p[3].xyz, n = cross(e1, e2);
            const vec3 o = vec3(0.0, 0.0, -fe), dir = vec3(d, fe);
            const float den = dot(dir, n);
            if (abs(den) < 1e-6) return vec2(-1e6);
            const float s = -dot(o, n) / den;
            if (s <= 0.0) return vec2(-1e6);
            const vec3 p = o + s * dir;
            d = vec2(dot(p, e1), dot(p, e2));
        }
        return u.p[1].zw + vec2(dot(u.p[4].xy, d), dot(u.p[4].zw, d));
    }
    if (mode == 1) { // homografia destino → fonte nas linhas p[1..3]
        const vec3 q = vec3(pos, 1.0);
        const vec3 h = vec3(dot(u.p[1].xyz, q), dot(u.p[2].xyz, q), dot(u.p[3].xyz, q));
        return abs(h.z) < 1e-8 ? vec2(-1e6) : h.xy / h.z;
    }
    if (mode == 2) { // polar: p[1] = (centro, raio interno, raio externo); p[2] = (ângulo rad, repetições, esticar x, y)
        vec2 d = (pos - u.p[1].xy) / max(u.p[2].zw, vec2(1e-4));
        const float r = length(d);
        // Medido: ângulo de 0 a 360° a partir de cima; as repetições dão a volta na largura.
        const float th = mod(atan(d.y, d.x) - 0.5 * 3.141592654 - u.p[2].x, 6.283185307);
        const float sx = u.p[2].y * L.x * th / 6.283185307;
        const float sy = L.y * (u.p[1].w - r) / max(u.p[1].w - u.p[1].z, 1e-4);
        return vec2(sx, sy);
    }
    if (mode == 3) { // vórtice: p[1] = (centro, início em graus, raio interno); p[2] = (deslocar ângulo rad, z)
        const vec2 d = pos - u.p[1].xy;
        const float r = length(d), ri = max(u.p[1].w, 1e-3);
        // Medido: giro = −início·1,009·(L/2)/maxsuave(r, 1,124·raio interno) graus, expoente 4,5.
        const float soft = pow(pow(r, 4.5) + pow(1.124 * ri, 4.5), 1.0 / 4.5);
        const float a = -u.p[1].z * 1.009 * 0.5 * L.x / soft * kDeg - u.p[2].x;
        // Medido: a distância aproxima em volta do centro da CAMADA, depois do giro.
        return 0.5 * L + (u.p[1].xy + rot2(d, a) - 0.5 * L) * u.p[2].y;
    }
    if (mode == 4) { // ondas: p[1] = (direção da onda xy, ciclos por px, fase rad); p[2] = (direção do desvio xy, amplitude px, z)
        const vec2 c = 0.5 * L;
        const vec2 d = (pos - c) * u.p[2].w;
        const float w = u.p[2].z * sin(6.283185307 * u.p[1].z * dot(d, u.p[1].xy) + u.p[1].w);
        return c + d + w * u.p[2].xy;
    }
    if (mode == 5) { // olho de peixe: p[1] = (centro, intensidade, z); p[2] = (giro rad, deslocar origem xy)
        const vec2 d = rot2(pos - u.p[1].xy, u.p[2].x) * u.p[1].w;
        const float r = length(d), t = r / (0.5 * L.x), a = u.p[1].z;
        // Medido: a > 0 → r(1 + a t²)/(1 + a); a < 0 → r(1 + a t²).
        const float k = a >= 0.0 ? (1.0 + a * t * t) / (1.0 + a) : 1.0 + a * t * t;
        return u.p[1].xy + d * k + u.p[2].yz;
    }
    if (mode == 7) { // perspectiva: p[1..3] = linhas de M (câmera → mundo); p[4] = (C.xyz, F); p[5] = (deslocar xy, acima do horizonte)
        const vec3 w = vec3(dot(u.p[1].xyz, vec3(pos - 0.5 * L, u.p[4].w)), dot(u.p[2].xyz, vec3(pos - 0.5 * L, u.p[4].w)),
                            dot(u.p[3].xyz, vec3(pos - 0.5 * L, u.p[4].w)));
        if (abs(w.z) < 1e-8) return vec2(-1e6);
        const float s = -u.p[4].z / w.z;
        if (s <= 0.0 && u.p[5].z < 0.5) return vec2(-1e6);
        const vec3 q = u.p[4].xyz + abs(s) * w;
        return q.xy + 0.5 * L - u.p[5].xy;
    }
    if (mode == 9) { // caleidoscópio polar: p[1] = (centro, z, giro rad); p[2] = (esticar xy, deslocar y dentro, setores); p[3].x = quanto
        // Medido: x = L·triângulo(θ/setor) (setores espelhados), y = A − 2r (o raio vai de 0 a A/2).
        const vec2 d = (pos - u.p[1].xy) * u.p[1].z / max(u.p[2].xy, vec2(1e-4));
        const float r = length(d);
        const float th = mod(atan(d.y, d.x) - u.p[1].w, 6.283185307);
        const float q = th / (6.283185307 / max(u.p[2].w, 1e-3));
        const float tri = 1.0 - abs(mod(q, 2.0) - 1.0);
        // Quanto < 1: mistura a posição do caleidoscópio com a original (medido no y; o x fica aproximado).
        return mix(pos, vec2(L.x * tri, L.y - 2.0 * r + u.p[2].z), clamp(u.p[3].x, 0.0, 1.0));
    }
    // 6 lupa: p[1] = (centro, raio, largura da borda); p[2] = (aumento x, y, giro rad, forma da borda); p[3] = (largura rel., altura rel.)
    const vec2 d = pos - u.p[1].xy;
    const vec2 e = rot2(d, -u.p[2].z) / max(u.p[3].xy, vec2(1e-4));
    const float rho = length(e) / max(u.p[1].z, 1e-4);
    const float w = clamp(u.p[1].w, 1e-4, 1.0);
    const float s = clamp((rho - (1.0 - w)) / w, 0.0, 1.0);
    const float h = rho >= 1.0 ? 1.0 : pow(s, 1.0 + max(u.p[2].w, 0.0));
    const vec2 m = mix(1.0 / max(u.p[2].xy, vec2(1e-4)), vec2(1.0), h);
    return u.p[1].xy + d * m;
}

// 8 repetir: média de cópias; p[1] = (centro, z de, z até); p[2] = (giro de, giro até rad, deslocar de xy)
// p[3] = (deslocar até xy, viés, passos); p[4].x = quanto deformar
vec4 fx_repeat(vec2 pos) {
    const int n = int(clamp(u.p[3].w, 1.0, 64.0));
    vec4 sum = vec4(0.0);
    float total = 0.0;
    for (int i = 0; i < n; ++i) {
        const float t = n > 1 ? float(i) / float(n - 1) : 0.5;
        const float z = mix(1.0, mix(u.p[1].z, u.p[1].w, t), u.p[4].x);
        const float a = -mix(u.p[2].x, u.p[2].y, t) * u.p[4].x;
        const vec2 sh = mix(u.p[2].zw, u.p[3].xy, t) * u.p[4].x;
        const vec2 q = u.p[1].xy + rot2(pos - u.p[1].xy, a) * z - sh;
        const float w = exp(2.2 * (2.0 * u.p[3].z - 1.0) * (t - 0.5));
        sum += w * fx_plain(q);
        total += w;
    }
    return sum / max(total, 1e-6);
}

void main() {
    const int mode = int(u.p[0].x + 0.5);
    const vec2 pos = ae_px();
    if (mode == 8) { o_color = fx_out(fx_repeat(pos)); return; }
    const vec2 src = fx_map(mode, pos);
    if (src.x < -1e5) { o_color = vec4(0.0); return; }
    vec2 scale = vec2(1.0);
    if (u.p[11].z > 0.5) {
        const vec2 h = vec2(ae_texel_px());
        const vec2 dx = fx_map(mode, pos + vec2(h.x, 0.0)) - fx_map(mode, pos - vec2(h.x, 0.0));
        const vec2 dy = fx_map(mode, pos + vec2(0.0, h.y)) - fx_map(mode, pos - vec2(0.0, h.y));
        // A polar dá a volta: a diferença de ângulo passa pelo corte.
        vec2 ax = dx, ay = dy;
        if (mode == 2) { ax.x = abs(ax.x) > 0.5 * u.layer.x ? 0.0 : ax.x; ay.x = abs(ay.x) > 0.5 * u.layer.x ? 0.0 : ay.x; }
        scale = fx_scale(ax / (2.0 * h.x), ay / (2.0 * h.y));
    }
    o_color = fx_out(fx_sample(src, scale));
}
