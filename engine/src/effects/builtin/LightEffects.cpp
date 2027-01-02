// =============================================================================
//  Efeitos de luz e cor (Fase 7.3 §29, §35, §37, §41, §37).
//
//  Brilho profundo · Raios · Faixa de luz · Desfoque de lente · Colorama
//
//  Brilho profundo e desfoque de lente são os dois que montam MAIS DE UM
//  passe: o brilho precisa de dois halos em raios diferentes, e a lente desenha
//  um disco de amostras que fica caro se o raio crescer. Nos dois casos o
//  segredo é reduzir a imagem antes — um halo de raio r na escala 1/k é um halo
//  de raio r/k, e o desenho não muda.
// =============================================================================
#include "BuiltinEffects.hpp"
#include "aurea/effects/DeepGlowReference.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace aurea::builtin {
namespace {

/// Quanto reduzir para que um raio em pixels caiba no orçamento do shader.
u32 reduction_for(f32 radius, f32 limit) noexcept {
    if (!(radius > limit) || limit <= 0.0f) return 1;
    u32 k = 1;
    while (radius / static_cast<f32>(k) > limit && k < 8) ++k;
    return k;
}

// -----------------------------------------------------------------------------
// Brilho profundo
//
// New instances use the reference control contract. Saved rendering modes keep
// their original paths and parameter indices.
// -----------------------------------------------------------------------------
class DeepGlow final : public Effect {
public:
    enum : u32 { kThreshold = 0, kCoreRadius, kHaloRadius, kCoreIntensity, kHaloIntensity,
                 kColor, kPreserveShadows, kScreen, kTintCore, kTintHalo, kOnlyGlow, kClip,
                 kOptical, kExposure, kSoftness,
                 // Acrescentados no fim (índices salvos não mudam).
                 kAlgorithm, kGlowIntensity, kFalloff, kTintAmount, kChromatic, kAddMode };

    const EffectInfo& info() const noexcept override {
        static const EffectInfo i{effect_keys::kDeepGlow, "Brilho profundo", "Luz", EffectClass::Neighborhood};
        return i;
    }
    void declare_parameters(ParameterRegistry& p) const override {
        // Padrões e faixas dos slots salvos NÃO mudam (um projeto de 12
        // slots completa 12..14 com eles). Só o desenho anterior usa os
        // ocultos (kLegacy): animáveis como antes, fora do card.
        constexpr u16 kLegacy = kParamAnimatable | kParamHidden;
        p.add_float("threshold", "Limite", 55.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.typed_range(0.f, 1000.f);
        p.add_float("core_radius", "Raio do núcleo", 12.0f, 0.0f, 400.0f, kLegacy | kParamPixels, "px");
        p.add_float("halo_radius", "Raio", 70.0f, 0.0f, 800.0f, kParamAnimatable | kParamPixels, "px");
        p.add_float("core_intensity", "Força do núcleo", 1.4f, 0.0f, 8.0f, kLegacy);
        p.add_float("halo_intensity", "Força do halo", 0.8f, 0.0f, 8.0f, kLegacy);
        p.add_color("glow_color", "Cor do brilho", Vec4{1, 1, 1, 1});
        p.add_bool("preserve_shadows", "Preservar as sombras", false, kLegacy);
        p.add_bool("screen_halo", "Halo em tela", false, kLegacy);
        p.add_bool("tint_core", "Tingir o núcleo", false, kLegacy);
        p.add_bool("tint_halo", "Tingir o halo", true, kLegacy);
        p.add_bool("only_glow", "Só o brilho", false);
        p.add_float("clip", "Estouro", 100.0f, 10.0f, 400.0f, kLegacy | kParamPercent, "%");
        // Append parameters: saved projects keep the original parameter indices.
        p.add_bool("optical_falloff", "Decaimento óptico", true, kLegacy);
        p.add_float("exposure", "Exposição", 0.0f, -5.0f, 5.0f, kLegacy, "EV");
        p.add_float("threshold_softness", "Suavidade do limite", 50.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        // Algoritmo (oculto): 1 = brilho em oitavas; 0 = os dois halos, que um
        // projeto salvo sem este slot (até a build 2143) mantém.
        p.add_float("algorithm", "Algoritmo", 2.0f, 0.0f, 2.0f, kParamHidden | kParamLegacyZero);
        p.add_float("glow_intensity", "Intensidade", 2.2f, 0.0f, 10.0f);
        p.typed_range(0.0f, 100.0f);
        // Relato 0.4.4 ("a intensidade do Deep Glow não muda nada"): a faixa
        // digitada (0..100) passava de 4× a do slider e a regra virava RÉGUA
        // de 0,05 por risco — um arrasto inteiro andava ~2 a partir de 2,2,
        // onde o mapa de tom já está perto do branco e a diferença some.
        // Slider de 0 a 10 (passo 0,1): o dedo percorre a faixa toda e o 0
        // (identidade) fica a um gesto. O teclado continua aceitando até 100.
        p.set_control(kGlowIntensity, ParamControl::Slider);
        p.set_step(kGlowIntensity, 0.1f);
        p.add_float("falloff", "Decaimento", 15.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.add_float("tint_amount", "Quantidade da cor", 100.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.add_float("chromatic", "Aberração cromática", 0.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.add_bool("add_mode", "Modo somar", true);
        // Seções do painel (só apresentação; índices intactos).
        p.add_section("threshold", "Limite", {kThreshold, kSoftness});
        p.add_section("color", "Cor", {kColor, kTintAmount, kChromatic});
        p.set_tip(kThreshold, "Só o que é mais claro que o limite brilha.");
        deep_glow_reference::declare_parameters(p);
    }
    static bool octaves(const EffectEval& e) noexcept { return e.f(kAlgorithm) >= 0.5f; }
    bool is_identity(const EffectEval& e) const noexcept override {
        if (deep_glow_reference::active(e)) return e.f(deep_glow_reference::kRadius) == 0.f;
        if (octaves(e)) return !e.b(kOnlyGlow) && e.f(kGlowIntensity) < 1e-4f;
        return !e.b(kOnlyGlow) && (e.f(kCoreIntensity) < 1e-3f && e.f(kHaloIntensity) < 1e-3f);
    }
    f32 input_margin(const EffectEval& e) const noexcept override {
        if (deep_glow_reference::active(e)) return deep_glow_reference::input_margin(e);
        if (e.f(kAlgorithm) >= 1.5f) {
            const f32 radius = e.f(kHaloRadius);
            return std::clamp(std::isfinite(radius) ? radius : 70.f, 0.f, 800.f);
        }
        if (octaves(e)) return octave_glow_reach(e.f(kHaloRadius));
        return std::max(e.f(kCoreRadius), e.f(kHaloRadius));
    }
    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_bright_pass_frag, work));
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_gaussian_blur_frag, work));
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_downsample_frag, work));
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_deep_glow_combine_frag, work));
        octave_glow_pipelines(out, work);
        deep_glow_reference::pipelines(out, work);
    }
    i32 input_layer_param() const noexcept override {
        return static_cast<i32>(deep_glow_reference::kMaskLayer);
    }
    bool demo_values(EffectInstance& instance, std::vector<ParamValue>& v) const noexcept override {
        if (v.size() >= deep_glow_reference::kCount && instance.params.size() >= deep_glow_reference::kCount &&
            v[deep_glow_reference::kMode].as_enum() == 1) {
            // A thumbnail has its own demonstration radius. Starting its sweep
            // at zero avoids allocating a 500 px halo around a small catalog tile.
            instance.params[deep_glow_reference::kRadius].constant = ParamValue::scalar(0.f);
            v[deep_glow_reference::kRadius] = ParamValue::scalar(32.f);
            v[deep_glow_reference::kDitherEnabled] = ParamValue::boolean(false);
            return true;
        }
        // Calibrado na foto das prévias (clara): limite alto para só as luzes
        // acenderem.
        v[kThreshold] = ParamValue::scalar(85.0f);
        v[kHaloRadius] = ParamValue::scalar(60.0f);
        v[kGlowIntensity] = ParamValue::scalar(1.8f);
        v[kColor] = ParamValue::color(0.75f, 0.88f, 1.0f, 1.0f);
        return true;
    }

    /// Redução da imagem clara para um halo de raio `radius` (px da layer):
    /// o bastante para o gaussiano caber no orçamento (48 px, a regra de antes)
    /// e, com o raio ≥ 12 TEXELS da resolução de trabalho, pelo menos 1/2 — um
    /// borrão de σ ≥ 4 texels não tem detalhe que a meia resolução perca (o
    /// diff do export está no relatório 8E: só as curvas de nível do "estouro"
    /// andam alguns px; média 0,08/255).
    static u32 bright_reduction(f32 radius, f32 texelScale) noexcept {
        return std::max(reduction_for(std::max(radius, 1.0f), 48.0f), radius * texelScale >= 12.0f ? 2u : 1u);
    }

    /// A imagem clara (limiar com joelho), já reduzida por `r`.
    static Status bright(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& input, const Rect& region, u32 r,
                         const char* label, LayerImage& out) {
        const f32 k = input.texel_scale_x();
        u32 bw = 0, bh = 0;
        ctx.region_size(region, k / static_cast<f32>(r), bw, bh);
        const FGTexture tex = ctx.texture(label, bw, bh);
        const f32 threshold = e.f(kThreshold), softness = e.f(kSoftness);
        const f32 t = std::clamp(std::isfinite(threshold) ? threshold : 55.f, 0.f, 1000.f) / 100.f;
        const f32 knee = std::max(1e-4f, t * std::clamp(std::isfinite(softness) ? softness : 50.f, 0.f, 100.f) / 100.f);
        struct {
            Vec4 uvMap;
            Vec4 texel;
            Vec4 knee;
        } ub{};
        ub.uvMap = EffectBuildContext::uv_map(region, input.region);
        ub.texel = Vec4{1.0f / static_cast<f32>(input.width), 1.0f / static_cast<f32>(input.height), 0, 0};
        // w = 1: limiar pelo canal mais forte — pela luminância, cores fortes
        // (vermelho, azul) não brilhavam, só as claras.
        ub.knee = Vec4{t, knee, 1.0f / (4.0f * knee), 1.0f};
        if (ctx.fullscreen_pass(label, PassStage::Effects, tex, ShaderId::effects_bright_pass_frag,
                                {PassTexture{input.texture, {}, CommonSampler::LinearBorder}},
                                &ub, sizeof(ub)) == kInvalidIndex) {
            return Errc::PipelineCompileFailed;
        }
        out = LayerImage{tex, region, bw, bh};
        return OkStatus;
    }

    /// Um halo a partir da imagem clara: o gaussiano segue a PIRÂMIDE a partir
    /// dela (build_gaussian reduz por 2 enquanto σ passar de 8 texels).
    static Status blur_halo(EffectBuildContext& ctx, const LayerImage& brightImage, const Rect& region, f32 radius,
                            LayerImage& out, f32 maxSigmaTexels = 8.0f) {
        out = brightImage;
        if (radius <= 0.5f) return OkStatus;
        BlurRequest req;
        // O sigma é medido em pixels da LAYER: o gaussiano o converte pela
        // densidade da imagem que recebe (já reduzida). Aqui NÃO se multiplica
        // pela redução — seria desfocar r² vezes.
        req.sigmaX = req.sigmaY = radius / 3.0f;
        req.repeatEdges = false;
        req.outRegion = region;
        req.label = "brilho-profundo";
        req.maxSigmaTexels = maxSigmaTexels;
        return build_gaussian(ctx, brightImage, req, out);
    }

    // Equal-energy Gaussians at logarithmic scales approximate a 1/r² radial
    // kernel between the smallest and largest scales. Each lobe is normalized;
    // increasing the radius spreads light instead of multiplying its energy.
    // This is an independent optical model, not the proprietary AE algorithm.
    static Status optical_halo(EffectBuildContext& ctx, const LayerImage& source,
                               const Rect& region, f32 radius, LayerImage& out, f32 falloff = 0.f) {
        constexpr u32 levels = 6;
        // Custo (relato beta "trava com deep glow"): 22 passes, o lóbulo de
        // σ ≈ 6 texels sozinho era 1/5 do efeito. Lóbulos largos descem a
        // pirâmide até σ ≈ 2 texels (borrão igual, passes de 1/4 a 1/16 da
        // área); os mais finos que meio texel já SÃO a imagem clara.
        const f32 k = source.texel_scale_x();
        f32 accumulatedWeight = 0.f;
        for (u32 level = 0; level < levels; ++level) {
            LayerImage lobe;
            const f32 r = radius / static_cast<f32>(1u << level);
            if (r / 3.0f * k < 0.5f) lobe = source;
            else if (const Status s = blur_halo(ctx, source, region, r, lobe, 2.0f); !s.ok()) return s;
            const f32 weight = std::exp2(static_cast<f32>(level) * 2.f * falloff);
            if (level == 0) { out = lobe; accumulatedWeight = weight; continue; }
            EffectUniforms u;
            u.p3 = Vec4{1, accumulatedWeight / (accumulatedWeight + weight), weight / (accumulatedWeight + weight), 0};
            accumulatedWeight += weight;
            // Keep broad lobes at their reduced resolution. Upsample only as
            // finer lobes join, rather than allocating six full-size sums.
            const u32 width = std::max(out.width, lobe.width), height = std::max(out.height, lobe.height);
            LayerImage accumulated{ctx.texture("optical-glow-sum", width, height), region, width, height};
            if (ctx.fullscreen_pass("optical-glow-sum", PassStage::Effects, accumulated.texture,
                    ShaderId::effects_deep_glow_combine_frag,
                    {PassTexture{source.texture, {}, CommonSampler::LinearBorder},
                     PassTexture{out.texture, {}, CommonSampler::LinearBorder},
                     PassTexture{lobe.texture, {}, CommonSampler::LinearBorder}},
                    &u, sizeof(u)) == kInvalidIndex) return Errc::PipelineCompileFailed;
            out = accumulated;
        }
        return OkStatus;
    }

    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& input, f32 margin,
                 LayerImage& out) const override {
        if (deep_glow_reference::active(e)) return deep_glow_reference::build(ctx, e, input, margin, out);
        if (e.f(kAlgorithm) >= 1.5f) {
            const auto scalar = [&](u32 parameter, f32 fallback, f32 minimum, f32 maximum) {
                const f32 value = e.f(parameter);
                return std::clamp(std::isfinite(value) ? value : fallback, minimum, maximum);
            };
            const f32 radius = scalar(kHaloRadius, 70.f, 0.f, 800.f);
            Rect region = spread_region(input.region, radius, radius, e.placement, margin);
            const f32 scaleX = input.texel_scale_x(), scaleY = input.texel_scale_y();
            if (scaleX > 0.f && scaleY > 0.f) {
                const f32 left = input.region.x + std::floor((region.x - input.region.x) * scaleX + 1e-3f) / scaleX;
                const f32 top = input.region.y + std::floor((region.y - input.region.y) * scaleY + 1e-3f) / scaleY;
                const f32 right = input.region.x + std::ceil((region.right() - input.region.x) * scaleX - 1e-3f) / scaleX;
                const f32 bottom = input.region.y + std::ceil((region.bottom() - input.region.y) * scaleY - 1e-3f) / scaleY;
                region = Rect{left, top, right - left, bottom - top};
            }
            LayerImage source, halo;
            const u32 reduction = radius * input.texel_scale_x() >= 12.f ? 2u : 1u;
            if (const Status status = bright(ctx, e, input, region, reduction, "deep-glow-source", source); !status.ok()) return status;
            if (const Status status = optical_halo(ctx, source, region, radius, halo, scalar(kFalloff, 15.f, 0.f, 100.f) / 100.f); !status.ok()) return status;
            u32 width = 0, height = 0;
            ctx.region_size(region, input.texel_scale_x(), width, height);
            EffectUniforms uniforms;
            uniforms.uvMap = EffectBuildContext::uv_map(region, input.region);
            // Six optical lobes contribute to the exposure control.
            uniforms.p0 = Vec4{0.f, 6.f * scalar(kGlowIntensity, 2.2f, 0.f, 100.f), 65504.f, 0.f};
            uniforms.p1 = Vec4{e.b(kAddMode) ? 0.f : 1.f, 0.f, 1.f, e.b(kOnlyGlow) ? 1.f : 0.f};
            uniforms.p2 = Vec4{scalar(kChromatic, 0.f, 0.f, 100.f) / 100.f * .08f,
                (input.region.x + input.region.w * .5f - region.x) / region.w,
                (input.region.y + input.region.h * .5f - region.y) / region.h, 1.f};
            const f32 tint = scalar(kTintAmount, 100.f, 0.f, 100.f) / 100.f;
            Vec4 color = e.color(kColor);
            color.x = std::clamp(std::isfinite(color.x) ? color.x : 1.f, 0.f, 1.f);
            color.y = std::clamp(std::isfinite(color.y) ? color.y : 1.f, 0.f, 1.f);
            color.z = std::clamp(std::isfinite(color.z) ? color.z : 1.f, 0.f, 1.f);
            uniforms.color = Vec4{1.f + (color.x - 1.f) * tint, 1.f + (color.y - 1.f) * tint,
                                  1.f + (color.z - 1.f) * tint, 1.f};
            out = LayerImage{ctx.texture("deep-glow-optical", width, height), region, width, height};
            if (ctx.fullscreen_pass("deep-glow-optical", PassStage::Effects, out.texture,
                    ShaderId::effects_deep_glow_combine_frag,
                    {PassTexture{input.texture, {}, CommonSampler::LinearBorder},
                     PassTexture{halo.texture, {}, CommonSampler::LinearBorder},
                     PassTexture{halo.texture, {}, CommonSampler::LinearBorder}},
                    &uniforms, sizeof(uniforms)) == kInvalidIndex) return Errc::PipelineCompileFailed;
            return OkStatus;
        }
        if (octaves(e)) {
            OctaveGlow g;
            g.threshold = e.f(kThreshold) / 100.0f;
            g.softness = e.f(kSoftness) / 100.0f;
            g.radius = e.f(kHaloRadius);
            g.falloff = e.f(kFalloff) / 100.0f;
            g.exposure = e.f(kGlowIntensity);
            g.color = e.color(kColor);
            g.tintAmount = e.f(kTintAmount) / 100.0f;
            g.chromatic = e.f(kChromatic) / 100.0f;
            g.addMode = e.b(kAddMode);
            g.glowOnly = e.b(kOnlyGlow);
            return build_octave_glow(ctx, g, e.placement, input, margin, out);
        }
        // Algoritmo 0 (projetos salvos até a build 2143): inalterado.
        const f32 coreR = std::max(0.0f, e.f(kCoreRadius));
        const f32 haloR = std::max(0.0f, e.f(kHaloRadius));
        const Rect region = spread_region(input.region, std::max(coreR, haloR), std::max(coreR, haloR),
                                          e.placement, margin);

        // Núcleo e halo (8E): o núcleo largo (≥ 8 texels) vive em 1/2 — antes
        // era borrado em resolução cheia (≈ 70% do custo do efeito). Quando os
        // dois caem na MESMA redução, a imagem clara é uma só (o limiar não
        // depende do raio); com reduções diferentes, cada um tem a sua, como
        // antes — o halo sai idêntico.
        const bool wantCore = e.f(kCoreIntensity) > 1e-4f, wantHalo = e.f(kHaloIntensity) > 1e-4f;
        LayerImage core{input.texture, input.region, input.width, input.height};
        LayerImage haloImage{input.texture, input.region, input.width, input.height};
        const f32 k = input.texel_scale_x();
        const u32 rCore = bright_reduction(coreR, k);
        const u32 rHalo = e.b(kOptical) ? (haloR * k >= 12.0f ? 2u : 1u) : bright_reduction(haloR, k);
        LayerImage coreBright, haloBright;
        if (wantCore) {
            if (const Status s = bright(ctx, e, input, region, rCore, "brilho-nucleo", coreBright); !s.ok()) return s;
            if (const Status s = blur_halo(ctx, coreBright, region, coreR, core); !s.ok()) return s;
        }
        if (wantHalo) {
            if (wantCore && rHalo == rCore) haloBright = coreBright;
            else if (const Status s = bright(ctx, e, input, region, rHalo, "brilho-halo", haloBright); !s.ok()) return s;
            const Status s = e.b(kOptical) ? optical_halo(ctx, haloBright, region, haloR, haloImage)
                                          : blur_halo(ctx, haloBright, region, haloR, haloImage);
            if (!s.ok()) return s;
        }

        u32 w = 0, h = 0;
        ctx.region_size(region, input.texel_scale_x(), w, h);
        EffectUniforms u;
        u.uvMap = EffectBuildContext::uv_map(region, input.region);
        u.texel = Vec4{w > 0 ? 1.0f / static_cast<f32>(w) : 0.0f, h > 0 ? 1.0f / static_cast<f32>(h) : 0.0f, 0, 0};
        const f32 exposure = std::exp2(std::clamp(e.f(kExposure), -5.0f, 5.0f));
        u.p0 = Vec4{e.f(kCoreIntensity) * exposure, e.f(kHaloIntensity) * exposure, e.f(kClip) / 100.0f,
                    e.b(kPreserveShadows) ? 1.0f : 0.0f};
        u.p1 = Vec4{e.b(kScreen) ? 1.0f : 0.0f, e.b(kTintCore) ? 1.0f : 0.0f,
                    e.b(kTintHalo) ? 1.0f : 0.0f, e.b(kOnlyGlow) ? 1.0f : 0.0f};
        u.color = e.color(kColor);

        out = LayerImage{ctx.texture("brilho-profundo", w, h), region, w, h};
        if (ctx.fullscreen_pass("brilho-profundo", PassStage::Effects, out.texture,
                                ShaderId::effects_deep_glow_combine_frag,
                                {PassTexture{input.texture, {}, CommonSampler::LinearBorder},
                                 PassTexture{core.texture, {}, CommonSampler::LinearClamp},
                                 PassTexture{haloImage.texture, {}, CommonSampler::LinearClamp}},
                                &u, sizeof(u)) == kInvalidIndex) {
            return Errc::PipelineCompileFailed;
        }
        return OkStatus;
    }
};

// Film-style warm highlight bleed: positive blurred highlight energy minus
// its local source. Uniform bright interiors stay neutral; dark-side edges
// receive a warm halo instead of a second broad bloom layer.
class Halation final : public Effect {
public:
    enum : u32 { kThreshold, kRadius, kAmount, kSoftness, kEdges, kTint, kOnlyHalo };
    const EffectInfo& info() const noexcept override {
        static const EffectInfo i{effect_keys::kHalation, "Halation de filme", "Luz", EffectClass::Neighborhood};
        return i;
    }
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_float("threshold", "Limite das luzes", 60.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.add_float("radius", "Raio", 18.0f, 0.0f, 300.0f, kParamAnimatable | kParamPixels, "px");
        p.add_float("amount", "Intensidade", 100.0f, 0.0f, 400.0f, kParamAnimatable | kParamPercent, "%");
        p.add_float("softness", "Suavidade do limite", 10.0f, 0.0f, 50.0f, kParamAnimatable | kParamPercent, "%");
        p.add_float("edges", "Preservar núcleo", 100.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.add_color("tint", "Cor do halo", Vec4{1.0f, 0.08f, 0.015f, 1.0f});
        p.add_bool("only_halo", "Só o halo", false);
    }
    bool is_identity(const EffectEval& e) const noexcept override {
        return !e.b(kOnlyHalo) && e.f(kAmount) <= 1e-4f;
    }
    f32 input_margin(const EffectEval& e) const noexcept override { return std::max(0.0f, e.f(kRadius)); }
    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        for (ShaderId id : {ShaderId::effects_halation_extract_frag, ShaderId::effects_gaussian_blur_frag,
                            ShaderId::effects_downsample_frag, ShaderId::effects_halation_combine_frag}) {
            out.push_back(PipelineKey::fullscreen(id, work));
        }
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& input, f32 margin,
                 LayerImage& out) const override {
        const f32 radius = std::max(0.0f, e.f(kRadius));
        const Rect region = spread_region(input.region, radius, radius, e.placement, margin);
        const u32 reduction = reduction_for(radius * input.texel_scale_x(), 24.0f);
        u32 bw = 0, bh = 0;
        ctx.region_size(region, input.texel_scale_x() / static_cast<f32>(reduction), bw, bh);
        LayerImage mask{ctx.texture("halation-highlights", bw, bh), region, bw, bh};
        EffectUniforms extract;
        extract.uvMap = EffectBuildContext::uv_map(region, input.region);
        extract.p0 = Vec4{e.f(kThreshold) / 100.0f, e.f(kSoftness) / 100.0f, 0, 0};
        if (ctx.fullscreen_pass("halation-highlights", PassStage::Effects, mask.texture,
            ShaderId::effects_halation_extract_frag,
            {PassTexture{input.texture, {}, CommonSampler::LinearBorder}}, &extract, sizeof(extract)) == kInvalidIndex) {
            return Errc::PipelineCompileFailed;
        }
        LayerImage blurred = mask;
        if (radius > 0.0f) {
            BlurRequest request;
            request.sigmaX = request.sigmaY = radius / 3.0f;
            request.repeatEdges = false;
            request.outRegion = region;
            request.label = "halation-diffusion";
            if (const Status status = build_gaussian(ctx, mask, request, blurred); !status.ok()) return status;
        }
        u32 w = 0, h = 0;
        ctx.region_size(region, input.texel_scale_x(), w, h);
        out = LayerImage{ctx.texture("halation", w, h), region, w, h};
        EffectUniforms combine;
        combine.uvMap = EffectBuildContext::uv_map(region, input.region);
        combine.p0 = Vec4{e.f(kAmount) / 100.0f, e.f(kEdges) / 100.0f, e.b(kOnlyHalo) ? 1.0f : 0.0f, 0};
        combine.p1 = EffectBuildContext::uv_map(region, mask.region);
        combine.p2 = EffectBuildContext::uv_map(region, blurred.region);
        combine.color = e.color(kTint);
        if (ctx.fullscreen_pass("halation", PassStage::Effects, out.texture, ShaderId::effects_halation_combine_frag,
            {PassTexture{input.texture, {}, CommonSampler::LinearBorder},
             PassTexture{mask.texture, {}, CommonSampler::LinearBorder},
             PassTexture{blurred.texture, {}, CommonSampler::LinearBorder}}, &combine, sizeof(combine)) == kInvalidIndex) {
            return Errc::PipelineCompileFailed;
        }
        return OkStatus;
    }
};

// -----------------------------------------------------------------------------
// Raios
// -----------------------------------------------------------------------------
class Hotspots final : public Effect {
public:
    enum : u32 { kThreshold, kBrightness, kBlurInput, kSaturation, kThresholdColor, kMix, kModel };

    const EffectInfo& info() const noexcept override {
        static const EffectInfo i{"aurea.light.hotspots", "Hotspots", "Luz", EffectClass::Neighborhood};
        return i;
    }
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_float("threshold", "Limite", 70, 0, 200, kParamAnimatable | kParamPercent, "%");
        p.add_float("brightness", "Brilho", 1, 0, 10);
        p.add_float("blur_input", "Desfoque de entrada", 0, 0, 100, kParamAnimatable | kParamPixels, "px");
        p.add_float("saturation", "Saturação", 100, 0, 300, kParamAnimatable | kParamPercent, "%");
        p.add_color("threshold_color", "Cor adicional do limite", Vec4{0,0,0,1});
        p.add_float("mix", "Mistura", 100, 0, 100, kParamAnimatable | kParamPercent, "%");
        p.add_float("model", "Modelo", 1, 0, 1, kParamHidden | kParamLegacyZero);
    }
    bool is_identity(const EffectEval& e) const noexcept override { return e.f(kMix) <= 0; }
    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        for (auto id : {ShaderId::effects_hotspots_frag, ShaderId::effects_gaussian_blur_frag,
                        ShaderId::effects_downsample_frag}) out.push_back(PipelineKey::fullscreen(id, work));
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& input, f32,
                 LayerImage& out) const override {
        LayerImage blurred = input;
        if (e.f(kBlurInput) > 0) {
            BlurRequest req;
            req.sigmaX = req.sigmaY = e.f(kBlurInput) / 3;
            req.repeatEdges = true; req.outRegion = input.region; req.label = "hotspots-blur-input";
            if (const Status s = build_gaussian(ctx, input, req, blurred); !s.ok()) return s;
        }
        auto u = base_uniforms(blurred);
        u.p0 = Vec4{e.f(kThreshold) / 100, e.f(kBrightness), e.f(kSaturation) / 100, e.f(kMix) / 100};
        u.p1.x = e.count > kModel && e.f(kModel) >= 0.5f ? 1.f : 0.f;
        u.color = e.color(kThresholdColor);
        out = input; out.texture = ctx.texture("hotspots", input.width, input.height);
        if (ctx.fullscreen_pass("hotspots", PassStage::Effects, out.texture, ShaderId::effects_hotspots_frag,
                {PassTexture{blurred.texture, {}, CommonSampler::LinearClamp}}, &u, sizeof(u)) == kInvalidIndex)
            return Errc::PipelineCompileFailed;
        return OkStatus;
    }
};

#include "ChromaticHaloEffects.inl"
#include "PatternedHaloEffects.inl"
#include "MultiscaleGlow.inl"

class Rays final : public Effect {
public:
    enum : u32 { kIntensity = 0, kLength, kThreshold, kDecay, kCenter, kSamples, kKnee,
                 kKeepSource, kColorShift, kColor };

    const EffectInfo& info() const noexcept override {
        static const EffectInfo i{effect_keys::kRays, "Raios de luz", "Luz", EffectClass::Neighborhood};
        return i;
    }
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_float("intensity", "Intensidade", 1.0f, 0.0f, 8.0f, kParamAnimatable);
        p.add_float("length", "Comprimento", 70.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.add_float("threshold", "Limite", 45.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.add_float("decay", "Decaimento", 65.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.add_point2("center", "Ponto de luz", Vec2{0.5f, 0.5f}, -1.0f, 2.0f, kParamAnimatable | kParamRelative);
        p.add_float("samples", "Amostras", 32.0f, 8.0f, 64.0f);
        p.add_float("knee", "Suavidade do limite", 10.0f, 1.0f, 50.0f, kParamAnimatable | kParamPercent, "%");
        p.add_bool("keep_source_color", "Guardar a cor da fonte", true);
        p.add_angle("color_shift", "Girar a cor", 0.0f);
        p.add_color("color", "Cor dos raios", Vec4{1, 1, 1, 1});
    }
    bool is_identity(const EffectEval& e) const noexcept override { return e.f(kIntensity) < 1e-3f; }
    f32 input_margin(const EffectEval&) const noexcept override { return 0.0f; }
    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_rays_frag, work));
    }
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        v[kIntensity] = ParamValue::scalar(1.6f);
        v[kThreshold] = ParamValue::scalar(52.0f);
        v[kLength] = ParamValue::scalar(85.0f);
        v[kCenter] = ParamValue::vec2(0.30f, 0.86f);   // o clarão da cartela
        return true;
    }

    /// Até onde os raios chegam (px da layer). O pixel p colhe as amostras
    /// q = p + (C − p)·t, t ≤ L; então a luz de q chega a p = C + (q − C)/(1 − t):
    /// a região de entrada ESCALADA a partir do ponto de luz por 1/(1 − L).
    /// Antes a saída era a região de entrada — num texto (caixa justa nos
    /// glifos, transparente em volta) os raios não tinham onde aparecer.
    /// No 2D a região é recortada ao quadro visível (spread_region). Na cena 3D
    /// (sem recorte) cada lado cresce no máximo max(¼ do lado maior, 512 px):
    /// numa camada pequena os raios saem como no 2D; um vídeo 1080p não vira
    /// uma textura 4K em meio-float.
    /// Plano na cena 3D (texto com Z, giro em X/Y): o pedaço do plano que a
    /// tela mostra, em px da camada — os cantos da composição levados de volta
    /// ao plano z = 0 da camada pela homografia de compFromLayer. false quando
    /// algum canto não acerta o plano À FRENTE da câmera (o horizonte do plano
    /// aparece: a parte visível não tem fim) ou a matriz é degenerada.
    static bool plane_visible_rect(const LayerPlacement& pl, f32 margin, Rect& out) noexcept {
        if (!pl.compWidth || !pl.compHeight) return false;
        const Mat4& m = pl.compFromLayer;
        const f64 a = m.col[0].x, b = m.col[1].x, c = m.col[3].x;
        const f64 d = m.col[0].y, e = m.col[1].y, f = m.col[3].y;
        const f64 g = m.col[0].w, h = m.col[1].w, i = m.col[3].w;
        // Inversa pela adjunta (a escala some na divisão homogênea).
        const f64 A = e * i - f * h, B = -(d * i - f * g), C = d * h - e * g;
        const f64 D = -(b * i - c * h), E = a * i - c * g, F = -(a * h - b * g);
        const f64 G = b * f - c * e, H = -(a * f - c * d), I = a * e - b * d;
        if (!(std::fabs(a * A + b * B + c * C) > 1e-12)) return false;
        const f64 cw = pl.compWidth, ch = pl.compHeight;
        const f64 corners[4][2] = {{0, 0}, {cw, 0}, {0, ch}, {cw, ch}};
        f64 x0 = 1e30, y0 = 1e30, x1 = -1e30, y1 = -1e30;
        for (const auto& q : corners) {
            const f64 lz = C * q[0] + F * q[1] + I;
            if (!(std::fabs(lz) > 1e-12)) return false;
            const f64 x = (A * q[0] + D * q[1] + G) / lz, y = (B * q[0] + E * q[1] + H) / lz;
            if (!std::isfinite(x) || !std::isfinite(y) || !(g * x + h * y + i > 1e-4)) return false;
            x0 = std::min(x0, x); x1 = std::max(x1, x); y0 = std::min(y0, y); y1 = std::max(y1, y);
        }
        out = Rect{static_cast<f32>(x0) - margin, static_cast<f32>(y0) - margin,
                   static_cast<f32>(x1 - x0) + 2.0f * margin, static_cast<f32>(y1 - y0) + 2.0f * margin};
        return out.w > 0.0f && out.h > 0.0f;
    }

    /// `wide` = a região passou do teto antigo porque a tela mostra mais do
    /// plano (build limita os texels).
    static Rect rays_region(const Rect& in, Vec2 light, f32 length, const LayerPlacement* placement,
                            f32 margin, bool* wide = nullptr) noexcept {
        if (wide) *wide = false;
        const bool clipped = placement && !placement->inScene3d && !placement->preserveFullExtent
                          && placement->compWidth && placement->compHeight;
        const f32 reach = std::clamp(std::isfinite(length) ? length : 0.0f, 0.0f, 1.0f);
        const f32 k = std::min(1.0f / std::max(1.0f - reach, 1e-3f), 16.0f);
        if (!std::isfinite(light.x) || !std::isfinite(light.y) || k <= 1.0f) return in;
        const f32 x0 = light.x + (in.x - light.x) * k, x1 = light.x + (in.x + in.w - light.x) * k;
        const f32 y0 = light.y + (in.y - light.y) * k, y1 = light.y + (in.y + in.h - light.y) * k;
        f32 left = std::min({in.x, x0, x1}), right = std::max({in.x + in.w, x0, x1});
        f32 top = std::min({in.y, y0, y1}), bottom = std::max({in.y + in.h, y0, y1});
        if (!clipped) {
            const f32 grow = std::max(0.25f * std::max(in.w, in.h), 512.0f);
            f32 aL = in.x - grow, aR = in.x + in.w + grow, aT = in.y - grow, aB = in.y + in.h + grow;
            // Texto com Z/perspectiva: perto da câmera a camada aparece
            // ampliada e o teto de 512 px DA CAMADA cortava os raios dentro
            // da tela (a borda reta/escada no meio do quadro). O teto passa a
            // cobrir também tudo do plano que a tela mostra; onde ele já
            // bastava, nada muda.
            Rect seen;
            if (placement && placement->inScene3d && !placement->preserveFullExtent
                && plane_visible_rect(*placement, margin, seen)) {
                aL = std::min(aL, seen.x); aR = std::max(aR, seen.x + seen.w);
                aT = std::min(aT, seen.y); aB = std::max(aB, seen.y + seen.h);
            }
            const f32 cl = std::max(left, aL), cr = std::min(right, aR);
            const f32 ct = std::max(top, aT), cb = std::min(bottom, aB);
            if (wide) *wide = cl < in.x - grow || cr > in.x + in.w + grow || ct < in.y - grow || cb > in.y + in.h + grow;
            left = cl; right = cr; top = ct; bottom = cb;
        }
        return spread_region(Rect{left, top, right - left, bottom - top}, 0.0f, 0.0f, placement, margin);
    }

    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& input, f32 margin,
                 LayerImage& out) const override {
        // O ponto de luz é relativo à LAYER (0..1 do tamanho natural), como o
        // centro da Faixa de luz — não à região da entrada, que um efeito
        // anterior pode ter alargado.
        const Vec2 rel = e.p2(kCenter);
        const f32 lw = e.placement && e.placement->layerWidth ? static_cast<f32>(e.placement->layerWidth) : input.region.w;
        const f32 lh = e.placement && e.placement->layerHeight ? static_cast<f32>(e.placement->layerHeight) : input.region.h;
        const f32 lx = e.placement && e.placement->layerWidth ? 0.0f : input.region.x;
        const f32 ly = e.placement && e.placement->layerHeight ? 0.0f : input.region.y;
        const Vec2 light{lx + rel.x * lw, ly + rel.y * lh};
        const f32 length = e.f(kLength) / 100.0f;
        bool wide = false;
        const Rect region = rays_region(input.region, light, length, e.placement, margin, &wide);
        u32 w = 0, h = 0;
        ctx.region_size(region, input.texel_scale_x(), w, h);
        if (wide) {
            // Região alargada pela parte visível do plano: no máximo ~2× os
            // pixels da composição (mín. 2048²) em meio-float. Os raios são
            // macios; perto da câmera a densidade da camada já era alta.
            const f64 cw = e.placement ? e.placement->compWidth : 0, ch = e.placement ? e.placement->compHeight : 0;
            const f64 budget = std::max(2048.0 * 2048.0, 2.0 * cw * ch);
            const f64 have = static_cast<f64>(w) * static_cast<f64>(h);
            if (have > budget) {
                const f32 scale = input.texel_scale_x() * static_cast<f32>(std::sqrt(budget / have));
                ctx.region_size(region, scale, w, h);
            }
        }

        EffectUniforms u;
        u.uvMap = EffectBuildContext::uv_map(region, input.region);
        u.texel = Vec4{1.0f / static_cast<f32>(std::max(1u, w)), 1.0f / static_cast<f32>(std::max(1u, h)), 0.0f, 0.0f};
        u.p0 = Vec4{e.f(kIntensity), length, e.f(kThreshold) / 100.0f, e.f(kDecay) / 100.0f};
        // Amostras ao longo do raio: o preview adaptativo reduz (mín. 8); export = as do usuário.
        const f32 samples = std::max(std::min(8.0f, e.f(kSamples)), std::round(e.f(kSamples) * ctx.resources().effect_quality()));
        // O shader marcha no uv da SAÍDA: o ponto de luz vai nele.
        const f32 cu = region.w > 0.0f ? (light.x - region.x) / region.w : 0.5f;
        const f32 cv = region.h > 0.0f ? (light.y - region.y) / region.h : 0.5f;
        u.p1 = Vec4{cu, cv, samples, e.f(kKnee) / 100.0f};
        u.p2 = Vec4{e.b(kKeepSource) ? 1.0f : 0.0f, e.f(kColorShift), 0.0f, 0.0f};
        u.color = e.color(kColor);

        // Integrate thresholded native texels, rather than sparsely sampling
        // the original image. One transparent texel around the auxiliary image
        // permits ClampToEdge anisotropy even on GLES without native border.
        // A device without anisotropy (or without room for the pad) integrates
        // that same radiance explicitly, with <= 1 native texel between taps.
        FGTexture radiance = input.texture;
        const f32 anisotropy = ctx.max_sampler_anisotropy();
        const bool padded = anisotropy > 1.0f && input.width <= ctx.max_texture_size() - std::min(2u, ctx.max_texture_size())
                         && input.height <= ctx.max_texture_size() - std::min(2u, ctx.max_texture_size());
        if (padded) {
            const u32 rw = input.width + 2u, rh = input.height + 2u;
            radiance = ctx.texture("raios-radiancia", rw, rh);
            EffectUniforms extract = u;
            extract.p2.z = 1.0f;
            if (ctx.fullscreen_pass("raios-radiancia", PassStage::Effects, radiance, ShaderId::effects_rays_frag,
                                    {PassTexture{input.texture, {}, CommonSampler::NearestClamp},
                                     PassTexture{input.texture, {}, CommonSampler::NearestClamp}},
                                    &extract, sizeof(extract)) == kInvalidIndex) return Errc::PipelineCompileFailed;
        }
        // Média 2x2 da radiância para os trechos mais distantes do raio.
        FGTexture reduced = radiance;
        const bool levels = padded && input.width > 8u && input.height > 8u;
        if (levels) {
            EffectUniforms halve = u;
            halve.p2.z = 3.0f;
            halve.p3 = Vec4{static_cast<f32>(input.width), static_cast<f32>(input.height), 1.0f, 0.0f};
            reduced = ctx.texture("raios-reduzida", (input.width + 1u) / 2u, (input.height + 1u) / 2u);
            if (ctx.fullscreen_pass("raios-reduzida", PassStage::Effects, reduced, ShaderId::effects_rays_frag,
                                    {PassTexture{radiance, {}, CommonSampler::NearestClamp}},
                                    &halve, sizeof(halve)) == kInvalidIndex) return Errc::PipelineCompileFailed;
        }
        u.p3.w = levels ? 1.0f : 0.0f;
        u.p2.z = padded ? 2.0f : 0.0f;
        u.p2.w = padded ? anisotropy : 1.0f;
        out = LayerImage{ctx.texture("raios", w, h), region, w, h};
        if (ctx.fullscreen_pass("raios", PassStage::Effects, out.texture, ShaderId::effects_rays_frag,
                                {PassTexture{input.texture, {}, CommonSampler::LinearBorder},
                                 PassTexture{radiance, {}, padded ? CommonSampler::LinearAnisotropicClamp : CommonSampler::NearestClamp},
                                 PassTexture{reduced, {}, CommonSampler::LinearClamp}},
                                &u, sizeof(u)) == kInvalidIndex) return Errc::PipelineCompileFailed;
        return OkStatus;
    }
};

// -----------------------------------------------------------------------------
// Faixa de luz
// -----------------------------------------------------------------------------
class LightSweep final : public Effect {
public:
    // Preserve existing IDs/indices so project keys keep addressing their property.
    enum : u32 { kLegacyPosition, kWidth, kIntensity, kLegacySoftness, kDirection, kEdgeIntensity,
                 kLegacyMultiply, kLegacyFollow, kColor, kCenter, kThickness, kShape, kReception };
    const EffectInfo& info() const noexcept override {
        static const EffectInfo i{effect_keys::kLightSweep, "Light Sweep", "Light", EffectClass::Neighborhood}; return i;
    }
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_float("center", "Legacy Position", 0, -100, 200, kParamAnimatable | kParamHidden);
        p.add_float("width", "Width", 50, 0, 4000, kParamAnimatable | kParamPixels, "px");
        p.add_float("intensity", "Sweep Intensity", .5f, 0, 10, kParamAnimatable);
        p.add_float("softness", "Legacy Softness", 0, 0, 100, kParamHidden);
        p.add_angle("angle", "Direction", 30);
        p.add_float("relief", "Edge Intensity", 50, 0, 1000, kParamAnimatable | kParamPercent, "%");
        for (const char* id : {"multiply", "follow_image"}) {
            ParamSpec old; old.id = id; old.label = id; old.type = ParamType::Bool; old.flags = kParamHidden;
            old.defaultValue = ParamValue::boolean(false); old.minValue = 0; old.maxValue = 1; p.add(old);
        }
        p.add_color("color", "Light Color", {1, 1, 1, 1});
        p.add_point2("light_center", "Center", {.5f, .5f}, -4, 5, kParamAnimatable | kParamRelative);
        p.add_float("edge_thickness", "Edge Thickness", 4, 0, 128, kParamAnimatable | kParamPixels, "px");
        static const char* shapes[] = {"Linear", "Smooth", "Sharp"}; p.add_enum("shape", "Shape", shapes, 3, 1);
        static const char* reception[] = {"Add", "Composite", "Cutout"}; p.add_enum("reception", "Light Reception", reception, 3, 0);
    }
    bool is_identity(const EffectEval& e) const noexcept override {
        return e.e(kReception) != 2 && (e.f(kWidth) <= 0 || (e.f(kIntensity) <= 0 && e.f(kEdgeIntensity) <= 0));
    }
    f32 input_margin(const EffectEval& e) const noexcept override { return e.f(kEdgeIntensity) > 0 ? e.f(kThickness) : 0; }
    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_light_sweep_frag, work));
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& input, f32, LayerImage& out) const override {
        EffectUniforms u = base_uniforms(input);
        const f32 w = e.placement ? e.placement->layerWidth : input.region.w;
        const f32 h = e.placement ? e.placement->layerHeight : input.region.h;
        const Vec2 center = e.p2(kCenter);
        const f32 angle = e.f(kDirection) * kDeg2Rad;
        const f32 legacy = e.f(kLegacyPosition) * .01f * std::max(w,h);
        u.p0 = {center.x*w + std::cos(angle)*legacy, center.y*h + std::sin(angle)*legacy, e.f(kWidth), e.f(kIntensity)};
        u.p1 = {angle, e.f(kEdgeIntensity)*.01f, e.f(kThickness), static_cast<f32>(e.e(kShape))};
        u.p2 = {input.region.x, input.region.y, input.region.w, input.region.h};
        u.p3 = {static_cast<f32>(e.e(kReception)), e.b(kLegacyMultiply) ? 1.f : 0.f, e.b(kLegacyFollow) ? 1.f : 0.f, 0};
        u.color = e.color(kColor);
        return single_pass(ctx, ShaderId::effects_light_sweep_frag, input, u, "light-sweep", out);
    }
};

// -----------------------------------------------------------------------------
// Desfoque de lente
// -----------------------------------------------------------------------------
class LensBlur final : public Effect {
public:
    explicit LensBlur(bool rack = false) noexcept : rack_(rack) {}

    enum : u32 { kRadius = 0, kHighlightBoost, kIrisSides, kIrisRotation, kQuality,
                 kIrisSharpness, kOnlyBlur, kMix, kIrisCurvature, kScaleX, kScaleY,
                 kRackTarget, kRackProgress, kRackAuto, kRackGamma, kRackBokeh, kRackThreshold,
                 kRackEdges, kRackSoftBorders };

    const EffectInfo& info() const noexcept override {
        static const EffectInfo i{effect_keys::kLensBlur, "Desfoque de lente", "Desfoque", EffectClass::Neighborhood};
        static const EffectInfo rack{"aurea.blur.rack_defocus", "Transição de foco", "Desfoque", EffectClass::Neighborhood};
        return rack_ ? rack : i;
    }
    /// Quanto o disco pode esticar: o maior dos dois eixos, em fator.
    static f32 stretch(const EffectEval& e, u32 axis) noexcept {
        const f32 v = e.f(axis);
        return std::isfinite(v) ? std::clamp(v, 1.0f, 1000.0f) / 100.0f : 1.0f;
    }
    void declare_parameters(ParameterRegistry& p) const override {
        if (rack_) {
            p.add_float("focus_from", "Desfoque inicial", 8.8f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        } else {
            p.add_float("radius", "Raio", 18.0f, 0.0f, 400.0f, kParamAnimatable | kParamPixels, "px");
        }
        p.add_float("highlight_boost", "Ganho das luzes", rack_ ? 0.0f : 60.0f, 0.0f, 300.0f,
                    kParamAnimatable | kParamPercent, "%");
        p.add_int("iris_sides", "Lados da íris", 0, 0, 9);
        p.add_angle("iris_rotation", "Rotação da íris", 0.0f);
        p.add_float("quality", "Qualidade", rack_ ? 5.0f : 2.0f, 1.0f, 6.0f);
        p.add_float("iris_sharpness", "Suavidade", 100.0f, 10.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.add_bool("only_blur", "Só o desfoque", false);
        p.add_float("mix", "Mistura", 100.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        // Íris (acrescentados depois; o padrão é o desenho de sempre): a
        // curvatura das lâminas — positiva arredonda o polígono até o círculo,
        // negativa puxa o meio de cada lado para dentro (estrela) — e o
        // achatamento do disco (bokeh anamórfico).
        p.add_float("iris_curvature", "Curvatura da íris", 0.0f, -100.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.add_float("scale_x", "Escala X", 100.0f, 10.0f, 300.0f, kParamAnimatable | kParamPercent, "%");
        p.typed_range(1.0f, 1000.0f);
        p.add_float("scale_y", "Escala Y", 100.0f, 10.0f, 300.0f, kParamAnimatable | kParamPercent, "%");
        p.typed_range(1.0f, 1000.0f);
        if (rack_) {
            constexpr u16 percent = kParamAnimatable | kParamPercent;
            static const char* const edges[] = {"Transparente", "Repetir", "Refletir"};
            p.add_float("focus_to", "Desfoque final", 0.0f, 0.0f, 100.0f, percent, "%");
            p.add_float("progress", "Progresso do foco", 0.0f, 0.0f, 100.0f, percent, "%");
            p.add_bool("auto", "Duração da camada", false);
            p.add_float("gamma", "Gama", 1.0f, 0.1f, 8.0f, kParamAnimatable);
            p.add_float("bokeh", "Bokeh", 0.0f, -100.0f, 100.0f, percent, "%");
            p.add_float("highlight_threshold", "Limiar das luzes", 90.0f, 0.0f, 100.0f, percent, "%");
            p.add_enum("edges", "Bordas", edges, 3, 2);
            p.add_bool("soft_borders", "Bordas suaves", false);
            p.add_section_range("focus", "Transição de foco", kRackTarget, kRackAuto);
            p.add_section_range("optics", "Lente", kRackGamma, kRackSoftBorders);
        }
    }
    bool is_identity(const EffectEval& e) const noexcept override {
        if (e.f(kMix) < 0.01f) return true;
        if (!rack_ || (e.placement && e.placement->layerWidth)) return blur_radius(e, 1.0f) < 0.5f;
        return rack_width(e) <= 0.0f;
    }
    f32 input_margin(const EffectEval& e) const noexcept override {
        return blur_radius(e, 1.0f) * std::max(stretch(e, kScaleX), stretch(e, kScaleY));
    }
    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_lens_blur_frag, work));
        if (rack_) {
            out.push_back(PipelineKey::fullscreen(ShaderId::effects_photographic_blur_frag, work));
            out.push_back(PipelineKey::fullscreen(ShaderId::common_copy_frag, work));
        }
    }
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        v[kRadius] = ParamValue::scalar(rack_ ? 8.8f : 22.0f);
        v[kIrisSides] = ParamValue::scalar(6.0f);
        return true;
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& input, f32 margin,
                 LayerImage& out) const override {
        const f32 radius = blur_radius(e, input.region.w);
        const f32 sx = stretch(e, kScaleX), sy = stretch(e, kScaleY);
        const bool softEdges = !rack_ || e.b(kRackSoftBorders);
        static constexpr CommonSampler rackSamplers[] = {
            CommonSampler::LinearBorder, CommonSampler::LinearClamp, CommonSampler::LinearMirror,
        };
        const CommonSampler sampler = softEdges ? CommonSampler::LinearBorder
            : rackSamplers[std::min(e.e(kRackEdges), 2u)];
        // Um disco de raio r na escala 1/k é um disco de raio r/k: reduzir não
        // muda o desenho e prende o custo por pixel.
        const u32 k = reduction_for(radius * std::max(sx, sy), 20.0f);
        const Rect region = softEdges
            ? spread_region(input.region, radius * sx, radius * sy, e.placement, margin)
            : input.region;
        u32 w = 0, h = 0;
        ctx.region_size(region, input.texel_scale_x() / static_cast<f32>(k), w, h);

        EffectUniforms u;
        u.uvMap = EffectBuildContext::uv_map(region, input.region);
        const f32 texelScaleX = (w > 0 && region.w > 0.0f) ? static_cast<f32>(w) / region.w : 1.0f;
        const f32 texelScaleY = (h > 0 && region.h > 0.0f) ? static_cast<f32>(h) / region.h : 1.0f;
        u.texel = Vec4{1.0f / input.width, 1.0f / input.height, texelScaleX, texelScaleY};
        // O raio é medido em TEXELS da textura reduzida: por isso a divisão.
        u.p0 = Vec4{radius * input.texel_scale_x(), e.f(kHighlightBoost) / 100.0f,
                    static_cast<f32>(e.e(kIrisSides)), e.f(kIrisSharpness) / 100.0f};
        // Preview adaptativo (8E): a qualidade (anéis do disco) cai junto com
        // `effect_quality`; o export e a prévia do catálogo usam 1 (intocados).
        const f32 quality = std::clamp(e.f(kQuality) * ctx.resources().effect_quality(), 1.0f, 6.0f);
        u.p1 = Vec4{e.f(kIrisRotation), std::round(6.0f + quality * 3.0f), std::round(quality),
                    e.f(kMix) / 100.0f};
        const f32 curvature = std::isfinite(e.f(kIrisCurvature)) ? std::clamp(e.f(kIrisCurvature) / 100.0f, -1.0f, 1.0f) : 0.0f;
        u.p3 = Vec4{e.b(kOnlyBlur) ? 1.0f : 0.0f, curvature, sx, sy};

        FGTexture source = input.texture;
        if (rack_) {
            u.p2 = {bounded(e.f(kRackGamma), 0.1f, 8.0f, 1.0f),
                    bounded(e.f(kRackThreshold), 0.0f, 100.0f, 90.0f) * 0.01f,
                    bounded(e.f(kRackBokeh), -100.0f, 100.0f, 0.0f) * 0.01f, 1.0f};
            const std::array<Vec4, 6> encode{};
            source = ctx.texture("rack-defocus-encoded", input.width, input.height);
            if (ctx.fullscreen_pass("rack-defocus-encoded", PassStage::Effects, source,
                                    ShaderId::effects_photographic_blur_frag, {PassTexture{input.texture}},
                                    encode.data(), sizeof(encode)) == kInvalidIndex) return Errc::PipelineCompileFailed;
        }
        out = LayerImage{ctx.texture("desfoque-lente", w, h), region, w, h};
        if (ctx.fullscreen_pass("desfoque-lente", PassStage::Effects, out.texture, ShaderId::effects_lens_blur_frag,
                                {PassTexture{source, {}, sampler}},
                                &u, sizeof(u)) == kInvalidIndex) {
            return Errc::PipelineCompileFailed;
        }
        if (rack_ && !softEdges && (w != input.width || h != input.height)) {
            // A full-width layer samples the reduced texture at sub-texel
            // positions at the frame edge. Promote with clamp to avoid
            // interpolating against transparent pixels beyond that edge.
            const FGTexture reduced = out.texture;
            const Vec4 uv{1.0f, 1.0f, 0.0f, 0.0f};
            out = LayerImage{ctx.texture("rack-defocus-resize", input.width, input.height),
                             input.region, input.width, input.height};
            if (ctx.fullscreen_pass("rack-defocus-resize", PassStage::Effects, out.texture, ShaderId::common_copy_frag,
                                    {PassTexture{reduced, {}, CommonSampler::LinearClamp}}, &uv, sizeof(uv)) == kInvalidIndex) {
                return Errc::PipelineCompileFailed;
            }
        }
        return OkStatus;
    }

private:
    static f32 bounded(f32 value, f32 lower, f32 upper, f32 fallback) noexcept {
        return std::clamp(std::isfinite(value) ? value : fallback, lower, upper);
    }

    static f32 rack_width(const EffectEval& e) noexcept {
        const f32 from = bounded(e.f(kRadius), 0.0f, 100.0f, 8.8f);
        const f32 to = bounded(e.f(kRackTarget), 0.0f, 100.0f, 0.0f);
        const f32 progress = bounded(e.b(kRackAuto) ? e.clipProgress : e.f(kRackProgress) * 0.01f,
                                     0.0f, 1.0f, 0.0f);
        return 0.005f * std::lerp(from, to, progress);
    }

    f32 blur_radius(const EffectEval& e, f32 fallbackWidth) const noexcept {
        if (!rack_) return std::max(0.0f, e.f(kRadius));
        const f32 width = e.placement && e.placement->layerWidth
            ? static_cast<f32>(e.placement->layerWidth) : fallbackWidth;
        return rack_width(e) * width;
    }

    bool rack_;
};

// -----------------------------------------------------------------------------
// Colorama
// -----------------------------------------------------------------------------
class Colorama final : public Effect {
public:
    enum : u32 { kPhase = 0, kCycles, kSaturation, kBrightness, kInput, kMix, kInvert,
                 kChroma, kOffset, kGain, kTint };

    const EffectInfo& info() const noexcept override {
        // Por pixel, mas com passe próprio (arco-íris mapeado), sem ColorOp:
        // como PerPixel o EffectGraph o tirava do plano e ele não desenhava.
        static const EffectInfo i{effect_keys::kColorama, "Colorama", "Cor", EffectClass::Neighborhood};
        return i;
    }
    void declare_parameters(ParameterRegistry& p) const override {
        static const char* const kInputs[] = {"Luminância", "Matiz", "Vermelho", "Verde", "Azul"};
        p.add_float("phase", "Fase", 0.0f, -10.0f, 10.0f, kParamAnimatable, "voltas");
        p.add_float("cycles", "Ciclos", 1.0f, 0.05f, 20.0f, kParamAnimatable);
        p.add_float("saturation", "Saturação", 100.0f, 0.0f, 200.0f, kParamAnimatable | kParamPercent, "%");
        p.add_float("brightness", "Brilho", 100.0f, 0.0f, 200.0f, kParamAnimatable | kParamPercent, "%");
        p.add_enum("input", "Entrada", kInputs, 5, 0);
        p.add_float("mix", "Mistura", 100.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.add_bool("invert", "Inverter o arco-íris", false);
        p.add_float("chroma", "Peso do croma", 100.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.add_float("offset", "Deslocamento", 0.0f, -1.0f, 1.0f, kParamAnimatable);
        p.add_float("gain", "Ganho", 1.0f, 0.05f, 5.0f, kParamAnimatable);
        p.add_color("tint", "Tingir", Vec4{1, 1, 1, 1});
    }
    bool is_identity(const EffectEval& e) const noexcept override { return e.f(kMix) < 0.01f; }
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        v[kCycles] = ParamValue::scalar(1.6f);
        v[kSaturation] = ParamValue::scalar(130.0f);
        return true;
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& input, f32,
                 LayerImage& out) const override {
        EffectUniforms u = base_uniforms(input);
        u.p0 = Vec4{e.f(kPhase), e.f(kCycles), e.f(kSaturation) / 100.0f, e.f(kBrightness) / 100.0f};
        u.p1 = Vec4{static_cast<f32>(e.e(kInput)), e.f(kMix) / 100.0f, e.b(kInvert) ? 1.0f : 0.0f,
                    e.f(kChroma) / 100.0f};
        u.p2 = Vec4{e.f(kOffset), e.f(kGain), 0.0f, 0.0f};
        u.color = e.color(kTint);
        return single_pass(ctx, ShaderId::effects_colorama_frag, input, u, "colorama", out);
    }
};

} // namespace

void register_light_effects(EffectRegistry& r) {
    (void)r.add(std::make_unique<DeepGlow>());
    (void)r.add(std::make_unique<Hotspots>());
    (void)r.add(std::make_unique<ChromaticHalo>(ChromaticHalo::Model::Highlights));
    (void)r.add(std::make_unique<ChromaticHalo>(ChromaticHalo::Model::Shadows));
    (void)r.add(std::make_unique<ChromaticHalo>(ChromaticHalo::Model::Outline));
    (void)r.add(std::make_unique<PatternedHalo>(PatternedHalo::Model::Aura));
    (void)r.add(std::make_unique<PatternedHalo>(PatternedHalo::Model::Rainbow));
    (void)r.add(std::make_unique<PatternedHalo>(PatternedHalo::Model::Rings));
    (void)r.add(std::make_unique<PatternedHalo>(PatternedHalo::Model::Distance));
    (void)r.add(std::make_unique<MultiscaleGlow>());
    (void)r.add(std::make_unique<Halation>());
    (void)r.add(std::make_unique<Rays>());
    (void)r.add(std::make_unique<LightSweep>());
    (void)r.add(std::make_unique<LensBlur>());
    (void)r.add(std::make_unique<LensBlur>(true));
    (void)r.add(std::make_unique<Colorama>());
}

} // namespace aurea::builtin
