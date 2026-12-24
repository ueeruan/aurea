#pragma once
// =============================================================================
//  Aurea / timeline / CameraMotion.hpp — "Movimento de câmera"
//  (aurea.camera.motion): câmera na mão, órbita em volta do alvo, zoom de
//  vertigem e foco automático numa camada, sem criar um keyframe sequer.
//
//  Vale por cima do movimento da própria câmera (posição, alvo, dois nós,
//  caminho): sem o efeito, ou com tudo zerado, a matriz é a de sempre.
//  Função só do tempo: prévia, pulo na linha do tempo, desfoque e export leem
//  o mesmo caminho.
// =============================================================================
#include "aurea/core/Math.hpp"
#include "aurea/core/Types.hpp"

namespace aurea {
class Composition;
class ParameterRegistry;
struct Layer;
struct EffectInstance;

namespace camera_motion {

inline constexpr char kKey[] = "aurea.camera.motion";

/// Índices dos parâmetros (fixos nos projetos salvos: só acrescentar no fim).
enum : u32 {
    kShake = 0, kShakePosition, kShakeRotation, kShakeFrequency, kShakeSeed,
    kOrbitAngle, kOrbitSpeed, kOrbitHeight, kDolly, kFocusLayer, kFocusOffset, kParamCount
};

void declare_parameters(ParameterRegistry& p);
[[nodiscard]] const ParameterRegistry& parameters();
/// O efeito ligado na câmera (nulo = nada a fazer).
[[nodiscard]] const EffectInstance* find(const Layer& camera) noexcept;
/// O movimento muda sozinho com o tempo ou tem keyframe?
[[nodiscard]] bool animated(const Layer& camera) noexcept;

/// `world` = mundo ← câmera já com a mira pronta; `center` = o alvo da órbita
/// e do zoom. `shake` falso = só a posição da órbita (quem pergunta "onde está
/// a câmera?" para virar de frente para ela não treme junto).
[[nodiscard]] Mat4 apply(const Layer& camera, const EffectInstance& effect, const Mat4& world, Vec3 center,
                         f64 localFrames, f64 fps, bool shake) noexcept;
/// FOV vertical (rad) que mantém o alvo do mesmo tamanho no zoom de vertigem.
[[nodiscard]] f32 field_of_view(const Layer& camera, const EffectInstance& effect, f32 fovY, f64 localFrames) noexcept;
/// Distância de foco (px) até a camada escolhida; negativo = sem foco automático.
[[nodiscard]] f32 focus_distance(const Composition& comp, const Layer& camera, const EffectInstance& effect, const Mat4& view,
                                 f64 time) noexcept;

} // namespace camera_motion
} // namespace aurea
