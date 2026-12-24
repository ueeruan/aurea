#version 450
// =============================================================================
//  Aurea / shaders / effects / optical_flares.frag
//
//  Reflexo de lente e Flare 3D: um estilo = uma receita de elementos analíticos
//  (custo fixo por pixel, sem histórico). Dois grupos:
//    LUZ   (no lugar da fonte): clarão, atmosfera, risco, raios e pontas;
//    LENTE (no vidro): anel, arco e reflexos internos na reta luz → espelho.
//  No Flare 3D a LUZ é cortada pixel a pixel pelos objetos que estão na frente
//  dela (Z invertido: maior = mais perto) e a LENTE segue o quanto da fonte
//  ainda aparece. Esse quanto sai de um passe de 1×1 deste mesmo shader.
//  Unidades: `unit` = menor lado da camada × tamanho.
// =============================================================================
#include "../common/bindings.glsl"
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o_color;
layout(set = 0, binding = AUREA_TEX0) uniform sampler2D u_tex0;
layout(set = 0, binding = AUREA_TEX1) uniform sampler2D u_depth;     // profundidade da cena 3D
layout(set = 0, binding = AUREA_TEX2) uniform sampler2D u_visible;   // 1×1: quanto da fonte aparece
layout(set = 0, binding = AUREA_PARAMS, std140) uniform Params {
    vec4 uvMap; vec4 texel;
    vec4 p0;          // luz x, y (px da camada), unit (px), brilho
    vec4 p1;          // centro x, y (px da camada), giro (rad), cintilação 0..1
    vec4 p2;          // região da saída (px da camada)
    vec4 p3;          // reflexos internos 0..∞, risco ×, raios ×, modo clássico
    vec4 color;       // tinta (linear), quanto tingir
    vec4 core;        // brilho largo, queda, miolo, tamanho do miolo
    vec4 coreColor;   // rgb, dispersão (arco-íris) dos raios
    vec4 streak;      // intensidade, comprimento, espessura, risco cruzado
    vec4 streakColor; // rgb, distância do risco gêmeo (0 = um só)
    vec4 rays;        // intensidade, quantos, nitidez, queda
    vec4 rayColor;    // rgb, irregularidade 0..1
    vec4 ring;        // intensidade, raio, largura, separação cromática
    vec4 air;         // atmosfera: rgb, queda (0 = sem)
    vec4 spikes;      // intensidade, quantas, comprimento, espessura
    vec4 arc;         // arco-íris: intensidade, raio, largura, abertura (1 = volta inteira)
    vec4 ghostInfo;   // quantos, intensidade, franja cromática, 1 = passe de visibilidade
    vec4 occlusion;   // Z da fonte, modo (0 sem, 1 atrás, 2 some coberta), 1/composição x, y
    vec4 ghost[8];    // t na reta, tamanho, forma (0 disco, 1 hexágono, 2 anel), suavidade
    vec4 ghostColor[8];
} p;

const float kTau = 6.28318530718;

float hexagon(vec2 q, float r) {
    const vec3 k = vec3(-0.866025404, 0.5, 0.577350269);
    q = abs(q);
    q -= 2.0 * min(dot(k.xy, q), 0.0) * k.xy;
    q -= vec2(clamp(q.x, -k.z * r, k.z * r), r);
    return length(q) * sign(q.y);
}

/// Ruído fixo por índice (o mesmo raio tem sempre o mesmo comprimento).
float hash1(float n) { return fract(sin(n * 12.9898 + 4.1414) * 43758.5453); }

/// 0..1 → vermelho, verde, azul com passagem suave.
vec3 spectrum(float x) {
    const vec3 d = (vec3(x) - vec3(0.2, 0.5, 0.8)) / 0.22;
    return exp(-d * d);
}

/// 1 = nada na frente da fonte neste ponto da composição. Fora do quadro ninguém sabe: livre.
float clear_at(vec2 compPx) {
    const vec2 uv = compPx * p.occlusion.zw;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThanEqual(uv, vec2(1.0)))) return 1.0;
    const ivec2 size = textureSize(u_depth, 0);
    const ivec2 at = clamp(ivec2(uv * vec2(size)), ivec2(0), size - 1);
    return texelFetch(u_depth, at, 0).r > p.occlusion.x ? 0.0 : 1.0;
}

/// Fração da fonte que aparece: disco de 64 amostras em espiral, com peso para o miolo.
float source_visibility() {
    const float radius = max(p.p0.z * 0.03, 3.0);
    float seen = 0.0, total = 0.0;
    for (int i = 0; i < 64; ++i) {
        const float t = (float(i) + 0.5) / 64.0;
        const float a = float(i) * 2.39996323;
        const float w = 1.0 - 0.6 * t;
        seen += w * clear_at(p.p0.xy + vec2(cos(a), sin(a)) * sqrt(t) * radius);
        total += w;
    }
    return smoothstep(0.0, 1.0, seen / total);
}

/// Corte por pixel com borda macia (a cor da cena tem antisserrilhado; o Z não).
float air_mask(vec2 point) {
    const vec2 px = 1.0 / (p.occlusion.zw * vec2(textureSize(u_depth, 0)));
    float m = clear_at(point) * 0.4;
    m += (clear_at(point + vec2(px.x, 0.0)) + clear_at(point - vec2(px.x, 0.0))
        + clear_at(point + vec2(0.0, px.y)) + clear_at(point - vec2(0.0, px.y))) * 0.15;
    return m;
}

/// O desenho clássico (estilo 0), separado em luz e lente: a soma é a de sempre.
void classic(vec2 point, vec2 light, float unit, out vec3 lit, out vec3 lens) {
    const vec2 q = (point - light) / unit;
    const float r = length(q);
    const float core = .004 / (r * r + .0008);
    const float ring = (r - .18) / .016;
    const float halo = exp(-ring * ring) * .1;
    const float streak = exp(-abs(q.y) * 350.0) * exp(-abs(q.x) * 5.0) * .5;
    lit = p.color.rgb * (core + halo + streak);
    lens = vec3(0.0);
    const vec2 axis = p.p1.xy - light;
    for (int i = 0; i < 6; ++i) {
        const float t = .4 + float(i) * .32;
        const float gr = length((point - (light + axis * t)) / unit);
        const float sz = .022 + float(i) * .006;
        const float body = (1.0 - smoothstep(sz * .7, sz, gr)) * .07;
        lens += (i % 2 == 0 ? vec3(.3, .65, 1.0) : vec3(1.0, .4, .2)) * body * p.p3.x;
    }
}

float ghost_shape(vec2 gd, float size, float form, float soft) {
    if (form > 1.5) {   // anel de vidro
        const float band = (length(gd) - size) / max(size * (0.06 + 0.25 * soft), 1e-4);
        return exp(-band * band) * 0.9;
    }
    const float sdf = form > 0.5 ? hexagon(gd, size) : length(gd) - size;
    const float edge = max(soft * size, 1e-4);
    const float body = 1.0 - smoothstep(-edge, edge * 0.25, sdf);
    // Borda um pouco mais clara (a íris): negativo por dentro, sem pow().
    const float off = sdf / max(edge * 0.6, 1e-4);
    // Dentro, um degradê de leve: o vidro nunca é chapado.
    const float slope = 0.55 + 0.45 * clamp(length(gd) / size, 0.0, 1.0);
    return body * 0.6 * slope + exp(-off * off) * 0.6;
}

void styled(vec2 point, vec2 light, float unit, out vec3 lit, out vec3 lens) {
    const vec2 d = (point - light) / unit;
    const float r = length(d);
    const float c = cos(p.p1.z), s = sin(p.p1.z);
    const vec2 q = vec2(c * d.x + s * d.y, -s * d.x + c * d.y);
    const float angle = r > 1e-5 ? atan(q.y, q.x) : 0.0;

    // Clarão: halo exponencial + miolo quente 1/r² (branco no centro) + atmosfera larga.
    const float hot = p.core.z * p.core.w * p.core.w / (r * r + p.core.w * p.core.w);
    lit = p.coreColor.rgb * (p.core.x * exp(-r * p.core.y)) + mix(p.coreColor.rgb, vec3(1.0), clamp(hot, 0.0, 1.0) * 0.7) * hot * 1.6;
    if (p.air.w > 0.0) lit += p.air.rgb * exp(-r * p.air.w);

    // Risco anamórfico: fio fino que afina nas pontas + corpo largo e fraco.
    if (p.streak.x > 0.0) {
        const float len = max(p.streak.y, 1e-4);
        const float along = abs(q.x) / len;
        const float thick = max(p.streak.z, 1e-4) * (1.0 - 0.6 * clamp(along * 0.5, 0.0, 1.0));
        float streak = exp(-abs(q.y) / thick) * exp(-along);
        streak += 0.28 * exp(-abs(q.y) / (p.streak.z * 7.0 + 1e-4)) * exp(-along * 2.2);
        if (p.streakColor.w > 0.0) {   // risco gêmeo, um de cada lado
            const float twin = min(abs(q.y - p.streakColor.w), abs(q.y + p.streakColor.w));
            streak += 0.16 * exp(-twin / (thick * 1.6)) * exp(-along * 2.6);
        }
        streak += p.streak.w * exp(-abs(q.x) / thick) * exp(-abs(q.y) / (len * 0.35));
        lit += mix(p.streakColor.rgb, vec3(1.0), 0.5 * exp(-along * 6.0) * exp(-abs(q.y) / thick)) * (p.streak.x * p.p3.y * streak);
    }
    // Raios em leque, cada um com o próprio comprimento e força.
    if (p.rays.x > 0.0 && p.rays.y >= 2.0) {
        const float count = floor(p.rays.y + 0.5);
        const float at = angle / kTau * count;
        const float id = mod(floor(at + 0.5) + count, count);
        const float spoke = pow(abs(cos(angle * count * 0.5)), max(p.rays.z, 1.0));
        const float wild = clamp(p.rayColor.w, 0.0, 1.0);
        const float reach = mix(1.0, 0.45 + 1.1 * hash1(id), wild);
        const float power = mix(1.0, 0.35 + 1.1 * hash1(id + 37.0), wild);
        const float fall = exp(-r * p.rays.w / reach);
        vec3 tone = p.rayColor.rgb;
        if (p.coreColor.w > 0.0) tone = mix(tone, spectrum(fract(r * 1.4 + 0.25 * hash1(id + 11.0))) * 1.5, p.coreColor.w);
        // Sem miolo (Eclipse): os raios nascem na borda do anel, não dentro do disco.
        const float hole = p.core.x + p.core.z > 0.0 ? 1.0 : smoothstep(p.ring.y * 0.9, p.ring.y * 1.15, r);
        lit += tone * (p.rays.x * p.p3.z * spoke * power * fall * hole);
    }
    // Pontas de difração: largura em distância (não em ângulo), finas até o fim.
    if (p.spikes.x > 0.0 && p.spikes.y >= 1.0) {
        const float step_ = kTau / floor(p.spikes.y + 0.5);
        const float da = angle - floor(angle / step_ + 0.5) * step_;
        const float across = abs(sin(da)) * r;
        const float along = r / max(p.spikes.z, 1e-4);
        const float width = max(p.spikes.w, 1e-4) * (0.35 + 0.65 * exp(-along * 2.0));
        const float line = exp(-across / width) * exp(-along * 1.6) + 0.2 * exp(-across / (width * 5.0)) * exp(-along * 3.0);
        lit += mix(p.rayColor.rgb, vec3(1.0), 0.6 * exp(-along * 3.0)) * (p.spikes.x * p.p3.z * line);
    }

    // Anel cromático (cada canal num raio um pouco diferente).
    lens = vec3(0.0);
    if (p.ring.x > 0.0) {
        const vec3 radius = p.ring.y + vec3(p.ring.w, 0.0, -p.ring.w);
        const vec3 band = (vec3(r) - radius) / max(p.ring.z, 1e-4);
        const vec3 glow = p.ring.x * exp(-band * band);
        if (p.core.x + p.core.z > 0.0) lens += glow;
        else lit += glow;   // Eclipse: o anel é a própria luz, vai para trás dos objetos com ela
    }
    const vec2 toCenter = p.p1.xy - light;
    // Arco-íris do vidro, aberto para o lado oposto ao centro da imagem.
    if (p.arc.x > 0.0) {
        const float x = (r - p.arc.y) / max(p.arc.z, 1e-4) + 0.5;
        const float open = clamp(p.arc.w, 0.0, 1.0);
        const vec2 away = length(toCenter) > 1.0 ? -normalize(toCenter) : vec2(0.0, -1.0);
        const float facing = r > 1e-5 ? dot(d / r, away) * 0.5 + 0.5 : 0.0;
        const float gate = mix(smoothstep(1.0 - open - 0.25, 1.0 - open + 0.35, facing), 1.0, step(0.999, open));
        if (x > -0.6 && x < 1.6) lens += spectrum(1.0 - x) * (p.arc.x * gate);
    }
    // Reflexos internos na reta luz → espelho, com franja de cor na borda.
    const int count = int(p.ghostInfo.x + 0.5);
    for (int i = 0; i < 8; ++i) {
        if (i >= count) break;
        const vec4 g = p.ghost[i];
        const vec2 gd = (point - (light + 2.0 * toCenter * g.x)) / unit;
        const float size = max(g.y, 1e-4);
        if (length(gd) > size * 2.2) continue;
        const float fringe = p.ghostInfo.z;
        const vec3 shape = vec3(ghost_shape(gd, size * (1.0 + fringe), g.z, g.w),
                                ghost_shape(gd, size, g.z, g.w),
                                ghost_shape(gd, size * (1.0 - fringe), g.z, g.w));
        lens += p.ghostColor[i].rgb * shape * (p.ghostInfo.y * p.p3.x);
    }
}

void main() {
    if (p.ghostInfo.w > 0.5) {
        o_color = vec4(source_visibility());
        return;
    }
    const vec2 point = p.p2.xy + v_uv * p.p2.zw;
    const vec2 light = p.p0.xy;
    const float unit = max(p.p0.z, 1.0);
    vec3 lit, lens;
    if (p.p3.w > 0.5) classic(point, light, unit, lit, lens);
    else styled(point, light, unit, lit, lens);
    if (p.occlusion.y > 0.5) {
        const float seen = texelFetch(u_visible, ivec2(0), 0).r;
        lit *= p.occlusion.y > 1.5 ? seen : air_mask(point);
        lens *= seen;
    }
    vec3 flare = (lit + lens) * (p.p0.w * p.p1.w);
    flare = mix(flare, flare * p.color.rgb, clamp(p.color.w, 0.0, 1.0));

    const vec4 base = texture(u_tex0, v_uv * p.uvMap.xy + p.uvMap.zw);
    const float coverage = clamp(max(flare.r, max(flare.g, flare.b)), 0.0, 1.0);
    o_color = vec4(base.rgb + flare, base.a + coverage * (1.0 - base.a));
}
