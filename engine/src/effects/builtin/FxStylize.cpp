// =============================================================================
//  Lote "Estilizar" (parte 1): Solarize, BleachBypass, PseudoColor, Vignette e
//  Mosaic, de um passe só (shaders/effects/fx115_stylize.frag).
//
//  Especificação por COMPORTAMENTO medido no After Effects numa imagem de rampas
//  (cinza, matiz cheio, matiz suave e blocos de cor) e em imagens de teste
//  (build/reference/sapphire-2026.5/LOTE_STYLIZE1.md). As contas são do Aurea.
//   - solarizar: dobra no limiar (abaixo v + 1 − 2t, acima 1 − v), vezes o brilho;
//   - bleach: cor vezes o luma 5/8/3, misturada pela quantidade;
//   - pseudocor: HSV com matiz = frequência·luma − deslocamento (ciclos);
//   - vinheta: elipse (altura relativa à largura), suave de R(1 − 0,663·suav.) com
//     largura 1,326·R·suav.;
//   - mosaico: grade presa ao centro da camada, cor do centro de cada bloco.
//  A ordem dos parâmetros de cada efeito é um contrato (projetos e importação).
// =============================================================================
#include "Fx115Base.hpp"

namespace aurea::builtin {
namespace {
using namespace ae26;
using namespace fx115;

class FxStylize : public Fx115 {
public:
    using Fx115::Fx115;

protected:
    ShaderId main_shader() const noexcept override { return ShaderId::effects_fx115_stylize_frag; }
    static Status pass(EffectBuildContext& ctx, const LayerImage& in, AeUniforms u, u32 mode, const char* name, LayerImage& out) {
        u.p[0].x = static_cast<f32>(mode);
        return ae_pass(ctx, in, u, ShaderId::effects_fx115_stylize_frag, name, CommonSampler::LinearClamp, out);
    }
    static void add_amount(ParameterRegistry& p, const char* id, const char* label, f32 def, f32 lo, f32 hi,
                           f32 tlo = -32767.0f, f32 thi = 32767.0f) {
        p.add_float(id, label, def, lo, hi, kAnim);
        p.typed_range(tlo, thi);
    }
    static Vec4 enc(Vec4 c) noexcept {
        return Vec4{Color::linear_to_srgb(std::max(fin(c.x, 0.0f), 0.0f)), Color::linear_to_srgb(std::max(fin(c.y, 0.0f), 0.0f)),
                    Color::linear_to_srgb(std::max(fin(c.z, 0.0f), 0.0f)), 1.0f};
    }
};

class Solarize final : public FxStylize {
public:
    enum : u32 { kThreshold = 0, kSaturation, kInvert, kBright, kOffset };
    Solarize() : FxStylize({"aurea.stylize.solarize_fold", "Solarize", "Estilizar", EffectClass::Neighborhood}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        add_amount(p, "threshold", "Limiar", 0.5f, 0.0f, 1.0f);
        add_amount(p, "saturation", "Saturação", 1.0f, 0.0f, 3.0f);
        p.add_bool("invert", "Inverter", false);
        add_amount(p, "brightness", "Brilho", 2.0f, 0.0f, 4.0f);
        add_amount(p, "offset_darks", "Clarear escuros", 0.0f, -1.0f, 1.0f);
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        u.p[1] = Vec4{fin(e.f(kThreshold), 0.5f), fin(e.f(kSaturation), 1.0f), flag(e.b(kInvert)), fin(e.f(kBright), 2.0f)};
        u.p[2] = Vec4{fin(e.f(kOffset), 0.0f), 0, 0, 0};
        return pass(ctx, in, u, 1, "solarize", out);
    }
};

class BleachBypass final : public FxStylize {
public:
    enum : u32 { kAmount = 0, kSoft, kSharpen, kSaturation, kScale, kOffset, kGrain, kGrainR, kGrainG, kGrainB, kGrainDarks,
                 kGrainBrights, kGrainBlur, kGrainBlurR, kGrainBlurG, kGrainBlurB, kGrainMono, kGrainSeed, kScaleColors };
    BleachBypass() : FxStylize({"aurea.stylize.bleach_bypass_luma", "BleachBypass", "Estilizar", EffectClass::Neighborhood}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        add_amount(p, "amount", "Quantidade", 1.0f, 0.0f, 1.0f);
        add_amount(p, "soft_focus", "Foco suave", 0.0f, 0.0f, 1.0f);
        add_amount(p, "sharpen", "Nitidez", 0.0f, 0.0f, 1.0f);
        add_amount(p, "saturation", "Saturação", 1.0f, 0.0f, 3.0f);
        add_amount(p, "scale_lights", "Escala das luzes", 1.0f, 0.0f, 3.0f);
        add_amount(p, "offset_darks", "Clarear escuros", 0.0f, -1.0f, 1.0f);
        add_amount(p, "grain_amp", "Grão", 0.0f, 0.0f, 1.0f);
        add_amount(p, "grain_amp_red", "Grão no vermelho", 0.9f, 0.0f, 3.0f);
        add_amount(p, "grain_amp_green", "Grão no verde", 1.0f, 0.0f, 3.0f);
        add_amount(p, "grain_amp_blue", "Grão no azul", 1.6f, 0.0f, 3.0f);
        add_amount(p, "grain_amp_darks", "Grão nos escuros", 0.2f, 0.0f, 3.0f);
        add_amount(p, "grain_amp_brights", "Grão nas luzes", 0.0f, 0.0f, 3.0f);
        add_amount(p, "grain_blur", "Desfoque do grão", 0.0f, 0.0f, 10.0f);
        add_amount(p, "grain_blur_red", "Desfoque do grão vermelho", 1.0f, 0.0f, 3.0f);
        add_amount(p, "grain_blur_green", "Desfoque do grão verde", 0.9f, 0.0f, 3.0f);
        add_amount(p, "grain_blur_blue", "Desfoque do grão azul", 1.2f, 0.0f, 3.0f);
        p.add_bool("grain_mono", "Grão mono", false);
        add_amount(p, "grain_seed", "Semente do grão", 0.0f, 0.0f, 1.0f);
        p.add_color("scale_colors", "Escala das cores", Vec4{1, 1, 1, 1});
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        u.p[1] = Vec4{fin(e.f(kAmount), 1.0f), fin(e.f(kSaturation), 1.0f), fin(e.f(kScale), 1.0f), fin(e.f(kOffset), 0.0f)};
        u.c[0] = enc(e.color(kScaleColors));
        return pass(ctx, in, u, 2, "bleach-bypass", out);
    }
};

class PseudoColor final : public FxStylize {
public:
    enum : u32 { kFreq = 0, kHueShift, kSaturation, kBright, kBySource, kAmp, kMix };
    PseudoColor() : FxStylize({"aurea.stylize.pseudo_color_hue", "PseudoColor", "Estilizar", EffectClass::Neighborhood}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        add_amount(p, "frequency", "Frequência", 2.0f, 0.0f, 10.0f);
        add_amount(p, "hue_shift", "Deslocar matiz", 0.0f, -1.0f, 1.0f, -1.0f, 1.0f);
        add_amount(p, "saturation", "Saturação", 1.0f, 0.0f, 1.0f);
        add_amount(p, "brightness", "Brilho", 1.0f, 0.0f, 3.0f);
        add_amount(p, "scale_by_source", "Pelo brilho da fonte", 1.0f, 0.0f, 1.0f);
        add_amount(p, "scale_by_src_amp", "Ganho do brilho", 1.0f, 0.0f, 4.0f);
        add_amount(p, "mix_with_source", "Misturar com o original", 0.0f, 0.0f, 1.0f, 0.0f, 1.0f);
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        u.p[1] = Vec4{fin(e.f(kFreq), 2.0f), fin(e.f(kHueShift), 0.0f), fin(e.f(kSaturation), 1.0f), fin(e.f(kBright), 1.0f)};
        u.p[2] = Vec4{fin(e.f(kBySource), 1.0f), fin(e.f(kAmp), 1.0f), fin(e.f(kMix), 0.0f), 0};
        return pass(ctx, in, u, 3, "pseudo-color", out);
    }
};

const char* const kVignetteCombine[] = {"Compor", "Multiplicar", "Somar", "Tela", "Subtrair invertido", "Só a vinheta", "Só a vinheta invertida"};

class Vignette final : public FxStylize {
public:
    enum : u32 { kCenter = 0, kSquare, kRadius, kRelH, kRelW, kRotate, kSoft, kCurve, kColor, kOpacity, kBlur, kBlurInside, kBright, kCombine };
    Vignette() : FxStylize({"aurea.stylize.vignette_ellipse", "Vignette", "Estilizar", EffectClass::Neighborhood}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_point2("center", "Centro", Vec2{0.5f, 0.5f}, 0.0f, 1.0f, kAnim | kParamRelative);
        p.typed_range(-10.0f, 11.0f);
        add_amount(p, "squareness", "Quadrado", 0.0f, 0.0f, 1.0f);
        add_amount(p, "radius", "Raio", 0.9f, 0.0f, 2.0f);
        add_amount(p, "rel_height", "Altura relativa", 0.75f, 0.1f, 2.0f);
        add_amount(p, "rel_width", "Largura relativa", 1.0f, 0.1f, 2.0f);
        p.add_angle("rotate", "Girar", 0.0f);
        add_amount(p, "edge_softness", "Suavidade da borda", 1.0f, 0.0f, 2.0f);
        add_amount(p, "smooth_curve", "Curva suave", 0.4f, 0.0f, 1.0f);
        p.add_color("color", "Cor", Vec4{0, 0, 0, 1});
        add_amount(p, "opacity", "Opacidade", 1.0f, 0.0f, 1.0f);
        add_amount(p, "blur_amount", "Desfoque", 0.0f, 0.0f, 100.0f);
        add_amount(p, "blur_inside", "Desfoque dentro", 0.0f, 0.0f, 1.0f);
        add_amount(p, "source_brightness", "Brilho da fonte", 1.0f, 0.0f, 3.0f);
        p.add_enum("combine", "Combinar", kVignetteCombine, 7, 0);
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        const Vec2 c = layer_point(e, in, kCenter);
        const f32 r = fin(e.f(kRadius), 0.9f), soft = std::max(fin(e.f(kSoft), 1.0f), 0.0f);
        u.p[1] = Vec4{c.x, c.y, r * (1.0f - 0.663f * soft), std::max(1.326f * r * soft, 1e-4f)};
        u.p[2] = Vec4{fin(e.f(kRelH), 0.75f), fin(e.f(kRelW), 1.0f), fin(e.f(kRotate), 0.0f) * kRad, fin(e.f(kSquare), 0.0f)};
        const Vec4 col = enc(e.color(kColor));
        u.p[3] = Vec4{col.x, col.y, col.z, fin(e.f(kOpacity), 1.0f)};
        u.p[4] = Vec4{static_cast<f32>(std::min(e.e(kCombine), 6u)), fin(e.f(kBright), 1.0f), fin(e.f(kCurve), 0.4f), 0};
        return pass(ctx, in, u, 4, "vignette", out);
    }
};

class Mosaic final : public FxStylize {
public:
    enum : u32 { kFreq = 0, kRelH, kShiftX, kShiftY, kSmooth, kMix, kOpacity };
    Mosaic() : FxStylize({"aurea.stylize.mosaic_center", "Mosaic", "Estilizar", EffectClass::Neighborhood}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        add_amount(p, "pixel_frequency", "Blocos na largura", 40.0f, 1.0f, 200.0f, 0.01f, 32767.0f);
        add_amount(p, "pixel_rel_height", "Altura relativa", 1.0f, 0.1f, 4.0f, 0.01f, 32767.0f);
        add_amount(p, "pixel_shift_x", "Deslocar X", 0.0f, -100.0f, 100.0f);
        add_amount(p, "pixel_shift_y", "Deslocar Y", 0.0f, -100.0f, 100.0f);
        add_amount(p, "smooth_colors", "Suavizar cores", 0.0f, 0.0f, 1.0f);
        add_amount(p, "mix_with_source", "Misturar com o original", 0.0f, 0.0f, 1.0f, 0.0f, 1.0f);
        static const char* const kOpacityItems[] = {"Tudo opaco", "Normal", "Como pré-multiplicado"};
        p.add_enum("opacity", "Opacidade", kOpacityItems, 3, 1);
    }
    bool needs_full_input() const noexcept override { return true; }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        const f32 bw = layer_size(e, in).x / std::max(fin(e.f(kFreq), 40.0f), 0.01f);
        u.p[1] = Vec4{bw, bw * std::max(fin(e.f(kRelH), 1.0f), 0.01f), fin(e.f(kShiftX), 0.0f), fin(e.f(kShiftY), 0.0f)};
        u.p[2] = Vec4{fin(e.f(kSmooth), 0.0f), fin(e.f(kMix), 0.0f), 0, 0};
        return pass(ctx, in, u, 5, "mosaic", out);
    }
};

} // namespace

void register_fx_stylize(EffectRegistry& registry) {
    (void)registry.add(std::make_unique<Solarize>());
    (void)registry.add(std::make_unique<BleachBypass>());
    (void)registry.add(std::make_unique<PseudoColor>());
    (void)registry.add(std::make_unique<Vignette>());
    (void)registry.add(std::make_unique<Mosaic>());
}

} // namespace aurea::builtin
