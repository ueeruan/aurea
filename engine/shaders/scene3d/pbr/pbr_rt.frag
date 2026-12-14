#version 450
// =============================================================================
//  Aurea / shaders / scene3d / pbr / pbr_rt.frag
//
//  1.2.0 F2 — o PBR com TRAÇADO DE RAIOS (beta), por software: o corpo de
//  sempre (pbr_body.glsl) com AUREA_RT. Os slots 5 e 6 deixam de ser os
//  cubemaps do ambiente: 6 = a SONDA DINÂMICA da cena (atlas 2D com níveis de
//  desfoque e a distância até o centro), 5 = a profundidade crua do atlas das
//  luzes locais (PCSS). O céu estático entra pela própria sonda.
// =============================================================================
#define AUREA_RT 1
#include "pbr_body.glsl"
