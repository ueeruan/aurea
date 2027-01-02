// =============================================================================
//  Aurea / audio / clean / CleanSpeech.cpp
//
//  A rede de ruído só conhece fala: numa música ela apaga a música. Antes de
//  usá-la, olha-se o que ela tiraria do arquivo. Nas pausas da fala, o que sobra
//  de ruído não tem nota; o que sobra de música tem linhas finas que duram e mudam
//  (o zumbido também é linha, mas fica parado no arquivo todo).
// =============================================================================
#include "CleanDsp.hpp"
#include "CleanNet.hpp"

#include <algorithm>
#include <cmath>

namespace aurea::audio::clean {

SpeechCheck check_speech(const std::vector<f32>& in, const std::vector<f32>& kept, const std::vector<f32>& speech) {
    constexpr u32 kLong = 4096, kEvery = 1024, kFrom = 4, kTo = 470, kN = kTo - kFrom;   // 47 Hz a 5,5 kHz
    SpeechCheck out;
    if (in.size() < kLong * 4) return out;
    const u32 frames = static_cast<u32>((in.size() - kLong) / kEvery) + 1;
    RealFft fft(kLong);
    std::vector<f32> window(kLong), frame(kLong);
    for (u32 i = 0; i < kLong; ++i) window[i] = static_cast<f32>(0.5 - 0.5 * std::cos(2.0 * 3.14159265358979 * i / kLong));
    std::vector<cf> spec(kLong / 2 + 1);
    Grid<f32> rest;
    rest.reset(frames, kN);
    std::vector<f32> voice(frames, 0.0f);
    f64 total = 0.0;
    for (u32 t = 0; t < frames; ++t) {
        const usize at = static_cast<usize>(t) * kEvery;
        f32 v = 0.0f, all = 0.0f;
        for (u32 i = 0; i < kLong; ++i) {
            const f32 x = in[at + i], y = kept[at + i];
            v += y * y; all += x * x;
            frame[i] = (x - y) * window[i];
        }
        voice[t] = v; total += all;
        fft.forward(frame.data(), spec.data());
        for (u32 k = 0; k < kN; ++k) rest.row(t)[k] = std::norm(spec[kFrom + k]);
    }
    // Linhas: bem acima dos vizinhos e no alto de um pico.
    Grid<u16> run;
    run.reset(frames, kN);
    std::vector<f32> near;
    std::vector<u32> still(kN, 0);
    for (u32 t = 0; t < frames; ++t) {
        const f32* p = rest.row(t);
        for (u32 k = 1; k + 1 < kN; ++k) {
            if (p[k] < p[k - 1] || p[k] < p[k + 1]) continue;
            const u32 a = k > 12 ? k - 12 : 0, b = std::min(kN, k + 13);
            near.assign(p + a, p + b);
            std::nth_element(near.begin(), near.begin() + static_cast<std::ptrdiff_t>(near.size() / 2), near.end());
            if (p[k] <= 12.0f * near[near.size() / 2]) continue;
            u16 before = 0;
            if (t) for (u32 j = k - 1; j <= k + 1; ++j) before = std::max(before, run.row(t - 1)[j]);
            run.row(t)[k] = static_cast<u16>(before + 1);
            ++still[k];
        }
    }
    for (u32 t = frames - 1; t-- > 0;)
        for (u32 k = 1; k + 1 < kN; ++k) if (u16& r = run.row(t)[k]; r) for (u32 j = k - 1; j <= k + 1; ++j) r = std::max(r, run.row(t + 1)[j]);
    // Pausa: 0,4 s sem nada da voz que a rede deixa.
    std::vector<f32> order = voice;
    std::nth_element(order.begin(), order.begin() + static_cast<std::ptrdiff_t>(frames * 9 / 10), order.end());
    const f32 quiet = std::max(order[frames * 9 / 10] * 1e-3f, 1e-9f);
    std::vector<f64> tone[2] = {std::vector<f64>(kN), std::vector<f64>(kN)};
    f64 rough[2] = {};
    u32 count[2] = {}, hush = 0;
    for (u32 t = 0; t < frames; ++t) {
        hush = voice[t] < quiet ? hush + 1 : 0;
        const u32 pause = hush > 18 || (t < 18 && hush == t + 1 && t > 2) ? 1 : 0;
        const f32* p = rest.row(t);
        f64 b = 0.0;
        for (u32 k = 1; k + 1 < kN; ++k) {
            b += p[k];
            if (run.row(t)[k] >= 6) tone[pause][k] += p[k - 1] + p[k] + p[k + 1];
        }
        rough[pause] += b; ++count[pause];
    }
    u32 talking = 0;
    for (const f32 s : speech) if (s > -5.0f) ++talking;
    out.speech = speech.empty() ? 0.0f : static_cast<f32>(talking) / static_cast<f32>(speech.size());
    const bool pauses = count[1] >= 8;
    const f64 whole = (pauses ? rough[1] : rough[0] + rough[1]) + 1e-12;
    out.notes.resize(kN);
    out.still.resize(kN);
    for (u32 k = 0; k < kN; ++k) {
        out.notes[k] = static_cast<f32>((pauses ? tone[1][k] : tone[0][k] + tone[1][k]) / whole);
        out.still[k] = static_cast<f32>(still[k]) / static_cast<f32>(frames);
    }
    // Σ|X|² na janela de Hann → a mesma régua de `total`.
    const f64 rest0 = (pauses ? rough[1] / count[1] : rough[0] / std::max(1u, count[0])) / (kLong * 3.0 / 16.0), mean = total / frames;
    out.restDb = static_cast<f32>(10.0 * std::log10((rest0 + 1e-12) / (mean + 1e-12)));
    out.pauses = pauses;
    return out;
}

} // namespace aurea::audio::clean
