// =============================================================================
//  Aurea / effects / builtin / AeToneEffects.cpp
//
//  Lote "AE 2026", terceira leva, cor e desfoque: Níveis automáticos, Contraste
//  automático, Cor automática, Equalizar (ae_auto_stats.frag + ae_auto_apply.frag),
//  Sombras e realces (ae_shadow_highlight.frag), Equilíbrio por faixa tonal e
//  Supressor de vazamento avançado (ae_tone_balance.frag), Desfoque guiado
//  (ae_compound_blur.frag) e Poeira e riscos (ae_dust.frag).
//
//  Os ajustes automáticos medem o quadro NA GPU, no mesmo quadro: amostra 64x64
//  → distribuição em 256 níveis → pontos de corte. Nada volta para a CPU e o
//  export dá a mesma conta da prévia.
//
//  Parâmetros: os do efeito equivalente do After Effects (documentação
//  pública); a ordem é contrato (só acrescentar no fim).
// =============================================================================
#include "AeEffects2026.hpp"

namespace aurea::builtin::ae26 {
namespace {

constexpr u16 kAnimPct = kParamAnimatable | kParamPercent;
constexpr u16 kAnimPx = kParamAnimatable | kParamPixels;

FGTexture stats_pass(EffectBuildContext& ctx, const char* name, FGTexture from, CommonSampler sampler, AeUniforms& u,
                     u32 op, u32 w, u32 h) {
    u.p[11].w = static_cast<f32>(op);
    const FGTexture t = ctx.texture(name, w, h);
    const PassTexture tex[1] = {PassTexture{from, {}, sampler}};
    return ctx.fullscreen_pass(name, PassStage::Effects, t, ShaderId::effects_ae_auto_stats_frag, tex, 1, &u, sizeof(u))
            == kInvalidIndex ? FGTexture{} : t;
}

void push_blur(std::vector<PipelineKey>& out, SurfaceFormat work) {
    out.push_back(PipelineKey::fullscreen(ShaderId::effects_gaussian_blur_frag, work));
    out.push_back(PipelineKey::fullscreen(ShaderId::effects_downsample_frag, work));
}

struct FrameStats { FGTexture levels{}, points{}; bool ok = false; };

/// Distribuição (256x2) e pontos (4x1) da entrada. `black`/`white`: frações.
FrameStats frame_stats(EffectBuildContext& ctx, const LayerImage& input, AeUniforms u, f32 black, f32 white) {
    FrameStats s;
    u.p[0] = Vec4{black, white, 0, 0};
    const FGTexture small = stats_pass(ctx, "ae-auto-amostra", input.texture, CommonSampler::NearestClamp, u, 0, 64, 64);
    if (!small.valid()) return s;
    s.levels = stats_pass(ctx, "ae-auto-niveis", small, CommonSampler::NearestClamp, u, 1, 256, 2);
    if (!s.levels.valid()) return s;
    s.points = stats_pass(ctx, "ae-auto-pontos", s.levels, CommonSampler::NearestClamp, u, 2, 4, 1);
    s.ok = s.points.valid();
    return s;
}

// -----------------------------------------------------------------------------
// Níveis, contraste e cor automáticos; equalizar
// -----------------------------------------------------------------------------
class AutoTone : public Effect {
public:
    enum : u32 { kBlackClip = 0, kWhiteClip, kBlend, kSnap };
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_float("black_clip", "Corte do preto", 0.1f, 0.0f, 10.0f, kAnimPct, "%");
        p.set_step(p.count() - 1, 0.05f);
        p.add_float("white_clip", "Corte do branco", 0.1f, 0.0f, 10.0f, kAnimPct, "%");
        p.set_step(p.count() - 1, 0.05f);
        p.add_float("blend", "Misturar com o original", 0.0f, 0.0f, 100.0f, kAnimPct, "%");
    }
    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_ae_auto_stats_frag, work));
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_ae_auto_apply_frag, work));
    }
    bool needs_full_input() const noexcept override { return true; }
    bool is_identity(const EffectEval& e) const noexcept override { return pct(e, kBlend) >= 0.9999f; }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& input, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, input);
        Vec4 clip{pct(e, kBlackClip, 0.0f, 0.1f), pct(e, kWhiteClip, 0.0f, 0.1f), 0, 0};
        settings(e, clip, u.p[1]);
        const FrameStats s = frame_stats(ctx, input, u, clip.x, clip.y);
        if (!s.ok) return Errc::PipelineCompileFailed;
        const PassTexture extra[2] = {PassTexture{s.levels, {}, CommonSampler::NearestClamp},
                                      PassTexture{s.points, {}, CommonSampler::NearestClamp}};
        return ae_pass(ctx, input, u, ShaderId::effects_ae_auto_apply_frag, "ae-auto", CommonSampler::LinearClamp, out,
                       extra, 2);
    }

protected:
    [[nodiscard]] virtual u32 mode() const noexcept = 0;
    virtual void settings(const EffectEval& e, Vec4&, Vec4& apply) const noexcept {
        apply = Vec4{static_cast<f32>(mode()), 1.0f - pct(e, kBlend), 0, 0};
    }
};

class AutoLevels final : public AutoTone {
public:
    const EffectInfo& info() const noexcept override {
        static const EffectInfo i{"aurea.color.auto_levels", "Níveis automáticos", "Cor", EffectClass::Neighborhood};
        return i;
    }
protected:
    u32 mode() const noexcept override { return 0; }
};

class AutoContrast final : public AutoTone {
public:
    const EffectInfo& info() const noexcept override {
        static const EffectInfo i{"aurea.color.auto_contrast", "Contraste automático", "Cor", EffectClass::Neighborhood};
        return i;
    }
protected:
    u32 mode() const noexcept override { return 1; }
};

class AutoColor final : public AutoTone {
public:
    const EffectInfo& info() const noexcept override {
        static const EffectInfo i{"aurea.color.auto_color", "Cor automática", "Cor", EffectClass::Neighborhood};
        return i;
    }
    void declare_parameters(ParameterRegistry& p) const override {
        AutoTone::declare_parameters(p);
        p.add_bool("snap_neutral", "Ajustar meios-tons neutros", true);
    }
protected:
    u32 mode() const noexcept override { return 2; }
    void settings(const EffectEval& e, Vec4& clip, Vec4& apply) const noexcept override {
        AutoTone::settings(e, clip, apply);
        apply.z = flag(e.b(kSnap));
    }
};

class Equalize final : public AutoTone {
public:
    enum : u32 { kKind = 0, kAmount };
    const EffectInfo& info() const noexcept override {
        static const EffectInfo i{"aurea.color.equalize", "Equalizar tons", "Cor", EffectClass::Neighborhood};
        return i;
    }
    void declare_parameters(ParameterRegistry& p) const override {
        static const char* const kKinds[] = {"RGB", "Brilho", "Brilho por canal"};
        p.add_enum("equalize", "Equalizar", kKinds, 3, 2);
        p.add_float("amount", "Quantidade", 100.0f, 0.0f, 100.0f, kAnimPct, "%");
    }
    bool is_identity(const EffectEval& e) const noexcept override { return pct(e, kAmount) < 1e-4f; }
protected:
    u32 mode() const noexcept override { return 3; }
    void settings(const EffectEval& e, Vec4& clip, Vec4& apply) const noexcept override {
        clip = Vec4{};
        apply = Vec4{3.0f, pct(e, kAmount), 0.0f, en(e, kKind, 3)};
    }
};

// -----------------------------------------------------------------------------
// Sombras e realces
// -----------------------------------------------------------------------------
class ShadowHighlight final : public Effect {
public:
    enum : u32 { kAuto = 0, kShadows, kHighlights, kShadowWidth, kShadowRadius, kHighlightWidth, kHighlightRadius,
                 kColor, kMidContrast, kBlackClip, kWhiteClip, kBlend };
    const EffectInfo& info() const noexcept override {
        static const EffectInfo i{"aurea.color.shadow_highlight", "Sombras e realces", "Cor", EffectClass::Neighborhood};
        return i;
    }
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_bool("auto", "Quantidade automática", false);
        p.add_float("shadow_amount", "Clarear sombras", 50.0f, 0.0f, 100.0f, kAnimPct, "%");
        p.set_enabled_by(kShadows, kAuto, 2);
        p.add_float("highlight_amount", "Escurecer realces", 0.0f, 0.0f, 100.0f, kAnimPct, "%");
        p.set_enabled_by(kHighlights, kAuto, 2);
        p.add_float("shadow_width", "Largura tonal das sombras", 50.0f, 0.0f, 100.0f, kAnimPct, "%");
        p.add_float("shadow_radius", "Raio das sombras", 30.0f, 0.0f, 200.0f, kAnimPx, "px");
        p.typed_range(0.0f, 1000.0f);
        p.add_float("highlight_width", "Largura tonal dos realces", 50.0f, 0.0f, 100.0f, kAnimPct, "%");
        p.add_float("highlight_radius", "Raio dos realces", 30.0f, 0.0f, 200.0f, kAnimPx, "px");
        p.typed_range(0.0f, 1000.0f);
        p.add_float("color_correction", "Correção de cor", 20.0f, -100.0f, 100.0f, kAnimPct, "%");
        p.add_float("midtone_contrast", "Contraste dos meios-tons", 0.0f, -100.0f, 100.0f, kAnimPct, "%");
        p.add_float("black_clip", "Corte do preto", 0.0f, 0.0f, 10.0f, kAnimPct, "%");
        p.set_step(kBlackClip, 0.05f);
        p.add_float("white_clip", "Corte do branco", 0.0f, 0.0f, 10.0f, kAnimPct, "%");
        p.set_step(kWhiteClip, 0.05f);
        p.add_float("blend", "Misturar com o original", 0.0f, 0.0f, 100.0f, kAnimPct, "%");
        p.add_section("details", "Mais opções", {kShadowWidth, kShadowRadius, kHighlightWidth, kHighlightRadius, kColor,
                                                 kMidContrast, kBlackClip, kWhiteClip}, kInvalidIndex, false);
    }
    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_ae_shadow_highlight_frag, work));
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_ae_auto_stats_frag, work));
        push_blur(out, work);
    }
    bool needs_full_input() const noexcept override { return true; }
    f32 input_margin(const EffectEval& e) const noexcept override { return 3.0f * std::max(sigma(e, kShadowRadius), sigma(e, kHighlightRadius)); }
    bool is_identity(const EffectEval& e) const noexcept override {
        return pct(e, kBlend) >= 0.9999f
            || (!e.b(kAuto) && pct(e, kShadows) < 1e-4f && pct(e, kHighlights) < 1e-4f && std::fabs(pct(e, kMidContrast, -1.0f)) < 1e-4f
                && pct(e, kBlackClip) <= 0.0f && pct(e, kWhiteClip) <= 0.0f);
    }
    // Só a ficha do catálogo: a cartela é quase preta e o padrão mal aparece.
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        v[kShadows] = ParamValue::scalar(100.0f);
        v[kHighlights] = ParamValue::scalar(60.0f);
        v[kShadowWidth] = ParamValue::scalar(90.0f);
        v[kShadowRadius] = v[kHighlightRadius] = ParamValue::scalar(6.0f);
        v[kColor] = ParamValue::scalar(60.0f);
        return true;
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& input, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, input);
        const f32 black = pct(e, kBlackClip, 0.0f, 0.1f), white = pct(e, kWhiteClip, 0.0f, 0.1f);
        const bool cuts = black > 0.0f || white > 0.0f;
        FGTexture points = input.texture;   // não é lida sem automático nem cortes
        if (cuts || e.b(kAuto)) {
            const FrameStats s = frame_stats(ctx, input, u, black, white);
            if (!s.ok) return Errc::PipelineCompileFailed;
            points = s.points;
        }
        LayerImage nearS = input, nearH = input;
        const f32 ss = sigma(e, kShadowRadius), sh = sigma(e, kHighlightRadius);
        if (const Status s = blurred(ctx, input, ss, nearS); !s.ok()) return s;
        if (std::fabs(ss - sh) < 1e-3f) nearH = nearS;
        else if (const Status s = blurred(ctx, input, sh, nearH); !s.ok()) return s;
        u.p[1] = Vec4{pct(e, kShadows), pct(e, kHighlights), flag(e.b(kAuto)), pct(e, kBlend)};
        u.p[2] = Vec4{pct(e, kShadowWidth), pct(e, kHighlightWidth), pct(e, kColor, -1.0f), pct(e, kMidContrast, -1.0f)};
        u.p[3] = Vec4{flag(cuts), 0, 0, 0};
        const PassTexture extra[3] = {PassTexture{nearS.texture, {}, CommonSampler::LinearClamp},
                                      PassTexture{nearH.texture, {}, CommonSampler::LinearClamp},
                                      PassTexture{points, {}, CommonSampler::NearestClamp}};
        return ae_pass(ctx, input, u, ShaderId::effects_ae_shadow_highlight_frag, "ae-sombras-realces",
                       CommonSampler::LinearClamp, out, extra, 3);
    }

private:
    static f32 sigma(const EffectEval& e, u32 i) noexcept { return 0.5f * clampf(e.f(i), 0.0f, 1000.0f, 30.0f); }
    static Status blurred(EffectBuildContext& ctx, const LayerImage& input, f32 s, LayerImage& out) {
        if (s * input.texel_scale_x() < 0.2f) { out = input; return OkStatus; }
        BlurRequest r;
        r.sigmaX = r.sigmaY = s;
        r.repeatEdges = true;
        r.outRegion = input.region;
        r.label = "ae-vizinhanca";
        r.maxSigmaTexels = 4.0f;
        return build_gaussian(ctx, input, r, out);
    }
};

// -----------------------------------------------------------------------------
// ae_tone_balance.frag
// -----------------------------------------------------------------------------
class ToneBalance final : public Effect {
public:
    enum : u32 { kFirst = 0, kPreserve = 9 };
    const EffectInfo& info() const noexcept override {
        static const EffectInfo i{"aurea.color.tone_balance", "Equilíbrio por faixa tonal", "Cor", EffectClass::Neighborhood};
        return i;
    }
    void declare_parameters(ParameterRegistry& p) const override {
        static const char* const kIds[9] = {"shadow_red", "shadow_green", "shadow_blue", "midtone_red", "midtone_green",
                                            "midtone_blue", "highlight_red", "highlight_green", "highlight_blue"};
        static const char* const kNames[9] = {"Sombras: vermelho", "Sombras: verde", "Sombras: azul",
                                              "Meios-tons: vermelho", "Meios-tons: verde", "Meios-tons: azul",
                                              "Realces: vermelho", "Realces: verde", "Realces: azul"};
        for (u32 i = 0; i < 9; ++i) p.add_float(kIds[i], kNames[i], 0.0f, -100.0f, 100.0f, kParamAnimatable);
        p.add_bool("preserve_luminosity", "Preservar luminosidade", false);
        p.add_section("shadows", "Sombras", {0, 1, 2});
        p.add_section("midtones", "Meios-tons", {3, 4, 5});
        p.add_section("highlights", "Realces", {6, 7, 8});
    }
    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_ae_tone_balance_frag, work));
    }
    bool is_identity(const EffectEval& e) const noexcept override {
        for (u32 i = 0; i < 9; ++i) if (std::fabs(pct(e, i, -1.0f)) > 1e-5f) return false;
        return true;
    }
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        v[0] = ParamValue::scalar(-45.0f);
        v[2] = ParamValue::scalar(60.0f);
        v[6] = ParamValue::scalar(55.0f);
        v[8] = ParamValue::scalar(-50.0f);
        return true;
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& input, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, input);
        for (u32 i = 0; i < 3; ++i)
            u.p[i] = Vec4{pct(e, 3 * i, -1.0f), pct(e, 3 * i + 1, -1.0f), pct(e, 3 * i + 2, -1.0f), 0.0f};
        u.p[3].x = flag(e.b(kPreserve));
        return ae_pass(ctx, input, u, ShaderId::effects_ae_tone_balance_frag, "ae-equilibrio", CommonSampler::LinearClamp, out);
    }
};

class SpillAdvanced final : public Effect {
public:
    enum : u32 { kMethod = 0, kSuppression, kKey, kTolerance, kDesaturate, kRange, kColorFix, kLumaFix };
    const EffectInfo& info() const noexcept override {
        static const EffectInfo i{"aurea.key.spill_advanced", "Supressor de vazamento avançado", "Recorte", EffectClass::Neighborhood};
        return i;
    }
    void declare_parameters(ParameterRegistry& p) const override {
        static const char* const kMethods[] = {"Padrão", "Ultra"};
        p.add_enum("method", "Método", kMethods, 2, 0);
        p.add_float("suppression", "Supressão", 100.0f, 0.0f, 100.0f, kAnimPct, "%");
        p.add_color("key_color", "Cor da chave", Vec4{0.0f, 0.6f, 0.05f, 1.0f});
        p.add_float("tolerance", "Tolerância", 0.0f, 0.0f, 100.0f, kAnimPct, "%");
        p.add_float("desaturate", "Dessaturar", 25.0f, 0.0f, 100.0f, kAnimPct, "%");
        p.add_float("spill_range", "Alcance do vazamento", 50.0f, 0.0f, 100.0f, kAnimPct, "%");
        p.add_float("color_correction", "Correção da cor", 50.0f, 0.0f, 100.0f, kAnimPct, "%");
        p.add_float("luma_correction", "Correção do brilho", 50.0f, 0.0f, 100.0f, kAnimPct, "%");
        for (u32 i = kTolerance; i <= kLumaFix; ++i) p.set_enabled_by(i, kMethod, 2);
        p.add_section("ultra", "Ajustes do Ultra", {kTolerance, kDesaturate, kRange, kColorFix, kLumaFix});
    }
    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_ae_tone_balance_frag, work));
    }
    bool is_identity(const EffectEval& e) const noexcept override { return pct(e, kSuppression) < 1e-4f; }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& input, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, input);
        u.p[0] = Vec4{en(e, kMethod, 2), pct(e, kSuppression), pct(e, kTolerance), pct(e, kDesaturate)};
        u.p[1] = Vec4{pct(e, kRange), pct(e, kColorFix), pct(e, kLumaFix), 0.0f};
        u.p[11].w = 1.0f;
        u.c[0] = e.color(kKey);
        return ae_pass(ctx, input, u, ShaderId::effects_ae_tone_balance_frag, "ae-vazamento", CommonSampler::LinearClamp, out);
    }
};

// -----------------------------------------------------------------------------
// Desfoque guiado
// -----------------------------------------------------------------------------
class CompoundBlur final : public Effect {
public:
    enum : u32 { kLayer = 0, kMaximum, kStretch, kInvert };
    const EffectInfo& info() const noexcept override {
        static const EffectInfo i{"aurea.blur.compound", "Desfoque guiado", "Desfoque", EffectClass::Neighborhood};
        return i;
    }
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_layer_ref("blur_layer", "Camada do desfoque");
        p.set_tip(kLayer, "Sem camada escolhida, vale o brilho desta mesma.");
        p.add_float("maximum", "Desfoque máximo", 20.0f, 0.0f, 200.0f, kAnimPx, "px");
        p.typed_range(0.0f, 2000.0f);
        p.add_bool("stretch", "Esticar o mapa para caber", true);
        p.add_bool("invert", "Inverter desfoque", false);
    }
    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_ae_compound_blur_frag, work));
        push_blur(out, work);
    }
    i32 input_layer_param() const noexcept override { return static_cast<i32>(kLayer); }
    f32 input_margin(const EffectEval& e) const noexcept override { return 1.5f * maximum(e); }
    bool is_identity(const EffectEval& e) const noexcept override { return maximum(e) < 0.05f; }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& input, f32, LayerImage& out) const override {
        const u64 ref = e.value(kLayer).ref;
        const LayerImage* map = ref ? ctx.layer_input(ref) : nullptr;
        if (ref && !map) { out = input; return OkStatus; }   // a camada não aparece agora
        LayerImage level[3];
        const f32 top = 0.5f * maximum(e);
        for (u32 i = 0; i < 3; ++i) {
            const f32 s = top * (i == 0 ? 0.25f : i == 1 ? 0.5f : 1.0f);
            if (s * input.texel_scale_x() < 0.15f) { level[i] = input; continue; }
            BlurRequest r;
            r.sigmaX = r.sigmaY = s;
            r.repeatEdges = true;
            r.outRegion = input.region;
            r.label = "ae-desfoque-guiado-nivel";
            if (const Status st = build_gaussian(ctx, input, r, level[i]); !st.ok()) return st;
        }
        AeUniforms u = ae_uniforms(e, input);
        u.p[0] = Vec4{flag(e.b(kInvert)), flag(e.b(kStretch)), flag(map != nullptr), 0};
        u.p[1] = map ? Vec4{std::max(map->region.w, 1.0f), std::max(map->region.h, 1.0f), 0, 0} : Vec4{1, 1, 0, 0};
        out = input;
        out.texture = ctx.texture("ae-desfoque-guiado", input.width, input.height);
        const PassTexture tex[5] = {
            PassTexture{input.texture, {}, CommonSampler::LinearClamp}, PassTexture{level[0].texture, {}, CommonSampler::LinearClamp},
            PassTexture{level[1].texture, {}, CommonSampler::LinearClamp}, PassTexture{level[2].texture, {}, CommonSampler::LinearClamp},
            PassTexture{map ? map->texture : input.texture, {}, CommonSampler::LinearClamp}};
        return ctx.fullscreen_pass("ae-desfoque-guiado", PassStage::Effects, out.texture,
                                   ShaderId::effects_ae_compound_blur_frag, tex, 5, &u, sizeof(u)) == kInvalidIndex
            ? Status{Errc::PipelineCompileFailed} : OkStatus;
    }

private:
    static f32 maximum(const EffectEval& e) noexcept { return clampf(e.f(kMaximum), 0.0f, 2000.0f, 20.0f); }
};

// -----------------------------------------------------------------------------
// Poeira e riscos
// -----------------------------------------------------------------------------
class DustScratches final : public Effect {
public:
    enum : u32 { kRadius = 0, kThreshold, kAlpha };
    const EffectInfo& info() const noexcept override {
        static const EffectInfo i{"aurea.restore.dust_scratches", "Poeira e riscos", "Nitidez", EffectClass::Neighborhood};
        return i;
    }
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_float("radius", "Raio", 3.0f, 0.0f, 24.0f, kAnimPx, "px");
        p.typed_range(0.0f, 48.0f);
        p.add_float("threshold", "Limiar", 0.0f, 0.0f, 255.0f, kParamAnimatable);
        p.add_bool("operate_on_alpha", "Agir no canal alfa", false);
    }
    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_ae_dust_frag, work));
    }
    f32 input_margin(const EffectEval& e) const noexcept override { return radius(e); }
    bool is_identity(const EffectEval& e) const noexcept override {
        return radius(e) < 0.05f || clampf(e.f(kThreshold), 0.0f, 255.0f, 0.0f) >= 255.0f;
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& input, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, input);
        u.p[0] = Vec4{std::max(radius(e) * input.texel_scale_x() * 0.25f, 0.25f),
                      clampf(e.f(kThreshold), 0.0f, 255.0f, 0.0f) / 255.0f, flag(e.b(kAlpha)), 0.0f};
        LayerImage across;
        if (const Status s = ae_pass(ctx, input, u, ShaderId::effects_ae_dust_frag, "ae-poeira-h", CommonSampler::LinearClamp,
                                     across); !s.ok()) return s;
        u.p[11].w = 1.0f;
        const PassTexture extra[1] = {PassTexture{input.texture, {}, CommonSampler::LinearClamp}};
        return ae_pass(ctx, across, u, ShaderId::effects_ae_dust_frag, "ae-poeira-v", CommonSampler::LinearClamp, out, extra, 1);
    }

private:
    static f32 radius(const EffectEval& e) noexcept { return clampf(e.f(kRadius), 0.0f, 48.0f, 3.0f); }
};

} // namespace

void register_tone(EffectRegistry& r) {
    (void)r.add(std::make_unique<AutoLevels>());
    (void)r.add(std::make_unique<AutoContrast>());
    (void)r.add(std::make_unique<AutoColor>());
    (void)r.add(std::make_unique<Equalize>());
    (void)r.add(std::make_unique<ShadowHighlight>());
    (void)r.add(std::make_unique<ToneBalance>());
    (void)r.add(std::make_unique<SpillAdvanced>());
    (void)r.add(std::make_unique<CompoundBlur>());
    (void)r.add(std::make_unique<DustScratches>());
}

} // namespace aurea::builtin::ae26
