// =============================================================================
//  Aurea / scene3d / Deform3D.cpp — "Deformar 3D" (ver Deform3D.hpp).
// =============================================================================
#include "aurea/scene3d/Deform3D.hpp"

#include "aurea/effects/EffectRegistry.hpp"
#include "aurea/effects/Parameter.hpp"
#include "aurea/platform/DevicePolicy.hpp"
#include "aurea/scene3d/ModelBudget.hpp"
#include "aurea/timeline/Layer.hpp"
#include "aurea/timeline/LayerWorld.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <unordered_map>

namespace aurea::scene3d::deform3d {
namespace {

constexpr f32 kTau = 6.28318530718f;

f32 finite_or(f32 v, f32 fallback) noexcept { return std::isfinite(v) ? v : fallback; }
f32& comp(Vec3& v, u32 a) noexcept { return a == 0 ? v.x : a == 1 ? v.y : v.z; }

std::atomic<u8> gTier{static_cast<u8>(DeviceTier::Ultra)};

// --- Ruído de valor (três canais por canto, sem estado) ----------------------
u64 mix64(u64 x) noexcept {
    x ^= x >> 30; x *= 0xBF58476D1CE4E5B9ull;
    x ^= x >> 27; x *= 0x94D049BB133111EBull;
    x ^= x >> 31;
    return x;
}
Vec3 corner(i32 x, i32 y, i32 z, u32 seed) noexcept {
    const u64 h = mix64((static_cast<u64>(static_cast<u32>(x)) * 0x9E3779B97F4A7C15ull)
                        ^ (static_cast<u64>(static_cast<u32>(y)) * 0xC2B2AE3D27D4EB4Full)
                        ^ (static_cast<u64>(static_cast<u32>(z)) * 0x165667B19E3779F9ull) ^ (static_cast<u64>(seed) << 17));
    constexpr f32 k = 2.0f / 2097151.0f;   // 21 bits por canal
    return Vec3{static_cast<f32>(h & 0x1FFFFFu) * k - 1.0f, static_cast<f32>((h >> 21) & 0x1FFFFFu) * k - 1.0f,
                static_cast<f32>((h >> 42) & 0x1FFFFFu) * k - 1.0f};
}
Vec3 value_noise(Vec3 p, u32 seed) noexcept {
    const f32 fx = std::floor(p.x), fy = std::floor(p.y), fz = std::floor(p.z);
    const i32 ix = static_cast<i32>(fx), iy = static_cast<i32>(fy), iz = static_cast<i32>(fz);
    auto fade = [](f32 t) { return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f); };
    const f32 u = fade(p.x - fx), v = fade(p.y - fy), w = fade(p.z - fz);
    auto row = [&](i32 y, i32 z) { return Vec3::lerp(corner(ix, y, z, seed), corner(ix + 1, y, z, seed), u); };
    return Vec3::lerp(Vec3::lerp(row(iy, iz), row(iy + 1, iz), v), Vec3::lerp(row(iy, iz + 1), row(iy + 1, iz + 1), v), w);
}

/// Posição 0..1 no trecho [start, end] do eixo.
f32 along(const Op& op, f32 h, f32 value) noexcept {
    const f32 t = h > 1e-6f ? (value + h) / (2.0f * h) : 0.5f;
    const f32 a = std::min(op.start, op.end), b = std::max(op.start, op.end);
    return std::clamp((t - a) / std::max(b - a, 1e-4f), 0.0f, 1.0f);
}
f32 anchor_of(const Op& op) noexcept {
    return op.anchor == kAnchorStart ? 0.0f : op.anchor == kAnchorEnd ? 1.0f : 0.5f;
}

Vec3 apply(const Op& op, Vec3 half, Vec3 q) noexcept {
    const u32 a = op.axis % 3u, b = (a + 1u) % 3u, c = (a + 2u) % 3u;
    const f32 h = comp(half, a);
    Vec3 r = q;
    switch (static_cast<Kind>(op.kind)) {
        case Kind::Twist: {
            const f32 t = op.angle * (along(op, h, comp(q, a)) - anchor_of(op));
            const f32 cs = std::cos(t), sn = std::sin(t);
            const f32 x = comp(q, b), y = comp(q, c);
            comp(r, b) = cs * x - sn * y;
            comp(r, c) = sn * x + cs * y;
            break;
        }
        case Kind::Bend: {
            // Arco de raio 1/k no plano (eixo, direção); fora do trecho a
            // malha segue reta pela tangente da ponta.
            const f32 lo = std::min(op.start, op.end), hi = std::max(op.start, op.end);
            const f32 length = std::max((hi - lo) * 2.0f * h, 1e-4f);
            const f32 origin = -h + (lo + (hi - lo) * anchor_of(op)) * 2.0f * h;
            const f32 k = op.angle / length;
            if (std::fabs(k) < 1e-6f) break;
            const f32 cd = std::cos(op.direction), sd = std::sin(op.direction);
            const f32 up = comp(q, b) * cd + comp(q, c) * sd, side = -comp(q, b) * sd + comp(q, c) * cd;
            const f32 s = comp(q, a) - origin;
            const f32 s0 = -anchor_of(op) * length;
            const f32 inside = std::clamp(s, s0, s0 + length), extra = s - inside;
            const f32 theta = k * inside, ct = std::cos(theta), st = std::sin(theta), radius = 1.0f / k;
            const f32 along2 = st * (radius - up) + ct * extra;
            const f32 up2 = radius - ct * (radius - up) + st * extra;
            comp(r, a) = origin + along2;
            comp(r, b) = up2 * cd - side * sd;
            comp(r, c) = up2 * sd + side * cd;
            break;
        }
        case Kind::Taper: {
            // 100% = a ponta fecha; negativo = a ponta abre.
            const f32 s = 1.0f - op.strength * along(op, h, comp(q, a));
            comp(r, b) = comp(q, b) * s;
            comp(r, c) = comp(q, c) * s;
            break;
        }
        case Kind::Stretch: {
            const f32 s = std::max(0.05f, 1.0f + op.strength);
            const f32 side = 1.0f / std::sqrt(s);   // o volume fica igual
            const f32 origin = h * (2.0f * anchor_of(op) - 1.0f);
            comp(r, a) = origin + (comp(q, a) - origin) * s;
            comp(r, b) = comp(q, b) * side;
            comp(r, c) = comp(q, c) * side;
            break;
        }
        case Kind::Wave: {
            const f32 amplitude = op.strength * 0.25f;
            const f32 distance = op.shape == 1 ? std::sqrt(comp(q, b) * comp(q, b) + comp(q, c) * comp(q, c)) : comp(q, a);
            const f32 cycles = distance / std::max(op.size, 0.02f) - op.phase;
            const f32 d = amplitude * std::sin(kTau * (cycles - std::floor(cycles)));
            if (op.shape == 1) comp(r, a) += d;
            else {
                comp(r, b) += d * std::cos(op.direction);
                comp(r, c) += d * std::sin(op.direction);
            }
            break;
        }
        case Kind::Noise: {
            const f32 f = 1.0f / std::max(op.size, 0.02f);
            const Vec3 drift{op.phase * 0.71f, op.phase, op.phase * -0.53f};
            const Vec3 n = value_noise(q * f + drift, op.seed) * 0.7f + value_noise(q * (f * 2.03f) - drift, op.seed + 101u) * 0.3f;
            r = q + n * (op.strength * 0.25f);
            break;
        }
        case Kind::Sphere: {
            const f32 l = q.length();
            if (l > 1e-6f) r = q + (q * (0.5f / l) - q) * op.strength;
            break;
        }
        default: break;
    }
    return op.mix == 1.0f ? r : q + (r - q) * op.mix;
}

bool neutral(const Op& op) noexcept {
    if (op.mix == 0.0f) return true;
    const Kind k = static_cast<Kind>(op.kind);
    return k == Kind::Twist || k == Kind::Bend ? op.angle == 0.0f : op.strength == 0.0f;
}

Op read(const Layer& layer, const EffectInstance& effect, f64 localFrames, f64 fps) noexcept {
    const ParameterRegistry& reg = parameters();
    auto at = [&](u32 i) { return evaluate_param_f(layer.tracks, effect, i, reg.at(i), localFrames); };
    Op op;
    op.kind = std::min(at(kType).as_enum(), static_cast<u32>(Kind::Count) - 1u);
    op.axis = std::min(at(kAxis).as_enum(), 2u);
    op.anchor = std::min(at(kAnchor).as_enum(), 2u);
    op.shape = std::min(at(kWaveShape).as_enum(), 1u);
    op.seed = static_cast<u32>(std::clamp(at(kSeed).as_int(), 0, 9999));
    op.angle = finite_or(at(kAngle).as_float(), 0.0f) * kDeg2Rad;
    op.strength = finite_or(at(kStrength).as_float(), 0.0f) * 0.01f;
    op.direction = finite_or(at(kDirection).as_float(), 0.0f) * kDeg2Rad;
    op.start = finite_or(at(kStart).as_float(), 0.0f) * 0.01f;
    op.end = finite_or(at(kEnd).as_float(), 100.0f) * 0.01f;
    op.size = finite_or(at(kSize).as_float(), 50.0f) * 0.01f;
    op.mix = std::clamp(finite_or(at(kMix).as_float(), 100.0f) * 0.01f, 0.0f, 1.0f);
    const f64 rate = fps > 0.0 && std::isfinite(fps) ? fps : 30.0;
    const f64 cycles = static_cast<f64>(finite_or(at(kPhase).as_float(), 0.0f)) / 360.0
                     + static_cast<f64>(finite_or(at(kSpeed).as_float(), 0.0f)) * localFrames / rate;
    const Kind k = static_cast<Kind>(op.kind);
    // Só a parte fracionária da onda: horas de timeline não perdem precisão.
    if (k == Kind::Wave) op.phase = static_cast<f32>(cycles - std::floor(cycles));
    else if (k == Kind::Noise) op.phase = static_cast<f32>(std::fmod(cycles, 4096.0));
    // O que o tipo não usa fica no padrão: a chave de cache não muda à toa.
    const Op none;
    const bool angular = k == Kind::Twist || k == Kind::Bend;
    if (!angular) op.angle = none.angle;
    if (angular) op.strength = none.strength;
    if (k != Kind::Bend && !(k == Kind::Wave && op.shape == 0)) op.direction = none.direction;
    if (!angular && k != Kind::Stretch) op.anchor = none.anchor;
    if (!angular && k != Kind::Taper) { op.start = none.start; op.end = none.end; }
    if (k != Kind::Wave && k != Kind::Noise) op.size = none.size;
    if (k != Kind::Wave) op.shape = none.shape;
    if (k != Kind::Noise) op.seed = none.seed;
    if (k == Kind::Noise || k == Kind::Sphere) op.axis = none.axis;
    return op;
}

bool is_deform(const EffectInstance& e) noexcept { return e.enabled && e.type == effect_type_id(kKey); }

// --- Subdivisão por comprimento de aresta ------------------------------------
u32 avg_color(u32 a, u32 b) noexcept {
    u32 out = 0;
    for (u32 s = 0; s < 32; s += 8) out |= ((((a >> s) & 0xFFu) + ((b >> s) & 0xFFu) + 1u) / 2u) << s;
    return out;
}
Vec3 unit(Vec3 v, Vec3 fallback) noexcept {
    const f32 l = v.length();
    return l > 1e-8f && std::isfinite(l) ? v / l : fallback;
}

/// Vértice no meio de (a, b): mesma conta para os dois lados da aresta.
u32 midpoint(Primitive& p, u32 a, u32 b) {
    const u32 v = static_cast<u32>(p.positions.size());
    p.positions.push_back((p.positions[a] + p.positions[b]) * 0.5f);
    if (!p.normals.empty()) p.normals.push_back(unit(p.normals[a] + p.normals[b], p.normals[a]));
    if (!p.tangents.empty()) {
        const Vec4 ta = p.tangents[a], tb = p.tangents[b];
        p.tangents.push_back(Vec4{unit(ta.xyz() + tb.xyz(), ta.xyz()), ta.w});
    }
    if (!p.uv0.empty()) p.uv0.push_back((p.uv0[a] + p.uv0[b]) * 0.5f);
    if (!p.uv1.empty()) p.uv1.push_back((p.uv1[a] + p.uv1[b]) * 0.5f);
    if (!p.colors.empty()) p.colors.push_back(avg_color(p.colors[a], p.colors[b]));
    if (p.skinned()) {
        // União das influências, as quatro maiores.
        std::array<std::pair<u16, f32>, 8> all{};
        u32 n = 0;
        for (const u32 src : {a, b}) {
            const Vec4 w = p.weights[src];
            const f32 ws[4]{w.x, w.y, w.z, w.w};
            for (u32 k = 0; k < 4; ++k) {
                if (!(ws[k] > 0.0f)) continue;
                const u16 j = p.joints[static_cast<usize>(src) * 4 + k];
                u32 at = 0;
                while (at < n && all[at].first != j) ++at;
                if (at == n) all[n++] = {j, 0.0f};
                all[at].second += ws[k] * 0.5f;
            }
        }
        std::stable_sort(all.begin(), all.begin() + n, [](const auto& x, const auto& y) { return x.second > y.second; });
        f32 sum = 0.0f;
        for (u32 k = 0; k < std::min(n, 4u); ++k) sum += all[k].second;
        f32 ws[4]{1.0f, 0.0f, 0.0f, 0.0f};
        for (u32 k = 0; k < 4; ++k) {
            p.joints.push_back(k < n ? all[k].first : u16{0});
            ws[k] = k < n && sum > 0.0f ? all[k].second / sum : 0.0f;
        }
        p.weights.push_back(Vec4{ws[0], ws[1], ws[2], ws[3]});
    }
    for (MorphTarget& m : p.morphTargets) {
        if (!m.positions.empty()) m.positions.push_back((m.positions[a] + m.positions[b]) * 0.5f);
        if (!m.normals.empty()) m.normals.push_back((m.normals[a] + m.normals[b]) * 0.5f);
        if (!m.tangents.empty()) m.tangents.push_back((m.tangents[a] + m.tangents[b]) * 0.5f);
    }
    return v;
}

struct Work { Primitive* p; f32 scale; };

bool long_edge(const Work& w, u32 a, u32 b, f32 limit2) noexcept {
    return (w.p->positions[a] - w.p->positions[b]).length_sq() * w.scale * w.scale > limit2;
}

/// Uma passada: toda aresta comprida ganha o ponto do meio (a decisão só olha
/// as pontas, então os dois triângulos vizinhos concordam e nada abre).
/// Falso = passaria do teto; nada muda.
bool split_pass(std::vector<Work>& work, f32 limit, u32 cap, bool& any) {
    const f32 limit2 = limit * limit;
    any = false;
    u64 vertices = 0;
    for (const Work& w : work) {
        u64 marked = 0;
        const auto& idx = w.p->indices;
        for (usize t = 0; t + 2 < idx.size(); t += 3)
            for (u32 k = 0; k < 3; ++k) marked += long_edge(w, idx[t + k], idx[t + (k + 1) % 3], limit2);
        any |= marked > 0;
        // Aresta de borda conta uma vez, a do meio duas: o teto usa o pior caso.
        vertices += w.p->positions.size() + marked;
    }
    if (!any) return true;
    if (vertices > cap) return false;
    for (Work& w : work) {
        Primitive& p = *w.p;
        std::unordered_map<u64, u32> mids;
        std::vector<u32> out;
        out.reserve(p.indices.size() * 2);
        auto mid = [&](u32 a, u32 b) {
            const u64 key = (static_cast<u64>(std::min(a, b)) << 32) | std::max(a, b);
            if (const auto it = mids.find(key); it != mids.end()) return it->second;
            const u32 v = midpoint(p, std::min(a, b), std::max(a, b));
            mids.emplace(key, v);
            return v;
        };
        auto tri = [&](u32 a, u32 b, u32 c) { out.push_back(a); out.push_back(b); out.push_back(c); };
        for (usize t = 0; t + 2 < p.indices.size(); t += 3) {
            u32 v[3]{p.indices[t], p.indices[t + 1], p.indices[t + 2]};
            bool cut[3];
            for (u32 k = 0; k < 3; ++k) cut[k] = long_edge(w, v[k], v[(k + 1) % 3], limit2);
            const u32 n = static_cast<u32>(cut[0]) + cut[1] + cut[2];
            if (n == 0) { tri(v[0], v[1], v[2]); continue; }
            if (n == 3) {
                const u32 a = mid(v[0], v[1]), b = mid(v[1], v[2]), c = mid(v[2], v[0]);
                tri(v[0], a, c); tri(a, v[1], b); tri(c, b, v[2]); tri(a, b, c);
                continue;
            }
            // Gira até a primeira aresta cortada ser a 0 (e, com duas, a
            // inteira ser a 2).
            u32 r = 0;
            while (!(cut[r] && (n == 1 || cut[(r + 1) % 3]))) ++r;
            const u32 x = v[r], y = v[(r + 1) % 3], z = v[(r + 2) % 3];
            const u32 a = mid(x, y);
            if (n == 1) { tri(x, a, z); tri(a, y, z); continue; }
            const u32 b = mid(y, z);
            tri(a, y, b);
            // Quadrilátero x-a-b-z pela diagonal mais curta.
            if ((p.positions[x] - p.positions[b]).length_sq() <= (p.positions[a] - p.positions[z]).length_sq()) {
                tri(x, a, b); tri(x, b, z);
            } else { tri(x, a, z); tri(a, b, z); }
        }
        p.indices.swap(out);
    }
    return true;
}

f32 max_scale(const Mat4& m) noexcept {
    f32 s = 0.0f;
    for (u32 c = 0; c < 3; ++c) s = std::max(s, m.col[c].xyz().length());
    return s;
}

std::shared_ptr<const SceneAsset> build_refined(const std::shared_ptr<const SceneAsset>& source, u32 detail) {
    const SceneAsset& src = *source;
    if (!src.bounds.valid() || src.volumetricCloud) return nullptr;
    const Vec3 ext = src.bounds.extent();
    const f32 size = std::max({ext.x, ext.y, ext.z});
    if (!(size > 0.0f) || !std::isfinite(size)) return nullptr;

    auto out = std::make_shared<SceneAsset>();
    // As imagens são do original: só a posse é repetida, nunca os pixels.
    out->version = src.version; out->sourceName = src.sourceName;
    out->textGlyphLayout = src.textGlyphLayout; out->shapeParts = src.shapeParts;
    out->textUnits = src.textUnits; out->textWords = src.textWords; out->textLines = src.textLines;
    out->textLogicalUnits = src.textLogicalUnits; out->textChars = src.textChars;
    out->nodes = src.nodes; out->roots = src.roots; out->meshes = src.meshes; out->materials = src.materials;
    out->samplers = src.samplers; out->cameras = src.cameras; out->lights = src.lights; out->skins = src.skins;
    out->animations = src.animations; out->bounds = src.bounds; out->stats = src.stats;
    out->images.reserve(src.images.size());
    for (const Image& im : src.images) {
        Image c;
        c.name = im.name; c.uri = im.uri; c.width = im.width; c.height = im.height; c.hasAlpha = im.hasAlpha;
        if (im.sharedRgba) c.sharedRgba = im.sharedRgba;
        else if (!im.rgba.empty()) c.sharedRgba = std::shared_ptr<const std::vector<u8>>(source, &im.rgba);
        out->images.push_back(std::move(c));
    }

    const std::vector<Mat4> rest = src.rest_world_matrices();
    std::vector<f32> scale(out->meshes.size(), 0.0f);
    for (usize n = 0; n < src.nodes.size() && n < rest.size(); ++n) {
        const i32 m = src.nodes[n].mesh;
        if (m >= 0 && static_cast<usize>(m) < scale.size())
            scale[static_cast<usize>(m)] = std::max(scale[static_cast<usize>(m)], max_scale(rest[n]));
    }
    const u32 cap = std::max(3000u, detail == 1 ? vertex_cap() / 3u : vertex_cap());
    u64 vertices = 0;
    for (const Mesh& m : out->meshes) for (const Primitive& p : m.primitives) vertices += p.positions.size();
    if (vertices > cap) {
        const f32 keep = static_cast<f32>(static_cast<f64>(cap) / static_cast<f64>(vertices));
        for (Mesh& m : out->meshes) for (Primitive& p : m.primitives)
            if (p.indices.size() >= 3 * 64 && p.morphTargets.empty()) (void)simplify_primitive(p, keep, 0.02f, false);
    }
    std::vector<Work> work;
    for (usize m = 0; m < out->meshes.size(); ++m)
        for (Primitive& p : out->meshes[m].primitives) {
            p.lods.clear();
            if (scale[m] > 0.0f) work.push_back(Work{&p, scale[m]});
        }
    // Comprimento-alvo da aresta: 1/40 do objeto (fina 1/72, leve 1/20).
    f32 limit = size / (detail == 2 ? 72.0f : detail == 1 ? 20.0f : 40.0f);
    for (u32 pass = 0; pass < 24; ++pass) {
        bool any = false;
        if (!split_pass(work, limit, cap, any)) { limit *= 1.3f; continue; }
        if (!any) break;
    }
    u32 triangles = 0;
    vertices = 0;
    for (const Mesh& m : out->meshes) for (const Primitive& p : m.primitives) {
        vertices += p.positions.size();
        triangles += p.triangle_count();
    }
    out->stats.vertices = static_cast<u32>(vertices);
    out->stats.triangles = triangles;
    return out;
}

struct RefineEntry {
    std::shared_ptr<const SceneAsset> source;
    u64 sourceKey = 0;
    u32 detail = 0, cap = 0;
    Refined value;
    u64 used = 0;
};
struct StreamEntry {
    std::shared_ptr<const SceneAsset> asset;
    const Primitive* prim = nullptr;
    Stack stack;
    Mat4 space;
    std::shared_ptr<const Streams> value;
    u64 bytes = 0, used = 0;
};
std::mutex gMutex;
u64 gClock = 0;
u64 gStreamBytes = 0;
std::vector<RefineEntry>& refined() { static auto* v = new std::vector<RefineEntry>(); return *v; }
std::vector<StreamEntry>& streams() { static auto* v = new std::vector<StreamEntry>(); return *v; }
constexpr usize kRefineEntries = 6;
constexpr u64 kStreamBudget = 24ull * 1024 * 1024;

} // namespace

// =============================================================================
// Parâmetros
// =============================================================================
void declare_parameters(ParameterRegistry& p) {
    constexpr u16 kAnimPct = kParamAnimatable | kParamPercent;
    static const char* const kinds[]{"Torcer", "Curvar", "Afunilar", "Alongar", "Onda", "Ruído", "Esfera"};
    static const char* const axes[]{"X", "Y", "Z"};
    static const char* const anchors[]{"Centro", "Início", "Fim"};
    static const char* const waves[]{"Reta", "Circular"};
    static const char* const details[]{"Automática", "Leve", "Fina"};
    constexpr u32 twist = 1u << 0, bend = 1u << 1, taper = 1u << 2, stretch = 1u << 3, wave = 1u << 4, noise = 1u << 5, sphere = 1u << 6;
    p.add_enum("type", "Deformação", kinds, 7, 0);                                      // 0
    p.add_enum("axis", "Eixo", axes, 3, 1);                                             // 1
    p.add_angle("angle", "Ângulo", 90.0f, -720.0f, 720.0f);                             // 2
    p.typed_range(-36000.0f, 36000.0f);
    p.add_float("strength", "Intensidade", 50.0f, -100.0f, 200.0f, kAnimPct, "%");      // 3
    p.typed_range(-1000.0f, 1000.0f);
    p.add_angle("direction", "Direção", 0.0f, -180.0f, 180.0f);                         // 4
    p.typed_range(-36000.0f, 36000.0f);
    p.add_enum("anchor", "Ponto fixo", anchors, 3, 0);                                  // 5
    p.add_float("start", "Início do trecho", 0.0f, 0.0f, 100.0f, kAnimPct, "%");        // 6
    p.add_float("end", "Fim do trecho", 100.0f, 0.0f, 100.0f, kAnimPct, "%");           // 7
    p.add_float("size", "Tamanho", 50.0f, 5.0f, 200.0f, kAnimPct, "%");                 // 8
    p.typed_range(2.0f, 1000.0f);
    p.add_angle("phase", "Fase", 0.0f);                                                 // 9
    p.add_float("speed", "Velocidade", 0.5f, -3.0f, 3.0f, kParamNone, "/s");            // 10
    p.typed_range(-60.0f, 60.0f);
    p.add_enum("wave_shape", "Forma da onda", waves, 2, 0);                             // 11
    p.add_int("seed", "Semente", 1, 0, 9999, kParamNone);                               // 12
    p.add_float("mix", "Mistura", 100.0f, 0.0f, 100.0f, kAnimPct, "%");                 // 13
    p.add_enum("mesh_detail", "Detalhe da malha", details, 3, 0);                       // 14
    p.set_enabled_by(kAxis, kType, twist | bend | taper | stretch | wave);
    p.set_enabled_by(kAngle, kType, twist | bend);
    p.set_enabled_by(kStrength, kType, taper | stretch | wave | noise | sphere);
    p.set_enabled_by(kDirection, kType, bend | wave);
    p.set_enabled_by(kAnchor, kType, twist | bend | stretch);
    p.set_enabled_by(kStart, kType, twist | bend | taper);
    p.set_enabled_by(kEnd, kType, twist | bend | taper);
    p.set_enabled_by(kSize, kType, wave | noise);
    p.set_enabled_by(kPhase, kType, wave | noise);
    p.set_enabled_by(kSpeed, kType, wave | noise);
    p.set_enabled_by(kWaveShape, kType, wave);
    p.set_enabled_by(kSeed, kType, noise);
    p.add_section("deform_range", "Trecho", {kDirection, kAnchor, kStart, kEnd});
    p.add_section("deform_motion", "Onda e ruído", {kSize, kPhase, kSpeed, kWaveShape, kSeed});
    p.add_section("deform_mesh", "Malha", {kMeshDetail}, kInvalidIndex, false);
}

const ParameterRegistry& parameters() {
    static const ParameterRegistry* reg = [] {
        auto* r = new ParameterRegistry();
        declare_parameters(*r);
        return r;
    }();
    return *reg;
}

void set_device_tier(DeviceTier tier) noexcept { gTier.store(static_cast<u8>(tier), std::memory_order_relaxed); }
u32 vertex_cap_for(DeviceTier tier) noexcept {
    switch (tier) {
        case DeviceTier::Low: return 12000;
        case DeviceTier::Mid: return 25000;
        case DeviceTier::High: return 50000;
        default: return 90000;
    }
}
u32 vertex_cap() noexcept { return vertex_cap_for(static_cast<DeviceTier>(gTier.load(std::memory_order_relaxed))); }

// =============================================================================
// Avaliação
// =============================================================================
bool active(const Layer& layer) noexcept {
    return std::any_of(layer.effects.begin(), layer.effects.end(), is_deform);
}

bool animated(const Layer& layer) noexcept {
    const ParameterRegistry& reg = parameters();
    for (const EffectInstance& e : layer.effects) {
        if (!is_deform(e)) continue;
        for (u32 i = 0; i < kParamCount; ++i)
            if (const Track* t = layer.tracks.find(TrackProperty::EffectParam, e.id, param_track_key(i, 0)); t && t->driven())
                return true;
        if (neutral(read(layer, e, 0.0, 30.0))) continue;   // sem trilha e sem força: nunca mexe
        const auto constant = [&](u32 i) { return evaluate_param_f(layer.tracks, e, i, reg.at(i), 0.0); };
        const u32 kind = constant(kType).as_enum();
        if ((kind == static_cast<u32>(Kind::Wave) || kind == static_cast<u32>(Kind::Noise))
            && constant(kSpeed).as_float() != 0.0f) return true;
    }
    return false;
}

std::shared_ptr<const Stack> evaluate(const Layer& layer, f64 localFrames, f64 fps) {
    std::shared_ptr<Stack> stack;
    for (const EffectInstance& e : layer.effects) {
        if (!is_deform(e)) continue;
        const Op op = read(layer, e, localFrames, fps);
        if (neutral(op)) continue;
        if (!stack) stack = std::make_shared<Stack>();
        stack->ops.push_back(op);
        if (stack->ops.size() >= kMaxOps) break;
    }
    return stack;
}

u32 mesh_detail(const Layer& layer) noexcept {
    // Fina vence; "Leve" só quando nenhum outro pediu mais.
    bool automatic = false, light = false;
    for (const EffectInstance& e : layer.effects) {
        if (!is_deform(e)) continue;
        const u32 d = evaluate_param_f(layer.tracks, e, kMeshDetail, parameters().at(kMeshDetail), 0.0).as_enum();
        if (d == 2) return 2;
        (d == 1 ? light : automatic) = true;
    }
    return light && !automatic ? 1u : 0u;
}

Vec3 deform_point(const Stack& stack, Vec3 half, Vec3 q) noexcept {
    for (const Op& op : stack.ops) q = apply(op, half, q);
    return q;
}

// =============================================================================
// Malha preparada (com cache)
// =============================================================================
Refined refine(const std::shared_ptr<const SceneAsset>& source, u64 sourceKey, u32 detail) {
    if (!source) return {};
    detail = std::min(detail, 2u);
    std::lock_guard<std::mutex> lock(gMutex);
    const u32 cap = vertex_cap();
    for (RefineEntry& e : refined())
        if (e.source == source && e.sourceKey == sourceKey && e.detail == detail && e.cap == cap) {
            e.used = ++gClock;
            return e.value;
        }
    Refined value;
    value.asset = build_refined(source, detail);
    value.key = mix64(sourceKey ^ 0xDEF03D3Dull ^ (static_cast<u64>(detail) << 40) ^ (static_cast<u64>(cap) << 44));
    if (refined().size() >= kRefineEntries)
        refined().erase(std::min_element(refined().begin(), refined().end(),
                                         [](const auto& a, const auto& b) { return a.used < b.used; }));
    refined().push_back(RefineEntry{source, sourceKey, detail, cap, value, ++gClock});
    return value;
}

void clear_cache() noexcept {
    std::vector<RefineEntry> a;
    std::vector<StreamEntry> b;
    std::lock_guard<std::mutex> lock(gMutex);
    a.swap(refined());
    b.swap(streams());
    gStreamBytes = 0;
}

// =============================================================================
// Vértices do quadro
// =============================================================================
Aabb reference_box(const SceneAsset& asset, bool skinned) noexcept {
    if (!skinned) return asset.bounds;
    Aabb box;
    for (const Node& n : asset.nodes)
        if (n.inScene && n.skin >= 0 && n.mesh >= 0 && static_cast<usize>(n.mesh) < asset.meshes.size())
            box.add(asset.meshes[static_cast<usize>(n.mesh)].bounds);
    return box;
}

bool deform_primitive(const Primitive& p, const Stack& stack, const Mat4& space, const Aabb& box,
                      const Vec3* basePositions, const Vec3* baseNormals, Streams& out) {
    if (!box.valid()) return false;
    const Vec3 ext = box.extent();
    const f32 size = std::max({ext.x, ext.y, ext.z});
    if (!(size > 0.0f) || !std::isfinite(size)) return false;
    const Vec3 half = ext * (0.5f / size);
    const Mat4 into = Mat4::scale(Vec3{1.0f / size}) * Mat4::translation(-box.center()) * space;
    Mat4 back;
    if (!world::invert(into, back)) return false;
    auto linear = [](const Mat4& m, Vec3 v) {
        return Vec3{m.col[0].x * v.x + m.col[1].x * v.y + m.col[2].x * v.z,
                    m.col[0].y * v.x + m.col[1].y * v.y + m.col[2].y * v.z,
                    m.col[0].z * v.x + m.col[1].z * v.y + m.col[2].z * v.z};
    };
    auto point = [&](const Mat4& m, Vec3 v) { return linear(m, v) + m.col[3].xyz(); };
    const usize nv = p.positions.size();
    out.positions.resize(nv);
    out.normals.resize(nv);
    out.tangents.resize(nv);
    out.bounds = Aabb{};
    constexpr f32 e = 1.0f / 512.0f;
    for (usize v = 0; v < nv; ++v) {
        const Vec3 pos = basePositions ? basePositions[v] : p.positions[v];
        const Vec3 n = unit(baseNormals ? baseNormals[v] : v < p.normals.size() ? p.normals[v] : Vec3{0, 0, 1}, Vec3{0, 0, 1});
        const Vec4 tan = v < p.tangents.size() ? p.tangents[v] : Vec4{1, 0, 0, 1};
        // Base no plano da superfície (a tangente do arquivo pode não ser
        // perpendicular à normal depois do morph).
        Vec3 t = tan.xyz() - n * n.dot(tan.xyz());
        if (t.length_sq() < 1e-10f) t = (std::fabs(n.x) < 0.8f ? Vec3{1, 0, 0} : Vec3{0, 1, 0}).cross(n);
        t = t.normalized();
        const Vec3 b = n.cross(t);
        const Vec3 q = point(into, pos);
        const Vec3 tq = linear(into, t), bq = linear(into, b);
        const f32 tl = std::max(tq.length(), 1e-12f), bl = std::max(bq.length(), 1e-12f);
        const Vec3 d0 = deform_point(stack, half, q);
        const Vec3 dt = deform_point(stack, half, q + tq * (e / tl)) - d0;
        const Vec3 db = deform_point(stack, half, q + bq * (e / bl)) - d0;
        const Vec3 np = point(back, d0);
        const Vec3 nt = linear(back, dt), nb = linear(back, db);
        const Vec3 position = std::isfinite(np.length_sq()) ? np : pos;
        out.positions[v] = position;
        out.bounds.add(position);
        out.normals[v] = unit(nt.normalized().cross(nb.normalized()), n);
        out.tangents[v] = Vec4{unit(nt, t), tan.w};
    }
    return true;
}

std::shared_ptr<const Streams> cached_streams(const std::shared_ptr<const SceneAsset>& asset, const Primitive& p,
                                              const Stack& stack, const Mat4& space, const Aabb& box) {
    {
        std::lock_guard<std::mutex> lock(gMutex);
        for (StreamEntry& s : streams())
            if (s.prim == &p && s.asset == asset && std::memcmp(s.space.col, space.col, sizeof(space.col)) == 0 && s.stack == stack) {
                s.used = ++gClock;
                return s.value;
            }
    }
    auto made = std::make_shared<Streams>();
    if (!deform_primitive(p, stack, space, box, nullptr, nullptr, *made)) return nullptr;
    const u64 bytes = made->positions.size() * (2 * sizeof(Vec3) + sizeof(Vec4));
    std::lock_guard<std::mutex> lock(gMutex);
    if (bytes > kStreamBudget) return made;
    while (!streams().empty() && gStreamBytes + bytes > kStreamBudget) {
        const auto oldest = std::min_element(streams().begin(), streams().end(),
                                             [](const auto& a, const auto& b) { return a.used < b.used; });
        gStreamBytes -= oldest->bytes;
        streams().erase(oldest);
    }
    streams().push_back(StreamEntry{asset, &p, stack, space, made, bytes, ++gClock});
    gStreamBytes += bytes;
    return made;
}

} // namespace aurea::scene3d::deform3d
