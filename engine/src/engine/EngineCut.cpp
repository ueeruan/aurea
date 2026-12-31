// =============================================================================
//  AUREACUT: a interface de corte rápido (kUiModeCut), entre a Composição e a
//  Edição. As camadas são as mesmas das outras duas; o que muda são as regras:
//
//  - uma TRILHA PRINCIPAL que se fecha sozinha (as camadas dela são magnéticas);
//  - o que está por cima acompanha o corte de baixo (`set_cut_follow`);
//  - texto, figurinha, efeito, camada e som dividem faixas da mesma família;
//  - a composição termina onde o conteúdo termina.
//
//  As duas interfaces (Android e iOS) só chamam estas regras.
// =============================================================================
#include "aurea/Engine.hpp"
#include "aurea/timeline/CutTransition.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <vector>

namespace aurea {

namespace {

constexpr i64 kFrameLimit = i64{1} << 31;

/// "Vincular": preferência de quem edita, e não do projeto.
std::atomic<bool> gCutFollow{true};

bool is_media(const Layer& l) noexcept {
    return !l.adjustment && (l.kind == LayerKind::Video || l.kind == LayerKind::Image || l.kind == LayerKind::Composition);
}

/// Família da faixa: só quem é da mesma família divide uma faixa. A ordem também é
/// a do empilhamento (imagem < efeito < figurinha e texto); o som fica à parte.
enum class LaneClass : u8 { Media, Effect, Sticker, Text, Audio };

LaneClass lane_class(const Layer& l) noexcept {
    if (l.kind == LayerKind::Audio) return LaneClass::Audio;
    if (l.adjustment || l.kind == LayerKind::Adjustment) return LaneClass::Effect;
    if (l.kind == LayerKind::Text) return LaneClass::Text;
    return is_media(l) ? LaneClass::Media : LaneClass::Sticker;
}

/// Texto e figurinha se misturam na pilha: vale a ordem em que entraram.
u32 stack_rank(const Layer& l) noexcept {
    switch (lane_class(l)) {
        case LaneClass::Audio: return 0;
        case LaneClass::Media: return l.magneticTrack ? 1 : 2;
        case LaneClass::Effect: return 3;
        default: return 4;
    }
}

u32 main_track(const Composition& comp) noexcept {
    for (u32 i = 0; i < comp.order().size(); ++i)
        if (const Layer* l = comp.layer(comp.order().at(i)); l && l->magneticTrack && l->trackId) return l->trackId;
    return 0;
}

/// Põe a camada logo acima de tudo o que tem de ficar embaixo dela.
void stack_by_rank(Composition& comp, LayerId id) noexcept {
    const Layer* self = comp.layer(id);
    if (!self) return;
    const u32 rank = stack_rank(*self);
    u32 index = 0, at = 0;
    for (u32 i = 0; i < comp.order().size(); ++i) {
        const LayerId other = comp.order().at(i);
        if (other == id) continue;
        ++index;
        if (const Layer* l = comp.layer(other); l && !l->cutPreset && stack_rank(*l) <= rank) at = index;
    }
    (void)comp.order().move_to(id, at);
    comp.rebuild_draw_order();
}

bool fits(const Composition& comp, LayerId id, u32 track, i64 start, i64 end) noexcept {
    bool free = true;
    comp.layers().for_each([&](LayerId other, const Layer& l) {
        if (other != id && l.trackId == track && l.start.value < end && l.end.value > start) free = false;
    });
    return free;
}

/// A primeira faixa da família em que a camada cabe, a partir da que ela já tem. Quem
/// acabou de nascer (`fresh`) procura lugar nas faixas que existem antes de ficar na dela.
void pack_lane(Composition& comp, LayerId id, u32 wanted = 0, bool fresh = false) noexcept {
    Layer* self = comp.layer(id);
    if (!self || self->magneticTrack) return;
    const LaneClass family = lane_class(*self);
    const auto usable = [&](u32 track) {
        if (track == 0 || !fits(comp, id, track, self->start.value, self->end.value)) return false;
        bool same = true;
        comp.layers().for_each([&](LayerId other, const Layer& l) {
            if (other != id && l.trackId == track && (l.magneticTrack || l.cutPreset || lane_class(l) != family)) same = false;
        });
        return same;
    };
    if (usable(wanted)) { self->trackId = wanted; return; }
    const bool own = usable(self->trackId);
    if (own && !fresh) return;
    std::vector<u32> tracks;
    comp.layers().for_each([&](LayerId other, const Layer& l) {
        if (other != id && l.trackId && !l.magneticTrack && !l.cutPreset && lane_class(l) == family) tracks.push_back(l.trackId);
    });
    std::sort(tracks.begin(), tracks.end());
    for (const u32 track : tracks) if (usable(track)) { self->trackId = track; return; }
    if (!own) self->trackId = comp.new_track_id();
}

/// A emenda da trilha principal mais perto de `frame`; negativo = o fim dela.
i64 nearest_seam(const Composition& comp, u32 track, i64 frame) noexcept {
    std::vector<i64> seams{0};
    i64 tail = 0;
    comp.layers().for_each([&](LayerId, const Layer& l) {
        if (l.trackId != track || !l.magneticTrack) return;
        seams.push_back(l.start.value);
        seams.push_back(l.end.value);
        tail = std::max(tail, l.end.value);
    });
    if (frame < 0) return tail;
    i64 best = 0;
    for (const i64 seam : seams) if (std::llabs(seam - frame) < std::llabs(best - frame)) best = seam;
    return best;
}

bool main_locked_after(const Composition& comp, u32 track, i64 frame) noexcept {
    bool locked = false;
    comp.layers().for_each([&](LayerId, const Layer& l) {
        if (l.trackId == track && l.magneticTrack && l.locked && l.start.value >= frame) locked = true;
    });
    return locked;
}

/// O fundo desfocado de um clipe: o mesmo arquivo, no mesmo trecho, fora da trilha principal.
bool is_backdrop(const Layer& l, const Layer& main) noexcept {
    return is_media(l) && l.muted && l.kind == main.kind && l.source == main.source && l.start == main.start && l.end == main.end
        && l.offset == main.offset;
}

/// O clipe foi dividido: o que vem logo depois é a continuação dele.
bool continued_after(const Composition& comp, LayerId id, const Layer& clip) noexcept {
    bool found = false;
    comp.layers().for_each([&](LayerId other, const Layer& l) {
        if (other != id && l.magneticTrack && l.trackId == clip.trackId && l.source == clip.source && l.start == clip.end
            && l.offset.value > clip.offset.value) found = true;
    });
    return found;
}

Command layer_command(CommandType type, LayerId id) noexcept {
    Command c;
    c.type = type;
    c.layer_ref.layer = id;
    return c;
}

} // namespace

void Engine::set_cut_follow(bool on) noexcept { gCutFollow.store(on, std::memory_order_relaxed); }
bool Engine::cut_follow() const noexcept { return gCutFollow.load(std::memory_order_relaxed); }

// -----------------------------------------------------------------------------
//  O que acompanha o corte
// -----------------------------------------------------------------------------

Engine::CutFollowScope::CutFollowScope(Engine& engine, Composition* comp, bool stretch) noexcept
    : engine_(engine), stretch_(stretch) {
    if (!comp || !engine.project_ || engine.project_->editor_settings().uiMode != kUiModeCut) return;
    comp_ = comp;
    if (!engine.cut_follow()) return;
    comp->layers().for_each([&](LayerId id, const Layer& l) {
        if (l.magneticTrack) anchors_.push_back({id, l.start.value, l.end.value, l.offset.value});
    });
    comp->layers().for_each([&](LayerId id, const Layer& l) {
        // Som não acompanha: a música de fundo começa no primeiro corte e iria junto com ele.
        if (l.magneticTrack || l.cutPreset || l.locked || l.kind == LayerKind::Audio) return;
        for (u32 i = 0; i < anchors_.size(); ++i)
            if (l.start.value >= anchors_[i].start && l.start.value < anchors_[i].end) {
                const Layer* main = comp->layer(anchors_[i].id);
                followers_.push_back({id, i, main && is_backdrop(l, *main)});
                return;
            }
    });
}

Engine::CutFollowScope::~CutFollowScope() {
    if (!comp_) return;
    std::vector<LayerId> moved;
    for (const Follower& f : followers_) {
        const Anchor& was = anchors_[f.anchor];
        const Layer* now = comp_->layer(was.id);
        Layer* l = comp_->layer(f.id);
        if (!l || l->magneticTrack) continue;
        if (f.backdrop && !now) { (void)comp_->remove_layer(f.id); continue; }   // o fundo sai com o clipe
        if (!now || !now->magneticTrack) continue;
        if (f.backdrop && !continued_after(*comp_, was.id, *now)) {
            // O fundo é o mesmo trecho do clipe: apara, anda e muda de velocidade igual.
            l->start = now->start;
            l->end = now->end;
            l->offset = now->offset;
            l->speed = now->speed;
            moved.push_back(f.id);
            continue;
        }
        i64 start = l->start.value;
        if (stretch_ && now->start.value == was.start && now->end.value - now->start.value != was.end - was.start) {
            const f64 scale = static_cast<f64>(now->end.value - now->start.value) / static_cast<f64>(std::max<i64>(1, was.end - was.start));
            start = now->start.value + std::llround(static_cast<f64>(start - was.start) * scale);
        } else {
            // O conteúdo do corte anda com o início MENOS o ponto de entrada.
            start += (now->start.value - now->offset.value) - (was.start - was.offset);
            if (start != l->start.value) start = std::max(start, now->start.value);
        }
        const i64 delta = std::max<i64>(0, start) - l->start.value;
        if (delta == 0) continue;
        l->start.value += delta;
        l->end.value += delta;
        moved.push_back(f.id);
    }
    // Quem encostou em outro da mesma faixa ganha lugar em outra.
    for (const LayerId id : moved) pack_lane(*comp_, id);
    engine_.cut_tidy_locked(*comp_, true);
}

void Engine::cut_tidy_locked(Composition& comp, bool dropBroken) noexcept {
    std::vector<LayerId> broken;
    i64 content = 0;
    comp.layers().for_each([&](LayerId id, const Layer& l) {
        if (l.cutPreset) {
            const Layer* out = comp.layer(l.cutOutgoing);
            const Layer* in = comp.layer(l.cutIncoming);
            if (!out || !in || !cut_transition::adjacent_visuals(*out, *in)) { broken.push_back(id); return; }
            Layer* own = comp.layer(id);
            own->start = FrameIndex{in->start.value - std::min<i64>(l.cutOutFrames, out->end.value - out->start.value)};
            own->end = FrameIndex{in->start.value + std::min<i64>(l.cutInFrames, in->end.value - in->start.value)};
            return;
        }
        switch (l.kind) {
            case LayerKind::Null: case LayerKind::Camera: case LayerKind::Light:
            case LayerKind::Adjustment: case LayerKind::Unknown: return;
            default: content = std::max(content, l.end.value);
        }
    });
    // A transição de um corte que deixou de existir sai junto (volta com o desfazer).
    if (dropBroken) for (const LayerId id : broken) (void)comp.remove_layer(id);
    if (content > 0 && content != comp.duration().value) {
        comp.set_duration(FrameIndex{content});
        configure_playback_locked(&comp);
    }
    comp.rebuild_draw_order();
    comp.touch();
}

// -----------------------------------------------------------------------------
//  Entrar no modo
// -----------------------------------------------------------------------------

void Engine::cut_enter_locked(Composition& comp, bool promote) noexcept {
    if (comp.layers().count() == 0) return;
    bool arranged = false, chained = false;
    comp.layers().for_each([&](LayerId, const Layer& l) {
        arranged = arranged || l.trackId >= kArrangedTrack;
        chained = chained || l.clipToBelow;
    });
    if (main_track(comp) == 0 && (promote || !arranged)) {
        if (!arranged && !chained) comp.arrange_rows(kArrangedTrack);
        // A trilha principal é a imagem do fundo; nenhum trecho muda de tempo.
        for (u32 i = 0; i < comp.order().size(); ++i) {
            Layer* l = comp.layer(comp.order().at(i));
            if (!l || !is_media(*l)) continue;
            if (l->trackId == 0) l->trackId = comp.new_track_id();
            const u32 track = l->trackId;
            comp.layers().for_each([&](LayerId, Layer& other) {
                if (other.trackId == track && is_media(other)) other.magneticTrack = true;
            });
            break;
        }
    }
    cut_tidy_locked(comp, false);
}

bool Engine::cut_prepare() noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    Composition* comp = project_ ? current_composition() : nullptr;
    if (!comp || project_->editor_settings().uiMode != kUiModeCut) return false;
    const u32 before = main_track(*comp);
    const i64 duration = comp->duration().value;
    cut_enter_locked(*comp, false);
    if (before == main_track(*comp) && duration == comp->duration().value) return false;
    bump_model_revision_locked();
    request_render();
    return true;
}

// -----------------------------------------------------------------------------
//  Montagem
// -----------------------------------------------------------------------------

bool Engine::cut_insert_main(const u64* ids, u32 count, i64 frame) noexcept {
    if (!ids || count == 0 || frame >= kFrameLimit) return false;
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    Composition* comp = project_ ? current_composition() : nullptr;
    if (!comp) return false;
    std::vector<LayerId> moving;
    i64 length = 0;
    for (u32 i = 0; i < count; ++i) {
        const LayerId id = LayerId::unpack(ids[i]);
        const Layer* l = comp->layer(id);
        if (!l || l->locked || !is_media(*l) || l->magneticTrack || std::find(moving.begin(), moving.end(), id) != moving.end()) continue;
        moving.push_back(id);
        length += l->end.value - l->start.value;
    }
    if (moving.empty()) return false;
    u32 track = main_track(*comp);
    const i64 at = track ? nearest_seam(*comp, track, frame) : 0;
    if (track && main_locked_after(*comp, track, at)) return false;

    history_.before_mutation(*comp, project_->timeline().current(), "inserir na trilha principal");
    bump_model_revision_locked();
    {
        CutFollowScope follow(*this, comp);
        ClipChainEdit clipChains(comp);
        if (track == 0) track = comp->new_track_id();
        comp->shift_track(FrameIndex{at}, length, track);
        i64 cursor = at;
        for (const LayerId id : moving) {
            Layer* l = comp->layer(id);
            const i64 span = l->end.value - l->start.value;
            l->trackId = track;
            l->magneticTrack = true;
            l->start = FrameIndex{cursor};
            l->end = FrameIndex{cursor + span};
            cursor += span;
            clipChains.moved(id);
            stack_by_rank(*comp, id);
        }
    }
    project_->mark_dirty();
    request_render();
    return true;
}

bool Engine::cut_to_overlay(u64 layerId, i64 atFrame) noexcept {
    if (atFrame >= kFrameLimit) return false;
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    Composition* comp = project_ ? current_composition() : nullptr;
    const LayerId id = LayerId::unpack(layerId);
    Layer* l = comp ? comp->layer(id) : nullptr;
    if (!l || l->locked || !l->magneticTrack) return false;
    const u32 track = l->trackId;
    const i64 start = l->start.value, length = l->end.value - start;
    if (main_locked_after(*comp, track, start + length)) return false;

    history_.before_mutation(*comp, project_->timeline().current(), "para camada");
    bump_model_revision_locked();
    {
        CutFollowScope follow(*this, comp);
        ClipChainEdit clipChains(comp);
        clipChains.moved(id);
        l = comp->layer(id);
        l->magneticTrack = false;
        l->trackId = 0;
        comp->shift_track(FrameIndex{start + length}, -length, track);
        if (atFrame >= 0) {
            l->start = FrameIndex{atFrame};
            l->end = FrameIndex{atFrame + length};
        }
        pack_lane(*comp, id);
        stack_by_rank(*comp, id);
    }
    project_->mark_dirty();
    request_render();
    return true;
}

bool Engine::cut_place(u64 layerId, i64 start, i64 length, u64 laneOf, bool restack) noexcept {
    if (start >= kFrameLimit || length >= kFrameLimit) return false;
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    Composition* comp = project_ ? current_composition() : nullptr;
    const LayerId id = LayerId::unpack(layerId);
    const Layer* l = comp ? comp->layer(id) : nullptr;
    if (!l || l->locked || l->magneticTrack || l->cutPreset) return false;
    const Layer* lane = laneOf && laneOf < kTrackBelow ? comp->layer(LayerId::unpack(laneOf)) : nullptr;
    const u32 wanted = lane && !lane->magneticTrack ? lane->trackId : 0u;

    history_.before_mutation(*comp, project_->timeline().current(), "mover na linha do tempo");
    bump_model_revision_locked();
    {
        CutFollowScope tidy(*this, comp);
        ClipChainEdit clipChains(comp);
        Layer* own = comp->layer(id);
        const i64 span = length > 0 ? length : own->end.value - own->start.value;
        if (start >= 0) own->start = FrameIndex{start};
        own->end = FrameIndex{own->start.value + span};
        if (restack && length == 0 && own->kind == LayerKind::Audio) {
            // Uma música de 4 minutos não pode esticar um vídeo de 15 segundos: ela entra
            // até o fim da trilha principal, e quem quiser mais puxa a alça.
            i64 mainEnd = 0;
            for (u32 i = 0; i < comp->order().size(); ++i)
                if (const Layer* o = comp->layer(comp->order().at(i)); o && o->magneticTrack) mainEnd = std::max(mainEnd, o->end.value);
            if (mainEnd > own->start.value) own->end = FrameIndex{std::min(own->end.value, mainEnd)};
        }
        if (laneOf >= kTrackBelow) own->trackId = comp->new_track_id();
        else pack_lane(*comp, id, wanted, restack);
        if (restack) { clipChains.moved(id); stack_by_rank(*comp, id); }
    }
    project_->mark_dirty();
    request_render();
    return true;
}

u64 Engine::cut_duplicate(u64 layerId) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    Composition* comp = project_ ? current_composition() : nullptr;
    const LayerId id = LayerId::unpack(layerId);
    const Layer* l = comp ? comp->layer(id) : nullptr;
    if (!l || l->locked || l->cutPreset || comp->layers().count() >= kMaxLayerCount) return 0;
    const bool main = l->magneticTrack;
    const u32 track = l->trackId;
    const i64 start = l->start.value, end = l->end.value;
    const FrameIndex offset = l->offset;
    const std::string name = l->name;
    if (main && main_locked_after(*comp, track, end)) return 0;

    history_.before_mutation(*comp, project_->timeline().current(), "duplicar");
    bump_model_revision_locked();
    LayerId made{};
    {
        CutFollowScope follow(*this, comp);
        if (main) comp->shift_track(FrameIndex{end}, end - start, track);
        if (!apply_command_internal(layer_command(CommandType::LayerDuplicate, id), nullptr, false).ok()) return 0;
        const i32 at = comp->order().index_of(id);   // a cópia entra logo acima do original
        if (at < 0 || static_cast<u32>(at) + 1 >= comp->order().size()) return 0;
        made = comp->order().at(static_cast<u32>(at) + 1);
        Layer* copy = comp->layer(made);
        if (!copy) return 0;
        copy->name = name;
        copy->start = FrameIndex{end};
        copy->end = FrameIndex{end + (end - start)};
        copy->offset = offset;
        copy->magneticTrack = main;
        copy->trackId = main ? track : 0u;
        if (!main) pack_lane(*comp, made, track);
    }
    project_->mark_dirty();
    request_render();
    return made.pack();
}

u64 Engine::cut_backdrop(u64 layerId) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    Composition* comp = project_ ? current_composition() : nullptr;
    const LayerId id = LayerId::unpack(layerId);
    const Layer* l = comp ? comp->layer(id) : nullptr;
    if (!l || !l->magneticTrack || !is_media(*l) || comp->layers().count() >= kMaxLayerCount) return 0;

    history_.before_mutation(*comp, project_->timeline().current(), "fundo desfocado");
    bump_model_revision_locked();
    LayerId made{};
    {
        CutFollowScope tidy(*this, comp);
        // Um fundo por clipe: pedir de novo troca o que existe.
        std::vector<LayerId> old;
        comp->layers().for_each([&](LayerId other, const Layer& o) {
            if (other != id && !o.magneticTrack && !o.locked && is_backdrop(o, *l)) old.push_back(other);
        });
        for (const LayerId other : old) (void)comp->remove_layer(other);
        if (!apply_command_internal(layer_command(CommandType::LayerDuplicate, id), nullptr, false).ok()) return 0;
        const i32 at = comp->order().index_of(id);
        if (at < 0 || static_cast<u32>(at) + 1 >= comp->order().size()) return 0;
        made = comp->order().at(static_cast<u32>(at) + 1);
        const Layer* main = comp->layer(id);
        Layer* copy = comp->layer(made);
        if (!copy || !main) return 0;
        copy->start = main->start;
        copy->end = main->end;
        copy->offset = main->offset;
        copy->muted = true;
        copy->magneticTrack = false;
        copy->trackId = 0;
        copy->clipToBelow = false;
        // O fundo cobre o quadro inteiro: a máscara do clipe não vale para ele.
        copy->masks.clear();
        copy->tracks.remove_if([](const Track& t) { return t.property == TrackProperty::MaskParam; });
        // Quem divide a faixa dos fundos são os outros fundos; o resto fica por cima de tudo.
        pack_lane(*comp, made, 0, true);
        (void)comp->order().move_to(made, 0);
        comp->rebuild_draw_order();
    }
    project_->mark_dirty();
    request_render();
    return made.pack();
}

} // namespace aurea
