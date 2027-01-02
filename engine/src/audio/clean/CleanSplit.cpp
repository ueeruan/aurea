// Voz x música sem rede (ver CleanDsp.hpp): a voz costuma estar no meio do
// estéreo, muda de altura o tempo todo e não se repete; o acompanhamento abre
// para os lados, segura notas, bate e se repete. Quem canta também segura nota:
// nesse caso entra a melodia mais forte do meio. É menos do que uma rede faz.
#include "CleanDsp.hpp"

#include <algorithm>
#include <cmath>

namespace aurea::audio::clean {
namespace {

constexpr u32 kFirst = 5, kLast = 700;      ///< 117 Hz a 16 kHz
constexpr f32 kTiny = 1e-12f;
// Pesos do fundo, medidos com voz e música separadas (build/audio-limpo/sep.py).
constexpr f32 kSideWeight = 0.4f, kBack = 0.25f, kHold = 0.95f, kBeat = 0.5f;

f32 median(f32* v, usize n) noexcept { std::nth_element(v, v + n / 2, v + n); return v[n / 2]; }

/// Oito somas lado a lado: o compilador usa o vetor sem precisar de contas inexatas.
f32 dot(const f32* a, const f32* b, u32 n) noexcept {
    f32 s[8]{};
    for (u32 i = 0; i + 8 <= n; i += 8) for (u32 j = 0; j < 8; ++j) s[j] += a[i + j] * b[i + j];
    return s[0] + s[1] + s[2] + s[3] + s[4] + s[5] + s[6] + s[7];
}

/// Fundo que se repete: cada quadro é comparado com todos os outros (a mais de
/// 1 s) e o fundo é a mediana dos mais parecidos.
void repeating(const Grid<f32>& mag, Grid<f32>& back) {
    const u32 T = mag.frames;
    constexpr u32 kBands = 64, kAway = 94, kTake = 11;
    Grid<f32> sketch;
    sketch.reset(T, kBands);
    std::vector<u32> edge(kBands + 1);
    for (u32 b = 0; b <= kBands; ++b) edge[b] = static_cast<u32>(3.0f * std::pow(600.0f / 3.0f, static_cast<f32>(b) / kBands));
    for (u32 t = 0; t < T; ++t) {
        f32* o = sketch.row(t); const f32* m = mag.row(t);
        f32 mean = 0.0f, norm = kTiny;
        for (u32 b = 0; b < kBands; ++b) { f32 s = 0.0f; const u32 z = std::max(edge[b] + 1, edge[b + 1]); for (u32 k = edge[b]; k < z; ++k) s += m[k]; o[b] = std::log(s / static_cast<f32>(z - edge[b]) + 1e-5f); mean += o[b] / kBands; }
        for (u32 b = 0; b < kBands; ++b) { o[b] -= mean; norm += o[b] * o[b]; }
        norm = 1.0f / std::sqrt(norm);
        for (u32 b = 0; b < kBands; ++b) o[b] *= norm;
    }
    back.reset(T, mag.bins);
    std::vector<f32> like(T), soft(T);
    std::vector<u32> pick;
    f32 pool[kTake];
    for (u32 t = 0; t < T; ++t) {
        const f32* a = sketch.row(t);
        for (u32 j = 0; j < T; ++j) { const f32* b = sketch.row(j); like[j] = dot(a, b, kBands); }
        pick.clear();
        for (u32 n = 0; n < kTake; ++n) {
            u32 best = T;
            f32 top = -2.0f;
            for (u32 j = 0; j < T; ++j) if ((j + kAway < t || j > t + kAway) && like[j] > top) { top = like[j]; best = j; }
            if (best == T) break;
            pick.push_back(best);
            for (u32 j = best > 6 ? best - 6 : 0; j < std::min(T, best + 7); ++j) like[j] = -3.0f;
        }
        const f32* m = mag.row(t);
        f32* o = back.row(t);
        if (pick.size() < 4) { std::copy_n(m, mag.bins, o); continue; }
        for (u32 k = 0; k < mag.bins; ++k) { for (usize i = 0; i < pick.size(); ++i) pool[i] = mag.row(pick[i])[k]; o[k] = std::min(m[k], median(pool, pick.size())); }
    }
}

/// A melodia mais forte do meio, seguida no tempo, e os harmônicos dela (0..1).
void melody(const Grid<f32>& mag, const Grid<f32>& centre, Grid<f32>& comb) {
    constexpr u32 kNotes = 192, kHarmonics = 10;         // 80 a 1280 Hz, 25 cents
    constexpr i32 kStep = 12;                            // até 3 semitons por quadro
    constexpr f32 kMove = 0.02f, kJump = 0.8f, kTop = 9000.0f, kWidth = 1.6f;
    const u32 T = mag.frames, K = mag.bins;
    comb.reset(T, K);
    std::vector<f32> note(kNotes), peak(K);
    for (u32 n = 0; n < kNotes; ++n) note[n] = 80.0f * std::exp2(static_cast<f32>(n) / 48.0f);
    Grid<f32> strength;
    strength.reset(T, kNotes);
    f32 pool[13];
    f64 mean = 0.0;
    for (u32 t = 0; t < T; ++t) {
        const f32* m = mag.row(t); const f32* c = centre.row(t);
        std::fill(peak.begin(), peak.end(), 0.0f);
        for (u32 k = 1; k + 1 < K && static_cast<f32>(k) * kBinHz < kTop + 2.0f * kBinHz; ++k) {
            usize n = 0;
            for (i32 j = -6; j <= 6; ++j) { const i32 i = static_cast<i32>(k) + j; if (i >= 0 && i < static_cast<i32>(K)) pool[n++] = m[i]; }
            peak[k] = std::sqrt(std::max(0.0f, m[k] - median(pool, n)) * c[k]);
        }
        f32* s = strength.row(t);
        f32 top = 0.0f;
        for (u32 n = 0; n < kNotes; ++n) {
            f32 w = 1.0f, sum = 0.0f;
            for (u32 h = 1; h <= kHarmonics && note[n] * static_cast<f32>(h) < kTop; ++h, w *= 0.85f) {
                const f32 at = note[n] * static_cast<f32>(h) / kBinHz;
                const u32 k = static_cast<u32>(at);
                const f32 f = at - static_cast<f32>(k);
                sum += w * (peak[k] * (1.0f - f) + peak[k + 1] * f);
            }
            s[n] = sum; top = std::max(top, sum);
        }
        mean += top / static_cast<f64>(T);
    }
    if (mean <= 1e-9) return;
    // O caminho que junta força e continuidade, achado de trás para a frente.
    std::vector<f32> score(kNotes), next(kNotes);
    Grid<u8> from;
    from.reset(T, kNotes);
    const f32 scale = static_cast<f32>(1.0 / mean);
    for (u32 n = 0; n < kNotes; ++n) score[n] = strength.row(0)[n] * scale;
    for (u32 t = 1; t < T; ++t) {
        const u32 best = static_cast<u32>(std::max_element(score.begin(), score.end()) - score.begin());
        for (u32 n = 0; n < kNotes; ++n) {
            f32 top = score[best] - kJump;
            u32 at = best;
            for (i32 j = std::max(-kStep, -static_cast<i32>(n)); j <= kStep && static_cast<i32>(n) + j < static_cast<i32>(kNotes); ++j) {
                const u32 i = static_cast<u32>(static_cast<i32>(n) + j);
                const f32 v = score[i] - kMove * static_cast<f32>(std::abs(j));
                if (v > top) { top = v; at = i; }
            }
            next[n] = top + strength.row(t)[n] * scale;
            from.row(t)[n] = static_cast<u8>(at);
        }
        score.swap(next);
    }
    std::vector<f32> pitch(T), smooth(T);
    u32 n = static_cast<u32>(std::max_element(score.begin(), score.end()) - score.begin());
    for (u32 t = T; t-- > 0;) { pitch[t] = note[n]; if (t) n = from.row(t)[n]; }
    for (u32 t = 0; t < T; ++t) {
        f32 sum = 0.0f, w = 0.0f;
        for (i32 j = -3; j <= 3; ++j) { const f32 g = std::exp(-0.5f * static_cast<f32>(j * j)); sum += g * pitch[static_cast<u32>(std::clamp<i32>(static_cast<i32>(t) + j, 0, static_cast<i32>(T) - 1))]; w += g; }
        smooth[t] = sum / w;
    }
    for (u32 t = 0; t < T; ++t) {
        const f32 f0 = smooth[t], slide = std::fabs(smooth[std::min(T - 1, t + 1)] - smooth[t ? t - 1 : 0]) / kBinHz;
        f32* o = comb.row(t);
        for (u32 k = 1; k < K && static_cast<f32>(k) * kBinHz < kTop; ++k) {
            const f32 h = std::round(static_cast<f32>(k) * kBinHz / f0);
            if (h < 1.0f) continue;
            const f32 wide = kWidth + slide * h;         // harmônico alto de nota que anda ocupa mais
            const f32 off = std::max(0.0f, std::fabs(static_cast<f32>(k) - h * f0 / kBinHz) - 0.5f * wide) / (0.55f * wide);
            o[k] = std::exp(-0.5f * off * off) * centre.row(t)[k];
        }
    }
}

} // namespace

void voice_mask(const Channels& x, f32 singing, Grid<f32>& mask, VoiceShare* share) {
    const u32 T = x[0].frames, K = kBins;
    mask.reset(T, K);
    if (!T) return;
    const bool stereo = x.size() == 2;
    Grid<f32> mag, back, centre;
    mag.reset(T, K);
    for (u32 t = 0; t < T; ++t) {
        f32* m = mag.row(t); const cf* l = x[0].row(t); const cf* r = x.back().row(t);
        for (u32 k = 0; k < K; ++k) m[k] = 0.5f * std::abs(l[k] + r[k]);
    }
    // Quanto do ponto está no meio do estéreo, medido numa vizinhança curta.
    centre.reset(T, K);
    if (stereo) {
        Grid<f32> cross, side;
        cross.reset(T, K); side.reset(T, K);
        for (u32 t = 0; t < T; ++t) {
            const cf* l = x[0].row(t); const cf* r = x[1].row(t);
            f32* c = cross.row(t); f32* s = side.row(t);
            for (u32 k = 0; k < K; ++k) { c[k] = std::norm(l[k] + r[k]); s[k] = std::norm(l[k] - r[k]); }
        }
        for (u32 t = 0; t < T; ++t) {
            f32* o = centre.row(t);
            for (u32 k = 0; k < K; ++k) {
                f32 m = kTiny, s = 0.0f;
                for (i32 dt = -1; dt <= 1; ++dt) {
                    const u32 j = static_cast<u32>(std::clamp<i32>(static_cast<i32>(t) + dt, 0, static_cast<i32>(T) - 1));
                    const f32 w = dt ? 0.5f : 1.0f;
                    const u32 a = k ? k - 1 : 0, b = std::min(K - 1, k + 1);
                    m += w * (0.5f * cross.row(j)[a] + cross.row(j)[k] + 0.5f * cross.row(j)[b]);
                    s += w * (0.5f * side.row(j)[a] + side.row(j)[k] + 0.5f * side.row(j)[b]);
                }
                // Som aberto: lado ≈ meio. Som no meio: lado ≈ 0.
                o[k] = std::max(0.0f, 1.0f - kSideWeight * s / m);
            }
        }
    } else std::fill(centre.v.begin(), centre.v.end(), 1.0f);
    repeating(mag, back);
    // Nota segura (parada por ~0,6 s) e batida (larga na frequência) são fundo.
    std::vector<f32> pool(64), hold(K), beat(K);
    std::vector<f32> sharp(K);
    for (u32 t = 0; t < T; ++t) {
        const f32* m = mag.row(t);
        f32* o = mask.row(t);
        for (u32 k = kFirst; k < kLast; ++k) {
            usize n = 0;
            for (i32 j = -32; j <= 32; j += 4) { const i32 i = static_cast<i32>(t) + j; if (i >= 0 && i < static_cast<i32>(T)) pool[n++] = mag.row(static_cast<u32>(i))[k]; }
            hold[k] = median(pool.data(), n);
            n = 0;
            for (i32 j = -4; j <= 4; ++j) { const i32 i = static_cast<i32>(t) + j; if (i >= 0 && i < static_cast<i32>(T)) pool[n++] = mag.row(static_cast<u32>(i))[k]; }
            sharp[k] = median(pool.data(), n);
            n = 0;
            for (i32 j = -12; j <= 12; j += 2) { const i32 i = static_cast<i32>(k) + j; if (i >= 1 && i < static_cast<i32>(K)) pool[n++] = m[i]; }
            beat[k] = median(pool.data(), n);
        }
        for (u32 k = kFirst; k < kLast; ++k) {
            const f32 b = std::min(m[k], std::max({kBack * back.row(t)[k], kHold * hold[k], kBeat * std::max(0.0f, beat[k] - sharp[k])}));
            const f32 v = std::max(0.0f, m[k] - b);
            const f32 wiener = v * v / (v * v + b * b + kTiny);
            o[k] = centre.row(t)[k] * wiener * std::min(1.0f, (static_cast<f32>(k) - kFirst + 1.0f) / 3.0f);
        }
    }
    // Buraco e ponto solto viram chiado metálico: média curta nos dois eixos.
    Grid<f32> soft;
    soft.reset(T, K);
    for (u32 t = 0; t < T; ++t) {
        const f32* a = mask.row(t ? t - 1 : 0); const f32* b = mask.row(t); const f32* c = mask.row(std::min(T - 1, t + 1));
        f32* o = soft.row(t);
        for (u32 k = 1; k + 1 < K; ++k) o[k] = 0.25f * (a[k] + c[k]) + 0.25f * b[k] + 0.125f * (b[k - 1] + b[k + 1]);
    }
    mask.v.swap(soft.v);
    if (singing <= 0.0f && !share) return;
    melody(mag, centre, soft);
    for (u32 t = 0; t < T; ++t) {
        const f32* m = mag.row(t); const f32* s = soft.row(t);
        f32* o = mask.row(t);
        if (share) for (u32 k = kFirst; k < kLast; ++k) {
            const f32 a = o[k] * m[k], b = std::max(0.0f, s[k] - o[k]) * m[k];
            share->spoken += static_cast<f64>(a) * a; share->tune += static_cast<f64>(b) * b;
        }
        for (u32 k = 1; k + 1 < K; ++k) o[k] = std::max(o[k], singing * s[k]);
    }
}

} // namespace aurea::audio::clean
