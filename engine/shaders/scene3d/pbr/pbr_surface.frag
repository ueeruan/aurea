#version 450
// =============================================================================
//  Aurea / shaders / scene3d / pbr / pbr_surface.frag
//
//  Material avançado com superfície procedural (desenhos da biblioteca e imperfeições).
//  O corpo é o pbr_body.glsl; só entra quando o material do desenho pede.
// =============================================================================
#define AUREA_ADV 1
#define AUREA_PROC 1
#include "pbr_body.glsl"
