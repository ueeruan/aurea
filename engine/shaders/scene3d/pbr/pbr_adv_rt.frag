#version 450
// =============================================================================
//  Aurea / shaders / scene3d / pbr / pbr_adv_rt.frag
//
//  Material avançado com o traçado de raios 2.
//  O corpo é o pbr_body.glsl; só entra quando o material do desenho pede.
// =============================================================================
#define AUREA_ADV 1
#define AUREA_RT 1
#include "pbr_body.glsl"
