#pragma once
// =============================================================================
//  Aurea / effects / DepthRelief.hpp
//
//  Relevo 3D (IA) — 1.1.6 "Cena 3D": a foto, o PNG ou o vídeo vira uma malha
//  com profundidade REAL, estimada pela IA (MiDaS, ai::DepthMapService, com a
//  estabilização no tempo do vídeo). Num plano da cena 3D o grupo desenha a
//  malha como geometria (scene3d/depth_relief.vert): a câmera 3D da
//  composição mostra a paralaxe de verdade, como no Blender/After Effects.
//  Fora da cena 3D a camada segue plana (o efeito não muda a imagem 2D).
// =============================================================================
#include "aurea/effects/Effect.hpp"

namespace aurea::depth_relief {

enum Param : u32 { kDepth = 0, kFocus, kDetail, kTear, kSmooth, kPerspective, kInvert, kShade, kTemporal, kFill };
inline constexpr f32 kMaxDepth = 8192.0f;

/// Espelho do fim do bloco `ReliefBlock` de scene3d/depth_relief.vert.
struct Uniforms {
    Vec4 src;     ///< região da imagem final (px da camada)
    Vec4 layer;   ///< largura e altura naturais (px), lo, hi da disparidade
    Vec4 shape;   ///< profundidade (px), foco (0..1), rasgar bordas (0..1), inverter
    Vec4 grid;    ///< células x, y, sombreamento (0..1), suavizar (texels do mapa)
    Vec4 eye;     ///< olho de referência (px da camada); w = 1 corrige a perspectiva
};
static_assert(sizeof(Uniforms) == 80);

/// A malha de um plano da cena. `cells` 0 = plano normal (sem mapa ainda).
struct Scene {
    Uniforms uniforms{};
    TextureHandle depth{};
    u32 cells = 0;
    bool fill = false;   ///< passe de preenchimento atrás das bordas rasgadas
    [[nodiscard]] u32 vertex_count() const noexcept { return cells * 6u; }
};

[[nodiscard]] bool is_relief(EffectTypeId type) noexcept;
/// Parâmetros + o mapa resolvido no planejamento (`e.aux`, `e.auxInfo`) →
/// a malha para a imagem `input` da camada de tamanho natural `layerW×layerH`.
/// O olho de referência (`uniforms.eye`) é de quem chama (o renderer conhece
/// a câmera padrão e o mundo da camada). Devolve o número de células.
[[nodiscard]] u32 fill(const EffectEval& e, const LayerImage& input, f32 layerW, f32 layerH, Scene& out) noexcept;
/// Profundidade (px) pedida — 0 = efeito desligado.
[[nodiscard]] f32 depth_of(const EffectEval& e) noexcept;

} // namespace aurea::depth_relief
