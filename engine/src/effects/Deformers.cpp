// =============================================================================
//  Aurea / effects / Deformers.cpp
//
//  1.2.0 (F9) — deformadores estilo Live2D (effects/Deformers.hpp): warp com
//  grade ajustável, hierarquia pai/filho, keyforms ligadas a parâmetros e o
//  pêndulo. Tudo puro (sem GPU): o efeito (DeformersEffect.cpp) e o palco
//  (EngineDeformers.cpp) passam por aqui — o palco mostra o que exporta.
// =============================================================================
#include "aurea/effects/Deformers.hpp"
#include "aurea/effects/MeshWarp.hpp"
#include "aurea/timeline/Layer.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>

namespace aurea::deformer {
namespace {

constexpr f32 kKeyTolerance = 1e-4f;

inline u64 mix64(u64 h, u64 v) noexcept {
    h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
    return h * 1099511628211ull;
}
inline u64 mixf(u64 h, f32 v) noexcept {
    u32 bits = 0;
    std::memcpy(&bits, &v, sizeof bits);
    return mix64(h, bits);
}

inline f32 smooth01(f32 x) noexcept {
    x = std::clamp(x, 0.0f, 1.0f);
    return x * x * (3.0f - 2.0f * x);
}

/// Pai efetivo de `d` (−1 quando inválido ou em ciclo).
i32 parent_of(const DeformerRig& rig, u32 d) noexcept {
    if (d >= rig.deformers.size()) return -1;
    const i32 p = rig.deformers[d].parent;
    return valid_parent(rig, d, p) ? p : -1;
}

/// Interpolação 1D ao longo de A entre keyforms (ponteiros ordenados por `a`).
void interp_a(const std::vector<const DeformerKeyform*>& keys, f32 a, usize n, std::vector<Vec2>& out) {
    out.assign(n, Vec2{});
    if (keys.empty()) return;
    auto copy = [&](const DeformerKeyform* k) {
        if (k->offsets.size() == n) out = k->offsets;
    };
    if (keys.size() == 1 || a <= keys.front()->a) { copy(keys.front()); return; }
    if (a >= keys.back()->a) { copy(keys.back()); return; }
    usize i = 0;
    while (i + 2 < keys.size() && keys[i + 1]->a <= a) ++i;
    const DeformerKeyform* k0 = keys[i];
    const DeformerKeyform* k1 = keys[i + 1];
    const f32 span = k1->a - k0->a;
    const f32 t = span > 1e-9f ? std::clamp((a - k0->a) / span, 0.0f, 1.0f) : 0.0f;
    for (usize j = 0; j < n; ++j) {
        const Vec2 p0 = k0->offsets.size() == n ? k0->offsets[j] : Vec2{};
        const Vec2 p1 = k1->offsets.size() == n ? k1->offsets[j] : Vec2{};
        out[j] = p0 + (p1 - p0) * t;
    }
}

/// Valores da Malha de deformação (posição + 4 alças) a partir dos pontos:
/// alças Catmull-Rom (1/6 da diferença dos vizinhos; 1/3 da aresta na borda).
/// Na grade regular dá 1/3 da aresta em todo lugar = a identidade exata.
void build_warp(const std::vector<Vec2>& pts, u32 cols, u32 rows, std::vector<f32>& v) {
    v.assign(mesh_warp::value_count(rows, cols), 0.0f);
    auto P = [&](u32 r, u32 c) { return pts[static_cast<usize>(r) * (cols + 1) + c]; };
    for (u32 r = 0; r <= rows; ++r)
        for (u32 c = 0; c <= cols; ++c) {
            f32* o = v.data() + (static_cast<usize>(r) * (cols + 1) + c) * kMeshWarpVertexFloats;
            const Vec2 p = P(r, c);
            const Vec2 tx = c == 0 ? (P(r, 1) - p) / 3.0f
                          : c == cols ? (p - P(r, c - 1)) / 3.0f
                                      : (P(r, c + 1) - P(r, c - 1)) / 6.0f;
            const Vec2 ty = r == 0 ? (P(1, c) - p) / 3.0f
                          : r == rows ? (p - P(r - 1, c)) / 3.0f
                                      : (P(r + 1, c) - P(r - 1, c)) / 6.0f;
            o[0] = p.x; o[1] = p.y;
            o[2] = -tx.x; o[3] = -tx.y;   // esquerda
            o[4] = tx.x; o[5] = tx.y;     // direita
            o[6] = -ty.x; o[7] = -ty.y;   // cima
            o[8] = ty.x; o[9] = ty.y;     // baixo
        }
}

Vec2 apply_subtree(const DeformerRig& rig, const Solved& s, u32 d, Vec2 p, u32 guard) noexcept {
    Vec2 sum{};
    if (guard < kMaxDeformers + 2)
        for (u32 c : s.children[d]) sum += apply_subtree(rig, s, c, p, guard + 1) - p;
    return warp_one(rig, s, d, p + sum);
}

} // namespace

Vec2 rest_point(const DeformerNode& d, u32 i) noexcept {
    const u32 c = i % (d.cols + 1), r = i / (d.cols + 1);
    return Vec2{d.x0 + (d.x1 - d.x0) * static_cast<f32>(c) / static_cast<f32>(std::max(d.cols, 1u)),
                d.y0 + (d.y1 - d.y0) * static_cast<f32>(r) / static_cast<f32>(std::max(d.rows, 1u))};
}

void sanitize(DeformerNode& d) noexcept {
    d.cols = std::clamp(d.cols, kMinDivisions, kMaxDivisions);
    d.rows = std::clamp(d.rows, kMinDivisions, kMaxDivisions);
    auto fin = [](f32& v, f32 def) { v = std::isfinite(v) ? std::clamp(v, -2.0f, 3.0f) : def; };
    fin(d.x0, 0.0f); fin(d.y0, 0.0f); fin(d.x1, 1.0f); fin(d.y1, 1.0f);
    if (d.x1 < d.x0) std::swap(d.x0, d.x1);
    if (d.y1 < d.y0) std::swap(d.y0, d.y1);
    if (d.x1 - d.x0 < 0.01f) d.x1 = d.x0 + 0.01f;
    if (d.y1 - d.y0 < 0.01f) d.y1 = d.y0 + 0.01f;
    const usize n = point_count(d);
    if (!d.base.empty() && d.base.size() != n) d.base.clear();
    for (DeformerKeyform& k : d.keyforms)
        if (k.offsets.size() != n) k.offsets.assign(n, Vec2{});
}

bool valid_parent(const DeformerRig& rig, u32 d, i32 parent) noexcept {
    if (parent < 0) return true;
    const usize n = rig.deformers.size();
    if (static_cast<usize>(parent) >= n || static_cast<u32>(parent) == d) return false;
    i32 q = parent;
    for (usize steps = 0; q >= 0 && steps <= n; ++steps) {
        if (static_cast<u32>(q) == d) return false;
        if (static_cast<usize>(q) >= n) return false;
        q = rig.deformers[static_cast<usize>(q)].parent;
    }
    return q < 0;   // terminou numa raiz (sem ciclo acima do pai)
}

u32 depth(const DeformerRig& rig, u32 d) noexcept {
    u32 k = 0;
    for (i32 q = parent_of(rig, d); q >= 0 && k <= kMaxDeformers; q = parent_of(rig, static_cast<u32>(q))) ++k;
    return k > kMaxDeformers ? 0 : k;
}

bool param_used(const DeformerRig& rig, i32 p) noexcept {
    return p >= 0 && static_cast<usize>(p) < rig.params.size() && p < static_cast<i32>(kMaxParams)
        && !rig.params[static_cast<usize>(p)].name.empty();
}

void shape_at(const DeformerRig& rig, const DeformerNode& d, const f32* values, std::vector<Vec2>& offsets) {
    const usize n = point_count(d);
    const bool la = param_used(rig, d.paramA);
    const bool lb = la && param_used(rig, d.paramB) && d.paramB != d.paramA;
    if (!la || d.keyforms.empty() || !values) {
        if (d.base.size() == n) offsets = d.base;
        else offsets.assign(n, Vec2{});
        return;
    }
    const f32 a = values[d.paramA];
    if (!lb) {
        std::vector<const DeformerKeyform*> keys;
        for (const DeformerKeyform& k : d.keyforms) keys.push_back(&k);
        std::sort(keys.begin(), keys.end(), [](const DeformerKeyform* x, const DeformerKeyform* y) { return x->a < y->a; });
        interp_a(keys, a, n, offsets);
        return;
    }
    // 2D: linhas de B (valores distintos), cada uma interpolada ao longo de A.
    const f32 b = values[d.paramB];
    std::vector<f32> rowsB;
    for (const DeformerKeyform& k : d.keyforms) {
        bool seen = false;
        for (f32 v : rowsB) seen |= std::fabs(v - k.b) < kKeyTolerance;
        if (!seen) rowsB.push_back(k.b);
    }
    std::sort(rowsB.begin(), rowsB.end());
    auto row = [&](f32 bv, std::vector<Vec2>& out) {
        std::vector<const DeformerKeyform*> keys;
        for (const DeformerKeyform& k : d.keyforms) if (std::fabs(k.b - bv) < kKeyTolerance) keys.push_back(&k);
        std::sort(keys.begin(), keys.end(), [](const DeformerKeyform* x, const DeformerKeyform* y) { return x->a < y->a; });
        interp_a(keys, a, n, out);
    };
    if (rowsB.size() == 1 || b <= rowsB.front()) { row(rowsB.front(), offsets); return; }
    if (b >= rowsB.back()) { row(rowsB.back(), offsets); return; }
    usize i = 0;
    while (i + 2 < rowsB.size() && rowsB[i + 1] <= b) ++i;
    std::vector<Vec2> r0, r1;
    row(rowsB[i], r0);
    row(rowsB[i + 1], r1);
    const f32 span = rowsB[i + 1] - rowsB[i];
    const f32 t = span > 1e-9f ? std::clamp((b - rowsB[i]) / span, 0.0f, 1.0f) : 0.0f;
    offsets.resize(n);
    for (usize j = 0; j < n; ++j) offsets[j] = r0[j] + (r1[j] - r0[j]) * t;
}

i32 keyform_at(const DeformerRig& rig, const DeformerNode& d, const f32* values) noexcept {
    if (!values || !param_used(rig, d.paramA)) return -1;
    const bool lb = param_used(rig, d.paramB) && d.paramB != d.paramA;
    const f32 a = values[d.paramA], b = lb ? values[d.paramB] : 0.0f;
    for (usize i = 0; i < d.keyforms.size(); ++i) {
        const DeformerKeyform& k = d.keyforms[i];
        if (std::fabs(k.a - a) < kKeyTolerance && (!lb || std::fabs(k.b - b) < kKeyTolerance)) return static_cast<i32>(i);
    }
    return -1;
}

void resample(const std::vector<Vec2>& from, u32 fc, u32 fr, u32 tc, u32 tr, std::vector<Vec2>& to) {
    to.assign(static_cast<usize>(tc + 1) * (tr + 1), Vec2{});
    if (from.size() != static_cast<usize>(fc + 1) * (fr + 1) || fc == 0 || fr == 0) return;
    auto at = [&](u32 r, u32 c) { return from[static_cast<usize>(r) * (fc + 1) + c]; };
    for (u32 r = 0; r <= tr; ++r)
        for (u32 c = 0; c <= tc; ++c) {
            const f32 x = static_cast<f32>(c) / static_cast<f32>(tc) * static_cast<f32>(fc);
            const f32 y = static_cast<f32>(r) / static_cast<f32>(tr) * static_cast<f32>(fr);
            const u32 c0 = std::min(static_cast<u32>(x), fc - 1), r0 = std::min(static_cast<u32>(y), fr - 1);
            const f32 u = x - static_cast<f32>(c0), v = y - static_cast<f32>(r0);
            const Vec2 top = at(r0, c0) + (at(r0, c0 + 1) - at(r0, c0)) * u;
            const Vec2 bot = at(r0 + 1, c0) + (at(r0 + 1, c0 + 1) - at(r0 + 1, c0)) * u;
            to[static_cast<usize>(r) * (tc + 1) + c] = top + (bot - top) * v;
        }
}

void solve(const DeformerRig& rig, const f32* values, Solved& out) {
    const usize n = rig.deformers.size();
    out.points.assign(n, {});
    out.warp.assign(n, {});
    out.moved.assign(n, 0);
    out.children.assign(n, {});
    out.roots.clear();
    out.identity = true;
    std::vector<Vec2> off;
    for (usize i = 0; i < n; ++i) {
        const DeformerNode& d = rig.deformers[i];
        shape_at(rig, d, values, off);
        const u32 count = point_count(d);
        auto& pts = out.points[i];
        pts.resize(count);
        bool moved = false;
        for (u32 k = 0; k < count; ++k) {
            const Vec2 o = k < off.size() && std::isfinite(off[k].x) && std::isfinite(off[k].y) ? off[k] : Vec2{};
            moved |= std::fabs(o.x) > 1e-7f || std::fabs(o.y) > 1e-7f;
            pts[k] = rest_point(d, k) + o;
        }
        out.moved[i] = moved ? 1 : 0;
        out.identity &= !moved;
        build_warp(pts, d.cols, d.rows, out.warp[i]);
        const i32 p = parent_of(rig, static_cast<u32>(i));
        if (p >= 0) out.children[static_cast<usize>(p)].push_back(static_cast<u32>(i));
        else out.roots.push_back(static_cast<u32>(i));
    }
}

Vec2 warp_one(const DeformerRig& rig, const Solved& s, u32 d, Vec2 p) noexcept {
    if (d >= rig.deformers.size() || d >= s.moved.size() || !s.moved[d]) return p;
    const DeformerNode& n = rig.deformers[d];
    const f32 w = n.x1 - n.x0, h = n.y1 - n.y0;
    if (!(w > 0.0f) || !(h > 0.0f)) return p;
    const f32 sx = (p.x - n.x0) / w, sy = (p.y - n.y0) / h;
    const f32 cx = std::clamp(sx, 0.0f, 1.0f), cy = std::clamp(sy, 0.0f, 1.0f);
    const f32 dx = (sx - cx) * static_cast<f32>(n.cols), dy = (sy - cy) * static_cast<f32>(n.rows);
    const f32 dist = std::sqrt(dx * dx + dy * dy);
    if (!(dist < 1.0f)) return p;   // mais de uma célula fora (ou NaN): não mexe
    const u32 c = std::min(static_cast<u32>(cx * static_cast<f32>(n.cols)), n.cols - 1);
    const u32 r = std::min(static_cast<u32>(cy * static_cast<f32>(n.rows)), n.rows - 1);
    const f32 u = cx * static_cast<f32>(n.cols) - static_cast<f32>(c);
    const f32 v = cy * static_cast<f32>(n.rows) - static_cast<f32>(r);
    const Vec2 q = mesh_warp::patch_point(s.warp[d].data(), n.cols, r, c, u, v);
    const Vec2 rest{n.x0 + cx * w, n.y0 + cy * h};
    const f32 fall = 1.0f - smooth01(dist);
    return p + (q - rest) * fall;
}

Vec2 map_point(const DeformerRig& rig, const Solved& s, Vec2 p) noexcept {
    if (s.identity || s.children.size() != rig.deformers.size()) return p;
    Vec2 sum{};
    for (u32 r : s.roots) sum += apply_subtree(rig, s, r, p, 0) - p;
    return p + sum;
}

Vec2 map_ancestors(const DeformerRig& rig, const Solved& s, u32 d, Vec2 p) noexcept {
    u32 guard = 0;
    for (i32 a = parent_of(rig, d); a >= 0 && guard <= kMaxDeformers; a = parent_of(rig, static_cast<u32>(a)), ++guard)
        p = warp_one(rig, s, static_cast<u32>(a), p);
    return p;
}

Vec2 unmap_ancestors(const DeformerRig& rig, const Solved& s, u32 d, Vec2 target) noexcept {
    if (!std::isfinite(target.x) || !std::isfinite(target.y)) return target;
    Vec2 q = target;
    const f32 h = 1e-4f;
    for (u32 it = 0; it < 40; ++it) {
        const Vec2 m = map_ancestors(rig, s, d, q);
        const Vec2 f = m - target;
        if (f.length_sq() < 1e-14f) break;
        const Vec2 jx = (map_ancestors(rig, s, d, q + Vec2{h, 0.0f}) - m) / h;
        const Vec2 jy = (map_ancestors(rig, s, d, q + Vec2{0.0f, h}) - m) / h;
        const f32 det = jx.x * jy.y - jy.x * jx.y;
        Vec2 step = f;
        if (std::fabs(det) > 1e-8f) step = Vec2{(jy.y * f.x - jy.x * f.y) / det, (-jx.y * f.x + jx.x * f.y) / det};
        if (!std::isfinite(step.x) || !std::isfinite(step.y)) break;
        q -= step;
    }
    return q;
}

void tessellate(const DeformerRig& rig, const Solved& s, u32 g, std::vector<Vec2>& out) {
    g = std::max(g, 2u);
    out.resize(static_cast<usize>(g) * g);
    for (u32 j = 0; j < g; ++j)
        for (u32 i = 0; i < g; ++i) {
            const Vec2 p{static_cast<f32>(i) / static_cast<f32>(g - 1), static_cast<f32>(j) / static_cast<f32>(g - 1)};
            out[static_cast<usize>(j) * g + i] = map_point(rig, s, p);
        }
}

// --- Parâmetros e pêndulo ----------------------------------------------------------

f32 keyed_value(const Layer& l, const EffectInstance& e, u32 p, f64 local) noexcept {
    const DeformerRig& rig = e.deformerRig;
    if (!param_used(rig, static_cast<i32>(p)) || value_param(p) >= e.params.size()) return 0.0f;
    const DeformerParam& dp = rig.params[p];
    const f32 base = e.params[value_param(p)].constant.v[0];
    const Track* t = l.tracks.find(TrackProperty::EffectParam, e.id, param_track_key(value_param(p), 0));
    f32 v = t ? t->value_or_f(local, base) : base;
    if (!std::isfinite(v)) v = std::isfinite(base) ? base : dp.def;
    const f32 lo = std::min(dp.min, dp.max), hi = std::max(dp.min, dp.max);
    return std::clamp(v, lo, hi);
}

namespace {

struct PendCacheEntry {
    u64 hash = 0;
    u64 lastUse = 0;
    std::vector<f32> states;   ///< por quadro: y, v, x anterior de cada pêndulo
};
constexpr usize kPendCacheEntries = 8;
std::mutex gPendMutex;
std::vector<PendCacheEntry> gPendCache;
u64 gPendClock = 0;
u64 gPendSteps = 0;

struct ActivePendulum {
    u32 in = 0, out = 0;
    f32 inMid = 0.0f, inHalf = 1.0f, outHalf = 1.0f, outLo = -1.0f, outHi = 1.0f;
    f32 omega = 1.0f, zeta = 0.3f, gain = 1.5f;
};

void range_of(const DeformerParam& p, f32& lo, f32& hi) noexcept {
    lo = std::min(p.min, p.max);
    hi = std::max(p.min, p.max);
}

} // namespace

void pendulum_cache_clear() noexcept {
    std::lock_guard<std::mutex> lock(gPendMutex);
    gPendCache.clear();
}

u64 pendulum_steps_simulated() noexcept {
    std::lock_guard<std::mutex> lock(gPendMutex);
    return gPendSteps;
}

void simulate(const DeformerRig& rig, InputSampler sample, void* user, i64 first, f64 t, f64 fps, u64 inputHash,
              f32 values[kMaxParams]) {
    if (!sample || !values || !std::isfinite(t)) return;
    std::vector<ActivePendulum> act;
    u64 hash = mix64(inputHash, static_cast<u64>(first));
    for (const DeformerPendulum& p : rig.pendulums) {
        if (!p.on || !param_used(rig, p.input) || !param_used(rig, p.output) || p.input == p.output) continue;
        ActivePendulum a;
        a.in = static_cast<u32>(p.input);
        a.out = static_cast<u32>(p.output);
        f32 lo, hi;
        range_of(rig.params[a.in], lo, hi);
        a.inMid = 0.5f * (lo + hi);
        a.inHalf = std::max(0.5f * (hi - lo), 1e-6f);
        range_of(rig.params[a.out], a.outLo, a.outHi);
        a.outHalf = std::max(0.5f * (a.outHi - a.outLo), 1e-6f);
        const f32 dur = std::isfinite(p.duration) ? std::clamp(p.duration, 0.05f, 10.0f) : 0.5f;
        a.omega = kTwoPi / dur;
        a.zeta = std::isfinite(p.damping) ? std::clamp(p.damping, 0.0f, 1.0f) : 0.3f;
        a.gain = 3.0f * (std::isfinite(p.reaction) ? std::clamp(p.reaction, 0.0f, 2.0f) : 0.5f);
        act.push_back(a);
        hash = mix64(hash, a.in * 16u + a.out);
        hash = mixf(hash, dur);
        hash = mixf(hash, a.zeta);
        hash = mixf(hash, a.gain);
    }
    if (act.empty()) return;
    fps = std::isfinite(fps) ? std::clamp(fps, 1.0, 240.0) : 30.0;
    const u32 sub = std::max(1u, static_cast<u32>(std::ceil(240.0 / fps - 1e-9)));
    const f32 h = static_cast<f32>(1.0 / (fps * static_cast<f64>(sub)));
    if (t < static_cast<f64>(first)) return;
    const i64 steps = static_cast<i64>(std::floor((t - static_cast<f64>(first)) * sub + 1e-6));
    const i64 frame = steps / sub;
    const u32 rem = static_cast<u32>(steps % sub);
    if (frame >= static_cast<i64>(kMaxSimFrames)) return;   // longe demais: sem física
    hash = mix64(hash, sub);
    hash = mixf(hash, static_cast<f32>(fps));
    const usize stride = act.size() * 3;

    // Um passo: entrada amostrada no subquadro `k` (contado do início), em ordem
    // (a saída de um pêndulo pode ser a entrada do seguinte — cabelo → mecha).
    auto step = [&](i64 k, f32* st) {
        f32 vals[kMaxParams];
        sample(user, static_cast<f64>(first) + static_cast<f64>(k) / static_cast<f64>(sub), vals);
        for (usize j = 0; j < act.size(); ++j) {
            const ActivePendulum& a = act[j];
            f32* s = st + j * 3;
            const f32 x = (vals[a.in] - a.inMid) / a.inHalf;
            const f32 xv = (x - s[2]) / h;
            const f32 acc = a.omega * a.omega * (x - s[0]) + 2.0f * a.zeta * a.omega * (xv - s[1]);
            s[1] += acc * h;
            s[0] += s[1] * h;
            s[2] = x;
            if (!std::isfinite(s[0]) || !std::isfinite(s[1])) { s[0] = x; s[1] = 0.0f; }
            const f32 o = std::clamp((s[0] - x) * a.gain, -1.0f, 1.0f);
            vals[a.out] = std::clamp(vals[a.out] + o * a.outHalf, a.outLo, a.outHi);
        }
    };

    std::vector<f32> st(stride);
    {
        std::lock_guard<std::mutex> lock(gPendMutex);
        PendCacheEntry* entry = nullptr;
        for (PendCacheEntry& e : gPendCache) if (e.hash == hash) { entry = &e; break; }
        if (!entry) {
            if (gPendCache.size() >= kPendCacheEntries) {
                auto oldest = std::min_element(gPendCache.begin(), gPendCache.end(),
                                               [](const PendCacheEntry& a, const PendCacheEntry& b) { return a.lastUse < b.lastUse; });
                gPendCache.erase(oldest);
            }
            gPendCache.emplace_back();
            entry = &gPendCache.back();
            entry->hash = hash;
        }
        entry->lastUse = ++gPendClock;
        i64 have = static_cast<i64>(entry->states.size() / stride) - 1;
        if (have < 0) {
            // Começo: parado na entrada do primeiro quadro (já assentado).
            f32 vals[kMaxParams];
            sample(user, static_cast<f64>(first), vals);
            for (usize j = 0; j < act.size(); ++j) {
                // A entrada de um pêndulo em cadeia já começa com o atraso zero.
                const f32 x = (vals[act[j].in] - act[j].inMid) / act[j].inHalf;
                st[j * 3] = x; st[j * 3 + 1] = 0.0f; st[j * 3 + 2] = x;
            }
            entry->states.insert(entry->states.end(), st.begin(), st.end());
            have = 0;
        }
        const i64 from = std::min(have, frame);
        std::memcpy(st.data(), entry->states.data() + static_cast<usize>(from) * stride, stride * sizeof(f32));
        for (i64 f = from; f < frame; ++f) {
            for (u32 k = 1; k <= sub; ++k) step(f * sub + k, st.data());
            gPendSteps += sub;
            if (f + 1 > have) {
                entry->states.insert(entry->states.end(), st.begin(), st.end());
                have = f + 1;
            }
        }
    }
    // Entre dois quadros (desfoque de movimento): os passos que faltam, sem guardar.
    for (u32 k = 1; k <= rem; ++k) step(frame * sub + k, st.data());
    // Saídas no instante, na ordem dos pêndulos (a entrada de cada um já tem o
    // atraso dos anteriores: guardada no estado como "x anterior").
    for (usize j = 0; j < act.size(); ++j) {
        const ActivePendulum& a = act[j];
        const f32 o = std::clamp((st[j * 3] - st[j * 3 + 2]) * a.gain, -1.0f, 1.0f);
        values[a.out] = std::clamp(values[a.out] + o * a.outHalf, a.outLo, a.outHi);
    }
}

u64 input_hash(const Layer& l, const EffectInstance& e, f64 fps) noexcept {
    u64 x = 1469598103934665603ull ^ 0x44454652ull;
    x = mix64(x, e.id);
    x = mixf(x, static_cast<f32>(fps));
    for (u32 p = 0; p < kMaxParams && value_param(p) < e.params.size(); ++p) x = mixf(x, e.params[value_param(p)].constant.v[0]);
    for (const DeformerParam& p : e.deformerRig.params) {
        x = mix64(x, p.name.empty() ? 0u : 1u);
        x = mixf(x, p.min); x = mixf(x, p.max); x = mixf(x, p.def);
    }
    x = mix64(x, static_cast<u64>(l.start.value));
    x = mix64(x, static_cast<u64>(l.offset.value));
    for (u32 i = 0; i < l.tracks.size(); ++i) {
        const Track& t = l.tracks.at(i);
        if (t.property != TrackProperty::EffectParam || t.effectIndex != e.id) continue;
        x = mix64(x, t.effectParamIndex);
        x = mixf(x, t.staticValue);
        x = mix64(x, reinterpret_cast<uintptr_t>(t.has_expression() ? t.expression.get() : nullptr));
        x = mix64(x, t.keys.size());
        for (const Keyframe& k : t.keys) {
            x = mix64(x, static_cast<u64>(k.time.value));
            x = mixf(x, k.value);
            x = mix64(x, static_cast<u64>(k.interp));
            x = mixf(x, k.bx1); x = mixf(x, k.by1); x = mixf(x, k.bx2); x = mixf(x, k.by2);
            x = mixf(x, k.tangentIn); x = mixf(x, k.tangentOut);
        }
    }
    return x;
}

namespace {
struct KeyedCtx {
    const Layer* layer = nullptr;
    const EffectInstance* effect = nullptr;
};
void sample_keyed(void* user, f64 local, f32 values[kMaxParams]) {
    const KeyedCtx& c = *static_cast<const KeyedCtx*>(user);
    for (u32 p = 0; p < kMaxParams; ++p) values[p] = keyed_value(*c.layer, *c.effect, p, local);
}
} // namespace

void values_at(const Layer& l, const EffectInstance& e, f64 local, f64 fps, f32 out[kMaxParams], f32* keyed) {
    for (u32 p = 0; p < kMaxParams; ++p) out[p] = keyed_value(l, e, p, local);
    if (keyed) std::copy(out, out + kMaxParams, keyed);
    bool any = false;
    for (const DeformerPendulum& p : e.deformerRig.pendulums) any |= p.on;
    if (!any) return;
    KeyedCtx ctx{&l, &e};
    simulate(e.deformerRig, &sample_keyed, &ctx, l.local_time(l.start).value, local, fps, input_hash(l, e, fps), out);
}

} // namespace aurea::deformer
