// Ruído: piso e ganho (ver CleanDsp.hpp).
#include "CleanDsp.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace aurea::audio::clean {
namespace {

constexpr u32 kStep = 8;              ///< o piso anda devagar: calculado a cada 8 quadros
constexpr i32 kMinReach = 75;         ///< brecha procurada a ±0,8 s
constexpr i32 kMeanReach = 110;       ///< média dos quadros só de ruído a ±1,2 s
constexpr f32 kMinBias = 2.1f;        ///< mínimo do espectro suavizado → média (medido com ruído branco)
constexpr f32 kTiny = 1e-14f;

/// E1(v) (integral exponencial) → exp(E1/2), a parte cara do log-MMSE, em tabela.
struct LsaTable {
    static constexpr u32 kCount = 1024;
    static constexpr f32 kLo = -12.0f, kHi = 4.0f;   // ln(v)
    std::array<f32, kCount + 1> v{};
    LsaTable() {
        for (u32 i = 0; i <= kCount; ++i) {
            const f64 x = std::exp(static_cast<f64>(kLo) + (kHi - kLo) * i / kCount);
            f64 e1 = 0.0;
            if (x < 1.5) {
                f64 term = 1.0, sum = 0.0;
                for (int n = 1; n < 40; ++n) { term *= -x / n; sum -= term / n; }
                e1 = -0.57721566490153286 - std::log(x) + sum;
            } else {
                f64 c = 0.0;
                for (int n = 60; n > 0; --n) c = n / (1.0 + n / (x + c));
                e1 = std::exp(-x) / (x + c);
            }
            v[i] = static_cast<f32>(std::exp(0.5 * e1));
        }
    }
    [[nodiscard]] f32 at(f32 x) const noexcept {
        const f32 p = (std::log(std::max(x, 1e-6f)) - kLo) * (kCount / (kHi - kLo));
        if (p >= static_cast<f32>(kCount)) return 1.0f;
        if (p <= 0.0f) return v[0];
        const u32 i = static_cast<u32>(p);
        return v[i] + (v[i + 1] - v[i]) * (p - static_cast<f32>(i));
    }
};
const LsaTable& lsa() { static const LsaTable t; return t; }

/// Média móvel na frequência (bordas encurtadas).
void smooth_bins(const f32* in, f32* out, u32 bins, u32 reach) {
    f64 sum = 0.0;
    u32 lo = 0, hi = 0;
    for (u32 k = 0; k < bins; ++k) {
        const u32 a = k > reach ? k - reach : 0, b = std::min(bins, k + reach + 1);
        while (hi < b) sum += in[hi++];
        while (lo < a) sum -= in[lo++];
        out[k] = static_cast<f32>(std::max(0.0, sum / (b - a)));
    }
}

} // namespace

void power_of(const Channels& x, Grid<f32>& out) {
    out.reset(x[0].frames, kBins);
    const f32 scale = 1.0f / static_cast<f32>(x.size());
    for (const Grid<cf>& c : x)
        for (usize i = 0; i < c.v.size(); ++i) out.v[i] += scale * (c.v[i].real() * c.v[i].real() + c.v[i].imag() * c.v[i].imag());
}

/// Piso bruto na régua lenta (um por grupo de 8 quadros): o menor valor do
/// espectro suavizado a ±0,8 s, levado para a média que um ruído teria.
void noise_minimum(const Grid<f32>& power, Grid<f32>& slow) {
    const u32 T = power.frames, K = power.bins;
    // Espectro suavizado no tempo (ida e volta) e nos 3 bins vizinhos.
    Grid<f32> s;
    s.reset(T, K);
    for (u32 t = 0; t < T; ++t) {
        const f32* p = power.row(t);
        f32* o = s.row(t);
        for (u32 k = 0; k < K; ++k)
            o[k] = 0.25f * p[k ? k - 1 : 0] + 0.5f * p[k] + 0.25f * p[k + 1 < K ? k + 1 : k];
        if (t) { const f32* b = s.row(t - 1); for (u32 k = 0; k < K; ++k) o[k] = 0.75f * b[k] + 0.25f * o[k]; }
    }
    for (u32 t = T ? T - 1 : 0; t-- > 0;) {
        f32* o = s.row(t); const f32* n = s.row(t + 1);
        for (u32 k = 0; k < K; ++k) o[k] = 0.75f * n[k] + 0.25f * o[k];
    }
    // Primeiro o mínimo de cada grupo, depois o dos grupos em volta.
    const u32 G = (T + kStep - 1) / kStep;
    Grid<f32> low;
    low.reset(G, K); slow.reset(G, K);
    for (u32 g = 0; g < G; ++g) {
        f32* o = low.row(g);
        std::fill_n(o, K, 1e30f);
        for (u32 t = g * kStep; t < std::min(T, (g + 1) * kStep); ++t) { const f32* p = s.row(t); for (u32 k = 0; k < K; ++k) o[k] = std::min(o[k], p[k]); }
    }
    const i32 reach = kMinReach / static_cast<i32>(kStep);
    for (u32 g = 0; g < G; ++g) {
        f32* o = slow.row(g);
        std::fill_n(o, K, 1e30f);
        for (i32 j = std::max<i32>(0, static_cast<i32>(g) - reach); j <= std::min<i32>(static_cast<i32>(G) - 1, static_cast<i32>(g) + reach); ++j) {
            const f32* p = low.row(static_cast<u32>(j));
            for (u32 k = 0; k < K; ++k) o[k] = std::min(o[k], p[k]);
        }
        for (u32 k = 0; k < K; ++k) o[k] = kMinBias * o[k] + kTiny;
    }
}

void limit_tones(f32* floor, u32 bins) {
    // Nota sustentada não é ruído: nenhum bin passa de 2× o piso dos vizinhos.
    // Vale o lado mais alto: na beira do espectro (corte do AAC) um lado é vazio.
    std::vector<f32> envelope(bins), around;
    const auto side = [&](u32 a, u32 b) {
        if (b <= a + 3) return 0.0f;
        around.assign(floor + a, floor + b);
        const usize q = around.size() * 35 / 100;
        std::nth_element(around.begin(), around.begin() + static_cast<std::ptrdiff_t>(q), around.end());
        return around[q];
    };
    for (u32 k = 0; k < bins; k += 4) {
        const u32 w = 10 + k / 8;
        envelope[k] = std::max(side(k > w ? k - w : 1, k + 1), side(k, std::min(bins, k + w + 1)));
    }
    for (u32 k = 0; k < bins; ++k) {
        const u32 a = k & ~3u, b = std::min(a + 4, (bins - 1) & ~3u);
        floor[k] = std::min(floor[k], 2.0f * (envelope[a] + (envelope[b] - envelope[a]) * static_cast<f32>(k - a) * 0.25f) + kTiny);
    }
}

void noise_profile(const std::vector<std::vector<f32>>& minima, bool careful, std::vector<f32>& out) {
    const usize n = minima.size();
    out.assign(kBins, 1e-12f);
    if (!n) return;
    std::vector<f32> column(n), spread(kBins), soft(kBins);
    const auto pick = [&](usize q) { std::nth_element(column.begin(), column.begin() + static_cast<std::ptrdiff_t>(q), column.end()); return column[q]; };
    for (u32 k = 0; k < kBins; ++k) {
        for (usize i = 0; i < n; ++i) column[i] = minima[i][k];
        const f32 mid = pick(n / 2), low = pick(n / 20);
        out[k] = careful ? low : pick(n / 4);
        spread[k] = 10.0f * std::log10(mid / low);
    }
    limit_tones(out.data(), kBins);
    if (!careful) return;
    // Ruído fica parado: o piso dele quase não muda ao longo do arquivo (1 a 2 dB).
    // Música densa também não abre brecha, mas o piso dela anda: aí não é ruído.
    smooth_bins(spread.data(), soft.data(), kBins, 12);
    for (u32 k = 0; k < kBins; ++k) out[k] *= std::pow(10.0f, -0.1f * std::clamp(6.0f * (soft[k] - 2.3f), 0.0f, 30.0f));
}

void noise_floor(const Grid<f32>& power, const std::vector<f32>& profile, bool careful, Grid<f32>& out) {
    const u32 T = power.frames, K = power.bins;
    out.reset(T, K);
    if (!T) return;
    Grid<f32> slow;
    noise_minimum(power, slow);
    const u32 G = slow.frames;
    std::vector<f32> row(K);
    const f32 least = careful ? 0.8f : 0.5f, most = careful ? 1.5f : 6.0f;
    for (u32 g = 0; g < G; ++g) {
        f32* o = slow.row(g);
        limit_tones(o, K);
        for (u32 k = 0; k < K; ++k) o[k] = std::clamp(o[k], least * profile[k], most * profile[k] + kTiny);
    }
    // 4) Média dos pontos que parecem só ruído (abaixo de 3× o piso): o mínimo
    // varia muito, a média não. 0,843 = média de uma exponencial cortada em 3.
    constexpr f32 kCut = 3.0f, kCutMean = 0.843f;
    for (u32 pass = 0; pass < 2; ++pass) {
        Grid<f32> sum, count;
        sum.reset(G, K); count.reset(G, K);
        for (u32 g = 0; g < G; ++g) {
            f32* a = sum.row(g); f32* c = count.row(g); const f32* n = slow.row(g);
            for (u32 t = g * kStep; t < std::min(T, (g + 1) * kStep); ++t) {
                const f32* p = power.row(t);
                for (u32 k = 0; k < K; ++k) { const f32 use = p[k] < kCut * n[k] ? 1.0f : 0.0f; a[k] += use * p[k]; c[k] += use; }
            }
        }
        const i32 mean = kMeanReach / static_cast<i32>(kStep);
        std::vector<f64> as(K, 0.0), cs(K, 0.0);
        i32 lo = 0, hi = 0;
        Grid<f32> next;
        next.reset(G, K);
        for (i32 g = 0; g < static_cast<i32>(G); ++g) {
            const i32 a = std::max(0, g - mean), b = std::min(static_cast<i32>(G), g + mean + 1);
            for (; hi < b; ++hi) for (u32 k = 0; k < K; ++k) { as[k] += sum.row(static_cast<u32>(hi))[k]; cs[k] += count.row(static_cast<u32>(hi))[k]; }
            for (; lo < a; ++lo) for (u32 k = 0; k < K; ++k) { as[k] -= sum.row(static_cast<u32>(lo))[k]; cs[k] -= count.row(static_cast<u32>(lo))[k]; }
            const f32* old = slow.row(static_cast<u32>(g));
            f32* o = next.row(static_cast<u32>(g));
            const f64 need = 0.08 * (b - a) * kStep;
            for (u32 k = 0; k < K; ++k) {
                row[k] = cs[k] > need ? static_cast<f32>(as[k] / (cs[k] * kCutMean)) : old[k];
                row[k] = std::clamp(row[k], 0.5f * old[k], (careful ? 1.3f : 2.0f) * old[k]);
            }
            smooth_bins(row.data(), o, K, 2);
        }
        slow.v.swap(next.v);
    }
    // 5) De volta à régua dos quadros.
    for (u32 t = 0; t < T; ++t) {
        const f32 p = std::clamp((static_cast<f32>(t) - 0.5f * (kStep - 1)) / kStep, 0.0f, static_cast<f32>(G - 1));
        const u32 a = static_cast<u32>(p), b = std::min(a + 1, G - 1);
        const f32 w = p - static_cast<f32>(a);
        const f32* x = slow.row(a); const f32* y = slow.row(b);
        f32* o = out.row(t);
        for (u32 k = 0; k < K; ++k) o[k] = x[k] + (y[k] - x[k]) * w;
    }
}

void denoise_gain(const Grid<f32>& power, const Grid<f32>& noise, const DenoiseTuning& tuning, Grid<f32>& gain) {
    const u32 T = power.frames, K = power.bins;
    gain.reset(T, K);
    if (!T) return;
    const f32 gmin = std::pow(10.0f, tuning.floorDb / 20.0f);
    constexpr f32 kAlpha = 0.93f, kXiMin = 0.003f;
    const LsaTable& table = lsa();
    // SNR a priori "dirigido pela decisão", nos dois sentidos do tempo: a ida
    // atrasa o ataque, a volta atrasa o fim; a média dos dois não atrasa nenhum.
    Grid<f32> xi;
    xi.reset(T, K);
    std::vector<f32> last(K);
    for (u32 way = 0; way < 2; ++way) {
        std::fill(last.begin(), last.end(), 0.0f);
        for (u32 i = 0; i < T; ++i) {
            const u32 t = way ? T - 1 - i : i;
            const f32* p = power.row(t); const f32* n = noise.row(t);
            f32* x = xi.row(t);
            for (u32 k = 0; k < K; ++k) {
                const f32 g = std::min(p[k] / (tuning.over * n[k] + kTiny), 1e5f);
                const f32 v = std::max(kXiMin, (i ? kAlpha * last[k] : 0.0f) + (i ? 1.0f - kAlpha : 1.0f) * std::max(g - 1.0f, 0.0f));
                const f32 w = v / (1.0f + v);
                last[k] = w * w * g;
                x[k] += 0.5f * v;
            }
        }
    }
    // Presença de sinal (OM-LSA): SNR suavizado perto, largo e, na fala, do quadro.
    std::vector<f32> smooth(K, kXiMin), near(K), wide(K), g(K);
    const auto presence = [](f32 v) { return std::clamp((std::log10(std::max(v, 1e-5f)) + 1.0f) * 2.0f, 0.0f, 1.0f); };   // −10..−5 dB
    f32 frameHold = 0.0f;
    for (u32 t = 0; t < T; ++t) {
        const f32* p = power.row(t); const f32* n = noise.row(t); const f32* x = xi.row(t);
        f32* o = gain.row(t);
        const f32* ahead = xi.row(std::min(T - 1, t + 2));
        for (u32 k = 0; k < K; ++k) smooth[k] = 0.6f * smooth[k] + 0.2f * x[k] + 0.2f * ahead[k];
        smooth_bins(smooth.data(), near.data(), K, 1);
        smooth_bins(smooth.data(), wide.data(), K, 12);
        f32 frame = 1.0f;
        if (tuning.speech) {
            f32 sum = 0.0f;
            for (u32 k = 5; k < 340; ++k) sum += std::min(smooth[k], 30.0f);   // 120 Hz a 8 kHz
            frameHold = std::max(presence(0.35f * sum / 335.0f), frameHold * 0.9f);
            frame = frameHold;
        }
        for (u32 k = 0; k < K; ++k) {
            const f32 gamma = std::min(p[k] / (tuning.over * n[k] + kTiny), 1e5f);
            const f32 v = x[k] / (1.0f + x[k]) * gamma;
            const f32 h1 = std::min(1.0f, x[k] / (1.0f + x[k]) * table.at(v));
            const f32 q = std::clamp(1.0f - presence(near[k]) * presence(wide[k] * 1.5f) * frame, 0.02f, 0.98f);
            const f32 pr = 1.0f / (1.0f + q / (1.0f - q) * (1.0f + x[k]) * std::exp(-std::min(v, 50.0f)));
            g[k] = std::exp(pr * std::log(std::max(h1, gmin)) + (1.0f - pr) * std::log(gmin));
        }
        // Ponto isolado aberto no meio do ruído é "música" do redutor: média com
        // os vizinhos quando o ganho é baixo.
        for (u32 k = 0; k < K; ++k) {
            const f32 a = g[k ? k - 1 : 0], b = g[k + 1 < K ? k + 1 : k];
            const f32 m = 0.25f * a + 0.5f * g[k] + 0.25f * b;
            o[k] = g[k] + (m - g[k]) * (1.0f - g[k]);
        }
    }
}

} // namespace aurea::audio::clean
