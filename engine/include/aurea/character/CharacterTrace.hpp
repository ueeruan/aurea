#pragma once
// =============================================================================
//  Aurea / character / CharacterTrace.hpp
//
//  Autotrace do Aurea Live2D: diz a que PARTE pertence cada pixel de um
//  personagem (foto ou desenho). Junta o que cada fonte sabe de melhor:
//   - os 478 pontos do rosto: onde estão olhos, boca, queixo e testa;
//   - a rede de partes da pessoa: cabelo / pele / roupa numa foto e o recorte
//     do fundo em qualquer imagem;
//   - cor (modelos tirados do próprio personagem) e o TRAÇO do desenho, num
//     corte de grafo sobre superpixels — a linha preta separa, não pertence a
//     ninguém até o fim;
//   - a borda fina vem de um filtro guiado pela imagem.
// =============================================================================
#include "aurea/character/AnimeParts.hpp"
#include "aurea/character/FaceTrack.hpp"
#include "aurea/effects/FaceRigParts.hpp"

#include <vector>

namespace aurea::character {

struct Trace {
    u32 width = 0, height = 0;
    std::vector<u8> role;          ///< face_rig::PartRole por pixel; 255 = transparente
    std::vector<u8> faceShape;     ///< rosto inteiro (com a testa que a franja esconde)
    std::vector<f32> line;         ///< 0..1: traço do desenho
    std::vector<u8> hairBrow;    ///< sobrancelha por cima da franja: 1 = esquerda, 2 = direita (vazio = nenhuma)
    std::vector<u8> source;        ///< 1 = cor limpa da parte (preenchimento)
    f32 neckX = 0.0f, neckHalf = 0.0f;   ///< px
    face_rig::Anchors anchors;
    Vec2 iris[2]{}, irisR[2]{};    ///< px
    bool irisFound[2]{};
    f32 chinY = 0.0f;
    bool drawing = false, glasses = false, cutout = false;   ///< cutout = a imagem já tem transparência
    Vec2 mouthL{}, mouthR{};   ///< cantos dos lábios na foto (px); iguais = não medidos
    i32 mouthOpen = -1;   ///< 1 = boca aberta na imagem, 0 = fechada, -1 = não medido
};

/// `parts` = o que a rede de desenhos viu (só vale em desenho). `progress(ctx, 0..1)` opcional. false = sem rosto utilizável.
bool trace_character(const u8* rgba, u32 w, u32 h, const Face& face, const PersonMap& nearMap, const PersonMap& farMap,
                     Trace& out, face_rig::SplitProgress progress = nullptr, void* ctx = nullptr, const AnimeParts* parts = nullptr);

/// O recorte no formato do gerador de peças (effects/FaceRigParts.hpp); consome `t`.
[[nodiscard]] face_rig::PartLabels labels_from_trace(Trace&& t);

/// Âncoras do rig a partir dos pontos do rosto (fração da imagem).
[[nodiscard]] face_rig::Anchors anchors_from_face(const Face& face, u32 w, u32 h) noexcept;

} // namespace aurea::character
