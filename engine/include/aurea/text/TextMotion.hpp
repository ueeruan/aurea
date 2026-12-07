// =============================================================================
//  Aurea / text / TextMotion.hpp
//
//  Animações prontas de texto do Estúdio (1.1.5). Cada uma é UM animador da
//  camada (TextAnimator::motion = id) com Progresso 0–100 animável, "Baseado
//  em" (letra, letra sem espaços, palavra, linha), ordem aleatória e poucos
//  ajustes próprios. Tudo em função do progresso; as distâncias são em % do
//  tamanho do texto, então a animação acompanha qualquer fonte.
//
//  O catálogo é dado (kSpecs em TextMotion.cpp). Os ids vão para o projeto:
//  acrescente só no fim, nunca reordene.
// =============================================================================
#pragma once

#include "aurea/text/TextAnimator.hpp"

#include <string>
#include <vector>

namespace aurea::text {

inline constexpr u32 kMotionParamCount = 8;
/// Trilhas (effectParamIndex), depois dos blocos dos seletores (8 × 64).
inline constexpr u32 kMotionProgress = 512;
inline constexpr u32 kMotionParam0 = 513;
inline constexpr u32 kMotionKeyEnd = kMotionParam0 + kMotionParamCount;

enum class MotionCategory : u8 { Fly, Type, Flicker, Stretch, Spacing, Advanced, _Count };

/// Nome do ajuste na interface. Acrescente só no fim.
enum class MotionLabel : u8 {
    None, Distance, Rotation, Scale, Together, Blur, Strength, Spacing, PositionX, PositionY, Opacity, Hue, CharacterShift, Bounce,
};
struct MotionParam { MotionLabel label = MotionLabel::None; f32 min = 0, max = 100, value = 0; };

struct MotionSpec {
    const char* key;            ///< nome estável (texto da interface e testes)
    MotionCategory category;
    u8 basedOn = 0;             ///< como TextSelector::basedOn
    bool random = false;
    bool out = false;           ///< saída: 0 % parado, 100 % sumiu
    MotionParam params[kMotionParamCount] = {};
};

/// Ids 1..motion_count(); 0 = nenhuma.
[[nodiscard]] u32 motion_count() noexcept;
[[nodiscard]] const MotionSpec* motion_spec(u32 id) noexcept;
/// Animador novo com os padrões da animação.
[[nodiscard]] TextAnimator make_motion_animator(u32 id);

/// Soma a animação `ai` nos glifos. `content` falso = quem chama não troca as
/// letras antes do layout (texto 3D): sem cursor.
void evaluate_motion(const TextData& t, u32 ai, const TrackSet& tracks, f64 local, f64 fps, const std::vector<GlyphUnits>& units,
                     u32 chars, u32 words, u32 lines, bool content, std::vector<GlyphAnim>& out);
/// A animação troca letras antes do layout (cursor, decifrar, caracteres)?
[[nodiscard]] bool motion_changes_content(u32 id) noexcept;
/// Troca as letras em `cps`; `slots` recebe a vaga (TextData::charSlots), para o texto não andar.
void apply_motion_content(const TextData& t, u32 ai, const TrackSet& tracks, f64 local, f64 fps, std::vector<u32>& cps, std::vector<u32>& slots);
[[nodiscard]] std::vector<u32> decode_code_points(const std::string& s);
[[nodiscard]] std::string encode_code_points(const std::vector<u32>& cps);
/// O quanto a animação pode levar uma letra para fora da caixa (px).
[[nodiscard]] f32 motion_padding(const TextAnimator& a, u32 ai, const TrackSet& tracks, f32 size, usize chars) noexcept;

/// Miniatura: o estado de cada letra de `kMotionSample` em `progress` (0..1).
/// 12 floats por letra: x, y (em), escala x, y, giro°, opacidade, desfoque (em), r, g, b, mistura, código.
inline constexpr const char* kMotionSample = "ABC123";
inline constexpr u32 kMotionSampleLetters = 6, kMotionSampleFloats = 12;
u32 motion_sample(u32 id, f32 progress, f32* out, u32 capacity);

} // namespace aurea::text
