// =============================================================================
//  Aurea / scene3d / Cloud3D.hpp
//
//  Kit de céu da NUVEM 3D (efeito "aurea.shape3d.cloud", "Nuvem 3D").
//
//  A nuvem continua sendo a forma 3D Cloud (um cubo unitário que delimita um
//  campo de densidade marchado no cloud.frag). Este módulo é a parte do MOTOR
//  que decide O QUE o shader marcha:
//
//   - TIPO: 20 tipos em 5 grupos (baixas, médias, altas, tempestade, rasteiras).
//     Cada tipo é um PRESET de números (proporção da caixa, lóbulos, lâmina,
//     espalhamento no topo, base plana, ruído, erosão, cor própria...) e uma
//     regra de onde os lóbulos nascem (domo, torre, lâmina, lente, rolo...).
//     Dois tipos se misturam número a número, e os lóbulos de um viram os do
//     outro pelo índice (a mistura é um "morph" entre os dois desenhos).
//   - SEMENTE: cada nuvem nova nasce com uma semente própria, então duas
//     nuvens nunca são iguais; "Transformar" leva a forma até outra semente.
//   - BANCO: uma área cheia de sub-nuvens (tipos vizinhos, tamanhos e
//     profundidades variados). Cada sub-nuvem é um desenho próprio.
//   - FORMA / LUZ / MOVIMENTO / REALISMO: modificadores sobre o preset.
//     100 % (ou 0 nos de ±) = o tipo como ele é.
//
//  Tudo é parâmetro de efeito: keyframes, expressões, desfazer e gravação
//  vêm do sistema de efeitos. O renderer avalia `evaluate` no instante da
//  camada e chama `build_draws`, que devolve, por desenho, a caixa (matriz
//  local) e os 29 vec4 que o cloud.frag lê (ver `common/cloud_block.glsl`).
//
//  Prévia × export: a prévia usa a "Qualidade na edição"; o export, a
//  "Qualidade" (nunca menos que a da edição).
//
//  Nuvem sem o efeito (projeto antigo) = o caminho antigo do shader, igual.
// =============================================================================
#pragma once

#include "aurea/core/Math.hpp"
#include "aurea/core/Types.hpp"

#include <array>
#include <memory>
#include <vector>

namespace aurea {
struct Layer;
class ParameterRegistry;
}

namespace aurea::scene3d::cloud3d {

/// Chave estável do efeito (a mesma de effect_keys::kCloud3D).
inline constexpr const char* kEffectKey = "aurea.shape3d.cloud";

enum class CloudType : u32 {
    // Baixas
    Cumulus = 0, TowerCumulus, Stratus, Stratocumulus, Nimbostratus,
    // Médias
    Altocumulus, Altostratus, Lenticular,
    // Altas
    Cirrus, Cirrostratus, Cirrocumulus,
    // Tempestade
    Cumulonimbus, Mammatus, Shelf, Roll,
    // Rasteiras
    FogBank, Mist, Smoke, Dust, Ash,
    Count,
};
inline constexpr u32 kTypeCount = static_cast<u32>(CloudType::Count);

/// Grupos do seletor (0 baixas, 1 médias, 2 altas, 3 tempestade, 4 rasteiras).
inline constexpr u32 kGroupCount = 5;
[[nodiscard]] u32 type_group(u32 type) noexcept;
/// Nome estável do tipo ("cumulus", "fog_bank"...). Nulo fora da faixa.
[[nodiscard]] const char* type_key(u32 type) noexcept;

/// Índices dos parâmetros do efeito (gravados no projeto: só ANEXAR).
enum Param : u32 {
    // Tipo
    kType = 0, kSeed, kBlendType, kBlend, kMorphSeed, kMorph,
    // Banco de nuvens
    kBank, kBankCount, kBankArea, kBankDepth, kBankVariety,
    // Forma
    kLobeSize, kLobeCount, kRoundness, kEdge, kTower, kBase, kWidth, kHeight, kDepth, kErode, kCarve,
    // Luz
    kSun, kRim, kScatter, kUnderside, kShadow, kLitTint, kShadeTint, kAmbient,
    // Movimento
    kDrift, kWindDir, kBillow, kTear, kLoop, kLoopLength,
    // Realismo
    kQuality, kEditQuality,
    kParamCount,
};

/// Níveis de qualidade (Baixa, Média, Alta, Ultra).
inline constexpr u32 kQualityCount = 4;
struct Budget {
    u32 steps = 0;       ///< passos do raio dentro da caixa
    u32 lightSteps = 0;  ///< passos da sombra própria (rumo à luz)
    u32 octaves = 0;     ///< oitavas do ruído fino
};
[[nodiscard]] Budget quality_budget(u32 level) noexcept;
/// Custo relativo (passos × amostras de ruído) — o mesmo número que o shader paga.
[[nodiscard]] f32 quality_cost(u32 level) noexcept;

/// Declara os parâmetros (o efeito e a avaliação usam a MESMA declaração).
void declare_parameters(ParameterRegistry& p);
/// A declaração, construída uma vez.
[[nodiscard]] const ParameterRegistry& parameters();

/// Valores do efeito num instante (todos já presos na faixa).
struct Settings {
    u32 type = 0, blendType = 0;
    u32 seed = 1, morphSeed = 2;
    f32 blend = 0.f, morph = 0.f;            ///< 0..1
    bool bank = false;
    u32 bankCount = 5;
    f32 bankArea = 3.f, bankDepth = 1.2f, bankVariety = .6f;
    f32 lobeSize = 1.f, lobeCount = 1.f;     ///< multiplicadores
    f32 roundness = 0.f, edge = 0.f;         ///< −1..1 (0 = do tipo)
    f32 tower = 1.f;
    f32 base = 0.f;                          ///< −1..1
    f32 width = 1.f, height = 1.f, depth = 1.f;
    f32 erode = 0.f, carve = 0.f;            ///< 0..1 (somam ao tipo)
    f32 sun = 1.f, rim = 1.f, scatter = 1.f, underside = 1.f, shadow = 1.f, ambient = 1.f;
    Vec3 litTint{1.f, 1.f, 1.f};             ///< linear
    Vec3 shadeTint{1.f, 1.f, 1.f};           ///< linear
    f32 drift = 0.f;                         ///< larguras da nuvem por segundo × 0,01
    f32 windDir = 0.f;                       ///< graus (0 = +X)
    f32 billow = 0.f, tear = 0.f;            ///< 0..1
    bool loop = false;
    f32 loopLength = 6.f;                    ///< segundos
    u32 quality = 2, editQuality = 0;
    f64 seconds = 0.0;                       ///< tempo local da camada (s)
};

/// O efeito da camada (o primeiro LIGADO) avaliado em `localFrame` (quadros
/// da camada, fracionário). Nulo = a camada não tem o efeito (nuvem antiga).
[[nodiscard]] std::shared_ptr<const Settings> evaluate(const Layer& layer, f64 localFrame, f64 fps);

/// vec4 por desenho no bloco do cloud.frag (de `alpha` até o fim do SceneBlock).
inline constexpr u32 kBlockVec4 = 29;
/// Lóbulos por desenho (os últimos 12 vec4 do bloco).
inline constexpr u32 kMaxLobes = 12;
inline constexpr u32 kLobeBase = kBlockVec4 - kMaxLobes;

struct Draw {
    /// Caixa da sub-nuvem no espaço do modelo (cubo unitário → caixa).
    Mat4 local = Mat4::identity();
    /// `cloudHead` do bloco: x = 1 (kit), y = passos, z = passos de luz, w = oitavas.
    Vec4 head{};
    std::array<Vec4, kBlockVec4> data{};
    /// Centro da caixa (espaço do modelo), para ordenar as transparências.
    Vec3 center{};
};

/// Os desenhos da nuvem: 1, ou `bankCount` no banco. `exportQuality` = o
/// quadro do export (usa "Qualidade"); senão a da edição.
void build_draws(const Settings& s, bool exportQuality, std::vector<Draw>& out);

/// Semente nova para uma nuvem criada agora (nunca a mesma em sequência).
[[nodiscard]] u32 fresh_seed() noexcept;

} // namespace aurea::scene3d::cloud3d
