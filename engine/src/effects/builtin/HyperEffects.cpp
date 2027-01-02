// =============================================================================
//  Aurea / effects / builtin / HyperEffects.cpp
//
//  AureaHyper (0.3.2) no editor: os efeitos de camada Hyper Upscale, Hyper
//  Clean e Hyper Motion (chaves em aurea/hyper/Hyper.hpp). Na prévia e no
//  export do editor eles rodam SEMPRE o caminho Turbo (estes passes); o
//  parâmetro "Caminho" (Turbo/Lite/Max) é lido pelo job Hyper da Home e
//  guardado no projeto. Os mesmos passes renderizam o job: a prévia de um
//  quadro e o export Turbo do mesmo quadro são o mesmo cálculo.
//
//  Aurea Detail — one spatial GPU pass for general video and animation.
//    Output density follows the layer's projected scale in the composition.
//  Hyper Clean — desentrelaçar (pente + direção de borda, detecção
//    automática), desbloquear (grade 8x8) e reduzir ruído no tempo (3 a 5
//    quadros alinhados por blocos 16x16, pesos de semelhança) + bilateral.
//  Hyper Motion — DECLARATIVO como o Retime óptico: o renderer interpola na
//    FONTE (Renderer.cpp, frameBlend 3) entre os quadros vizinhos quando a
//    composição pede um instante entre eles (60 fps de um vídeo 30, câmera
//    lenta xN dentro da camada). O som da camada não muda (como no Flow
//    Retime); o job da Home sai mudo na câmera lenta.
//
//  Índices de parâmetro fixos nos projetos salvos (só se acrescenta no fim).
// =============================================================================
#include "BuiltinEffects.hpp"
#include "HyperFx.hpp"

#include "aurea/hyper/Hyper.hpp"

#include <algorithm>
#include <cmath>

namespace aurea::hyper::fx {

void field_size(u32 w, u32 h, u32& fw, u32& fh, u32 blockSize) noexcept {
    const u32 block = std::clamp(blockSize, kBlock, kBlock * 4);
    fw = std::max(1u, w / block + (w % block != 0));
    fh = std::max(1u, h / block + (h % block != 0));
}

u32 motion_block_size(EffectBuildContext& ctx) noexcept {
    const f32 scale = ctx.resources().motion_analysis_scale();
    return scale <= 0.3f ? kBlock * 4 : scale < 0.75f ? kBlock * 2 : kBlock;
}

FGTexture luma_pair(EffectBuildContext& ctx, FGTexture a, FGTexture b, u32 w, u32 h, bool aPerc, bool bPerc,
                    PassStage stage) noexcept {
    const FGTexture out = ctx.texture("hyper-luma", w, h);
    const Vec4 flags{aPerc ? 1.0f : 0.0f, bPerc ? 1.0f : 0.0f, 0, 0};
    if (ctx.fullscreen_pass("hyper-luma", stage, out, ShaderId::hyper_me_luma_frag,
                            {PassTexture{a, {}, CommonSampler::NearestClamp}, PassTexture{b, {}, CommonSampler::NearestClamp}},
                            &flags, sizeof(flags)) == kInvalidIndex)
        return FGTexture{};
    return out;
}

namespace {
struct MotionPyramid {
    FGTexture textures[4]{};
    u32 widths[4]{}, heights[4]{};
    u32 levels = 0;
};

MotionPyramid build_motion_pyramid(EffectBuildContext& ctx, FGTexture luma, u32 w, u32 h, PassStage stage) noexcept {
    MotionPyramid pyramid;
    if (!luma.valid()) return pyramid;
    // Pirâmide: 1, 1/2, 1/4, 1/8 (caixa 4x4 de effects/downsample.frag).
    auto& lv = pyramid.textures;
    auto& lw = pyramid.widths;
    auto& lh = pyramid.heights;
    lv[0] = luma;
    lw[0] = w;
    lh[0] = h;
    pyramid.levels = 1;
    for (u32 k = 1; k < 4; ++k) {
        if (std::min(lw[k - 1], lh[k - 1]) < 16) break;
        lw[k] = (lw[k - 1] + 1) / 2;
        lh[k] = (lh[k - 1] + 1) / 2;
        struct { Vec4 uvMap; Vec4 texel; } dp{Vec4{1, 1, 0, 0},
            Vec4{1.0f / static_cast<f32>(lw[k - 1]), 1.0f / static_cast<f32>(lh[k - 1]), 0, 0}};
        lv[k] = ctx.texture("hyper-piramide", lw[k], lh[k]);
        if (ctx.fullscreen_pass("hyper-piramide", stage, lv[k], ShaderId::effects_downsample_frag,
                                {PassTexture{lv[k - 1]}}, &dp, sizeof(dp)) == kInvalidIndex) {
            pyramid.levels = 0;
            return pyramid;
        }
        ++pyramid.levels;
    }
    return pyramid;
}

FGTexture search_motion_pyramid(EffectBuildContext& ctx, const MotionPyramid& pyramid,
                                bool backward, u32 blockSize, PassStage stage) noexcept {
    if (!pyramid.levels) return {};
    const auto& lv = pyramid.textures;
    const auto& lw = pyramid.widths;
    const auto& lh = pyramid.heights;
    const u32 levels = pyramid.levels;
    u32 fw = 0, fh = 0;
    field_size(lw[0], lh[0], fw, fh, blockSize);
    struct MeUniforms { Vec4 level; Vec4 search; Vec4 block; Vec4 sub; };
    FGTexture field{};
    for (u32 k = levels; k-- > 0;) {
        const bool top = k + 1 == levels;
        const f32 s = static_cast<f32>(1u << k);
        MeUniforms u{};
        u.level = Vec4{s, static_cast<f32>(lw[k]), static_cast<f32>(lh[k]), top ? 0.0f : 1.0f};
        // Grosso: só a busca completa (+-6 texels, +-48 px no 1/8), janela 7x7.
        // 1/4: preditores +-2 E a busca completa +-4 em volta do zero (o objeto
        // pequeno e rápido que o 1/8 não viu). 1/2: preditores +-2. Cheio:
        // preditores +-1, janela 17x17 em passo 2 e meio pixel.
        // Janelas do tamanho do BLOCO (~16-20 px cheios; 40 no 1/8): um objeto
        // do tamanho de um bloco manda no custo do próprio bloco.
        f32 predR = 1.0f, half = 2.0f, step = 1.0f, full = 0.0f, sub = 0.0f;
        if (top) { predR = 0.0f; full = levels >= 3 ? 6.0f : 8.0f; }
        else if (k == 2) { full = 4.0f; }
        else if (k == 1) { step = 2.0f; }
        else { step = 4.0f; sub = 0.5f; }
        u.search = Vec4{predR, half, step, backward ? 1.0f : 0.0f};
        u.block = Vec4{static_cast<f32>(blockSize), static_cast<f32>(fw), static_cast<f32>(fh), 0.5f};
        u.sub = Vec4{sub, full, 0, 0};
        const FGTexture next = ctx.texture("hyper-campo", fw, fh);
        if (ctx.fullscreen_pass("hyper-busca", stage, next, ShaderId::hyper_me_search_frag,
                                {PassTexture{lv[k], {}, CommonSampler::LinearClamp},
                                 PassTexture{field.valid() ? field : lv[k], {}, CommonSampler::NearestClamp}},
                                &u, sizeof(u)) == kInvalidIndex)
            return FGTexture{};
        field = next;
        if (top && levels >= 3) {
            // Mediana SÓ no grosso (o ponto de partida dos outros): no fim ela
            // apagaria o objeto de 1-2 blocos (o vizinho parado ganha a mediana);
            // o vetor errado de um bloco solto é recusado pixel a pixel na
            // interpolação (o candidato tem de casar as duas pontas).
            const Vec4 mp{static_cast<f32>(fw), static_cast<f32>(fh), 0, 0};
            const FGTexture med = ctx.texture("hyper-campo", fw, fh);
            if (ctx.fullscreen_pass("hyper-mediana", stage, med, ShaderId::hyper_me_median_frag,
                                    {PassTexture{field, {}, CommonSampler::NearestClamp}}, &mp, sizeof(mp)) == kInvalidIndex)
                return FGTexture{};
            field = med;
        }
    }
    return field;
}
} // namespace

FGTexture motion_field(EffectBuildContext& ctx, FGTexture luma, u32 w, u32 h, bool backward, PassStage stage) noexcept {
    return search_motion_pyramid(ctx, build_motion_pyramid(ctx, luma, w, h, stage),
                                 backward, motion_block_size(ctx), stage);
}

bool bidirectional_field(EffectBuildContext& ctx, FGTexture a, FGTexture b, u32 w, u32 h, FGTexture target,
                         PassStage stage) noexcept {
    const FGTexture luma = luma_pair(ctx, a, b, w, h, false, false, stage);
    const MotionPyramid pyramid = build_motion_pyramid(ctx, luma, w, h, stage);
    const u32 blockSize = motion_block_size(ctx);
    const FGTexture fwd = search_motion_pyramid(ctx, pyramid, false, blockSize, stage);
    const FGTexture bwd = search_motion_pyramid(ctx, pyramid, true, blockSize, stage);
    if (!fwd.valid() || !bwd.valid()) return false;
    return ctx.fullscreen_pass("hyper-campo-junta", stage, target, ShaderId::hyper_me_pack_frag,
                               {PassTexture{fwd, {}, CommonSampler::NearestClamp}, PassTexture{bwd, {}, CommonSampler::NearestClamp}},
                               nullptr, 0) != kInvalidIndex;
}

FGTexture interpolate(EffectBuildContext& ctx, FGTexture a, FGTexture b, FGTexture field, FGTexture luma, u32 w, u32 h,
                      f32 t, PassStage stage) noexcept {
    if (!field.valid()) return FGTexture{};
    if (!luma.valid()) luma = luma_pair(ctx, a, b, w, h, false, false, stage);
    if (!luma.valid()) return FGTexture{};
    u32 fw = 0, fh = 0;
    const u32 blockSize = motion_block_size(ctx);
    field_size(w, h, fw, fh, blockSize);
    struct { Vec4 size; Vec4 field; Vec4 tune; } u{
        Vec4{static_cast<f32>(w), static_cast<f32>(h), 1.0f / static_cast<f32>(w), 1.0f / static_cast<f32>(h)},
        Vec4{static_cast<f32>(blockSize), static_cast<f32>(fw), static_cast<f32>(fh), std::clamp(t, 0.0f, 1.0f)},
        Vec4{0.06f, 1.5f, 0, 0}};
    const FGTexture out = ctx.texture("hyper-quadro-meio", w, h);
    if (ctx.fullscreen_pass("hyper-interpola", stage, out, ShaderId::hyper_mi_interp_frag,
                            {PassTexture{a, {}, CommonSampler::LinearClamp}, PassTexture{b, {}, CommonSampler::LinearClamp},
                             PassTexture{field, {}, CommonSampler::LinearClamp}, PassTexture{luma, {}, CommonSampler::LinearClamp}},
                            &u, sizeof(u)) == kInvalidIndex)
        return FGTexture{};
    return out;
}

} // namespace aurea::hyper::fx

namespace aurea::builtin {
namespace {

f32 finite_or(f32 v, f32 fallback) noexcept { return std::isfinite(v) ? v : fallback; }

const char* const kPathLabels[] = {"Turbo (prévia)", "Lite", "Max"};

struct SizeU { Vec4 size; };
struct TwoU { Vec4 a; Vec4 b; };
struct ThreeU { Vec4 a; Vec4 b; Vec4 c; };

Vec4 size_vec(u32 w, u32 h) noexcept {
    return Vec4{static_cast<f32>(w), static_cast<f32>(h), 1.0f / static_cast<f32>(w), 1.0f / static_cast<f32>(h)};
}

f32 detail_texture_limit(EffectBuildContext& ctx, const LayerImage& image) noexcept {
    constexpr f32 kMaxPixels = 8294400.0f;
    return std::min(static_cast<f32>(ctx.max_texture_size()) / std::max(image.width, image.height),
                    std::sqrt(kMaxPixels / (static_cast<f32>(image.width) * image.height)));
}

f32 projected_scale(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& image) noexcept {
    if (!e.placement || e.placement->inScene3d) return 1.0f;
    const Mat4& m = e.placement->compFromLayer;
    const Vec2 raster = ctx.raster_per_comp_pixel();
    const f32 sx = std::hypot(m.col[0].x * raster.x, m.col[0].y * raster.y) / std::max(image.texel_scale_x(), 1e-3f);
    const f32 sy = std::hypot(m.col[1].x * raster.x, m.col[1].y * raster.y) / std::max(image.texel_scale_y(), 1e-3f);
    return std::isfinite(sx) && std::isfinite(sy) ? std::max(sx, sy) : 1.0f;
}

Status render_spatial_detail(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& input,
                             u32 factor, bool anime, f32 sharp, LayerImage& out) {
    out = input;
    if (sharp == 0.0f) return OkStatus;
    const u32 w = input.width, h = input.height;
    const f32 ratio = std::clamp(std::min(projected_scale(ctx, e, input), detail_texture_limit(ctx, input)),
                                 1.0f, static_cast<f32>(factor));
    const u32 ow = std::max(w, static_cast<u32>(std::floor(w * ratio)));
    const u32 oh = std::max(h, static_cast<u32>(std::floor(h * ratio)));
    const bool enlarge = ow != w || oh != h;
    const TwoU params{size_vec(w, h), Vec4{sharp, anime ? 1.0f : 0.0f, enlarge ? 1.0f : 0.0f, 0.0f}};
    const FGTexture result = ctx.texture("aurea-detail", ow, oh);
    if (ctx.fullscreen_pass("aurea-detail", PassStage::Effects, result, ShaderId::effects_adaptive_detail_frag,
                            {PassTexture{input.texture, {}, CommonSampler::LinearClamp}}, &params, sizeof(params)) == kInvalidIndex)
        return Errc::PipelineCompileFailed;
    out.texture = result;
    out.width = ow;
    out.height = oh;
    out.history = {};
    out.neighbors = {};
    return OkStatus;
}

// =============================================================================
// Hyper Upscale
// =============================================================================
class HyperUpscale final : public Effect {
public:
    enum : u32 { kScale = 0, kMode, kSharpness, kPath, kCount };

    const EffectInfo& info() const noexcept override {
        static const EffectInfo i{hyper::effect_keys::kHyperUpscale, "Aurea Detail", "Hyper", EffectClass::Neighborhood};
        return i;
    }
    void declare_parameters(ParameterRegistry& p) const override {
        static const char* const kScales[] = {"2×", "4×"};
        static const char* const kModes[] = {"Geral", "Anime"};
        p.add_enum("scale", "Escala", kScales, 2, 0);
        p.add_enum("mode", "Conteúdo", kModes, 2, 0);
        p.add_float("sharpness", "Nitidez", hyper::kDetailStrength, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        // Same ID, type and slot for projects saved with Turbo/Lite/Max.
        ParamSpec path{};
        path.id = "path";
        path.label = "Caminho";
        path.type = ParamType::Enum;
        path.flags = kParamHidden;
        path.enumLabels = kPathLabels;
        path.enumCount = 3;
        path.maxValue = 2.0f;
        p.add(path);
        p.set_tip(kScale, "Realça detalhes no tamanho atual e reconstrói bordas quando a camada é ampliada.");
    }
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        if (v.size() < kCount) return false;
        v[kSharpness] = ParamValue::scalar(80.0f);
        return true;
    }
    f32 input_margin(const EffectEval&) const noexcept override { return 2.0f; }
    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_adaptive_detail_frag, work));
    }

    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& input, f32, LayerImage& out) const override {
        if (!input.valid() || e.count < kCount) return Errc::InvalidArgument;
        const u32 factor = e.e(kScale) >= 1 ? 4u : 2u;
        const bool anime = e.e(kMode) >= 1;
        const f32 sharp = std::clamp(finite_or(e.f(kSharpness), hyper::kDetailStrength) * 0.01f, 0.0f, 1.0f);
        return render_spatial_detail(ctx, e, input, factor, anime, sharp, out);
    }
};

// AureaEnchance v5: a small convolutional network taught by a large one that
// sees the frame at half size (tools/detail_reconstruction/enchance5_data.py and
// enchance5_train.py; teacher Real-ESRGAN general-x4v3), run as compute passes at
// HALF size: prepare (pixel unshuffle 2) -> one pass per 3x3 layer -> picture
// (pixel shuffle, 2x or 1x) -> optional finish at full size (smooth edges and
// surfaces, then detail, edit colour, grain). Feature maps are rgba16f, 4 channels per tile of one packed texture.
// Tall frames go in horizontal strips with a margin of one half row per layer,
// so the intermediate memory stays bounded; the frame graph reuses the strips.
struct EnchanceLayer {
    u32 gin, gout, first;   ///< input/output channel groups, first weight row (vec4)
    bool prelu;
};
#include "AureaEnchanceNet.inl"
// v6 (01/01/2027): sees the frame AND the motion-aligned mean of its neighbours
// and adds detail to the frame itself instead of rebuilding it from half size.
// tools/detail_reconstruction/enchance6_train.py.
#include "AureaEnchanceNet6.inl"

constexpr u64 kEnchanceStripBytes = 48ull << 20;   // two feature textures per strip

class AureaEnchance final : public Effect {
public:
    enum : u32 { kAmount = 0, kDetail, kLook, kGrain, kModel, kCount };

    const EffectInfo& info() const noexcept override {
        static const EffectInfo i{hyper::effect_keys::kHyperEnchance, "AureaEnchance", "Hyper", EffectClass::Neighborhood};
        return i;
    }
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_float("amount", "Intensidade", 100.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        // v6: the restoration alone is the default. The edit colour changed skin
        // and clothes more than the network changed detail, so it is a choice now.
        // Projects saved before keep their stored value; without the slot, 0.
        p.add_float("detail", "Detalhe", 25.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent | kParamLegacyZero, "%");
        p.add_float("look", "Cor de edit", 0.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent | kParamLegacyZero, "%");
        p.add_float("grain", "Grão de filme", 0.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        // Projects saved before v6 have no slot: they open on the network they
        // were edited with, and the person can switch.
        static const char* const kModels[] = {"Clássico", "Novo"};
        ParamSpec model;
        model.id = "model"; model.label = "Modelo"; model.type = ParamType::Enum;
        model.flags = kParamAnimatable | kParamLegacyZero;
        model.defaultValue = ParamValue::scalar(1.0f);
        model.maxValue = 1.0f; model.enumCount = 2; model.enumLabels = kModels;
        p.add(model);
        p.set_tip(kModel, "Novo usa os quadros vizinhos e preserva a textura. Clássico é o dos projetos antigos.");
    }
    static bool newest(const EffectEval& e) noexcept { return e.count > kModel && e.e(kModel) == 1; }
    bool wants_neighbors() const noexcept override { return true; }
    /// The playing preview uses the light network, without neighbours.
    bool neighbors_in_playback() const noexcept override { return false; }
    u32 temporal_neighbors(const EffectEval& e, i32* offsets) const noexcept override {
        if (!offsets || !newest(e) || pct(e, kAmount, 100.0f) <= 0.0f) return 0;
        constexpr i32 kOrder[4] = {-1, 1, -2, 2};
        for (u32 k = 0; k < 4; ++k) offsets[k] = kOrder[k];
        return 4;
    }
    /// A parameter as 0..1; projects saved before a parameter existed read its default.
    static f32 pct(const EffectEval& e, u32 i, f32 fallback) noexcept {
        return std::clamp((e.count > i ? finite_or(e.f(i), fallback) : fallback) * 0.01f, 0.0f, 1.0f);
    }
    bool is_identity(const EffectEval& e) const noexcept override {
        return pct(e, kAmount, 100.0f) <= 0.0f && pct(e, kLook, 0.0f) <= 0.0f && pct(e, kGrain, 0.0f) <= 0.0f;
    }
    f32 input_margin(const EffectEval&) const noexcept override { return 2.0f; }
    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_adaptive_detail_frag, work));
        for (ShaderId id : {ShaderId::effects_aurea_enchance_prep_comp, ShaderId::effects_aurea_enchance_conv_comp,
                            ShaderId::effects_aurea_enchance_out_comp, ShaderId::effects_aurea_enchance_smooth_comp,
                            ShaderId::effects_aurea_enchance_finish_comp, ShaderId::effects_aurea_enchance6_prep_comp,
                            ShaderId::effects_aurea_enchance6_out_comp})
            out.push_back(PipelineKey::compute_shader(id));
        for (ShaderId id : {ShaderId::hyper_me_luma_frag, ShaderId::effects_downsample_frag, ShaderId::hyper_me_search_frag,
                            ShaderId::hyper_me_median_frag, ShaderId::hyper_dn_accum_frag})
            out.push_back(PipelineKey::fullscreen(id, work));
    }
    void resolve_resources(EffectEval& e) const noexcept override {
        if (!e.resources) return;
        static_assert(sizeof(kEnchanceWeights) == 256 * kEnchanceWeightRows * sizeof(Vec4));
        static_assert(sizeof(kEnchance6Weights) == 256 * kEnchance6WeightRows * sizeof(Vec4));
        e.aux = newest(e) ? e.resources->data_texture(0x41454e4348410006ull, kEnchance6Weights, 256, kEnchance6WeightRows)
                          : e.resources->data_texture(0x41454e4348410005ull, kEnchanceWeights, 256, kEnchanceWeightRows);
    }
    /// v6: the frame averaged with its neighbours along the motion (Hyper
    /// Clean's search and mean, same threshold as in training). Straight sRGB
    /// code. Invalid = no usable neighbour (photo, text, edge of the clip).
    static FGTexture aligned_mean(EffectBuildContext& ctx, const LayerImage& input) noexcept {
        const u32 W = input.width, H = input.height;
        EffectBuildContext::NeighborImage order[kMaxTemporalNeighbors];
        u32 count = 0;
        for (const EffectBuildContext::NeighborImage& nb : ctx.neighbors()) {
            if (count >= kMaxTemporalNeighbors || !nb.image.valid() || nb.offset == 0 || std::abs(nb.offset) > 2) continue;
            if (nb.image.width != W || nb.image.height != H
                || std::fabs(nb.image.region.x - input.region.x) > 0.5f || std::fabs(nb.image.region.y - input.region.y) > 0.5f
                || std::fabs(nb.image.region.w - input.region.w) > 0.5f || std::fabs(nb.image.region.h - input.region.h) > 0.5f)
                continue;
            order[count++] = nb;
        }
        std::stable_sort(order, order + count, [](const auto& a, const auto& b) { return std::abs(a.offset) < std::abs(b.offset); });
        const u32 block = hyper::fx::motion_block_size(ctx);
        u32 fw = 0, fh = 0;
        hyper::fx::field_size(W, H, fw, fh, block);
        FGTexture mean{};
        for (u32 n = 0; n < count; ++n) {
            const FGTexture nbr = order[n].image.texture;
            const FGTexture luma = hyper::fx::luma_pair(ctx, input.texture, nbr, W, H, false, false, PassStage::Effects);
            const FGTexture field = hyper::fx::motion_field(ctx, luma, W, H, false, PassStage::Effects);
            if (!field.valid()) continue;
            const ThreeU u{size_vec(W, H), Vec4{static_cast<f32>(block), static_cast<f32>(fw), static_cast<f32>(fh), 0},
                           Vec4{0.035f, mean.valid() ? 0.0f : 1.0f, 1.0f / (1.0f + 0.3f * static_cast<f32>(std::abs(order[n].offset) - 1)), 0.0f}};
            const FGTexture next = ctx.texture("aurea-enchance-tempo", W, H);
            if (ctx.fullscreen_pass("aurea-enchance-tempo", PassStage::Effects, next, ShaderId::hyper_dn_accum_frag,
                                    {PassTexture{mean.valid() ? mean : input.texture, {}, CommonSampler::NearestClamp},
                                     PassTexture{nbr, {}, CommonSampler::LinearClamp}, PassTexture{field, {}, CommonSampler::LinearClamp},
                                     PassTexture{luma, {}, CommonSampler::LinearClamp}},
                                    &u, sizeof(u)) == kInvalidIndex)
                return mean;
            mean = next;
        }
        return mean;
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& input, f32, LayerImage& out) const override {
        if (!input.valid() || e.count == 0) return Errc::InvalidArgument;
        const f32 amount = pct(e, kAmount, 100.0f);
        const Vec4 settings{amount, 0.0f, 0.0f, 0.0f};
        // v6 hands the finish an edge that is already crisp, so the same slider
        // needs a little more strength there to show the same step.
        const Vec4 finish{(newest(e) ? 2.6f : 2.0f) * pct(e, kDetail, 0.0f) * amount, pct(e, kLook, 0.0f), pct(e, kGrain, 0.0f), 0.0f};
        const bool finishing = finish.x > 0.0f || finish.y > 0.0f || finish.z > 0.0f;
        out = input;
        if (is_identity(e)) return OkStatus;
        const bool v6 = newest(e);
        const auto prep = ctx.shaders().pipeline(PipelineKey::compute_shader(
            v6 ? ShaderId::effects_aurea_enchance6_prep_comp : ShaderId::effects_aurea_enchance_prep_comp));
        const auto conv = ctx.shaders().pipeline(PipelineKey::compute_shader(ShaderId::effects_aurea_enchance_conv_comp));
        const auto pict = ctx.shaders().pipeline(PipelineKey::compute_shader(
            v6 ? ShaderId::effects_aurea_enchance6_out_comp : ShaderId::effects_aurea_enchance_out_comp));
        const auto last = ctx.shaders().pipeline(PipelineKey::compute_shader(ShaderId::effects_aurea_enchance_finish_comp));
        const auto calm = ctx.shaders().pipeline(PipelineKey::compute_shader(ShaderId::effects_aurea_enchance_smooth_comp));
        if (!ctx.shaders().supports_rgba16f_storage() || !e.aux.valid() || !prep.ok() || !conv.ok() || !pict.ok() ||
            !last.ok() || !calm.ok())
            return render_spatial_detail(ctx, e, input, 2, false, amount * 0.7f, out);

        // 2x only when the layer is shown larger than its pixels; otherwise the
        // same-size restoration (a quarter of the output memory).
        const bool enlarge = projected_scale(ctx, e, input) >= 1.125f && detail_texture_limit(ctx, input) >= 2.0f;
        const u32 scale = enlarge ? 2u : 1u;
        const bool playing = ctx.resources().playback_frame();
        const EnchanceLayer* layers = v6 ? (playing ? kEnchance6Light : kEnchance6Full) : enlarge ? kEnchance2x : kEnchance1x;
        const u32 count = static_cast<u32>(v6 ? (playing ? std::size(kEnchance6Light) : std::size(kEnchance6Full))
                                              : enlarge ? std::size(kEnchance2x) : std::size(kEnchance1x));
        const u32 W = input.width, H = input.height;
        const u32 W2 = (W + 1) / 2, H2 = (H + 1) / 2;   // the network's half size (odd sides repeat the edge)
        u32 groups = v6 ? 6 : 3;
        for (u32 i = 0; i < count; ++i) groups = std::max(groups, layers[i].gout);
        const u32 maxTex = std::max(1u, ctx.max_texture_size());
        if (2 * W2 > maxTex) return render_spatial_detail(ctx, e, input, 2, false, amount * 0.7f, out);
        const u32 columns = std::clamp(maxTex / W2, 1u, groups);
        const u32 rows = (groups + columns - 1) / columns;
        // Strip height (half rows): the memory budget and the texture limit. A
        // margin of one half row per layer on each side keeps every kept row exact.
        const u32 margin = count + 1;
        const u64 rowBytes = static_cast<u64>(W2) * columns * rows * 8 * 2 + static_cast<u64>(W2) * 4 * 8;
        u32 stripRows = static_cast<u32>(std::min<u64>(std::max<u64>(kEnchanceStripBytes / std::max<u64>(rowBytes, 1), 64), H2));
        stripRows = std::min({stripRows, maxTex / rows, maxTex / 2});
        if (stripRows < H2 && stripRows <= 2 * margin + 8)
            return render_spatial_detail(ctx, e, input, 2, false, amount * 0.7f, out);
        const u32 keep = stripRows < H2 ? stripRows - 2 * margin : H2;

        TextureDesc desc;
        desc.width = W * scale;
        desc.height = H * scale;
        desc.format = SurfaceFormat::RGBA16F;
        desc.sampled = true;
        desc.storage = true;
        const FGTexture result = ctx.graph().create_texture("aurea-enchance", desc);
        const auto border = ctx.shaders().sampler(CommonSampler::LinearBorder);
        const auto nearest = ctx.shaders().sampler(CommonSampler::NearestClamp);
        const TextureHandle table = e.aux;
        const i32 seed = static_cast<i32>(e.localTime.value & 0x7fffffff);
        const FGTexture mean = v6 && !playing ? aligned_mean(ctx, input) : FGTexture{};
        const FGTexture second = mean.valid() ? mean : input.texture;

        for (u32 y0 = 0; y0 < H2; y0 += keep) {
            const u32 top = y0 > margin ? y0 - margin : 0;
            const u32 bottom = std::min(H2, y0 + keep + margin);
            const u32 sh = bottom - top;
            const u32 gx = (W2 + 7) / 8, gy = (sh + 7) / 8;
            TextureDesc pd;
            pd.width = 2 * W2;
            pd.height = 2 * sh;
            pd.format = SurfaceFormat::RGBA16F;
            pd.sampled = true;
            pd.storage = true;
            const FGTexture prepared = ctx.graph().create_texture("aurea-enchance-prep", pd);
            TextureDesc md = pd;
            md.width = W2 * columns;
            md.height = sh * rows;
            const FGTexture packed = ctx.graph().create_texture("aurea-enchance-camada", md);
            {
                struct { i32 region[4]; i32 mode[4]; } u{{static_cast<i32>(top), static_cast<i32>(sh), static_cast<i32>(columns),
                                                          static_cast<i32>(W2)}, {mean.valid() ? 1 : 0, 0, 0, 0}};
                const u32 pass = ctx.graph().add_compute_pass("aurea-enchance-prep", PassStage::Effects,
                    [pipe = *prep, source = input.texture, second, v6, prepared, packed, border, nearest, u, gx, gy](PassContext& pc) {
                        pc.cmds.bind_pipeline(pipe);
                        pc.cmds.bind_texture(0, pc.texture(source), border);
                        if (v6) pc.cmds.bind_texture(1, pc.texture(second), nearest);
                        pc.cmds.bind_storage_image(0, pc.texture(prepared));
                        pc.cmds.bind_storage_image(1, pc.texture(packed));
                        pc.cmds.set_uniforms(&u, v6 ? sizeof(u) : sizeof(u.region));
                        pc.cmds.dispatch(gx, gy, 1);
                    });
                ctx.graph().read(pass, input.texture);
                if (mean.valid()) ctx.graph().read(pass, mean);
                ctx.graph().write_storage(pass, prepared);
                ctx.graph().write_storage(pass, packed);
            }
            FGTexture current = packed;
            for (u32 li = 0; li < count; ++li) {
                const EnchanceLayer& L = layers[li];
                const FGTexture next = ctx.graph().create_texture("aurea-enchance-camada", md);
                struct { i32 dims[4]; i32 grid[4]; } u{
                    {static_cast<i32>(W2), static_cast<i32>(sh), static_cast<i32>(L.gin), static_cast<i32>(L.gout)},
                    {static_cast<i32>(columns), static_cast<i32>(columns), static_cast<i32>(L.first), L.prelu ? 1 : 0}};
                const u32 pass = ctx.graph().add_compute_pass("aurea-enchance-camada", PassStage::Effects,
                    [pipe = *conv, current, next, table, nearest, u, gx, gy, groupsZ = L.gout](PassContext& pc) {
                        pc.cmds.bind_pipeline(pipe);
                        pc.cmds.bind_texture(0, pc.texture(current), nearest);
                        pc.cmds.bind_texture(1, table, nearest);
                        pc.cmds.bind_storage_image(0, pc.texture(next));
                        pc.cmds.set_uniforms(&u, sizeof(u));
                        pc.cmds.dispatch(gx, gy, groupsZ);
                    });
                ctx.graph().read(pass, current);
                ctx.graph().write_storage(pass, next);
                current = next;
            }
            struct { i32 dims[4]; i32 region[4]; i32 size[4]; Vec4 settings; } u{
                {static_cast<i32>(W2), static_cast<i32>(sh), static_cast<i32>(columns), static_cast<i32>(scale)},
                {static_cast<i32>(top), static_cast<i32>(y0 - top), static_cast<i32>(std::min(H2, y0 + keep) - top),
                 static_cast<i32>(H)},
                {static_cast<i32>(W), 0, 0, 0},
                settings};
            const u32 pass = ctx.graph().add_compute_pass("aurea-enchance-imagem", PassStage::Effects,
                [pipe = *pict, current, prepared, source = input.texture, result, nearest, border, linear = ctx.shaders().sampler(CommonSampler::LinearClamp), u,
                 gx, gy](PassContext& pc) {
                    pc.cmds.bind_pipeline(pipe);
                    pc.cmds.bind_texture(0, pc.texture(current), nearest);
                    pc.cmds.bind_texture(1, pc.texture(prepared), linear);
                    pc.cmds.bind_texture(2, pc.texture(source), border);
                    pc.cmds.bind_storage_image(0, pc.texture(result));
                    pc.cmds.set_uniforms(&u, sizeof(u));
                    pc.cmds.dispatch(gx, gy, 1);
                });
            ctx.graph().read(pass, current);
            ctx.graph().read(pass, prepared);
            ctx.graph().read(pass, input.texture);
            ctx.graph().write_storage(pass, result);
        }
        out.texture = result;
        if (finishing) {
            FGTexture base = result;
            if (finish.x > 0.0f && !v6) {   // v6 leaves no stair steps, and this pass takes skin texture away
                // Sharpening alone makes the stair steps of the source stand out
                // (16/12/2026): smooth first. Full strength from detail 50 % on.
                base = ctx.graph().create_texture("aurea-enchance-liso", desc);
                struct { i32 size[4]; Vec4 settings; } u{
                    {static_cast<i32>(desc.width), static_cast<i32>(desc.height), 0, 0},
                    Vec4{std::min(finish.x, 1.0f), enlarge ? 1.4f : 1.0f, 0.0f, 0.0f}};
                const u32 pass = ctx.graph().add_compute_pass("aurea-enchance-liso", PassStage::Effects,
                    [pipe = *calm, result, base, linear = ctx.shaders().sampler(CommonSampler::LinearClamp), u,
                     gx = (desc.width + 7) / 8, gy = (desc.height + 7) / 8](PassContext& pc) {
                        pc.cmds.bind_pipeline(pipe);
                        pc.cmds.bind_texture(0, pc.texture(result), linear);
                        pc.cmds.bind_storage_image(0, pc.texture(base));
                        pc.cmds.set_uniforms(&u, sizeof(u));
                        pc.cmds.dispatch(gx, gy, 1);
                    });
                ctx.graph().read(pass, result);
                ctx.graph().write_storage(pass, base);
            }
            const FGTexture finished = ctx.graph().create_texture("aurea-enchance-acabamento", desc);
            const auto linear = ctx.shaders().sampler(CommonSampler::LinearClamp);
            struct { i32 size[4]; Vec4 settings; } u{
                {static_cast<i32>(desc.width), static_cast<i32>(desc.height), seed, static_cast<i32>(scale)}, finish};
            const u32 pass = ctx.graph().add_compute_pass("aurea-enchance-acabamento", PassStage::Effects,
                [pipe = *last, base, finished, linear, u, gx = (desc.width + 7) / 8, gy = (desc.height + 7) / 8](PassContext& pc) {
                    pc.cmds.bind_pipeline(pipe);
                    pc.cmds.bind_texture(0, pc.texture(base), linear);
                    pc.cmds.bind_storage_image(0, pc.texture(finished));
                    pc.cmds.set_uniforms(&u, sizeof(u));
                    pc.cmds.dispatch(gx, gy, 1);
                });
            ctx.graph().read(pass, base);
            ctx.graph().write_storage(pass, finished);
            out.texture = finished;
        }
        out.width = desc.width;
        out.height = desc.height;
        out.history = {};
        out.neighbors = {};
        return OkStatus;
    }
};

// =============================================================================
// Hyper Clean
// =============================================================================
class HyperClean final : public Effect {
public:
    enum : u32 { kDenoise = 0, kDeblock, kDeinterlace, kFrames, kPath, kCount };

    const EffectInfo& info() const noexcept override {
        static const EffectInfo i{hyper::effect_keys::kHyperClean, "Hyper Clean", "Hyper", EffectClass::Neighborhood};
        return i;
    }
    void declare_parameters(ParameterRegistry& p) const override {
        static const char* const kDeint[] = {"Desligado", "Automático", "Sempre"};
        p.add_float("denoise", "Reduzir ruído", 50.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.add_bool("deblock", "Tirar blocos de compressão", false, kParamNone);
        p.add_enum("deinterlace", "Desentrelaçar", kDeint, 3, 0);
        p.add_int("frames", "Quadros vizinhos", 2, 1, 2, kParamNone);
        p.add_enum("path", "Caminho", kPathLabels, 3, 0);
        p.set_tip(kFrames, "Quadros de cada lado alinhados pelo movimento (1 = 3 quadros, 2 = 5 quadros).");
        p.set_tip(kDeinterlace, "Automático só age quando o quadro tem o pente do vídeo entrelaçado.");
        p.set_tip(kPath, "A prévia usa sempre o Turbo. Lite e Max (redes) valem no job Hyper da Home.");
    }
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        if (v.size() < kCount) return false;
        v[kDenoise] = ParamValue::scalar(80.0f);
        v[kDeblock] = ParamValue::scalar(1.0f);
        return true;
    }
    static f32 denoise_of(const EffectEval& e) noexcept {
        return std::clamp(finite_or(e.f(kDenoise), 0.0f) * 0.01f, 0.0f, 1.0f);
    }
    bool is_identity(const EffectEval& e) const noexcept override {
        if (e.count < kCount) return true;
        return denoise_of(e) <= 1e-4f && !e.b(kDeblock) && e.e(kDeinterlace) == 0;
    }
    f32 input_margin(const EffectEval&) const noexcept override { return 8.0f; }
    bool wants_neighbors() const noexcept override { return true; }
    u32 temporal_neighbors(const EffectEval& e, i32* offsets) const noexcept override {
        if (!offsets || e.count < kCount || denoise_of(e) <= 1e-4f) return 0;
        const i32 n = std::clamp(e.value(kFrames).as_int(), 1, 2);
        u32 count = 0;
        for (i32 k = 1; k <= n; ++k) {
            offsets[count++] = -k;
            offsets[count++] = k;
        }
        return count;
    }
    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        for (ShaderId id : {ShaderId::hyper_deint_score_frag, ShaderId::hyper_deint_reduce_frag, ShaderId::hyper_deint_frag,
                            ShaderId::hyper_deblock_frag, ShaderId::hyper_me_luma_frag, ShaderId::effects_downsample_frag,
                            ShaderId::hyper_me_search_frag, ShaderId::hyper_me_median_frag, ShaderId::hyper_dn_accum_frag,
                            ShaderId::hyper_dn_finish_frag, ShaderId::hyper_from_perc_frag})
            out.push_back(PipelineKey::fullscreen(id, work));
    }

    /// Desentrelaça e desbloqueia uma imagem (o quadro ou um vizinho).
    /// `perc` sai verdadeiro quando o resultado ficou perceptual.
    static Status preprocess(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& input, FGTexture src,
                             FGTexture score, FGTexture& out, bool& perc) noexcept {
        const u32 W = input.width, H = input.height;
        out = src;
        perc = false;
        const u32 deint = e.e(kDeinterlace);
        if (deint != 0 && score.valid()) {
            const TwoU u{size_vec(W, H), Vec4{deint >= 2 ? 2.0f : 1.0f, input.texel_scale_y(), 0.0f, 0}};
            const FGTexture next = ctx.texture("hyper-desentrelaca", W, H);
            if (ctx.fullscreen_pass("hyper-desentrelaca", PassStage::Effects, next, ShaderId::hyper_deint_frag,
                                    {PassTexture{out, {}, CommonSampler::NearestClamp}, PassTexture{score, {}, CommonSampler::NearestClamp}},
                                    &u, sizeof(u)) == kInvalidIndex)
                return Errc::PipelineCompileFailed;
            out = next;
        }
        if (e.b(kDeblock)) {
            for (u32 axis = 0; axis < 2; ++axis) {
                const ThreeU u{size_vec(W, H),
                               Vec4{axis == 0 ? input.texel_scale_x() : input.texel_scale_y(),
                                    axis == 0 ? input.region.x : input.region.y, static_cast<f32>(axis), perc ? 0.0f : 1.0f},
                               Vec4{0.6f, 0, 0, 0}};
                const FGTexture next = ctx.texture("hyper-blocos", W, H);
                if (ctx.fullscreen_pass("hyper-blocos", PassStage::Effects, next, ShaderId::hyper_deblock_frag,
                                        {PassTexture{out, {}, CommonSampler::NearestClamp}}, &u, sizeof(u)) == kInvalidIndex)
                    return Errc::PipelineCompileFailed;
                out = next;
                perc = true;
            }
        }
        return OkStatus;
    }

    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& input, f32, LayerImage& out) const override {
        if (!input.valid() || e.count < kCount) return Errc::InvalidArgument;
        const u32 W = input.width, H = input.height;
        const f32 denoise = denoise_of(e);
        // Pontuação de pente do quadro (Automático) — também vale para os vizinhos.
        FGTexture score{};
        const u32 deint = e.e(kDeinterlace);
        if (deint != 0) {
            u32 tw = std::max(1u, (W + 7) / 8), th = std::max(1u, (H + 7) / 8);
            const SizeU su{size_vec(W, H)};
            FGTexture s = ctx.texture("hyper-pente", tw, th);
            if (ctx.fullscreen_pass("hyper-pente", PassStage::Effects, s, ShaderId::hyper_deint_score_frag,
                                    {PassTexture{input.texture, {}, CommonSampler::NearestClamp}}, &su, sizeof(su)) == kInvalidIndex)
                return Errc::PipelineCompileFailed;
            for (u32 guard = 0; (tw > 1 || th > 1) && guard < 12; ++guard) {
                const u32 nw = std::max(1u, (tw + 3) / 4), nh = std::max(1u, (th + 3) / 4);
                const SizeU ru{size_vec(tw, th)};
                const FGTexture next = ctx.texture("hyper-pente", nw, nh);
                if (ctx.fullscreen_pass("hyper-pente-reduz", PassStage::Effects, next, ShaderId::hyper_deint_reduce_frag,
                                        {PassTexture{s, {}, CommonSampler::NearestClamp}}, &ru, sizeof(ru)) == kInvalidIndex)
                    return Errc::PipelineCompileFailed;
                s = next;
                tw = nw;
                th = nh;
            }
            score = s;
        }
        FGTexture cur{};
        bool curPerc = false;
        if (const Status s = preprocess(ctx, e, input, input.texture, score, cur, curPerc); !s.ok()) return s;

        out = input;
        out.history = FGTexture{};
        out.neighbors = TemporalNeighbors{};
        if (denoise > 1e-4f) {
            // Vizinhos na MESMA área e densidade, do mais perto para o mais longe.
            EffectBuildContext::NeighborImage order[kMaxTemporalNeighbors];
            u32 count = 0;
            for (const EffectBuildContext::NeighborImage& nb : ctx.neighbors()) {
                if (count >= kMaxTemporalNeighbors || !nb.image.valid() || nb.offset == 0 || std::abs(nb.offset) > 2) continue;
                if (nb.image.width != W || nb.image.height != H
                    || std::fabs(nb.image.region.x - input.region.x) > 0.5f || std::fabs(nb.image.region.y - input.region.y) > 0.5f
                    || std::fabs(nb.image.region.w - input.region.w) > 0.5f || std::fabs(nb.image.region.h - input.region.h) > 0.5f)
                    continue;
                order[count++] = nb;
            }
            std::stable_sort(order, order + count, [](const auto& a, const auto& b) { return std::abs(a.offset) < std::abs(b.offset); });
            u32 fw = 0, fh = 0;
            const u32 blockSize = hyper::fx::motion_block_size(ctx);
            hyper::fx::field_size(W, H, fw, fh, blockSize);
            const f32 h = 0.006f + 0.05f * denoise;
            FGTexture acc = cur;
            f32 accMode = curPerc ? 2.0f : 1.0f;   // 0 acumulado, 1 linear, 2 perceptual
            for (u32 n = 0; n < count; ++n) {
                FGTexture nbr{};
                bool nbrPerc = false;
                if (const Status s = preprocess(ctx, e, input, order[n].image.texture, score, nbr, nbrPerc); !s.ok()) return s;
                const FGTexture luma = hyper::fx::luma_pair(ctx, cur, nbr, W, H, curPerc, nbrPerc, PassStage::Effects);
                const FGTexture field = hyper::fx::motion_field(ctx, luma, W, H, false, PassStage::Effects);
                if (!field.valid()) continue;
                const f32 distance = 1.0f / (1.0f + 0.3f * static_cast<f32>(std::abs(order[n].offset) - 1));
                const ThreeU u{size_vec(W, H), Vec4{static_cast<f32>(blockSize), static_cast<f32>(fw), static_cast<f32>(fh), 0},
                               Vec4{h, accMode, distance, nbrPerc ? 1.0f : 0.0f}};
                const FGTexture next = ctx.texture("hyper-tempo", W, H);
                if (ctx.fullscreen_pass("hyper-tempo", PassStage::Effects, next, ShaderId::hyper_dn_accum_frag,
                                        {PassTexture{acc, {}, CommonSampler::NearestClamp}, PassTexture{nbr, {}, CommonSampler::LinearClamp},
                                         PassTexture{field, {}, CommonSampler::LinearClamp}, PassTexture{luma, {}, CommonSampler::LinearClamp}},
                                        &u, sizeof(u)) == kInvalidIndex)
                    return Errc::PipelineCompileFailed;
                acc = next;
                accMode = 0.0f;
            }
            const TwoU fu{size_vec(W, H), Vec4{0.004f + 0.03f * denoise, accMode, 1.0f, 0}};
            out.texture = ctx.texture("hyper-clean", W, H);
            if (ctx.fullscreen_pass("hyper-limpo", PassStage::Effects, out.texture, ShaderId::hyper_dn_finish_frag,
                                    {PassTexture{acc, {}, CommonSampler::NearestClamp}, PassTexture{input.texture, {}, CommonSampler::NearestClamp}},
                                    &fu, sizeof(fu)) == kInvalidIndex)
                return Errc::PipelineCompileFailed;
            return OkStatus;
        }
        if (curPerc) {
            out.texture = ctx.texture("hyper-clean", W, H);
            if (ctx.fullscreen_pass("hyper-volta", PassStage::Effects, out.texture, ShaderId::hyper_from_perc_frag,
                                    {PassTexture{cur, {}, CommonSampler::NearestClamp}}, nullptr, 0) == kInvalidIndex)
                return Errc::PipelineCompileFailed;
            return OkStatus;
        }
        out.texture = cur;
        return OkStatus;
    }
};

// =============================================================================
// Hyper Motion (declarativo: o renderer interpola na fonte)
// =============================================================================
class HyperMotion final : public Effect {
public:
    enum : u32 { kSlowMotion = 0, kDuplicates, kPath, kCount };
    const EffectInfo& info() const noexcept override {
        static const EffectInfo i{hyper::effect_keys::kHyperMotion, "Hyper Motion", "Hyper", EffectClass::Temporal};
        return i;
    }
    void declare_parameters(ParameterRegistry& p) const override {
        static const char* const kSlow[] = {"1× (só quadros a mais)", "2×", "4×", "8×"};
        p.add_enum("slow_motion", "Câmera lenta", kSlow, 4, 0);
        p.add_bool("duplicates", "Detectar quadros repetidos", true, kParamNone);
        p.add_enum("path", "Caminho", kPathLabels, 3, 0);
        p.set_tip(kSlowMotion, "Quadros novos entre os da fonte pelo movimento (vetores de bloco nos dois sentidos). "
                               "1×: a camada fica com o fps da composição (ex.: vídeo 30 numa composição 60). "
                               "A câmera lenta anda dentro da camada; o som da camada não muda.");
        p.set_tip(kPath, "A prévia usa sempre o Turbo.");
    }
    bool is_identity(const EffectEval&) const noexcept override { return true; }
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        if (v.size() < kCount) return false;
        v[kSlowMotion] = ParamValue::scalar(1.0f);   // a prévia do catálogo mostra a câmera lenta x2
        return true;
    }
};

} // namespace

void register_hyper_effects(EffectRegistry& r) {
    (void)r.add(std::make_unique<HyperUpscale>());
    (void)r.add(std::make_unique<AureaEnchance>());
    (void)r.add(std::make_unique<HyperClean>());
    (void)r.add(std::make_unique<HyperMotion>());
}

} // namespace aurea::builtin
