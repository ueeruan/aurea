// =============================================================================
//  Aurea / engine / EngineMotionSculpt.cpp
//
//  1.1.1: MOTION SCULPT. The finger drawn over the stage while the interval
//  plays becomes POSITION keyframes with curved-path handles. The math lives in
//  animation/MotionSculpt.cpp; this file reads the layer (where the path
//  starts, what it must meet at the end on a partial re-record) and writes the
//  keys. Android and iOS only collect the samples and call this. The applied
//  recordings stay on the layer (Layer::sculptTakes) so the panel can reopen
//  them and adjust again.
// =============================================================================
#include "aurea/Engine.hpp"
#include "aurea/animation/MotionSculpt.hpp"
#include "aurea/timeline/Composition.hpp"
#include "aurea/timeline/Layer.hpp"
#include "aurea/timeline/SpatialPath.hpp"

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

namespace aurea {

namespace {

/// Position in the parent space at the local frame `t` (tracks + curved path).
Vec2 layer_position(const Layer& l, f64 t) noexcept {
    const Track* tx = l.tracks.find(TrackProperty::PositionX);
    const Track* ty = l.tracks.find(TrackProperty::PositionY);
    Vec3 p{tx ? tx->value_or_f(t, l.transform.position.x) : l.transform.position.x,
           ty ? ty->value_or_f(t, l.transform.position.y) : l.transform.position.y, l.transform.position.z};
    if (Vec3 sp; spatial_position(l.tracks, l.positionTangents, l.transform.position, t, sp)) p = sp;
    return Vec2{p.x, p.y};
}

std::vector<sculpt::Sample> to_samples(const f64* samples, usize count) {
    std::vector<sculpt::Sample> s;
    s.reserve(count);
    for (usize i = 0; i < count; ++i) s.push_back(sculpt::Sample{samples[i * 3], samples[i * 3 + 1], samples[i * 3 + 2]});
    return s;
}

/// The take built over the layer as it is now, from the local frame `localFirst`.
bool build_take(const Composition& comp, const Layer& layer, const std::vector<sculpt::Sample>& s, const f64* o,
                i64 localFirst, sculpt::Result& r) {
    const i64 frames = static_cast<i64>(std::llround(o[1]));
    if (frames < 1 || frames > 36000) return false;
    const i64 localLast = localFirst + frames;
    sculpt::Options opt;
    opt.fps = comp.fps();
    opt.frames = frames;
    opt.smoothing = static_cast<f32>(o[2]);
    opt.intensity = static_cast<f32>(o[3]);
    opt.speed = o[4] >= 1.5 ? sculpt::Speed::Eased : o[4] >= 0.5 ? sculpt::Speed::Constant : sculpt::Speed::Recorded;
    opt.detail = static_cast<f32>(o[5]);
    opt.scale = static_cast<f32>(std::max(comp.width(), comp.height())) / 1920.0f;
    opt.base = layer_position(layer, static_cast<f64>(localFirst));
    // Re-recording inside an existing animation: meet whatever comes after.
    const Track* tx = layer.tracks.find(TrackProperty::PositionX);
    bool keysAfter = false;
    if (tx) for (const Keyframe& k : tx->keys) if (k.time.value > localLast) keysAfter = true;
    opt.blendEnd = o[8] >= 0.5 && keysAfter;
    opt.endTarget = layer_position(layer, static_cast<f64>(localLast));
    r = sculpt::build(s, opt);
    return !r.keys.empty() && r.path.size() >= 2;
}

/// The keys replace the position keys of [a, a + path); the ones around stay.
void write_keys(Layer& layer, const sculpt::Result& r, i64 a) {
    const i64 b = a + static_cast<i64>(r.path.size()) - 1;
    SpatialTangent keepIn{}, keepOut{};
    bool hasIn = false, hasOut = false;
    for (const SpatialTangent& t : layer.positionTangents) {
        if (t.time == a) { keepIn = t; hasIn = true; }
        if (t.time == b) { keepOut = t; hasOut = true; }
    }
    for (int axis = 0; axis < 2; ++axis) {
        Track& t = layer.tracks.get_or_create(axis == 0 ? TrackProperty::PositionX : TrackProperty::PositionY);
        t.keys.erase(std::remove_if(t.keys.begin(), t.keys.end(), [&](const Keyframe& k) {
            return k.time.value >= a && k.time.value <= b;
        }), t.keys.end());
        t.lastIndex = 0;
        for (const sculpt::Key& key : r.keys)
            (void)t.set(FrameIndex{a + key.frame}, axis == 0 ? key.pos.x : key.pos.y, Interpolation::Linear);
    }
    auto& tangents = layer.positionTangents;
    tangents.erase(std::remove_if(tangents.begin(), tangents.end(), [&](const SpatialTangent& t) {
        return t.time >= a && t.time <= b;
    }), tangents.end());
    for (usize i = 0; i < r.keys.size(); ++i) {
        const sculpt::Key& key = r.keys[i];
        SpatialTangent t{a + key.frame, Vec3{key.in.x, key.in.y, 0.0f}, Vec3{key.out.x, key.out.y, 0.0f}};
        // The handles on the far side of the ends belong to the animation around.
        if (i == 0) t.in = hasIn ? keepIn.in : Vec3{};
        if (i + 1 == r.keys.size()) t.out = hasOut ? keepOut.out : Vec3{};
        if (!spatial_tangent_zero(t)) tangents.push_back(t);
    }
    std::sort(tangents.begin(), tangents.end(), [](const SpatialTangent& x, const SpatialTangent& y) { return x.time < y.time; });
}

/// FOLLOW THE PATH: the layer turns with the path it really draws (the fitted
/// keys), softly — keys of ROTATION, editable like any other. Before 1.1.1 this
/// switched on Auto-Orient, which turns by the exact tangent every frame and
/// snaps on every kink and pause.
void erase_turn(Layer& layer, i64 a, i64 b) {
    Track* t = layer.tracks.find(TrackProperty::RotationZ);
    if (!t) return;
    t->keys.erase(std::remove_if(t->keys.begin(), t->keys.end(), [&](const Keyframe& k) {
        return k.time.value >= a && k.time.value <= b;
    }), t->keys.end());
    t->lastIndex = 0;
}

void write_turn(Layer& layer, const sculpt::Result& r, i64 a, f32 smoothing, f32 scale, f64 fps, bool part) {
    const i64 n = static_cast<i64>(r.path.size()) - 1;
    if (n < 1) return;
    const i64 b = a + n;
    std::vector<Vec2> shown(static_cast<usize>(n) + 1);
    for (i64 f = 0; f <= n; ++f) shown[static_cast<usize>(f)] = sculpt::evaluate(r.keys, static_cast<f64>(f));
    const std::vector<f32> turn = sculpt::follow_turn(shown, fps, smoothing, scale);
    const Track* rt = layer.tracks.find(TrackProperty::RotationZ);
    const f32 base = layer.transform.rotation.z;
    const f32 start = rt ? rt->value_or_f(static_cast<f64>(a), base) : base;
    const f32 end = rt ? rt->value_or_f(static_cast<f64>(b), base) : base;
    bool after = false;
    if (rt) for (const Keyframe& k : rt->keys) if (k.time.value > b) after = true;
    std::vector<f32> v(static_cast<usize>(n) + 1);
    const i64 joinFrom = static_cast<i64>(std::llround(0.7 * static_cast<f64>(n)));
    for (i64 f = 0; f <= n; ++f) {
        f32 x = start + turn[static_cast<usize>(f)];
        // A part inside an animation meets the rotation that comes after.
        if (part && after && f > joinFrom) {
            const f32 t = static_cast<f32>(f - joinFrom) / static_cast<f32>(std::max<i64>(1, n - joinFrom));
            const f32 e = t * t * (3.0f - 2.0f * t);
            x += (end - x) * e;
        }
        v[static_cast<usize>(f)] = x;
    }
    erase_turn(layer, a, b);
    Track& t = layer.tracks.get_or_create(TrackProperty::RotationZ);
    for (const i64 f : sculpt::fit_curve(v, 0.4f)) (void)t.set(FrameIndex{a + f}, v[static_cast<usize>(f)], Interpolation::Linear);
    // Auto-bézier: the turn eases through the keys instead of bending at each one.
    for (Keyframe& k : t.keys) if (k.time.value >= a && k.time.value <= b) k.flags |= kKeyAutoBezier;
    t.resolve_auto_handles();
}

bool has_position_keys(const Layer& l) noexcept {
    const Track* tx = l.tracks.find(TrackProperty::PositionX);
    return tx && !tx->keys.empty();
}

} // namespace

u32 Engine::motion_sculpt(u64 layerId, const f64* samples, u32 count, const f64* o, u32 optionCount, f32* out,
                          u32 capacity) noexcept {
    if (!samples || count < 2 || count > (1u << 20) || !o || optionCount < kMotionSculptOptions) return 0;
    for (u32 i = 0; i < kMotionSculptOptions; ++i) if (!std::isfinite(o[i])) return 0;
    for (u32 i = 0; i < count * 3; ++i) if (!std::isfinite(samples[i])) return 0;
    const std::vector<sculpt::Sample> s = to_samples(samples, count);
    const i64 first = static_cast<i64>(std::llround(o[0]));
    const bool follow = o[6] >= 0.5, apply = o[7] >= 0.5, part = o[8] >= 0.5, keepParts = o[10] >= 0.5;

    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, apply);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* layer = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    if (!layer || (apply && layer->locked)) return 0;
    const i64 localFirst = layer->local_time(FrameIndex{first}).value;
    sculpt::Result r;
    if (!build_take(*comp, *layer, s, o, localFirst, r)) return 0;
    const i64 n = static_cast<i64>(r.path.size()) - 1;

    // [path samples, keys, path × (x, y), keys × (frame, x, y)] in the parent space.
    u32 written = 0;
    if (out && capacity >= 2) {
        const u32 k = static_cast<u32>(r.keys.size());
        const u32 room = capacity - 2 >= k * 3 ? (capacity - 2 - k * 3) / 2 : 0;
        const u32 m = std::min<u32>(room, static_cast<u32>(r.path.size()));
        out[0] = static_cast<f32>(m);
        out[1] = static_cast<f32>(capacity - 2 >= k * 3 + m * 2 ? k : 0);
        u32 w = 2;
        for (u32 i = 0; i < m; ++i) {
            const usize at = m > 1 ? static_cast<usize>(std::llround(static_cast<f64>(i) * static_cast<f64>(n) / (m - 1))) : 0;
            out[w++] = r.path[at].x;
            out[w++] = r.path[at].y;
        }
        if (out[1] > 0.0f)
            for (const sculpt::Key& key : r.keys) {
                out[w++] = static_cast<f32>(key.frame);
                out[w++] = key.pos.x;
                out[w++] = key.pos.y;
            }
        written = w;
    }
    if (!apply) return written;

    history_.before_mutation(*comp, project_->timeline().current(), "motion sculpt");
    write_keys(*layer, r, localFirst);
    const f32 scale = static_cast<f32>(std::max(comp->width(), comp->height())) / 1920.0f;
    const auto old = layer->sculptTakes;
    if (follow) write_turn(*layer, r, localFirst, static_cast<f32>(o[2]), scale, comp->fps(), part);
    // Following switched off on the saved recording: its turn goes with it.
    else if (!part && old && !old->empty() && old->front().options[6] >= 0.5) erase_turn(*layer, localFirst, localFirst + n);

    // The recording stays on the layer: reopening the panel adjusts it again.
    MotionSculptTake take;
    take.samples.assign(samples, samples + static_cast<usize>(count) * 3);
    for (u32 i = 0; i < MotionSculptTake::kOptions; ++i) take.options[i] = o[i];
    take.options[0] = static_cast<f64>(localFirst);
    auto takes = std::make_shared<std::vector<MotionSculptTake>>();
    if (part) {
        if (old && !old->empty()) {
            *takes = *old;
            takes->push_back(std::move(take));
        }
    } else {
        takes->push_back(std::move(take));
        // A whole take re-applied from the saved recording: the parts recorded
        // over it come back on top, each with its own settings.
        if (keepParts && old)
            for (usize i = 1; i < old->size(); ++i) {
                const MotionSculptTake& p = (*old)[i];
                sculpt::Result pr;
                const i64 at = static_cast<i64>(std::llround(p.options[0]));
                if (p.samples.size() < 6 ||
                    !build_take(*comp, *layer, to_samples(p.samples.data(), p.samples.size() / 3), p.options.data(), at, pr))
                    continue;
                write_keys(*layer, pr, at);
                if (p.options[6] >= 0.5) write_turn(*layer, pr, at, static_cast<f32>(p.options[2]), scale, comp->fps(), true);
                takes->push_back(p);
            }
    }
    if (takes->empty()) layer->sculptTakes.reset();
    else layer->sculptTakes = std::move(takes);
    // The turn is baked in keys now: Auto-Orient on top would turn it twice.
    if (layer->autoOrient == 1) layer->autoOrient = 0;
    bump_model_revision_locked();
    project_->mark_dirty();
    request_render();
    return written > 0 ? written : static_cast<u32>(r.keys.size());
}

u32 Engine::motion_sculpt_take(u64 layerId, f64* options, u32 optionCount, f64* samples, u32 capacity,
                               u32* parts) noexcept {
    if (parts) *parts = 0;
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    const Composition* comp = project_ ? current_composition() : nullptr;
    const Layer* layer = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    // Keys deleted by hand since: there is nothing left to adjust.
    if (!layer || !layer->sculptTakes || layer->sculptTakes->empty() || !has_position_keys(*layer)) return 0;
    const MotionSculptTake& t = layer->sculptTakes->front();
    if (options) {
        for (u32 i = 0; i < std::min(optionCount, MotionSculptTake::kOptions); ++i) options[i] = t.options[i];
        if (optionCount > 0)
            options[0] = static_cast<f64>(layer->timeline_time(FrameIndex{static_cast<i64>(std::llround(t.options[0]))}).value);
    }
    if (samples) std::copy_n(t.samples.begin(), std::min<usize>(capacity, t.samples.size()), samples);
    if (parts) *parts = static_cast<u32>(layer->sculptTakes->size() - 1);
    return static_cast<u32>(t.samples.size());
}

} // namespace aurea
