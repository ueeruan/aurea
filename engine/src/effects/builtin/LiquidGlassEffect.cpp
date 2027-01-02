// =============================================================================
//  Liquid Glass (Estilizar) — uma peça de vidro sobre o que está embaixo.
//
//  Feito para a CAMADA DE AJUSTE: o vidro pega a composição inteira abaixo
//  dela. Em foto e vídeo ele age sobre a própria camada; em texto e forma a
//  camada VIRA o vidro (o renderer divide a pilha como no Copiar fundo, ver
//  `Renderer::prepare`), e o que aparece dentro é o fundo.
//
//  A forma sai de, nesta ordem: a camada escolhida em "Camada da forma", a
//  máscara da camada de ajuste, o alfa da própria camada, ou um retângulo de
//  canto contínuo (cápsula, retângulo, círculo). "Juntar formas" põe uma
//  segunda peça que se funde à primeira; numa máscara ou texto ela fecha os
//  vãos entre partes próximas.
//
//  Medidas em % do LADO MENOR da camada: a mesma peça em 16:9 e em 9:16.
//  O "Vidro líquido" antigo (aurea.distort.liquid_glass) fica só para os
//  projetos salvos. Os índices ficam fixos: só se acrescenta no fim.
// =============================================================================
#include "BuiltinEffects.hpp"

#include "aurea/timeline/Layer.hpp"

#include <algorithm>
#include <cmath>
#include <memory>

namespace aurea::builtin {
namespace {

f32 glass_value(f32 v, f32 fallback, f32 lo, f32 hi) noexcept { return std::isfinite(v) ? std::clamp(v, lo, hi) : fallback; }

class LiquidLens final : public Effect {
public:
    enum : u32 {
        kShape = 0, kStyle, kCenter, kWidth, kHeight, kCorner, kStrength, kEdge, kLightAngle, kRim, kBlur, kAdapt,
        kVibrance, kDispersion, kShadow, kTint, kJoin, kCenterB, kWidthB, kHeightB, kMerge, kShapeLayer, kMix, kCount
    };
    static_assert(kCount == 23, "índices gravados nos projetos: só se acrescenta no fim");
    enum : u32 { kFormAuto = 0, kFormCapsule, kFormRect, kFormCircle, kFormLayer };

    const EffectInfo& info() const noexcept override {
        static const EffectInfo i{effect_keys::kLiquidLens, "Liquid Glass", "Estilizar", EffectClass::Domain};
        return i;
    }

    void declare_parameters(ParameterRegistry& p) const override {
        constexpr u16 percent = kParamAnimatable | kParamPercent;
        static const char* const forms[] = {"Automática", "Cápsula", "Retângulo", "Círculo", "Da camada"};
        static const char* const styles[] = {"Comum", "Transparente"};
        p.add_enum("shape", "Forma", forms, 5, kFormAuto);
        p.add_enum("style", "Tipo de vidro", styles, 2, 0);
        p.add_point2("center", "Centro", {0.5f, 0.5f}, -1, 2, kParamAnimatable | kParamRelative);
        p.add_float("width", "Largura", 74, 1, 200, percent, "%");
        p.typed_range(1, 1000);
        p.add_float("height", "Altura", 24, 1, 200, percent, "%");
        p.typed_range(1, 1000);
        p.add_float("corner", "Raio dos cantos", 45, 0, 100, percent, "%");
        p.add_float("strength", "Refração", 100, 0, 200, percent, "%");
        p.add_float("edge", "Espessura da borda", 6, 0.5f, 20, percent, "%");
        p.set_step(kEdge, 0.1f);
        p.add_angle("light_angle", "Direção da luz", 235);
        p.add_float("rim", "Brilho da borda", 100, 0, 200, percent, "%");
        p.add_float("blur", "Desfoque do vidro", 100, 0, 400, percent, "%");
        p.add_float("adapt", "Adaptar ao fundo", 100, 0, 200, percent, "%");
        p.add_float("vibrance", "Vibração", 100, 0, 300, percent, "%");
        p.add_float("dispersion", "Dispersão cromática", 100, 0, 400, percent, "%");
        p.add_float("shadow", "Sombra", 100, 0, 250, percent, "%");
        p.add_color("tint", "Cor do vidro", {0.35f, 0.65f, 1, 0});
        p.add_bool("join", "Juntar formas", false);
        p.add_point2("center_b", "Centro da segunda forma", {0.5f, 0.72f}, -1, 2, kParamAnimatable | kParamRelative);
        p.add_float("width_b", "Largura da segunda forma", 24, 1, 200, percent, "%");
        p.typed_range(1, 1000);
        p.add_float("height_b", "Altura da segunda forma", 24, 1, 200, percent, "%");
        p.typed_range(1, 1000);
        p.add_float("merge", "Suavidade da junção", 40, 0, 100, percent, "%");
        p.add_layer_ref("shape_layer", "Camada da forma");
        p.add_float("mix", "Mistura", 100, 0, 100, percent, "%");
        p.set_enabled_by(kCorner, kShape, 1u << kFormRect);
        for (const u32 k : {u32{kCenterB}, u32{kWidthB}, u32{kHeightB}, u32{kMerge}}) p.set_enabled_by(k, kJoin, 1);
        p.set_tip(kShape, "Automática: cápsula, ou a máscara desenhada na camada de ajuste. "
                          "Em texto e forma, a própria camada vira o vidro.");
    }

    bool is_identity(const EffectEval& e) const noexcept override { return !(e.f(kMix) > 0.0f); }
    bool needs_full_input() const noexcept override { return true; }
    i32 input_layer_param() const noexcept override { return static_cast<i32>(kShapeLayer); }

    bool consumes_layer_mask(const EffectEval& e) const noexcept override {
        const u32 form = e.e(kShape);
        return (form == kFormAuto || form == kFormLayer) && e.value(kShapeLayer).ref == 0;
    }

    /// O alfa da própria camada é a forma (texto e forma que o renderer não
    /// pôde dividir, ou "Da camada" numa foto recortada).
    void resolve_resources(EffectEval& e) const noexcept override {
        const Layer* l = e.layer;
        const u32 form = e.e(kShape);
        const bool own = l && !l->adjustment && l->kind != LayerKind::Adjustment
            && (form == kFormLayer || (form == kFormAuto && (l->kind == LayerKind::Text || l->kind == LayerKind::Shape)));
        e.auxInfo.x = own ? 1.0f : 0.0f;
    }

    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_liquid_lens_frag, work));
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_liquid_soften_frag, work));
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_liquid_field_frag, work));
    }

    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        const auto f = [&](u32 k, f32 lo, f32 hi, f32 fallback) { return glass_value(e.f(k), fallback, lo, hi); };
        const LayerPlacement* pl = e.placement;
        const f32 lw = pl && pl->layerWidth ? static_cast<f32>(pl->layerWidth) : in.region.w;
        const f32 lh = pl && pl->layerHeight ? static_cast<f32>(pl->layerHeight) : in.region.h;
        const Vec2 nominal = pl ? pl->relativeScale : Vec2{1.0f, 1.0f};
        const f32 S = std::max(1.0f, std::min(lw * nominal.x, lh * nominal.y));
        const f32 pixel = in.region.w / static_cast<f32>(std::max(1u, in.width));
        const bool clear = e.e(kStyle) == 1;
        const bool join = e.b(kJoin);
        const f32 merge = f(kMerge, 0, 100, 40) * 0.01f;

        // --- A forma ----------------------------------------------------------
        const LayerImage* mask = nullptr;
        Mat4 maskFromLayer = Mat4::identity();
        Vec4 pick{0, 0, 0, 1};
        if (const u64 ref = e.value(kShapeLayer).ref) {
            mask = ctx.layer_input(ref);
            if (mask && pl) maskFromLayer = pl->compFromLayer;
        } else if (ctx.layer_mask().valid()) mask = &ctx.layer_mask();
        else if (e.auxInfo.x > 0.5f) mask = &in;
        const bool field = mask && mask->valid();

        const auto piece = [&](u32 center, u32 width, u32 height, f32& radius) {
            const Vec2 c = e.p2(center);
            f32 w = f(width, 1, 1000, 74) * 0.01f * S, h = f(height, 1, 1000, 24) * 0.01f * S;
            const u32 form = e.e(kShape);
            if (form == kFormCircle && center == kCenter) w = h = std::sqrt(w * h);
            const f32 half = 0.5f * std::min(w, h);
            radius = form == kFormRect && center == kCenter ? half * f(kCorner, 0, 100, 45) * 0.01f : half;
            return Vec4{glass_value(c.x, 0.5f, -10, 10) * lw, glass_value(c.y, 0.5f, -10, 10) * lh, 0.5f * w, 0.5f * h};
        };
        struct Uniforms {
            Vec4 region, soft, shapeA, shapeB, form, optics, look, light, tint, frame, maskX, maskY, pick;
        } u{};
        f32 ra = 0, rb = 0;
        u.region = {in.region.x, in.region.y, in.region.w, in.region.h};
        u.shapeA = piece(kCenter, kWidth, kHeight, ra);
        u.shapeB = piece(kCenterB, kWidthB, kHeightB, rb);
        u.form = {ra, rb, std::max(merge * 0.25f * S, 1e-3f), field ? 2.0f : join ? 1.0f : 0.0f};
        f32 T = std::max(f(kEdge, 0.5f, 20, 6) * 0.01f * S, 1.5f * pixel);
        if (!field) {
            f32 small = std::min(u.shapeA.z, u.shapeA.w);
            if (join) small = std::min(small, std::min(u.shapeB.z, u.shapeB.w));
            T = std::max(std::min(T, 0.92f * small), 0.5f * pixel);
        }
        const f32 angle = f(kLightAngle, -360000, 360000, 235) * kDeg2Rad;
        const f32 reach = 0.13f * S;
        u.optics = {T, f(kStrength, 0, 200, 100) * 0.01f, f(kDispersion, 0, 400, 100) * 0.01f, std::max(pixel, 0.22f * T)};
        u.look = {f(kRim, 0, 200, 100) * 0.01f, f(kAdapt, 0, 200, 100) * 0.01f, f(kVibrance, 0, 300, 100) * 0.01f,
                  f(kShadow, 0, 250, 100) * 0.01f};
        u.light = {std::cos(angle), std::sin(angle), S / 1080.0f, clear ? 1.0f : 0.0f};
        const Vec4 tint = e.color(kTint);
        u.tint = {glass_value(tint.x, 1, 0, 1), glass_value(tint.y, 1, 0, 1), glass_value(tint.z, 1, 0, 1), glass_value(tint.w, 0, 0, 1)};
        u.frame = {f(kMix, 0, 100, 100) * 0.01f, S, pixel, 0};
        u.pick = pick;

        // --- A parte da imagem que o vidro toca -------------------------------
        // Presa a uma grade fixa: a redução não muda de fase com o movimento.
        Rect soft = in.region;
        if (!field) {
            const f32 pad = 0.03f * S + 4.0f * pixel, grid = 32.0f * pixel;
            f32 x0 = u.shapeA.x - u.shapeA.z, x1 = u.shapeA.x + u.shapeA.z, y0 = u.shapeA.y - u.shapeA.w, y1 = u.shapeA.y + u.shapeA.w;
            if (join) {
                x0 = std::min(x0, u.shapeB.x - u.shapeB.z); x1 = std::max(x1, u.shapeB.x + u.shapeB.z);
                y0 = std::min(y0, u.shapeB.y - u.shapeB.w); y1 = std::max(y1, u.shapeB.y + u.shapeB.w);
            }
            const f32 right = in.region.x + in.region.w, bottom = in.region.y + in.region.h;
            if (x1 + reach <= in.region.x || y1 + reach <= in.region.y || x0 - reach >= right || y0 - reach >= bottom) {
                out = in;   // a peça inteira está fora da imagem
                return OkStatus;
            }
            const auto snap = [grid](f32 v, f32 origin, bool up) {
                const f32 k = (v - origin) / grid;
                return origin + (up ? std::ceil(k) : std::floor(k)) * grid;
            };
            x0 = std::clamp(snap(x0 - pad, in.region.x, false), in.region.x, right - grid * 0.5f);
            y0 = std::clamp(snap(y0 - pad, in.region.y, false), in.region.y, bottom - grid * 0.5f);
            x1 = std::clamp(snap(x1 + pad, in.region.x, true), x0 + grid * 0.5f, std::max(right, x0 + grid * 0.5f));
            y1 = std::clamp(snap(y1 + pad, in.region.y, true), y0 + grid * 0.5f, std::max(bottom, y0 + grid * 0.5f));
            soft = Rect{x0, y0, x1 - x0, y1 - y0};
        }
        u.soft = {soft.x, soft.y, soft.w, soft.h};

        // --- Desfoques --------------------------------------------------------
        struct Level { FGTexture t{}; u32 w = 1, h = 1; };
        bool ok = true;
        struct Soften { Vec4 map, step; };
        const auto reduce = [&](FGTexture from, u32 w, u32 h, Vec4 map) {
            Level l{ctx.texture("liquid-reduz", w, h), w, h};
            const Soften s{map, {0.25f / static_cast<f32>(w) * map.x, 0.25f / static_cast<f32>(h) * map.y, 0, 0}};
            ok = ok && ctx.fullscreen_pass("liquid-reduz", PassStage::Effects, l.t, ShaderId::effects_liquid_soften_frag,
                                           {PassTexture{from, {}, CommonSampler::LinearClamp}}, &s, sizeof(s)) != kInvalidIndex;
            return l;
        };
        const auto soften = [&](Level l, f32 sigma, f32 mode) {
            if (sigma < 0.3f) return l;
            for (u32 axis = 0; axis < 2; ++axis) {
                const FGTexture t = ctx.texture("liquid-desfoca", l.w, l.h);
                const Soften s{{1, 1, 0, 0}, {axis ? 0.0f : 1.0f / static_cast<f32>(l.w), axis ? 1.0f / static_cast<f32>(l.h) : 0.0f,
                                              std::min(sigma, 7.0f), mode}};
                ok = ok && ctx.fullscreen_pass("liquid-desfoca", PassStage::Effects, t, ShaderId::effects_liquid_soften_frag,
                                               {PassTexture{l.t, {}, CommonSampler::LinearClamp}}, &s, sizeof(s)) != kInvalidIndex;
                l.t = t;
            }
            return l;
        };
        const auto texels = [](f32 v) { return static_cast<u32>(std::max(1.0f, std::ceil(v - 1e-3f))); };
        // Desce até a gaussiana caber em `limit` texels.
        const auto descend = [&](Level l, f32& scale, f32 sigma, f32 limit) {
            while (ok && sigma * scale > limit && std::max(l.w, l.h) > 4) {
                const f32 k = sigma * scale > 2.0f * limit ? 4.0f : 2.0f;
                scale /= k;
                l = reduce(l.t, std::max(1u, texels(soft.w * scale)), std::max(1u, texels(soft.h * scale)), {1, 1, 0, 0});
            }
            return l;
        };
        const f32 sigma = (clear ? 0.0016f : 0.0085f) * S * f(kBlur, 0, 400, 100) * 0.01f;
        f32 scale = 0.5f / pixel;
        Level half = reduce(in.texture, texels(soft.w * scale), texels(soft.h * scale), EffectBuildContext::uv_map(soft, in.region));
        const Level light = soften(half, 0.35f * sigma * scale, 1);
        f32 deepScale = scale;
        Level deep = descend(light, deepScale, sigma, 5.0f);
        deep = soften(deep, sigma * deepScale * 0.94f, 1);
        f32 wideScale = deepScale;
        Level wide = descend(deep, wideScale, 0.05f * S, 4.0f);
        wide = soften(wide, 0.05f * S * wideScale, 1);

        // --- Campo de distância de uma forma qualquer -------------------------
        FGTexture fieldTexture = wide.t, maskTexture = in.texture;
        if (field) {
            const auto& m = maskFromLayer.col;
            const Rect& r = mask->region;
            u.maskX = {m[0].x / r.w, m[1].x / r.w, (m[3].x - r.x) / r.w, 0};
            u.maskY = {m[0].y / r.h, m[1].y / r.h, (m[3].y - r.y) / r.h, 0};
            maskTexture = mask->texture;
            const f32 longest = static_cast<f32>(std::max(in.width, in.height));
            const f32 k = std::min(1.0f, 960.0f / longest);
            const u32 w = texels(static_cast<f32>(in.width) * k), h = texels(static_cast<f32>(in.height) * k);
            const f32 unit = in.region.w / static_cast<f32>(w);
            const f32 grow = join ? merge * 0.10f * S : 0.0f;
            struct Field { Vec4 size, mode, region, maskX, maskY, pick, grow; } g{};
            g.size = {static_cast<f32>(w), static_cast<f32>(h), 1.0f / static_cast<f32>(w), 1.0f / static_cast<f32>(h)};
            g.region = u.region; g.maskX = u.maskX; g.maskY = u.maskY; g.pick = pick; g.grow = {grow, 0, 0, 0};
            const f32 limit = (std::max(T, reach + 0.02f * S) + 2.0f * grow) / unit + 2.0f;
            const auto step = [&](FGTexture from, f32 mode, f32 jump, const char* name) {
                const FGTexture t = ctx.texture(name, w, h);
                g.mode = {mode, jump, limit, unit};
                ok = ok && ctx.fullscreen_pass(name, PassStage::Effects, t, ShaderId::effects_liquid_field_frag,
                                               {PassTexture{from, {}, mode < 0.5f ? CommonSampler::LinearClamp : CommonSampler::NearestClamp}},
                                               &g, sizeof(g)) != kInvalidIndex;
                return t;
            };
            const auto distance = [&](FGTexture from, f32 seed, f32 resolve) {
                FGTexture t = step(from, seed, 0, "liquid-semente");
                u32 jump = 1;
                while (static_cast<f32>(jump) < 0.75f * limit && jump < 256) jump *= 2;
                for (; jump >= 1; jump /= 2) t = step(t, 1, static_cast<f32>(jump), "liquid-salto");
                return step(t, resolve, 0, "liquid-distancia");
            };
            FGTexture d = distance(mask->texture, 0, 2);
            // Crescer e encolher pela mesma medida fecha os vãos entre partes
            // próximas com curva, como gotas que se juntam.
            if (grow > unit) { d = distance(d, 3, 4); u.frame.w = 1.0f; }
            fieldTexture = soften(Level{d, w, h}, std::min(0.2f * T / unit, 6.0f), 2).t;
            u.optics.w = std::max(1.5f * unit, 0.18f * T);
        }

        out = in;
        out.texture = ctx.texture("liquid-lente", in.width, in.height);
        const PassTexture textures[] = {
            {in.texture, {}, CommonSampler::LinearClamp}, {light.t, {}, CommonSampler::LinearClamp},
            {deep.t, {}, CommonSampler::LinearClamp}, {wide.t, {}, CommonSampler::LinearClamp},
            {fieldTexture, {}, CommonSampler::LinearClamp}, {maskTexture, {}, CommonSampler::LinearClamp}};
        ok = ok && ctx.fullscreen_pass("liquid-lente", PassStage::Effects, out.texture, ShaderId::effects_liquid_lens_frag,
                                       textures, 6, &u, sizeof(u)) != kInvalidIndex;
        return ok ? OkStatus : Status{Errc::PipelineCompileFailed};
    }

    /// A miniatura: uma peça grande, no meio da foto.
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        if (v.size() < kCount) return false;
        v[kWidth].v[0] = 78;
        v[kHeight].v[0] = 44;
        v[kEdge].v[0] = 9;
        v[kBlur].v[0] = 60;
        return true;
    }
};

} // namespace

void register_liquid_lens_effect(EffectRegistry& r) { (void)r.add(std::make_unique<LiquidLens>()); }

} // namespace aurea::builtin
