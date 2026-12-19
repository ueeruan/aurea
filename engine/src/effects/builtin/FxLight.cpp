// =============================================================================
//  Lote "Iluminação 1": Glow (e a base dos outros brilhos do pacote).
//
//  Especificação por COMPORTAMENTO medido no After Effects (LOTE_LIGHT1.md):
//   - limiar: o excesso de cada canal acima do limiar, somado, redistribuído
//     pela cor: L = c · Σ max(cᵢ − tᵢ, 0) / ((1 − t) · Σ cᵢ) (cinza: (v − t)/(1 − t));
//   - o brilho é L desfocado por 3 caixas com raio TOTAL = largura (px) × largura
//     do canal × largura do eixo, borda refletida, na cor codificada;
//   - glow = brilho × cor × desfoque; juntar com a fonte por multiplicar, somar,
//     tela (padrão), diferença ou sobrepor.
//  A ordem dos parâmetros é um contrato (projetos e importação).
// =============================================================================
#include "FxBlurBase.hpp"

namespace aurea::builtin {
namespace {
using namespace ae26;
using namespace fx115;
using namespace fxblur;

const char* const kGlowShow[] = {"Resultado", "Limiar"};
const char* const kGlowCombine[] = {"Multiplicar", "Somar", "Tela", "Diferença", "Sobrepor"};
const char* const kEdgeModes[] = {"Transparente", "Refletir"};

class FxLight : public FxBlur {
public:
    using FxBlur::FxBlur;
    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        FxBlur::pipelines(out, work);
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_stylize_glow_threshold_frag, work)); // os passes seguintes: cada efeito acrescenta os seus
    }

protected:
    static void amount(ParameterRegistry& p, const char* id, const char* label, f32 def, f32 lo, f32 hi, f32 tlo = -32767.0f, f32 thi = 32767.0f) {
        p.add_float(id, label, def, lo, hi, kAnim);
        p.typed_range(tlo, thi);
    }
    /// Limiar (modo 23) → imagem crua codificada pré-multiplicada, para desfocar.
    static Status threshold(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32 t, Vec4 add, f32 fromAlpha, u32 opacity,
                            LayerImage& out, const Vec4* noise = nullptr, u32 kind = 0, f32 extra = 0.0f) {
        AeUniforms u = ae_uniforms(e, in);
        u.p[0] = Vec4{23.0f, 0.0f, 0.0f, static_cast<f32>(opacity)};
        u.p[1] = Vec4{t, fromAlpha, static_cast<f32>(kind), extra};
        u.p[2] = Vec4{add.x, add.y, add.z, 0};
        if (noise) { u.p[3] = noise[0]; u.p[4] = noise[1]; }   // GlowNoise: (amplitude, célula px, Y relativa, oitavas), (deslocamento, semente)
        return ae_pass(ctx, in, u, ShaderId::effects_stylize_glow_threshold_frag, "glow-limiar", CommonSampler::LinearClamp, out);
    }
    /// O desfoque de cada canal (3 caixas, raio total em px), reaproveitado quando as larguras coincidem.
    static Status blur_channels(EffectBuildContext& ctx, const LayerImage& th, const f32 rx[3], const f32 ry[3], LayerImage out[3]) {
        for (u32 c = 0; c < 3; ++c) {
            bool reused = false;
            for (u32 k = 0; k < c && !reused; ++k)
                if (std::fabs(rx[k] - rx[c]) < 1e-4f && std::fabs(ry[k] - ry[c]) < 1e-4f) { out[c] = out[k]; reused = true; }
            if (reused) continue;
            if (Status s = box_blur(ctx, th, rx[c] * th.texel_scale_x(), ry[c] * th.texel_scale_y(), 3, out[c]); !s.ok()) return s;
        }
        return OkStatus;
    }
};

class Glow final : public FxLight {
public:
    enum : u32 { kBackground = 0, kBrightness, kColor, kThreshold, kThresholdAdd, kWidth, kWidthX, kWidthY, kWidthR, kWidthG, kWidthB,
                 kSubpixel, kShow, kCombine, kEdgeMode, kAffectAlpha, kFromAlpha, kUnder, kLightBg, kSourceOpacity, kBgBrightness, kOpacity };
    explicit Glow(bool noise = false)
        : FxLight({noise ? "aurea.light.glow_noise_spread" : "aurea.light.glow_threshold", noise ? "GlowNoise" : "Glow", "Luz", EffectClass::Neighborhood}),
          noise_(noise) {}
    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        FxLight::pipelines(out, work);
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_stylize_glow_background_frag, work));
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_stylize_glow_combine_frag, work));
    }
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_layer_ref("background", "Camada de fundo");
        amount(p, "brightness", "Brilho", 2.0f, 0.0f, 10.0f, 0.0f, 32767.0f);
        p.add_color("color", "Cor", Vec4{1, 1, 1, 1});
        amount(p, "threshold", "Limiar", 0.5f, 0.0f, 1.0f, 0.0f, 1.0f);
        p.add_color("threshold_add_color", "Cor somada ao limiar", Vec4{0, 0, 0, 1});
        amount(p, "glow_width", "Largura do brilho", 96.0f, 0.0f, 500.0f, 0.0f, 32767.0f);
        amount(p, "width_x", "Largura X", 1.0f, 0.0f, 4.0f, 0.0f, 32767.0f);
        amount(p, "width_y", "Largura Y", 1.0f, 0.0f, 4.0f, 0.0f, 32767.0f);
        amount(p, "width_red", "Largura do vermelho", 1.0f, 0.0f, 4.0f, 0.0f, 32767.0f);
        amount(p, "width_green", "Largura do verde", 1.2f, 0.0f, 4.0f, 0.0f, 32767.0f);
        amount(p, "width_blue", "Largura do azul", 1.4f, 0.0f, 4.0f, 0.0f, 32767.0f);
        p.add_bool("subpixel", "Subpixel", true);
        p.add_enum("show", "Mostrar", kGlowShow, 2, 0);
        p.add_enum("combine", "Juntar", kGlowCombine, 5, 2);
        p.add_enum("edge_mode", "Borda", kEdgeModes, 2, 1);
        amount(p, "affect_alpha", "Afetar o alfa", 1.0f, 0.0f, 1.0f, 0.0f, 32767.0f);
        amount(p, "glow_from_alpha", "Brilho do alfa", 0.0f, 0.0f, 1.0f, 0.0f, 1.0f);
        amount(p, "glow_under_source", "Brilho sob a fonte", 0.0f, 0.0f, 1.0f, 0.0f, 1.0f);
        amount(p, "light_background", "Iluminar o fundo", 0.0f, 0.0f, 1.0f, 0.0f, 32767.0f);
        amount(p, "source_opacity", "Opacidade da fonte", 1.0f, 0.0f, 1.0f, 0.0f, 1.0f);
        amount(p, "bg_brightness", "Brilho do fundo", 1.0f, 0.0f, 4.0f, 0.0f, 32767.0f);
        p.add_enum("opacity", "Opacidade", kOpacityItems, 3, 1);
        if (noise_) {
            amount(p, "noise_amplitude", "Amplitude do ruído", 1.0f, 0.0f, 4.0f, 0.0f, 32767.0f);
            amount(p, "noise_frequency", "Frequência do ruído", 40.0f, 1.0f, 200.0f, 0.0f, 32767.0f);
            amount(p, "noise_freq_rel_y", "Frequência Y relativa", 1.0f, 0.1f, 4.0f, 0.0f, 32767.0f);
            amount(p, "noise_octaves", "Oitavas do ruído", 1.0f, 1.0f, 8.0f, 1.0f, 32767.0f);
            amount(p, "noise_seed", "Semente", 0.123f, 0.0f, 1.0f, 0.0f, 32767.0f);
            amount(p, "noise_shift_x", "Deslocar ruído X", 0.0f, -500.0f, 500.0f);
            amount(p, "noise_shift_y", "Deslocar ruído Y", 0.0f, -500.0f, 500.0f);
            amount(p, "spread_speed_x", "Velocidade de espalhar X", 96.0f, -500.0f, 500.0f);
            amount(p, "spread_speed_y", "Velocidade de espalhar Y", 0.0f, -500.0f, 500.0f);
            p.add_bool("jitter_frames", "Muda a cada quadro", true);
        }
    }
    i32 input_layer_param() const noexcept override { return kBackground; }
    f32 input_margin(const EffectEval& e) const noexcept override {
        const f32 w = std::max(fin(e.f(kWidth), 96.0f), 0.0f);
        const f32 c = std::max({fin(e.f(kWidthR), 1.0f), fin(e.f(kWidthG), 1.2f), fin(e.f(kWidthB), 1.4f), 0.0f});
        const f32 a = std::max({fin(e.f(kWidthX), 1.0f), fin(e.f(kWidthY), 1.0f), 0.0f});
        return std::clamp(w * c * a + 2.0f, 0.0f, 2000.0f);
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        const u32 opacity = std::min(e.e(kOpacity), 2u);
        const Vec4 add = e.color(kThresholdAdd);
        LayerImage th;
        Vec4 nz[2]{};
        if (noise_) {
            const u32 n = kOpacity + 1;
            const f64 t = seconds(e);
            nz[0] = Vec4{std::max(fin(e.f(n), 1.0f), 0.0f), layer_size(e, in).x / (2.0f * std::max(fin(e.f(n + 1), 40.0f), 0.5f)),
                             std::max(fin(e.f(n + 2), 1.0f), 0.01f), std::clamp(fin(e.f(n + 3), 1.0f), 1.0f, 8.0f)};
            nz[1] = Vec4{fin(e.f(n + 5), 0.0f) + static_cast<f32>(fin(e.f(n + 7), 96.0f) * t), fin(e.f(n + 6), 0.0f) + static_cast<f32>(fin(e.f(n + 8), 0.0f) * t),
                             fin(e.f(n + 4), 0.123f) + (e.b(n + 9) ? 0.37f * static_cast<f32>(e.time_frames()) : 0.0f), 0};
        }
        if (Status s = threshold(ctx, e, in, std::clamp(fin(e.f(kThreshold), 0.5f), 0.0f, 0.999f), Vec4{fin(add.x, 0), fin(add.y, 0), fin(add.z, 0), 0},
                                 std::clamp(fin(e.f(kFromAlpha), 0.0f), 0.0f, 1.0f), opacity, th); !s.ok()) return s;
        const bool sub = e.b(kSubpixel);
        const f32 w = std::max(fin(e.f(kWidth), 96.0f), 0.0f);
        f32 rx[3], ry[3];
        for (u32 c = 0; c < 3; ++c) {
            f32 r = w * std::max(fin(e.f(kWidthR + c), c == 0 ? 1.0f : c == 1 ? 1.2f : 1.4f), 0.0f);
            if (!sub) r = std::floor(r + 0.5f);
            rx[c] = r * std::max(fin(e.f(kWidthX), 1.0f), 0.0f);
            ry[c] = r * std::max(fin(e.f(kWidthY), 1.0f), 0.0f);
        }
        LayerImage g[3];
        if (e.e(kShow) == 1u) { g[0] = g[1] = g[2] = th; }
        else if (Status s = blur_channels(ctx, th, rx, ry, g); !s.ok()) return s;
        const u64 ref = e.value(kBackground).ref;
        const LayerImage* bg = ref ? ctx.layer_input(ref) : nullptr;
        const Vec2 ls = layer_size(e, in);
        AeUniforms u = ae_uniforms(e, in);
        const Vec4 col = encoded(e.color(kColor));
        u.p[0] = Vec4{24.0f, static_cast<f32>(e.e(kShow) == 1u ? 1 : 0), 0.0f, static_cast<f32>(opacity)};
        u.p[1] = Vec4{col.x * fin(e.f(kBrightness), 2.0f), col.y * fin(e.f(kBrightness), 2.0f), col.z * fin(e.f(kBrightness), 2.0f),
                      static_cast<f32>(std::min(e.e(kCombine), 4u))};
        u.p[2] = Vec4{std::max(fin(e.f(kAffectAlpha), 1.0f), 0.0f), std::clamp(fin(e.f(kUnder), 0.0f), 0.0f, 1.0f),
                      std::clamp(fin(e.f(kSourceOpacity), 1.0f), 0.0f, 1.0f), std::max(fin(e.f(kBgBrightness), 1.0f), 0.0f)};
        u.p[3] = nz[0];   // GlowNoise: o ruído entra no brilho já desfocado
        u.p[4] = nz[1];
        u.p[10] = Vec4{bg ? 1.0f : 0.0f, 0.0f, bg ? std::max(bg->region.w, 1.0f) : ls.x, bg ? std::max(bg->region.h, 1.0f) : ls.y};
        // Os desfoques podem ter saído reduzidos: o passe os lê pelo uv da região de cada um.
        u.p[5] = EffectBuildContext::uv_map(in.region, g[0].region);
        const PassTexture tex[3] = {PassTexture{g[0].texture, {}, CommonSampler::LinearClamp}, PassTexture{g[1].texture, {}, CommonSampler::LinearClamp},
                                    PassTexture{g[2].texture, {}, CommonSampler::LinearClamp}};
        if (!bg) return ae_pass(ctx, in, u, ShaderId::effects_stylize_glow_combine_frag, "glow", CommonSampler::LinearClamp, out, tex, 3);
        // Com fundo: primeiro a fonte (× opacidade) sobre o fundo (× brilho), depois o brilho sobre isso.
        AeUniforms ub = u;
        ub.p[0] = Vec4{25.0f, 0.0f, 0.0f, static_cast<f32>(opacity)};
        LayerImage base;
        const PassTexture texBg[1] = {PassTexture{bg->texture, {}, CommonSampler::LinearBorder}};
        if (Status s = ae_pass(ctx, in, ub, ShaderId::effects_stylize_glow_background_frag, "glow-fundo", CommonSampler::LinearClamp, base, texBg, 1); !s.ok()) return s;
        u.p[0].w = 1.0f;
        u.p[2].z = 1.0f;
        return ae_pass(ctx, base, u, ShaderId::effects_stylize_glow_combine_frag, "glow", CommonSampler::LinearClamp, out, tex, 3);
    }

private:
    bool noise_;
};

// --- GlowDarks: a escuridão (o quanto falta para o limiar) desfocada apaga a fonte ---
class GlowDarks final : public FxLight {
public:
    enum : u32 { kBackground = 0, kDarkness, kThreshold, kSaturation, kWidth, kWidthX, kWidthY, kSubpixel, kFromAlpha, kUnder, kSourceOpacity,
                 kBgBrightness, kShow, kOpacity };
    GlowDarks() : FxLight({"aurea.light.glow_darks_spread", "GlowDarks", "Luz", EffectClass::Neighborhood}) {}
    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        FxLight::pipelines(out, work);
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_stylize_glow_combine_frag, work));
    }
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_layer_ref("background", "Camada de fundo");
        amount(p, "darkness", "Escuridão", 0.5f, 0.0f, 2.0f, 0.0f, 32767.0f);
        amount(p, "threshold", "Limiar", 0.5f, 0.0f, 1.0f, 0.0f, 1.0f);
        amount(p, "glow_saturation", "Saturação", 1.0f, 0.0f, 4.0f, 0.0f, 32767.0f);
        amount(p, "glow_width", "Largura do brilho", 240.0f, 0.0f, 800.0f, 0.0f, 32767.0f);
        amount(p, "width_x", "Largura X", 1.0f, 0.0f, 4.0f, 0.0f, 32767.0f);
        amount(p, "width_y", "Largura Y", 1.0f, 0.0f, 4.0f, 0.0f, 32767.0f);
        p.add_bool("subpixel", "Subpixel", true);
        amount(p, "glow_from_alpha", "Brilho do alfa", 0.0f, 0.0f, 1.0f, 0.0f, 1.0f);
        amount(p, "glow_under_source", "Brilho sob a fonte", 0.0f, 0.0f, 1.0f, 0.0f, 1.0f);
        amount(p, "source_opacity", "Opacidade da fonte", 1.0f, 0.0f, 1.0f, 0.0f, 1.0f);
        amount(p, "bg_brightness", "Brilho do fundo", 1.0f, 0.0f, 4.0f, 0.0f, 32767.0f);
        p.add_enum("show", "Mostrar", kGlowShow, 2, 0);
        p.add_enum("opacity", "Opacidade", kOpacityItems, 3, 1);
    }
    i32 input_layer_param() const noexcept override { return kBackground; }
    f32 input_margin(const EffectEval& e) const noexcept override {
        return std::clamp(std::max(fin(e.f(kWidth), 240.0f), 0.0f) * std::max({fin(e.f(kWidthX), 1.0f), fin(e.f(kWidthY), 1.0f), 0.0f}) + 2.0f, 0.0f, 2000.0f);
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        const u32 opacity = std::min(e.e(kOpacity), 2u);
        LayerImage th;
        if (Status s = threshold(ctx, e, in, std::clamp(fin(e.f(kThreshold), 0.5f), 0.001f, 1.0f), Vec4{}, std::clamp(fin(e.f(kFromAlpha), 0.0f), 0.0f, 1.0f),
                                 opacity, th, nullptr, 1u); !s.ok()) return s;
        f32 r = std::max(fin(e.f(kWidth), 240.0f), 0.0f);
        if (!e.b(kSubpixel)) r = std::floor(r + 0.5f);
        const f32 rx[3] = {r * std::max(fin(e.f(kWidthX), 1.0f), 0.0f), 0, 0}, ry[3] = {r * std::max(fin(e.f(kWidthY), 1.0f), 0.0f), 0, 0};
        const f32 rx3[3] = {rx[0], rx[0], rx[0]}, ry3[3] = {ry[0], ry[0], ry[0]};
        LayerImage g[3];
        const bool show = e.e(kShow) == 1u;
        if (show) g[0] = g[1] = g[2] = th;
        else if (Status s = blur_channels(ctx, th, rx3, ry3, g); !s.ok()) return s;
        AeUniforms u = ae_uniforms(e, in);
        u.p[0] = Vec4{24.0f, show ? 1.0f : 0.0f, show ? 0.0f : 1.0f, static_cast<f32>(opacity)};
        u.p[1] = Vec4{std::max(fin(e.f(kDarkness), 0.5f), 0.0f), 1, 1, 0};
        u.p[2] = Vec4{0, 0, std::clamp(fin(e.f(kSourceOpacity), 1.0f), 0.0f, 1.0f), 1};
        u.p[5] = EffectBuildContext::uv_map(in.region, g[0].region);
        const PassTexture tex[3] = {PassTexture{g[0].texture, {}, CommonSampler::LinearClamp}, PassTexture{g[1].texture, {}, CommonSampler::LinearClamp},
                                    PassTexture{g[2].texture, {}, CommonSampler::LinearClamp}};
        (void)ry; (void)rx;
        return ae_pass(ctx, in, u, ShaderId::effects_stylize_glow_combine_frag, "glow-escuro", CommonSampler::LinearClamp, out, tex, 3);
    }
};

// --- GlowRings: anéis de cor (medido: 5·max(desfoque(W·Wc) − desfoque(W·Wc·(1 − espessura)), 0)) ---
class GlowRings final : public FxLight {
public:
    enum : u32 { kBackground = 0, kBrightness, kColor, kThreshold, kThresholdAdd, kWidth, kWidthX, kWidthY, kWidthR, kWidthG, kWidthB, kSubpixel,
                 kThickR, kThickG, kThickB, kShow, kCombine, kAffectAlpha, kFromAlpha, kUnder, kLightBg, kSourceOpacity, kBgBrightness, kOpacity };
    GlowRings() : FxLight({"aurea.light.glow_rings_color", "GlowRings", "Luz", EffectClass::Neighborhood}) {}
    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        FxLight::pipelines(out, work);
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_stylize_glow_ring_frag, work));
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_stylize_glow_combine_frag, work));
    }
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_layer_ref("background", "Camada de fundo");
        amount(p, "brightness", "Brilho", 1.0f, 0.0f, 10.0f, 0.0f, 32767.0f);
        p.add_color("color", "Cor", Vec4{1, 1, 1, 1});
        amount(p, "threshold", "Limiar", 0.0f, 0.0f, 1.0f, 0.0f, 1.0f);
        p.add_color("threshold_add_color", "Cor somada ao limiar", Vec4{0, 0, 0, 1});
        amount(p, "glow_width", "Largura do brilho", 96.0f, 0.0f, 500.0f, 0.0f, 32767.0f);
        amount(p, "width_x", "Largura X", 1.0f, 0.0f, 4.0f, 0.0f, 32767.0f);
        amount(p, "width_y", "Largura Y", 1.0f, 0.0f, 4.0f, 0.0f, 32767.0f);
        amount(p, "width_red", "Largura do vermelho", 0.5f, 0.0f, 4.0f, 0.0f, 32767.0f);
        amount(p, "width_green", "Largura do verde", 0.75f, 0.0f, 4.0f, 0.0f, 32767.0f);
        amount(p, "width_blue", "Largura do azul", 1.0f, 0.0f, 4.0f, 0.0f, 32767.0f);
        p.add_bool("subpixel", "Subpixel", true);
        amount(p, "thickness_red", "Espessura do vermelho", 0.5f, 0.0f, 1.0f, 0.0f, 1.0f);
        amount(p, "thickness_green", "Espessura do verde", 0.5f, 0.0f, 1.0f, 0.0f, 1.0f);
        amount(p, "thickness_blue", "Espessura do azul", 0.5f, 0.0f, 1.0f, 0.0f, 1.0f);
        p.add_enum("show", "Mostrar", kGlowShow, 2, 0);
        p.add_enum("combine", "Juntar", kGlowCombine, 5, 2);
        amount(p, "affect_alpha", "Afetar o alfa", 1.0f, 0.0f, 1.0f, 0.0f, 32767.0f);
        amount(p, "glow_from_alpha", "Brilho do alfa", 0.0f, 0.0f, 1.0f, 0.0f, 1.0f);
        amount(p, "glow_under_source", "Brilho sob a fonte", 0.0f, 0.0f, 1.0f, 0.0f, 1.0f);
        amount(p, "light_background", "Iluminar o fundo", 0.0f, 0.0f, 1.0f, 0.0f, 32767.0f);
        amount(p, "source_opacity", "Opacidade da fonte", 1.0f, 0.0f, 1.0f, 0.0f, 1.0f);
        amount(p, "bg_brightness", "Brilho do fundo", 1.0f, 0.0f, 4.0f, 0.0f, 32767.0f);
        p.add_enum("opacity", "Opacidade", kOpacityItems, 3, 1);
    }
    i32 input_layer_param() const noexcept override { return kBackground; }
    f32 input_margin(const EffectEval& e) const noexcept override {
        const f32 w = std::max(fin(e.f(kWidth), 96.0f), 0.0f);
        const f32 c = std::max({fin(e.f(kWidthR), 0.5f), fin(e.f(kWidthG), 0.75f), fin(e.f(kWidthB), 1.0f), 0.0f});
        return std::clamp(w * c * std::max({fin(e.f(kWidthX), 1.0f), fin(e.f(kWidthY), 1.0f), 0.0f}) + 2.0f, 0.0f, 2000.0f);
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        const u32 opacity = std::min(e.e(kOpacity), 2u);
        const Vec4 add = e.color(kThresholdAdd);
        LayerImage th;
        if (Status s = threshold(ctx, e, in, std::clamp(fin(e.f(kThreshold), 0.0f), 0.0f, 0.999f), Vec4{fin(add.x, 0), fin(add.y, 0), fin(add.z, 0), 0},
                                 std::clamp(fin(e.f(kFromAlpha), 0.0f), 0.0f, 1.0f), opacity, th); !s.ok()) return s;
        const bool show = e.e(kShow) == 1u;
        LayerImage ring = th;
        if (!show) {
            const bool sub = e.b(kSubpixel);
            const f32 w = std::max(fin(e.f(kWidth), 96.0f), 0.0f), wx = std::max(fin(e.f(kWidthX), 1.0f), 0.0f), wy = std::max(fin(e.f(kWidthY), 1.0f), 0.0f);
            f32 ox[3], oy[3], ix[3], iy[3];
            for (u32 c = 0; c < 3; ++c) {
                f32 r = w * std::max(fin(e.f(kWidthR + c), c == 0 ? 0.5f : c == 1 ? 0.75f : 1.0f), 0.0f);
                if (!sub) r = std::floor(r + 0.5f);
                const f32 k = 1.0f - std::clamp(fin(e.f(kThickR + c), 0.5f), 0.0f, 1.0f);
                ox[c] = r * wx; oy[c] = r * wy; ix[c] = r * k * wx; iy[c] = r * k * wy;
            }
            LayerImage outer[3], inner[3];
            if (Status s = blur_channels(ctx, th, ox, oy, outer); !s.ok()) return s;
            if (Status s = blur_channels(ctx, th, ix, iy, inner); !s.ok()) return s;
            static const char* const kNames[3] = {"glow-anel-r", "glow-anel-g", "glow-anel-b"};
            LayerImage acc = th;
            for (u32 c = 0; c < 3; ++c) {
                AeUniforms ur = ae_uniforms(e, th);
                ur.p[0] = Vec4{26.0f, 0, 0, 1};
                ur.p[1] = Vec4{static_cast<f32>(c), c > 0 ? 1.0f : 0.0f, 0, 0};
                ur.p[5] = EffectBuildContext::uv_map(th.region, outer[c].region);
                const PassTexture rt[3] = {PassTexture{outer[c].texture, {}, CommonSampler::LinearClamp}, PassTexture{inner[c].texture, {}, CommonSampler::LinearClamp},
                                           PassTexture{acc.texture, {}, CommonSampler::NearestClamp}};
                LayerImage next;
                if (Status s = ae_pass(ctx, th, ur, ShaderId::effects_stylize_glow_ring_frag, kNames[c], CommonSampler::LinearClamp, next, rt, 3); !s.ok()) return s;
                acc = next;
            }
            ring = acc;
        }
        AeUniforms u = ae_uniforms(e, in);
        const Vec4 col = encoded(e.color(kColor));
        const f32 b = fin(e.f(kBrightness), 1.0f) * (show ? 1.0f : 5.0f);
        u.p[0] = Vec4{24.0f, show ? 1.0f : 0.0f, 0.0f, static_cast<f32>(opacity)};
        u.p[1] = Vec4{col.x * b, col.y * b, col.z * b, static_cast<f32>(std::min(e.e(kCombine), 4u))};
        u.p[2] = Vec4{std::max(fin(e.f(kAffectAlpha), 1.0f), 0.0f), std::clamp(fin(e.f(kUnder), 0.0f), 0.0f, 1.0f),
                      std::clamp(fin(e.f(kSourceOpacity), 1.0f), 0.0f, 1.0f), std::max(fin(e.f(kBgBrightness), 1.0f), 0.0f)};
        u.p[5] = EffectBuildContext::uv_map(in.region, ring.region);
        const PassTexture tex[3] = {PassTexture{ring.texture, {}, CommonSampler::LinearClamp}, PassTexture{ring.texture, {}, CommonSampler::LinearClamp},
                                    PassTexture{ring.texture, {}, CommonSampler::LinearClamp}};
        return ae_pass(ctx, in, u, ShaderId::effects_stylize_glow_combine_frag, "glow-aneis", CommonSampler::LinearClamp, out, tex, 3);
    }
};

// --- DissolveGlow: dissolução com um clarão (medido) ---------------------------------
// m = clamp((p − (½ − ½/v))·v, 0, 1) (janela de largura 1/velocidade no meio);
// cada lado recebe o Glow por tela com rampa triangular 2·min(p, 1 − p).
const char* const kTransitionDirL[] = {"Sair para o fundo", "Entrar do fundo"};

class DissolveGlow final : public FxLight {
public:
    enum : u32 { kPercent = 0, kDir, kAuto, kSpeed, kBrightness, kThreshold, kColor, kWidth, kWidthX, kWidthY, kWidthR, kWidthG, kWidthB,
                 kFromB, kFromW, kFromT, kFromC, kToB, kToW, kToT, kToC, kOpacity, kBackground };
    DissolveGlow() : FxLight({"aurea.transition.dissolve_glow_flash", "DissolveGlow", "Transição", EffectClass::Neighborhood}) {}
    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        FxLight::pipelines(out, work);
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_stylize_glow_background_frag, work));
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_stylize_glow_ring_frag, work));
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_stylize_dissolve_glow_frag, work));
    }
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_float("dissolve_percent", "Progresso", 0.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.add_enum("transition_dir", "Direção da transição", kTransitionDirL, 2, 0);
        p.add_bool("auto_transition", "Transição automática", false);
        amount(p, "dissolve_speed", "Velocidade da dissolução", 3.0f, 1.0f, 10.0f, 1.0f, 32767.0f);
        amount(p, "glow_brightness", "Brilho", 6.0f, 0.0f, 20.0f, 0.0f, 32767.0f);
        amount(p, "glow_threshold", "Limiar", 0.2f, 0.0f, 1.0f, 0.0f, 1.0f);
        p.add_color("glow_color", "Cor do brilho", Vec4{1, 1, 1, 1});
        amount(p, "glow_width", "Largura do brilho", 96.0f, 0.0f, 500.0f, 0.0f, 32767.0f);
        amount(p, "width_x", "Largura X", 1.0f, 0.0f, 4.0f, 0.0f, 32767.0f);
        amount(p, "width_y", "Largura Y", 1.0f, 0.0f, 4.0f, 0.0f, 32767.0f);
        amount(p, "width_red", "Largura do vermelho", 1.0f, 0.0f, 4.0f, 0.0f, 32767.0f);
        amount(p, "width_green", "Largura do verde", 1.2f, 0.0f, 4.0f, 0.0f, 32767.0f);
        amount(p, "width_blue", "Largura do azul", 1.4f, 0.0f, 4.0f, 0.0f, 32767.0f);
        amount(p, "rel_from_brightness", "Brilho da saída", 1.0f, 0.0f, 4.0f, 0.0f, 32767.0f);
        amount(p, "rel_from_width", "Largura da saída", 1.0f, 0.0f, 4.0f, 0.0f, 32767.0f);
        amount(p, "from_offset_threshold", "Limiar extra da saída", 0.0f, -1.0f, 1.0f);
        p.add_color("rel_from_color", "Cor da saída", Vec4{1, 1, 1, 1});
        amount(p, "rel_to_brightness", "Brilho da entrada", 1.0f, 0.0f, 4.0f, 0.0f, 32767.0f);
        amount(p, "rel_to_width", "Largura da entrada", 1.0f, 0.0f, 4.0f, 0.0f, 32767.0f);
        amount(p, "to_offset_threshold", "Limiar extra da entrada", 0.0f, -1.0f, 1.0f);
        p.add_color("rel_to_color", "Cor da entrada", Vec4{1, 1, 1, 1});
        p.add_enum("opacity", "Opacidade", kOpacityItems, 3, 1);
        p.add_layer_ref("background", "Camada de fundo");
    }
    i32 input_layer_param() const noexcept override { return kBackground; }
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        v[kPercent] = ParamValue::scalar(40);
        return true;
    }
    static f32 progress(const EffectEval& e) noexcept {
        const f32 t = std::clamp(e.b(kAuto) ? fin(e.clipProgress, 0.0f) : fin(e.f(kPercent), 0.0f) * 0.01f, 0.0f, 1.0f);
        return e.e(kDir) == 1 ? 1.0f - t : t;
    }
    bool is_identity(const EffectEval& e) const noexcept override { return progress(e) <= 0.0f; }
    f32 input_margin(const EffectEval& e) const noexcept override {
        const f32 w = std::max(fin(e.f(kWidth), 96.0f), 0.0f) * std::max(fin(e.f(kFromW), 1.0f), fin(e.f(kToW), 1.0f));
        const f32 c = std::max({fin(e.f(kWidthR), 1.0f), fin(e.f(kWidthG), 1.2f), fin(e.f(kWidthB), 1.4f), 0.0f});
        return std::clamp(w * c * std::max({fin(e.f(kWidthX), 1.0f), fin(e.f(kWidthY), 1.0f), 0.0f}) + 2.0f, 0.0f, 2000.0f);
    }
    /// O brilho de um lado: limiar, desfoque por canal e os três canais juntos numa imagem crua.
    Status side_glow(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& src, f32 t, f32 relW, u32 opacity, LayerImage& out) const {
        LayerImage th;
        if (Status s = threshold(ctx, e, src, std::clamp(t, 0.0f, 0.999f), Vec4{}, 0.0f, opacity, th); !s.ok()) return s;
        const f32 w = std::max(fin(e.f(kWidth), 96.0f), 0.0f) * std::max(relW, 0.0f);
        f32 rx[3], ry[3];
        for (u32 c = 0; c < 3; ++c) {
            const f32 r = w * std::max(fin(e.f(kWidthR + c), c == 0 ? 1.0f : c == 1 ? 1.2f : 1.4f), 0.0f);
            rx[c] = r * std::max(fin(e.f(kWidthX), 1.0f), 0.0f);
            ry[c] = r * std::max(fin(e.f(kWidthY), 1.0f), 0.0f);
        }
        LayerImage g[3];
        if (Status s = blur_channels(ctx, th, rx, ry, g); !s.ok()) return s;
        static const char* const kNames[3] = {"dglow-r", "dglow-g", "dglow-b"};
        LayerImage acc = th;
        for (u32 c = 0; c < 3; ++c) {
            AeUniforms ur = ae_uniforms(e, th);
            ur.p[0] = Vec4{26.0f, 0, 0, 1};
            ur.p[1] = Vec4{static_cast<f32>(c), c > 0 ? 1.0f : 0.0f, 1.0f, 0};
            ur.p[5] = EffectBuildContext::uv_map(th.region, g[c].region);
            const PassTexture rt[3] = {PassTexture{g[c].texture, {}, CommonSampler::LinearClamp}, PassTexture{g[c].texture, {}, CommonSampler::LinearClamp},
                                       PassTexture{acc.texture, {}, CommonSampler::NearestClamp}};
            LayerImage next;
            if (Status s = ae_pass(ctx, th, ur, ShaderId::effects_stylize_glow_ring_frag, kNames[c], CommonSampler::LinearClamp, next, rt, 3); !s.ok()) return s;
            acc = next;
        }
        out = acc;
        return OkStatus;
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        const u32 opacity = std::min(e.e(kOpacity), 2u);
        const f32 p = progress(e);
        const f32 v = std::max(fin(e.f(kSpeed), 3.0f), 1.0f);
        const f32 m = std::clamp((p - (0.5f - 0.5f / v)) * v, 0.0f, 1.0f);
        const f32 ramp = 2.0f * std::min(p, 1.0f - p);
        const u64 ref = e.value(kBackground).ref;
        const LayerImage* bg = ref ? ctx.layer_input(ref) : nullptr;
        const Vec2 ls = layer_size(e, in);
        // O fundo no plano da camada (fonte × 0 sobre o fundo × 1).
        AeUniforms ub = ae_uniforms(e, in);
        ub.p[0] = Vec4{25.0f, 0.0f, 0.0f, static_cast<f32>(opacity)};
        ub.p[2] = Vec4{0, 0, 0.0f, 1.0f};
        ub.p[10] = Vec4{bg ? 1.0f : 0.0f, 0.0f, bg ? std::max(bg->region.w, 1.0f) : ls.x, bg ? std::max(bg->region.h, 1.0f) : ls.y};
        LayerImage bgL;
        const PassTexture texBg[1] = {PassTexture{bg ? bg->texture : in.texture, {}, CommonSampler::LinearBorder}};
        if (bg) { if (Status s = ae_pass(ctx, in, ub, ShaderId::effects_stylize_glow_background_frag, "dglow-fundo", CommonSampler::LinearClamp, bgL, texBg, 1); !s.ok()) return s; }
        const f32 t = fin(e.f(kThreshold), 0.2f);
        LayerImage gF, gB;
        if (Status s = side_glow(ctx, e, in, t + fin(e.f(kFromT), 0.0f), fin(e.f(kFromW), 1.0f), opacity, gF); !s.ok()) return s;
        if (bg) { if (Status s = side_glow(ctx, e, bgL, t + fin(e.f(kToT), 0.0f), fin(e.f(kToW), 1.0f), 1u, gB); !s.ok()) return s; }
        const Vec4 gc = encoded(e.color(kColor)), fc = encoded(e.color(kFromC)), tc = encoded(e.color(kToC));
        const f32 b = std::max(fin(e.f(kBrightness), 6.0f), 0.0f) * ramp;
        const f32 bf = b * fin(e.f(kFromB), 1.0f), bt = b * fin(e.f(kToB), 1.0f);
        AeUniforms u = ae_uniforms(e, in);
        u.p[0] = Vec4{27.0f, bg ? 1.0f : 0.0f, 0.0f, static_cast<f32>(opacity)};
        u.p[1] = Vec4{gc.x * fc.x * bf, gc.y * fc.y * bf, gc.z * fc.z * bf, m};
        u.p[2] = Vec4{gc.x * tc.x * bt, gc.y * tc.y * bt, gc.z * tc.z * bt, 0};
        u.p[5] = EffectBuildContext::uv_map(in.region, gF.region);
        const PassTexture tex[3] = {PassTexture{bg ? bgL.texture : in.texture, {}, CommonSampler::LinearClamp},
                                    PassTexture{gF.texture, {}, CommonSampler::LinearClamp},
                                    PassTexture{bg ? gB.texture : gF.texture, {}, CommonSampler::LinearClamp}};
        return ae_pass(ctx, in, u, ShaderId::effects_stylize_dissolve_glow_frag, "dglow", CommonSampler::LinearClamp, out, tex, 3);
    }
};

} // namespace

void register_fx_light(EffectRegistry& r) {
    (void)r.add(std::make_unique<Glow>());
    (void)r.add(std::make_unique<Glow>(true));
    (void)r.add(std::make_unique<GlowDarks>());
    (void)r.add(std::make_unique<GlowRings>());
    (void)r.add(std::make_unique<DissolveGlow>());
}

} // namespace aurea::builtin
