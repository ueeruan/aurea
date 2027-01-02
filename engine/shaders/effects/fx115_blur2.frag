#version 450
// =============================================================================
//  Aurea / fx115_blur2.frag: lote Desfoque 2 (FxBlur2.cpp), modo em p[0].x.
//
//  1 nitidez     : soma das faixas de detalhe (ou máscara de nitidez rápida)
//  2 bordas      : desfoque que para nas bordas (caminhada com distância)
//  3 mapa grão   : força do gradiente do luma suavizado
//  4 grão        : luma e croma suavizados, o original nas bordas
//  5 faixas      : mapa de bordas do desfaixamento
//  6 difundir    : média de vizinhos parecidos num disco
//  7 juntar      : resultado difundido fora das bordas
//  8 movimento   : zoom, giro e deslocamento ao longo do tempo do obturador
//  9 prisma      : núcleo em anel por canal (íris)
// 10 gama/luzes  : prepara o prisma
//
//  Especificação pelo comportamento medido (build/reference/sapphire-2026.5,
//  LOTE_BLUR2.md); as contas são do Aurea.
// =============================================================================
#include "fx115_common.glsl"

layout(set = 0, binding = AUREA_TEX1) uniform sampler2D u_tex1;
layout(set = 0, binding = AUREA_TEX2) uniform sampler2D u_tex2;
layout(set = 0, binding = AUREA_TEX3) uniform sampler2D u_tex3;
layout(set = 0, binding = AUREA_TEX4) uniform sampler2D u_tex4;

// Texels da camada dentro da textura atual: xy = primeiro texel, zw = quantos.
vec4 layer_texels(vec2 size) {
    const vec2 scale = size / max(u.inRegion.zw, vec2(1e-4));
    const vec2 first = floor(-u.inRegion.xy * scale + 0.5);
    const vec2 count = max(floor(u.layer.xy * scale + 0.5), vec2(1.0));
    return vec4(first, count);
}
float h21(vec2 p, float s) { return fract(sin(dot(p, vec2(12.9898, 78.233)) + s * 37.719) * 43758.5453); }

// --- 2: desfoque que para nas bordas -------------------------------------------
// Caminha a partir do texel para os dois lados; cada passo custa 1 + |Δguia|/T
// (soma dos três canais). Entra enquanto a distância cabe na meia-largura.
vec4 edge_walk(vec2 at, vec2 size, vec2 dir, float h, float invT, int n, float stride, int shape) {
    vec4 sum = texelFetch(u_tex0, ivec2(at), 0);
    float count = 1.0;
    const float lim = h + 0.5;
    // Medido: nítido = janela reta |d| ≤ h + ½; suave = tenda; mais suave = exp(−2(d/(h + ½))²) até 2(h + ½).
    const float reach = shape == 2 ? 2.0 * lim : lim;
    for (int side = -1; side <= 1; side += 2) {
        vec3 g = textureLod(u_tex1, (at + 0.5) / size, 0.0).rgb;
        float d = 0.0;
        for (int k = 1; k <= n; ++k) {
            vec2 q = at + dir * (float(side * k) * stride);
            // Medido: a borda espelha (d c b | a b c d).
            q = mix(q, -q - 1.0, lessThan(q, vec2(0.0)));
            q = mix(q, 2.0 * size - 1.0 - q, greaterThan(q, size - 1.0));
            q = clamp(q, vec2(0.0), size - 1.0);
            const vec3 gq = textureLod(u_tex1, (q + 0.5) / size, 0.0).rgb;
            const vec3 dg = abs(gq - g);
            d += stride * (1.0 + (dg.r + dg.g + dg.b) * invT);
            if (d > reach) break;
            const float a = d / lim;
            const float w = shape == 0 ? 1.0 : (shape == 1 ? max(1.0 - a, 0.0) : exp(-2.0 * a * a));
            sum += texelFetch(u_tex0, ivec2(q + 0.5), 0) * (w * stride);
            count += w * stride;
            g = gq;
        }
    }
    return sum / count;
}

// --- 9: prisma -----------------------------------------------------------------
// Alcance da íris na direção `a` relativo ao raio: polígono de `sides` lados,
// arredondado para o círculo (roundness > 0) ou puxado para estrela (< 0).
float iris(float a, float sides, float round_) {
    if (sides < 2.5) return 1.0;
    // Medido ("mostrar formato" do AE): uma quina aponta para cima, o giro é horário, o raio
    // da quina é o raio do desfoque; estrela puxa o meio dos lados por s^(1 + 3,5|r|);
    // arredondar > 1 aperta as quinas (normalizado pelo maior alcance).
    const float sect = 6.2831853 / sides;
    const float m = mod(a + 1.5707963, sect) - 0.5 * sect;
    const float s = cos(0.5 * sect) / max(cos(m), 0.2);
    if (round_ < 0.0) return pow(s, 1.0 - 3.5 * round_);
    const float r = min(round_, 2.0);
    const float v = s + r * (1.0 - s);
    return r > 1.0 ? v / (cos(0.5 * sect) + r * (1.0 - cos(0.5 * sect))) : v;
}
// Peso de um canal: disco interno (1 − α)/Ri² e anel α/(Ro² − Ri²), borda de meio texel.
float prism_ramp(float r, vec4 k, float ramp) {
    // k: x = raio interno, y = raio externo, z = α (anel), w = suavidade externa
    const float ri = max(k.x, 0.0), ro = max(k.y, ri + 0.25);
    const float inner = clamp((ri - r) * ramp + 0.5, 0.0, 1.0);
    const float outer = k.w > 0.5 ? 1.0 - smoothstep(ro - k.w, ro + 0.5, r) : clamp((ro - r) * ramp + 0.5, 0.0, 1.0);
    const float din = (1.0 - k.z) / max(ri * ri, 0.25);
    const float dring = k.z / max(ro * ro - ri * ri, 0.25);
    float w = inner * din + max(outer - inner, 0.0) * dring;
    // Perfil do bokeh (desfoque de câmera): > 0 cúpula mix(1, 1 − ρ², b), < 0 anel mix(1, ρ^1,5, −b).
    const float b = u.p[6].z;
    if (b != 0.0) {
        const float rho = clamp(r / max(ro, 1e-3), 0.0, 1.0);
        w *= b > 0.0 ? mix(1.0, 1.0 - rho * rho, b) : mix(1.0, pow(rho, 1.5), -b);
    }
    return w;
}
float prism_weight(float r, vec4 k) { return prism_ramp(r, k, 1.0); }

void main() {
    const int mode = int(u.p[0].x + 0.5);
    const vec2 uv = ae_in_uv();

    if (mode == 1) { // nitidez: p[1] = (rápida, amp, limiar, —), p[2] = ganho por faixa, p[3] = (luma, croma), c[0] = rgb
        const vec4 x = textureLod(u_tex0, uv, 0.0);
        vec3 d;
        if (u.p[1].x > 0.5) {
            d = x.rgb - textureLod(u_tex1, uv, 0.0).rgb;
        } else {
            const vec3 g1 = textureLod(u_tex1, uv, 0.0).rgb, g2 = textureLod(u_tex2, uv, 0.0).rgb;
            const vec3 g3 = textureLod(u_tex3, uv, 0.0).rgb, g4 = textureLod(u_tex4, uv, 0.0).rgb;
            const vec3 b[4] = vec3[4](x.rgb - g1, g1 - g2, g2 - g3, g3 - g4);
            d = vec3(0.0);
            for (int k = 0; k < 4; ++k) d += u.p[2][k] * b[k];
        }
        const float dl = fx_luma(d);
        d = (vec3(dl) * u.p[3].x + (d - vec3(dl)) * u.p[3].y) * u.c[0].rgb;
        o_color = vec4(x.rgb + u.p[1].y * d, x.a);
        return;
    }

    if (mode == 2) { // bordas: p[1] = (dir x, dir y, meia-largura, 1/T), p[2] = (passos, passo)
        const vec2 size = vec2(textureSize(u_tex0, 0));
        const vec2 at = floor(v_uv * size);
        o_color = edge_walk(at, size, u.p[1].xy, u.p[1].z, u.p[1].w, int(u.p[2].x + 0.5), max(u.p[2].y, 1.0), int(u.p[2].z + 0.5));
        return;
    }

    if (mode == 3) { // mapa do grão: tex0 = luma suavizado (r); p[1] = (ganho por texel, limiar)
        const vec2 size = vec2(textureSize(u_tex0, 0));
        const vec2 t = 1.0 / size;
        const float gx = 0.5 * (textureLod(u_tex0, uv + vec2(t.x, 0.0), 0.0).r - textureLod(u_tex0, uv - vec2(t.x, 0.0), 0.0).r);
        const float gy = 0.5 * (textureLod(u_tex0, uv + vec2(0.0, t.y), 0.0).r - textureLod(u_tex0, uv - vec2(0.0, t.y), 0.0).r);
        const float e = clamp(u.p[1].x * length(vec2(gx, gy)) - u.p[1].y, 0.0, 1.0);
        o_color = vec4(e, e, e, 1.0);
        return;
    }

    if (mode == 4) { // grão: tex0 = fonte, tex1 = luma suave, tex2 = croma suave, tex3 = bordas; p[1].x = mostrar bordas
        const vec4 x = textureLod(u_tex0, uv, 0.0);
        const float e = textureLod(u_tex3, uv, 0.0).r;
        if (u.p[1].x > 0.5) { o_color = vec4(vec3(e) * x.a, x.a); return; }
        const vec4 l = textureLod(u_tex1, uv, 0.0), c = textureLod(u_tex2, uv, 0.0);
        const vec3 s = vec3(fx_luma(l.rgb)) + (c.rgb - vec3(fx_luma(c.rgb)));
        o_color = vec4(mix(s, x.rgb, e), x.a);
        return;
    }

    if (mode == 5) { // faixas, bordas: p[1] = (limiar em níveis)
        const ivec2 at = ivec2(v_uv * vec2(textureSize(u_tex0, 0)));
        const ivec2 hi = textureSize(u_tex0, 0) - 1;
        const vec3 c = texelFetch(u_tex0, at, 0).rgb;
        float m = 0.0;
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx) {
                const vec3 q = texelFetch(u_tex0, clamp(at + ivec2(dx, dy), ivec2(0), hi), 0).rgb;
                const vec3 d = abs(q - c);
                m = max(m, max(d.r, max(d.g, d.b)));
            }
        const float e = m * 255.0 > u.p[1].x + 1e-3 ? 1.0 : 0.0;
        o_color = vec4(e, e, e, 1.0);
        return;
    }

    if (mode == 6) { // difundir: p[1] = (raio em texels, limiar em níveis, amostras, semente)
        const vec2 size = vec2(textureSize(u_tex0, 0));
        const vec2 at = floor(v_uv * size);
        const vec4 c = texelFetch(u_tex0, ivec2(at), 0);
        const float rad = u.p[1].x, thr = u.p[1].y / 255.0 + 1e-5;
        const int n = int(clamp(u.p[1].z, 1.0, 64.0));
        vec4 sum = c;
        float count = 1.0;
        if (rad >= 0.5)
            for (int i = 0; i < n; ++i) {
                // Pontos espalhados no disco (ângulo áureo), girados por pixel.
                const float a = float(i) * 2.39996323 + 6.2831853 * h21(at, u.p[1].w);
                const float r = rad * sqrt((float(i) + 0.5) / float(n));
                const vec2 q = clamp(at + vec2(cos(a), sin(a)) * r, vec2(0.0), size - 1.0);
                const vec4 s = textureLod(u_tex0, (q + 0.5) / size, 0.0);
                const vec3 d = abs(s.rgb - c.rgb);
                if (max(d.r, max(d.g, d.b)) <= thr) { sum += s; count += 1.0; }
            }
        o_color = sum / count;
        return;
    }

    if (mode == 7) { // juntar: tex0 = fonte, tex1 = difundido·(1 − borda) desfocado, tex2 = bordas, tex3 = (1 − borda) desfocado
        const vec4 x = textureLod(u_tex0, uv, 0.0);
        const float e = clamp(textureLod(u_tex2, uv, 0.0).r, 0.0, 1.0);
        if (u.p[1].x > 0.5) { o_color = vec4(vec3(e) * x.a, x.a); return; }
        const float w = textureLod(u_tex3, uv, 0.0).r;
        const vec4 s = w > 1e-4 ? textureLod(u_tex1, uv, 0.0) / w : x;
        o_color = mix(s, x, e);
        return;
    }
    if (mode == 13) { // peso fora das bordas: p[1].x = 0 cor·peso, 1 só o peso
        const float w = 1.0 - clamp(textureLod(u_tex1, uv, 0.0).r, 0.0, 1.0);
        o_color = u.p[1].x > 0.5 ? vec4(w) : textureLod(u_tex0, uv, 0.0) * w;
        return;
    }
    if (mode == 14) { // bordas crescidas: ×3,5, presas em 1
        const float e = clamp(3.5 * textureLod(u_tex0, uv, 0.0).r, 0.0, 1.0);
        o_color = vec4(e, e, e, 1.0);
        return;
    }

    if (mode == 8) { // movimento
        // p[1] = (centro x, centro y em px da camada, z de, z até)
        // p[2] = (giro de, giro até em rad, deslocamento de x, y)  p[3] = (deslocamento até x, y, viés, amostras)
        // p[4] = (borda x, borda y: 0 nada 1 repetir 2 espelhar, mono, —)
        const vec2 px = ae_px();
        const vec2 L = ae_layer_size();
        // Perto do centro o caminho é curto: uma amostra por texel percorrido basta (p[4].w = texels por px).
        const float way = (length(px - u.p[1].xy) * (abs(u.p[1].w - u.p[1].z) + abs(u.p[2].y - u.p[2].x) * max(u.p[1].z, u.p[1].w))
                         + length(u.p[3].xy - u.p[2].zw)) * u.p[4].w;
        const int n = int(clamp(ceil(way * 1.25) + 2.0, 2.0, clamp(u.p[3].w, 2.0, 512.0)));
        const float bias = clamp(u.p[3].z, 0.0, 1.0);
        vec4 sum = vec4(0.0);
        float total = 0.0;
        for (int i = 0; i < n; ++i) {
            // Medido: as amostras vão do começo ao fim inclusive.
            const float t = n > 1 ? float(i) / float(n - 1) : 0.5;
            const float z = mix(u.p[1].z, u.p[1].w, t);
            const float r = -mix(u.p[2].x, u.p[2].y, t);
            const vec2 sh = mix(u.p[2].zw, u.p[3].xy, t);
            // Medido: o deslocamento entra depois do zoom e do giro.
            const vec2 d = px - u.p[1].xy;
            const float c = cos(r), s = sin(r);
            vec2 q = vec2(c * d.x - s * d.y, s * d.x + c * d.y) * z + u.p[1].xy - sh;
            // Viés da exposição: 0,5 = peso igual; 0 pesa o começo, 1 o fim. Medido: exp(2,2·(2b − 1)·(t − ½)).
            const float w = exp(2.2 * (2.0 * bias - 1.0) * (t - 0.5));
            bool inside = true;
            for (int k = 0; k < 2; ++k) {
                const float m = u.p[4][k];
                if (m > 1.5) { const float pr = 2.0 * L[k]; float v = mod(q[k], pr); q[k] = v > L[k] ? pr - v : v; }
                else if (m > 0.5) q[k] = mod(q[k], L[k]);
                else if (q[k] < 0.0 || q[k] > L[k]) inside = false;
            }
            if (inside) sum += w * textureLod(u_tex0, ae_uv_of_px(q), 0.0);
            total += w;
        }
        vec4 o = sum / max(total, 1e-6);
        if (u.p[4].z > 0.5) o.rgb = vec3(fx_luma(o.rgb));
        o_color = o;
        return;
    }

    if (mode == 9) { // prisma: p[1..3] = núcleo R, G, B; p[4] = (lados, arredondar, girar rad, altura rel.)
        // p[5] = (meio alcance em texels, gama, ruído, frequência), p[6] = (distorção, centro x/y em uv, —)
        const vec2 size = vec2(textureSize(u_tex0, 0));
        const vec2 at = floor(v_uv * size);
        const int m = int(clamp(u.p[5].x, 0.0, 40.0));
        const float relH = max(u.p[4].w, 0.01);
        // Distorção de croma: a separação cresce com a distância ao centro.
        const float dist = length((v_uv - 0.5) * 2.0);
        const float grow = 1.0 + u.p[6].x * dist * dist;
        vec4 kr = u.p[1], kb = u.p[3];
        const vec4 kg = u.p[2];
        kr.xy = kg.xy + (kr.xy - kg.xy) * grow;
        kb.xy = kg.xy + (kb.xy - kg.xy) * grow;
        const vec4 Lt = layer_texels(size);
        const int edge = int(u.p[6].w + 0.5);
        if (u.p[6].y > 0.5) { // mostrar o formato no meio da camada
            // Medido: o formato mostrado tem o raio da largura (o desfoque usa 1,03×).
            // Medido: centro no texel (largura/2, (altura − 1)/2 para baixo).
            const vec2 e = (at - (Lt.xy + vec2(floor(0.5 * Lt.z), floor(0.5 * (Lt.w - 1.0))))) * vec2(1.0, 1.0 / relH) * 1.03;
            const float r = length(e) / max(iris(atan(e.y, e.x) - u.p[4].z, u.p[4].x, u.p[4].y), 0.05);
            vec3 c;
            const vec4 ks[3] = vec4[3](kr, kg, kb);
            for (int k = 0; k < 3; ++k) {
                const vec4 q = ks[k];
                const float peak = max((1.0 - q.z) / max(q.x * q.x, 0.25), q.z / max(q.y * q.y - q.x * q.x, 0.25));
                c[k] = prism_weight(r, q) / max(peak, 1e-9);
            }
            // Medido: o formato aparece sobre fundo transparente.
            c = clamp(c, 0.0, 1.0);
            o_color = vec4(c, max(c.r, max(c.g, c.b)));
            return;
        }
        vec3 acc = vec3(0.0), ws = vec3(0.0);
        float aacc = 0.0;
        // O que vale para o pixel inteiro fica fora do laço (até 57×57 voltas); as contas são as mesmas.
        const bool disk = u.p[4].x < 2.5;                                       // sem ângulo: iris() = 1
        const bool plain = kr.z == 0.0 && kg.z == 0.0 && kb.z == 0.0 && u.p[6].z == 0.0;   // sem anel nem bokeh
        const vec3 ri = max(vec3(kr.x, kg.x, kb.x), vec3(0.0));
        const vec3 din = vec3(1.0) / max(ri * ri, vec3(0.25));
        const vec3 ro = max(vec3(kr.y, kg.y, kb.y), ri + 0.25);
        const float far_ = max(ro.r, max(ro.g, ro.b)) + 0.5;                    // daqui em diante todo peso é 0
        const vec2 from = at - Lt.xy;
        const bool inner = all(greaterThanEqual(from - float(m), vec2(0.0))) && all(lessThanEqual(from + float(m), Lt.zw - 1.0));   // a janela não toca a borda
        // Miolo do núcleo: onde o peso não muda, um bloco 4×4 é uma leitura da média pronta (u_tex1, modo 17). Na beira,
        // cada 2×2 é uma leitura no centro de peso dos quatro texels. Perto da borda da camada, estrela e ruído: texel a texel.
        const bool blocks = m >= 8 && u.p[5].z <= 0.0 && (disk || u.p[4].y >= 0.0) && max(kr.w, max(kg.w, kb.w)) <= 0.5
            && all(greaterThanEqual(from - float(m), vec2(0.0))) && all(lessThanEqual(from + float(m + 4), Lt.zw - 1.0));
        if (blocks) {
            const float slope = max(1.0, 1.0 / relH) * (disk ? 1.0 : 1.0 / max(cos(3.14159265 / max(u.p[4].x, 3.0)), 0.2));
            const vec3 ri1 = vec3(kr.x, kg.x, kb.x);
            const float half4 = 2.1214 * slope, half2 = 0.7072 * slope;
            const int count = (2 * m + 4) / 4;
            for (int by = 0; by < count; ++by)
                for (int bx = 0; bx < count; ++bx) {
                    const ivec2 corner = ivec2(4 * bx - m, 4 * by - m);
                    const vec2 em = (vec2(corner) + 1.5) * vec2(1.0, 1.0 / relH);
                    const float rm = disk ? length(em) : length(em) / max(iris(atan(-em.y, -em.x) - u.p[4].z, u.p[4].x, u.p[4].y), 0.05);
                    if (rm - half4 >= far_) continue;
                    if (all(greaterThan(abs(ri1 - rm), vec3(0.5 + half4))) && all(greaterThan(abs(ro - rm), vec3(0.5 + half4)))) {
                        const vec3 w = 16.0 * (plain ? clamp(ri - rm + 0.5, vec3(0.0), vec3(1.0)) * din
                                                     : vec3(prism_weight(rm, kr), prism_weight(rm, kg), prism_weight(rm, kb)));
                        const vec4 s = texelFetch(u_tex1, ivec2(at) + corner + 1, 0);
                        acc += w * s.rgb; ws += w; aacc += w.g * s.a;
                        continue;
                    }
                    for (int q = 0; q < 4; ++q) {
                        const vec2 c2 = vec2(corner + 2 * ivec2(q & 1, q >> 1));
                        const vec2 e = (c2 + 0.5) * vec2(1.0, 1.0 / relH);
                        const float r = disk ? length(e) : length(e) / max(iris(atan(-e.y, -e.x) - u.p[4].z, u.p[4].x, u.p[4].y), 0.05);
                        if (r - half2 >= far_) continue;
                        // Média do peso nos quatro texels: a beira de um texel vista por um bloco de dois.
                        const vec3 w = 4.0 * (plain ? clamp((ri - r) * 0.55 + 0.5, vec3(0.0), vec3(1.0)) * din
                                                    : vec3(prism_ramp(r, kr, 0.55), prism_ramp(r, kg, 0.55), prism_ramp(r, kb, 0.55)));
                        const vec4 s = textureLod(u_tex0, (at + c2 + 1.0) / size, 0.0);
                        acc += w * s.rgb; ws += w; aacc += w.g * s.a;
                    }
                }
        }
        if (!blocks)
        for (int dy = -m; dy <= m; ++dy)
            for (int dx = -m; dx <= m; ++dx) {
                const vec2 o = vec2(dx, dy);
                const vec2 e = vec2(o.x, o.y / relH);
                const float rr = length(e);
                // Juntar (gather) usa o núcleo espelhado: o polígono ímpar vira de ponta-cabeça.
                float r = disk ? rr : rr / max(iris(atan(-e.y, -e.x) - u.p[4].z, u.p[4].x, u.p[4].y), 0.05);
                if (u.p[5].z > 0.0) r *= 1.0 + u.p[5].z * 0.15 * (h21(floor(e * u.p[5].w * 0.05), 3.1) - 0.5);
                if (r >= far_) continue;
                const vec3 w = plain ? clamp(ri - r + 0.5, vec3(0.0), vec3(1.0)) * din
                                     : vec3(prism_weight(r, kr), prism_weight(r, kg), prism_weight(r, kb));
                if (w.r + w.g + w.b <= 0.0) continue;
                // Borda da camada: 0 transparente, 1 repete, 2 espelha (d c b | a b c d).
                vec2 q = at + o - Lt.xy;
                bool outside = false;
                for (int k = 0; k < 2 && !inner; ++k) {
                    const float n = Lt[k + 2];
                    if (edge == 0) { if (q[k] < 0.0 || q[k] > n - 1.0) outside = true; }
                    else if (edge == 1) q[k] = clamp(q[k], 0.0, n - 1.0);
                    else if (n > 1.5) { const float pr = 2.0 * (n - 1.0); float mm = mod(q[k], pr); q[k] = mm > n - 1.0 ? pr - mm : mm; } // espelho no centro do texel da beira
                }
                const vec4 s = outside ? vec4(0.0) : texelFetch(u_tex0, ivec2(clamp(Lt.xy + q, vec2(0.0), size - 1.0)), 0);
                acc += w * s.rgb;
                ws += w;
                aacc += w.g * s.a;
            }
        vec3 c = acc / max(ws, vec3(1e-9));
        if (u.p[7].x > 0.5) c = vec3(fx_luma(c));
        const float a = aacc / max(ws.g, 1e-9);
        const float g = max(u.p[5].y, 0.1);
        c = pow(max(c, vec3(0.0)), vec3(1.0 / g));
        o_color = vec4(c, a);
        return;
    }

    if (mode == 17) { // média de 4×4 texels (de −1 a +2), sem reduzir a imagem: os blocos do miolo do prisma
        const vec2 t1 = 1.0 / vec2(textureSize(u_tex0, 0));
        o_color = 0.25 * (textureLod(u_tex0, v_uv + vec2(-0.5, -0.5) * t1, 0.0) + textureLod(u_tex0, v_uv + vec2(1.5, -0.5) * t1, 0.0)
                        + textureLod(u_tex0, v_uv + vec2(-0.5, 1.5) * t1, 0.0) + textureLod(u_tex0, v_uv + vec2(1.5, 1.5) * t1, 0.0));
        return;
    }

    if (mode == 11) { // limiar da nitidez: tex0 = fonte, tex1 = afiada, tex2 = (média Y, média Y²); p[1] = (t, c, p)
        const vec4 x = textureLod(u_tex0, uv, 0.0), s = textureLod(u_tex1, uv, 0.0);
        const vec2 st = textureLod(u_tex2, uv, 0.0).rg;
        const float sd = sqrt(max(st.y - st.x * st.x, 0.0));
        const float tp = pow(max(u.p[1].x, 0.0), u.p[1].z), cp = pow(u.p[1].y * sd, u.p[1].z);
        const float w = tp / max(tp + cp, 1e-20);
        o_color = vec4(x.rgb + w * (s.rgb - x.rgb), x.a);
        return;
    }
    if (mode == 12) { // estatística do luma: (Y, Y², 0, 1)
        const float y = textureLod(u_tex0, uv, 0.0).r;
        o_color = vec4(y, y * y, 0.0, 1.0);
        return;
    }
    if (mode == 15) { // fonte das bordas: luma da cor reta, ou o alfa (p[1].x)
        const vec4 x = textureLod(u_tex0, uv, 0.0);
        const float v = u.p[1].x > 0.5 ? x.a : fx_luma(fx_straight(x));
        o_color = vec4(v, v, v, 1.0);
        return;
    }
    if (mode == 16) { // misturar pela borda: tex0 = fonte, tex1 = desfocada, tex2 = bordas; p[1].x = mostrar bordas
        const vec4 x = textureLod(u_tex0, uv, 0.0);
        const float e = clamp(textureLod(u_tex2, uv, 0.0).r, 0.0, 1.0);
        if (u.p[1].x > 0.5) { o_color = vec4(vec3(e), 1.0); return; } // medido: as bordas saem opacas
        o_color = mix(x, textureLod(u_tex1, uv, 0.0), e);
        return;
    }
    if (mode == 10) { // prisma, preparar: p[1] = (gama, reforço das luzes, limiar)
        vec4 x = textureLod(u_tex0, uv, 0.0);
        const float th = clamp(u.p[1].z, 0.0, 0.999);
        // Medido: reforço pelo maior canal, x·(1 + 64·reforço·(máx − limiar)/(1 − limiar)).
        const float mc = max(x.r, max(x.g, x.b));
        x.rgb *= 1.0 + 64.0 * u.p[1].y * max(mc - th, 0.0) / (1.0 - th);
        x.rgb = pow(max(x.rgb, vec3(0.0)), vec3(max(u.p[1].x, 0.1)));
        o_color = x;
        return;
    }
    o_color = textureLod(u_tex0, uv, 0.0);
}
