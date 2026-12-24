#pragma once
// =============================================================================
//  Aurea / character / AnimeParts.hpp
//
//  AureaParts: a rede que conhece as partes de um personagem DESENHADO (cabelo,
//  rosto, orelha, pescoço, roupa, braço...). Só entra em desenhos; numa foto quem
//  manda continua sendo a rede de partes da pessoa. Diz a matéria de cada lugar em
//  256×256; a borda no pixel é do traço (CharacterTrace).
// =============================================================================
#include "aurea/character/FaceTrack.hpp"

namespace aurea::character {

enum AnimeClass : u32 {
    kAnimeBackground = 0, kAnimeHair, kAnimeHeadwear, kAnimeFace, kAnimeEyes, kAnimeGlasses, kAnimeEars,
    kAnimeMouth, kAnimeNeck, kAnimeClothes, kAnimeArms, kAnimeLegs, kAnimeObject, kAnimeNose, kAnimeClassCount
};

/// Probabilidades das 14 classes em 256×256 sobre o quadrado `center`/`side`.
struct AnimeMap {
    static constexpr u32 kSize = 256;
    Vec2 center{};
    f32 side = 0.0f;
    std::vector<f32> p;   ///< 14 planos de kSize·kSize
    [[nodiscard]] bool empty() const noexcept { return p.empty(); }
    /// Interpolada no ponto (px da imagem). false = fora do quadrado.
    bool at(f32 x, f32 y, std::array<f32, kAnimeClassCount>& out) const noexcept;
};

/// A imagem inteira e, por cima, a cabeça de perto.
struct AnimeParts {
    AnimeMap whole, head;
    [[nodiscard]] bool empty() const noexcept { return whole.empty(); }
    [[nodiscard]] std::array<f32, kAnimeClassCount> at(f32 x, f32 y) const noexcept;
};

/// Passa a rede na imagem inteira e de novo na cabeça de `face` (RGBA8, alfa reto;
/// o transparente vira branco). false = sem modelo ou sem memória: a separação segue
/// só com cor e traço.
bool read_anime_parts(const u8* rgba, u32 w, u32 h, const Face& face, AnimeParts& out, u32 threads) noexcept;

} // namespace aurea::character
