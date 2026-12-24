#pragma once

#include "aurea/effects/Parameter.hpp"

#include <array>

namespace aurea { struct Layer; }

namespace aurea::repeat_layout {

inline constexpr char kModelKey[] = "aurea.3d.replicator";
inline constexpr char kPlaneKey[] = "aurea.repeat.arrange";
inline constexpr char kToonKey[] = "aurea.3d.toon";
inline constexpr u32 kMaxCopies = 64;

enum Param : u32 {
    Count, Layout, Spacing, Columns, Radius, EndLayout, Morph,
    Rotation, EndScale, Scatter, RandomRotation, Seed,
    Focus, FocusRadius, FocusScale, Progress, Stagger,
    ColorStart, ColorEnd, ColorMix, UseData, ScaleData,
    // Só no 3D (22/12/2026); ausentes ou no padrão = o repetidor de sempre.
    FaceOut, RandomScale, Order, Delay, EnterOffset, EnterRotation, EnterScale, CopyScale, ParameterCount,
};

using ModelValues = std::array<ParamValue, ParameterCount>;

struct Copy {
    Vec3 position{};
    Vec3 rotation{};
    f32 scale = 1;
    f32 opacity = 1;
    Vec4 tint{};
    bool faceOut = false;     ///< 3D: a frente da cópia aponta para fora
    Quat facing{};
};

void declare_parameters(ParameterRegistry&, bool spatial);
[[nodiscard]] const ParameterRegistry& model_parameters();
[[nodiscard]] u32 count(const ParamValue*) noexcept;
[[nodiscard]] Copy sample(const ParamValue*, const EffectInstance*, u32 index) noexcept;
/// Repetidor 3D: quantidade com o teto do aparelho (nunca abaixo de kMaxCopies) e a cópia com os
/// parâmetros que só existem no 3D. `sample` continua sendo a do 2D.
[[nodiscard]] u32 model_count(const ParamValue*, u32 cap) noexcept;
[[nodiscard]] Copy sample_model(const ParamValue*, const EffectInstance*, u32 index, u32 count) noexcept;
/// Vez da cópia na ordem escolhida, de 0 a count - 1.
[[nodiscard]] f32 rank(const ParamValue*, u32 index, u32 count) noexcept;
[[nodiscard]] const EffectInstance* active(const Layer&, const char* key) noexcept;
[[nodiscard]] ModelValues evaluate_model(const Layer&, const EffectInstance&, f64 time) noexcept;
[[nodiscard]] u32 toon_bands(const Layer&, f64 time) noexcept;

} // namespace aurea::repeat_layout
