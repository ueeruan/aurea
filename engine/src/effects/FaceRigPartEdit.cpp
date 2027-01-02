// =============================================================================
//  Aurea / effects / FaceRigPartEdit.cpp — ver FaceRigPartEdit.hpp.
// =============================================================================
#include "aurea/effects/FaceRigPartEdit.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace aurea::face_rig {
namespace {

constexpr u8 kNone = 255;

f32 to_linear(u8 v) noexcept {
    static const std::array<f32, 256> table = [] {
        std::array<f32, 256> t{};
        for (u32 i = 0; i < 256; ++i) {
            const f32 c = static_cast<f32>(i) / 255.0f;
            t[i] = c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
        }
        return t;
    }();
    return table[v];
}
u8 to_srgb8(f32 v) noexcept {
    v = saturate(v);
    const f32 c = v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f;
    return static_cast<u8>(std::lround(saturate(c) * 255.0f));
}

i32 apart(const u8* a, const u8* b) noexcept {
    i32 d = 0;
    for (u32 k = 0; k < 3; ++k) d = std::max(d, std::abs(static_cast<i32>(a[k]) - static_cast<i32>(b[k])));
    return d;
}

/// Distância (px, chanfro) de cada pixel até o mais perto com `on`.
std::vector<f32> distance_to(const std::vector<u8>& on, u32 w, u32 h) {
    std::vector<f32> d(on.size(), 1e9f);
    for (usize i = 0; i < on.size(); ++i) if (on[i]) d[i] = 0.0f;
    const i32 W = static_cast<i32>(w), H = static_cast<i32>(h);
    const auto pull = [&](i32 x, i32 y, i32 dx, i32 dy, f32 step) {
        const i32 px = x + dx, py = y + dy;
        if (px < 0 || py < 0 || px >= W || py >= H) return;
        f32& v = d[static_cast<usize>(y) * w + static_cast<usize>(x)];
        v = std::min(v, d[static_cast<usize>(py) * w + static_cast<usize>(px)] + step);
    };
    for (i32 y = 0; y < H; ++y)
        for (i32 x = 0; x < W; ++x) { pull(x, y, -1, 0, 1.0f); pull(x, y, 0, -1, 1.0f); pull(x, y, -1, -1, 1.4142f); pull(x, y, 1, -1, 1.4142f); }
    for (i32 y = H; y-- > 0;)
        for (i32 x = W; x-- > 0;) { pull(x, y, 1, 0, 1.0f); pull(x, y, 0, 1, 1.0f); pull(x, y, 1, 1, 1.4142f); pull(x, y, -1, 1, 1.4142f); }
    return d;
}

} // namespace

bool PartEditor::open(PartSet&& set, const Rig& rig) {
    *this = PartEditor{};
    const usize n = static_cast<usize>(set.width) * set.height;
    if (set.width < 8 || set.height < 8 || set.parts.empty()) return false;
    for (const Part& p : set.parts)
        if (p.role >= kPartRoleCount || p.x0 + p.w > set.width || p.y0 + p.h > set.height || p.rgba.size() < static_cast<usize>(p.w) * p.h * 4) return false;
    set_ = std::move(set);
    rig_ = rig;
    role_.assign(n, kNone);
    std::vector<f32> pm;
    composite_parts(set_, pm);
    image_.assign(n * 4, 0);
    for (usize i = 0; i < n; ++i) {
        const f32 a = pm[i * 4 + 3];
        image_[i * 4 + 3] = static_cast<u8>(std::lround(saturate(a) * 255.0f));
        if (!image_[i * 4 + 3]) continue;
        for (u32 k = 0; k < 3; ++k) image_[i * 4 + k] = to_srgb8(pm[i * 4 + k] / a);
    }
    // De quem é o pixel: a parte que mais aparece nele.
    std::vector<f32> best(n, 0.0f), clear(n, 1.0f);
    for (usize q = set_.parts.size(); q-- > 0;) {
        const Part& p = set_.parts[q];
        for (u32 y = 0; y < p.h; ++y)
            for (u32 x = 0; x < p.w; ++x) {
                const f32 a = static_cast<f32>(p.rgba[(static_cast<usize>(y) * p.w + x) * 4 + 3]) / 255.0f;
                if (a <= 0.0f) continue;
                const usize i = static_cast<usize>(p.y0 + y) * set_.width + p.x0 + x;
                const f32 seen = a * clear[i];
                clear[i] *= 1.0f - a;
                if (seen > best[i]) { best[i] = seen; role_[i] = static_cast<u8>(p.role); }
            }
    }
    for (usize i = 0; i < n; ++i) if (image_[i * 4 + 3] < 4) role_[i] = kNone;
    original_ = role_;
    marked_.assign(n, 0);
    return true;
}

bool PartEditor::has(u32 role) const noexcept {
    return std::any_of(set_.parts.begin(), set_.parts.end(), [&](const Part& p) { return p.role == role; });
}

bool PartEditor::changed() const noexcept { return role_ != original_; }

u32 PartEditor::role_at(i32 x, i32 y) const noexcept {
    return x < 0 || y < 0 || x >= static_cast<i32>(set_.width) || y >= static_cast<i32>(set_.height) || role_.empty() ? kErase : role_[at(x, y)];
}

/// Imagem com fundo: o que sai do personagem vira fundo, não um buraco.
u8 PartEditor::target(u32 role) const noexcept {
    if (role < kPartRoleCount) return static_cast<u8>(role);
    return has(kPartBackground) ? static_cast<u8>(kPartBackground) : kNone;
}

void PartEditor::give(usize i, u8 role) {
    if (marked_[i]) return;
    marked_[i] = 1;
    undo_.back().emplace_back(static_cast<u32>(i), role_[i]);
    role_[i] = role;
}

bool PartEditor::stroke(Vec2 from, Vec2 to, f32 radius, u32 role, bool snap, bool first) {
    if (!ready() || !std::isfinite(from.x + from.y + to.x + to.y + radius) || (role >= kPartRoleCount && role != kErase)) return false;
    if (first || undo_.empty()) {
        undo_.emplace_back();
        if (undo_.size() > 60) undo_.erase(undo_.begin());
        std::fill(marked_.begin(), marked_.end(), u8{0});
    }
    const u8 to8 = target(role);
    const i32 W = static_cast<i32>(set_.width), H = static_cast<i32>(set_.height);
    const f32 r = std::clamp(radius, 0.75f, 0.5f * static_cast<f32>(std::max(W, H)));
    const Vec2 span = to - from;
    const u32 dabs = std::min(400u, 1u + static_cast<u32>(span.length() / std::max(0.35f * r, 1.0f)));
    const usize before = undo_.back().size();
    const i32 side = 2 * static_cast<i32>(std::ceil(r)) + 1;
    std::vector<u8> seen;
    std::vector<std::pair<i32, i32>> queue;
    for (u32 k = first ? 0u : 1u; k <= dabs; ++k) {
        const Vec2 c = from + span * (static_cast<f32>(k) / static_cast<f32>(dabs));
        const i32 cx = static_cast<i32>(std::floor(c.x)), cy = static_cast<i32>(std::floor(c.y));
        const auto inside = [&](i32 x, i32 y) {
            const f32 dx = static_cast<f32>(x) + 0.5f - c.x, dy = static_cast<f32>(y) + 0.5f - c.y;
            return x >= 0 && y >= 0 && x < W && y < H && dx * dx + dy * dy <= r * r;
        };
        const i32 x0 = std::max(0, cx - side / 2), y0 = std::max(0, cy - side / 2), x1 = std::min(W, cx + side / 2 + 1), y1 = std::min(H, cy + side / 2 + 1);
        if (!snap) {
            for (i32 y = y0; y < y1; ++y)
                for (i32 x = x0; x < x1; ++x)
                    if (inside(x, y) && image_[at(x, y) * 4 + 3] >= 4) give(at(x, y), to8);
            continue;
        }
        if (cx < 0 || cy < 0 || cx >= W || cy >= H || image_[at(cx, cy) * 4 + 3] < 4 || x1 <= x0 || y1 <= y0) continue;
        // Cresce a partir do meio do pincel e para onde a cor muda (o traço).
        const i32 bw = x1 - x0;
        seen.assign(static_cast<usize>(bw) * static_cast<usize>(y1 - y0), 0);
        queue.clear();
        const u8* seed = &image_[at(cx, cy) * 4];
        const f32 core = std::max(1.0f, 0.22f * r);
        for (i32 y = std::max(y0, cy - static_cast<i32>(core)); y <= std::min(y1 - 1, cy + static_cast<i32>(core)); ++y)
            for (i32 x = std::max(x0, cx - static_cast<i32>(core)); x <= std::min(x1 - 1, cx + static_cast<i32>(core)); ++x) {
                const usize i = at(x, y);
                if (!inside(x, y) || image_[i * 4 + 3] < 4 || apart(&image_[i * 4], seed) > 40) continue;
                seen[static_cast<usize>(y - y0) * static_cast<usize>(bw) + static_cast<usize>(x - x0)] = 1;
                queue.emplace_back(x, y);
            }
        for (usize q = 0; q < queue.size(); ++q) {
            const auto [x, y] = queue[q];
            const usize i = at(x, y);
            give(i, to8);
            for (const auto& [dx, dy] : {std::pair{1, 0}, std::pair{-1, 0}, std::pair{0, 1}, std::pair{0, -1}}) {
                const i32 px = x + dx, py = y + dy;
                if (px < x0 || py < y0 || px >= x1 || py >= y1 || !inside(px, py)) continue;
                u8& s = seen[static_cast<usize>(py - y0) * static_cast<usize>(bw) + static_cast<usize>(px - x0)];
                const usize j = at(px, py);
                if (s || image_[j * 4 + 3] < 4 || apart(&image_[i * 4], &image_[j * 4]) > 20 || apart(seed, &image_[j * 4]) > 72) continue;
                s = 1;
                queue.emplace_back(px, py);
            }
        }
    }
    return undo_.back().size() != before;
}

void PartEditor::lift(f32 radius) {
    if (!ready() || undo_.empty() || undo_.back().empty()) { if (!undo_.empty() && undo_.back().empty()) undo_.pop_back(); return; }
    const i32 W = static_cast<i32>(set_.width), H = static_cast<i32>(set_.height);
    const Step& step = undo_.back();
    const u8 to8 = role_[step.front().first];
    i32 x0 = W, y0 = H, x1 = 0, y1 = 0;
    for (const auto& [i, was] : step) {
        const i32 x = static_cast<i32>(i % set_.width), y = static_cast<i32>(i / set_.width);
        x0 = std::min(x0, x); y0 = std::min(y0, y); x1 = std::max(x1, x + 1); y1 = std::max(y1, y + 1);
    }
    // Furo pequeno cercado pelo que acabou de ser pintado (brilho, traço fino).
    const usize most = static_cast<usize>(std::max(12.0f, 0.30f * radius * radius));
    const usize bw = static_cast<usize>(x1 - x0);
    std::vector<u8> seen(bw * static_cast<usize>(y1 - y0), 0);
    std::vector<usize> hole;
    std::vector<std::vector<usize>> closed;
    for (i32 y = y0; y < y1; ++y)
        for (i32 x = x0; x < x1; ++x) {
            const usize s = static_cast<usize>(y - y0) * bw + static_cast<usize>(x - x0);
            if (seen[s] || marked_[at(x, y)]) continue;
            hole.assign(1, at(x, y));
            seen[s] = 1;
            bool open = false;
            for (usize q = 0; q < hole.size(); ++q) {
                const i32 hx = static_cast<i32>(hole[q] % set_.width), hy = static_cast<i32>(hole[q] / set_.width);
                for (const auto& [dx, dy] : {std::pair{1, 0}, std::pair{-1, 0}, std::pair{0, 1}, std::pair{0, -1}}) {
                    const i32 px = hx + dx, py = hy + dy;
                    if (px < x0 || py < y0 || px >= x1 || py >= y1) { open = true; continue; }
                    u8& v = seen[static_cast<usize>(py - y0) * bw + static_cast<usize>(px - x0)];
                    if (v || marked_[at(px, py)]) continue;
                    v = 1;
                    hole.push_back(at(px, py));
                }
            }
            if (!open && hole.size() <= most) closed.push_back(hole);
        }
    for (const auto& h : closed) for (const usize i : h) if (image_[i * 4 + 3] >= 4) give(i, to8);
}

bool PartEditor::fill(Vec2 p, u32 role) {
    const i32 W = static_cast<i32>(set_.width), H = static_cast<i32>(set_.height);
    const i32 cx = static_cast<i32>(std::floor(p.x)), cy = static_cast<i32>(std::floor(p.y));
    if (!ready() || !std::isfinite(p.x + p.y) || cx < 0 || cy < 0 || cx >= W || cy >= H || (role >= kPartRoleCount && role != kErase)) return false;
    const usize start = at(cx, cy);
    if (image_[start * 4 + 3] < 4 || role_[start] == target(role)) return false;
    const u8 to8 = target(role), from = role_[start];
    undo_.emplace_back();
    if (undo_.size() > 60) undo_.erase(undo_.begin());
    std::fill(marked_.begin(), marked_.end(), u8{0});
    std::vector<usize> area{start};
    std::vector<u8> in(role_.size(), 0);
    in[start] = 1;
    const u8 seed[4] = {image_[start * 4], image_[start * 4 + 1], image_[start * 4 + 2], 0};
    for (usize q = 0; q < area.size(); ++q) {
        const usize i = area[q];
        const i32 x = static_cast<i32>(i % set_.width), y = static_cast<i32>(i / set_.width);
        for (const auto& [dx, dy] : {std::pair{1, 0}, std::pair{-1, 0}, std::pair{0, 1}, std::pair{0, -1}}) {
            const i32 px = x + dx, py = y + dy;
            if (px < 0 || py < 0 || px >= W || py >= H) continue;
            const usize j = at(px, py);
            if (in[j] || role_[j] != from || image_[j * 4 + 3] < 4 || apart(&image_[i * 4], &image_[j * 4]) > 16 || apart(seed, &image_[j * 4]) > 64) continue;
            in[j] = 1;
            area.push_back(j);
        }
    }
    // O traço em volta (até ~3% do rosto) vai junto: sozinho, ficaria parado para trás.
    std::vector<usize> edge = area, next;
    for (i32 ring = std::max(1, static_cast<i32>(std::lround(0.03f * rig_.faceR.x))); ring > 0 && !edge.empty(); --ring) {
        next.clear();
        for (const usize i : edge) {
            const i32 x = static_cast<i32>(i % set_.width), y = static_cast<i32>(i / set_.width);
            for (const auto& [dx, dy] : {std::pair{1, 0}, std::pair{-1, 0}, std::pair{0, 1}, std::pair{0, -1}}) {
                const i32 px = x + dx, py = y + dy;
                if (px < 0 || py < 0 || px >= W || py >= H) continue;
                const usize j = at(px, py);
                const i32 lum = (image_[j * 4] * 77 + image_[j * 4 + 1] * 150 + image_[j * 4 + 2] * 29) >> 8;
                const i32 base = (seed[0] * 77 + seed[1] * 150 + seed[2] * 29) >> 8;
                if (in[j] || role_[j] != from || image_[j * 4 + 3] < 4 || lum > base - 18) continue;
                in[j] = 1;
                next.push_back(j);
                area.push_back(j);
            }
        }
        edge.swap(next);
    }
    for (const usize i : area) give(i, to8);
    return true;
}

bool PartEditor::undo() {
    while (!undo_.empty() && undo_.back().empty()) undo_.pop_back();
    if (undo_.empty()) return false;
    for (const auto& [i, was] : undo_.back()) role_[i] = was;
    undo_.pop_back();
    return true;
}

void PartEditor::view(u32 role, u32 w, u32 h, u8* rgba) const {
    if (!ready() || !rgba || !w || !h) return;
    const f32 kx = static_cast<f32>(set_.width) / static_cast<f32>(w), ky = static_cast<f32>(set_.height) / static_cast<f32>(h);
    const u8 lit = target(role);
    std::vector<u8> mine(static_cast<usize>(w) * h, 0);
    std::vector<u32> column(w);
    for (u32 x = 0; x < w; ++x) column[x] = std::min(set_.width - 1, static_cast<u32>((static_cast<f32>(x) + 0.5f) * kx));
    for (u32 y = 0; y < h; ++y) {
        const usize line = static_cast<usize>(std::min(set_.height - 1, static_cast<u32>((static_cast<f32>(y) + 0.5f) * ky))) * set_.width;
        u8* d = rgba + static_cast<usize>(y) * w * 4;
        for (u32 x = 0; x < w; ++x, d += 4) {
            const usize i = line + column[x];
            const u8* s = &image_[i * 4];
            const bool on = role_[i] == lit && lit != kNone;
            mine[static_cast<usize>(y) * w + x] = on;
            if (on) { std::memcpy(d, s, 4); continue; }
            // O resto fica cinza e escuro, ainda legível para mirar o pincel.
            const u32 g = (s[0] * 77u + s[1] * 150u + s[2] * 29u) >> 8;
            for (u32 k = 0; k < 3; ++k) d[k] = static_cast<u8>(16u + (g * 3u + s[k]) / 11u);
            d[3] = role_[i] == kNone && s[3] >= 4 ? static_cast<u8>(s[3] / 5) : s[3];
        }
    }
    // Contorno da parte acesa.
    for (u32 y = 0; y < h; ++y)
        for (u32 x = 0; x < w; ++x) {
            const usize i = static_cast<usize>(y) * w + x;
            if (mine[i]) continue;
            const bool edge = (x > 0 && mine[i - 1]) || (x + 1 < w && mine[i + 1]) || (y > 0 && mine[i - w]) || (y + 1 < h && mine[i + w]);
            if (!edge) continue;
            u8* d = rgba + i * 4;
            d[0] = 45; d[1] = 230; d[2] = 200; d[3] = 255;
        }
}

/// A parte `role` com a caixa cobrindo [x0,x1)×[y0,y1); nasce no lugar dela da ordem de desenho.
Part& PartEditor::part_for(u32 role, u32 x0, u32 y0, u32 x1, u32 y1) {
    auto it = std::find_if(set_.parts.begin(), set_.parts.end(), [&](const Part& p) { return p.role == role; });
    if (it == set_.parts.end()) {
        Part p;
        p.role = role;
        p.x0 = x0; p.y0 = y0; p.w = x1 - x0; p.h = y1 - y0;
        p.rgba.assign(static_cast<usize>(p.w) * p.h * 4, 0);
        auto where = set_.parts.begin();
        for (auto q = set_.parts.begin(); q != set_.parts.end(); ++q) if (q->role < role && q->role < kPartArmLeft) where = q + 1;
        return *set_.parts.insert(where, std::move(p));
    }
    Part& p = *it;
    const u32 nx0 = std::min(p.x0, x0), ny0 = std::min(p.y0, y0), nx1 = std::max(p.x0 + p.w, x1), ny1 = std::max(p.y0 + p.h, y1);
    if (nx0 == p.x0 && ny0 == p.y0 && nx1 == p.x0 + p.w && ny1 == p.y0 + p.h) return p;
    std::vector<u8> grown(static_cast<usize>(nx1 - nx0) * (ny1 - ny0) * 4, 0);
    for (u32 y = 0; y < p.h; ++y)
        std::memcpy(&grown[(static_cast<usize>(p.y0 + y - ny0) * (nx1 - nx0) + (p.x0 - nx0)) * 4], &p.rgba[static_cast<usize>(y) * p.w * 4], static_cast<usize>(p.w) * 4);
    p.rgba = std::move(grown);
    p.x0 = nx0; p.y0 = ny0; p.w = nx1 - nx0; p.h = ny1 - ny0;
    return p;
}

bool PartEditor::apply(std::vector<u32>& touched) {
    touched.clear();
    if (!ready() || !changed()) return false;
    const i32 W = static_cast<i32>(set_.width), H = static_cast<i32>(set_.height);
    const usize n = role_.size();
    // As partes que recebem pixels, com a caixa deles e 1 px de borda.
    struct Box { u32 x0 = ~0u, y0 = ~0u, x1 = 0, y1 = 0; };
    std::array<Box, kPartRoleCount> gain;
    for (usize i = 0; i < n; ++i) {
        if (role_[i] == original_[i] || role_[i] == kNone) continue;
        const u32 x = static_cast<u32>(i % set_.width), y = static_cast<u32>(i / set_.width);
        Box& b = gain[role_[i]];
        b.x0 = std::min(b.x0, x ? x - 1 : 0u); b.y0 = std::min(b.y0, y ? y - 1 : 0u);
        b.x1 = std::max(b.x1, std::min(set_.width, x + 2)); b.y1 = std::max(b.y1, std::min(set_.height, y + 2));
    }
    for (u32 role = 0; role < kPartRoleCount; ++role) if (gain[role].x1) (void)part_for(role, gain[role].x0, gain[role].y0, gain[role].x1, gain[role].y1);
    std::array<i32, kPartRoleCount> z;
    z.fill(-1);
    for (usize k = 0; k < set_.parts.size(); ++k) if (z[set_.parts[k].role] < 0) z[set_.parts[k].role] = static_cast<i32>(k);
    std::vector<u8> dirty(set_.parts.size(), 0);
    std::vector<std::vector<u32>> hidden(set_.parts.size());   // pixels a preencher, por parte
    std::vector<std::vector<u8>> lost(set_.parts.size());      // 1 = ela aparecia ali (0 = já estava escondida)
    const auto pixel = [&](Part& p, i32 x, i32 y) -> u8* {
        const u32 ux = static_cast<u32>(x), uy = static_cast<u32>(y);
        if (ux < p.x0 || uy < p.y0 || ux >= p.x0 + p.w || uy >= p.y0 + p.h) return nullptr;
        return &p.rgba[(static_cast<usize>(uy - p.y0) * p.w + (ux - p.x0)) * 4];
    };
    static constexpr f32 kTent[3] = {1.0f, 2.0f, 1.0f};
    for (i32 y = 0; y < H; ++y)
        for (i32 x = 0; x < W; ++x) {
            const usize i = at(x, y);
            if (image_[i * 4 + 3] < 1) continue;
            // Quem ganhou pixels aqui em volta, e quanto deste pixel é dele.
            f32 weight = 0.0f, total = 0.0f;
            u8 to = role_[i];
            const bool own = role_[i] != original_[i];
            if (!own) {
                bool near = false;
                for (i32 dy = -1; dy <= 1 && !near; ++dy)
                    for (i32 dx = -1; dx <= 1; ++dx) {
                        const i32 px = x + dx, py = y + dy;
                        if (px < 0 || py < 0 || px >= W || py >= H) continue;
                        const usize j = at(px, py);
                        if (role_[j] != original_[j]) { near = true; to = role_[j]; break; }
                    }
                if (!near || to == role_[i]) continue;
            }
            for (i32 dy = -1; dy <= 1; ++dy)
                for (i32 dx = -1; dx <= 1; ++dx) {
                    const i32 px = x + dx, py = y + dy;
                    if (px < 0 || py < 0 || px >= W || py >= H) continue;
                    const usize j = at(px, py);
                    const f32 k = kTent[dx + 1] * kTent[dy + 1];
                    total += k;
                    if (role_[j] == to) weight += k;
                }
            f32 m = weight / total;
            // Borda do personagem, já meio transparente: inteira de um só, senão o alfa engrossa.
            if (image_[i * 4 + 3] < 254 || to == kNone) m = own ? 1.0f : 0.0f;
            if (m <= 0.0f) continue;
            const i32 zp = to == kNone ? -1 : z[to];
            for (i32 k = zp + 1; k < static_cast<i32>(set_.parts.size()); ++k) {
                Part& p = set_.parts[static_cast<usize>(k)];
                // A da frente que já estava ali por cima e não perdeu nada (cílio sobre o olho) fica.
                if (u8* d = pixel(p, x, y); d && d[3]) {
                    d[3] = static_cast<u8>(std::lround(static_cast<f32>(d[3]) * (1.0f - m)));
                    for (u32 c = 0; c < 3; ++c) d[c] = image_[i * 4 + c];
                    dirty[static_cast<usize>(k)] = 1;
                }
            }
            if (zp < 0) continue;
            Part& p = set_.parts[static_cast<usize>(zp)];
            u8* d = pixel(p, x, y);
            if (!d) continue;
            const u8 was = own ? original_[i] : role_[i];
            const bool fromFront = was != kNone && z[was] > zp;
            const u8 full = image_[i * 4 + 3];
            d[3] = fromFront ? full : std::max(d[3], static_cast<u8>(std::lround(m * static_cast<f32>(full))));
            std::memcpy(d, &image_[i * 4], 3);
            dirty[static_cast<usize>(zp)] = 1;
            // Atrás dela, quem mostrava este desenho não pode continuar com ele.
            for (i32 k = 0; k < zp; ++k) {
                Part& b = set_.parts[static_cast<usize>(k)];
                u8* q = pixel(b, x, y);
                if (!q || !q[3] || (b.role != was && apart(q, &image_[i * 4]) > 6)) continue;
                if (m > 0.999f && full >= 254) { hidden[static_cast<usize>(k)].push_back(static_cast<u32>(i)); lost[static_cast<usize>(k)].push_back(b.role == was); }
                else if (full < 254) { q[3] = 0; dirty[static_cast<usize>(k)] = 1; }
            }
        }

    // O que a parte de trás passa a esconder: continua com as cores dela, até perto
    // de onde ela aparece, e nunca rente ao contorno de fora.
    std::vector<f32> open;
    for (usize k = 0; k < set_.parts.size(); ++k) {
        if (hidden[k].empty()) continue;
        Part& p = set_.parts[k];
        dirty[k] = 1;
        const usize pn = static_cast<usize>(p.w) * p.h;
        std::vector<u8> region(pn, 0), known(pn, 0), seen(pn, 0);
        const auto local = [&](u32 i) { return static_cast<usize>(i / set_.width - p.y0) * p.w + (i % set_.width - p.x0); };
        for (const u32 i : hidden[k]) region[local(i)] = 1;
        for (u32 y = 0; y < p.h; ++y)
            for (u32 x = 0; x < p.w; ++x) {
                const usize o = static_cast<usize>(y) * p.w + x;
                seen[o] = role_[(static_cast<usize>(p.y0) + y) * set_.width + p.x0 + x] == p.role;
                known[o] = seen[o] && p.rgba[o * 4 + 3] >= 250;
            }
        const std::vector<f32> toHole = distance_to(region, p.w, p.h);
        usize sources = 0;
        const f32 pen = std::clamp(0.02f * rig_.faceR.x, 1.5f, 4.0f);   // o traço da divisa não serve de cor
        for (usize o = 0; o < pn; ++o) { known[o] = known[o] && toHole[o] > pen; sources += known[o]; }
        if (sources < 12) {
            // A parte inteira mudou de dono: não sobra cor dela para continuar.
            for (usize o = 0; o < pn; ++o) if (region[o]) p.rgba[o * 4 + 3] = 0;
            continue;
        }
        // Só a volta do buraco, para o preenchimento não custar a imagem toda.
        const f32 margin = std::max(24.0f, 0.6f * rig_.faceR.x);
        u32 x0 = p.w, y0 = p.h, x1 = 0, y1 = 0;
        for (u32 y = 0; y < p.h; ++y)
            for (u32 x = 0; x < p.w; ++x)
                if (region[static_cast<usize>(y) * p.w + x]) { x0 = std::min(x0, x); y0 = std::min(y0, y); x1 = std::max(x1, x + 1); y1 = std::max(y1, y + 1); }
        const u32 pad = static_cast<u32>(margin);
        x0 = x0 > pad ? x0 - pad : 0; y0 = y0 > pad ? y0 - pad : 0; x1 = std::min(p.w, x1 + pad); y1 = std::min(p.h, y1 + pad);
        const auto crop = [&](u32& cx0, u32& cy0, u32& cx1, u32& cy1) {
            usize any = 0;
            for (u32 y = cy0; y < cy1; ++y) for (u32 x = cx0; x < cx1; ++x) any += known[static_cast<usize>(y) * p.w + x];
            if (any < 12) { cx0 = cy0 = 0; cx1 = p.w; cy1 = p.h; }
        };
        crop(x0, y0, x1, y1);
        const u32 cw = x1 - x0, ch = y1 - y0;
        std::vector<f32> rgb(static_cast<usize>(cw) * ch * 3);
        std::vector<u8> ck(static_cast<usize>(cw) * ch), cr(static_cast<usize>(cw) * ch);
        for (u32 y = 0; y < ch; ++y)
            for (u32 x = 0; x < cw; ++x) {
                const usize o = static_cast<usize>(y + y0) * p.w + x + x0, c = static_cast<usize>(y) * cw + x;
                ck[c] = known[o];
                cr[c] = region[o];
                for (u32 q = 0; q < 3; ++q) rgb[c * 3 + q] = to_linear(p.rgba[o * 4 + q]);
            }
        membrane_fill(rgb, ck, cr, cw, ch);
        if (hidden[k].size() > 400) (void)inpaint_fill(rgb, ck, cr, cw, ch);
        const std::vector<f32> dSeen = distance_to(seen, p.w, p.h);
        if (open.empty()) {
            std::vector<u8> clear(n);
            for (usize i = 0; i < n; ++i) clear[i] = role_[i] == kNone || role_[i] == kPartBackground || image_[i * 4 + 3] < 250;
            open = distance_to(clear, set_.width, set_.height);
        }
        const f32 reach = p.role == kPartBackground ? 1e8f : (part_is_hair(p.role) || p.role == kPartAccessory ? 0.5f : 1.5f) * rig_.faceR.x;
        for (usize h = 0; h < hidden[k].size(); ++h) {
            const u32 i = hidden[k][h];
            const usize o = local(i);
            const usize c = static_cast<usize>(i / set_.width - p.y0 - y0) * cw + (i % set_.width - p.x0 - x0);
            u8* d = &p.rgba[o * 4];
            for (u32 q = 0; q < 3; ++q) d[q] = to_srgb8(rgb[c * 3 + q]);
            if (p.role == kPartBackground || !lost[k][h]) continue;
            const f32 fade = saturate((reach - dSeen[o]) / std::max(0.15f * reach, 1.0f));
            if (open[i] < 0.8f * dSeen[o] && open[i] < 0.35f * rig_.faceR.x) d[3] = 0;
            else d[3] = static_cast<u8>(std::lround(static_cast<f32>(d[3]) * fade));
        }
    }

    // O que depende das partes tocadas: abertura dos olhos e a linha da boca.
    for (u32 e = 0; e < 2; ++e) {
        const Vec2 ce = rig_.eye[e], s{std::max(rig_.eyeR[e].x, 0.5f), std::max(rig_.eyeR[e].y, 0.5f)};
        i32 top = H, low = -1;
        bool moved = false;
        for (i32 y = std::max(0, static_cast<i32>(ce.y - 1.5f * s.y)); y < std::min(H, static_cast<i32>(ce.y + 1.5f * s.y) + 1); ++y)
            for (i32 x = std::max(0, static_cast<i32>(ce.x - 0.35f * s.x)); x < std::min(W, static_cast<i32>(ce.x + 0.35f * s.x) + 1); ++x) {
                const auto eye = [&](u8 l) { return l == kPartEyeWhiteL + e || l == kPartIrisL + e; };
                moved = moved || eye(role_[at(x, y)]) != eye(original_[at(x, y)]);
                if (eye(role_[at(x, y)])) { top = std::min(top, y); low = std::max(low, y + 1); }
            }
        if (moved && set_.eye[e].ok()) {
            const Part* face = nullptr;
            for (const Part& p : set_.parts) if (p.role == kPartFace) face = &p;
            const auto skin = [&](i32 x, i32 y, u8 (&q)[3]) {
                if (!face || x < static_cast<i32>(face->x0) || y < static_cast<i32>(face->y0) || x >= static_cast<i32>(face->x0 + face->w) || y >= static_cast<i32>(face->y0 + face->h)) return false;
                const u8* s = &face->rgba[(static_cast<usize>(y - static_cast<i32>(face->y0)) * face->w + static_cast<usize>(x - static_cast<i32>(face->x0))) * 4];
                for (u32 k = 0; k < 3; ++k) q[k] = s[k];
                return s[3] > 250;
            };
            const EyeShape old = set_.eye[e];   // o cílio fica como foi medido ao separar
            set_.eye[e] = measure_eye(image_.data(), role_, set_.width, set_.height, rig_, e, skin);
            set_.eye[e].pen = old.pen;
            set_.eye[e].fold = old.fold;
            for (u32 k = 0; k < 2; ++k) { set_.eye[e].tip[k] = old.tip[k]; set_.eye[e].tipTo[k] = old.tipTo[k]; }
        }
        if (moved && low - top >= 2)
            set_.lid[e] = Vec2{std::clamp((static_cast<f32>(top) - ce.y) / s.y, -1.5f, 0.5f), std::clamp((static_cast<f32>(low) - ce.y) / s.y, -0.5f, 1.5f)};
    }
    for (usize k = 0; k < set_.parts.size(); ++k) {
        if (!dirty[k]) continue;
        touched.push_back(set_.parts[k].role);
        if (set_.parts[k].role != kPartMouth) continue;
        const u32 before = set_.mouth.kind;
        set_.mouth = measure_mouth(set_.parts[k], before == kMouthDrawnOpen ? 1 : before == kMouthLegacy ? -1 : 0);
        if (set_.drawing && set_.mouth.kind == kMouthLips) set_.mouth.kind = kMouthLine;
        if (set_.drawing && set_.mouth.kind == kMouthDrawnOpen)
            for (const Part& q : set_.parts) if (q.role == kPartFace) set_.mouth.cut = measure_open_mouth(set_.parts[k], q);
    }
    original_ = role_;
    undo_.clear();
    return !touched.empty();
}

} // namespace aurea::face_rig
