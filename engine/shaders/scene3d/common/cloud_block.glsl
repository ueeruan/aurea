// =============================================================================
//  Aurea / shaders / scene3d / common / cloud_block.glsl
//
//  O bloco da NUVEM 3D. É o mesmo SceneBlock da cena (mesmo binding, mesmo
//  tamanho, mesmos campos até `lightSpot2`, `baseColor` e `mr`): a nuvem não
//  lê textura, sombra nem UV, então os bytes desses campos levam os números
//  do kit de céu (scene3d/Cloud3D.hpp, `build_draws`). O C++ grava cada
//  desenho numa CÓPIA do bloco do material (SceneRenderer.cpp).
//
//    cloudHead  (o `emissive`): x = 1 kit de céu (0 = nuvem antiga),
//               y = passos, z = passos de luz, w = oitavas.
//    cloud[i]   (de `alpha` até o fim): ver Cloud3D.cpp, `pack`.
//
//  O cloud.vert e o cloud.frag incluem este arquivo: no GLES os dois estágios
//  precisam declarar o bloco igual.
// =============================================================================
#ifndef AUREA_CLOUD_BLOCK_GLSL
#define AUREA_CLOUD_BLOCK_GLSL

#include "../../common/bindings.glsl"

#define MAX_LIGHTS 4
#define CLOUD_VEC4 29
#define CLOUD_LOBES 12
#define CLOUD_LOBE_BASE 17

layout(set = 0, binding = AUREA_PARAMS, std140) uniform SceneBlock {
    mat4 viewProj;
    vec4 cameraPos;
    vec4 envParams;
    vec4 skyColor;
    vec4 groundColor;
    vec4 lightCount;
    vec4 lightPos[MAX_LIGHTS];
    vec4 lightColor[MAX_LIGHTS];
    vec4 lightSpot[MAX_LIGHTS];
    vec4 lightSpot2[MAX_LIGHTS];
    vec4 baseColor;
    vec4 cloudHead;
    vec4 mr;
    vec4 cloud[CLOUD_VEC4];
} u;

#endif
