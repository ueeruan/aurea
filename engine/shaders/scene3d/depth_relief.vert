#version 450
// =============================================================================
//  Aurea / shaders / scene3d / depth_relief.vert
//
//  Relevo 3D (IA) num plano da cena 3D: a camada (foto, PNG ou vídeo) vira uma
//  MALHA deslocada pela profundidade estimada pela IA — geometria de verdade
//  para a câmera da cena, a profundidade dos modelos e das outras camadas e as
//  luzes da composição. A grade é gerada aqui (6 vértices por célula, sem
//  buffer); a profundidade vem do mapa 256² (R = disparidade, maior = perto).
//
//  Espaço da camada: px, z PARA LONGE da câmera (o do plano e da extrusão).
//  Com "Corrigir perspectiva", cada ponto anda pelo raio do olho de
//  referência (a câmera padrão da composição): vista dali, a malha cobre
//  exatamente o mesmo quadro que a camada plana — a câmera que se move é que
//  mostra a paralaxe, como numa foto 3D.
// =============================================================================
#include "../common/bindings.glsl"

layout(push_constant) uniform Push {
    mat4 clipFromLayer;
    vec4 region;
    vec4 uvRect;
    vec4 params;   // x = opacidade; y = 0 opacos com depth, 1 transparência; z = 1 passe de preenchimento
} pc;

#define PLANE_MAX_LIGHTS 8
// Espelho de scene3d::PlaneLightBlock + depth_relief::Uniforms (SceneRenderer.cpp).
layout(set = 0, binding = AUREA_PARAMS, std140) uniform ReliefBlock {
    mat4 worldFromLayer;
    vec4 cameraPos;
    vec4 ambient;
    vec4 lightCount;
    vec4 lightPos[PLANE_MAX_LIGHTS];
    vec4 lightColor[PLANE_MAX_LIGHTS];
    vec4 lightSpot[PLANE_MAX_LIGHTS];
    vec4 lightSpot2[PLANE_MAX_LIGHTS];
    vec4 src;      // região da imagem final (px da camada)
    vec4 layer;    // largura e altura naturais (px; o mapa cobre 0..w, 0..h), lo, hi
    vec4 shape;    // profundidade (px), foco (0..1), rasgar bordas (0..1), inverter
    vec4 grid;     // células x, y, sombreamento (0..1), suavizar (texels do mapa)
    vec4 eye;      // olho de referência (px da camada), w = 1 corrige a perspectiva
} u;

layout(set = 0, binding = AUREA_TEX1) uniform sampler2D u_depth;

layout(location = 0) out vec2 v_uv;
layout(location = 1) out vec3 v_world;
layout(location = 2) out vec3 v_normal;
layout(location = 3) flat out vec2 v_info;   // opacidade, —
layout(location = 4) out vec3 v_layerNormal;

float far_of(vec2 at) {
    vec2 uv = clamp(at / max(u.layer.xy, vec2(1.0)), vec2(0.0), vec2(1.0));
    float d = textureLod(u_depth, uv, 0.0).r;
    float r = u.grid.w / 256.0;
    if (r > 0.0) {
        d = d * 0.4 + 0.15 * (textureLod(u_depth, clamp(uv + vec2(r, 0.0), 0.0, 1.0), 0.0).r
                            + textureLod(u_depth, clamp(uv - vec2(r, 0.0), 0.0, 1.0), 0.0).r
                            + textureLod(u_depth, clamp(uv + vec2(0.0, r), 0.0, 1.0), 0.0).r
                            + textureLod(u_depth, clamp(uv - vec2(0.0, r), 0.0, 1.0), 0.0).r);
    }
    float near = clamp((d - u.layer.z) / max(u.layer.w - u.layer.z, 1e-6), 0.0, 1.0);
    if (u.shape.w > 0.5) near = 1.0 - near;
    return 1.0 - near;
}

vec2 grid_at(ivec2 g) {
    return u.src.xy + vec2(g) / max(u.grid.xy, vec2(1.0)) * u.src.zw;
}

vec3 surface_at(vec2 at, float far) {
    float z = u.shape.x * (far - u.shape.y);
    if (u.eye.w > 0.5) {
        float d = -u.eye.z;
        if (d > 1.0) {
            float k = max(z + d, 1.0) / d;
            return vec3(u.eye.xy + (at - u.eye.xy) * k, z);
        }
    }
    return vec3(at, z);
}
vec3 surface(vec2 at) { return surface_at(at, far_of(at)); }

void main() {
    v_uv = vec2(0.0);
    v_world = vec3(0.0);
    v_normal = vec3(0.0, 0.0, -1.0);
    v_layerNormal = vec3(0.0, 0.0, 1.0);
    v_info = vec2(pc.params.x, 0.0);
    gl_Position = vec4(2.0, 2.0, 2.0, 1.0);   // célula descartada: fora do recorte

    const int cols = max(int(u.grid.x + 0.5), 1);
    const int rows = max(int(u.grid.y + 0.5), 1);
    const uint vid = uint(gl_VertexIndex);
    const int cellIndex = int(vid / 6u);
    const uint k = vid % 6u;
    const ivec2 cell = ivec2(cellIndex % cols, cellIndex / cols);
    if (cell.y >= rows) return;

    const ivec2 corners[6] = ivec2[6](ivec2(0, 0), ivec2(1, 0), ivec2(1, 1), ivec2(0, 0), ivec2(1, 1), ivec2(0, 1));
    const ivec2 g = cell + corners[k];

    // Passe de PREENCHIMENTO (atrás das bordas): a mesma grade no fundo mais
    // próximo de cada ponto, com a cor desse fundo. Onde a câmera revela o que
    // estava atrás de quem está na frente aparece o fundo estendido, não um
    // buraco; no resto ele fica atrás da malha principal (invisível).
    if (pc.params.z > 0.5) {
        const vec2 at = grid_at(g);
        vec2 best = at;
        float bestFar = far_of(at);
        const float reach = max(u.src.z, u.src.w) * 0.08;
        for (int ring = 1; ring <= 3; ++ring) {
            for (int d = 0; d < 8; ++d) {
                const float a = float(d) * 0.785398 + float(ring) * 0.3;
                const vec2 q = clamp(at + vec2(cos(a), sin(a)) * reach * float(ring) / 3.0,
                                     u.src.xy, u.src.xy + u.src.zw);
                const float f = far_of(q);
                if (f > bestFar + 0.02) { bestFar = f; best = q; }
            }
        }
        vec3 P = surface_at(at, bestFar);
        P.z += max(1.0, u.shape.x * 0.004);
        if (u.eye.w > 0.5 && -u.eye.z > 1.0) {
            const float d = -u.eye.z;
            P.xy = u.eye.xy + (at - u.eye.xy) * (max(P.z + d, 1.0) / d);
        }
        gl_Position = pc.clipFromLayer * vec4(P, 1.0);
        v_world = (u.worldFromLayer * vec4(P, 1.0)).xyz;
        const mat3 linearF = mat3(u.worldFromLayer);
        const bool invertibleF = abs(determinant(linearF)) > 1e-12;
        const vec3 nF = invertibleF ? transpose(inverse(linearF)) * vec3(0.0, 0.0, -1.0) : vec3(0.0, 0.0, -1.0);
        v_normal = dot(nF, nF) > 1e-20 ? normalize(nF) : vec3(0.0, 0.0, -1.0);
        v_layerNormal = vec3(0.0, 0.0, 1.0);
        v_uv = (best - u.src.xy) / max(u.src.zw, vec2(1e-4));
        return;
    }

    // Rasgar bordas: célula que cruza um degrau grande de profundidade (a
    // borda de quem está na frente) some — sem a "borracha" esticada.
    if (u.shape.z > 0.0) {
        float z0 = far_of(grid_at(cell)), z1 = far_of(grid_at(cell + ivec2(1, 0)));
        float z2 = far_of(grid_at(cell + ivec2(1, 1))), z3 = far_of(grid_at(cell + ivec2(0, 1)));
        float step = (max(max(z0, z1), max(z2, z3)) - min(min(z0, z1), min(z2, z3))) * u.shape.x;
        vec2 cellSize = u.src.zw / max(u.grid.xy, vec2(1.0));
        float limit = length(cellSize) * (0.6 + 40.0 * (1.0 - u.shape.z) * (1.0 - u.shape.z));
        if (step > limit) return;
    }

    const vec2 at = grid_at(g);
    const vec3 P = surface(at);
    const vec3 px = surface(grid_at(g + ivec2(1, 0))) - surface(grid_at(g - ivec2(1, 0)));
    const vec3 py = surface(grid_at(g + ivec2(0, 1))) - surface(grid_at(g - ivec2(0, 1)));
    vec3 N = cross(px, py);
    N = dot(N, N) > 1e-20 ? normalize(N) : vec3(0.0, 0.0, -1.0);
    if (N.z > 0.0) N = -N;   // a frente olha para a câmera (−z)

    const mat3 linear = mat3(u.worldFromLayer);
    const bool invertible = abs(determinant(linear)) > 1e-12;
    const mat3 layerFromWorld = invertible ? inverse(linear) : mat3(1.0);
    gl_Position = pc.clipFromLayer * vec4(P, 1.0);
    v_world = (u.worldFromLayer * vec4(P, 1.0)).xyz;
    const vec3 worldN = invertible ? transpose(layerFromWorld) * N : N;
    v_normal = dot(worldN, worldN) > 1e-20 ? normalize(worldN) : vec3(0.0, 0.0, -1.0);
    v_layerNormal = vec3(N.xy, -N.z);
    v_uv = (at - u.src.xy) / max(u.src.zw, vec2(1e-4));
}
