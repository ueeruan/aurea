// =============================================================================
//  Base comum dos lotes medidos (1.1.5 em Fx115.cpp, Ajuste em FxAdjust.cpp).
//
//  Convenções medidas que valem para todos (ver o cabeçalho de Fx115.cpp):
//  cor codificada (sRGB), luma 0,3125/0,5/0,1875, desfoque = três médias em
//  caixa seguidas com borda refletida. As contas são do Aurea.
// =============================================================================
#pragma once

#include "BuiltinEffects.hpp"
#include "AeEffects2026.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <vector>

namespace aurea::builtin::fx115 {
using namespace ae26;

constexpr f32 kRad = 0.01745329251994329577f;
constexpr u32 kTaps = 128;
constexpr u16 kAnim = kParamAnimatable;
constexpr u16 kPx = kParamAnimatable | kParamPixels;
const char* const kBorder[] = {"Nenhuma", "Repetir", "Refletir"};

enum ColorMode : u32 { kEncode = 0, kDown, kHighlights, kDog, kStrip2, kStrip3, kZebra, kZebraColor, kBand, kOrthicon,
                       kEdgeColor, kEdgeLight, kEdgeDouble };
enum KernelMode : u32 { kBlur = 0, kDerivative, kLumaRow, kLumaField, kMagnitude, kDirectional, kSplitBlur };

struct KernelUniforms {
    Vec4 dir{};
    Vec4 mode{};
    Vec4 size{};
    Vec4 tap[kTaps]{};
};
static_assert(sizeof(KernelUniforms) <= binding::kMaxUniformBytes, "núcleo cabe no bloco do Metal");

/// Três caixas ímpares cujas meias-larguras somam `n`, uma depois da outra.
/// Devolve a metade direita do núcleo (centro em 0).
inline void box3(u32 n, std::vector<f64>& out) {
    std::vector<f64> k{1.0};
    for (u32 i = 0; i < 3; ++i) {
        const u32 h = n / 3 + (i >= 3 - n % 3 ? 1u : 0u);
        if (!h) continue;
        const u32 len = 2 * h + 1;
        std::vector<f64> next(k.size() + len - 1, 0.0);
        f64 run = 0.0;
        for (u32 x = 0; x < next.size(); ++x) {
            if (x < k.size()) run += k[x];
            if (x >= len) run -= k[x - len];
            next[x] = run / len;
        }
        k.swap(next);
    }
    out.assign(k.begin() + static_cast<std::ptrdiff_t>(n), k.end());
}
/// Uma caixa só, de meia-largura fracionária (o filtro do olho de inseto).
inline std::vector<f64> half_box(f32 width) {
    const f32 w = std::clamp(fin(width, 0.0f), 0.0f, 200.0f);
    const u32 n = static_cast<u32>(w);
    const f64 f = static_cast<f64>(w) - n;
    std::vector<f64> k(n + 2, f / (2.0 * n + 3.0));
    for (u32 i = 0; i <= n; ++i) k[i] += (1.0 - f) / (2.0 * n + 1.0);
    if (f < 1e-3) k.pop_back();
    return k;
}
/// Variância (px²) do núcleo de três caixas com meia-largura fracionária.
inline f64 box3_variance(f64 width) {
    const auto at = [](u32 n) {
        f64 v = 0.0;
        for (u32 i = 0; i < 3; ++i) { const f64 h = n / 3 + (i >= 3 - n % 3 ? 1u : 0u); v += h * (h + 1.0) / 3.0; }
        return v;
    };
    const u32 n = static_cast<u32>(width);
    return at(n) + (width - n) * (at(n + 1) - at(n));
}
/// Três caixas iguais de comprimento fracionário com a variância pedida: o mesmo
/// desfoque feito numa imagem reduzida, sem arredondar a largura.
inline std::vector<f64> matched_kernel(f64 variance) {
    const auto box_variance = [](f64 side) { // side = meia-largura (h + fração da ponta)
        const f64 h = std::floor(side), f = side - h;
        return (h * (h + 1.0) * (2.0 * h + 1.0) / 3.0 + 2.0 * f * (h + 1.0) * (h + 1.0)) / (2.0 * side + 1.0);
    };
    const f64 want = std::max(variance / 3.0, 0.0);
    f64 lo = 0.0, hi = 120.0;
    for (u32 i = 0; i < 50; ++i) (box_variance(0.5 * (lo + hi)) < want ? lo : hi) = 0.5 * (lo + hi);
    const u32 h = static_cast<u32>(lo) + 1;
    std::vector<f64> box(2 * h + 1, 1.0), k{1.0};
    box.front() = box.back() = lo - std::floor(lo);
    for (u32 pass = 0; pass < 3; ++pass) {
        std::vector<f64> next(k.size() + box.size() - 1, 0.0);
        for (usize a = 0; a < k.size(); ++a)
            for (usize b = 0; b < box.size(); ++b) next[a + b] += k[a] * box[b] / (2.0 * lo + 1.0);
        k.swap(next);
    }
    return std::vector<f64>(k.begin() + static_cast<std::ptrdiff_t>(3 * h), k.end());
}
/// Meio núcleo de meia-largura fracionária: mistura dos dois inteiros vizinhos.
inline std::vector<f64> half_kernel(f32 width) {
    const f32 w = std::clamp(fin(width, 0.0f), 0.0f, 250.0f);
    const u32 n = static_cast<u32>(w);
    const f64 f = static_cast<f64>(w) - n;
    std::vector<f64> a, b;
    box3(n, a);
    if (f < 1e-3) return a;
    box3(n + 1, b);
    for (usize i = 0; i < b.size(); ++i) b[i] = b[i] * f + (i < a.size() ? a[i] * (1.0 - f) : 0.0);
    return b;
}

/// Peças montadas para um efeito: a imagem codificada e as reduções dela.
struct Levels {
    LayerImage image[4]{};
    u32 count = 1;
};

class Fx115 : public Effect {
public:
    explicit Fx115(EffectInfo i) noexcept : info_(i) {}
    const EffectInfo& info() const noexcept override { return info_; }
    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        for (const ShaderId s : {ShaderId::effects_fx115_color_frag, ShaderId::effects_fx115_kernel_frag, main_shader()})
            out.push_back(PipelineKey::fullscreen(s, work));
    }

protected:
    virtual ShaderId main_shader() const noexcept { return ShaderId::effects_fx115_color_frag; }

    static Vec4 encoded(Vec4 c) noexcept {
        return Vec4{Color::linear_to_srgb(std::clamp(fin(c.x, 0.0f), 0.0f, 1.0f)),
                    Color::linear_to_srgb(std::clamp(fin(c.y, 0.0f), 0.0f, 1.0f)),
                    Color::linear_to_srgb(std::clamp(fin(c.z, 0.0f), 0.0f, 1.0f)), 1.0f};
    }
    /// Cor padrão dada como aparece na tela (sRGB 0..255).
    static Vec4 screen(u32 r, u32 g, u32 b) noexcept {
        return Vec4{Color::srgb_to_linear(static_cast<f32>(r) / 255.0f), Color::srgb_to_linear(static_cast<f32>(g) / 255.0f),
                    Color::srgb_to_linear(static_cast<f32>(b) / 255.0f), 1.0f};
    }
    static f32 turn(f64 v) noexcept { return std::isfinite(v) ? static_cast<f32>(v - std::floor(v)) : 0.0f; }
    static f32 quality(EffectBuildContext& ctx) noexcept {
        return std::clamp(fin(ctx.resources().effect_quality(), 1.0f), 0.25f, 1.0f);
    }
    /// Meia-largura em texels. Sem subpixel a referência arredonda o px inteiro.
    static f32 texels(f32 px, const LayerImage& in, bool subpixel) noexcept {
        const f32 w = std::clamp(fin(px, 0.0f), 0.0f, 4000.0f);
        return (subpixel ? w : std::floor(w + 0.5f)) * in.texel_scale_x();
    }

    static Status color_pass(EffectBuildContext& ctx, const LayerImage& in, AeUniforms u, u32 mode, const char* name,
                             LayerImage& out, const LayerImage* a = nullptr, const LayerImage* b = nullptr) {
        u.p[0].x = static_cast<f32>(mode);
        const PassTexture extra[2] = {PassTexture{(a ? a : &in)->texture, {}, CommonSampler::LinearClamp},
                                      PassTexture{(b ? b : &in)->texture, {}, CommonSampler::LinearClamp}};
        return ae_pass(ctx, in, u, ShaderId::effects_fx115_color_frag, name, CommonSampler::LinearClamp, out, extra, 2);
    }
    /// Metade do tamanho, caixas 2x2 alinhadas ao primeiro texel.
    static Status half_size(EffectBuildContext& ctx, const LayerImage& in, const char* name, LayerImage& out) {
        out = in;
        out.width = std::max(1u, (in.width + 1) / 2);
        out.height = std::max(1u, (in.height + 1) / 2);
        out.texture = ctx.texture(name, out.width, out.height);
        AeUniforms u;
        u.uvMap = Vec4{1, 1, 0, 0};
        u.p[0] = Vec4{static_cast<f32>(kDown), static_cast<f32>(out.width), static_cast<f32>(out.height), 0};
        const PassTexture t{in.texture, {}, CommonSampler::NearestClamp};
        return ctx.fullscreen_pass(name, PassStage::Effects, out.texture, ShaderId::effects_fx115_color_frag,
                                   {t, t, t}, &u, sizeof(u)) == kInvalidIndex ? Status{Errc::PipelineCompileFailed} : OkStatus;
    }
    static Status encode(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, u32 levels, Levels& out) {
        static const char* const kNames[] = {"fx115-encode", "fx115-half", "fx115-quarter", "fx115-eighth"};
        if (Status s = color_pass(ctx, in, ae_uniforms(e, in), kEncode, kNames[0], out.image[0]); !s.ok()) return s;
        for (out.count = 1; out.count <= std::min(levels, 3u); ++out.count) {
            const LayerImage& prev = out.image[out.count - 1];
            if (prev.width < 4 || prev.height < 4) break;
            if (Status s = half_size(ctx, prev, kNames[out.count], out.image[out.count]); !s.ok()) return s;
        }
        return OkStatus;
    }

    /// Um eixo da convolução. `width` em texels da entrada.
    static Status kernel(EffectBuildContext& ctx, const LayerImage& in, bool vertical, f32 width, u32 mode, f32 gain,
                         const char* name, LayerImage& out, const LayerImage* pair = nullptr, bool border = false,
                         f32 threshold = 0.0f, Vec2 light = {}) {
        const std::vector<f64> k = half_kernel(width);
        return kernel(ctx, in, vertical, k, k, mode, gain, name, out, pair, border, threshold, light);
    }
    /// `k` desfoca e `slope` é o núcleo cuja derivada se mede.
    static Status kernel(EffectBuildContext& ctx, const LayerImage& in, bool vertical, const std::vector<f64>& k,
                         const std::vector<f64>& slope, u32 mode, f32 gain, const char* name, LayerImage& out,
                         const LayerImage* pair = nullptr, bool border = false, f32 threshold = 0.0f, Vec2 light = {}) {
        const auto get = [](const std::vector<f64>& v, std::ptrdiff_t i) { const usize a = static_cast<usize>(i < 0 ? -i : i); return a < v.size() ? v[a] : 0.0; };
        const auto at = [&](std::ptrdiff_t i) { return get(k, i); };
        KernelUniforms u;
        u32 n = 0;
        if (mode == kBlur || mode == kSplitBlur) {
            // Duas leituras por amostra bilinear: o desvio é o centro de massa do par.
            for (usize i = 1; i < k.size() && n < kTaps; i += 2) {
                const f64 a = k[i], b = at(static_cast<std::ptrdiff_t>(i) + 1), w = a + b;
                u.tap[n++] = Vec4{static_cast<f32>(static_cast<f64>(i) + (w > 0.0 ? b / w : 0.0)), static_cast<f32>(w), 0, 0};
            }
        } else {
            for (usize i = 1; i <= std::max(k.size(), slope.size()) && n < kTaps; ++i) {
                const auto s = static_cast<std::ptrdiff_t>(i);
                u.tap[n++] = Vec4{static_cast<f32>(i), static_cast<f32>(at(s)), static_cast<f32>(0.5 * (get(slope, s - 1) - get(slope, s + 1))), 0};
            }
        }
        const f32 tx = 1.0f / static_cast<f32>(in.width), ty = 1.0f / static_cast<f32>(in.height);
        u.dir = Vec4{vertical ? 0.0f : tx, vertical ? ty : 0.0f, static_cast<f32>(k[0]), static_cast<f32>(n)};
        u.mode = Vec4{static_cast<f32>(mode), gain, flag(border), threshold};
        u.size = Vec4{static_cast<f32>(in.width), static_cast<f32>(in.height), light.x, light.y};
        out = in;
        out.texture = ctx.texture(name, in.width, in.height);
        const PassTexture t{in.texture, {}, CommonSampler::LinearMirror};
        const PassTexture p{(pair ? pair : &in)->texture, {}, CommonSampler::LinearMirror};
        return ctx.fullscreen_pass(name, PassStage::Effects, out.texture, ShaderId::effects_fx115_kernel_frag,
                                   {t, p}, &u, sizeof(u)) == kInvalidIndex ? Status{Errc::PipelineCompileFailed} : OkStatus;
    }
    /// Desfoque em cor. Acima do teto do núcleo (menor no preview adaptativo) a
    /// imagem é reduzida antes; a qualidade cheia só reduz passando de 240 px.
    static Status blur(EffectBuildContext& ctx, const LayerImage& in, f32 wx, f32 wy, LayerImage& out, u32 mode = kBlur) {
        const f32 cap = quality(ctx) < 0.99f ? 48.0f : 240.0f;
        LayerImage src = in;
        for (u32 i = 0; i < 4 && std::max(wx, wy) > cap && src.width > 8 && src.height > 8; ++i) {
            LayerImage half;
            if (Status s = half_size(ctx, src, "fx115-blur-half", half); !s.ok()) return s;
            src = half; wx *= 0.5f; wy *= 0.5f;
        }
        LayerImage row;
        if (Status s = kernel(ctx, src, false, wx, mode, 0, "fx115-blur-x", row); !s.ok()) return s;
        return kernel(ctx, row, true, wy, mode, 0, "fx115-blur-y", out);
    }
    /// Desfoque com precisão dobrada de dois valores: 1 luma e alfa, 2 vermelho e verde, 3 azul e alfa.
    static Status split_blur(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, u32 what, f32 w, LayerImage& out) {
        AeUniforms u = ae_uniforms(e, in);
        u.p[1].x = static_cast<f32>(what);
        LayerImage split;
        if (Status s = color_pass(ctx, in, u, kEncode, "fx115-split", split); !s.ok()) return s;
        return blur(ctx, split, w, w, out, kSplitBlur);
    }
    /// Gradiente do luma desfocado, já multiplicado pelo ganho (por px da camada).
    /// Guardar o gradiente pronto evita perder precisão em meia-precisão. `map` =
    /// (texel da imagem cheia → uv do campo, dobrar na borda).
    static Status field(EffectBuildContext& ctx, const Levels& lv, f32 width, f32 gain, LayerImage& out, Vec4& map) {
        const f32 least = quality(ctx) < 0.99f ? 20.0f : 40.0f;
        u32 l = 0;
        f32 w = width;
        while (l + 1 < lv.count && w * 0.5f >= least) { w *= 0.5f; ++l; }
        const LayerImage& src = lv.image[l];
        const f32 unit = static_cast<f32>(1u << l);
        const f32 g = gain * lv.image[0].texel_scale_x() / unit;
        map = Vec4{1.0f / (unit * static_cast<f32>(src.width)), 1.0f / (unit * static_cast<f32>(src.height)), flag(l > 0), 0};
        LayerImage row;
        if (l > 0) {
            // Mesma variância da imagem cheia, descontando o que a redução, a
            // diferença entre texels e a leitura bilinear já desfocam.
            const f64 area = static_cast<f64>(unit) * unit;
            const f64 rest = box3_variance(width) - (area - 1.0) / 12.0 - area / 6.0;
            const std::vector<f64> k = matched_kernel(rest / area), d = matched_kernel((rest - (area - 1.0) / 3.0) / area);
            if (Status s = kernel(ctx, src, false, k, d, kLumaRow, g, "fx115-field-x", row); !s.ok()) return s;
            return kernel(ctx, row, true, k, d, kLumaField, g, "fx115-field-y", out);
        }
        w = std::min(w, static_cast<f32>(kTaps - 2));
        if (Status s = kernel(ctx, src, false, w, kLumaRow, g, "fx115-field-x", row, nullptr, l == 0); !s.ok()) return s;
        return kernel(ctx, row, true, w, kLumaField, g, "fx115-field-y", out, nullptr, l == 0);
    }
    /// Gradiente por canal: força (kMagnitude, `light` = teto e piso) ou projeção na luz (kDirectional).
    static Status edges(EffectBuildContext& ctx, const LayerImage& in, f32 px, f32 gain, f32 layerWidth, u32 mode,
                        f32 threshold, Vec2 light, LayerImage& out) {
        const f32 w = std::min(texels(px, in, true), static_cast<f32>(kTaps - 2));
        const f32 g = edge_gain(px, layerWidth) * gain * in.texel_scale_x();
        LayerImage dx, row;
        if (Status s = kernel(ctx, in, false, w, kDerivative, g, "fx115-edge-dx", dx, nullptr, true); !s.ok()) return s;
        if (Status s = kernel(ctx, in, false, w, kBlur, 0, "fx115-edge-x", row); !s.ok()) return s;
        return kernel(ctx, row, true, w, mode, g, "fx115-edge-y", out, &dx, true, threshold, light);
    }
    /// O contraste das bordas sobe com a suavização para o traço não sumir.
    static f32 edge_gain(f32 px, f32 layerWidth) noexcept { return 0.8f * (std::max(fin(px, 0.0f), 0.0f) + layerWidth / 80.0f); }
    static f32 lens_gain(f32 px, f32 layerWidth) noexcept { return 0.5f * layerWidth * edge_gain(px, layerWidth); }

    static Status warp_pass(EffectBuildContext& ctx, const LayerImage& in, const Levels& lv, const AeUniforms& u,
                            ShaderId shader, const char* name, LayerImage& out, const LayerImage* map = nullptr) {
        const bool tiled = (u.p[11].x > 0.5f && u.p[11].x < 1.5f) || (u.p[11].y > 0.5f && u.p[11].y < 1.5f);
        const CommonSampler s = tiled ? CommonSampler::LinearRepeat : CommonSampler::LinearClamp;
        PassTexture t[5];
        for (u32 i = 0; i < 4; ++i) t[i] = PassTexture{lv.image[std::min(i, lv.count - 1)].texture, {}, s};
        t[4] = PassTexture{(map ? map : &lv.image[0])->texture, {}, CommonSampler::LinearClamp};
        out = in;
        out.texture = ctx.texture(name, in.width, in.height);
        return ctx.fullscreen_pass(name, PassStage::Effects, out.texture, shader, t, 5, &u, sizeof(u)) == kInvalidIndex
            ? Status{Errc::PipelineCompileFailed} : OkStatus;
    }
    /// Borda X/Y e filtro em p[11]; só cria as reduções quando o filtro as lê.
    static Status prepare_warp(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, u32 wrapX, u32 wrapY,
                               bool filter, AeUniforms& u, Levels& lv, u32 minLevels = 0) {
        if (Status s = encode(ctx, e, in, filter ? 3u : minLevels, lv); !s.ok()) return s;
        u = ae_uniforms(e, in);
        u.p[11] = Vec4{static_cast<f32>(std::min(wrapX, 2u)), static_cast<f32>(std::min(wrapY, 2u)), flag(filter),
                       static_cast<f32>(lv.count - 1)};
        return OkStatus;
    }
    static void add_border(ParameterRegistry& p, u32 def = 2) {
        p.add_enum("wrap_x", "Borda X", kBorder, 3, def);
        p.add_enum("wrap_y", "Borda Y", kBorder, 3, def);
    }

private:
    EffectInfo info_;
};

/// Deformações leem qualquer ponto da imagem.
class Fx115Warp : public Fx115 {
public:
    using Fx115::Fx115;
    bool needs_full_input() const noexcept override { return true; }
protected:
    ShaderId main_shader() const noexcept override { return ShaderId::effects_fx115_warp_frag; }
};

} // namespace aurea::builtin::fx115
