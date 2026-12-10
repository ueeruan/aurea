// =============================================================================
//  Aurea / effects / builtin / DepthLightEffect.cpp
//
//  Luz 3D (IA) — 1.1.6 "Cena 3D": a foto, o PNG ou o vídeo vira uma malha 3D
//  pela profundidade da IA e é reiluminado por uma luz pontual de verdade
//  (posição x/y, distância, cor, alcance) com sombra projetada, reflexo,
//  oclusão, contraluz e halo — o método dos tutoriais de "depth map 3D
//  lighting" do After Effects (Mir 3) e do Blender, num efeito só.
//  Shader: shaders/effects/depth_light.frag.
// =============================================================================
#include "BuiltinEffects.hpp"
#include <algorithm>
#include <cmath>

namespace aurea::builtin {
namespace {

struct DepthLightUniforms {
    Vec4 uvMap, texel, l1, c1, l2, c2, p2, p3, amb, surf, shade, halo, flags, lines, offset;
};
static_assert(sizeof(DepthLightUniforms) == 15 * sizeof(Vec4));

f32 finite(f32 x, f32 fallback) noexcept { return std::isfinite(x) ? x : fallback; }
f32 percent(const EffectEval& e, u32 i, f32 fallback) noexcept {
    return e.count > i ? std::clamp(finite(e.f(i), fallback) / 100.0f, 0.0f, 1.0f) : fallback / 100.0f;
}
/// "Distância da luz" (0 = no fundo, 100 = colada na câmera) → proximidade
/// no mesmo eixo do mapa (pode passar à frente do que está mais perto).
f32 light_near(f32 v) noexcept { return -0.3f + 2.2f * v; }

class DepthLight final : public Effect {
public:
    enum : u32 { kIntensity = 0, kLight, kLightZ, kColor, kReach, kAmbient, kAmbientColor, kOcclusion,
                 kRelief, kDetail, kSpecular, kGloss, kShadows, kSoftness, kRim, kHalo, kHaloSize,
                 kLight2, kLight2Pos, kLight2Z, kLight2Color, kLight2Intensity, kQuality, kLightOnly, kInvert };

    const EffectInfo& info() const noexcept override {
        static const EffectInfo i{effect_keys::kDepthLight, "Luz 3D (IA)", "Luz", EffectClass::Neighborhood};
        return i;
    }
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_float("intensity", "Intensidade", 220.0f, 0.0f, 1000.0f, kParamAnimatable | kParamPercent, "%");
        p.add_point2("light", "Posição da luz", Vec2{0.32f, 0.34f}, -1.0f, 2.0f, kParamAnimatable | kParamRelative);
        p.add_float("light_z", "Distância da luz", 72.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.add_color("color", "Cor da luz", Vec4{1.0f, 0.9f, 0.78f, 1.0f});
        p.add_float("reach", "Alcance", 55.0f, 1.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.add_float("ambient", "Luz do ambiente", 4.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.add_color("ambient_color", "Cor do ambiente", Vec4{0.62f, 0.7f, 1.0f, 1.0f});
        p.add_float("occlusion", "Oclusão nos cantos", 55.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.add_float("relief", "Relevo da luz", 60.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.add_float("detail", "Detalhe da textura", 30.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.add_float("specular", "Reflexo", 45.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.add_float("gloss", "Brilho da superfície", 50.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.add_float("shadows", "Sombras", 85.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.add_float("softness", "Suavidade da sombra", 40.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.add_float("rim", "Contraluz", 70.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.add_float("halo", "Halo da luz", 20.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.add_float("halo_size", "Tamanho do halo", 70.0f, 1.0f, 1500.0f, kParamAnimatable | kParamPixels, "px");
        p.add_bool("light2", "Segunda luz", false);
        p.add_point2("light2_pos", "Posição da segunda luz", Vec2{0.82f, 0.22f}, -1.0f, 2.0f, kParamAnimatable | kParamRelative);
        p.add_float("light2_z", "Distância da segunda luz", 25.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.add_color("light2_color", "Cor da segunda luz", Vec4{0.3f, 0.55f, 1.0f, 1.0f});
        p.add_float("light2_intensity", "Intensidade da segunda luz", 160.0f, 0.0f, 1000.0f, kParamAnimatable | kParamPercent, "%");
        static const char* const qualities[] = {"Rápida", "Boa", "Máxima"};
        p.add_enum("quality", "Qualidade", qualities, 3, 1);
        p.add_bool("light_only", "Só a luz", false);
        p.add_bool("invert", "Inverter profundidade", false);
        p.add_section("light_section", "Luz", {0, 1, 2, 3, 4});
        p.add_section("ambient_section", "Escuridão e ambiente", {5, 6, 7});
        p.add_section("surface_section", "Superfície", {8, 9, 10, 11, 12, 13, 14});
        p.add_section("halo_section", "Halo", {15, 16});
        p.add_section("light2_section", "Segunda luz", {17, 18, 19, 20, 21});
        p.set_tip(2, "0% = no fundo da cena; 100% = colada na câmera. No meio, a luz passa entre o sujeito e o fundo.");
        p.set_tip(5, "Quanto da cena aparece sem a luz. Baixo = escuro de verdade: só o que a luz toca acende.");
        p.set_tip(8, "Altura do relevo para a luz: mais alto deixa a forma 3D mais marcada.");
        p.set_tip(12, "Sombra projetada pelo relevo: o que fica entre o ponto e a luz bloqueia.");
        p.set_tip(14, "Quando a luz passa atrás do sujeito, a borda virada para ela acende.");
    }
    bool is_identity(const EffectEval&) const noexcept override { return false; }
    f32 input_margin(const EffectEval&) const noexcept override { return 0.0f; }
    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_depth_light_frag, work));
    }
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        v[kLight] = ParamValue::vec2(0.36f, 0.32f);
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
        if (!r.texture.valid()) return;   // sem mapa: luz num plano (nunca falha o export)
        e.aux = r.texture;
        e.auxInfo = Vec4{r.lo, r.hi, 1.0f, 0.0f};
        e.auxMapX = r.mapX;
        e.auxMapY = r.mapY;
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& input, f32,
                 LayerImage& out) const override {
        const EffectUniforms base = base_uniforms(input);
        DepthLightUniforms u{};
        u.uvMap = base.uvMap;
        u.texel = base.texel;
        const f32 lw = e.placement && e.placement->layerWidth ? static_cast<f32>(e.placement->layerWidth) : input.region.w;
        const f32 lh = e.placement && e.placement->layerHeight ? static_cast<f32>(e.placement->layerHeight) : input.region.h;
        const f32 lx = e.placement && e.placement->layerWidth ? 0.0f : input.region.x;
        const f32 ly = e.placement && e.placement->layerHeight ? 0.0f : input.region.y;
        const f32 diag = std::sqrt(lw * lw + lh * lh);
        const auto at = [&](u32 i, Vec2 fallback) {
            const Vec2 rel = e.p2(i);
            return Vec2{lx + finite(rel.x, fallback.x) * lw, ly + finite(rel.y, fallback.y) * lh};
        };
        const auto lin = [](Vec4 c) { return c; };   // as cores dos parâmetros já chegam lineares
        const Vec2 a = at(kLight, Vec2{0.32f, 0.34f});
        const f32 reachPct = percent(e, kReach, 55.0f);
        const f32 reach = diag * (0.03f + 0.6f * reachPct * reachPct);
        u.l1 = Vec4{a.x, a.y, light_near(percent(e, kLightZ, 72.0f)),
                    std::clamp(finite(e.f(kIntensity), 220.0f) / 100.0f, 0.0f, 10.0f)};
        const Vec4 col = lin(e.color(kColor));
        u.c1 = Vec4{col.x, col.y, col.z, reach};
        if (e.b(kLight2)) {
            const Vec2 b = at(kLight2Pos, Vec2{0.82f, 0.22f});
            u.l2 = Vec4{b.x, b.y, light_near(percent(e, kLight2Z, 25.0f)),
                        std::clamp(finite(e.f(kLight2Intensity), 160.0f) / 100.0f, 0.0f, 10.0f)};
            const Vec4 c2 = lin(e.color(kLight2Color));
            u.c2 = Vec4{c2.x, c2.y, c2.z, reach};
        }
        u.p2 = Vec4{input.region.x, input.region.y, input.region.w, input.region.h};
        const bool has = e.aux.valid();
        u.p3 = Vec4{lw, lh, e.auxInfo.x, e.auxInfo.y};
        const f32 ambient = percent(e, kAmbient, 4.0f);
        const Vec4 ac = lin(e.color(kAmbientColor));
        u.amb = Vec4{ac.x * ambient, ac.y * ambient, ac.z * ambient, percent(e, kOcclusion, 55.0f)};
        // Altura do relevo em px: o perto (1) sobe até ~0,45 do lado maior.
        const f32 height = std::max(lw, lh) * 0.45f * percent(e, kRelief, 60.0f) + 1.0f;
        const f32 gloss = percent(e, kGloss, 50.0f);
        u.surf = Vec4{height, percent(e, kSpecular, 45.0f) * 1.6f, 6.0f + gloss * gloss * 150.0f, percent(e, kDetail, 30.0f)};
        static constexpr f32 kSteps[3] = {10.0f, 22.0f, 40.0f};
        const f32 q = std::clamp(ctx.resources().effect_quality(), 0.25f, 1.0f);
        u.shade = Vec4{percent(e, kShadows, 85.0f), percent(e, kSoftness, 40.0f), percent(e, kRim, 70.0f),
                       std::max(4.0f, std::round(kSteps[std::min(e.e(kQuality), 2u)] * q))};
        u.halo = Vec4{percent(e, kHalo, 20.0f), std::clamp(finite(e.f(kHaloSize), 70.0f), 1.0f, 1500.0f),
                      e.b(kLightOnly) ? 1.0f : 0.0f, has ? 1.0f : 0.0f};
        u.flags = Vec4{e.b(kInvert) ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f};
        if (has && e.auxMapX.w > 0.0f && e.auxMapY.w > 0.0f) {
            // Camada de ajuste: a profundidade é da foto/vídeo abaixo dela.
            u.flags.y = 1.0f;
            u.lines = Vec4{e.auxMapX.x, e.auxMapX.y, e.auxMapY.x, e.auxMapY.y};
            u.offset = Vec4{e.auxMapX.z, e.auxMapY.z, 0.0f, 0.0f};
            u.p3.x = e.auxMapX.w;
            u.p3.y = e.auxMapY.w;
        }
        out = input;
        out.texture = ctx.texture("luz-3d", input.width, input.height);
        const PassTexture depth = has ? PassTexture{{}, e.aux, CommonSampler::LinearClamp}
                                      : PassTexture{input.texture, {}, CommonSampler::LinearClamp};
        if (ctx.fullscreen_pass("luz-3d", PassStage::Effects, out.texture, ShaderId::effects_depth_light_frag,
                                {PassTexture{input.texture, {}, CommonSampler::LinearClamp}, depth},
                                &u, sizeof(u)) == kInvalidIndex) {
            return Errc::PipelineCompileFailed;
        }
        return OkStatus;
    }
};
} // namespace
void register_depth_light_effect(EffectRegistry& r) { (void)r.add(std::make_unique<DepthLight>()); }
} // namespace aurea::builtin
