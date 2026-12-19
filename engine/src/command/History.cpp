// =============================================================================
//  Aurea / command / History.cpp
// =============================================================================
#include "aurea/command/History.hpp"

#include "aurea/timeline/Timeline.hpp"
#include "aurea/tracking/CameraTrackData.hpp"
#include "aurea/tracking/MotionTrackData.hpp"

#include <algorithm>

namespace aurea {

namespace {

u64 vector_bytes(const VectorData& v) noexcept {
    u64 n = 0;
    for (const VectorGroup& g : v.groups) {
        n += sizeof(VectorGroup) + g.name.size();
        for (const VectorPath& p : g.paths) {
            n += sizeof(VectorPath) + p.path.v.size() * sizeof(BezierVertex);
            for (const PathKey& k : p.keys) n += sizeof(PathKey) + k.path.v.size() * sizeof(BezierVertex);
        }
    }
    return n;
}

u64 layer_bytes(const Layer& l) noexcept {
    u64 n = sizeof(Layer) + l.name.size();
    n += l.timeRemap.keys.size() * sizeof(Keyframe);
    for (const Track& t : l.timeRemapLegacyTracks) n += sizeof(Track) + t.keys.size() * sizeof(Keyframe);
    for (u32 i = 0; i < l.tracks.size(); ++i) n += sizeof(Track) + l.tracks.at(i).keys.size() * sizeof(Keyframe);
    for (const EffectInstance& e : l.effects) {
        n += sizeof(EffectInstance) + e.params.size() * sizeof(ParamSlot);
        n += e.curves.size() * sizeof(CurveData) + e.gradients.size() * sizeof(GradientData);
        for (const CurveData& c : e.curves) {
            for (const auto& ch : c.channel) n += ch.size() * sizeof(CurveData::Point);
        }
        for (const GradientData& g : e.gradients) n += g.stops.size() * sizeof(GradientStop);
    }
    for (const Mask& m : l.masks) {
        n += sizeof(Mask) + m.name.size() + m.points.size() * sizeof(MaskPoint);
        for (const MaskPathKey& k : m.pathKeys) n += sizeof(MaskPathKey) + k.points.size() * sizeof(MaskPoint);
    }
    n += l.text.content.size() + l.text.fontFamily.size() + l.text.fontPath.size();
    for (const auto& segment : l.captions) {
        n += sizeof(text::CaptionSegment) + segment.text.size();
        if (segment.look) n += segment.look->fontFamily.size() + segment.look->fontPath.size();
        for (const auto& word : segment.words) n += sizeof(text::CaptionToken) + word.text.size();
    }
    n += l.text.spans.size() * sizeof(TextSpan) + l.text.animators.size() * sizeof(TextAnimator);
    for (const TextAnimator& a : l.text.animators) n += a.name.size();
    for (const LayerAnimator& a : l.layerAnimators) n += sizeof(LayerAnimator) + a.name.size();
    n += l.rig.joints.size() * sizeof(RigJoint);
    n += l.model.materials.size() * sizeof(MaterialOverride);
    n += l.adjustmentTargets.size() * sizeof(LayerId);
    n += l.nested.overrides.size() * sizeof(PrecompControlValue);
    for (const auto& value : l.nested.overrides) n += value.text.size();
    n += l.shape.path.size() * sizeof(Vec2) + vector_bytes(l.shape.vector);
    // Conservative accounting: shared snapshots do not allocate this again,
    // but an old snapshot may be the last owner after reanalysis.
    if (l.cameraTrack) n += l.cameraTrack->memory_bytes();
    if (l.motionTrack) n += l.motionTrack->memory_bytes();
    return n;
}

} // namespace

u64 History::estimate_bytes(const Composition& comp) noexcept {
    u64 n = sizeof(Composition) + comp.markers().size() * sizeof(Marker);
    comp.layers().for_each([&n](LayerId, const Layer& l) { n += layer_bytes(l); });
    return n;
}

void History::set_budget_bytes(u64 bytes) noexcept {
    budgetBytes_ = bytes;
    enforce_budget();
}

void History::clear() noexcept {
    entries_.clear();
    cursor_ = 0;
    bytes_ = 0;
    groupDepth_ = 0;
    groupCaptured_ = false;
    groupLabel_.clear();
}

void History::erase_range(usize first, usize last) noexcept {
    for (usize i = first; i < last; ++i) bytes_ -= entries_[i].beforeBytes + entries_[i].afterBytes;
    entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(first),
                   entries_.begin() + static_cast<std::ptrdiff_t>(last));
}

void History::enforce_budget() noexcept {
    // Mais antigas primeiro; a ação mais recente fica sempre (desfazer a
    // última coisa que o usuário fez é o mínimo). Só sai o que já está
    // aplicado ([0, cursor)): tirar uma refazível da frente desalinharia o redo.
    usize drop = 0;
    u64 bytes = bytes_;
    while (drop < cursor_ && entries_.size() - drop > 1
           && (entries_.size() - drop > kMaxEntries || bytes > budgetBytes_)) {
        bytes -= entries_[drop].beforeBytes + entries_[drop].afterBytes;
        ++drop;
    }
    if (drop == 0) return;
    erase_range(0, drop);
    cursor_ = cursor_ > drop ? cursor_ - drop : 0;
}

void History::begin_group(const char* label) noexcept {
    if (groupDepth_++ == 0) {
        groupCaptured_ = false;
        groupLabel_ = label ? label : "";
    }
}

void History::end_group() noexcept {
    if (groupDepth_ == 0) return;
    if (--groupDepth_ == 0) groupCaptured_ = false;
}

std::unique_ptr<Composition> History::full_before(const Composition& current, const Entry& e) {
    auto snapshot = current.clone();
    for (const auto& [id, saved] : e.layersBefore) {
        Layer* l = snapshot->layer(id);
        if (!l || !saved) return nullptr;
        *l = *saved;
    }
    snapshot->rebuild_draw_order();
    return snapshot;
}

bool History::upgrade_to_full(Entry& e, const Composition& current) {
    if (!e.scoped()) return true;
    auto snapshot = full_before(current, e);
    if (!snapshot) return false;
    const u64 bytes = estimate_bytes(*snapshot);
    bytes_ -= std::min(bytes_, e.beforeBytes);
    e.before = std::move(snapshot);
    e.beforeBytes = bytes;
    bytes_ += bytes;
    e.layersBefore.clear();
    return true;
}

void History::before_layer_mutation(const Composition& comp, CompositionId id, LayerId layer, const char* label) {
    const Layer* current = comp.layer(layer);
    if (!current) { before_mutation(comp, id, label); return; }
    if (groupDepth_ > 0 && groupCaptured_) {
        // Grupo já aberto: a ação é a última entrada. De camadas, guarda esta
        // camada se ainda não está lá (o estado do começo do grupo).
        if (entries_.empty() || cursor_ != entries_.size()) return;
        Entry& open = entries_.back();
        if (!open.scoped() || open.comp != id) return;
        for (const auto& [saved, _] : open.layersBefore) if (saved == layer) return;
        auto copy = std::make_unique<Layer>(*current);
        const u64 added = layer_bytes(*current);
        open.layersBefore.emplace_back(layer, std::move(copy));
        open.beforeBytes += added;
        bytes_ += added;
        return;
    }
    Entry e;
    e.label = groupDepth_ > 0 && !groupLabel_.empty() ? groupLabel_ : std::string(label ? label : "");
    e.comp = id;
    e.layersBefore.emplace_back(layer, std::make_unique<Layer>(*current));
    e.beforeBytes = layer_bytes(*current);
    if (cursor_ == entries_.size()) entries_.reserve(entries_.size() + 1);
    erase_range(cursor_, entries_.size());
    const u64 addedBytes = e.beforeBytes;
    entries_.push_back(std::move(e));
    bytes_ += addedBytes;
    cursor_ = entries_.size();
    if (groupDepth_ > 0) groupCaptured_ = true;
    enforce_budget();
}

void History::before_mutation(const Composition& comp, CompositionId id, const char* label) {
    if (groupDepth_ > 0 && groupCaptured_) {
        // Grupo aberto por uma ação de camadas e agora vem uma mudança qualquer:
        // a ação passa a ser o snapshot inteiro do começo do grupo.
        if (!entries_.empty() && cursor_ == entries_.size() && entries_.back().scoped() && entries_.back().comp == id)
            (void)upgrade_to_full(entries_.back(), comp);
        return;
    }
    // Allocate the complete snapshot and entry capacity before discarding redo
    // or marking a group captured. Allocation failure leaves history untouched.
    Entry e;
    e.label = groupDepth_ > 0 && !groupLabel_.empty() ? groupLabel_ : std::string(label ? label : "");
    e.comp = id;
    e.before = comp.clone();
    e.beforeBytes = estimate_bytes(comp);
    if (cursor_ == entries_.size()) entries_.reserve(entries_.size() + 1);
    erase_range(cursor_, entries_.size());
    const u64 addedBytes = e.beforeBytes;
    entries_.push_back(std::move(e));
    bytes_ += addedBytes;
    if (groupDepth_ > 0) groupCaptured_ = true;
    cursor_ = entries_.size();
    enforce_budget();
}

bool History::park_in_current(Timeline& timeline, CompositionId id) {
    if (cursor_ == 0 || cursor_ != entries_.size()) return false;
    Entry& e = entries_[cursor_ - 1];
    auto holder = std::make_unique<Composition>();
    if (!timeline.park_composition(id, *holder)) return false;
    const u64 added = estimate_bytes(*holder);
    e.beforeBytes += added;
    bytes_ += added;
    e.parked.emplace_back(id, std::move(holder));
    return true;
}

bool History::undo(Timeline& timeline) {
    if (cursor_ == 0) return false;
    Entry& e = entries_[cursor_ - 1];
    if (e.scoped()) {
        Composition* comp = timeline.composition(e.comp);
        if (!comp) return false;
        for (const auto& [id, saved] : e.layersBefore) if (!comp->layer(id) || !saved) return false;
        bytes_ -= std::min(bytes_, e.afterBytes);
        e.layersAfter.clear();
        e.afterBytes = 0;
        for (const auto& [id, saved] : e.layersBefore) {
            Layer* l = comp->layer(id);
            e.afterBytes += layer_bytes(*l);
            e.layersAfter.emplace_back(id, std::make_unique<Layer>(*l));
            *l = *saved;
        }
        bytes_ += e.afterBytes;
        comp->rebuild_draw_order();
        comp->touch();
        --cursor_;
        groupDepth_ = 0;
        groupCaptured_ = false;
        return true;
    }
    Composition* current = timeline.composition(e.comp);
    if (!current || !e.before) return false;
    bytes_ -= e.afterBytes;
    e.after = current->clone();
    e.afterBytes = estimate_bytes(*current);
    bytes_ += e.afterBytes;
    current->restore_from(*e.before);
    // Devolve na ordem inversa as composições que a ação tirou da timeline.
    for (auto it = e.parked.rbegin(); it != e.parked.rend(); ++it)
        if (it->second) (void)timeline.unpark_composition(it->first, std::move(*it->second));
    --cursor_;
    groupDepth_ = 0;
    groupCaptured_ = false;
    return true;
}

bool History::merge_since(usize mark) noexcept {
    if (groupDepth_ > 0 || cursor_ != entries_.size() || mark + 1 >= cursor_) return false;
    for (usize i = mark; i < cursor_; ++i)
        if (entries_[i].comp != entries_[mark].comp || !entries_[i].parked.empty()) return false;
    Entry& first = entries_[mark];
    if (first.scoped()) {
        // A 1ª ação guardou só camadas. Junta a camada mais antiga de cada uma;
        // se no meio houver um snapshot inteiro, o estado de `mark` é ele com as
        // camadas das ações anteriores a ele devolvidas (exato).
        usize full = cursor_;
        for (usize i = mark + 1; i < cursor_; ++i) if (!entries_[i].scoped()) { full = i; break; }
        std::vector<std::pair<LayerId, std::unique_ptr<Layer>>> layers;
        u64 layerBytes = 0;
        for (usize i = mark; i < full; ++i) {
            for (auto& [id, saved] : entries_[i].layersBefore) {
                const bool seen = std::any_of(layers.begin(), layers.end(), [&](const auto& p) { return p.first == id; });
                if (seen || !saved) continue;
                layerBytes += layer_bytes(*saved);
                layers.emplace_back(id, std::move(saved));
            }
        }
        if (full < cursor_) {
            Entry& f = entries_[full];
            for (const auto& [id, saved] : layers) if (!f.before->layer(id)) return false;
            for (auto& [id, saved] : layers) *f.before->layer(id) = *saved;
            f.before->rebuild_draw_order();
            const u64 bytes = estimate_bytes(*f.before);
            bytes_ -= std::min(bytes_, f.beforeBytes);
            f.beforeBytes = bytes;
            bytes_ += bytes;
            f.label = first.label;
            erase_range(mark, full);
            cursor_ -= full - mark;
            erase_range(mark + 1, cursor_);
            cursor_ = mark + 1;
            return true;
        }
        bytes_ -= std::min(bytes_, first.beforeBytes);
        first.layersBefore = std::move(layers);
        first.beforeBytes = layerBytes;
        bytes_ += layerBytes;
    }
    erase_range(mark + 1, cursor_);
    cursor_ = mark + 1;
    return true;
}

bool History::redo(Timeline& timeline) {
    if (cursor_ >= entries_.size()) return false;
    Entry& e = entries_[cursor_];
    if (e.scoped()) {
        Composition* comp = timeline.composition(e.comp);
        if (!comp || e.layersAfter.empty()) return false;
        for (const auto& [id, saved] : e.layersAfter) if (!comp->layer(id) || !saved) return false;
        for (const auto& [id, saved] : e.layersAfter) *comp->layer(id) = *saved;
        comp->rebuild_draw_order();
        comp->touch();
        ++cursor_;
        groupDepth_ = 0;
        groupCaptured_ = false;
        return true;
    }
    Composition* current = timeline.composition(e.comp);
    if (!current || !e.after) return false;
    current->restore_from(*e.after);
    for (auto& [id, holder] : e.parked)
        if (holder) (void)timeline.park_composition(id, *holder);
    ++cursor_;
    groupDepth_ = 0;
    groupCaptured_ = false;
    return true;
}

} // namespace aurea
