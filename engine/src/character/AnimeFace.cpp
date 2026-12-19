// Aurea / character / AnimeFace.cpp — ver o cabeçalho.
#include "aurea/character/AnimeFace.hpp"

#include "AnimeFaceTemplate.inl"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace aurea::character {
namespace {

constexpr u32 kWindow = 24;

// --- Cascata LBP (formato ACF1, tools/character/pack_anime.py). ---
struct Cascade {
    struct Stage { i32 count; f32 threshold; };
    struct Weak { i32 rect; u32 mask[8]; f32 leaf[2]; };
    struct Rect { u8 x, y, w, h; };
    std::vector<Stage> stages;
    std::vector<Weak> weak;
    std::vector<Rect> rects;

    bool load(const u8* data, usize size) {
        i32 head[4];
        if (!data || size < sizeof head) return false;
        std::memcpy(head, data, sizeof head);
        if (std::memcmp(data, "ACF1", 4) != 0 || head[1] <= 0 || head[1] > 64 || head[2] <= 0 || head[2] > 4096 || head[3] <= 0 || head[3] > 4096) return false;
        const usize a = sizeof head, b = a + static_cast<usize>(head[1]) * sizeof(Stage), c = b + static_cast<usize>(head[2]) * sizeof(Weak);
        if (size != c + static_cast<usize>(head[3]) * sizeof(Rect)) return false;
        stages.resize(static_cast<usize>(head[1]));
        weak.resize(static_cast<usize>(head[2]));
        rects.resize(static_cast<usize>(head[3]));
        std::memcpy(stages.data(), data + a, b - a);
        std::memcpy(weak.data(), data + b, c - b);
        std::memcpy(rects.data(), data + c, size - c);
        i32 total = 0;
        for (const Stage& s : stages) { if (s.count < 0) return false; total += s.count; }
        if (total != head[2]) return false;
        for (const Weak& k : weak) if (k.rect < 0 || k.rect >= head[3]) return false;
        for (const Rect& r : rects) if (!r.w || !r.h || r.x + 3 * r.w > static_cast<i32>(kWindow) || r.y + 3 * r.h > static_cast<i32>(kWindow)) return false;
        return true;
    }

    /// `at` = canto da janela na imagem integral (linha de `stride`).
    [[nodiscard]] bool accepts(const u32* at, usize stride) const noexcept {
        const Weak* k = weak.data();
        for (const Stage& s : stages) {
            f32 sum = 0.0f;
            for (i32 i = 0; i < s.count; ++i, ++k) {
                const Rect r = rects[static_cast<usize>(k->rect)];
                const u32* row[4];
                for (usize q = 0; q < 4; ++q) row[q] = at + (r.y + q * r.h) * stride + r.x;
                const auto cell = [&](u32 x, u32 y) {
                    const u32 l = x * r.w, e = l + r.w;
                    return static_cast<i32>(row[y + 1][e] - row[y + 1][l] - row[y][e] + row[y][l]);
                };
                const i32 c = cell(1, 1);
                const u32 code = (cell(0, 0) >= c ? 128u : 0u) | (cell(1, 0) >= c ? 64u : 0u) | (cell(2, 0) >= c ? 32u : 0u) | (cell(2, 1) >= c ? 16u : 0u)
                               | (cell(2, 2) >= c ? 8u : 0u) | (cell(1, 2) >= c ? 4u : 0u) | (cell(0, 2) >= c ? 2u : 0u) | (cell(0, 1) >= c ? 1u : 0u);
                sum += k->leaf[(k->mask[code >> 5] >> (code & 31u)) & 1u ? 0 : 1];
            }
            if (sum < s.threshold) return false;
        }
        return true;
    }
};

/// Deforma o rosto-modelo: afim + resíduo suave (núcleo r, regularizado), para
/// que testa e têmporas — sem ponto medido — sigam o resto sem dobrar.
class Warp {
public:
    Warp(std::vector<Vec2> from, const std::vector<Vec2>& to, const std::vector<f32>& loose) : from_(std::move(from)) {
        const usize n = from_.size(), m = n + 3;
        std::vector<f64> a(m * (m + 2), 0.0);
        const auto at = [&](usize r, usize c) -> f64& { return a[r * (m + 2) + c]; };
        for (usize i = 0; i < n; ++i) {
            for (usize j = 0; j < n; ++j) at(i, j) = std::hypot(from_[i].x - from_[j].x, from_[i].y - from_[j].y);
            at(i, i) = -static_cast<f64>(loose[i]);
            at(i, n) = at(n, i) = 1.0;
            at(i, n + 1) = at(n + 1, i) = from_[i].x;
            at(i, n + 2) = at(n + 2, i) = from_[i].y;
            at(i, m) = to[i].x;
            at(i, m + 1) = to[i].y;
        }
        for (usize c = 0; c < m; ++c) {
            usize best = c;
            for (usize r = c + 1; r < m; ++r) if (std::fabs(at(r, c)) > std::fabs(at(best, c))) best = r;
            if (std::fabs(at(best, c)) < 1e-9) return;
            if (best != c) for (usize k = 0; k < m + 2; ++k) std::swap(at(best, k), at(c, k));
            for (usize r = 0; r < m; ++r) {
                if (r == c) continue;
                const f64 f = at(r, c) / at(c, c);
                if (f != 0.0) for (usize k = c; k < m + 2; ++k) at(r, k) -= f * at(c, k);
            }
        }
        w_.resize(m);
        for (usize i = 0; i < m; ++i) w_[i] = Vec2{static_cast<f32>(at(i, m) / at(i, i)), static_cast<f32>(at(i, m + 1) / at(i, i))};
    }
    [[nodiscard]] bool ok() const noexcept { return !w_.empty(); }
    [[nodiscard]] Vec2 operator()(Vec2 p) const noexcept {
        const usize n = from_.size();
        Vec2 o = w_[n] + w_[n + 1] * p.x + w_[n + 2] * p.y;
        for (usize i = 0; i < n; ++i) o = o + w_[i] * std::hypot(p.x - from_[i].x, p.y - from_[i].y);
        return o;
    }

private:
    std::vector<Vec2> from_, w_;
};

Vec2 model_point(u32 i) noexcept { return Vec2{kModelFace[i][0] * 1e-3f, kModelFace[i][1] * 1e-3f}; }
Vec2 model_anime(u32 i) noexcept { return Vec2{kModelAnime[i][0] * 1e-3f, kModelAnime[i][1] * 1e-3f}; }

/// Lábios de dentro, na mesma ordem (canto a canto) dos de fora.
constexpr u16 kLipTop[2][11] = {{61, 185, 40, 39, 37, 0, 267, 269, 270, 409, 291}, {78, 191, 80, 81, 82, 13, 312, 311, 310, 415, 308}};
constexpr u16 kLipLow[2][11] = {{61, 146, 91, 181, 84, 17, 314, 405, 321, 375, 291}, {78, 95, 88, 178, 87, 14, 317, 402, 318, 324, 308}};

void finish(Face& f, f32 scale) {
    for (u32 i = 0; i < kFacePoints; ++i) f.p[i].z = kModelDepth[i] * 1e-3f * scale;
    const Vec2 a = f.at(33), b = f.at(263);
    f.roll = std::atan2(b.y - a.y, b.x - a.x) * kRad2Deg;
    f.found = true;
    f.presence = 1.0f;
    for (const Vec3& q : f.p) if (!std::isfinite(q.x) || !std::isfinite(q.y)) { f.found = false; f.presence = 0.0f; }
}

/// A boca pelos 4 pontos dela: no modelo ela está fechada e o alto e o baixo
/// coincidem, então a deformação geral não sabe abri-la.
void place_lips(Face& f, Vec2 left, Vec2 top, Vec2 right, Vec2 low) {
    const Vec2 mid{0.5f * (left.x + right.x), 0.5f * (left.y + right.y)}, half{0.5f * (right.x - left.x), 0.5f * (right.y - left.y)};
    const f32 lip = 0.06f * std::hypot(half.x, half.y);
    const f32 len = std::max(std::hypot(half.x, half.y), 1e-3f);
    const Vec2 down{-half.y / len, half.x / len};
    for (u32 ring = 0; ring < 2; ++ring)
        for (u32 side = 0; side < 2; ++side)
            for (u32 i = 0; i < 11; ++i) {
                const f32 u = (static_cast<f32>(i) - 5.0f) / 5.0f, bend = 1.0f - u * u, out = ring == 0 ? (side == 0 ? -lip : lip) * bend : 0.0f;
                const Vec2 peak = side == 0 ? top : low;
                const Vec2 q = mid + half * u + (peak - mid) * bend + down * out;
                Vec3& o = f.p[side == 0 ? kLipTop[ring][i] : kLipLow[ring][i]];
                o.x = q.x;
                o.y = q.y;
            }
}

/// O contorno do olho pelos 6 pontos dele: a elipse, inclinada com o rosto, que
/// passa pelos cantos, pela pálpebra de cima e pela de baixo. (No modelo o olho é
/// de gente; o de desenho é muito mais alto.)
void place_eye(Face& f, u32 e, const AnimeFace& a, f32 roll) {
    const u32 k = 11 + 6 * e;
    f32 sure = 0.0f;
    for (u32 i = 0; i < 6; ++i) sure += a.score[k + i] / 6.0f;
    if (sure < 0.3f) return;
    const f32 c = std::cos(roll), s = std::sin(roll);
    Vec2 lo{1e30f, 1e30f}, hi{-1e30f, -1e30f};
    for (u32 i = 0; i < 6; ++i) {
        const Vec2 q = a.p[k + i], l{c * q.x + s * q.y, -s * q.x + c * q.y};
        lo = Vec2{std::min(lo.x, l.x), std::min(lo.y, l.y)};
        hi = Vec2{std::max(hi.x, l.x), std::max(hi.y, l.y)};
    }
    const Vec2 m{0.5f * (lo.x + hi.x), 0.5f * (lo.y + hi.y)}, r{0.5f * (hi.x - lo.x), 0.5f * (hi.y - lo.y)};
    if (r.x < 1.0f || r.y < 0.15f * r.x) return;
    const auto& ring = eye_ring(e);
    Vec2 ml{1e30f, 1e30f}, mh{-1e30f, -1e30f};
    for (u16 i : ring) { const Vec2 q = model_point(i); ml = Vec2{std::min(ml.x, q.x), std::min(ml.y, q.y)}; mh = Vec2{std::max(mh.x, q.x), std::max(mh.y, q.y)}; }
    const auto put = [&](u32 i, Vec2 l) { f.p[i].x = c * l.x - s * l.y; f.p[i].y = s * l.x + c * l.y; };
    for (u16 i : ring) {
        const Vec2 q = model_point(i);
        const f32 t = std::atan2((q.y - 0.5f * (ml.y + mh.y)) / (mh.y - ml.y), (q.x - 0.5f * (ml.x + mh.x)) / (mh.x - ml.x));
        put(i, Vec2{m.x + r.x * std::cos(t), m.y + r.y * std::sin(t)});
    }
    const u32 iris = iris_center(e);
    const f32 ir = 0.5f * std::min(r.x, r.y);
    put(iris, m);
    put(iris + 1, Vec2{m.x + ir, m.y});
    put(iris + 2, Vec2{m.x, m.y - ir});
    put(iris + 3, Vec2{m.x - ir, m.y});
    put(iris + 4, Vec2{m.x, m.y + ir});
}

} // namespace

f32 AnimeFace::roll() const noexcept {
    Vec2 a{}, b{};
    for (u32 k = 0; k < 6; ++k) { a = a + p[11 + k] * (1.0f / 6.0f); b = b + p[17 + k] * (1.0f / 6.0f); }
    return std::atan2(b.y - a.y, b.x - a.x);
}

bool AnimeFaceFinder::load() {
    if (net_.loaded()) return true;
    const ModelData d = model_data(Model::AnimeLandmarks);
    return d.data && net_.load(d.data, d.size);
}

bool AnimeFaceFinder::measure(const Picture& picture, Vec2 center, f32 side, f32 angle, AnimeFace& out, u32 threads) {
    constexpr u32 n = 256, m = 64;
    static constexpr f32 kMean[3] = {0.485f, 0.456f, 0.406f}, kStd[3] = {0.229f, 0.224f, 0.225f};
    picture.crop(center, side, angle, n, 0.0f, 1.0f, false, 1.0f, input_);
    for (usize i = 0; i < input_.size(); ++i) input_[i] = (input_[i] - kMean[i % 3]) / kStd[i % 3];
    if (!net_.run(input_.data(), threads)) return false;
    const std::vector<f32>& h = net_.output(0);
    if (h.size() != static_cast<usize>(m) * m * kAnimePoints) return false;
    const f32 k = side / static_cast<f32>(m), c = std::cos(angle), s = std::sin(angle);
    f32 sum = 0.0f;
    for (u32 j = 0; j < kAnimePoints; ++j) {
        const auto v = [&](u32 x, u32 y) { return h[(static_cast<usize>(y) * m + x) * kAnimePoints + j]; };
        u32 bx = 0, by = 0;
        for (u32 y = 0; y < m; ++y) for (u32 x = 0; x < m; ++x) if (v(x, y) > v(bx, by)) { bx = x; by = y; }
        const f32 peak = v(bx, by);
        Vec2 q{static_cast<f32>(bx) + 0.5f, static_cast<f32>(by) + 0.5f};
        // O pico cai entre as células: parábola no logaritmo.
        const auto shift = [&](f32 a, f32 b) {
            const f32 l = std::log(std::max(a, 1e-4f)), r = std::log(std::max(b, 1e-4f)), o = std::log(std::max(peak, 1e-4f)), d = l - 2.0f * o + r;
            return d < -1e-4f ? clampf(0.5f * (l - r) / d, -0.5f, 0.5f) : 0.0f;
        };
        if (bx > 0 && bx + 1 < m) q.x += shift(v(bx - 1, by), v(bx + 1, by));
        if (by > 0 && by + 1 < m) q.y += shift(v(bx, by - 1), v(bx, by + 1));
        const f32 x = (q.x - 0.5f * static_cast<f32>(m)) * k, y = (q.y - 0.5f * static_cast<f32>(m)) * k;
        out.p[j] = Vec2{center.x + c * x - s * y, center.y + s * x + c * y};
        out.score[j] = clampf(peak, 0.0f, 1.0f);
        sum += out.score[j];
    }
    out.confidence = sum / static_cast<f32>(kAnimePoints);
    // Olho, olho, boca e queixo no lugar: o resto é acaso.
    const f32 roll = out.roll(), rc = std::cos(roll), rs = std::sin(roll);
    const auto mean = [&](u32 a, u32 b) { Vec2 q{}; for (u32 i = a; i < b; ++i) q = q + out.p[i] * (1.0f / static_cast<f32>(b - a)); return q; };
    const auto local = [&](Vec2 q) { return Vec2{rc * (q.x - center.x) + rs * (q.y - center.y), rc * (q.y - center.y) - rs * (q.x - center.x)}; };
    const Vec2 l = local(mean(11, 17)), r = local(mean(17, 23)), mouth = local(mean(24, 28)), chin = local(out.p[2]);
    const f32 gap = r.x - l.x, eyes = 0.5f * (l.y + r.y);
    out.found = std::fabs(roll) < 75.0f * kDeg2Rad && gap > 0.1f * side;
    // Boca e queixo só contam quando a rede os viu de verdade.
    const auto seen = [&](u32 a, u32 b) { f32 v = 0.0f; for (u32 i = a; i < b; ++i) v += out.score[i] / static_cast<f32>(b - a); return v > 0.4f; };
    if (seen(24, 28) && !(std::fabs(mouth.x - 0.5f * (l.x + r.x)) < 0.8f * gap && mouth.y > eyes + 0.15f * gap && mouth.y < eyes + 3.0f * gap)) out.found = false;
    if (seen(2, 3) && !(chin.y > eyes + 0.3f * gap && chin.y < eyes + 3.5f * gap)) out.found = false;
    return true;
}

bool AnimeFaceFinder::refine(const Picture& picture, Vec2 center, f32 side, f32 angle, AnimeFace& out, u32 threads) {
    if (!measure(picture, center, side, angle, out, threads)) return false;
    // O recorte em que a rede foi treinada: reto, com o rosto no meio.
    const auto recrop = [&](f32 turn, f32 zoom, f32 lower, AnimeFace& next) {
        const f32 roll = out.roll() + turn, c = std::cos(roll), s = std::sin(roll);
        Vec2 lo{1e30f, 1e30f}, hi{-1e30f, -1e30f};
        for (u32 i = 0; i < kAnimePoints; ++i) {
            if (out.score[i] < 0.15f) continue;
            const Vec2 q{c * out.p[i].x + s * out.p[i].y, c * out.p[i].y - s * out.p[i].x};
            lo = Vec2{std::min(lo.x, q.x), std::min(lo.y, q.y)};
            hi = Vec2{std::max(hi.x, q.x), std::max(hi.y, q.y)};
        }
        const f32 size = 0.5f * ((hi.x - lo.x) / 0.68f + (hi.y - lo.y) / 0.55f);
        if (!(size > 12.0f)) return false;
        const f32 x = 0.5f * (lo.x + hi.x), y = 0.5f * (lo.y + hi.y) - (0.1f - lower) * size;
        return measure(picture, Vec2{c * x - s * y, s * x + c * y}, size * zoom, roll, next, threads) && next.found;
    };
    for (u32 pass = 0; pass < 2; ++pass) {
        AnimeFace next;
        if (!out.found || out.confidence < 0.12f || !recrop(0.0f, 1.0f, 0.0f, next)) break;
        if (next.confidence < out.confidence - 0.02f) break;
        const bool settled = next.confidence < out.confidence + 0.02f && next.confidence > 0.8f;
        out = next;
        if (settled) break;
    }
    // Desenho difícil (boca enorme, rosto torto): a leitura muda com a
    // inclinação e o zoom do recorte; fica a melhor.
    if (out.found && out.confidence > 0.2f && out.confidence < 0.8f) {
        static constexpr f32 kTry[][3] = {{15.0f, 1.0f, 0.0f}, {-15.0f, 1.0f, 0.0f}, {0.0f, 1.0f, 0.12f}, {15.0f, 0.9f, 0.12f}, {0.0f, 1.2f, 0.05f}, {0.0f, 0.85f, 0.0f}};
        for (u32 round = 0; round < 2; ++round) {
            AnimeFace best = out, next;
            for (const auto& t : kTry) if (recrop(t[0] * kDeg2Rad, t[1], t[2], next) && next.confidence > best.confidence) best = next;
            if (best.confidence < out.confidence + 0.02f) break;
            out = best;
            if (out.confidence > 0.8f) break;
        }
    }
    return true;
}

void AnimeFaceFinder::search(const Picture& picture, std::vector<Candidate>& out) {
    Cascade cascade;
    const ModelData d = model_data(Model::AnimeCascade);
    if (!d.data || !cascade.load(d.data, d.size)) return;
    const f32 w = static_cast<f32>(picture.width()), h = static_cast<f32>(picture.height());
    const Vec2 middle{0.5f * w, 0.5f * h};
    std::vector<f32> rgb;
    std::vector<u8> gray;
    std::vector<u32> sum;
    std::vector<Candidate> hits;
    for (const f32 degrees : {0.0f, -15.0f, 15.0f, -30.0f, 30.0f, -45.0f, 45.0f, -60.0f, 60.0f}) {
        const f32 angle = degrees * kDeg2Rad, c = std::cos(angle), s = std::sin(angle);
        // O quadrado que cobre a imagem girada.
        const f32 side = std::max(std::fabs(c) * w + std::fabs(s) * h, std::fabs(s) * w + std::fabs(c) * h);
        const f32 full = std::min(side, 480.0f * side / std::max(w, h));
        for (f32 scale = 1.0f; full / scale >= 1.2f * static_cast<f32>(kWindow); scale *= 1.15f) {
            const u32 n = static_cast<u32>(full / scale);
            picture.crop(middle, side, angle, n, 0.0f, 255.0f, false, 255.0f, rgb);
            gray.resize(static_cast<usize>(n) * n);
            u32 histogram[256] = {};
            for (usize i = 0; i < gray.size(); ++i) {
                gray[i] = static_cast<u8>(clampf(0.299f * rgb[i * 3] + 0.587f * rgb[i * 3 + 1] + 0.114f * rgb[i * 3 + 2] + 0.5f, 0.0f, 255.0f));
                ++histogram[gray[i]];
            }
            // Histograma equalizado: a cascata foi treinada assim.
            u8 map[256] = {};
            {
                u32 first = 0;
                while (first < 255 && !histogram[first]) ++first;
                const u32 rest = static_cast<u32>(gray.size()) - histogram[first];
                if (!rest) continue;
                u64 run = 0;
                for (u32 i = first + 1; i < 256; ++i) { run += histogram[i]; map[i] = static_cast<u8>((run * 255u + rest / 2) / rest); }
            }
            const usize stride = n + 1;
            sum.assign(stride * stride, 0);
            for (u32 y = 0; y < n; ++y) {
                u32 line = 0;
                for (u32 x = 0; x < n; ++x) {
                    line += map[gray[static_cast<usize>(y) * n + x]];
                    sum[(y + 1) * stride + x + 1] = sum[y * stride + x + 1] + line;
                }
            }
            const u32 step = scale > 2.0f ? 1u : 2u;
            const f32 px = side / static_cast<f32>(n);
            for (u32 y = 0; y + kWindow <= n; y += step)
                for (u32 x = 0; x + kWindow <= n; x += step) {
                    if (!cascade.accepts(&sum[y * stride + x], stride)) continue;
                    const f32 u = (static_cast<f32>(x) + 0.5f * kWindow) * px - 0.5f * side, v = (static_cast<f32>(y) + 0.5f * kWindow) * px - 0.5f * side;
                    hits.push_back({Vec2{middle.x + c * u - s * v, middle.y + s * u + c * v}, static_cast<f32>(kWindow) * px, angle, 1});
                }
        }
    }
    // Agrupa os acertos vizinhos; quem junta mais ângulos e tamanhos vem primeiro.
    std::vector<Candidate> groups;
    for (const Candidate& q : hits) {
        Candidate* home = nullptr;
        for (Candidate& g : groups) {
            const f32 inv = 1.0f / static_cast<f32>(g.hits);
            const Vec2 center = g.center * inv;
            const f32 size = g.size * inv;
            if (std::hypot(center.x - q.center.x, center.y - q.center.y) < 0.35f * std::min(size, q.size) && std::max(size, q.size) < 1.6f * std::min(size, q.size)) { home = &g; break; }
        }
        if (!home) { groups.push_back(q); continue; }
        home->center = home->center + q.center;
        home->size += q.size;
        home->angle += q.angle;
        ++home->hits;
    }
    for (Candidate& g : groups) {
        const f32 inv = 1.0f / static_cast<f32>(g.hits);
        g.center = g.center * inv;
        g.size *= inv;
        g.angle *= inv;
    }
    std::sort(groups.begin(), groups.end(), [](const Candidate& a, const Candidate& b) { return static_cast<f32>(a.hits) * std::sqrt(a.size) > static_cast<f32>(b.hits) * std::sqrt(b.size); });
    if (groups.size() > 8) groups.resize(8);
    out = std::move(groups);
}

bool AnimeFaceFinder::find(const Picture& picture, const face_rig::Anchors* hint, AnimeFace& out, u32 threads, Vec3 seed) {
    out = AnimeFace{};
    if (!load() || !picture.width()) return false;
    const f32 w = static_cast<f32>(picture.width()), h = static_cast<f32>(picture.height());
    constexpr f32 kSure = 0.8f, kSide = 1.35f;
    // Boca enorme ou escondida derruba a média: com os dois olhos nítidos, vale.
    const auto accepted = [](const AnimeFace& f) {
        f32 eyes = 0.0f;
        for (u32 i = 11; i < 23; ++i) eyes += f.score[i] / 12.0f;
        return f.found && (f.confidence > 0.55f || (f.confidence > 0.42f && eyes > 0.58f));
    };
    if (hint) {
        const auto px = [&](Vec2 v) { return Vec2{v.x * w, v.y * h}; };
        const Vec2 l = px(hint->eye[0]), r = px(hint->eye[1]), m = px(hint->mouth), e{0.5f * (l.x + r.x), 0.5f * (l.y + r.y)};
        const f32 gap = std::hypot(r.x - l.x, r.y - l.y), drop = std::hypot(m.x - e.x, m.y - e.y);
        const f32 side = std::max(2.4f * gap, 2.6f * drop);
        return side > 12.0f && refine(picture, Vec2{e.x + 0.35f * (m.x - e.x), e.y + 0.35f * (m.y - e.y)}, side, std::atan2(r.y - l.y, r.x - l.x), out, threads)
            && out.found && out.confidence > 0.3f;
    }
    std::vector<Candidate> list;
    search(picture, list);
    // Entre os 4 primeiros, que a etapa 2 sonda de perto.
    if (seed.z > 8.0f) list.insert(list.begin() + static_cast<std::ptrdiff_t>(std::min<usize>(list.size(), 3)), Candidate{Vec2{seed.x, seed.y}, seed.z, 0.0f, 1});
    AnimeFace best;
    f32 bestRank = 0.0f;
    const auto consider = [&](Vec2 center, f32 side, f32 angle) {
        AnimeFace f;
        if (!refine(picture, center, side, angle, f, threads) || !accepted(f)) return false;
        // O personagem principal: rosto nítido e grande.
        const f32 size = std::hypot(f.p[4].x - f.p[0].x, f.p[4].y - f.p[0].y), rank = f.confidence * std::sqrt(size);
        if (rank > bestRank) { bestRank = rank; best = f; }
        return f.confidence > kSure;
    };
    // 1) Uma leitura por candidato; quem já sai nítido resolve.
    struct Start { Vec2 center; f32 side, angle, confidence; };
    std::vector<Start> starts;
    AnimeFace probe;
    for (const Candidate& c : list) {
        if (!measure(picture, c.center, kSide * c.size, c.angle, probe, threads)) return false;
        starts.push_back({c.center, kSide * c.size, c.angle, probe.found ? probe.confidence : 0.0f});
        if (probe.found && probe.confidence > 0.6f && consider(c.center, kSide * c.size, c.angle)) break;
    }
    if (!best.found) {
        // 2) A caixa da cascata erra tamanho e inclinação em traço diferente:
        //    sonda em volta dos melhores candidatos.
        for (usize i = 0; i < std::min<usize>(list.size(), 4) && !best.found; ++i) {
            Start top{};
            // Desenho de traço simples engana a inclinação da cascata (45° num rosto
            // em pé): candidato muito inclinado também é lido de pé.
            const bool steep = std::fabs(list[i].angle) > 25.0f * kDeg2Rad;
            for (const f32 zoom : {0.65f, 0.9f})
                for (const f32 turn : {0.0f, -20.0f, 20.0f, 999.0f}) {
                    if (turn > 900.0f && !steep) continue;
                    const f32 side = kSide * zoom * list[i].size, angle = turn > 900.0f ? 0.0f : list[i].angle + turn * kDeg2Rad, low = zoom < 0.8f ? 0.08f * side : 0.0f;
                    const Start q{Vec2{list[i].center.x - std::sin(angle) * low, list[i].center.y + std::cos(angle) * low}, side, angle, 0.0f};
                    if (measure(picture, q.center, q.side, q.angle, probe, threads) && probe.found && probe.confidence > top.confidence)
                        top = Start{q.center, q.side, q.angle, probe.confidence};
                }
            if (top.confidence > 0.25f) (void)consider(top.center, top.side, top.angle);
        }
        for (const Start& q : starts) if (!best.found && q.confidence > 0.3f) (void)consider(q.center, q.side, q.angle);
    }
    if (!best.found) {
        // 3) A cascata não viu (perfil, traço simples): a própria rede varre a
        //    imagem INTEIRA, do rosto grande ao pequeno. Antes as posições paravam
        //    nas 3 primeiras da grade e um rosto no lado direito nunca era lido.
        const f32 small = std::min(w, h);
        // Traço bem simples (olho de risco, rosto sem nariz) a rede lê com menos
        // certeza: vale o mais nítido com os dois olhos claros, se nada passar.
        AnimeFace loose;
        const auto weak = [&](Vec2 center, f32 side) {
            AnimeFace f;
            if (!refine(picture, center, side, 0.0f, f, threads) || !f.found) return;
            f32 eyes = 0.0f;
            for (u32 i = 11; i < 23; ++i) eyes += f.score[i] / 12.0f;
            if (f.confidence > 0.4f && eyes > 0.5f && f.confidence > loose.confidence) loose = f;
        };
        for (const f32 side : {1.0f * small, 0.7f * small, 0.5f * small, 0.38f * small}) {
            const auto count = [&](f32 length) { return std::clamp(static_cast<u32>(std::ceil((length - side) / (0.5f * side))) + 1, 1u, 4u); };
            const u32 nx = count(w), ny = count(h);
            struct Spot { Vec2 c; f32 a, s; };
            std::vector<Spot> spots;
            for (u32 y = 0; y < ny; ++y)
                for (u32 x = 0; x < nx; ++x) {
                    const Vec2 c{nx == 1 ? 0.5f * w : 0.5f * side + (w - side) * static_cast<f32>(x) / static_cast<f32>(nx - 1),
                                 ny == 1 ? 0.5f * h : 0.5f * side + (h - side) * static_cast<f32>(y) / static_cast<f32>(ny - 1)};
                    if (measure(picture, c, side, 0.0f, probe, threads) && probe.confidence > 0.15f) spots.push_back({c, 0.0f, probe.confidence});
                }
            std::sort(spots.begin(), spots.end(), [](const Spot& a, const Spot& b) { return a.s > b.s; });
            if (spots.size() > 3) spots.resize(3);
            for (const Spot& q : spots) {
                if (consider(q.c, side, q.a)) break;
                if (!best.found) weak(q.c, side);
            }
            if (best.found) break;
        }
        if (!best.found && loose.found) best = loose;
    }
    if (!best.found) return false;
    out = best;
    return true;
}

Face face_from_anime(const AnimeFace& f) {
    Face o;
    std::vector<Vec2> from, to;
    std::vector<f32> loose;
    for (u32 i = 0; i < kAnimePoints; ++i) {
        if (i == 25 || i == 27) continue;   // os lábios: place_lips
        from.push_back(model_anime(i));
        to.push_back(f.p[i]);
        // Ponto incerto puxa menos: o rosto-modelo completa.
        const f32 s = std::max(f.score[i], 0.05f);
        loose.push_back(0.01f / (s * s));
    }
    const Warp warp(std::move(from), to, loose);
    if (!warp.ok()) return o;
    for (u32 i = 0; i < kFacePoints; ++i) { const Vec2 q = warp(model_point(i)); o.p[i] = Vec3{q.x, q.y, 0.0f}; }
    const bool mouth = std::min(f.score[24], f.score[26]) > 0.25f;
    if (mouth) place_lips(o, f.p[24], f.p[25], f.p[26], f.p[27]);
    finish(o, std::hypot(f.p[4].x - f.p[0].x, f.p[4].y - f.p[0].y));
    for (u32 e = 0; e < 2; ++e) place_eye(o, e, f, f.roll());
    o.roll = f.roll() * kRad2Deg;
    o.drawn = true;
    // Pose pela assimetria: o nariz sai do meio dos olhos quando a cabeça vira.
    const f32 roll = o.roll * kDeg2Rad, c = std::cos(roll), s = std::sin(roll);
    const auto along = [&](Vec2 q) { return c * q.x + s * q.y; };
    const f32 l = along(o.at(33)), r = along(o.at(263)), nose = along(f.p[23]);
    o.yaw = std::asin(clampf(2.0f * (nose - 0.5f * (l + r)) / std::max(r - l, 1.0f), -0.8f, 0.8f)) * kRad2Deg;
    return o;
}

Face face_from_marks(const face_rig::Anchors& a, u32 w, u32 h) {
    Face o;
    const f32 fw = static_cast<f32>(w), fh = static_cast<f32>(h);
    const auto px = [&](Vec2 v) { return Vec2{v.x * fw, v.y * fh}; };
    const auto bounds = [](const auto& ring, Vec2& c, Vec2& r) {
        Vec2 lo{1e30f, 1e30f}, hi{-1e30f, -1e30f};
        for (u16 i : ring) { const Vec2 q = model_point(i); lo = Vec2{std::min(lo.x, q.x), std::min(lo.y, q.y)}; hi = Vec2{std::max(hi.x, q.x), std::max(hi.y, q.y)}; }
        c = (lo + hi) * 0.5f;
        r = (hi - lo) * 0.5f;
    };
    const Vec2 l = px(a.eye[0]), r = px(a.eye[1]);
    const f32 roll = std::atan2(r.y - l.y, r.x - l.x), c = std::cos(roll), s = std::sin(roll);
    std::vector<Vec2> from, to;
    const auto pair = [&](Vec2 mc, Vec2 mr, Vec2 ic, Vec2 ir) {
        for (const Vec2 k : {Vec2{-1.0f, 0.0f}, Vec2{1.0f, 0.0f}, Vec2{0.0f, -1.0f}, Vec2{0.0f, 1.0f}}) {
            from.push_back(Vec2{mc.x + k.x * mr.x, mc.y + k.y * mr.y});
            to.push_back(Vec2{ic.x + c * k.x * ir.x - s * k.y * ir.y, ic.y + s * k.x * ir.x + c * k.y * ir.y});
        }
    };
    Vec2 mc, mr;
    bounds(face_oval(), mc, mr);
    pair(mc, mr, px(a.face), px(a.faceR));
    for (u32 e = 0; e < 2; ++e) { bounds(eye_ring(e), mc, mr); pair(mc, mr, px(a.eye[e]), px(a.eyeR[e])); }
    const Vec2 m = px(a.mouth), mouthR = px(a.mouthR);
    from.push_back(model_anime(24));
    to.push_back(Vec2{m.x - c * mouthR.x, m.y - s * mouthR.x});
    from.push_back(model_anime(26));
    to.push_back(Vec2{m.x + c * mouthR.x, m.y + s * mouthR.x});
    const std::vector<f32> loose(to.size(), 0.05f);
    const Warp warp(std::move(from), to, loose);
    if (!warp.ok()) return o;
    for (u32 i = 0; i < kFacePoints; ++i) { const Vec2 q = warp(model_point(i)); o.p[i] = Vec3{q.x, q.y, 0.0f}; }
    const Vec2 up{s * mouthR.y, -c * mouthR.y};
    place_lips(o, to[to.size() - 2], m + up, to.back(), m - up);
    finish(o, 2.0f * px(a.faceR).x);
    return o;
}

} // namespace aurea::character
