// =============================================================================
//  Lote "Composição": Layer, MathOps, MatteOps, MatteOpsComp, ZComp e EdgeFlash,
//  nos shaders de effects/stylize (fx115_stylize.glsl, modo 18).
//
//  Especificação por COMPORTAMENTO medido no After Effects com a imagem de teste
//  (A) e ela espelhada com os canais trocados (B) (LOTE_COMPOSITE.md).
//   - MathOps: as 17 operações em cor codificada; no modo "Normal" a operação
//     vale também para o alfa (subtrair duas camadas opacas dá transparente);
//   - Layer: os 24 modos de mesclagem (divisões presas em 1/255; matiz, cor e
//     luminosidade com luma 5/8/3);
//   - luzes/escuros/saturação: c·luzes + escuros·(1 − c), saturação em volta da luma.
//  A ordem dos parâmetros de cada efeito é um contrato (projetos e importação).
// =============================================================================
#include "FxBlurBase.hpp"

namespace aurea::builtin {
namespace {
using namespace ae26;
using namespace fx115;
using namespace fxblur;

const char* const kLayerModes[] = {"Normal", "Dissolver", "Multiplicar", "Tela", "Sobrepor", "Luz suave", "Luz forte", "Subexpor cor",
                                    "Superexpor cor", "Escurecer", "Clarear", "Somar", "Subtrair", "Diferença", "Exclusão", "Matiz",
                                    "Saturação", "Croma", "Luminosidade", "Subexposição linear", "Superexposição linear", "Luz linear",
                                    "Luz intensa", "Luz pontual"};
const char* const kMathOps[] = {"Somar", "Subtrair", "Multiplicar", "Dividir", "Tela", "Média", "Sobrepor", "Mínimo", "Máximo", "Diferença",
                                "Xor", "Xor de bits", "E de bits", "Ou de bits", "Resto", "Arredondar", "Rebater"};
const char* const kMatteUse3[] = {"Luma", "Alfa", "Tudo opaco"};
const char* const kMatteUse2[] = {"Luma", "Alfa"};
const char* const kMatteOutput[] = {"Fosco", "RGBA", "RGBA pré-multiplicado", "Fosco pré-multiplicado"};
const char* const kFlashOutput[] = {"Primeiro plano", "Fundo", "Composição"};

class FxComposite : public FxBlur {
public:
    FxComposite(EffectInfo i, ShaderId shader) noexcept : FxBlur(i), shader_(shader) {}
    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        FxBlur::pipelines(out, work);
        out.push_back(PipelineKey::fullscreen(shader_, work));
    }

protected:
    static void amount(ParameterRegistry& p, const char* id, const char* label, f32 def, f32 lo, f32 hi, f32 tlo = -32767.0f, f32 thi = 32767.0f) {
        p.add_float(id, label, def, lo, hi, kAnim);
        p.typed_range(tlo, thi);
    }
    static void tone(ParameterRegistry& p, const char* lightsId, const char* darksId, const char* satId, const char* lightsLabel, const char* darksLabel,
                     const char* satLabel) {
        amount(p, lightsId, lightsLabel, 1.0f, 0.0f, 3.0f);
        amount(p, darksId, darksLabel, 0.0f, -1.0f, 1.0f);
        amount(p, satId, satLabel, 1.0f, 0.0f, 3.0f);
    }
    /// p[0] = (18, 0, 0, opacidade); u_tex1 = outra camada; u_tex2 = imagem auxiliar (fosco suavizado / profundidade).
    Status pass(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, AeUniforms& u, u32 opacity, const LayerImage* other,
                const LayerImage* aux, LayerImage& out) const {
        const Vec2 ls = layer_size(e, in);
        u.p[0] = Vec4{18.0f, 0.0f, 0.0f, static_cast<f32>(opacity)};
        u.p[10] = Vec4{other ? 1.0f : 0.0f, 0.0f, other ? std::max(other->region.w, 1.0f) : ls.x, other ? std::max(other->region.h, 1.0f) : ls.y};
        const PassTexture tex[2] = {PassTexture{other ? other->texture : in.texture, {}, CommonSampler::LinearBorder},
                                    PassTexture{aux ? aux->texture : in.texture, {}, CommonSampler::LinearClamp}};
        return ae_pass(ctx, in, u, shader_, "composite", CommonSampler::LinearClamp, out, tex, 2);
    }
    static Vec4 tone_of(const EffectEval& e, u32 i) noexcept { return Vec4{fin(e.f(i), 1.0f), fin(e.f(i + 1), 0.0f), fin(e.f(i + 2), 1.0f), 0}; }

    const ShaderId shader_; ///< o shader só deste efeito (effects/stylize)
};

// --- MathOps ---------------------------------------------------------------------
class MathOps final : public FxComposite {
public:
    enum : u32 { kSourceB = 0, kOperation, kSwap, kA, kB = kA + 3, kDest = kB + 3, kOpacity = kDest + 3, kMaskUse, kBlurMask, kInvertMask };
    MathOps() : FxComposite({"aurea.composite.math_ops_layers", "MathOps", "Composição", EffectClass::Neighborhood}, ShaderId::effects_stylize_math_ops_frag) {}
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_layer_ref("source_b", "Camada B");
        p.add_enum("operation", "Operação", kMathOps, 17, 0);
        p.add_bool("swap_inputs", "Trocar as entradas", false);
        tone(p, "a_lights", "a_darks", "a_saturation", "Luzes de A", "Escuros de A", "Saturação de A");
        tone(p, "b_lights", "b_darks", "b_saturation", "Luzes de B", "Escuros de B", "Saturação de B");
        tone(p, "dest_lights", "dest_darks", "dest_saturation", "Luzes do resultado", "Escuros do resultado", "Saturação do resultado");
        p.add_enum("opacity", "Opacidade", kOpacityItems, 3, 1);
        p.add_enum("mask_use", "Usar da máscara", kMatteUse2, 2, 0);
        amount(p, "blur_mask", "Desfocar a máscara", 12.0f, 0.0f, 100.0f, 0.0f, 32767.0f);
        p.add_bool("invert_mask", "Inverter a máscara", false);
    }
    i32 input_layer_param() const noexcept override { return kSourceB; }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        const u64 ref = e.value(kSourceB).ref;
        const LayerImage* b = ref ? ctx.layer_input(ref) : nullptr;
        u.p[1] = Vec4{static_cast<f32>(std::min(e.e(kOperation), 16u)), flag(e.b(kSwap)), 0, 0};
        u.p[2] = tone_of(e, kA);
        u.p[3] = tone_of(e, kB);
        u.p[4] = tone_of(e, kDest);
        return pass(ctx, e, in, u, std::min(e.e(kOpacity), 2u), b, nullptr, out);
    }
};

// --- Layer -----------------------------------------------------------------------
class LayerBlend final : public FxComposite {
public:
    enum : u32 { kBackground = 0, kMode, kSwap, kFgOpacity, kFg, kFgHue = kFg + 3, kFgBlur, kBg, kBgHue = kBg + 3, kBgBlur, kRes, kResHue = kRes + 3,
                 kMatteUse, kBlurSubpixel, kSoftBorders, kCompPremult, kOpacity };
    LayerBlend() : FxComposite({"aurea.composite.layer_blend_modes", "Layer", "Composição", EffectClass::Neighborhood}, ShaderId::effects_stylize_layer_blend_frag) {}
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_layer_ref("background", "Camada de fundo");
        p.add_enum("mode", "Modo", kLayerModes, 24, 0);
        p.add_bool("swap_inputs", "Trocar as entradas", false);
        amount(p, "fg_opacity", "Opacidade da frente", 1.0f, 0.0f, 1.0f, 0.0f, 1.0f);
        tone(p, "fg_lights", "fg_darks", "fg_saturation", "Luzes da frente", "Escuros da frente", "Saturação da frente");
        p.add_angle("fg_hue_shift", "Matiz da frente", 0.0f);
        amount(p, "fg_blur", "Desfoque da frente", 0.0f, 0.0f, 100.0f, 0.0f, 32767.0f);
        tone(p, "bg_lights", "bg_darks", "bg_saturation", "Luzes do fundo", "Escuros do fundo", "Saturação do fundo");
        p.add_angle("bg_hue_shift", "Matiz do fundo", 0.0f);
        amount(p, "bg_blur", "Desfoque do fundo", 0.0f, 0.0f, 100.0f, 0.0f, 32767.0f);
        tone(p, "result_lights", "result_darks", "result_saturation", "Luzes do resultado", "Escuros do resultado", "Saturação do resultado");
        p.add_angle("result_hue_shift", "Matiz do resultado", 0.0f);
        p.add_enum("matte_use", "Usar do fosco", kMatteUse3, 3, 1);
        p.add_bool("blur_subpixel", "Subpixel", true);
        amount(p, "soft_borders", "Bordas suaves", 0.0f, 0.0f, 50.0f, 0.0f, 32767.0f);
        p.add_bool("comp_premult", "Compor pré-multiplicado", true);
        p.add_enum("opacity", "Opacidade", kOpacityItems, 3, 1);
    }
    i32 input_layer_param() const noexcept override { return kBackground; }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        const u64 ref = e.value(kBackground).ref;
        const LayerImage* b = ref ? ctx.layer_input(ref) : nullptr;
        u.p[1] = Vec4{static_cast<f32>(std::min(e.e(kMode), 23u)), flag(e.b(kSwap)), std::clamp(fin(e.f(kFgOpacity), 1.0f), 0.0f, 1.0f),
                      static_cast<f32>(std::min(e.e(kMatteUse), 2u))};
        u.p[2] = tone_of(e, kFg);
        u.p[2].w = fin(e.f(kFgHue), 0.0f) * kRad;
        u.p[3] = tone_of(e, kBg);
        u.p[3].w = fin(e.f(kBgHue), 0.0f) * kRad;
        u.p[4] = tone_of(e, kRes);
        u.p[4].w = fin(e.f(kResHue), 0.0f) * kRad;
        return pass(ctx, e, in, u, std::min(e.e(kOpacity), 2u), b, nullptr, out);
    }
};

// --- MatteOps / MatteOpsComp -----------------------------------------------------
class MatteOps final : public FxComposite {
public:
    explicit MatteOps(bool comp)
        : FxComposite({comp ? "aurea.composite.matte_ops_comp" : "aurea.composite.matte_ops_edges", comp ? "MatteOpsComp" : "MatteOps", "Composição",
                       EffectClass::Neighborhood}, ShaderId::effects_stylize_matte_ops_frag), comp_(comp) {}
    void declare_parameters(ParameterRegistry& p) const override {
        if (comp_) p.add_layer_ref("background", "Camada de fundo");
        amount(p, "shrink_grow", "Encolher/crescer", 0.0f, -50.0f, 50.0f);
        amount(p, "edge_softness", "Suavidade da borda", 1.0f, 0.0f, 50.0f, 0.0f, 32767.0f);
        amount(p, "post_blur", "Desfoque depois", 0.0f, 0.0f, 50.0f, 0.0f, 32767.0f);
        p.add_enum("filter", "Filtro", kFilterItems, 3, 1);
        p.add_enum("matte_use", "Usar do fosco", kMatteUse2, 2, 1);
        p.add_bool("invert_matte", "Inverter o fosco", false);
        amount(p, "soft_borders", "Bordas suaves", 0.0f, 0.0f, 50.0f, 0.0f, 32767.0f);
        if (!comp_) p.add_enum("output", "Saída", kMatteOutput, 4, 1);
        amount(p, "noise_amplitude", "Ruído", 0.0f, 0.0f, 1.0f, 0.0f, 32767.0f);
        amount(p, "noise_width", "Largura do ruído", 5.376f, 0.0f, 50.0f, 0.0f, 32767.0f);
        amount(p, "frequency", "Frequência", 100.0f, 1.0f, 1000.0f, 0.0f, 32767.0f);
        amount(p, "frequency_rel_x", "Frequência relativa X", 1.0f, 0.1f, 4.0f, 0.0f, 32767.0f);
        amount(p, "octaves", "Oitavas", 1.0f, 1.0f, 8.0f, 1.0f, 32767.0f);
        amount(p, "seed", "Semente", 0.23f, 0.0f, 1.0f, 0.0f, 32767.0f);
        amount(p, "noise_shift_x", "Deslocar ruído X", 0.0f, -1.0f, 1.0f);
        amount(p, "noise_shift_y", "Deslocar ruído Y", 0.0f, -1.0f, 1.0f);
        p.add_bool("jitter_frames", "Muda a cada quadro", true);
    }
    i32 input_layer_param() const noexcept override { return comp_ ? 0 : -1; }
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        v[comp_ ? 1 : 0] = ParamValue::scalar(-4.0f);
        return true;
    }
    f32 input_margin(const EffectEval& e) const noexcept override {
        const u32 b = comp_ ? 1 : 0;
        return std::clamp(std::abs(fin(e.f(b), 0.0f)) + fin(e.f(b + 1), 1.0f) + fin(e.f(b + 2), 0.0f) + 4.0f, 0.0f, 300.0f);
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        const Vec2 L = layer_size(e, in);
        const u32 b = comp_ ? 1 : 0;
        const LayerImage* bg = nullptr;
        if (comp_) { const u64 ref = e.value(0).ref; bg = ref ? ctx.layer_input(ref) : nullptr; }
        // O fosco suavizado (raio = |encolher| + suavidade) vai em u_tex2; o limiar desloca a borda.
        Levels lv;
        if (Status s = encode(ctx, e, in, 0, lv); !s.ok()) return s;
        const f32 grow = fin(e.f(b), 0.0f), soft = std::max(fin(e.f(b + 1), 1.0f), 0.0f), post = std::max(fin(e.f(b + 2), 0.0f), 0.0f);
        LayerImage smooth;
        const f64 r = (std::abs(grow) + soft + post) * in.texel_scale_x();
        if (Status s = box_blur(ctx, lv.image[0], r, r, std::min(e.e(b + 3), 2u) + 1, smooth); !s.ok()) return s;
        const u32 o = comp_ ? b + 7 : b + 8;
        u.p[1] = Vec4{grow / std::max(std::abs(grow) + soft + post, 1e-3f), static_cast<f32>(std::min(e.e(b + 4), 1u)), flag(e.b(b + 5)),
                      comp_ ? 4.0f : static_cast<f32>(std::min(e.e(b + 7), 3u))};
        u.p[2] = Vec4{fin(e.f(o), 0.0f), L.x / std::max(fin(e.f(o + 2), 100.0f), 0.01f), std::clamp(fin(e.f(o + 4), 1.0f), 1.0f, 8.0f), fin(e.f(o + 5), 0.23f)};
        u.p[3] = Vec4{std::max(fin(e.f(o + 1), 5.376f), 0.0f), fin(e.f(o + 3), 1.0f), e.b(o + 8) ? static_cast<f32>(e.time_frames()) : 0.0f, 0};
        return pass(ctx, e, in, u, 1, bg, &smooth, out);
    }

private:
    bool comp_;
};

// --- ZComp -----------------------------------------------------------------------
class ZComp final : public FxComposite {
public:
    enum : u32 { kSourceB = 0, kDepthA, kDepthB, kAntiAlias, kInvert, kOpacity };
    ZComp() : FxComposite({"aurea.composite.z_comp_depth", "ZComp", "Composição", EffectClass::Neighborhood}, ShaderId::effects_stylize_z_comp_frag) {}
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_layer_ref("source_b", "Camada B");
        p.add_layer_ref("depth_a", "Profundidade de A");
        p.add_layer_ref("depth_b", "Profundidade de B");
        amount(p, "anti_alias", "Suavizar", 0.0f, 0.0f, 1.0f, 0.0f, 32767.0f);
        p.add_bool("invert_z", "Inverter a profundidade", false);
        p.add_enum("opacity", "Opacidade", kOpacityItems, 3, 1);
    }
    i32 input_layer_param() const noexcept override { return kSourceB; }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        const auto get = [&](u32 i) -> const LayerImage* { const u64 r = e.value(i).ref; return r ? ctx.layer_input(r) : nullptr; };
        const LayerImage *b = get(kSourceB), *da = get(kDepthA), *db = get(kDepthB);
        // u_tex1 = B, u_tex2 = profundidade de B, u_tex3 = profundidade de A; sem profundidades, A fica por cima.
        u.p[1] = Vec4{std::max(fin(e.f(kAntiAlias), 0.0f), 0.0f), flag(e.b(kInvert)), da ? 1.0f : 0.0f, db ? 1.0f : 0.0f};
        const Vec2 ls = layer_size(e, in);
        u.p[5] = Vec4{db ? std::max(db->region.w, 1.0f) : ls.x, db ? std::max(db->region.h, 1.0f) : ls.y, da ? std::max(da->region.w, 1.0f) : ls.x,
                      da ? std::max(da->region.h, 1.0f) : ls.y};
        u.p[0] = Vec4{18.0f, 0.0f, 0.0f, static_cast<f32>(std::min(e.e(kOpacity), 2u))};
        u.p[10] = Vec4{b ? 1.0f : 0.0f, 0.0f, b ? std::max(b->region.w, 1.0f) : ls.x, b ? std::max(b->region.h, 1.0f) : ls.y};
        const PassTexture tex[3] = {PassTexture{b ? b->texture : in.texture, {}, CommonSampler::LinearBorder},
                                    PassTexture{db ? db->texture : in.texture, {}, CommonSampler::LinearClamp},
                                    PassTexture{da ? da->texture : in.texture, {}, CommonSampler::LinearClamp}};
        return ae_pass(ctx, in, u, shader_, "zcomp", CommonSampler::LinearClamp, out, tex, 3);
    }
};

// --- EdgeFlash -------------------------------------------------------------------
// A frente acende o fundo perto das bordas dela e vice-versa (brilho = fosco suavizado), depois compõe a frente sobre o fundo.
class EdgeFlash final : public FxComposite {
public:
    enum : u32 { kBackground = 0, kFgAmp, kBgAmp, kWidth, kFg, kBg = kFg + 3, kOutput = kBg + 3, kSubpixel, kCompPremult, kMatteUse, kInvertMatte };
    EdgeFlash() : FxComposite({"aurea.composite.edge_flash_light", "EdgeFlash", "Composição", EffectClass::Neighborhood}, ShaderId::effects_stylize_edge_flash_frag) {}
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_layer_ref("background", "Camada de fundo");
        amount(p, "fg_flash_amp", "Brilho na frente", 0.8f, 0.0f, 4.0f, 0.0f, 32767.0f);
        amount(p, "bg_flash_amp", "Brilho no fundo", 0.8f, 0.0f, 4.0f, 0.0f, 32767.0f);
        amount(p, "flash_width", "Largura do brilho", 21.12f, 0.0f, 200.0f, 0.0f, 32767.0f);
        tone(p, "fg_lights", "fg_darks", "fg_saturation", "Luzes da frente", "Escuros da frente", "Saturação da frente");
        tone(p, "bg_lights", "bg_darks", "bg_saturation", "Luzes do fundo", "Escuros do fundo", "Saturação do fundo");
        p.add_enum("output", "Saída", kFlashOutput, 3, 2);
        p.add_bool("subpixel_widths", "Subpixel", false);
        p.add_bool("comp_premult", "Compor pré-multiplicado", true);
        p.add_enum("matte_use", "Usar do fosco", kMatteUse2, 2, 1);
        p.add_bool("invert_matte", "Inverter o fosco", false);
    }
    i32 input_layer_param() const noexcept override { return kBackground; }
    f32 input_margin(const EffectEval& e) const noexcept override { return std::clamp(fin(e.f(kWidth), 21.0f) * 2.0f, 0.0f, 400.0f); }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        const u64 ref = e.value(kBackground).ref;
        const LayerImage* bg = ref ? ctx.layer_input(ref) : nullptr;
        Levels lv;
        if (Status s = encode(ctx, e, in, 0, lv); !s.ok()) return s;
        LayerImage smooth;
        const f64 r = std::max(fin(e.f(kWidth), 21.12f), 0.0f) * in.texel_scale_x();
        if (Status s = box_blur(ctx, lv.image[0], r, r, 3, smooth); !s.ok()) return s;
        u.p[1] = Vec4{fin(e.f(kFgAmp), 0.8f), fin(e.f(kBgAmp), 0.8f), static_cast<f32>(std::min(e.e(kOutput), 2u)), 0};
        u.p[2] = tone_of(e, kFg);
        u.p[3] = tone_of(e, kBg);
        return pass(ctx, e, in, u, 1, bg, &smooth, out);
    }
};

} // namespace

void register_fx_composite(EffectRegistry& registry) {
    (void)registry.add(std::make_unique<LayerBlend>());
    (void)registry.add(std::make_unique<MathOps>());
    (void)registry.add(std::make_unique<MatteOps>(false));
    (void)registry.add(std::make_unique<MatteOps>(true));
    (void)registry.add(std::make_unique<ZComp>());
    (void)registry.add(std::make_unique<EdgeFlash>());
}

} // namespace aurea::builtin
