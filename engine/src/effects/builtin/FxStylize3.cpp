// =============================================================================
//  Lote "Estilizar 3": Emboss, EmbossShiny, EmbossDistort, EmbossGlass,
//  Posterize, Diffuse, ZFogLinear e ZFogExponential, no shader de estilizar
//  (fx115_stylize.glsl, modo 16).
//
//  Especificação por COMPORTAMENTO medido no After Effects (LOTE_STYLIZE3.md).
//   - relevo: luz de Lambert; direção = do centro ao ponto da luz, altura da luz
//     0,135 × largura; normal pela inclinação da luma (escala 1,55 × relevo), a luma
//     suavizada pelas caixas do lote de desfoque; a cor da fonte vezes a luz;
//   - posterizar: sem "preservar croma" cada canal vai ao múltiplo do valor mais
//     próximo; com ele, só a luma é quantizada e a croma volta por cima;
//   - neblina: a luma da camada de profundidade entre perto e longe (linear) ou exp(−densidade·z).
//  A ordem dos parâmetros de cada efeito é um contrato (projetos e importação).
// =============================================================================
#include "FxBlurBase.hpp"

namespace aurea::builtin {
namespace {
using namespace ae26;
using namespace fx115;
using namespace fxblur;

const char* const kMatteUseItems[] = {"Luma", "Alfa"};
const char* const kWrap[] = {"Nenhuma", "Repetir", "Refletir"};
const char* const kZType[] = {"Perto = preto", "Perto = branco"};
const char* const kZUse[] = {"Luma", "Alfa"};

class FxStylize3 : public FxBlur {
public:
    FxStylize3(EffectInfo i, ShaderId shader) noexcept : FxBlur(i), shader_(shader) {}
    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        FxBlur::pipelines(out, work);
        out.push_back(PipelineKey::fullscreen(shader_, work));
    }

protected:
    static void amount(ParameterRegistry& p, const char* id, const char* label, f32 def, f32 lo, f32 hi, f32 tlo = -32767.0f, f32 thi = 32767.0f) {
        p.add_float(id, label, def, lo, hi, kAnim);
        p.typed_range(tlo, thi);
    }
    /// p[0] = (16, 0, 0, opacidade); u_tex1 = outra camada (relevo/profundidade); u_tex2 = relevo suavizado (codificado).
    Status pass(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, AeUniforms& u, u32 opacity, const LayerImage* other,
                const LayerImage* smooth, LayerImage& out) const {
        const Vec2 ls = layer_size(e, in);
        u.p[0] = Vec4{16.0f, 0.0f, 0.0f, static_cast<f32>(opacity)};
        u.p[10] = Vec4{other ? 1.0f : 0.0f, 0.0f, other ? std::max(other->region.w, 1.0f) : ls.x, other ? std::max(other->region.h, 1.0f) : ls.y};
        const PassTexture tex[2] = {PassTexture{other ? other->texture : in.texture, {}, CommonSampler::LinearBorder},
                                    PassTexture{smooth ? smooth->texture : in.texture, {}, CommonSampler::LinearClamp}};
        return ae_pass(ctx, in, u, shader_, "stylize3", CommonSampler::LinearClamp, out, tex, 2);
    }

private:
    ShaderId shader_; ///< o shader só deste efeito (effects/stylize)
};

// --- Emboss (e variações) --------------------------------------------------------
class EmbossFx final : public FxStylize3 {
public:
    enum class V : u32 { Plain = 0, Shiny, Distort, Glass };
    EmbossFx(V v, const char* key, const char* name) : FxStylize3({key, name, "Estilizar", EffectClass::Neighborhood}, ShaderId::effects_stylize_emboss_frag), v_(v) {}
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_layer_ref("bumps", "Camada de relevo");
        p.add_point2("light_dir", "Direção da luz", Vec2{0.25f, 0.2593f}, 0.0f, 1.0f, kAnim | kParamRelative);
        p.typed_range(-10.0f, 11.0f);
        amount(p, "brightness", "Brilho", 1.0f, 0.0f, 4.0f);
        p.add_color("light_color", "Cor da luz", Vec4{1, 1, 1, 1});
        amount(p, "bumps_scale", "Escala do relevo", 1.0f, -10.0f, 10.0f);
        amount(p, "bumps_threshold", "Limiar do relevo", 0.0f, 0.0f, 1.0f, 0.0f, 1.0f);
        amount(p, "bumps_smooth", "Suavizar o relevo", v_ == V::Plain ? 0.0f : v_ == V::Shiny ? 2.4f : 24.0f, 0.0f, 100.0f, 0.0f, 32767.0f);
        p.add_bool("subpixel_smooth", "Subpixel", true);
        if (v_ != V::Plain) {
            amount(p, "hilight_brightness", "Brilho do reflexo", v_ == V::Shiny ? 0.8f : 0.5f, 0.0f, 4.0f, 0.0f, 32767.0f);
            amount(p, "hilight_size", "Tamanho do reflexo", 0.5f, 0.0f, 1.0f, 0.0f, 32767.0f);
        }
        if (v_ == V::Distort || v_ == V::Glass) {
            amount(p, "distort_amount", "Distorção", 1.0f, -4.0f, 4.0f);
            p.add_bool("filter", "Filtrar", true);
            p.add_enum("wrap_x", "Borda em X", kWrap, 3, 2);
            p.add_enum("wrap_y", "Borda em Y", kWrap, 3, 2);
        }
        if (v_ == V::Glass) {
            amount(p, "warp_red", "Deformar o vermelho", 0.5f, -4.0f, 4.0f);
            amount(p, "warp_blue", "Deformar o azul", 1.0f, -4.0f, 4.0f);
            amount(p, "steps", "Passos", 5.0f, 1.0f, 32.0f, 1.0f, 32767.0f);
        }
        amount(p, "blur_matte", "Desfocar o fosco", 0.0f, 0.0f, 100.0f, 0.0f, 32767.0f);
        p.add_bool("invert_matte", "Inverter o fosco", false);
        p.add_enum("matte_use", "Usar do fosco", kMatteUseItems, 2, 0);
        p.add_enum("opacity", "Opacidade", kOpacityItems, 3, 1);
    }
    i32 input_layer_param() const noexcept override { return 0; }
    f32 input_margin(const EffectEval& e) const noexcept override { return std::clamp(fin(e.f(6), 0.0f) * 3.0f + 4.0f, 0.0f, 400.0f); }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        const Vec2 L = layer_size(e, in), lp = layer_point(e, in, 1);
        const u64 ref = e.value(0).ref;
        const LayerImage* bumps = ref ? ctx.layer_input(ref) : nullptr;
        const LayerImage& src = bumps ? *bumps : in;
        Levels lv;
        if (Status s = encode(ctx, e, src, 0, lv); !s.ok()) return s;
        LayerImage smooth;
        const f64 r = std::max(fin(e.f(6), 0.0f), 0.0f) * src.texel_scale_x();
        if (Status s = box_blur(ctx, lv.image[0], r, r, 3, smooth); !s.ok()) return s;
        const Vec2 d{lp.x - 0.5f * L.x, lp.y - 0.5f * L.y};
        const f32 h = 0.135f * L.x, n = std::sqrt(d.x * d.x + d.y * d.y + h * h);
        u.p[1] = Vec4{d.x / n, d.y / n, h / n, 1.55f * fin(e.f(4), 1.0f) * L.x / 256.0f};
        const Vec4 c = encoded(e.color(3));
        u.p[2] = Vec4{c.x, c.y, c.z, fin(e.f(2), 1.0f)};
        u32 i = 8;
        f32 hb = 0.0f, hs = 0.5f, dist = 0.0f, wr = 0.0f, wb = 0.0f;
        if (v_ != V::Plain) { hb = fin(e.f(i), 0.5f); hs = fin(e.f(i + 1), 0.5f); i += 2; }
        if (v_ == V::Distort || v_ == V::Glass) {
            dist = fin(e.f(i), 1.0f);
            u.p[11] = Vec4{static_cast<f32>(std::min(e.e(i + 2), 2u)), static_cast<f32>(std::min(e.e(i + 3), 2u)), 0, 0};
            i += 4;
        }
        if (v_ == V::Glass) { wr = fin(e.f(i), 0.5f); wb = fin(e.f(i + 1), 1.0f); i += 3; }
        u.p[3] = Vec4{hb, std::max(hs, 0.01f), dist * 0.05f * L.x, std::max(fin(e.f(5), 0.0f), 0.0f)};
        u.p[4] = Vec4{wr, wb, static_cast<f32>(v_), 0};
        const u32 opacity = std::min(e.e(i + 3), 2u);
        return pass(ctx, e, in, u, opacity, bumps, &smooth, out);
    }

private:
    V v_;
};

// --- Posterize -------------------------------------------------------------------
class Posterize final : public FxStylize3 {
public:
    enum : u32 { kAmount = 0, kChroma, kSmoothEdges, kSmoothSource, kPhase, kPhaseR, kPhaseG, kPhaseB, kScale, kOffset, kSaturation, kOpacity };
    Posterize() : FxStylize3({"aurea.stylize.posterize_levels", "Posterize", "Estilizar", EffectClass::Neighborhood}, ShaderId::effects_stylize_posterize_frag) {}
    void declare_parameters(ParameterRegistry& p) const override {
        amount(p, "amount", "Passo", 0.1f, 0.01f, 1.0f, 0.001f, 32767.0f);
        p.add_bool("preserve_chroma", "Preservar a croma", true);
        amount(p, "smooth_edges", "Suavizar as bordas", 0.1f, 0.0f, 1.0f, 0.0f, 32767.0f);
        amount(p, "smooth_source", "Suavizar a fonte", 1.92f, 0.0f, 50.0f, 0.0f, 32767.0f);
        amount(p, "color_phase", "Fase da cor", 0.0f, -1.0f, 1.0f);
        amount(p, "phase_red", "Fase do vermelho", 0.0f, -1.0f, 1.0f);
        amount(p, "phase_green", "Fase do verde", 0.0f, -1.0f, 1.0f);
        amount(p, "phase_blue", "Fase do azul", 0.0f, -1.0f, 1.0f);
        amount(p, "scale_lights", "Escala das luzes", 1.0f, 0.0f, 3.0f);
        amount(p, "offset_darks", "Clarear escuros", 0.0f, -1.0f, 1.0f);
        amount(p, "saturation", "Saturação", 1.0f, 0.0f, 3.0f);
        p.add_enum("opacity", "Opacidade", kOpacityItems, 3, 1);
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        Levels lv;
        if (Status s = encode(ctx, e, in, 0, lv); !s.ok()) return s;
        LayerImage smooth;
        const f64 r = std::max(fin(e.f(kSmoothSource), 0.0f), 0.0f) * in.texel_scale_x();
        if (Status s = box_blur(ctx, lv.image[0], r, r, 3, smooth); !s.ok()) return s;
        const f32 ph = fin(e.f(kPhase), 0.0f);
        u.p[1] = Vec4{std::max(fin(e.f(kAmount), 0.1f), 1e-3f), flag(e.b(kChroma)), std::max(fin(e.f(kSmoothEdges), 0.0f), 0.0f), 0};
        // Medido: a fase desloca os degraus para baixo (x = v/passo − fase).
        u.p[2] = Vec4{-(ph + fin(e.f(kPhaseR), 0.0f)), -(ph + fin(e.f(kPhaseG), 0.0f)), -(ph + fin(e.f(kPhaseB), 0.0f)), 0};
        u.p[3] = Vec4{fin(e.f(kScale), 1.0f), fin(e.f(kOffset), 0.0f), fin(e.f(kSaturation), 1.0f), 0};
        return pass(ctx, e, in, u, std::min(e.e(kOpacity), 2u), nullptr, &smooth, out);
    }
};

// --- Diffuse ---------------------------------------------------------------------
class DiffuseFx final : public FxStylize3 {
public:
    enum : u32 { kAmount = 0, kRelX, kRelY, kWrapX, kWrapY, kBlurMatte, kInvertMatte, kMatteUse };
    DiffuseFx() : FxStylize3({"aurea.stylize.diffuse_scatter", "Diffuse", "Estilizar", EffectClass::Neighborhood}, ShaderId::effects_stylize_diffuse_frag) {}
    void declare_parameters(ParameterRegistry& p) const override {
        amount(p, "diffuse_amount", "Espalhar", 96.0f, 0.0f, 500.0f, 0.0f, 32767.0f);
        amount(p, "rel_amount_x", "Relativa X", 1.0f, 0.0f, 4.0f);
        amount(p, "rel_amount_y", "Relativa Y", 1.0f, 0.0f, 4.0f);
        p.add_enum("wrap_x", "Borda em X", kWrap, 3, 2);
        p.add_enum("wrap_y", "Borda em Y", kWrap, 3, 2);
        amount(p, "blur_matte", "Desfocar o fosco", 0.0f, 0.0f, 100.0f, 0.0f, 32767.0f);
        p.add_bool("invert_matte", "Inverter o fosco", false);
        p.add_enum("matte_use", "Usar do fosco", kMatteUseItems, 2, 0);
    }
    f32 input_margin(const EffectEval& e) const noexcept override { return std::clamp(fin(e.f(kAmount), 0.0f), 0.0f, 500.0f); }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        const f32 a = std::max(fin(e.f(kAmount), 96.0f), 0.0f);
        u.p[1] = Vec4{a * fin(e.f(kRelX), 1.0f), a * fin(e.f(kRelY), 1.0f), static_cast<f32>(e.time_frames()), 0};
        u.p[11] = Vec4{static_cast<f32>(std::min(e.e(kWrapX), 2u)), static_cast<f32>(std::min(e.e(kWrapY), 2u)), 0, 0};
        return pass(ctx, e, in, u, 1, nullptr, nullptr, out);
    }
};

// --- ZFog ------------------------------------------------------------------------
class ZFog final : public FxStylize3 {
public:
    explicit ZFog(bool linear)
        : FxStylize3({linear ? "aurea.stylize.zfog_linear_depth" : "aurea.stylize.zfog_exponential_depth", linear ? "ZFogLinear" : "ZFogExponential",
                      "Estilizar", EffectClass::Neighborhood}, ShaderId::effects_stylize_z_fog_frag), linear_(linear) {}
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_layer_ref("zbuffer", "Camada de profundidade");
        if (linear_) {
            amount(p, "fog_near", "Perto", 0.0f, 0.0f, 1.0f);
            amount(p, "fog_far", "Longe", 0.8f, 0.0f, 1.0f);
        } else amount(p, "fog_density", "Densidade", 0.7f, 0.0f, 10.0f, 0.0f, 32767.0f);
        p.add_color("fog_color", "Cor da neblina", Vec4{0.2122f, 0.2122f, 0.2122f, 1});
        p.add_enum("z_buffer_type", "Tipo de profundidade", kZType, 2, 1);
        p.add_enum("z_buffer_use", "Usar da profundidade", kZUse, 2, 0);
        if (linear_) p.add_enum("opacity", "Opacidade", kOpacityItems, 3, 1);
    }
    i32 input_layer_param() const noexcept override { return 0; }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        const u64 ref = e.value(0).ref;
        const LayerImage* z = ref ? ctx.layer_input(ref) : nullptr;
        const u32 b = linear_ ? 3 : 2;
        const Vec4 c = encoded(e.color(b));
        u.p[1] = Vec4{linear_ ? fin(e.f(1), 0.0f) : 0.0f, linear_ ? fin(e.f(2), 0.8f) : fin(e.f(1), 0.7f), flag(linear_), static_cast<f32>(std::min(e.e(b + 1), 1u))};
        u.p[2] = Vec4{c.x, c.y, c.z, static_cast<f32>(std::min(e.e(b + 2), 1u))};
        return pass(ctx, e, in, u, linear_ ? std::min(e.e(b + 3), 2u) : 1u, z, nullptr, out);
    }

private:
    bool linear_;
};

} // namespace

void register_fx_stylize3(EffectRegistry& registry) {
    (void)registry.add(std::make_unique<EmbossFx>(EmbossFx::V::Plain, "aurea.stylize.emboss_relief_light", "Emboss"));
    (void)registry.add(std::make_unique<EmbossFx>(EmbossFx::V::Shiny, "aurea.stylize.emboss_shiny_relief", "EmbossShiny"));
    (void)registry.add(std::make_unique<EmbossFx>(EmbossFx::V::Distort, "aurea.stylize.emboss_distort_relief", "EmbossDistort"));
    (void)registry.add(std::make_unique<EmbossFx>(EmbossFx::V::Glass, "aurea.stylize.emboss_glass_relief", "EmbossGlass"));
    (void)registry.add(std::make_unique<Posterize>());
    (void)registry.add(std::make_unique<DiffuseFx>());
    (void)registry.add(std::make_unique<ZFog>(true));
    (void)registry.add(std::make_unique<ZFog>(false));
}

} // namespace aurea::builtin
