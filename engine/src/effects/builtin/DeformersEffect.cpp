// =============================================================================
//  Aurea / effects / builtin / DeformersEffect.cpp
//
//  1.2.0 (F9) — Deformadores estilo Live2D (`aurea.rig.deformers`,
//  effects/Deformers.hpp). No planejamento o rig inteiro (parâmetros com os
//  keyframes, pêndulos, keyforms e a árvore de warps) é resolvido na CPU e a
//  camada deformada vira uma grade regular kRenderGrid² de pontos (px da
//  camada) numa textura RGBA32F — o MESMO desenho da Malha de deformação
//  (shaders effects/mesh_warp.*): triângulos texturizados com a camada.
//
//  Rig vazio ou tudo em repouso = nenhum passe (a camada sai idêntica).
// =============================================================================
#include "BuiltinEffects.hpp"
#include "aurea/effects/Deformers.hpp"
#include "aurea/timeline/Layer.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>

namespace aurea {
namespace builtin {
namespace {

struct DeformerUniforms {
    Vec4 region{};      // região de saída (px da camada)
    Vec4 inputRegion{}; // região da entrada
    Vec4 grid{};        // largura, altura da camada (px), pontos por eixo (gx, gy)
};

/// Ids estáveis dos parâmetros ocultos (o registro guarda o ponteiro).
const char* value_id(u32 p) {
    static char ids[deformer::kMaxParams][16] = {};
    static const bool ready = [] {
        for (u32 i = 0; i < deformer::kMaxParams; ++i) std::snprintf(ids[i], 16, "value%u", i);
        return true;
    }();
    (void)ready;
    return ids[p];
}

/// Valores dos parâmetros no instante: com a camada dona, guardados +
/// pêndulos (a mesma conta do palco); sem ela (prévia do catálogo), os
/// valores avaliados do efeito.
void values_of(const EffectEval& e, f32 out[deformer::kMaxParams]) {
    const Layer* owner = e.parameterLayer ? e.parameterLayer : e.layer;
    if (owner && e.instance) {
        deformer::values_at(*owner, *e.instance, e.time_frames(), e.framesPerSecond, out);
        return;
    }
    for (u32 p = 0; p < deformer::kMaxParams; ++p) {
        out[p] = 0.0f;
        if (!e.instance || !deformer::param_used(e.instance->deformerRig, static_cast<i32>(p)) || p >= e.count) continue;
        const DeformerParam& dp = e.instance->deformerRig.params[p];
        out[p] = std::clamp(e.f(deformer::value_param(p)), std::min(dp.min, dp.max), std::max(dp.min, dp.max));
    }
}

class DeformersEffect final : public Effect {
public:
    const EffectInfo& info() const noexcept override {
        static const EffectInfo i{deformer::kDeformersKey, "Deformadores", "Distort", EffectClass::Domain};
        return i;
    }

    void declare_parameters(ParameterRegistry& p) const override {
        // Só os valores dos parâmetros do rig (o keyframe mora aqui). Faixa
        // larga: a faixa de verdade é a do parâmetro (DeformerParam).
        for (u32 i = 0; i < deformer::kMaxParams; ++i)
            p.add_float(value_id(i), "Parâmetro", 0.0f, -100000.0f, 100000.0f, kParamAnimatable | kParamHidden);
    }

    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat f) const override {
        out.push_back(PipelineKey::graphics(ShaderId::effects_mesh_warp_vert, ShaderId::effects_mesh_warp_frag, f));
    }

    bool needs_full_input() const noexcept override { return true; }

    bool demo_values(EffectInstance& instance, std::vector<ParamValue>& values) const noexcept override {
        // Prévia do catálogo: uma grade que dobra o miolo para a direita.
        if (values.size() < deformer::kMaxParams) return false;
        DeformerRig rig;
        rig.params.push_back(DeformerParam{"Angle X", -30.0f, 30.0f, 0.0f});
        DeformerNode d;
        d.name = "Warp";
        d.cols = d.rows = 4;
        d.x0 = 0.1f; d.y0 = 0.1f; d.x1 = 0.9f; d.y1 = 0.9f;
        d.paramA = 0;
        const usize n = deformer::point_count(d);
        DeformerKeyform k0, k1;
        k0.a = 0.0f; k0.offsets.assign(n, Vec2{});
        k1.a = 30.0f; k1.offsets.assign(n, Vec2{});
        for (u32 r = 1; r < 4; ++r)
            for (u32 c = 1; c < 4; ++c) k1.offsets[r * 5 + c] = Vec2{0.12f, 0.0f};
        d.keyforms = {k0, k1};
        rig.deformers.push_back(std::move(d));
        instance.deformerRig = std::move(rig);
        values[deformer::value_param(0)].v[0] = 30.0f;
        return true;
    }

    bool is_identity(const EffectEval& e) const noexcept override {
        if (!e.instance) return false;   // fora do planejamento: decide no build
        const DeformerRig& rig = e.instance->deformerRig;
        if (rig.deformers.empty()) return true;
        f32 values[deformer::kMaxParams];
        values_of(e, values);
        deformer::Solved s;
        deformer::solve(rig, values, s);
        return s.identity;
    }

    void resolve_resources(EffectEval& e) const noexcept override {
        e.pathSamples.reset();
        e.aux = TextureHandle{};
        if (!e.instance || e.instance->deformerRig.deformers.empty() || !e.placement) return;
        const DeformerRig& rig = e.instance->deformerRig;
        f32 values[deformer::kMaxParams];
        values_of(e, values);
        deformer::Solved solved;
        deformer::solve(rig, values, solved);
        if (solved.identity) return;
        std::vector<Vec2> grid;
        const u32 g = deformer::kRenderGrid;
        deformer::tessellate(rig, solved, g, grid);
        const f32 w = static_cast<f32>(std::max(1u, e.placement->layerWidth));
        const f32 h = static_cast<f32>(std::max(1u, e.placement->layerHeight));
        // [0] = cabeçalho; depois um texel por ponto (px da camada).
        auto samples = std::make_shared<std::vector<Vec4>>();
        samples->reserve(grid.size() + 1);
        samples->push_back(Vec4{static_cast<f32>(g), static_cast<f32>(g), w, h});
        u64 key = 1469598103934665603ull ^ 0x44454657ull;
        for (const Vec2& p : grid) {
            const Vec2 q{std::isfinite(p.x) ? p.x : 0.0f, std::isfinite(p.y) ? p.y : 0.0f};
            samples->push_back(Vec4{q.x * w, q.y * h, 0.0f, 1.0f});
            u32 bits[2];
            std::memcpy(bits, &samples->back(), sizeof bits);
            key = (key ^ bits[0]) * 1099511628211ull;
            key = (key ^ bits[1]) * 1099511628211ull;
        }
        key = (key ^ g) * 1099511628211ull;
        if (e.resources) e.aux = e.resources->data_texture(key, samples->data() + 1, g, g);
        e.pathSamples = std::move(samples);
    }

    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32 margin,
                 LayerImage& out) const override {
        if (!e.pathSamples || e.pathSamples->size() < 5 || !e.aux.valid()) {
            out = in;
            return OkStatus;
        }
        const auto& s = *e.pathSamples;
        const u32 gx = static_cast<u32>(s[0].x), gy = static_cast<u32>(s[0].y);
        if (gx < 2 || gy < 2 || s.size() < static_cast<usize>(gx) * gy + 1) {
            out = in;
            return OkStatus;
        }
        f32 minX = 1e30f, minY = 1e30f, maxX = -1e30f, maxY = -1e30f;
        for (usize i = 1; i < s.size(); ++i) {
            minX = std::min(minX, s[i].x); maxX = std::max(maxX, s[i].x);
            minY = std::min(minY, s[i].y); maxY = std::max(maxY, s[i].y);
        }
        if (!(maxX > minX) || !(maxY > minY)) {
            out = in;
            return OkStatus;
        }
        Rect region = spread_region({minX, minY, maxX - minX, maxY - minY}, 0.0f, 0.0f, e.placement, margin);
        // Mesma grade de texels da entrada (como a Malha de deformação): a parte
        // que não mudou não é reamostrada.
        {
            const f32 tx = in.texel_scale_x(), ty = in.texel_scale_y();
            if (tx > 0.0f && ty > 0.0f && region.w > 0.0f && region.h > 0.0f) {
                const f32 x0 = in.region.x + std::floor((region.x - in.region.x) * tx + 1e-3f) / tx;
                const f32 y0 = in.region.y + std::floor((region.y - in.region.y) * ty + 1e-3f) / ty;
                const f32 x1 = in.region.x + std::ceil((region.x + region.w - in.region.x) * tx - 1e-3f) / tx;
                const f32 y1 = in.region.y + std::ceil((region.y + region.h - in.region.y) * ty - 1e-3f) / ty;
                region = Rect{x0, y0, std::max(x1 - x0, 1.0f / tx), std::max(y1 - y0, 1.0f / ty)};
            }
        }
        if (region.w <= 0.0f || region.h <= 0.0f) {
            out = in;
            return OkStatus;
        }
        DeformerUniforms u;
        u.region = {region.x, region.y, region.w, region.h};
        u.inputRegion = {in.region.x, in.region.y, in.region.w, in.region.h};
        u.grid = {s[0].z, s[0].w, static_cast<f32>(gx), static_cast<f32>(gy)};
        u32 w = 0, h = 0;
        ctx.region_size(region, in.texel_scale_x(), w, h);
        if (!w || !h) {
            out = in;
            return OkStatus;
        }
        out = {ctx.texture(info().key, w, h), region, w, h};
        if (ctx.geometry_pass(info().key, PassStage::Effects, out.texture, ShaderId::effects_mesh_warp_vert,
                              ShaderId::effects_mesh_warp_frag,
                              {PassTexture{in.texture, {}, CommonSampler::LinearBorder},
                               PassTexture{{}, e.aux, CommonSampler::NearestClamp}},
                              &u, sizeof(u), (gx - 1) * (gy - 1) * 6, false, false) == kInvalidIndex)
            return Errc::PipelineCompileFailed;
        return OkStatus;
    }
};

} // namespace

void register_deformers_effect(EffectRegistry& r) { (void)r.add(std::make_unique<DeformersEffect>()); }

} // namespace builtin
} // namespace aurea
