// =============================================================================
//  INTERFACE DO PROJETO: Composição (padrão), AUREACUT ou Edição. As três usam as
//  mesmas camadas e regras; só a apresentação muda. Um projeto salvo na Edição
//  antiga, de trilha magnética, é convertido na leitura (Serialization.cpp).
//
//  Também moram aqui a linha magnética e as transições entre cortes.
// =============================================================================
#include "aurea/Engine.hpp"
#include "aurea/timeline/CutTransition.hpp"
#include "render/CutTransitionOptical.hpp"

#include <algorithm>
#include <chrono>
#include <limits>
#include <thread>

namespace aurea {

namespace {

/// Trecho que pode ser a trilha principal: tem imagem em movimento ou parada.
bool is_main_track_kind(LayerKind kind) noexcept {
    return kind == LayerKind::Video || kind == LayerKind::Image || kind == LayerKind::Composition;
}

/// O trecho de mídia mais fundo na pilha (índice 0 da ordem = fundo).
const Layer* deepest_media(const Composition& comp, LayerId* outId) noexcept {
    for (u32 i = 0; i < comp.order().size(); ++i) {
        const LayerId id = comp.order().at(i);
        const Layer* l = comp.layer(id);
        if (l && is_main_track_kind(l->kind)) {
            if (outId) *outId = id;
            return l;
        }
    }
    return nullptr;
}

} // namespace

bool Engine::set_project_ui_mode(u32 mode) noexcept {
    if (mode != kUiModeComposition && mode != kUiModeEdit && mode != kUiModeCut) return false;
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    if (!project_) return false;
    EditorSettings& ed = project_->editor_settings();
    if (ed.uiMode != mode) {
        const bool leavingCut = ed.uiMode == kUiModeCut;
        ed.uiMode = static_cast<u8>(mode);
        // 1.2.6: a trilha principal da Edição não segue magnética na Composição, onde as
        // camadas são livres. Com a "Timeline magnética" ligada pela pessoa, fica.
        // A do AUREACUT não segue para nenhuma das outras duas; as faixas ficam.
        if (mode == kUiModeComposition || leavingCut) project_->timeline().for_each_composition([&](CompositionId id, const Composition&) {
            if (Composition* c = project_->timeline().composition(id); c && !c->edit_mode()) c->release_magnetic_lines();
        });
        if (mode == kUiModeCut) if (Composition* c = current_composition()) {
            cut_enter_locked(*c, true);
            bump_model_revision_locked();
            request_render();
        }
        publish_ui_mode_locked();
        project_->mark_dirty();
    }
    return true;
}

u32 Engine::project_ui_mode() noexcept {
    return pubUiMode_.load(std::memory_order_acquire);
}

void Engine::hold_model_lock_for_tests(const std::atomic<bool>& release, std::atomic<bool>* held) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    if (held) held->store(true, std::memory_order_release);
    while (!release.load(std::memory_order_acquire)) std::this_thread::sleep_for(std::chrono::milliseconds(1));
}

namespace {

/// O índice, na ordem SEM `self`, do trecho mais alto da linha `track` (−1 = nenhum).
i32 line_top_without(const Composition& comp, u32 track, LayerId anchor, LayerId self) noexcept {
    i32 top = -1, index = 0;
    for (u32 i = 0; i < comp.order().size(); ++i) {
        const LayerId id = comp.order().at(i);
        if (id == self) continue;
        const Layer* l = comp.layer(id);
        if (l && (track == 0 ? id == anchor : l->trackId == track)) top = index;
        ++index;
    }
    return top;
}

LayerId find_cut_adjustment(const Composition& comp, LayerId incoming) noexcept {
    if (!incoming.valid()) return {};
    for (u32 i = comp.order().size(); i > 0; --i) {
        const LayerId id = comp.order().at(i - 1);
        const Layer* layer = comp.layer(id);
        if (layer && layer->cutPreset && layer->cutIncoming == incoming) return id;
    }
    return {};
}

} // namespace

bool Engine::place_on_magnetic_line_locked(Composition& comp, LayerId id, i64 length) noexcept {
    Layer* layer = comp.layer(id);
    if (!comp.edit_mode() || !layer || !layer->magneticTrack || layer->trackId == 0 || length <= 0) return false;
    // O fim da linha SEM o trecho novo. Linha vazia: o primeiro corte começa
    // no zero (a trilha principal não tem buraco no início) com a duração dele.
    i64 tail = 0;
    comp.layers().for_each([&](LayerId other, const Layer& l) {
        if (other != id && l.trackId == layer->trackId) tail = std::max(tail, l.end.value);
    });
    layer->start = FrameIndex{tail};
    layer->end = FrameIndex{tail + length};
    if (layer->end.value > comp.duration().value) {
        comp.set_duration(layer->end);
        configure_playback_locked(&comp);
    }
    return true;
}

bool Engine::set_cut_transition(u64 outgoing, u64 incoming, u32 type, u32 frames, const char* layerName) noexcept {
    if ((type > 5 && !cut_transition::find(type)) || outgoing == incoming) return false;
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    Composition* comp = project_ ? current_composition() : nullptr;
    const LayerId aId = LayerId::unpack(outgoing), bId = LayerId::unpack(incoming);
    Layer* a = comp ? comp->layer(aId) : nullptr;
    Layer* b = comp ? comp->layer(bId) : nullptr;
    if (!a || !b || a->locked || b->locked) return false;
    const bool catalog = type >= cut_transition::kFirstPreset;
    if (catalog && !cut_transition::adjacent_visuals(*a, *b)) return false;
    LayerId adjustmentId = find_cut_adjustment(*comp, bId);
    Layer* adjustment = comp->layer(adjustmentId);
    if (adjustment && adjustment->locked) return false;
    if (catalog && !adjustment && comp->layers().count() >= kMaxLayerCount) return false;

    const auto length_limit = [catalog](const Layer& l) {
        const i64 available = l.end.value - l.start.value;
        const i64 span = catalog ? available : available / 2;
        return static_cast<u32>(std::clamp<i64>(span, 1, std::numeric_limits<u32>::max()));
    };
    const auto [outFrames, inFrames] = cut_transition::optical_cut_lengths(type, std::max(1u, frames));
    const u32 fa = std::clamp<u32>(outFrames, 1u, length_limit(*a));
    const u32 fb = std::clamp<u32>(inFrames, 1u, length_limit(*b));
    history_.before_mutation(*comp, project_->timeline().current(), "transicao no corte");
    bump_model_revision_locked();

    if (catalog) {
        const i64 cut = b->start.value;
        i32 highest = std::max(comp->z_index_of(aId), comp->z_index_of(bId));
        // A layer clipped to its neighbor is part of the image at this cut.
        // Keep its existing clipping chain together below the new adjustment.
        while (static_cast<u32>(highest + 1) < comp->order().size()) {
            const Layer* above = comp->layer(comp->order().at(static_cast<u32>(highest + 1)));
            if (!above || !above->clipToBelow) break;
            ++highest;
        }
        if (!adjustment) {
            Layer layer;
            layer.kind = LayerKind::Adjustment;
            layer.adjustment = true;
            layer.name = layerName && *layerName ? layerName : "Transicao";
            layer.trackId = comp->new_track_id();
            adjustmentId = comp->add_layer(std::move(layer));
            adjustment = comp->layer(adjustmentId);
            if (!adjustment) return false;
            (void)comp->reorder_layer(adjustmentId, static_cast<u32>(highest + 1));
        } else {
            if (layerName && *layerName && adjustment->cutPreset != type) adjustment->name = layerName;
            // Reattaching to a different cut must keep both source clips below the adjustment.
            if (comp->z_index_of(adjustmentId) <= highest)
                (void)comp->reorder_layer(adjustmentId, static_cast<u32>(highest));
        }
        adjustment->cutOutgoing = aId;
        adjustment->cutIncoming = bId;
        adjustment->cutPreset = static_cast<u16>(type);
        adjustment->cutFrames = std::max(1u, frames);
        adjustment->cutOutFrames = fa;
        adjustment->cutInFrames = fb;
        adjustment->start = FrameIndex{cut - fa};
        adjustment->end = FrameIndex{cut + fb};
    } else if (adjustment) {
        const bool hasEdits = !adjustment->effects.empty() || !adjustment->masks.empty() ||
            adjustment->tracks.size() != 0 || adjustment->maskOnComposition ||
            adjustment->blendMode != BlendMode::Normal || adjustment->transform.opacity != 1.0f ||
            adjustment->adjustmentScope != 0 || adjustment->preserveTransparency;
        if (!hasEdits) {
            (void)comp->remove_layer(adjustmentId);
        } else {
            adjustment->cutPreset = 0;
            adjustment->cutOutgoing = {};
            adjustment->cutIncoming = {};
            adjustment->cutFrames = adjustment->cutOutFrames = adjustment->cutInFrames = 0;
        }
    }
    // Clear the original per-clip transition edges when the adjustment takes ownership.
    a = comp->layer(aId);
    b = comp->layer(bId);
    const u16 clipType = catalog ? 0 : static_cast<u16>(type);
    a->transitionOut = clipType;
    a->transitionOutFrames = clipType ? fa : 0;
    b->transitionIn = clipType;
    b->transitionInFrames = clipType ? fb : 0;
    comp->touch();
    project_->mark_dirty();
    request_render();
    return true;
}

u64 Engine::cut_transition_layer(u64 incoming) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    const Composition* comp = project_ ? current_composition() : nullptr;
    const LayerId id = comp ? find_cut_adjustment(*comp, LayerId::unpack(incoming)) : LayerId{};
    return id.valid() ? id.pack() : 0u;
}

bool Engine::cut_transition_layer_info(u64 layer, u64& outgoing, u64& incoming, u32& preset, u32& frames) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    const Composition* comp = project_ ? current_composition() : nullptr;
    const Layer* transition = comp ? comp->layer(LayerId::unpack(layer)) : nullptr;
    if (!transition || !transition->cutPreset) return false;
    outgoing = transition->cutOutgoing.valid() ? transition->cutOutgoing.pack() : 0u;
    incoming = transition->cutIncoming.valid() ? transition->cutIncoming.pack() : 0u;
    preset = transition->cutPreset;
    frames = transition->cutFrames;
    return true;
}

u32 Engine::cut_transition(u64 incoming) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    const Composition* comp = project_ ? current_composition() : nullptr;
    if (!comp) return 0;
    const LayerId incomingId = LayerId::unpack(incoming);
    const Layer* clip = comp->layer(incomingId);
    if (!clip) return 0;
    const Layer* adjustment = comp->layer(find_cut_adjustment(*comp, incomingId));
    const Layer* outgoing = adjustment ? comp->layer(adjustment->cutOutgoing) : nullptr;
    if (outgoing && cut_transition::adjacent_visuals(*outgoing, *clip)) return adjustment->cutPreset;
    return clip->transitionIn;
}

bool Engine::move_clip_to_overlay(u64 layerId, i64 atFrame) noexcept {
    constexpr i64 limit = i64{1} << 31;
    if (atFrame >= limit) return false;
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    if (!comp) return false;
    const LayerId id = LayerId::unpack(layerId);
    Layer* layer = comp->layer(id);
    if (!layer || layer->locked) return false;
    LayerId anchorId{};
    const Layer* anchor = deepest_media(*comp, &anchorId);
    // Fica logo ACIMA do trecho mais alto da trilha principal — também quando
    // ele mesmo é o primeiro corte dela (a referência vira a linha dele, sem ele).
    // Linha sem outro corte (ou projeto antigo, linha 0): fica onde está.
    const bool self = !anchor || anchorId == id;
    const u32 refTrack = self ? layer->trackId : anchor->trackId;
    u32 insertAt = static_cast<u32>(std::max(comp->order().index_of(id), 0));
    if (refTrack != 0) {
        const i32 top = line_top_without(*comp, refTrack, self ? id : anchorId, id);
        if (top >= 0) insertAt = static_cast<u32>(top + 1);
    }

    history_.before_mutation(*comp, project_->timeline().current(), "para camada");
    bump_model_revision_locked();
    layer = comp->layer(id);
    if (!layer) return false;
    const u32 oldTrack = layer->trackId;
    const bool wasMagnetic = layer->magneticTrack;
    const i64 start = layer->start.value, end = layer->end.value;
    layer->trackId = comp->new_track_id();
    layer->magneticTrack = false;
    if (atFrame >= 0) {
        layer->start = FrameIndex{atFrame};
        layer->end = FrameIndex{atFrame + (end - start)};
    }
    (void)comp->order().move_to(id, insertAt);
    comp->rebuild_draw_order();
    // A trilha de onde ele saiu fica encostada (como no ripple).
    if (wasMagnetic && oldTrack != 0) comp->close_gaps_in_track(FrameIndex{start}, FrameIndex{end}, oldTrack);
    i64 duration = comp->duration().value;
    comp->layers().for_each([&](LayerId, const Layer& item) { duration = std::max(duration, item.end.value); });
    if (duration != comp->duration().value) { comp->set_duration(FrameIndex{duration}); configure_playback_locked(comp); }
    comp->touch();
    project_->mark_dirty();
    request_render();
    return true;
}

bool Engine::move_clip_to_main_track(u64 layerId) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    if (!comp) return false;
    const LayerId id = LayerId::unpack(layerId);
    Layer* layer = comp->layer(id);
    if (!layer || layer->locked || !is_main_track_kind(layer->kind)) return false;
    LayerId anchorId{};
    const Layer* anchor = deepest_media(*comp, &anchorId);
    if (!anchor || anchorId == id) return false;   // ele já é a trilha principal
    if (anchor->trackId != 0 && anchor->trackId == layer->trackId) return false;   // já mora nela
    const i32 top = line_top_without(*comp, anchor->trackId, anchorId, id);
    if (top < 0) return false;

    history_.before_mutation(*comp, project_->timeline().current(), "para trilha principal");
    bump_model_revision_locked();
    // Projeto antigo (linha 0): a trilha principal ganha um número antes de receber o corte.
    Layer* main = comp->layer(anchorId);
    if (!main) return false;
    if (main->trackId == 0) main->trackId = comp->new_track_id();
    main->magneticTrack = true;
    const u32 track = main->trackId;
    i64 tail = 0;
    comp->layers().for_each([&](LayerId other, const Layer& l) {
        if (other != id && l.trackId == track) tail = std::max(tail, l.end.value);
    });
    layer = comp->layer(id);
    if (!layer) return false;
    const i64 length = layer->end.value - layer->start.value;
    const u32 oldTrack = layer->trackId;
    layer->trackId = track;
    layer->magneticTrack = true;
    layer->start = FrameIndex{tail};
    layer->end = FrameIndex{tail + length};
    (void)comp->order().move_to(id, static_cast<u32>(top));
    comp->rebuild_draw_order();
    (void)oldTrack;
    i64 duration = comp->duration().value;
    comp->layers().for_each([&](LayerId, const Layer& item) { duration = std::max(duration, item.end.value); });
    if (duration != comp->duration().value) { comp->set_duration(FrameIndex{duration}); configure_playback_locked(comp); }
    comp->touch();
    project_->mark_dirty();
    request_render();
    return true;
}

bool Engine::arrange_tracks() noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    Composition* comp = project_ ? current_composition() : nullptr;
    if (!comp) return false;
    bool arranged = false, refused = false;
    comp->layers().for_each([&](LayerId, const Layer& l) {
        arranged = arranged || l.trackId >= kArrangedTrack;
        refused = refused || l.clipToBelow || l.magneticTrack;
    });
    if (arranged || refused || comp->layers().count() == 0) return false;
    bump_model_revision_locked();
    comp->arrange_rows(kArrangedTrack);
    project_->mark_dirty();
    request_render();
    return true;
}

u64 Engine::drop_clips(const u64* ids, u32 count, i64 delta, u64 anchorId, bool insert, bool copy) noexcept {
    if (!ids || count == 0 || std::abs(delta) >= (i64{1} << 31)) return 0;
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, ids[0], true);
    Composition* comp = project_ ? current_composition() : nullptr;
    if (!comp) return 0;
    std::vector<LayerId> moving;
    i64 from = std::numeric_limits<i64>::max(), to = 0;
    for (u32 i = 0; i < count; ++i) {
        const LayerId id = LayerId::unpack(ids[i]);
        const Layer* l = comp->layer(id);
        if (!l || l->locked) continue;
        moving.push_back(id);
        from = std::min(from, l->start.value);
        to = std::max(to, l->end.value);
    }
    if (moving.empty()) return 0;
    delta = std::max(delta, -from);
    const auto is_moving = [&](LayerId id) { return std::find(moving.begin(), moving.end(), id) != moving.end(); };
    const bool fresh = moving.size() == 1 && anchorId >= kTrackBelow;
    const LayerId anchor = anchorId && !fresh && moving.size() == 1 ? LayerId::unpack(anchorId) : LayerId{};
    const Layer* row = anchor.valid() ? comp->layer(anchor) : nullptr;
    if (anchor.valid() && (!row || row->trackId == 0)) return 0;
    const u32 join = row ? row->trackId : 0u;
    // Faixa de destino com um clipe travado no caminho: nada muda.
    for (const LayerId id : moving) {
        const Layer& l = *comp->layer(id);
        const u32 track = fresh ? 0u : join ? join : l.trackId;
        bool blocked = false;
        if (track) comp->layers().for_each([&](LayerId other, const Layer& o) {
            if (o.locked && o.trackId == track && (copy || !is_moving(other)) &&
                o.start.value < l.end.value + delta && o.end.value > l.start.value + delta) blocked = true;
        });
        if (blocked) return 0;
    }

    history_.before_mutation(*comp, project_->timeline().current(), copy ? "duplicar" : insert ? "inserir" : "mover");
    bump_model_revision_locked();
    const auto refer = [](CommandType type, LayerId id) { Command c; c.type = type; c.layer_ref.layer = id; return c; };
    const auto above = [&](LayerId id) -> LayerId {
        const i32 at = comp->order().index_of(id);
        return at >= 0 && static_cast<u32>(at) + 1 < comp->order().size() ? comp->order().at(static_cast<u32>(at) + 1) : LayerId{};
    };
    if (copy) {
        for (LayerId& id : moving) {
            const u32 track = comp->layer(id)->trackId;
            const FrameIndex start = comp->layer(id)->start, end = comp->layer(id)->end, offset = comp->layer(id)->offset;
            if (!apply_command_internal(refer(CommandType::LayerDuplicate, id), nullptr, false).ok()) return 0;
            comp = current_composition();
            const LayerId made = above(id);   // a cópia entra logo acima do original
            Layer* l = comp->layer(made);
            if (!l) return 0;
            if (track) l->trackId = track;
            l->start = start; l->end = end; l->offset = offset;   // duplicar leva a cópia ao cabeçote
            id = made;
        }
    }
    /// Divide e devolve o pedaço da direita, na mesma faixa.
    const auto split = [&](LayerId id, i64 at) -> LayerId {
        Command c;
        c.type = CommandType::LayerSplit;
        c.layer_split.layer = id;
        c.layer_split.at = FrameIndex{at};
        if (!apply_command_internal(c, nullptr, false).ok()) return LayerId{};
        const LayerId second = above(id);
        Layer* a = comp->layer(id);
        if (Layer* b = comp->layer(second); a && b) { b->trackId = a->trackId; b->name = a->name; }
        return second;
    };
    const auto others = [&](auto&& wanted) {
        std::vector<LayerId> out;
        comp->layers().for_each([&](LayerId id, const Layer& l) { if (!is_moving(id) && !l.locked && wanted(l)) out.push_back(id); });
        return out;
    };
    if (fresh) {
        const LayerId id = moving.front();
        ClipChainEdit clipChains(comp);
        clipChains.moved(id);
        const u32 track = comp->new_track_id();
        comp->layer(id)->trackId = track;
        (void)comp->order().move_to(id, anchorId == kTrackAbove ? comp->order().size() - 1 : 0u);
    } else if (join) {
        const LayerId id = moving.front();
        if (comp->layer(id)->trackId != join) {
            ClipChainEdit clipChains(comp);
            clipChains.moved(id);
            const i32 top = line_top_without(*comp, join, anchor, id);
            comp->layer(id)->trackId = join;
            if (top >= 0) (void)comp->order().move_to(id, static_cast<u32>(top));
        }
    }
    if (insert) {
        const i64 at = from + delta, length = to - from;
        for (const LayerId id : others([&](const Layer& l) { return l.start.value < at && l.end.value > at; })) (void)split(id, at);
        for (const LayerId id : others([&](const Layer& l) { return l.start.value >= at; })) {
            Layer* l = comp->layer(id);
            l->start = FrameIndex{l->start.value + length};
            l->end = FrameIndex{l->end.value + length};
        }
    }
    for (const LayerId id : moving) {
        Layer* l = comp->layer(id);
        const u32 track = l->trackId;
        const i64 start = l->start.value + delta, end = l->end.value + delta;
        // O pedaço coberto sai; o que sobra dos dois lados fica onde estava.
        if (track) for (LayerId other : others([&](const Layer& o) { return o.trackId == track && o.start.value < end && o.end.value > start; })) {
            if (comp->layer(other)->start.value < start) other = split(other, start);
            if (const Layer* o = comp->layer(other); o && o->end.value > end) (void)split(other, end);
            if (!comp->layer(other)) continue;
            media_.close_layer(other);
            (void)apply_command_internal(refer(CommandType::LayerDelete, other), nullptr, false);
            selection_.erase(std::remove(selection_.begin(), selection_.end(), other.pack()), selection_.end());
        }
        l = comp->layer(id);
        if (!l) continue;
        l->start = FrameIndex{start};
        l->end = FrameIndex{end};
    }
    comp->rebuild_draw_order();
    i64 duration = comp->duration().value;
    comp->layers().for_each([&](LayerId, const Layer& item) { duration = std::max(duration, item.end.value); });
    if (duration != comp->duration().value) { comp->set_duration(FrameIndex{duration}); configure_playback_locked(comp); }
    comp->touch();
    project_->mark_dirty();
    request_render();
    return moving.front().pack();
}

} // namespace aurea
