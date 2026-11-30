// =============================================================================
//  Aurea / animation / MotionSculpt.cpp — the gesture becomes keyframes.
//  See MotionSculpt.hpp for the pipeline.
// =============================================================================
#include "aurea/animation/MotionSculpt.hpp"
#include "aurea/timeline/SpatialPath.hpp"

#include <algorithm>
#include <cmath>

namespace aurea::sculpt {

namespace {

/// Touch events arrive every 4-17 ms while the finger moves; a gap longer than
/// this is the finger standing still. The move resumes `kPauseLead` before the
/// next sample (about one event).
constexpr f64 kPauseGap = 0.05;
constexpr f64 kPauseLead = 0.017;

Vec3 v3(Vec2 v) noexcept { return Vec3{v.x, v.y, 0.0f}; }

f64 smooth01(f64 x) noexcept {
    x = std::clamp(x, 0.0, 1.0);
    return x * x * (3.0 - 2.0 * x);
}

/// Position `along` px down the polyline `d` (arc length from its start).
Vec2 at_length(const std::vector<Vec2>& d, const std::vector<f64>& cumulative, f64 along) noexcept {
    if (along <= 0.0) return d.front();
    if (along >= cumulative.back()) return d.back();
    const auto it = std::upper_bound(cumulative.begin(), cumulative.end(), along);
    const usize i = static_cast<usize>(it - cumulative.begin());
    const f64 a = cumulative[i - 1], b = cumulative[i];
    const f32 u = b > a ? static_cast<f32>((along - a) / (b - a)) : 0.0f;
    return d[i - 1] + (d[i] - d[i - 1]) * u;
}

} // namespace

f32 tolerance(f32 detail, f32 scale) noexcept {
    const f32 d = std::isfinite(detail) ? std::clamp(detail, 0.0f, 1.0f) : 0.5f;
    const f32 s = std::isfinite(scale) ? std::clamp(scale, 0.25f, 8.0f) : 1.0f;
    return (4.0f - 3.25f * d) * s;
}

std::vector<Vec2> target_path(const std::vector<Sample>& input, const Options& o) {
    if (!(o.fps > 0.0) || !std::isfinite(o.fps) || o.frames < 1 || o.frames > 36000) return {};
    std::vector<Sample> s;
    s.reserve(input.size());
    for (const Sample& v : input)
        if (std::isfinite(v.t) && std::isfinite(v.x) && std::isfinite(v.y) && v.t >= -1.0 && v.t < 1e6) s.push_back(v);
    std::stable_sort(s.begin(), s.end(), [](const Sample& a, const Sample& b) { return a.t < b.t; });
    std::vector<Sample> clean;
    for (const Sample& v : s) {
        if (!clean.empty() && v.t - clean.back().t < 1e-6) clean.back() = v;   // the later sample of an instant wins
        else clean.push_back(v);
    }
    if (clean.size() < 2) return {};
    // A finger that stops sends no events: without this the object would glide
    // through the pause. Hold the position until just before the next move.
    {
        std::vector<Sample> held;
        held.reserve(clean.size() * 2);
        for (usize i = 0; i < clean.size(); ++i) {
            held.push_back(clean[i]);
            if (i + 1 < clean.size() && clean[i + 1].t - clean[i].t > kPauseGap)
                held.push_back(Sample{clean[i + 1].t - kPauseLead, clean[i].x, clean[i].y});
        }
        clean.swap(held);
    }
    // Frames covered: the whole interval, or up to where the finger left.
    const f64 last = clean.back().t - std::max(0.0, clean.front().t);
    const i64 recorded = static_cast<i64>(std::floor(last * o.fps + 1e-6));
    const i64 n = std::min<i64>(o.frames, recorded);
    if (n < 1) return {};

    // One displacement per frame (from the first sample), linear between samples.
    std::vector<Vec2> d(static_cast<usize>(n + 1));
    const f64 t0 = std::max(0.0, clean.front().t);
    usize j = 0;
    for (i64 f = 0; f <= n; ++f) {
        const f64 t = t0 + static_cast<f64>(f) / o.fps;
        while (j + 2 < clean.size() && clean[j + 1].t < t) ++j;
        const Sample& a = clean[j];
        const Sample& b = clean[std::min(j + 1, clean.size() - 1)];
        const f64 span = b.t - a.t;
        const f64 u = span > 1e-9 ? std::clamp((t - a.t) / span, 0.0, 1.0) : 0.0;
        d[static_cast<usize>(f)] = Vec2{static_cast<f32>(a.x + (b.x - a.x) * u - clean.front().x),
                                        static_cast<f32>(a.y + (b.y - a.y) * u - clean.front().y)};
    }

    // Smoothing: gaussian in time, odd reflection at both ends so the first and
    // the last positions (and the direction there) stay where the finger was.
    const f32 smoothing = std::isfinite(o.smoothing) ? std::clamp(o.smoothing, 0.0f, 1.0f) : 0.0f;
    const f64 sigma = smoothing * 0.18 * o.fps;
    if (sigma > 0.35 && n >= 2) {
        const i64 radius = std::max<i64>(1, static_cast<i64>(std::ceil(sigma * 3.0)));
        std::vector<f64> w(static_cast<usize>(radius + 1));
        for (i64 k = 0; k <= radius; ++k) w[static_cast<usize>(k)] = std::exp(-0.5 * static_cast<f64>(k * k) / (sigma * sigma));
        // Odd reflection (one bounce; a window wider than the path clamps).
        auto sample = [&](i64 i) -> Vec2 {
            if (i < 0) return d.front() * 2.0f - d[static_cast<usize>(std::min(-i, n))];
            if (i > n) return d.back() * 2.0f - d[static_cast<usize>(std::max<i64>(2 * n - i, 0))];
            return d[static_cast<usize>(i)];
        };
        std::vector<Vec2> out(d.size());
        for (i64 f = 0; f <= n; ++f) {
            f64 sx = 0.0, sy = 0.0, sw = 0.0;
            for (i64 k = -radius; k <= radius; ++k) {
                const f64 wk = w[static_cast<usize>(k < 0 ? -k : k)];
                const Vec2 v = sample(f + k);
                sx += wk * v.x;
                sy += wk * v.y;
                sw += wk;
            }
            out[static_cast<usize>(f)] = Vec2{static_cast<f32>(sx / sw), static_cast<f32>(sy / sw)};
        }
        out.front() = d.front();
        out.back() = d.back();
        d.swap(out);
    }

    // Speed: keep the timing, or the same path at a constant / eased pace.
    if (o.speed != Speed::Recorded && n >= 2) {
        std::vector<f64> cumulative(d.size(), 0.0);
        for (usize i = 1; i < d.size(); ++i) cumulative[i] = cumulative[i - 1] + (d[i] - d[i - 1]).length();
        const f64 total = cumulative.back();
        if (total > 1e-3) {
            std::vector<Vec2> out(d.size());
            for (i64 f = 0; f <= n; ++f) {
                const f64 x = static_cast<f64>(f) / static_cast<f64>(n);
                const f64 progress = o.speed == Speed::Constant ? x : 0.5 - 0.5 * std::cos(kPi * x);
                out[static_cast<usize>(f)] = at_length(d, cumulative, progress * total);
            }
            d.swap(out);
        }
    }

    const f32 intensity = std::isfinite(o.intensity) ? std::clamp(o.intensity, 0.0f, 1.0f) : 1.0f;
    for (Vec2& v : d) v = v * intensity;

    // Partial re-record: ease into the existing position over the last 30%.
    if (o.blendEnd && n >= 1) {
        const Vec2 delta = (o.endTarget - o.base) - d.back();
        const f64 from = 0.7 * static_cast<f64>(n);
        for (i64 f = 0; f <= n; ++f) {
            const f64 r = smooth01((static_cast<f64>(f) - from) / std::max(1e-9, static_cast<f64>(n) - from));
            d[static_cast<usize>(f)] = d[static_cast<usize>(f)] + delta * static_cast<f32>(r);
        }
    }
    for (Vec2& v : d) v = o.base + v;
    return d;
}

void smooth_handles(std::vector<Key>& keys) noexcept {
    const usize n = keys.size();
    for (Key& k : keys) k.in = k.out = Vec2{};
    if (n < 2) return;
    keys.front().out = (keys[1].pos - keys.front().pos) / 3.0f;
    keys.back().in = (keys[n - 2].pos - keys.back().pos) / 3.0f;
    for (usize i = 1; i + 1 < n; ++i) {
        const Vec2 dir = (keys[i + 1].pos - keys[i - 1].pos).normalized();
        keys[i].out = dir * ((keys[i + 1].pos - keys[i].pos).length() / 3.0f);
        keys[i].in = dir * (-(keys[i].pos - keys[i - 1].pos).length() / 3.0f);
    }
}

Vec2 evaluate(const std::vector<Key>& keys, f64 frame) noexcept {
    if (keys.empty()) return Vec2{};
    if (frame <= static_cast<f64>(keys.front().frame)) return keys.front().pos;
    if (frame >= static_cast<f64>(keys.back().frame)) return keys.back().pos;
    usize i = 0;
    while (i + 1 < keys.size() && static_cast<f64>(keys[i + 1].frame) <= frame) ++i;
    const Key& a = keys[i];
    const Key& b = keys[i + 1];
    const f64 span = static_cast<f64>(b.frame - a.frame);
    const f32 s = span > 0.0 ? static_cast<f32>((frame - static_cast<f64>(a.frame)) / span) : 0.0f;
    // Linear time between keys; straight segments (no handles) are a lerp,
    // exactly like the engine's per-axis fallback.
    if (a.out == Vec2{} && b.in == Vec2{}) return a.pos + (b.pos - a.pos) * s;
    const Vec3 p0 = v3(a.pos), p1 = v3(b.pos), c0 = v3(a.pos + a.out), c1 = v3(b.pos + b.in);
    const Vec3 p = spatial_bezier(p0, c0, c1, p1, spatial_arc_param(p0, c0, c1, p1, s));
    return Vec2{p.x, p.y};
}

namespace {

/// Handles from the drawn path itself: the direction is the path's direction
/// at the key, the length a third of the chord, stretched for curved spans
/// (a circular arc turning by theta needs chord / (3 cos^2(theta / 4))).
void path_handles(std::vector<Key>& keys, const std::vector<Vec2>& path) noexcept {
    const i64 last = static_cast<i64>(path.size()) - 1;
    auto direction = [&](i64 f) {
        const Vec2 d = path[static_cast<usize>(std::min(f + 1, last))] - path[static_cast<usize>(std::max<i64>(f - 1, 0))];
        return d.normalized();
    };
    for (Key& k : keys) k.in = k.out = Vec2{};
    for (usize i = 0; i + 1 < keys.size(); ++i) {
        Key& a = keys[i];
        Key& b = keys[i + 1];
        const f32 chord = (b.pos - a.pos).length();
        if (chord < 1e-3f) continue;
        const Vec2 da = direction(a.frame), db = direction(b.frame);
        if (da == Vec2{} || db == Vec2{}) continue;
        const f32 turn = std::acos(std::clamp(da.dot(db), -1.0f, 1.0f));
        const f32 c = std::cos(turn * 0.25f);
        const f32 h = std::min(chord / (3.0f * c * c), chord);
        a.out = da * h;
        b.in = db * -h;
    }
}

} // namespace

std::vector<Key> fit(const std::vector<Vec2>& path, f32 tol, u32 maxKeys) {
    std::vector<Key> keys;
    if (path.empty()) return keys;
    const i64 n = static_cast<i64>(path.size()) - 1;
    keys.push_back(Key{0, path.front(), {}, {}});
    if (n == 0) return keys;
    keys.push_back(Key{n, path.back(), {}, {}});
    path_handles(keys, path);
    const f32 limit = std::max(0.05f, tol);
    while (keys.size() < std::max<u32>(2u, maxKeys)) {
        f32 worst = 0.0f;
        i64 at = -1;
        for (i64 f = 1; f < n; ++f) {
            const f32 e = (evaluate(keys, static_cast<f64>(f)) - path[static_cast<usize>(f)]).length();
            if (e > worst) { worst = e; at = f; }
        }
        if (at < 0 || worst <= limit) break;
        const auto it = std::lower_bound(keys.begin(), keys.end(), at, [](const Key& k, i64 f) { return k.frame < f; });
        if (it != keys.end() && it->frame == at) break;
        keys.insert(it, Key{at, path[static_cast<usize>(at)], {}, {}});
        path_handles(keys, path);
    }
    return keys;
}

Result build(const std::vector<Sample>& samples, const Options& o) {
    Result r;
    r.path = target_path(samples, o);
    if (r.path.empty()) return r;
    r.keys = fit(r.path, tolerance(o.detail, o.scale));
    for (usize f = 0; f < r.path.size(); ++f)
        r.maxError = std::max(r.maxError, (evaluate(r.keys, static_cast<f64>(f)) - r.path[f]).length());
    return r;
}

std::vector<f32> follow_turn(const std::vector<Vec2>& path, f64 fps, f32 smoothing, f32 scale) {
    const usize n = path.size();
    std::vector<f32> turn(n, 0.0f);
    if (n < 2) return turn;
    if (!(fps > 0.0)) fps = 30.0;
    // Heading over a short window: a tiny kink in the curve does not snap the layer.
    const i64 w = std::max<i64>(1, static_cast<i64>(std::llround(0.05 * fps)));
    const f64 still = 1.5 * std::max(0.25f, scale);   // px moved over the window
    std::vector<f64> h(n, 0.0);
    std::vector<bool> known(n, false);
    for (usize f = 0; f < n; ++f) {
        const usize a = static_cast<usize>(std::max<i64>(0, static_cast<i64>(f) - w));
        const usize b = static_cast<usize>(std::min<i64>(static_cast<i64>(n) - 1, static_cast<i64>(f) + w));
        const Vec2 d = path[b] - path[a];
        // Standing still right here (even with a move just ahead): no heading yet.
        const Vec2 here = path[std::min(f + 1, n - 1)] - path[f > 0 ? f - 1 : 0];
        if (d.length() > still && here.length() > 0.05f * std::max(0.25f, scale)) { h[f] = std::atan2(static_cast<f64>(d.y), static_cast<f64>(d.x)); known[f] = true; }
    }
    usize first = 0;
    while (first < n && !known[first]) ++first;
    if (first == n) return turn;                 // never moved: never turns
    // Stopped: keep the last heading (before the first move, the first one).
    for (usize f = 0; f < first; ++f) h[f] = h[first];
    for (usize f = first + 1; f < n; ++f) {
        if (!known[f]) { h[f] = h[f - 1]; continue; }
        // Unwrap: the shortest way from the previous heading.
        f64 d = h[f] - h[f - 1];
        d -= 2.0 * kPi * std::floor((d + kPi) / (2.0 * kPi));
        h[f] = h[f - 1] + d;
    }
    // Smooth over the time it MOVES (gaussian, ends held): the turn eases in
    // and out, and a pause never turns — it keeps the heading it stopped with.
    std::vector<usize> moving;
    for (usize f = 0; f < n; ++f) if (known[f]) moving.push_back(f);
    const f64 sigma = std::max(1.0, (0.1 + 0.35 * std::clamp(static_cast<f64>(smoothing), 0.0, 1.0)) * fps);
    const i64 radius = static_cast<i64>(std::ceil(3.0 * sigma));
    std::vector<f64> weight(static_cast<usize>(radius) + 1);
    for (i64 k = 0; k <= radius; ++k) weight[static_cast<usize>(k)] = std::exp(-0.5 * static_cast<f64>(k * k) / (sigma * sigma));
    const i64 last = static_cast<i64>(moving.size()) - 1;
    std::vector<f64> soft(n, 0.0);
    for (i64 m = 0; m <= last; ++m) {
        f64 sum = 0.0, total = 0.0;
        for (i64 k = -radius; k <= radius; ++k) {
            const f64 wk = weight[static_cast<usize>(std::abs(k))];
            sum += wk * h[moving[static_cast<usize>(std::clamp<i64>(m + k, 0, last))]];
            total += wk;
        }
        soft[moving[static_cast<usize>(m)]] = sum / total;
    }
    // The end lands on where the gesture finally heads (the last 0.1 s), not on
    // a blur of the whole move: short gestures still finish aligned.
    if (last >= 1) {
        const i64 tail = std::max<i64>(1, std::min<i64>(last + 1, static_cast<i64>(std::llround(0.1 * fps))));
        f64 target = 0.0;
        for (i64 m = last + 1 - tail; m <= last; ++m) target += h[moving[static_cast<usize>(m)]];
        target /= static_cast<f64>(tail);
        const f64 miss = target - soft[moving[static_cast<usize>(last)]];
        const i64 span = std::max<i64>(1, std::min<i64>(radius, (last + 1) / 2));
        for (i64 m = last - span + 1; m <= last; ++m) {
            const f64 t = static_cast<f64>(m - (last - span)) / static_cast<f64>(span);
            soft[moving[static_cast<usize>(m)]] += miss * t * t * (3.0 - 2.0 * t);
        }
    }
    for (usize f = 0; f < first; ++f) soft[f] = soft[first];
    for (usize f = first + 1; f < n; ++f) if (!known[f]) soft[f] = soft[f - 1];
    constexpr f64 kDeg = 180.0 / kPi;
    for (usize f = 0; f < n; ++f) turn[f] = static_cast<f32>((soft[f] - soft[0]) * kDeg);
    return turn;
}

std::vector<i64> fit_curve(const std::vector<f32>& values, f32 tolerance, u32 maxKeys) {
    std::vector<i64> keys;
    const i64 n = static_cast<i64>(values.size());
    if (n == 0) return keys;
    keys.push_back(0);
    if (n > 1) keys.push_back(n - 1);
    while (keys.size() < std::max<u32>(maxKeys, 2u)) {
        f32 worst = 0.0f;
        i64 at = -1;
        for (usize k = 0; k + 1 < keys.size(); ++k) {
            const i64 a = keys[k], b = keys[k + 1];
            for (i64 f = a + 1; f < b; ++f) {
                const f32 t = static_cast<f32>(f - a) / static_cast<f32>(b - a);
                const f32 line = values[static_cast<usize>(a)] + (values[static_cast<usize>(b)] - values[static_cast<usize>(a)]) * t;
                const f32 e = std::fabs(values[static_cast<usize>(f)] - line);
                if (e > worst) { worst = e; at = f; }
            }
        }
        if (at < 0 || worst <= tolerance) break;
        keys.insert(std::upper_bound(keys.begin(), keys.end(), at), at);
    }
    return keys;
}

} // namespace aurea::sculpt
