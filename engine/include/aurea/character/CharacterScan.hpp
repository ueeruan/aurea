#pragma once
// =============================================================================
//  Aurea / character / CharacterScan.hpp
//
//  A porta de entrada do Aurea Live2D para o motor: acha o rosto de uma imagem
//  parada e devolve o personagem recortado em partes (CharacterTrace.hpp).
//  Carrega as redes só durante a chamada. Pesado (CPU).
// =============================================================================
#include "aurea/character/CharacterTrace.hpp"

namespace aurea::character {

/// Versão do autotrace: entra na chave da pasta das partes (RIG-…).
inline constexpr u32 kTraceVersion = 12;   // 12 (24/12): partes de desenho pela rede AureaParts

/// O rosto da imagem. Com `hint` (pontos postos à mão, fração), o rosto
/// daquela pessoa, mesmo com outras na imagem. false = sem rosto.
bool find_face(const u8* rgba, u32 w, u32 h, const face_rig::Anchors* hint, Face& out);

/// A imagem girada para a cabeça ficar em pé: num rosto inclinado a pálpebra, a
/// boca e o pescoço só se movem certo no eixo DELE.
struct Upright {
    std::vector<u8> rgba;   ///< vazia = a cabeça já estava em pé
    u32 width = 0, height = 0;
    f32 angle = 0.0f;       ///< rad: original = R(angle)·(em pé − centro) + centro da original
    [[nodiscard]] bool turned() const noexcept { return !rgba.empty(); }
    /// Ponto da imagem original (`w`×`h`) na imagem em pé.
    [[nodiscard]] Vec2 from_image(Vec2 p, u32 w, u32 h) const noexcept;
};

/// Rosto + rede de partes + autotrace. `anchors` sai medido do recorte.
/// Com `upright`, uma cabeça inclinada é recortada em pé: rótulos e âncoras são
/// da imagem de `upright` quando `turned()`.
bool scan_character(const u8* rgba, u32 w, u32 h, const face_rig::Anchors* hint, face_rig::PartLabels& labels,
                    face_rig::Anchors& anchors, face_rig::SplitProgress progress = nullptr, void* ctx = nullptr, Upright* upright = nullptr);

} // namespace aurea::character
