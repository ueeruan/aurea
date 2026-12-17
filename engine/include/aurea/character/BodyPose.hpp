#pragma once
// =============================================================================
//  Aurea / character / BodyPose.hpp
//
//  Onde estão ombros, cotovelos, punhos, quadris, joelhos e tornozelos de um
//  personagem parado (foto ou desenho). Uma leitura só erra num desenho de
//  cabeça grande: lê vários enquadramentos, também no espelho e sem o fundo, e
//  cada junta fica onde as leituras concordam.
// =============================================================================
#include "aurea/effects/FaceRigLimbs.hpp"

namespace aurea::character {

/// `labels` = PartSet::labels do recorte já feito (diz o que é personagem);
/// `angle` = quanto a imagem foi girada para a cabeça ficar em pé (rad).
bool find_body(const u8* rgba, u32 w, u32 h, const std::vector<u8>& labels, const face_rig::Anchors& anchors, f32 angle,
               face_rig::BodyJoints& out);

/// Corpo inteiro: acha as juntas e separa braços e pernas em `set` (já montado).
/// Os ossos vão para `anchors.limb` (fração). Devolve quantos membros saíram.
u32 add_limbs(const u8* rgba, u32 w, u32 h, f32 angle, face_rig::Anchors& anchors, face_rig::PartSet& set);

} // namespace aurea::character
