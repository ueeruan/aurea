// =============================================================================
//  Aurea / effects / builtin / BendEffect.cpp
//
//  Bend (2.0.0): a camada inteira — ou só o trecho do alcance — vira um arco, com
//  o resto seguindo reto na direção em que ele terminou. Serve para texto, faixa,
//  foto e vídeo; animar a curvatura dá o balanço. Especificado pela função e
//  escrito do zero; o shader (bend_arc.frag) faz a conta inversa num passe só.
// =============================================================================
#include "BuiltinEffects.hpp"

#include <algorithm>
#include <cmath>

namespace aurea::builtin {
namespace {

f32 bend_bounded(f32 value, f32 fallback, f32 low, f32 high) noexcept {
    return std::isfinite(value) ? std::clamp(value, low, high) : fallback;
}

class Bend final : public Effect {
public:
    enum : u32 { kAngle = 0, kDirection, kCenter, kRange, kMix };
    const EffectInfo& info() const noexcept override {
        static const EffectInfo i{"aurea.distort.bend_arc", "Bend", "Distorcer", EffectClass::Domain};
        return i;
    }
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_angle("angle", "Curvatura", 90.0f, -360.0f, 360.0f);
        p.add_angle("direction", "Direção", 0.0f);
        p.add_point2("center", "Centro", Vec2{0.5f, 0.5f}, -1.0f, 2.0f, kParamAnimatable | kParamRelative);
        p.add_float("range", "Alcance", 100.0f, 1.0f, 200.0f, kParamAnimatable | kParamPercent, "%");
        p.add_float("mix", "Mistura", 100.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
    }
    bool needs_full_input() const noexcept override { return true; }
    bool is_identity(const EffectEval& e) const noexcept override {
        return std::fabs(bend_bounded(e.f(kAngle), 0.0f, -360.0f, 360.0f)) < 0.01f || e.f(kMix) < 0.01f;
    }
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        v[kAngle] = ParamValue::scalar(110.0f);
        return true;
    }
    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_bend_arc_frag, work));
    }
    f32 input_margin(const EffectEval& e) const noexcept override {
        // Um arco não leva nenhum ponto mais longe do que a diagonal da camada a partir do centro.
        const f32 w = e.placement ? static_cast<f32>(e.placement->layerWidth) : 0.0f;
        const f32 h = e.placement ? static_cast<f32>(e.placement->layerHeight) : 0.0f;
        const Vec2 c = e.p2(kCenter);
        const f32 cx = bend_bounded(c.x, 0.5f, -1.0f, 2.0f), cy = bend_bounded(c.y, 0.5f, -1.0f, 2.0f);
        return 2.0f * std::hypot(w * std::max(std::fabs(cx), std::fabs(1.0f - cx)), h * std::max(std::fabs(cy), std::fabs(1.0f - cy)));
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& input, f32 margin, LayerImage& out) const override {
        const f32 w = e.placement && e.placement->layerWidth ? static_cast<f32>(e.placement->layerWidth) : input.region.w;
        const f32 h = e.placement && e.placement->layerHeight ? static_cast<f32>(e.placement->layerHeight) : input.region.h;
        const Vec2 rel = e.p2(kCenter);
        const Vec2 center{bend_bounded(rel.x, 0.5f, -1.0f, 2.0f) * w, bend_bounded(rel.y, 0.5f, -1.0f, 2.0f) * h};
        const f32 angle = bend_bounded(e.f(kAngle), 0.0f, -360.0f, 360.0f) * kDeg2Rad;
        const f32 turn = std::remainder(bend_bounded(e.f(kDirection), 0.0f, -360000.0f, 360000.0f), 360.0f) * kDeg2Rad;
        const Vec2 axis{std::cos(turn), std::sin(turn)}, side{-axis.y, axis.x};
        const f32 length = std::max(1.0f, (std::fabs(axis.x) * w + std::fabs(axis.y) * h) * bend_bounded(e.f(kRange), 100.0f, 1.0f, 200.0f) * 0.01f);
        const f32 radius = length / angle, half = 0.5f * length;

        // A entrada, medida no comprimento (s) e na altura (t).
        const Rect& r = input.region;
        f32 s0 = 0, s1 = 0, t0 = 0, t1 = 0;
        for (u32 i = 0; i < 4; ++i) {
            const f32 x = r.x + ((i & 1u) ? r.w : 0.0f) - center.x, y = r.y + ((i & 2u) ? r.h : 0.0f) - center.y;
            const f32 s = x * axis.x + y * axis.y, t = x * side.x + y * side.y;
            if (i == 0) { s0 = s1 = s; t0 = t1 = t; }
            s0 = std::min(s0, s); s1 = std::max(s1, s); t0 = std::min(t0, t); t1 = std::max(t1, t);
        }
        // Além do centro do arco a camada passaria por cima dela mesma: ali ela termina.
        const f32 lo = radius < 0.0f ? std::max(t0, radius) : t0, hi = radius > 0.0f ? std::min(t1, radius) : t1;
        f32 x0 = 0, y0 = 0, x1 = 0, y1 = 0;
        bool first = true;
        const auto reach = [&](f32 s, f32 t) {
            const f32 on = std::clamp(s, -half, half), a = on / radius, c = std::cos(a), n = std::sin(a);
            const f32 u = (radius - t) * n + (s - on) * c, v = radius - (radius - t) * c + (s - on) * n;
            const f32 x = center.x + axis.x * u + side.x * v, y = center.y + axis.y * u + side.y * v;
            if (first) { x0 = x1 = x; y0 = y1 = y; first = false; }
            x0 = std::min(x0, x); x1 = std::max(x1, x); y0 = std::min(y0, y); y1 = std::max(y1, y);
        };
        constexpr u32 kSteps = 96;
        for (u32 i = 0; i <= kSteps; ++i) {
            const f32 s = s0 + (s1 - s0) * static_cast<f32>(i) / static_cast<f32>(kSteps);
            reach(s, lo); reach(s, hi);
            // As pontas retas têm a altura inteira, mesmo do lado de dentro do arco.
            if (std::fabs(s) >= half) { reach(s, t0); reach(s, t1); }
        }
        // Entre dois passos a curva sobe no máximo a flecha do arco; e a mistura mostra a original.
        const f32 reachMax = std::fabs(radius) + std::max(std::fabs(t0), std::fabs(t1));
        const f32 step = (s1 - s0) / static_cast<f32>(kSteps) / std::fabs(radius);
        const f32 pad = std::min(reachMax * step * step * 0.125f, 0.05f * (length + t1 - t0)) + 2.0f / std::max(0.001f, input.texel_scale_x());
        Rect region{x0, y0, x1 - x0, y1 - y0};
        if (e.f(kMix) < 99.99f) {
            const f32 rx = std::min(region.x, r.x), ry = std::min(region.y, r.y);
            region = Rect{rx, ry, std::max(region.x + region.w, r.x + r.w) - rx, std::max(region.y + region.h, r.y + r.h) - ry};
        }
        region = spread_region(region, pad, pad, e.placement, margin);
        u32 tw = 0, th = 0;
        ctx.region_size(region, input.texel_scale_x(), tw, th);

        EffectUniforms u;
        u.uvMap = Vec4{region.x, region.y, region.w, region.h};
        u.texel = Vec4{r.x, r.y, std::max(r.w, 1e-4f), std::max(r.h, 1e-4f)};
        u.p0 = Vec4{center.x, center.y, axis.x, axis.y};
        u.p1 = Vec4{angle, length, bend_bounded(e.f(kMix), 100.0f, 0.0f, 100.0f) * 0.01f, 0.0f};
        u.p3 = Vec4{region.w / static_cast<f32>(std::max(1u, tw)), region.h / static_cast<f32>(std::max(1u, th)), 0.0f, 0.0f};
        out = {ctx.texture("bend-arc", tw, th), region, tw, th};
        if (ctx.fullscreen_pass("bend-arc", PassStage::Effects, out.texture, ShaderId::effects_bend_arc_frag,
                                {PassTexture{input.texture, {}, CommonSampler::LinearBorder}}, &u, sizeof(u)) == kInvalidIndex)
            return Errc::PipelineCompileFailed;
        return OkStatus;
    }
};

} // namespace

void register_bend_effect(EffectRegistry& r) { (void)r.add(std::make_unique<Bend>()); }

} // namespace aurea::builtin
