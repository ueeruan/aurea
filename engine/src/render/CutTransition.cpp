#include "aurea/timeline/CutTransition.hpp"
#include "aurea/timeline/Composition.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace aurea::cut_transition {
namespace {

constexpr Preset kPresets[] = {
#include "CutTransitionCatalog.inc"
};

constexpr bool valid_catalog() noexcept {
    for (usize i = 0; i < std::size(kPresets); ++i) {
        const auto& entry = kPresets[i];
        if (entry.id != kFirstPreset + i || entry.zoom <= 0 || entry.curve <= 0 || entry.divisions < 1)
            return false;
    }
    return true;
}
static_assert(valid_catalog());

bool visual(const Layer& clip) noexcept {
    return !clip.adjustment && (clip.kind == LayerKind::Video || clip.kind == LayerKind::Image
                               || clip.kind == LayerKind::Composition);
}

bool can_see(const Layer& clip, bool onlySolo, bool includeGuides) noexcept {
    return clip.visible && !clip.trackHidden && (!onlySolo || clip.solo) && (includeGuides || !clip.guide);
}

struct BoundAdjustment {
    const Layer* outgoing = nullptr;
    const Layer* incoming = nullptr;
    f64 outFrames = 0.0;
    f64 inFrames = 0.0;
};

f64 length_between(FrameIndex start, FrameIndex end) noexcept {
    return std::max(0.0, static_cast<f64>(end.value) - static_cast<f64>(start.value));
}

BoundAdjustment bound_adjustment(const Composition& comp, const Layer& owner, u32 orderIndex,
                                 bool onlySolo, bool includeGuides) noexcept {
    if (!owner.adjustment || !find(owner.cutPreset) || !can_see(owner, onlySolo, includeGuides)) return {};
    const Layer* outgoing = comp.layer(owner.cutOutgoing);
    const Layer* incoming = comp.layer(owner.cutIncoming);
    if (!outgoing || !incoming || !adjacent_visuals(*outgoing, *incoming) ||
        !can_see(*outgoing, onlySolo, includeGuides) || !can_see(*incoming, onlySolo, includeGuides)) return {};
    if (outgoing->zOrder >= orderIndex || incoming->zOrder >= orderIndex) return {};
    const FrameIndex cut = incoming->start;
    return {outgoing, incoming,
        std::min({static_cast<f64>(owner.cutOutFrames), length_between(outgoing->start, cut), length_between(owner.start, cut)}),
        std::min({static_cast<f64>(owner.cutInFrames), length_between(cut, incoming->end), length_between(cut, owner.end)})};
}

bool legacy_paired(const Composition& comp, const Layer& clip, bool incoming, u16 type,
                   bool onlySolo, bool includeGuides) noexcept {
    for (u32 i = comp.order().size(); i > 0; --i) {
        const Layer* other = comp.layer(comp.order().at(i - 1));
        if (!other || other == &clip || !can_see(*other, onlySolo, includeGuides)) continue;
        if (incoming ? other->transitionOut == type && other->transitionOutFrames && adjacent_visuals(*other, clip)
                     : other->transitionIn == type && other->transitionInFrames && adjacent_visuals(clip, *other))
            return true;
    }
    return false;
}

f64 other_side_frames(const Composition& comp, const Layer& clip, bool incoming,
                      bool onlySolo, bool includeGuides) noexcept {
    const auto legacyId = incoming ? clip.transitionIn : clip.transitionOut;
    const u32 legacyFrames = incoming ? clip.transitionInFrames : clip.transitionOutFrames;
    const f64 clipLength = length_between(clip.start, clip.end);
    f64 frames = find(legacyId) && legacyFrames && legacy_paired(comp, clip, incoming, legacyId, onlySolo, includeGuides)
        ? std::min(clipLength, static_cast<f64>(legacyFrames)) : 0.0;
    for (u32 i = 0; i < comp.order().size(); ++i) {
        const Layer* owner = comp.layer(comp.order().at(i));
        if (!owner || !owner->cutPreset || comp.layer(incoming ? owner->cutIncoming : owner->cutOutgoing) != &clip)
            continue;
        const auto bound = bound_adjustment(comp, *owner, i, onlySolo, includeGuides);
        frames = std::max(frames, incoming ? bound.inFrames : bound.outFrames);
    }
    return frames;
}

f64 nonoverlapping_frames(f64 side, f64 opposite, f64 clipLength) noexcept {
    // At the meeting point both effects reach zero, avoiding a jump between
    // unlike presets. Length−1 is the distance between the frame centers.
    const f64 space = clipLength - 1.0;
    return space > 0.0 && opposite > 0.0 && side + opposite > space ? side * space / (side + opposite) : side;
}

Sample sample_at(const Preset* preset, bool incoming, f64 time, FrameIndex cut, f64 frames) noexcept {
    // As with layer ownership, the cut lies halfway between the last
    // outgoing and first incoming frame centers.
    const f64 fromBoundary = time - static_cast<f64>(cut.value) + 0.5;
    if (incoming ? fromBoundary < 0.0 : fromBoundary >= 0.0) return {};
    const f64 distance = std::max(0.0, std::abs(fromBoundary) - 0.5);
    if (distance >= frames) return {};
    return {preset, static_cast<f32>(incoming ? distance : -distance), static_cast<f32>(frames), incoming};
}

} // namespace

const Preset* find(u32 id) noexcept {
    if (id < kFirstPreset || id - kFirstPreset >= std::size(kPresets)) return nullptr;
    return &kPresets[id - kFirstPreset];
}

bool adjacent_visuals(const Layer& outgoing, const Layer& incoming) noexcept {
    return visual(outgoing) && visual(incoming) && outgoing.end == incoming.start
        && outgoing.start.value < outgoing.end.value && incoming.start.value < incoming.end.value;
}

Sample sample_for_clip(const Composition& comp, const Layer& clip, f64 time,
                       bool onlySolo, bool includeGuides) noexcept {
    if (!visual(clip) || !can_see(clip, onlySolo, includeGuides)) return {};
    const f64 length = length_between(clip.start, clip.end);
    const auto sample = [&](bool incoming, u16 type, u32 frames) -> Sample {
        const Preset* preset = find(type);
        const FrameIndex cut = incoming ? clip.start : clip.end;
        const f64 side = std::min(length, static_cast<f64>(frames));
        if (!preset || !sample_at(preset, incoming, time, cut, side).preset ||
            !legacy_paired(comp, clip, incoming, type, onlySolo, includeGuides)) return {};
        const f64 opposite = other_side_frames(comp, clip, !incoming, onlySolo, includeGuides);
        return sample_at(preset, incoming, time, cut, nonoverlapping_frames(side, opposite, length));
    };
    const Sample first = sample(true, clip.transitionIn, clip.transitionInFrames);
    const Sample last = sample(false, clip.transitionOut, clip.transitionOutFrames);
    return last.preset && (!first.preset ||
        std::abs(last.framesFromCut) / last.sideFrames < std::abs(first.framesFromCut) / first.sideFrames) ? last : first;
}

Sample sample_for_adjustment(const Composition& comp, const Layer& layer, u32 orderIndex,
                             f64 time, bool onlySolo, bool includeGuides) noexcept {
    const auto bound = bound_adjustment(comp, layer, orderIndex, onlySolo, includeGuides);
    if (!bound.incoming) return {};
    const FrameIndex cut = bound.incoming->start;
    const bool incoming = time >= static_cast<f64>(cut.value) - 0.5;
    const Layer& clip = incoming ? *bound.incoming : *bound.outgoing;
    const f64 side = incoming ? bound.inFrames : bound.outFrames;
    const Preset* preset = find(layer.cutPreset);
    if (!sample_at(preset, incoming, time, cut, side).preset) return {};
    const f64 opposite = other_side_frames(comp, clip, !incoming, onlySolo, includeGuides);
    return sample_at(preset, incoming, time, cut, nonoverlapping_frames(side, opposite, length_between(clip.start, clip.end)));
}

} // namespace aurea::cut_transition
