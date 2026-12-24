// =============================================================================
//  Aurea / scene3d / MaterialLobes.hpp
//
//  Os canais do MATERIAL AVANÇADO: verniz, vidro, tecido, escovado, filme fino,
//  subsuperfície, desenho procedural e imperfeições. Continuam a numeração do
//  ajuste de material (0..9 = cor, opacidade, metal, rugosidade e emissão): o
//  número é o paramIndex da trilha TrackProperty::MaterialParam e o bit da
//  máscara gravada no projeto. Só se acrescenta no fim.
// =============================================================================
#pragma once

#include "aurea/core/Math.hpp"

#include <algorithm>
#include <array>

namespace aurea::scene3d {

enum class MaterialLobe : u32 {
    Clearcoat = 10, ClearcoatRoughness, Transmission, Ior, Sheen, SheenRoughness,
    Anisotropy, AnisotropyAngle, Iridescence, FilmThickness, Subsurface, Dispersion,
    Thickness, PatternAmount, PatternScale, Scratches, Dust, Fingerprints, Wear, WearScale,
    Count
};

inline constexpr u32 kFirstMaterialLobe = 10;
inline constexpr u32 kMaterialLobeCount = static_cast<u32>(MaterialLobe::Count) - kFirstMaterialLobe;
static_assert(static_cast<u32>(MaterialLobe::Count) <= 32, "a mascara do ajuste de material tem 32 bits");

struct LobeRange { f32 minimum, maximum, neutral; };

/// Faixa e valor neutro (o que não muda nada) de cada canal, na ordem do enum.
inline constexpr std::array<LobeRange, kMaterialLobeCount> kLobeRanges{{
    {0, 1, 0}, {0, 1, 0.05f}, {0, 1, 0}, {1, 2.5f, 1.5f}, {0, 1, 0}, {0.3f, 1, 0.5f},
    {0, 1, 0}, {0, 1, 0}, {0, 1, 0}, {0, 1200, 400}, {0, 1, 0}, {0, 1, 0},
    {0, 1, 0}, {0, 1, 0}, {0.1f, 8, 1}, {0, 1, 0}, {0, 1, 0}, {0, 1, 0}, {0, 1, 0}, {0.1f, 8, 1},
}};

using LobeValues = std::array<f32, kMaterialLobeCount>;

[[nodiscard]] constexpr LobeValues neutral_lobes() noexcept {
    LobeValues v{};
    for (u32 i = 0; i < kMaterialLobeCount; ++i) v[i] = kLobeRanges[i].neutral;
    return v;
}

[[nodiscard]] constexpr u32 lobe_index(MaterialLobe lobe) noexcept { return static_cast<u32>(lobe) - kFirstMaterialLobe; }

enum class SurfacePattern : u32 { None, Wood, Marble, Concrete, Leather, Fabric, Flakes, Ice, Ripples, Grain, Skin };

/// O que um material da biblioteca tem além dos canais: o desenho, a segunda
/// cor (multiplica a cor base — trocar a cor recolore o desenho inteiro) e a cor
/// do meio transparente numa espessura do objeto.
struct SurfaceProfile {
    SurfacePattern pattern = SurfacePattern::None;
    Vec3 second{1, 1, 1};
    Vec3 medium{1, 1, 1};
    f32 filmIor = 0;        // filme fino; 0 = pelo metal (film_ior)
};

/// IOR do filme. Água ou óleo (1,33) quase não tinge um metal: quem dá cor ao aço
/// é o óxido, bem mais denso. O valor da biblioteca ou do arquivo vem primeiro.
[[nodiscard]] constexpr f32 film_ior(f32 declared, f32 metallic) noexcept {
    const f32 t = metallic < 0 ? 0 : metallic > 1 ? 1 : metallic;
    return declared > 0 ? declared : 1.33f + 0.47f * t;
}

struct LibraryMaterial {
    Vec3 color;             // linear
    f32 metallic, roughness;
    LobeValues lobes;
    SurfaceProfile surface;
};

namespace library_detail {
struct Lobe { MaterialLobe id; f32 value; };
template <usize N>
constexpr LobeValues lobes(const Lobe (&set)[N]) noexcept {
    LobeValues v = neutral_lobes();
    for (const Lobe& l : set) v[lobe_index(l.id)] = l.value;
    return v;
}
} // namespace library_detail

/// A BIBLIOTECA. Os valores são do AUREA; cores e índices de refração de tabelas
/// físicas públicas (vidro 1,5; água 1,33; gelo 1,31; cristal 1,7). A posição é
/// o número gravado no projeto: só se acrescenta no fim.
inline constexpr std::array<LibraryMaterial, 20> kMaterialLibrary = [] {
    using enum MaterialLobe;
    using library_detail::lobes;
    using P = SurfacePattern;
    return std::array<LibraryMaterial, 20>{{
        // 0 vidro claro
        {{0.98f, 0.99f, 0.99f}, 0, 0.02f, lobes({{Transmission, 1}, {Ior, 1.5f}, {Thickness, 1}}), {P::None, {1, 1, 1}, {0.93f, 0.98f, 0.95f}}},
        // 1 vidro fosco
        {{0.97f, 0.98f, 0.99f}, 0, 0.42f, lobes({{Transmission, 1}, {Ior, 1.45f}, {Thickness, 0.6f}}), {P::None, {1, 1, 1}, {0.90f, 0.96f, 0.95f}}},
        // 2 cristal
        {{1, 1, 1}, 0, 0.0f, lobes({{Transmission, 1}, {Ior, 1.7f}, {Thickness, 1}, {Dispersion, 0.6f}}), {}},
        // 3 água
        {{0.94f, 0.98f, 1}, 0, 0.02f, lobes({{Transmission, 1}, {Ior, 1.33f}, {Thickness, 1}, {PatternAmount, 0.35f}, {PatternScale, 1.2f}}),
         {P::Ripples, {1, 1, 1}, {0.42f, 0.80f, 0.86f}}},
        // 4 gelo
        {{0.93f, 0.97f, 1}, 0, 0.10f, lobes({{Transmission, 0.82f}, {Ior, 1.31f}, {Thickness, 0.9f}, {Subsurface, 0.3f}, {PatternAmount, 0.75f}}),
         {P::Ice, {1.05f, 1.04f, 1.03f}, {0.62f, 0.86f, 0.95f}}},
        // 5 plástico granulado
        {{0.05f, 0.22f, 0.62f}, 0, 0.42f, lobes({{PatternAmount, 0.6f}}), {P::Grain, {1, 1, 1}, {1, 1, 1}}},
        // 6 borracha
        {{0.022f, 0.022f, 0.024f}, 0, 0.82f, lobes({{Sheen, 0.12f}, {SheenRoughness, 0.7f}, {PatternAmount, 0.45f}, {PatternScale, 0.8f}}),
         {P::Grain, {1, 1, 1}, {1, 1, 1}}},
        // 7 tecido
        {{0.30f, 0.33f, 0.40f}, 0, 0.92f, lobes({{Sheen, 0.45f}, {SheenRoughness, 0.55f}, {PatternAmount, 1}}), {P::Fabric, {0.62f, 0.64f, 0.70f}, {1, 1, 1}}},
        // 8 veludo
        {{0.20f, 0.012f, 0.035f}, 0, 0.95f, lobes({{Sheen, 1}, {SheenRoughness, 0.34f}}), {}},
        // 9 couro
        {{0.22f, 0.085f, 0.035f}, 0, 0.46f, lobes({{PatternAmount, 1}, {Clearcoat, 0.12f}, {ClearcoatRoughness, 0.45f}}),
         {P::Leather, {0.52f, 0.46f, 0.42f}, {1, 1, 1}}},
        // 10 madeira
        {{0.46f, 0.25f, 0.105f}, 0, 0.46f, lobes({{PatternAmount, 1}, {Clearcoat, 0.35f}, {ClearcoatRoughness, 0.25f}}),
         {P::Wood, {0.42f, 0.33f, 0.26f}, {1, 1, 1}}},
        // 11 mármore
        {{0.86f, 0.85f, 0.83f}, 0, 0.14f, lobes({{PatternAmount, 1}, {Subsurface, 0.25f}}), {P::Marble, {0.30f, 0.32f, 0.35f}, {1, 1, 1}}},
        // 12 concreto
        {{0.40f, 0.39f, 0.37f}, 0, 0.88f, lobes({{PatternAmount, 1}}), {P::Concrete, {0.66f, 0.66f, 0.67f}, {1, 1, 1}}},
        // 13 pele
        {{0.62f, 0.34f, 0.24f}, 0, 0.44f, lobes({{Subsurface, 0.75f}, {PatternAmount, 0.8f}, {Sheen, 0.08f}, {SheenRoughness, 0.5f}}),
         {P::Skin, {0.94f, 0.66f, 0.60f}, {1, 1, 1}}},
        // 14 cera
        {{0.86f, 0.66f, 0.36f}, 0, 0.36f, lobes({{Subsurface, 1}}), {}},
        // 15 porcelana
        {{0.84f, 0.84f, 0.82f}, 0, 0.30f, lobes({{Clearcoat, 1}, {ClearcoatRoughness, 0.02f}, {Subsurface, 0.2f}}), {}},
        // 16 pintura automotiva
        {{0.42f, 0.008f, 0.012f}, 0.55f, 0.34f, lobes({{Clearcoat, 1}, {ClearcoatRoughness, 0.02f}, {PatternAmount, 0.6f}}),
         {P::Flakes, {1.9f, 1.6f, 1.6f}, {1, 1, 1}}},
        // 17 pérola (mica coberta de dióxido de titânio)
        {{0.70f, 0.67f, 0.65f}, 0, 0.22f, lobes({{Clearcoat, 0.8f}, {ClearcoatRoughness, 0.08f}, {Iridescence, 1}, {FilmThickness, 340}, {Subsurface, 0.3f}}),
         {P::None, {1, 1, 1}, {1, 1, 1}, 2.6f}},
        // 18 ouro antigo
        {{1.0f, 0.70f, 0.29f}, 1, 0.24f, lobes({{Scratches, 0.55f}, {Dust, 0.16f}, {Fingerprints, 0.35f}, {Wear, 0.5f}}), {}},
        // 19 aço temperado (cores de filme de óxido)
        {{0.56f, 0.57f, 0.58f}, 1, 0.22f, lobes({{Anisotropy, 0.65f}, {Iridescence, 1}, {FilmThickness, 260}, {Scratches, 0.35f}}),
         {P::None, {1, 1, 1}, {1, 1, 1}, 1.8f}},
    }};
}();

/// O número gravado em MaterialOverride::finishProfile: 1..100 são os metais de
/// MetalFinishes.hpp; daqui em diante, a biblioteca.
inline constexpr u32 kFirstLibraryProfile = 101;
[[nodiscard]] constexpr bool has_library_surface(u32 profile) noexcept {
    return profile >= kFirstLibraryProfile && profile < kFirstLibraryProfile + kMaterialLibrary.size();
}
[[nodiscard]] constexpr SurfaceProfile library_surface(u32 profile) noexcept {
    return has_library_surface(profile) ? kMaterialLibrary[profile - kFirstLibraryProfile].surface : SurfaceProfile{};
}

} // namespace aurea::scene3d
