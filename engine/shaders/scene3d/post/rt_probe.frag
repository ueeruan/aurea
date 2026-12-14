#version 450
// =============================================================================
//  Aurea / shaders / scene3d / post / rt_probe.frag
//
//  1.2.0 F2 — os níveis da SONDA DINÂMICA do traçado de raios (beta). Um
//  shader, três modos (cfg.x), sempre num atlas 3×2 de faces de cubo com a
//  convenção de local_face (pbr_body.glsl):
//
//   0 = nível 0: lê o passe da sonda (cena HDR codificada + profundidade Z
//       reverso de far infinito) e grava rgb = radiância linear, a =
//       distância do texel ao centro da sonda (céu = 65000).
//   1 = nível k: desfoque gaussiano 3×3 POR DIREÇÃO a partir do nível k−1 (as
//       amostras passam de uma face para a vizinha: sem costura); rgb = média,
//       a = MENOR distância (o raio grosso não atravessa objeto fino).
//   2 = cópia (a montagem dos níveis no atlas empilhado).
// =============================================================================
#include "../../common/bindings.glsl"
#include "../common/hdr.glsl"

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o_color;

layout(set = 0, binding = AUREA_TEX0) uniform sampler2D t_src;
layout(set = 0, binding = AUREA_TEX1) uniform sampler2D t_depth;

layout(set = 0, binding = AUREA_PARAMS, std140) uniform Params {
    vec4 cfg;   // x = modo, y = lado da face do ALVO (px), z = perto da sonda (mundo), w = lado da face da FONTE (px)
} p;

void face_basis(int face, out vec3 F, out vec3 R, out vec3 U) {
    if (face == 0)      { F = vec3( 1, 0, 0); R = vec3(0, 0, -1); U = vec3(0, 1, 0); }
    else if (face == 1) { F = vec3(-1, 0, 0); R = vec3(0, 0,  1); U = vec3(0, 1, 0); }
    else if (face == 2) { F = vec3(0,  1, 0); R = vec3(1, 0, 0); U = vec3(0, 0, -1); }
    else if (face == 3) { F = vec3(0, -1, 0); R = vec3(1, 0, 0); U = vec3(0, 0,  1); }
    else if (face == 4) { F = vec3(0, 0,  1); R = vec3( 1, 0, 0); U = vec3(0, 1, 0); }
    else                { F = vec3(0, 0, -1); R = vec3(-1, 0, 0); U = vec3(0, 1, 0); }
}

int face_of(vec3 d) {
    vec3 a = abs(d);
    return a.x >= a.y && a.x >= a.z ? (d.x >= 0.0 ? 0 : 1)
         : a.y >= a.z ? (d.y >= 0.0 ? 2 : 3) : (d.z >= 0.0 ? 4 : 5);
}

// Direção → uv no atlas 3×2 da fonte (meio texel de folga dentro da face).
vec2 src_uv(vec3 d) {
    int face = face_of(d);
    vec3 F, R, U;
    face_basis(face, F, R, U);
    float z = max(dot(d, F), 1e-6);
    vec2 st = vec2(dot(d, R), dot(d, U)) / z * 0.5 + 0.5;
    float px = max(p.cfg.w, 1.0);
    st = clamp(st, vec2(0.5 / px), vec2(1.0 - 0.5 / px));
    return (vec2(float(face % 3), float(face / 3)) + st) / vec2(3.0, 2.0);
}

void main() {
    int mode = int(p.cfg.x + 0.5);
    if (mode == 2) {
        o_color = textureLod(t_src, v_uv, 0.0);
        return;
    }
    // Face e coordenada dentro dela, no alvo (atlas 3×2).
    vec2 grid = v_uv * vec2(3.0, 2.0);
    vec2 cell = min(floor(grid), vec2(2.0, 1.0));
    int face = int(cell.x) + 3 * int(cell.y);
    vec2 st = grid - cell;
    vec2 ndc = st * 2.0 - 1.0;
    vec3 F, R, U;
    face_basis(face, F, R, U);
    if (mode == 0) {
        vec4 c = textureLod(t_src, v_uv, 0.0);
        float d = textureLod(t_depth, v_uv, 0.0).r;
        // Z reverso de far infinito: d = perto / z.
        float dist = d > 0.0 ? (p.cfg.z / d) * length(vec3(ndc, 1.0)) : 65000.0;
        o_color = vec4(aurea_hdr_decode(c.rgb), min(dist, 65000.0));
        return;
    }
    // Desfoque por direção: 3×3 amostras espaçadas de um texel do alvo.
    vec3 dir = F + R * ndc.x + U * ndc.y;
    float step_ = 2.0 / max(p.cfg.y, 1.0);
    vec3 sum = vec3(0.0);
    float wsum = 0.0, nearest = 65000.0;
    for (int j = -1; j <= 1; ++j) {
        for (int i = -1; i <= 1; ++i) {
            float w = (i == 0 ? 2.0 : 1.0) * (j == 0 ? 2.0 : 1.0);
            vec3 d = dir + (R * float(i) + U * float(j)) * step_;
            vec4 s = textureLod(t_src, src_uv(d), 0.0);
            sum += s.rgb * w;
            wsum += w;
            nearest = min(nearest, s.a);
        }
    }
    o_color = vec4(sum / wsum, nearest);
}
