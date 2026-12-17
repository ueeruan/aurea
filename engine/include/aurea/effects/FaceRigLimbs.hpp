#pragma once
// =============================================================================
//  Aurea / effects / FaceRigLimbs.hpp
//
//  Corpo inteiro do Aurea Live2D: separa braços (com a mão) e pernas (com o pé)
//  da parte "Corpo" e dá a eles ossos de verdade — ombro, cotovelo, punho;
//  quadril, joelho, tornozelo.
//
//  O recorte parte das juntas achadas na imagem (character/BodyPose.hpp): cada
//  pixel do corpo vai para o osso ou o tronco ao qual se chega mais fácil SEM
//  atravessar o traço nem mudar de cor (caminho mais barato, vários donos). O
//  que o braço esconde no tronco é preenchido; na junta o membro e o tronco
//  dividem os mesmos pixels, então dobrar não abre vão.
// =============================================================================
#include "aurea/effects/FaceRigParts.hpp"

namespace aurea::face_rig {

/// Juntas do corpo (COCO) em px da imagem: x, y e confiança 0..1.
struct BodyJoints {
    static constexpr u32 kCount = 17;
    Vec3 joint[kCount]{};
    bool found = false;
};

/// Tira os membros da parte "Corpo" de `set` (já montado por build_parts) e põe
/// as partes novas na ordem de desenho. `limbs` sai em px da imagem. Devolve
/// quantos membros foram separados (0 = `set` fica como estava).
u32 split_limbs(const u8* rgba, u32 w, u32 h, const Anchors& anchors, const BodyJoints& joints,
                PartSet& set, LimbBones (&limbs)[kLimbCount]);

/// Ponto de repouso `p` (px) com o membro na pose: punho, cotovelo e ombro, nessa ordem.
[[nodiscard]] Vec2 limb_displace(const Rig& rig, const Pose& pose, u32 limb, Vec2 p) noexcept;

/// Poses prontas: do desenho, braços abertos, para cima, acenando, na cintura, passo.
inline constexpr u32 kBodyPoseCount = 6;
inline constexpr u32 kLimbParams = kFootRight - kArmLiftLeft + 1;
/// Graus de cada parâmetro de membro (kArmLiftLeft + i) para a pose `pose`,
/// medidos a partir dos ossos de repouso: a pose fica igual em qualquer desenho.
/// `on[i]` = a pose mexe nesse parâmetro. false = a imagem não tem esses membros.
bool body_pose(const Rig& rig, u32 pose, f32 (&degrees)[kLimbParams], bool (&on)[kLimbParams]) noexcept;

} // namespace aurea::face_rig
