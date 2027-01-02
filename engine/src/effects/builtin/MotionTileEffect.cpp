// =============================================================================
//  Motion Tile — o visual e os controles do app antigo, nativos no Aurea.
//
//  Do app antigo vem a conta do ladrilho: a grade presa à layer, cada ladrilho
//  com a layer INTEIRA, o centro do ladrilho em "Centro", a fase acumulada por
//  linha (ou por coluna), o espelho nos ímpares, a trava de meio texel e a
//  janela de saída centrada no QUADRO.
//
//  Do Aurea fica a forma de entregar isso:
//    - a entrada é a textura de trabalho da layer, já na densidade do frame;
//    - a região ladrilhada é CENTRADA NO CENTRO DA LAYER e só cresce para fora,
//      até cobrir o quadro depois do transform (a inversa da matriz da layer);
//    - a textura de saída cobre só a parte da região que o quadro mostra
//      (mais a margem que os efeitos seguintes leem);
//    - a composição desenha essa textura com a MESMA matriz da layer, então a
//      cópia central cai exatamente onde a layer estava, do mesmo tamanho.
// =============================================================================
#include "BuiltinEffects.hpp"
#include "AeEffects2026.hpp"

#include "aurea/timeline/Layer.hpp"
#include "aurea/tracking/TrackerEffects.hpp"

#include <algorithm>
#include <cmath>

namespace aurea {
namespace motion_tile {

namespace {
f32 finite_or(f32 v, f32 fallback) noexcept { return std::isfinite(v) ? v : fallback; }
bool near(f32 a, f32 b) noexcept { return std::fabs(a - b) < 1e-4f; }
/// Meia janela "desligada": maior que qualquer distância ao centro do quadro.
constexpr f32 kNoWindowHalf = 1.0e6f;
} // namespace

bool Params::identity_params() const noexcept {
    return near(tileX, 1.0f) && near(tileY, 1.0f) && outputX >= 1.0f - 1e-4f && outputY >= 1.0f - 1e-4f
        && near(centerX, 0.5f) && near(centerY, 0.5f) && near(phaseTurns, 0.0f) && !mirror && !legacyClamp;
}

Params params_from(const EffectEval& e) noexcept {
    Params p;
    const Vec2 c = e.p2(kCenter);
    p.centerX = finite_or(c.x, 0.5f);
    p.centerY = finite_or(c.y, 0.5f);
    // Faixas do app antigo no slider: ladrilho 1%..500%, saída 0%..500%.
    // Digitado, o ladrilho vai a 1000% (kMaxTileScale).
    // Escala uniforme acrescentada no fim: projetos anteriores mantêm 100%,
    // sem renumerar largura/altura ou seus keyframes.
    const f32 scale = e.count > kScale ? std::clamp(finite_or(e.f(kScale), 100.0f) / 100.0f, 0.01f, kMaxTileScale) : 1.0f;
    p.tileX = std::clamp(finite_or(e.f(kTileWidth), 100.0f) / 100.0f, 0.01f, kMaxTileScale) * scale;
    p.tileY = std::clamp(finite_or(e.f(kTileHeight), 100.0f) / 100.0f, 0.01f, kMaxTileScale) * scale;
    p.outputX = std::clamp(finite_or(e.f(kOutputWidth), 100.0f) / 100.0f, 0.0f, kMaxOutput);
    p.outputY = std::clamp(finite_or(e.f(kOutputHeight), 100.0f) / 100.0f, 0.0f, kMaxOutput);
    p.mirror = e.b(kMirror);
    // O slot kLegacyClamp ("Esticar bordas" do Motion Tile anterior) não é
    // lido: ligado, ele trocava a parede por uma borda esticada (sem cópias,
    // fundo preto em volta de texto/forma, espelho perdido) e, oculto, não
    // havia como desligar — projeto antigo ficava com o defeito para sempre
    // (beta 2140). `upgrade_legacy_layout` zera o slot ao abrir.
    p.horizontalPhase = e.b(kHorizontalPhase);
    p.phaseTurns = finite_or(e.f(kPhase), 0.0f) / 360.0f;
    return p;
}

Rect projected_region(const LayerPlacement& pl) noexcept {
    if (!pl.inScene3d) return visible_layer_rect(pl);
    if (!pl.compWidth || !pl.compHeight) return {};
    const Mat4& m = pl.compFromLayer;
    f64 minX = 1e30, minY = 1e30, maxX = -1e30, maxY = -1e30;
    for (const f64 qy : {0.0, static_cast<f64>(pl.compHeight)}) {
        for (const f64 qx : {0.0, static_cast<f64>(pl.compWidth)}) {
            const f64 a = m.col[0].x - qx * m.col[0].w;
            const f64 b = m.col[0].y - qy * m.col[0].w;
            const f64 c = m.col[1].x - qx * m.col[1].w;
            const f64 d = m.col[1].y - qy * m.col[1].w;
            const f64 tx = qx * m.col[3].w - m.col[3].x;
            const f64 ty = qy * m.col[3].w - m.col[3].y;
            const f64 det = a * d - b * c;
            if (!std::isfinite(det) || std::fabs(det) < 1e-12) return {};
            const f64 x = (d * tx - c * ty) / det;
            const f64 y = (a * ty - b * tx) / det;
            const f64 w = m.col[0].w * x + m.col[1].w * y + m.col[3].w;
            if (!std::isfinite(x) || !std::isfinite(y) || !(w > 1e-6)) return {};
            minX = std::min(minX, x); maxX = std::max(maxX, x);
            minY = std::min(minY, y); maxY = std::max(maxY, y);
        }
    }
    return {static_cast<f32>(minX), static_cast<f32>(minY),
            static_cast<f32>(maxX - minX), static_cast<f32>(maxY - minY)};
}

Vec2 coverage_factors(const Params&, const LayerPlacement& pl) noexcept {
    const Vec2 none{1.0f, 1.0f};
    const f32 w = static_cast<f32>(pl.layerWidth);
    const f32 h = static_cast<f32>(pl.layerHeight);
    if (w <= 0.0f || h <= 0.0f || pl.compWidth == 0 || pl.compHeight == 0) return none;
    if (pl.inScene3d) {
        const Rect visible = projected_region(pl);
        if (visible.w <= 0 || visible.h <= 0) return {kMaxCoverage, kMaxCoverage};
        const f32 x = std::max(std::fabs(visible.x - w * .5f), std::fabs(visible.x + visible.w - w * .5f));
        const f32 y = std::max(std::fabs(visible.y - h * .5f), std::fabs(visible.y + visible.h - h * .5f));
        return {std::clamp(2 * x / w, 1.f, kMaxCoverage), std::clamp(2 * y / h, 1.f, kMaxCoverage)};
    }

    LayerPlacement seen = pl;
    seen.preserveFullExtent = false;
    const Rect visible = visible_layer_rect(seen);
    if (!(visible.w > 0.f && visible.h > 0.f)) return none;
    const f32 x = std::max(std::fabs(visible.x - w * .5f), std::fabs(visible.x + visible.w - w * .5f));
    const f32 y = std::max(std::fabs(visible.y - h * .5f), std::fabs(visible.y + visible.h - h * .5f));
    return {std::clamp(2 * x / w, 1.f, kMaxCoverage), std::clamp(2 * y / h, 1.f, kMaxCoverage)};
}

Rect tiled_region(const Params& p, const LayerPlacement& pl) noexcept {
    const f32 w = static_cast<f32>(pl.layerWidth);
    const f32 h = static_cast<f32>(pl.layerHeight);
    const Vec2 f = coverage_factors(p, pl);
    const f32 rw = w * f.x, rh = h * f.y;
    return Rect{w * 0.5f - rw * 0.5f, h * 0.5f - rh * 0.5f, rw, rh};
}

Vec2 reference_lookup(const Params& p, Vec2 pos) noexcept {
    const f32 tx = std::max(p.tileX, 1e-4f), ty = std::max(p.tileY, 1e-4f);
    // Em unidades de LADRILHO: 0 no centro de um ladrilho, ±0,5 nas bordas.
    f32 ux = (pos.x - p.centerX) / tx;
    f32 uy = (pos.y - p.centerY) / ty;
    if (p.legacyClamp) return Vec2{std::clamp(ux + 0.5f, 0.0f, 1.0f), std::clamp(uy + 0.5f, 0.0f, 1.0f)};
    if (p.horizontalPhase) uy += p.phaseTurns * std::floor(ux + 0.5f);
    else                   ux += p.phaseTurns * std::floor(uy + 0.5f);
    const f32 cx = std::floor(ux + 0.5f), cy = std::floor(uy + 0.5f);
    f32 fx = ux - cx, fy = uy - cy;
    if (p.mirror) {
        if (std::fmod(std::fabs(cx), 2.0f) >= 0.5f) fx = -fx;
        if (std::fmod(std::fabs(cy), 2.0f) >= 0.5f) fy = -fy;
    }
    return Vec2{0.5f + fx, 0.5f + fy};
}

bool inside_output(const Params& p, Vec2 uv) noexcept {
    const f32 hx = p.outputX >= 1.0f ? kNoWindowHalf : p.outputX * 0.5f;
    const f32 hy = p.outputY >= 1.0f ? kNoWindowHalf : p.outputY * 0.5f;
    return std::fabs(uv.x - 0.5f) <= hx && std::fabs(uv.y - 0.5f) <= hy;
}

bool upgrade_legacy_layout(Layer& layer, EffectInstance& fx) noexcept {
    if (fx.type != effect_type_id(effect_keys::kMotionTile)) return false;
    auto track = [&](u32 param) { return layer.tracks.find(TrackProperty::EffectParam, fx.id, param_track_key(param, 0)); };

    // "Esticar bordas" (slot oculto): em QUALQUER disposição salva. Um projeto
    // de 9 slots convertido pelas builds 2126–2139 já tem 10/11 slots e ainda
    // carrega o valor; sem controle na tela, nada o desligava. Zera constante,
    // expressão e keyframes; nada mais da layer muda.
    bool changed = false;
    if (fx.params.size() > kLegacyClamp) {
        ParamSlot& clamp = fx.params[kLegacyClamp];
        const u32 key = param_track_key(kLegacyClamp, 0);
        const bool keyed = track(kLegacyClamp) != nullptr;
        if (clamp.constant.as_bool() || clamp.source != ParamSource::Constant || keyed) {
            clamp = ParamSlot{};
            clamp.constant = ParamValue::boolean(false);
            layer.tracks.remove_if([&](const Track& t) {
                return t.property == TrackProperty::EffectParam && t.effectIndex == fx.id && t.effectParamIndex == key;
            });
            changed = true;
        }
    }
    if (fx.params.size() != kLegacyParamCount) return changed;

    // Saída: a anterior nunca recortava (só ampliava uma região que já cobria
    // o quadro), então o desenho antigo é a janela no quadro inteiro.
    for (u32 i : {static_cast<u32>(kOutputWidth), static_cast<u32>(kOutputHeight)}) {
        fx.params[i] = ParamSlot{};
        fx.params[i].constant = ParamValue::scalar(100.0f);
        const u32 key = param_track_key(i, 0);
        layer.tracks.remove_if([&](const Track& t) {
            return t.property == TrackProperty::EffectParam && t.effectIndex == fx.id && t.effectParamIndex == key;
        });
    }
    // Fase: o eixo troca (coluna em Y ↔ linha em X) e o sentido inverte.
    ParamSlot& horizontal = fx.params[kHorizontalPhase];
    horizontal.constant = ParamValue::boolean(!horizontal.constant.as_bool());
    if (Track* t = track(kHorizontalPhase)) {
        t->staticValue = t->staticValue > 0.5f ? 0.0f : 1.0f;
        for (Keyframe& k : t->keys) k.value = k.value > 0.5f ? 0.0f : 1.0f;
    }
    ParamSlot& phase = fx.params[kPhase];
    phase.constant.v[0] = -phase.constant.v[0];
    if (Track* t = track(kPhase)) {
        t->staticValue = -t->staticValue;
        for (Keyframe& k : t->keys) {
            k.value = -k.value;
            k.tangentIn = -k.tangentIn;
            k.tangentOut = -k.tangentOut;
        }
    }
    ParamSlot marker;
    marker.constant = ParamValue::scalar(1.0f);
    fx.params.push_back(marker);
    return true;
}

bool periodic_inverse(const Mat4& m, u32 compWidth, u32 compHeight, PeriodicPlane& out) noexcept {
    if (!compWidth || !compHeight) return false;
    // Invert the plane homography in double precision. Coordinates are NDC,
    // so fragment interpolation never subtracts a huge finite tile-wall box.
    const f64 sx=2./compWidth, sy=2./compHeight;
    const f64 a=sx*m.col[0].x-m.col[0].w,b=sx*m.col[1].x-m.col[1].w,c=sx*m.col[3].x-m.col[3].w;
    const f64 d=sy*m.col[0].y-m.col[0].w,f=sy*m.col[1].y-m.col[1].w,g=sy*m.col[3].y-m.col[3].w;
    const f64 h=m.col[0].w,i=m.col[1].w,j=m.col[3].w;
    const f64 determinant=a*(f*j-g*i)-b*(d*j-g*h)+c*(d*i-f*h);
    if (!std::isfinite(determinant)||std::fabs(determinant)<1e-15) return false;
    out.inverseX={static_cast<f32>((f*j-g*i)/determinant),static_cast<f32>((c*i-b*j)/determinant),static_cast<f32>((b*g-c*f)/determinant),0};
    out.inverseY={static_cast<f32>((g*h-d*j)/determinant),static_cast<f32>((a*j-c*h)/determinant),static_cast<f32>((c*d-a*g)/determinant),0};
    out.inverseW={static_cast<f32>((d*i-f*h)/determinant),static_cast<f32>((b*h-a*i)/determinant),static_cast<f32>((a*f-b*d)/determinant),0};
    return true;
}

bool build_scene_plane(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& input,
                       PeriodicPlane& out) noexcept {
    out = {};
    if (!e.placement || !e.placement->inScene3d || !input.valid()) return false;
    const auto& pl = *e.placement;
    if (!pl.compWidth || !pl.compHeight) return false;
    const Params p = params_from(e);
    Rect box = input.virtualSourceRegion.w > 0.f && input.virtualSourceRegion.h > 0.f
        ? input.virtualSourceRegion : input.region;
    if (pl.layerWidth && pl.layerHeight) {
        const Rect overlap = Rect::intersect(box, {0,0,static_cast<f32>(pl.layerWidth),static_cast<f32>(pl.layerHeight)});
        if (overlap.w > .5f && overlap.h > .5f) box = overlap;
    }
    if (!(box.w>0 && box.h>0)) return false;
    if (!periodic_inverse(pl.compFromLayer, pl.compWidth, pl.compHeight, out)) return false;
    out.box={box.x,box.y,box.w,box.h};
    out.tile={std::max(p.tileX,1e-4f),std::max(p.tileY,1e-4f),p.centerX,p.centerY};
    out.flags={p.mirror?1.f:0.f,p.phaseTurns,p.horizontalPhase?1.f:0.f,p.legacyClamp?1.f:0.f};
    out.window={p.outputX>=1.f?kNoWindowHalf:p.outputX,p.outputY>=1.f?kNoWindowHalf:p.outputY,0,0};
    // The pyramid contains one source tile, never the projected wall. Reductions
    // add at most one source's pixel count plus14texels (about1/3 for large2D
    // inputs). Only a cropped source needs a separate level zero; otherwise the
    // existing source texture is borrowed from the normal FrameGraph budget.
    u32 w=0,height=0;ctx.region_size(box,input.texel_scale_x(),w,height);
    if (!w||!height) return false;
    FGTexture base=input.texture;
    const bool sameBox=std::fabs(box.x-input.region.x)<1e-4f&&std::fabs(box.y-input.region.y)<1e-4f
        &&std::fabs(box.w-input.region.w)<1e-4f&&std::fabs(box.h-input.region.h)<1e-4f;
    if (!sameBox||w!=input.width||height!=input.height) {
        base=ctx.texture("scene-tile-source",w,height);
        const Vec4 map=EffectBuildContext::uv_map(box,input.region);
        if(ctx.fullscreen_pass("scene-tile-source",PassStage::Effects,base,ShaderId::common_copy_frag,
            {PassTexture{input.texture,{},CommonSampler::LinearClamp}},&map,sizeof(map))==kInvalidIndex)return false;
    }
    std::array<FGTexture,14> all{};all[0]=base;u32 fullCount=1;
    const u32 baseW=w,baseH=height; u64 reducedPixels=0;
    while ((w>1||height>1)&&fullCount<all.size()) {
        const u32 nextW=std::max(1u,(w+1)/2),nextH=std::max(1u,(height+1)/2);
        reducedPixels+=static_cast<u64>(nextW)*nextH;
        if(reducedPixels>static_cast<u64>(baseW)*baseH+14)return false;
        const auto reduced=ctx.texture("scene-tile-prefilter",nextW,nextH);
        // A mip level integrates a2x2 footprint. The blur downsample's4x4
        // filter has a different support and must not replace that footprint.
        const Vec4 uniforms{1,1,0,0};
        if(ctx.fullscreen_pass("scene-tile-prefilter",PassStage::Effects,reduced,ShaderId::common_copy_frag,
            {PassTexture{all[fullCount-1],{},p.mirror?CommonSampler::LinearClamp:CommonSampler::LinearRepeat}},
            &uniforms,sizeof(uniforms))==kInvalidIndex)return false;
        all[fullCount++]=reduced;w=nextW;height=nextH;
    }
    if(w!=1||height!=1)return false;
    out.count=std::min<u32>(fullCount,kSceneTileSlots);
    for(u32 n=0;n<out.count;++n)out.textures[n]=all[n];
    if(fullCount>kSceneTileSlots)out.textures[kSceneTileSlots-1]=all[fullCount-1];
    for(u32 n=out.count;n<kSceneTileSlots;++n)out.textures[n]=out.textures[out.count-1];
    out.mips={static_cast<f32>(baseW),static_cast<f32>(baseH),static_cast<f32>(fullCount-1),static_cast<f32>(out.count)};
    return true;
}

} // namespace motion_tile

namespace builtin {
namespace {

class MotionTile final : public Effect {
public:
    bool needs_full_input() const noexcept override { return true; }
    const EffectInfo& info() const noexcept override {
        static const EffectInfo i{effect_keys::kMotionTile, "Motion Tile", "Estilizar", EffectClass::Domain};
        return i;
    }
    void declare_parameters(ParameterRegistry& p) const override {
        using namespace motion_tile;
        // A ORDEM É O `ParamIndex` de MotionTile.hpp. Sliders nas faixas do
        // app antigo; digitado, o centro vai a ±10 layers e o ladrilho a 1000%.
        p.add_point2("tile_center", "Centro do ladrilho", Vec2{0.5f, 0.5f}, -1.0f, 2.0f,
                     kParamAnimatable | kParamRelative);
        p.typed_range(-10.0f, 10.0f);
        p.add_float("tile_width", "Largura do ladrilho", 100.0f, 1.0f, 500.0f,
                    kParamAnimatable | kParamPercent, "%");
        p.typed_range(1.0f, kMaxTileScale * 100.0f);
        p.add_float("tile_height", "Altura do ladrilho", 100.0f, 1.0f, 500.0f,
                    kParamAnimatable | kParamPercent, "%");
        p.typed_range(1.0f, kMaxTileScale * 100.0f);
        p.add_float("output_width", "Largura da saída", 100.0f, 0.0f, kMaxOutput * 100.0f,
                    kParamAnimatable | kParamPercent, "%");
        p.add_float("output_height", "Altura da saída", 100.0f, 0.0f, kMaxOutput * 100.0f,
                    kParamAnimatable | kParamPercent, "%");
        p.add_bool("mirror_edges", "Espelhar bordas", false);
        {
            // "Esticar bordas" do Motion Tile anterior: oculto, só projeto antigo.
            ParamSpec old;
            old.id = "clamp_edges";
            old.label = "Esticar bordas";
            old.type = ParamType::Bool;
            old.flags = kParamHidden;
            old.defaultValue = ParamValue::boolean(false);
            old.minValue = 0.0f;
            old.maxValue = 1.0f;
            p.add(old);
        }
        p.add_angle("phase", "Fase", 0.0f, -360.0f, 360.0f);
        p.typed_range(-36000.0f, 36000.0f);
        p.add_bool("horizontal_phase_shift", "Deslocamento de fase horizontal", false);
        // Marca da disposição atual (ver `upgrade_legacy_layout`).
        p.add_float("layout", "Disposição", 1.0f, 0.0f, 1.0f, kParamHidden);
        p.add_float("tile_scale", "Escala", 100.0f, 1.0f, 500.0f,
                    kParamAnimatable | kParamPercent, "%");
        p.typed_range(1.0f, kMaxTileScale * 100.0f);
    }
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        using namespace motion_tile;
        v[kTileWidth] = ParamValue::scalar(34.0f);    // a miniatura do app antigo: 34%
        v[kTileHeight] = ParamValue::scalar(34.0f);
        v[kMirror] = ParamValue::boolean(true);
        return true;
    }
    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_motion_tile_frag, work));
    }

    bool is_identity(const EffectEval& e) const noexcept override {
        const motion_tile::Params p = motion_tile::params_from(e);
        if (!p.identity_params()) return false;
        // The original layer bounds do not describe an effect stack's input
        // or its readers: a preceding Transform may shrink the image, and a
        // following blur needs repeated pixels outside the composition. Only
        // discard the wall when it is the layer's sole enabled effect.
        if (e.layer) {
            for (const auto& other : e.layer->effects)
                if (other.enabled && &other != e.instance) return false;
        }
        // IDENTIDADE SÓ QUANDO A LAYER JÁ COBRE O QUADRO. Com a layer reduzida,
        // girada ou deslocada, ladrilho 100% JÁ NÃO é a própria layer: é a
        // parede que cobre a composição.
        if (!e.placement) return true;
        const Vec2 f = motion_tile::coverage_factors(p, *e.placement);
        return std::fabs(f.x - 1.0f) < 1e-4f && std::fabs(f.y - 1.0f) < 1e-4f;
    }

    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& input, f32 margin,
                 LayerImage& out) const override {
        using motion_tile::kNoWindowHalf;
        const motion_tile::Params p = motion_tile::params_from(e);

        Rect region = input.region;
        // O LADRILHO é a caixa da layer, não a região da entrada: um desfoque
        // (ou brilho, sombra...) ANTES do Motion Tile alarga a entrada com uma
        // borda transparente, e ladrilhar a entrada inteira punha essa borda
        // entre as cópias — faixas pretas em toda emenda.
        Rect box = input.virtualSourceRegion.w > 0.f && input.virtualSourceRegion.h > 0.f
            ? input.virtualSourceRegion : input.region;
        if (e.placement && e.placement->layerWidth > 0 && e.placement->layerHeight > 0) {
            const Rect layerBox{0.0f, 0.0f, static_cast<f32>(e.placement->layerWidth),
                                static_cast<f32>(e.placement->layerHeight)};
            const Rect inside = Rect::intersect(layerBox, box);
            if (inside.w > 0.5f && inside.h > 0.5f) box = inside;
        }
        if (e.placement) {
            region = motion_tile::tiled_region(p, *e.placement);
            // A parte que o quadro mostra MAIS a margem que os efeitos
            // seguintes leem (desfoque, brilho, distorções). A parede é
            // infinita: a região cresce até cobrir isso tudo,
            // em vez de parar no quadro — senão o desfoque depois
            // do Motion Tile puxava transparente da borda e escurecia o quadro.
            // Efeito que pede a entrada inteira (Twister, Slant, Flow Pinch) deixa a região
            // visível vazia de propósito. Sem ela a margem não entrava e a parede parava
            // na caixa do quadro: o que o warp lia além disso saía preto.
            const Rect wall = region;
            LayerPlacement seen = *e.placement;
            seen.preserveFullExtent = false;
            Rect vis = motion_tile::projected_region(seen);
            if (vis.w > 0.0f && vis.h > 0.0f) {
                // + folga: o canto do quadro cai na borda da caixa visível e o
                // filtro bilinear da composição leria transparente ali.
                const f32 slack = margin + 2.0f + 0.01f * std::max(vis.w, vis.h);
                vis = Rect{vis.x - slack, vis.y - slack, vis.w + 2.0f * slack, vis.h + 2.0f * slack};
                // Não recortar contra 24x a layer: abaixo de 4,2% de escala,
                // ou após um pan longo, isso abria faixas sem imagem. Só a
                // parte visível é rasterizada; region_size limita a textura.
                if (std::isfinite(vis.x) && std::isfinite(vis.y) && std::isfinite(vis.w) && std::isfinite(vis.h)) {
                    region = vis;
                    if (e.placement->preserveFullExtent) {
                        const f32 x0 = std::min(wall.x, vis.x), y0 = std::min(wall.y, vis.y);
                        region = Rect{x0, y0, std::max(wall.x + wall.w, vis.x + vis.w) - x0, std::max(wall.y + wall.h, vis.y + vis.h) - y0};
                    }
                }
            }
        }

        // A região cai na GRADE de texels da entrada: com a origem fora dela,
        // cada texel de saída ficava entre dois da entrada e a cópia central
        // saía refiltrada (mais mole) em vez de idêntica à layer.
        {
            const f32 kx = input.texel_scale_x(), ky = input.texel_scale_y();
            if (kx > 0.0f && ky > 0.0f && std::isfinite(kx) && std::isfinite(ky)) {
                const f32 x0 = input.region.x + std::floor((region.x - input.region.x) * kx + 1e-3f) / kx;
                const f32 y0 = input.region.y + std::floor((region.y - input.region.y) * ky + 1e-3f) / ky;
                const f32 x1 = input.region.x + std::ceil((region.x + region.w - input.region.x) * kx - 1e-3f) / kx;
                const f32 y1 = input.region.y + std::ceil((region.y + region.h - input.region.y) * ky - 1e-3f) / ky;
                if (x1 > x0 && y1 > y0) region = Rect{x0, y0, x1 - x0, y1 - y0};
            }
        }

        // A finite output window has a finite preimage on a visible plane.
        // Clip the raster region to its bounds after grid alignment: close to
        // the camera, magnifying a full-layer alpha mask would magnify its
        // bilinear fringe too. The resulting geometry now bounds that fringe.
        if (e.placement && e.placement->inScene3d && p.outputX < 1.f && p.outputY < 1.f) {
            const auto& pl = *e.placement;
            const Mat4& m = pl.compFromLayer;
            f64 minX=1e30,minY=1e30,maxX=-1e30,maxY=-1e30;
            bool finite = pl.compWidth && pl.compHeight;
            for (const f32 cy : {.5f-.5f*p.outputY,.5f+.5f*p.outputY})
                for (const f32 cx : {.5f-.5f*p.outputX,.5f+.5f*p.outputX}) {
                    const f64 qx=static_cast<f64>(cx)*pl.compWidth,qy=static_cast<f64>(cy)*pl.compHeight;
                    const f64 a=m.col[0].x-qx*m.col[0].w,c=m.col[1].x-qx*m.col[1].w;
                    const f64 b=m.col[0].y-qy*m.col[0].w,d=m.col[1].y-qy*m.col[1].w;
                    const f64 tx=qx*m.col[3].w-m.col[3].x,ty=qy*m.col[3].w-m.col[3].y;
                    const f64 det=a*d-b*c;
                    if (!std::isfinite(det)||std::fabs(det)<1e-10) {finite=false;continue;}
                    const f64 x=(d*tx-c*ty)/det,y=(a*ty-b*tx)/det;
                    const f64 z=m.col[0].w*x+m.col[1].w*y+m.col[3].w;
                    if(!std::isfinite(x)||!std::isfinite(y)||z<=0) {finite=false;continue;}
                    minX=std::min(minX,x);maxX=std::max(maxX,x);minY=std::min(minY,y);maxY=std::max(maxY,y);
                }
            if(finite && maxX>minX && maxY>minY) {
                const Rect clipped=Rect::intersect(region,{static_cast<f32>(minX),static_cast<f32>(minY),
                    static_cast<f32>(maxX-minX),static_cast<f32>(maxY-minY)});
                if(clipped.w>0 && clipped.h>0)region=clipped;
            }
        }

        u32 w = 0, h = 0;
        f32 density = input.texel_scale_x();
        const bool extremeCoverage = e.placement &&
            (region.w > std::max(1u, e.placement->layerWidth) * motion_tile::kMaxCoverage ||
             region.h > std::max(1u, e.placement->layerHeight) * motion_tile::kMaxCoverage);
        if (extremeCoverage && !e.placement->inScene3d) {
            const Mat4& m = e.placement->compFromLayer;
            const f32 projected = std::max(std::hypot(m.col[0].x, m.col[0].y), std::hypot(m.col[1].x, m.col[1].y));
            // Só a expansão além do antigo teto de 24x precisa desta redução.
            // Em escalas normais, preservar a grade/densidade da entrada evita
            // refiltrar as cópias e alterar margens dos efeitos seguintes.
            if (std::isfinite(projected) && projected > 0.0f) density = std::min(density, projected);
        }
        ctx.region_size(region, density, w, h);

        struct {
            Vec4 uvMap;
            Vec4 tile;
            Vec4 flags;
            Vec4 inset;
            Vec4 windowX;
            Vec4 windowY;
            Vec4 box;
            Vec4 windowW;
        } u{};
        // p = coordenada normalizada NO LADRILHO (a caixa da layer) do pixel
        // de saída; `box` leva o ponto do ladrilho ao uv da entrada.
        u.uvMap = EffectBuildContext::uv_map(region, box);
        u.box = EffectBuildContext::uv_map(box, input.region);
        u.tile = Vec4{std::max(p.tileX, 1e-4f), std::max(p.tileY, 1e-4f), p.centerX, p.centerY};
        u.flags = Vec4{p.mirror ? 1.0f : 0.0f, p.phaseTurns, p.horizontalPhase ? 1.0f : 0.0f,
                       p.legacyClamp ? 1.0f : 0.0f};
        // Meio texel DA TEXTURA DE ENTRADA para dentro da borda: uma emenda
        // amostra exatamente a borda, e o filtro linear ali traria a margem
        // transparente — um fio claro em toda emenda.
        // Medido no ladrilho: meio texel da entrada dividido pela fração da
        // entrada que a caixa ocupa.
        u.inset = Vec4{0.5f / (static_cast<f32>(std::max(input.width, 1u)) * std::max(u.box.x, 1e-6f)),
                       0.5f / (static_cast<f32>(std::max(input.height, 1u)) * std::max(u.box.y, 1e-6f)), 0, 0};

        // A JANELA DE SAÍDA, medida no QUADRO: o uv da textura de saída vai ao
        // uv da composição pela projeção (região → px da layer → quadro).
        // Em 100% ou mais não corta; W=1 preserva a conta afim das camadas 2D.
        const f32 hx = p.outputX >= 1.0f ? kNoWindowHalf : p.outputX * 0.5f;
        const f32 hy = p.outputY >= 1.0f ? kNoWindowHalf : p.outputY * 0.5f;
        u.windowX = Vec4{0, 0, 0, kNoWindowHalf};
        u.windowY = Vec4{0, 0, 0, kNoWindowHalf};
        u.windowW = Vec4{0, 0, 1, 0};
        if (e.placement && e.placement->compWidth && e.placement->compHeight
            && (hx < kNoWindowHalf || hy < kNoWindowHalf)) {
            const Mat4& m = e.placement->compFromLayer;
            const f32 a = m.col[0].x, b = m.col[0].y, c = m.col[1].x, d = m.col[1].y;
            const f32 cw = static_cast<f32>(e.placement->compWidth);
            const f32 ch = static_cast<f32>(e.placement->compHeight);
            u.windowX = Vec4{a * region.w / cw, c * region.h / cw,
                             (a * region.x + c * region.y + m.col[3].x) / cw - 0.5f, hx};
            u.windowY = Vec4{b * region.w / ch, d * region.h / ch,
                             (b * region.x + d * region.y + m.col[3].y) / ch - 0.5f, hy};
            if (e.placement->inScene3d) {
                // Center the homogeneous numerator before dividing by W.
                // This keeps the same frame window through rotation and depth.
                u.windowW = Vec4{m.col[0].w * region.w, m.col[1].w * region.h,
                    m.col[0].w * region.x + m.col[1].w * region.y + m.col[3].w, 0};
                u.windowX.x -= .5f * u.windowW.x;
                u.windowX.y -= .5f * u.windowW.y;
                u.windowX.z += .5f - .5f * u.windowW.z;
                u.windowY.x -= .5f * u.windowW.x;
                u.windowY.y -= .5f * u.windowW.y;
                u.windowY.z += .5f - .5f * u.windowW.z;
            }
        }

        const FGTexture tex = ctx.texture("motion-tile", w, h);
        if (ctx.fullscreen_pass("motion-tile", PassStage::Effects, tex, ShaderId::effects_motion_tile_frag,
                                {PassTexture{input.texture, {}, CommonSampler::LinearClamp}},
                                &u, sizeof(u)) == kInvalidIndex) {
            return Errc::PipelineCompileFailed;
        }
        out = LayerImage{tex, region, w, h};
        out.tiled = true;
        return OkStatus;
    }
};

} // namespace

void register_motion_tile_effect(EffectRegistry& r) { (void)r.add(std::make_unique<MotionTile>()); }

} // namespace builtin

void register_builtin_effects(EffectRegistry& registry) {
    // Ordem do menu "adicionar efeito". O bloco novo (Fase 7.3) entra depois
    // dos que já existiam para não mudar a ordem que o dono já conhece.
    builtin::register_transform_effect(registry);
    builtin::register_color_effects(registry);
    builtin::register_blur_effects(registry);
    builtin::register_glow_effect(registry);
    builtin::register_motion_tile_effect(registry);
    builtin::register_keying_effects(registry);
    builtin::register_expression_controls(registry);
    builtin::register_echo_effect(registry);
    builtin::register_distort_effects(registry);
    builtin::register_gap_effects_046(registry);
    builtin::register_stylize_effects(registry);
    builtin::register_light_effects(registry);
    builtin::register_glitch_effects(registry);
    builtin::register_temporal_effects(registry);
    builtin::register_transition_effects(registry);
    builtin::register_optical_effects(registry);
    builtin::register_sampled_blur_effects(registry);
    builtin::register_pattern_effects(registry);
    builtin::register_corner_pin_effect(registry);
    builtin::register_media_lab_effects(registry);
    builtin::register_studio_light_effects(registry);
    builtin::register_tracery_effect(registry);
    // Pacote de paridade: comportamentos de movimento, transições por forma
    // e acabamento. No fim, para não mudar a ordem que o dono já conhece.
    builtin::register_motion_behavior_effects(registry);
    builtin::register_shape_transition_effects(registry);
    builtin::register_finishing_effects(registry);
    // Geradores e recorte do editor antigo, nativos. Sempre depois dos que
    // já existiam.
    builtin::register_generate_effects(registry);
    builtin::register_matte_effects(registry);
    // O VHS de Estilizar, depois de todos.
    builtin::register_vhs_look_effect(registry);
    // Mapa de profundidade (IA): no fim, depois de todos.
    builtin::register_depth_effects(registry);
    builtin::register_rotobrush_effect(registry);
    builtin::register_lens_distortion_effect(registry);
    builtin::register_grid_layout_effects(registry);
    // Pacote de áudio: os efeitos de som da camada (categoria Áudio) e os
    // visuais Forma de onda, Espectro de áudio e Bolas. Sempre no fim.
    builtin::register_audio_pack_effects(registry);
    // Tremor em trancos (do app antigo). Depois de todos.
    builtin::register_twitch_effect(registry);
    // Particular (as partículas do app antigo). Depois de todos.
    builtin::register_particular_effect(registry);
    // Sempre no FIM (a ordem é a do catálogo salvo): o layout das partes das formas 3D.
    builtin::register_shape3d_layout_effect(registry);
    // Detectar movimento (Tempo). Sempre no FIM.
    builtin::register_motion_detect_effect(registry);
    // Emulador CRT, Tremor dissolvente e Mapa de deslocamento. Sempre no FIM.
    builtin::register_retro_displace_effects(registry);
    // Datamosh (Glitch). Sempre no FIM.
    builtin::register_datamosh_effect(registry);
    builtin::register_motion_extras(registry);
    builtin::register_repeat_extras(registry);
    builtin::register_keying_extras(registry);
    builtin::register_matte_choker(registry);
    builtin::register_surface_deform_effects(registry);
    builtin::register_bend_effect(registry);
    builtin::register_page_turn_effect(registry);
    // Vidro líquido, Dissolver com ruído e 8 bits. Sempre no FIM.
    builtin::register_optical_stylize_effects(registry);
    // Desintegrar (Transição). No fim.
    builtin::register_disintegrate_effect(registry);
    // Malha de deformação (Distorcer). No fim.
    builtin::register_mesh_warp_effect(registry);
    // Fantoche (Distorcer). No fim.
    builtin::register_puppet_effect(registry);
    builtin::register_move_along_path_effect(registry);
    builtin::register_procedural_wipes(registry);
    builtin::register_lens_gradient(registry);
    builtin::register_pixel_encoder(registry);
    builtin::register_starglow(registry);
    builtin::register_pix_dither(registry);
    builtin::register_color_quantize_effects(registry);
    builtin::register_glow_scan_effect(registry);
    builtin::register_video_glitch(registry);
    builtin::register_displace_transform(registry);
    builtin::register_raster_extrude(registry);
    builtin::register_object3d_effects(registry);
    builtin::register_flow_time_effects(registry);
    // Pacote CC (distorções, estilo e transições). No fim.
    builtin::register_cc_distort_effects(registry);
    builtin::register_cc_stylize_effects(registry);
    builtin::register_cc_transitions(registry);
    // Saber (Luz) e Luma Dissolve (Transição) — 0.1.8 BETA 2. No fim.
    builtin::register_saber_effect(registry);
    builtin::register_luma_dissolve_effect(registry);
    // Progresso do desenho (Desenho) — 0.2.5. No fim.
    builtin::register_drawing_progress_effect(registry);
    // Aurora (Gerar) — 0.2.7. No fim.
    builtin::register_aurora_effect(registry);
    builtin::register_reflective_floor(registry);   // 0.4.1
    // Edições aleatórias (Tempo) — 0.2.7. No fim.
    builtin::register_random_edits_effect(registry);
    // Correção de cor (Cor) — 0.3.0. No fim.
    builtin::register_color_grade_effect(registry);
    // Constelação (3D) — 0.3.0. No fim.
    builtin::register_constellation_effect(registry);
    // Aprimorar (Nitidez) — 0.3.0. No fim.
    builtin::register_enhance_effect(registry);
    // Copiar fundo (Utilitário) — 0.3.0. No fim.
    builtin::register_copy_background_effect(registry);
    // AureaHyper: Hyper Upscale, Hyper Clean e Hyper Motion — 0.3.2. No fim.
    builtin::register_hyper_effects(registry);
    // Remover fundo (Keying) — 0.4.5. No fim.
    builtin::register_background_remove_effect(registry);
    tracking::register_tracker_effects(registry);
    // Pedidos de usuários da 0.4.5: Reflexo na água, Envolver com luz, Caneta
    // esferográfica, Poeira e Looks de cinema. No fim.
    builtin::register_water_wrap_ballpoint_effects(registry);
    builtin::register_dust_transition(registry);
    builtin::register_color_looks_effect(registry);
    // Pedidos de usuários da 0.4.5: Tile Shift, Hexagon Tile Rotate/Shift,
    // Hollow Box e Time Displacement. No fim.
    builtin::register_tile_shift_effects(registry);
    builtin::register_hollow_box_effect(registry);
    builtin::register_time_displacement_effect(registry);
    // Lote "AE 2026": os efeitos do AE que faltavam (cor, recorte, estilizar,
    // gerar, transições, profundidade da IA, áudio). Sempre no FIM.
    builtin::register_ae_effects_2026(registry);
    // Headbop (Distorcer) — 0.5.2: a pessoa balança na batida. No fim.
    builtin::register_headbop_effect(registry);
    // Pacote "Mar" — 0.5.2: Oceano, Embaixo d'água, Cáusticas, Onda na praia. No fim.
    builtin::register_sea_effects(registry);
    // Textura — 0.5.2: textura procedural (ou imagem) por cima da camada. No fim.
    builtin::register_texture_overlay_effect(registry);
    builtin::register_cartoon_motion_effect(registry);
    builtin::register_twitch_reference_effect(registry);
    builtin::register_fast_blur_reference(registry);
    // AE reference batch A (behaviour reconstructed from AE 2027): Radial
    // Blur, Radial Shadow, Detail-preserving Upscale, Posterize Time and Time
    // Displacement. Always appended.
    builtin::register_reference_batch_a(registry);
    // AE reference batch C: Extrude, Depth Field, Smear and Glitchify. Always appended.
    builtin::register_reference_batch_c(registry);
    // AE reference batch B: Card Wipe, Card Dance (and Shatter). Always appended.
    builtin::register_reference_batch_b(registry);
    // AE reference batch A2: Detail-preserving Upscale. Always appended.
    builtin::register_upscale_reference(registry);
    // Rig 2D de rosto (Distorcer): parâmetros de rosto sem IA. No fim.
    builtin::register_face_rig_effect(registry);
    builtin::register_face_rig_part_effect(registry);
    builtin::register_aurea_mosh_effect(registry);
    builtin::register_pixel_galatic_effect(registry);
    // Lote 1.1.5 (DogVision a DistortBlur). Sempre no fim.
    builtin::register_fx115(registry);
    // 1.1.6 "Cena 3D" (IA): Relevo 3D e Luz volumétrica. Sempre no fim.
    builtin::register_depth_relief_effect(registry);
    builtin::register_volumetric_light_effect(registry);
    builtin::register_depth_light_effect(registry);
    // Nuvem 3D (kit de céu da forma Nuvem). Sempre no FIM.
    builtin::register_cloud3d_effect(registry);
    // Lote Ajuste (Monochrome a ShowBadColors, medidos no AE). Sempre no FIM.
    builtin::register_fx_adjust(registry);
    // Lote Desfoque 1 (FilterBlur a MedianChannels, medidos no AE). Sempre no FIM.
    builtin::register_fx_blur(registry);
    // Lote Desfoque 2 (DetailSharpen a PrismDefocus, medidos no AE). Sempre no FIM.
    builtin::register_fx_blur2(registry);
    // Lote Distorcer 1 (WarpTransform a WarpMagnify, medidos no AE). Sempre no FIM.
    builtin::register_fx_distort(registry);
    // Lote Estilizar 1 (Solarize a Mosaic, medidos no AE). Sempre no FIM.
    builtin::register_fx_stylize(registry);
    // Lote Transições 1 (cortinas WipeCircle a WipeDiffuse e Dissolve, medidos no AE). Sempre no FIM.
    builtin::register_fx_wipe(registry);
    // Lote Transições 2 (DissolveLuma a DissolvePuddle, medidos no AE). Sempre no FIM.
    builtin::register_fx_dissolve(registry);
    // Lote Renderizar 1 (Gradient, GradientRadial, GradientMulti, Grid, Shape). Sempre no FIM.
    builtin::register_fx_render(registry);
    // Lote Transições 3 (SwishPan, CardFlip, Swish3D). Sempre no FIM.
    builtin::register_fx_motion_transition(registry);
    // Lote Estilizar 3 (Emboss…, Posterize, Diffuse, ZFog). Sempre no FIM.
    builtin::register_fx_stylize3(registry);
    // Lote Estilizar 4 (HalfTone…, ScanLines…, Grain…). Sempre no FIM.
    builtin::register_fx_stylize4(registry);
    // Lote Composição (Layer, MathOps, MatteOps, MatteOpsComp, ZComp, EdgeFlash). Sempre no FIM.
    builtin::register_fx_composite(registry);
    // Lote Tempo 1 (FreezeFrame…, CutToDissolve, TimeAverage, Trails, Flicker). Sempre no FIM.
    builtin::register_fx_time(registry);
    // Lote Iluminação 1 (Glow…). Sempre no FIM.
    builtin::register_fx_light(registry);
    // Lote Faixas (StripSlide, StripSlideTransition). Sempre no FIM.
    builtin::register_fx_strip(registry);
    // Lote Transições 5 (cortinas de ruído: Blobs, Clouds, Cells, Weave, Pointalize, Bubble). Sempre no FIM.
    builtin::register_fx_wipe_noise(registry);
    // Lote Renderizar 3 (Clouds…). Sempre no FIM.
    builtin::register_fx_clouds(registry);
    builtin::register_fx_texture(registry);
    builtin::register_fx_wipe_noise2(registry);
    // 1.2.0 (F9): Deformadores estilo Live2D (warp, árvore, keyforms, pêndulo). Sempre no FIM.
    builtin::register_deformers_effect(registry);
    // Ferramentas de cena 3D (deformar, espalhar, física, câmera). Sempre no FIM.
    builtin::register_scene3d_tools(registry);
    // 1.2.6: tom, pintura e voz. Sempre no FIM.
    builtin::ae26::register_tone(registry);
    builtin::ae26::register_paint(registry);
    builtin::register_audio_voice_effects(registry);
    // Liquid Glass: substitui o Vidro líquido no catálogo. Sempre no FIM.
    builtin::register_liquid_lens_effect(registry);
}

} // namespace aurea
