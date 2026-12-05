// =============================================================================
//  Aurea / shaders / scene3d / pbr / mesh_vertex.glsl
//
//  Vértice de malha 3D. Incluído por mesh.vert (estática) e mesh_skinned.vert
//  (com SKINNED definido): uma fonte, duas variantes — nada de combinação
//  livre de #defines.
//
//  Push constants: matriz de mundo da instância e a matriz de normais
//  (inversa transposta, 3×3 em colunas vec4; normalCol0.w = início das juntas
//  da skin no SSBO do frame). Com skin, as juntas já estão no
//  espaço da cena do modelo; `model` leva da cena ao mundo (a layer).
//
//  Estática instanciada (8E): normalCol0.w = 1 + início das instâncias no
//  SSBO do quadro; cada instância ocupa duas mat4 — a do mundo e a de normais
//  (colunas 0..2). Sem instância (w = 0) vale o push, como antes.
// =============================================================================
#include "../common/scene.glsl"

layout(push_constant) uniform Push {
    mat4 model;
    vec4 normalCol0;
    vec4 normalCol1;
    vec4 normalCol2;
} pc;

layout(location = 0) in vec3 a_position;
layout(location = 1) in vec3 a_normal;
layout(location = 2) in vec4 a_tangent;
layout(location = 3) in vec2 a_uv0;
layout(location = 4) in vec2 a_uv1;
layout(location = 5) in vec4 a_color;
#ifdef SKINNED
layout(location = 6) in uvec4 a_joints;
layout(location = 7) in vec4 a_weights;

layout(set = 0, binding = AUREA_DATA, std430) readonly buffer Joints {
    mat4 joints[];
} j;
#else
layout(set = 0, binding = AUREA_DATA, std430) readonly buffer Instances {
    mat4 m[];
} inst;
#endif

layout(location = 0) out vec3 v_world;
layout(location = 1) out vec3 v_normal;
layout(location = 2) out vec4 v_tangent;
layout(location = 3) out vec2 v_uv0;
layout(location = 4) out vec2 v_uv1;
layout(location = 5) out vec4 v_color;
layout(location = 6) out vec3 v_finishPosition;

void main() {
    vec4 local = vec4(a_position, 1.0);
    vec3 n = a_normal;
    vec3 t = a_tangent.xyz;
    float tangentSign = a_tangent.w;
#ifdef SKINNED
    // Deslocamento da skin desta instância no SSBO do frame (normalCol0.w).
    uint base = uint(pc.normalCol0.w + 0.5);
    mat4 skin = a_weights.x * j.joints[base + a_joints.x] + a_weights.y * j.joints[base + a_joints.y]
              + a_weights.z * j.joints[base + a_joints.z] + a_weights.w * j.joints[base + a_joints.w];
    local = skin * local;
    mat3 s3 = mat3(skin);
    n = s3 * n;
    t = s3 * t;
    tangentSign *= determinant(s3) < 0.0 ? -1.0 : 1.0;
#endif
    mat4 model = pc.model;
    mat3 nm = mat3(pc.normalCol0.xyz, pc.normalCol1.xyz, pc.normalCol2.xyz);
#ifndef SKINNED
    if (pc.normalCol0.w > 0.5) {
        uint k = (uint(pc.normalCol0.w + 0.5) - 1u) + 2u * uint(gl_InstanceIndex);
        model = inst.m[k];
        nm = mat3(inst.m[k + 1u]);
    }
#endif
    vec4 world = model * local;
    v_world = world.xyz;
    v_normal = nm * n;
    // A reflection reverses the tangent basis even when front-face culling
    // is corrected. Keep normal-map green/bitangent direction consistent.
    tangentSign *= determinant(mat3(model)) < 0.0 ? -1.0 : 1.0;
    v_tangent = vec4(mat3(model) * t, tangentSign);
    v_uv0 = a_uv0;
    v_uv1 = a_uv1;
    v_color = a_color;
    // Keep the finish on the mesh as it moves, including meshes without UVs.
    v_finishPosition = a_position;
    vec4 clip = u.viewProj * world;
    // 0.5.4 CONTORNO do Cartoon (alpha.z = −4; Text3D append_toon_outline).
    // mr.xy = largura em NDC (2·px/largura e 2·px/altura da composição): o traço
    // tem a mesma espessura relativa em qualquer resolução de render.
    //  · uv1.y = 0: CASCO (triângulos invertidos) empurrado para fora na direção
    //    de tela da normal suavizada — a silhueta grossa.
    //  · uv1.y = 1: VINCO — a "normal" é a OUTRA ponta da aresta; o segmento vira
    //    um quadrilátero de 0,6 × largura, com meia largura a mais nas pontas
    //    (cantos fechados), puxado um pouco para a câmera (fica por cima das
    //    faces da própria aresta; atrás de outra face continua escondido).
    if (u.alpha.z == -4.0 && clip.w > 1e-6) {
        vec2 ndcW = max(u.mr.xy, vec2(1e-7));
        if (a_uv1.y > 0.5) {
            vec4 other = u.viewProj * (model * vec4(a_normal, 1.0));
            vec2 d = other.w > 1e-6 ? (other.xy / other.w - clip.xy / clip.w) / ndcW : vec2(0.0);
            float len = length(d);
            vec2 dir = len > 1e-6 ? d / len : vec2(1.0, 0.0);
            vec2 perp = vec2(-dir.y, dir.x);
            vec2 off = (perp * (0.3 * a_uv1.x) - dir * 0.3) * ndcW;
            clip.xy += off * clip.w;
            clip.z *= 1.0008;
        } else {
            vec4 nClip = u.viewProj * vec4(normalize(nm * n), 0.0);
            vec2 d = (nClip.xy * clip.w - clip.xy * nClip.w) / ndcW;
            float len = length(d);
            if (len > 1e-8) clip.xy += (d / len) * ndcW * clip.w;
        }
    }
    gl_Position = clip;
}
