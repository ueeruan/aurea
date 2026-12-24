// =============================================================================
//  Aurea / scene3d / Physics3D.cpp — "Queda com física" (ver Physics3D.hpp).
//  Unidade interna: 1 u = 100 px. Y para baixo, como no mundo do AUREA.
// =============================================================================
#include "aurea/scene3d/Physics3D.hpp"

#include "aurea/effects/EffectRegistry.hpp"
#include "aurea/effects/Parameter.hpp"
#include "aurea/effects/ShakeMotion.hpp"
#include "aurea/platform/DevicePolicy.hpp"
#include "aurea/scene3d/SceneAsset.hpp"
#include "aurea/timeline/Composition.hpp"
#include "aurea/timeline/Layer.hpp"
#include "aurea/timeline/LayerWorld.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <mutex>
#include <unordered_map>

namespace aurea::scene3d::physics3d {
namespace {

constexpr f32 kUnit = 0.01f;            // px → u
constexpr f32 kStep = 1.0f / kStepsPerSecond;
constexpr u32 kSubsteps = 4;
constexpr f32 kMargin = 0.04f;          // contato especulativo (u)
constexpr f32 kSlop = 0.005f;
constexpr f32 kMaxSpeed = 150.0f;       // u/s
constexpr u32 kMaxSteps = static_cast<u32>(kStepsPerSecond) * kMaxSeconds;

std::atomic<u8> gTier{static_cast<u8>(DeviceTier::Ultra)};

f32 finite_or(f32 v, f32 fallback) noexcept { return std::isfinite(v) ? v : fallback; }

struct Basis {
    Vec3 c[3];
    explicit Basis(Quat q) noexcept {
        const Mat4 m = Mat4::from_quat(q);
        for (u32 i = 0; i < 3; ++i) c[i] = m.col[i].xyz();
    }
    [[nodiscard]] Vec3 to_world(Vec3 v) const noexcept { return c[0] * v.x + c[1] * v.y + c[2] * v.z; }
    [[nodiscard]] Vec3 to_local(Vec3 v) const noexcept { return Vec3{c[0].dot(v), c[1].dot(v), c[2].dot(v)}; }
};
Quat conjugate(Quat q) noexcept { return Quat{-q.x, -q.y, -q.z, q.w}; }
f32 at(const Vec3& v, u32 i) noexcept { return i == 0 ? v.x : i == 1 ? v.y : v.z; }

struct Body {
    Vec3 x{}, v{}, w{}, h{};
    Quat q = Quat::identity();
    f32 radius = 0.0f;       ///< esfera; na caixa, o da esfera que a contém
    f32 im = 1.0f;
    Vec3 ii{1, 1, 1};        ///< inércia inversa nos eixos do corpo
    bool sphere = false;
};

struct Contact {
    Vec3 pa{}, pb{};         ///< âncoras no corpo (locais); A fixo = no mundo
    f32 sep = 0.0f, adjust = 0.0f;
    f32 pn = 0.0f, p1 = 0.0f, p2 = 0.0f, top = 0.0f;
    f32 mn = 0.0f, m1 = 0.0f, m2 = 0.0f, approach = 0.0f;
};
struct Manifold {
    i32 a = -1, b = -1;      ///< a = −1: chão ou parede
    u32 key = 0;             ///< par (ou plano) para reaproveitar impulsos
    Vec3 n{}, t1{}, t2{};    ///< n: de A para B
    u32 count = 0;
    std::array<Contact, 8> c{};
};
struct Hit { Vec3 pa, pb; f32 sep; };   ///< pontos no mundo

/// Fica com 4 pontos: o mais fundo, o mais longe dele e os dois que abrem mais
/// área (ordem fixa: o resultado não depende de endereço nem de hash).
void reduce(std::vector<Hit>& hits, Vec3 n) {
    if (hits.size() <= 4) return;
    std::array<Hit, 4> keep;
    auto take = [&](auto score) {
        usize best = 0;
        f32 top = -1e30f;
        for (usize i = 0; i < hits.size(); ++i) if (const f32 s = score(hits[i]); s > top) { top = s; best = i; }
        const Hit h = hits[best];
        hits.erase(hits.begin() + static_cast<std::ptrdiff_t>(best));
        return h;
    };
    keep[0] = take([](const Hit& h) { return -h.sep; });
    keep[1] = take([&](const Hit& h) { return (h.pb - keep[0].pb).length_sq(); });
    const Vec3 edge = keep[1].pb - keep[0].pb;
    keep[2] = take([&](const Hit& h) { return edge.cross(h.pb - keep[0].pb).dot(n); });
    keep[3] = take([&](const Hit& h) { return -edge.cross(h.pb - keep[0].pb).dot(n); });
    hits.assign(keep.begin(), keep.end());
}

bool sphere_box(const Body& s, const Body& b, f32 margin, Vec3& n, Hit& hit) noexcept {   // n: caixa → esfera
    const Basis r(b.q);
    const Vec3 local = r.to_local(s.x - b.x);
    Vec3 inner{std::clamp(local.x, -b.h.x, b.h.x), std::clamp(local.y, -b.h.y, b.h.y), std::clamp(local.z, -b.h.z, b.h.z)};
    Vec3 d = local - inner;
    f32 dist = d.length();
    if (dist > s.radius + margin) return false;
    if (dist > 1e-5f) n = r.to_world(d / dist);
    else {
        // Centro dentro da caixa: sai pela face mais perto.
        u32 axis = 0;
        f32 best = 1e30f;
        for (u32 i = 0; i < 3; ++i) if (const f32 g = at(b.h, i) - std::fabs(at(local, i)); g < best) { best = g; axis = i; }
        const f32 side = at(local, axis) < 0.0f ? -1.0f : 1.0f;
        n = r.c[axis] * side;
        inner = local;
        (axis == 0 ? inner.x : axis == 1 ? inner.y : inner.z) = at(b.h, axis) * side;
        dist = -best;
    }
    hit = Hit{b.x + r.to_world(inner), s.x - n * s.radius, dist - s.radius};
    return true;
}

/// Caixa × caixa: 15 eixos separadores; n sai de A para B.
bool box_box(const Body& a, const Body& b, f32 margin, Vec3& n, std::vector<Hit>& hits) {
    const Basis ra(a.q), rb(b.q);
    const Vec3 d = b.x - a.x;
    f32 R[3][3], A[3][3];
    for (u32 i = 0; i < 3; ++i) for (u32 j = 0; j < 3; ++j) { R[i][j] = ra.c[i].dot(rb.c[j]); A[i][j] = std::fabs(R[i][j]) + 1e-6f; }
    f32 best = -1e30f;
    u32 kind = 0;
    for (u32 i = 0; i < 3; ++i) {
        const f32 dist = d.dot(ra.c[i]);
        const f32 s = std::fabs(dist) - (at(a.h, i) + b.h.x * A[i][0] + b.h.y * A[i][1] + b.h.z * A[i][2]);
        if (s > margin) return false;
        if (s > best + (i ? 1e-4f : 0.0f)) { best = s; kind = i; n = dist < 0.0f ? -ra.c[i] : ra.c[i]; }
    }
    for (u32 j = 0; j < 3; ++j) {
        const f32 dist = d.dot(rb.c[j]);
        const f32 s = std::fabs(dist) - (at(b.h, j) + a.h.x * A[0][j] + a.h.y * A[1][j] + a.h.z * A[2][j]);
        if (s > margin) return false;
        if (s > best + 1e-3f) { best = s; kind = 3 + j; n = dist < 0.0f ? -rb.c[j] : rb.c[j]; }
    }
    for (u32 i = 0; i < 3; ++i) for (u32 j = 0; j < 3; ++j) {
        Vec3 axis = ra.c[i].cross(rb.c[j]);
        const f32 l = axis.length();
        if (l < 1e-3f) continue;
        axis = axis / l;
        const f32 dist = d.dot(axis);
        f32 reach = 0.0f;
        for (u32 k = 0; k < 3; ++k) reach += at(a.h, k) * std::fabs(ra.c[k].dot(axis)) + at(b.h, k) * std::fabs(rb.c[k].dot(axis));
        const f32 s = std::fabs(dist) - reach;
        if (s > margin) return false;
        // A face ganha no empate: dá mais pontos de apoio e a pilha não treme.
        if (s > best * 0.95f + 0.01f) { best = s; kind = 6 + i * 3 + j; n = dist < 0.0f ? -axis : axis; }
    }
    if (kind >= 6) {
        const u32 i = (kind - 6) / 3, j = (kind - 6) % 3;
        // Aresta de apoio de cada caixa, na direção do contato.
        Vec3 pa = a.x, pb = b.x;
        for (u32 k = 0; k < 3; ++k) {
            if (k != i) pa += ra.c[k] * (n.dot(ra.c[k]) > 0.0f ? at(a.h, k) : -at(a.h, k));
            if (k != j) pb += rb.c[k] * (n.dot(rb.c[k]) > 0.0f ? -at(b.h, k) : at(b.h, k));
        }
        const Vec3 u = ra.c[i], v = rb.c[j], w = pa - pb;
        const f32 uv = u.dot(v), den = std::max(1.0f - uv * uv, 1e-6f);
        const f32 s = std::clamp((uv * v.dot(w) - u.dot(w)) / den, -at(a.h, i), at(a.h, i));
        const f32 t = std::clamp((v.dot(w) - uv * u.dot(w)) / den, -at(b.h, j), at(b.h, j));
        hits.push_back(Hit{pa + u * s, pb + v * t, best});
        return true;
    }
    // Face de referência × face incidente recortada pelos lados.
    const bool onA = kind < 3;
    const Body& ref = onA ? a : b;
    const Body& inc = onA ? b : a;
    const Basis& rr = onA ? ra : rb;
    const Basis& ri = onA ? rb : ra;
    const u32 axis = kind % 3;
    const Vec3 rn = onA ? n : -n;   // para fora da referência
    u32 ia = 0;
    f32 most = -1.0f;
    for (u32 k = 0; k < 3; ++k) if (const f32 p = std::fabs(ri.c[k].dot(rn)); p > most + 1e-5f) { most = p; ia = k; }
    const f32 side = ri.c[ia].dot(rn) > 0.0f ? -1.0f : 1.0f;
    const u32 i1 = (ia + 1) % 3, i2 = (ia + 2) % 3;
    const Vec3 ic = inc.x + ri.c[ia] * (side * at(inc.h, ia));
    std::array<Vec3, 16> poly, next;
    u32 count = 4;
    const Vec3 e1 = ri.c[i1] * at(inc.h, i1), e2 = ri.c[i2] * at(inc.h, i2);
    poly[0] = ic + e1 + e2; poly[1] = ic - e1 + e2; poly[2] = ic - e1 - e2; poly[3] = ic + e1 - e2;
    for (u32 s = 1; s <= 2; ++s) for (const f32 dir : {1.0f, -1.0f}) {
        const u32 k = (axis + s) % 3;
        const Vec3 pn = rr.c[k] * dir;
        const f32 limit = pn.dot(ref.x) + at(ref.h, k);
        u32 m = 0;
        for (u32 v = 0; v < count; ++v) {
            const Vec3 p = poly[v], q = poly[(v + 1) % count];
            const f32 dp = pn.dot(p) - limit, dq = pn.dot(q) - limit;
            if (dp <= 0.0f && m < next.size()) next[m++] = p;
            if (dp * dq < 0.0f && m < next.size()) next[m++] = p + (q - p) * (dp / (dp - dq));
        }
        count = m;
        std::swap(poly, next);
        if (!count) return false;
    }
    const f32 face = rn.dot(ref.x) + at(ref.h, axis);
    for (u32 v = 0; v < count; ++v) {
        const f32 s = rn.dot(poly[v]) - face;
        if (s > margin) continue;
        const Vec3 onRef = poly[v] - rn * s;
        hits.push_back(onA ? Hit{onRef, poly[v], s} : Hit{poly[v], onRef, s});
    }
    reduce(hits, n);
    return !hits.empty();
}

} // namespace

bool BodyDesc::operator==(const BodyDesc& o) const noexcept {
    return center == o.center && half == o.half && sphere == o.sphere && rotation.x == o.rotation.x
        && rotation.y == o.rotation.y && rotation.z == o.rotation.z && rotation.w == o.rotation.w;
}
bool Settings::operator==(const Settings& o) const noexcept {
    return gravity == o.gravity && bounce == o.bounce && friction == o.friction && floor == o.floor && floorY == o.floorY
        && walls == o.walls && wallCenter == o.wallCenter && push == o.push && pushRandom == o.pushRandom
        && spin == o.spin && seed == o.seed;
}

// =============================================================================
// Simulação
// =============================================================================
struct Simulation::Impl {
    std::vector<BodyDesc> start;
    Settings set;
    std::vector<Body> bodies;
    std::vector<Pose> frames;      ///< passo × corpo (px)
    u32 steps = 0;                 ///< passos gravados depois do 0
    u32 quiet = 0;
    std::vector<u8> touching;
    bool done = false;
    std::vector<Manifold> manifolds;
    std::unordered_map<u64, Manifold> previous;
    std::vector<Hit> hits;
    std::vector<u32> order;

    void record() {
        for (const Body& b : bodies) frames.push_back(Pose{b.x / kUnit, b.q});
    }

    void init() {
        f32 largest = 1e-6f;
        bodies.resize(start.size());
        for (usize i = 0; i < start.size(); ++i) {
            Body& b = bodies[i];
            const BodyDesc& d = start[i];
            b.x = d.center * kUnit;
            b.q = d.rotation.normalized();
            b.h = Vec3{std::max(d.half.x * kUnit, 0.02f), std::max(d.half.y * kUnit, 0.02f), std::max(d.half.z * kUnit, 0.02f)};
            b.sphere = d.sphere != 0;
            if (b.sphere) { b.radius = std::max({b.h.x, b.h.y, b.h.z}); b.h = Vec3{b.radius, b.radius, b.radius}; }
            else b.radius = b.h.length();
            largest = std::max(largest, b.h.x * b.h.y * b.h.z);
        }
        for (usize i = 0; i < bodies.size(); ++i) {
            Body& b = bodies[i];
            // Razão de massas limitada: um grão sob um bloco não afunda.
            const f32 mass = std::max(b.h.x * b.h.y * b.h.z / largest, 0.02f);
            b.im = 1.0f / mass;
            if (b.sphere) b.ii = Vec3{1, 1, 1} * (2.5f / (mass * b.radius * b.radius));
            else {
                const Vec3 s{b.h.x * b.h.x, b.h.y * b.h.y, b.h.z * b.h.z};
                b.ii = Vec3{3.0f / (mass * (s.y + s.z)), 3.0f / (mass * (s.x + s.z)), 3.0f / (mass * (s.x + s.y))};
            }
            auto r = [&](u32 channel) { return shake::random(set.seed, static_cast<i64>(i), channel); };
            b.v = (set.push + Vec3{r(20), r(21), r(22)} * set.pushRandom) * kUnit;
            b.w = Vec3{r(23), r(24), r(25)} * set.spin;
        }
        frames.reserve(bodies.size() * 180);
        record();
    }

    [[nodiscard]] Vec3 angular(const Body& b, const Basis& r, Vec3 torque) const noexcept {
        const Vec3 l = r.to_local(torque);
        return r.to_world(Vec3{l.x * b.ii.x, l.y * b.ii.y, l.z * b.ii.z});
    }

    void add(i32 a, i32 b, u32 key, Vec3 n) {
        if (hits.empty()) return;
        Manifold m;
        m.a = a; m.b = b; m.key = key; m.n = n;
        m.t1 = (std::fabs(n.x) < 0.7f ? Vec3{1, 0, 0} : Vec3{0, 0, 1}).cross(n).normalized();
        m.t2 = n.cross(m.t1);
        const Body& B = bodies[static_cast<usize>(b)];
        const Basis rb(B.q);
        const Body* A = a >= 0 ? &bodies[static_cast<usize>(a)] : nullptr;
        const Basis ra(A ? A->q : Quat::identity());
        const auto old = previous.find((static_cast<u64>(static_cast<u32>(a + 8)) << 40) | (static_cast<u64>(key) << 32) | static_cast<u32>(b));
        for (const Hit& h : hits) {
            if (m.count >= m.c.size()) break;
            Contact& c = m.c[m.count++];
            c.pa = A ? ra.to_local(h.pa - A->x) : h.pa;
            c.pb = rb.to_local(h.pb - B.x);
            c.sep = h.sep;
            c.adjust = h.sep - (h.pb - h.pa).dot(n);
            if (old != previous.end()) {
                // Impulso do passo anterior: o ponto mais perto na mesma caixa.
                for (u32 k = 0; k < old->second.count; ++k) {
                    const Contact& o = old->second.c[k];
                    if ((o.pb - c.pb).length_sq() < 0.0025f) { c.pn = o.pn; c.p1 = o.p1; c.p2 = o.p2; break; }
                }
            }
            const Vec3 ba = h.pa - (A ? A->x : h.pa), bb = h.pb - B.x;
            auto mass = [&](Vec3 dir) {
                f32 k = B.im + angular(B, rb, bb.cross(dir)).cross(bb).dot(dir);
                if (A) k += A->im + angular(*A, ra, ba.cross(dir)).cross(ba).dot(dir);
                return k > 0.0f ? 1.0f / k : 0.0f;
            };
            c.mn = mass(m.n); c.m1 = mass(m.t1); c.m2 = mass(m.t2);
            const Vec3 va = A ? A->v + A->w.cross(ba) : Vec3{};
            c.approach = (B.v + B.w.cross(bb) - va).dot(n);
        }
        manifolds.push_back(m);
    }

    void plane(u32 i, u32 key, Vec3 n, Vec3 origin) {
        const Body& b = bodies[i];
        const f32 margin = kMargin + std::max(0.0f, -b.v.dot(n)) * kStep;
        const f32 center = (b.x - origin).dot(n);
        if (center > b.radius + margin) return;
        hits.clear();
        if (b.sphere) {
            const f32 s = center - b.radius;
            if (s < margin) hits.push_back(Hit{b.x - n * center, b.x - n * b.radius, s});
        } else {
            const Basis r(b.q);
            for (u32 k = 0; k < 8; ++k) {
                const Vec3 p = b.x + r.to_world(Vec3{k & 1 ? b.h.x : -b.h.x, k & 2 ? b.h.y : -b.h.y, k & 4 ? b.h.z : -b.h.z});
                const f32 s = (p - origin).dot(n);
                if (s < margin) hits.push_back(Hit{p - n * s, p, s});
            }
            reduce(hits, n);
        }
        add(-1, static_cast<i32>(i), key, n);
    }

    void collide() {
        previous.clear();
        for (const Manifold& m : manifolds)
            previous.emplace((static_cast<u64>(static_cast<u32>(m.a + 8)) << 40) | (static_cast<u64>(m.key) << 32) | static_cast<u32>(m.b), m);
        manifolds.clear();
        const u32 n = static_cast<u32>(bodies.size());
        const f32 half = set.walls * 0.5f * kUnit;
        const Vec3 middle = set.wallCenter * kUnit;
        for (u32 i = 0; i < n; ++i) {
            if (set.floor) plane(i, 0, Vec3{0, -1, 0}, Vec3{0, set.floorY * kUnit, 0});
            if (half > 0.0f) {
                plane(i, 1, Vec3{1, 0, 0}, middle - Vec3{half, 0, 0});
                plane(i, 2, Vec3{-1, 0, 0}, middle + Vec3{half, 0, 0});
                plane(i, 3, Vec3{0, 0, 1}, middle - Vec3{0, 0, half});
                plane(i, 4, Vec3{0, 0, -1}, middle + Vec3{0, 0, half});
            }
        }
        // Varredura em X (ordem estável pelo índice).
        order.resize(n);
        for (u32 i = 0; i < n; ++i) order[i] = i;
        auto reach = [&](const Body& b) { return b.radius + kMargin + b.v.length() * kStep; };
        std::stable_sort(order.begin(), order.end(), [&](u32 a, u32 b) {
            return bodies[a].x.x - reach(bodies[a]) < bodies[b].x.x - reach(bodies[b]);
        });
        for (u32 i = 0; i < n; ++i) {
            const Body& first = bodies[order[i]];
            const f32 right = first.x.x + reach(first);
            for (u32 j = i + 1; j < n; ++j) {
                const Body& second = bodies[order[j]];
                if (second.x.x - reach(second) > right) break;
                const f32 r = reach(first) + reach(second);
                if ((first.x - second.x).length_sq() > r * r) continue;
                const u32 ia = std::min(order[i], order[j]), ib = std::max(order[i], order[j]);
                const Body& A = bodies[ia];
                const Body& B = bodies[ib];
                const f32 margin = kMargin + std::min((A.v - B.v).length() * kStep, 0.5f);
                hits.clear();
                Vec3 normal{};
                if (A.sphere && B.sphere) {
                    const Vec3 d = B.x - A.x;
                    const f32 l = d.length();
                    if (l - A.radius - B.radius > margin) continue;
                    normal = l > 1e-5f ? d / l : Vec3{0, -1, 0};
                    hits.push_back(Hit{A.x + normal * A.radius, B.x - normal * B.radius, l - A.radius - B.radius});
                } else if (A.sphere) {
                    Hit h;
                    if (!sphere_box(A, B, margin, normal, h)) continue;   // normal: B → A
                    normal = -normal;
                    hits.push_back(Hit{h.pb, h.pa, h.sep});
                } else if (B.sphere) {
                    Hit h;
                    if (!sphere_box(B, A, margin, normal, h)) continue;
                    hits.push_back(h);
                } else if (!box_box(A, B, margin, normal, hits)) continue;
                add(static_cast<i32>(ia), static_cast<i32>(ib), 5, normal);
            }
        }
    }

    void impulse(Manifold& m, const Basis& ra, const Basis& rb, Vec3 ba, Vec3 bb, Vec3 p) noexcept {
        Body& B = bodies[static_cast<usize>(m.b)];
        B.v += p * B.im;
        B.w += angular(B, rb, bb.cross(p));
        if (m.a >= 0) {
            Body& A = bodies[static_cast<usize>(m.a)];
            A.v += p * -A.im;
            A.w += angular(A, ra, ba.cross(p)) * -1.0f;
        }
    }

    enum class Pass { Warm, Solve, Relax, Bounce };
    void solve(Pass pass, f32 h) {
        for (Manifold& m : manifolds) {
            Body& B = bodies[static_cast<usize>(m.b)];
            Body* A = m.a >= 0 ? &bodies[static_cast<usize>(m.a)] : nullptr;
            const Basis rb(B.q), ra(A ? A->q : Quat::identity());
            // Contato macio (rígido o bastante para não afundar, sem estourar).
            const f32 hertz = A ? 30.0f : 60.0f, omega = 6.2831853f * hertz, zeta = 10.0f;
            const f32 a1 = 2.0f * zeta + h * omega, a2 = h * omega * a1, a3 = 1.0f / (1.0f + a2);
            for (u32 k = 0; k < m.count; ++k) {
                Contact& c = m.c[k];
                const Vec3 bb = rb.to_world(c.pb);
                const Vec3 ba = A ? ra.to_world(c.pa) : Vec3{};
                if (pass == Pass::Warm) {
                    impulse(m, ra, rb, ba, bb, m.n * c.pn + m.t1 * c.p1 + m.t2 * c.p2);
                    continue;
                }
                auto velocity = [&] { return B.v + B.w.cross(bb) - (A ? A->v + A->w.cross(ba) : Vec3{}); };
                if (pass == Pass::Bounce) {
                    if (c.approach > -1.0f || c.top <= 0.0f || set.bounce <= 0.0f) continue;
                    const f32 next = std::max(c.pn - c.mn * (velocity().dot(m.n) + set.bounce * c.approach), 0.0f);
                    const f32 d = next - c.pn;
                    c.pn = next;
                    impulse(m, ra, rb, ba, bb, m.n * d);
                    continue;
                }
                const Vec3 pb = B.x + bb, pa = A ? A->x + ba : c.pa;
                const f32 s = (pb - pa).dot(m.n) + c.adjust;
                f32 bias = 0.0f, massScale = 1.0f, soft = 0.0f;
                if (s > 0.0f) bias = s / h;
                else if (pass == Pass::Solve) {
                    bias = std::max(omega / a1 * std::min(s + kSlop, 0.0f), -4.0f);
                    massScale = a2 * a3;
                    soft = a3;
                }
                {
                    const f32 vn = velocity().dot(m.n);
                    const f32 next = std::max(c.pn - c.mn * massScale * (vn + bias) - soft * c.pn, 0.0f);
                    const f32 d = next - c.pn;
                    c.pn = next;
                    c.top = std::max(c.top, next);
                    impulse(m, ra, rb, ba, bb, m.n * d);
                }
                {
                    const Vec3 v = velocity();
                    f32 n1 = c.p1 - c.m1 * v.dot(m.t1), n2 = c.p2 - c.m2 * v.dot(m.t2);
                    const f32 limit = set.friction * c.pn, l = std::sqrt(n1 * n1 + n2 * n2);
                    if (l > limit) { const f32 k2 = l > 0.0f ? limit / l : 0.0f; n1 *= k2; n2 *= k2; }
                    const f32 d1 = n1 - c.p1, d2 = n2 - c.p2;
                    c.p1 = n1; c.p2 = n2;
                    impulse(m, ra, rb, ba, bb, m.t1 * d1 + m.t2 * d2);
                }
            }
        }
    }

    void step() {
        collide();
        // Bola encostada perde giro mais depressa (senão rolaria até o fim do clipe).
        touching.assign(bodies.size(), 0);
        for (const Manifold& m : manifolds) {
            touching[static_cast<usize>(m.b)] = 1;
            if (m.a >= 0) touching[static_cast<usize>(m.a)] = 1;
        }
        constexpr f32 h = kStep / static_cast<f32>(kSubsteps);
        for (u32 s = 0; s < kSubsteps; ++s) {
            for (Body& b : bodies) {
                b.v.y += set.gravity * kUnit * h;
                b.w = b.w * (1.0f - (b.sphere && touching[static_cast<usize>(&b - bodies.data())] ? 3.0f : 0.6f) * h);
                if (const f32 l = b.v.length(); l > kMaxSpeed) b.v = b.v * (kMaxSpeed / l);
                if (const f32 l = b.w.length(); l > 60.0f) b.w = b.w * (60.0f / l);
            }
            solve(Pass::Warm, h);
            solve(Pass::Solve, h);
            for (Body& b : bodies) {
                b.x += b.v * h;
                const Quat d = Quat{b.w.x, b.w.y, b.w.z, 0.0f} * b.q;
                b.q = Quat{b.q.x + d.x * h * 0.5f, b.q.y + d.y * h * 0.5f, b.q.z + d.z * h * 0.5f, b.q.w + d.w * h * 0.5f}.normalized();
            }
            solve(Pass::Relax, h);
        }
        solve(Pass::Bounce, h);
        bool slow = true;
        for (Body& b : bodies) {
            if (!std::isfinite(b.x.length_sq()) || !std::isfinite(b.v.length_sq()) || !std::isfinite(b.w.length_sq())) {
                const Pose& last = frames[frames.size() - bodies.size() + static_cast<usize>(&b - bodies.data())];
                b.x = last.position * kUnit; b.q = last.rotation; b.v = b.w = Vec3{};
            }
            slow = slow && b.v.length_sq() < 0.0064f && b.w.length_sq() < 0.01f;
        }
        quiet = slow ? quiet + 1 : 0;
        record();
        ++steps;
        done = quiet >= 30 || steps >= kMaxSteps;
    }
};

Simulation::Simulation(std::vector<BodyDesc> bodies, const Settings& settings) : impl_(std::make_unique<Impl>()) {
    impl_->start = std::move(bodies);
    impl_->set = settings;
    impl_->init();
}
Simulation::~Simulation() = default;
bool Simulation::settled() const noexcept { return impl_->done; }
u32 Simulation::recorded_steps() const noexcept { return impl_->steps; }
u32 Simulation::bodies() const noexcept { return static_cast<u32>(impl_->bodies.size()); }

void Simulation::sample(f64 seconds, std::vector<Pose>& out) {
    Impl& s = *impl_;
    const usize n = s.bodies.size();
    out.resize(n);
    if (!n) return;
    const f64 at = std::clamp(std::isfinite(seconds) ? seconds * static_cast<f64>(kStepsPerSecond) : 0.0, 0.0, static_cast<f64>(kMaxSteps));
    const u32 low = static_cast<u32>(at);
    while (s.steps < low + 1 && !s.done) s.step();
    const u32 i0 = std::min(low, s.steps), i1 = std::min(low + 1, s.steps);
    const f32 f = static_cast<f32>(at - static_cast<f64>(low));
    for (usize b = 0; b < n; ++b) {
        const Pose& p = s.frames[i0 * n + b];
        const Pose& q = s.frames[i1 * n + b];
        out[b] = i0 == i1 || f <= 0.0f ? p : Pose{Vec3::lerp(p.position, q.position, f), Quat::slerp(p.rotation, q.rotation, f)};
    }
}

Mat4 delta(const BodyDesc& start, const Pose& now) noexcept {
    return Mat4::translation(now.position) * Mat4::from_quat((now.rotation * conjugate(start.rotation.normalized())).normalized())
         * Mat4::translation(-start.center);
}

BodyDesc describe(const Mat4& world, Vec3 center, Vec3 half, bool sphere) noexcept {
    BodyDesc d;
    d.center = world.transform_point(center);
    Vec3 x = world.col[0].xyz(), y = world.col[1].xyz(), z = world.col[2].xyz();
    d.half = Vec3{half.x * x.length(), half.y * y.length(), half.z * z.length()};
    d.sphere = sphere ? 1u : 0u;
    // Base ortonormal direta mais próxima (escala negativa e inclinação somem).
    x = x.normalized();
    y = (y - x * x.dot(y)).normalized();
    if (x.length_sq() < 0.5f || y.length_sq() < 0.5f) return d;
    z = x.cross(y);
    const f32 trace = x.x + y.y + z.z;
    Quat q;
    if (trace > 0.0f) {
        const f32 s = std::sqrt(trace + 1.0f) * 2.0f;
        q = Quat{(y.z - z.y) / s, (z.x - x.z) / s, (x.y - y.x) / s, 0.25f * s};
    } else if (x.x > y.y && x.x > z.z) {
        const f32 s = std::sqrt(1.0f + x.x - y.y - z.z) * 2.0f;
        q = Quat{0.25f * s, (y.x + x.y) / s, (z.x + x.z) / s, (y.z - z.y) / s};
    } else if (y.y > z.z) {
        const f32 s = std::sqrt(1.0f + y.y - x.x - z.z) * 2.0f;
        q = Quat{(y.x + x.y) / s, 0.25f * s, (z.y + y.z) / s, (z.x - x.z) / s};
    } else {
        const f32 s = std::sqrt(1.0f + z.z - x.x - y.y) * 2.0f;
        q = Quat{(z.x + x.z) / s, (z.y + y.z) / s, 0.25f * s, (x.y - y.x) / s};
    }
    d.rotation = q.normalized();
    return d;
}

// =============================================================================
// Cache
// =============================================================================
namespace {
struct Entry {
    std::vector<BodyDesc> bodies;
    Settings settings;
    std::shared_ptr<Simulation> sim;
    u64 used = 0;
};
std::mutex gMutex;
u64 gClock = 0;
std::vector<Entry>& entries() { static auto* v = new std::vector<Entry>(); return *v; }
constexpr usize kEntries = 4;
} // namespace

void sample_cached(const std::vector<BodyDesc>& bodies, const Settings& settings, f64 seconds, std::vector<Pose>& out) {
    std::lock_guard<std::mutex> lock(gMutex);
    for (Entry& e : entries())
        if (e.settings == settings && e.bodies == bodies) {
            e.used = ++gClock;
            e.sim->sample(seconds, out);
            return;
        }
    if (entries().size() >= kEntries)
        entries().erase(std::min_element(entries().begin(), entries().end(),
                                         [](const Entry& a, const Entry& b) { return a.used < b.used; }));
    entries().push_back(Entry{bodies, settings, std::make_shared<Simulation>(bodies, settings), ++gClock});
    entries().back().sim->sample(seconds, out);
}

void clear_cache() noexcept {
    std::vector<Entry> dropped;
    std::lock_guard<std::mutex> lock(gMutex);
    dropped.swap(entries());
}

void set_device_tier(DeviceTier tier) noexcept { gTier.store(static_cast<u8>(tier), std::memory_order_relaxed); }
u32 body_cap_for(DeviceTier tier) noexcept {
    switch (tier) {
        case DeviceTier::Low: return 60;
        case DeviceTier::Mid: return 120;
        case DeviceTier::High: return 250;
        default: return 400;
    }
}
u32 body_cap() noexcept { return body_cap_for(static_cast<DeviceTier>(gTier.load(std::memory_order_relaxed))); }

// =============================================================================
// Parâmetros do efeito
// =============================================================================
void declare_parameters(ParameterRegistry& p) {
    static const char* const shapes[]{"Automática", "Bloco", "Esfera"};
    p.add_float("start", "Começar em", 0.0f, 0.0f, 10.0f, kParamNone, "s");                    // 0
    p.typed_range(0.0f, 3600.0f);
    p.add_float("gravity", "Gravidade", 100.0f, -200.0f, 300.0f, kParamPercent, "%");          // 1
    p.typed_range(-1000.0f, 1000.0f);
    p.add_float("bounce", "Quique", 35.0f, 0.0f, 95.0f, kParamPercent, "%");                   // 2
    p.add_float("friction", "Atrito", 50.0f, 0.0f, 150.0f, kParamPercent, "%");                // 3
    p.add_bool("floor", "Chão", true, kParamNone);                                             // 4
    p.add_float("floor_height", "Altura do chão", 85.0f, 0.0f, 100.0f, kParamPercent, "%");    // 5
    p.typed_range(-1000.0f, 1000.0f);
    p.add_float("walls", "Paredes invisíveis", 0.0f, 0.0f, 4000.0f, kParamPixels, "px");       // 6
    p.typed_range(0.0f, 40000.0f);
    p.add_point3("push", "Empurrão", Vec3{0, 0, 0}, -3000.0f, 3000.0f);                        // 7
    p.add_float("push_random", "Empurrão aleatório", 60.0f, 0.0f, 2000.0f, kParamPixels, "px/s");   // 8
    p.typed_range(0.0f, 10000.0f);
    p.add_float("spin", "Giro inicial", 90.0f, 0.0f, 720.0f, kParamNone, "°/s");               // 9
    p.typed_range(0.0f, 3600.0f);
    p.add_int("seed", "Semente", 1, 0, 9999, kParamNone);                                      // 10
    p.add_enum("shape", "Forma de colisão", shapes, 3, kShapeAuto);                            // 11
    p.add_bool("reverse", "Montar (ao contrário)", false, kParamNone);                         // 12
    p.add_float("duration", "Duração da montagem", 3.0f, 0.5f, 10.0f, kParamNone, "s");        // 13
    p.typed_range(0.1f, static_cast<f32>(kMaxSeconds));
    p.set_enabled_by(kFloorHeight, kFloor, 1u);
    p.set_enabled_by(kDuration, kReverse, 1u);
    p.add_section("physics_world", "Mundo", {kFloor, kFloorHeight, kWalls});
    p.add_section("physics_impulse", "Impulso inicial", {kPush, kPushRandom, kSpin, kSeed});
    p.add_section("physics_more", "Colisão e montagem", {kShape, kReverse, kDuration}, kInvalidIndex, false);
}

const ParameterRegistry& parameters() {
    static const ParameterRegistry* reg = [] {
        auto* r = new ParameterRegistry();
        declare_parameters(*r);
        return r;
    }();
    return *reg;
}

const EffectInstance* find(const Layer& layer) noexcept {
    const EffectTypeId type = effect_type_id(kKey);
    for (const auto& e : layer.effects) if (e.enabled && e.type == type) return &e;
    return nullptr;
}

namespace {
/// Sempre o valor do começo: a queda gravada não pode mudar no meio.
ParamValue value(const Layer& layer, const EffectInstance& effect, u32 i) noexcept {
    return evaluate_param_f(layer.tracks, effect, i, parameters().at(i), 0.0);
}
} // namespace

Clock clock(const Layer& layer, const EffectInstance& effect, f64 localFrames, f64 fps) noexcept {
    const f64 rate = fps > 0.0 && std::isfinite(fps) ? fps : 30.0;
    const f64 start = static_cast<f64>(finite_or(value(layer, effect, kStart).as_float(), 0.0f));
    const f64 t = localFrames / rate - start;
    Clock c;
    c.startFrame = start * rate;
    if (value(layer, effect, kReverse).as_bool()) {
        const f64 duration = std::max(0.1, static_cast<f64>(finite_or(value(layer, effect, kDuration).as_float(), 3.0f)));
        c.seconds = std::clamp(duration - t, 0.0, duration);
        c.running = c.seconds > 0.0;
    } else {
        c.seconds = std::max(t, 0.0);
        c.running = t > 0.0;
    }
    return c;
}

Settings settings(const Composition& comp, const Layer& layer, const EffectInstance& effect) noexcept {
    auto f = [&](u32 i, f32 fallback) { return finite_or(value(layer, effect, i).as_float(), fallback); };
    Settings s;
    s.gravity = f(kGravity, 100.0f) * 20.0f;
    s.bounce = std::clamp(f(kBounce, 35.0f) * 0.01f, 0.0f, 0.95f);
    s.friction = std::clamp(f(kFriction, 50.0f) * 0.01f, 0.0f, 1.5f);
    s.floor = value(layer, effect, kFloor).as_bool() ? 1u : 0u;
    s.floorY = static_cast<f32>(comp.height()) * f(kFloorHeight, 85.0f) * 0.01f;
    s.walls = std::max(0.0f, f(kWalls, 0.0f));
    s.wallCenter = Vec3{static_cast<f32>(comp.width()) * 0.5f, 0.0f, 0.0f};
    const Vec3 push = value(layer, effect, kPush).as_vec3();
    s.push = Vec3{finite_or(push.x, 0.0f), finite_or(push.y, 0.0f), finite_or(push.z, 0.0f)};
    s.pushRandom = std::max(0.0f, f(kPushRandom, 0.0f));
    s.spin = std::max(0.0f, f(kSpin, 0.0f)) * kDeg2Rad;
    s.seed = static_cast<u32>(std::clamp(value(layer, effect, kSeed).as_int(), 0, 9999));
    return s;
}

bool use_sphere(const Layer& layer, const EffectInstance& effect, const SceneAsset& asset) {
    const u32 shape = value(layer, effect, kShape).as_enum();
    if (shape != kShapeAuto) return shape == kShapeSphere;
    // Redondo = todos os vértices a quase a mesma distância do centro, com
    // vértices demais para ser um cubo.
    if (!asset.bounds.valid()) return false;
    const Vec3 c = asset.bounds.center();
    const std::vector<Mat4> rest = asset.rest_world_matrices();
    f32 lo = 1e30f, hi = 0.0f;
    u32 seen = 0;
    for (usize n = 0; n < asset.nodes.size() && n < rest.size(); ++n) {
        const Node& node = asset.nodes[n];
        if (!node.inScene || node.mesh < 0 || node.skin >= 0 || static_cast<usize>(node.mesh) >= asset.meshes.size()) continue;
        for (const Primitive& p : asset.meshes[static_cast<usize>(node.mesh)].primitives) {
            const usize stride = std::max<usize>(1, p.positions.size() / 256);
            for (usize v = 0; v < p.positions.size(); v += stride, ++seen) {
                const f32 d = (rest[n].transform_point(p.positions[v]) - c).length();
                lo = std::min(lo, d);
                hi = std::max(hi, d);
            }
        }
    }
    return seen >= 64 && hi > 0.0f && lo > hi * 0.92f;
}

void part_bodies(const SceneAsset& asset, std::vector<u32>& nodes) {
    nodes.clear();
    if (asset.volumetricCloud || !asset.skins.empty()) return;
    for (u32 n = 0; n < asset.nodes.size(); ++n) {
        const Node& node = asset.nodes[n];
        if (node.inScene && node.mesh >= 0 && static_cast<usize>(node.mesh) < asset.meshes.size()
            && asset.meshes[static_cast<usize>(node.mesh)].bounds.valid()) nodes.push_back(n);
    }
    if (nodes.size() < 2) nodes.clear();
}

void apply_parts(const SceneAsset& asset, const std::vector<u32>& nodes, const Mat4& world, const Settings& settings,
                 bool sphere, f64 seconds, std::vector<Mat4>& nodeWorld) {
    Mat4 back;
    if (!world::invert(world, back)) return;
    std::vector<BodyDesc> bodies;
    std::vector<u32> moved;
    const u32 cap = body_cap();
    for (const u32 n : nodes) {
        if (n >= nodeWorld.size() || bodies.size() >= cap) continue;
        const Aabb& box = asset.meshes[static_cast<usize>(asset.nodes[n].mesh)].bounds;
        const BodyDesc d = describe(world * nodeWorld[n], box.center(), box.extent() * 0.5f, sphere);
        if (!std::isfinite(d.center.length_sq()) || !(d.half.length() > 0.0f)) continue;
        bodies.push_back(d);
        moved.push_back(n);
    }
    std::vector<Pose> poses;
    sample_cached(bodies, settings, seconds, poses);
    for (usize i = 0; i < moved.size(); ++i)
        nodeWorld[moved[i]] = back * delta(bodies[i], poses[i]) * world * nodeWorld[moved[i]];
}

} // namespace aurea::scene3d::physics3d
