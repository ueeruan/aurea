#pragma once
// =============================================================================
//  Aurea / character / AutoRig.hpp
//
//  "Copiar de um vídeo": as medidas do rosto de uma pessoa, quadro a quadro,
//  viram os parâmetros do Rig 2D de rosto. Cada pessoa tem um rosto em repouso
//  diferente; as medidas são normalizadas pelo repouso DELA no próprio vídeo.
//  O filtro não atrasa (olha para os dois lados) e não come a piscada.
// =============================================================================
#include "aurea/character/FaceTrack.hpp"
#include "aurea/effects/FaceRig.hpp"

#include <vector>

namespace aurea::character {

/// O que se mede num quadro. Esquerda/direita = da IMAGEM.
struct MotionSample {
    bool found = false;
    f32 yaw = 0.0f, pitch = 0.0f, roll = 0.0f;   ///< graus
    f32 blink[2]{};
    f32 wide[2]{};        ///< altura ÷ largura do olho
    /// Abertura das pálpebras ÷ altura do rosto (não muda com o giro). 0 = não medido.
    f32 lid[2]{};
    /// Vão entre os lábios ÷ altura do rosto: 0 fechada, ~0,04 falando, ~0,09 bem aberta.
    f32 mouth = 0.0f, smile = 0.0f;
    /// Canto a canto da boca ÷ largura do rosto (os dois encolhem juntos no giro). 0 = não medido.
    f32 width = 0.0f;
    /// Bico da rede de expressões ("o", "u", beijo): 0..1.
    f32 round = 0.0f;
    f32 brow[2]{};
    Vec2 gaze{};
    Vec2 center{};        ///< em tamanhos de rosto
};
[[nodiscard]] MotionSample measure(const Face& face) noexcept;

struct MotionOptions {
    f32 strength = 1.0f;     ///< 0..2
    f32 smoothing = 0.4f;    ///< 0..1
    bool mirror = false;     ///< troca esquerda e direita
    bool head = true, eyes = true, mouth = true, brows = true, body = true;
};

/// Parâmetros que a captura escreve (face_rig::Param), na ordem dos canais.
inline constexpr u32 kMotionChannels = 13;
[[nodiscard]] const std::array<u32, kMotionChannels>& motion_params() noexcept;
/// O canal está ligado nas opções?
[[nodiscard]] bool motion_channel_on(u32 channel, const MotionOptions& o) noexcept;

struct MotionCurves {
    std::array<std::vector<f32>, kMotionChannels> value;   ///< um valor por quadro
    f32 foundFraction = 0.0f;
};
/// false = rosto visto em menos de 2 quadros.
bool solve_motion(const std::vector<MotionSample>& samples, f64 fps, const MotionOptions& options, MotionCurves& out);

/// Keyframes que reproduzem a curva com erro até `tolerance` (trechos retos).
[[nodiscard]] std::vector<u32> reduce_keys(const std::vector<f32>& v, f32 tolerance);
[[nodiscard]] f32 motion_tolerance(u32 channel) noexcept;

} // namespace aurea::character
