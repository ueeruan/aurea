#pragma once
// =============================================================================
//  A IMAGEM DE CADA EFEITO no catálogo (1.1.5: "uma imagem em todos os efeitos
//  mostrando o que cada um faz de verdade").
//
//  Quase todo efeito aparece bem sobre a foto, com os valores de demonstração.
//  Aqui ficam as exceções:
//   * TUNING: efeito que precisa de outra cena (sombra quer um objeto
//     recortado; chroma key quer fundo verde) ou de outros valores.
//   * ART: efeito que não age sobre uma foto (áudio, texto, 3D, controles de
//     expressão): uma ilustração pronta, desenhada por
//     tools/gerar_imagens_efeitos.py e guardada no próprio motor (JPEG).
// =============================================================================
#include "aurea/core/Types.hpp"

#include <span>
#include <string_view>
#include <vector>

namespace aurea {

class ParameterRegistry;
struct ParamValue;

enum class EffectThumbScene : u8 {
    Photo,   ///< a foto de sempre
    Cutout,  ///< só a pessoa, com alfa, sobre fundo claro
    Small,   ///< a pessoa recortada, pela metade, no centro
    Tiny,    ///< a pessoa recortada, pequena, no centro
    Left,    ///< idem, à esquerda (a fileira cabe no quadro)
    Corner,  ///< idem, no canto de cima (a grade cabe no quadro)
    Green,   ///< a pessoa sobre fundo verde
    Rough,   ///< a foto ruim: baixa resolução e ruído
    Wire,    ///< a foto com um fio atravessado
    Lights,  ///< a foto escura com pontos de luz
    Spill,   ///< a pessoa com o verde do fundo refletido nela
};

struct EffectThumbValue {
    const char* param;   ///< id estável do parâmetro
    f32 v[4];
};

struct EffectThumbTuning {
    const char* key;
    EffectThumbScene scene = EffectThumbScene::Photo;
    bool split = false;          ///< mostra antes | depois (o efeito é sutil)
    i32 time = -1;               ///< quadro local; -1 = o de sempre
    std::span<const EffectThumbValue> values{};
};

[[nodiscard]] constexpr bool effect_thumb_cutout(EffectThumbScene s) noexcept {
    return s >= EffectThumbScene::Cutout && s <= EffectThumbScene::Corner;
}
[[nodiscard]] const EffectThumbTuning* effect_thumb_tuning(std::string_view key) noexcept;
[[nodiscard]] u32 effect_thumb_tuning_count() noexcept;
void effect_thumb_apply(const EffectThumbTuning& tuning, const ParameterRegistry& params,
                        std::vector<ParamValue>& values) noexcept;
/// A cena em RGBA8 sRGB (alfa reto), `w`×`h`, a partir da foto das prévias.
/// Falso = cena Photo ou sem foto: o caminho normal.
[[nodiscard]] bool effect_thumb_scene(EffectThumbScene scene, const std::vector<u8>& photo, u32 photoW, u32 photoH,
                                      u32 w, u32 h, std::vector<u8>& out) noexcept;

/// A ilustração pronta (JPEG) do efeito; vazia = não tem.
[[nodiscard]] std::span<const u8> effect_thumb_art(std::string_view key) noexcept;
[[nodiscard]] u32 effect_thumb_art_count() noexcept;
/// O recorte da pessoa da foto (JPEG cinza), de tools/previa_efeitos_mascara.png.
[[nodiscard]] std::span<const u8> effect_thumb_mask() noexcept;
[[nodiscard]] bool effect_thumb_art_rgba(std::string_view key, u32 w, u32 h, std::vector<u8>& out) noexcept;

} // namespace aurea
