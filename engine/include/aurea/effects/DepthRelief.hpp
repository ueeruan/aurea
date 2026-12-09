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
#include <cmath>

namespace aurea::depth_relief {

enum Param : u32 { kDepth = 0, kFocus, kDetail, kTear, kSmooth, kPerspective, kInvert, kShade, kTemporal, kFill };
inline constexpr f32 kMaxDepth = 8192.0f;

/// Quanto a camada da Cena 3D precisa crescer (1 = nada) para a borda nunca
/// entrar no quadro: câmera deslocada (dx, dy; dz = para a frente) e girada
/// `yawDeg` no Y (positivo olha para +x), relevo entre `nearZ` e `farZ` (px,
/// + = longe) e corrigido em perspectiva (cobre o quadro da câmera padrão).
/// Conta a largura, a altura e o trapézio que o giro abre do lado de longe.
[[nodiscard]] inline f32 cover_scale(f32 compW, f32 compH, f32 eye, f32 nearZ, f32 farZ,
                                     f32 dx, f32 dy, f32 dz, f32 yawDeg) noexcept {
    const f32 hw = compW * 0.5f, hh = compH * 0.5f;
    if (eye <= 1.0f || hw <= 0.0f || hh <= 0.0f) return 1.0f;
    const f32 alpha = std::atan(hw / eye), tb = hh / eye;
    const f32 phi = yawDeg * 0.0174532925f;
    f32 g = 1.0f;
    for (const f32 f : {nearZ, 0.0f, farZ}) {
        const f32 d = eye + f - dz;            // do olho até o plano
        if (eye + f <= 1.0f || d <= 1.0f) continue;
        const f32 halfW = hw * (eye + f) / eye, halfH = hh * (eye + f) / eye;
        for (const f32 side : {-1.0f, 1.0f}) {
            const f32 psi = phi + side * alpha;
            if (std::fabs(psi) >= 1.5f) return 2.0f;
            const f32 x = std::fabs(dx + d * std::tan(psi)) / halfW;
            const f32 y = (std::fabs(dy) + tb * d * std::cos(alpha) / std::cos(psi)) / halfH;
            g = x > g ? x : g;
            g = y > g ? y : g;
        }
    }
    return g;
}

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
