#pragma once
// =============================================================================
//  Aurea / effects / Constellation.hpp
//
//  1.2.6: o obturador da Constelação (3D). A rede gira, passa pelo ruído e é
//  vista pela câmera: com o desfoque de movimento da camada ligado, o renderer
//  escolhe os instantes do obturador e o efeito desenha a rede em cada um.
// =============================================================================
#include "aurea/effects/Effect.hpp"

#include <vector>

namespace aurea::constellation {

/// Teto de linhas da textura de dado somando todos os instantes.
inline constexpr u32 kShutterMaxRows = 2048;
/// Teto de vértices somando todos os instantes de um quadro (reduz N).
inline constexpr u32 kShutterVertexBudget = 1'500'000;

/// O maior trajeto de um ponto na tela, em px da camada, pelos instantes de
/// `probes` (em ordem no tempo). 0 = a rede está parada no obturador.
[[nodiscard]] f64 shutter_path(const EffectEval* probes, u32 count) noexcept;

/// Quantos instantes esta rede (já resolvida em `e`) admite.
[[nodiscard]] u32 shutter_sample_limit(const EffectEval& e, bool finalQuality) noexcept;

/// Planeja a rede em cada instante e troca o recurso de `e` pelo do obturador.
/// false = `e` continua com o quadro parado.
bool resolve_shutter(EffectEval& e, const std::vector<EffectEval>& instants) noexcept;

} // namespace aurea::constellation
