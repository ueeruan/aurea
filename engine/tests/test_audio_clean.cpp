// =============================================================================
//  Remover ruído, melhorar voz e separar voz da música (audio/AudioClean.hpp e
//  EngineAudioClean.cpp). Sinais sintéticos; os WAVs são lidos de verdade.
// =============================================================================
#include "TestFramework.hpp"

#include "aurea/Engine.hpp"
#include "aurea/audio/Audio.hpp"
#include "aurea/audio/AudioClean.hpp"
#include "aurea/command/Command.hpp"
#include "aurea/project/Project.hpp"
#include "aurea/timeline/Composition.hpp"
#include "audio/clean/CleanNet.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <random>
#include <string>
#include <vector>

using namespace aurea;
using namespace aurea::test;

namespace {

constexpr u32 kRate = 48000;
constexpr f64 kTau = 6.283185307179586;

std::filesystem::path disk(const std::string& utf8) { return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size())); }

// --- Sinais ---------------------------------------------------------------------
/// Fala de mentira: sílabas de 0,18 s com altura que anda, formantes e pausas.
std::vector<f32> speech(f64 seconds, f32 level = 0.15f) {
    std::vector<f32> v(static_cast<usize>(seconds * kRate), 0.0f);
    std::mt19937 rng(11);
    std::uniform_real_distribution<f64> u(0.0, 1.0);
    f64 phase = 0.0;
    for (usize at = kRate / 4; at + kRate / 2 < v.size();) {
        const usize n = static_cast<usize>((0.12 + 0.12 * u(rng)) * kRate);
        const f64 f0 = 105.0 + 45.0 * u(rng), slide = 30.0 * (u(rng) - 0.5);
        const f64 f1 = 300.0 + 500.0 * u(rng), f2 = 1000.0 + 1300.0 * u(rng);
        for (usize i = 0; i < n && at + i < v.size(); ++i) {
            const f64 t = static_cast<f64>(i) / static_cast<f64>(n), f = f0 + slide * t;
            phase += kTau * f / kRate;
            f64 s = 0.0;
            for (int h = 1; h <= 30; ++h) {
                const f64 hz = f * h;
                const f64 g = std::exp(-std::pow((hz - f1) / 160.0, 2.0)) + 0.5 * std::exp(-std::pow((hz - f2) / 260.0, 2.0)) + 0.03 / (1.0 + h * 0.2);
                s += g * std::sin(phase * h);
            }
            v[at + i] = static_cast<f32>(s * std::sin(3.14159265 * std::min(1.0, std::min(t, 1.0 - t) * 6.0) * 0.5));
        }
        at += n + static_cast<usize>((u(rng) < 0.2 ? 0.5 : 0.03) * kRate);
    }
    f64 e = 0.0; usize c = 0;
    for (const f32 x : v) if (std::fabs(x) > 1e-5f) { e += static_cast<f64>(x) * x; ++c; }
    const f32 g = level / static_cast<f32>(std::sqrt(e / static_cast<f64>(std::max<usize>(c, 1))));
    for (f32& x : v) x *= g;
    return v;
}
std::vector<f32> noise(usize n, f32 level, u32 seed = 3) {
    std::mt19937 rng(seed);
    std::normal_distribution<f32> g(0.0f, level);
    std::vector<f32> v(n);
    for (f32& x : v) x = g(rng);
    return v;
}
/// Acordes que trocam a cada 2 s, abertos no estéreo.
std::vector<f32> chords(f64 seconds, f32 level = 0.12f) {
    const usize n = static_cast<usize>(seconds * kRate);
    std::vector<f32> v(n * 2);
    const f64 notes[4][3] = {{220.0, 261.6, 329.6}, {174.6, 220.0, 261.6}, {130.8, 164.8, 196.0}, {196.0, 246.9, 293.7}};
    for (usize i = 0; i < n; ++i) {
        const f64 t = static_cast<f64>(i) / kRate, in = std::fmod(t, 2.0);
        const f64* c = notes[static_cast<usize>(t / 2.0) % 4];
        const f64 env = std::min(1.0, in / 0.02) * std::exp(-0.5 * in) * std::min(1.0, (2.0 - in) / 0.05);
        for (int k = 0; k < 3; ++k)
            for (int h = 1; h <= 4; ++h) {
                const f64 s = env * level * std::sin(kTau * c[k] * h * t + k) / h;
                v[2 * i] += static_cast<f32>(s * (k == 0 ? 1.0 : k == 1 ? 0.15 : 0.6));
                v[2 * i + 1] += static_cast<f32>(s * (k == 0 ? 0.15 : k == 1 ? 1.0 : 0.6) * (k == 2 ? -1.0 : 1.0));
            }
    }
    return v;
}
std::vector<f32> both(const std::vector<f32>& mono) {
    std::vector<f32> v(mono.size() * 2);
    for (usize i = 0; i < mono.size(); ++i) v[2 * i] = v[2 * i + 1] = mono[i];
    return v;
}
void mix_in(std::vector<f32>& a, const std::vector<f32>& b) { for (usize i = 0; i < std::min(a.size(), b.size()); ++i) a[i] += b[i]; }

f64 rms_db(const std::vector<f32>& v, usize from, usize to) {
    f64 e = 1e-14;
    for (usize i = from; i < std::min(to, v.size()); ++i) e += static_cast<f64>(v[i]) * v[i];
    return 10.0 * std::log10(e / static_cast<f64>(std::max<usize>(1, std::min(to, v.size()) - from)));
}
/// Razão sinal/erro com o melhor ganho (SI-SDR).
f64 si_sdr(const std::vector<f32>& ref, const std::vector<f32>& est) {
    f64 xy = 0.0, xx = 1e-12, ee = 1e-12;
    const usize n = std::min(ref.size(), est.size());
    for (usize i = 0; i < n; ++i) { xy += static_cast<f64>(ref[i]) * est[i]; xx += static_cast<f64>(ref[i]) * ref[i]; }
    const f64 a = xy / xx;
    for (usize i = 0; i < n; ++i) { const f64 d = est[i] - a * ref[i]; ee += d * d; }
    return 10.0 * std::log10(a * a * xx / ee);
}

// --- Conta direta ------------------------------------------------------------------
struct In final : audio::CleanInput {
    const std::vector<f32>& v;
    explicit In(const std::vector<f32>& x) : v(x) {}
    i64 frames() const noexcept override { return static_cast<i64>(v.size() / 2); }
    Status read(i64 at, u32 n, f32* out) noexcept override { std::memcpy(out, v.data() + at * 2, static_cast<usize>(n) * 2 * sizeof(f32)); return OkStatus; }
};
struct Out final : audio::CleanOutput {
    std::vector<f32> v;
    Status write(const f32* s, u32 n) noexcept override { v.insert(v.end(), s, s + static_cast<usize>(n) * 2); return OkStatus; }
};
std::vector<f32> clean(const std::vector<f32>& x, f32 denoise, f32 voice, u32 workers = 2) {
    In in(x); Out out;
    audio::CleanControl control;
    control.workers = workers;
    AUREA_CHECK(audio::clean_sound(in, {denoise, voice}, out, control).ok());
    AUREA_CHECK_EQ(out.v.size(), x.size());
    return std::move(out.v);
}

// --- WAV de verdade para o motor ------------------------------------------------------
void save_wav(const std::string& path, const std::vector<f32>& stereo) {
    std::vector<i16> pcm(stereo.size());
    audio::to_pcm16(stereo.data(), stereo.size(), pcm.data());
    const u32 bytes = static_cast<u32>(pcm.size() * 2);
    u32 h[11] = {0x46464952u, bytes + 36, 0x45564157u, 0x20746D66u, 16, 0x00020001u, kRate, kRate * 4, 0x00100004u, 0x61746164u, bytes};
    std::ofstream f(disk(path), std::ios::binary);
    f.write(reinterpret_cast<const char*>(h), sizeof(h));
    f.write(reinterpret_cast<const char*>(pcm.data()), static_cast<std::streamsize>(bytes));
}
class WavDecoder final : public audio::AudioDecoderBackend {
public:
    explicit WavDecoder(const std::string& path) : f_(disk(path), std::ios::binary) {
        u8 h[44]{};
        f_.read(reinterpret_cast<char*>(h), 44);
        if (!f_ || std::memcmp(h, "RIFF", 4) != 0) return;
        channels_ = h[22];
        u32 bytes = 0;
        std::memcpy(&bytes, h + 40, 4);
        frames_ = bytes / (2u * std::max(1u, channels_));
        info_ = audio::AudioStreamInfo{kRate, channels_, static_cast<i64>(frames_) * 1'000'000 / kRate};
    }
    bool ok() const { return frames_ > 0; }
    const audio::AudioStreamInfo& info() const noexcept override { return info_; }
    Status seek(i64 us) noexcept override { at_ = std::clamp<i64>(us * kRate / 1'000'000, 0, frames_); return OkStatus; }
    Status read(std::vector<f32>& out, i64& pts, bool& eos) noexcept override {
        const i64 n = std::min<i64>(4096, frames_ - at_);
        pts = (at_ * 1'000'000 + kRate - 1) / kRate;
        out.clear();
        if (n <= 0) { eos = true; return OkStatus; }
        std::vector<i16> pcm(static_cast<usize>(n) * channels_);
        f_.clear();
        f_.seekg(44 + at_ * 2 * channels_);
        f_.read(reinterpret_cast<char*>(pcm.data()), static_cast<std::streamsize>(pcm.size() * 2));
        for (const i16 v : pcm) out.push_back(static_cast<f32>(v) / 32768.0f);
        at_ += n;
        eos = at_ >= frames_;
        return OkStatus;
    }
private:
    std::ifstream f_;
    u32 channels_ = 0;
    i64 frames_ = 0, at_ = 0;
    audio::AudioStreamInfo info_{};
};
class WavFactory final : public VideoSourceFactory {
public:
    bool probe(const char* path, MediaProbe& out) override {
        WavDecoder d(path);
        if (!d.ok()) return false;
        out.hasAudio = true;
        out.audioSampleRate = d.info().sampleRate;
        out.audioChannels = d.info().channels;
        out.audioDurationUs = d.info().durationUs;
        return true;
    }
    std::unique_ptr<VideoDecoderBackend> open_video(const Asset&, MediaPriority) override { return nullptr; }
    std::unique_ptr<audio::AudioDecoderBackend> open_audio(const char* path) override {
        auto d = std::make_unique<WavDecoder>(path);
        return d->ok() ? std::move(d) : nullptr;
    }
};
std::vector<f32> load_wav(const std::string& path) {
    WavDecoder d(path);
    std::vector<f32> all, part;
    i64 pts = 0;
    for (bool eos = !d.ok(); !eos;) { (void)d.read(part, pts, eos); all.insert(all.end(), part.begin(), part.end()); }
    return all;
}

struct Lab {
    WavFactory factory;
    Engine e;
    std::string dir;
    explicit Lab(const char* name) {
        const auto base = std::filesystem::temp_directory_path() / (std::string("aurea_clean_") + name);
        std::error_code ec;
        std::filesystem::remove_all(base, ec);
        std::filesystem::create_directories(base, ec);
        dir = base.generic_string();
        EngineConfig cfg;
        cfg.workerCount = 2;
        cfg.memoryBudgetBytes = 64ull * 1024 * 1024;
        cfg.disableAutosave = true;
        cfg.mediaFactory = &factory;
        AUREA_CHECK(e.initialize(cfg).ok());
        AUREA_CHECK(e.new_project(320, 180, 30.0, "som").ok());
    }
    ~Lab() { e.shutdown(); std::error_code ec; std::filesystem::remove_all(disk(dir), ec); }
    u64 add(const std::vector<f32>& stereo) {
        save_wav(dir + "/fonte.wav", stereo);
        VideoImport r;
        r.sourcePath = dir + "/fonte.wav";
        r.displayName = "fonte";
        const auto id = e.import_audio(r);
        AUREA_CHECK(id.ok());
        return id.ok() ? *id : 0;
    }
    Composition* comp() { return e.project()->timeline().composition(e.project()->timeline().root()); }
    Layer* layer(u64 id) { return comp()->layer(LayerId::unpack(id)); }
    std::vector<f32> mix() {
        const std::string out = dir + "/mix.wav";
        AUREA_CHECK(e.export_audio_file(out).ok());
        return load_wav(out);
    }
    bool step(CommandType type) { Command c; c.type = type; return e.apply_command(c).ok(); }
};

} // namespace

AUREA_TEST(AudioClean, NoiseDropsAndVoiceStays) {
    const std::vector<f32> voice = both(speech(20.0));
    std::vector<f32> x = voice;
    mix_in(x, both(noise(x.size() / 2, 0.02f)));
    const std::vector<f32> y = clean(x, 0.8f, 0.0f);
    const f64 before = si_sdr(voice, x), after = si_sdr(voice, y);
    const f64 quiet = rms_db(x, 0, 2 * kRate / 5) - rms_db(y, 0, 2 * kRate / 5);
    std::printf("  [medida] ruido: SI-SDR %.1f -> %.1f dB, pausa -%.1f dB\n", before, after, quiet);
    AUREA_CHECK(after > before + 6.0);
    AUREA_CHECK(quiet > 15.0);   // já no primeiro instante do arquivo
}

AUREA_TEST(AudioClean, MusicWithoutNoiseIsLeftAlone) {
    const std::vector<f32> music = chords(24.0);
    AUREA_CHECK(si_sdr(music, clean(music, 1.0f, 0.0f)) > 30.0);
    std::vector<f32> x = music, hiss = noise(music.size(), 0.006f);
    mix_in(x, hiss);
    const f64 before = si_sdr(music, x), after = si_sdr(music, clean(x, 0.8f, 0.0f));
    std::printf("  [medida] musica com chiado: %.1f -> %.1f dB\n", before, after);
    AUREA_CHECK(after > before + 5.0);
}

AUREA_TEST(AudioClean, VoiceReachesTargetLoudnessWithoutClipping) {
    std::vector<f32> x = both(speech(20.0, 0.03f));
    mix_in(x, both(noise(x.size() / 2, 0.003f)));
    const std::vector<f32> y = clean(x, 0.0f, 0.8f);
    const f64 lufs = audio::loudness_lufs(y.data(), y.size() / 2);
    f32 peak = 0.0f;
    for (const f32 v : y) peak = std::max(peak, std::fabs(v));
    std::printf("  [medida] voz: %.1f -> %.1f LUFS, pico %.3f\n", audio::loudness_lufs(x.data(), x.size() / 2), lufs, static_cast<f64>(peak));
    AUREA_CHECK(std::fabs(lufs + 16.0) < 1.5);
    AUREA_CHECK(peak <= 0.845f);
    // A pausa desce em relação à fala: nada de ruído levantado com o volume.
    AUREA_CHECK((rms_db(x, kRate, 6 * kRate) - rms_db(x, 0, 2 * kRate / 5)) + 15.0 < rms_db(y, kRate, 6 * kRate) - rms_db(y, 0, 2 * kRate / 5));
}

AUREA_TEST(AudioClean, LoudnessMeterReadsTheStandardTone) {
    std::vector<f32> v(static_cast<usize>(kRate) * 2 * 5);   // 997 Hz a −23 dBFS nos dois canais = −23 LUFS
    for (usize i = 0; i < v.size() / 2; ++i) v[2 * i] = v[2 * i + 1] = static_cast<f32>(std::pow(10.0, -23.0 / 20.0) * std::sin(kTau * 997.0 * static_cast<f64>(i) / kRate));
    AUREA_CHECK_NEAR(audio::loudness_lufs(v.data(), v.size() / 2), -23.0, 0.1);
}

AUREA_TEST(AudioClean, WorkersSilenceShortAndCancel) {
    std::vector<f32> x = both(speech(31.0));
    mix_in(x, both(noise(x.size() / 2, 0.01f)));
    AUREA_CHECK(clean(x, 0.7f, 0.6f, 1) == clean(x, 0.7f, 0.6f, 3));   // o resultado não depende de quantas linhas
    const std::vector<f32> silence(static_cast<usize>(kRate) * 2, 0.0f);
    for (const f32 v : clean(silence, 1.0f, 1.0f)) if (std::fabs(v) > 1e-6f) { AUREA_CHECK(false); break; }
    const std::vector<f32> tiny = both(noise(2400, 0.1f));
    for (const f32 v : clean(tiny, 1.0f, 1.0f)) if (!std::isfinite(v)) { AUREA_CHECK(false); break; }
    In in(x); Out out;
    std::atomic<bool> cancel{true};
    audio::CleanControl control;
    control.cancel = &cancel;
    AUREA_CHECK(audio::clean_sound(in, {0.5f, 0.0f}, out, control).code() == Errc::Cancelled);
}

AUREA_TEST(AudioClean, SplitAddsBackAndSeparates) {
    const std::vector<f32> voice = both(speech(24.0)), music = chords(24.0);
    std::vector<f32> x = voice;
    mix_in(x, music);
    In in(x); Out v, m;
    audio::CleanControl control;
    control.workers = 2;
    AUREA_CHECK(audio::split_voice(in, v, m, control).ok());
    AUREA_CHECK_EQ(v.v.size(), x.size());
    f32 worst = 0.0f;
    for (usize i = 0; i < x.size(); ++i) worst = std::max(worst, std::fabs(v.v[i] + m.v[i] - x[i]));
    AUREA_CHECK(worst < 1e-5f);
    std::printf("  [medida] separar: voz %.1f -> %.1f dB, instrumental %.1f -> %.1f dB\n", si_sdr(voice, x), si_sdr(voice, v.v), si_sdr(music, x), si_sdr(music, m.v));
    AUREA_CHECK(si_sdr(voice, v.v) > si_sdr(voice, x) + 3.0);
    AUREA_CHECK(si_sdr(music, m.v) > si_sdr(music, x) + 3.0);
}

AUREA_TEST(AudioClean, SplitFollowsSungNotes) {
    // Nota longa no meio do estéreo parece instrumento: é a melodia que a acha.
    const std::vector<f32> music = chords(24.0);
    std::vector<f32> sung(music.size() / 2);
    const f64 notes[4] = {440.0, 523.3, 392.0, 493.9};
    f64 phase = 0.0;
    for (usize i = 0; i < sung.size(); ++i) {
        const f64 t = static_cast<f64>(i) / kRate, in = std::fmod(t, 1.5) / 1.5;
        phase += kTau * notes[static_cast<usize>(t / 1.5) % 4] * (1.0 + 0.012 * std::sin(kTau * 5.5 * t)) / kRate;
        f64 v = 0.0;
        for (int h = 1; h <= 14; ++h) v += std::sin(phase * h) / h;
        sung[i] = static_cast<f32>(0.14 * v * std::min(1.0, std::min(in, 1.0 - in) * 12.0));
    }
    const std::vector<f32> voice = both(sung);
    std::vector<f32> x = voice;
    mix_in(x, music);
    In in(x); Out v, m;
    AUREA_CHECK(audio::split_voice(in, v, m, {}).ok());
    std::printf("  [medida] canto: voz %.1f -> %.1f dB, instrumental %.1f -> %.1f dB\n", si_sdr(voice, x), si_sdr(voice, v.v), si_sdr(music, x), si_sdr(music, m.v));
    AUREA_CHECK(si_sdr(voice, v.v) > si_sdr(voice, x) + 3.0);
    AUREA_CHECK(si_sdr(music, m.v) > si_sdr(music, x) + 3.0);
}

AUREA_TEST(AudioClean, NetworksAreOptionalAndRepeatable) {
    const std::vector<f32> voice = both(speech(26.0));
    std::vector<f32> x = voice;
    mix_in(x, chords(26.0));
    const auto split = [&](bool networks, u32 workers, audio::CleanReport& report) {
        In in(x); Out v, m;
        audio::CleanControl control;
        control.workers = workers;
        control.networks = networks;
        AUREA_CHECK(audio::split_voice(in, v, m, control, &report).ok());
        return v.v;
    };
    audio::CleanReport own, net;
    const std::vector<f32> a = split(false, 2, own), b = split(true, 1, net);
    AUREA_CHECK(!own.network);
    AUREA_CHECK_EQ(a.size(), b.size());
    audio::CleanReport again;
    AUREA_CHECK(split(true, 3, again) == b);          // o mesmo som com 1 ou 3 linhas
    AUREA_CHECK_EQ(again.network, net.network);
    AUREA_CHECK_EQ(a == b, !net.network);             // sem a rede no binário, as duas são a conta própria
    std::atomic<bool> cancel{true};
    audio::CleanControl stop;
    stop.cancel = &cancel;
    In in(x); Out v, m;
    AUREA_CHECK(audio::split_voice(in, v, m, stop).code() == Errc::Cancelled);
}

AUREA_TEST(AudioClean, NoiseNetworkLeavesMusicAlone) {
    // A rede de ruído só conhece fala: música, com ou sem fala por cima, vai pela conta própria.
    const auto ran = [](const std::vector<f32>& x, f32 denoise, f32 voice) {
        In in(x); Out out;
        audio::CleanControl control;
        control.workers = 2;
        audio::CleanReport report;
        AUREA_CHECK(audio::clean_sound(in, {denoise, voice}, out, control, &report).ok());
        return report.network;
    };
    std::vector<f32> music = chords(20.0);
    mix_in(music, both(noise(music.size() / 2, 0.01f)));
    AUREA_CHECK(!ran(music, 0.8f, 0.0f));
    std::vector<f32> over = music;
    mix_in(over, both(speech(20.0)));
    AUREA_CHECK(!ran(over, 0.8f, 0.0f));
    AUREA_CHECK(!ran(over, 0.0f, 0.8f));
}

AUREA_TEST(AudioClean, BrokenWeightsAreRefused) {
    using namespace audio::clean;
    const NetBytes whole = net_bytes("ruido-voz");
    AUREA_CHECK(net_bytes("nao-existe").data == nullptr);
    if (!whole.data) return;
    std::vector<f32> v;
    NetReader good(whole);
    good.take({64, 1, 3, 3}, v);
    AUREA_CHECK(good.ok());
    AUREA_CHECK_EQ(v.size(), usize{576});
    NetReader shape(whole);
    shape.take({64, 1, 3, 4}, v);
    AUREA_CHECK(!shape.ok());
    for (const usize cut : {usize{0}, usize{8}, usize{11}, usize{20}, usize{40}, usize{600}}) {
        const std::vector<u8> part(whole.data, whole.data + cut);
        NetReader in(NetBytes{part.data(), part.size()});
        in.take({64, 1, 3, 3}, v);
        AUREA_CHECK(!in.ok());
    }
}

AUREA_TEST(AudioClean, MixedFftGoesAndComesBack) {
    using namespace audio::clean;
    for (const u32 n : {960u, 4480u}) {
        MixedFft fft(n);
        const std::vector<f32> x = noise(n, 0.3f);
        std::vector<cf> s(n / 2 + 1);
        std::vector<f32> y(n);
        fft.forward(x.data(), s.data());
        f64 worst = 0.0;
        for (const u32 k : {0u, 1u, 7u, n / 4, n / 2}) {
            std::complex<f64> want;
            for (u32 i = 0; i < n; ++i) want += static_cast<f64>(x[i]) * std::polar(1.0, -kTau * static_cast<f64>(k) * i / n);
            worst = std::max(worst, std::abs(want - std::complex<f64>(s[k])));
        }
        AUREA_CHECK(worst < 1e-3);
        fft.inverse(s.data(), y.data());
        for (u32 i = 0; i < n; ++i) worst = std::max<f64>(worst, std::fabs(x[i] - y[i]));
        AUREA_CHECK(worst < 1e-3);
    }
}

AUREA_TEST(AudioClean, EngineCleansInPlaceUndoesAndSaves) {
    Lab lab("lugar");
    std::vector<f32> x = both(speech(8.0));
    mix_in(x, both(noise(x.size() / 2, 0.02f)));
    const u64 id = lab.add(x);
    if (!id) return;
    lab.layer(id)->offset = FrameIndex{30};
    lab.layer(id)->end = FrameIndex{180};
    const auto original = lab.mix();
    AUREA_CHECK(lab.e.clean_layer_audio(id, 0.8f, 0.0f, lab.dir).ok());
    AUREA_CHECK(lab.e.audio_clean_progress() < 0.0f);
    Engine::AudioCleanState state;
    AUREA_CHECK(lab.e.audio_clean_state(id, state));
    AUREA_CHECK_NEAR(state.denoise, 0.8, 1e-6);
    AUREA_CHECK(!state.stale);
    const auto cleaned = lab.mix();
    AUREA_CHECK_EQ(cleaned.size(), original.size());
    AUREA_CHECK(si_sdr(original, cleaned) > 8.0);    // mesmo lugar no tempo
    AUREA_CHECK(si_sdr(original, cleaned) < 40.0);
    AUREA_CHECK_EQ(lab.comp()->layers().count(), 1u);

    AUREA_CHECK(lab.step(CommandType::Undo));
    AUREA_CHECK(lab.mix() == original);
    AUREA_CHECK(lab.step(CommandType::Redo));
    AUREA_CHECK(lab.mix() == cleaned);

    const std::string file = lab.dir + "/p.aurea";
    // Um projeto de outra versão aponta para o WAV dela: ele abre com esse som, sem refazer.
    const auto sound = [&] { return disk(lab.e.project()->asset(lab.layer(id)->cleanSound.asset)->sourcePath); };
    const std::filesystem::path older = sound();
    const auto stamp = std::filesystem::last_write_time(older);
    AUREA_CHECK(lab.e.save_project(file.c_str()).ok());
    AUREA_CHECK(lab.e.load_project(file.c_str()).ok());
    AUREA_CHECK(lab.mix() == cleaned);
    AUREA_CHECK(sound() == older);
    AUREA_CHECK(std::filesystem::last_write_time(older) == stamp);
    AUREA_CHECK(lab.e.clean_layer_audio(id, 0.0f, 0.0f, lab.dir).ok());   // desligar volta na hora
    AUREA_CHECK(lab.mix() == original);

    // Sem o WAV o projeto abre com o som original.
    AUREA_CHECK(lab.e.load_project(file.c_str()).ok());
    const std::string wav = lab.e.project()->asset(lab.layer(id)->cleanSound.asset)->sourcePath;
    AUREA_CHECK(std::filesystem::remove(disk(wav)));
    AUREA_CHECK(lab.e.load_project(file.c_str()).ok());
    AUREA_CHECK(lab.mix() == original);
}

AUREA_TEST(AudioClean, EngineSplitKeepsTimingAndIsOneUndo) {
    Lab lab("separa");
    std::vector<f32> x = both(speech(10.0));
    mix_in(x, chords(10.0));
    for (f32& v : x) v *= 0.6f;
    const u64 id = lab.add(x);
    if (!id) return;
    Layer* l = lab.layer(id);
    l->start = FrameIndex{15}; l->end = FrameIndex{115}; l->offset = FrameIndex{20};
    l->speed = 1.5f; l->gain = 0.8f; l->fadeIn = FrameIndex{10};
    const auto original = lab.mix();
    u64 made[2]{};
    AUREA_CHECK(lab.e.split_layer_voice(id, lab.dir, "Voz", "Música", made).ok());
    AUREA_CHECK(made[0] && made[1]);
    if (!made[0] || !made[1]) return;
    AUREA_CHECK_EQ(lab.comp()->layers().count(), 3u);
    AUREA_CHECK(lab.layer(id)->muted);
    AUREA_CHECK_EQ(lab.layer(made[0])->start.value, i64{15});
    AUREA_CHECK_NEAR(lab.layer(made[1])->speed, 1.5, 1e-6);
    AUREA_CHECK(lab.layer(made[0])->name == "Voz");
    const auto together = lab.mix();
    AUREA_CHECK_EQ(together.size(), original.size());
    AUREA_CHECK(si_sdr(original, together) > 50.0);   // as duas juntas = o som de antes
    AUREA_CHECK(lab.step(CommandType::Undo));
    AUREA_CHECK_EQ(lab.comp()->layers().count(), 1u);
    AUREA_CHECK(lab.mix() == original);
}

AUREA_TEST(AudioClean, LongSourceCleansOnlyTheUsedStretch) {
    Lab lab("longo");
    std::vector<f32> x(static_cast<usize>(kRate) * 2 * 11 * 60, 0.0f);   // 11 min
    std::vector<f32> piece = both(speech(20.0));
    mix_in(piece, both(noise(piece.size() / 2, 0.02f)));
    std::copy(piece.begin(), piece.end(), x.begin() + static_cast<std::ptrdiff_t>(kRate) * 2 * 300);
    const u64 id = lab.add(x);
    if (!id) return;
    Layer* l = lab.layer(id);
    l->offset = FrameIndex{300 * 30}; l->start = FrameIndex{0}; l->end = FrameIndex{20 * 30};
    lab.comp()->set_duration(FrameIndex{20 * 30});
    const auto original = lab.mix();
    AUREA_CHECK(lab.e.clean_layer_audio(id, 0.8f, 0.0f, lab.dir).ok());
    const Asset* a = lab.e.project()->asset(lab.layer(id)->cleanSound.asset);
    AUREA_CHECK(a && a->windowStartUs == 285'000'000);
    AUREA_CHECK(a && a->fileSizeBytes < 60ull * kRate * 4);
    const auto cleaned = lab.mix();
    AUREA_CHECK(si_sdr(original, cleaned) > 8.0);
    Engine::AudioCleanState state;
    lab.layer(id)->offset = FrameIndex{100 * 30};   // saiu do trecho: toca o original
    AUREA_CHECK(lab.e.audio_clean_state(id, state) && state.stale);
}
