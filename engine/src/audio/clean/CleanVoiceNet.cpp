// =============================================================================
//  Aurea / audio / clean / CleanVoiceNet.cpp
//
//  DeepFilterNet3 (Schröter e outros, MIT/Apache-2.0) quadro a quadro: espectro
//  de 960 a cada 480 amostras, ganho em 32 faixas e, até 4,8 kHz, um filtro de 5
//  quadros por frequência. A rede olha 2 quadros (20 ms) à frente.
//
//  As contas são somas de colunas escaladas, sem redução: o compilador usa NEON
//  ou SSE e o resultado é o mesmo em qualquer número de threads.
// =============================================================================
#include "CleanNet.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace aurea::audio::clean {
namespace {

constexpr u32 kSize = 960, kStep = 480, kLines = kSize / 2 + 1;
constexpr u32 kErb = 32, kDeep = 96, kCh = 64, kHidden = 256, kEmb = 512, kOrder = 5, kAhead = 2, kTaps = 10;
constexpr f32 kKeep = 0.99f;     // média móvel de 1 s

#if defined(_MSC_VER)
#define AUREA_ALONE __restrict
#else
#define AUREA_ALONE __restrict__
#endif

/// y += a·x
inline void add(f32* AUREA_ALONE y, const f32* AUREA_ALONE x, f32 a, u32 n) noexcept { for (u32 i = 0; i < n; ++i) y[i] += a * x[i]; }
inline void relu(f32* y, u32 n) noexcept { for (u32 i = 0; i < n; ++i) y[i] = y[i] > 0.0f ? y[i] : 0.0f; }
inline void sigmoid(f32* y, u32 n) noexcept { for (u32 i = 0; i < n; ++i) y[i] = 1.0f / (1.0f + std::exp(-y[i])); }

/// y += a·p + b·q + c·r + d·s
inline void add4(f32* AUREA_ALONE y, const f32* AUREA_ALONE p, const f32* AUREA_ALONE q, const f32* AUREA_ALONE r, const f32* AUREA_ALONE s,
                 f32 a, f32 b, f32 c, f32 d, u32 n) noexcept {
    for (u32 i = 0; i < n; ++i) y[i] += a * p[i] + b * q[i] + c * r[i] + d * s[i];
}

/// Ponto a ponto: canais × faixas.
void mix(const f32* in, const std::vector<f32>& w, const std::vector<f32>& bias, f32* out, u32 inputs, u32 outputs, u32 n) noexcept {
    for (u32 o = 0; o < outputs; ++o) {
        f32* y = out + o * n;
        std::fill_n(y, n, bias[o]);
        const f32* k = w.data() + o * inputs;
        u32 i = 0;
        for (; i + 4 <= inputs; i += 4) {
            const f32* p = in + i * n;
            add4(y, p, p + n, p + 2 * n, p + 3 * n, k[i], k[i + 1], k[i + 2], k[i + 3], n);
        }
        for (; i < inputs; ++i) add(y, in + i * n, k[i], n);
    }
}

/// Uma linha de 3 vizinhos com borda de zeros: y[f] += Σ w[j]·x[(f·passo) + j − 1].
void slide(const f32* x, u32 n, const f32* w, u32 step, f32* y, u32 m) noexcept {
    for (u32 f = 0; f < m; ++f) {
        const u32 c = f * step;
        f32 v = w[1] * x[c];
        if (c > 0) v += w[0] * x[c - 1];
        if (c + 1 < n) v += w[2] * x[c + 1];
        y[f] += v;
    }
}
/// A volta dela, dobrando as faixas.
void unfold(const f32* x, u32 n, const f32* w, f32* y) noexcept {
    for (u32 f = 0; f < n; ++f) {
        const u32 c = 2 * f;
        if (c > 0) y[c - 1] += w[0] * x[f];
        y[c] += w[1] * x[f];
        y[c + 1] += w[2] * x[f];
    }
}

/// Camada linear em grupos: w = grupos × entradas × saídas.
void grouped(const f32* x, const std::vector<f32>& w, u32 groups, u32 in, u32 out, f32* y) noexcept {
    std::fill_n(y, groups * out, 0.0f);
    for (u32 g = 0; g < groups; ++g)
        for (u32 i = 0; i < in; ++i)
            if (const f32 v = x[g * in + i]; v != 0.0f) add(y + g * out, w.data() + (g * in + i) * out, v, out);
}

struct Gru { std::vector<f32> w, r, wb, rb; };
void step(const Gru& g, const f32* x, f32* h) noexcept {
    std::array<f32, 3 * kHidden> a, b;
    std::copy_n(g.wb.data(), a.size(), a.data());
    std::copy_n(g.rb.data(), b.size(), b.data());
    const auto multiply = [](const f32* v, const std::vector<f32>& m, f32* y) {
        // Metade da entrada costuma ser zero (ReLU): só as colunas que contam, de 4 em 4.
        constexpr u32 kTall = 3 * kHidden;
        u32 live[kHidden], n = 0;
        for (u32 j = 0; j < kHidden; ++j) { live[n] = j; n += v[j] != 0.0f ? 1u : 0u; }
        const auto column = [&](u32 i) { return m.data() + static_cast<usize>(live[i]) * kTall; };
        u32 i = 0;
        for (; i + 4 <= n; i += 4)
            add4(y, column(i), column(i + 1), column(i + 2), column(i + 3), v[live[i]], v[live[i + 1]], v[live[i + 2]], v[live[i + 3]], kTall);
        for (; i < n; ++i) add(y, column(i), v[live[i]], kTall);
    };
    multiply(x, g.w, a.data());
    multiply(h, g.r, b.data());
    for (u32 i = 0; i < 2 * kHidden; ++i) a[i] += b[i];
    sigmoid(a.data(), 2 * kHidden);                    // z, r
    for (u32 i = 0; i < kHidden; ++i) {
        const f32 z = a[i], fresh = std::tanh(a[2 * kHidden + i] + a[kHidden + i] * b[2 * kHidden + i]);
        h[i] = (1.0f - z) * fresh + z * h[i];
    }
}

struct Point { std::vector<f32> slide, mix, bias; };   ///< por canal, depois entre canais
struct Bands { std::array<u32, kErb + 1> from{}; };

Bands make_bands() {
    const auto erb = [](f64 hz) { return 9.265 * std::log1p(hz / (24.7 * 9.265)); };
    const auto hertz = [](f64 e) { return 24.7 * 9.265 * (std::exp(e / 9.265) - 1.0); };
    Bands b;
    const f64 each = erb(24000.0) / kErb;
    i32 last = 0, over = 0, at = 0;
    for (u32 i = 1; i <= kErb; ++i) {
        const i32 line = static_cast<i32>(std::lround(hertz(each * i) / 50.0));
        i32 n = line - last - over;
        over = n < 2 ? 2 - n : 0;
        n = std::max(n, 2);
        at += n;
        b.from[i] = static_cast<u32>(at);
        last = line;
    }
    b.from[kErb] = kLines;
    return b;
}

} // namespace

struct VoiceNet::Weights {
    std::vector<f32> erbIn, erbInBias, deepIn;
    Point erb[3], deepFirst, deep;
    std::vector<f32> deepEmb, encIn, encOut, speech, speechBias;
    Gru enc, erbGru[2], deepGru[2];
    std::vector<f32> erbLinIn, erbLinOut;
    std::vector<f32> pathScale[4], pathBias[4];
    Point up[3];
    std::vector<f32> maskOut, maskBias;
    std::vector<f32> deepLinIn, deepSkip, tapsSlide, tapsMix, tapsBias, unused, unusedBias, deepOut;
    Bands bands = make_bands();
    std::vector<f32> window;
};

std::shared_ptr<const VoiceNet> VoiceNet::load() {
    NetReader in(net_bytes("ruido-voz"));
    if (!in.ok()) return nullptr;
    const auto w = std::make_shared<Weights>();
    const auto point = [&](Point& p) { in.take({kCh, 1, 1, 3}, p.slide); in.take({kCh, kCh}, p.mix); in.take({kCh}, p.bias); };
    const auto gru = [&](Gru& g) { in.take({kHidden, 3 * kHidden}, g.w); in.take({kHidden, 3 * kHidden}, g.r); in.take({3 * kHidden}, g.wb); in.take({3 * kHidden}, g.rb); };
    in.take({kCh, 1, 3, 3}, w->erbIn); in.take({kCh}, w->erbInBias);
    for (Point& p : w->erb) point(p);
    in.take({kCh, 1, 3, 3}, w->deepIn); in.take({kCh, kCh}, w->deepFirst.mix); in.take({kCh}, w->deepFirst.bias);
    point(w->deep);
    in.take({32, 96, 16}, w->deepEmb); in.take({16, 32, 16}, w->encIn);
    gru(w->enc);
    in.take({16, 16, 32}, w->encOut); in.take({kEmb}, w->speech); in.take({1}, w->speechBias);
    in.take({16, 32, 16}, w->erbLinIn);
    for (Gru& g : w->erbGru) gru(g);
    in.take({16, 16, 32}, w->erbLinOut);
    for (u32 i = 0; i < 4; ++i) {
        in.take({kCh}, w->pathScale[i]); in.take({kCh}, w->pathBias[i]);
        if (i < 3) point(w->up[i]);
    }
    in.take({1, kCh, 1, 3}, w->maskOut); in.take({1}, w->maskBias);
    in.take({8, 64, 32}, w->deepLinIn);
    for (Gru& g : w->deepGru) gru(g);
    in.take({16, 32, 16}, w->deepSkip);
    in.take({kTaps, 32, 5}, w->tapsSlide); in.take({kTaps, kTaps}, w->tapsMix); in.take({kTaps}, w->tapsBias);
    in.take({kHidden}, w->unused); in.take({1}, w->unusedBias);
    in.take({16, 16, 60}, w->deepOut);
    if (!in.done()) return nullptr;
    w->unused = {};
    w->window.resize(kSize);
    for (u32 i = 0; i < kSize; ++i) {
        const f64 s = std::sin(3.14159265358979323846 * (i + 0.5) / kSize);
        w->window[i] = static_cast<f32>(std::sin(1.57079632679489661923 * s * s));
    }
    auto net = std::make_shared<VoiceNet>();
    net->w_ = w;
    return net;
}

namespace {

/// O que a rede lembra entre quadros.
struct Memory {
    f32 erbIn[3][kErb]{}, deepIn[3][2][kDeep]{};       // quadros −2, −1, 0
    f32 first[5][kCh * kDeep]{};                       // saída da primeira camada funda, −4..0
    f32 enc[kHidden]{}, erb[2][kHidden]{}, deep[2][kHidden]{};
    f32 erbMean[kErb], deepMean[kDeep];
    u32 turn = 0;
    Memory() noexcept {
        for (u32 i = 0; i < kErb; ++i) erbMean[i] = -60.0f - 30.0f * static_cast<f32>(i) / (kErb - 1);
        for (u32 i = 0; i < kDeep; ++i) deepMean[i] = 0.001f - 0.0009f * static_cast<f32>(i) / (kDeep - 1);
    }
};
struct Work {
    f32 a[kCh * kDeep], b[kCh * kDeep];
    f32 e0[kCh * 32], e1[kCh * 16], e2[kCh * 8], e3[kCh * 8], c1[kCh * 48];
    f32 flat[kCh * 48], emb[kEmb], cemb[kEmb], small[kHidden], wide[kEmb];
    f32 taps[kTaps * kDeep], tapsOut[kTaps * kDeep];
    f32 gain[kErb], coef[kDeep * kTaps];
};

void point(const Point& p, const f32* in, u32 n, u32 by, f32* rough, f32* out) noexcept {
    const u32 m = n / by;
    std::fill_n(rough, kCh * m, 0.0f);
    for (u32 c = 0; c < kCh; ++c) slide(in + c * n, n, p.slide.data() + 3 * c, by, rough + c * m, m);
    mix(rough, p.mix, p.bias, out, kCh, kCh, m);
    relu(out, kCh * m);
}

/// Um quadro: `m` já tem a entrada mais nova. Sai o ganho das faixas e o filtro.
void infer(const VoiceNet::Weights& w, Memory& m, Work& k, f32& speech) noexcept {
    std::fill_n(k.e0, kCh * kErb, 0.0f);
    for (u32 c = 0; c < kCh; ++c) {
        for (u32 f = 0; f < kErb; ++f) k.e0[c * kErb + f] = w.erbInBias[c];
        for (u32 t = 0; t < 3; ++t) slide(m.erbIn[t], kErb, w.erbIn.data() + (c * 3 + t) * 3, 1, k.e0 + c * kErb, kErb);
    }
    relu(k.e0, kCh * kErb);
    point(w.erb[0], k.e0, 32, 2, k.a, k.e1);
    point(w.erb[1], k.e1, 16, 2, k.a, k.e2);
    point(w.erb[2], k.e2, 8, 1, k.a, k.e3);

    std::fill_n(k.a, kCh * kDeep, 0.0f);
    for (u32 c = 0; c < kCh; ++c)
        for (u32 t = 0; t < 3; ++t) slide(m.deepIn[t][c * 2 / kCh], kDeep, w.deepIn.data() + (c * 3 + t) * 3, 1, k.a + c * kDeep, kDeep);
    f32* c0 = m.first[m.turn];
    mix(k.a, w.deepFirst.mix, w.deepFirst.bias, c0, kCh, kCh, kDeep);
    relu(c0, kCh * kDeep);
    point(w.deep, c0, kDeep, 2, k.a, k.c1);

    for (u32 f = 0; f < 48; ++f) for (u32 c = 0; c < kCh; ++c) k.flat[f * kCh + c] = k.c1[c * 48 + f];
    grouped(k.flat, w.deepEmb, 32, 96, 16, k.cemb);
    relu(k.cemb, kEmb);
    for (u32 f = 0; f < 8; ++f) for (u32 c = 0; c < kCh; ++c) k.cemb[f * kCh + c] += k.e3[c * 8 + f];
    grouped(k.cemb, w.encIn, 16, 32, 16, k.small);
    relu(k.small, kHidden);
    step(w.enc, k.small, m.enc);
    grouped(m.enc, w.encOut, 16, 16, 32, k.emb);
    relu(k.emb, kEmb);
    f32 s = w.speechBias[0];
    for (u32 i = 0; i < kEmb; ++i) s += w.speech[i] * k.emb[i];
    speech = 50.0f / (1.0f + std::exp(-s)) - 15.0f;

    // Ganho das 32 faixas.
    grouped(k.emb, w.erbLinIn, 16, 32, 16, k.small);
    relu(k.small, kHidden);
    step(w.erbGru[0], k.small, m.erb[0]);
    step(w.erbGru[1], m.erb[0], m.erb[1]);
    grouped(m.erb[1], w.erbLinOut, 16, 16, 32, k.wide);
    relu(k.wide, kEmb);
    for (u32 f = 0; f < 8; ++f) for (u32 c = 0; c < kCh; ++c) k.b[c * 8 + f] = k.wide[f * kCh + c];
    const f32* skip[4] = {k.e3, k.e2, k.e1, k.e0};
    u32 n = 8;
    for (u32 i = 0; i < 4; ++i) {
        for (u32 c = 0; c < kCh; ++c) {
            const f32 g = w.pathScale[i][c], b = w.pathBias[i][c];
            for (u32 f = 0; f < n; ++f) { const f32 v = skip[i][c * n + f] * g + b; k.b[c * n + f] += v > 0.0f ? v : 0.0f; }
        }
        if (i == 3) break;
        const u32 to = i ? 2 * n : n;
        std::fill_n(k.a, kCh * to, 0.0f);
        for (u32 c = 0; c < kCh; ++c) {
            if (i) unfold(k.b + c * n, n, w.up[i].slide.data() + 3 * c, k.a + c * to);
            else slide(k.b + c * n, n, w.up[i].slide.data() + 3 * c, 1, k.a + c * to, to);
        }
        n = to;
        mix(k.a, w.up[i].mix, w.up[i].bias, k.b, kCh, kCh, n);
        relu(k.b, kCh * n);
    }
    std::fill_n(k.gain, kErb, w.maskBias[0]);
    for (u32 c = 0; c < kCh; ++c) slide(k.b + c * kErb, kErb, w.maskOut.data() + 3 * c, 1, k.gain, kErb);
    sigmoid(k.gain, kErb);

    // Filtro das frequências baixas.
    grouped(k.emb, w.deepLinIn, 8, 64, 32, k.small);
    relu(k.small, kHidden);
    step(w.deepGru[0], k.small, m.deep[0]);
    step(w.deepGru[1], m.deep[0], m.deep[1]);
    grouped(k.emb, w.deepSkip, 16, 32, 16, k.small);
    for (u32 i = 0; i < kHidden; ++i) k.small[i] += m.deep[1][i];
    grouped(k.small, w.deepOut, 16, 16, 60, k.coef);
    for (f32& v : k.coef) v = std::tanh(v);
    std::fill_n(k.taps, kTaps * kDeep, 0.0f);
    for (u32 o = 0; o < kTaps; ++o)
        for (u32 i = 0; i < 32; ++i)
            for (u32 t = 0; t < 5; ++t)
                add(k.taps + o * kDeep, m.first[(m.turn + 1 + t) % 5] + (o * 2 / kTaps * 32 + i) * kDeep, w.tapsSlide[(o * 32 + i) * 5 + t], kDeep);
    mix(k.taps, w.tapsMix, w.tapsBias, k.tapsOut, kTaps, kTaps, kDeep);
    relu(k.tapsOut, kTaps * kDeep);
    for (u32 f = 0; f < kDeep; ++f) for (u32 o = 0; o < kTaps; ++o) k.coef[f * kTaps + o] += k.tapsOut[o * kDeep + f];
}

} // namespace

bool VoiceNet::run(const f32* in, usize n, f32* out, std::vector<f32>* speech, const std::atomic<bool>* cancel) const {
    const Weights& w = *w_;
    MixedFft fft(kSize);
    const auto memory = std::make_unique<Memory>();
    const auto work = std::make_unique<Work>();
    Memory& m = *memory;
    const usize frames = n / kStep + 2;                // o quadro t cobre (t−1)·480 .. (t+1)·480
    std::vector<f32> frame(kSize), tail(kStep, 0.0f);
    std::vector<cf> made(kLines);
    std::array<std::vector<cf>, 2 * kAhead + 1> past;    // espectros t−4..t, o do meio é o que sai
    for (auto& p : past) p.assign(kLines, cf{});
    if (speech) speech->assign(frames, 0.0f);
    for (usize t = 0; t < frames + kAhead; ++t) {
        if (cancel && t % 64 == 0 && cancel->load(std::memory_order_relaxed)) return false;
        std::rotate(past.begin(), past.begin() + 1, past.end());
        std::vector<cf>& x = past.back();
        for (u32 i = 0; i < kSize; ++i) {
            const i64 at = static_cast<i64>(t * kStep + i) - kStep;
            frame[i] = at >= 0 && at < static_cast<i64>(n) ? in[at] * w.window[i] : 0.0f;
        }
        fft.forward(frame.data(), x.data());
        for (cf& v : x) v *= 1.0f / kSize;
        std::memmove(m.erbIn[0], m.erbIn[1], sizeof(m.erbIn[0]) * 2);
        std::memmove(m.deepIn[0], m.deepIn[1], sizeof(m.deepIn[0]) * 2);
        for (u32 b = 0; b < kErb; ++b) {
            f32 p = 0.0f;
            for (u32 i = w.bands.from[b]; i < w.bands.from[b + 1]; ++i) p += std::norm(x[i]);
            const f32 d = 10.0f * std::log10(p / static_cast<f32>(w.bands.from[b + 1] - w.bands.from[b]) + 1e-10f);
            m.erbMean[b] = d * (1.0f - kKeep) + m.erbMean[b] * kKeep;
            m.erbIn[2][b] = (d - m.erbMean[b]) / 40.0f;
        }
        for (u32 i = 0; i < kDeep; ++i) {
            m.deepMean[i] = std::abs(x[i]) * (1.0f - kKeep) + m.deepMean[i] * kKeep;
            const f32 g = 1.0f / std::sqrt(m.deepMean[i]);
            m.deepIn[2][0][i] = x[i].real() * g;
            m.deepIn[2][1][i] = x[i].imag() * g;
        }
        f32 seen = 0.0f;
        infer(w, m, *work, seen);
        m.turn = (m.turn + 1) % 5;
        if (t < kAhead) continue;
        const usize o = t - kAhead;
        if (speech) (*speech)[o] = seen;
        const std::vector<cf>& now = past[kAhead];
        for (u32 b = 0; b < kErb; ++b) for (u32 i = w.bands.from[b]; i < w.bands.from[b + 1]; ++i) made[i] = now[i] * work->gain[b];
        for (u32 i = 0; i < kDeep; ++i) {
            f32 re = 0.0f, im = 0.0f;
            for (u32 q = 0; q < kOrder; ++q) {
                const cf v = past[q][i];
                const f32 a = work->coef[i * kTaps + 2 * q], b = work->coef[i * kTaps + 2 * q + 1];
                re += v.real() * a - v.imag() * b;
                im += v.real() * b + v.imag() * a;
            }
            made[i] = {re, im};
        }
        made[0] = made[0].real(); made[kLines - 1] = made[kLines - 1].real();
        fft.inverse(made.data(), frame.data());
        for (u32 i = 0; i < kStep; ++i) {
            const f32 v = tail[i] + frame[i] * w.window[i] * static_cast<f32>(kSize);
            const i64 at = static_cast<i64>(o * kStep + i) - kStep;
            if (at >= 0 && at < static_cast<i64>(n)) out[at] = v;
            tail[i] = frame[kStep + i] * w.window[kStep + i] * static_cast<f32>(kSize);
        }
    }
    return true;
}

} // namespace aurea::audio::clean
