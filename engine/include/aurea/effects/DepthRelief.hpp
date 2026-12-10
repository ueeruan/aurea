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
#include <algorithm>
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

/// Onde está a luz da foto (0..1 da imagem): a região clara mais forte, com a
/// imagem borrada (uma lâmpada, a janela, o céu) e um leve peso para o alto.
/// false = nenhuma área clara o bastante (a luz fica no padrão).
[[nodiscard]] inline bool find_light(const u8* rgba, u32 w, u32 h, Vec2& out) noexcept {
    if (!rgba || w < 4 || h < 4) return false;
    constexpr u32 kGrid = 40;
    const u32 gw = kGrid, gh = std::max<u32>(4, static_cast<u32>(kGrid * static_cast<f32>(h) / static_cast<f32>(w)));
    f32 cells[kGrid * 128]{};
    if (gh > 128) return false;
    for (u32 gy = 0; gy < gh; ++gy) for (u32 gx = 0; gx < gw; ++gx) {
        // 4×4 amostras por célula (a luma em sRGB, como o olho vê).
        f32 sum = 0.0f;
        for (u32 sy = 0; sy < 4; ++sy) for (u32 sx = 0; sx < 4; ++sx) {
            const u32 x = std::min(w - 1, static_cast<u32>((gx + (sx + 0.5f) / 4.0f) * w / gw));
            const u32 y = std::min(h - 1, static_cast<u32>((gy + (sy + 0.5f) / 4.0f) * h / gh));
            const u8* p = rgba + (static_cast<usize>(y) * w + x) * 4;
            sum += (0.2126f * p[0] + 0.7152f * p[1] + 0.0722f * p[2]) * (p[3] / 255.0f) / 255.0f;
        }
        cells[gy * gw + gx] = sum / 16.0f;
    }
    f32 best = -1.0f, bestLuma = 0.0f;
    u32 bx = 0, by = 0;
    for (u32 gy = 0; gy < gh; ++gy) for (u32 gx = 0; gx < gw; ++gx) {
        f32 blur = 0.0f, wsum = 0.0f;   // 5×5: uma lâmpada, não um pixel
        for (i32 dy = -2; dy <= 2; ++dy) for (i32 dx = -2; dx <= 2; ++dx) {
            const i32 x = static_cast<i32>(gx) + dx, y = static_cast<i32>(gy) + dy;
            if (x < 0 || y < 0 || x >= static_cast<i32>(gw) || y >= static_cast<i32>(gh)) continue;
            const f32 k = 1.0f / (1.0f + static_cast<f32>(dx * dx + dy * dy));
            blur += cells[static_cast<u32>(y) * gw + static_cast<u32>(x)] * k;
            wsum += k;
        }
        blur /= wsum;
        const f32 peak = std::max(blur, cells[gy * gw + gx] * 0.8f);
        const f32 score = peak * peak * (1.12f - 0.3f * (static_cast<f32>(gy) + 0.5f) / static_cast<f32>(gh));
        if (score > best) { best = score; bestLuma = peak; bx = gx; by = gy; }
    }
    if (bestLuma < 0.55f) return false;
    out = Vec2{(static_cast<f32>(bx) + 0.5f) / static_cast<f32>(gw), (static_cast<f32>(by) + 0.5f) / static_cast<f32>(gh)};
    return true;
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
