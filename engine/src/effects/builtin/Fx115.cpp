// =============================================================================
//  Lote 1.1.5: vinte efeitos de estilo (DogVision ... DistortBlur).
//
//  Especificação por COMPORTAMENTO: parâmetros públicos e saída medida em
//  imagens de teste, um parâmetro por vez. Nenhum código, shader, textura ou
//  predefinição de terceiros faz parte do produto: as contas são do Aurea
//  (shaders/effects/fx115_*). As medidas ficam em tests/Fx115Gpu.inl.
//
//  Convenções medidas que valem para o lote inteiro:
//   - cor codificada (sRGB), luma 0,3125/0,5/0,1875;
//   - ângulo positivo = sentido horário na tela;
//   - frequência e amplitude relativas a MEIA largura da camada;
//   - desfoque = três médias em caixa seguidas, borda refletida.
// =============================================================================
#include "BuiltinEffects.hpp"
#include "AeEffects2026.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <vector>

namespace aurea::builtin {
namespace {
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
void box3(u32 n, std::vector<f64>& out) {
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
std::vector<f64> half_box(f32 width) {
    const f32 w = std::clamp(fin(width, 0.0f), 0.0f, 200.0f);
    const u32 n = static_cast<u32>(w);
    const f64 f = static_cast<f64>(w) - n;
    std::vector<f64> k(n + 2, f / (2.0 * n + 3.0));
    for (u32 i = 0; i <= n; ++i) k[i] += (1.0 - f) / (2.0 * n + 1.0);
    if (f < 1e-3) k.pop_back();
    return k;
}
/// Variância (px²) do núcleo de três caixas com meia-largura fracionária.
f64 box3_variance(f64 width) {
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
std::vector<f64> matched_kernel(f64 variance) {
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
std::vector<f64> half_kernel(f32 width) {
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

// --- Cor -----------------------------------------------------------------------
const char* const kDogPairs[] = {"Vermelho + verde", "Verde + azul", "Vermelho + azul"};

class DogVision final : public Fx115 {
public:
    enum : u32 { kChannels = 0, kRotate, kBlur1, kBlur2, kMix, kBright, kOffset, kSat, kWr, kWg, kWb };
    DogVision() : Fx115({"aurea.color.dog_vision", "DogVision", "Cor", EffectClass::Neighborhood}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_enum("channels", "Canais unidos", kDogPairs, 3, 0);
        p.add_float("rotate_channels", "Girar canais", 0.0f, -1.0f, 1.0f, kAnim);
        p.typed_range(-100.0f, 100.0f);
        p.add_float("blur_channel1", "Desfoque do canal 1", 0.0f, 0.0f, 100.0f, kPx, "px");
        p.typed_range(0.0f, 1000.0f);
        p.add_float("blur_channel2", "Desfoque do canal 2", 0.0f, 0.0f, 100.0f, kPx, "px");
        p.typed_range(0.0f, 1000.0f);
        p.add_float("mix_original", "Misturar original", 0.0f, 0.0f, 1.0f, kAnim);
        p.add_float("brightness", "Brilho", 1.0f, 0.0f, 3.0f, kAnim);
        p.typed_range(0.0f, 20.0f);
        p.add_float("offset_darks", "Clarear escuros", 0.0f, -1.0f, 1.0f, kAnim);
        p.typed_range(-8.0f, 2.0f);
        p.add_float("saturation", "Saturação", 1.0f, 0.0f, 3.0f, kAnim);
        p.typed_range(-2.0f, 8.0f);
        p.add_float("weight_red", "Peso do vermelho", 1.0f, 0.0f, 2.0f, kAnim);
        p.typed_range(-10.0f, 10.0f);
        p.add_float("weight_green", "Peso do verde", 1.0f, 0.0f, 2.0f, kAnim);
        p.typed_range(-10.0f, 10.0f);
        p.add_float("weight_blue", "Peso do azul", 1.0f, 0.0f, 2.0f, kAnim);
        p.typed_range(-10.0f, 10.0f);
    }
    f32 input_margin(const EffectEval& e) const noexcept override {
        return std::clamp(std::max(fin(e.f(kBlur1), 0.0f), fin(e.f(kBlur2), 0.0f)) + 2.0f, 0.0f, 1002.0f);
    }
    /// Quanto cada canal de cor pertence aos dois grupos. O giro passa um canal
    /// por vez de um grupo para o outro; meia volta troca os grupos.
    static void groups(u32 channels, f32 rotate, Vec4& a, Vec4& b) noexcept {
        f32 t = turn(rotate) * 6.0f + 2.0f * static_cast<f32>(std::min(channels, 2u));
        t = std::fmod(t, 6.0f);
        const bool swap = t >= 3.0f;
        if (swap) t -= 3.0f;
        const u32 i = std::min(static_cast<u32>(t), 2u);
        const f32 f = t - static_cast<f32>(i);
        if (i == 0) { a = Vec4{1.0f - f, 1, 0, 1}; b = Vec4{f, 0, 1, 1}; }
        else if (i == 1) { a = Vec4{0, 1, f, 1}; b = Vec4{1, 0, 1.0f - f, 1}; }
        else { a = Vec4{0, 1.0f - f, 1, 1}; b = Vec4{1, f, 0, 1}; }
        if (swap) std::swap(a, b);
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        groups(e.e(kChannels), fin(e.f(kRotate), 0.0f), u.c[0], u.c[1]);
        u.c[2] = Vec4{fin(e.f(kWr), 1.0f), fin(e.f(kWg), 1.0f), fin(e.f(kWb), 1.0f), 1};
        u.p[1] = Vec4{fin(e.f(kMix), 0.0f), fin(e.f(kBright), 1.0f), fin(e.f(kSat), 1.0f), fin(e.f(kOffset), 0.0f)};
        LayerImage soft[2];
        const f32 w[2] = {texels(e.f(kBlur1), in, true), texels(e.f(kBlur2), in, true)};
        if (w[0] > 0.0f || w[1] > 0.0f) {
            Levels lv;
            if (Status s = encode(ctx, e, in, 0, lv); !s.ok()) return s;
            for (u32 i = 0; i < 2; ++i)
                if (w[i] > 0.0f) if (Status s = blur(ctx, lv.image[0], w[i], w[i], soft[i]); !s.ok()) return s;
        }
        u.p[2] = Vec4{flag(w[0] > 0.0f), flag(w[1] > 0.0f), 0, 0};
        return color_pass(ctx, in, u, kDog, "dog-vision", out, w[0] > 0.0f ? &soft[0] : nullptr, w[1] > 0.0f ? &soft[1] : nullptr);
    }
};

class VintageColor2Strip final : public Fx115 {
public:
    enum : u32 { kAmount = 0, kRedFilter, kBlueGreenFilter, kRedDye, kCyanDye, kBright, kSat, kOffset };
    VintageColor2Strip() : Fx115({"aurea.color.vintage_2strip", "VintageColor2Strip", "Cor", EffectClass::Neighborhood}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_float("amount", "Intensidade", 1.0f, 0.0f, 2.0f, kAnim);
        p.typed_range(0.0f, 10.0f);
        p.add_color("red_filter", "Filtro vermelho", screen(255, 0, 0));
        p.add_color("bluegreen_filter", "Filtro azul-verde", screen(0, 255, 127));
        p.add_color("red_dye", "Corante vermelho", screen(255, 0, 0));
        p.add_color("cyan_dye", "Corante ciano", screen(5, 255, 232));
        p.add_float("brightness", "Brilho", 1.0f, 0.0f, 3.0f, kAnim);
        p.typed_range(0.0f, 20.0f);
        p.add_float("saturation", "Saturação", 1.0f, 0.0f, 3.0f, kAnim);
        p.typed_range(-2.0f, 10.0f);
        p.add_float("offset_darks", "Clarear escuros", 0.0f, -1.0f, 1.0f, kAnim);
        p.typed_range(-8.0f, 2.0f);
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        const auto unit = [](Vec4 c) { const f32 s = c.x + c.y + c.z; return s > 1e-5f ? Vec4{c.x / s, c.y / s, c.z / s, 1} : Vec4{0, 0, 0, 1}; };
        u.c[0] = unit(encoded(e.color(kRedFilter)));
        u.c[1] = unit(encoded(e.color(kBlueGreenFilter)));
        u.c[2] = encoded(e.color(kRedDye));
        u.p[2] = encoded(e.color(kCyanDye));
        u.p[1] = Vec4{fin(e.f(kAmount), 1.0f), fin(e.f(kBright), 1.0f), fin(e.f(kSat), 1.0f), fin(e.f(kOffset), 0.0f)};
        return color_pass(ctx, in, u, kStrip2, "vintage-2strip", out);
    }
};

class VintageColor3Strip final : public Fx115 {
public:
    enum : u32 { kAmount = 0, kKeyDensity, kBright, kTint, kSat, kOffset };
    VintageColor3Strip() : Fx115({"aurea.color.vintage_3strip", "VintageColor3Strip", "Cor", EffectClass::Neighborhood}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_float("amount", "Intensidade", 1.0f, 0.0f, 2.0f, kAnim);
        p.typed_range(0.0f, 10.0f);
        p.add_float("key_density", "Densidade do preto", 0.1f, 0.0f, 1.0f, kAnim);
        p.typed_range(0.0f, 10.0f);
        p.add_float("brightness", "Brilho", 1.0f, 0.0f, 3.0f, kAnim);
        p.typed_range(0.0f, 20.0f);
        p.add_color("tint", "Tingimento", Vec4{1, 1, 1, 1});
        p.add_float("saturation", "Saturação", 1.0f, 0.0f, 3.0f, kAnim);
        p.typed_range(-2.0f, 10.0f);
        p.add_float("offset_darks", "Clarear escuros", 0.0f, -1.0f, 1.0f, kAnim);
        p.typed_range(-8.0f, 2.0f);
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        u.c[0] = encoded(e.color(kTint));
        u.p[1] = Vec4{fin(e.f(kAmount), 1.0f), fin(e.f(kBright), 1.0f), fin(e.f(kSat), 1.0f), fin(e.f(kOffset), 0.0f)};
        u.p[2].x = std::max(fin(e.f(kKeyDensity), 0.1f), 0.0f);
        return color_pass(ctx, in, u, kStrip3, "vintage-3strip", out);
    }
};

class Zebrafy final : public Fx115 {
public:
    enum : u32 { kSourceBlur = 0, kFreq, kPhase, kSpeed, kBright, kColor, kOffset, kScale, kScaleAmp, kMix };
    Zebrafy() : Fx115({"aurea.color.zebrafy", "Zebrafy", "Cor", EffectClass::Neighborhood}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_float("source_blur", "Desfoque da fonte", 21.12f, 0.0f, 100.0f, kPx, "px");
        p.typed_range(0.0f, 1000.0f);
        p.add_float("frequency", "Frequência", 4.0f, 0.1f, 20.0f, kAnim);
        p.typed_range(0.01f, 200.0f);
        p.add_float("phase", "Fase inicial", 0.0f, -1.0f, 1.0f, kAnim);
        p.typed_range(-1000.0f, 1000.0f);
        p.add_float("phase_speed", "Velocidade da fase", 0.0f, -2.0f, 2.0f, kAnim);
        p.typed_range(-100.0f, 100.0f);
        p.add_float("brightness", "Brilho", 1.0f, 0.0f, 3.0f, kAnim);
        p.typed_range(0.0f, 20.0f);
        p.add_color("color", "Cor", Vec4{1, 1, 1, 1});
        p.add_float("offset", "Deslocar brilho", 0.0f, -1.0f, 1.0f, kAnim);
        p.typed_range(-8.0f, 2.0f);
        p.add_float("scale_by_source", "Seguir brilho da fonte", 0.0f, 0.0f, 1.0f, kAnim);
        p.add_float("scale_amp", "Ganho da fonte", 1.0f, 0.0f, 4.0f, kAnim);
        p.typed_range(0.0f, 100.0f);
        p.add_float("mix_source", "Misturar original", 0.0f, 0.0f, 1.0f, kAnim);
    }
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        v[kSourceBlur] = ParamValue::scalar(5.0f);
        return true;
    }
    f32 input_margin(const EffectEval& e) const noexcept override { return std::clamp(fin(e.f(kSourceBlur), 0.0f) + 2.0f, 0.0f, 1002.0f); }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        const f32 gain = std::max(fin(e.f(kBright), 1.0f), 0.0f), f = std::clamp(fin(e.f(kFreq), 4.0f), 0.01f, 200.0f);
        const Vec4 c = encoded(e.color(kColor));
        u.c[0] = Vec4{c.x * gain, c.y * gain, c.z * gain, 1};
        const f64 cycles = (fin(e.f(kPhase), 0.0f) + fin(e.f(kSpeed), 0.0f) * seconds(e)) * f;
        const f32 ph = turn(cycles) / f;
        u.p[1] = Vec4{fin(e.f(kMix), 0.0f), 1, 1, fin(e.f(kOffset), 0.0f)};
        u.p[3] = Vec4{f, f, f, 0};
        u.p[4] = Vec4{ph, ph, ph, 0};
        LayerImage soft;
        const f32 w = texels(e.f(kSourceBlur), in, true);
        if (w > 0.0f) {
            if (Status s = split_blur(ctx, e, in, 1, w, soft); !s.ok()) return s;
        }
        u.p[2] = Vec4{flag(w > 0.0f), fin(e.f(kScale), 0.0f), fin(e.f(kScaleAmp), 1.0f), 0};
        return color_pass(ctx, in, u, kZebra, "zebrafy", out, w > 0.0f ? &soft : nullptr);
    }
};

class ZebrafyColor final : public Fx115 {
public:
    enum : u32 { kSourceBlur = 0, kFreq, kFreqR, kFreqG, kFreqB, kPhase, kPhaseR, kPhaseG, kPhaseB, kSpeed, kBright, kColor,
                 kOffset, kSat, kScale, kScaleAmp, kMix };
    ZebrafyColor() : Fx115({"aurea.color.zebrafy_color", "ZebrafyColor", "Cor", EffectClass::Neighborhood}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_float("source_blur", "Desfoque da fonte", 21.12f, 0.0f, 100.0f, kPx, "px");
        p.typed_range(0.0f, 1000.0f);
        p.add_float("frequency", "Frequência", 3.0f, 0.1f, 20.0f, kAnim);
        p.typed_range(0.01f, 200.0f);
        static const char* const ids[] = {"freq_red", "freq_green", "freq_blue", "phase_red", "phase_green", "phase_blue"};
        static const char* const names[] = {"Frequência do vermelho", "Frequência do verde", "Frequência do azul",
                                            "Fase do vermelho", "Fase do verde", "Fase do azul"};
        for (u32 i = 0; i < 3; ++i) {
            p.add_float(ids[i], names[i], 1.0f + 0.1f * static_cast<f32>(i), 0.0f, 4.0f, kAnim);
            p.typed_range(0.0f, 100.0f);
        }
        p.add_float("phase", "Fase inicial", 0.0f, -1.0f, 1.0f, kAnim);
        p.typed_range(-1000.0f, 1000.0f);
        for (u32 i = 3; i < 6; ++i) {
            p.add_float(ids[i], names[i], 0.0f, -1.0f, 1.0f, kAnim);
            p.typed_range(-1000.0f, 1000.0f);
        }
        p.add_float("phase_speed", "Velocidade da fase", 0.0f, -2.0f, 2.0f, kAnim);
        p.typed_range(-100.0f, 100.0f);
        p.add_float("brightness", "Brilho", 1.0f, 0.0f, 3.0f, kAnim);
        p.typed_range(0.0f, 20.0f);
        p.add_color("color", "Cor", Vec4{1, 1, 1, 1});
        p.add_float("offset", "Deslocar brilho", 0.0f, -1.0f, 1.0f, kAnim);
        p.typed_range(-8.0f, 2.0f);
        p.add_float("saturation", "Saturação", 1.0f, 0.0f, 3.0f, kAnim);
        p.typed_range(0.0f, 10.0f);
        p.add_float("scale_by_source", "Seguir brilho da fonte", 0.0f, 0.0f, 1.0f, kAnim);
        p.add_float("scale_amp", "Ganho da fonte", 1.0f, 0.0f, 4.0f, kAnim);
        p.typed_range(0.0f, 100.0f);
        p.add_float("mix_source", "Misturar original", 0.0f, 0.0f, 1.0f, kAnim);
    }
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        v[kSourceBlur] = ParamValue::scalar(5.0f);
        return true;
    }
    f32 input_margin(const EffectEval& e) const noexcept override { return std::clamp(fin(e.f(kSourceBlur), 0.0f) + 2.0f, 0.0f, 1002.0f); }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        const f32 gain = std::max(fin(e.f(kBright), 1.0f), 0.0f), f = std::clamp(fin(e.f(kFreq), 3.0f), 0.01f, 200.0f);
        const Vec4 c = encoded(e.color(kColor));
        u.c[0] = Vec4{c.x * gain, c.y * gain, c.z * gain, 1};
        const f64 base = fin(e.f(kPhase), 0.0f) + fin(e.f(kSpeed), 0.0f) * seconds(e);
        f32 fr[3], ph[3];
        for (u32 i = 0; i < 3; ++i) {
            fr[i] = f * std::max(fin(e.f(kFreqR + i), 1.0f), 0.0f);
            ph[i] = fr[i] > 0.0f ? turn((base + fin(e.f(kPhaseR + i), 0.0f)) * fr[i]) / fr[i] : 0.0f;
        }
        u.p[1] = Vec4{fin(e.f(kMix), 0.0f), 1, fin(e.f(kSat), 1.0f), fin(e.f(kOffset), 0.0f)};
        u.p[3] = Vec4{fr[0], fr[1], fr[2], 0};
        u.p[4] = Vec4{ph[0], ph[1], ph[2], 0};
        LayerImage soft, rest;
        const f32 w = texels(e.f(kSourceBlur), in, true);
        if (w > 0.0f) {
            if (Status s = split_blur(ctx, e, in, 2, w, soft); !s.ok()) return s;
            if (Status s = split_blur(ctx, e, in, 3, w, rest); !s.ok()) return s;
        }
        u.p[2] = Vec4{flag(w > 0.0f), fin(e.f(kScale), 0.0f), fin(e.f(kScaleAmp), 1.0f), 0};
        return color_pass(ctx, in, u, kZebraColor, "zebrafy-color", out, w > 0.0f ? &soft : nullptr, w > 0.0f ? &rest : nullptr);
    }
};

// --- Estilizar e Luz -------------------------------------------------------------
class BandPass final : public Fx115 {
public:
    enum : u32 { kBlur1 = 0, kBlur2, kRelX, kRelY, kBright, kSat, kOffset };
    BandPass() : Fx115({"aurea.stylize.band_pass", "BandPass", "Estilizar", EffectClass::Neighborhood}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_float("blur_amount1", "Desfoque 1", 26.88f, 0.0f, 150.0f, kPx, "px");
        p.typed_range(0.0f, 1000.0f);
        p.add_float("blur_amount2", "Desfoque 2", 53.76f, 0.0f, 150.0f, kPx, "px");
        p.typed_range(0.0f, 1000.0f);
        p.add_float("blur_rel_x", "Desfoque em X", 1.0f, 0.0f, 2.0f, kAnim);
        p.typed_range(0.0f, 10.0f);
        p.add_float("blur_rel_y", "Desfoque em Y", 1.0f, 0.0f, 2.0f, kAnim);
        p.typed_range(0.0f, 10.0f);
        p.add_float("brightness", "Brilho", 3.0f, -10.0f, 10.0f, kAnim);
        p.typed_range(-100.0f, 100.0f);
        p.add_float("saturation", "Saturação", 1.0f, 0.0f, 3.0f, kAnim);
        p.typed_range(-10.0f, 10.0f);
        p.add_float("offset_darks", "Clarear escuros", 0.5f, -1.0f, 1.0f, kAnim);
        p.typed_range(-8.0f, 2.0f);
    }
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        v[kBlur1] = ParamValue::scalar(2.0f);
        v[kBlur2] = ParamValue::scalar(16.0f);
        return true;
    }
    f32 input_margin(const EffectEval& e) const noexcept override {
        const f32 rel = std::max({fin(e.f(kRelX), 1.0f), fin(e.f(kRelY), 1.0f), 0.0f});
        return std::clamp(std::max(fin(e.f(kBlur1), 0.0f), fin(e.f(kBlur2), 0.0f)) * rel + 2.0f, 0.0f, 2000.0f);
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        const f32 b = fin(e.f(kBright), 3.0f), off = fin(e.f(kOffset), 0.5f);
        const f32 gain = (b < 0.0f ? -2.0f : 2.0f) * std::max(std::abs(b) - off, 0.0f);
        Levels lv;
        if (Status s = encode(ctx, e, in, 0, lv); !s.ok()) return s;
        LayerImage soft[2];
        bool on[2];
        for (u32 i = 0; i < 2; ++i) {
            const f32 w = std::max(fin(e.f(kBlur1 + i), 0.0f), 0.0f);
            const f32 wx = texels(w * std::max(fin(e.f(kRelX), 1.0f), 0.0f), in, false);
            const f32 wy = texels(w * std::max(fin(e.f(kRelY), 1.0f), 0.0f), in, false);
            on[i] = wx > 0.0f || wy > 0.0f;
            if (on[i]) if (Status s = blur(ctx, lv.image[0], wx, wy, soft[i]); !s.ok()) return s;
        }
        u.p[1] = Vec4{0, gain, fin(e.f(kSat), 1.0f), off};
        u.p[2] = Vec4{flag(on[0]), flag(on[1]), 0, 0};
        return color_pass(ctx, in, u, kBand, "band-pass", out, on[0] ? &soft[0] : nullptr, on[1] ? &soft[1] : nullptr);
    }
};

class GlowOrthicon final : public Fx115 {
public:
    enum : u32 { kDarkness = 0, kColor, kThreshold, kThresholdColor, kWidth, kProtectWidth, kProtectAmount, kWidthX, kWidthY, kSubpixel };
    GlowOrthicon() : Fx115({"aurea.light.glow_orthicon", "GlowOrthicon", "Luz", EffectClass::Neighborhood}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_float("darkness", "Escuridão", 1.0f, 0.0f, 4.0f, kAnim);
        p.typed_range(0.0f, 50.0f);
        p.add_color("color", "Cor do halo", Vec4{0, 0, 0, 1});
        p.add_float("threshold", "Limiar", 0.7f, 0.0f, 1.0f, kAnim);
        p.add_color("threshold_color", "Limiar por cor", Vec4{0, 0, 0, 1});
        p.add_float("width", "Largura do halo", 53.76f, 0.0f, 200.0f, kPx, "px");
        p.typed_range(0.0f, 1000.0f);
        p.add_float("protect_width", "Largura da proteção", 0.1f, 0.0f, 1.0f, kAnim);
        p.typed_range(0.0f, 8.0f);
        p.add_float("protect_amount", "Proteger luzes", 1.0f, 0.0f, 2.0f, kAnim);
        p.typed_range(0.0f, 20.0f);
        p.add_float("width_x", "Largura em X", 1.0f, 0.0f, 2.0f, kAnim);
        p.typed_range(0.0f, 10.0f);
        p.add_float("width_y", "Largura em Y", 1.0f, 0.0f, 2.0f, kAnim);
        p.typed_range(0.0f, 10.0f);
        p.add_bool("subpixel", "Subpixel", true);
    }
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        v[kThreshold] = ParamValue::scalar(0.55f);
        v[kDarkness] = ParamValue::scalar(2.0f);
        v[kWidth] = ParamValue::scalar(30.0f);
        return true;
    }
    bool is_identity(const EffectEval& e) const noexcept override { return !(fin(e.f(kDarkness), 1.0f) > 0.0f); }
    f32 input_margin(const EffectEval& e) const noexcept override {
        const f32 rel = std::max({fin(e.f(kWidthX), 1.0f), fin(e.f(kWidthY), 1.0f), 0.0f});
        return std::clamp(fin(e.f(kWidth), 0.0f) * rel + 2.0f, 0.0f, 2000.0f);
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        const bool sub = e.b(kSubpixel);
        const f32 rx = std::max(fin(e.f(kWidthX), 1.0f), 0.0f), ry = std::max(fin(e.f(kWidthY), 1.0f), 0.0f);
        const f32 w = std::max(fin(e.f(kWidth), 0.0f), 0.0f);
        const f32 pw = std::max(fin(e.f(kProtectWidth), 0.1f), 0.0f) * u.layer.x / 8.0f;
        const Vec4 add = encoded(e.color(kThresholdColor)), tint = encoded(e.color(kColor));
        const f32 th = std::max(fin(e.f(kThreshold), 0.7f), 0.0f);
        Levels lv;
        if (Status s = encode(ctx, e, in, 0, lv); !s.ok()) return s;
        AeUniforms h = ae_uniforms(e, lv.image[0]);
        h.c[0] = Vec4{th + add.x, th + add.y, th + add.z, 1};
        LayerImage light, dark, guard;
        if (Status s = color_pass(ctx, lv.image[0], h, kHighlights, "orthicon-light", light); !s.ok()) return s;
        if (Status s = blur(ctx, light, texels(w * rx, in, sub), texels(w * ry, in, sub), dark); !s.ok()) return s;
        if (Status s = blur(ctx, light, texels(pw * rx, in, sub), texels(pw * ry, in, sub), guard); !s.ok()) return s;
        u.p[1] = Vec4{std::max(fin(e.f(kDarkness), 1.0f), 0.0f), std::max(fin(e.f(kProtectAmount), 1.0f), 0.0f), 0, 0};
        u.c[1] = Vec4{1.0f - tint.x, 1.0f - tint.y, 1.0f - tint.z, 1};
        return color_pass(ctx, in, u, kOrthicon, "glow-orthicon", out, &dark, &guard);
    }
};

class EdgeColorize final : public Fx115 {
public:
    enum : u32 { kSmooth = 0, kBright, kRotate, kBackground, kTop, kRight, kBottom, kLeft };
    EdgeColorize() : Fx115({"aurea.stylize.edge_colorize", "EdgeColorize", "Estilizar", EffectClass::Neighborhood}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_float("edge_smooth", "Suavizar bordas", 5.376f, 0.0f, 50.0f, kPx, "px");
        p.typed_range(0.0f, 500.0f);
        p.add_float("brightness", "Brilho", 1.0f, 0.0f, 10.0f, kAnim);
        p.typed_range(0.0f, 100.0f);
        p.add_angle("rotate_colors", "Girar cores", 0.0f);
        p.add_color("background", "Cor do fundo", Vec4{0, 0, 0, 1});
        p.add_color("top", "Cor de cima", screen(255, 217, 127));
        p.add_color("right", "Cor da direita", screen(0, 25, 127));
        p.add_color("bottom", "Cor de baixo", screen(76, 76, 76));
        p.add_color("left", "Cor da esquerda", screen(127, 0, 0));
    }
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        v[kSmooth] = ParamValue::scalar(2.0f);
        v[kBright] = ParamValue::scalar(6.0f);
        return true;
    }
    f32 input_margin(const EffectEval& e) const noexcept override { return std::clamp(fin(e.f(kSmooth), 0.0f) + 3.0f, 0.0f, 503.0f); }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        Levels lv;
        if (Status s = encode(ctx, e, in, 0, lv); !s.ok()) return s;
        LayerImage grad;
        Vec4 map;
        const f32 px = std::max(fin(e.f(kSmooth), 0.0f), 0.0f);
        if (Status s = field(ctx, lv, texels(px, in, true), edge_gain(px, u.layer.x), grad, map); !s.ok()) return s;
        const f32 a = fin(e.f(kRotate), 0.0f) * kRad;
        u.p[1] = Vec4{std::cos(a), std::sin(a), std::max(fin(e.f(kBright), 1.0f), 0.0f), 0};
        u.c[0] = encoded(e.color(kBackground));
        u.c[1] = encoded(e.color(kTop));
        u.c[2] = encoded(e.color(kRight));
        u.p[2] = encoded(e.color(kBottom));
        u.p[3] = encoded(e.color(kLeft));
        return color_pass(ctx, in, u, kEdgeColor, "edge-colorize", out, &grad);
    }
};

class EdgesInDirection final : public Fx115 {
public:
    enum : u32 { kSmooth = 0, kBright, kSat, kOffsetColor, kDirection, kBoth };
    EdgesInDirection() : Fx115({"aurea.stylize.edges_in_direction", "EdgesInDirection", "Estilizar", EffectClass::Neighborhood}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_float("edge_smooth", "Suavizar bordas", 5.376f, 0.0f, 50.0f, kPx, "px");
        p.typed_range(0.0f, 500.0f);
        p.add_float("brightness", "Brilho", 1.0f, 0.0f, 10.0f, kAnim);
        p.typed_range(0.0f, 100.0f);
        p.add_float("saturation", "Saturação", 1.0f, 0.0f, 3.0f, kAnim);
        p.typed_range(-2.0f, 10.0f);
        p.add_color("offset_color", "Cor somada", Vec4{0, 0, 0, 1});
        p.add_point2("direction", "Direção da luz", Vec2{0.694444f, 0.259259f}, 0.0f, 1.0f, kAnim | kParamRelative);
        p.typed_range(-10.0f, 11.0f);
        p.add_bool("bidirectional", "Dois lados", false);
    }
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        v[kSmooth] = ParamValue::scalar(2.0f);
        v[kBright] = ParamValue::scalar(5.0f);
        return true;
    }
    f32 input_margin(const EffectEval& e) const noexcept override { return std::clamp(fin(e.f(kSmooth), 0.0f) + 3.0f, 0.0f, 503.0f); }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        Levels lv;
        if (Status s = encode(ctx, e, in, 0, lv); !s.ok()) return s;
        Vec2 d = layer_point(e, in, kDirection);
        d = Vec2{d.x - 0.5f * u.layer.x, d.y - 0.5f * u.layer.y};
        const f32 len = std::sqrt(d.x * d.x + d.y * d.y);
        d = len > 1e-4f ? Vec2{d.x / len, d.y / len} : Vec2{0, 0};
        LayerImage grad;
        if (Status s = edges(ctx, lv.image[0], e.f(kSmooth), std::max(fin(e.f(kBright), 1.0f), 0.0f), u.layer.x, kDirectional, 0, d, grad); !s.ok()) return s;
        u.p[1] = Vec4{flag(e.b(kBoth)), 0, fin(e.f(kSat), 1.0f), 0};
        u.c[0] = encoded(e.color(kOffsetColor));
        return color_pass(ctx, in, u, kEdgeLight, "edges-in-direction", out, &grad);
    }
};

const char* const kEdgeShow[] = {"Primeiras bordas", "Bordas duplas"};

class EdgeDetectDouble final : public Fx115 {
public:
    enum : u32 { kSmooth1 = 0, kSmooth2, kBright1, kBright2, kSat, kThreshold1, kThreshold2, kShow };
    EdgeDetectDouble() : Fx115({"aurea.stylize.edge_detect_double", "EdgeDetectDouble", "Estilizar", EffectClass::Neighborhood}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_float("edge_smooth1", "Suavizar bordas 1", 21.12f, 0.0f, 50.0f, kPx, "px");
        p.typed_range(0.0f, 500.0f);
        p.add_float("edge_smooth2", "Suavizar bordas 2", 0.0f, 0.0f, 50.0f, kPx, "px");
        p.typed_range(0.0f, 500.0f);
        p.add_float("brightness1", "Brilho 1", 1.0f, 0.0f, 10.0f, kAnim);
        p.typed_range(0.0f, 100.0f);
        p.add_float("brightness2", "Brilho 2", 1.5f, 0.0f, 10.0f, kAnim);
        p.typed_range(0.0f, 100.0f);
        p.add_float("saturation", "Saturação", 1.0f, 0.0f, 3.0f, kAnim);
        p.typed_range(0.0f, 10.0f);
        p.add_float("threshold1", "Limiar 1", 0.0f, 0.0f, 1.0f, kAnim);
        p.add_float("threshold2", "Limiar 2", 0.0f, 0.0f, 1.0f, kAnim);
        p.add_enum("show", "Mostrar", kEdgeShow, 2, 1);
    }
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        v[kSmooth1] = ParamValue::scalar(3.0f);
        v[kBright1] = ParamValue::scalar(2.0f);
        v[kBright2] = ParamValue::scalar(3.0f);
        return true;
    }
    f32 input_margin(const EffectEval& e) const noexcept override {
        return std::clamp(fin(e.f(kSmooth1), 0.0f) + fin(e.f(kSmooth2), 0.0f) + 6.0f, 0.0f, 1006.0f);
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        Levels lv;
        if (Status s = encode(ctx, e, in, 0, lv); !s.ok()) return s;
        LayerImage first, second;
        if (Status s = edges(ctx, lv.image[0], e.f(kSmooth1), std::max(fin(e.f(kBright1), 1.0f), 0.0f), u.layer.x, kMagnitude,
                             std::max(fin(e.f(kThreshold1), 0.0f), 0.0f), Vec2{1.0f, 0.0f}, first); !s.ok()) return s;
        const bool twice = e.e(kShow) != 0;
        if (twice) if (Status s = edges(ctx, first, e.f(kSmooth2), std::max(fin(e.f(kBright2), 1.5f), 0.0f), u.layer.x, kMagnitude,
                                        std::max(fin(e.f(kThreshold2), 0.0f), 0.0f), Vec2{64.0f, -64.0f}, second); !s.ok()) return s;
        u.p[1] = Vec4{0, 0, twice ? fin(e.f(kSat), 1.0f) : 1.0f, 0};
        return color_pass(ctx, in, u, kEdgeDouble, "edge-detect-double", out, twice ? &second : &first);
    }
};

// --- Distorcer -------------------------------------------------------------------
const char* const kOverlap[] = {"Média dos círculos", "Tela", "Mais claro", "Mais escuro", "Multiplicar"};

/// Olho de inseto: as três grades dividem os controles.
class FlysEye : public Fx115Warp {
public:
    using Fx115Warp::Fx115Warp;
protected:
    ShaderId main_shader() const noexcept override { return ShaderId::effects_fx115_eyes_frag; }
    static void grid(ParameterRegistry& p) {
        p.add_float("tile_frequency", "Células na largura", 12.0f, 1.0f, 60.0f, kAnim);
        p.typed_range(0.1f, 1000.0f);
        p.add_float("tile_rel_height", "Altura relativa", 1.0f, 0.1f, 4.0f, kAnim);
        p.typed_range(0.01f, 100.0f);
        p.add_point2("tile_shift", "Posição da grade", Vec2{0.5f, 0.5f}, 0.0f, 1.0f, kAnim | kParamRelative);
        p.typed_range(-10.0f, 11.0f);
    }
    static void inside(ParameterRegistry& p) {
        p.add_float("inside_zdist", "Distância de dentro", 2.0f, 0.0f, 8.0f, kAnim);
        p.typed_range(0.0f, 100.0f);
        p.add_angle("inside_rotate", "Girar por dentro", 0.0f);
        p.add_float("overall_zdist", "Distância geral", 1.0f, 0.0f, 4.0f, kAnim);
        p.typed_range(-100.0f, 100.0f);
        p.add_enum("wrap", "Borda", kBorder, 3, 2);
        p.add_bool("filter", "Filtrar", true);
    }
    /// `first` = índice da distância de dentro (a sequência de `inside`).
    static Status eyes(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, u32 mode, u32 first, f32 gridAngle,
                       f32 edge, f32 overlap, f32 radius, const char* name, LayerImage& out) {
        AeUniforms u;
        Levels lv;
        if (Status s = prepare_warp(ctx, e, in, e.e(first + 3), e.e(first + 3), false, u, lv); !s.ok()) return s;
        const Vec2 shift = layer_point(e, in, 2);
        const f32 period = period_px(e, u.layer.x), z = std::max(fin(e.f(first), 2.0f), 0.0f);
        const f32 a = gridAngle * kRad, r = fin(e.f(first + 1), 0.0f) * kRad;
        if (e.b(first + 4) && z > 1.0f) {
            // O filtro é uma caixa do tamanho do encolhimento, antes de repartir.
            const std::vector<f64> k = half_box(0.5f * (z - 1.0f));
            LayerImage row, soft;
            if (Status s = kernel(ctx, lv.image[0], false, k, k, kBlur, 0, "fx115-eye-x", row); !s.ok()) return s;
            if (Status s = kernel(ctx, row, true, k, k, kBlur, 0, "fx115-eye-y", soft); !s.ok()) return s;
            lv.image[0] = soft;
        }
        u.p[0].x = static_cast<f32>(mode);
        u.p[1] = Vec4{shift.x, shift.y, period, std::clamp(fin(e.f(1), 1.0f), 0.01f, 100.0f)};
        u.p[2] = Vec4{std::cos(a), std::sin(a), fin(e.f(first + 2), 1.0f), std::max(edge, 0.5f / std::max(in.texel_scale_x(), 1e-3f))};
        u.p[3] = Vec4{std::cos(r) * z, std::sin(r) * z, overlap, radius};
        return warp_pass(ctx, in, lv, u, ShaderId::effects_fx115_eyes_frag, name, out);
    }
    /// Célula achatada engrossa a borda mínima na mesma proporção (medido).
    static f32 squash(const EffectEval& e) noexcept { return std::clamp(fin(e.f(1), 1.0f), 0.01f, 1.0f); }
    static f32 period_px(const EffectEval& e, f32 width) noexcept { return width / std::clamp(fin(e.f(0), 12.0f), 0.1f, 1000.0f); }
    static f32 period_px(const EffectEval& e, const LayerImage& in) noexcept { return period_px(e, layer_size(e, in).x); }
};

class FlysEyeRect final : public FlysEye {
public:
    FlysEyeRect() : FlysEye({"aurea.distort.flys_eye_rect", "FlysEyeRect", "Distorcer", EffectClass::Domain}) {}
    void declare_parameters(ParameterRegistry& p) const override { grid(p); inside(p); }
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        v[0] = ParamValue::scalar(6.0f);
        return true;
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        return eyes(ctx, e, in, 0, 3, 0, 1, 0, 0, "flys-eye-rect", out);
    }
};
class FlysEyeHex final : public FlysEye {
public:
    enum : u32 { kTileRotate = 3, kSoft, kInside };
    FlysEyeHex() : FlysEye({"aurea.distort.flys_eye_hex", "FlysEyeHex", "Distorcer", EffectClass::Domain}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        grid(p);
        p.add_angle("tile_rotate", "Girar grade", 0.0f);
        p.add_float("edge_softness", "Suavizar emendas", 0.0f, 0.0f, 1.0f, kAnim);
        inside(p);
    }
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        v[0] = ParamValue::scalar(6.0f);
        return true;
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        const f32 t = period_px(e, in), soft = std::clamp(fin(e.f(kSoft), 0.0f), 0.0f, 1.0f), thin = 1.0f / squash(e);
        return eyes(ctx, e, in, 1, kInside, fin(e.f(kTileRotate), 0.0f), thin + soft * (0.5f * t - thin), 0, 0, "flys-eye-hex", out);
    }
};
class FlysEyeCircles final : public FlysEye {
public:
    enum : u32 { kOverlapMode = 3, kRadius, kSoft, kInside };
    FlysEyeCircles() : FlysEye({"aurea.distort.flys_eye_circles", "FlysEyeCircles", "Distorcer", EffectClass::Domain}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        grid(p);
        p.add_enum("circle_overlap", "Sobreposição", kOverlap, 5, 0);
        p.add_float("circle_radius", "Raio dos círculos", 1.0f, 0.0f, 1.0f, kAnim);
        p.add_float("edge_softness", "Suavizar emendas", 0.0f, 0.0f, 1.0f, kAnim);
        inside(p);
    }
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        v[0] = ParamValue::scalar(6.0f);
        return true;
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        const f32 cell = 0.5f * period_px(e, in), r = cell * std::clamp(fin(e.f(kRadius), 1.0f), 0.0f, 1.0f);
        const f32 soft = std::clamp(fin(e.f(kSoft), 0.0f), 0.0f, 1.0f);
        return eyes(ctx, e, in, 2, kInside, 0, std::max(0.9f / squash(e), soft * cell), en(e, kOverlapMode, 5), r, "flys-eye-circles", out);
    }
};

class KaleidoRadial final : public Fx115Warp {
public:
    enum : u32 { kCenter = 0, kZ, kSlices, kRotate, kRotKaleido, kRotInside, kInsideSpeed, kShift, kAmount, kWrap, kFilter };
    KaleidoRadial() : Fx115Warp({"aurea.distort.kaleido_radial", "KaleidoRadial", "Distorcer", EffectClass::Domain}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_point2("center", "Centro", Vec2{0.5f, 0.5f}, 0.0f, 1.0f, kAnim | kParamRelative);
        p.typed_range(-10.0f, 11.0f);
        p.add_float("zdist", "Distância", 1.0f, 0.05f, 5.0f, kAnim);
        p.typed_range(0.001f, 100.0f);
        p.add_float("slices", "Fatias", 6.0f, 1.0f, 32.0f, kAnim);
        p.typed_range(0.01f, 360.0f);
        p.add_angle("rotate", "Girar", 0.0f);
        p.add_angle("rotate_kaleido", "Girar caleidoscópio", 0.0f);
        p.add_angle("rotate_inside", "Girar por dentro", 0.0f);
        p.add_float("inside_speed", "Giro por segundo", 30.0f, -360.0f, 360.0f, kAnim, "°");
        p.typed_range(-36000.0f, 36000.0f);
        p.add_point2("shift_inside", "Mover por dentro", Vec2{0.5f, 0.5f}, 0.0f, 1.0f, kAnim | kParamRelative);
        p.typed_range(-10.0f, 11.0f);
        p.add_float("amount", "Intensidade", 1.0f, 0.0f, 1.0f, kAnim);
        p.typed_range(0.0f, 10.0f);
        p.add_enum("wrap", "Borda", kBorder, 3, 2);
        p.add_bool("filter", "Filtrar", true);
    }
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        v[kZ] = ParamValue::scalar(0.6f);
        return true;
    }
    bool is_identity(const EffectEval& e) const noexcept override { return fin(e.f(kAmount), 1.0f) == 0.0f; }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u;
        Levels lv;
        if (Status s = prepare_warp(ctx, e, in, e.e(kWrap), e.e(kWrap), e.b(kFilter), u, lv); !s.ok()) return s;
        const Vec2 c = layer_point(e, in, kCenter), sh = layer_point(e, in, kShift);
        const f64 spin = std::fmod(fin(e.f(kInsideSpeed), 30.0f) * seconds(e), 360.0);
        const f32 rk = fin(e.f(kRotKaleido), 0.0f);
        u.p[0].x = 3;
        u.p[1] = Vec4{c.x, c.y, std::remainder(fin(e.f(kRotate), 0.0f) + rk, 360.0f) * kRad, 2.0f * std::clamp(fin(e.f(kZ), 1.0f), 0.001f, 100.0f)};
        u.p[2] = Vec4{360.0f * kRad / std::clamp(fin(e.f(kSlices), 6.0f), 0.01f, 360.0f),
                      std::remainder(rk - fin(e.f(kRotInside), 0.0f) + static_cast<f32>(spin), 360.0f) * kRad, fin(e.f(kAmount), 1.0f), 0};
        u.p[3] = Vec4{c.x + sh.x - u.layer.x, c.y + sh.y - u.layer.y, 0, 0};
        return warp_pass(ctx, in, lv, u, ShaderId::effects_fx115_warp_frag, "kaleido-radial", out);
    }
};

class StretchFrameEdges final : public Fx115Warp {
public:
    enum : u32 { kSqueeze = 0, kCenterWidth, kBorderWidth, kShiftX, kSmooth, kWrap };
    StretchFrameEdges() : Fx115Warp({"aurea.distort.stretch_frame_edges", "StretchFrameEdges", "Distorcer", EffectClass::Domain}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_float("center_squeeze", "Apertar centro", 1.333f, 0.0f, 2.0f, kAnim);
        p.add_float("center_width", "Largura do centro", 0.4f, 0.0f, 0.99f, kAnim);
        p.add_float("border_width", "Largura da margem", 0.0f, 0.0f, 1.0f, kAnim);
        p.add_float("shift_x", "Mover em X", 0.0f, -1.0f, 1.0f, kAnim);
        p.add_float("smooth", "Suavizar", 0.5f, 0.0f, 1.0f, kAnim);
        p.add_enum("wrap", "Borda", kBorder, 3, 0);
    }
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        v[kSqueeze] = ParamValue::scalar(1.5f);
        return true;
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u;
        Levels lv;
        if (Status s = prepare_warp(ctx, e, in, e.e(kWrap), e.e(kWrap), false, u, lv); !s.ok()) return s;
        const f32 q = std::clamp(fin(e.f(kSqueeze), 1.333f), 0.0f, 2.0f), cw = std::clamp(fin(e.f(kCenterWidth), 0.4f), 0.0f, 0.99f);
        const f32 edge = 1.0f - std::clamp(fin(e.f(kBorderWidth), 0.0f), 0.0f, 1.0f);
        const f32 span = std::max(edge - cw, 1e-4f), rest = 1.0f - q * cw;
        const f32 match = cw > 1e-4f && std::abs(rest) > 1e-4f ? q * span / rest : 0.0f;
        u.p[0].x = 2;
        u.p[1] = Vec4{q, cw, span, 1.0f + (match - 1.0f) * std::clamp(fin(e.f(kSmooth), 0.5f), 0.0f, 1.0f)};
        u.p[2].x = fin(e.f(kShiftX), 0.0f);
        return warp_pass(ctx, in, lv, u, ShaderId::effects_fx115_warp_frag, "stretch-frame-edges", out);
    }
};

class WarpWaves2 final : public Fx115Warp {
public:
    enum : u32 { kA = 0, kB = 6, kZ = 12, kWrapX, kWrapY, kFilter };
    WarpWaves2() : Fx115Warp({"aurea.distort.warp_waves2", "WarpWaves2", "Distorcer", EffectClass::Domain}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        static const char* const ids[2][6] = {{"a_amplitude", "a_frequency", "a_angle", "a_displace_angle", "a_phase", "a_phase_speed"},
                                              {"b_amplitude", "b_frequency", "b_angle", "b_displace_angle", "b_phase", "b_phase_speed"}};
        static const char* const names[2][6] = {
            {"Amplitude A", "Frequência A", "Ângulo A", "Ângulo do desvio A", "Fase A", "Velocidade A"},
            {"Amplitude B", "Frequência B", "Ângulo B", "Ângulo do desvio B", "Fase B", "Velocidade B"}};
        static constexpr f32 def[2][6] = {{0.06f, 6.0f, -45.0f, 0.0f, 0.0f, 1.0f}, {0.12f, 3.0f, -15.0f, 0.0f, 0.0f, -1.0f}};
        for (u32 w = 0; w < 2; ++w) {
            p.add_float(ids[w][0], names[w][0], def[w][0], -0.5f, 0.5f, kAnim);
            p.typed_range(-10.0f, 10.0f);
            p.add_float(ids[w][1], names[w][1], def[w][1], 0.1f, 20.0f, kAnim);
            p.typed_range(0.01f, 200.0f);
            p.add_angle(ids[w][2], names[w][2], def[w][2]);
            p.add_angle(ids[w][3], names[w][3], def[w][3]);
            p.add_float(ids[w][4], names[w][4], def[w][4], -1.0f, 1.0f, kAnim);
            p.typed_range(-1000.0f, 1000.0f);
            p.add_float(ids[w][5], names[w][5], def[w][5], -3.0f, 3.0f, kAnim);
            p.typed_range(-100.0f, 100.0f);
        }
        p.add_float("zdist", "Distância", 1.0f, 0.1f, 4.0f, kAnim);
        p.typed_range(0.001f, 100.0f);
        add_border(p);
        p.add_bool("filter", "Filtrar", true);
        p.add_section_range("wave_a", "Onda A", kA, kA + 5);
        p.add_section_range("wave_b", "Onda B", kB, kB + 5);
    }
    bool is_identity(const EffectEval& e) const noexcept override {
        return fin(e.f(kA), 0.0f) == 0.0f && fin(e.f(kB), 0.0f) == 0.0f && fin(e.f(kZ), 1.0f) == 1.0f;
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u;
        Levels lv;
        if (Status s = prepare_warp(ctx, e, in, e.e(kWrapX), e.e(kWrapY), e.b(kFilter), u, lv); !s.ok()) return s;
        const f32 half = 0.5f * u.layer.x;
        u.p[0] = Vec4{0, std::clamp(fin(e.f(kZ), 1.0f), 0.001f, 100.0f), 0, 0};
        for (u32 w = 0; w < 2; ++w) {
            const u32 i = w * 6;
            const f32 a = fin(e.f(i + 2), 0.0f) * kRad, d = a + fin(e.f(i + 3), 0.0f) * kRad;
            u.p[1 + 2 * w] = Vec4{std::cos(a), std::sin(a), std::clamp(fin(e.f(i + 1), 1.0f), 0.01f, 200.0f) / half,
                                  turn(fin(e.f(i + 4), 0.0f) + fin(e.f(i + 5), 0.0f) * seconds(e))};
            u.p[2 + 2 * w] = Vec4{std::cos(d), std::sin(d), fin(e.f(i), 0.0f) * half, 0};
        }
        return warp_pass(ctx, in, lv, u, ShaderId::effects_fx115_warp_frag, "warp-waves2", out);
    }
};

class WarpPuddle final : public Fx115Warp {
public:
    enum : u32 { kAmp = 0, kFreq, kRelHeight, kRotate, kCenter, kPhase, kSpeed, kInner, kInnerSoft, kOuter, kOuterSoft, kZ, kWrapX, kWrapY, kFilter };
    WarpPuddle() : Fx115Warp({"aurea.distort.warp_puddle", "WarpPuddle", "Distorcer", EffectClass::Domain}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_float("amplitude", "Amplitude", 0.1f, -0.5f, 0.5f, kAnim);
        p.typed_range(-10.0f, 10.0f);
        p.add_float("frequency", "Frequência", 8.0f, 0.1f, 30.0f, kAnim);
        p.typed_range(0.01f, 300.0f);
        p.add_float("rel_height", "Altura relativa", 0.75f, 0.1f, 4.0f, kAnim);
        p.typed_range(0.01f, 100.0f);
        p.add_angle("rotate", "Girar", 0.0f);
        p.add_point2("center", "Centro", Vec2{0.5f, 0.5f}, 0.0f, 1.0f, kAnim | kParamRelative);
        p.typed_range(-10.0f, 11.0f);
        p.add_float("phase", "Fase inicial", 0.0f, -1.0f, 1.0f, kAnim);
        p.typed_range(-1000.0f, 1000.0f);
        p.add_float("phase_speed", "Velocidade da fase", 1.0f, -3.0f, 3.0f, kAnim);
        p.typed_range(-100.0f, 100.0f);
        p.add_float("inner_radius", "Raio interno", 0.0f, 0.0f, 1000.0f, kPx, "px");
        p.typed_range(-10000.0f, 10000.0f);
        p.add_float("inner_softness", "Suavidade interna", 96.0f, 10.752f, 1000.0f, kPx, "px");
        p.typed_range(10.752f, 10000.0f);
        p.add_float("outer_radius", "Raio externo", 1344.0f, 0.0f, 3000.0f, kPx, "px");
        p.typed_range(0.0f, 30000.0f);
        p.add_float("outer_softness", "Suavidade externa", 403.2f, 10.752f, 2000.0f, kPx, "px");
        p.typed_range(10.752f, 20000.0f);
        p.add_float("zdist", "Distância", 1.0f, 0.1f, 4.0f, kAnim);
        p.typed_range(0.001f, 100.0f);
        add_border(p);
        p.add_bool("filter", "Filtrar", true);
    }
    bool is_identity(const EffectEval& e) const noexcept override { return fin(e.f(kAmp), 0.0f) == 0.0f && fin(e.f(kZ), 1.0f) == 1.0f; }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u;
        Levels lv;
        if (Status s = prepare_warp(ctx, e, in, e.e(kWrapX), e.e(kWrapY), e.b(kFilter), u, lv); !s.ok()) return s;
        const f32 half = 0.5f * u.layer.x, a = fin(e.f(kRotate), 0.0f) * kRad;
        const Vec2 c = layer_point(e, in, kCenter);
        u.p[0] = Vec4{1, std::clamp(fin(e.f(kZ), 1.0f), 0.001f, 100.0f), 0, 0};
        u.p[1] = Vec4{c.x, c.y, std::cos(a), std::sin(a)};
        u.p[2] = Vec4{std::clamp(fin(e.f(kRelHeight), 0.75f), 0.01f, 100.0f), fin(e.f(kAmp), 0.1f) * half,
                      std::clamp(fin(e.f(kFreq), 8.0f), 0.01f, 300.0f) / half,
                      turn(fin(e.f(kPhase), 0.0f) + fin(e.f(kSpeed), 1.0f) * seconds(e))};
        u.p[3] = Vec4{fin(e.f(kInner), 0.0f), std::max(fin(e.f(kInnerSoft), 96.0f), 10.752f),
                      fin(e.f(kOuter), 1344.0f), std::max(fin(e.f(kOuterSoft), 403.2f), 10.752f)};
        return warp_pass(ctx, in, lv, u, ShaderId::effects_fx115_warp_frag, "warp-puddle", out);
    }
};

const char* const kPuffDirection[] = {"Para dentro", "Para fora"};

class WarpPuff final : public Fx115Warp {
public:
    enum : u32 { kDirection = 0, kAmount, kSmooth, kRotate, kWrapX, kWrapY, kFilter };
    WarpPuff() : Fx115Warp({"aurea.distort.warp_puff", "WarpPuff", "Distorcer", EffectClass::Domain}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_enum("direction", "Direção", kPuffDirection, 2, 0);
        p.add_float("amount", "Intensidade", 0.5f, -2.0f, 2.0f, kAnim);
        p.typed_range(-20.0f, 20.0f);
        p.add_float("smoothness", "Suavidade", 96.0f, 0.0f, 200.0f, kPx, "px");
        p.typed_range(0.0f, 1000.0f);
        p.add_angle("rotate_direction", "Girar direção", 0.0f);
        add_border(p);
        p.add_bool("filter", "Filtrar", true);
    }
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        v[kSmooth] = ParamValue::scalar(12.0f);
        v[kAmount] = ParamValue::scalar(0.6f);
        return true;
    }
    bool is_identity(const EffectEval& e) const noexcept override { return fin(e.f(kAmount), 0.0f) == 0.0f; }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u;
        Levels lv;
        if (Status s = prepare_warp(ctx, e, in, e.e(kWrapX), e.e(kWrapY), e.b(kFilter), u, lv, 3); !s.ok()) return s;
        LayerImage map;
        const f32 px = std::max(fin(e.f(kSmooth), 96.0f), 0.0f), a = fin(e.f(kRotate), 0.0f) * kRad;
        const f32 k = fin(e.f(kAmount), 0.5f) * (e.e(kDirection) ? -1.0f : 1.0f);
        if (Status s = field(ctx, lv, texels(px, in, true), lens_gain(px, u.layer.x), map, u.p[2]); !s.ok()) return s;
        u.p[0].x = 4;
        u.p[1] = Vec4{std::cos(a) * k, std::sin(a) * k, 0, 0};
        return warp_pass(ctx, in, lv, u, ShaderId::effects_fx115_warp_frag, "warp-puff", out, &map);
    }
};

class WarpChroma final : public Fx115Warp {
public:
    enum : u32 { kSteps = 0, kCenter, kFromZ, kFromRotate, kFromX, kFromY, kToZ, kToRotate, kToX, kToY, kAmount, kBright,
                 kColor1, kColor2, kColor3, kWhite, kWrapX, kWrapY, kFilter };
    WarpChroma() : Fx115Warp({"aurea.distort.warp_chroma", "WarpChroma", "Distorcer", EffectClass::Domain}) {}
    ShaderId main_shader() const noexcept override { return ShaderId::effects_fx115_trail_frag; }
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_int("steps", "Passos", 15, 3, 100);
        p.add_point2("center", "Centro", Vec2{0.5f, 0.5f}, 0.0f, 1.0f, kAnim | kParamRelative);
        p.typed_range(-10.0f, 11.0f);
        static const char* const ids[2][4] = {{"from_zdist", "from_rotate", "from_shift_x", "from_shift_y"},
                                              {"to_zdist", "to_rotate", "to_shift_x", "to_shift_y"}};
        static const char* const names[2][4] = {{"Distância inicial", "Giro inicial", "Mover X inicial", "Mover Y inicial"},
                                                {"Distância final", "Giro final", "Mover X final", "Mover Y final"}};
        for (u32 i = 0; i < 2; ++i) {
            p.add_float(ids[i][0], names[i][0], i ? 1.0f : 0.85f, 0.1f, 3.0f, kAnim);
            p.typed_range(0.001f, 100.0f);
            p.add_angle(ids[i][1], names[i][1], 0.0f);
            p.add_float(ids[i][2], names[i][2], 0.0f, -300.0f, 300.0f, kPx, "px");
            p.typed_range(-10000.0f, 10000.0f);
            p.add_float(ids[i][3], names[i][3], 0.0f, -300.0f, 300.0f, kPx, "px");
            p.typed_range(-10000.0f, 10000.0f);
        }
        p.add_float("warp_amount", "Intensidade", 0.5f, 0.0f, 2.0f, kAnim);
        p.typed_range(0.0f, 20.0f);
        p.add_float("brightness", "Brilho", 1.0f, 0.0f, 3.0f, kAnim);
        p.typed_range(0.0f, 20.0f);
        p.add_color("color1", "Cor 1", Vec4{1, 0, 0, 1});
        p.add_color("color2", "Cor 2", Vec4{0, 1, 0, 1});
        p.add_color("color3", "Cor 3", Vec4{0, 0, 1, 1});
        p.add_bool("white_balance", "Equilibrar branco", false);
        add_border(p, 0);
        p.add_bool("filter", "Filtrar", false);
        p.add_section_range("from", "Pose inicial", kFromZ, kFromY);
        p.add_section_range("to", "Pose final", kToZ, kToY);
    }
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        v[kFromZ] = ParamValue::scalar(0.7f);
        v[kToZ] = ParamValue::scalar(1.1f);
        v[kAmount] = ParamValue::scalar(1.0f);
        return true;
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u;
        Levels lv;
        if (Status s = prepare_warp(ctx, e, in, e.e(kWrapX), e.e(kWrapY), e.b(kFilter), u, lv); !s.ok()) return s;
        const u32 want = static_cast<u32>(std::clamp(e.value(kSteps).as_int(), 3, 100));
        const u32 n = quality(ctx) < 0.99f ? std::min(want, 24u) : want;
        const Vec2 c = layer_point(e, in, kCenter);
        for (u32 i = 0; i < 2; ++i) {
            const u32 f = i ? kToZ : kFromZ;
            const f32 z = std::clamp(fin(e.f(f), 1.0f), 0.001f, 100.0f), a = fin(e.f(f + 1), 0.0f) * kRad;
            u.p[1 + i] = Vec4{z * std::cos(a), z * std::sin(a), -z * std::sin(a), z * std::cos(a)};
            (i ? u.p[3].z : u.p[3].x) = c.x - fin(e.f(f + 2), 0.0f);
            (i ? u.p[3].w : u.p[3].y) = c.y - fin(e.f(f + 3), 0.0f);
        }
        u.p[4] = Vec4{c.x, c.y, 0, 0};
        // Cada cor soma 1 ao longo dos passos; o equilíbrio faz cada canal somar 1.
        f32 end = 0.0f, mid = 0.0f;
        for (u32 i = 0; i < n; ++i) {
            const f32 t = static_cast<f32>(i) / static_cast<f32>(n - 1), h = std::min(t, 1.0f - t);
            mid += std::sqrt(h / (1.0f - h));
            if (2 * i + 1 < n) end += std::sqrt(std::max((1.0f - 2.0f * h) / (1.0f - h), 0.0f));
        }
        Vec4 col[3] = {encoded(e.color(kColor1)), encoded(e.color(kColor2)), encoded(e.color(kColor3))};
        const f32 gain = std::max(fin(e.f(kBright), 1.0f), 0.0f);
        Vec4 k{gain, gain, gain, 1};
        if (e.b(kWhite)) {
            const auto inv = [&](f32 s) { return s > 1e-4f ? gain / s : gain; };
            k = Vec4{inv(col[0].x + col[1].x + col[2].x), inv(col[0].y + col[1].y + col[2].y), inv(col[0].z + col[1].z + col[2].z), 1};
        }
        for (u32 i = 0; i < 3; ++i) {
            const f32 s = 1.0f / std::max(i == 1 ? mid : end, 1e-4f);
            u.c[i] = Vec4{col[i].x * k.x * s, col[i].y * k.y * s, col[i].z * k.z * s, 1};
        }
        u.p[0] = Vec4{0, static_cast<f32>(n), fin(e.f(kAmount), 0.5f), 0};
        return warp_pass(ctx, in, lv, u, ShaderId::effects_fx115_trail_frag, "warp-chroma", out);
    }
};

class DistortBlur final : public Fx115Warp {
public:
    enum : u32 { kBlurAmount = 0, kWarp, kLens, kRotate, kRelX, kRelY, kWrapX, kWrapY };
    DistortBlur() : Fx115Warp({"aurea.blur.distort_blur", "DistortBlur", "Desfoque", EffectClass::Domain}) {}
    ShaderId main_shader() const noexcept override { return ShaderId::effects_fx115_trail_frag; }
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_float("blur_amount", "Desfoque", 1.0f, 0.0f, 4.0f, kAnim);
        p.typed_range(0.0f, 40.0f);
        p.add_float("warp_amount", "Deformar", 0.0f, -2.0f, 2.0f, kAnim);
        p.typed_range(-20.0f, 20.0f);
        p.add_float("blur_lens", "Suavidade da lente", 96.0f, 0.0f, 200.0f, kPx, "px");
        p.typed_range(0.0f, 1000.0f);
        p.add_angle("rotate_direction", "Girar direção", 0.0f);
        p.add_float("amount_rel_x", "Força em X", 1.0f, 0.0f, 2.0f, kAnim);
        p.typed_range(0.0f, 20.0f);
        p.add_float("amount_rel_y", "Força em Y", 1.0f, 0.0f, 2.0f, kAnim);
        p.typed_range(0.0f, 20.0f);
        add_border(p);
    }
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        v[kLens] = ParamValue::scalar(12.0f);
        return true;
    }
    bool is_identity(const EffectEval& e) const noexcept override { return fin(e.f(kBlurAmount), 0.0f) == 0.0f && fin(e.f(kWarp), 0.0f) == 0.0f; }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u;
        Levels lv;
        if (Status s = prepare_warp(ctx, e, in, e.e(kWrapX), e.e(kWrapY), true, u, lv); !s.ok()) return s;
        LayerImage map;
        const f32 px = std::max(fin(e.f(kLens), 96.0f), 0.0f), a = fin(e.f(kRotate), 0.0f) * kRad;
        if (Status s = field(ctx, lv, texels(px, in, true), lens_gain(px, u.layer.x), map, u.p[2]); !s.ok()) return s;
        u.p[0] = Vec4{1, std::max(fin(e.f(kBlurAmount), 1.0f), 0.0f), fin(e.f(kWarp), 0.0f), std::max(16.0f, std::floor(56.0f * quality(ctx) * quality(ctx)))};
        u.p[1] = Vec4{std::cos(a), std::sin(a), 0, 0};
        u.p[3] = Vec4{std::max(fin(e.f(kRelX), 1.0f), 0.0f), std::max(fin(e.f(kRelY), 1.0f), 0.0f), 0, 0};
        return warp_pass(ctx, in, lv, u, ShaderId::effects_fx115_trail_frag, "distort-blur", out, &map);
    }
};

} // namespace

void register_fx115(EffectRegistry& registry) {
    (void)registry.add(std::make_unique<DogVision>());
    (void)registry.add(std::make_unique<VintageColor2Strip>());
    (void)registry.add(std::make_unique<VintageColor3Strip>());
    (void)registry.add(std::make_unique<Zebrafy>());
    (void)registry.add(std::make_unique<ZebrafyColor>());
    (void)registry.add(std::make_unique<BandPass>());
    (void)registry.add(std::make_unique<GlowOrthicon>());
    (void)registry.add(std::make_unique<EdgeColorize>());
    (void)registry.add(std::make_unique<EdgesInDirection>());
    (void)registry.add(std::make_unique<EdgeDetectDouble>());
    (void)registry.add(std::make_unique<FlysEyeRect>());
    (void)registry.add(std::make_unique<FlysEyeHex>());
    (void)registry.add(std::make_unique<FlysEyeCircles>());
    (void)registry.add(std::make_unique<KaleidoRadial>());
    (void)registry.add(std::make_unique<StretchFrameEdges>());
    (void)registry.add(std::make_unique<WarpWaves2>());
    (void)registry.add(std::make_unique<WarpPuddle>());
    (void)registry.add(std::make_unique<WarpPuff>());
    (void)registry.add(std::make_unique<WarpChroma>());
    (void)registry.add(std::make_unique<DistortBlur>());
}

} // namespace aurea::builtin
