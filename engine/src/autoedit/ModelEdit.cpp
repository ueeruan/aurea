// =============================================================================
//  Aurea / autoedit / ModelEdit.cpp — regras do "Model Edit by Aurea" / AureaEdita
//  (ver ModelEdit.hpp). O molde e os looks vêm da edit recriada e medida
//  (build/paqueta-aviao/molde.py gera os dois .inl).
// =============================================================================
#include "aurea/autoedit/ModelEdit.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace aurea::autoedit::model {

namespace {
#include "ModelEditStyle.inl"
#include "ModelEditLuts.inl"

/// Média do deslocamento fora das transições: o enquadramento do Paquetá não
/// vale para outro clipe, só o movimento em volta dele.
struct Centre { f32 x = 0, y = 0; };
Centre centre() noexcept {
    static const Centre c = [] {
        Centre m;
        u32 n = 0;
        for (u32 i = static_cast<u32>(kWhipInFrames); i + static_cast<u32>(kWhipOutFrames) < kTemplateFrames; ++i, ++n) {
            m.x += kOffsetX[i];
            m.y += kOffsetY[i];
        }
        if (n) { m.x /= static_cast<f32>(n); m.y /= static_cast<f32>(n); }
        return m;
    }();
    return c;
}

f32 at(const f32* a, f64 t) noexcept {
    const f64 last = static_cast<f64>(kTemplateFrames - 1);
    t = std::clamp(t, 0.0, last);
    const u32 i = static_cast<u32>(std::floor(t));
    const u32 j = std::min(i + 1, kTemplateFrames - 1);
    const f32 w = static_cast<f32>(t - i);
    return a[i] + (a[j] - a[i]) * w;
}

/// Quadro da timeline → tempo do molde (0..64), batida a batida.
f64 template_time(const Block& b, f64 frame) noexcept {
    std::vector<f64> u = b.beats;
    if (u.empty() || u.front() > b.start + 0.5) u.insert(u.begin(), b.start);
    if (u.size() > kBeatsPerBlock) u.resize(kBeatsPerBlock);
    const usize k = u.size();
    u.push_back(b.end);
    // k intervalos de quem edita → os k primeiros do molde, o último indo até o fim.
    std::vector<f64> t(k + 1);
    for (usize i = 0; i < k; ++i) t[i] = kTemplateBeats[i];
    t[k] = kTemplateBeats[kBeatsPerBlock];
    for (usize i = 0; i < k; ++i) {
        if (frame < u[i + 1] || i + 1 == k) {
            const f64 span = std::max(1e-6, u[i + 1] - u[i]);
            const f64 w = std::clamp((frame - u[i]) / span, 0.0, 1.0);
            return t[i] + w * (t[i + 1] - t[i]);
        }
    }
    return t[k];
}

f64 median_period(const std::vector<f64>& marks) {
    std::vector<f64> d;
    for (usize i = 1; i < marks.size(); ++i)
        if (marks[i] - marks[i - 1] >= 3.0) d.push_back(marks[i] - marks[i - 1]);
    if (d.empty()) return 0;
    std::nth_element(d.begin(), d.begin() + d.size() / 2, d.end());
    return d[d.size() / 2];
}

} // namespace

std::vector<f64> beat_grid(std::vector<f64> marks, f64 from, f64 to, f64 fps, f64 bpm) {
    marks.erase(std::remove_if(marks.begin(), marks.end(), [](f64 v) { return !std::isfinite(v); }), marks.end());
    std::sort(marks.begin(), marks.end());
    marks.erase(std::unique(marks.begin(), marks.end(), [](f64 a, f64 b) { return std::fabs(a - b) < 1.0; }), marks.end());
    if (!(fps > 0) || !(to > from)) return {};
    f64 period = marks.size() >= 2 ? median_period(marks) : 0.0;
    if (!(period > 0)) {
        period = fps * 60.0 / std::clamp(bpm, 40.0, 240.0);
        marks.assign(1, from);
    }
    std::vector<f64> out;
    for (f64 f = marks.front(); f > from - 0.5; f -= period) out.push_back(f);
    std::reverse(out.begin(), out.end());
    if (!out.empty()) out.pop_back();   // a primeira marca entra de novo abaixo
    out.insert(out.end(), marks.begin(), marks.end());
    for (f64 f = out.back() + period; f < to + period + 0.5; f += period) out.push_back(f);
    return out;
}

std::vector<Block> arrange_blocks(u32 clipCount, const std::vector<f64>& beats, u32 blocks) {
    std::vector<Block> out;
    if (!clipCount || beats.size() < 2) return out;
    for (u32 b = 0; b < blocks; ++b) {
        const usize i0 = static_cast<usize>(b) * kBeatsPerBlock;
        const usize i1 = i0 + kBeatsPerBlock;
        if (i1 >= beats.size()) break;
        Block k;
        k.clip = b % clipCount;
        k.start = beats[i0];
        k.end = beats[i1];
        k.beats.assign(beats.begin() + static_cast<std::ptrdiff_t>(i0), beats.begin() + static_cast<std::ptrdiff_t>(i1));
        k.loopSource = true;
        k.index = b;
        out.push_back(std::move(k));
    }
    return out;
}

std::vector<Block> placed_blocks(const std::vector<Placed>& clips, const std::vector<f64>& beats) {
    std::vector<Block> out;
    if (clips.empty()) return out;
    const f64 period = std::max(4.0, median_period(beats));
    auto snap = [&](f64 f) {
        if (beats.empty()) return f;
        const auto it = std::lower_bound(beats.begin(), beats.end(), f);
        f64 best = f, dist = period * 0.5 + 1e-6;
        if (it != beats.end() && std::fabs(*it - f) < dist) { best = *it; dist = std::fabs(*it - f); }
        if (it != beats.begin() && std::fabs(*(it - 1) - f) < dist) best = *(it - 1);
        return best;
    };
    std::vector<Placed> c = clips;
    for (Placed& p : c) { p.start = snap(p.start); p.end = snap(p.end); }
    // Cortes que quase se tocam viram um corte só.
    for (usize i = 0; i + 1 < c.size(); ++i)
        if (std::fabs(c[i].end - c[i + 1].start) <= period * 0.5) c[i].end = c[i + 1].start;
    for (u32 i = 0; i < c.size(); ++i) {
        const f64 s = c[i].start, e = c[i].end;
        if (!(e > s + 1)) continue;
        std::vector<f64> inside{s};
        for (f64 b : beats) if (b > s + 1 && b < e - 1) inside.push_back(b);
        const usize groups = std::max<usize>(1, (inside.size() + kBeatsPerBlock - 1) / kBeatsPerBlock);
        for (usize g = 0; g < groups; ++g) {
            Block k;
            k.clip = i;
            const usize a = g * kBeatsPerBlock;
            const usize z = std::min(inside.size(), a + kBeatsPerBlock);
            k.start = inside[a];
            k.end = z < inside.size() ? inside[z] : e;
            k.beats.assign(inside.begin() + static_cast<std::ptrdiff_t>(a), inside.begin() + static_cast<std::ptrdiff_t>(z));
            k.whipIn = g == 0;
            k.whipOut = g + 1 == groups;
            k.loopSource = g == 0;
            k.index = i;
            out.push_back(std::move(k));
        }
    }
    return out;
}

Sample sample(const Block& block, f64 frame) {
    const f64 t = template_time(block, frame);
    // Fora de um corte, as transições ficam no valor de logo depois/antes delas.
    f64 tt = t;
    const f64 lastT = static_cast<f64>(kTemplateFrames);
    if (!block.whipIn && tt < kWhipInFrames) tt = kWhipInFrames;
    if (!block.whipOut && tt > lastT - kWhipOutFrames - 1) tt = lastT - kWhipOutFrames - 1;
    Sample s;
    s.speed = at(kSpeed, t);
    s.zoom = at(kZoom, t);
    const Centre c = centre();
    s.offsetX = at(kOffsetX, tt) - c.x;
    s.offsetY = at(kOffsetY, tt) - c.y;
    s.rotation = at(kRotation, tt);
    s.blurH = at(kBlurH, tt);
    s.blurV = at(kBlurV, tt);
    s.exposure = at(kExposure, tt);
    if (block.whipIn && block.index >= 2 && t < 8.0) {
        const f64 r = std::clamp(t, 0.0, 7.0);
        const u32 i = static_cast<u32>(std::floor(r));
        const u32 j = std::min(i + 1, 7u);
        s.rgb = kRgbEntry[i] + (kRgbEntry[j] - kRgbEntry[i]) * static_cast<f32>(r - i);
    }
    return s;
}

std::vector<f64> source_curve(const Block& block, f64 sourceIn, f64 sourceLast) {
    const i64 a = static_cast<i64>(std::llround(block.start)), z = static_cast<i64>(std::llround(block.end));
    std::vector<f64> out;
    if (z <= a) return out;
    std::vector<f64> speed;
    f64 total = 0;
    for (i64 f = a; f < z; ++f) {
        const f64 v = std::max(0.0f, sample(block, static_cast<f64>(f)).speed);
        speed.push_back(v);
        total += v;
    }
    sourceIn = std::clamp(sourceIn, 0.0, std::max(0.0, sourceLast));
    const f64 room = std::max(0.0, sourceLast - sourceIn);
    const f64 k = total > room && total > 0 ? room / total : 1.0;
    f64 s = sourceIn;
    for (usize i = 0; i < speed.size(); ++i) {
        out.push_back(std::min(s, sourceLast));
        s += speed[i] * k;
    }
    return out;
}

std::string look_cube(bool vivid) {
    const u16* data = vivid ? kLookVivid : kLookMuted;
    std::string out = vivid ? "TITLE \"Model Edit by Aurea - viva\"\n" : "TITLE \"Model Edit by Aurea - apagada\"\n";
    out += "LUT_3D_SIZE 17\nDOMAIN_MIN 0 0 0\nDOMAIN_MAX 1 1 1\n";
    char line[64];
    const u32 n = kLutSize * kLutSize * kLutSize;
    for (u32 i = 0; i < n; ++i) {
        std::snprintf(line, sizeof line, "%.5f %.5f %.5f\n", data[i * 3] / 65535.0, data[i * 3 + 1] / 65535.0,
                      data[i * 3 + 2] / 65535.0);
        out += line;
    }
    return out;
}

std::vector<Key> simplify(const std::vector<Key>& keys, f64 tolerance) {
    if (keys.size() <= 2) return keys;
    std::vector<Key> out{keys.front()};
    usize anchor = 0;
    for (usize j = 2; j < keys.size(); ++j) {
        const Key& a = keys[anchor];
        const Key& b = keys[j];
        bool fits = true;
        for (usize m = anchor + 1; m < j && fits; ++m) {
            const f64 w = static_cast<f64>(keys[m].frame - a.frame) / static_cast<f64>(std::max<i64>(1, b.frame - a.frame));
            fits = std::fabs(a.value + (b.value - a.value) * w - keys[m].value) <= tolerance;
        }
        if (!fits) {
            out.push_back(keys[j - 1]);
            anchor = j - 1;
        }
    }
    out.push_back(keys.back());
    return out;
}

} // namespace aurea::autoedit::model
