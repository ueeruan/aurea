// =============================================================================
//  Lote "Ajuste": treze efeitos de cor (Monochrome ... ShowBadColors).
//
//  Especificação por COMPORTAMENTO: os parâmetros públicos e a saída medida em
//  imagens de teste no After Effects, um parâmetro por vez (49 casos; modelos e
//  medidas em build/reference/sapphire-2026.5/models_adjust.py). Nenhum código,
//  shader, tabela ou predefinição de terceiros faz parte do produto: as contas
//  são do Aurea (shaders/effects/fx115_adjust.frag).
//
//  Convenções medidas (as mesmas do lote 1.1.5, Fx115Base.hpp):
//   - contas em cor CODIFICADA (sRGB) com alfa reto; luma 0,3125/0,5/0,1875;
//   - "Clarear escuros" soma o valor na proporção 1 − v (v antes da escala);
//   - desfoque = três médias em caixa seguidas, raio em px, borda refletida.
//  A ordem dos parâmetros de cada efeito é um contrato (projetos e importação).
// =============================================================================
#include "Fx115Base.hpp"

namespace aurea::builtin {
namespace {
using namespace ae26;
using namespace fx115;

enum AdjustMode : u32 { kMono = 1, kGamma, kTint, kInvert, kDuo, kTones, kThreshold, kHot, kHsb, kClamp, kSwitch, kBad };

class FxAdjust : public Fx115 {
public:
    using Fx115::Fx115;

protected:
    ShaderId main_shader() const noexcept override { return ShaderId::effects_fx115_adjust_frag; }

    static Status adjust(EffectBuildContext& ctx, const LayerImage& in, AeUniforms u, u32 mode, const char* name,
                         LayerImage& out, const LayerImage* blurred = nullptr) {
        u.p[0].x = static_cast<f32>(mode);
        u.p[3].x = mode == kHot ? flag(blurred != nullptr) : u.p[3].x;
        const PassTexture extra{(blurred ? blurred : &in)->texture, {}, CommonSampler::LinearClamp};
        return ae_pass(ctx, in, u, ShaderId::effects_fx115_adjust_frag, name, CommonSampler::LinearClamp, out, &extra, 1);
    }
    static Vec4 rgb(f32 r, f32 g, f32 b) noexcept { return Vec4{r, g, b, 1.0f}; }
    static void add_mix(ParameterRegistry& p) { p.add_float("mix_with_source", "Misturar com o original", 0.0f, 0.0f, 1.0f, kAnim); }
    static void add_scale(ParameterRegistry& p, const char* id, const char* label) {
        p.add_float(id, label, 1.0f, 0.0f, 3.0f, kAnim);
        p.typed_range(0.0f, 32767.0f);
    }
    static void add_offset(ParameterRegistry& p, const char* id, const char* label) {
        p.add_float(id, label, 0.0f, -1.0f, 1.0f, kAnim);
        p.typed_range(-8.0f, 2.0f);
    }
    static void add_saturation(ParameterRegistry& p, const char* id, const char* label, f32 lo = -2.0f, f32 hi = 8.0f) {
        p.add_float(id, label, 1.0f, 0.0f, 3.0f, kAnim);
        p.typed_range(lo, hi);
    }
    static void add_softness(ParameterRegistry& p, const char* id, const char* label) {
        p.add_float(id, label, 1.0f, 0.001f, 3.0f, kAnim);
        p.typed_range(0.001f, 32767.0f);
    }
    static void add_bright_at(ParameterRegistry& p, const char* id, const char* label, f32 def) {
        p.add_float(id, label, def, 0.0f, 1.0f, kAnim);
        p.typed_range(-32767.0f, 32767.0f);
    }
};

// --- Monochrome --------------------------------------------------------------
class Monochrome final : public FxAdjust {
public:
    enum : u32 { kWr = 0, kWg, kWb, kBright, kMix };
    Monochrome() : FxAdjust({"aurea.color.weighted_mono", "Monochrome", "Cor", EffectClass::Neighborhood}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_float("weight_red", "Peso do vermelho", 0.3f, -1.0f, 1.0f, kAnim);
        p.add_float("weight_green", "Peso do verde", 0.5f, -1.0f, 1.0f, kAnim);
        p.add_float("weight_blue", "Peso do azul", 0.2f, -1.0f, 1.0f, kAnim);
        add_scale(p, "brightness", "Brilho");
        add_mix(p);
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        const f32 wr = fin(e.f(kWr), 0.3f), wg = fin(e.f(kWg), 0.5f), wb = fin(e.f(kWb), 0.2f);
        f32 sum = wr + wg + wb;
        if (std::fabs(sum) < 1e-6f) sum = 1.0f;
        u.c[0] = rgb(wr / sum, wg / sum, wb / sum);
        u.p[1] = Vec4{fin(e.f(kBright), 1.0f), fin(e.f(kMix), 0.0f), 0, 0};
        return adjust(ctx, in, u, kMono, "adjust-mono", out);
    }
};

// --- Gamma -------------------------------------------------------------------
class Gamma final : public FxAdjust {
public:
    enum : u32 { kG = 0, kGr, kGg, kGb, kF, kFr, kFg, kFb, kS, kSr, kSg, kSb, kO, kOr, kOg, kOb };
    Gamma() : FxAdjust({"aurea.color.gamma_rgb", "Gamma", "Cor", EffectClass::Neighborhood}) {}
    // Neutro no padrão (como o original); a prévia do catálogo mostra o efeito.
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        v[kG] = ParamValue::scalar(1.6f);
        return true;
    }
    void declare_parameters(ParameterRegistry& p) const override {
        static const char* const ids[4][4] = {
            {"gamma", "gamma_red", "gamma_green", "gamma_blue"},
            {"from_gamma", "from_gamma_red", "from_gamma_green", "from_gamma_blue"},
            {"scale_lights", "scale_lights_red", "scale_lights_green", "scale_lights_blue"},
            {"offset_darks", "offset_darks_red", "offset_darks_green", "offset_darks_blue"}};
        static const char* const labels[4][4] = {
            {"Gama", "Gama do vermelho", "Gama do verde", "Gama do azul"},
            {"Gama de origem", "Origem do vermelho", "Origem do verde", "Origem do azul"},
            {"Escala dos claros", "Escala do vermelho", "Escala do verde", "Escala do azul"},
            {"Clarear escuros", "Escuros do vermelho", "Escuros do verde", "Escuros do azul"}};
        for (u32 g = 0; g < 2; ++g)
            for (u32 i = 0; i < 4; ++i) {
                p.add_float(ids[g][i], labels[g][i], 1.0f, 0.1f, 4.0f, kAnim);
                p.typed_range(0.1f, 10.0f);
            }
        for (u32 i = 0; i < 4; ++i) add_scale(p, ids[2][i], labels[2][i]);
        for (u32 i = 0; i < 4; ++i) add_offset(p, ids[3][i], labels[3][i]);
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        const auto g = [&](u32 i) { return std::clamp(fin(e.f(i), 1.0f), 0.1f, 10.0f); };
        const f32 G = g(kG), F = g(kF), S = fin(e.f(kS), 1.0f), O = fin(e.f(kO), 0.0f);
        u.p[1] = rgb(F * g(kFr) / (G * g(kGr)), F * g(kFg) / (G * g(kGg)), F * g(kFb) / (G * g(kGb)));
        u.p[2] = rgb(S * fin(e.f(kSr), 1.0f), S * fin(e.f(kSg), 1.0f), S * fin(e.f(kSb), 1.0f));
        u.p[3] = rgb(O + fin(e.f(kOr), 0.0f), O + fin(e.f(kOg), 0.0f), O + fin(e.f(kOb), 0.0f));
        return adjust(ctx, in, u, kGamma, "adjust-gamma", out);
    }
};

// --- Tint --------------------------------------------------------------------
class Tint final : public FxAdjust {
public:
    enum : u32 { kLights = 0, kDarks, kSat, kScale, kOffset };
    Tint() : FxAdjust({"aurea.color.tint_lights_darks", "Tint", "Cor", EffectClass::Neighborhood}) {}
    // Neutro no padrão (como o original); a prévia do catálogo mostra o efeito.
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        v[kLights] = ParamValue::color(1.0f, 0.6f, 0.2f, 1.0f);
        v[kDarks] = ParamValue::color(0.0f, 0.02f, 0.15f, 1.0f);
        return true;
    }
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_color("tint_lights", "Cor dos claros", screen(255, 255, 255));
        p.add_color("tint_darks", "Cor dos escuros", screen(0, 0, 0));
        add_saturation(p, "source_saturation", "Saturação da fonte");
        add_scale(p, "scale_lights", "Escala dos claros");
        add_offset(p, "offset_darks", "Clarear escuros");
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        u.c[0] = encoded(e.color(kLights));
        u.c[1] = encoded(e.color(kDarks));
        u.p[1] = Vec4{fin(e.f(kSat), 1.0f), fin(e.f(kScale), 1.0f), fin(e.f(kOffset), 0.0f), 0};
        return adjust(ctx, in, u, kTint, "adjust-tint", out);
    }
};

// --- Invert ------------------------------------------------------------------
class Invert final : public FxAdjust {
public:
    enum : u32 { kLuma = 0, kChroma, kRed, kGreen, kBlue, kAlpha, kRemult, kScale, kLights, kDarks, kOffset, kSat };
    Invert() : FxAdjust({"aurea.color.invert_luma_chroma", "Invert", "Cor", EffectClass::Neighborhood}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_bool("invert_luma", "Inverter luma", true);
        p.add_bool("invert_chroma", "Inverter croma", true);
        p.add_bool("invert_red", "Inverter vermelho", false);
        p.add_bool("invert_green", "Inverter verde", false);
        p.add_bool("invert_blue", "Inverter azul", false);
        p.add_bool("invert_alpha", "Inverter alfa", false);
        p.add_bool("remult_by_alpha", "Multiplicar pelo alfa", false);
        add_scale(p, "scale_lights", "Escala dos claros");
        p.add_color("tint_lights", "Cor dos claros", screen(255, 255, 255));
        p.add_color("tint_darks", "Cor dos escuros", screen(0, 0, 0));
        add_offset(p, "offset_darks", "Clarear escuros");
        add_saturation(p, "saturation", "Saturação");
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        u.p[1] = Vec4{flag(e.b(kLuma)), flag(e.b(kChroma)), fin(e.f(kSat), 1.0f), fin(e.f(kScale), 1.0f)};
        u.p[2] = Vec4{flag(e.b(kRed)), flag(e.b(kGreen)), flag(e.b(kBlue)), flag(e.b(kAlpha))};
        u.p[3] = Vec4{flag(e.b(kRemult)), fin(e.f(kOffset), 0.0f), 0, 0};
        u.c[0] = encoded(e.color(kLights));
        u.c[1] = encoded(e.color(kDarks));
        return adjust(ctx, in, u, kInvert, "adjust-invert", out);
    }
};

// --- DuoTone -----------------------------------------------------------------
class DuoTone final : public FxAdjust {
public:
    enum : u32 { kColor1 = 0, kColor0, kInv, kThresh, kSoft, kMix };
    DuoTone() : FxAdjust({"aurea.color.duotone_soft", "DuoTone", "Cor", EffectClass::Neighborhood}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_color("color1", "Cor dos claros", screen(255, 230, 204));
        p.add_color("color0", "Cor dos escuros", screen(0, 0, 51));
        p.add_bool("invert", "Inverter", false);
        add_bright_at(p, "threshold", "Limiar", 0.5f);
        add_softness(p, "softness", "Suavidade");
        add_mix(p);
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        u.c[0] = encoded(e.color(kColor0));
        u.c[1] = encoded(e.color(kColor1));
        u.p[1] = Vec4{fin(e.f(kThresh), 0.5f), std::max(fin(e.f(kSoft), 1.0f), 0.001f), flag(e.b(kInv)), fin(e.f(kMix), 0.0f)};
        return adjust(ctx, in, u, kDuo, "adjust-duotone", out);
    }
};

// --- TriTone / QuadTone ------------------------------------------------------
/// `n` cores em pontos de brilho; a transição entre vizinhas tem a largura da
/// distância entre elas vezes a suavidade (geral × do par).
class Tones final : public FxAdjust {
public:
    Tones(u32 n, EffectInfo info) : FxAdjust(info), n_(n) {}
    void declare_parameters(ParameterRegistry& p) const override {
        static const char* const color[4] = {"color0", "color1", "color2", "color3"};
        static const char* const colorLabel[4] = {"Cor 0", "Cor 1", "Cor 2", "Cor 3"};
        static const char* const soft[3] = {"softness_01", "softness_12", "softness_23"};
        static const char* const softLabel[3] = {"Suavidade 0-1", "Suavidade 1-2", "Suavidade 2-3"};
        static const char* const at[4] = {"color0_at", "color1_at", "color2_at", "color3_at"};
        static const char* const atLabel[4] = {"Brilho da cor 0", "Brilho da cor 1", "Brilho da cor 2", "Brilho da cor 3"};
        // Ordem da referência: cores da última para a primeira, suavidade geral,
        // pares de trás para a frente, brilhos de trás para a frente, mistura.
        for (u32 i = n_; i-- > 0;) {
            const u32 v = n_ == 3 ? (i == 1 ? 127u : i == 2 ? 255u : 0u) : (i == 1 ? 84u : i == 2 ? 168u : i == 3 ? 255u : 0u);
            p.add_color(color[i], colorLabel[i], screen(v, v, v));
        }
        add_softness(p, "softness", "Suavidade");
        for (u32 i = n_ - 1; i-- > 0;) add_softness(p, soft[i], softLabel[i]);
        for (u32 i = n_; i-- > 0;) add_bright_at(p, at[i], atLabel[i], n_ == 3 ? 0.5f * static_cast<f32>(i) : (i == 3 ? 1.0f : 0.33f * static_cast<f32>(i)));
        add_mix(p);
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        const u32 n = n_;
        // Índices: cores [0, n), suavidade n, pares [n+1, 2n), brilhos [2n, 3n), mistura 3n.
        Vec4 cols[4]{};
        for (u32 i = 0; i < n; ++i) cols[i] = encoded(e.color(n - 1 - i));
        u.c[0] = cols[0]; u.c[1] = cols[1]; u.c[2] = cols[2]; u.p[2] = cols[3];
        const f32 s = std::max(fin(e.f(n), 1.0f), 0.001f);
        f32 at[4]{}, pair[3]{};
        for (u32 i = 0; i + 1 < n; ++i) pair[i] = s * std::max(fin(e.f(2 * n - 1 - i), 1.0f), 0.001f);
        for (u32 i = 0; i < n; ++i) at[i] = fin(e.f(3 * n - 1 - i), 0.0f);
        u.p[3] = Vec4{at[0], at[1], at[2], at[3]};
        u.p[4] = Vec4{pair[0], pair[1], pair[2], static_cast<f32>(n)};
        u.p[1] = Vec4{fin(e.f(3 * n), 0.0f), 0, 0, 0};
        return adjust(ctx, in, u, kTones, "adjust-tones", out);
    }

private:
    u32 n_;
};

// --- Threshold ---------------------------------------------------------------
class Threshold final : public FxAdjust {
public:
    enum : u32 { kThresh = 0, kAdd, kSoft, kRelR, kRelG, kRelB, kSat };
    Threshold() : FxAdjust({"aurea.color.threshold_soft", "Soft Threshold", "Cor", EffectClass::Neighborhood}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_float("threshold", "Limiar", 0.5f, 0.0f, 1.0f, kAnim);
        p.typed_range(0.0f, 32767.0f);
        p.add_color("threshold_add_color", "Somar ao limiar (cor)", screen(0, 0, 0));
        p.add_float("softness", "Suavidade", 0.2f, 0.001f, 1.0f, kAnim);
        static const char* const ids[3] = {"soft_rel_red", "soft_rel_green", "soft_rel_blue"};
        static const char* const labels[3] = {"Suavidade do vermelho", "Suavidade do verde", "Suavidade do azul"};
        for (u32 i = 0; i < 3; ++i) {
            p.add_float(ids[i], labels[i], 1.0f, 0.0f, 3.0f, kAnim);
            p.typed_range(0.0f, 32767.0f);
        }
        add_saturation(p, "saturation", "Saturação", -32767.0f, 32767.0f);
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        const f32 t = fin(e.f(kThresh), 0.5f), s = std::clamp(fin(e.f(kSoft), 0.2f), 0.001f, 1.0f);
        const Vec4 add = encoded(e.color(kAdd));
        u.p[1] = Vec4{t + add.x, t + add.y, t + add.z, fin(e.f(kSat), 1.0f)};
        u.p[2] = rgb(s * fin(e.f(kRelR), 1.0f), s * fin(e.f(kRelG), 1.0f), s * fin(e.f(kRelB), 1.0f));
        return adjust(ctx, in, u, kThreshold, "adjust-threshold", out);
    }
};

// --- Hotspots ----------------------------------------------------------------
const char* const kHotOpacity[] = {"Tudo opaco", "Normal", "Como pré-multiplicado"};

class Hotspots final : public FxAdjust {
public:
    enum : u32 { kBlurIn = 0, kThresh, kAdd, kSat, kBright, kOpacity };
    Hotspots() : FxAdjust({"aurea.light.hotspots_threshold", "Hotspots Threshold", "Luz", EffectClass::Neighborhood}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_float("blur_input", "Desfocar a entrada", 0.0f, 0.0f, 50.0f, kPx, "px");
        p.typed_range(0.0f, 1000.0f);
        p.add_float("threshold", "Limiar", 0.7f, 0.0f, 1.0f, kAnim);
        p.typed_range(0.0f, 32767.0f);
        p.add_color("threshold_add_color", "Somar ao limiar (cor)", screen(0, 0, 0));
        add_saturation(p, "saturation", "Saturação", -32767.0f, 32767.0f);
        add_scale(p, "brightness", "Brilho");
        p.add_enum("opacity", "Opacidade", kHotOpacity, 3, 1);
    }
    f32 input_margin(const EffectEval& e) const noexcept override {
        return std::clamp(fin(e.f(kBlurIn), 0.0f) + 2.0f, 0.0f, 1002.0f);
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        const f32 t = fin(e.f(kThresh), 0.7f);
        const Vec4 add = encoded(e.color(kAdd));
        u.p[1] = Vec4{t + add.x, t + add.y, t + add.z, t};
        u.p[2] = Vec4{fin(e.f(kSat), 1.0f), fin(e.f(kBright), 1.0f), en(e, kOpacity, 3), 0};
        const f32 w = texels(e.f(kBlurIn), in, true);
        if (!(w > 0.0f)) return adjust(ctx, in, u, kHot, "adjust-hotspots", out);
        Levels lv;
        if (Status s = encode(ctx, e, in, 0, lv); !s.ok()) return s;
        LayerImage soft;
        if (Status s = blur(ctx, lv.image[0], w, w, soft); !s.ok()) return s;
        return adjust(ctx, in, u, kHot, "adjust-hotspots", out, &soft);
    }
};

// --- HueSatBright ------------------------------------------------------------
class HueSatBright final : public FxAdjust {
public:
    enum : u32 { kHue = 0, kPreserve, kSat, kBright, kScale, kOffset };
    HueSatBright() : FxAdjust({"aurea.color.hue_sat_bright", "HueSatBright", "Cor", EffectClass::Neighborhood}) {}
    // Neutro no padrão (como o original); a prévia do catálogo mostra o efeito.
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        v[kHue] = ParamValue::scalar(0.25f);
        return true;
    }
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_float("hue_shift", "Girar matiz (voltas)", 0.0f, -1.0f, 1.0f, kAnim);
        p.add_bool("preserve_luma", "Manter luma", false);
        add_saturation(p, "saturation", "Saturação");
        add_scale(p, "brightness", "Brilho");
        p.add_color("scale_colors", "Escala por cor", screen(255, 255, 255));
        add_offset(p, "offset_darks", "Clarear escuros");
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        u.p[1] = Vec4{fin(e.f(kHue), 0.0f), flag(e.b(kPreserve)), fin(e.f(kSat), 1.0f), fin(e.f(kBright), 1.0f)};
        u.p[2] = Vec4{fin(e.f(kOffset), 0.0f), 0, 0, 0};
        u.c[0] = encoded(e.color(kScale));
        return adjust(ctx, in, u, kHsb, "adjust-hsb", out);
    }
};

// --- ClampChroma -------------------------------------------------------------
class ClampChroma final : public FxAdjust {
public:
    enum : u32 { kClampC = 0, kScaleC, kClampL, kScaleL };
    ClampChroma() : FxAdjust({"aurea.color.clamp_chroma", "ClampChroma", "Cor", EffectClass::Neighborhood}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_float("clamp_chroma", "Limite do croma", 0.5f, 0.0f, 1.0f, kAnim);
        add_scale(p, "scale_chroma", "Escala do croma");
        p.add_float("clamp_luma", "Limite do luma", 1.0f, 0.0f, 1.0f, kAnim);
        add_scale(p, "scale_luma", "Escala do luma");
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        u.p[1] = Vec4{std::clamp(fin(e.f(kClampC), 0.5f), 0.0f, 1.0f), fin(e.f(kScaleC), 1.0f),
                      std::clamp(fin(e.f(kClampL), 1.0f), 0.0f, 1.0f), fin(e.f(kScaleL), 1.0f)};
        return adjust(ctx, in, u, kClamp, "adjust-clamp-chroma", out);
    }
};

// --- ChannelSwitcher ---------------------------------------------------------
const char* const kChannelSource[] = {"Vermelho", "Verde", "Azul", "Alfa", "Luma", "1", "0"};

class ChannelSwitcher final : public FxAdjust {
public:
    enum : u32 { kSrc = 0, kScale = 4, kOffset = 8, kPremult = 12, kMix };
    ChannelSwitcher() : FxAdjust({"aurea.color.channel_switcher", "ChannelSwitcher", "Cor", EffectClass::Neighborhood}) {}
    // Neutro no padrão (como o original); a prévia do catálogo mostra o efeito.
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        v[kSrc] = ParamValue::scalar(1.0f); // vermelho vem do verde
        return true;
    }
    void declare_parameters(ParameterRegistry& p) const override {
        static const char* const src[4] = {"red_from", "green_from", "blue_from", "alpha_from"};
        static const char* const srcLabel[4] = {"Vermelho de", "Verde de", "Azul de", "Alfa de"};
        static const char* const scale[4] = {"scale_red", "scale_green", "scale_blue", "scale_alpha"};
        static const char* const scaleLabel[4] = {"Escala do vermelho", "Escala do verde", "Escala do azul", "Escala do alfa"};
        static const char* const off[4] = {"offset_red", "offset_green", "offset_blue", "offset_alpha"};
        static const char* const offLabel[4] = {"Clarear vermelho", "Clarear verde", "Clarear azul", "Clarear alfa"};
        for (u32 i = 0; i < 4; ++i) p.add_enum(src[i], srcLabel[i], kChannelSource, 7, i);
        for (u32 i = 0; i < 4; ++i) {
            p.add_float(scale[i], scaleLabel[i], 1.0f, -2.0f, 3.0f, kAnim);
            p.typed_range(-32767.0f, 32767.0f);
        }
        for (u32 i = 0; i < 4; ++i) {
            p.add_float(off[i], offLabel[i], 0.0f, -1.0f, 1.0f, kAnim);
            p.typed_range(-32767.0f, 32767.0f);
        }
        p.add_bool("output_premult", "Saída pré-multiplicada", false);
        add_mix(p);
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        f32 v[3][4];
        for (u32 i = 0; i < 4; ++i) {
            v[0][i] = en(e, kSrc + i, 7);
            v[1][i] = fin(e.f(kScale + i), 1.0f);
            v[2][i] = fin(e.f(kOffset + i), 0.0f);
        }
        for (u32 k = 0; k < 3; ++k) u.p[1 + k] = Vec4{v[k][0], v[k][1], v[k][2], v[k][3]};
        u.p[4] = Vec4{flag(e.b(kPremult)), fin(e.f(kMix), 0.0f), 0, 0};
        return adjust(ctx, in, u, kSwitch, "adjust-channel-switcher", out);
    }
};

// --- ShowBadColors -----------------------------------------------------------
class ShowBadColors final : public FxAdjust {
public:
    enum : u32 { kMin = 0, kMax, kMinL, kMaxL, kMinC, kMaxC, kMinRgb, kMaxRgb, kHigh, kLow, kMatte, kInvMatte };
    ShowBadColors() : FxAdjust({"aurea.color.show_bad_colors", "ShowBadColors", "Cor", EffectClass::Neighborhood}) {}
    // Neutro no padrão (como o original); a prévia do catálogo mostra o efeito.
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        v[kMinL] = ParamValue::scalar(0.2f);
        v[kMaxL] = ParamValue::scalar(0.8f);
        return true;
    }
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_float("min", "Mínimo", 0.0f, 0.0f, 1.0f, kAnim);
        p.add_float("max", "Máximo", 1.0f, 0.0f, 1.0f, kAnim);
        p.add_float("min_luma", "Luma mínimo", 0.0f, 0.0f, 1.0f, kAnim);
        p.add_float("max_luma", "Luma máximo", 1.0f, 0.0f, 1.0f, kAnim);
        p.add_float("min_chroma", "Croma mínimo", 0.0f, 0.0f, 1.0f, kAnim);
        p.add_float("max_chroma", "Croma máximo", 1.0f, 0.0f, 1.0f, kAnim);
        p.add_color("min_rgb", "Mínimo por canal", screen(0, 0, 0));
        p.add_color("max_rgb", "Máximo por canal", screen(255, 255, 255));
        p.add_color("high_color", "Cor acima", screen(255, 0, 0));
        p.add_color("low_color", "Cor abaixo", screen(0, 0, 255));
        p.add_bool("output_matte", "Mostrar como máscara", false);
        p.add_bool("invert_matte", "Inverter máscara", false);
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        u.p[1] = Vec4{fin(e.f(kMin), 0.0f), fin(e.f(kMax), 1.0f), fin(e.f(kMinL), 0.0f), fin(e.f(kMaxL), 1.0f)};
        u.p[2] = Vec4{fin(e.f(kMinC), 0.0f), fin(e.f(kMaxC), 1.0f), flag(e.b(kMatte)), flag(e.b(kInvMatte))};
        u.c[0] = encoded(e.color(kMinRgb));
        u.c[1] = encoded(e.color(kMaxRgb));
        u.c[2] = encoded(e.color(kHigh));
        u.p[3] = encoded(e.color(kLow));
        return adjust(ctx, in, u, kBad, "adjust-show-bad-colors", out);
    }
};

} // namespace

void register_fx_adjust(EffectRegistry& registry) {
    (void)registry.add(std::make_unique<Monochrome>());
    (void)registry.add(std::make_unique<Gamma>());
    (void)registry.add(std::make_unique<Tint>());
    (void)registry.add(std::make_unique<Invert>());
    (void)registry.add(std::make_unique<DuoTone>());
    (void)registry.add(std::make_unique<Tones>(3u, EffectInfo{"aurea.color.tritone", "TriTone", "Cor", EffectClass::Neighborhood}));
    (void)registry.add(std::make_unique<Tones>(4u, EffectInfo{"aurea.color.quadtone_soft", "QuadTone", "Cor", EffectClass::Neighborhood}));
    (void)registry.add(std::make_unique<Threshold>());
    (void)registry.add(std::make_unique<Hotspots>());
    (void)registry.add(std::make_unique<HueSatBright>());
    (void)registry.add(std::make_unique<ClampChroma>());
    (void)registry.add(std::make_unique<ChannelSwitcher>());
    (void)registry.add(std::make_unique<ShowBadColors>());
}

} // namespace aurea::builtin
