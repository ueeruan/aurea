// =============================================================================
//  Aurea / effects / FaceRigLimbs.cpp — ver FaceRigLimbs.hpp.
// =============================================================================
#include "aurea/effects/FaceRigLimbs.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <queue>

namespace aurea::face_rig {
namespace {

constexpr u8 kTorso = kLimbCount, kNobody = 255;

f32 sstep(f32 e0, f32 e1, f32 x) noexcept {
    if (e0 == e1) return x < e0 ? 0.0f : 1.0f;
    const f32 t = saturate((x - e0) / (e1 - e0));
    return t * t * (3.0f - 2.0f * t);
}

Vec2 turn(Vec2 p, Vec2 pivot, f32 angle) noexcept {
    const f32 c = std::cos(angle), s = std::sin(angle), x = p.x - pivot.x, y = p.y - pivot.y;
    return {pivot.x + c * x - s * y, pivot.y + s * x + c * y};
}

f32 inner(Vec2 a, Vec2 b) noexcept { return a.x * b.x + a.y * b.y; }

/// Distância ao segmento; `above` = quanto o ponto está acima dele.
f32 to_segment(Vec2 p, Vec2 a, Vec2 b, f32* above = nullptr) noexcept {
    const Vec2 d = b - a;
    const f32 t = saturate(inner(p - a, d) / std::max(d.length_sq(), 1e-6f));
    const Vec2 q = a + d * t;
    if (above) *above = q.y - p.y;
    return (p - q).length();
}

struct Lab { f32 L, a, b; };

f32 linear_of(f32 v) noexcept { return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); }

Lab lab_of(f32 r, f32 g, f32 b) noexcept {
    const auto f = [](f32 t) { return t > 0.008856f ? std::cbrt(t) : 7.787f * t + 16.0f / 116.0f; };
    r = linear_of(r); g = linear_of(g); b = linear_of(b);
    const f32 x = f((0.4124f * r + 0.3576f * g + 0.1805f * b) / 0.95047f), y = f(0.2126f * r + 0.7152f * g + 0.0722f * b),
              z = f((0.0193f * r + 0.1192f * g + 0.9505f * b) / 1.08883f);
    return {116.0f * y - 16.0f, 500.0f * (x - y), 200.0f * (y - z)};
}

f32 lab_gap(const Lab& p, const Lab& q) noexcept { return std::fabs(p.L - q.L) + std::fabs(p.a - q.a) + std::fabs(p.b - q.b); }

/// A imagem numa escala, com o que o caminho mais barato precisa.
struct Field {
    i32 w = 0, h = 0;
    std::vector<Lab> color;
    std::vector<f32> ink;      ///< quanto o pixel é mais escuro que a volta (traço)
    std::vector<u8> domain;    ///< 1 = corpo à vista, 2 = corpo escondido atrás de outra parte
    [[nodiscard]] usize at(i32 x, i32 y) const noexcept { return static_cast<usize>(y) * static_cast<usize>(w) + static_cast<usize>(x); }
    [[nodiscard]] bool has(i32 x, i32 y) const noexcept { return x >= 0 && y >= 0 && x < w && y < h; }
};

/// Traço: fechamento do claro (janela 5×5) menos o próprio valor.
void find_ink(Field& f) {
    const usize n = f.color.size();
    std::vector<f32> a(n), b(n);
    for (usize i = 0; i < n; ++i) a[i] = f.color[i].L;
    const auto pass = [&](bool max, bool horizontal) {
        for (i32 y = 0; y < f.h; ++y)
            for (i32 x = 0; x < f.w; ++x) {
                f32 v = a[f.at(x, y)];
                for (i32 k = -2; k <= 2; ++k) {
                    const i32 xx = std::clamp(horizontal ? x + k : x, 0, f.w - 1), yy = std::clamp(horizontal ? y : y + k, 0, f.h - 1);
                    const f32 q = a[f.at(xx, yy)];
                    v = max ? std::max(v, q) : std::min(v, q);
                }
                b[f.at(x, y)] = v;
            }
        a.swap(b);
    };
    pass(true, true); pass(true, false); pass(false, true); pass(false, false);
    f.ink.resize(n);
    for (usize i = 0; i < n; ++i) f.ink[i] = std::max(a[i] - f.color[i].L - 4.0f, 0.0f);
}

/// Crescimento de vários donos pelo caminho mais barato. `own` entra com as
/// sementes e sai com o dono de cada pixel do domínio; `extra(dono, x, y)` é o
/// custo a mais por passo; `step` = custo de andar um pixel.
template <class Extra>
void grow(const Field& f, std::vector<u8>& own, f32 step, Extra&& extra) {
    struct Node { f32 d; u32 i; bool operator<(const Node& o) const noexcept { return d > o.d; } };
    const usize n = f.color.size();
    std::vector<f32> dist(n, 1e30f);
    std::priority_queue<Node> open;
    for (usize i = 0; i < n; ++i) if (own[i] != kNobody) { dist[i] = 0.0f; open.push({0.0f, static_cast<u32>(i)}); }
    static constexpr i32 kStep[8][2] = {{1, 0}, {0, 1}, {-1, 0}, {0, -1}, {1, 1}, {1, -1}, {-1, 1}, {-1, -1}};
    while (!open.empty()) {
        const Node at = open.top();
        open.pop();
        if (at.d > dist[at.i]) continue;
        const i32 x = static_cast<i32>(at.i % static_cast<u32>(f.w)), y = static_cast<i32>(at.i / static_cast<u32>(f.w));
        const Lab& c = f.color[at.i];
        for (u32 k = 0; k < 8; ++k) {
            const i32 xx = x + kStep[k][0], yy = y + kStep[k][1];
            if (!f.has(xx, yy)) continue;
            const usize j = f.at(xx, yy);
            if (!f.domain[j]) continue;
            f32 cost = (k < 4 ? 1.0f : 1.41421f) * step * (1.0f + extra(own[at.i], xx, yy));
            if (f.domain[j] == 1 && f.domain[at.i] == 1) cost += 0.35f * lab_gap(f.color[j], c) + 0.25f * f.ink[j];
            if (at.d + cost < dist[j] - 1e-6f) {
                dist[j] = at.d + cost;
                own[j] = own[at.i];
                open.push({dist[j], static_cast<u32>(j)});
            }
        }
    }
}

/// O osso achado e até onde ele vai no desenho.
struct Bone {
    bool on = false;
    LimbBones b;
    Vec2 path[4]{};      ///< a linha das sementes (px da imagem)
    u32 points = 0;
    f32 trust = 0.0f;    ///< confiança da ponta: decide os antebraços cruzados
    [[nodiscard]] f32 distance(Vec2 p, f32* above = nullptr) const noexcept {
        f32 best = 1e30f, up = 0.0f;
        for (u32 i = 0; i + 1 < points; ++i) {
            f32 u = 0.0f;
            const f32 d = to_segment(p, path[i], path[i + 1], &u);
            if (d < best) { best = d; up = u; }
        }
        if (above) *above = up;
        return best;
    }
    /// Só da metade de fora (antebraço/canela em diante).
    [[nodiscard]] f32 far_distance(Vec2 p) const noexcept {
        f32 best = 1e30f;
        for (u32 i = 1; i + 1 < points; ++i) best = std::min(best, to_segment(p, path[i], path[i + 1]));
        return best;
    }
};

struct Crop { i32 x0, y0, x1, y1; };

/// Recorta RGBA (caixa `box` da tela) no menor retângulo com alfa.
Part trim(u32 role, const std::vector<u8>& rgba, Crop box) {
    const i32 w = box.x1 - box.x0, h = box.y1 - box.y0;
    i32 x0 = w, y0 = h, x1 = 0, y1 = 0;
    for (i32 y = 0; y < h; ++y)
        for (i32 x = 0; x < w; ++x)
            if (rgba[(static_cast<usize>(y) * static_cast<usize>(w) + static_cast<usize>(x)) * 4 + 3]) {
                x0 = std::min(x0, x); y0 = std::min(y0, y); x1 = std::max(x1, x + 1); y1 = std::max(y1, y + 1);
            }
    Part p;
    p.role = role;
    if (x1 <= x0 || y1 <= y0) return p;
    p.x0 = static_cast<u32>(box.x0 + x0);
    p.y0 = static_cast<u32>(box.y0 + y0);
    p.w = static_cast<u32>(x1 - x0);
    p.h = static_cast<u32>(y1 - y0);
    p.rgba.resize(static_cast<usize>(p.w) * p.h * 4);
    for (u32 y = 0; y < p.h; ++y)
        std::copy_n(&rgba[((static_cast<usize>(y0) + y) * static_cast<usize>(w) + static_cast<usize>(x0)) * 4], static_cast<usize>(p.w) * 4, &p.rgba[static_cast<usize>(y) * p.w * 4]);
    return p;
}

u8 to_srgb(f32 v) noexcept {
    v = saturate(v);
    v = v <= 0.0031308f ? 12.92f * v : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f;
    return static_cast<u8>(std::clamp(v * 255.0f + 0.5f, 0.0f, 255.0f));
}


/// O que estava atrás do membro, no jeito do desenho: as cores chapadas que já
/// existem em volta (16, por k-means), cada pixel com a do vizinho limpo mais perto
/// e a forma alisada pela moda num disco. Sem borrão e sem nada inventado.
void cel_fill(std::vector<f32>& rgb, const std::vector<u8>& known, const std::vector<u8>& hole, u32 w, u32 h) {
    const usize n = static_cast<usize>(w) * h;
    if (rgb.size() < n * 3 || known.size() < n || hole.size() < n) return;
    usize count = 0;
    for (usize i = 0; i < n; ++i) count += known[i] != 0;
    if (count < 16) return;
    constexpr u32 kColors = 16;
    std::array<std::array<f32, 3>, kColors> pal{};
    {
        std::vector<std::array<f32, 3>> sample;
        const usize stride = std::max<usize>(1, count / 20000);
        usize k = 0;
        for (usize i = 0; i < n; ++i)
            if (known[i] && (k++ % stride) == 0) sample.push_back({rgb[i * 3], rgb[i * 3 + 1], rgb[i * 3 + 2]});
        for (u32 c = 0; c < kColors; ++c) pal[c] = sample[(static_cast<usize>(c) * sample.size()) / kColors];
        for (u32 it = 0; it < 10; ++it) {
            std::array<std::array<f64, 4>, kColors> acc{};
            for (const auto& s : sample) {
                u32 best = 0;
                f32 bd = 1e30f;
                for (u32 c = 0; c < kColors; ++c) {
                    const f32 d = (s[0] - pal[c][0]) * (s[0] - pal[c][0]) + (s[1] - pal[c][1]) * (s[1] - pal[c][1]) + (s[2] - pal[c][2]) * (s[2] - pal[c][2]);
                    if (d < bd) { bd = d; best = c; }
                }
                for (u32 q = 0; q < 3; ++q) acc[best][q] += s[q];
                acc[best][3] += 1.0;
            }
            for (u32 c = 0; c < kColors; ++c)
                if (acc[c][3] > 0.0) for (u32 q = 0; q < 3; ++q) pal[c][q] = static_cast<f32>(acc[c][q] / acc[c][3]);
        }
    }
    // Rótulo e distância (chanfro 3-4) a partir dos pixels limpos.
    constexpr u8 kNone = 255;
    std::vector<u8> label(n, kNone);
    std::vector<u32> dist(n, 0xFFFFFFFFu);
    for (usize i = 0; i < n; ++i) {
        if (!known[i]) continue;
        u32 best = 0;
        f32 bd = 1e30f;
        for (u32 c = 0; c < kColors; ++c) {
            f32 d = 0.0f;
            for (u32 q = 0; q < 3; ++q) d += (rgb[i * 3 + q] - pal[c][q]) * (rgb[i * 3 + q] - pal[c][q]);
            if (d < bd) { bd = d; best = c; }
        }
        label[i] = static_cast<u8>(best);
        dist[i] = 0;
    }
    const auto relax = [&](usize i, usize j, u32 step) {
        if (dist[j] != 0xFFFFFFFFu && dist[j] + step < dist[i]) { dist[i] = dist[j] + step; label[i] = label[j]; }
    };
    for (u32 y = 0; y < h; ++y)
        for (u32 x = 0; x < w; ++x) {
            const usize i = static_cast<usize>(y) * w + x;
            if (x) relax(i, i - 1, 3);
            if (y) {
                relax(i, i - w, 3);
                if (x) relax(i, i - w - 1, 4);
                if (x + 1 < w) relax(i, i - w + 1, 4);
            }
        }
    for (u32 y = h; y-- > 0;)
        for (u32 x = w; x-- > 0;) {
            const usize i = static_cast<usize>(y) * w + x;
            if (x + 1 < w) relax(i, i + 1, 3);
            if (y + 1 < h) {
                relax(i, i + w, 3);
                if (x + 1 < w) relax(i, i + w + 1, 4);
                if (x) relax(i, i + w - 1, 4);
            }
        }
    // Moda num quadrado de raio R: as fronteiras entre as cores ficam lisas.
    u32 x0 = w, y0 = h, x1 = 0, y1 = 0;
    for (u32 y = 0; y < h; ++y)
        for (u32 x = 0; x < w; ++x)
            if (hole[static_cast<usize>(y) * w + x]) { x0 = std::min(x0, x); y0 = std::min(y0, y); x1 = std::max(x1, x + 1); y1 = std::max(y1, y + 1); }
    if (x1 <= x0) return;
    const i32 R = std::max(3, static_cast<i32>(std::lround(0.02f * static_cast<f32>(std::max(w, h)))));
    const i32 bx0 = std::max(0, static_cast<i32>(x0) - R), by0 = std::max(0, static_cast<i32>(y0) - R);
    const i32 bx1 = std::min(static_cast<i32>(w), static_cast<i32>(x1) + R), by1 = std::min(static_cast<i32>(h), static_cast<i32>(y1) + R);
    const i32 bw = bx1 - bx0, bh = by1 - by0;
    std::vector<u32> sat(static_cast<usize>(bw + 1) * static_cast<usize>(bh + 1));
    std::vector<u32> bestN(n, 0);
    std::vector<u8> mode = label;
    for (u32 c = 0; c < kColors; ++c) {
        for (i32 y = 0; y < bh; ++y) {
            u32 row = 0;
            for (i32 x = 0; x < bw; ++x) {
                row += label[static_cast<usize>(y + by0) * w + static_cast<usize>(x + bx0)] == c ? 1u : 0u;
                sat[static_cast<usize>(y + 1) * static_cast<usize>(bw + 1) + static_cast<usize>(x + 1)] = sat[static_cast<usize>(y) * static_cast<usize>(bw + 1) + static_cast<usize>(x + 1)] + row;
            }
        }
        for (u32 y = y0; y < y1; ++y)
            for (u32 x = x0; x < x1; ++x) {
                const usize i = static_cast<usize>(y) * w + x;
                if (!hole[i]) continue;
                const i32 ax = std::max(0, static_cast<i32>(x) - bx0 - R), ay = std::max(0, static_cast<i32>(y) - by0 - R);
                const i32 cx = std::min(bw, static_cast<i32>(x) - bx0 + R + 1), cy = std::min(bh, static_cast<i32>(y) - by0 + R + 1);
                const usize W1 = static_cast<usize>(bw + 1);
                const u32 v = sat[static_cast<usize>(cy) * W1 + static_cast<usize>(cx)] + sat[static_cast<usize>(ay) * W1 + static_cast<usize>(ax)]
                            - sat[static_cast<usize>(ay) * W1 + static_cast<usize>(cx)] - sat[static_cast<usize>(cy) * W1 + static_cast<usize>(ax)];
                if (v > bestN[i]) { bestN[i] = v; mode[i] = static_cast<u8>(c); }
            }
    }
    for (usize i = 0; i < n; ++i)
        if (hole[i] && mode[i] != kNone) for (u32 q = 0; q < 3; ++q) rgb[i * 3 + q] = pal[mode[i]][q];
    // Borda das cores sem serrilhado: duas passadas de média 3x3, só no buraco.
    for (u32 pass = 0; pass < 2; ++pass) {
        const std::vector<f32> was = rgb;
        for (u32 y = std::max(1u, y0); y + 1 < std::min(h, y1 + 1); ++y)
            for (u32 x = std::max(1u, x0); x + 1 < std::min(w, x1 + 1); ++x) {
                const usize i = static_cast<usize>(y) * w + x;
                if (!hole[i]) continue;
                for (u32 q = 0; q < 3; ++q) {
                    f32 s = 0.0f;
                    for (i32 b = -1; b <= 1; ++b)
                        for (i32 a = -1; a <= 1; ++a) s += was[(static_cast<usize>(static_cast<i32>(y) + b) * w + static_cast<usize>(static_cast<i32>(x) + a)) * 3 + q];
                    rgb[i * 3 + q] = s / 9.0f;
                }
            }
    }
}

} // namespace

// =============================================================================
//  Separar
// =============================================================================

u32 split_limbs(const u8* rgba, u32 w, u32 h, const Anchors& anchors, const BodyJoints& joints, PartSet& set,
                LimbBones (&limbs)[kLimbCount]) {
    for (LimbBones& l : limbs) l = LimbBones{};
    const usize n = static_cast<usize>(w) * h;
    if (!rgba || !joints.found || set.labels.size() != n || w < 16 || h < 16) return 0;
    const auto bodyAt = std::find_if(set.parts.begin(), set.parts.end(), [](const Part& p) { return p.role == kPartBody; });
    if (bodyAt == set.parts.end() || bodyAt->w < 8 || bodyAt->h < 8) return 0;
    const Part body = *bodyAt;
    const Rig rig = rig_of(anchors, static_cast<f32>(w), static_cast<f32>(h));
    const auto in_body = [&](i32 x, i32 y) -> const u8* {
        x -= static_cast<i32>(body.x0);
        y -= static_cast<i32>(body.y0);
        if (x < 0 || y < 0 || x >= static_cast<i32>(body.w) || y >= static_cast<i32>(body.h)) return nullptr;
        return &body.rgba[(static_cast<usize>(y) * body.w + static_cast<usize>(x)) * 4];
    };
    const auto solid = [&](Vec2 p) {
        const u8* q = in_body(static_cast<i32>(std::floor(p.x)), static_cast<i32>(std::floor(p.y)));
        return q && q[3] > 24;
    };

    // ---- 1) Os ossos que dá para confiar --------------------------------------
    const auto joint = [&](u32 i) { return Vec2{joints.joint[i].x, joints.joint[i].y}; };
    const auto sure = [&](u32 i) { return joints.joint[i].z; };
    // COCO: 5/6 ombros, 7/8 cotovelos, 9/10 punhos, 11/12 quadris, 13/14 joelhos, 15/16
    // tornozelos; ímpar = esquerda da PESSOA. Aqui vale o lado da imagem.
    const f32 faceW = 2.0f * rig.faceR.x;
    const f32 shoulders = (joint(5) - joint(6)).length();
    if (std::min(sure(5), sure(6)) < 0.34f || shoulders < 0.45f * faceW || shoulders > 3.6f * faceW) return 0;
    const Vec2 chest = (joint(5) + joint(6)) * 0.5f;
    const bool hipsSeen = std::min(sure(11), sure(12)) > 0.25f;
    const Vec2 hips = hipsSeen ? (joint(11) + joint(12)) * 0.5f : chest + Vec2{0.0f, 1.2f * shoulders};
    if (chest.y < rig.face.y + 0.3f * rig.faceR.y) return 0;
    const f32 reach = 0.28f * shoulders;
    std::array<Bone, kLimbCount> bones;
    const bool flipArms = joint(5).x < joint(6).x, flipLegs = joint(11).x < joint(12).x;
    for (u32 l = 0; l < kLimbCount; ++l) {
        const bool leg = l >= kLegLeft;
        const u32 side = ((l & 1u) ? 0u : 1u) ^ ((leg ? flipLegs : flipArms) ? 1u : 0u);   // 0 = ímpar do COCO
        const u32 a = (leg ? 11u : 5u) + side, b = a + 2u, c = a + 4u;
        if (sure(a) < (leg ? 0.28f : 0.34f) || sure(b) < (leg ? 0.25f : 0.32f)) continue;
        Bone& bone = bones[l];
        LimbBones& o = bone.b;
        o.root = joint(a);
        o.mid = joint(b);
        o.radius = leg ? 1.2f * reach : reach;
        const f32 upper = (o.mid - o.root).length();
        if (upper < 0.35f * shoulders || upper > 2.8f * shoulders) continue;
        // Cotovelo ou joelho fora do quadro (busto, foto cortada): o que se vê é só o
        // ombro ou a coxa cortados pela borda; girar mostraria o corte e um buraco.
        const f32 edge = 0.12f * upper;
        if (o.mid.x < edge || o.mid.y < edge || o.mid.x > static_cast<f32>(w) - edge || o.mid.y > static_cast<f32>(h) - edge) continue;
        // O osso tem de cair em cima do corpo à vista.
        u32 hit = 0;
        for (u32 k = 0; k < 9; ++k) hit += solid(o.root + (o.mid - o.root) * (0.2f + 0.1f * static_cast<f32>(k))) ? 1u : 0u;
        if (hit < 6) continue;
        const Vec2 dir = (o.mid - o.root) * (1.0f / upper);
        o.end = joint(c);
        const f32 lower = (o.end - o.mid).length();
        o.bends = sure(c) > 0.24f && lower > 0.3f * upper && lower < 2.0f * upper;
        if (o.bends) {
            hit = 0;
            for (u32 k = 1; k < 9; ++k) hit += solid(o.mid + (o.end - o.mid) * (0.11f * static_cast<f32>(k))) ? 1u : 0u;
            o.bends = hit >= 4;
        }
        if (!o.bends) o.end = o.mid + dir * (0.9f * upper);
        o.tip = o.end + (o.end - o.mid) * (leg ? 0.25f : 0.36f);
        o.hand = o.bends && solid(o.end + (o.tip - o.end) * 0.4f);
        const bool reaches = o.bends;
        bone.path[0] = o.root + (o.mid - o.root) * (leg ? 0.5f : 0.45f);
        bone.path[1] = o.mid;
        bone.points = 2;
        if (reaches) {
            bone.path[2] = o.end;
            bone.path[3] = o.end + (o.tip - o.end) * (leg ? 0.85f : 0.6f);
            bone.points = o.hand ? 4u : 3u;
        }
        // Dobrado sobre si mesmo (a mão no ombro): o antebraço tampa o braço, não há
        // o que dobrar — vira uma peça só, que gira no ombro e mexe a mão.
        if (o.hand && to_segment(o.end, o.root, o.mid) < 0.95f * o.radius) o.bends = false;
        bone.trust = sure(c);
        bone.on = true;
    }
    if (std::none_of(bones.begin(), bones.end(), [](const Bone& b) { return b.on; })) return 0;

    // ---- 2) Quem é quem, numa grade pequena ------------------------------------
    const f32 cell = std::max(static_cast<f32>(std::max(w, h)) / 420.0f, 1.0f);
    Field small;
    small.w = std::max(static_cast<i32>(std::lround(static_cast<f32>(w) / cell)), 2);
    small.h = std::max(static_cast<i32>(std::lround(static_cast<f32>(h) / cell)), 2);
    const f32 sx = static_cast<f32>(w) / static_cast<f32>(small.w), sy = static_cast<f32>(h) / static_cast<f32>(small.h);
    const usize m = static_cast<usize>(small.w) * static_cast<usize>(small.h);
    small.color.resize(m);
    small.domain.assign(m, 0);
    std::vector<u8> head(m, 0);
    for (i32 y = 0; y < small.h; ++y)
        for (i32 x = 0; x < small.w; ++x) {
            const u32 x0 = std::min(static_cast<u32>(static_cast<f32>(x) * sx), w - 1), y0 = std::min(static_cast<u32>(static_cast<f32>(y) * sy), h - 1);
            const u32 x1 = std::clamp(static_cast<u32>(static_cast<f32>(x + 1) * sx), x0 + 1, w), y1 = std::clamp(static_cast<u32>(static_cast<f32>(y + 1) * sy), y0 + 1, h);
            f32 sum[3] = {};
            u32 seen = 0, hidden = 0, top = 0, count = 0;
            for (u32 v = y0; v < y1; ++v)
                for (u32 u = x0; u < x1; ++u) {
                    const usize i = static_cast<usize>(v) * w + u;
                    const f32 a = static_cast<f32>(rgba[i * 4 + 3]) / 255.0f;
                    for (u32 k = 0; k < 3; ++k) sum[k] += static_cast<f32>(rgba[i * 4 + k]) / 255.0f * a + 0.69f * (1.0f - a);
                    ++count;
                    const u8* q = in_body(static_cast<i32>(u), static_cast<i32>(v));
                    const u8 role = set.labels[i];
                    if (q && q[3] > 24) { if (role == kPartBody) ++seen; else ++hidden; }
                    if (role < kPartRoleCount && role != kPartBackground && role != kPartBody && role != kPartNeck) ++top;
                }
            const usize i = small.at(x, y);
            const f32 k = 1.0f / static_cast<f32>(count);
            small.color[i] = lab_of(sum[0] * k, sum[1] * k, sum[2] * k);
            small.domain[i] = seen * 2 >= count ? 1 : (seen + hidden) * 2 >= count ? 2 : 0;
            head[i] = top * 2 >= count ? 1 : 0;
        }
    find_ink(small);
    const auto center = [&](i32 x, i32 y) { return Vec2{(static_cast<f32>(x) + 0.5f) * sx, (static_cast<f32>(y) + 0.5f) * sy}; };
    std::vector<u8> own(m, kNobody);
    std::vector<f32> near(m, 1e30f);
    for (i32 y = 0; y < small.h; ++y)
        for (i32 x = 0; x < small.w; ++x) {
            const usize i = small.at(x, y);
            if (!small.domain[i]) continue;
            const Vec2 p = center(x, y);
            for (u32 l = 0; l < kLimbCount; ++l) {
                if (!bones[l].on) continue;
                const f32 d = bones[l].distance(p) / bones[l].b.radius;
                // Antebraços cruzados: um esconde o outro; fica com a ponta mais certa.
                const u32 other = l ^ 1u;
                const bool yields = bones[other].on && bones[l].far_distance(p) < 0.22f * bones[l].b.radius && bones[other].trust > bones[l].trust
                                 && bones[other].far_distance(p) < 0.9f * bones[other].b.radius;
                if (yields) continue;
                if (d < 0.22f && d < near[i]) own[i] = static_cast<u8>(l);
                near[i] = std::min(near[i], d);
            }
        }
    const Vec2 axis0 = chest + (hips - chest) * 0.1f, neckAt = rig.neck;
    for (i32 y = 0; y < small.h; ++y)
        for (i32 x = 0; x < small.w; ++x) {
            const usize i = small.at(x, y);
            if (!small.domain[i] || own[i] != kNobody) continue;
            const Vec2 p = center(x, y);
            const bool middle = to_segment(p, axis0, hips) < 0.25f * shoulders && near[i] > 1.15f;
            // A gola e o peito junto do pescoço são sempre do tronco.
            const bool collar = to_segment(p, neckAt, chest) < 0.22f * shoulders && near[i] > 0.6f;
            // Abaixo do quadril e longe de todo osso: a outra perna, a saia, o casaco.
            const bool below = inner(p - hips, hips - chest) > 0.0f && near[i] > 2.3f;
            if (middle || collar || below) own[i] = kTorso;
        }
    if (std::none_of(own.begin(), own.end(), [](u8 o) { return o == kTorso; })) return 0;
    grow(small, own, 1.0f, [&](u8 o, i32 x, i32 y) {
        if (o >= kLimbCount) {
            // A coxa é da perna até a barra da roupa, mesmo com a meia no meio do caminho.
            f32 cost = 0.0f;
            for (u32 l = kLegLeft; l < kLimbCount; ++l) {
                const LimbBones& b = bones[l].b;
                if (bones[l].on) cost = std::max(cost, 3.0f * (1.0f - sstep(0.5f, 1.0f, to_segment(center(x, y), b.root + (b.mid - b.root) * 0.12f, b.mid) / b.radius)));
            }
            return cost;
        }
        f32 above = 0.0f;
        const f32 r = bones[o].b.radius, d = bones[o].distance(center(x, y), &above) / r;
        // Pano pende para baixo: acima do osso o membro não passa da largura dele.
        return std::max(d - 1.0f, 0.0f) * (above > 0.6f * r ? 5.0f : 1.0f);
    });
    // Longe demais do osso não é membro (chapéu, capa, objeto).
    for (i32 y = 0; y < small.h; ++y)
        for (i32 x = 0; x < small.w; ++x) {
            const usize i = small.at(x, y);
            if (own[i] >= kLimbCount) continue;
            f32 above = 0.0f;
            const Bone& b = bones[own[i]];
            const f32 d = b.distance(center(x, y), &above) / b.b.radius;
            // Debaixo do cabelo a cor é inventada: só o que está mesmo em cima do osso.
            if (d > 3.4f || (small.domain[i] == 2 && own[i] < kLegLeft && d > 0.9f) || (above > 1.3f * b.b.radius && d > 1.3f)) own[i] = kTorso;
        }
    // Pedaço solto de um membro (sem ligação com o osso dele) volta ao tronco.
    {
        std::vector<u8> linked(m, 0);
        std::vector<u32> stack;
        for (i32 y = 0; y < small.h; ++y)
            for (i32 x = 0; x < small.w; ++x) {
                const usize i = small.at(x, y);
                if (own[i] < kLimbCount && bones[own[i]].distance(center(x, y)) < 0.22f * bones[own[i]].b.radius) { linked[i] = 1; stack.push_back(static_cast<u32>(i)); }
            }
        while (!stack.empty()) {
            const u32 i = stack.back();
            stack.pop_back();
            const i32 x = static_cast<i32>(i % static_cast<u32>(small.w)), y = static_cast<i32>(i / static_cast<u32>(small.w));
            for (i32 k = 0; k < 4; ++k) {
                const i32 xx = x + (k == 0) - (k == 1), yy = y + (k == 2) - (k == 3);
                if (!small.has(xx, yy)) continue;
                const usize j = small.at(xx, yy);
                if (!linked[j] && own[j] == own[i]) { linked[j] = 1; stack.push_back(static_cast<u32>(j)); }
            }
        }
        for (usize i = 0; i < m; ++i) if (own[i] < kLimbCount && !linked[i]) own[i] = kTorso;
    }

    // ---- 3) Cada membro: tamanho, frente ou trás -------------------------------
    std::array<bool, kLimbCount> top{}, behind{};
    for (u32 l = 0; l < kLimbCount; ++l) {
        if (!bones[l].on) continue;
        Bone& b = bones[l];
        const f32 upper = (b.b.mid - b.b.root).length();
        u32 area = 0, touch = 0, edges = 0;
        f32 contrast = 0.0f;
        for (i32 y = 2; y + 2 < small.h; ++y)
            for (i32 x = 2; x + 2 < small.w; ++x) {
                const usize i = small.at(x, y);
                if (own[i] != l) continue;
                ++area;
                const Vec2 p = center(x, y);
                const bool forearm = b.b.bends && b.far_distance(p) < to_segment(p, b.b.root, b.b.mid);
                static constexpr i32 kSide[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
                for (const auto& s : kSide) {
                    const usize j = small.at(x + s[0], y + s[1]);
                    if (head[j] && small.domain[i] == 1 && forearm) ++touch;
                    if (own[j] != kTorso || small.domain[i] != 1 || small.domain[j] != 1 || (p - b.b.root).length() > 1.2f * upper) continue;
                    // Um passo a mais para cada lado: o traço fica no meio.
                    contrast += lab_gap(small.color[small.at(x - s[0], y - s[1])], small.color[small.at(x + 2 * s[0], y + 2 * s[1])]) + std::max(small.ink[i], small.ink[j]);
                    ++edges;
                }
            }
        const f32 length = upper + (b.b.bends ? (b.b.end - b.b.mid).length() : 0.0f);
        if (static_cast<f32>(area) * sx * sy < 0.25f * length * b.b.radius) {
            b.on = false;
            for (u8& o : own) if (o == l) o = kTorso;
            continue;
        }
        top[l] = l < kLegLeft && static_cast<f32>(touch) * cell > 0.25f * faceW;
        // Saia, short, barra da roupa: há uma borda entre a perna e o tronco.
        behind[l] = l >= kLegLeft && edges && contrast / static_cast<f32>(edges) > 16.0f;
    }

    // ---- 4) A borda fina, na imagem inteira ------------------------------------
    const Crop box{static_cast<i32>(body.x0), static_cast<i32>(body.y0), static_cast<i32>(body.x0 + body.w), static_cast<i32>(body.y0 + body.h)};
    const usize bn = static_cast<usize>(body.w) * body.h;
    Field fine;
    fine.w = static_cast<i32>(body.w);
    fine.h = static_cast<i32>(body.h);
    fine.color.resize(bn);
    fine.domain.assign(bn, 0);
    std::vector<u8> mine(bn, kNobody);
    for (i32 y = 0; y < fine.h; ++y)
        for (i32 x = 0; x < fine.w; ++x) {
            const usize i = fine.at(x, y);
            const usize full = (static_cast<usize>(y) + body.y0) * w + static_cast<usize>(x) + body.x0;
            const u8* q = &body.rgba[i * 4];
            fine.color[i] = lab_of(static_cast<f32>(q[0]) / 255.0f, static_cast<f32>(q[1]) / 255.0f, static_cast<f32>(q[2]) / 255.0f);
            if (!q[3]) continue;
            fine.domain[i] = set.labels[full] == kPartBody ? 1 : 2;
            const i32 gx = std::min(static_cast<i32>((static_cast<f32>(x + box.x0) + 0.5f) / sx), small.w - 1), gy = std::min(static_cast<i32>((static_cast<f32>(y + box.y0) + 0.5f) / sy), small.h - 1);
            const u8 o = own[small.at(gx, gy)];
            bool same = o != kNobody;
            for (i32 b = -1; b <= 1 && same; ++b)
                for (i32 a = -1; a <= 1 && same; ++a)
                    if (small.has(gx + a, gy + b)) { const u8 t = own[small.at(gx + a, gy + b)]; same = t == o || t == kNobody; }
            if (same) mine[i] = o;
        }
    find_ink(fine);
    grow(fine, mine, 1.0f / cell, [](u8, i32, i32) { return 0.0f; });
    for (usize i = 0; i < bn; ++i) if (fine.domain[i] && mine[i] == kNobody) mine[i] = kTorso;

    // ---- 5) As partes ----------------------------------------------------------
    const auto image_point = [&](i32 x, i32 y) { return Vec2{static_cast<f32>(x + box.x0) + 0.5f, static_cast<f32>(y + box.y0) + 0.5f}; };
    // A silhueta do tronco: de cada lado do eixo (peito → quadril), até onde ele vai
    // em cada altura. O que o braço cobre lá dentro tem tronco atrás.
    constexpr u32 kRows = 64, kCols = 48;
    const Vec2 spine = hips - chest;
    const f32 spineLength = std::max(spine.length(), 1.0f), wide = 0.8f * shoulders;
    const Vec2 along = spine * (1.0f / spineLength), across{-along.y, along.x};
    const auto spot = [&](Vec2 p, f32& t, f32& s) { t = inner(p - chest, along) / spineLength; s = inner(p - chest, across); };
    const auto row_of = [](f32 t) { return (t + 0.3f) / 1.7f * static_cast<f32>(kRows) - 0.5f; };
    std::array<std::vector<f32>, 2> half;
    {
        std::array<std::vector<i32>, 2> votes;
        for (auto& v : votes) v.assign(kRows * kCols, 0);
        for (i32 y = 0; y < fine.h; ++y)
            for (i32 x = 0; x < fine.w; ++x) {
                const u8 o = mine[fine.at(x, y)];
                if (o == kNobody) continue;
                f32 t = 0.0f, s = 0.0f;
                spot(image_point(x, y), t, s);
                const i32 r = static_cast<i32>(std::lround(row_of(t))), c = static_cast<i32>(std::fabs(s) / wide * static_cast<f32>(kCols));
                if (r >= 0 && r < static_cast<i32>(kRows) && c < static_cast<i32>(kCols)) votes[s < 0.0f ? 0 : 1][static_cast<usize>(r) * kCols + static_cast<usize>(c)] += o == kTorso ? 1 : -1;
            }
        for (u32 side = 0; side < 2; ++side) {
            std::vector<f32>& v = half[side];
            v.assign(kRows, -1.0f);
            for (u32 r = 0; r < kRows; ++r) {
                // O trecho a partir do eixo que é mais tronco do que outra coisa.
                i32 sum = 0, best = 0;
                for (u32 c = 0; c < kCols; ++c) {
                    const i32 q = votes[side][r * kCols + c];
                    sum += q > 0 ? 1 : q < 0 ? -1 : -1;
                    if (sum >= best && sum > 0) { best = sum; v[r] = (static_cast<f32>(c) + 1.0f) / static_cast<f32>(kCols) * wide; }
                }
                if (v[r] < 0.12f * shoulders) v[r] = -1.0f;
            }
            // Alturas cobertas pelo braço: entre as vizinhas.
            i32 last = -1;
            for (i32 r = 0; r <= static_cast<i32>(kRows); ++r) {
                if (r < static_cast<i32>(kRows) && v[static_cast<usize>(r)] < 0.0f) continue;
                for (i32 q = last + 1; q < r; ++q) {
                    const f32 a = last >= 0 ? v[static_cast<usize>(last)] : r < static_cast<i32>(kRows) ? v[static_cast<usize>(r)] : 0.42f * shoulders;
                    const f32 b = r < static_cast<i32>(kRows) ? v[static_cast<usize>(r)] : a;
                    v[static_cast<usize>(q)] = a + (b - a) * static_cast<f32>(q - last) / static_cast<f32>(r - last);
                }
                last = r;
            }
            // Altura em que o braço cobre quase todo o lado do tronco: a largura vem
            // das vizinhas de cima e de baixo (sem isto ficava um degrau, e o braço que
            // sai do lugar deixava um retângulo sem tronco atrás).
            {
                const std::vector<f32> was = v;
                for (i32 r = 0; r < static_cast<i32>(kRows); ++r) {
                    f32 up = -1.0f, down = -1.0f;
                    for (i32 k = 1; k <= 8; ++k) {
                        if (r - k >= 0) up = std::max(up, was[static_cast<usize>(r - k)]);
                        if (r + k < static_cast<i32>(kRows)) down = std::max(down, was[static_cast<usize>(r + k)]);
                    }
                    v[static_cast<usize>(r)] = std::max(was[static_cast<usize>(r)], std::min(up, down));
                }
            }
            std::vector<f32> w2 = v;
            for (i32 r = 0; r < static_cast<i32>(kRows); ++r) {
                std::array<f32, 7> near7{};
                for (i32 k = -3; k <= 3; ++k) near7[static_cast<usize>(k + 3)] = v[static_cast<usize>(std::clamp(r + k, 0, static_cast<i32>(kRows) - 1))];
                std::nth_element(near7.begin(), near7.begin() + 3, near7.end());
                w2[static_cast<usize>(r)] = near7[3];
            }
            for (i32 r = 0; r < static_cast<i32>(kRows); ++r) {
                f32 sum = 0.0f;
                for (i32 k = -2; k <= 2; ++k) sum += w2[static_cast<usize>(std::clamp(r + k, 0, static_cast<i32>(kRows) - 1))];
                v[static_cast<usize>(r)] = 0.2f * sum;
            }
        }
    }
    std::vector<u8> under(bn, 0);      // 1 = membro com tronco atrás
    // Quanto o ponto passa da silhueta do tronco (<= 0 = dentro); fora das alturas do
    // tronco, muito.
    const auto outside = [&](i32 x, i32 y) {
        f32 t = 0.0f, s = 0.0f;
        spot(image_point(x, y), t, s);
        if (t < -0.3f || t > 1.4f) return 1e9f;
        const f32 r = clampf(row_of(t), 0.0f, static_cast<f32>(kRows) - 1.001f);
        const std::vector<f32>& v = half[s < 0.0f ? 0 : 1];
        const usize r0 = static_cast<usize>(r);
        return std::fabs(s) - (v[r0] + (v[r0 + 1] - v[r0]) * (r - static_cast<f32>(r0)));
    };
    for (i32 y = 0; y < fine.h; ++y)
        for (i32 x = 0; x < fine.w; ++x) {
            const usize i = fine.at(x, y);
            if (mine[i] >= kLegLeft) continue;
            if (outside(x, y) < 0.0f) under[i] = 1;
        }
    // Braço entre dois pedaços do corpo (cruzado na frente da roupa): há corpo atrás
    // dele, mesmo fora da silhueta do tronco.
    {
        // Cada trecho de braço vale se começa e termina em outro pedaço do corpo (o
        // tronco ou o outro braço), e não no fundo.
        const auto between = [&](i32 count, auto&& at) {
            for (i32 k = 0; k < count;) {
                const u8 o = mine[at(k)];
                const i32 from = k;
                while (k < count && mine[at(k)] == o) ++k;
                if (o >= kLegLeft || from == 0 || k >= count) continue;
                const auto body_at = [&](i32 q) { const u8 p = mine[at(q)]; return (p == kTorso || p < kLegLeft) && body.rgba[at(q) * 4 + 3] >= 250; };
                if (body_at(from - 1) && body_at(k))
                    for (i32 q = from; q < k; ++q) under[at(q)] = 1;
            }
        };
        for (i32 y = 0; y < fine.h; ++y) between(fine.w, [&](i32 k) { return fine.at(k, y); });
        for (i32 x = 0; x < fine.w; ++x) between(fine.h, [&](i32 k) { return fine.at(x, k); });
    }
    // Braço colado ao corpo (manga larga, braço ao longo do tronco): abaixo do ombro,
    // no mesmo trecho opaco da linha em que está o tronco e perto dele, há roupa atrás.
    // Sem isto o braço que sobe deixa um buraco no formato dele e o fundo aparece.
    {
        const f32 near = 0.45f * shoulders;
        std::vector<f32> gap(static_cast<usize>(fine.w));
        for (i32 y = 0; y < fine.h; ++y)
            for (i32 x0 = 0; x0 < fine.w;) {
                if (body.rgba[fine.at(x0, y) * 4 + 3] < 250) { ++x0; continue; }
                i32 x1 = x0;
                while (x1 < fine.w && body.rgba[fine.at(x1, y) * 4 + 3] >= 250) ++x1;
                // Distância até o tronco mais perto no trecho (duas varridas).
                f32 d = 1e9f;
                const auto anchor = [&](i32 x) { const usize i = fine.at(x, y); return mine[i] == kTorso || (under[i] && mine[i] < kLegLeft); };
                for (i32 x = x0; x < x1; ++x) { d = anchor(x) ? 0.0f : d + 1.0f; gap[static_cast<usize>(x)] = d; }
                d = 1e9f;
                for (i32 x = x1; x-- > x0;) { d = anchor(x) ? 0.0f : d + 1.0f; gap[static_cast<usize>(x)] = std::min(gap[static_cast<usize>(x)], d); }
                for (i32 x = x0; x < x1; ++x) {
                    const usize i = fine.at(x, y);
                    const u8 o = mine[i];
                    if (o >= kLegLeft || under[i] || !bones[o].on || gap[static_cast<usize>(x)] > near) continue;
                    // Só um pouco além da silhueta: a manga larga que cai ao lado do
                    // corpo tem fundo atrás, não roupa.
                    if (image_point(x, y).y > bones[o].b.root.y && outside(x, y) < 0.16f * shoulders) under[i] = 1;
                }
                x0 = x1;
            }
    }
    // O tronco continua um pouco por baixo da borda do membro: a emenda nunca mostra
    // o fundo, nem com o braço balançando. Sob a perna que está atrás, só dois pixels
    // (ali é o tronco que cobre).
    {
        const std::vector<u8> seen = under;
        std::vector<u8> grown = mine, next;
        const i32 passes = std::max(2, static_cast<i32>(std::lround(0.035f * shoulders)));
        for (i32 pass = 0; pass < passes; ++pass) {
            next = grown;
            for (i32 y = 1; y + 1 < fine.h; ++y)
                for (i32 x = 1; x + 1 < fine.w; ++x) {
                    const usize i = fine.at(x, y), line = static_cast<usize>(fine.w);
                    if (grown[i] >= kLimbCount || (pass >= 2 && behind[grown[i]])) continue;
                    // O corpo chega pela vizinhança direta ou por baixo do OUTRO braço.
                    const auto body_near = [&](usize j) { return grown[j] == kTorso || (seen[j] && mine[j] != mine[i]); };
                    if (body_near(i - 1) || body_near(i + 1) || body_near(i - line) || body_near(i + line)) { next[i] = kTorso; under[i] = 1; }
                }
            grown.swap(next);
        }
    }
    // Um fio fino do membro entre dois pedaços do tronco também tem tronco atrás: sem
    // isto, o braço que sai do lugar deixa uma fresta transparente no corpo. É um
    // fechamento de três pixels, então a silhueta não cresce.
    {
        constexpr i32 kGap = 3;
        std::vector<u8> solid(bn, 0), next;
        for (usize i = 0; i < bn; ++i) solid[i] = body.rgba[i * 4 + 3] >= 250 && (mine[i] == kTorso || under[i]) ? 1 : 0;
        for (i32 pass = 0; pass < 2 * kGap; ++pass) {
            const u8 spread = pass < kGap ? 1 : 0;      // primeiro cresce, depois encolhe
            next = solid;
            for (i32 y = 1; y + 1 < fine.h; ++y)
                for (i32 x = 1; x + 1 < fine.w; ++x) {
                    const usize i = fine.at(x, y);
                    if (solid[i] == spread) continue;
                    bool touch = false;
                    for (i32 q = -1; q <= 1 && !touch; ++q)
                        for (i32 r = -1; r <= 1 && !touch; ++r) touch = solid[fine.at(x + r, y + q)] == spread;
                    if (touch) next[i] = spread;
                }
            solid.swap(next);
        }
        for (usize i = 0; i < bn; ++i)
            if (solid[i] && mine[i] < kLimbCount && !behind[mine[i]] && body.rgba[i * 4 + 3] >= 250) under[i] = 1;
    }
    // Pedaço do braço sem tronco atrás que não chega ao fundo transparente nem à
    // borda: está cercado de corpo, então há corpo atrás. Sem isto o braço que sai
    // do lugar deixava um retângulo preto no meio da barriga.
    {
        std::vector<u8> open(bn, 0);
        std::vector<usize> stack;
        const auto loose = [&](usize i) { return mine[i] < kLegLeft && !under[i] && body.rgba[i * 4 + 3] >= 250; };
        for (i32 y = 0; y < fine.h; ++y)
            for (i32 x = 0; x < fine.w; ++x) {
                const usize i = fine.at(x, y);
                const bool rim = x == 0 || y == 0 || x + 1 == fine.w || y + 1 == fine.h;
                if (body.rgba[i * 4 + 3] < 250 || (rim && loose(i))) { open[i] = 1; stack.push_back(i); }
            }
        while (!stack.empty()) {
            const usize i = stack.back();
            stack.pop_back();
            const i32 x = static_cast<i32>(i % static_cast<usize>(fine.w)), y = static_cast<i32>(i / static_cast<usize>(fine.w));
            static constexpr i32 kStep[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
            for (const auto& s : kStep) {
                const i32 nx = x + s[0], ny = y + s[1];
                if (nx < 0 || ny < 0 || nx >= fine.w || ny >= fine.h) continue;
                const usize j = fine.at(nx, ny);
                if (!open[j] && loose(j)) { open[j] = 1; stack.push_back(j); }
            }
        }
        for (usize i = 0; i < bn; ++i)
            if (loose(i) && !open[i] && bones[mine[i]].on) under[i] = 1;
    }
    std::vector<f32> rgb(bn * 3);
    for (usize i = 0; i < bn; ++i) for (u32 k = 0; k < 3; ++k) rgb[i * 3 + k] = linear_of(static_cast<f32>(body.rgba[i * 4 + k]) / 255.0f);
    // Fonte do preenchimento: cor limpa do dono, um pixel para dentro.
    const auto sources = [&](u8 owner) {
        std::vector<u8> known(bn, 0);
        const usize line = static_cast<usize>(fine.w);
        for (i32 y = 1; y + 1 < fine.h; ++y)
            for (i32 x = 1; x + 1 < fine.w; ++x) {
                const usize i = fine.at(x, y);
                if (mine[i] != owner || body.rgba[i * 4 + 3] < 250 || fine.ink[i] > 6.0f) continue;
                if (mine[i - 1] == owner && mine[i + 1] == owner && mine[i - line] == owner && mine[i + line] == owner) known[i] = 1;
            }
        return known;
    };
    const auto soft = [&](usize i, i32 x, i32 y, u8 owner) {
        if (x < 1 || y < 1 || x + 1 >= fine.w || y + 1 >= fine.h) return mine[i] == owner ? 1.0f : 0.0f;
        f32 sum = 0.0f, all = 0.0f;
        for (i32 b = -1; b <= 1; ++b)
            for (i32 a = -1; a <= 1; ++a) {
                const usize j = fine.at(x + a, y + b);
                if (!fine.domain[j]) continue;
                const f32 k = (a ? 1.0f : 2.0f) * (b ? 1.0f : 2.0f);
                all += k;
                if (mine[j] == owner) sum += k;
            }
        return all > 0.0f ? sum / all : 0.0f;
    };
    u32 made = 0;
    std::array<Part, kLimbCount> parts;
    for (u32 l = 0; l < kLimbCount; ++l) {
        if (!bones[l].on) continue;
        const LimbBones& b = bones[l].b;
        std::vector<u8> out(bn * 4, 0), hole(bn, 0);
        std::vector<f32> fill;
        if (behind[l]) {
            // A perna continua por baixo da saia: preenchida com a cor dela.
            bool any = false;
            for (i32 y = 0; y < fine.h; ++y)
                for (i32 x = 0; x < fine.w; ++x) {
                    const usize i = fine.at(x, y);
                    if (mine[i] != kTorso || body.rgba[i * 4 + 3] < 250) continue;
                    if (to_segment(image_point(x, y), b.root + (b.mid - b.root) * 0.25f, b.mid) < 0.85f * b.radius) { hole[i] = 1; any = true; }
                }
            if (any) {
                fill = rgb;
                const std::vector<u8> known = sources(static_cast<u8>(l));
                membrane_fill(fill, known, hole, body.w, body.h);
                if (set.drawing) cel_fill(fill, known, hole, body.w, body.h);
                else (void)inpaint_fill(fill, known, hole, body.w, body.h);
            }
        }
        for (i32 y = 0; y < fine.h; ++y)
            for (i32 x = 0; x < fine.w; ++x) {
                const usize i = fine.at(x, y);
                const u8 a = body.rgba[i * 4 + 3];
                if (!a || (top[l] && fine.domain[i] != 1)) continue;
                f32 k = soft(i, x, y, static_cast<u8>(l));
                const u8* c = &body.rgba[i * 4];
                u8 painted[3];
                if (hole[i]) {
                    k = 1.0f;
                    for (u32 q = 0; q < 3; ++q) painted[q] = to_srgb(fill[i * 3 + q]);
                    c = painted;
                } else if (!behind[l] && mine[i] == kTorso) {
                    // Na junta, o tronco e o membro dividem os mesmos pixels.
                    k = std::max(k, 1.0f - sstep(0.4f, 0.8f, (image_point(x, y) - b.root).length() / b.radius));
                }
                if (!(k > 0.0f)) continue;
                for (u32 q = 0; q < 3; ++q) out[i * 4 + q] = c[q];
                out[i * 4 + 3] = static_cast<u8>(static_cast<f32>(a) * std::min(k, 1.0f) + 0.5f);
            }
        parts[l] = trim(kPartArmLeft + l, out, box);
        if (!parts[l].w) continue;
        limbs[l] = b;
        limbs[l].found = true;
        ++made;
    }
    if (!made) return 0;
    // O tronco sem os membros.
    {
        std::vector<u8> hole(bn, 0), out = body.rgba;
        std::vector<f32> keep(bn, 0.0f);
        bool any = false;
        for (usize i = 0; i < bn; ++i)
            if (mine[i] < kLimbCount && parts[mine[i]].w) {
                const Vec2 p = image_point(static_cast<i32>(i % body.w), static_cast<i32>(i / body.w));
                const LimbBones& b = bones[mine[i]].b;
                // O ombro (e o quadril) redondo fica também no tronco, como foi desenhado.
                const f32 rim = (p - b.root).length() / b.radius, shared = behind[mine[i]] ? 0.0f : under[i] ? 1.0f - sstep(0.6f, 0.85f, rim) : 1.0f - sstep(0.74f, 0.8f, rim);
                if (shared >= 1.0f) continue;
                if (under[i]) { hole[i] = 1; any = true; keep[i] = shared; }
                else out[i * 4 + 3] = static_cast<u8>(static_cast<f32>(out[i * 4 + 3]) * shared + 0.5f);
            }
        if (any) {
            std::vector<u8> known = sources(kTorso);
            if (std::none_of(known.begin(), known.end(), [](u8 k) { return k != 0; })) for (usize i = 0; i < bn; ++i) known[i] = mine[i] == kTorso ? 1 : 0;
            // A roupa atrás do braço, nas cores chapadas do próprio tronco. A rede de
            // preenchimento inventava coisas (olho, prédio) num buraco grande de
            // desenho; o borrão liso parecia mancha.
            membrane_fill(rgb, known, hole, body.w, body.h);
            if (set.drawing) cel_fill(rgb, known, hole, body.w, body.h);
            else (void)inpaint_fill(rgb, known, hole, body.w, body.h);
            for (usize i = 0; i < bn; ++i) if (hole[i])
                for (u32 k = 0; k < 3; ++k) out[i * 4 + k] = static_cast<u8>(std::lround(static_cast<f32>(to_srgb(rgb[i * 3 + k])) * (1.0f - keep[i]) + static_cast<f32>(out[i * 4 + k]) * keep[i]));
        }
        Part torso = trim(kPartBody, out, box);
        if (!torso.w) { for (LimbBones& l : limbs) l = LimbBones{}; return 0; }
        *std::find_if(set.parts.begin(), set.parts.end(), [](const Part& p) { return p.role == kPartBody; }) = std::move(torso);
    }
    // Pernas atrás (ou logo na frente) do corpo; braços depois do pescoço, ou por cima de tudo.
    std::vector<Part> order;
    const auto put = [&](u32 l) { if (parts[l].w) { order.push_back(std::move(parts[l])); parts[l] = Part{}; } };
    const bool neck = std::any_of(set.parts.begin(), set.parts.end(), [](const Part& p) { return p.role == kPartNeck; });
    // De dois braços, o da ponta mais certa é o que está na frente.
    const u32 first = bones[kArmLeft].trust > bones[kArmRight].trust ? u32{kArmRight} : u32{kArmLeft};
    for (Part& p : set.parts) {
        const u32 role = p.role;
        if (role == kPartBody) for (const u32 l : {u32{kLegLeft}, u32{kLegRight}}) if (behind[l]) put(l);
        order.push_back(std::move(p));
        if (role == kPartBody) for (const u32 l : {u32{kLegLeft}, u32{kLegRight}}) put(l);
        if (role == (neck ? kPartNeck : kPartBody)) for (const u32 l : {first, first ^ 1u}) if (!top[l]) put(l);
    }
    for (const u32 l : {first, first ^ 1u}) put(l);
    set.parts = std::move(order);
    return made;
}

// =============================================================================
//  Movimento
// =============================================================================

namespace {

/// Para que lado o cotovelo/joelho dobra: fecha mais o ângulo que o desenho já
/// tem; num membro esticado, para dentro.
f32 fold_of(const LimbBones& b, f32 outward) noexcept {
    const Vec2 upper = b.mid - b.root, lower = b.end - b.mid;
    const f32 sine = (upper.x * lower.y - upper.y * lower.x) / (std::max(upper.length(), 1.0f) * std::max(lower.length(), 1.0f));
    return std::fabs(sine) > 0.17f ? (sine > 0.0f ? 1.0f : -1.0f) : -outward;
}

/// Quanto o osso abre para fora do corpo: 0 = para baixo, 90 = na horizontal, 180 = para cima.
f32 opening(Vec2 d, f32 outward) noexcept {
    f32 a = outward * (std::atan2(d.y, d.x) * kRad2Deg - 90.0f);
    while (a > 180.0f) a -= 360.0f;
    while (a <= -180.0f) a += 360.0f;
    return a;
}

} // namespace

bool body_pose(const Rig& rig, u32 pose, f32 (&degrees)[kLimbParams], bool (&on)[kLimbParams]) noexcept {
    for (u32 i = 0; i < kLimbParams; ++i) { degrees[i] = 0.0f; on[i] = false; }
    if (pose >= kBodyPoseCount) return false;
    // Abertura do braço e do antebraço (ou da coxa e da canela), por membro; 999 = não mexe.
    static constexpr f32 kKeep = 999.0f;
    static constexpr f32 kTarget[kBodyPoseCount][kLimbCount][2] = {
        {{0, 0}, {0, 0}, {0, 0}, {0, 0}},
        {{86, 88}, {86, 88}, {kKeep, 0}, {kKeep, 0}},
        {{148, 170}, {148, 170}, {kKeep, 0}, {kKeep, 0}},
        {{kKeep, 0}, {70, 168}, {kKeep, 0}, {kKeep, 0}},
        {{42, -48}, {42, -48}, {kKeep, 0}, {kKeep, 0}},
        {{20, 12}, {20, 12}, {16, 4}, {16, 4}},
    };
    bool any = false;
    for (u32 l = 0; l < kLimbCount; ++l) {
        // Só um braço à vista: é ele que acena.
        const u32 from = pose == 3 && l < kLegLeft && !rig.limb[kArmRight].found ? l ^ 1u : l;
        const LimbBones& b = rig.limb[l];
        const u32 leg = l >= kLegLeft ? 6u : 0u, side = l & 1u;
        if (!b.found) continue;
        if (pose == 0) {
            for (u32 k = 0; k < 3; ++k) on[leg + 2 * k + side] = true;
            any = true;
            continue;
        }
        const f32* want = kTarget[pose][from];
        if (want[0] == kKeep) continue;
        const f32 outward = side ? -1.0f : 1.0f, upper = opening(b.mid - b.root, outward), lower = opening(b.end - b.mid, outward);
        const f32 high = l < kLegLeft ? 120.0f : 60.0f, low = l < kLegLeft ? -60.0f : -45.0f, bend = l < kLegLeft ? 100.0f : 80.0f;
        f32 lift = clampf(want[0] - upper, low, high);
        if (b.hand && !b.bends) lift = clampf(lift, -35.0f, 35.0f);   // braço dobrado: uma peça só
        degrees[leg + side] = lift;
        on[leg + side] = any = true;
        if (!b.bends) continue;
        f32 turned = want[1] - (lower + lift);
        while (turned > 180.0f) turned -= 360.0f;
        while (turned <= -180.0f) turned += 360.0f;
        degrees[leg + 2 + side] = clampf(outward * fold_of(b, outward) * turned, -bend, bend);
        on[leg + 2 + side] = on[leg + 4 + side] = true;
    }
    return any;
}

Vec2 limb_displace(const Rig& rig, const Pose& pose, u32 limb, Vec2 p) noexcept {
    if (limb >= kLimbCount) return p;
    const LimbBones& b = rig.limb[limb];
    const f32 (&angle)[3] = pose.limb[limb];
    if (!b.found || (angle[0] == 0.0f && angle[1] == 0.0f && angle[2] == 0.0f)) return p;
    const f32 r = std::max(b.radius, 1.0f), outward = (limb & 1u) ? -1.0f : 1.0f;
    const Vec2 upper = b.mid - b.root;
    const f32 length = std::max(upper.length(), 1.0f);
    const f32 fold = fold_of(b, outward);
    const f32 toUpper = to_segment(p, b.root, b.mid), toLower = to_segment(p, b.mid, b.end), toTip = to_segment(p, b.end, b.tip);
    const f32 bend = 0.8f * std::min(r, 0.5f * length);
    Vec2 q = p;
    if (b.hand && angle[2] != 0.0f) q = turn(q, b.end, outward * angle[2] * sstep(-0.6f * bend, 0.6f * bend, std::min(toUpper, toLower) - toTip));
    if (b.bends && angle[1] != 0.0f) q = turn(q, b.mid, fold * angle[1] * sstep(-bend, bend, toUpper - std::min(toLower, toTip)));
    if (angle[0] != 0.0f) {
        f32 w = sstep(-0.6f * r, 0.9f * r, inner(p - b.root, upper) / length);
        // O antebraço que volta para perto do ombro vai inteiro com o braço.
        if (b.hand || b.bends) {
            const f32 far = std::min(toLower, toTip);
            w = std::max(w, b.bends ? sstep(-bend, bend, toUpper - far) : 1.0f - sstep(0.5f * r, 1.1f * r, far));
        }
        q = turn(q, b.root, outward * angle[0] * w);
    }
    return q;
}

} // namespace aurea::face_rig
