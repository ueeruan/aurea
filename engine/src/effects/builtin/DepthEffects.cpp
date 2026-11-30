// =============================================================================
//  Aurea / effects / builtin / DepthEffects.cpp
//
//  Mapa de profundidade (IA): a profundidade estimada da FONTE da camada (a
//  foto ou o quadro do vídeo), em cinza — perto claro, longe escuro.
//
//  A rede (MiDaS v2.1 small, ai/DepthEstimator) roda a 256×256 fora da GPU de
//  render, uma vez por quadro-fonte (ai/DepthMapService); o renderer entrega o
//  mapa como textura no planejamento (`EffectResources::depth_map`) e este
//  passe só o amplia na GPU (bilinear), prende nos limites e mistura com a
//  camada. A estimativa é da fonte, não do resultado dos efeitos anteriores:
//  um efeito antes dele (cor, desfoque) não muda o mapa.
// =============================================================================
#include "BuiltinEffects.hpp"

#include "aurea/effects/AreaDeepLight.hpp"
#include "aurea/effects/EffectRegistry.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>

namespace aurea::builtin {
namespace {

f32 finite_or(f32 v, f32 fallback) noexcept { return std::isfinite(v) ? v : fallback; }

class DepthMapEffect final : public Effect {
public:
    enum : u32 { kMix = 0, kInvert, kSmoothing };

    const EffectInfo& info() const noexcept override {
        static const EffectInfo i{effect_keys::kDepthMap, "Mapa de profundidade (IA)", "Utilitário",
                                  EffectClass::Neighborhood};
        return i;
    }
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_float("mix", "Mistura", 100.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.add_bool("invert", "Inverter", false);
        p.add_float("smoothing", "Suavização", 70.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
    }
    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_depth_map_frag, work));
    }
    bool is_identity(const EffectEval& e) const noexcept override {
        return !(finite_or(e.f(kMix), 100.0f) > 0.0f);
    }
    void resolve_resources(EffectEval& e) const noexcept override {
        e.aux = TextureHandle{};
        e.auxInfo = Vec4{0.0f, 1.0f, 0.0f, 0.0f};
        // Sem camada = a prévia do catálogo (o renderer usa a foto das prévias).
        if (!e.resources) return;
        DepthMapRequest req;
        req.host = e.layer;
        req.instance = e.instance;
        req.localTime = e.localTime;
        req.smoothing = std::clamp(finite_or(e.f(kSmoothing), 70.0f) / 100.0f, 0.0f, 1.0f);
        const DepthMapResult r = e.resources->depth_map(req);
        if (!r.texture.valid()) { e.auxInfo.w = r.failed ? 1.0f : 0.0f; return; }
        e.aux = r.texture;
        e.auxInfo = Vec4{r.lo, r.hi, 1.0f, 0.0f};
        e.auxMapX = r.mapX;
        e.auxMapY = r.mapY;
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& input, f32,
                 LayerImage& out) const override {
        if (e.auxInfo.w > 0) return Status{Errc::MediaSourceMissing, "Depth map: model or source frame unavailable"};
        EffectUniforms u = base_uniforms(input);
        const bool has = e.aux.valid();
        u.p0 = Vec4{std::clamp(finite_or(e.f(kMix), 100.0f) / 100.0f, 0.0f, 1.0f), e.b(kInvert) ? 1.0f : 0.0f,
                    has ? 1.0f : 0.0f, 0.0f};
        u.p1 = Vec4{e.auxInfo.x, e.auxInfo.y, 0.0f, 0.0f};
        u.p2 = Vec4{input.region.x, input.region.y, input.region.w, input.region.h};
        // O mapa cobre a caixa NATURAL da camada (a fonte inteira).
        f32 lw = input.region.w, lh = input.region.h;
        if (e.placement && e.placement->layerWidth && e.placement->layerHeight) {
            lw = static_cast<f32>(e.placement->layerWidth);
            lh = static_cast<f32>(e.placement->layerHeight);
        }
        u.p3 = Vec4{lw, lh, 0.0f, 0.0f};
        if (e.auxMapX.w > 0.0f && e.auxMapY.w > 0.0f) {
            // Camada de ajuste: o mapa é da foto/vídeo abaixo — o ponto do
            // quadro vai ao px dela (`color` = linhas, p3.zw = deslocamento).
            u.p0.w = 1.0f;
            u.color = Vec4{e.auxMapX.x, e.auxMapX.y, e.auxMapY.x, e.auxMapY.y};
            u.p3 = Vec4{e.auxMapX.w, e.auxMapY.w, e.auxMapX.z, e.auxMapY.z};
        }
        out = input;
        out.texture = ctx.texture("profundidade", input.width, input.height);
        // Sem mapa (camada sem foto/vídeo, rede indisponível, quadro ainda
        // calculando no preview), o slot recebe a própria entrada e o shader
        // devolve a camada como está.
        const PassTexture depth = has ? PassTexture{{}, e.aux, CommonSampler::LinearClamp}
                                      : PassTexture{input.texture, {}, CommonSampler::LinearClamp};
        if (ctx.fullscreen_pass("profundidade", PassStage::Effects, out.texture, ShaderId::effects_depth_map_frag,
                                {PassTexture{input.texture, {}, CommonSampler::LinearClamp}, depth},
                                &u, sizeof(u)) == kInvalidIndex) {
            return Errc::PipelineCompileFailed;
        }
        return OkStatus;
    }
};

struct SceneLightUniforms {
    EffectUniforms base{};
    Vec4 fillColor{};
    Vec4 depthTransform{};
    Vec4 depthOffset{};
    Vec4 material{};
    Vec4 lightGeometry{};
    Vec4 vfxMaps{};
    Vec4 rimLight{};
    Vec4 rimColor{};
    Vec4 sideLight{};
    Vec4 sideColor{};
};
static_assert(sizeof(SceneLightUniforms) == 272, "layout std140 de scene_light.frag");

class AreaDeepLightEffect final : public Effect {
public:
    enum : u32 { kMix = 0, kIntensity, kAzimuth, kElevation, kSoftness, kKeyColor,
                 kFill, kFillColor, kExposure, kContrast, kSaturation, kUseDepth };

    const EffectInfo& info() const noexcept override {
        static const EffectInfo i{effect_keys::kAreaDeepLight, "Luz de cena", "Cor", EffectClass::Neighborhood};
        return i;
    }
    void declare_parameters(ParameterRegistry& p) const override {
        constexpr u16 animPct = kParamAnimatable | kParamPercent;
        static constexpr const char* outputs[] = {"Luz clássica", "Luz 3D", "Alfa", "Profundidade",
            "Normais", "Cor base", "Rugosidade", "Especular", "Metálico", "Luz por passes VFX"};
        static constexpr const char* lightTypes[] = {"Direcional", "Pontual"};
        p.add_float("mix", "Mistura", 100, 0, 100, animPct, "%");
        p.add_float("intensity", "Luz principal", 70, 0, 200, animPct, "%");
        p.add_angle("azimuth", "Direção", -42, -180, 180);
        p.add_angle("elevation", "Altura", 35, 0, 90);
        p.add_float("softness", "Difusão", 65, 0, 100, animPct, "%");
        p.add_color("key_color", "Cor da luz", {1.0f, 0.93f, 0.82f, 1.0f});
        p.add_float("fill", "Preenchimento", 32, 0, 100, animPct, "%");
        p.add_color("fill_color", "Cor do preenchimento", {0.79f, 0.88f, 1.0f, 1.0f});
        p.add_float("exposure", "Exposição", 0, -3, 3, kParamAnimatable, "EV");
        p.add_float("contrast", "Contraste", 8, -50, 100, animPct, "%");
        p.add_float("saturation", "Saturação", 100, 0, 200, animPct, "%");
        p.add_bool("use_depth", "Usar profundidade estimada", true);
        p.add_enum("output", "Saída", outputs, std::size(outputs), 0);
        p.add_float("roughness", "Rugosidade", 55, 0, 100, animPct, "%");
        p.add_float("specular", "Especular", 50, 0, 100, animPct, "%");
        p.add_float("metallic", "Metálico", 0, 0, 100, animPct, "%");
        p.add_enum("light_type", "Tipo de luz", lightTypes, 2, 0);
        p.add_float("light_distance", "Distância da luz", 1.15f, 0.35f, 4, kParamAnimatable, "");
        p.add_float("delight", "Reduzir luz original", 55, 0, 100, animPct, "%");
        p.add_layer_ref("vfx_base_color", "Mapa de cor base");
        p.add_layer_ref("vfx_normals", "Mapa de normais");
        p.add_layer_ref("vfx_roughness", "Mapa de rugosidade");
        p.add_layer_ref("vfx_specular", "Mapa especular");
        p.add_layer_ref("vfx_depth", "Mapa de profundidade");
        p.add_layer_ref("vfx_alpha", "Mapa alfa");
        p.add_layer_ref("vfx_metallic", "Mapa metálico");
        p.add_bool("vfx_invert_depth", "Inverter profundidade", false);
        p.add_bool("intrinsic", "Estimativa por região", false, kParamHidden);
        p.add_float("rim_intensity", "Intensidade do recorte", 0, 0, 200, animPct, "%");
        p.add_angle("rim_azimuth", "Direção do recorte", -20, -180, 180);
        p.add_angle("rim_elevation", "Altura do recorte", 18, 0, 90);
        p.add_float("rim_softness", "Difusão do recorte", 30, 0, 100, animPct, "%");
        p.add_color("rim_color", "Cor da luz de recorte", {1.f, .91f, .78f, 1.f});
        p.add_float("side_intensity", "Intensidade da luz lateral", 0, 0, 200, animPct, "%");
        p.add_angle("side_azimuth", "Direção da luz lateral", 90, -180, 180);
        p.add_angle("side_elevation", "Altura da luz lateral", 24, 0, 90);
        p.add_float("side_softness", "Difusão da luz lateral", 62, 0, 100, animPct, "%");
        p.add_color("side_color", "Cor da luz lateral", {.61f, .79f, 1.f, 1.f});
        const u32 relight = mode_bit(AreaLightOutput::Relight);
        const u32 mapped = mode_bit(AreaLightOutput::VfxMaps);
        p.set_enabled_by(kUseDepth, area_light_param::kOutput, mapped - 1u);
        p.set_enabled_by(area_light_param::kRoughness, area_light_param::kOutput, relight | mapped | mode_bit(AreaLightOutput::Roughness));
        p.set_enabled_by(area_light_param::kSpecular, area_light_param::kOutput, relight | mapped | mode_bit(AreaLightOutput::Specular));
        p.set_enabled_by(area_light_param::kMetallic, area_light_param::kOutput, relight | mapped | mode_bit(AreaLightOutput::Metallic));
        p.set_enabled_by(area_light_param::kLightType, area_light_param::kOutput, relight | mapped);
        p.set_enabled_by(area_light_param::kLightDistance, area_light_param::kLightType, 1u << 1);
        p.set_enabled_by(area_light_param::kDelight, area_light_param::kOutput, relight | mode_bit(AreaLightOutput::BaseColor));
        for (u32 i = area_light_param::kVfxBaseColor; i <= area_light_param::kVfxInvertDepth; ++i)
            p.set_enabled_by(i, area_light_param::kOutput, mapped);
        for (u32 i = area_light_param::kRimIntensity; i <= area_light_param::kSideColor; ++i)
            p.set_enabled_by(i, area_light_param::kOutput, relight | mapped);
        using namespace area_light_param;
        p.add_section("light", "Iluminação", {kIntensity, kAzimuth, kElevation, kSoftness, kKeyColor,
            kSideIntensity, kSideAzimuth, kSideElevation, kSideSoftness, kSideColor});
        p.add_section_range("fill_light", "Luz de preenchimento", kFill, kFillColor);
        p.add_section_range("grade", "Cor", kExposure, kSaturation);
        p.add_section_range("depth", "Profundidade", kUseDepth, kUseDepth);
        p.add_section_range("vfx_maps", "Passes VFX", area_light_param::kVfxBaseColor, area_light_param::kVfxInvertDepth);
        p.add_section_range("pbr_material", "Material", area_light_param::kRoughness, area_light_param::kMetallic);
        p.add_section("light_geometry", "Geometria da luz", {kLightType, kLightDistance, kDelight,
            kRimIntensity, kRimAzimuth, kRimElevation, kRimSoftness, kRimColor});
    }

    u32 input_layer_count() const noexcept override {
        return area_light_param::kVfxMetallic - area_light_param::kVfxBaseColor + 1;
    }
    i32 input_layer_param_at(u32 slot) const noexcept override {
        return slot < input_layer_count() ? static_cast<i32>(area_light_param::kVfxBaseColor + slot) : -1;
    }
    bool input_layer_uses_source(u32) const noexcept override { return true; }

    bool is_identity(const EffectEval& e) const noexcept override {
        const auto mode = output_mode(e);
        if (mode == AreaLightOutput::VfxMaps)
            return value(e, kMix, 100, 0, 100) == 0 || !map_ref(e, area_light_param::kVfxBaseColor)
                || !map_ref(e, area_light_param::kVfxNormals);
        if (mode >= AreaLightOutput::Alpha) return false;
        if (mode == AreaLightOutput::Relight) return value(e, kMix, 100, 0, 100) == 0;
        return value(e, kMix, 100, 0, 100) == 0 ||
            (!has_light(e) && value(e, kExposure, 0, -3, 3) == 0 &&
             value(e, kContrast, 8, -50, 100) == 0 && value(e, kSaturation, 100, 0, 200) == 100);
    }
    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_scene_light_frag, work));
    }
    void resolve_resources(EffectEval& e) const noexcept override {
        e.aux = {};
        e.auxInfo = {};
        const auto mode = output_mode(e);
        const bool needsDepth = mode == AreaLightOutput::Depth || mode == AreaLightOutput::Normals;
        const bool usesGeometry = mode == AreaLightOutput::Relight || mode == AreaLightOutput::BaseColor ||
            use_intrinsics(e, mode) ||
            (mode == AreaLightOutput::Classic && has_light(e));
        if (!e.resources || !e.layer || is_identity(e) || (!needsDepth && !(usesGeometry && e.b(kUseDepth)))) return;
        DepthMapRequest req;
        req.host = e.layer;
        req.instance = e.instance;
        req.localTime = e.localTime;
        req.smoothing = 0.75f;
        req.allowSpatialFallback = !needsDepth;
        const DepthMapResult depth = e.resources->depth_map(req);
        e.auxInfo = {depth.lo, depth.hi, 0, depth.failed ? 1.0f : 0.0f};
        if (!depth.texture.valid()) return;
        e.aux = depth.texture;
        e.auxMapX = depth.mapX;
        e.auxMapY = depth.mapY;
    }

    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& input, f32,
                 LayerImage& out) const override {
        out = input;
        if (is_identity(e)) return OkStatus;
        const auto mode = output_mode(e);
        if ((mode == AreaLightOutput::Depth || mode == AreaLightOutput::Normals) && e.auxInfo.w > 0)
            return Status{Errc::MediaSourceMissing, "VFX pass: depth model or source frame unavailable"};

        SceneLightUniforms u;
        u.base = base_uniforms(input);
        const Vec4 key = linear_light(e.color(kKeyColor));
        const Vec4 fill = linear_light(e.color(kFillColor));
        const f32 azimuth = value(e, kAzimuth, -42, -180, 180) * kDeg2Rad;
        const f32 elevation = value(e, kElevation, 35, 0, 90) * kDeg2Rad;
        const f32 reach = std::cos(elevation);
        u.base.p0 = {std::sin(azimuth) * reach, -std::cos(azimuth) * reach, std::sin(elevation),
                     key.w * value(e, kIntensity, 70, 0, 200) * 0.01f};
        u.base.p1 = {value(e, kMix, 100, 0, 100) * 0.01f, fill.w * value(e, kFill, 32, 0, 100) * 0.01f,
                     std::exp2(value(e, kExposure, 0, -3, 3)), 1.0f + value(e, kContrast, 8, -50, 100) * 0.01f};
        u.base.p2 = {input.region.x, input.region.y, input.region.w, input.region.h};

        f32 width = std::max(1.0f, input.region.w);
        f32 height = std::max(1.0f, input.region.h);
        if (e.placement && e.placement->layerWidth && e.placement->layerHeight) {
            width = static_cast<f32>(e.placement->layerWidth);
            height = static_cast<f32>(e.placement->layerHeight);
        }
        const bool hasDepth = e.aux.valid();
        const f32 softness = value(e, kSoftness, 65, 0, 100) * 0.01f;
        const f32 span = 1.5f + 3.0f * softness;
        const f32 depthRange = std::max(finite_or(e.auxInfo.y - e.auxInfo.x, 1.0f), 1e-4f);
        u.base.p3 = {1.0f / width, 1.0f / height, hasDepth ? 12.0f / (depthRange * span) : 0.0f,
                     0.85f - 0.40f * softness};
        u.base.color = {key.x, key.y, key.z, 1.0f / std::sqrt(reach * reach + 0.85f * 0.85f)};
        u.fillColor = {fill.x, fill.y, fill.z, value(e, kSaturation, 100, 0, 200) * 0.01f};
        u.depthTransform = {u.base.p3.x, 0, 0, u.base.p3.y};
        u.depthOffset = {0, 0, hasDepth ? 1.0f : 0.0f, softness};
        u.material = {value(e, area_light_param::kRoughness, 55, 0, 100) * 0.01f,
                      value(e, area_light_param::kSpecular, 50, 0, 100) * 0.01f,
                      value(e, area_light_param::kMetallic, 0, 0, 100) * 0.01f,
                      value(e, area_light_param::kDelight, 55, 0, 100) * 0.01f};
        u.lightGeometry = {static_cast<f32>(mode),
                           value(e, area_light_param::kLightType, 0, 0, 1),
                           value(e, area_light_param::kLightDistance, 1.15f, 0.35f, 4),
                           hasDepth ? finite_or(e.auxInfo.x, 0.0f) : 0.0f};
        if (mode == AreaLightOutput::Relight || mode == AreaLightOutput::VfxMaps) {
            set_supplemental_light(e, area_light_param::kRimIntensity, u.rimLight, u.rimColor);
            set_supplemental_light(e, area_light_param::kSideIntensity, u.sideLight, u.sideColor);
        }
        if (hasDepth && e.auxMapX.w > 0 && e.auxMapY.w > 0) {
            u.depthTransform = {e.auxMapX.x / e.auxMapX.w, e.auxMapX.y / e.auxMapX.w,
                                e.auxMapY.x / e.auxMapY.w, e.auxMapY.y / e.auxMapY.w};
            u.depthOffset.x = e.auxMapX.z / e.auxMapX.w;
            u.depthOffset.y = e.auxMapY.z / e.auxMapY.w;
        }
        if (hasDepth) {
            // Passos nos eixos do fosco, calculados uma vez por passe.
            const auto& map = u.depthTransform;
            const f32 stride = span / 256.0f;
            const f32 dx = stride / std::max(std::hypot(map.x, map.z), 1e-10f);
            const f32 dy = stride / std::max(std::hypot(map.y, map.w), 1e-10f);
            u.base.texel = {map.x * dx, map.z * dx, map.y * dy, map.w * dy};
        }

        const PassTexture source{input.texture, {}, CommonSampler::LinearClamp};
        const PassTexture depth = hasDepth ? PassTexture{{}, e.aux, CommonSampler::LinearClamp} : source;
        constexpr u32 materialSlot = 2 + area_light_param::kVfxMetallic - area_light_param::kVfxBaseColor + 1;
        constexpr u32 texCount = materialSlot + 1;
        std::array<PassTexture, texCount> textures;
        textures.fill(source);
        textures[1] = depth;
        if (mode == AreaLightOutput::VfxMaps) {
            u32 bits = 0;
            for (u32 i = 0; i < input_layer_count(); ++i) {
                const auto* map = ctx.layer_input(map_ref(e, area_light_param::kVfxBaseColor + i), true);
                if (!map) continue;
                bits |= 1u << i;
                textures[2 + i] = {map->texture, {}, CommonSampler::LinearClamp};
            }
            if ((bits & 3u) != 3u) return OkStatus;
            u.vfxMaps = {static_cast<f32>(bits), value(e, area_light_param::kVfxInvertDepth, 0, 0, 1), 0, 0};
        }
        if (use_intrinsics(e, mode)) {
            // Estimate slowly changing light and material fields on a small
            // surface. The final pass applies them to the unfiltered source.
            constexpr f32 maxSide = 320.0f;
            const f32 scale = std::min(1.0f, maxSide / std::max(1u, std::max(input.width, input.height)));
            const u32 w = std::max(1u, static_cast<u32>(std::lround(input.width * scale)));
            const u32 h = std::max(1u, static_cast<u32>(std::lround(input.height * scale)));
            const FGTexture material = ctx.texture("area-vfx-material", w, h);
            SceneLightUniforms analysis = u;
            analysis.lightGeometry.x = 10.0f; // Internal shader pass, never serialized.
            if (ctx.fullscreen_pass("area-vfx-estimar", PassStage::Effects, material, ShaderId::effects_scene_light_frag,
                                    textures.data(), texCount, &analysis, sizeof(analysis)) == kInvalidIndex)
                return Errc::PipelineCompileFailed;
            textures[materialSlot] = {material, {}, CommonSampler::LinearClamp};
            u.vfxMaps.z = 1.0f;
        }
        out.texture = ctx.texture("luz-cena", input.width, input.height);
        if (ctx.fullscreen_pass("luz-cena", PassStage::Effects, out.texture, ShaderId::effects_scene_light_frag,
                                textures.data(), texCount, &u, sizeof(u)) == kInvalidIndex) {
            return Errc::PipelineCompileFailed;
        }
        return OkStatus;
    }

private:
    static bool use_intrinsics(const EffectEval& e, AreaLightOutput mode) noexcept {
        return e.count > area_light_param::kIntrinsic && e.b(area_light_param::kIntrinsic) &&
            (mode == AreaLightOutput::Relight || (mode >= AreaLightOutput::BaseColor && mode <= AreaLightOutput::Metallic));
    }
    static constexpr u32 mode_bit(AreaLightOutput mode) noexcept { return 1u << static_cast<u32>(mode); }
    static AreaLightOutput output_mode(const EffectEval& e) noexcept {
        if (e.count <= area_light_param::kOutput) return AreaLightOutput::Classic;
        const f32 mode = e.f(area_light_param::kOutput);
        if (!std::isfinite(mode) || mode < 0.0f || mode > static_cast<f32>(AreaLightOutput::VfxMaps))
            return AreaLightOutput::Classic;
        return static_cast<AreaLightOutput>(e.e(area_light_param::kOutput));
    }
    static u64 map_ref(const EffectEval& e, u32 param) noexcept {
        return param < e.count ? e.value(param).ref : 0;
    }
    static f32 value(const EffectEval& e, u32 param, f32 fallback, f32 min, f32 max) noexcept {
        return param < e.count ? std::clamp(finite_or(e.f(param), fallback), min, max) : fallback;
    }
    static f32 channel(f32 v) noexcept { return std::clamp(finite_or(v, 1.0f), 0.0f, 1.0f); }
    static Vec4 linear_light(Vec4 c) noexcept {
        return {Color::srgb_to_linear(channel(c.x)), Color::srgb_to_linear(channel(c.y)),
                Color::srgb_to_linear(channel(c.z)), channel(c.w)};
    }
    static void set_supplemental_light(const EffectEval& e, u32 intensityParam, Vec4& direction, Vec4& color) noexcept {
        const f32 power = value(e, intensityParam, 0, 0, 200) * 0.01f;
        if (power <= 0 || e.count <= intensityParam + 4) return;
        const Vec4 tint = linear_light(e.color(intensityParam + 4));
        if (tint.w <= 0) return;
        const f32 azimuth = value(e, intensityParam + 1, 0, -180, 180) * kDeg2Rad;
        const f32 elevation = value(e, intensityParam + 2, 0, 0, 90) * kDeg2Rad;
        const f32 reach = std::cos(elevation);
        direction = {std::sin(azimuth) * reach, -std::cos(azimuth) * reach, std::sin(elevation), power * tint.w};
        color = {tint.x, tint.y, tint.z, value(e, intensityParam + 3, 50, 0, 100) * 0.01f};
    }
    static bool has_light(const EffectEval& e) noexcept {
        return (value(e, kIntensity, 70, 0, 200) > 0 && channel(e.color(kKeyColor).w) > 0) ||
               (value(e, kFill, 32, 0, 100) > 0 && channel(e.color(kFillColor).w) > 0);
    }
};

} // namespace

void register_depth_effects(EffectRegistry& r) {
    (void)r.add(std::make_unique<DepthMapEffect>());
    (void)r.add(std::make_unique<AreaDeepLightEffect>());
}

} // namespace aurea::builtin
