// =============================================================================
//  Testes do motor de áudio: tempo exato, reamostragem, cache de blocos,
//  mixer (posição, fades, balanço, volume animado, mudo/solo/corte) e o
//  relógio mestre da reprodução.
// =============================================================================
#include "TestFramework.hpp"
#include "SyntheticVideo.hpp"

#include "aurea/Engine.hpp"
#include "aurea/audio/Audio.hpp"
#include "aurea/audio/PlanarOutput.hpp"
#include "aurea/audio/PresentationClock.hpp"
#include "aurea/core/Time.hpp"
#include "aurea/effects/EffectRegistry.hpp"
#include "aurea/project/Project.hpp"
#include "aurea/text/TextAnimator.hpp"
#include "aurea/timeline/Composition.hpp"

#include <array>
#include <chrono>
#include <cmath>
#include <limits>
#include <filesystem>
#include <thread>
#include <vector>

using namespace aurea;
using namespace aurea::test;

#include "AudioProgress.inl"

AUREA_TEST(Audio, PlanarOutputPreservesStereoAndBufferGuardsAcrossQuanta) {
    for (u32 frames : {1u, 128u, 256u, 511u, 1024u, 4096u}) {
        std::vector<f32> left(frames + 2, 999), right(frames + 2, 999);
        u32 cursor = 0;
        const auto source = [](void* ctx, f32* stereo, u32 count) {
            auto& at = *static_cast<u32*>(ctx);
            for (u32 i = 0; i < count; ++i, ++at) {
                stereo[2*i] = static_cast<f32>(at) * 0.0001f;
                stereo[2*i+1] = -static_cast<f32>(at) * 0.0002f;
            }
        };
        AUREA_CHECK(audio::render_planar_stereo(source, &cursor, left.data()+1, frames*sizeof(f32),
                                                right.data()+1, frames*sizeof(f32), frames));
        AUREA_CHECK_EQ(cursor, frames);
        for (u32 i=0; i<frames; ++i) {
            AUREA_CHECK_NEAR(left[i+1], i*0.0001f, 1e-7f);
            AUREA_CHECK_NEAR(right[i+1], -static_cast<f32>(i)*0.0002f, 1e-7f);
        }
        AUREA_CHECK_EQ(left.front(),999); AUREA_CHECK_EQ(left.back(),999);
        AUREA_CHECK_EQ(right.front(),999); AUREA_CHECK_EQ(right.back(),999);
        AUREA_CHECK(!audio::render_planar_stereo(nullptr,nullptr,left.data()+1,frames*sizeof(f32),right.data()+1,frames*sizeof(f32),frames));
        for (u32 i=0; i<frames; ++i) { AUREA_CHECK_EQ(left[i+1],0); AUREA_CHECK_EQ(right[i+1],0); }
        AUREA_CHECK(!audio::render_planar_stereo(source,&cursor,left.data()+1,frames*sizeof(f32),right.data()+1,frames*sizeof(f32),frames+1));
        AUREA_CHECK_EQ(cursor,frames);
        AUREA_CHECK_EQ(left.back(),999); AUREA_CHECK_EQ(right.back(),999);
    }
}

namespace {

constexpr f64 kTestPi = 3.14159265358979323846;

/// Mixer → cache síncrono (o mesmo caminho do export).
class FetchBlocks final : public audio::BlockSource {
public:
    explicit FetchBlocks(audio::AudioBlockCache& c) : cache_(c) {}
    const audio::AudioBlock* block(u64 asset, i64 b) override {
        auto p = cache_.fetch(asset, b);
        if (!p) return nullptr;
        held_.push_back(p);
        return p.get();
    }

private:
    audio::AudioBlockCache& cache_;
    std::vector<std::shared_ptr<const audio::AudioBlock>> held_;
};

SyntheticConfig audio_cfg(u32 rate, u32 channels = 2) {
    SyntheticConfig c;
    c.audioRate = rate;
    c.audioChannels = channels;
    c.audioFreq = 440.0;
    c.audioSeconds = 10.0;
    return c;
}

/// Saída de teste: o "alto-falante" está `latency` quadros atrás do que foi
/// puxado.
class FakeOutput final : public audio::AudioOutput {
public:
    Status open(audio::AudioRenderFn, void*) noexcept override { return OkStatus; }
    Status start() noexcept override { started = true; return OkStatus; }
    void stop() noexcept override { started = false; }
    void close() noexcept override {}
    bool presented(u64, i64& frames) noexcept override {
        if (!timestampAvailable) return false;
        frames = pulled - latency;
        return true;
    }
    u32 latency_frames() const noexcept override { return static_cast<u32>(latency); }
    i64 pulled = 0;
    i64 latency = 512;
    bool timestampAvailable = true;
    std::atomic<bool> started{false};
};

EngineConfig headless() {
    EngineConfig cfg;
    cfg.workerCount = 2;
    cfg.memoryBudgetBytes = 64ull * 1024 * 1024;
    cfg.disableAutosave = true;
    return cfg;
}

void wait_until(auto&& pred, u32 ms = 3000) {
    const auto t0 = std::chrono::steady_clock::now();
    while (!pred() && std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(ms)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

} // namespace

AUREA_TEST(Audio, PresentationClockProjectsDelayedHardwareAndRejectsStaleAnchors) {
    i64 audible = -1;
    const u64 now = 10'000'000'000ull;
    AUREA_CHECK(audio::presented_at(now, now + 180'000'000, 48'000, 48'512, audible));
    AUREA_CHECK_EQ(audible, 39'360);
    AUREA_CHECK(audio::presented_at(now, now - 180'000'000, 39'360, 48'512, audible));
    AUREA_CHECK_EQ(audible, 48'000);
    AUREA_CHECK(audio::presented_at(now, now - 180'000'000, 48'000, 48'512, audible));
    AUREA_CHECK_EQ(audible, 48'512);
    AUREA_CHECK(!audio::presented_at(now, now - 4'000'000'000ull, 48'000, 48'512, audible));
    AUREA_CHECK(!audio::presented_at(now, now, 48'513, 48'512, audible));
}

AUREA_TEST(Audio, TimeToSampleIsExactForIntegerAndNtscRates) {
    AUREA_CHECK_EQ(audio::frame_to_sample(30, 30.0), 48000);
    AUREA_CHECK_EQ(audio::frame_to_sample(1, 25.0), 1920);
    // NTSC em inteiros: nenhuma deriva, nem depois de uma hora.
    AUREA_CHECK_EQ(audio::frame_to_sample(30000, 30000.0 / 1001.0), 48048000);
    AUREA_CHECK_EQ(audio::frame_to_sample(24, 24000.0 / 1001.0), 48048);
    AUREA_CHECK_EQ(audio::frame_to_sample(60, 60000.0 / 1001.0), 48048);
    AUREA_CHECK_EQ(audio::frame_to_sample(107892, 29.97), 107892LL * 48000 * 1001 / 30000);
    AUREA_CHECK_EQ(audio::frame_to_sample(-1, 30.0), -1600);
    AUREA_CHECK_EQ(audio::ns_to_sample(1'000'000'000), 48000);
    AUREA_CHECK_EQ(audio::sample_to_ns(48000), 1'000'000'000);
    AUREA_CHECK_EQ(audio::ns_to_sample(audio::sample_to_ns(123457)), 123457);
}

AUREA_TEST(Audio, FrameSamplesHandleTinyInvalidRatesAndIntegerLimits) {
    constexpr i64 lo=std::numeric_limits<i64>::min(),hi=std::numeric_limits<i64>::max();
    for (f64 fps : {0.0,-1.0,std::numeric_limits<f64>::infinity(),std::numeric_limits<f64>::quiet_NaN()}) {
        AUREA_CHECK_EQ(audio::frame_to_sample(30,fps),48000);
        AUREA_CHECK_EQ(audio::frame_to_sample(-1,fps),-1600);
    }
    AUREA_CHECK_EQ(audio::frame_to_sample(1,.5),96000);
    AUREA_CHECK_EQ(audio::frame_to_sample(-1,.5),-96000);
    AUREA_CHECK_EQ(audio::frame_to_sample(1,1e-30),hi);
    AUREA_CHECK_EQ(audio::frame_to_sample(-1,1e-30),lo);
    AUREA_CHECK_EQ(audio::frame_to_sample(0,1e-30),0);
    AUREA_CHECK_EQ(audio::frame_to_sample(1,1e30),0);
    AUREA_CHECK_EQ(audio::frame_to_sample(-1,1e30),-1);
    for(f64 fps : {30.0,29.97,0.5}){
        AUREA_CHECK_EQ(audio::frame_to_sample(hi,fps),hi);
        AUREA_CHECK_EQ(audio::frame_to_sample(lo,fps),lo);
    }
    AUREA_CHECK_EQ(audio::frame_to_sample(-1,23),-2087);
    AUREA_CHECK_EQ(audio::frame_to_sample(-1,30000.0/1001),-1602);
}

AUREA_TEST(Audio, ResamplerIsCleanUpAndRejectsAliasesDown) {
    // 44,1 kHz → 48 kHz, senoide de 1 kHz: erro contra a senoide ideal.
    const u32 srcRate = 44100;
    std::vector<f32> src(static_cast<usize>(srcRate) * 2);
    for (u32 i = 0; i < srcRate; ++i) {
        const f32 v = static_cast<f32>(0.5 * std::sin(2.0 * kTestPi * 1000.0 * i / srcRate));
        src[2 * i] = v;
        src[2 * i + 1] = -v;
    }
    const f64 step = static_cast<f64>(srcRate) / 48000.0;
    std::vector<f32> out(24000 * 2);
    audio::resample_to_mix(src.data(), srcRate, 1000.0, step, out.data(), 24000);
    f64 maxErr = 0.0;
    for (u32 n = 0; n < 24000; ++n) {
        const f64 t = (1000.0 + n * step) / srcRate;
        const f64 want = 0.5 * std::sin(2.0 * kTestPi * 1000.0 * t);
        maxErr = std::max({maxErr, std::fabs(out[2 * n] - want), std::fabs(out[2 * n + 1] + want)});
    }
    std::printf("    reamostragem 44,1k->48k: erro maximo %.2e (%.1f dB)\n", maxErr, 20.0 * std::log10(maxErr / 0.5));
    AUREA_CHECK(maxErr < 0.5 * 1e-3);   // abaixo de −60 dB do sinal

    // 96 kHz → 48 kHz com um tom de 30 kHz (acima do novo Nyquist): tem de
    // sumir, não voltar como 18 kHz.
    const u32 hi = 96000;
    std::vector<f32> s2(static_cast<usize>(hi) * 2);
    for (u32 i = 0; i < hi; ++i) {
        const f32 v = static_cast<f32>(0.5 * std::sin(2.0 * kTestPi * 30000.0 * i / hi));
        s2[2 * i] = s2[2 * i + 1] = v;
    }
    std::vector<f32> o2(20000 * 2);
    audio::resample_to_mix(s2.data(), hi, 2000.0, 2.0, o2.data(), 20000);
    f64 rms = 0.0;
    for (f32 v : o2) rms += static_cast<f64>(v) * v;
    rms = std::sqrt(rms / o2.size());
    std::printf("    alias de 30 kHz em 96k->48k: %.1f dB\n", 20.0 * std::log10(rms / (0.5 / std::sqrt(2.0)) + 1e-12));
    AUREA_CHECK(rms < 0.5 / std::sqrt(2.0) * 1e-3);   // < −60 dB
}

AUREA_TEST(Audio, BlockCacheMatchesSourceAndReadsSequentiallyWithoutSeeks) {
    for (u32 rate : {48000u, 44100u}) {
        SyntheticFactory f(audio_cfg(rate));
        audio::AudioBlockCache cache(&f, 64ull << 20, false);
        cache.register_asset(7, audio::AudioAssetRef{"sintetico", 10 * 48000});
        for (i64 b = 0; b < 6; ++b) AUREA_CHECK(cache.fetch(7, b) != nullptr);
        AUREA_CHECK_EQ(cache.stats().seeks, 1u);   // só o primeiro posicionamento
        auto blk = cache.fetch(7, 3);
        f64 maxErr = 0.0;
        for (u32 n = 100; n < audio::kBlockFrames - 100; ++n) {
            const f64 t = static_cast<f64>(3 * audio::kBlockFrames + n) / 48000.0;
            maxErr = std::max(maxErr, static_cast<f64>(std::fabs(blk->pcm[2 * n] - synthetic_audio_value(audio_cfg(rate), 0, t))));
            maxErr = std::max(maxErr, static_cast<f64>(std::fabs(blk->pcm[2 * n + 1] - synthetic_audio_value(audio_cfg(rate), 1, t))));
        }
        std::printf("    bloco a %u Hz: erro maximo %.2e\n", rate, maxErr);
        AUREA_CHECK(maxErr < (rate == 48000 ? 1e-6 : 1e-3));
        // Salto para longe: um seek, e o conteúdo continua certo.
        AUREA_CHECK(cache.fetch(7, 15) != nullptr);
        AUREA_CHECK_EQ(cache.stats().seeks, 2u);
    }
    // Mono vira os dois lados iguais.
    SyntheticFactory fm(audio_cfg(48000, 1));
    audio::AudioBlockCache cm(&fm, 16ull << 20, false);
    cm.register_asset(1, audio::AudioAssetRef{"m", 10 * 48000});
    auto b = cm.fetch(1, 1);
    AUREA_CHECK(b && b->pcm[2 * 500] == b->pcm[2 * 500 + 1] && std::fabs(b->pcm[2 * 500]) > 0.0f);
}

AUREA_TEST(Audio, SparseAudioTimestampsOnlyPadTheRequestedWindow) {
    struct Decoder final : audio::AudioDecoderBackend {
        audio::AudioStreamInfo stream{};
        int packet = 0;
        Decoder() { stream.sampleRate = 48000; stream.channels = 2; }
        const audio::AudioStreamInfo& info() const noexcept override { return stream; }
        Status seek(i64) noexcept override { packet = 0; return OkStatus; }
        Status read(std::vector<f32>& out, i64& pts, bool& eos) noexcept override {
            pts = packet ? 1'000'000'000'000LL : 0;
            out.assign(1024 * 2, .25f);
            eos = ++packet == 2;
            return OkStatus;
        }
    };
    struct Factory final : VideoSourceFactory {
        bool probe(const char*, MediaProbe&) override { return false; }
        std::unique_ptr<VideoDecoderBackend> open_video(const Asset&, MediaPriority) override { return {}; }
        std::unique_ptr<audio::AudioDecoderBackend> open_audio(const char*) override { return std::make_unique<Decoder>(); }
    } factory;
    audio::AudioBlockCache cache(&factory, 1ull << 20, false);
    cache.register_asset(1, {"sparse", 480000});
    const auto start = std::chrono::steady_clock::now();
    auto first = cache.fetch(1, 0), next = cache.fetch(1, 1);
    AUREA_CHECK(first && next);
    if (first && next) {
        AUREA_CHECK_NEAR(first->pcm[200], .25f, 1e-6f);
        AUREA_CHECK_NEAR(first->pcm[3000], 0.0f, 1e-6f);
        for (f32 value : next->pcm) AUREA_CHECK_EQ(value, 0.0f);
    }
    AUREA_CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(1));
    AUREA_CHECK(!cache.fetch(1, std::numeric_limits<i64>::max()));
}

// 0.3.6 (MKV 2K60 com áudio ruim): Matroska grava o instante de cada pacote em
// milissegundos, e um bloco com "lacing" entrega vários pacotes com o MESMO
// instante. A janela tem de seguir a contagem de amostras: nada de silêncio
// inserido nem amostras cortadas a cada pacote (estalos contínuos).
AUREA_TEST(Audio, MatroskaMillisecondAndLacedTimestampsStayContiguous) {
    // A regra pura primeiro.
    AUREA_CHECK_EQ(audio::audio_chunk_tolerance(48000), 192);
    AUREA_CHECK_EQ(audio::audio_chunk_tolerance(100), 2);
    {
        const auto jitter = audio::audio_chunk_join(-16, 1024, 48000, true, false);
        AUREA_CHECK_EQ(jitter.gap, 0); AUREA_CHECK_EQ(jitter.skip, 0);
        const auto ahead = audio::audio_chunk_join(32, 1024, 48000, true, false);
        AUREA_CHECK_EQ(ahead.gap, 0); AUREA_CHECK_EQ(ahead.skip, 0);
        const auto hole = audio::audio_chunk_join(1024, 1024, 48000, true, false);
        AUREA_CHECK_EQ(hole.gap, 1024);
        const auto overlap = audio::audio_chunk_join(-600, 1024, 48000, true, false);
        AUREA_CHECK_EQ(overlap.skip, 600);
        const auto laced = audio::audio_chunk_join(-3072, 1024, 48000, true, true);
        AUREA_CHECK_EQ(laced.gap, 0); AUREA_CHECK_EQ(laced.skip, 0);
        // Primeiro trecho depois de um seek: a regra exata de sempre.
        const auto first = audio::audio_chunk_join(16, 1024, 48000, false, true);
        AUREA_CHECK_EQ(first.gap, 16);
    }
    struct Decoder final : audio::AudioDecoderBackend {
        audio::AudioStreamInfo stream{};
        bool laced = false;
        i64 packet = 0;
        explicit Decoder(bool l) : laced(l) { stream.sampleRate = 48000; stream.channels = 2; stream.durationUs = 10'000'000; }
        const audio::AudioStreamInfo& info() const noexcept override { return stream; }
        Status seek(i64 us) noexcept override {
            packet = std::max<i64>(0, us) * 48 / 1000 / 1024;
            if (laced) packet -= packet % 4;
            return OkStatus;
        }
        Status read(std::vector<f32>& out, i64& pts, bool& eos) noexcept override {
            // Instante do bloco (4 pacotes por bloco com lacing), em ms.
            const i64 first = (laced ? packet - packet % 4 : packet) * 1024;
            pts = (first * 1000 + 24000) / 48000 * 1000;
            out.resize(1024 * 2);
            for (i64 i = 0; i < 1024; ++i)
                out[2 * i] = out[2 * i + 1] = static_cast<f32>(0.5 * std::sin(2.0 * kTestPi * 440.0 * static_cast<f64>(packet * 1024 + i) / 48000.0));
            eos = ++packet * 1024 >= 48000 * 10;
            return OkStatus;
        }
    };
    struct Factory final : VideoSourceFactory {
        bool laced = false;
        bool probe(const char*, MediaProbe&) override { return false; }
        std::unique_ptr<VideoDecoderBackend> open_video(const Asset&, MediaPriority) override { return {}; }
        std::unique_ptr<audio::AudioDecoderBackend> open_audio(const char*) override { return std::make_unique<Decoder>(laced); }
    };
    for (bool laced : {false, true}) {
        Factory factory; factory.laced = laced;
        audio::AudioBlockCache cache(&factory, 16ull << 20, false);
        cache.register_asset(1, {"mkv", 10 * 48000});
        f64 maxErr = 0.0;
        for (i64 b = 0; b < 4; ++b) {
            const auto block = cache.fetch(1, b);
            AUREA_CHECK(block != nullptr);
            if (!block) continue;
            for (u32 n = b == 0 ? 64u : 0u; n < audio::kBlockFrames; ++n) {
                const f64 want = 0.5 * std::sin(2.0 * kTestPi * 440.0 * static_cast<f64>(b * audio::kBlockFrames + n) / 48000.0);
                maxErr = std::max(maxErr, std::fabs(static_cast<f64>(block->pcm[2 * n]) - want));
            }
        }
        std::printf("    matroska %s: erro maximo %.2e, seeks %llu\n", laced ? "com lacing" : "em ms", maxErr,
                    static_cast<unsigned long long>(cache.stats().seeks));
        AUREA_CHECK(maxErr < 1e-3);
        AUREA_CHECK_EQ(cache.stats().seeks, 1u);
    }
}

AUREA_TEST(Audio, DiskWaveformAccountsPyramidAndCanBeReclaimed) {
    SyntheticConfig cfg = audio_cfg(48000); cfg.audioSeconds = .1;
    SyntheticFactory factory(cfg);
    const auto dir = std::filesystem::temp_directory_path() /
        ("aurea-waveform-audit-" + std::to_string(monotonic_ns()));
    const audio::AudioAssetRef ref{"waveform-audit", 4800};
    {
        audio::WaveformCache cache(&factory); cache.set_disk_directory(dir.generic_string());
        cache.request(1, ref);
        wait_until([&] { return cache.progress(1) == 1.f; });
        AUREA_CHECK_EQ(cache.progress(1), 1.f);
    }
    const auto opens = factory.audioOpened;
    {
        audio::WaveformCache cache(&factory); cache.set_disk_directory(dir.generic_string());
        cache.request(1, ref);
        wait_until([&] { return cache.progress(1) == 1.f; });
        AUREA_CHECK_EQ(cache.progress(1), 1.f);
        AUREA_CHECK_EQ(factory.audioOpened, opens);
        AUREA_CHECK(cache.bytes() >= 20u + 10u + 5u + 3u + 2u + 1u);
        std::this_thread::sleep_for(std::chrono::milliseconds(2050));
        AUREA_CHECK(cache.reclaim(MemoryManager::kReclaimAll) > 0);
        AUREA_CHECK_EQ(cache.entry_count(), 0u);
        cache.request(2, {"invalid", std::numeric_limits<i64>::max()});
        AUREA_CHECK_EQ(cache.entry_count(), 0u);
    }
    std::error_code ec; std::filesystem::remove_all(dir, ec);
}

AUREA_TEST(Audio, OfflineMixPreservesMasteredPeaksAndRejectsFastPlaybackAliases) {
    struct Fixture final : audio::BlockSource {
        audio::AudioBlock samples;
        const audio::AudioBlock* block(u64, i64 index) override { return index == 0 ? &samples : nullptr; }
    } blocks;
    blocks.samples.pcm.resize(audio::kBlockFrames * 2);
    audio::AudioMixSnapshot snapshot;
    auto& clip = snapshot.clips.emplace_back();
    clip.asset = 1;
    clip.end = 512;
    clip.sourceLength = audio::kBlockFrames;
    snapshot.endSample = clip.end;
    for (u32 i = 0; i < audio::kBlockFrames; ++i) {
        blocks.samples.pcm[2 * i] = 0.98f;
        blocks.samples.pcm[2 * i + 1] = -0.94f;
    }
    std::array<f32, 1024> output{};
    auto mix_offline = [&] {
        audio::mix(snapshot, 0, 512, blocks, output.data(), nullptr, nullptr, true, audio::MixQuality::Offline);
    };
    mix_offline();
    AUREA_CHECK_EQ(output[0], 0.98f);
    AUREA_CHECK_EQ(output[1], -0.94f);

    for (u32 i = 0; i < audio::kBlockFrames; ++i) {
        const auto tone = static_cast<f32>(0.5 * std::sin(2.0 * kTestPi * i / 3.0));  // 16 kHz at 48 kHz
        blocks.samples.pcm[2 * i] = tone;
        blocks.samples.pcm[2 * i + 1] = -tone;
    }
    for (const f64 rate : {2.0, -2.0}) {
        clip.rate = rate;
        clip.sourceStartF = rate > 0 ? 256.0 : 1536.0;
        audio::mix(snapshot, 0, 512, blocks, output.data());
        AUREA_CHECK(std::abs(output[4]) > 0.1f);  // Unfiltered playback audibly folds the tone.
        mix_offline();
        for (f32 sample : output) AUREA_CHECK(std::abs(sample) < 0.004f);
    }
}

AUREA_TEST(Audio, MixerPlacesClipsWithEqualPowerFadesAndBalance) {
    const SyntheticConfig cfg = audio_cfg(48000);
    SyntheticFactory f(cfg);
    audio::AudioBlockCache cache(&f, 64ull << 20, false);
    cache.register_asset(9, audio::AudioAssetRef{"s", 10 * 48000});
    FetchBlocks blocks(cache);

    audio::AudioMixSnapshot snap;
    audio::AudioClip c;
    c.asset = 9;
    c.start = 48000;           // começa em 1 s
    c.end = 4 * 48000;
    c.sourceAt0 = 24000;       // a partir de 0,5 s da fonte
    c.sourceLength = 10 * 48000;
    c.fadeFrom = c.start;
    c.fadeTo = c.end;
    c.fadeIn = 24000;          // 0,5 s
    snap.clips.push_back(c);
    snap.endSample = 5 * 48000;

    std::vector<f32> out(2 * 48000);
    audio::MixStats st;
    audio::mix(snap, 0, 48000, blocks, out.data(), &st);
    f32 before = 0.0f;
    for (f32 v : out) before = std::max(before, std::fabs(v));
    AUREA_CHECK_EQ(before, 0.0f);          // antes do clipe: silêncio absoluto

    // No meio do fade de entrada: seno(π/4) = −3 dB.
    const i64 mid = c.start + 12000;
    audio::mix(snap, mid, 1, blocks, out.data());
    const f64 src = synthetic_audio_value(cfg, 0, (24000.0 + 12000.0) / 48000.0);
    AUREA_CHECK_NEAR(out[0], src * std::sin(kTestPi / 4.0), 1e-5);
    // Depois do fade: ganho 1, amostra exata da fonte (sem limitador: 0,5 < −1 dBFS).
    const i64 t = c.start + 48000;
    audio::mix(snap, t, 1, blocks, out.data());
    AUREA_CHECK_NEAR(out[0], synthetic_audio_value(cfg, 0, (24000.0 + 48000.0) / 48000.0), 1e-6);
    AUREA_CHECK_NEAR(out[1], synthetic_audio_value(cfg, 1, (24000.0 + 48000.0) / 48000.0), 1e-6);

    // Balanço todo à direita: o lado esquerdo zera, o direito fica inteiro.
    snap.clips[0].pan = 1.0f;
    audio::mix(snap, t, 1, blocks, out.data());
    AUREA_CHECK_EQ(out[0], 0.0f);
    AUREA_CHECK_NEAR(out[1], synthetic_audio_value(cfg, 1, (24000.0 + 48000.0) / 48000.0), 1e-6);

    // Dois clipes somados passando do teto: limitador suave, nunca > 1.
    snap.clips[0].pan = 0.0f;
    snap.clips[0].gain = 3.0f;
    audio::mix(snap, c.start + 24000, 48000, blocks, out.data());
    f32 peak = 0.0f;
    for (f32 v : out) peak = std::max(peak, std::fabs(v));
    AUREA_CHECK(peak <= 1.0f && peak > 0.95f);
}

AUREA_TEST(Audio, RegisteredEffectsReachAudioSnapshotAndUndo) {
    SyntheticFactory factory(audio_cfg(48000));
    EngineConfig config=headless(); config.mediaFactory=&factory;
    Engine e; AUREA_CHECK(e.initialize(config).ok());
    AUREA_CHECK(e.new_project(64,36,30,nullptr).ok());
    VideoImport vi; vi.sourcePath="s"; vi.displayName="s";
    auto id=e.import_video(vi); AUREA_CHECK(id.ok()); if(!id.ok()) return;
    const char* keys[]={"aurea.audio.reverb","aurea.audio.flanger","aurea.audio.echo"};
    for(u32 kind=0;kind<3;++kind) {
        Command cmd; cmd.type=CommandType::EffectAdd;
        cmd.effect_add.layer=LayerId::unpack(*id); cmd.effect_add.effectType=effect_type_id(keys[kind]);
        cmd.effect_add.index=kInvalidIndex;
        AUREA_CHECK(e.apply_command(cmd).ok());
    }
    auto snapshot=[&] {
        auto* comp=e.project()->timeline().composition(e.project()->timeline().current());
        return audio::build_snapshot(*comp,*e.project(),nullptr,nullptr,nullptr);
    };
    auto snap=snapshot();
    AUREA_CHECK_EQ(snap->clips.size(),static_cast<usize>(1));
    if(snap->clips.empty()) return;
    AUREA_CHECK_EQ(snap->clips[0].sends.size(),static_cast<usize>(3));
    if(snap->clips[0].sends.size()==3) for(u32 i=0;i<3;++i) {
        AUREA_CHECK_EQ(snap->clips[0].sends[i].kind,i);
        AUREA_CHECK_NEAR(snap->clips[0].sends[i].wet,.3f,1e-6);
        AUREA_CHECK_NEAR(snap->clips[0].sends[i].seconds,i==1?.003f:.12f,1e-6);
    }
    Command undo; undo.type=CommandType::Undo; AUREA_CHECK(e.apply_command(undo).ok());
    snap=snapshot(); AUREA_CHECK_EQ(snap->clips[0].sends.size(),static_cast<usize>(2));
}

AUREA_TEST(Audio, EffectSendsAreSeekableAndIndependentOfCallbackSize) {
    const SyntheticConfig cfg = audio_cfg(48000);
    SyntheticFactory factory(cfg);
    audio::AudioBlockCache cache(&factory, 64ull << 20, false);
    cache.register_asset(9, audio::AudioAssetRef{"s", 10 * 48000});
    FetchBlocks blocks(cache);
    audio::AudioMixSnapshot snap;
    audio::AudioClip c;
    c.asset=9; c.start=0; c.end=5*48000; c.sourceLength=10*48000;
    c.fadeFrom=0; c.fadeTo=c.end;
    snap.clips.push_back(c);
    std::vector<f32> dry(4096*2), whole(dry.size()), chunked(dry.size());
    audio::mix(snap,48000,4096,blocks,dry.data());
    for(u32 kind=0;kind<3;++kind) {
        snap.clips[0].sends={audio::AudioSend{kind,.4f,kind==1?.003f:.12f,.3f,.5f}};
        audio::mix(snap,48000,4096,blocks,whole.data());
        for(u32 at=0;at<4096;) {
            const u32 count=std::min(127u,4096-at);
            audio::mix(snap,48000+at,count,blocks,chunked.data()+at*2); at+=count;
        }
        f64 change=0;
        for(usize i=0;i<whole.size();++i) {
            AUREA_CHECK(std::isfinite(whole[i]));
            AUREA_CHECK_NEAR(whole[i],chunked[i],1e-7);
            change+=std::fabs(whole[i]-dry[i]);
        }
        AUREA_CHECK(change>1);
        snap.clips[0].sends[0].wet=0;
        audio::mix(snap,48000,4096,blocks,whole.data());
        for(usize i=0;i<whole.size();++i) AUREA_CHECK_NEAR(whole[i],dry[i],1e-7);
    }
}

AUREA_TEST(Audio, SnapshotFollowsTrimMuteSoloAndVolumeKeyframes) {
    SyntheticConfig cfg = audio_cfg(48000);
    SyntheticFactory f(cfg);
    EngineConfig ec = headless();
    ec.mediaFactory = &f;
    Engine e;
    AUREA_CHECK(e.initialize(ec).ok());
    AUREA_CHECK(e.new_project(64, 36, 30.0, nullptr).ok());
    VideoImport vi;
    vi.sourcePath = "s";
    vi.displayName = "s";
    auto id1 = e.import_video(vi);
    auto id2 = e.import_video(vi);
    AUREA_CHECK(id1.ok() && id2.ok());
    const Composition* comp = e.project()->timeline().composition(e.project()->timeline().current());

    auto snap = audio::build_snapshot(*comp, *e.project(), nullptr, nullptr, nullptr);
    AUREA_CHECK_EQ(snap->clips.size(), static_cast<usize>(2));

    // Corte do início: a layer começa em 1 s e o conteúdo em 0,5 s.
    Command r;
    r.type = CommandType::LayerSetTimeRange;
    r.layer_range.layer = LayerId::unpack(*id1);
    r.layer_range.start = FrameIndex{30};
    r.layer_range.end = FrameIndex{90};
    r.layer_range.offset = FrameIndex{15};
    r.layer_range.setOffset = 1;
    AUREA_CHECK(e.apply_command(r).ok());
    // Mudo na segunda.
    Command m;
    m.type = CommandType::AudioSetMuted;
    m.audio_flag.layer = LayerId::unpack(*id2);
    m.audio_flag.flag = true;
    AUREA_CHECK(e.apply_command(m).ok());
    snap = audio::build_snapshot(*comp, *e.project(), nullptr, nullptr, nullptr);
    AUREA_CHECK_EQ(snap->clips.size(), static_cast<usize>(1));
    AUREA_CHECK_EQ(snap->clips[0].start, 48000);
    AUREA_CHECK_EQ(snap->clips[0].end, 3 * 48000);
    AUREA_CHECK_EQ(snap->clips[0].sourceAt0, 24000);

    // Solo na segunda (desmutada): só ela toca.
    m.audio_flag.flag = false;
    AUREA_CHECK(e.apply_command(m).ok());
    Command so;
    so.type = CommandType::AudioSetSolo;
    so.audio_flag.layer = LayerId::unpack(*id2);
    so.audio_flag.flag = true;
    AUREA_CHECK(e.apply_command(so).ok());
    snap = audio::build_snapshot(*comp, *e.project(), nullptr, nullptr, nullptr);
    AUREA_CHECK_EQ(snap->clips.size(), static_cast<usize>(1));
    AUREA_CHECK_EQ(snap->clips[0].start, 0);

    // Volume animado 0 → 1 em 1 s: na metade, 0,5.
    for (auto [time, v] : {std::pair{0, 0.0f}, std::pair{30, 1.0f}}) {
        Command k;
        k.type = CommandType::KeyframeInsert;
        k.keyframe.track.layer = LayerId::unpack(*id2);
        k.keyframe.track.property = TrackProperty::AudioVolume;
        k.keyframe.track.effectIndex = kInvalidIndex;
        k.keyframe.track.effectParamIndex = 0;
        k.keyframe.time = FrameIndex{time};
        k.keyframe.value = v;
        AUREA_CHECK(e.apply_command(k).ok());
    }
    snap = audio::build_snapshot(*comp, *e.project(), nullptr, nullptr, nullptr);
    AUREA_CHECK(!snap->clips[0].volumeByFrame.empty());
    audio::AudioBlockCache cache(&f, 16ull << 20, false);
    cache.register_asset(snap->clips[0].asset, audio::AudioAssetRef{"s", 10 * 48000});
    FetchBlocks blocks(cache);
    std::vector<f32> out(2);
    audio::mix(*snap, 24000, 1, blocks, out.data());
    AUREA_CHECK_NEAR(out[0], 0.5 * synthetic_audio_value(cfg, 0, 0.5), 1e-4);

    // Volume parado pelo comando (sem keyframes em outra layer).
    Command vol;
    vol.type = CommandType::AudioSetVolume;
    vol.audio_gain.layer = LayerId::unpack(*id1);
    vol.audio_gain.gain = 0.25f;
    AUREA_CHECK(e.apply_command(vol).ok());
    so.audio_flag.flag = false;
    AUREA_CHECK(e.apply_command(so).ok());
    snap = audio::build_snapshot(*comp, *e.project(), nullptr, nullptr, nullptr);
    bool found = false;
    for (auto& c : snap->clips) found |= c.start == 48000 && std::fabs(c.volume - 0.25f) < 1e-6f;
    AUREA_CHECK(found);
    // Sair do solo devolve a outra camada: solo não grava "mudo" em ninguém.
    AUREA_CHECK_EQ(snap->clips.size(), static_cast<usize>(2));

    // Extrair o áudio: camada de áudio com o mesmo corte, vídeo mudo.
    auto ex = e.extract_audio(*id1);
    AUREA_CHECK(ex.ok());
    snap = audio::build_snapshot(*comp, *e.project(), nullptr, nullptr, nullptr);
    usize fromAudioLayer = 0;
    for (auto& c : snap->clips) fromAudioLayer += c.start == 48000 && c.sourceAt0 == 24000;
    AUREA_CHECK_EQ(fromAudioLayer, static_cast<usize>(1));   // o vídeo não toca mais em dobro
    e.shutdown();
}

AUREA_TEST(Audio, SnapshotReusesAudioSourcesAcrossFiveThousandCuts) {
    Project project;
    auto& timeline = project.timeline();
    const auto compId = timeline.create_composition("Audio cuts", 320, 180, 30.0);
    auto* comp = timeline.composition(compId);
    AUREA_CHECK(comp != nullptr);
    if (!comp) return;

    Asset source;
    source.kind = AssetKind::Audio;
    source.sourcePath = "first.wav";
    source.audio.channels = 2;
    source.audio.sampleRate = audio::kMixRate;
    source.audio.sampleCount = FrameIndex{audio::kMixRate};
    const auto first = project.add_asset(source);
    source.sourcePath = "second.wav";
    const auto second = project.add_asset(source);
    AUREA_CHECK(first.valid() && second.valid() && first != second);

    constexpr i64 cuts = 5000;
    comp->set_duration(FrameIndex{cuts});
    for (i64 frame = 0; frame < cuts; ++frame) {
        const auto id = comp->add_layer(LayerKind::Audio, "Cut");
        auto* layer = comp->layer(id);
        if (!layer) { AUREA_CHECK(layer != nullptr); return; }
        layer->source = frame % 2 == 0 ? first : second;
        layer->start = FrameIndex{frame};
        layer->end = FrameIndex{frame + 1};
    }
    struct ResolveState {
        std::filesystem::path directory;
        u32 calls = 0;
    } state{std::filesystem::path(__FILE__).parent_path()};
    const auto resolve = [](void* user, const std::string& stored) {
        auto& context = *static_cast<ResolveState*>(user);
        ++context.calls;
        return std::filesystem::weakly_canonical(context.directory / stored).string();
    };
    audio::AudioBlockCache cache(nullptr, 4ull << 20, false);
    const auto start = monotonic_ns();
    const auto snapshot = audio::build_snapshot(*comp, project, &cache, resolve, &state);
    const double elapsedMs = static_cast<double>(monotonic_ns() - start) / 1e6;
    std::printf("    audio snapshot: %zu cuts, %u path resolutions, %.2f ms\n",
                snapshot->clips.size(), state.calls, elapsedMs);
    AUREA_CHECK_EQ(snapshot->clips.size(), static_cast<usize>(cuts));
    AUREA_CHECK_EQ(state.calls, 2u);
    if (snapshot->clips.size() != static_cast<usize>(cuts)) return;
    AUREA_CHECK_EQ(snapshot->clips.front().asset, first.pack());
    AUREA_CHECK_EQ(snapshot->clips.back().asset, second.pack());
    AUREA_CHECK_EQ(snapshot->clips.back().end, audio::frame_to_sample(cuts, 30.0));

    state.calls = 0;
    const auto unchanged = audio::build_snapshot(*comp, project, &cache, resolve, &state);
    AUREA_CHECK_EQ(unchanged->revision, snapshot->revision);
    AUREA_CHECK_EQ(state.calls, 2u);

    project.asset(first)->sourcePath = "relinked.wav";
    state.calls = 0;
    const auto relinked = audio::build_snapshot(*comp, project, &cache, resolve, &state);
    AUREA_CHECK(relinked->revision != snapshot->revision);
    AUREA_CHECK_EQ(state.calls, 2u);
    AUREA_CHECK_EQ(relinked->clips.size(), snapshot->clips.size());
}

AUREA_TEST(Audio, ImportAudioCreatesAudioLayerSizedToTheSound) {
    SyntheticConfig cfg = audio_cfg(44100, 2);
    cfg.width = 0;   // arquivo só de áudio
    cfg.audioSeconds = 4.0;
    SyntheticFactory f(cfg);
    EngineConfig ec = headless();
    ec.mediaFactory = &f;
    Engine e;
    AUREA_CHECK(e.initialize(ec).ok());
    AUREA_CHECK(e.new_project(1920, 1080, 30.0, nullptr).ok());
    VideoImport vi;
    vi.sourcePath = "musica.m4a";
    vi.displayName = "musica";
    auto id = e.import_audio(vi);
    AUREA_CHECK(id.ok());
    const Composition* comp = e.project()->timeline().composition(e.project()->timeline().current());
    const Layer* l = comp->layer(LayerId::unpack(*id));
    AUREA_CHECK(l && l->kind == LayerKind::Audio);
    AUREA_CHECK_EQ(l->end.value, 120);
    AUREA_CHECK_EQ(comp->duration().value, 120);
    auto snap = audio::build_snapshot(*comp, *e.project(), nullptr, nullptr, nullptr);
    AUREA_CHECK_EQ(snap->clips.size(), static_cast<usize>(1));
    AUREA_CHECK_EQ(snap->clips[0].sourceLength, 4 * 48000);
    // Sem trilha de áudio: recusa com motivo, não cria camada vazia.
    SyntheticConfig nv;
    SyntheticFactory f2(nv);
    EngineConfig ec2 = headless();
    ec2.mediaFactory = &f2;
    Engine e2;
    AUREA_CHECK(e2.initialize(ec2).ok());
    AUREA_CHECK(e2.new_project(64, 36, 30.0, nullptr).ok());
    auto bad = e2.import_audio(vi);
    AUREA_CHECK(!bad.ok() && bad.status().code() == Errc::UnsupportedFormat);
    e2.shutdown();
    e.shutdown();
}

// 1.2.7 (Discord, "áudio com lag"): depois de um engasgo o mixer trabalha com mais folga.
AUREA_TEST(Audio, MixerKeepsALargerLeadAfterAnUnderrun) {
    const SyntheticConfig cfg = audio_cfg(48000);
    SyntheticFactory f(cfg);
    FakeOutput out;
    audio::AudioEngine eng;
    eng.initialize(&f, &out, 32ull << 20);
    auto snap = std::make_shared<audio::AudioMixSnapshot>();
    audio::AudioClip c;
    c.asset = 5;
    c.start = 0;
    c.end = 10 * 48000;
    c.sourceLength = 10 * 48000;
    c.fadeTo = c.end;
    snap->clips.push_back(c);
    snap->endSample = c.end;
    eng.cache()->register_asset(5, audio::AudioAssetRef{"s", 10 * 48000});
    for (i64 b = 0; b < 8; ++b) AUREA_CHECK(eng.cache()->fetch(5, b) != nullptr);
    eng.set_snapshot(snap);
    eng.play(0);
    wait_until([&] { return eng.stats().queuedMs >= 120; });
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    const u32 before = eng.stats().queuedMs;
    AUREA_CHECK(before >= 120 && before <= 140);

    std::vector<f32> buf(48000 * 2);
    eng.debug_render(buf.data(), 480);
    eng.debug_render(buf.data(), 48000);   // o alto-falante pede muito mais do que há na fila
    AUREA_CHECK(eng.stats().underruns >= 1u);
    wait_until([&] { return eng.stats().queuedMs >= before + 35; });
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    AUREA_CHECK(eng.stats().queuedMs >= before + 35);
    AUREA_CHECK(eng.stats().queuedMs <= 310);
    eng.stop();
    eng.shutdown();
}

AUREA_TEST(Audio, EngineClockFollowsTheSampleAtTheSpeaker) {
    const SyntheticConfig cfg = audio_cfg(48000);
    SyntheticFactory f(cfg);
    FakeOutput out;
    audio::AudioEngine eng;
    eng.initialize(&f, &out, 32ull << 20);
    auto snap = std::make_shared<audio::AudioMixSnapshot>();
    audio::AudioClip c;
    c.asset = 5;
    c.start = 0;
    c.end = 10 * 48000;
    c.sourceLength = 10 * 48000;
    c.fadeTo = c.end;
    snap->clips.push_back(c);
    snap->endSample = c.end;
    eng.cache()->register_asset(5, audio::AudioAssetRef{"s", 10 * 48000});
    for (i64 b = 3; b < 8; ++b) AUREA_CHECK(eng.cache()->fetch(5, b) != nullptr);
    eng.set_snapshot(snap);

    AUREA_CHECK(!eng.available());
    eng.play(2'000'000'000);
    wait_until([&] { return out.started.load(); });
    AUREA_CHECK(eng.available() && out.started);
    // Nada saiu ainda: o relógio espera no ponto de partida.
    AUREA_CHECK_EQ(eng.position_ns(), 2'000'000'000);
    wait_until([&] { return eng.stats().queuedMs >= 100; });

    std::vector<f32> buf(480 * 2);
    for (int i = 0; i < 10; ++i) {
        eng.debug_render(buf.data(), 480);
        out.pulled += 480;
        if (i == 0) {
            // A primeira amostra entregue é a de 2 s da fonte.
            AUREA_CHECK_NEAR(buf[0], synthetic_audio_value(cfg, 0, 2.0), 1e-6);
            AUREA_CHECK_NEAR(buf[2 * 100], synthetic_audio_value(cfg, 0, 2.0 + 100.0 / 48000.0), 1e-6);
        }
    }
    // 4800 puxados, 512 ainda no buffer da saída: soa a amostra 96000 + 4288.
    AUREA_CHECK_EQ(eng.position_ns(), audio::sample_to_ns(96000 + 4800 - 512));

    // Wireless output can have more queued audio than the entire first burst
    // of preview. A missing timestamp must use the device's measured delay.
    out.latency = 9600;
    AUREA_CHECK_EQ(eng.position_ns(), 2'000'000'000);
    out.timestampAvailable = false;
    AUREA_CHECK_EQ(eng.position_ns(), 2'000'000'000);
    out.timestampAvailable = true;
    out.latency = 512;

    // Visual edits rebuild identical snapshots. Keep the actual PCM contiguous
    // even though the speaker clock is behind the samples already delivered.
    for (u32 edit = 0; edit < 20; ++edit) {
        const i64 before = eng.position_ns();
        eng.set_snapshot(std::make_shared<audio::AudioMixSnapshot>(*snap), before);
        wait_until([&] { return eng.stats().queuedMs >= 100; });
        eng.debug_render(buf.data(), 480);
        const f64 sample = static_cast<f64>(96000 + 4800 + edit * 480 + 100);
        AUREA_CHECK_NEAR(buf[200], synthetic_audio_value(cfg, 0, sample / 48000.0), 1e-6);
        out.pulled += 480;
        AUREA_CHECK_EQ(eng.position_ns(), before + 10'000'000);
    }

    // Seek tocando: o que sobrou no anel é descartado sem lock; a primeira
    // amostra nova é a de 5 s.
    eng.play(5'000'000'000);
    // queuedMs may still include the old generation. Simulate the speaker
    // consuming callbacks until the first sample of the seek is delivered.
    const i64 latency = out.latency;
    out.latency = 0;
    wait_until([&] {
        eng.debug_render(buf.data(), 1);
        ++out.pulled;
        return eng.position_ns() > 5'000'000'000;
    });
    AUREA_CHECK_EQ(eng.position_ns(), audio::sample_to_ns(240001));
    AUREA_CHECK_NEAR(buf[0], synthetic_audio_value(cfg, 0, 5.0), 1e-6);
    out.latency = latency;
    wait_until([&] { return eng.stats().queuedMs >= 100; });
    eng.debug_render(buf.data(), 479);
    out.pulled += 479;
    AUREA_CHECK_EQ(eng.position_ns(), 5'000'000'000);   // ainda no buffer da saída
    for (int i = 0; i < 4; ++i) {
        // This fake callback consumes instantly; let the mixer replenish the
        // new generation instead of simulating a CPU-speed hardware callback.
        wait_until([&] { return eng.stats().queuedMs >= 100; });
        AUREA_CHECK(eng.stats().queuedMs >= 100);
        eng.debug_render(buf.data(), 480);
        out.pulled += 480;
    }
    AUREA_CHECK_EQ(eng.position_ns(), audio::sample_to_ns(240000 + 2400 - 512));
    AUREA_CHECK_EQ(eng.stats().underruns, 0u);

    eng.stop();
    wait_until([&] { return !out.started.load(); });
    AUREA_CHECK(!eng.available() && !out.started);
    eng.shutdown();
}

AUREA_TEST(Audio, WaveformPeaksAreComputedOnceAndServedAtAnyZoom) {
    SyntheticConfig cfg = audio_cfg(44100);
    cfg.audioSeconds = 6.0;
    SyntheticFactory f(cfg);
    audio::WaveformCache wf(&f);
    const u32 gen0 = wf.generation();
    wf.request(3, audio::AudioAssetRef{"s", 6 * 48000});
    wait_until([&] { return wf.progress(3) >= 1.0f; }, 5000);
    AUREA_CHECK_EQ(wf.progress(3), 1.0f);
    AUREA_CHECK(wf.generation() != gen0);
    // Som constante, sem batida: 45% da altura (255·0,45 ≈ 115), em qualquer zoom.
    std::vector<u8> fine(100), coarse(4);
    AUREA_CHECK(wf.query(3, 48000.0, 240.0, 100, fine.data()));
    AUREA_CHECK(wf.query(3, 96000.0, 48000.0, 4, coarse.data()));
    for (u8 v : fine) AUREA_CHECK(std::abs(static_cast<int>(v) - 115) <= 6);
    for (u8 v : coarse) AUREA_CHECK(std::abs(static_cast<int>(v) - 115) <= 6);
    // Além do fim da mídia: zero. Asset desconhecido: false.
    std::vector<u8> after(10);
    AUREA_CHECK(wf.query(3, 7.0 * 48000.0, 480.0, 10, after.data()));
    for (u8 v : after) AUREA_CHECK_EQ(v, 0);
    AUREA_CHECK(!wf.query(99, 0.0, 480.0, 10, after.data()));

    // Pela fachada: a camada de vídeo com som responde; sem som, 0 baldes.
    EngineConfig ec = headless();
    ec.mediaFactory = &f;
    Engine e;
    AUREA_CHECK(e.initialize(ec).ok());
    AUREA_CHECK(e.new_project(64, 36, 30.0, nullptr).ok());
    VideoImport vi;
    vi.sourcePath = "s";
    vi.displayName = "s";
    auto id = e.import_video(vi);
    AUREA_CHECK(id.ok());
    std::vector<u8> w(60);
    for (int i = 0; i < 400; ++i) {
        (void)e.query_waveform(*id, 30.0, 1.0, 60, w.data());
        if (w[59] > 0) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    AUREA_CHECK_EQ(e.query_waveform(*id, 30.0, 1.0, 60, w.data()), 60u);
    AUREA_CHECK(std::abs(static_cast<int>(w[10]) - 115) <= 6);
    e.shutdown();
}

AUREA_TEST(Audio, WaveformShowsTheBeats) {
    SyntheticConfig cfg = audio_cfg(48000);
    cfg.audioSeconds = 6.0; cfg.audioBpm = 120.0; cfg.audioBeatStart = 0.5;
    SyntheticFactory f(cfg);
    audio::WaveformCache wf(&f);
    wf.request(3, audio::AudioAssetRef{"s", 6 * 48000});
    wait_until([&] { return wf.progress(3) >= 1.0f; }, 5000);
    std::vector<u8> w(120);   // 50 ms por balde
    AUREA_CHECK(wf.query(3, 0.0, 2400.0, 120, w.data()));
    for (u32 beat = 20; beat + 10 <= 110; beat += 10) {
        const int hit = std::max(w[beat], w[beat + 1]), between = w[beat + 6];
        AUREA_CHECK(hit > 150);
        AUREA_CHECK(between * 2 < hit);
    }
}

AUREA_TEST(Audio, SilentVideoImportStaysSilentAfterReopen) {
    for (bool withAudio : {false, true}) {
        SyntheticConfig cfg;
        cfg.audioRate = withAudio ? 48000 : 0;
        SyntheticFactory factory(cfg);
        EngineConfig ec = headless();
        ec.mediaFactory = &factory;
        Engine engine;
        AUREA_CHECK(engine.initialize(ec).ok());
        AUREA_CHECK(engine.new_project(64, 36, 30.0, nullptr).ok());
        VideoImport input; input.sourcePath = "synthetic-video";
        auto imported = engine.import_video(input);
        AUREA_CHECK(imported.ok());
        if (!imported.ok()) { engine.shutdown(); continue; }
        const char* path = withAudio ? "import-with-audio.aurea" : "import-silent.aurea";
        for (int pass = 0; pass < 2; ++pass) {
            const Composition* comp = engine.project()->timeline().composition(engine.project()->timeline().current());
            const Layer* layer = comp->layer(LayerId::unpack(*imported));
            AUREA_CHECK(layer != nullptr);
            if (!layer) break;
            const Asset* asset = engine.project()->asset(layer->source);
            AUREA_CHECK(asset != nullptr);
            if (!asset) break;
            AUREA_CHECK_EQ(asset->has_audio(), withAudio);
            AUREA_CHECK_EQ(asset->audio.channels, withAudio ? 2u : 0u);
            auto snapshot = audio::build_snapshot(*comp, *engine.project(), nullptr, nullptr, nullptr);
            AUREA_CHECK_EQ(snapshot->clips.size(), withAudio ? usize{1} : usize{0});
            if (!withAudio) {
                u8 waveform[4]{};
                AUREA_CHECK_EQ(engine.query_waveform(*imported, 0, 1, 4, waveform), 0u);
                AUREA_CHECK(engine.extract_audio(*imported).status().code() == Errc::NotSupported);
            }
            if (pass == 0) {
                AUREA_CHECK(engine.save_project(path).ok());
                AUREA_CHECK(engine.load_project(path).ok());
            }
        }
        engine.shutdown();
    }
}

AUREA_TEST(Audio, CaptionsGroupBreakAndParse) {
    using text::CaptionWord;
    std::vector<CaptionWord> w = {
        {" Olá", 0.0, 0.3}, {"pessoal,", 0.3, 0.7}, {"hum", 0.8, 1.0}, {"hoje", 1.0, 1.3}, {"vamos", 1.3, 1.6},
        {"editar.", 1.6, 2.0}, {"Depois", 3.5, 3.8}, {"da", 3.8, 3.9}, {"pausa", 3.9, 4.3},
    };
    const auto clean = text::remove_filler_words(w);
    AUREA_CHECK_EQ(clean.size(), 8u);
    text::CaptionOptions o;
    o.maxWords = 3;
    auto g = text::group_captions(clean, o);
    // 0.2.5: "Olá pessoal," | "hoje vamos editar." (a vírgula e a pausa de
    // 0,3 s cortam melhor que o bloco cheio) | pausa de 1,5 s | "Depois da pausa"
    AUREA_CHECK_EQ(g.size(), 3u);
    AUREA_CHECK_EQ(g[0].text, std::string("Olá pessoal,"));
    o.maxChars = 12;
    AUREA_CHECK_EQ(text::group_captions(clean, o)[1].text, std::string("hoje vamos\neditar."));
    o.maxChars = 18;
    AUREA_CHECK_EQ(g[1].text, std::string("hoje vamos editar."));   // cabe em 18 caracteres
    AUREA_CHECK(std::fabs(g[2].start - 3.5) < 1e-9 && g[2].count == 3);
    o.uppercase = true;
    o.mode = 1;
    g = text::group_captions(clean, o);
    AUREA_CHECK_EQ(g.size(), 8u);
    AUREA_CHECK_EQ(g[0].text, std::string("OLÁ"));
    const auto srt = text::parse_srt("1\r\n00:00:01,000 --> 00:00:03,000\r\n<i>Bom dia</i> gente\r\n\r\n2\r\n00:00:04,500 --> 00:00:05,000\r\nFim\r\n");
    AUREA_CHECK_EQ(srt.size(), 4u);
    AUREA_CHECK(std::fabs(srt[0].start - 1.0) < 1e-9 && std::fabs(srt[2].end - 3.0) < 1e-9);
    AUREA_CHECK_EQ(srt[0].text, std::string("Bom"));
    AUREA_CHECK(std::fabs(srt[3].start - 4.5) < 1e-9);
}

AUREA_TEST(Audio, CaptionsBecomeTimedTextLayersWithHighlightUndoAndReopen) {
    SyntheticConfig cfg = audio_cfg(48000);
    cfg.audioSeconds = 6.0;
    SyntheticFactory f(cfg);
    EngineConfig ec = headless();
    ec.mediaFactory = &f;
    Engine e;
    AUREA_CHECK(e.initialize(ec).ok());
    AUREA_CHECK(e.new_project(1080, 1920, 30.0, nullptr).ok());
    VideoImport vi;
    vi.sourcePath = "s";
    vi.displayName = "s";
    auto vid = e.import_video(vi);
    AUREA_CHECK(vid.ok());
    AUREA_CHECK_EQ(e.layer_media_path(*vid), std::string("s"));
    // A camada começa no quadro 30 e pula o primeiro 0,5 s da mídia.
    Composition* comp = e.project()->timeline().composition(e.project()->timeline().current());
    Layer* v = comp->layer(LayerId::unpack(*vid));
    v->start = FrameIndex{30};
    v->end = FrameIndex{30 + 150};
    v->offset = FrameIndex{15};
    std::vector<text::CaptionWord> words = {{"um", 1.0, 1.4}, {"dois", 1.5, 1.9}, {"três", 2.0, 2.4}, {"quatro", 2.5, 3.0}};
    text::CaptionOptions o;
    o.maxWords = 2;
    o.style = 2;
    auto made = e.create_captions(*vid, words, o);
    AUREA_CHECK(made.ok() && *made == 2);
    AUREA_CHECK_EQ(e.caption_count(*vid), 2u);
    comp = e.project()->timeline().composition(e.project()->timeline().current());
    // UMA faixa de legendas: todos os blocos na mesma camada, na mesma linha.
    const Layer* c0 = nullptr;
    for (u32 i = 0; i < comp->order().size(); ++i) {
        const Layer* l = comp->layer(comp->order().at(i));
        if (l && l->kind == LayerKind::Text && !l->captions.empty()) c0 = l;
    }
    AUREA_CHECK(c0 != nullptr);
    if (c0) {
        std::printf("    faixa de legendas: %zu blocos, primeiro %lld..%lld, y %.0f, tamanho %.0f\n",
                    c0->captions.size(), static_cast<long long>(c0->captions[0].start),
                    static_cast<long long>(c0->captions[0].end), c0->transform.position.y, c0->text.size);
        AUREA_CHECK_EQ(c0->captions.size(), 2u);
        AUREA_CHECK_EQ(c0->captions[0].text, std::string("um dois"));
        // 1,0 s da mídia = quadro 30 da mídia = timeline 30 + (30 − 15) = 45.
        AUREA_CHECK_EQ(c0->captions[0].start, 45);
        AUREA_CHECK_EQ(c0->captions[0].end, 75);   // até a próxima legenda (2,0 s = timeline 75)
        AUREA_CHECK(std::fabs(c0->transform.position.y - static_cast<f32>(comp->height()) * 0.78f) < 1);
        AUREA_CHECK_EQ(c0->text.fontWeight, 900);
        // Cada palavra guarda o próprio tempo — é o que permite destacar a fala.
        AUREA_CHECK_EQ(c0->captions[0].words.size(), 2u);
        AUREA_CHECK_EQ(c0->captions[0].words[0].text, std::string("um"));
        AUREA_CHECK_EQ(c0->captions[0].words[0].start, 45);
        AUREA_CHECK_EQ(c0->captions[0].words[1].text, std::string("dois"));
        AUREA_CHECK_EQ(c0->captions[0].words[1].start, 60);
        // Destaque: exatamente o que o renderizador monta por bloco — animador
        // sobre os tempos das palavras do bloco ("um" no começo, "dois" depois).
        TextData styled = c0->text;
        TrackSet tracks = c0->tracks;
        std::vector<i64> starts;
        for (const auto& w : c0->captions[0].words) starts.push_back(w.start);
        text::apply_caption_animation(c0->captionOptions, styled, tracks, starts, c0->captions[0].end);
        AUREA_CHECK_EQ(styled.animators.size(), 1u);
        std::vector<text::GlyphUnits> units(7);
        for (u32 i = 0; i < 7; ++i) { units[i].charIndex = i; units[i].wordIndex = i < 3 ? 0 : 1; }
        std::vector<text::GlyphAnim> a0, a1;
        const f64 l0 = static_cast<f64>(c0->local_time(FrameIndex{46}).value), l1 = static_cast<f64>(c0->local_time(FrameIndex{61}).value);
        text::evaluate_text_animators(styled, tracks, l0, 30.0, units, 7, 2, 1, a0);
        text::evaluate_text_animators(styled, tracks, l1, 30.0, units, 7, 2, 1, a1);
        AUREA_CHECK(a0[0].fill.w > 0.99f && a0[5].fill.w < 0.01f);
        AUREA_CHECK(a1[0].fill.w < 0.01f && a1[5].fill.w > 0.99f);
    }
    // Gerar de novo substitui; desfazer volta; tirar remove.
    o.maxWords = 1;
    AUREA_CHECK(*e.create_captions(*vid, words, o) == 4);
    AUREA_CHECK_EQ(e.caption_count(*vid), 4u);
    Command u;
    u.type = CommandType::Undo;
    AUREA_CHECK(e.apply_command(u).ok());
    AUREA_CHECK_EQ(e.caption_count(*vid), 2u);
    // Salvar e reabrir: continuam ligadas à camada de origem.
    const std::string path = std::string(std::getenv("TEMP") ? std::getenv("TEMP") : ".") + "/aurea_teste_legendas.aurea";
    AUREA_CHECK(e.save_project(path.c_str()).ok());
    AUREA_CHECK(e.load_project(path.c_str()).ok());
    AUREA_CHECK_EQ(e.caption_count(*vid), 2u);
    AUREA_CHECK_EQ(e.remove_captions(*vid), 2u);
    AUREA_CHECK_EQ(e.caption_count(*vid), 0u);
    std::remove(path.c_str());
    e.shutdown();
}

// A decoder deliberately held at startup proves that a cache miss cannot
// consume timeline samples or masquerade as successfully queued audio.
AUREA_TEST(Audio, ColdPlaybackNeverPublishesMissingPcmAsSilence) {
    struct GatedFactory final : VideoSourceFactory {
        SyntheticConfig cfg = audio_cfg(48000);
        SyntheticFactory delegate{cfg};
        std::atomic<bool> entered{false}, release{false};
        bool probe(const char* p, MediaProbe& o) override { return delegate.probe(p, o); }
        std::unique_ptr<VideoDecoderBackend> open_video(const Asset& a, MediaPriority p) override {
            return delegate.open_video(a,p);
        }
        std::unique_ptr<audio::AudioDecoderBackend> open_audio(const char* p) override {
            entered.store(true);
            while (!release.load()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            return delegate.open_audio(p);
        }
    } factory;
    FakeOutput output;
    audio::AudioEngine engine;
    engine.initialize(&factory, &output, 8ull << 20);
    auto snapshot = std::make_shared<audio::AudioMixSnapshot>();
    audio::AudioClip clip;
    clip.asset = 7; clip.end = clip.sourceLength = clip.fadeTo = 480000;
    snapshot->clips.push_back(clip); snapshot->endSample = clip.end;
    engine.cache()->register_asset(7, {"cold", clip.end});
    engine.set_snapshot(snapshot);
    engine.play(0);
    wait_until([&] { return factory.entered.load(); });
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    AUREA_CHECK_EQ(engine.stats().queuedMs, 0u);
    std::vector<float> pcm(960);
    engine.debug_render(pcm.data(), 480); output.pulled += 480;
    AUREA_CHECK_EQ(engine.position_ns(), 0);
    // Seek while old decoding is outstanding: first NEW PCM must be at 2s.
    engine.play(2000000000);
    engine.debug_render(pcm.data(), 480); output.pulled += 480;
    factory.release.store(true);
    wait_until([&] { return engine.stats().queuedMs >= 100; });
    engine.debug_render(pcm.data(),480); output.pulled += 480;
    AUREA_CHECK_NEAR(pcm[200], synthetic_audio_value(factory.cfg,0,2.0+100.0/48000.0),1e-6);
    engine.shutdown();
}

AUREA_TEST(Audio, TransportRateKeepsAudioAndClockAtRequestedSpeed) {
    for (double rate : {0.5, 1.0, 2.0, 4.0}) {
        const auto config = audio_cfg(48000);
        SyntheticFactory factory(config);
        FakeOutput output; output.latency = 0;
        audio::AudioEngine engine; engine.initialize(&factory,&output,8ull<<20);
        auto snap = std::make_shared<audio::AudioMixSnapshot>();
        audio::AudioClip clip; clip.asset=1; clip.end=clip.sourceLength=clip.fadeTo=480000;
        snap->clips.push_back(clip); snap->endSample=clip.end;
        engine.cache()->register_asset(1,{"rate",clip.end});
        engine.set_snapshot(snap); engine.play(1000000000,rate);
        wait_until([&]{return engine.stats().queuedMs>=100;});
        std::vector<float> pcm(960);
        engine.debug_render(pcm.data(),480); output.pulled+=480;
        AUREA_CHECK_NEAR(pcm[200],synthetic_audio_value(config,0,1.0+100.0*rate/48000),0.001);
        AUREA_CHECK_EQ(engine.position_ns(),audio::sample_to_ns(48000+static_cast<i64>(480*rate)));
        engine.shutdown();
    }
}

// 1.1.6: "a mídia não pôde ser lida" no export de vídeos gravados no Android.
// O AMediaExtractor_seekTo falha quando não há amostra no ponto pedido nem
// depois (NuMediaExtractor::seekTo → ERROR_END_OF_STREAM): um bloco depois do
// fim REAL do áudio (metadado maior que o gravado) é silêncio, não erro. E o
// export (set_silence_unreadable) toca mudo o áudio que nenhum decoder abre,
// como o preview, contando os blocos para o aviso.
AUREA_TEST(Audio, SeekPastTrackEndIsSilenceAndExportSilencesUnreadableAudio) {
    struct ShortDecoder final : audio::AudioDecoderBackend {
        audio::AudioStreamInfo stream{};
        i64 pos = 0;
        const i64 kTotal = 48000;   // 1 s gravado
        ShortDecoder() { stream.sampleRate = 48000; stream.channels = 2; stream.durationUs = 2'000'000; }
        const audio::AudioStreamInfo& info() const noexcept override { return stream; }
        Status seek(i64 us) noexcept override {
            const i64 at = std::max<i64>(0, us) * 48 / 1000;
            if (at >= kTotal) return Status{Errc::DecodeFailed, "sem amostra depois do ponto"};
            pos = at - at % 1024;
            return OkStatus;
        }
        Status read(std::vector<f32>& out, i64& pts, bool& eos) noexcept override {
            out.clear();
            eos = pos >= kTotal;
            if (eos) return OkStatus;
            const i64 n = std::min<i64>(1024, kTotal - pos);
            out.assign(static_cast<usize>(n) * 2, 0.25f);
            pts = pos * 1'000'000 / 48000;
            pos += n;
            eos = pos >= kTotal;
            return OkStatus;
        }
    };
    struct Factory final : VideoSourceFactory {
        bool openable = true;
        bool probe(const char*, MediaProbe&) override { return false; }
        std::unique_ptr<VideoDecoderBackend> open_video(const Asset&, MediaPriority) override { return {}; }
        std::unique_ptr<audio::AudioDecoderBackend> open_audio(const char*) override {
            return openable ? std::make_unique<ShortDecoder>() : nullptr;
        }
    };
    Factory factory;
    audio::AudioBlockCache cache(&factory, 16ull << 20, false);
    cache.register_asset(1, {"curto", 2 * 48000});   // a sondagem disse 2 s
    const auto past = cache.fetch(1, 3);              // 1,5 s: depois do fim real
    AUREA_CHECK(past != nullptr);
    if (past) {
        bool silent = true;
        for (f32 v : past->pcm) silent = silent && v == 0.0f;
        AUREA_CHECK(silent);
    }
    const auto first = cache.fetch(1, 0);             // o começo continua soando
    AUREA_CHECK(first != nullptr);
    if (first) AUREA_CHECK_NEAR(first->pcm[2000], 0.25f, 0.01f);
    AUREA_CHECK_EQ(cache.stats().failures, 0u);

    Factory unreadable;
    unreadable.openable = false;
    audio::AudioBlockCache strict(&unreadable, 16ull << 20, false);
    strict.register_asset(1, {"ilegivel", 48000});
    AUREA_CHECK(strict.fetch(1, 0) == nullptr);       // fora do export: nulo, como antes
    audio::AudioBlockCache exporting(&unreadable, 16ull << 20, false);
    exporting.set_silence_unreadable(true);
    exporting.register_asset(1, {"ilegivel", 48000});
    for (i64 block = 0; block < 6; ++block) AUREA_CHECK(exporting.fetch(1, block) != nullptr);
    AUREA_CHECK_EQ(exporting.silenced_blocks(), 6u);
    // Depois de kSilenceAfterFailures falhas, não abre mais a cada bloco.
    AUREA_CHECK(exporting.stats().failures <= audio::AudioBlockCache::kSilenceAfterFailures);
}
