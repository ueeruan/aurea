// =============================================================================
//  Aurea / effects / builtin / DepthReliefEffect.cpp
//
//  Relevo 3D (IA) — ver include/aurea/effects/DepthRelief.hpp. O efeito pede
//  o mapa de profundidade da própria fonte no planejamento; a montagem 2D
//  devolve a camada intacta e o grupo 3D desenha a malha (SceneRenderer).
// =============================================================================
#include "BuiltinEffects.hpp"
#include "aurea/effects/DepthRelief.hpp"
#include <algorithm>
#include <cmath>

namespace aurea::depth_relief {
namespace {
f32 finite(f32 x, f32 fallback) noexcept { return std::isfinite(x) ? x : fallback; }
}
bool is_relief(EffectTypeId type) noexcept { return type == effect_type_id(effect_keys::kDepthRelief); }

f32 depth_of(const EffectEval& e) noexcept {
    if (!e.effect || !is_relief(e.effect->type_id()) || !e.values || e.count <= kDepth) return 0.0f;
    return std::clamp(finite(e.f(kDepth), 0.0f), 0.0f, kMaxDepth);
}

u32 fill(const EffectEval& e, const LayerImage& input, f32 layerW, f32 layerH, Scene& out) noexcept {
    const Vec4 eye = out.uniforms.eye;
    out = {};
    out.uniforms.eye = eye;
    const f32 depth = depth_of(e);
    if (!(depth > 0.0f) || !e.aux.valid() || !(input.region.w > 0.0f && input.region.h > 0.0f)) return 0;
    if (!(layerW > 0.0f) || !(layerH > 0.0f)) { layerW = input.region.w; layerH = input.region.h; }
    const f32 lo = finite(e.auxInfo.x, 0.0f), hi = finite(e.auxInfo.y, 1.0f);
    // Células no lado maior (a grade segue a proporção da camada). Teto de
    // 256² células (393 mil vértices gerados na GPU, sem buffer).
    static constexpr u32 kSides[4] = {64, 128, 192, 256};
    const u32 side = kSides[std::min(e.count > kDetail ? e.e(kDetail) : 1u, 3u)];
    const f32 aspect = input.region.w / input.region.h;
    u32 gx = side, gy = side;
    if (aspect >= 1.0f) gy = std::max(2u, static_cast<u32>(std::lround(side / aspect)));
    else gx = std::max(2u, static_cast<u32>(std::lround(side * aspect)));
    out.uniforms.src = Vec4{input.region.x, input.region.y, input.region.w, input.region.h};
    out.uniforms.layer = Vec4{layerW, layerH, lo, hi};
    const f32 focus = e.count > kFocus ? std::clamp(finite(e.f(kFocus), 50.0f) / 100.0f, 0.0f, 1.0f) : 0.5f;
    const f32 tear = e.count > kTear ? std::clamp(finite(e.f(kTear), 50.0f) / 100.0f, 0.0f, 1.0f) : 0.5f;
    const f32 smooth = e.count > kSmooth ? std::clamp(finite(e.f(kSmooth), 30.0f) / 100.0f, 0.0f, 1.0f) * 6.0f : 0.0f;
    const f32 shade = e.count > kShade ? std::clamp(finite(e.f(kShade), 0.0f) / 100.0f, 0.0f, 1.0f) : 0.0f;
    out.uniforms.shape = Vec4{depth, focus, tear, (e.count > kInvert && e.b(kInvert)) ? 1.0f : 0.0f};
    out.uniforms.grid = Vec4{static_cast<f32>(gx), static_cast<f32>(gy), shade, smooth};
    if (!(e.count > kPerspective && e.b(kPerspective))) out.uniforms.eye.w = 0.0f;
    out.fill = tear > 0.0f && (e.count <= kFill || e.b(kFill));
    out.depth = e.aux;
    out.cells = gx * gy;
    return out.cells;
}

} // namespace aurea::depth_relief

namespace aurea::builtin {
namespace {
using namespace depth_relief;
class DepthReliefEffect final : public Effect {
public:
    const EffectInfo& info() const noexcept override {
        static const EffectInfo i{effect_keys::kDepthRelief, "Relevo 3D (IA)", "3D", EffectClass::Domain};
        return i;
    }
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_float("depth", "Profundidade", 600.0f, 0.0f, 3000.0f, kParamAnimatable | kParamPixels, "px");
        p.typed_range(0, kMaxDepth);
        p.add_float("focus", "Plano da camada", 35.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        static const char* const details[] = {"Baixa", "Média", "Alta", "Máxima"};
        p.add_enum("detail", "Detalhe da malha", details, 4, 2);
        p.add_float("tear", "Rasgar bordas", 55.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.add_float("smooth", "Suavizar relevo", 30.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.add_bool("perspective", "Corrigir perspectiva", true);
        p.add_bool("invert", "Inverter profundidade", false);
        p.add_float("shade", "Sombreamento", 0.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.add_float("temporal", "Estabilizar no tempo", 70.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.add_bool("fill", "Preencher atrás das bordas", true);
        p.set_tip(0, "Só aparece com a camada 3D: mova a Câmera 3D para ver a paralaxe.");
        p.set_tip(1, "Que parte da profundidade fica no plano da camada (0% = o mais perto).");
        p.set_tip(3, "Separa quem está na frente do fundo, sem esticar a borda.");
        p.set_tip(5, "Da câmera padrão, a camada cobre exatamente o mesmo quadro.");
        p.set_tip(9, "Onde a câmera revela o que estava atrás, estende o fundo vizinho em vez de abrir um buraco.");
    }
    bool is_identity(const EffectEval& e) const noexcept override { return !(depth_of(e) > 0.0f); }
    void pipelines(std::vector<PipelineKey>&, SurfaceFormat) const override {}
    void resolve_resources(EffectEval& e) const noexcept override {
        e.aux = TextureHandle{};
        e.auxInfo = Vec4{0.0f, 1.0f, 0.0f, 0.0f};
        if (!e.resources || !(depth_of(e) > 0.0f)) return;
        DepthMapRequest req;
        req.host = e.layer;
        req.instance = e.instance;
        req.localTime = e.localTime;
        req.smoothing = e.count > kTemporal ? std::clamp(std::isfinite(e.f(kTemporal)) ? e.f(kTemporal) / 100.0f : 0.7f, 0.0f, 1.0f) : 0.7f;
        const DepthMapResult r = e.resources->depth_map(req);
        if (!r.texture.valid()) { e.auxInfo.w = r.failed ? 1.0f : 0.0f; return; }
        e.aux = r.texture;
        e.auxInfo = Vec4{r.lo, r.hi, 1.0f, 0.0f};
    }
    Status build(EffectBuildContext&, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        // No export o mapa é síncrono: sem ele a malha sairia plana em silêncio.
        if (e.auxInfo.w > 0) return Status{Errc::MediaSourceMissing, "Relevo 3D: mapa de profundidade indisponível"};
        out = in;
        return OkStatus;
    }
};
} // namespace
void register_depth_relief_effect(EffectRegistry& r) { (void)r.add(std::make_unique<DepthReliefEffect>()); }
} // namespace aurea::builtin
