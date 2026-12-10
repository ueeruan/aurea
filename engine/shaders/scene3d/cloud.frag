#version 450
#include "common/cloud_block.glsl"
#include "common/hdr.glsl"
#include "common/cloud_push.glsl"

// =============================================================================
//  NUVEM 3D. Dois caminhos no mesmo shader:
//   - nuvem ANTIGA (sem o efeito "Nuvem 3D", u.cloudHead.x = 0): o campo de
//     sempre, sem mudar um número (projetos antigos abrem iguais);
//   - KIT DE CÉU (u.cloudHead.x = 1): tipo, semente, lóbulos, lâmina, base,
//     erosão, vento e luz física (Beer-Lambert com sombra própria, fase
//     Henyey-Greenstein de dois lobos, efeito "powder", espalhamento múltiplo
//     aproximado, céu em cima e chão escuro embaixo). Ver Cloud3D.hpp.
//  Espaço da caixa p ∈ [−0,5; 0,5]³; espaço do ruído q = p · dims.
// =============================================================================

layout(location = 0) in vec3 v_local;
layout(location = 0) out vec4 o_color;
layout(location = 1) out vec4 o_scene;

// --- Nuvem antiga -------------------------------------------------------------
float cloud_hash(vec3 p) {
    p = fract(p * 0.1031 + vec3(0.11, 0.37, 0.73));
    p += dot(p, p.yzx + 33.33);
    return fract((p.x + p.y) * p.z);
}

float cloud_noise(vec3 p) {
    vec3 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    float a = mix(cloud_hash(i), cloud_hash(i + vec3(1, 0, 0)), f.x);
    float b = mix(cloud_hash(i + vec3(0, 1, 0)), cloud_hash(i + vec3(1, 1, 0)), f.x);
    float c = mix(cloud_hash(i + vec3(0, 0, 1)), cloud_hash(i + vec3(1, 0, 1)), f.x);
    float d = mix(cloud_hash(i + vec3(0, 1, 1)), cloud_hash(i + vec3(1, 1, 1)), f.x);
    return mix(mix(a, b, f.y), mix(c, d, f.y), f.z);
}

float cloud_envelope(vec3 p) {
    float base = length((p - vec3(0.0, -0.12, 0.0)) / vec3(0.42, 0.20, 0.34));
    float crown = length((p - vec3(-0.08, 0.11, -0.04)) / vec3(0.28, 0.32, 0.27));
    float side = length((p - vec3(0.18, 0.02, 0.07)) / vec3(0.22, 0.25, 0.24));
    return 1.0 - min(base, min(crown, side));
}

float cloud_density(vec3 p, float detail, bool shadow) {
    float edge = 0.5 - max(abs(p.x), max(abs(p.y), abs(p.z)));
    if (edge <= 0.0) return 0.0;
    float core = cloud_envelope(p);
    if (core < -0.32) return 0.0;
    float erosion = cloud_noise(8.0 * p + 17.0) - 0.5;
    if (!shadow) {
        erosion += (cloud_noise(19.0 * p + 31.0) - 0.5) * (0.3 + 0.45 * detail);
        erosion += (cloud_noise(44.0 * p + 43.0) - 0.5) * (0.12 + 0.24 * detail);
    }
    float fill = smoothstep(-0.13, 0.44, core + erosion * (0.46 + 0.35 * detail));
    // Delay the transition to zero at the bounding box to avoid geometric edges.
    return fill * smoothstep(0.0, 0.065, edge) * smoothstep(-0.36, -0.18, p.y);
}

// Ray segment from a point already on or inside the box of half size `half`.
float box_exit(vec3 p, vec3 ray, vec3 halfSize) {
    vec3 bound = mix(-halfSize, halfSize, greaterThanEqual(ray, vec3(0.0)));
    vec3 safeRay = mix(vec3(-1.0), vec3(1.0), greaterThanEqual(ray, vec3(0.0))) * max(abs(ray), vec3(1e-5));
    vec3 distances = (bound - p) / safeRay;
    return max(0.0, min(distances.x, min(distances.y, distances.z)));
}

float cloud_exit(vec3 p, vec3 ray) { return box_exit(p, ray, vec3(0.5)); }

// --- Kit de céu: ruído ----------------------------------------------------------
// Hash inteiro (sem seno, sem período visível dentro da faixa de 32 bits).
float kit_rand(ivec3 c) {
    uvec3 x = uvec3(c) * uvec3(1597334673u, 3812015801u, 2798796415u);
    uint n = (x.x ^ x.y ^ x.z) * 1597334673u;
    n ^= n >> 16u;
    return float(n >> 8u) * (1.0 / 16777216.0);
}

float kit_noise(vec3 p) {
    vec3 i = floor(p);
    vec3 f = p - i;
    vec3 w = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    ivec3 c = ivec3(i);
    float a = mix(kit_rand(c), kit_rand(c + ivec3(1, 0, 0)), w.x);
    float b = mix(kit_rand(c + ivec3(0, 1, 0)), kit_rand(c + ivec3(1, 1, 0)), w.x);
    float d = mix(kit_rand(c + ivec3(0, 0, 1)), kit_rand(c + ivec3(1, 0, 1)), w.x);
    float e = mix(kit_rand(c + ivec3(0, 1, 1)), kit_rand(c + ivec3(1, 1, 1)), w.x);
    return mix(mix(a, b, w.y), mix(d, e, w.y), w.z);
}

// Cada oitava gira o domínio (sem alinhamento com os eixos, sem repetição).
const mat3 KIT_ROT = mat3(0.00, 0.80, 0.60, -0.80, 0.36, -0.48, -0.60, -0.48, 0.64);

float kit_fbm(vec3 p, int first, int count, float billowMix) {
    float sum = 0.0, amp = 1.0, norm = 0.0;
    for (int o = 0; o < 6; ++o) {
        if (o >= first + count) break;
        if (o >= first) {
            float n = kit_noise(p);
            n = mix(n, abs(2.0 * n - 1.0), billowMix);
            sum += amp * n;
            norm += amp;
        }
        amp *= 0.5;
        p = KIT_ROT * p * 2.03;
    }
    return norm > 0.0 ? sum / norm : 0.5;
}

// --- Kit de céu: ruído da qualidade Alta/Ultra ------------------------------------
// Hash de 3 saídas (PCG 3D): um ponto por célula no Worley, um gradiente no Perlin.
uvec3 kit_pcg3(uvec3 v) {
    v = v * 1664525u + 1013904223u;
    v.x += v.y * v.z; v.y += v.z * v.x; v.z += v.x * v.y;
    v ^= v >> 16u;
    v.x += v.y * v.z; v.y += v.z * v.x; v.z += v.x * v.y;
    return v;
}

vec3 kit_rand3(ivec3 c) { return vec3(kit_pcg3(uvec3(c)) >> 8u) * (1.0 / 16777216.0); }

// Perlin (gradiente), 0..1.
float kit_perlin(vec3 p) {
    vec3 i = floor(p);
    vec3 f = p - i;
    vec3 w = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    ivec3 c = ivec3(i);
    float n[8];
    for (int k = 0; k < 8; ++k) {
        ivec3 o = ivec3(k & 1, (k >> 1) & 1, (k >> 2) & 1);
        vec3 g = kit_rand3(c + o) * 2.0 - 1.0;
        n[k] = dot(g, f - vec3(o));
    }
    float x0 = mix(n[0], n[1], w.x), x1 = mix(n[2], n[3], w.x);
    float x2 = mix(n[4], n[5], w.x), x3 = mix(n[6], n[7], w.x);
    return clamp(0.5 + 0.9 * mix(mix(x0, x1, w.y), mix(x2, x3, w.y), w.z), 0.0, 1.0);
}

// Worley (F1, distância ao ponto mais próximo), 0 no ponto .. ~1 longe dele.
float kit_worley(vec3 p) {
    vec3 i = floor(p);
    vec3 f = p - i;
    ivec3 c = ivec3(i);
    float best = 8.0;
    for (int z = -1; z <= 1; ++z)
        for (int y = -1; y <= 1; ++y)
            for (int x = -1; x <= 1; ++x) {
                ivec3 o = ivec3(x, y, z);
                vec3 r = vec3(o) + kit_rand3(c + o) - f;
                best = min(best, dot(r, r));
            }
    return clamp(sqrt(best), 0.0, 1.0);
}

// Perlin-Worley da forma (≈ um ciclo por lóbulo): o Worley invertido faz os
// "couve-flores" e o Perlin abre e fecha as células, para não virar bolha.
float kit_pw_at(vec3 p) {
    float per = 0.65 * kit_perlin(p) + 0.35 * kit_perlin(KIT_ROT * p * 2.03);
    float puffs = 1.0 - kit_worley(p * 1.3);
    return clamp(puffs * (0.45 + 0.95 * per), 0.0, 1.0);
}

// Detalhe fino em Worley: invertido (fofo) em cima, direto (fiapos) embaixo.
float kit_wd_at(vec3 p, bool ultra) {
    float w = kit_worley(p);
    if (ultra) w = 0.68 * w + 0.32 * kit_worley(KIT_ROT * p * 2.1);
    return w;
}

// Os dois com o laço sem emenda (a mesma mistura de ciclos do kit_detail).
float kit_pw(vec3 nq) {
    float scale = u.cloud[5].x;
    float loopW = u.cloud[9].w;
    float v = kit_pw_at((nq + u.cloud[9].xyz * scale) * 0.85);
    if (loopW >= 0.0) v = mix(v, kit_pw_at((nq + u.cloud[11].xyz * scale) * 0.85), loopW);
    return v;
}

float kit_wd(vec3 nq, bool ultra) {
    float scale = u.cloud[5].x;
    float loopW = u.cloud[9].w;
    float v = kit_wd_at((nq + u.cloud[10].xyz * scale) * 1.6, ultra);
    if (loopW >= 0.0) v = mix(v, kit_wd_at((nq + u.cloud[12].xyz * scale) * 1.6, ultra), loopW);
    return v;
}

// --- Kit de céu: forma ----------------------------------------------------------
float smax_poly(float a, float b, float k) {
    float h = max(k - abs(a - b), 0.0) / k;
    return max(a, b) + h * h * k * 0.25;
}

vec3 kit_dims() { return u.cloud[0].xyz; }

// Campo da forma (positivo dentro, em "frações de lóbulo"); `valley` = quão
// perto da emenda entre dois lóbulos (para cavar os vales).
float kit_shape(vec3 q, out float valley) {
    vec3 dims = kit_dims();
    vec3 halfSize = 0.5 * dims;
    // Vento: o topo escorrega a favor do vento (cisalhamento).
    float h01 = clamp(q.y / max(dims.y, 1e-3) + 0.5, 0.0, 1.0);
    vec2 wind = u.cloud[8].xy;
    q.xz -= wind * (u.cloud[8].w * h01 * h01);
    // O topo se abre (bigorna, pluma).
    vec4 c3 = u.cloud[3];
    float spreadT = clamp((q.y - c3.y) / max(0.02, halfSize.y - c3.y), 0.0, 1.0);
    vec3 ql = q;
    ql.xz /= 1.0 + c3.z * spreadT * spreadT;
    vec3 an = u.cloud[1].xyz;
    float k = u.cloud[1].w;
    int n = int(u.cloud[0].w + 0.5);
    float field = -4.0, best = -4.0, second = -4.0;
    for (int i = 0; i < CLOUD_LOBES; ++i) {
        if (i >= n) break;
        vec4 lobe = u.cloud[CLOUD_LOBE_BASE + i];
        if (lobe.w <= 1e-4) continue;
        float s = 1.0 - length((ql - lobe.xyz) * an) / lobe.w;
        field = smax_poly(field, s, k);
        if (s > best) { second = best; best = s; } else if (s > second) { second = s; }
    }
    valley = second > -0.35 ? 1.0 - clamp((best - second) / 0.3, 0.0, 1.0) : 0.0;
    // Contorno grosso: um ruído largo (≈ um ciclo por lóbulo) tira a cara de
    // esfera dos lóbulos. Fora do alcance do ruído não muda nada: pula.
    float warp = u.cloud[16].w;
    if (warp > 0.0 && field > -0.6 * warp) {
        vec3 wq = (ql + u.cloud[7].zxy) * (0.5 * u.cloud[5].x) * u.cloud[6].xyz;
        field += warp * (2.0 * kit_noise(wq) - 1.0) * 0.6;
    }
    // Lâmina horizontal com contorno arredondado (estrato, névoa, véu).
    vec4 sh = u.cloud[2];
    if (sh.x > 0.0) {
        float yc = sh.y + sh.w * q.z;
        // Um ruído largo recorta o contorno e engrossa/afina a lâmina: o
        // estrato vira um lençol com relevo e borda irregular, não um disco.
        float nf = kit_noise((q + u.cloud[7].xyz) * vec3(2.3, 1.1, 2.3) * max(0.6, u.cloud[5].x * 0.4));
        float band = 1.0 - abs(q.y - yc) / (sh.z * (0.55 + 0.9 * nf));
        float foot = (0.41 - length(q.xz / max(dims.xz, vec2(1e-3)))) * 5.0 + (nf - 0.5) * 1.8;
        field = smax_poly(field, sh.x * min(band, foot), k);
    }
    // Base plana, topo achatado, rarefação com a altura e a guarda da caixa.
    vec4 c4 = u.cloud[4];
    if (c3.w > -100.0) field = min(field, (q.y - c3.w) / c4.x);
    field = min(field, (c4.y - q.y) / max(0.02, 0.06 * dims.y));
    field -= c3.x * h01;
    vec3 room = halfSize - abs(q);
    field = min(field, min(room.x, min(room.y, room.z)) / 0.03);
    return field;
}

// O ruído fino no instante (com o laço sem emenda: mistura do ciclo atual com
// o anterior, peso 0 no começo e 1 no fim — o fim volta a ser o começo).
float kit_detail(vec3 nq, int octaves, float billowMix) {
    float scale = u.cloud[5].x;
    float loopW = u.cloud[9].w;
    int low = min(octaves, 2);
    int high = octaves - low;
    vec3 a = nq + u.cloud[9].xyz * scale;
    vec3 b = (nq + u.cloud[10].xyz * scale) * 2.7;
    float n = kit_fbm(a, 0, low, billowMix);
    if (high > 0) n = mix(n, kit_fbm(b, 0, high, billowMix), 0.35);
    if (loopW >= 0.0) {
        vec3 a2 = nq + u.cloud[11].xyz * scale;
        vec3 b2 = (nq + u.cloud[12].xyz * scale) * 2.7;
        float m = kit_fbm(a2, 0, low, billowMix);
        if (high > 0) m = mix(m, kit_fbm(b2, 0, high, billowMix), 0.35);
        n = mix(n, m, loopW);
    }
    return n;
}

float kit_density(vec3 q, int octaves, float detailGain) {
    float valley;
    float shape = kit_shape(q, valley);
    if (shape <= 0.0) return 0.0;
    vec4 c4 = u.cloud[4];
    vec4 c5 = u.cloud[5];
    float erosionAmp = c4.z * detailGain;
    float soft = c4.w;
    float d;
    float density;
    if (octaves >= 4) {
        // ALTA/ULTRA (Schneider, Horizon Zero Dawn): a forma vira uma densidade
        // que sobe da borda para o miolo, e o ruído só a REMAPEIA —
        // remap(d, erosão·k, 1, 0, 1) — com k menor por dentro: tira material
        // da borda, quase nada do miolo; a nuvem não se parte.
        vec3 nq = (q + u.cloud[7].xyz) * c5.x * u.cloud[6].xyz;
        float ramp = min(soft + 0.5 * erosionAmp + 0.25, 0.6);
        float dshape = smoothstep(0.0, ramp, shape - c5.w * valley);
        if (dshape <= 0.0) return 0.0;
        vec3 dims = kit_dims();
        float h01 = clamp(q.y / max(dims.y, 1e-3) + 0.5, 0.0, 1.0);
        float soft01 = clamp((soft - 0.06) / 0.24, 0.0, 1.0);
        float k = mix(1.0, 0.45, soft01);
        if (u.cloud[12].w > 0.5) k *= 0.35;   // lenticular e rolo: lisos
        // Bigorna: lâmina lisa no topo; só a borda dela se desfia.
        float anvil = u.cloud[11].w * smoothstep(u.cloud[3].y, u.cloud[3].y + 0.25 * dims.y, q.y);
        float kin = k * (1.0 - 0.75 * dshape) * mix(1.0, 1.0 - dshape, anvil);
        // Perlin-Worley: afina (nunca apaga — fica o véu que une as células).
        float pw = kit_pw(nq);
        float lo1 = min((1.0 - pw) * (0.55 * erosionAmp + 0.3) * kin, 0.6 * dshape);
        float d0 = (dshape - lo1) / max(1e-3, 1.0 - lo1);
        density = d0;
        if (d0 < 0.98 && kin > 0.01) {
            // Worley fino: recorta a borda (fofo em cima, fiapos embaixo).
            float w = kit_wd(nq, octaves >= 5);
            float det = mix(w, 1.0 - w, clamp(0.05 + 0.5 * c5.z + 0.6 * h01, 0.0, 1.0));
            det = det * det * (3.0 - 2.0 * det);
            float lo2 = det * (0.6 * erosionAmp + 0.55) * kin;
            density = clamp((d0 - lo2) / max(1e-3, 1.0 - lo2), 0.0, 1.0);
        }
        // Por dentro a densidade varia; a borda fica translúcida (a rampa).
        density *= mix(mix(0.5, 0.85, soft01), 1.0, pw);
        if (c5.y > 0.0 && density < 1.0) {
            vec2 wind = u.cloud[8].xy;
            vec3 wq = vec3(dot(q.xz, wind), q.y, dot(q.xz, vec2(-wind.y, wind.x)));
            vec3 sq = (wq + u.cloud[7].zxy) * c5.x * vec3(0.35, 3.2, 3.2) + vec3(dot(u.cloud[10].xz, wind) * c5.x, 0.0, 0.0);
            float streak = smoothstep(0.3, 0.75, kit_noise(sq));
            density *= mix(1.0, streak, c5.y * (1.0 - density) * (1.0 - anvil * dshape));
        }
    // Por dentro o ruído não muda nada: pula (o custo fica só na borda).
    } else if (shape > soft + erosionAmp + c5.w) {
        density = 1.0;
    } else {
        vec3 nq = (q + u.cloud[7].xyz) * c5.x * u.cloud[6].xyz;
        float n = kit_detail(nq, octaves, c5.z);
        d = shape - erosionAmp * (1.0 - n) - c5.w * valley;
        density = clamp(d / soft, 0.0, 1.0);
        // Fiapos: na borda o ruído estirado ao longo do vento corta a nuvem em fibras.
        if (c5.y > 0.0 && density < 1.0) {
            vec2 wind = u.cloud[8].xy;
            vec3 wq = vec3(dot(q.xz, wind), q.y, dot(q.xz, vec2(-wind.y, wind.x)));
            vec3 sq = (wq + u.cloud[7].zxy) * c5.x * vec3(0.35, 3.2, 3.2) + vec3(dot(u.cloud[10].xz, wind) * c5.x, 0.0, 0.0);
            float streak = smoothstep(0.3, 0.75, kit_noise(sq));
            density *= mix(1.0, streak, c5.y * (1.0 - density));
        }
    }
    float cell = u.cloud[6].w;
    if (cell > 0.0 && density > 0.0) {
        float c = kit_noise((q + u.cloud[7].yzx) * u.cloud[7].w);
        density *= mix(1.0, smoothstep(0.32, 0.68, c), cell);
    }
    // Estilos sem ruído (todas as qualidades, custo de um seno):
    float style = u.cloud[12].w;
    if (style > 0.5 && density > 0.0) {
        vec3 dims = kit_dims();
        if (style < 1.5) {
            // Lenticular: pratos empilhados, com frestas finas entre as camadas.
            float y = (q.y / max(dims.y, 1e-3) + 0.5) * 6.0 + 0.12 * sin(q.x * 9.0 + q.z * 7.0);
            float gap = abs(fract(y) - 0.5) * 2.0;
            density *= mix(1.0, 0.04, smoothstep(0.6, 0.9, gap));
        } else {
            // Rolo: estrias em espiral ao longo do eixo (o tubo gira).
            vec2 r = q.yz / max(0.5 * dims.yz, vec2(1e-3));
            float s = sin(2.0 * atan(r.y, r.x) + 9.0 * length(r) - 9.4 * q.x / max(dims.x, 1e-3));
            density *= mix(0.12, 1.0, smoothstep(-0.35, 0.45, s));
        }
    }
    return density * u.cloud[10].w;
}

float hg(float c, float g) {
    float g2 = g * g;
    return (1.0 - g2) / pow(max(1e-4, 1.0 + g2 - 2.0 * g * c), 1.5);
}

void main() {
    mat3 worldToLocal = transpose(mat3(pc.normalCol0.xyz, pc.normalCol1.xyz, pc.normalCol2.xyz));
    vec3 eye = worldToLocal * (u.cameraPos.xyz - pc.model[3].xyz);
    bool orthographic = pc.normalCol1.w > 0.5;
    vec3 cameraForward = -vec3(u.viewProj[0].z, u.viewProj[1].z, u.viewProj[2].z);
    vec3 exitPoint = clamp(v_local, vec3(-0.5), vec3(0.5));
    vec3 fromEye = exitPoint - eye;
    vec3 ray = normalize(orthographic ? worldToLocal * cameraForward : fromEye);
    float distanceInside = cloud_exit(exitPoint, -ray);
    if (!orthographic) distanceInside = min(distanceInside, length(fromEye));
    vec3 entry = exitPoint - distanceInside * ray;
    vec4 clipEntry = u.viewProj * (pc.model * vec4(entry, 1.0));
    float entryOutside = clipEntry.z - clipEntry.w; // reverse-Z near plane
    if (entryOutside > 0.0) {
        vec4 clipExit = u.viewProj * (pc.model * vec4(exitPoint, 1.0));
        float clipped = clamp(entryOutside / max(1e-6, entryOutside - (clipExit.z - clipExit.w)), 0.0, 1.0);
        entry = mix(entry, exitPoint, clipped);
        distanceInside *= 1.0 - clipped;
    }
    bool kit = u.cloudHead.x > 0.5;
    float extinction = (kit ? 26.3 : 15.0) * clamp(u.mr.x, 0.0, 1.0);
    if (extinction < 0.001 || distanceInside < 0.0001) discard;

    // A luz que manda (sol, lua, pôr do sol): a mais forte das luzes da cena.
    vec3 lightDir = normalize(vec3(-0.45, -0.78, -0.32));
    vec3 lightColor = vec3(1.14, 1.02, 0.9);
    float best = 0.0;
    for (int i = 0; i < MAX_LIGHTS; ++i) {
        if (i >= int(u.lightCount.x)) break;
        vec4 light = u.lightPos[i];
        vec3 toLight = light.w < 0.5 ? light.xyz : light.xyz - pc.model[3].xyz;
        float distanceSquared = dot(toLight, toLight);
        float distanceToLight = sqrt(distanceSquared);
        vec3 toLightDir = distanceToLight > 0.001 ? toLight / distanceToLight : lightDir;
        // The engine packs point/spot intensity in pixel space (scaled by
        // pixels-per-meter squared). Apply inverse-square falloff in the same
        // units. A finite core avoids a singularity inside the cloud.
        float attenuation = light.w < 0.5 ? 1.0 : 1.0 / max(1.0, distanceSquared + u.lightSpot2[i].w);
        if (light.w >= 0.5 && u.lightColor[i].w > 0.0) {
            float r2 = distanceSquared / (u.lightColor[i].w * u.lightColor[i].w);
            float window = clamp(1.0 - r2 * r2, 0.0, 1.0);
            attenuation *= window * window;
        }
        if (light.w > 1.5)
            attenuation *= smoothstep(u.lightSpot[i].w - 0.001,
                                      max(u.lightSpot[i].w + 0.001, u.lightSpot2[i].x),
                                      dot(normalize(u.lightSpot[i].xyz), -toLightDir));
        vec3 candidate = max(u.lightColor[i].rgb, vec3(0.0)) * attenuation;
        float energy = dot(candidate, vec3(0.2126, 0.7152, 0.0722));
        if (energy > best) {
            best = energy;
            lightDir = toLightDir;
            // Keep dense scattering readable under very bright local lights,
            // preserving hue and headroom instead of clipping the volume.
            float peak = max(candidate.r, max(candidate.g, candidate.b));
            lightColor = candidate * (0.48 / (1.0 + max(0.0, peak - 1.5) / 1.5));
        }
    }
    if (u.lightCount.x > 0.5 && best <= 1e-5) lightColor = vec3(0.0);
    bool directLight = max(lightColor.r, max(lightColor.g, lightColor.b)) > 1e-5;
    vec3 sun = normalize(worldToLocal * lightDir);
    vec3 ambient = vec3(0.22, 0.26, 0.35) * max(0.25, u.envParams.x) + u.lightCount.yzw;
    float detail = clamp(u.mr.y, 0.0, 1.0);
    float transmittance = 1.0;
    vec3 scattered = vec3(0.0);
    vec3 front = entry;
    bool visible = false;

    if (!kit) {
        float phase = 0.55 + 0.55 * pow(clamp(0.5 + 0.5 * dot(normalize(mat3(pc.model) * ray), lightDir), 0.0, 1.0), 4.0);
        int steps = clamp(int(pc.normalCol0.w), 16, 48);
        float stepSize = distanceInside / float(steps);
        for (int i = 0; i < 48; ++i) {
            if (i >= steps || transmittance < 0.012) break;
            vec3 p = entry + ((float(i) + 0.5) * stepSize) * ray;
            float sigma = cloud_density(p, detail, false) * extinction;
            if (sigma < 0.001) continue;
            float alpha = 1.0 - exp(-sigma * stepSize);
            if (!visible && alpha > 0.003) { front = p; visible = true; }
            vec3 lighting = ambient;
            if (directLight) {
                float toSun = cloud_exit(p, sun) / 3.0;
                float opticalDepth = cloud_density(p + sun * (0.5 * toSun), detail, true)
                                   + cloud_density(p + sun * (1.5 * toSun), detail, true)
                                   + cloud_density(p + sun * (2.5 * toSun), detail, true);
                lighting += lightColor * (0.12 + phase * exp(-opticalDepth * toSun * extinction * 0.75));
            }
            scattered += transmittance * alpha * lighting;
            transmittance *= 1.0 - alpha;
        }
    } else {
        // --- Kit de céu ------------------------------------------------------
        vec3 dims = kit_dims();
        vec3 halfSize = 0.5 * dims;
        int steps = clamp(int(u.cloudHead.y + 0.5), 8, 96);
        int lightSteps = clamp(int(u.cloudHead.z + 0.5), 1, 6);
        int octaves = clamp(int(u.cloudHead.w + 0.5), 1, 5);
        float detailGain = 0.35 + 1.18 * detail;   // 0,55 (padrão) = 1
        vec3 rayQ = ray * dims;
        float qPerP = length(rayQ);
        vec3 dirQ = rayQ / max(qPerP, 1e-5);
        vec3 entryQ = entry * dims;
        float lengthQ = distanceInside * qPerP;
        float stepQ = lengthQ / float(steps);
        vec3 sunQ = normalize(sun * dims);
        // Fase: lobo para trás (lado iluminado) + lobo para a frente (a borda
        // prateada contra o sol), com o "Borda prateada" no lobo da frente.
        float cosT = dot(normalize(mat3(pc.model) * ray), lightDir);
        float rim = u.cloud[14].w;
        float phase = min(8.0, 0.75 * hg(cosT, -0.15) + 0.25 * rim * hg(cosT, 0.8));
        float phase2 = mix(1.0, phase, 0.4);
        float forwardness = clamp(0.5 + 0.5 * cosT, 0.0, 1.0);
        // Alta/Ultra (4 e 5 oitavas): ruído Perlin-Worley, Beer-Powder e oitavas de espalhamento.
        bool hq = octaves >= 4;
        float rimW = clamp(0.15 + 0.25 * rim, 0.0, 0.85);
        vec3 albedo = u.cloud[13].rgb;
        float sunGain = u.cloud[13].w;
        vec3 litTint = u.cloud[14].rgb;
        vec3 shadeTint = u.cloud[15].rgb;
        float scatterGain = u.cloud[15].w;
        float underside = u.cloud[16].x;
        float shadowStrength = u.cloud[16].y;
        vec3 sky = ambient * u.cloud[16].z * shadeTint;
        vec3 sunLight = lightColor * sunGain * litTint;
        // Ruído azul (gradiente intercalado): o início do raio varia por pixel e
        // o degrau dos passos vira grão fino em vez de faixas.
        float jitter = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
        float lightLen = min(0.6 * max(dims.x, max(dims.y, dims.z)), 1.2);
        for (int i = 0; i < 96; ++i) {
            if (i >= steps || transmittance < 0.01) break;
            vec3 q = entryQ + ((float(i) + jitter) * stepQ) * dirQ;
            float density = kit_density(q, octaves, detailGain);
            if (density < 0.002) continue;
            float sigma = density * extinction;
            float alpha = 1.0 - exp(-sigma * stepQ);
            if (!visible && alpha > 0.003) { front = q / dims; visible = true; }
            float h01 = clamp(q.y / max(dims.y, 1e-3) + 0.5, 0.0, 1.0);
            // Céu por cima, chão escuro por baixo (base escura).
            vec3 lighting = hq ? sky * mix(1.0, 0.1 + 1.15 * smoothstep(0.05, 0.85, h01), clamp(0.9 * underside, 0.0, 1.0))
                               : sky * mix(1.0, 0.3 + 0.8 * h01, clamp(0.8 * underside, 0.0, 1.0));
            if (directLight) {
                // Sombra própria: densidade rumo à luz (passos que crescem).
                float reach = min(box_exit(q, sunQ, halfSize), lightLen);
                float od = 0.0;
                float segTotal = 0.0;
                for (int j = 0; j < 6; ++j) {
                    if (j >= lightSteps) break;
                    float a0 = float(j) / float(lightSteps), a1 = float(j + 1) / float(lightSteps);
                    float t0 = reach * a0 * a0, t1 = reach * a1 * a1;
                    float seg = t1 - t0;
                    od += kit_density(q + sunQ * (0.5 * (t0 + t1)), 1, detailGain) * seg;
                    segTotal += seg;
                }
                float tau = od * extinction * shadowStrength;
                float beer = exp(-tau);
                if (hq) {
                    // Espalhamento em oitavas (Wrenninge): a cada oitava a luz
                    // atravessa mais (b), perde força (a) e a fase abre (c). Fase
                    // Henyey-Greenstein dupla: lobo para trás + lobo para a frente
                    // (a borda prateada contra o sol).
                    float ms = 0.0, a = 1.0, b = 1.0, c = 1.0;
                    for (int k = 0; k < 3; ++k) {
                        float ph = mix(hg(cosT, -0.25 * c), hg(cosT, 0.82 * c), rimW);
                        ms += a * exp(-tau * b) * min(ph, 10.0);
                        a *= 0.45 * clamp(scatterGain, 0.0, 1.8);
                        b *= 0.5;
                        c *= 0.5;
                    }
                    // Beer-Powder: onde há pouco material (borda, dobra) e a luz
                    // vem de trás de quem olha, escurece; contra o sol, não.
                    float powder = 1.0 - exp(-0.25 * sigma);
                    ms *= mix(1.0, mix(powder, 1.0, forwardness), 0.85);
                    // Base escura: a luz direta também cai perto da base.
                    float heightSun = mix(1.0, 0.2 + 0.8 * smoothstep(0.1, 0.75, h01), clamp(0.9 * underside, 0.0, 1.0));
                    lighting += sunLight * (ms * heightSun + 0.03);
                } else {
                // Espalhamento múltiplo (aproximação em oitavas): a luz que
                // atravessa as bordas finas e clareia o miolo.
                float multi = 0.35 * scatterGain * exp(-0.25 * tau) * phase2;
                // "Powder": as dobras viradas para longe do sol escurecem.
                float powder = 1.0 - exp(-2.0 * sigma * 0.05);
                float powderMix = mix(powder, 1.0, forwardness);
                powderMix = mix(1.0, powderMix, clamp(0.6 * underside, 0.0, 1.0));
                lighting += sunLight * ((beer * phase + multi) * powderMix + 0.06);
                }
            }
            scattered += transmittance * alpha * lighting * albedo;
            transmittance *= 1.0 - alpha;
        }
    }

    float alpha = (1.0 - transmittance) * clamp(u.baseColor.a, 0.0, 1.0);
    if (alpha < 0.002) discard;
    vec4 clip = u.viewProj * (pc.model * vec4(front, 1.0));
    gl_FragDepth = clamp(clip.z / max(clip.w, 0.00001), 0.0, 1.0);
    vec3 color = scattered * u.baseColor.rgb * u.baseColor.a * u.cameraPos.w;
    o_color = vec4(pc.normalCol2.w > 0.5 ? vec3(0.0) : color, alpha);
    o_scene = vec4(aurea_hdr_encode(color), alpha);
}
