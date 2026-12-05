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
#include "aurea/timeline/LayerWorld.hpp"
#include "aurea/timeline/SpatialPath.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <memory>
#include <vector>

namespace aurea {

namespace {

constexpr std::array kPositionTracks{TrackProperty::PositionX, TrackProperty::PositionY, TrackProperty::PositionZ};

f32 sample(const Layer& l, TrackProperty property, f64 at, f32 fallback) noexcept {
    const Track* track = l.tracks.find(property);
    return track ? track->value_or_f(at, fallback) : fallback;
}

Vec3 layer_position_3d(const Layer& l, f64 t) noexcept {
    const Vec3 base = l.transform.position;
    Vec3 p{sample(l, kPositionTracks[0], t, base.x), sample(l, kPositionTracks[1], t, base.y),
           sample(l, kPositionTracks[2], t, base.z)};
    (void)spatial_position(l.tracks, l.positionTangents, l.transform.position, t, p);
    return p;
}

Vec2 layer_position(const Layer& l, f64 t) noexcept {
    const Vec3 p = layer_position_3d(l, t);
    return Vec2{p.x, p.y};
}

std::vector<sculpt::Sample> to_samples(const f64* samples, usize count) {
    std::vector<sculpt::Sample> s;
    s.reserve(count);
    for (usize i = 0; i < count; ++i) s.push_back(sculpt::Sample{samples[i * 3], samples[i * 3 + 1], samples[i * 3 + 2]});
    return s;
}

struct CameraPath {
    std::vector<Vec3> positions;
    Vec3 pivot{};
    bool aimAtPivot = false;
    bool meetEnd = false;
};

struct CameraOrbit {
    Vec3 start{};
    Vec3 pivot{};
    Mat4 toWorld;
    Mat4 fromWorld;
    bool aimAtPivot = false;

    Vec2 angles(Vec3 point) const noexcept {
        const Vec3 offset = point - pivot;
        return {std::atan2(offset.x, offset.z), std::atan2(offset.y, std::hypot(offset.x, offset.z))};
    }

    Vec3 point(Vec2 delta) const noexcept {
        const Vec2 base = angles(start);
        const f32 elevation = std::clamp(base.y + delta.y, std::min(base.y, -1.52f), std::max(base.y, 1.52f));
        const f32 azimuth = base.x + delta.x;
        const f32 radius = (start - pivot).length();
        const f32 ring = radius * std::cos(elevation);
        return pivot + Vec3{ring * std::sin(azimuth), radius * std::sin(elevation), ring * std::cos(azimuth)};
    }
};

Vec3 matrix_axis(const Mat4& m, u32 i) noexcept { return {m.col[i].x, m.col[i].y, m.col[i].z}; }

Mat4 camera_position_space(const Composition& comp, const Layer& camera, f64 global, Vec3 position) noexcept {
    const Layer* parent = camera.parent.valid() ? comp.layer(camera.parent) : nullptr;
    const Mat4 parentWorld = parent ? world::world_3d_frac(comp, *parent, global) : Mat4::identity();
    Mat4 result = camera.hasParentBasis ? parentWorld * camera.parentBasis : parentWorld;
    // Keep the first marker and offsets on the rendered camera, including its anchor.
    const Mat4 actual = world::world_3d_frac(comp, camera, global);
    const Vec3 adjustment = matrix_axis(actual, 3) - result.transform_point(position);
    result.col[3] = result.col[3] + Vec4{adjustment, 0.0f};
    return result;
}

bool camera_orbit(const Composition& comp, const Layer& camera, i64 localFirst, bool scene, CameraOrbit& orbit) {
    const f64 at = static_cast<f64>(localFirst);
    const FrameIndex global = camera.timeline_time(FrameIndex{localFirst});
    orbit.start = layer_position_3d(camera, at);
    const Mat4 own = world::layer_matrix_3d_frac(camera, at, comp.fps());
    if (scene) {
        orbit.toWorld = camera_position_space(comp, camera, static_cast<f64>(global.value), orbit.start);
    } else {
        const Layer* parent = camera.parent.valid() ? comp.layer(camera.parent) : nullptr;
        const Mat4 parentWorld = parent ? world::world_3d_frac(comp, *parent, static_cast<f64>(global.value)) : Mat4::identity();
        const Mat4 basis = world::parenting_basis(camera, parentWorld, at, nullptr);
        orbit.toWorld = camera.hasParentBasis ? basis * camera.parentBasis : basis;
    }
    const bool invertible = world::invert(orbit.toWorld, orbit.fromWorld);
    if (scene && !invertible) return false;
    Vec3 forward = matrix_axis(own, 2).normalized();
    if (forward.length_sq() < kEpsilon) forward = Vec3{0, 0, 1};
    const f32 distance = std::max(camera.camera.focusDistance, static_cast<f32>(comp.height()) * 0.25f);
    const Vec3 defaultPivot = orbit.start + forward * std::max(1.0f, distance);
    orbit.pivot = defaultPivot;
    const Layer* target = camera.camera.lookTarget.valid() ? comp.layer(camera.camera.lookTarget) : nullptr;
    const bool locked = target && world::valid_camera_target(comp, *target, global);
    if (locked && invertible) {
        const Vec3 p = world::layer_anchor_world_3d(comp, *target, static_cast<f64>(global.value));
        orbit.pivot = orbit.fromWorld.transform_point(p);
    } else if (!locked && camera.camera.twoNode) {
        const Vec3 poi = camera.camera.poi;
        orbit.pivot = Vec3{sample(camera, TrackProperty::CameraPoiX, at, poi.x),
                           sample(camera, TrackProperty::CameraPoiY, at, poi.y),
                           sample(camera, TrackProperty::CameraPoiZ, at, poi.z)};
    }
    orbit.aimAtPivot = !locked && !camera.camera.twoNode && camera.autoOrient == 0;
    if ((orbit.start - orbit.pivot).length_sq() < 1.0f) orbit.pivot = defaultPivot;
    const f32 radius = (orbit.start - orbit.pivot).length();
    return std::isfinite(radius) && radius >= 1.0f;
}

constexpr f32 scene_orbit_gain(f32 range) noexcept { return 0.25f + 1.5f * std::clamp(range, 0.0f, 1.0f); }

void unwrap_yaw(std::vector<sculpt::Sample>& samples) noexcept {
    for (usize i = 1; i < samples.size(); ++i)
        samples[i].x = samples[i - 1].x + std::remainder(samples[i].x - samples[i - 1].x, 2.0 * kPi);
}

bool has_keys_after(const Layer& layer, TrackProperty prop, i64 end) noexcept {
    const Track* track = layer.tracks.find(prop);
    return track && !track->keys.empty() && track->keys.back().time.value > end;
}

void fit_camera_path(sculpt::Result& r, const std::vector<Vec3>& path, f32 tolerance) {
    const usize last = path.size() - 1;
    std::vector<usize> frames{0, last};
    while (frames.size() < 96) {
        f32 worst = tolerance * tolerance;
        usize split = 0;
        for (usize i = 1; i < frames.size(); ++i) {
            const usize a = frames[i - 1], b = frames[i];
            for (usize f = a + 1; f < b; ++f) {
                const f32 u = static_cast<f32>(f - a) / static_cast<f32>(b - a);
                const f32 error = (path[f] - Vec3::lerp(path[a], path[b], u)).length_sq();
                if (error > worst) {
                    worst = error;
                    split = f;
                }
            }
        }
        if (split == 0) break;
        frames.insert(std::upper_bound(frames.begin(), frames.end(), split), split);
    }
    for (const usize f : frames) r.keys.push_back(sculpt::Key{static_cast<i64>(f), r.path[f]});
}

f32 end_weight(f32 progress) noexcept {
    const f32 t = std::clamp((progress - 0.7f) / 0.3f, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

void pace_camera_path(std::vector<Vec3>& positions, std::vector<Vec2>& overlay, bool eased) {
    std::vector<f64> lengths(positions.size(), 0.0);
    for (usize f = 1; f < positions.size(); ++f)
        lengths[f] = lengths[f - 1] + (positions[f] - positions[f - 1]).length();
    const f64 distance = lengths.back();
    if (distance < 1e-3) return;
    auto pacedPositions = positions;
    auto pacedOverlay = overlay;
    usize b = 1;
    for (usize f = 1; f + 1 < positions.size(); ++f) {
        const f64 t = static_cast<f64>(f) / static_cast<f64>(positions.size() - 1);
        const f64 progress = eased ? 0.5 - 0.5 * std::cos(kPi * t) : t;
        const f64 at = distance * progress;
        while (b + 1 < lengths.size() && lengths[b] < at) ++b;
        const f64 length = lengths[b] - lengths[b - 1];
        const f32 u = length > 0.0 ? static_cast<f32>((at - lengths[b - 1]) / length) : 0.0f;
        pacedPositions[f] = Vec3::lerp(positions[b - 1], positions[b], u);
        pacedOverlay[f] = overlay[b - 1] + (overlay[b] - overlay[b - 1]) * u;
    }
    positions.swap(pacedPositions);
    overlay.swap(pacedOverlay);
}

bool build_camera_path(const Composition& comp, const Layer& camera, i64 localFirst, const f64* o,
                       sculpt::Result& r, CameraPath& path) {
    const bool scene = o[12] >= 0.5;
    CameraOrbit orbit;
    if (!camera_orbit(comp, camera, localFirst, scene, orbit)) return false;
    path.pivot = orbit.pivot;
    path.aimAtPivot = orbit.aimAtPivot;
    const f32 amplitude = kPi * (0.25f + 0.75f * static_cast<f32>(std::clamp(o[6], 0.0, 1.0)));
    const f32 gain = scene_orbit_gain(static_cast<f32>(o[6]));
    const f32 horizontal = scene ? gain : -amplitude / static_cast<f32>(std::max(comp.width(), 1u));
    const f32 vertical = scene ? gain : amplitude * 0.55f / static_cast<f32>(std::max(comp.height(), 1u));
    const Vec2 origin = r.path.front();
    path.positions.reserve(r.path.size());
    for (const Vec2 point : r.path) {
        const Vec2 d = point - origin;
        path.positions.push_back(orbit.point({d.x * horizontal, d.y * vertical}));
    }
    path.positions.front() = orbit.start;
    if (o[4] >= 0.5) pace_camera_path(path.positions, r.path, o[4] >= 1.5);
    const usize last = path.positions.size() - 1;
    const i64 end = localFirst + static_cast<i64>(last);
    path.meetEnd = o[8] >= 0.5 && std::any_of(kPositionTracks.begin(), kPositionTracks.end(),
        [&](TrackProperty prop) { return has_keys_after(camera, prop, end); });
    if (path.meetEnd) {
        const Vec3 correction = layer_position_3d(camera, static_cast<f64>(end)) - path.positions.back();
        for (usize f = 1; f <= last; ++f)
            path.positions[f] += correction * end_weight(static_cast<f32>(f) / static_cast<f32>(last));
    }
    fit_camera_path(r, path.positions, sculpt::tolerance(static_cast<f32>(o[5]),
        static_cast<f32>(std::max(comp.width(), comp.height())) / 1920.0f));
    return true;
}

/// The take built over the layer as it is now, from the local frame `localFirst`.
bool build_take(const Composition& comp, const Layer& layer, const std::vector<sculpt::Sample>& s, const f64* o,
                i64 localFirst, sculpt::Result& r, CameraPath& cameraPath) {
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
    if (layer.kind == LayerKind::Camera) {
        opt.base = Vec2{static_cast<f32>(s.front().x), static_cast<f32>(s.front().y)};
        opt.speed = sculpt::Speed::Recorded;
        if (o[12] >= 0.5) {
            auto angles = s;
            std::stable_sort(angles.begin(), angles.end(), [](const auto& a, const auto& b) { return a.t < b.t; });
            unwrap_yaw(angles);
            r.path = sculpt::target_path(angles, opt);
        } else {
            r.path = sculpt::target_path(s, opt);
        }
        if (r.path.size() < 2 || std::any_of(r.path.begin(), r.path.end(), [](Vec2 p) {
                return !std::isfinite(p.x) || !std::isfinite(p.y);
            })) return false;
        return build_camera_path(comp, layer, localFirst, o, r, cameraPath);
    }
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

void clear_keys(Track& track, i64 first, i64 last) {
    track.keys.erase(std::remove_if(track.keys.begin(), track.keys.end(), [&](const Keyframe& key) {
        return key.time.value >= first && key.time.value <= last;
    }), track.keys.end());
    track.lastIndex = 0;
}

void write_camera_keys(Layer& layer, const sculpt::Result& result, const CameraPath& path, i64 first) {
    const i64 duration = result.keys.back().frame;
    const i64 last = first + duration;
    for (usize axis = 0; axis < kPositionTracks.size(); ++axis) {
        Track& track = layer.tracks.get_or_create(kPositionTracks[axis]);
        clear_keys(track, first, last);
        for (const auto& key : result.keys) {
            const Vec3 p = path.positions[static_cast<usize>(key.frame)];
            (void)track.set(FrameIndex{first + key.frame}, axis == 0 ? p.x : axis == 1 ? p.y : p.z, Interpolation::Linear);
        }
    }
    auto& handles = layer.positionTangents;
    for (SpatialTangent& handle : handles) {
        if (handle.time == first) handle.out = Vec3{};
        if (handle.time == last) handle.in = Vec3{};
    }
    handles.erase(std::remove_if(handles.begin(), handles.end(), [&](const SpatialTangent& handle) {
        return handle.time >= first && handle.time <= last &&
            ((handle.time != first && handle.time != last) || spatial_tangent_zero(handle));
    }), handles.end());
    if (!path.aimAtPivot) return;

    constexpr std::array rotations{TrackProperty::RotationX, TrackProperty::RotationY};
    std::vector<Vec2> angles;
    angles.reserve(result.keys.size());
    Vec2 previous{sample(layer, rotations[0], static_cast<f64>(first), layer.transform.rotation.x),
                  sample(layer, rotations[1], static_cast<f64>(first), layer.transform.rotation.y)};
    for (const auto& key : result.keys) {
        if (key.frame != 0) {
            const f64 at = static_cast<f64>(first + key.frame);
            const f32 roll = sample(layer, TrackProperty::RotationZ, at, layer.transform.rotation.z) * kDeg2Rad;
            const Vec3 forward = (path.pivot - path.positions[static_cast<usize>(key.frame)]).normalized();
            if (forward.length_sq() > kEpsilon) {
                const f32 x = std::cos(roll) * forward.x + std::sin(roll) * forward.y;
                const f32 y = -std::sin(roll) * forward.x + std::cos(roll) * forward.y;
                const f32 pitch = -std::asin(std::clamp(y, -1.0f, 1.0f)) / kDeg2Rad;
                const f32 yaw = std::atan2(x, forward.z) / kDeg2Rad;
                previous.x += std::remainder(pitch - previous.x, 360.0f);
                previous.y += std::remainder(yaw - previous.y, 360.0f);
            }
        }
        angles.push_back(previous);
    }
    for (usize axis = 0; axis < rotations.size(); ++axis) {
        const f32 fallback = axis == 0 ? layer.transform.rotation.x : layer.transform.rotation.y;
        const f32 end = sample(layer, rotations[axis], static_cast<f64>(last), fallback);
        const bool join = path.meetEnd || has_keys_after(layer, rotations[axis], last);
        Track& track = layer.tracks.get_or_create(rotations[axis]);
        clear_keys(track, first, last);
        const f32 delta = end - (axis == 0 ? angles.back().x : angles.back().y);
        for (usize i = 0; i < result.keys.size(); ++i) {
            const auto& key = result.keys[i];
            f32 value = axis == 0 ? angles[i].x : angles[i].y;
            if (join) value += delta * end_weight(static_cast<f32>(key.frame) / static_cast<f32>(duration));
            (void)track.set(FrameIndex{first + key.frame}, value, Interpolation::Linear);
        }
    }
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
        clear_keys(t, a, b);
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

void project_orbit_point(const Mat4& projection, Vec3 worldPoint, f32* out) noexcept {
    const Vec4 p = projection * Vec4{worldPoint, 1.0f};
    if (p.w > 1e-5f && std::isfinite(p.x / p.w) && std::isfinite(p.y / p.w)) {
        out[0] = p.x / p.w;
        out[1] = p.y / p.w;
    } else {
        out[0] = out[1] = std::numeric_limits<f32>::quiet_NaN();
    }
}

} // namespace

u32 Engine::motion_sculpt(u64 layerId, const f64* samples, u32 count, const f64* options, u32 optionCount, f32* out,
                          u32 capacity) noexcept {
    if (!samples || count < 2 || count > (1u << 20) || !options || optionCount < kMotionSculptLegacyOptions) return 0;
    f64 o[kMotionSculptOptions]{};
    std::copy_n(options, std::min(optionCount, kMotionSculptOptions), o);
    for (const f64 option : o) if (!std::isfinite(option)) return 0;
    constexpr f64 maxFrame = static_cast<f64>(i64{1} << 40);
    if (std::abs(o[0]) >= maxFrame || o[1] < 0.5 || o[1] >= 36000.5) return 0;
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
    const bool camera = layer->kind == LayerKind::Camera;
    if (camera && inlineSampleActive_) return 0;
    sculpt::Result r;
    CameraPath cameraPath;
    if (!build_take(*comp, *layer, s, o, localFirst, r, cameraPath)) return 0;
    const i64 n = static_cast<i64>(r.path.size()) - 1;

    // Camera path metadata retains both gesture formats for saved takes. Scene overlays
    // use camera_sculpt_overlay so they can be reprojected as the view changes.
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

    history_.before_mutation(*comp, project_->timeline().current(), camera ? "3D sculpting" : "motion sculpt");
    if (camera) write_camera_keys(*layer, r, cameraPath, localFirst);
    else write_keys(*layer, r, localFirst);
    const f32 scale = static_cast<f32>(std::max(comp->width(), comp->height())) / 1920.0f;
    const auto old = layer->sculptTakes;
    if (!camera && follow) write_turn(*layer, r, localFirst, static_cast<f32>(o[2]), scale, comp->fps(), part);
    // Following switched off on the saved recording: its turn goes with it.
    else if (!camera && !part && old && !old->empty() && old->front().options[6] >= 0.5)
        erase_turn(*layer, localFirst, localFirst + n);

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
                CameraPath cameraPart;
                const i64 at = static_cast<i64>(std::llround(p.options[0]));
                if (p.samples.size() < 6 ||
                    !build_take(*comp, *layer, to_samples(p.samples.data(), p.samples.size() / 3), p.options.data(), at, pr, cameraPart))
                    continue;
                if (camera) write_camera_keys(*layer, pr, cameraPart, at);
                else {
                    write_keys(*layer, pr, at);
                    if (p.options[6] >= 0.5) write_turn(*layer, pr, at, static_cast<f32>(p.options[2]), scale, comp->fps(), true);
                }
                takes->push_back(p);
            }
    }
    if (takes->empty()) layer->sculptTakes.reset();
    else layer->sculptTakes = std::move(takes);
    // The turn is baked in keys now: Auto-Orient on top would turn it twice.
    if (!camera && layer->autoOrient == 1) layer->autoOrient = 0;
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
    if (!layer || !layer->sculptTakes || layer->sculptTakes->empty() || !has_position_keys(*layer)
        || (layer->kind == LayerKind::Camera && inlineSampleActive_)) return 0;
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

bool Engine::camera_sculpt_sample(u64 layerId, i64 first, f32 x, f32 y, f64* out) noexcept {
    if (!out || first < -(i64{1} << 40) || first > (i64{1} << 40) || !std::isfinite(x) || !std::isfinite(y)) return false;
    std::lock_guard<std::mutex> lock(modelMutex_);
    const Composition* comp = project_ ? current_composition() : nullptr;
    const Layer* camera = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    if (!sceneEditor_.enabled || !camera || camera->kind != LayerKind::Camera || camera->locked) return false;

    CameraOrbit orbit;
    if (!camera_orbit(*comp, *camera, camera->local_time(FrameIndex{first}).value, true, orbit)) return false;
    const auto view = scene_editor_camera(comp->width(), comp->height(), sceneEditor_);
    Vec3 origin, direction;
    if (!scene_ray(view, comp->width(), comp->height(), x, y, origin, direction)) return false;
    const Vec3 eye = orbit.fromWorld.transform_point(origin);
    const Vec4 ray = orbit.fromWorld * Vec4{direction, 0.0f};
    const Vec3 dir = Vec3{ray.x, ray.y, ray.z}.normalized();
    if (dir.length_sq() < kEpsilon) return false;

    // Pick the side of the orbit shell containing the camera at the first frame.
    // A touch outside the silhouette stays on the rim instead of jumping in depth.
    const Vec3 startRadial = orbit.start - orbit.pivot;
    const Vec3 startRay = view.orthographic ? dir : (orbit.start - eye).normalized();
    const Vec3 offset = eye - orbit.pivot;
    const f32 closest = -offset.dot(dir);
    const Vec3 radial = offset + dir * closest;
    const f32 halfChord = std::sqrt(std::max(0.0f, startRadial.length_sq() - radial.length_sq()));
    const f32 near = closest - halfChord;
    const bool farSide = startRadial.dot(startRay) > 0.0f || near < 0.0f;
    const f32 hit = farSide ? closest + halfChord : near;
    if (hit < 0.0f) return false;
    const Vec2 point = orbit.angles(eye + dir * hit);
    if (!std::isfinite(point.x) || !std::isfinite(point.y)) return false;
    out[0] = point.x;
    out[1] = point.y;
    return true;
}

u32 Engine::camera_sculpt_overlay(u64 layerId, i64 first, i64 frames, const f64* samples, u32 count,
                                  f32 orbitRange, f32 intensity, bool showKeyedPath, f32* out, u32 capacity) noexcept {
    constexpr u32 header = 5;
    if (!out || capacity < header || first < -(i64{1} << 40) || first > (i64{1} << 40) ||
        !std::isfinite(orbitRange) || !std::isfinite(intensity)) return 0;
    std::lock_guard<std::mutex> lock(modelMutex_);
    const Composition* comp = project_ ? current_composition() : nullptr;
    const Layer* camera = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    if (!sceneEditor_.enabled || !camera || camera->kind != LayerKind::Camera) return 0;

    const Mat4 projection = scene_editor_projection(comp->width(), comp->height(), sceneEditor_);
    const u32 room = (capacity - header) / 2;
    const f32 markerLength = std::max(1.0f, static_cast<f32>(std::max(comp->width(), comp->height())) * 0.13f);
    const f64 start = static_cast<f64>(first);
    Vec3 cameraWorld, aimWorld;
    u32 points = 0;
    if (showKeyedPath) {
        frames = std::clamp<i64>(frames, 0, 36000);
        const u32 limit = std::min(room, 192u);
        std::vector<f64> times;
        times.reserve(limit);
        if (limit > 0) times.push_back(start);
        if (limit > 1 && frames > 0) times.push_back(start + static_cast<f64>(frames));
        if (limit > 2) {
            if (const Track* track = camera->tracks.find(TrackProperty::PositionX)) {
                const auto local = camera->local_time(FrameIndex{first});
                auto key = std::upper_bound(track->keys.begin(), track->keys.end(), local.value,
                    [](i64 frame, const Keyframe& k) { return frame < k.time.value; });
                for (; key != track->keys.end() && key->time.value < local.value + frames && times.size() < limit; ++key)
                    times.push_back(start + static_cast<f64>(key->time.value - local.value));
            }
            const u32 subdivisions = std::min(static_cast<u32>(frames), limit - static_cast<u32>(times.size()) + 1);
            for (u32 i = 1; i < subdivisions; ++i)
                times.push_back(start + static_cast<f64>(frames) * i / subdivisions);
        }
        std::sort(times.begin(), times.end());
        times.erase(std::unique(times.begin(), times.end()), times.end());
        for (const f64 time : times) {
            const Mat4 pose = world::world_3d_frac(*comp, *camera, time);
            project_orbit_point(projection, matrix_axis(pose, 3), out + header + points++ * 2);
        }
        const f64 time = static_cast<f64>(std::clamp(playback_.current().value, first, first + frames));
        const Mat4 pose = world::world_3d_frac(*comp, *camera, time);
        cameraWorld = matrix_axis(pose, 3);
        aimWorld = cameraWorld + matrix_axis(pose, 2).normalized() * markerLength;
    } else {
        CameraOrbit orbit;
        if (!camera_orbit(*comp, *camera, camera->local_time(FrameIndex{first}).value, true, orbit)) return 0;
        cameraWorld = orbit.toWorld.transform_point(orbit.start);
        const Vec3 pivotWorld = orbit.toWorld.transform_point(orbit.pivot);
        if (samples && count > 0 && count <= (1u << 20)) {
            const f32 gain = scene_orbit_gain(orbitRange) * std::clamp(intensity, 0.0f, 1.0f);
            points = std::min({room, count, 512u});
            f64 yaw = 0.0;
            u32 next = 0;
            for (u32 i = 0; i < count; ++i) {
                if (i > 0) yaw += std::remainder(samples[i * 3 + 1] - samples[(i - 1) * 3 + 1], 2.0 * kPi);
                const u32 at = points > 1 ? static_cast<u32>(static_cast<u64>(next) * (count - 1) / (points - 1)) : 0;
                const bool emit = next < points && i == at;
                if (!emit && i + 1 < count) continue;
                const Vec2 delta{static_cast<f32>(yaw), static_cast<f32>(samples[i * 3 + 2] - samples[2])};
                if (i > 0) {
                    Mat4 space = orbit.toWorld;
                    if (camera->parent.valid()) {
                        const f64 seconds = samples[i * 3] - samples[0];
                        const f64 elapsed = std::clamp(seconds * comp->fps(), 0.0, static_cast<f64>(std::clamp<i64>(frames, 0, 36000)));
                        const f64 local = static_cast<f64>(camera->local_time(FrameIndex{first}).value) + elapsed;
                        if (std::isfinite(elapsed))
                            space = camera_position_space(*comp, *camera, start + elapsed, layer_position_3d(*camera, local));
                    }
                    cameraWorld = space.transform_point(orbit.point(delta * gain));
                }
                if (emit) project_orbit_point(projection, cameraWorld, out + header + next++ * 2);
            }
        }
        aimWorld = cameraWorld + (pivotWorld - cameraWorld).normalized() * markerLength;
    }
    out[0] = static_cast<f32>(points);
    project_orbit_point(projection, cameraWorld, out + 1);
    project_orbit_point(projection, aimWorld, out + 3);
    return header + points * 2;
}

bool Engine::set_camera_target(u64 cameraLayer, u64 targetLayer) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, cameraLayer, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* camera = comp ? comp->layer(LayerId::unpack(cameraLayer)) : nullptr;
    if (!camera || camera->kind != LayerKind::Camera || camera->locked) return false;
    LayerId target{};
    if (targetLayer != 0) {
        target = LayerId::unpack(targetLayer);
        const Layer* layer = comp->layer(target);
        if (!layer || !world::valid_camera_target(*comp, *layer, editing_frame_locked())) return false;
    }
    if (target == camera->camera.lookTarget) return true;
    history_.before_mutation(*comp, project_->timeline().current(), "camera target");
    camera->camera.lookTarget = target;
    bump_model_revision_locked();
    project_->mark_dirty();
    request_render();
    return true;
}

u64 Engine::camera_target(u64 cameraLayer) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, cameraLayer);
    const Composition* comp = project_ ? current_composition() : nullptr;
    const Layer* camera = comp ? comp->layer(LayerId::unpack(cameraLayer)) : nullptr;
    if (!camera || camera->kind != LayerKind::Camera || !camera->camera.lookTarget.valid()) return 0;
    const Layer* target = comp->layer(camera->camera.lookTarget);
    return target && world::valid_camera_target(*comp, *target, editing_frame_locked()) ? camera->camera.lookTarget.pack() : 0;
}

} // namespace aurea
