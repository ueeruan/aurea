// =============================================================================
//  Aurea / audio / clean / CleanPipeline.cpp — AudioClean.hpp em trechos.
//
//  1. Amostra do arquivo (até 6 trechos espalhados): piso de ruído, zumbido,
//     eco, timbre, nível da fala e o ganho até o volume alvo. Um número só para
//     o arquivo todo: nada muda de volume de um trecho para o outro.
//  2. Trechos de 12 s com 2 s de folga de cada lado, em paralelo, emendados
//     com uma passagem curta.
// =============================================================================
#include "aurea/audio/AudioClean.hpp"
#include "CleanDsp.hpp"
#include "CleanNet.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <new>
#include <thread>

namespace aurea::audio {
namespace {

using namespace clean;

constexpr u32 kSecond = 48000;
constexpr u32 kCore = 12 * kSecond, kGuard = 2 * kSecond, kFade = kSecond / 5;
constexpr u32 kSampleSpan = kCore + 2 * kGuard;
constexpr u32 kSamples = 6;
/// Σ|X|² de um quadro (janela raiz de Hann) → média quadrática do som.
constexpr f32 kToMeanSquare = 1.0f / (1024.0f * 1024.0f);
constexpr f64 kTargetLufs = -16.0;
constexpr f32 kCeiling = 0.841f;      // −1,5 dBFS

using Planar = std::vector<std::vector<f32>>;

f32 db(f32 linear) noexcept { return 20.0f * std::log10(std::max(linear, 1e-6f)); }
f32 linear(f32 d) noexcept { return std::pow(10.0f, d / 20.0f); }

// --- Filtros de segunda ordem -------------------------------------------------
struct Biquad {
    f64 b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    void run(f32* x, usize n, bool back) const noexcept {
        f64 z1 = 0, z2 = 0;
        for (usize i = 0; i < n; ++i) {
            f32& s = x[back ? n - 1 - i : i];
            const f64 in = s, out = b0 * in + z1;
            z1 = b1 * in - a1 * out + z2; z2 = b2 * in - a2 * out;
            s = static_cast<f32>(out);
        }
    }
};
Biquad notch(f64 hz, f64 width) noexcept {
    const f64 w = 2.0 * 3.14159265358979 * hz / kSecond, a = std::sin(w) * width / (2.0 * hz), c = std::cos(w), n = 1.0 / (1.0 + a);
    return {n, -2.0 * c * n, n, -2.0 * c * n, (1.0 - a) * n};
}
Biquad high_pass(f64 hz) noexcept {
    const f64 w = 2.0 * 3.14159265358979 * hz / kSecond, a = std::sin(w) / (2.0 * 0.7071), c = std::cos(w), n = 1.0 / (1.0 + a);
    return {(1 + c) * 0.5 * n, -(1 + c) * n, (1 + c) * 0.5 * n, -2.0 * c * n, (1.0 - a) * n};
}

// --- Volume (BS.1770) -----------------------------------------------------------
struct LoudnessMeter {
    // Coeficientes da recomendação para 48 kHz.
    static constexpr Biquad kShelf{1.53512485958697, -2.69169618940638, 1.19839281085285, -1.69065929318241, 0.73248077421585};
    static constexpr Biquad kHigh{1.0, -2.0, 1.0, -1.99004745483398, 0.99007225036621};
    f64 z[2][4]{};
    std::vector<f64> steps;     ///< energia de cada 100 ms (soma dos canais)
    f64 sum = 0.0;
    u32 filled = 0;
    void add(const f32* const* ch, u32 channels, usize n) {
        for (usize i = 0; i < n; ++i) {
            for (u32 c = 0; c < channels; ++c) {
                f64 v = ch[c][i];
                f64* q = z[c];
                f64 o = kShelf.b0 * v + q[0]; q[0] = kShelf.b1 * v - kShelf.a1 * o + q[1]; q[1] = kShelf.b2 * v - kShelf.a2 * o; v = o;
                o = kHigh.b0 * v + q[2]; q[2] = kHigh.b1 * v - kHigh.a1 * o + q[3]; q[3] = kHigh.b2 * v - kHigh.a2 * o;
                sum += o * o * (channels == 1 ? 2.0 : 1.0);   // mono toca nos dois lados
            }
            if (++filled == kSecond / 10) { steps.push_back(sum / filled); sum = 0.0; filled = 0; }
        }
    }
    [[nodiscard]] f64 lufs() const {
        std::vector<f64> blocks;
        for (usize i = 3; i < steps.size(); ++i) blocks.push_back(0.25 * (steps[i] + steps[i - 1] + steps[i - 2] + steps[i - 3]));
        const auto loud = [](f64 e) { return -0.691 + 10.0 * std::log10(std::max(e, 1e-12)); };
        f64 gate = -70.0, value = -std::numeric_limits<f64>::infinity();
        for (int pass = 0; pass < 2; ++pass) {
            f64 total = 0.0; usize n = 0;
            for (const f64 e : blocks) if (loud(e) > gate) { total += e; ++n; }
            if (!n) return -std::numeric_limits<f64>::infinity();
            value = loud(total / static_cast<f64>(n));
            gate = value - 10.0;
        }
        return value;
    }
};

// --- Espectro <-> trecho -----------------------------------------------------------
void analyze(const Planar& in, Channels& x) {
    Stft stft;
    x.resize(in.size());
    for (usize c = 0; c < in.size(); ++c) stft.analyze(in[c].data(), in[c].size(), x[c]);
}
void synthesize(const Channels& x, Planar& out, usize n) {
    Stft stft;
    out.resize(x.size());
    for (usize c = 0; c < x.size(); ++c) { out[c].resize(n); stft.synthesize(x[c], out[c].data(), n); }
}
void apply_gain(Channels& x, const Grid<f32>& gain) noexcept {
    for (Grid<cf>& c : x) for (usize i = 0; i < c.v.size(); ++i) c.v[i] *= gain.v[i];
}

/// Zumbido da rede: linha estreita, parada, em múltiplo de 50 ou 60 Hz.
void find_hum(const std::vector<f32>& mono, std::vector<f32>& out) {
    constexpr u32 kLong = 65536;
    if (mono.size() < kLong + kLong / 2) return;
    RealFft fft(kLong);
    std::vector<f32> frame(kLong);
    std::vector<cf> spec(kLong / 2 + 1);
    std::vector<std::vector<f32>> power;
    for (usize at = 0; at + kLong <= mono.size(); at += kLong / 2) {
        for (u32 i = 0; i < kLong; ++i) frame[i] = mono[at + i] * static_cast<f32>(0.5 - 0.5 * std::cos(2.0 * 3.14159265358979 * i / kLong));
        fft.forward(frame.data(), spec.data());
        std::vector<f32> p(1800);
        for (u32 k = 0; k < p.size(); ++k) p[k] = std::norm(spec[k]);
        power.push_back(std::move(p));
    }
    const f64 hz = static_cast<f64>(kSecond) / kLong;
    std::vector<f32> best;
    for (const f64 base : {50.0, 60.0}) {
        std::vector<f32> found;
        for (u32 h = 1; h * base < 1000.0; ++h) {
            const i32 mid = static_cast<i32>(std::lround(h * base / hz)), reach = 1 + static_cast<i32>(h) / 3;
            u32 good = 0;
            f64 at = 0.0;
            f32 lo = 1e30f, hi = 0.0f;
            for (const std::vector<f32>& p : power) {
                i32 top = mid;
                for (i32 k = std::max(1, mid - reach); k <= mid + reach; ++k) if (p[static_cast<usize>(k)] > p[static_cast<usize>(top)]) top = k;
                std::vector<f32> side;
                for (i32 k = 6; k <= 16; ++k) { if (top - k > 0) side.push_back(p[static_cast<usize>(top - k)]); side.push_back(p[static_cast<usize>(top + k)]); }
                std::nth_element(side.begin(), side.begin() + static_cast<std::ptrdiff_t>(side.size() / 2), side.end());
                const f32 v = p[static_cast<usize>(top)];
                if (v > 20.0f * side[side.size() / 2]) ++good;
                lo = std::min(lo, v); hi = std::max(hi, v);
                at += top;
            }
            // Nota de música entra e sai; o zumbido fica (menos de 6 dB de variação).
            if (good == power.size() && hi < 4.0f * lo) found.push_back(static_cast<f32>(at / static_cast<f64>(power.size()) * hz));
        }
        if (found.size() > best.size()) best = std::move(found);
    }
    if (best.size() >= 2) out = std::move(best);
}

/// T60 pela inclinação das quedas: numa sala, nenhuma queda é mais rápida que ela.
f32 reverb_time(const Grid<f32>& power, const Grid<f32>& noise) {
    constexpr u32 kSpan = 10;
    std::vector<f32> falls;
    for (u32 band = 0; band < 6; ++band) {
        const u32 a = 12u + band * 22u, b = a + 22u;      // 280 Hz a 3,4 kHz
        std::vector<f32> level(power.frames), floor(power.frames);
        for (u32 t = 0; t < power.frames; ++t) {
            f32 p = 1e-12f, n = 1e-12f;
            for (u32 k = a; k < b; ++k) { p += power.row(t)[k]; n += noise.row(t)[k]; }
            level[t] = 10.0f * std::log10(p); floor[t] = 10.0f * std::log10(n);
        }
        for (u32 t = 1; t + kSpan < power.frames; ++t) {
            if (level[t] < level[t - 1]) continue;
            // Com ruído a queda rápida some nele antes do fim: vale o pedaço visível.
            // Exigir a queda inteira só deixaria as lentas e um som seco pareceria ter eco.
            u32 end = 0;
            while (end < kSpan && level[t + end + 1] >= floor[t + end + 1] + 6.0f) ++end;
            if (end < 5 || level[t] < level[t + end] + 5.0f) continue;
            falls.push_back((level[t + 2] - level[t + end]) / (static_cast<f32>(end - 2) / kFrameRate));
        }
    }
    if (falls.size() < 8) return 0.0f;
    const usize q = falls.size() * 85 / 100;
    std::nth_element(falls.begin(), falls.begin() + static_cast<std::ptrdiff_t>(q), falls.end());
    // A fala também cai devagar: esta régua (medida com salas sintéticas) leva o
    // que se vê ao T60 da sala.
    static constexpr f32 kSeen[] = {0.18f, 0.29f, 0.39f, 0.49f, 0.58f, 0.68f, 0.85f}, kRoom[] = {0.10f, 0.25f, 0.40f, 0.60f, 0.80f, 1.20f, 2.0f};
    const f32 seen = 60.0f / std::max(falls[q], 20.0f);
    if (seen <= kSeen[0]) return kRoom[0];
    for (usize i = 1; i < std::size(kSeen); ++i)
        if (seen <= kSeen[i]) return kRoom[i - 1] + (kRoom[i] - kRoom[i - 1]) * (seen - kSeen[i - 1]) / (kSeen[i] - kSeen[i - 1]);
    return 2.0f;
}

/// Média de fala de estúdio por 1/3 de oitava (dB relativos), com a presença de
/// um microfone perto.
f32 studio_tone(f32 hz) noexcept {
    struct P { f32 hz, db; };
    static constexpr P kCurve[] = {{80, 46}, {100, 53}, {125, 57}, {160, 58.5f}, {200, 60}, {250, 60}, {315, 59}, {400, 60.5f}, {500, 61}, {630, 59.5f},
        {800, 56.5f}, {1000, 54.5f}, {1250, 54}, {1600, 53}, {2000, 51}, {2500, 51}, {3150, 50.5f}, {4000, 49.5f}, {5000, 48.5f}, {6300, 47.5f},
        {8000, 46.5f}, {10000, 45.5f}, {12500, 43}, {16000, 40}, {20000, 34}};
    if (hz <= kCurve[0].hz) return kCurve[0].db;
    for (usize i = 1; i < std::size(kCurve); ++i)
        if (hz <= kCurve[i].hz) {
            const f32 w = std::log(hz / kCurve[i - 1].hz) / std::log(kCurve[i].hz / kCurve[i - 1].hz);
            return kCurve[i - 1].db + w * (kCurve[i].db - kCurve[i - 1].db);
        }
    return kCurve[std::size(kCurve) - 1].db;
}

/// Ganho por bin que leva `mean` (potência média da fala) à curva de estúdio.
void tone_match(const std::vector<f64>& mean, const std::vector<f32>& noise, std::vector<f32>& out) {
    constexpr u32 kBands = 50;    // 1/6 de oitava a partir de 63 Hz
    std::array<f32, kBands> have{}, want{}, fix{};
    std::array<f32, kBands> centre{};
    f32 offset = 0.0f, weight = 0.0f;
    for (u32 b = 0; b < kBands; ++b) {
        centre[b] = 63.0f * std::pow(2.0f, static_cast<f32>(b) / 6.0f);
        const f32 lo = centre[b] * 0.84f, hi = centre[b] * 1.19f;
        const u32 a = std::max(1u, static_cast<u32>(lo / kBinHz)), z = std::min(kBins - 1, static_cast<u32>(hi / kBinHz) + 1);
        f64 s = 0.0, n = 0.0;
        for (u32 k = a; k <= z; ++k) { s += mean[k]; n += noise.empty() ? 0.0 : noise[k]; }
        // Densidade × largura de 1/3 de oitava, como a curva.
        const f32 width = centre[b] * 0.2316f / (static_cast<f32>(z - a + 1) * kBinHz);
        have[b] = 10.0f * std::log10(static_cast<f32>(s) * width + 1e-12f);
        want[b] = studio_tone(centre[b]);
        // Sem voz acima do ruído nesta faixa não há o que levantar.
        fix[b] = s > 4.0 * n ? 1.0f : 0.0f;
        if (centre[b] > 200.0f && centre[b] < 4000.0f) { offset += want[b] - have[b]; weight += 1.0f; }
    }
    offset /= std::max(weight, 1.0f);
    for (u32 b = 0; b < kBands; ++b) {
        const f32 d = want[b] - have[b] - offset;
        const bool empty = d > 26.0f;          // faixa que o arquivo não tem
        const f32 up = centre[b] < 140.0f ? 3.0f : 9.0f;
        fix[b] = empty ? 0.0f : d > 0.0f ? std::min(d * 0.75f, up) * fix[b] : std::max(d * 0.75f, -9.0f);
    }
    std::array<f32, kBands> soft{};
    for (u32 b = 0; b < kBands; ++b) {
        f32 s = 0.0f, w = 0.0f;
        for (i32 j = -3; j <= 3; ++j) { const i32 i = static_cast<i32>(b) + j; if (i < 0 || i >= static_cast<i32>(kBands)) continue; const f32 q = 4.0f - std::fabs(static_cast<f32>(j)); s += q * fix[static_cast<usize>(i)]; w += q; }
        soft[b] = s / w;
    }
    out.resize(kBins);
    for (u32 k = 0; k < kBins; ++k) {
        const f32 p = std::clamp(std::log2(std::max(static_cast<f32>(k) * kBinHz, 63.0f) / 63.0f) * 6.0f, 0.0f, static_cast<f32>(kBands - 1));
        const u32 a = static_cast<u32>(p), b = std::min(a + 1, kBands - 1);
        out[k] = linear(soft[a] + (soft[b] - soft[a]) * (p - static_cast<f32>(a)));
    }
}

struct Job {
    CleanSettings set;
    Profile profile;
    f32 reverb = 0.0f;
    f32 makeup = 1.0f;
    std::shared_ptr<const VoiceNet> net;      ///< nulo = o ruído sai pela conta própria
    const std::atomic<bool>* cancel = nullptr;
};

/// Quanto do ruído fica depois da rede.
f32 kept_noise(const CleanSettings& set) noexcept { return linear(-(4.0f + 36.0f * std::max(set.denoise, set.voice))); }

/// Primeira metade: zumbido, eco e ruído. Devolve o trecho limpo, sem mexer no timbre.
void clear_segment(const Job& job, Planar& x, Planar& out, Grid<f32>* powerOut, Grid<f32>* noiseOut, std::vector<f32>* activityOut) {
    const usize n = x[0].size();
    const f32 voice = job.set.voice;
    for (std::vector<f32>& c : x) {
        for (const f32 hz : job.profile.hum) { const Biquad q = notch(hz, 2.0 + hz * 0.004); q.run(c.data(), n, false); q.run(c.data(), n, true); }
        if (voice > 0.0f) { const Biquad h = high_pass(65.0); h.run(c.data(), n, false); }
    }
    Channels s;
    Grid<f32> power, noise, gain;
    Grid<f32> wetPower;
    if (job.net) {
        // A rede tira o ruído do som; o que fica dele desce até o piso pedido.
        const f32 keep = kept_noise(job.set);
        std::vector<f32> made(n);
        for (std::vector<f32>& c : x) {
            if (!job.net->run(c.data(), n, made.data(), nullptr, job.cancel)) return;
            for (usize i = 0; i < n; ++i) c[i] = made[i] + (c[i] - made[i]) * keep;
        }
        if (voice <= 0.0f) { out = x; return; }
    }
    analyze(x, s);
    if (voice > 0.0f && job.reverb > 0.2f) {
        power_of(s, wetPower);
        dereverb(s, 2, std::min(1.0f, voice * 1.5f));
    }
    power_of(s, power);
    noise_floor(power, job.profile.noise, voice <= 0.0f, noise);
    DenoiseTuning tune;
    tune.floorDb = std::min(job.set.denoise > 0.0f ? -(6.0f + 24.0f * job.set.denoise) : 0.0f, voice > 0.0f ? -(8.0f + 22.0f * voice) : 0.0f);
    tune.over = 1.0f + 0.5f * job.set.denoise;
    tune.speech = voice > 0.0f;
    if (job.net) { gain.reset(power.frames, kBins); std::fill(gain.v.begin(), gain.v.end(), 1.0f); }
    else denoise_gain(power, noise, tune, gain);
    if (voice > 0.0f) {
        if (wetPower.frames) {
            Grid<f32> tail;
            // A rede já abaixa boa parte da cauda.
            tail_gain(wetPower, power, noise, job.reverb, voice * std::clamp((job.reverb - 0.2f) / 0.15f, 0.0f, 1.0f) * (job.net ? 0.4f : 1.0f), tail);
            for (usize i = 0; i < gain.v.size(); ++i) { gain.v[i] *= tail.v[i]; power.v[i] *= tail.v[i] * tail.v[i]; }
        }
        std::vector<f32> active;
        speech_activity(power, noise, std::clamp((job.reverb - 0.25f) / 0.5f, 0.0f, 1.0f), active);
        const f32 down = linear(-14.0f * voice);
        for (u32 t = 0; t < gain.frames; ++t) { const f32 g = down + (1.0f - down) * active[t]; f32* r = gain.row(t); for (u32 k = 0; k < kBins; ++k) r[k] *= g; }
        if (activityOut) *activityOut = std::move(active);
    }
    apply_gain(s, gain);
    if (powerOut) power_of(s, *powerOut);
    if (noiseOut) *noiseOut = std::move(noise);
    synthesize(s, out, n);
}

/// Segunda metade (só voz): timbre, sibilância, nível, compressão, volume e teto.
void polish_segment(const Job& job, Planar& x) {
    const f32 voice = job.set.voice;
    const f32 level = job.profile.speechLevel;
    if (voice <= 0.0f || level <= 0.0f) return;
    const usize n = x[0].size();
    Channels s;
    analyze(x, s);
    Grid<f32> power;
    power_of(s, power);
    std::vector<f32> tone(kBins);
    for (u32 k = 0; k < kBins; ++k) tone[k] = std::pow(job.profile.tone[k], voice);
    const u32 T = power.frames;
    std::vector<f32> ride(T, 0.0f), loud(T, 0.0f);
    const f32 limit = level * level * linear(2.0f * -7.0f), body = level * level;
    f32 hold = 0.0f;
    std::vector<f32> sib(T, 0.0f);
    for (u32 t = 0; t < T; ++t) {
        const f32* p = power.row(t);
        f32 high = 0.0f, all = 0.0f;
        for (u32 k = 3; k < kBins; ++k) { const f32 v = p[k] * tone[k] * tone[k]; all += v; if (k >= 205 && k < 470) high += v; }   // 4,8 a 11 kHz
        high *= kToMeanSquare; all *= kToMeanSquare;
        loud[t] = all;
        hold = std::max(high > limit ? std::min(0.65f * 10.0f * std::log10(high / limit), 9.0f * voice) : 0.0f, hold * 0.6f);
        sib[t] = hold;
    }
    for (u32 t = 0; t < T; ++t) {
        const f32 cut = linear(-std::max(sib[t], t + 1 < T ? 0.6f * sib[t + 1] : 0.0f));
        for (Grid<cf>& c : s) { cf* r = c.row(t); for (u32 k = 0; k < kBins; ++k) { const f32 w = std::clamp((static_cast<f32>(k) - 185.0f) / 40.0f, 0.0f, 1.0f); r[k] *= tone[k] * (1.0f + (cut - 1.0f) * w); } }
    }
    synthesize(s, x, n);
    // Nível: a fala de cada meio segundo anda até o nível médio (no máximo ±8 dB).
    const i32 reach = static_cast<i32>(0.35f * kFrameRate);
    for (i32 t = 0; t < static_cast<i32>(T); ++t) {
        f32 sum = 0.0f, w = 0.0f;
        for (i32 j = std::max(0, t - reach); j <= std::min(static_cast<i32>(T) - 1, t + reach); ++j) if (loud[static_cast<usize>(j)] > 0.02f * body) { sum += loud[static_cast<usize>(j)]; w += 1.0f; }
        ride[static_cast<usize>(t)] = w > 4.0f ? std::clamp(-10.0f * std::log10(sum / w / body) * 0.6f * voice, -8.0f, 8.0f) : 1e9f;
    }
    f32 keep = 0.0f;
    for (const f32 v : ride) if (v < 1e8f) { keep = v; break; }
    for (f32& v : ride) { if (v < 1e8f) keep = v; else v = keep; }
    for (int way = 0; way < 2; ++way) { f32 v = way ? ride.back() : ride.front(); for (u32 i = 0; i < T; ++i) { f32& r = ride[way ? T - 1 - i : i]; v += (r - v) * 0.06f; r = v; } }
    // Compressor: RMS de 8 ms, olha 4 ms à frente, 2,5:1 acima de −3 dB do nível.
    const f32 threshold = db(level) - 3.0f, ratio = 1.0f - 1.0f / (1.0f + 1.5f * voice);
    const f32 attack = 1.0f - std::exp(-1.0f / (0.004f * kRate)), release = 1.0f - std::exp(-1.0f / (0.14f * kRate));
    constexpr u32 kAhead = 192, kRms = 384;
    std::vector<f32> gain(n);
    f64 energy = 0.0;
    f32 cut = 0.0f;
    const auto at = [&](usize i) { f32 v = 0.0f; for (const auto& c : x) v = std::max(v, c[i] * c[i]); return v; };
    const auto riding = [&](usize i) { const f32 p = static_cast<f32>(i) / kHop; const u32 a = std::min(static_cast<u32>(p), T - 1), b = std::min(a + 1, T - 1); return ride[a] + (ride[b] - ride[a]) * (p - static_cast<f32>(a)); };
    for (usize i = 0; i < n + kAhead; ++i) {
        if (i < n) energy += at(i);
        if (i >= kRms && i - kRms < n) energy -= at(i - kRms);
        if (i < kAhead) continue;
        const usize o = i - kAhead;
        const f32 r = riding(o);
        const f32 e = 10.0f * std::log10(static_cast<f32>(std::max(energy, 0.0) / kRms) + 1e-10f) + r;
        const f32 over = e - threshold, knee = over <= -4.0f ? 0.0f : over >= 4.0f ? over : (over + 4.0f) * (over + 4.0f) / 16.0f;
        const f32 want = knee * ratio;
        cut += (want - cut) * (want > cut ? attack : release);
        gain[o] = (r - cut) * 0.11512925f;
    }
    for (usize i = 0; i < n; ++i) gain[i] = std::exp(gain[i]) * job.makeup;
    for (auto& c : x) for (usize i = 0; i < n; ++i) c[i] *= gain[i];
    // Teto: o ganho desce 3 ms antes do pico e volta devagar.
    constexpr u32 kLook = 144;
    std::vector<f32> need(n + kLook, 1.0f);
    bool any = false;
    for (usize i = 0; i < n; ++i) { f32 p = 0.0f; for (const auto& c : x) p = std::max(p, std::fabs(c[i])); if (p > kCeiling) { need[i] = kCeiling / p; any = true; } }
    if (!any) return;
    std::vector<f32> held(n + kLook, 1.0f);
    f32 g = 1.0f;
    const f32 back = 1.0f - std::exp(-1.0f / (0.06f * kRate));
    for (usize i = 0; i < n; ++i) {     // solta devagar
        g = std::min(need[i], g + (1.0f - g) * back);
        held[i] = g;
    }
    g = 1.0f;
    for (usize i = n; i-- > 0;) {       // e desce em rampa reta antes do pico
        g = std::min(held[i], g + 1.0f / kLook);
        held[i] = g;
    }
    for (auto& c : x) for (usize i = 0; i < n; ++i) c[i] *= held[i];
}

// --- Leitura e emenda ------------------------------------------------------------------
bool cancelled(const CleanControl& c) noexcept { return c.cancel && c.cancel->load(std::memory_order_relaxed); }

/// `mirror`: fora do arquivo o som volta espelhado. Com silêncio ali o piso de ruído
/// cairia e o chiado sobraria no começo e no fim. Na divisão fica o silêncio: o
/// espelho pareceria uma música que se repete.
Status read_span(CleanInput& in, i64 at, u32 n, Planar& out, bool mirror = false) {
    const i64 total = in.frames();
    std::vector<f32> stereo(static_cast<usize>(n) * 2, 0.0f);
    const i64 a = std::clamp<i64>(at, 0, total), b = std::clamp<i64>(at + n, 0, total);
    if (b > a) if (const Status s = in.read(a, static_cast<u32>(b - a), stereo.data() + (a - at) * 2); !s.ok()) return s;
    if (mirror && b > a) {
        const i64 m = b - a, first = a - at;
        for (i64 i = 0; i < n; ++i) {
            if (i >= first && i < first + m) { i = first + m - 1; continue; }
            i64 k = ((i - first) % (2 * m) + 2 * m) % (2 * m);
            if (k >= m) k = 2 * m - 1 - k;
            stereo[2 * static_cast<usize>(i)] = stereo[2 * static_cast<usize>(first + k)];
            stereo[2 * static_cast<usize>(i) + 1] = stereo[2 * static_cast<usize>(first + k) + 1];
        }
    }
    bool same = true;
    f64 peak = 0.0;
    for (usize i = 0; i < n; ++i) { if (!std::isfinite(stereo[2 * i])) stereo[2 * i] = 0.0f; if (!std::isfinite(stereo[2 * i + 1])) stereo[2 * i + 1] = 0.0f;
        peak = std::max<f64>(peak, std::fabs(stereo[2 * i])); same = same && std::fabs(stereo[2 * i] - stereo[2 * i + 1]) < 1e-5f; }
    out.assign(same ? 1 : 2, std::vector<f32>(n));
    for (usize i = 0; i < n; ++i) for (usize c = 0; c < out.size(); ++c) out[c][i] = stereo[2 * i + c];
    return OkStatus;
}

/// `work(0..count)` em até `workers` linhas; o primeiro erro vence.
Status together(u32 count, u32 workers, const CleanControl& control, const std::function<Status(u32)>& work) {
    std::vector<Status> status(count, OkStatus);
    std::atomic<u32> next{0};
    const auto loop = [&] {
        for (u32 i = next.fetch_add(1); i < count; i = next.fetch_add(1)) {
            try { status[i] = cancelled(control) ? Status{Errc::Cancelled} : work(i); }
            catch (const std::bad_alloc&) { status[i] = Errc::OutOfMemory; }
        }
    };
    std::vector<std::thread> threads;
    for (u32 i = 1; i < std::min(count, workers); ++i) {
        try { threads.emplace_back(loop); } catch (const std::system_error&) { break; }
    }
    loop();
    for (std::thread& t : threads) t.join();
    for (const Status& s : status) if (!s.ok()) return s;
    return OkStatus;
}

/// Roda `work` em cada trecho (até `workers` juntos) e emenda as `outputs` saídas.
Status run_segments(CleanInput& in, const CleanControl& control, f32 from, bool mirror, u32 outputs, CleanOutput* const* sinks,
                    const std::function<Status(Planar&, std::vector<Planar>&)>& work) {
    const i64 total = in.frames();
    const i64 count = std::max<i64>(1, (total + kCore - 1) / kCore);
    const u32 workers = std::clamp(control.workers, 1u, 8u);
    std::vector<std::vector<f32>> tails(outputs);
    std::vector<f32> mixed;
    for (i64 first = 0; first < count; first += workers) {
        const u32 batch = static_cast<u32>(std::min<i64>(workers, count - first));
        std::vector<Planar> input(batch);
        std::vector<std::vector<Planar>> result(batch);
        for (u32 i = 0; i < batch; ++i) {
            if (cancelled(control)) return Errc::Cancelled;
            if (const Status s = read_span(in, (first + i) * kCore - kGuard, kCore + 2 * kGuard, input[i], mirror); !s.ok()) return s;
        }
        if (const Status s = together(batch, batch, control, [&](u32 i) {
                const Status r = work(input[i], result[i]);
                input[i].clear(); input[i].shrink_to_fit();
                return r;
            }); !s.ok()) return s;
        for (u32 i = 0; i < batch; ++i) {
            const i64 base = (first + i) * kCore;
            const u32 n = static_cast<u32>(std::min<i64>(kCore, total - base));
            for (u32 o = 0; o < outputs; ++o) {
                const Planar& p = result[i][o];
                mixed.resize(static_cast<usize>(n) * 2);
                for (u32 k = 0; k < n; ++k) for (u32 c = 0; c < 2; ++c) {
                    f32 v = p[c < p.size() ? c : 0][kGuard + k];
                    if (k < kFade && !tails[o].empty()) { const f32 w = (static_cast<f32>(k) + 0.5f) / kFade; v = tails[o][2 * k + c] * (1.0f - w) + v * w; }
                    mixed[2 * k + c] = v;
                }
                if (const Status s = sinks[o]->write(mixed.data(), n); !s.ok()) return s;
                tails[o].resize(static_cast<usize>(kFade) * 2);
                for (u32 k = 0; k < kFade; ++k) for (u32 c = 0; c < 2; ++c) tails[o][2 * k + c] = p[c < p.size() ? c : 0][kGuard + kCore + k];
            }
            if (control.progress) control.progress->store(from + (1.0f - from) * static_cast<f32>(first + i + 1) / static_cast<f32>(count), std::memory_order_relaxed);
        }
    }
    return OkStatus;
}

/// Fala ou canto? Vale para o arquivo todo. Na fala, o que muda e não se repete já
/// explica quase tudo; no canto sobra muito mais na melodia do meio (medido: fala
/// até 12 dB abaixo da música fica sob 5,5; canto passa de 7).
Status measure_singing(CleanInput& in, const CleanControl& control, f32 share, f32& singing) {
    const i64 total = in.frames();
    const u32 want = static_cast<u32>(std::clamp<i64>((total + kSampleSpan - 1) / kSampleSpan, 1, kSamples));
    const u32 workers = std::clamp(control.workers, 1u, 8u);
    VoiceShare found[kSamples];
    for (u32 first = 0; first < want; first += workers) {
        const u32 batch = std::min(workers, want - first);
        std::vector<Planar> spans(batch);
        for (u32 i = 0; i < batch; ++i) {
            if (cancelled(control)) return Errc::Cancelled;
            const i64 at = want == 1 ? 0 : std::max<i64>(0, total - kSampleSpan) * (first + i) / (want - 1);
            if (const Status s = read_span(in, at, static_cast<u32>(std::min<i64>(kSampleSpan, total)), spans[i]); !s.ok()) return s;
        }
        if (const Status s = together(batch, batch, control, [&](u32 i) {
                Channels x;
                Grid<f32> mask;
                analyze(spans[i], x);
                voice_mask(x, 0.0f, mask, &found[first + i]);
                return OkStatus;
            }); !s.ok()) return s;
        if (control.progress) control.progress->store(share * static_cast<f32>(first + batch) / static_cast<f32>(want), std::memory_order_relaxed);
    }
    f64 spoken = 1e-12, tune = 0.0;
    for (const VoiceShare& v : found) { spoken += v.spoken; tune += v.tune; }
    singing = static_cast<f32>(std::clamp((tune / spoken - 5.5) / 1.5, 0.0, 1.0));
    return OkStatus;
}

/// A rede de ruído serve para este arquivo? Só com fala, sem música e com ruído que
/// valha a pena (uma gravação limpa sai igual a como entrou).
Status choose_network(CleanInput& in, Job& job, const CleanControl& control, f32 share) {
    auto net = VoiceNet::load();
    if (!net) return OkStatus;
    constexpr i64 kSpan = 6 * kSecond;
    const i64 total = in.frames();
    const u32 want = static_cast<u32>(std::clamp<i64>((total + kSpan - 1) / kSpan, 1, kSamples));
    const u32 workers = std::clamp(control.workers, 1u, 8u);
    std::vector<SpeechCheck> found(want);
    for (u32 first = 0; first < want; first += workers) {
        const u32 batch = std::min(workers, want - first);
        std::vector<std::vector<f32>> mono(batch);
        for (u32 i = 0; i < batch; ++i) {
            if (cancelled(control)) return Errc::Cancelled;
            const i64 at = want == 1 ? 0 : std::max<i64>(0, total - kSpan) * (first + i) / (want - 1);
            Planar span;
            if (const Status s = read_span(in, at, static_cast<u32>(std::min<i64>(kSpan, total)), span); !s.ok()) return s;
            // O canal mais forte, e não a soma: numa trilha estéreo a soma embaralha as notas.
            const auto power = [](const std::vector<f32>& c) { f64 s = 0.0; for (const f32 v : c) s += static_cast<f64>(v) * v; return s; };
            mono[i] = std::move(span.size() > 1 && power(span[1]) > power(span[0]) ? span[1] : span[0]);
        }
        if (const Status s = together(batch, batch, control, [&](u32 i) -> Status {
                std::vector<f32> kept(mono[i].size()), speech;
                if (!net->run(mono[i].data(), mono[i].size(), kept.data(), &speech, control.cancel)) return Errc::Cancelled;
                found[first + i] = check_speech(mono[i], kept, speech);
                return OkStatus;
            }); !s.ok()) return s;
        if (control.progress) control.progress->store(share * static_cast<f32>(first + batch) / static_cast<f32>(want), std::memory_order_relaxed);
    }
    // O zumbido é uma linha parada no arquivo todo; um acorde segurado só dura um trecho.
    const auto hum = [&](usize k) {
        f32 sum = 0.0f, least = 1.0f;
        for (const SpeechCheck& c : found) {
            const f32 s = k < c.still.size() ? c.still[k] : 0.0f;
            sum += s; least = std::min(least, s);
        }
        return sum >= 0.6f * static_cast<f32>(found.size()) && least >= 0.3f;
    };
    bool speech = false, music = false;
    f32 notes = 0.0f, loud = -120.0f;
    std::vector<f32> rest;
    for (const SpeechCheck& c : found) {
        const bool talks = c.speech > 0.1f;
        speech = speech || talks;
        loud = std::max(loud, c.restDb);
        rest.push_back(c.restDb);
        // Sem pausa para medir, um eco comprido também parece nota: só conta o que não tem fala.
        f32 v = 0.0f;
        if (c.pauses ? c.restDb > -30.0f : !talks)
            for (usize k = 0; k < c.notes.size(); ++k) if (!hum(k)) v += c.notes[k];
        notes += v / static_cast<f32>(want);
        music = music || v > 0.15f;       // um trecho com música já basta
    }
    music = music || notes > 0.05f;
    std::nth_element(rest.begin(), rest.begin() + static_cast<std::ptrdiff_t>(rest.size() / 2), rest.end());
    const bool noisy = rest[rest.size() / 2] > -40.0f || loud > -30.0f;
    if (speech && !music && (noisy || job.set.voice > 0.0f)) job.net = std::move(net);
    return OkStatus;
}

/// Passo 1: o que vale para o arquivo todo.
Status measure(CleanInput& in, Job& job, const CleanControl& control, f32 base, f32 share, CleanReport& report) {
    const i64 total = in.frames();
    const u32 want = static_cast<u32>(std::clamp<i64>((total + kSampleSpan - 1) / kSampleSpan, 1, kSamples));
    const u32 workers = std::clamp(control.workers, 1u, 8u);
    std::vector<Planar> spans(want);
    std::atomic<u32> done{0};
    const auto step = [&](f32 from, f32 part) {
        if (control.progress) control.progress->store(base + share * (from + part * static_cast<f32>(done.fetch_add(1) + 1) / static_cast<f32>(want)), std::memory_order_relaxed);
    };
    for (u32 i = 0; i < want; ++i) {
        if (cancelled(control)) return Errc::Cancelled;
        const i64 room = std::max<i64>(0, total - kSampleSpan);
        const i64 at = want == 1 ? 0 : room * i / (want - 1);
        if (const Status s = read_span(in, at, static_cast<u32>(std::min<i64>(kSampleSpan, total)), spans[i]); !s.ok()) return s;
    }
    std::vector<std::vector<f32>> hums(want), floors;
    std::vector<std::vector<std::vector<f32>>> parts(want);
    if (const Status s = together(want, workers, control, [&](u32 i) {
            std::vector<f32> mono(spans[i][0].size(), 0.0f);
            for (const auto& c : spans[i]) for (usize k = 0; k < c.size(); ++k) mono[k] += c[k] / static_cast<f32>(spans[i].size());
            find_hum(mono, hums[i]);
            Channels x;
            analyze(spans[i], x);
            Grid<f32> power, noise;
            power_of(x, power);
            x.clear();
            noise_minimum(power, noise);
            for (u32 g = 1; g + 1 < noise.frames; g += 2) {
                f32 sum = 0.0f;
                for (u32 k = 3; k < kBins; ++k) sum += noise.row(g)[k];
                if (sum * kToMeanSquare > 1e-11f) parts[i].emplace_back(noise.row(g), noise.row(g) + kBins);   // silêncio digital não conta
            }
            step(0.0f, 0.3f);
            return OkStatus;
        }); !s.ok()) return s;
    job.profile.hum = hums[0];
    for (const auto& hum : hums)
        std::erase_if(job.profile.hum, [&](f32 h) { return std::none_of(hum.begin(), hum.end(), [h](f32 o) { return std::fabs(o - h) < 1.0f; }); });
    for (auto& p : parts) { for (auto& row : p) floors.push_back(std::move(row)); p.clear(); }
    noise_profile(floors, job.set.voice <= 0.0f, job.profile.noise);
    f32 floorSum = 0.0f;
    for (const f32 v : job.profile.noise) floorSum += v;
    report.noiseDb = 10.0f * std::log10(floorSum * kToMeanSquare + 1e-12f);
    report.humLines = static_cast<u32>(job.profile.hum.size());
    if (job.set.voice <= 0.0f) return OkStatus;

    // Voz: eco, timbre, nível e volume, do mesmo jeito que o passo 2 vai fazer.
    std::vector<f32> times(want, 0.0f);
    done = 0;
    if (const Status s = together(want, workers, control, [&](u32 i) {
            Channels x;
            analyze(spans[i], x);
            Grid<f32> power, noise;
            power_of(x, power);
            x.clear();
            noise_floor(power, job.profile.noise, false, noise);
            times[i] = reverb_time(power, noise);
            step(0.3f, 0.2f);
            return OkStatus;
        }); !s.ok()) return s;
    std::erase(times, 0.0f);
    std::sort(times.begin(), times.end());
    job.reverb = times.empty() ? 0.25f : times[times.size() / 2];
    report.reverbSeconds = job.reverb;
    // Daqui em diante o som já passa pela rede: o piso é o que ela deixa.
    if (job.net) for (f32& v : job.profile.noise) v *= kept_noise(job.set) * kept_noise(job.set);
    std::vector<std::vector<f64>> sums(want, std::vector<f64>(kBins, 0.0));
    std::vector<u64> counts(want, 0);
    done = 0;
    if (const Status s = together(want, workers, control, [&](u32 i) {
            Grid<f32> power;
            std::vector<f32> active;
            Planar clear;
            clear_segment(job, spans[i], clear, &power, nullptr, &active);
            for (u32 t = 0; t < power.frames; ++t) {
                if (active[t] < 0.9f) continue;
                const f32* p = power.row(t);
                for (u32 k = 0; k < kBins; ++k) sums[i][k] += p[k];
                ++counts[i];
            }
            spans[i] = std::move(clear);
            step(0.5f, 0.4f);
            return OkStatus;
        }); !s.ok()) return s;
    std::vector<f64> mean(kBins, 0.0);
    u64 frames = 0;
    for (u32 i = 0; i < want; ++i) { frames += counts[i]; for (u32 k = 0; k < kBins; ++k) mean[k] += sums[i][k]; }
    if (frames < 20) return OkStatus;      // sem fala: só a primeira metade vale
    for (f64& v : mean) v /= static_cast<f64>(frames);
    tone_match(mean, job.profile.noise, job.profile.tone);
    f64 energy = 0.0;
    for (u32 k = 3; k < kBins; ++k) energy += mean[k] * std::pow(job.profile.tone[k], 2.0f * job.set.voice);
    job.profile.speechLevel = static_cast<f32>(std::sqrt(energy * kToMeanSquare));
    report.speechDb = db(job.profile.speechLevel);
    done = 0;
    if (const Status s = together(want, workers, control, [&](u32 i) { polish_segment(job, spans[i]); step(0.9f, 0.1f); return OkStatus; }); !s.ok()) return s;
    LoudnessMeter meter;
    for (u32 i = 0; i < want; ++i) {
        const f32* ch[2] = {spans[i][0].data(), spans[i].back().data()};
        meter.add(ch, static_cast<u32>(spans[i].size()), spans[i][0].size());
        spans[i].clear();
    }
    if (const f64 now = meter.lufs(); std::isfinite(now)) {
        const f64 d = std::clamp(kTargetLufs - now, -20.0, 24.0) * std::min(1.0f, job.set.voice * 2.0f);
        job.makeup = linear(static_cast<f32>(d));
        report.gainDb = static_cast<f32>(d);
    }
    return OkStatus;
}

} // namespace

f64 loudness_lufs(const f32* stereo, usize frames) {
    std::vector<f32> l(frames), r(frames);
    for (usize i = 0; i < frames; ++i) { l[i] = stereo[2 * i]; r[i] = stereo[2 * i + 1]; }
    LoudnessMeter m;
    const f32* ch[2] = {l.data(), r.data()};
    m.add(ch, 2, frames);
    return m.lufs();
}

Status clean_sound(CleanInput& in, const CleanSettings& settings, CleanOutput& out, const CleanControl& control, CleanReport* report) noexcept try {
    if (in.frames() <= 0) return Status{Errc::InvalidArgument, "som vazio"};
    Job job;
    job.cancel = control.cancel;
    job.set.denoise = std::isfinite(settings.denoise) ? std::clamp(settings.denoise, 0.0f, 1.0f) : 0.0f;
    job.set.voice = std::isfinite(settings.voice) ? std::clamp(settings.voice, 0.0f, 1.0f) : 0.0f;
    if (!job.set.any()) return Status{Errc::InvalidArgument, "nada para limpar"};
    CleanReport local;
    const i64 span = static_cast<i64>(kSamples) * kSampleSpan;
    const f32 share = std::clamp(0.6f * static_cast<f32>(span) / static_cast<f32>(span + in.frames()), 0.02f, 0.55f);
    const f32 look = control.networks ? share * 0.5f : 0.0f;
    if (control.networks) if (const Status s = choose_network(in, job, control, look); !s.ok()) return s;
    local.network = job.net != nullptr;
    if (const Status s = measure(in, job, control, look, share - look, local); !s.ok()) return s;
    if (report) *report = local;
    CleanOutput* sink = &out;
    return run_segments(in, control, share, true, 1, &sink, [&](Planar& x, std::vector<Planar>& result) {
        result.resize(1);
        clear_segment(job, x, result[0], nullptr, nullptr, nullptr);
        if (cancelled(control)) return Status{Errc::Cancelled};
        polish_segment(job, result[0]);
        return OkStatus;
    });
} catch (const std::bad_alloc&) { return Errc::OutOfMemory; }

Status split_voice(CleanInput& in, CleanOutput& voice, CleanOutput& music, const CleanControl& control, CleanReport* report) noexcept try {
    if (in.frames() <= 0) return Status{Errc::InvalidArgument, "som vazio"};
    CleanOutput* sinks[2] = {&voice, &music};
    f32 singing = 0.0f, share = 0.0f;
    const std::shared_ptr<SplitNet> net = control.networks ? SplitNet::load() : nullptr;
    if (report) { *report = {}; report->network = net != nullptr; }
    if (!net) {
        const i64 span = static_cast<i64>(kSamples) * kSampleSpan;
        share = std::clamp(static_cast<f32>(span) / static_cast<f32>(span + in.frames()), 0.02f, 0.5f);
        if (const Status s = measure_singing(in, control, share, singing); !s.ok()) return s;
    }
    return run_segments(in, control, share, false, 2, sinks, [&](Planar& x, std::vector<Planar>& result) -> Status {
        result.resize(2);
        if (net) {
            result[0].assign(2, std::vector<f32>(x[0].size()));
            if (const Status s = net->run(x[0].data(), x.back().data(), x[0].size(), result[0][0].data(), result[0][1].data(), control.cancel); !s.ok()) return s;
            if (x.size() == 1) { for (usize i = 0; i < x[0].size(); ++i) result[0][0][i] = 0.5f * (result[0][0][i] + result[0][1][i]); result[0].resize(1); }
        } else {
            Channels s;
            analyze(x, s);
            Grid<f32> mask;
            voice_mask(s, singing, mask);
            apply_gain(s, mask);
            synthesize(s, result[0], x[0].size());
        }
        // O instrumental é o que sobra: os dois juntos devolvem o som original.
        result[1] = x;
        for (usize c = 0; c < x.size(); ++c) for (usize i = 0; i < x[c].size(); ++i) result[1][c][i] -= result[0][c][i];
        return OkStatus;
    });
} catch (const std::bad_alloc&) { return Errc::OutOfMemory; }

} // namespace aurea::audio
