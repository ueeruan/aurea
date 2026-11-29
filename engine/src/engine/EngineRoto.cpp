// =============================================================================
//  Aurea / engine / EngineRoto.cpp
//
//  O Roto Brush do Rotobrush IA (referência: Roto Brush do After Effects):
//  traços de objeto/fundo pintados no palco, guardados na instância do efeito
//  (parâmetro de curva oculto, só acrescentado), e o "Propagar clipe". As
//  interfaces mandam pontos em px da composição; a conta para a camada e o
//  quadro da fonte é daqui (a mesma do render).
// =============================================================================
#include "aurea/Engine.hpp"

#include "aurea/ai/RotoMatte.hpp"
#include "aurea/ai/RotoService.hpp"
#include "aurea/effects/EffectRegistry.hpp"
#include "aurea/render/Renderer.hpp"

#include <algorithm>
#include <cmath>

namespace aurea {
namespace {

EffectInstance* roto_instance(Composition* comp, u64 layerId, u32 effectId, Layer*& layer) noexcept {
    layer = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    if (!layer || (layer->kind != LayerKind::Image && layer->kind != LayerKind::Video)) return nullptr;
    EffectInstance* e = layer->find_effect(EffectId{effectId, 0});
    if (!e || (e->type != effect_type_id(effect_keys::kRotobrush) &&
               e->type != effect_type_id(effect_keys::kBackgroundRemove))) return nullptr;
    return e;
}

/// O slot dos traços, criado (com os padrões) numa instância antiga.
CurveData* roto_curve(EffectInstance& e, const ParameterRegistry& specs) {
    if (specs.count() <= ai::kRotoStrokesParam) return nullptr;
    if (e.params.size() < specs.count()) {
        EffectInstance defaults;
        initialize_instance(defaults, specs);
        for (u32 p = static_cast<u32>(e.params.size()); p < specs.count(); ++p) {
            auto slot = defaults.params[p];
            if (specs.at(p).type == ParamType::Curve) {
                e.curves.push_back(defaults.curves[slot.constant.ref]);
                slot.constant.ref = e.curves.size() - 1;
            } else if (specs.at(p).type == ParamType::Gradient) {
                e.gradients.push_back(defaults.gradients[slot.constant.ref]);
                slot.constant.ref = e.gradients.size() - 1;
            }
            e.params.push_back(slot);
        }
    }
    const u64 ref = e.params[ai::kRotoStrokesParam].constant.ref;
    return ref < e.curves.size() ? &e.curves[ref] : nullptr;
}

/// O quadro da FONTE que a camada mostra no instante (a conta do render).
i64 roto_source_frame(const Project& project, const Composition& comp, const Layer& l, FrameIndex t) noexcept {
    if (l.kind != LayerKind::Video) return 0;
    const Asset* asset = project.asset(l.source);
    if (!asset) return 0;
    const f64 fps = comp.fps() > 0.0 ? comp.fps() : 30.0;
    const f64 srcFps = asset->video.fps > 0.0 ? asset->video.fps : fps;
    const f64 srcFrame = l.source_frame(l.timeline_time(l.local_time(t)));
    if (!std::isfinite(srcFrame)) return 0;
    f64 idx = std::floor(srcFrame / fps * srcFps + 1e-3);
    if (asset->video.frameCount.value > 0) idx = std::min(idx, static_cast<f64>(asset->video.frameCount.value - 1));
    return static_cast<i64>(std::max(idx, 0.0));
}

} // namespace

bool Engine::roto_add_stroke(u64 layerId, u32 effectId, bool background, f32 radius, const f32* xy, u32 count, bool click, bool refine) noexcept try {
    if (!xy || count == 0 || !(radius > 0.0f) || !std::isfinite(radius)) return false;
    std::lock_guard<std::mutex> rl(renderMutex_);
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = nullptr;
    EffectInstance* e = roto_instance(comp, layerId, effectId, l);
    const ParameterRegistry* specs = e ? effectRegistry_.params(e->type) : nullptr;
    if (!e || !specs || l->locked) return false;
    bridge::LayerDetailPOD pod{};
    if (!fill_layer_detail_locked(layerId, pod) || pod.sourceWidth == 0 || pod.sourceHeight == 0) return false;
    const FrameIndex t = editing_frame_locked();
    // Invert the projected source plane, including its homogeneous W. An
    // affine inverse of a 3D/camera transform puts strokes away from the finger.
    bool perspective = false;
    Mat4 w = layer_comp_matrix(*comp, *l, t, &perspective);
    if (perspective && sceneEditor_.enabled)
        w = scene_editor_projection(comp->width(), comp->height(), sceneEditor_) * layer_world_3d(*comp, *l, t);
    const auto unproject = [&](f32 x, f32 y, Vec2& point, f32& scale) noexcept {
        if (!std::isfinite(x) || !std::isfinite(y)) return false;
        const f64 a = f64(w.col[0].x) - f64(x) * w.col[0].w;
        const f64 b = f64(w.col[0].y) - f64(y) * w.col[0].w;
        const f64 c = f64(w.col[1].x) - f64(x) * w.col[1].w;
        const f64 d = f64(w.col[1].y) - f64(y) * w.col[1].w;
        const f64 det = a * d - b * c;
        if (!std::isfinite(det) || std::fabs(det) < 1e-12) return false;
        const f64 rx = f64(x) * w.col[3].w - w.col[3].x;
        const f64 ry = f64(y) * w.col[3].w - w.col[3].y;
        point = Vec2{static_cast<f32>((d * rx - c * ry) / det), static_cast<f32>((a * ry - b * rx) / det)};
        const f64 q = f64(w.col[0].w) * point.x + f64(w.col[1].w) * point.y + w.col[3].w;
        if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(q) || q <= 1e-6) return false;
        // Area-equivalent brush radius at the touched point; also works for
        // ordinary 2D transforms and nonuniform scales.
        scale = static_cast<f32>(std::sqrt(std::fabs(det)) / q);
        return std::isfinite(scale) && scale > 1e-9f;
    };
    const f32 sw = static_cast<f32>(pod.sourceWidth), sh = static_cast<f32>(pod.sourceHeight);
    ai::RotoStroke stroke;
    stroke.background = background;
    stroke.click = click;
    stroke.refine = refine;
    stroke.frame = roto_source_frame(*project_, *comp, *l, t);
    // Pontos com um passo mínimo de ½ raio: o rasterizador preenche entre os
    // pontos, e com ¼ o teto do canal (4000 pontos) acabava em ~20 traços.
    f32 minStep = 0.0f;
    Vec2 last{-1e9f, -1e9f};
    for (u32 i = 0; i < count; ++i) {
        Vec2 point;
        f32 scale = 0.0f;
        if (!unproject(xy[i * 2], xy[i * 2 + 1], point, scale)) continue;
        if (stroke.points.empty()) {
            stroke.radius = std::clamp(radius / scale / std::min(sw, sh), 0.002f, 0.5f);
            minStep = 0.5f * stroke.radius * std::min(sw, sh);
        }
        const f32 margin = stroke.radius * std::min(sw, sh);
        if (point.x < -margin || point.x > sw + margin || point.y < -margin || point.y > sh + margin) continue;
        const f32 lx = point.x, ly = point.y;
        const bool end = i + 1 == count;
        if (!end && std::hypot(lx - last.x, ly - last.y) < minStep && !stroke.points.empty()) continue;
        last = Vec2{lx, ly};
        stroke.points.push_back(Vec2{lx / sw, ly / sh});
    }
    if (stroke.points.empty()) return false;
    if (stroke.points.size() > ai::kRotoMaxStrokePoints) {
        std::vector<Vec2> thin;
        const f32 k = static_cast<f32>(stroke.points.size() - 1) / static_cast<f32>(ai::kRotoMaxStrokePoints - 1);
        for (u32 i = 0; i < ai::kRotoMaxStrokePoints; ++i) thin.push_back(stroke.points[static_cast<usize>(std::lround(i * k))]);
        stroke.points = std::move(thin);
    }
    CurveData* curve = roto_curve(*e, *specs);
    if (!curve) return false;
    ai::RotoStrokes strokes;
    (void)ai::roto_decode(*curve, strokes);
    usize total = stroke.points.size();
    for (const auto& s : strokes) total += s.points.size();
    if (total > ai::kRotoMaxPoints || strokes.size() >= 4000) return false;   // teto do formato
    history_.before_mutation(*comp, project_->timeline().current(),
                             refine ? "refinar borda" : click ? (background ? "clique de fundo" : "clique de objeto")
                                    : background ? "traço de fundo" : "traço de objeto");
    bump_model_revision_locked();
    strokes.push_back(std::move(stroke));
    ai::roto_encode(strokes, *curve);
    project_->mark_dirty();
    // Bugs 0.3.4: o aviso de falha manda "pintar mais um traço"; o traço é o
    // pedido do usuário para a rede que não carregou tentar de novo.
    if (auto* fg = renderer_.foreground_service()) fg->retry_failed();
    // "Atualizar outros quadros": depois de uma propagação, o traço novo refaz
    // os quadros que dependem dele.
    renderer_.bg_cancel_analysis(*project_, *l, *e);
    (void)renderer_.roto_propagate(*project_, *comp, *l, *e, &media_, true);
    request_render();
    return true;
} catch (...) {
    return false;
}

bool Engine::roto_undo_stroke(u64 layerId, u32 effectId) noexcept try {
    std::lock_guard<std::mutex> rl(renderMutex_);
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = nullptr;
    EffectInstance* e = roto_instance(comp, layerId, effectId, l);
    const ParameterRegistry* specs = e ? effectRegistry_.params(e->type) : nullptr;
    if (!e || !specs || l->locked) return false;
    CurveData* curve = roto_curve(*e, *specs);
    ai::RotoStrokes strokes;
    if (!curve || !ai::roto_decode(*curve, strokes) || strokes.empty()) return false;
    const i64 frame = roto_source_frame(*project_, *comp, *l, editing_frame_locked());
    // Só o traço DESTE quadro: desfazer não apaga um traço invisível de outro.
    usize at = strokes.size();
    for (usize i = strokes.size(); i-- > 0;) if (strokes[i].frame == frame) { at = i; break; }
    if (at == strokes.size()) return false;
    history_.before_mutation(*comp, project_->timeline().current(), "desfazer traço");
    bump_model_revision_locked();
    strokes.erase(strokes.begin() + static_cast<std::ptrdiff_t>(at));
    ai::roto_encode(strokes, *curve);
    project_->mark_dirty();
    if (auto* fg = renderer_.foreground_service()) fg->retry_failed();   // bugs 0.3.4 (ver roto_add_stroke)
    (void)renderer_.roto_propagate(*project_, *comp, *l, *e, &media_, true);
    request_render();
    return true;
} catch (...) {
    return false;
}

bool Engine::roto_stroke_info(u64 layerId, u32 effectId, u32* out3) noexcept {
    if (!out3) return false;
    out3[0] = out3[1] = out3[2] = 0;
    std::lock_guard<std::mutex> lock(modelMutex_);
    InlineEditScope inlineScope(*this, layerId);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = nullptr;
    const EffectInstance* e = roto_instance(comp, layerId, effectId, l);
    if (!e) return false;
    ai::RotoStrokes strokes;
    if (!ai::roto_instance_strokes(*e, strokes)) return true;
    const i64 frame = roto_source_frame(*project_, *comp, *l, editing_frame_locked());
    for (const auto& s : strokes) if (s.frame == frame) ++out3[0];
    out3[1] = static_cast<u32>(strokes.size());
    out3[2] = static_cast<u32>(ai::roto_bases(strokes).size());
    return true;
}

bool Engine::roto_propagate(u64 layerId, u32 effectId, bool freeze) noexcept {
    // Ordem dos locks do render (render → modelo): o serviço é do renderer.
    std::lock_guard<std::mutex> rl(renderMutex_);
    std::lock_guard<std::mutex> lock(modelMutex_);
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = nullptr;
    const EffectInstance* e = roto_instance(comp, layerId, effectId, l);
    if (!e) return false;
    const bool ok = renderer_.roto_propagate(*project_, *comp, *l, *e, &media_, false, freeze);
    request_render();
    return ok;
}

bool Engine::roto_progress(i64* out4) noexcept {
    if (!out4) return false;
    out4[0] = out4[1] = out4[2] = out4[3] = 0;
    auto* roto = renderer_.roto_service();
    if (!roto) return false;
    const auto p = roto->progress();
    out4[0] = p.done; out4[1] = p.total; out4[2] = p.running ? 1 : 0;
    out4[3] = p.failed ? std::max<i64>(1, static_cast<i64>(p.reason)) : 0;   // bugs 0.3.4: o motivo
    return p.total > 0;
}

bool Engine::roto_status(u64 layerId, u32 effectId, i64* out8, u32* strokeCounts) noexcept {
    if (!out8) return false;
    for (u32 i = 0; i < 8; ++i) out8[i] = 0;
    if (strokeCounts) strokeCounts[0] = strokeCounts[1] = 0;
    // The preview can keep its last status when a render or export owns the engine.
    std::unique_lock<std::mutex> rl(renderMutex_, std::try_to_lock);
    if (!rl.owns_lock()) return false;
    std::lock_guard<std::mutex> lock(modelMutex_);
    InlineEditScope inlineScope(*this, layerId);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = nullptr;
    const EffectInstance* e = roto_instance(comp, layerId, effectId, l);
    if (!e) return false;
    const i64 frame = roto_source_frame(*project_, *comp, *l, editing_frame_locked());
    return renderer_.roto_status(*project_, *comp, *l, *e, frame, out8, strokeCounts);
}

void Engine::roto_cancel() noexcept {
    std::lock_guard<std::mutex> rl(renderMutex_);
    if (auto* roto = renderer_.roto_service()) roto->cancel();
    request_render();
}

bool Engine::roto_set_view(u64 layerId, u32 effectId, u32 mode) noexcept {
    std::lock_guard<std::mutex> rl(renderMutex_);
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = nullptr;
    EffectInstance* e = roto_instance(comp, layerId, effectId, l);
    if (mode > 5 || (!e && mode != 3)) return false;
    renderer_.set_cutout_view(comp, l, e, e ? project_->asset(l->source) : nullptr, mode);
    request_render();
    return true;
}

} // namespace aurea
