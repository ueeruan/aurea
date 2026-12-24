#pragma once
// =============================================================================
//  Aurea / scene3d / Copies3D.hpp — onde ficam as cópias de um objeto 3D
//
//  Um lugar só decide a posição de cada cópia, no quadro e em cada subquadro
//  do desfoque: o Repetidor 3D (linha, grade, anel, dispersão, esfera,
//  espiral, cubo, com atraso por cópia), o "Espalhar na superfície" (sobre
//  outra camada 3D) e a "Queda com física", que parte de um dos dois.
//  A malha existe uma vez na GPU: cada cópia é uma matriz e o renderer junta
//  as iguais num desenho instanciado.
// =============================================================================
#include "aurea/core/Math.hpp"
#include "aurea/core/Types.hpp"

#include <functional>
#include <memory>
#include <vector>

namespace aurea {
class Composition;
class ParameterRegistry;
struct Layer;
struct EffectInstance;
struct Model3DData;
enum class DeviceTier : u8;
}

namespace aurea::scene3d {
struct SceneAsset;

namespace copies3d {

inline constexpr char kSurfaceKey[] = "aurea.3d.scatter_surface";

/// Índices do "Espalhar na superfície" (só acrescentar no fim).
enum : u32 {
    kSurface = 0, kCount, kSeed, kDistance, kSlope, kAlign, kOffset, kScale, kScaleRandom,
    kSpin, kSpinRandom, kTilt, kRest, kProgress, kStagger, kColorStart, kColorEnd, kColorMix, kParamCount
};
void declare_surface_parameters(ParameterRegistry& p);
[[nodiscard]] const ParameterRegistry& surface_parameters();

/// Teto de cópias pela classe: LOW 128, MID 300, HIGH 600, ULTRA 1000; cai
/// ainda com triângulos e desenhos. Nunca abaixo de 64 (o teto antigo).
void set_device_tier(DeviceTier tier) noexcept;
[[nodiscard]] u32 copy_cap(const SceneAsset& asset) noexcept;
[[nodiscard]] u32 copy_cap_for(DeviceTier tier, u64 triangles, u32 draws) noexcept;

struct Copy {
    Mat4 world = Mat4::identity();   ///< mundo (px) ← espaço da camada
    f32 opacity = 1.0f;
    Vec4 tint{};
};

/// O que falta do renderer: o modelo de outra camada e a pose dele.
struct Access {
    std::function<std::shared_ptr<const SceneAsset>(const Layer&)> asset;
    std::function<void(const Layer&, const SceneAsset&, f64 time, std::vector<Mat4>& nodeWorld)> pose;
};

/// A camada desenha cópias? (repetidor, espalhar ou física do objeto inteiro)
[[nodiscard]] bool active(const Layer& layer, const SceneAsset& asset);
/// Todas as cópias no instante da TIMELINE (fracionário).
void evaluate(const Composition& comp, const Layer& layer, const SceneAsset& asset, f64 time, const Access& access,
              std::vector<Copy>& out);
/// As cópias mudam com o tempo mesmo sem keyframe na camada?
[[nodiscard]] bool moves(const Composition& comp, const Layer& layer) noexcept;

/// Pontos sobre a superfície em repouso (testes). `distance` em fração do
/// maior lado; `slope` em graus a partir de "para cima".
struct SurfacePoint { u32 node = 0, prim = 0, triangle = 0, id = 0; f32 u = 0.0f, v = 0.0f; };
[[nodiscard]] std::shared_ptr<const std::vector<SurfacePoint>> surface_points(
    const std::shared_ptr<const SceneAsset>& surface, u32 count, u32 seed, f32 distance, f32 slope);
void clear_cache() noexcept;

/// Espaço da camada (px, Y para baixo) ← cena do modelo.
[[nodiscard]] Mat4 layer_from_model(const Model3DData& model) noexcept;

} // namespace copies3d
} // namespace aurea::scene3d
