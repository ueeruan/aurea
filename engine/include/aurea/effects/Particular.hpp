// =============================================================================
//  Aurea / effects / Particular.hpp
//
//  O Particular: o sistema de partículas do app antigo, refeito nativo no
//  motor como o efeito `effect_keys::kParticular` (ParticularEffect.cpp).
//
//  Ele substituiu o motor das camadas de partículas: uma camada nova de
//  partículas é uma `LayerKind::ParticleSystem` marcada com
//  `ParticleEmitter::Particular`, cuja imagem é transparente e cujo primeiro
//  efeito é o Particular. As camadas antigas (qualquer outro emissor) abrem e
//  desenham como sempre — nenhum projeto perde camada.
//
//  Os presets são os do app antigo. Os números da API (`add_particles`,
//  `apply_particle_preset`) começam em `kPresetBase` para não colidir com os
//  presets das camadas antigas (0..18), que continuam valendo.
// =============================================================================
#pragma once

#include "aurea/effects/Parameter.hpp"

namespace aurea { struct EffectEval; }

namespace aurea::particular {

/// Presets: 0 Padrão, 1 Chuva, 2 Neve, 3 Fogo, 4 Faíscas, 5 Fogos de
/// artifício, 6 Poeira, 7 Bokeh, 8 Rede (plexus); 1.0.8: 9 Borboletas,
/// 10 Folhas caindo, 11 Pétalas, 12 Corações, 13 Estrelas cintilantes,
/// 14 Vaga-lumes, 15 Confetes, 16 Flocos de neve.
inline constexpr u32 kPresetCount = 17;
/// Número do preset 0 na API do motor/bridges (preset `kPresetBase + i`).
inline constexpr u32 kPresetBase = 20;

/// Índices dos parâmetros do efeito (contrato com a UI e com os projetos:
/// só se acrescenta no fim).
enum Param : u32 {
    kRate = 0, kPreRoll, kPositionX, kPositionY, kPositionZ,
    kEmitterW, kEmitterH, kEmitterD, kEmitterSphere,
    kVelocity, kVelocityRandom, kDirectionTilt, kDirectionSpin, kSpread, kOutwards,
    kGravity, kWindX, kWindY, kWindZ, kAirDrag, kTurbulence, kTurbulenceSpeed,
    kLife, kLifeRandom, kSize, kSizeRandom, kSizeEnd, kOpacity, kFadeIn, kFadeOut,
    kFeather, kStretch, kColor, kColorEnd, kColorRandom, kAddMode, kShowSource, kSeed,
    kMotionBlur, kShutterAngle,
    // Rede (plexus): linhas entre partículas próximas.
    kPlexus, kPlexusDistance, kPlexusWidth, kPlexusOpacity, kPlexusPoints,
    // Superfície da rede (0.2.1): faces transparentes entre trios ligados.
    kPlexusSurface, kPlexusSurfaceOpacity, kPlexusSurfacePoints,
    // Forma da partícula (1.0.8): desenho, giro, bater de asas/balanço, cintilar.
    kShape, kSpin, kFlutter, kTwinkle,
    kBehavior, kPathLayer, kSpriteLayer, kGridX, kGridY, kGridZ, kDisperse,
    kSizeCurve, kOpacityCurve, kUseLifeGradient, kLifeGradient,
    // 1.2.0 (F1): como o desfoque de movimento é feito (ver BlurMode).
    kBlurMode,
    kParamCount,
};

/// Modos de `kBlurMode` (ordem = contrato com os projetos). O slot é
/// `kParamLegacyZero`: uma instância salva antes de 1.2.0 (sem o slot) abre
/// em Esticar, idêntica; um efeito novo nasce em Subquadros.
enum BlurMode : u32 {
    /// Cada partícula vira um quadrado esticado no trajeto do obturador (o
    /// desenho de antes de 1.2.0: uma elipse comprida e mais fraca).
    kBlurStretch = 0,
    /// O desfoque das formas: a partícula é desenhada em N instantes de
    /// subquadro dentro do obturador (posição, giro e escala de cada um) e as
    /// cópias são somadas com peso 1/N.
    kBlurSubframes = 1,
};

/// Formas de `kShape` (ordem = contrato com os projetos).
enum Shape : u32 {
    kShapeDisc = 0, kShapeStar, kShapeHeart, kShapeLeaf, kShapePetal, kShapeButterfly,
    kShapeConfetti, kShapeSparkle, kShapeSnowflake,
    kShapeLine, kShapeShadedSphere, kShapeFadedSphere, kShapeDarkFadedSphere, kShapeBubble,
    kShapeMotionPolygon, kShapeMotionSquare, kShapeTriangle, kShapeQuad,
    kShapeTexturedTriangle, kShapeTexturedQuad, kShapeTetrahedron, kShapeCube,
    kShapeLensConvex, kShapeLensConcave, kShapeLensFade, kShapeLensDarkFade, kShapeLensBubble,
    kShapeTexturedSquare, kShapeTexturedDisc, kShapeTexturedFadedDisc,
    kShapeGlowSphere, kShapeGlowStar, kShapeCloudlet, kShapeStreaklet, kShapeSprite,
    kShapeCount,
};

/// Escreve o preset `preset` (0..kPresetCount-1) na instância: volta todos os
/// parâmetros ao padrão da declaração e aplica os do preset. A semente é
/// preservada. false = preset fora da faixa ou instância incompatível.
/// O obturador do modo Subquadros de uma instância (planejamento): a janela
/// (em quadros, relativa ao instante do quadro), um teto da velocidade das
/// partículas na tela (px da composição por segundo), quantos vértices custa
/// um instante e se a imagem muda dentro da janela. O renderer escolhe o nº
/// de amostras com isso (o mesmo `shutter_sample_count` das formas) e grava
/// os instantes em `LayerPlacement::particleShutter`.
struct SubframeShutter {
    f64 beginFrames = 0.0;
    f64 durationFrames = 0.0;
    f64 pixelsPerSecond = 0.0;
    u32 verticesPerSample = 0;
    bool changing = false;
};
/// false = a instância não está em Subquadros ou o obturador está fechado.
[[nodiscard]] bool subframe_shutter(const EffectEval& e, SubframeShutter& out) noexcept;
/// Teto de vértices somando todos os instantes de um quadro (reduz N).
inline constexpr u32 kSubframeVertexBudget = 1'500'000;

[[nodiscard]] bool apply_preset(EffectInstance& instance, const ParameterRegistry& params, u32 preset) noexcept;

} // namespace aurea::particular
