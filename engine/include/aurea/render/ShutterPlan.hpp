#pragma once

#include "aurea/timeline/Composition.hpp"
#include <algorithm>
#include <array>
#include <cmath>

namespace aurea {

// One exposure clock for transforms, glyphs, particles and scene geometry.
// No heap allocations; the caller admits the state needed by each sample.
struct ShutterPlan {
    static constexpr u32 kHardLimit = 256;
    /// Trajeto que não se mede (canto atrás da câmera ou no plano dela).
    static constexpr f64 kUnmeasuredPath = 1e6;
    f64 begin = 0.0;
    f64 duration = 0.0;
    u32 count = 1;

    [[nodiscard]] f64 offset(u32 i) const noexcept {
        return duration > 0.0 ? begin + (static_cast<f64>(i) + .5) * duration / std::max(1u, count) : 0.0;
    }
    [[nodiscard]] f32 weight() const noexcept { return 1.f / std::max(1u, count); }
};

/// 1.0.7.1: quantas cenas 3D inteiras (uma por amostra do obturador) cabem
/// num envio de GPU no export. O vigia do driver do celular (Mali, Adreno) e o
/// TDR do Windows derrubam envios de ~2 s; uma cena 3D na qualidade final
/// (sombra 4096, MSAA, AO) custa dezenas de ms num celular. Quatro em 1080p,
/// menos em telas maiores, nunca menos de uma; a soma das amostras é a mesma.
[[nodiscard]] constexpr u32 scene_exposure_samples_per_submission(u32 width, u32 height) noexcept {
    const u64 pixels = static_cast<u64>(width ? width : 1) * (height ? height : 1);
    const u64 fit = (4ull * 1920ull * 1080ull) / pixels;
    return fit < 1 ? 1u : fit > 8 ? 8u : static_cast<u32>(fit);
}

/// 1.1.4 ("exportar 3D com motion blur demora demais e às vezes não sai", Moto
/// g52): no export do CELULAR cada amostra de um grupo 3D é a cena inteira
/// (sombra, MSAA, AO, DOF). Com 0,5 px entre amostras quase todo objeto 3D em
/// movimento ia ao teto (128 cenas por quadro). Grupos 3D no Android/iOS usam
/// no máximo 32 amostras e 1 px entre elas; o 2D e o PC seguem como antes.
struct SceneExposureSampling {
    u32 cap = ShutterPlan::kHardLimit;   ///< amostras por grupo 3D no export
    f64 spacing = .5;                    ///< pixels entre amostras no export
};
inline constexpr SceneExposureSampling kMobileSceneExposureSampling{32, 1.0};
inline constexpr SceneExposureSampling kDesktopSceneExposureSampling{ShutterPlan::kHardLimit, .5};
/// Um lote de amostras 3D do export que leva mais que isto (gravação + GPU):
/// os próximos lotes levam metade das amostras (o vigia do driver mede o envio).
inline constexpr u64 kSlowSceneExposureBatchNs = 400'000'000ull;
/// A partir de quantas amostras de exposição 3D a soma com deslocamento de
/// subpixel substitui o MSAA de cada amostra (RendererSceneExposure.inl).
inline constexpr u32 kSceneExposureJitterAaSamples = 8;
/// Cena 3D a partir de quantos triângulos troca o MSAA pela soma com jitter
/// (Adreno 610: 480 mil com MSAA 4x já levavam 1,4 s por amostra).
inline constexpr u64 kSceneExposureJitterAaTriangles = 250'000ull;
/// Deslocamento de subpixel da amostra `sample` (Halton base 2 e 3, em
/// [-0,5; 0,5) pixel). Os dois caminhos de exposição 3D (em lotes e completo)
/// usam o mesmo, para a mesma imagem.
[[nodiscard]] inline f32 scene_exposure_jitter(u32 sample, u32 base) noexcept {
    f32 f = 1.0f, r = 0.0f;
    for (u32 i = sample + 1; i > 0; i /= base) { f /= static_cast<f32>(base); r += f * static_cast<f32>(i % base); }
    return r - 0.5f;
}
/// Teto de triângulos por passe PBR numa amostra de exposição (1.1.4). O
/// Adreno 610 desenha uns 3 M de triângulos por segundo no passe PBR; 750 mil
/// cabem com folga no vigia de ~2 s por envio.
inline constexpr u64 kSceneExposurePassTriangles = 750'000ull;
/// Amostra medida acima disto (parede, gravação + GPU) vai em partes: um
/// passe do grafo por envio, cada um com a sua cerca.
inline constexpr u64 kSceneExposureSegmentSampleNs = 1'000'000'000ull;

inline f32 motion_blur_amount(f32 amount) noexcept {
    return std::isfinite(amount) ? std::clamp(amount, 0.f, 4.f) : 0.f;
}

inline ShutterPlan shutter_window(const MotionBlurSettings& settings, f32 amount = 1.f) noexcept {
    ShutterPlan plan;
    if (!settings.enabled || !std::isfinite(settings.shutterAngle) || !std::isfinite(settings.shutterPhase)
        || !std::isfinite(amount) || amount <= 0.f) return plan;
    const f64 scale = static_cast<f64>(motion_blur_amount(amount)) / 360.0;
    plan.begin = std::clamp(static_cast<f64>(settings.shutterPhase), -360.0, 360.0) * scale;
    plan.duration = std::clamp(static_cast<f64>(settings.shutterAngle), 0.0, 720.0) * scale;
    return plan;
}

/// `finalSpacing`: pixels entre amostras no export (0,5 = o de sempre; grupos
/// 3D no celular usam kMobileSceneExposureSampling).
inline u32 shutter_sample_count(const MotionBlurSettings& settings, bool finalQuality, f32 quality,
                                f64 pathPixels, bool changing = false, u32 resourceLimit = ShutterPlan::kHardLimit,
                                f64 finalSpacing = .5) noexcept {
    if ((!changing && pathPixels < .01) || resourceLimit < 2) return 1;
    quality = finalQuality ? 1.f : std::clamp(std::isfinite(quality) ? quality : .25f, .1f, 1.f);
    u32 limit = std::min(resourceLimit, std::clamp(settings.adaptiveLimit, 2u, ShutterPlan::kHardLimit));
    if (!finalQuality) limit = std::min(limit, std::max(2u, static_cast<u32>(std::ceil(limit * quality))));
    // "Amostras por quadro" é a escolha da pessoa e vale na PRÉVIA também (a
    // folga do aparelho ainda a reduz por `quality`). A prévia lia só o
    // `previewSamples` fixo (16): subir para 32/64 não mudava nada na tela
    // (beta 2140, "não funciona em frequência muito alta").
    const u32 base = std::clamp(settings.samples, 2u, 64u);
    const u32 minimum = std::min(limit, std::max(2u, static_cast<u32>(std::ceil(base * quality))));
    // Preview changes the spacing in output pixels, not the exposure interval.
    // Final integration stays deterministic regardless of playback/thermal state.
    const f64 spacing = finalQuality ? (std::isfinite(finalSpacing) && finalSpacing > 0.0 ? finalSpacing : .5)
                                     : .75 / quality;
    // Trajeto que não se mede (canto atrás da câmera: shutter_projected_path
    // devolve kUnmeasuredPath): as amostras da pessoa, não o teto. Pedir o teto
    // (até 128 cenas 3D inteiras num quadro) no instante em que um objeto
    // atravessa a câmera estourava a GPU/memória do celular (0.3.0).
    const bool unmeasured = !std::isfinite(pathPixels) || pathPixels >= ShutterPlan::kUnmeasuredPath;
    const f64 wanted = unmeasured ? static_cast<f64>(minimum) : std::ceil(std::max(0.0, pathPixels) / spacing) + 1.0;
    // Prévia (beta 2026-10-07, "o motion blur trava"): as amostras da pessoa
    // são o PISO só enquanto ainda separam o rastro em passos visíveis. Num
    // rastro curto, a partir de 0,75 px entre amostras (na resolução da
    // prévia) mais cópias não mudam um pixel — só multiplicam o custo (64
    // amostras num objeto que anda 3 px eram 64 desenhos de camada inteira).
    // Rastro longo continua com as amostras pedidas (o pedido do beta 2140);
    // conteúdo que muda sem trajeto medido (`changing`) também. O export não
    // passa por aqui: continua determinístico e idêntico.
    u32 floor = minimum;
    if (!finalQuality && !changing && std::isfinite(pathPixels)) {
        const f64 enough = std::ceil(std::max(0.0, pathPixels) / .75) + 1.0;
        floor = std::min(floor, std::max(2u, static_cast<u32>(std::min<f64>(enough, limit))));
    }
    return std::clamp(static_cast<u32>(std::min<f64>(wanted, limit)), floor, limit);
}

// Measure corner paths, not just the displacement of the center: rotations,
// scale, perspective and a round trip can all move with a stationary center.
template<class MatrixAt>
f64 shutter_projected_path(const ShutterPlan& window, f32 width, f32 height, MatrixAt matrixAt,
                           f32 pixelScale = 1.f) {
    if (window.duration <= 0.0) return 0.0;
    constexpr u32 probes = 17;
    const std::array<Vec4, 5> points{{{0, 0, 0, 1}, {width, 0, 0, 1}, {0, height, 0, 1},
                                     {width, height, 0, 1}, {width * .5f, height * .5f, 0, 1}}};
    std::array<Vec2, 5> previous{};
    std::array<f64, 5> distance{};
    const bool excludesCenter = window.begin > 0 || window.begin + window.duration < 0;
    if (excludesCenter) {
        const Mat4 center = matrixAt(0.0);
        for (usize p = 0; p < points.size(); ++p) {
            const Vec4 q = center * points[p];
            // w ≤ 0: o canto está atrás da câmera (w = −z da vista); projetar
            // espelharia o ponto e o "trajeto" explodiria.
            if (!std::isfinite(q.x) || !std::isfinite(q.y) || !std::isfinite(q.w) || q.w < 1e-5f) return ShutterPlan::kUnmeasuredPath;
            previous[p] = Vec2{q.x / q.w,q.y / q.w};
        }
    }
    for (u32 i = 0; i < probes; ++i) {
        // A nonuniform, deterministic probe grid avoids classifying an exact
        // number of revolutions between uniform probes as a stationary layer.
        const f64 unit = (i == 0 || i + 1 == probes) ? static_cast<f64>(i) / (probes - 1)
            : (static_cast<f64>(i) + .23 * std::sin(i * 2.399963229728653)) / (probes - 1);
        const Mat4 matrix = matrixAt(window.begin + window.duration * unit);
        for (usize p = 0; p < points.size(); ++p) {
            const Vec4 q = matrix * points[p];
            if (!std::isfinite(q.x) || !std::isfinite(q.y) || !std::isfinite(q.w) || q.w < 1e-5f)
                return ShutterPlan::kUnmeasuredPath;
            const Vec2 current{q.x / q.w, q.y / q.w};
            if (i || excludesCenter) {
                const f64 x = static_cast<f64>(current.x) - previous[p].x;
                const f64 y = static_cast<f64>(current.y) - previous[p].y;
                distance[p] += std::sqrt(x * x + y * y) * std::max(.001f, pixelScale);
            }
            previous[p] = current;
        }
    }
    return *std::max_element(distance.begin(), distance.end());
}

[[nodiscard]] inline f64 shutter_projected_chord(f32 width, f32 height, const Mat4& begin, const Mat4& end,
                                                f32 pixelScale) noexcept {
    f64 chord = 0.0;
    for (const Vec4 point : {Vec4{0, 0, 0, 1}, Vec4{width, 0, 0, 1}, Vec4{0, height, 0, 1},
                             Vec4{width, height, 0, 1}, Vec4{width * .5f, height * .5f, 0, 1}}) {
        const Vec4 b = begin * point, e = end * point;
        if (!(b.w > 1e-5f) || !(e.w > 1e-5f)) return -1.0;
        const f64 dx = static_cast<f64>(e.x) / e.w - static_cast<f64>(b.x) / b.w;
        const f64 dy = static_cast<f64>(e.y) / e.w - static_cast<f64>(b.y) / b.w;
        chord = std::max(chord, std::sqrt(dx * dx + dy * dy) * std::max(.001f, pixelScale));
    }
    return chord;
}

} // namespace aurea
