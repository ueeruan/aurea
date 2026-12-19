// =============================================================================
//  Lote "Estilizar 4": HalfTone, HalfToneColor, HalfToneRings, ScanLines,
//  ScanLinesMono, Grain e GrainStatic, no shader de estilizar (modo 17).
//
//  Especificação por COMPORTAMENTO medido no After Effects em cinzas planos
//  (25, 50 e 75 %) e na imagem de teste (LOTE_STYLIZE4.md).
//   - meio-tom: grade de período largura ÷ frequência presa ao centro da camada;
//     ponto onde a distância ao centro da célula (em células) < 1,04·(1 − luma) − 0,17,
//     borda com inclinação 5/3·nitidez + 4/3;
//   - linhas: média = luma^gama; forma 1 + clamp(−nitidez·sen(2π·y/P), −1, 1),
//     P = meia largura ÷ frequência, presa ao centro;
//   - grão: ruído próprio do Aurea com as mesmas amplitudes e frequências.
//  A ordem dos parâmetros de cada efeito é um contrato (projetos e importação).
// =============================================================================
#include "FxBlurBase.hpp"

namespace aurea::builtin {
namespace {
using namespace ae26;
using namespace fx115;
using namespace fxblur;

const char* const kDotsItems[] = {"Pretos", "Brancos"};
const char* const kDotColorItems[] = {"CMY", "RGB"};

class FxStylize4 : public FxBlur {
public:
    FxStylize4(EffectInfo i, ShaderId shader) noexcept : FxBlur(i), shader_(shader) {}
    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        FxBlur::pipelines(out, work);
        out.push_back(PipelineKey::fullscreen(shader_, work));
    }

protected:
    static void amount(ParameterRegistry& p, const char* id, const char* label, f32 def, f32 lo, f32 hi, f32 tlo = -32767.0f, f32 thi = 32767.0f) {
        p.add_float(id, label, def, lo, hi, kAnim);
        p.typed_range(tlo, thi);
    }
    /// Fonte suavizada (raio total das caixas) em u_tex2, codificada; p[0] = (17, 0, 0, opacidade).
    Status pass(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, AeUniforms& u, u32 opacity, f32 smoothPx, LayerImage& out) const {
        Levels lv;
        if (Status s = encode(ctx, e, in, 0, lv); !s.ok()) return s;
        LayerImage smooth;
        const f64 r = std::max(smoothPx, 0.0f) * in.texel_scale_x();
        if (Status s = box_blur(ctx, lv.image[0], r, r, 3, smooth); !s.ok()) return s;
        u.p[0] = Vec4{17.0f, 0.0f, 0.0f, static_cast<f32>(opacity)};
        const PassTexture tex[2] = {PassTexture{in.texture, {}, CommonSampler::LinearClamp}, PassTexture{smooth.texture, {}, CommonSampler::LinearClamp}};
        return ae_pass(ctx, in, u, shader_, "stylize4", CommonSampler::LinearClamp, out, tex, 2);
    }
    static f32 sharp_slope(f32 s) noexcept { return 5.0f / 3.0f * std::max(s, 0.0f) + 4.0f / 3.0f; }

private:
    ShaderId shader_; ///< o shader só deste efeito (effects/stylize)
};

// --- HalfTone / HalfToneColor / HalfToneRings ------------------------------------
class HalfTone final : public FxStylize4 {
public:
    enum class V : u32 { Mono = 0, Color, Rings };
    HalfTone(V v, const char* key, const char* name) : FxStylize4({key, name, "Estilizar", EffectClass::Neighborhood}, ShaderId::effects_stylize_halftone_frag), v_(v) {}
    void declare_parameters(ParameterRegistry& p) const override {
        const bool r = v_ == V::Rings;
        if (v_ == V::Color) p.add_enum("dots_color", "Cores dos pontos", kDotColorItems, 2, 0);
        else p.add_enum(r ? "center" : "dots", r ? "Centro" : "Pontos", kDotsItems, 2, 0);
        amount(p, r ? "rings_frequency" : "dots_frequency", "Frequência", r ? 20.0f : 50.0f, 1.0f, 300.0f, 0.01f, 32767.0f);
        p.add_angle(r ? "rings_angle" : "dots_angle", "Ângulo", -30.0f);
        amount(p, r ? "rings_rel_width" : "dots_rel_width", "Largura relativa", 1.0f, 0.1f, 4.0f, 0.01f, 32767.0f);
        amount(p, r ? "rings_sharpness" : "dots_sharpness", "Nitidez", r ? 2.0f : 4.0f, 0.0f, 20.0f, 0.0f, 32767.0f);
        amount(p, r ? "rings_lighten" : "dots_lighten", "Clarear", 0.0f, -1.0f, 1.0f);
        if (r) {
            amount(p, "ring_number", "Anéis", 2.0f, 1.0f, 10.0f, 0.0f, 32767.0f);
            amount(p, "ring_phase", "Fase dos anéis", 0.0f, -1.0f, 1.0f);
        }
        amount(p, "smooth_source", "Suavizar a fonte", 0.0f, 0.0f, 50.0f, 0.0f, 32767.0f);
        if (v_ == V::Color) amount(p, "saturation", "Saturação", 1.0f, 0.0f, 3.0f);
        else {
            p.add_color("color1", "Cor clara", Vec4{1, 1, 1, 1});
            p.add_color("color0", "Cor escura", Vec4{0, 0, 0, 1});
        }
        amount(p, r ? "rings_shift_x" : "dots_shift_x", "Deslocar X", 0.0f, -1.0f, 1.0f);
        amount(p, r ? "rings_shift_y" : "dots_shift_y", "Deslocar Y", 0.0f, -1.0f, 1.0f);
        if (v_ == V::Color) {
            amount(p, "shift_red_x", "Deslocar vermelho X", 0.0f, -1.0f, 1.0f);
            amount(p, "shift_red_y", "Deslocar vermelho Y", 0.5f, -1.0f, 1.0f);
            amount(p, "shift_green_x", "Deslocar verde X", 0.0f, -1.0f, 1.0f);
            amount(p, "shift_green_y", "Deslocar verde Y", 0.0f, -1.0f, 1.0f);
            amount(p, "shift_blue_x", "Deslocar azul X", 0.0f, -1.0f, 1.0f);
            amount(p, "shift_blue_y", "Deslocar azul Y", -0.5f, -1.0f, 1.0f);
        }
        p.add_enum("opacity", "Opacidade", kOpacityItems, 3, 1);
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        const Vec2 L = layer_size(e, in);
        const bool r = v_ == V::Rings;
        u32 i = 0;
        const u32 mode = std::min(e.e(i++), 1u);
        const f32 freq = std::max(fin(e.f(i++), 50.0f), 0.01f), ang = fin(e.f(i++), -30.0f) * kRad, relw = std::max(fin(e.f(i++), 1.0f), 0.01f);
        const f32 sharp = fin(e.f(i++), 4.0f), lighten = fin(e.f(i++), 0.0f);
        f32 rings = 2.0f, phase = 0.0f;
        if (r) { rings = std::max(fin(e.f(i++), 2.0f), 0.0f); phase = fin(e.f(i++), 0.0f); }
        const f32 smooth = fin(e.f(i++), 0.0f);
        Vec4 c1{1, 1, 1, 1}, c0{0, 0, 0, 1};
        f32 sat = 1.0f;
        if (v_ == V::Color) sat = fin(e.f(i++), 1.0f);
        else { c1 = encoded(e.color(i++)); c0 = encoded(e.color(i++)); }
        const f32 sx = fin(e.f(i++), 0.0f), sy = fin(e.f(i++), 0.0f);
        Vec4 shR{}, shG{}, shB{};
        if (v_ == V::Color) {
            shR = Vec4{fin(e.f(i), 0.0f), fin(e.f(i + 1), 0.5f), 0, 0};
            shG = Vec4{fin(e.f(i + 2), 0.0f), fin(e.f(i + 3), 0.0f), 0, 0};
            shB = Vec4{fin(e.f(i + 4), 0.0f), fin(e.f(i + 5), -0.5f), 0, 0};
            i += 6;
        }
        const u32 opacity = std::min(e.e(i), 2u);
        u.p[1] = Vec4{L.x / freq, ang, relw, sharp_slope(sharp)};
        u.p[2] = Vec4{static_cast<f32>(mode), lighten, sx, sy};
        u.p[3] = Vec4{c1.x, c1.y, c1.z, sat};
        u.p[4] = Vec4{c0.x, c0.y, c0.z, static_cast<f32>(v_)};
        u.p[5] = Vec4{shR.x, shR.y, shG.x, shG.y};
        u.p[6] = Vec4{shB.x, shB.y, rings, phase};
        return pass(ctx, e, in, u, opacity, smooth, out);
    }

private:
    V v_;
};

// --- ScanLines / ScanLinesMono ---------------------------------------------------
class ScanLines final : public FxStylize4 {
public:
    explicit ScanLines(bool mono)
        : FxStylize4({mono ? "aurea.stylize.scan_lines_mono" : "aurea.stylize.scan_lines_color", mono ? "ScanLinesMono" : "ScanLines", "Estilizar",
                      EffectClass::Neighborhood}, ShaderId::effects_stylize_scan_lines_frag), mono_(mono) {}
    void declare_parameters(ParameterRegistry& p) const override {
        amount(p, "lines_frequency", "Frequência", 50.0f, 1.0f, 300.0f, 0.01f, 32767.0f);
        amount(p, "lines_sharpness", "Nitidez", 1.0f, 0.0f, 20.0f, 0.0f, 32767.0f);
        p.add_angle("lines_angle", "Ângulo", 0.0f);
        amount(p, "lines_shift", "Deslocar", 0.0f, -1.0f, 1.0f);
        if (!mono_) {
            amount(p, "shift_red", "Deslocar vermelho", 0.0f, -1.0f, 1.0f);
            amount(p, "shift_green", "Deslocar verde", 0.0f, -1.0f, 1.0f);
            amount(p, "shift_blue", "Deslocar azul", 0.0f, -1.0f, 1.0f);
        }
        amount(p, "add_noise", "Ruído", 0.0f, 0.0f, 1.0f, 0.0f, 32767.0f);
        amount(p, "noise_freq_rel", "Frequência do ruído", 1.0f, 0.1f, 10.0f, 0.0f, 32767.0f);
        amount(p, "brightness", "Brilho", 1.0f, 0.0f, 4.0f);
        if (mono_) {
            p.add_color("color1", "Cor clara", Vec4{1, 1, 1, 1});
            p.add_color("color0", "Cor escura", Vec4{0, 0, 0, 1});
        } else p.add_color("scale_color", "Escala da cor", Vec4{1, 1, 1, 1});
        amount(p, "offset", "Deslocamento", 0.0f, -1.0f, 1.0f);
        amount(p, "gamma", "Gama", 1.5f, 0.1f, 5.0f, 0.01f, 32767.0f);
        if (!mono_) amount(p, "saturation", "Saturação", 1.0f, 0.0f, 3.0f);
        amount(p, "smooth_source", "Suavizar a fonte", 0.0f, 0.0f, 50.0f, 0.0f, 32767.0f);
        p.add_enum("opacity", "Opacidade", kOpacityItems, 3, 1);
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        const Vec2 L = layer_size(e, in);
        u32 i = 0;
        const f32 freq = std::max(fin(e.f(i++), 50.0f), 0.01f), sharp = fin(e.f(i++), 1.0f), ang = fin(e.f(i++), 0.0f) * kRad, shift = fin(e.f(i++), 0.0f);
        Vec4 sh{};
        if (!mono_) { sh = Vec4{fin(e.f(i), 0.0f), fin(e.f(i + 1), 0.0f), fin(e.f(i + 2), 0.0f), 0}; i += 3; }
        const f32 noise = fin(e.f(i++), 0.0f), nf = fin(e.f(i++), 1.0f), bright = fin(e.f(i++), 1.0f);
        Vec4 c1{1, 1, 1, 1}, c0{0, 0, 0, 1};
        if (mono_) { c1 = encoded(e.color(i++)); c0 = encoded(e.color(i++)); }
        else c1 = encoded(e.color(i++));
        const f32 offset = fin(e.f(i++), 0.0f), gamma = std::max(fin(e.f(i++), 1.5f), 0.01f);
        f32 sat = 1.0f;
        if (!mono_) sat = fin(e.f(i++), 1.0f);
        const f32 smooth = fin(e.f(i++), 0.0f);
        const u32 opacity = std::min(e.e(i), 2u);
        u.p[1] = Vec4{0.5f * L.x / freq, ang, std::max(sharp, 0.0f), shift};
        u.p[2] = Vec4{sh.x, sh.y, sh.z, flag(mono_)};
        u.p[3] = Vec4{c1.x, c1.y, c1.z, bright};
        u.p[4] = Vec4{c0.x, c0.y, c0.z, offset};
        u.p[5] = Vec4{gamma, sat, noise, nf};
        u.p[6].w = static_cast<f32>(e.time_frames());
        return pass(ctx, e, in, u, opacity, smooth, out);
    }

private:
    bool mono_;
};

// --- Grain / GrainStatic ---------------------------------------------------------
class Grain final : public FxStylize4 {
public:
    explicit Grain(bool full)
        : FxStylize4({full ? "aurea.stylize.grain_film_noise" : "aurea.stylize.grain_static_noise", full ? "Grain" : "GrainStatic", "Estilizar",
                      EffectClass::Neighborhood}, ShaderId::effects_stylize_grain_frag), full_(full) {}
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_color("color_scale", "Escala da cor", Vec4{1, 1, 1, 1});
        amount(p, "color_amplitude", "Grão colorido", 0.1f, 0.0f, 1.0f, 0.0f, 32767.0f);
        if (full_) {
            amount(p, "color_frequency", "Frequência do colorido", 100.0f, 1.0f, 1000.0f, 0.0f, 32767.0f);
            amount(p, "red_freq", "Frequência do vermelho", 1.0f, 0.1f, 4.0f, 0.0f, 32767.0f);
            amount(p, "green_freq", "Frequência do verde", 1.0f, 0.1f, 4.0f, 0.0f, 32767.0f);
            amount(p, "blue_freq", "Frequência do azul", 1.0f, 0.1f, 4.0f, 0.0f, 32767.0f);
            amount(p, "color_octaves", "Oitavas do colorido", 1.0f, 1.0f, 8.0f, 1.0f, 32767.0f);
        }
        amount(p, "bw_amplitude", "Grão cinza", 0.0f, 0.0f, 1.0f, 0.0f, 32767.0f);
        if (full_) {
            amount(p, "bw_frequency", "Frequência do cinza", 100.0f, 1.0f, 1000.0f, 0.0f, 32767.0f);
            amount(p, "bw_octaves", "Oitavas do cinza", 1.0f, 1.0f, 8.0f, 1.0f, 32767.0f);
            amount(p, "seed", "Semente", 0.123f, 0.0f, 1.0f, 0.0f, 32767.0f);
            p.add_bool("jitter_frames", "Muda a cada quadro", true);
        }
    }
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        v[1] = ParamValue::scalar(0.3f);
        return true;
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        const Vec2 L = layer_size(e, in);
        const Vec4 cs = e.color(0);
        u.p[1] = Vec4{cs.x, cs.y, cs.z, fin(e.f(1), 0.1f)};
        if (full_) {
            u.p[2] = Vec4{L.x / std::max(fin(e.f(2), 100.0f), 0.01f), fin(e.f(3), 1.0f), fin(e.f(4), 1.0f), fin(e.f(5), 1.0f)};
            u.p[3] = Vec4{std::clamp(fin(e.f(6), 1.0f), 1.0f, 8.0f), fin(e.f(7), 0.0f), L.x / std::max(fin(e.f(8), 100.0f), 0.01f), std::clamp(fin(e.f(9), 1.0f), 1.0f, 8.0f)};
            u.p[4] = Vec4{fin(e.f(10), 0.123f), e.b(11) ? static_cast<f32>(e.time_frames()) : 0.0f, 0, 0};
        } else {
            u.p[2] = Vec4{1.0f, 1, 1, 1};
            u.p[3] = Vec4{1.0f, fin(e.f(2), 0.0f), 1.0f, 1.0f};
            u.p[4] = Vec4{0.5f, static_cast<f32>(e.time_frames()), 0, 0};
        }
        return pass(ctx, e, in, u, 1, 0.0f, out);
    }

private:
    bool full_;
};

} // namespace

void register_fx_stylize4(EffectRegistry& registry) {
    (void)registry.add(std::make_unique<HalfTone>(HalfTone::V::Mono, "aurea.stylize.halftone_dots_mono", "HalfTone"));
    (void)registry.add(std::make_unique<HalfTone>(HalfTone::V::Color, "aurea.stylize.halftone_dots_color", "HalfToneColor"));
    (void)registry.add(std::make_unique<HalfTone>(HalfTone::V::Rings, "aurea.stylize.halftone_rings", "HalfToneRings"));
    (void)registry.add(std::make_unique<ScanLines>(false));
    (void)registry.add(std::make_unique<ScanLines>(true));
    (void)registry.add(std::make_unique<Grain>(true));
    (void)registry.add(std::make_unique<Grain>(false));
}

} // namespace aurea::builtin
