#pragma once
// Aurea / character / TraceTools.hpp — peças do autotrace: Lab, paleta, corte
// mínimo, expansão de rótulos, filtro guiado, superpixels e máscaras. Interno.
#include "aurea/core/Math.hpp"
#include "aurea/core/Types.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <deque>
#include <limits>
#include <vector>

namespace aurea::character::trace {

inline f32 sstep(f32 a, f32 b, f32 x) noexcept {
    const f32 t = clampf((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

struct Lab { f32 l = 0.0f, a = 0.0f, b = 0.0f; };

inline Lab to_lab(f32 r, f32 g, f32 b) noexcept {
    const auto lin = [](f32 v) { v /= 255.0f; return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); };
    const auto f = [](f32 t) { return t > 0.008856f ? std::cbrt(t) : 7.787f * t + 16.0f / 116.0f; };
    const f32 lr = lin(r), lg = lin(g), lb = lin(b);
    const f32 x = f((0.4124f * lr + 0.3576f * lg + 0.1805f * lb) / 0.95047f), y = f(0.2126f * lr + 0.7152f * lg + 0.0722f * lb),
              z = f((0.0193f * lr + 0.1192f * lg + 0.9505f * lb) / 1.08883f);
    return Lab{116.0f * y - 16.0f, 500.0f * (x - y), 200.0f * (y - z)};
}

inline f32 dist(const Lab& p, const Lab& q, f32 wl = 0.6f) noexcept {
    const f32 l = p.l - q.l, a = p.a - q.a, b = p.b - q.b;
    return std::sqrt(wl * l * l + a * a + b * b);
}

/// Paleta: k-médias determinística (sementes mais distantes), com o peso de cada cor.
struct Palette {
    std::vector<Lab> c;
    std::vector<f32> w;
    [[nodiscard]] f32 distance(const Lab& p) const noexcept {
        f32 best = 1e9f;
        for (const Lab& k : c) best = std::min(best, dist(p, k));
        return best;
    }
    [[nodiscard]] bool empty() const noexcept { return c.empty(); }
};

inline Palette palette(const std::vector<Lab>& s, u32 k, f32 minShare) {
    Palette p;
    if (s.size() < 12) return p;
    const usize step = std::max<usize>(1, s.size() / 12000);
    std::vector<Lab> x;
    for (usize i = 0; i < s.size(); i += step) x.push_back(s[i]);
    Lab mean;
    for (const Lab& v : x) { mean.l += v.l; mean.a += v.a; mean.b += v.b; }
    const f32 inv = 1.0f / static_cast<f32>(x.size());
    mean = Lab{mean.l * inv, mean.a * inv, mean.b * inv};
    usize first = 0;
    for (usize i = 1; i < x.size(); ++i) if (dist(x[i], mean) < dist(x[first], mean)) first = i;
    std::vector<Lab> c{x[first]};
    std::vector<f32> d(x.size(), 1e9f);
    while (c.size() < k) {
        usize far = 0;
        for (usize i = 0; i < x.size(); ++i) {
            d[i] = std::min(d[i], dist(x[i], c.back()));
            if (d[i] > d[far]) far = i;
        }
        if (d[far] < 4.0f) break;
        c.push_back(x[far]);
    }
    std::vector<f32> n(c.size());
    for (u32 it = 0; it < 12; ++it) {
        std::vector<Lab> sum(c.size());
        std::fill(n.begin(), n.end(), 0.0f);
        for (const Lab& v : x) {
            usize b = 0;
            f32 bd = 1e9f;
            for (usize j = 0; j < c.size(); ++j) { const f32 e = dist(v, c[j]); if (e < bd) { bd = e; b = j; } }
            sum[b].l += v.l; sum[b].a += v.a; sum[b].b += v.b; n[b] += 1.0f;
        }
        for (usize j = 0; j < c.size(); ++j) if (n[j] > 0.0f) c[j] = Lab{sum[j].l / n[j], sum[j].a / n[j], sum[j].b / n[j]};
    }
    for (usize j = 0; j < c.size(); ++j)
        if (n[j] * inv >= minShare) { p.c.push_back(c[j]); p.w.push_back(n[j] * inv); }
    return p;
}

/// Corte mínimo (Dinic) em grafo pequeno; capacidades inteiras.
class Cut {
public:
    explicit Cut(u32 n) : head_(static_cast<usize>(n) + 2, -1), s_(static_cast<i32>(n)), t_(static_cast<i32>(n) + 1) {}
    void from_source(u32 i, i32 cap) { if (cap > 0) edge(s_, static_cast<i32>(i), cap); }
    void to_sink(u32 i, i32 cap) { if (cap > 0) edge(static_cast<i32>(i), t_, cap); }
    void edge(i32 a, i32 b, i32 cap) { half(a, b, cap); half(b, a, 0); }
    /// 1 = lado da FONTE.
    std::vector<u8> solve() {
        const usize n = head_.size();
        std::vector<i32> level(n), it(n), path;
        for (;;) {
            std::fill(level.begin(), level.end(), -1);
            std::deque<i32> q{s_};
            at(level, s_) = 0;
            while (!q.empty()) {
                const i32 v = q.front();
                q.pop_front();
                for (i32 e = at(head_, v); e >= 0; e = at(next_, e)) {
                    const i32 u = at(to_, e);
                    if (at(cap_, e) > 0 && at(level, u) < 0) { at(level, u) = at(level, v) + 1; q.push_back(u); }
                }
            }
            if (at(level, t_) < 0) break;
            it = head_;
            path.clear();
            i32 v = s_;
            for (;;) {
                if (v == t_) {
                    i32 f = std::numeric_limits<i32>::max();
                    for (i32 e : path) f = std::min(f, at(cap_, e));
                    usize back = 0;
                    for (usize i = path.size(); i-- > 0;) {
                        at(cap_, path[i]) -= f;
                        at(cap_, path[i] ^ 1) += f;
                        if (at(cap_, path[i]) == 0) back = i;
                    }
                    v = at(to_, path[back] ^ 1);
                    path.resize(back);
                    continue;
                }
                i32& e = at(it, v);
                while (e >= 0 && !(at(cap_, e) > 0 && at(level, at(to_, e)) == at(level, v) + 1)) e = at(next_, e);
                if (e >= 0) { path.push_back(e); v = at(to_, e); continue; }
                if (v == s_) break;
                at(level, v) = -1;
                v = at(to_, path.back() ^ 1);
                path.pop_back();
            }
        }
        std::vector<u8> side(n - 2, 0);
        for (usize i = 0; i + 2 < n; ++i) side[i] = level[i] >= 0 ? 1 : 0;
        return side;
    }
private:
    static i32& at(std::vector<i32>& v, i32 i) noexcept { return v[static_cast<usize>(i)]; }
    void half(i32 a, i32 b, i32 cap) {
        to_.push_back(b);
        cap_.push_back(cap);
        next_.push_back(at(head_, a));
        at(head_, a) = static_cast<i32>(to_.size()) - 1;
    }
    std::vector<i32> head_, to_, cap_, next_;
    i32 s_, t_;
};

struct Link { u32 a = 0, b = 0; f32 w = 0.0f; };

/// Potts por expansão: `cost[i*K + l]`. `label` entra com o palpite e sai com a solução.
inline void expand(const std::vector<f32>& cost, u32 K, const std::vector<Link>& links, std::vector<u8>& label) {
    const u32 n = static_cast<u32>(label.size());
    constexpr f32 Q = 1000.0f;
    const auto energy = [&](const std::vector<u8>& l) {
        f64 e = 0.0;
        for (u32 i = 0; i < n; ++i) e += cost[static_cast<usize>(i) * K + l[i]];
        for (const Link& k : links) if (l[k.a] != l[k.b]) e += k.w;
        return e;
    };
    f64 now = energy(label);
    for (u32 round = 0; round < 4; ++round) {
        bool changed = false;
        for (u32 a = 0; a < K; ++a) {
            std::vector<f32> keep(n), take(n);
            for (u32 i = 0; i < n; ++i) { keep[i] = cost[static_cast<usize>(i) * K + label[i]]; take[i] = cost[static_cast<usize>(i) * K + a]; }
            Cut g(n);
            for (const Link& k : links) {
                // 0 = fica (fonte), 1 = vira `a` (Kolmogorov–Zabih, Potts).
                const f32 A = label[k.a] != label[k.b] ? k.w : 0.0f, B = label[k.a] != a ? k.w : 0.0f, C = label[k.b] != a ? k.w : 0.0f;
                take[k.a] += C - A;
                take[k.b] -= C;
                const i32 cap = static_cast<i32>(std::max(B + C - A, 0.0f) * Q);
                if (cap > 0) g.edge(static_cast<i32>(k.a), static_cast<i32>(k.b), cap);
            }
            // Cortar fonte→i (i vira `a`) custa take; cortar i→sumidouro (i fica) custa keep.
            for (u32 i = 0; i < n; ++i) {
                const f32 m = std::min(keep[i], take[i]);
                g.from_source(i, static_cast<i32>(std::min(take[i] - m, 1e5f) * Q));
                g.to_sink(i, static_cast<i32>(std::min(keep[i] - m, 1e5f) * Q));
            }
            const std::vector<u8> stay = g.solve();
            std::vector<u8> next = label;
            for (u32 i = 0; i < n; ++i) if (!stay[i]) next[i] = static_cast<u8>(a);
            const f64 e = energy(next);
            if (e < now - 1e-4) { now = e; label.swap(next); changed = true; }
        }
        if (!changed) break;
    }
}

/// Média em caixa de raio r (1 canal), com a borda contada certo.
inline void box_mean(const std::vector<f32>& in, u32 w, u32 h, i32 r, std::vector<f32>& out, std::vector<f32>& tmp) {
    out.resize(in.size());
    tmp.resize(in.size());
    const i32 W = static_cast<i32>(w), H = static_cast<i32>(h);
    for (i32 y = 0; y < H; ++y) {
        const f32* s = &in[static_cast<usize>(y) * w];
        f32* d = &tmp[static_cast<usize>(y) * w];
        f64 sum = 0.0;
        for (i32 x = 0; x <= std::min(r, W - 1); ++x) sum += s[x];
        for (i32 x = 0; x < W; ++x) {
            d[x] = static_cast<f32>(sum / static_cast<f64>(std::min(x + r, W - 1) - std::max(x - r, 0) + 1));
            if (x + r + 1 < W) sum += s[x + r + 1];
            if (x - r >= 0) sum -= s[x - r];
        }
    }
    std::vector<f64> col(w, 0.0);
    for (i32 y = 0; y <= std::min(r, H - 1); ++y) for (u32 x = 0; x < w; ++x) col[x] += tmp[static_cast<usize>(y) * w + x];
    for (i32 y = 0; y < H; ++y) {
        const f64 inv = 1.0 / static_cast<f64>(std::min(y + r, H - 1) - std::max(y - r, 0) + 1);
        for (u32 x = 0; x < w; ++x) out[static_cast<usize>(y) * w + x] = static_cast<f32>(col[x] * inv);
        if (y + r + 1 < H) for (u32 x = 0; x < w; ++x) col[x] += tmp[static_cast<usize>(y + r + 1) * w + x];
        if (y - r >= 0) for (u32 x = 0; x < w; ++x) col[x] -= tmp[static_cast<usize>(y - r) * w + x];
    }
}

/// Filtro guiado com guia de cor (He et al.): a guia fica pronta para várias máscaras.
class Guided {
public:
    Guided(const std::vector<Lab>& g, u32 w, u32 h, i32 r, f32 eps) : g_(g), w_(w), h_(h), r_(r) {
        const usize n = g.size();
        std::vector<f32> v(n), m;
        for (u32 k = 0; k < 3; ++k) {
            for (usize i = 0; i < n; ++i) v[i] = channel(g[i], k);
            box_mean(v, w, h, r, mean_[k], tmp_);
        }
        std::vector<f32> cov[6];
        u32 at = 0;
        for (u32 p = 0; p < 3; ++p)
            for (u32 q = p; q < 3; ++q, ++at) {
                for (usize i = 0; i < n; ++i) v[i] = channel(g[i], p) * channel(g[i], q);
                box_mean(v, w, h, r, m, tmp_);
                cov[at].resize(n);
                for (usize i = 0; i < n; ++i) cov[at][i] = m[i] - mean_[p][i] * mean_[q][i] + (p == q ? eps : 0.0f);
            }
        for (auto& k : inv_) k.resize(n);
        for (usize i = 0; i < n; ++i) {
            const f64 a = cov[0][i], b = cov[1][i], c = cov[2][i], d = cov[3][i], e = cov[4][i], f = cov[5][i];
            const f64 A = d * f - e * e, B = c * e - b * f, C = b * e - c * d, det = a * A + b * B + c * C, k = 1.0 / std::max(det, 1e-18);
            inv_[0][i] = static_cast<f32>(A * k); inv_[1][i] = static_cast<f32>(B * k); inv_[2][i] = static_cast<f32>(C * k);
            inv_[3][i] = static_cast<f32>((a * f - c * c) * k); inv_[4][i] = static_cast<f32>((b * c - a * e) * k); inv_[5][i] = static_cast<f32>((a * d - b * b) * k);
        }
    }
    void run(const std::vector<f32>& p, std::vector<f32>& out) {
        const usize n = g_.size();
        std::vector<f32> mp, v(n), c[3], a[3], b(n);
        box_mean(p, w_, h_, r_, mp, tmp_);
        for (u32 k = 0; k < 3; ++k) {
            for (usize i = 0; i < n; ++i) v[i] = channel(g_[i], k) * p[i];
            box_mean(v, w_, h_, r_, c[k], tmp_);
            for (usize i = 0; i < n; ++i) c[k][i] -= mean_[k][i] * mp[i];
            a[k].resize(n);
        }
        for (usize i = 0; i < n; ++i) {
            a[0][i] = inv_[0][i] * c[0][i] + inv_[1][i] * c[1][i] + inv_[2][i] * c[2][i];
            a[1][i] = inv_[1][i] * c[0][i] + inv_[3][i] * c[1][i] + inv_[4][i] * c[2][i];
            a[2][i] = inv_[2][i] * c[0][i] + inv_[4][i] * c[1][i] + inv_[5][i] * c[2][i];
            b[i] = mp[i] - a[0][i] * mean_[0][i] - a[1][i] * mean_[1][i] - a[2][i] * mean_[2][i];
        }
        box_mean(b, w_, h_, r_, out, tmp_);
        for (u32 k = 0; k < 3; ++k) {
            box_mean(a[k], w_, h_, r_, v, tmp_);
            for (usize i = 0; i < n; ++i) out[i] += v[i] * channel(g_[i], k);
        }
    }
private:
    static f32 channel(const Lab& p, u32 k) noexcept { return 0.01f * (k == 0 ? p.l : k == 1 ? p.a : p.b); }
    const std::vector<Lab>& g_;
    u32 w_, h_;
    i32 r_;
    std::vector<f32> mean_[3], inv_[6], tmp_;
};

/// Máximo/mínimo em janela quadrada (2r+1), separável.
inline void extreme(std::vector<f32>& v, u32 w, u32 h, i32 r, bool maximum) {
    std::vector<f32> line;
    const auto pass = [&](usize start, usize stride, i32 n) {
        line.resize(static_cast<usize>(n));
        for (i32 i = 0; i < n; ++i) line[static_cast<usize>(i)] = v[start + static_cast<usize>(i) * stride];
        for (i32 i = 0; i < n; ++i) {
            f32 m = line[static_cast<usize>(i)];
            for (i32 k = std::max(0, i - r); k <= std::min(n - 1, i + r); ++k)
                m = maximum ? std::max(m, line[static_cast<usize>(k)]) : std::min(m, line[static_cast<usize>(k)]);
            v[start + static_cast<usize>(i) * stride] = m;
        }
    };
    for (u32 y = 0; y < h; ++y) pass(static_cast<usize>(y) * w, 1, static_cast<i32>(w));
    for (u32 x = 0; x < w; ++x) pass(x, w, static_cast<i32>(h));
}

inline void morph(std::vector<u8>& m, u32 w, u32 h, i32 r, bool dilate) {
    if (r <= 0) return;
    std::vector<f32> v(m.begin(), m.end());
    extreme(v, w, h, r, dilate);
    for (usize i = 0; i < m.size(); ++i) m[i] = v[i] > 0.5f ? 1 : 0;
}

inline bool inside(const std::vector<Vec2>& poly, f32 x, f32 y) noexcept {
    bool in = false;
    for (usize i = 0, j = poly.size() - 1; i < poly.size(); j = i++)
        if ((poly[i].y > y) != (poly[j].y > y) && x < (poly[j].x - poly[i].x) * (y - poly[i].y) / (poly[j].y - poly[i].y) + poly[i].x) in = !in;
    return in;
}

/// Distância com sinal ao polígono (− dentro), px.
inline f32 signed_distance(const std::vector<Vec2>& poly, f32 x, f32 y) noexcept {
    f32 best = 1e30f;
    for (usize i = 0, j = poly.size() - 1; i < poly.size(); j = i++) {
        const f32 ex = poly[i].x - poly[j].x, ey = poly[i].y - poly[j].y, wx = x - poly[j].x, wy = y - poly[j].y;
        const f32 t = clampf((wx * ex + wy * ey) / std::max(ex * ex + ey * ey, 1e-9f), 0.0f, 1.0f);
        best = std::min(best, std::hypot(wx - ex * t, wy - ey * t));
    }
    return inside(poly, x, y) ? -best : best;
}

inline std::vector<Vec2> convex(std::vector<Vec2> p) {
    if (p.size() < 3) return p;
    std::sort(p.begin(), p.end(), [](Vec2 a, Vec2 b) { return a.x < b.x || (a.x == b.x && a.y < b.y); });
    std::vector<Vec2> h(p.size() * 2);
    usize k = 0;
    const auto cross = [](Vec2 o, Vec2 a, Vec2 b) { return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x); };
    for (usize i = 0; i < p.size(); ++i) { while (k >= 2 && cross(h[k - 2], h[k - 1], p[i]) <= 0.0f) --k; h[k++] = p[i]; }
    for (usize i = p.size() - 1, t = k + 1; i-- > 0;) { while (k >= t && cross(h[k - 2], h[k - 1], p[i]) <= 0.0f) --k; h[k++] = p[i]; }
    h.resize(k > 1 ? k - 1 : k);
    return h;
}

/// Componentes ligados (8) de uma máscara: rótulo (−1 = fora) e área de cada um.
inline u32 components(const std::vector<u8>& m, u32 w, u32 h, std::vector<i32>& id, std::vector<u32>& area) {
    id.assign(m.size(), -1);
    area.clear();
    std::vector<u32> stack;
    for (usize s = 0; s < m.size(); ++s) {
        if (!m[s] || id[s] >= 0) continue;
        const i32 k = static_cast<i32>(area.size());
        area.push_back(0);
        id[s] = k;
        stack.push_back(static_cast<u32>(s));
        while (!stack.empty()) {
            const u32 i = stack.back();
            stack.pop_back();
            ++area[static_cast<usize>(k)];
            const i32 x = static_cast<i32>(i % w), y = static_cast<i32>(i / w);
            for (i32 ny = std::max(0, y - 1); ny <= std::min(static_cast<i32>(h) - 1, y + 1); ++ny)
                for (i32 nx = std::max(0, x - 1); nx <= std::min(static_cast<i32>(w) - 1, x + 1); ++nx) {
                    const usize q = static_cast<usize>(ny) * w + static_cast<usize>(nx);
                    if (m[q] && id[q] < 0) { id[q] = k; stack.push_back(static_cast<u32>(q)); }
                }
        }
    }
    return static_cast<u32>(area.size());
}

/// Distância (xadrez/4-vizinhos, 3-4) até o pixel mais perto fora da máscara, px.
inline std::vector<f32> inner_distance(const std::vector<u8>& m, u32 w, u32 h) {
    const i32 W = static_cast<i32>(w), H = static_cast<i32>(h);
    std::vector<f32> d(m.size());
    for (usize i = 0; i < m.size(); ++i) d[i] = m[i] ? 1e6f : 0.0f;
    const auto relax = [&](i32 x, i32 y, i32 dx, i32 dy, f32 c) {
        const i32 nx = x + dx, ny = y + dy;
        if (nx < 0 || ny < 0 || nx >= W || ny >= H) return;
        f32& v = d[static_cast<usize>(y) * w + static_cast<usize>(x)];
        v = std::min(v, d[static_cast<usize>(ny) * w + static_cast<usize>(nx)] + c);
    };
    for (i32 y = 0; y < H; ++y) for (i32 x = 0; x < W; ++x) { relax(x, y, -1, 0, 1.0f); relax(x, y, 0, -1, 1.0f); relax(x, y, -1, -1, 1.4f); relax(x, y, 1, -1, 1.4f); }
    for (i32 y = H; y-- > 0;) for (i32 x = W; x-- > 0;) { relax(x, y, 1, 0, 1.0f); relax(x, y, 0, 1, 1.0f); relax(x, y, 1, 1, 1.4f); relax(x, y, -1, 1, 1.4f); }
    return d;
}

/// As áreas de tinta chapada de um desenho: cada uma é cercada por traço ou por
/// uma mudança de cor. `id` < 0 = traço ou borda suave (ainda sem dono).
struct Flats {
    std::vector<i32> id;
    std::vector<u32> area;
    std::vector<Lab> color;     ///< média
    std::vector<f32> spread;    ///< desvio da cor: alto = degradê ou textura
    std::vector<f32> core;      ///< maior distância até a borda, px: baixo = só uma tira
};

/// `wall` = traço. Um vão no traço menor que 2·ball não junta duas áreas.
inline Flats flat_regions(const std::vector<Lab>& lab, const std::vector<u8>& vis, const std::vector<u8>& wall, u32 w, u32 h, f32 ball) {
    const usize n = lab.size();
    const i32 W = static_cast<i32>(w), H = static_cast<i32>(h);
    std::vector<u8> open(n, 0);
    for (i32 y = 0; y < H; ++y)
        for (i32 x = 0; x < W; ++x) {
            const usize i = static_cast<usize>(y) * w + static_cast<usize>(x);
            if (!vis[i] || wall[i]) continue;
            f32 step = 0.0f;
            if (x + 1 < W) step = std::max(step, dist(lab[i], lab[i + 1]));
            if (x > 0) step = std::max(step, dist(lab[i], lab[i - 1]));
            if (y + 1 < H) step = std::max(step, dist(lab[i], lab[i + w]));
            if (y > 0) step = std::max(step, dist(lab[i], lab[i - w]));
            open[i] = step < 5.5f;
        }
    const std::vector<f32> depth = inner_distance(open, w, h);
    Flats f;
    f.id.assign(n, -1);
    std::vector<u32> stack, edge, next;
    for (f32 r = ball; ; r = r > 1.0f ? std::max(0.5f * r, 1.0f) : 0.0f) {
        const i32 first = static_cast<i32>(f.area.size());
        for (usize s = 0; s < n; ++s) {
            if (f.id[s] >= 0 || !open[s] || depth[s] <= r) continue;
            const i32 k = static_cast<i32>(f.area.size());
            f.area.push_back(0);
            f.id[s] = k;
            stack.assign(1, static_cast<u32>(s));
            while (!stack.empty()) {
                const u32 i = stack.back();
                stack.pop_back();
                edge.push_back(i);
                const i32 x = static_cast<i32>(i % w), y = static_cast<i32>(i / w);
                const i32 nb[4][2] = {{x - 1, y}, {x + 1, y}, {x, y - 1}, {x, y + 1}};
                for (const auto& p : nb) {
                    if (p[0] < 0 || p[1] < 0 || p[0] >= W || p[1] >= H) continue;
                    const usize q = static_cast<usize>(p[1]) * w + static_cast<usize>(p[0]);
                    if (f.id[q] < 0 && open[q] && depth[q] > r) { f.id[q] = k; stack.push_back(static_cast<u32>(q)); }
                }
            }
        }
        // De volta até a parede, todas juntas e só o que a bola tirou.
        for (i32 step = static_cast<i32>(std::ceil(r)) + 1; step > 0 && !edge.empty(); --step) {
            next.clear();
            for (const u32 i : edge) {
                const i32 x = static_cast<i32>(i % w), y = static_cast<i32>(i / w);
                const i32 nb[4][2] = {{x - 1, y}, {x + 1, y}, {x, y - 1}, {x, y + 1}};
                for (const auto& p : nb) {
                    if (p[0] < 0 || p[1] < 0 || p[0] >= W || p[1] >= H) continue;
                    const usize q = static_cast<usize>(p[1]) * w + static_cast<usize>(p[0]);
                    if (f.id[q] >= 0 || !open[q] || f.id[i] < first) continue;
                    f.id[q] = f.id[i];
                    next.push_back(static_cast<u32>(q));
                }
            }
            edge.swap(next);
        }
        edge.clear();
        if (r <= 0.0f) break;
    }
    f.color.assign(f.area.size(), Lab{});
    f.core.assign(f.area.size(), 0.0f);
    for (usize i = 0; i < n; ++i) if (f.id[i] >= 0) { f32& v = f.core[static_cast<usize>(f.id[i])]; v = std::max(v, depth[i]); }
    f.spread.assign(f.area.size(), 0.0f);
    for (usize i = 0; i < n; ++i) {
        if (f.id[i] < 0) continue;
        const usize k = static_cast<usize>(f.id[i]);
        ++f.area[k];
        f.color[k].l += lab[i].l; f.color[k].a += lab[i].a; f.color[k].b += lab[i].b;
    }
    for (usize k = 0; k < f.area.size(); ++k) { const f32 q = 1.0f / static_cast<f32>(std::max(f.area[k], 1u)); f.color[k] = Lab{f.color[k].l * q, f.color[k].a * q, f.color[k].b * q}; }
    for (usize i = 0; i < n; ++i) if (f.id[i] >= 0) { const usize k = static_cast<usize>(f.id[i]); const f32 e = dist(lab[i], f.color[k]); f.spread[k] += e * e; }
    for (usize k = 0; k < f.area.size(); ++k) f.spread[k] = std::sqrt(f.spread[k] / static_cast<f32>(std::max(f.area[k], 1u)));
    return f;
}

/// Superpixels (SLIC em Lab), cada um ligado; a cor é a da tinta, sem o traço.
struct Super {
    u32 count = 0;
    std::vector<u32> id;
    std::vector<Lab> color;
    std::vector<Vec2> center;
    std::vector<f32> area, line;   ///< `line` = fração que é traço
    std::vector<Link> links;       ///< w = comprimento da fronteira (px)
};

inline Super superpixels(const std::vector<Lab>& lab, const std::vector<u8>& vis, const std::vector<f32>& line, u32 w, u32 h, f32 size, f32 compact) {
    const i32 W = static_cast<i32>(w), H = static_cast<i32>(h), S = std::max(3, static_cast<i32>(std::lround(size)));
    struct C { f32 l, a, b, x, y; };
    std::vector<C> c;
    for (i32 y = S / 2; y < H + S / 2; y += S)
        for (i32 x = S / 2; x < W + S / 2; x += S) {
            const i32 px = std::min(x, W - 1), py = std::min(y, H - 1);
            const Lab& p = lab[static_cast<usize>(py) * w + static_cast<usize>(px)];
            c.push_back({p.l, p.a, p.b, static_cast<f32>(px), static_cast<f32>(py)});
        }
    std::vector<u32> id(lab.size(), 0);
    std::vector<f32> best(lab.size());
    const f32 k = compact * compact / static_cast<f32>(S * S);
    for (u32 it = 0; it < 6; ++it) {
        std::fill(best.begin(), best.end(), 1e30f);
        for (usize j = 0; j < c.size(); ++j) {
            const C& q = c[j];
            const i32 x0 = std::max(0, static_cast<i32>(q.x) - S), x1 = std::min(W - 1, static_cast<i32>(q.x) + S);
            const i32 y0 = std::max(0, static_cast<i32>(q.y) - S), y1 = std::min(H - 1, static_cast<i32>(q.y) + S);
            for (i32 y = y0; y <= y1; ++y)
                for (i32 x = x0; x <= x1; ++x) {
                    const usize i = static_cast<usize>(y) * w + static_cast<usize>(x);
                    const Lab& p = lab[i];
                    const f32 dl = p.l - q.l, da = p.a - q.a, db = p.b - q.b, dx = static_cast<f32>(x) - q.x, dy = static_cast<f32>(y) - q.y;
                    const f32 d = dl * dl + da * da + db * db + k * (dx * dx + dy * dy);
                    if (d < best[i]) { best[i] = d; id[i] = static_cast<u32>(j); }
                }
        }
        std::vector<C> s(c.size(), C{0, 0, 0, 0, 0});
        std::vector<f32> n(c.size(), 0.0f);
        for (usize i = 0; i < lab.size(); ++i) {
            C& q = s[id[i]];
            q.l += lab[i].l; q.a += lab[i].a; q.b += lab[i].b; q.x += static_cast<f32>(i % w); q.y += static_cast<f32>(i / w);
            n[id[i]] += 1.0f;
        }
        for (usize j = 0; j < c.size(); ++j) if (n[j] > 0.0f) c[j] = C{s[j].l / n[j], s[j].a / n[j], s[j].b / n[j], s[j].x / n[j], s[j].y / n[j]};
    }
    // Ligação: cada pedaço solto vira o seu superpixel; os minúsculos entram no vizinho.
    constexpr u32 kFree = 0xffffffffu;
    Super r;
    r.id.assign(lab.size(), kFree);
    std::vector<u32> stack, piece;
    const usize minArea = static_cast<usize>(std::max(2, S * S / 12));
    for (usize s = 0; s < lab.size(); ++s) {
        if (r.id[s] != kFree) continue;
        piece.clear();
        stack.assign(1, static_cast<u32>(s));
        r.id[s] = r.count;
        u32 neighbor = kFree;
        while (!stack.empty()) {
            const u32 i = stack.back();
            stack.pop_back();
            piece.push_back(i);
            const i32 x = static_cast<i32>(i % w), y = static_cast<i32>(i / w);
            const i32 nb[4][2] = {{x - 1, y}, {x + 1, y}, {x, y - 1}, {x, y + 1}};
            for (const auto& p : nb) {
                if (p[0] < 0 || p[1] < 0 || p[0] >= W || p[1] >= H) continue;
                const usize q = static_cast<usize>(p[1]) * w + static_cast<usize>(p[0]);
                if (vis[q] != vis[s]) continue;
                if (r.id[q] == kFree) { if (id[q] == id[s]) { r.id[q] = r.count; stack.push_back(static_cast<u32>(q)); } }
                else if (r.id[q] != r.count) neighbor = r.id[q];
            }
        }
        if (piece.size() < minArea && neighbor != kFree) for (u32 i : piece) r.id[i] = neighbor;
        else ++r.count;
    }
    r.color.assign(r.count, Lab{});
    r.center.assign(r.count, Vec2{});
    r.area.assign(r.count, 0.0f);
    r.line.assign(r.count, 0.0f);
    std::vector<f32> cw(r.count, 0.0f);
    for (usize i = 0; i < lab.size(); ++i) {
        const u32 j = r.id[i];
        const f32 q = 1.0f - 0.97f * line[i];
        r.color[j].l += lab[i].l * q; r.color[j].a += lab[i].a * q; r.color[j].b += lab[i].b * q;
        cw[j] += q;
        r.center[j].x += static_cast<f32>(i % w); r.center[j].y += static_cast<f32>(i / w);
        r.area[j] += 1.0f;
        r.line[j] += line[i];
    }
    for (u32 j = 0; j < r.count; ++j) {
        const f32 a = std::max(r.area[j], 1.0f), q = std::max(cw[j], 1e-3f);
        r.color[j] = Lab{r.color[j].l / q, r.color[j].a / q, r.color[j].b / q};
        r.center[j] = Vec2{r.center[j].x / a, r.center[j].y / a};
        r.line[j] /= a;
    }
    std::vector<Link> raw;
    const auto edge = [&](usize i, usize q) {
        u32 a = r.id[i], b = r.id[q];
        if (a == b || vis[i] != vis[q]) return;
        if (a > b) std::swap(a, b);
        raw.push_back({a, b, 1.0f});
    };
    for (u32 y = 0; y < h; ++y)
        for (u32 x = 0; x < w; ++x) {
            const usize i = static_cast<usize>(y) * w + x;
            if (x + 1 < w) edge(i, i + 1);
            if (y + 1 < h) edge(i, i + w);
        }
    std::sort(raw.begin(), raw.end(), [](const Link& a, const Link& b) { return a.a < b.a || (a.a == b.a && a.b < b.b); });
    for (const Link& l : raw) {
        if (!r.links.empty() && r.links.back().a == l.a && r.links.back().b == l.b) r.links.back().w += 1.0f;
        else r.links.push_back(l);
    }
    return r;
}

} // namespace aurea::character::trace
