#version 450
// =============================================================================
//  Aurea / shaders / effects / volumetric_light.frag
//
//  Luz volumétrica (IA) — 1.1.6 "Cena 3D". A luz que atravessa o ar com névoa
//  e poeira, na foto ou no vídeo, com a PROFUNDIDADE estimada pela IA:
//    * feixes (god rays): a radiância é integrada do pixel até a luz (GPU
//      Gems 3, cap. 13), com início sorteado por pixel contra o serrilhado;
//    * o mapa de profundidade decide quem bloqueia: o que está mais PERTO que
//      a luz faz sombra no feixe (a cadeira na frente da janela);
//    * o feixe e a névoa crescem com o ar entre a câmera e o fundo;
//    * poeira em três camadas de profundidade, que só brilha dentro da luz e
//      some atrás do que está na frente dela.
//  u_tex1 = disparidade 256² (R, maior = perto), limites em p3.zw.
// =============================================================================
#include "../common/bindings.glsl"
#include "common.glsl"

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o_color;

layout(set = 0, binding = AUREA_TEX0) uniform sampler2D u_tex0;   // a camada
layout(set = 0, binding = AUREA_TEX1) uniform sampler2D u_tex1;   // a disparidade 256²

layout(set = 0, binding = AUREA_PARAMS, std140) uniform Params {
    vec4 uvMap;
    vec4 texel;
    vec4 p0;      // intensidade, comprimento (0..1), limite (0..1), decaimento (0..1)
    vec4 p1;      // luz (px da camada) xy, amostras, fonte (0 áreas claras, 1 ponto)
    vec4 p2;      // região da imagem (px da camada)
    vec4 p3;      // tamanho natural do mapa (px) xy, lo, hi
    vec4 p4;      // névoa (0..1), bloqueio pela profundidade (0..1), perto mínimo da luz (0..1), 1 = há mapa
    vec4 p5;      // poeira (0..1), tamanho da poeira (px), tempo × velocidade, raio da luz (px)
    vec4 p6;      // só a luz, inverter profundidade, 1 = mapa de outra camada, brilho da névoa
    vec4 color;   // cor da luz (linear)
    vec4 fog;     // cor da névoa (linear)
    vec4 lines;   // mapa de outra camada: linhas (x, y) do ponto → px da fonte
    vec4 offset;  // xy = deslocamento das linhas
} p;

float hash12(vec2 q) {
    vec3 a = fract(vec3(q.xyx) * 0.1031);
    a += dot(a, a.yzx + 33.33);
    return fract((a.x + a.y) * a.z);
}
vec2 hash22(vec2 q) {
    vec3 a = fract(vec3(q.xyx) * vec3(0.1031, 0.1030, 0.0973));
    a += dot(a, a.yzx + 33.33);
    return fract((a.xx + a.yz) * a.zy);
}

vec2 layer_px(vec2 uv) { return p.p2.xy + uv * p.p2.zw; }

/// Quão perto (0 longe .. 1 perto) está o que a camada mostra no px.
float near_at(vec2 px) {
    if (p.p4.w < 0.5) return 0.0;
    if (p.p6.z > 0.5) px = vec2(dot(p.lines.xy, px) + p.offset.x, dot(p.lines.zw, px) + p.offset.y);
    vec2 uv = clamp(px / max(p.p3.xy, vec2(1.0)), vec2(0.0), vec2(1.0));
    float d = texture(u_tex1, uv).r;
    float n = clamp((d - p.p3.z) / max(p.p3.w - p.p3.z, 1e-5), 0.0, 1.0);
    return p.p6.y > 0.5 ? 1.0 - n : n;
}

/// Raio (px) da região da fonte: só a luz e o que está em volta dela emitem
/// feixes (como o Sun Beams do Blender sobre a fonte, não sobre todo brilho).
float source_radius() { return max(p.p5.w * 2.5, 0.22 * max(p.p2.z, p.p2.w)); }

vec3 emission(vec2 uv) {
    vec2 px = layer_px(uv);
    if (p.p1.w < 0.5) {
        vec4 c = unpremultiply(texture(u_tex0, uv * p.uvMap.xy + p.uvMap.zw));
        float l = aurea_luma(aurea_linear_to_srgb(max(c.rgb, vec3(0.0))));
        float gate = smoothstep(p.p0.z - 0.08, p.p0.z + 0.08, l) * c.a;
        float r = length(px - p.p1.xy) / source_radius();
        // A cor real da fonte (lâmpada quente, céu frio), um pouco aberta.
        return mix(vec3(aurea_luma(c.rgb)), c.rgb, 0.85) * 1.6 * gate * exp(-r * r);
    }
    float r = length(px - p.p1.xy) / max(p.p5.w, 1.0);
    return vec3(exp(-r * r * 2.5));
}

/// Henyey-Greenstein (g = 0.55, espalhamento para a frente) relativo ao pico:
/// o ar fica mais claro olhando PARA a luz. O ângulo vem da distância na tela
/// até a luz com uma distância focal de ~0.9 da diagonal.
float forward_phase(vec2 px) {
    const float g = 0.55;
    float f = 0.9 * length(p.p2.zw);
    float r = length(px - p.p1.xy) / max(f, 1.0);
    float c = inversesqrt(1.0 + r * r);
    float hg = (1.0 - g * g) / pow(1.0 + g * g - 2.0 * g * c, 1.5);
    float peak = (1.0 - g * g) / pow(1.0 - g, 3.0);
    return hg / peak;
}

/// A luz do ambiente da própria cena (como a luz do mundo no Blender): média
/// em grade fixa (sem fantasmas), pesada pela proximidade do pixel.
vec3 ambient_at(vec2 uv) {
    vec3 sum = vec3(0.0);
    float total = 0.0;
    for (int y = 0; y < 6; ++y) for (int x = 0; x < 6; ++x) {
        vec2 g = (vec2(x, y) + 0.5) / 6.0;
        vec2 d = (g - uv) * vec2(1.0, p.p2.w / max(p.p2.z, 1.0));
        float w = exp(-dot(d, d) * 9.0) + 0.02;
        vec4 c = unpremultiply(texture(u_tex0, g * p.uvMap.xy + p.uvMap.zw));
        sum += max(c.rgb, vec3(0.0)) * w * c.a;
        total += w * c.a;
    }
    return sum / max(total, 1e-4);
}

vec3 soft_knee(vec3 x) {
    const float k = 0.85;
    vec3 over = max(x - k, vec3(0.0));
    return min(x, vec3(k)) + (1.0 - k) * (1.0 - exp(-over / (1.0 - k)));
}

/// O quanto um ponto (perto = `n`) é obstáculo para a luz: mais perto que ela.
float occluder(float n, float lightNear) {
    return smoothstep(lightNear + 0.15, lightNear + 0.35, n) * p.p4.y;
}

/// Normal da superfície pela profundidade da IA (z para a câmera), com a
/// altura em px de `s` × proximidade; derivada em 2 texels do mapa.
vec3 surface_normal(vec2 px, float s) {
    float e = max(max(p.p3.x, p.p3.y) / 256.0 * 2.0, 1.0);
    float hx = (near_at(px + vec2(e, 0.0)) - near_at(px - vec2(e, 0.0))) * s / (2.0 * e);
    float hy = (near_at(px + vec2(0.0, e)) - near_at(px - vec2(0.0, e))) * s / (2.0 * e);
    return normalize(vec3(-hx, -hy, 1.0));
}

/// Poeira em três fatias de profundidade: cobertura (0..1) dos grãos à frente
/// do que a camada mostra neste px.
float dust(vec2 px, float surfaceNear) {
    float sum = 0.0;
    for (int slice = 0; slice < 3; ++slice) {
        float sliceNear = 0.25 + 0.25 * float(slice);              // fundo → frente
        if (p.p4.w > 0.5 && surfaceNear > sliceNear + 0.04) continue; // atrás de algo
        float scale = 0.6 + 0.45 * float(slice);                    // perto = maior
        float cell = max(p.p5.y * 9.0 * scale, 4.0);
        vec2 g = px / cell;
        vec2 base = floor(g);
        for (int y = -1; y <= 1; ++y) for (int x = -1; x <= 1; ++x) {
            vec2 id = base + vec2(x, y) + vec2(37.0 * float(slice), 11.0 * float(slice));
            vec2 h = hash22(id);
            if (hash12(id + 7.13) > p.p5.x) continue;
            float t = p.p5.z * (0.4 + h.x);
            vec2 wobble = vec2(sin(t * 1.7 + h.y * 6.283), cos(t * 1.3 + h.x * 6.283)) * 0.33;
            vec2 at = (base + vec2(x, y) + 0.5 + (h - 0.5) * 0.5 + wobble) * cell;
            float radius = p.p5.y * scale * (0.45 + 0.75 * hash12(id + 3.1));
            float d = length(px - at) / max(radius, 0.5);
            float twinkle = 0.65 + 0.35 * sin(t * 3.0 + h.x * 40.0);
            sum += exp(-d * d * 1.8) * twinkle * (0.5 + 0.5 * scale);
        }
    }
    return clamp(sum, 0.0, 2.0);
}

void main() {
    const vec4 base = texture(u_tex0, v_uv * p.uvMap.xy + p.uvMap.zw);
    const vec2 px = layer_px(v_uv);
    const float surfaceNear = near_at(px);

    // Feixes: do pixel até a luz. A luz que vem de ALÉM de um obstáculo (algo
    // mais perto que a luz, pela profundidade) é cortada: a sombra no feixe.
    vec2 lightUv = (p.p1.xy - p.p2.xy) / max(p.p2.zw, vec2(1.0));
    vec2 path = (lightUv - v_uv) * p.p0.y;
    int samples = int(clamp(p.p1.z, 8.0, 128.0));
    float jitter = hash12(gl_FragCoord.xy + fract(p.p5.z) * 31.0);
    float lightNear = max(near_at(p.p1.xy), p.p4.z);
    float stepPx = length(path * p.p2.zw) / float(samples);
    vec3 shafts = vec3(0.0);
    float weight = 1.0, total = 0.0, transmit = 1.0;
    float decay = mix(0.94, 0.999, clamp(p.p0.w, 0.0, 1.0));
    // Luz nas superfícies: a sombra é o que fica NA FRENTE do raio que vai do
    // ponto até a luz (a profundidade do raio anda do ponto até a da luz).
    const bool relight = p.offset.z > 0.0 && p.p4.w > 0.5;
    float shadow = 1.0;
    for (int i = 0; i < 128; ++i) {
        if (i >= samples) break;
        float t = (float(i) + jitter) / float(samples);
        vec2 q = v_uv + path * t;
        float nq = p.p4.w > 0.5 ? near_at(layer_px(q)) : 0.0;
        if (p.p4.w > 0.5 && p.p4.y > 0.0) transmit *= exp(-occluder(nq, lightNear) * stepPx * 0.25);
        if (relight) {
            float tl = t * p.p0.y;   // fração do caminho até a luz
            float ray = mix(surfaceNear, lightNear, tl);
            shadow *= exp(-smoothstep(0.03, 0.12, nq - ray) * stepPx * 0.06);
        }
        shafts += emission(q) * (weight * transmit);
        total += weight;
        weight *= decay;
    }
    const float phase = forward_phase(px);
    shafts = shafts / max(total, 1e-4) * p.p0.x * p.color.rgb * (0.35 + 0.65 * phase);

    // Distância de verdade: a IA dá disparidade (≈ 1/distância), então o ar
    // até o fundo cresce muito mais que até o meio da cena.
    float dist = 0.6;
    if (p.p4.w > 0.5) {
        const float e = 0.15;
        dist = (1.0 / (e + surfaceNear) - 1.0 / (1.0 + e)) / (1.0 / e - 1.0 / (1.0 + e));
    }
    // Mais ar entre a câmera e a superfície = mais luz espalhada no caminho.
    float air = mix(1.0, 0.25 + 0.75 * sqrt(dist), p.p4.y * p.p4.w);
    shafts *= air;

    vec4 color = base;

    // A luz bate nas superfícies como se estivesse ali (o sujeito e o fundo):
    // difusa pela normal da IA, contraluz na borda virada para a luz (rim do
    // cabelo e do ombro), queda com a distância e sombra do que está na frente.
    if (relight) {
        float s = 0.3 * max(p.p2.z, p.p2.w);
        vec3 n = surface_normal(px, s);
        vec3 l = vec3(p.p1.xy, lightNear * s) - vec3(px, surfaceNear * s);
        float dl = length(l);
        vec3 ld = l / max(dl, 1e-3);
        float diffuse = max((dot(n, ld) + 0.2) / 1.2, 0.0);
        // Contraluz (rim / light wrap): a borda do que está na frente, do lado
        // virado para a luz — logo depois dela, NA DIREÇÃO da luz, a cena fica
        // bem mais longe (o fundo iluminado aparece atrás do cabelo e do ombro).
        vec2 towards = normalize(ld.xy + vec2(1e-5));
        float reach = 0.012 * length(p.p2.zw);
        float drop = max(surfaceNear - near_at(px + towards * reach),
                         surfaceNear - near_at(px + towards * reach * 2.2));
        float rim = smoothstep(0.06, 0.28, drop);
        float falloff = 1.0 / (1.0 + pow(dl / (0.55 * length(p.p2.zw)), 2.0));
        vec3 albedo = color.rgb * 0.85 + vec3(0.06) * color.a;
        float k = p.p0.x * p.offset.z * falloff;
        // Difusa e o banho de luz da sala (o lado da luz esquenta), com sombra.
        vec3 lit = albedo * p.color.rgb * k * (diffuse * 0.6 + 0.22) * shadow;
        // A borda acende mesmo em cabelo escuro (brilho do fio + luz que vaza).
        lit += (albedo * 1.3 + vec3(0.1) * color.a) * p.color.rgb * k * rim * 1.5 * p.offset.w * max(shadow, 0.35);
        color.rgb += lit;
    }

    // Névoa física (Mist/World volume do Blender, Fog 3D do AE): a superfície
    // chega atenuada (transmitância) e o ar soma a luz que espalha — a luz do
    // ambiente da própria cena, levemente tingida, e a da fonte para a frente.
    vec3 inscatter = vec3(0.0);
    float fogAmount = 0.0;
    if (p.p4.x > 0.0) {
        float transmit = exp(-p.p4.x * 3.2 * dist);
        fogAmount = 1.0 - transmit;
        vec3 amb = ambient_at(v_uv);
        float ambL = aurea_luma(amb);
        vec3 tint = p.fog.rgb * (ambL / max(aurea_luma(p.fog.rgb), 1e-3));
        vec3 ambientAir = mix(amb, tint, 0.35) * 0.95;
        vec3 lightAir = p.color.rgb * p.p0.x * 0.45 * p.p6.w * phase;
        inscatter = (ambientAir + lightAir) * fogAmount;
        color.rgb = color.rgb * transmit + inscatter * color.a;
    }

    // Poeira que só aparece dentro da luz.
    vec3 dustLight = vec3(0.0);
    if (p.p5.x > 0.0) {
        float lit = aurea_luma(shafts) + 0.03 * phase * p.p0.x;
        dustLight = p.color.rgb * dust(px, surfaceNear) * lit * 2.2;
    }

    vec3 light = shafts + dustLight;
    if (p.p6.x > 0.5) {
        vec3 only = light + inscatter;
        float a = clamp(aurea_luma(only), 0.0, 1.0);
        o_color = vec4(only, a);
        return;
    }
    // Soma da luz com o realce comprimido suave (sem estourar em branco
    // chapado), só onde a luz entrou.
    vec3 sum = color.rgb + light * max(color.a, 0.0);
    float lit = clamp(aurea_luma(light) * 4.0, 0.0, 1.0);
    o_color = vec4(mix(sum, soft_knee(sum), lit), color.a);
}
