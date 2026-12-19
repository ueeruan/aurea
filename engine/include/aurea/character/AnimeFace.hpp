#pragma once
// =============================================================================
//  Aurea / character / AnimeFace.hpp
//
//  O rosto de um DESENHO. As redes do MediaPipe (FaceTrack.hpp) só conhecem
//  gente: num anime elas dão 100 % de certeza num joelho. Aqui:
//    1. uma cascata LBP treinada em anime (nagadomi, MIT) acha candidatos em
//       várias inclinações;
//    2. a HRNetV2 de 28 pontos (hysts, MIT) confirma e mede olhos, boca,
//       sobrancelhas e queixo, recortando de novo no próprio rosto;
//    3. os 28 pontos deformam um rosto-modelo nos 478 pontos do autotrace.
//  Os modelos: engine/assets/character/README.md. CPU, igual em toda plataforma.
// =============================================================================
#include "aurea/character/FaceTrack.hpp"
#include "aurea/effects/FaceRig.hpp"

namespace aurea::character {

inline constexpr u32 kAnimePoints = 28;

/// 0-4 contorno (4→0: têmpora, maxilar, QUEIXO, maxilar, têmpora), 5-7 e 8-10
/// sobrancelhas, 11-16 e 17-22 olhos (3 em cima, 3 embaixo), 23 nariz,
/// 24 e 26 cantos da boca, 25 lábio de cima, 27 lábio de baixo. L = esquerda da imagem.
struct AnimeFace {
    bool found = false;
    f32 confidence = 0.0f;   ///< 0..1, média dos picos
    std::array<Vec2, kAnimePoints> p{};
    std::array<f32, kAnimePoints> score{};
    [[nodiscard]] f32 roll() const noexcept;
};

class AnimeFaceFinder {
public:
    [[nodiscard]] bool load();
    /// Procura na imagem inteira. `hint` = pontos postos à mão (fração da imagem).
    /// `seed` = onde outra rede viu um rosto (centro + tamanho em pixels; tamanho 0 = nenhum):
    /// num desenho de perfil ou de traço simples a cascata não acha nada e o
    /// detector de gente às vezes acha o lugar certo.
    bool find(const Picture& picture, const face_rig::Anchors* hint, AnimeFace& out, u32 threads, Vec3 seed = {});

private:
    struct Candidate { Vec2 center; f32 size = 0.0f, angle = 0.0f; u32 hits = 0; };
    void search(const Picture& picture, std::vector<Candidate>& out);
    bool measure(const Picture& picture, Vec2 center, f32 side, f32 angle, AnimeFace& out, u32 threads);
    bool refine(const Picture& picture, Vec2 center, f32 side, f32 angle, AnimeFace& out, u32 threads);
    ai::TinyNet net_;
    std::vector<f32> input_;
};

/// Os 478 pontos a partir dos 28 medidos.
[[nodiscard]] Face face_from_anime(const AnimeFace& f);
/// Os 478 pontos a partir do que a pessoa marcou (rosto, olhos, boca).
[[nodiscard]] Face face_from_marks(const face_rig::Anchors& a, u32 w, u32 h);

} // namespace aurea::character
