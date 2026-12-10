// =============================================================================
//  Aurea / effects / builtin / VolumetricLightEffect.cpp
//
//  Luz volumétrica (IA) — 1.1.6 "Cena 3D": feixes de luz na névoa e poeira
//  que brilha dentro deles, em foto, PNG ou vídeo, com a profundidade da IA
//  decidindo o que bloqueia a luz e quanto ar há até o fundo
//  (shaders/effects/volumetric_light.frag).
// =============================================================================
#include "BuiltinEffects.hpp"
#include <algorithm>
#include <cmath>

namespace aurea::builtin {
namespace {

struct VolumetricUniforms {
    Vec4 uvMap, texel, p0, p1, p2, p3, p4, p5, p6, color, fog, lines, offset;
};
static_assert(sizeof(VolumetricUniforms) == 13 * sizeof(Vec4));

f32 finite(f32 x, f32 fallback) noexcept { return std::isfinite(x) ? x : fallback; }
f32 percent(const EffectEval& e, u32 i, f32 fallback) noexcept {
    return e.count > i ? std::clamp(finite(e.f(i), fallback) / 100.0f, 0.0f, 1.0f) : fallback / 100.0f;
}

class VolumetricLight final : public Effect {
public:
    enum : u32 { kIntensity = 0, kLight, kColor, kSource, kThreshold, kLength, kDecay, kRadius,
                 kLightDepth, kOcclusion, kFog, kFogColor, kFogGlow, kDust, kDustSize, kDustSpeed,
                 kQuality, kLightOnly, kInvert, kSurface, kRim };

    const EffectInfo& info() const noexcept override {
        static const EffectInfo i{effect_keys::kVolumetricLight, "Luz volumétrica (IA)", "Luz", EffectClass::Neighborhood};
        return i;
    }
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_float("intensity", "Intensidade", 120.0f, 0.0f, 600.0f, kParamAnimatable | kParamPercent, "%");
        p.add_point2("light", "Ponto de luz", Vec2{0.22f, 0.18f}, -1.0f, 2.0f, kParamAnimatable | kParamRelative);
        p.add_color("color", "Cor da luz", Vec4{1.0f, 0.86f, 0.62f, 1.0f});
        static const char* const sources[] = {"Áreas claras (janela, céu)", "Ponto de luz"};
        p.add_enum("source", "Fonte da luz", sources, 2, 0);
        p.add_float("threshold", "Limite das áreas claras", 70.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.add_float("length", "Comprimento dos feixes", 85.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.add_float("decay", "Alcance", 70.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.add_float("radius", "Tamanho da luz", 140.0f, 1.0f, 2000.0f, kParamAnimatable | kParamPixels, "px");
        p.add_float("light_depth", "Profundidade da luz", 90.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.add_float("occlusion", "Bloqueio pela profundidade", 100.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.add_float("fog", "Névoa", 20.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.add_color("fog_color", "Cor da névoa", Vec4{0.32f, 0.34f, 0.33f, 1.0f});
        p.add_float("fog_glow", "Névoa acesa pela luz", 70.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.add_float("dust", "Poeira", 45.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.add_float("dust_size", "Tamanho da poeira", 2.5f, 0.5f, 20.0f, kParamAnimatable | kParamPixels, "px");
        p.add_float("dust_speed", "Movimento da poeira", 30.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        static const char* const qualities[] = {"Rápida", "Boa", "Máxima"};
        p.add_enum("quality", "Qualidade", qualities, 3, 1);
        p.add_bool("light_only", "Só a luz", false);
        p.add_bool("invert", "Inverter profundidade", false);
        p.add_float("surface", "Luz nas superfícies", 70.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.add_float("rim", "Contraluz na borda", 100.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.add_section("light_section", "Luz", {1, 2, 3, 4, 7, 8, 19, 20});
        p.add_section("rays_section", "Feixes", {5, 6, 9, 16});
        p.add_section("air_section", "Névoa e poeira", {10, 11, 12, 13, 14, 15});
        p.set_tip(8, "A luz está pelo menos tão longe quanto isto (100% = no fundo, como uma janela); o que está mais perto que ela faz sombra no feixe.");
        p.set_tip(9, "Usa a profundidade da IA: objetos à frente da luz bloqueiam os feixes.");
        p.set_tip(19, "A luz bate no sujeito e no fundo como se estivesse na cena: ilumina o lado virado para ela, acende a borda em contraluz e faz sombra.");
        p.set_tip(20, "Acende a borda do que está na frente, do lado da luz (cabelo e ombro em contraluz).");
    }
    bool is_identity(const EffectEval& e) const noexcept override {
        return !(percent(e, kIntensity, 120.0f) > 0.0f) && !(percent(e, kFog, 20.0f) > 0.0f) && !e.b(kLightOnly);
    }
    f32 input_margin(const EffectEval&) const noexcept override { return 0.0f; }
    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_volumetric_light_frag, work));
    }
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        v[kLight] = ParamValue::vec2(0.30f, 0.20f);
        v[kThreshold] = ParamValue::scalar(62.0f);
        return true;
    }
    void resolve_resources(EffectEval& e) const noexcept override {
        e.aux = TextureHandle{};
        e.auxInfo = Vec4{0.0f, 1.0f, 0.0f, 0.0f};
        if (!e.resources) return;
        DepthMapRequest req;
        req.host = e.layer;
        req.instance = e.instance;
        req.localTime = e.localTime;
        req.smoothing = 0.8f;
        const DepthMapResult r = e.resources->depth_map(req);
        if (!r.texture.valid()) return;   // sem mapa: a luz sai sem bloqueio (nunca falha o export)
        e.aux = r.texture;
        e.auxInfo = Vec4{r.lo, r.hi, 1.0f, 0.0f};
        e.auxMapX = r.mapX;
        e.auxMapY = r.mapY;
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& input, f32,
                 LayerImage& out) const override {
        const EffectUniforms base = base_uniforms(input);
        VolumetricUniforms u{};
        u.uvMap = base.uvMap;
        u.texel = base.texel;
        const f32 lw = e.placement && e.placement->layerWidth ? static_cast<f32>(e.placement->layerWidth) : input.region.w;
        const f32 lh = e.placement && e.placement->layerHeight ? static_cast<f32>(e.placement->layerHeight) : input.region.h;
        const f32 lx = e.placement && e.placement->layerWidth ? 0.0f : input.region.x;
        const f32 ly = e.placement && e.placement->layerHeight ? 0.0f : input.region.y;
        const Vec2 rel = e.p2(kLight);
        const Vec2 light{lx + finite(rel.x, 0.5f) * lw, ly + finite(rel.y, 0.5f) * lh};
        static constexpr f32 kSamples[3] = {32.0f, 64.0f, 112.0f};
        u.p0 = Vec4{std::clamp(finite(e.f(kIntensity), 120.0f) / 100.0f, 0.0f, 6.0f), percent(e, kLength, 85.0f),
                    percent(e, kThreshold, 70.0f), percent(e, kDecay, 70.0f)};
        u.p1 = Vec4{light.x, light.y, kSamples[std::min(e.e(kQuality), 2u)], e.e(kSource) == 1 ? 1.0f : 0.0f};
        u.p2 = Vec4{input.region.x, input.region.y, input.region.w, input.region.h};
        const bool has = e.aux.valid();
        u.p3 = Vec4{lw, lh, e.auxInfo.x, e.auxInfo.y};
        // "Profundidade da luz" 100% = atrás de tudo: perto da luz = 0.
        u.p4 = Vec4{percent(e, kFog, 20.0f), percent(e, kOcclusion, 100.0f), 1.0f - percent(e, kLightDepth, 90.0f), has ? 1.0f : 0.0f};
        const f64 seconds = e.time_frames() / std::max(e.framesPerSecond, 1.0);
        const f32 speed = percent(e, kDustSpeed, 30.0f) * 2.0f;
        u.p5 = Vec4{percent(e, kDust, 45.0f) * 0.55f, std::clamp(finite(e.f(kDustSize), 2.5f), 0.5f, 20.0f),
                    static_cast<f32>(std::fmod(seconds * speed, 10000.0)),
                    std::clamp(finite(e.f(kRadius), 140.0f), 1.0f, 2000.0f)};
        u.p6 = Vec4{e.b(kLightOnly) ? 1.0f : 0.0f, e.b(kInvert) ? 1.0f : 0.0f, 0.0f, percent(e, kFogGlow, 70.0f)};
        u.color = e.color(kColor);
        u.fog = e.color(kFogColor);
        if (has && e.auxMapX.w > 0.0f && e.auxMapY.w > 0.0f) {
            // Camada de ajuste: a profundidade é da foto/vídeo abaixo dela.
            u.p6.z = 1.0f;
            u.lines = Vec4{e.auxMapX.x, e.auxMapX.y, e.auxMapY.x, e.auxMapY.y};
            u.offset = Vec4{e.auxMapX.z, e.auxMapY.z, 0.0f, 0.0f};
            u.p3.x = e.auxMapX.w;
            u.p3.y = e.auxMapY.w;
        }
        u.offset.z = e.b(kLightOnly) ? 0.0f : percent(e, kSurface, 70.0f);   // luz nas superfícies
        u.offset.w = percent(e, kRim, 100.0f);
        out = input;
        out.texture = ctx.texture("luz-volumetrica", input.width, input.height);
        const PassTexture depth = has ? PassTexture{{}, e.aux, CommonSampler::LinearClamp}
                                      : PassTexture{input.texture, {}, CommonSampler::LinearClamp};
        if (ctx.fullscreen_pass("luz-volumetrica", PassStage::Effects, out.texture, ShaderId::effects_volumetric_light_frag,
                                {PassTexture{input.texture, {}, CommonSampler::LinearClamp}, depth},
                                &u, sizeof(u)) == kInvalidIndex) {
            return Errc::PipelineCompileFailed;
        }
        return OkStatus;
    }
};
} // namespace
void register_volumetric_light_effect(EffectRegistry& r) { (void)r.add(std::make_unique<VolumetricLight>()); }
} // namespace aurea::builtin
