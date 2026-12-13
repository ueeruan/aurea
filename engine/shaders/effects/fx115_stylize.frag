#version 450
// =============================================================================
//  Aurea / fx115_stylize.frag: efeitos de pixel dos lotes Estilizar e seguintes
//  (FxStylize.cpp), modo em p[0].x. Cor CODIFICADA reta; a saída volta para o
//  linear pré-multiplicado do motor.
//
//  1 solarizar   2 bleach bypass   3 pseudocor   4 vinheta   5 mosaico   6 bordas
//  10 cortinas (FxWipe.cpp; u_tex1 = camada de fundo)   11 dissolver
//
//  Especificação pelo comportamento medido numa imagem de rampas (cinza, matiz e
//  blocos de cor) e em imagens de teste no After Effects (LOTE_STYLIZE1.md).
// =============================================================================
#include "fx115_common.glsl"

layout(set = 0, binding = AUREA_TEX1) uniform sampler2D u_tex1;

vec3 sty_hsv(vec3 c) { // h em ciclos
    const vec4 K = vec4(0.0, -1.0 / 3.0, 2.0 / 3.0, -1.0);
    const vec4 p = mix(vec4(c.bg, K.wz), vec4(c.gb, K.xy), step(c.b, c.g));
    const vec4 q = mix(vec4(p.xyw, c.r), vec4(c.r, p.yzx), step(p.x, c.r));
    const float d = q.x - min(q.w, q.y);
    return vec3(abs(q.z + (q.w - q.y) / (6.0 * d + 1e-10)), d / (q.x + 1e-10), q.x);
}
vec3 sty_rgb(vec3 hsv) {
    const vec3 p = abs(fract(hsv.xxx + vec3(1.0, 2.0 / 3.0, 1.0 / 3.0)) * 6.0 - 3.0);
    return hsv.z * mix(vec3(1.0), clamp(p - 1.0, 0.0, 1.0), hsv.y);
}
vec3 sty_tone(vec3 c, float scaleLights, float offsetDarks) { return c * scaleLights + offsetDarks * (vec3(1.0) - c); }

// --- Cortinas (modo 10, FxWipe.cpp) ----------------------------------------------
// Campo de troca m ∈ [0, 1]: o pixel passa para o fundo quando o progresso passa de m.
vec2 wp_rot(vec2 v, float a) { const float c = cos(a), s = sin(a); return vec2(v.x * c + v.y * s, -v.x * s + v.y * c); }
float wp_tri(float t) { return 2.0 * abs(t - floor(t) - 0.5); }
float wp_hash(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
float wp_noise(vec3 p) {
    const vec3 i = floor(p), f = fract(p), w = f * f * (3.0 - 2.0 * f);
    float n[8];
    for (int k = 0; k < 8; ++k) {
        const vec3 o = vec3(float(k & 1), float((k >> 1) & 1), float((k >> 2) & 1));
        n[k] = wp_hash((i.xy + o.xy) + 17.0 * (i.z + o.z));
    }
    return mix(mix(mix(n[0], n[1], w.x), mix(n[2], n[3], w.x), w.y), mix(mix(n[4], n[5], w.x), mix(n[6], n[7], w.x), w.y), w.z);
}
/// Ladrilhos de hexágono de topo plano (circunraio s): ponto relativo ao centro mais próximo e índice dele.
vec2 wp_hex_local(vec2 q, float s, out vec2 cell) {
    const float a = 1.5 * s, b = 1.7320508 * s;
    const float i0 = floor(q.x / a);
    float best = 1e9;
    vec2 rel = q;
    cell = vec2(0.0);
    for (int di = -1; di <= 2; ++di) {
        const float i = i0 + float(di);
        const float off = mod(i, 2.0) * 0.5 * b;
        const float j0 = floor((q.y - off) / b);
        for (int dj = -1; dj <= 2; ++dj) {
            const float j = j0 + float(dj);
            const vec2 c = vec2(i * a, j * b + off);
            const vec2 d = abs(q - c);
            const float h = max(d.y, 0.8660254 * d.x + 0.5 * d.y);
            if (h < best) { best = h; rel = q - c; cell = vec2(i, j); }
        }
    }
    return rel;
}
/// Lados do hexágono girados de `mu` (cada setor usa só o próprio lado; `f` gira a fronteira dos setores).
float wp_hex_sector(vec2 q, float s, float mu, float f) {
    vec2 cell;
    const vec2 r = wp_hex_local(q, s, cell);
    const float k = floor((atan(r.y, r.x) - 0.5235988 - f * mu) / 1.0471976 + 0.5);
    const float t = 0.5235988 + 1.0471976 * k + mu;
    return dot(r, vec2(cos(t), sin(t))) / (0.8660254 * s * cos(mu));
}
float wp_field(int kind, vec2 p, vec2 L) {
    const vec2 C = u.p[2].xy;
    const float relw = u.p[2].w;
    if (kind == 0) { // círculo
        const vec2 q = wp_rot(p - C, u.p[2].z);
        return 1.0 - length(vec2(q.x / relw, q.y)) / u.c[0].z;
    }
    if (kind == 1) { // retângulo
        const vec2 q = wp_rot(p - C, u.p[3].x);
        return 1.0 - max(abs(q.x) / relw, abs(q.y)) / u.c[0].z;
    }
    if (kind == 3) return (wp_rot(p - 0.5 * L, u.p[3].x).x - u.c[0].x) / max(u.c[0].y - u.c[0].x, 1e-4); // linha
    if (kind == 4 || kind == 5) { // cunha, cunha dupla
        const vec2 q = wp_rot(p - 0.5 * L, u.p[3].x);
        const float f = (u.p[3].z > 0.5 ? -abs(q.x) : q.x) + u.p[3].y * abs(q.y);
        return (f - u.c[0].x) / max(u.c[0].y - u.c[0].x, 1e-4);
    }
    if (kind == 6) { // quatro cunhas
        const vec2 q = wp_rot(p - 0.5 * L, u.p[3].x);
        const float a = abs(q.x) / u.p[3].y, b = abs(q.y);
        return 1.0 - (max(a, b) - min(a, b)) / u.c[0].y;
    }
    if (kind == 7) { // estrela: polígono de pontas, raio interno 1 (medido: interno = cos(π/n)/(1 + ponta))
        const vec2 q = wp_rot(vec2((p.x - C.x) / relw, p.y - C.y), u.p[3].x);
        const float h = 3.14159265 / u.p[3].y;
        const float th = mod(atan(q.x, -q.y), 2.0 * h), ph = min(th, 2.0 * h - th);
        const float R = 1.0 / u.p[3].z;
        const float rho = R * sin(h) / (R * sin(ph) + sin(h - ph));
        return 1.0 - length(q) / (rho * u.c[0].z);
    }
    if (kind == 8 || kind == 9 || kind == 10 || kind == 12) { // xadrez, listras, pontos, ladrilhos
        vec2 q = p - u.c[1].xy;
        q.x /= relw;
        q = wp_rot(q, u.p[3].x);
        q.x /= u.p[3].z;
        const float c = u.p[3].y;
        if (kind == 9) return wp_tri(q.x / c - u.p[3].w);
        if (kind == 8) return max(wp_tri(q.x / c), wp_tri(q.y / c));
        if (kind == 10) { const vec2 f = q / c - floor(q / c + 0.5); return length(f) / 0.70710678; }
        const int shape = int(u.c[1].z + 0.5);
        const float s = c / 1.7320508;
        if (shape == 1) { // triângulos de lado c
            float b[3];
            for (int k = 0; k < 3; ++k) {
                const float t = radians(120.0 + 120.0 * float(k));
                b[k] = dot(q, vec2(cos(t), sin(t))) / (0.8660254 * c);
                b[k] -= floor(b[k]);
            }
            const bool up = b[0] + b[1] + b[2] < 1.5;
            return up ? 1.0 - 3.0 * min(min(b[0], b[1]), b[2]) : 1.0 - 3.0 * min(min(1.0 - b[0], 1.0 - b[1]), 1.0 - b[2]);
        }
        if (shape == 2) { // losangos: cada hexágono em três, origem num vértice
            vec2 cell;
            const vec2 r = wp_hex_local(q + vec2(s, 0.0), s, cell);
            const float th = degrees(atan(r.y, r.x));
            const float k = floor(mod(th, 360.0) / 120.0);
            const float mid = radians(60.0 + 120.0 * k);
            const vec2 dir = vec2(cos(mid), sin(mid));
            const float a = dot(r, dir) - 0.5 * s, bb = dot(r, vec2(-dir.y, dir.x));
            return abs(a) / (0.5 * s) + abs(bb) / (0.8660254 * s);
        }
        // Estrelas: lados girados 25° com a fronteira dos setores em −μ/2 (ajuste do campo medido, erro ~7 %).
        const float mu = u.c[1].w + (shape == 3 ? radians(25.0) : 0.0);
        if (abs(mu) < 1e-4) { vec2 cell; const vec2 d = abs(wp_hex_local(q, s, cell)); return max(d.y, 0.8660254 * d.x + 0.5 * d.y) / (0.8660254 * s); }
        return wp_hex_sector(q, s, mu, shape == 3 ? -0.5 : 0.0) / u.c[2].x;
    }
    if (kind == 11) { // anéis
        vec2 q = wp_rot(p - C, u.p[2].z);
        q.x /= relw;
        // Bojo medido: b > 0 → s(1 − b + b·s); b < 0 → s^(2^b), s = raio ÷ meia largura.
        const float Rn = 0.5 * L.x, s0 = length(q) / Rn, b = u.p[3].z;
        const float r = Rn * (b >= 0.0 ? s0 * (1.0 - b + b * s0) : pow(s0, exp2(b)));
        float m = wp_tri(r / u.p[3].x - u.p[3].y);
        const float rg = u.p[3].w;
        if (rg != 0.0) { const float G = clamp(length(p - C) / u.c[0].z, 0.0, 1.0); m = (m + abs(rg) * (rg > 0.0 ? G : 1.0 - G)) / (1.0 + abs(rg)); }
        return m;
    }
    // 13 pixelar, 14 difusa: frente na direção do ângulo com atraso aleatório (largura da frente em px)
    const float E = u.p[3].z, span = max(u.c[0].y - u.c[0].x, 1e-4);
    if (kind == 13) {
        const vec2 bs = vec2(u.p[3].y * relw, u.p[3].y);
        const vec2 cell = floor((p - 0.5 * L) / bs);
        const vec2 ctr = (cell + 0.5) * bs;
        const float g = wp_rot(ctr, u.p[3].x).x - u.c[0].x;
        return (g + E * wp_hash(cell + 13.7 * u.p[3].w)) / (span + E);
    }
    const vec2 j = (vec2(wp_hash(floor(p) + 3.1), wp_hash(floor(p) + 7.9)) - 0.5) * u.p[3].w;
    const float g = wp_rot(p + j - 0.5 * L, u.p[3].x).x - u.c[0].x;
    return (g + E * wp_hash(floor(p) + 11.3)) / (span + E);
}
float wp_m(int kind, vec2 p, vec2 L) {
    float m = wp_field(kind, p, L);
    if (u.p[1].w > 0.5) m = 1.0 - m;
    if (kind >= 8 && kind <= 12) m = 0.025 + 0.95 * m; // padrões: medido, começam e terminam 2,5 % antes
    const float ga = u.p[8].w;
    if (ga != 0.0) {
        const float G = clamp((dot(p - 0.5 * L, u.p[9].xy) - u.p[9].z) / max(u.p[9].w - u.p[9].z, 1e-4), 0.0, 1.0);
        m = (m + 2.0 * abs(ga) * (ga > 0.0 ? G : 1.0 - G)) / (1.0 + 2.0 * abs(ga));
    }
    return m;
}
/// Distância (px, positiva = primeiro plano fica) da borda do relógio no progresso t.
float wp_clock(vec2 p, float t) {
    const vec2 d = p - u.p[2].xy;
    float th = atan(d.x, -d.y);
    if (u.p[3].z > 0.5) th = -th;
    const float a0 = u.p[3].x, a1 = u.p[3].y, TAU = 6.2831853;
    const float s = a0 + (a1 - a0) * t, span = TAU * t;
    const float q = mod(th - s, TAU);
    const float ang = q < span ? -min(q, span - q) : min(q - span, TAU - q);
    return length(d) * sin(clamp(ang, -1.5707963, 1.5707963));
}
/// Pixelar e difusa: de onde vem a cor do primeiro plano. Pixelar mostra a cor do centro do bloco perto da frente;
/// difusa espalha os pixels tanto mais quanto mais avançada a transição (medido: a 50 % a imagem quase some).
vec2 wp_random_src(int kind, vec2 px, vec2 L, float m, float t) {
    if (kind == 13) {
        const vec2 bs = vec2(u.p[3].y * u.p[2].w, u.p[3].y);
        const vec2 c = (floor((px - 0.5 * L) / bs) + 0.5) * bs + 0.5 * L;
        return m < t + 0.12 ? c : px;
    }
    const vec2 j = vec2(wp_hash(floor(px) + 5.3), wp_hash(floor(px) + 9.1)) - 0.5;
    return px + j * u.p[3].w * 2.0 * t;
}
vec4 wp_background(vec2 px) {
    if (u.p[10].x < 0.5) return vec4(0.0);
    const vec2 ls = ae_layer_size(), os = max(u.p[10].zw, vec2(1.0));
    const vec4 b = ae_decode(texture(u_tex1, (px - ls * 0.5 + os * 0.5) / os));
    return vec4(b.rgb * b.a, b.a);
}

void main() {
    const int mode = int(u.p[0].x + 0.5);
    if (mode == 10 || mode == 11) {
        const vec2 px = ae_px(), L = ae_layer_size();
        vec4 f = ae_decode(textureLod(u_tex0, ae_in_uv(), 0.0));
        if (u.p[0].w < 0.5) f.a = 1.0; // tudo opaco
        vec4 fg = vec4(f.rgb * f.a, f.a);
        const vec4 bg = wp_background(px);
        if (mode == 11) { o_color = fx_out(mix(bg, fg, u.p[1].x)); return; }
        const int kind = int(u.p[1].x + 0.5);
        const float t = u.p[1].y;
        const vec2 pxs = vec2(length(dFdx(px)), length(dFdy(px)));
        float d;
        if (kind == 2) d = wp_clock(px, t);
        else {
            const float m = wp_m(kind, px, L);
            if (kind >= 13) {
                d = m > t ? 1e4 : -1e4;
                vec4 g = ae_decode(textureLod(u_tex0, ae_uv_of_px(wp_random_src(kind, px, L, m, t)), 0.0));
                if (u.p[0].w < 0.5) g.a = 1.0;
                fg = vec4(g.rgb * g.a, g.a);
            }
            else {
                // Inclinação pelo maior lado (nas cristas e vales dos padrões a diferença central se anula).
                const vec2 h = max(pxs, vec2(1e-3));
                const float gx = max(abs(wp_m(kind, px + vec2(h.x, 0.0), L) - m), abs(m - wp_m(kind, px - vec2(h.x, 0.0), L))) / h.x;
                const float gy = max(abs(wp_m(kind, px + vec2(0.0, h.y), L) - m), abs(m - wp_m(kind, px - vec2(0.0, h.y), L))) / h.y;
                d = (m - t) / max(length(vec2(gx, gy)), 1e-6);
            }
        }
        if (u.p[1].z > 0.5) d = -d; // entrar do fundo: o primeiro plano aparece onde m < t
        float keep = clamp(0.5 + d / max(2.0 * u.p[4].x, pxs.x), 0.0, 1.0);
        if (t <= 0.0) keep = u.p[1].z > 0.5 ? 0.0 : 1.0;
        if (t >= 1.0) keep = u.p[1].z > 0.5 ? 1.0 : 0.0;
        vec4 r = mix(bg, fg, keep);
        const float w = u.p[4].y;
        if (w > 0.0 && t > 0.0 && t < 1.0) {
            // Medido: faixa centrada na troca; deslocar +1 leva 3,5 % da largura para o fundo, −1 leva 10,5 % para dentro.
            // A suavidade da faixa encolhe as duas beiras em meia suavidade.
            const float sh = u.p[4].w, bs = max(u.p[4].z, pxs.x);
            const float dc = w * (-0.07 * sh + 0.035 * sh * sh);
            const float band = clamp((0.5 * w - 0.5 * u.p[4].z - abs(d - dc)) / bs + 0.5, 0.0, 1.0) * u.p[5].w;
            r = mix(r, vec4(u.p[5].rgb, 1.0), band);
        }
        const float glow = u.p[6].x;
        if (glow > 0.0 && t > 0.0 && t < 1.0) {
            // Linha da troca desfocada: área 2,33 px por unidade de brilho, σ por canal; ruído que ferve com o tempo.
            const float nz = max(0.0, 1.0 + u.p[6].z * (2.0 * wp_noise(vec3(px / L.x * u.p[6].w, u.p[7].w)) - 1.0));
            vec3 gl;
            for (int k = 0; k < 3; ++k) {
                const float sg = max(u.p[6].y * u.p[8][k], 0.5);
                gl[k] = glow * 2.33 / (sg * 2.5066283) * exp(-d * d / (2.0 * sg * sg));
            }
            gl = clamp(gl * u.p[7].rgb * nz, 0.0, 1.0);
            const float ga = max(gl.r, max(gl.g, gl.b));
            r = vec4(r.rgb + gl - r.rgb * gl, r.a + ga - r.a * ga);
        }
        o_color = fx_out(r);
        return;
    }
    const vec2 uv = ae_in_uv();
    const vec4 s = ae_decode(textureLod(u_tex0, uv, 0.0)); // reta codificada
    vec3 c = s.rgb;
    const float l = fx_luma(c);

    if (mode == 1) { // solarizar: p[1] = (limiar, saturação, inverter, brilho); p[2].x = clarear escuros
        const float t = u.p[1].x;
        // Medido: dobra no limiar (abaixo v + 1 − 2t, acima 1 − v); inverter troca o lado invertido.
        const vec3 below = vec3(lessThan(c, vec3(t)));
        // Pico = max(t, 1 − t): abaixo v + (pico − t), acima pico + t − v (medido em t = 0,3/0,5/0,6/0,8).
        const float peak = max(t, 1.0 - t);
        vec3 f = u.p[1].z > 0.5 ? mix(c, vec3(1.0) - c + vec3(2.0 * t - 1.0), below)
                                : mix(vec3(peak + t) - c, c + vec3(peak - t), below);
        f *= u.p[1].w;
        f = vec3(fx_luma(f)) + u.p[1].y * (f - vec3(fx_luma(f)));
        c = f + u.p[2].x * (vec3(1.0) - f);
    } else if (mode == 2) { // bleach: p[1] = (quantidade, saturação, escala das luzes, clarear escuros); c[0] = escala da cor
        // Medido: a cor vezes o luma (5/8/3), misturada pela quantidade.
        vec3 b = mix(c, c * l, u.p[1].x);
        b = vec3(fx_luma(b)) + u.p[1].y * (b - vec3(fx_luma(b)));
        c = sty_tone(b, u.p[1].z, u.p[1].w) * u.c[0].rgb;
    } else if (mode == 3) { // pseudocor: p[1] = (frequência, deslocar matiz, saturação, brilho); p[2] = (pelo brilho, ganho, mistura)
        const float h = fract(u.p[1].x * l - u.p[1].y);
        const float v = mix(1.0, u.p[2].y * l, u.p[2].x) * u.p[1].w;
        c = mix(sty_rgb(vec3(h, clamp(u.p[1].z, 0.0, 1.0), clamp(v, 0.0, 1.0))), c, u.p[2].z);
    } else if (mode == 4) { // vinheta: p[1] = (centro px, raio interno, largura); p[2] = (altura rel., largura rel., giro rad, quadrado)
        // p[3] = cor rgb + opacidade; p[4] = (combinar, brilho da fonte, curva)
        const vec2 L = u.layer.xy;
        vec2 d = (ae_px() - u.p[1].xy) / (0.5 * L.x);
        const float cs = cos(u.p[2].z), sn = sin(u.p[2].z);
        d = vec2(cs * d.x + sn * d.y, -sn * d.x + cs * d.y) / max(u.p[2].yx, vec2(1e-4));
        const float pw = 2.0 / max(1.0 - 0.95 * clamp(u.p[2].w, 0.0, 1.0), 0.05);
        const float rho = pow(pow(abs(d.x), pw) + pow(abs(d.y), pw), 1.0 / pw);
        const float t = clamp((rho - u.p[1].z) / max(u.p[1].w, 1e-4), 0.0, 1.0);
        const float m = t * t * (3.0 - 2.0 * t) * u.p[3].w;
        const vec3 src = c * u.p[4].y, col = u.p[3].rgb;
        const int comb = int(u.p[4].x + 0.5);
        if (comb == 0) c = mix(src, col, m);
        else if (comb == 1) c = src * mix(vec3(1.0), col, m);
        else if (comb == 2) c = src + col * m;
        else if (comb == 3) c = vec3(1.0) - (vec3(1.0) - src) * (vec3(1.0) - col * m);
        else if (comb == 4) c = src - (vec3(1.0) - col) * m;
        // Medido: "só a vinheta" mostra a máscara (preto dentro, branco na borda).
        else if (comb == 5) { o_color = fx_out(vec4(vec3(m), 1.0)); return; }
        else { o_color = fx_out(vec4(vec3(1.0 - m), 1.0)); return; }
    } else if (mode == 5) { // mosaico: p[1] = (largura do bloco px, altura, deslocar x, y px); p[2] = (suavizar, mistura)
        const vec2 L = u.layer.xy, b = max(u.p[1].xy, vec2(0.5));
        const vec2 q = (ae_px() - 0.5 * L - u.p[1].zw) / b;
        // Medido: grade presa ao centro da camada; cada bloco mostra a cor do seu centro.
        const vec2 cell = floor(q);
        vec4 t = ae_decode(textureLod(u_tex0, ae_uv_of_px((cell + 0.5) * b + 0.5 * L + u.p[1].zw), 0.0));
        if (u.p[2].x > 0.0) {
            // Suavizar: mistura com a média do bloco (4×4 amostras), medido mais perto que interpolar centros.
            vec4 avg = vec4(0.0);
            for (int j = 0; j < 4; ++j)
                for (int i = 0; i < 4; ++i)
                    avg += ae_decode(textureLod(u_tex0, ae_uv_of_px((cell + (vec2(i, j) + 0.5) / 4.0) * b + 0.5 * L + u.p[1].zw), 0.0));
            t = mix(t, avg / 16.0, clamp(u.p[2].x, 0.0, 1.0));
        }
        c = mix(t.rgb, c, u.p[2].y);
        o_color = fx_out(vec4(clamp(c, 0.0, 1.0) * mix(t.a, s.a, u.p[2].y), mix(t.a, s.a, u.p[2].y)));
        return;
    }
    else if (mode == 6) { // bordas, acabamento: tex0 = bordas (codificadas); c[0] = pesos rgb; p[1] = (efeito 0 cor 1 mono 2 croma, saturação)
        c = c * u.c[0].rgb;
        const float y = fx_luma(c);
        const int fx = int(u.p[1].x + 0.5);
        if (fx == 1) c = vec3(y);
        else if (fx == 2) c = c - vec3(y) + vec3(0.5);
        c = vec3(fx_luma(c)) + u.p[1].y * (c - vec3(fx_luma(c)));
        const float a = textureLod(u_tex1, uv, 0.0).a;
        o_color = fx_out(vec4(clamp(c, 0.0, 1.0) * a, a));
        return;
    }
    o_color = fx_out(vec4(clamp(c, 0.0, 1.0) * s.a, s.a));
}
