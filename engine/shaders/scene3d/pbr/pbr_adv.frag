#version 450
// =============================================================================
//  Aurea / shaders / scene3d / pbr / pbr_adv.frag
//
//  Material avançado: tecido, filme fino, escovado, subsuperfície e vidro que desvia a cena.
//  O corpo é o pbr_body.glsl; só entra quando o material do desenho pede.
// =============================================================================
#define AUREA_ADV 1
#include "pbr_body.glsl"
