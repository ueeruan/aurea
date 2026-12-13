#pragma once
// =============================================================================
//  Efeitos de tempo do pacote do AE (FxTime.cpp): que quadros da camada entram
//  no quadro de agora e com que peso.
//
//  Declarativos como o Posterizar tempo e o Tempo amplo: o efeito não desenha
//  na cadeia de pixels. O renderer pergunta aqui, no planejamento da camada,
//  e (1) troca o tempo dela quando a resposta é um quadro só, ou (2) soma o
//  conteúdo de cada instante com o peso e a máscara de canal pedidos (o mesmo
//  caminho do Tempo amplo: vídeo e pré-composição).
//
//  Tempos em quadros DESDE O INÍCIO DA CAMADA (0 = primeiro quadro dela).
// =============================================================================
#include "aurea/effects/Effect.hpp"

#include <vector>

namespace aurea::time_taps {

struct Tap {
    f64 at = 0.0;          ///< quadro da camada (desde o início dela), inteiro
    f32 weight = 1.0f;
    Vec3 mask{0, 0, 0};    ///< 0 = os três canais; um canal = (1,0,0)...
};

/// O efeito é um dos efeitos de tempo deste lote?
[[nodiscard]] bool handles(EffectTypeId type) noexcept;

/// Os instantes do quadro `elapsed` (quadros desde o início da camada) de uma
/// camada com `duration` quadros. Falso = o efeito não muda nada agora.
/// Um toque só, de peso 1 e sem máscara = trocar o tempo da camada.
[[nodiscard]] bool plan(EffectTypeId type, const ParamValue* values, u32 count, i64 elapsed, i64 duration,
                        std::vector<Tap>& out) noexcept;

/// Teto de instantes somados por quadro (cada um é a fonte inteira na GPU).
inline constexpr u32 kMaxTaps = 48;

} // namespace aurea::time_taps
