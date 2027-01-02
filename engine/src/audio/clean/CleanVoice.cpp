// Voz: eco, presença de fala (ver CleanDsp.hpp).
#include "CleanDsp.hpp"

#include <algorithm>
#include <cmath>

namespace aurea::audio::clean {
namespace {

struct TapPlan { u32 from, to, taps; };
/// O eco dura mais nos graves e médios; nos agudos poucos quadros bastam.
constexpr TapPlan kTaps[] = {{3, 48, 22}, {48, 172, 16}, {172, 430, 8}};
constexpr u32 kDelay = 4;     ///< 43 ms: o começo da sala faz parte da voz

/// Σ a·conj(b) com oito somas lado a lado (vetor sem contas inexatas).
std::complex<f64> correlate(const f32* ar, const f32* ai, const f32* br, const f32* bi, u32 n) noexcept {
    f32 re[8]{}, im[8]{};
    u32 t = 0;
    for (; t + 8 <= n; t += 8)
        for (u32 j = 0; j < 8; ++j) { re[j] += ar[t + j] * br[t + j] + ai[t + j] * bi[t + j]; im[j] += ai[t + j] * br[t + j] - ar[t + j] * bi[t + j]; }
    f64 x = 0.0, y = 0.0;
    for (u32 j = 0; j < 8; ++j) { x += re[j]; y += im[j]; }
    for (; t < n; ++t) { x += ar[t] * br[t] + ai[t] * bi[t]; y += ai[t] * br[t] - ar[t] * bi[t]; }
    return {x, y};
}

/// Resolve R·g = r (hermitiana positiva, ordem n) no lugar. Colunas de 24.
bool solve(std::complex<f64>* R, std::complex<f64>* r, u32 n) {
    for (u32 j = 0; j < n; ++j) {
        f64 d = R[j * n + j].real();
        for (u32 k = 0; k < j; ++k) d -= std::norm(R[j * n + k]);
        if (!(d > 1e-300)) return false;
        d = std::sqrt(d);
        R[j * n + j] = d;
        for (u32 i = j + 1; i < n; ++i) {
            std::complex<f64> s = R[i * n + j];
            for (u32 k = 0; k < j; ++k) s -= R[i * n + k] * std::conj(R[j * n + k]);
            R[i * n + j] = s / d;
        }
    }
    for (u32 i = 0; i < n; ++i) { for (u32 k = 0; k < i; ++k) r[i] -= R[i * n + k] * r[k]; r[i] /= R[i * n + i].real(); }
    for (u32 i = n; i-- > 0;) { for (u32 k = i + 1; k < n; ++k) r[i] -= std::conj(R[k * n + i]) * r[k]; r[i] /= R[i * n + i].real(); }
    return true;
}

} // namespace

void dereverb(Channels& x, u32 iterations, f32 mix) {
    const u32 T = x[0].frames;
    if (T < 120) return;
    const usize C = x.size();
    std::vector<f32> weight(T), power(T);
    std::vector<std::vector<f32>> re(C, std::vector<f32>(T)), im(C, std::vector<f32>(T));
    std::vector<std::vector<cf>> y(C, std::vector<cf>(T));
    std::vector<std::complex<f64>> R, r;
    std::vector<f32> sr(T), si(T);
    for (const TapPlan& plan : kTaps) {
        const u32 K = plan.taps;
        R.resize(static_cast<usize>(K) * K); r.resize(K);
        for (u32 k = plan.from; k < plan.to; ++k) {
            f64 mean = 0.0;
            for (usize c = 0; c < C; ++c)
                for (u32 t = 0; t < T; ++t) { const cf v = x[c].row(t)[k]; re[c][t] = v.real(); im[c][t] = v.imag(); y[c][t] = v; mean += std::norm(v); }
            mean /= static_cast<f64>(T * C);
            if (!(mean > 1e-12)) continue;
            for (u32 pass = 0; pass < iterations; ++pass) {
                for (u32 t = 0; t < T; ++t) { f32 p = 0.0f; for (usize c = 0; c < C; ++c) p += std::norm(y[c][t]); power[t] = p / static_cast<f32>(C); }
                for (u32 t = 0; t < T; ++t) {
                    const f32 a = power[t ? t - 1 : 0], b = power[t + 1 < T ? t + 1 : t];
                    weight[t] = 1.0f / (0.25f * a + 0.5f * power[t] + 0.25f * b + static_cast<f32>(mean) * 1e-3f);
                }
                const u32 first = kDelay + K;
                for (usize c = 0; c < C; ++c) {
                    const f32* xr = re[c].data(); const f32* xi = im[c].data();
                    f64 trace = 0.0;
                    for (u32 i = 0; i < K; ++i) {
                        // linha i: w(t)·x(t−D−i)
                        const f32* ar = xr + first - kDelay - i; const f32* ai = xi + first - kDelay - i;
                        const u32 n = T - first;
                        for (u32 t = 0; t < n; ++t) { sr[t] = weight[first + t] * ar[t]; si[t] = weight[first + t] * ai[t]; }
                        for (u32 j = 0; j <= i; ++j) {
                            const f32* br = xr + first - kDelay - j; const f32* bi = xi + first - kDelay - j;
                            R[i * K + j] = correlate(sr.data(), si.data(), br, bi, n);
                        }
                        trace += R[i * K + i].real();
                        r[i] = correlate(sr.data(), si.data(), xr + first, xi + first, n);
                    }
                    for (u32 i = 0; i < K; ++i) R[i * K + i] += 1e-3 * trace / K;
                    if (!solve(R.data(), r.data(), K)) continue;
                    for (u32 t = 0; t < T; ++t) {
                        f32 pr = xr[t], pi = xi[t];
                        for (u32 i = 0; i < K && t >= kDelay + i; ++i) {
                            const f32 gr = static_cast<f32>(r[i].real()), gi = static_cast<f32>(r[i].imag());
                            const f32 br = xr[t - kDelay - i], bi = xi[t - kDelay - i];
                            pr -= gr * br + gi * bi;      // conj(g)·x
                            pi -= gr * bi - gi * br;
                        }
                        y[c][t] = {pr, pi};
                    }
                }
            }
            for (usize c = 0; c < C; ++c)
                for (u32 t = 0; t < T; ++t) {
                    // A predição nunca aumenta o ponto.
                    const f32 was = re[c][t] * re[c][t] + im[c][t] * im[c][t], now = std::norm(y[c][t]);
                    const cf dry = now > was ? y[c][t] * std::sqrt(was / now) : y[c][t], wet{re[c][t], im[c][t]};
                    x[c].row(t)[k] = wet + (dry - wet) * mix;
                }
        }
    }
}

void tail_gain(const Grid<f32>& wet, const Grid<f32>& power, const Grid<f32>& noise, f32 seconds, f32 strength, Grid<f32>& gain) {
    const u32 T = power.frames, K = power.bins;
    gain.reset(T, K);
    std::fill(gain.v.begin(), gain.v.end(), 1.0f);
    if (strength <= 0.0f) return;
    // O que tocou há 43 ms chega agora baixado pela queda da sala (Lebart).
    const f32 decay = std::pow(10.0f, -6.0f / (seconds * kFrameRate)), weight = strength * std::pow(decay, static_cast<f32>(kDelay)), low = 0.1f;
    std::vector<f32> tail(K, 0.0f);
    for (u32 t = kDelay; t < T; ++t) {
        const f32* p = power.row(t); const f32* b = wet.row(t - kDelay); const f32* n = noise.row(t);
        f32* g = gain.row(t);
        for (u32 k = 0; k < K; ++k) {
            tail[k] = std::max(tail[k] * decay, weight * std::max(0.0f, b[k] - n[k]));
            g[k] = std::max(low, 1.0f - std::sqrt(tail[k] / (p[k] + 1e-14f)) * 0.9f);
        }
        for (u32 k = 1; k + 1 < K; ++k) g[k] = 0.25f * g[k - 1] + 0.5f * g[k] + 0.25f * g[k + 1];
    }
}

void speech_activity(const Grid<f32>& power, const Grid<f32>& noise, f32 wet, std::vector<f32>& activity) {
    const u32 T = power.frames;
    activity.assign(T, 0.0f);
    std::vector<f32> level(T);
    f32 top = 0.0f;
    for (u32 t = 0; t < T; ++t) {
        const f32* p = power.row(t); const f32* n = noise.row(t);
        f32 a = 0.0f, b = 1e-14f;
        for (u32 k = 6; k < 172; ++k) { a += p[k]; b += n[k]; }   // 140 Hz a 4 kHz
        level[t] = a;
        top = std::max(top, a);
        activity[t] = std::clamp((10.0f * std::log10(a / b + 1e-9f) - 3.0f) / 6.0f, 0.0f, 1.0f);
    }
    for (u32 t = 0; t < T; ++t) activity[t] *= std::clamp((10.0f * std::log10(level[t] / (top + 1e-14f) + 1e-9f) + 46.0f - 14.0f * wet) / 8.0f, 0.0f, 1.0f);
    // Folga: 60 ms antes e 180 ms depois; estalo de um quadro não abre.
    std::vector<f32> held(T);
    f32 v = 0.0f;
    for (u32 t = 0; t < T; ++t) {
        const f32 m = std::min(activity[t], std::max(activity[t ? t - 1 : 0], activity[t + 1 < T ? t + 1 : t]));
        v = std::max(m, v - 1.0f / (0.18f * kFrameRate)); held[t] = v;
    }
    v = 0.0f;
    for (u32 t = T; t-- > 0;) { v = std::max(held[t], v - 1.0f / (0.06f * kFrameRate)); activity[t] = v; }
}

} // namespace aurea::audio::clean
