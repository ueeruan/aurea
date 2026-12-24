// =============================================================================
//  Testes de mídia: cache de frames decodificados, DecodeScheduler (seek
//  coalescing, prefetch, descarte de intermediários) e playback.
// =============================================================================
#include "TestFramework.hpp"
#include "SyntheticVideo.hpp"

#include "aurea/core/Time.hpp"
#include "aurea/media/DecodedFrameCache.hpp"
#include "aurea/media/MediaDuration.hpp"
#include "aurea/media/ThumbnailService.hpp"
#include "aurea/media/VideoSource.hpp"
#include "aurea/playback/Playback.hpp"

#include <chrono>
#include <thread>

#if defined(AUREA_PLATFORM_ANDROID)
#include "MediaCodecSource.hpp"
#include <cstdlib>
#endif

using namespace aurea;
using namespace aurea::test;

namespace {

FrameRef frame_at(i64 ptsUs) {
    auto* f = new SyntheticFrame();
    f->ptsUs = ptsUs;
    f->width = 64;
    f->height = 36;
    f->format = PixelFormat::NV12;
    return FrameRef::adopt(f);
}

constexpr i64 kFrame = 33'333;

void wait_until(auto&& predicate, u32 timeoutMs = 3000) {
    const auto start = std::chrono::steady_clock::now();
    while (!predicate()) {
        if (std::chrono::steady_clock::now() - start > std::chrono::milliseconds(timeoutMs)) return;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

} // namespace

#include "VideoEpochProgress.inl"
#include "DecodedExclusivePruneTests.inl"
#include "PreviewPressurePruneTests.inl"

AUREA_TEST(VideoSource, TightCacheDoesNotDecodeAndSeekForever) {
    SyntheticConfig cfg;
    auto decoder = std::make_unique<SyntheticDecoder>(cfg);
    auto* raw = decoder.get();
    VideoSource source(std::move(decoder), MediaPriority::Preview);
    DecodedFrameCache::Config budget;
    budget.maxFrames = 1;
    source.cache().configure(budget);
    source.start();
    source.request({raw->pts_of(30), DecodeMode::Playback, 1, 1.f});
    AUREA_CHECK(source.wait_for(raw->pts_of(30), 3000));
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    AUREA_CHECK(raw->seeks.load() <= 1);
    AUREA_CHECK(raw->delivered.load() <= 5);
    const u32 buffered=raw->delivered.load();
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    AUREA_CHECK_EQ(raw->delivered.load(),buffered);
    source.request({raw->pts_of(31), DecodeMode::Playback, 1, 1.f});
    AUREA_CHECK(source.wait_for(raw->pts_of(31), 3000));
    source.stop();
}

AUREA_TEST(VideoSource, ReversePlaybackNeverShowsForwardPreroll) {
    for (u32 capacity : {1u, 7u}) {
        SyntheticConfig cfg;
        cfg.decodeCostUs = 2000;
        auto decoder = std::make_unique<SyntheticDecoder>(cfg);
        auto* raw = decoder.get();
        VideoSource source(std::move(decoder), MediaPriority::Preview);
        source.cache().configure({capacity, 192ull * 1024 * 1024});
        source.start();
        const i64 initial = raw->pts_of(90);
        source.request({initial, DecodeMode::Still, 0, 1.f});
        AUREA_CHECK(source.wait_for(initial, 3000));
        bool initialExact = false;
        AUREA_CHECK(source.frame_for(initial, &initialExact, -1));
        AUREA_CHECK(initialExact);
        // Reverse decode must still run forward from a preceding codec keyframe.
        // None of that preroll may be presented as if it were reverse playback.
        for (i64 index : {60LL, 40LL, 20LL, 0LL}) {
            const i64 target = raw->pts_of(index);
            source.request({target, DecodeMode::Playback, -1, 1.f});
            bool exact = false;
            u32 premature = 0, forwardSteps = 0;
            i64 previous = initial;
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
            while (!exact && std::chrono::steady_clock::now() < deadline) {
                const FrameRef shown = source.frame_for(target, &exact, -1);
                AUREA_CHECK(shown);
                if (shown) {
                    if (!exact && shown->ptsUs < target - source.frame_duration_us() / 2) ++premature;
                    if (shown->ptsUs > previous) ++forwardSteps;
                    previous = shown->ptsUs;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            std::printf("    reverse target=%lld premature=%u forward=%u\n", static_cast<long long>(target), premature, forwardSteps);
            AUREA_CHECK(exact);
            AUREA_CHECK_EQ(premature, 0u);
            AUREA_CHECK_EQ(forwardSteps, 0u);
        }
        source.stop();
    }
}

AUREA_TEST(DecodedFrameCache, ReverseFallbackPreservesVfrCoverage) {
    DecodedFrameCache cache;
    auto previous = frame_at(0); previous->durationUs = 100'000;
    auto later = frame_at(200'000); later->durationUs = 80'000;
    AUREA_CHECK(cache.insert(std::move(previous)));
    AUREA_CHECK(cache.insert(std::move(later)));
    bool exact = false;
    auto frame = cache.find(75'000, 16'667, &exact, true);
    AUREA_CHECK(frame && frame->ptsUs == 0 && exact);
    frame = cache.find(150'000, 16'667, &exact, true);
    AUREA_CHECK(frame && frame->ptsUs == 200'000 && !exact);
    frame = cache.find(300'000, 16'667, &exact, true);
    AUREA_CHECK(!frame && !exact);
    frame = cache.find(150'000, 16'667, &exact);
    AUREA_CHECK(frame && frame->ptsUs == 0 && !exact);
}

// 0.4.6: o decoder só adianta se o próximo quadro cabe sem jogar fora um que
// ainda está à frente do foco (perdido = seek ao keyframe quando pedido).
AUREA_TEST(DecodedFrameCache, RoomAheadStopsPrefetchBeforeDiscardingDecodedFrames) {
    DecodedFrameCache cache;
    const auto bytes = frame_at(0)->approx_bytes();
    cache.configure({3, bytes * 8, 3});
    cache.set_focus(0, 1);
    AUREA_CHECK(cache.room_ahead(-1));
    AUREA_CHECK(cache.insert(frame_at(0)));
    AUREA_CHECK(cache.insert(frame_at(kFrame)));
    AUREA_CHECK(cache.room_ahead(kFrame));
    AUREA_CHECK(cache.insert(frame_at(2 * kFrame)));
    // Cheio, tudo no foco ou adiante: o próximo seria recusado (ou despejaria
    // um quadro ainda por usar). Para de adiantar.
    AUREA_CHECK(!cache.room_ahead(2 * kFrame));
    // O foco andou: o quadro 0 ficou para trás e cede o lugar.
    cache.set_focus(kFrame, 1);
    AUREA_CHECK(cache.room_ahead(2 * kFrame));
    // Teto de bytes: mesmo com vaga na contagem, sem bytes não adianta.
    DecodedFrameCache tight;
    tight.configure({8, bytes * 2, 8});
    tight.set_focus(0, 1);
    AUREA_CHECK(tight.insert(frame_at(0)));
    AUREA_CHECK(tight.insert(frame_at(kFrame)));
    AUREA_CHECK(!tight.room_ahead(kFrame));
}

AUREA_TEST(DecodedFrameCache, TemporalSamplesBorrowBoundedSlotsAndReleaseThem) {
    DecodedFrameCache cache;
    const auto bytes = frame_at(0)->approx_bytes();
    cache.configure({1, bytes, 3});
    const i64 needed[] = {0, kFrame, 2 * kFrame, 3 * kFrame};
    cache.set_required_times(needed, 2, kFrame / 2);
    AUREA_CHECK(cache.insert(frame_at(needed[0])));
    AUREA_CHECK(cache.insert(frame_at(needed[1])));
    AUREA_CHECK_EQ(cache.stats().frames, 2u);
    AUREA_CHECK_EQ(cache.prefetch_capacity(), 0u);
    cache.set_required_times(needed, 4, kFrame / 2);
    AUREA_CHECK(cache.insert(frame_at(needed[2])));
    AUREA_CHECK(!cache.insert(frame_at(needed[3])));
    AUREA_CHECK_EQ(cache.stats().frames, 3u);
    cache.set_required_times(needed, 1, kFrame / 2);
    AUREA_CHECK_EQ(cache.stats().frames, 1u);
    AUREA_CHECK_EQ(cache.stats().bytes, bytes);
    AUREA_CHECK(cache.contains(0, kFrame / 2));
}

AUREA_TEST(VideoSource, ReverseDisplayBufferIsReleasedOnDirectionChangeAndSuspension) {
    SyntheticConfig cfg;
    VideoSource source(std::make_unique<SyntheticDecoder>(cfg), MediaPriority::Preview);
    for (int reset = 0; reset < 3; ++reset) {
        AUREA_CHECK(source.cache().insert(frame_at(200'000)));
        bool exact = false;
        AUREA_CHECK(source.frame_for(200'000, &exact, -1));
        source.cache().clear();
        auto held = source.frame_for(150'000, &exact, -1);
        AUREA_CHECK(held && held->ptsUs == 200'000 && !exact);
        if (reset == 0) source.request({150'000, DecodeMode::Playback, 1, 1.f});
        if (reset == 1) source.set_epoch(1);
        if (reset == 2) source.suspend();
        AUREA_CHECK(!source.frame_for(150'000, &exact, -1));
    }
}

#if defined(AUREA_PLATFORM_ANDROID)
AUREA_TEST(MediaCodecRemap, ForwardReturnAndReverseMatchStillFrames) {
    const char* path = std::getenv("AUREA_REMAP_MEDIA");
    if (!path) { std::printf("(set AUREA_REMAP_MEDIA to validate the production decoder) "); return; }
    android::MediaCodecFactory factory;
    factory.set_zero_copy(false); factory.set_software_only(true);
    Asset asset; asset.kind = AssetKind::Video; asset.sourcePath = path;
    const std::vector<i64> targets{0, 400'000, 900'000, 1'500'000, 1'200'000, 600'000, 0};
    auto checksum = [](const FrameRef& frame) {
        u64 hash = 14695981039346656037ull;
        if (!frame || !frame->planes[0]) return u64{0};
        for (u32 y = 0; y < frame->height; ++y) for (u32 x = 0; x < frame->width; ++x) {
            hash ^= frame->planes[0][static_cast<usize>(y) * frame->strides[0] + x];
            hash *= 1099511628211ull;
        }
        return hash;
    };
    std::vector<u64> hashes;
    std::vector<i64> timestamps;
    {
        auto decoder = factory.open_video(asset, MediaPriority::Preview);
        AUREA_CHECK(decoder != nullptr); if (!decoder) return;
        VideoSource source(std::move(decoder), MediaPriority::Preview);
        source.start();
        for (i64 target : targets) {
            source.request({target, DecodeMode::Still, 0, 1.f});
            AUREA_CHECK(source.wait_for(target, 3000));
            bool exact = false;
            const auto frame = source.frame_for(target, &exact);
            AUREA_CHECK(frame && exact); if (!frame) return;
            hashes.push_back(checksum(frame)); timestamps.push_back(frame->ptsUs);
        }
    }
    for (bool reverseAll : {false, true}) {
        auto decoder = factory.open_video(asset, MediaPriority::Preview);
        AUREA_CHECK(decoder != nullptr); if (!decoder) return;
        VideoSource source(std::move(decoder), MediaPriority::Preview);
        source.cache().configure({1, 192ull * 1024 * 1024});
        source.start();
        i64 lastPts = -1;
        for (usize step = 0; step < targets.size(); ++step) {
            const usize i = reverseAll ? targets.size() - 1 - step : step;
            const usize prev = step ? (reverseAll ? i + 1 : i - 1) : i;
            const i32 direction = targets[i] < targets[prev] ? -1 : 1;
            source.request({targets[i], DecodeMode::Playback, direction, 1.f});
            bool exact = false;
            u32 forwardSteps = 0;
            FrameRef shown;
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
            while (!exact && std::chrono::steady_clock::now() < deadline) {
                shown = source.frame_for(targets[i], &exact, direction);
                if (shown) {
                    if (step && direction < 0 && lastPts >= 0 && shown->ptsUs > lastPts) ++forwardSteps;
                    lastPts = shown->ptsUs;
                }
                if (!exact) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            AUREA_CHECK(exact && shown);
            AUREA_CHECK_EQ(forwardSteps, 0u);
            if (shown && exact) {
                AUREA_CHECK_EQ(shown->ptsUs, timestamps[i]);
                AUREA_CHECK_EQ(checksum(shown), hashes[i]);
            }
        }
    }
}
#endif

AUREA_TEST(VideoSource, SingleFrameBudgetPlaybackDoesNotSeekForEveryFrame) {
    for (int budgetKind = 0; budgetKind < 3; ++budgetKind) {
        SyntheticConfig cfg;
        auto decoder = std::make_unique<SyntheticDecoder>(cfg);
        auto* raw = decoder.get();
        MemoryManager memory;
        VideoSource source(std::move(decoder), MediaPriority::Preview);
        const u64 oneFrame = static_cast<u64>(cfg.width) * cfg.height * 3 / 2;
        if (budgetKind == 0) source.cache().configure({1, 192ull * 1024 * 1024});
        if (budgetKind == 1) source.cache().configure({7, oneFrame});
        if (budgetKind == 2) {
            memory.set_budget(MemoryClass::DecodedFrames, oneFrame);
            source.cache().attach(&memory);
        }
        source.start();
        for (i64 index = 30; index < 60; ++index) {
            source.request({raw->pts_of(index), DecodeMode::Playback, 1, 1.f});
            AUREA_CHECK(source.wait_for(raw->pts_of(index), 3000));
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        source.stop();
        std::printf("budget=%d seeks=%u decoded=%u ", budgetKind, raw->seeks.load(), raw->delivered.load());
        AUREA_CHECK(raw->seeks.load() <= 2);
        AUREA_CHECK(raw->delivered.load() <= 35);
    }
}

AUREA_TEST(DecodedFrameCache, KeepsDisplayFrameWhenSingleFrameExceedsBudget) {
    DecodedFrameCache cache;
    DecodedFrameCache::Config cfg;
    cfg.maxBytes = 1;
    cache.configure(cfg);
    (void)cache.insert(frame_at(0));
    AUREA_CHECK(cache.contains(0, 0));
}

AUREA_TEST(DecodedFrameCache, PresentationIntervalsResolveVariableFrameRate) {
    DecodedFrameCache cache;
    auto first = frame_at(0); first->durationUs = 500000;
    auto second = frame_at(500000); second->durationUs = 10000;
    auto third = frame_at(510000); third->durationUs = 90000;
    (void)cache.insert(first); (void)cache.insert(second); (void)cache.insert(third);
    for (i64 time : {i64{200000}, i64{499999}, i64{500000}, i64{509999}, i64{510000}, i64{599999}}) {
        bool exact = false;
        auto found = cache.find(time, 16667, &exact);
        const i64 expected = time < 500000 ? 0 : time < 510000 ? 500000 : 510000;
        AUREA_CHECK(found && exact && found->ptsUs == expected);
        AUREA_CHECK(cache.contains(time, 16667));
    }
    AUREA_CHECK(!cache.contains(600000, 16667));
    AUREA_CHECK_EQ(cache.contiguous_begin(250000, 33333), 0);
    AUREA_CHECK_EQ(cache.contiguous_end(250000, 33333), 600000 - 33333);
    DecodedFrameCache::Config budget; budget.maxFrames = 1;
    cache.set_focus(250000, 1);
    cache.configure(budget);
    AUREA_CHECK(cache.contains(250000, 16667));
}

AUREA_TEST(DecodedFrameCache, RequiredTemporalSamplesRespectDecoderLimitAndReleaseBudget) {
    MemoryManager memory;
    const auto bytes = frame_at(0)->approx_bytes();
    memory.set_budget(MemoryClass::DecodedFrames, bytes);
    DecodedFrameCache cache;
    cache.attach(&memory);
    cache.configure({3, bytes});
    const i64 needed[] = {0, 10 * kFrame, 20 * kFrame};
    cache.set_required_times(needed, 3, kFrame / 2);
    for (i64 time : needed) AUREA_CHECK(cache.insert(frame_at(time)));
    AUREA_CHECK_EQ(cache.stats().frames, 3u);
    AUREA_CHECK_EQ(memory.used(MemoryClass::DecodedFrames), 3 * bytes);
    AUREA_CHECK(!cache.insert(frame_at(5 * kFrame)));
    for (i64 time : needed) AUREA_CHECK(cache.contains(time, kFrame / 2));
    cache.set_required_times(needed, 1, kFrame / 2);
    AUREA_CHECK_EQ(cache.stats().frames, 1u);
    AUREA_CHECK_EQ(memory.used(MemoryClass::DecodedFrames), bytes);
    cache.clear();
    cache.configure({2, bytes});
    cache.set_required_times(needed, 3, kFrame / 2);
    AUREA_CHECK(cache.insert(frame_at(needed[0])));
    AUREA_CHECK(cache.insert(frame_at(needed[1])));
    AUREA_CHECK(!cache.insert(frame_at(needed[2])));
    AUREA_CHECK_EQ(cache.stats().frames, 2u);
    const auto version = cache.stats().version;
    AUREA_CHECK(cache.reclaim(MemoryManager::kReclaimAll) > 0);
    AUREA_CHECK(cache.stats().version > version);
    cache.clear();
    AUREA_CHECK_EQ(memory.used(MemoryClass::DecodedFrames), 0u);
}

AUREA_TEST(VideoSource, VariableRateSeekWaitsForPresentationInterval) {
    struct Decoder : VideoDecoderBackend {
        VideoStreamInfo stream{};
        usize index = 0;
        Decoder() { stream.fps = 30; stream.durationUs = 600000; stream.preciseFrameTiming = true; }
        const VideoStreamInfo& info() const noexcept override { return stream; }
        Status seek_to_keyframe(i64) noexcept override { index = 0; return OkStatus; }
        Status next_frame(i64 from, FrameRef& out, i64& pts, bool& eos) noexcept override {
            const i64 starts[] = {0, 500000, 510000, 600000};
            out.reset();
            if (index == 3) { pts = starts[2]; eos = true; return OkStatus; }
            pts = starts[index];
            auto frame = frame_at(pts);
            frame->durationUs = media::presentation_duration_us(pts, starts[index + 1], 33'333);
            eos = ++index == 3; // Some backends flag EOF with their final picture.
            if (pts >= from || frame->covers(from)) out = std::move(frame);
            return OkStatus;
        }
    };
    VideoSource source(std::make_unique<Decoder>(), MediaPriority::Export);
    source.start();
    // After the first request reaches EOF, clear the cache and request an
    // earlier timestamp covered by the same final picture.
    for (i64 time : {i64{575000}, i64{550000}, i64{200000}, i64{505000}, i64{499999}, i64{599999}}) {
        source.cache().clear();
        source.request({time, DecodeMode::Still, 0, 1});
        AUREA_CHECK(source.wait_for(time, 1500));
        bool exact = false;
        auto frame = source.frame_for(time, &exact);
        AUREA_CHECK(frame && exact && frame->covers(time));
    }
    source.stop();
}

AUREA_TEST(MediaManager, CodecStartupDoesNotBlockRenderOrStatus) {
    struct SlowFactory : VideoSourceFactory {
        std::atomic<bool> release{false};
        std::atomic<bool> entered{false};
        bool probe(const char*, MediaProbe&) override { return false; }
        std::unique_ptr<VideoDecoderBackend> open_video(const Asset&, MediaPriority) override {
            entered.store(true);
            while (!release.load()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            return std::make_unique<SyntheticDecoder>(SyntheticConfig{});
        }
    } factory;
    MediaManager manager;
    manager.set_factory(&factory);
    Asset asset;
    const auto start = std::chrono::steady_clock::now();
    auto* source = manager.source_for(LayerId{0, 1}, AssetId{0, 1}, asset, 1);
    const auto elapsed = std::chrono::steady_clock::now() - start;
    AUREA_CHECK(source == nullptr);
    AUREA_CHECK(elapsed < std::chrono::milliseconds(100));
    wait_until([&] { return factory.entered.load(); });
    (void)manager.stats(); // Must remain accessible while opening is blocked.
    factory.release.store(true);
    wait_until([&] { source = manager.source_for(LayerId{0, 1}, AssetId{0, 1}, asset, 2); return source != nullptr; });
    AUREA_CHECK(source != nullptr);
    manager.close_all();
}

AUREA_TEST(MediaManager, RetirementDoesNotBlockFramesAndShutdownDrainsEveryCodec) {
    struct Gate {
        std::atomic<bool> entered{false}, release{false};
        std::atomic<u32> opened{0}, destroyed{0}, ready{0};
        bool blockOpen = false;
        void wait() {
            entered.store(true);
            while (!release.load()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    };
    struct Decoder : VideoDecoderBackend {
        Gate& gate;
        SyntheticDecoder decoder{SyntheticConfig{}};
        explicit Decoder(Gate& g) : gate(g) {}
        ~Decoder() override { ++gate.destroyed; }
        const VideoStreamInfo& info() const noexcept override { return decoder.info(); }
        Status seek_to_keyframe(i64 us) noexcept override { return decoder.seek_to_keyframe(us); }
        Status next_frame(i64 from, FrameRef& out, i64& pts, bool& eos) noexcept override {
            if (!gate.blockOpen) gate.wait();
            return decoder.next_frame(from, out, pts, eos);
        }
    };
    struct Factory : VideoSourceFactory {
        Gate& gate;
        explicit Factory(Gate& g) : gate(g) {}
        bool probe(const char*, MediaProbe&) override { return false; }
        std::unique_ptr<VideoDecoderBackend> open_video(const Asset&, MediaPriority) override {
            ++gate.opened;
            if (gate.blockOpen) gate.wait();
            return std::make_unique<Decoder>(gate);
        }
    };
    for (bool opening : {true, false}) {
        Gate gate; gate.blockOpen = opening;
        Factory factory(gate);
        MediaManager manager;
        manager.set_factory(&factory);
        manager.set_ready_callback([](void* context) { ++static_cast<Gate*>(context)->ready; }, &gate);
        Asset asset;
        auto* source = manager.source_for(LayerId{0, 1}, AssetId{0, 1}, asset, 1);
        if (!opening) {
            wait_until([&] {
                source = manager.source_for(LayerId{0, 1}, AssetId{0, 1}, asset, 1);
                return source != nullptr;
            });
            AUREA_CHECK(source != nullptr);
            if (source) source->request({0, DecodeMode::Still, 0, 1});
        }
        wait_until([&] { return gate.entered.load(); });
        AUREA_CHECK(gate.entered.load());
        std::atomic<bool> returned{false};
        std::thread render([&] {
            if (opening) manager.collect(100, 1);
            else manager.close_layer(LayerId{0, 1});
            returned.store(true);
        });
        wait_until([&] { return returned.load(); }, 500);
        const bool responsive = returned.load();
        AUREA_CHECK(responsive);
        if (!responsive) gate.release.store(true); // Always allow cleanup on regression.
        render.join();
        AUREA_CHECK_EQ(manager.stats().sources, 0u);
        // Retirement must not become an unbounded queue of replacement codecs.
        if (responsive) {
            AUREA_CHECK(manager.source_for(LayerId{1, 1}, AssetId{0, 1}, asset, 101) == nullptr);
            AUREA_CHECK_EQ(gate.opened.load(), 1u);
        }
        std::atomic<bool> drained{false};
        std::thread shutdown([&] { manager.close_all(); drained.store(true); });
        wait_until([&] { return drained.load(); }, 30);
        if (responsive) AUREA_CHECK(!drained.load());
        gate.release.store(true);
        shutdown.join();
        AUREA_CHECK(drained.load());
        AUREA_CHECK_EQ(gate.destroyed.load(), 1u);
        AUREA_CHECK(gate.ready.load() > 0);
        // A closed manager can open the same layer again after the queue drains.
        wait_until([&] {
            source = manager.source_for(LayerId{0, 1}, AssetId{0, 1}, asset, 102);
            return source != nullptr;
        });
        AUREA_CHECK(source != nullptr);
        manager.close_all();
        AUREA_CHECK_EQ(gate.destroyed.load(), 2u);
    }
}

AUREA_TEST(MediaManager, ExportPreparationBoundsAndCancelsCodecRetirement) {
    struct Factory : VideoSourceFactory {
        std::atomic<bool> entered{false}, release{false};
        std::atomic<u32> destroyed{0};
        struct Decoder : VideoDecoderBackend {
            Factory& factory;
            SyntheticDecoder decoder{SyntheticConfig{}};
            explicit Decoder(Factory& f) : factory(f) {}
            ~Decoder() override { ++factory.destroyed; }
            const VideoStreamInfo& info() const noexcept override { return decoder.info(); }
            Status seek_to_keyframe(i64 us) noexcept override { return decoder.seek_to_keyframe(us); }
            Status next_frame(i64 from, FrameRef& out, i64& pts, bool& eos) noexcept override {
                return decoder.next_frame(from, out, pts, eos);
            }
        };
        bool probe(const char*, MediaProbe&) override { return false; }
        std::unique_ptr<VideoDecoderBackend> open_video(const Asset&, MediaPriority) override {
            entered.store(true);
            while (!release.load()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            return std::make_unique<Decoder>(*this);
        }
    };
    for (bool cancelDuringWait : {false, true}) {
        Factory factory;
        MediaManager manager; manager.set_factory(&factory);
        Asset asset;
        (void)manager.source_for(LayerId{0, 1}, AssetId{0, 1}, asset, 1);
        wait_until([&] { return factory.entered.load(); });
        AUREA_CHECK(factory.entered.load());
        std::atomic<bool> cancel{false}, returned{false};
        Status result;
        const auto started = std::chrono::steady_clock::now();
        std::thread prepare([&] {
            result = manager.release_preview_for_export(&cancel,
                cancelDuringWait ? 5'000'000'000ull : 60'000'000ull);
            returned.store(true);
        });
        wait_until([&] { return manager.live_sources() == 0; }, 500);
        AUREA_CHECK_EQ(manager.live_sources(), 0u);
        if (cancelDuringWait) cancel.store(true);
        wait_until([&] { return returned.load(); }, 500);
        const bool bounded = returned.load();
        AUREA_CHECK(bounded);
        AUREA_CHECK(std::chrono::steady_clock::now() - started < std::chrono::seconds(1));
        AUREA_CHECK_EQ(manager.stats().sources, 0u);
        if (!bounded) factory.release.store(true); // Never hang the regression suite.
        prepare.join();
        AUREA_CHECK_EQ(result.code(), cancelDuringWait ? Errc::Cancelled : Errc::Timeout);
        // Timed-out opening stays owned by retirement; shutdown cannot race the
        // factory or create replacement codec pressure while it is still alive.
        AUREA_CHECK_EQ(factory.destroyed.load(), 0u);
        AUREA_CHECK(manager.source_for(LayerId{1, 1}, AssetId{0, 1}, asset, 2) == nullptr);
        factory.release.store(true);
        manager.close_all();
        AUREA_CHECK_EQ(factory.destroyed.load(), 1u);
        cancel.store(false);
        AUREA_CHECK(manager.release_preview_for_export(&cancel, 60'000'000ull).ok());
    }
}

// =============================================================================
// DecodedFrameCache
// =============================================================================
AUREA_TEST(DecodedFrameCache, ExactAndNearestLookups) {
    DecodedFrameCache cache;
    DecodedFrameCache::Config cfg;
    cfg.maxFrames = 8;
    cache.configure(cfg);
    for (i64 i = 10; i < 15; ++i) (void)cache.insert(frame_at(i * kFrame));
    bool exact = false;
    FrameRef f = cache.find(12 * kFrame + 1000, kFrame / 2, &exact);
    AUREA_CHECK(f && exact && f->ptsUs == 12 * kFrame);
    // Sem o exato: o anterior mais próximo (o que um player mostraria).
    f = cache.find(20 * kFrame, kFrame / 2, &exact);
    AUREA_CHECK(f && !exact && f->ptsUs == 14 * kFrame);
    // Antes de tudo: o mais próximo de qualquer lado.
    f = cache.find(0, kFrame / 2, &exact);
    AUREA_CHECK(f && !exact && f->ptsUs == 10 * kFrame);
}

AUREA_TEST(DecodedFrameCache, PlayingForwardEvictsWhatIsBehind) {
    DecodedFrameCache cache;
    DecodedFrameCache::Config cfg;
    cfg.maxFrames = 4;
    cache.configure(cfg);
    cache.set_focus(10 * kFrame, +1);
    for (i64 i = 6; i <= 13; ++i) (void)cache.insert(frame_at(i * kFrame));
    AUREA_CHECK_EQ(cache.stats().frames, static_cast<u32>(4));
    // Ficam o playhead e o que está logo à frente.
    AUREA_CHECK(cache.contains(10 * kFrame, kFrame / 2));
    AUREA_CHECK(cache.contains(11 * kFrame, kFrame / 2));
    AUREA_CHECK(!cache.contains(6 * kFrame, kFrame / 2));
}

AUREA_TEST(DecodedFrameCache, ScrubbingBackKeepsWhatIsBehind) {
    DecodedFrameCache cache;
    DecodedFrameCache::Config cfg;
    cfg.maxFrames = 4;
    cache.configure(cfg);
    cache.set_focus(10 * kFrame, -1);
    for (i64 i = 7; i <= 14; ++i) (void)cache.insert(frame_at(i * kFrame));
    AUREA_CHECK(cache.contains(9 * kFrame, kFrame / 2));
    AUREA_CHECK(!cache.contains(14 * kFrame, kFrame / 2));
}

AUREA_TEST(DecodedFrameCache, AdvancingKeepsAllSixPrefetchedFrames) {
    DecodedFrameCache cache;DecodedFrameCache::Config cfg;cfg.maxFrames=7;cache.configure(cfg);
    cache.set_focus(0,+1);
    for(i64 i=0;i<=6;++i)AUREA_CHECK(cache.insert(frame_at(i*kFrame)));
    cache.set_focus(kFrame,+1);
    AUREA_CHECK(cache.insert(frame_at(7*kFrame)));
    for(i64 i=1;i<=7;++i)AUREA_CHECK(cache.contains(i*kFrame,kFrame/2));
    AUREA_CHECK(!cache.contains(0,kFrame/2));
}

AUREA_TEST(DecodedFrameCache, ByteBudgetIsRespected) {
    DecodedFrameCache cache;
    DecodedFrameCache::Config cfg;
    cfg.maxFrames = 100;
    cfg.maxBytes = frame_at(0)->approx_bytes() * 3;
    cache.configure(cfg);
    for (i64 i = 0; i < 10; ++i) (void)cache.insert(frame_at(i * kFrame));
    AUREA_CHECK(cache.stats().bytes <= cfg.maxBytes);
    AUREA_CHECK_EQ(cache.stats().frames, static_cast<u32>(3));
}

AUREA_TEST(DecodedFrameCache, FrameOutlivesEvictionWhileReferenced) {
    // O renderer segura o frame enquanto a GPU lê; o cache pode soltá-lo.
    DecodedFrameCache cache;
    DecodedFrameCache::Config cfg;
    cfg.maxFrames = 1;
    cache.configure(cfg);
    (void)cache.insert(frame_at(0));
    bool exact = false;
    FrameRef held = cache.find(0, kFrame / 2, &exact);
    (void)cache.insert(frame_at(kFrame));
    AUREA_CHECK(held && held->ptsUs == 0);   // ainda válido
}

AUREA_TEST(DecodedFrameCache, ContiguousEndFollowsTheRun) {
    DecodedFrameCache cache;
    DecodedFrameCache::Config cfg;
    cfg.maxFrames = 10;
    cache.configure(cfg);
    for (i64 i : {5, 6, 7, 9}) (void)cache.insert(frame_at(i * kFrame));
    AUREA_CHECK_EQ(cache.contiguous_end(5 * kFrame, kFrame), 7 * kFrame);
    AUREA_CHECK(cache.contiguous_end(8 * kFrame, kFrame) < 8 * kFrame);
}

// =============================================================================
// VideoSource (DecodeScheduler)
// =============================================================================
AUREA_TEST(VideoSource, StoppedSourceDoesNotReportMissingFrameAsReady) {
    VideoSource src(std::make_unique<SyntheticDecoder>(SyntheticConfig{}), MediaPriority::Preview);
    AUREA_CHECK(!src.wait_for(0, 10));
}

AUREA_TEST(VideoSource, RecoversTransientFailureWithoutAnotherRequest) {
    struct Decoder : VideoDecoderBackend {
        VideoStreamInfo stream{};
        Decoder() { stream.hardwareDecoder = true; std::strcpy(stream.decoderName, "hardware"); }
        std::atomic<u32> attempts{0};
        bool permanent = false;
        i64 target = 0;
        const VideoStreamInfo& info() const noexcept override { return stream; }
        Status seek_to_keyframe(i64 time) noexcept override { target = time; return OkStatus; }
        Status next_frame(i64, FrameRef& out, i64& pts, bool& eos) noexcept override {
            eos = false; pts = target;
            if (++attempts == 1 || permanent) return Status{Errc::Timeout, "injected transient failure"};
            stream.hardwareDecoder = false;
            std::strcpy(stream.decoderName, "software");
            out = frame_at(target); return OkStatus;
        }
    };
    for (bool permanent : {false, true}) {
        auto decoder = std::make_unique<Decoder>();
        auto* observed = decoder.get(); observed->permanent = permanent;
        VideoSource source(std::move(decoder), MediaPriority::Preview);
        const VideoStreamInfo initial = source.info();
        source.start();
        source.request({100000, DecodeMode::Still, 0, 1});
        const bool ready = source.wait_for(100000, 1500);
        AUREA_CHECK_EQ(ready, !permanent);
        if (permanent) {
            AUREA_CHECK_EQ(observed->attempts.load(), 3u);
            for (int i = 0; i < 20; ++i) source.request({100000, DecodeMode::Still, 0, 1});
            std::this_thread::sleep_for(std::chrono::milliseconds(150));
            AUREA_CHECK_EQ(observed->attempts.load(), 3u);
        } else {
            AUREA_CHECK_EQ(observed->attempts.load(), 2u);
            bool exact = false;
            auto frame = source.frame_for(100000, &exact);
            AUREA_CHECK(frame && exact && frame->ptsUs == 100000);
            const VideoStreamInfo recovered = source.info();
            AUREA_CHECK(initial.hardwareDecoder && std::strcmp(initial.decoderName, "hardware") == 0);
            AUREA_CHECK(!recovered.hardwareDecoder && std::strcmp(recovered.decoderName, "software") == 0);
        }
        source.stop();
    }
}

AUREA_TEST(VideoSource, StopWakesPendingWaitWithoutReportingSuccess) {
    VideoSource src(std::make_unique<SyntheticDecoder>(SyntheticConfig{}), MediaPriority::Preview);
    src.start();
    std::atomic<bool> entered{false}, done{false};
    bool ready = true;
    std::thread waiter([&] {
        entered.store(true);
        ready = src.wait_for(0, 1500);
        done.store(true);
    });
    wait_until([&] { return entered.load(); });
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    src.stop();
    wait_until([&] { return done.load(); }, 200);
    const bool woke = done.load();
    waiter.join();
    AUREA_CHECK(woke);
    AUREA_CHECK(!ready);
}

AUREA_TEST(VideoSource, BufferPressureRetainsPendingFrameWithoutSeekingAgain) {
    struct Decoder : VideoDecoderBackend {
        VideoStreamInfo stream{};
        std::atomic<u32> seeks{0}, attempts{0}, pressure{5};
        i64 cursor = 0;
        Decoder() { stream.fps = 30; stream.preciseFrameTiming = true; }
        const VideoStreamInfo& info() const noexcept override { return stream; }
        Status seek_to_keyframe(i64 t) noexcept override { ++seeks; cursor = t; return OkStatus; }
        Status next_frame(i64, FrameRef& out, i64& pts, bool& eos) noexcept override {
            out.reset(); eos = false; ++attempts;
            if (pressure.load() > 0) {
                --pressure;
                return Status{Errc::BudgetExceeded, "GPU still uses output buffers"};
            }
            pts = cursor; out = frame_at(cursor); out->durationUs = kFrame;
            cursor += kFrame;
            return OkStatus;
        }
    };
    auto decoder = std::make_unique<Decoder>();
    auto* observed = decoder.get();
    VideoSource source(std::move(decoder), MediaPriority::Preview);
    source.start();
    // Also exercise pressure before the first decoded output, far from time 0.
    const i64 start = 3'000'000;
    source.request({start, DecodeMode::Still, 0, 1});
    AUREA_CHECK(source.wait_for(start, 1500));
    AUREA_CHECK_EQ(observed->seeks.load(), 1u);
    AUREA_CHECK_EQ(observed->attempts.load(), 6u);
    observed->pressure.store(4);
    source.request({start + kFrame, DecodeMode::Still, 0, 1});
    AUREA_CHECK(source.wait_for(start + kFrame, 1500));
    bool exact = false;
    const auto frame = source.frame_for(start + kFrame, &exact);
    AUREA_CHECK(frame && exact && frame->ptsUs == start + kFrame);
    AUREA_CHECK_EQ(observed->seeks.load(), 1u);
    const auto settled = observed->attempts.load();
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    AUREA_CHECK_EQ(observed->attempts.load(), settled);
    source.stop();
}

AUREA_TEST(VideoSource, RestartRedecodesTheLastRequest) {
    VideoSource src(std::make_unique<SyntheticDecoder>(SyntheticConfig{}), MediaPriority::Preview);
    src.start();
    src.request({0, DecodeMode::Still, 0, 1.0f});
    AUREA_CHECK(src.wait_for(0, 1000));
    src.stop();
    src.start();
    src.request({0, DecodeMode::Still, 0, 1.0f});
    const bool ready = src.wait_for(0, 1000);
    src.stop();
    AUREA_CHECK(ready);
}

AUREA_TEST(VideoSource, SameRequestAfterCacheClearIsDecodedAgain) {
    VideoSource src(std::make_unique<SyntheticDecoder>(SyntheticConfig{}), MediaPriority::Preview);
    src.start();
    src.request({0, DecodeMode::Still, 0, 1.0f});
    AUREA_CHECK(src.wait_for(0, 1000));
    src.cache().clear();
    src.request({0, DecodeMode::Still, 0, 1.0f});
    const bool ready = src.wait_for(0, 1000);
    src.stop();
    AUREA_CHECK(ready);
}

AUREA_TEST(DecodedFrameCache, ReplacementReappliesByteBudget) {
    DecodedFrameCache cache;
    DecodedFrameCache::Config cfg;
    cfg.maxFrames = 10;
    cfg.maxBytes = frame_at(0)->approx_bytes() * 3;
    cache.configure(cfg);
    cache.set_focus(0, 0);
    (void)cache.insert(frame_at(0));
    (void)cache.insert(frame_at(kFrame));
    (void)cache.insert(frame_at(2 * kFrame));
    auto larger = frame_at(0);
    larger->width *= 2;
    (void)cache.insert(std::move(larger));
    AUREA_CHECK(cache.stats().bytes <= cfg.maxBytes);
    AUREA_CHECK(cache.contains(0, 0));
}

AUREA_TEST(DecodedFrameCache, PackedRgbFramesRespectTheirActualBudget) {
    DecodedFrameCache cache;
    DecodedFrameCache::Config cfg;
    cfg.maxFrames = 10;
    cfg.maxBytes = 64u * 36u * 4u * 2u;
    cache.configure(cfg);
    for (i64 i = 0; i < 3; ++i) {
        auto frame = frame_at(i * kFrame);
        frame->format = PixelFormat::RGBA8;
        (void)cache.insert(std::move(frame));
    }
    AUREA_CHECK_EQ(cache.stats().frames, 2u);
    AUREA_CHECK_EQ(cache.stats().bytes, cfg.maxBytes);
    auto half = frame_at(0);
    half->format = PixelFormat::RGBA16F;
    AUREA_CHECK_EQ(half->approx_bytes(), 64ull * 36ull * 8ull);
}

AUREA_TEST(DecodedFrameCache, OddYuvDimensionsIncludeRoundedChromaPlanes) {
    auto frame = frame_at(0);
    frame->width = 3;
    frame->height = 3;
    frame->format = PixelFormat::NV12;
    AUREA_CHECK_EQ(frame->approx_bytes(), 17ull);
    frame->format = PixelFormat::P010;
    AUREA_CHECK_EQ(frame->approx_bytes(), 34ull);
}

AUREA_TEST(VideoSource, StillRequestDeliversTheExactFrame) {
    SyntheticConfig cfg;
    auto dec = std::make_unique<SyntheticDecoder>(cfg);
    SyntheticDecoder* raw = dec.get();
    VideoSource src(std::move(dec), MediaPriority::Preview);
    src.start();
    const i64 target = raw->pts_of(47);
    src.request({target, DecodeMode::Still, 0, 1.0f});
    AUREA_CHECK(src.wait_for(target, 3000));
    bool exact = false;
    FrameRef f = src.frame_for(target, &exact);
    AUREA_CHECK(f && exact && f->ptsUs == target);
    // Um seek (keyframe 30) e os intermediários 30..46 descartados sem render.
    AUREA_CHECK_EQ(raw->seeks.load(), static_cast<u32>(1));
    AUREA_CHECK_EQ(raw->discarded.load(), static_cast<u32>(17));
    AUREA_CHECK_EQ(raw->delivered.load(), static_cast<u32>(1));
    src.stop();
}

AUREA_TEST(VideoSource, ScrubRequestsAreCoalesced) {
    // O dedo manda 1.0s, 1.1s, 1.2s, 1.3s, 1.4s rápido: só o último importa.
    SyntheticConfig cfg;
    cfg.decodeCostUs = 3000;   // decode "lento" para os pedidos se acumularem
    auto dec = std::make_unique<SyntheticDecoder>(cfg);
    SyntheticDecoder* raw = dec.get();
    VideoSource src(std::move(dec), MediaPriority::Preview);
    src.start();
    const i64 targets[] = {1'000'000, 1'100'000, 1'200'000, 1'300'000, 1'400'000};
    for (i64 t : targets) src.request({t, DecodeMode::Scrub, +1, 1.0f});
    const i64 last = raw->pts_of(raw->frame_of(1'400'000));
    AUREA_CHECK(src.wait_for(last, 4000));
    bool exact = false;
    FrameRef f = src.frame_for(1'400'000, &exact);
    AUREA_CHECK(f && exact);
    const VideoSource::Stats st = src.stats();
    // Nenhum dos alvos intermediários virou um seek próprio: todos estão à
    // frente e ao alcance do decoder, que só seguiu andando.
    AUREA_CHECK(raw->seeks.load() <= 2);
    AUREA_CHECK(st.coalesced + st.forwardRetargets >= 3);
    // Não se desperdiçou render entregando cada alvo velho.
    AUREA_CHECK(raw->delivered.load() <= 4);
    src.stop();
}

AUREA_TEST(VideoSource, JumpingBackCostsASeek) {
    SyntheticConfig cfg;
    auto dec = std::make_unique<SyntheticDecoder>(cfg);
    SyntheticDecoder* raw = dec.get();
    VideoSource src(std::move(dec), MediaPriority::Preview);
    src.start();
    const i64 a = raw->pts_of(200);
    src.request({a, DecodeMode::Still, 0, 1.0f});
    AUREA_CHECK(src.wait_for(a, 3000));
    const i64 b = raw->pts_of(40);
    src.request({b, DecodeMode::Scrub, -1, 1.0f});
    AUREA_CHECK(src.wait_for(b, 3000));
    AUREA_CHECK_EQ(raw->seeks.load(), static_cast<u32>(2));
    src.stop();
}

AUREA_TEST(VideoSource, NearForwardTargetReusesTheDecoderPosition) {
    SyntheticConfig cfg;
    auto dec = std::make_unique<SyntheticDecoder>(cfg);
    SyntheticDecoder* raw = dec.get();
    VideoSource src(std::move(dec), MediaPriority::Preview);
    src.start();
    const i64 a = raw->pts_of(10);
    src.request({a, DecodeMode::Still, 0, 1.0f});
    AUREA_CHECK(src.wait_for(a, 3000));
    const i64 b = raw->pts_of(20);   // à frente, dentro do GOP: anda, sem seek
    src.request({b, DecodeMode::Still, 0, 1.0f});
    AUREA_CHECK(src.wait_for(b, 3000));
    AUREA_CHECK_EQ(raw->seeks.load(), static_cast<u32>(1));
    src.stop();
}

AUREA_TEST(VideoSource, PlaybackPrefetchesCurrentNextAndNextPlusOne) {
    SyntheticConfig cfg;
    auto dec = std::make_unique<SyntheticDecoder>(cfg);
    SyntheticDecoder* raw = dec.get();
    VideoSource src(std::move(dec), MediaPriority::Preview);
    src.start();
    const i64 t = raw->pts_of(60);
    src.request({t, DecodeMode::Playback, +1, 1.0f});
    wait_until([&] { return src.cache().contains(raw->pts_of(62), kFrame / 2); });
    AUREA_CHECK(src.cache().contains(raw->pts_of(60), kFrame / 2));
    AUREA_CHECK(src.cache().contains(raw->pts_of(61), kFrame / 2));
    AUREA_CHECK(src.cache().contains(raw->pts_of(62), kFrame / 2));
    // 180 ms at 30 fps: six frames ahead plus the current one, then idle.
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    AUREA_CHECK(raw->delivered.load() <= 7);
    const u32 buffered = raw->delivered.load();
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    AUREA_CHECK_EQ(raw->delivered.load(), buffered);
    // O playhead avança: o prefetch acompanha.
    src.request({raw->pts_of(61), DecodeMode::Playback, +1, 1.0f});
    wait_until([&] { return src.cache().contains(raw->pts_of(63), kFrame / 2); });
    AUREA_CHECK(src.cache().contains(raw->pts_of(63), kFrame / 2));
    AUREA_CHECK_EQ(raw->seeks.load(), static_cast<u32>(1));
    src.stop();
}

AUREA_TEST(VideoSource, RequestPastTheEndShowsTheLastFrame) {
    SyntheticConfig cfg;
    cfg.frameCount = 40;
    auto dec = std::make_unique<SyntheticDecoder>(cfg);
    SyntheticDecoder* raw = dec.get();
    VideoSource src(std::move(dec), MediaPriority::Preview);
    src.start();
    src.request({raw->pts_of(39) + 10'000'000, DecodeMode::Still, 0, 1.0f});
    wait_until([&] { return src.cache().contains(raw->pts_of(39), kFrame / 2); });
    bool exact = false;
    FrameRef f = src.frame_for(raw->pts_of(39) + 10'000'000, &exact);
    AUREA_CHECK(f && f->ptsUs == raw->pts_of(39));
    src.stop();
}

AUREA_TEST(VideoSource, SuspendReleasesDecoderBuffers) {
    SyntheticConfig cfg;
    auto dec = std::make_unique<SyntheticDecoder>(cfg);
    SyntheticDecoder* raw = dec.get();
    VideoSource src(std::move(dec), MediaPriority::Preview);
    src.start();
    src.request({raw->pts_of(5), DecodeMode::Still, 0, 1.0f});
    AUREA_CHECK(src.wait_for(raw->pts_of(5), 3000));
    src.suspend();
    wait_until([&] { return src.cache().stats().frames == 0; });
    AUREA_CHECK_EQ(src.cache().stats().frames, static_cast<u32>(0));
    src.resume();
    AUREA_CHECK(src.wait_for(raw->pts_of(5), 3000));
    src.stop();
}

// =============================================================================
// Playback
// =============================================================================
AUREA_TEST(Playback, PlayAdvancesWithTheClockAndPauseHolds) {
    PlaybackController pc;
    pc.configure(30.0, FrameIndex{300});
    pc.play(0);
    AUREA_CHECK(pc.playing());
    AUREA_CHECK_EQ(pc.update(1'000'000'000ull).value, static_cast<i64>(30));
    pc.pause(1'000'000'000ull);
    AUREA_CHECK_EQ(pc.update(5'000'000'000ull).value, static_cast<i64>(30));
    pc.play(5'000'000'000ull);
    AUREA_CHECK_EQ(pc.update(5'500'000'000ull).value, static_cast<i64>(45));
}

AUREA_TEST(Playback, SpeedScalesTheClock) {
    PlaybackController pc;
    pc.configure(30.0, FrameIndex{1000});
    pc.set_speed(2.0f, 0);
    pc.play(0);
    AUREA_CHECK_EQ(pc.update(1'000'000'000ull).value, static_cast<i64>(60));
}

AUREA_TEST(Playback, StopsAtTheEndOrLoops) {
    PlaybackController pc;
    pc.configure(30.0, FrameIndex{30});
    pc.play(0);
    AUREA_CHECK_EQ(pc.update(2'000'000'000ull).value, static_cast<i64>(29));
    AUREA_CHECK(!pc.playing());
    pc.set_loop(true);
    pc.play(0);   // do fim, volta ao começo
    const u64 g = pc.generation();
    AUREA_CHECK_EQ(pc.update(1'500'000'000ull).value, static_cast<i64>(15));
    AUREA_CHECK(pc.playing());
    AUREA_CHECK(pc.generation() > g - 1);
}

AUREA_TEST(Playback, ScrubTracksDirectionAndResumesPlayback) {
    PlaybackController pc;
    pc.configure(30.0, FrameIndex{300});
    pc.play(0);
    pc.begin_scrub(100'000'000ull);
    AUREA_CHECK(pc.mode() == PlaybackMode::Scrubbing);
    pc.scrub(FrameIndex{50}, 110'000'000ull);
    AUREA_CHECK_EQ(pc.direction(), 1);
    pc.scrub(FrameIndex{40}, 120'000'000ull);
    AUREA_CHECK_EQ(pc.direction(), -1);
    AUREA_CHECK_EQ(pc.current().value, static_cast<i64>(40));
    pc.end_scrub(130'000'000ull);
    // Estava tocando antes do dedo: volta a tocar de onde o dedo soltou.
    AUREA_CHECK(pc.playing());
    AUREA_CHECK_EQ(pc.update(130'000'000ull + 1'000'000'000ull).value, static_cast<i64>(70));
}

AUREA_TEST(Playback, StepMovesExactlyOneFrameAndPauses) {
    PlaybackController pc;
    pc.configure(30.0, FrameIndex{300});
    pc.seek(FrameIndex{10}, 0);
    pc.step(1, 0);
    AUREA_CHECK_EQ(pc.current().value, static_cast<i64>(11));
    pc.step(-3, 0);
    AUREA_CHECK_EQ(pc.current().value, static_cast<i64>(8));
    pc.step(-100, 0);
    AUREA_CHECK_EQ(pc.current().value, static_cast<i64>(0));
}

AUREA_TEST(Playback, MasterClockDrivesTimeWhenAvailable) {
    struct FakeAudio final : MasterClock {
        bool on = false;
        i64 pos = 0;
        bool available() const noexcept override { return on; }
        i64 position_ns() const noexcept override { return pos; }
    } audio;
    PlaybackController pc;
    pc.configure(30.0, FrameIndex{300});
    pc.clock().set_master(&audio);
    pc.play(0);
    AUREA_CHECK_EQ(pc.update(1'000'000'000ull).value, static_cast<i64>(30));   // sem áudio: sistema
    audio.on = true;
    audio.pos = 2'000'000'000;
    AUREA_CHECK_EQ(pc.update(1'000'000'000ull).value, static_cast<i64>(60));   // o áudio manda
}

AUREA_TEST(FrameScheduler, CountsSkippedCompositionFrames) {
    FrameScheduler fs;
    fs.presented(FrameIndex{0}, true);
    fs.presented(FrameIndex{1}, true);
    fs.presented(FrameIndex{4}, true);   // 2 e 3 não apareceram
    fs.presented(FrameIndex{4}, true);   // repetir (display mais rápido que o vídeo) não é perda
    AUREA_CHECK_EQ(fs.dropped_total(), static_cast<u32>(2));
    fs.presented(FrameIndex{100}, false);   // seek parado não é perda
    AUREA_CHECK_EQ(fs.dropped_total(), static_cast<u32>(2));
}

// -----------------------------------------------------------------------------
// Miniaturas da timeline
// -----------------------------------------------------------------------------
AUREA_TEST(Thumbnail, ConvertsWithTheVideoMatrixAndKeepsAspect) {
    SyntheticConfig cfg;
    cfg.width = 64;
    cfg.height = 36;
    SyntheticDecoder dec(cfg);
    AUREA_CHECK(dec.seek_to_keyframe(0).ok());
    FrameRef f;
    i64 pts = 0;
    bool eos = false;
    AUREA_CHECK(dec.next_frame(-1, f, pts, eos).ok());
    AUREA_CHECK(static_cast<bool>(f));

    ThumbnailService::Image img;
    AUREA_CHECK(frame_to_thumbnail(*f.get(), 18, img));
    AUREA_CHECK_EQ(img.height, 18u);
    AUREA_CHECK_EQ(img.width, 32u);   // 16:9
    auto px = [&](u32 x, u32 y, u32 c) { return static_cast<int>(img.rgba[(static_cast<usize>(y) * img.width + x) * 4 + c]); };
    // Quadrantes: vermelho, verde, azul, branco (BT.709 limitado).
    AUREA_CHECK(px(4, 4, 0) > 240 && px(4, 4, 1) < 16 && px(4, 4, 2) < 16);
    AUREA_CHECK(px(28, 4, 1) > 240 && px(28, 4, 0) < 16 && px(28, 4, 2) < 16);
    AUREA_CHECK(px(4, 14, 2) > 240 && px(4, 14, 0) < 16 && px(4, 14, 1) < 16);
    AUREA_CHECK(px(28, 14, 0) > 240 && px(28, 14, 1) > 240 && px(28, 14, 2) > 240);
}

AUREA_TEST(Thumbnail, RejectsInvalidPlaneLayoutsAndUnboundedOutput) {
    const u8 y[4] = {16, 16, 16, 16}, uv[2] = {128, 128};
    DecodedFrame frame; frame.width = frame.height = 2; frame.planeCount = 2;
    frame.format = PixelFormat::NV12; frame.planes[0] = y; frame.planes[1] = uv;
    frame.strides[0] = frame.strides[1] = 2;
    ThumbnailService::Image image;
    AUREA_CHECK(frame_to_thumbnail(frame, 2, image));
    frame.strides[0] = 1;
    const bool rejectsBadLayout = !frame_to_thumbnail(frame, 2, image);
    AUREA_CHECK(rejectsBadLayout);
    if (!rejectsBadLayout) return; // Do not probe huge dimensions against a stale/unsafe binary.
    frame.strides[0] = 2; frame.strides[1] = 1; AUREA_CHECK(!frame_to_thumbnail(frame, 2, image));
    frame.strides[1] = 2; frame.cropLeft = 1; AUREA_CHECK(!frame_to_thumbnail(frame, 2, image));
    frame.cropLeft = 0; frame.visibleHeight = 3; AUREA_CHECK(!frame_to_thumbnail(frame, 2, image));
    frame.visibleHeight = 0; frame.format = PixelFormat::RGBA8; AUREA_CHECK(!frame_to_thumbnail(frame, 2, image));
    frame.format = PixelFormat::NV12; AUREA_CHECK(!frame_to_thumbnail(frame, 0xffffffffu, image));
    frame.width = 65536; frame.height = 1; frame.strides[0] = frame.strides[1] = 65536;
    AUREA_CHECK(!frame_to_thumbnail(frame, 256, image));
}

AUREA_TEST(Thumbnail, RotatedVideoIsUpright) {
    SyntheticConfig cfg;
    cfg.width = 64;
    cfg.height = 36;
    cfg.rotation = 90;
    SyntheticDecoder dec(cfg);
    AUREA_CHECK(dec.seek_to_keyframe(0).ok());
    FrameRef f;
    i64 pts = 0;
    bool eos = false;
    AUREA_CHECK(dec.next_frame(-1, f, pts, eos).ok());
    f->rotation = 90;
    ThumbnailService::Image img;
    AUREA_CHECK(frame_to_thumbnail(*f.get(), 32, img));
    AUREA_CHECK_EQ(img.width, 18u);   // retrato
    // Girado 90° no sentido horário: o canto superior DIREITO da exibição é o
    // superior ESQUERDO do quadro codificado (vermelho).
    const usize tr = (static_cast<usize>(2) * img.width + (img.width - 3)) * 4;
    AUREA_CHECK(img.rgba[tr] > 240 && img.rgba[tr + 1] < 16);
}

AUREA_TEST(Thumbnail, ServiceDecodesAsyncAndCaches) {
    SyntheticConfig cfg;
    SyntheticFactory factory(cfg);
    ThumbnailService svc;
    svc.set_factory(&factory);
    svc.start();
    Asset a;
    a.kind = AssetKind::Video;
    ThumbnailService::Image img;
    const u32 gen0 = svc.generation();
    AUREA_CHECK(!svc.video(7, a, 1'000'000, 24, img));   // primeiro pedido: fila
    const u64 t0 = monotonic_ns();
    while (svc.generation() == gen0 && monotonic_ns() - t0 < 2'000'000'000ull) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    AUREA_CHECK(svc.video(7, a, 1'000'000, 24, img));
    AUREA_CHECK_EQ(img.height, 24u);
    AUREA_CHECK(img.width > 0);
    // Mesmo balde de 250 ms: vem do cache, sem abrir decoder novo.
    AUREA_CHECK(svc.video(7, a, 1'100'000, 24, img));
    AUREA_CHECK_EQ(factory.opened.load(), 1u);
    svc.set_playback_active(true);
    const u32 pausedGeneration = svc.generation();
    AUREA_CHECK(svc.video(7, a, 1'100'000, 24, img));
    AUREA_CHECK(!svc.video(8, a, 1'000'000, 24, img));
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    AUREA_CHECK_EQ(svc.generation(), pausedGeneration);
    AUREA_CHECK_EQ(factory.opened.load(), 1u);
    svc.set_playback_active(false);
    const u64 resumeAt = monotonic_ns();
    while (svc.generation() == pausedGeneration && monotonic_ns() - resumeAt < 2'000'000'000ull)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    AUREA_CHECK(svc.video(8, a, 1'000'000, 24, img));
    AUREA_CHECK_EQ(factory.opened.load(), 2u);
    svc.stop();
}

namespace {
struct ThumbnailLifecycleFactory : VideoSourceFactory {
    std::atomic<bool> block{false}, entered{false}, release{false};
    std::atomic<u32> live{0}, peak{0}, opened{0}, attempts{0};
    struct Decoder : VideoDecoderBackend {
        ThumbnailLifecycleFactory& owner;
        SyntheticDecoder inner;
        Decoder(ThumbnailLifecycleFactory& o, SyntheticConfig cfg) : owner(o), inner(cfg) {
            const u32 count = ++owner.live;
            owner.peak.store(std::max(owner.peak.load(), count));
            ++owner.opened;
        }
        ~Decoder() override { --owner.live; }
        const VideoStreamInfo& info() const noexcept override { return inner.info(); }
        Status seek_to_keyframe(i64 us) noexcept override { return inner.seek_to_keyframe(us); }
        Status next_frame(i64 from, FrameRef& out, i64& pts, bool& eos) noexcept override {
            owner.entered.store(true);
            while (owner.block.load() && !owner.release.load()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            return inner.next_frame(from, out, pts, eos);
        }
    };
    bool probe(const char*, MediaProbe&) override { return false; }
    std::unique_ptr<VideoDecoderBackend> open_video(const Asset& asset, MediaPriority) override {
        ++attempts;
        if (asset.sourcePath == "missing") return {};
        SyntheticConfig cfg;
        cfg.width = asset.sourcePath == "portrait" ? 36 : 64;
        cfg.height = asset.sourcePath == "portrait" ? 64 : 36;
        return std::make_unique<Decoder>(*this, cfg);
    }
};
}

AUREA_TEST(Thumbnail, FullTrimAndClearDiscardInflightWorkAndRetireCodecs) {
    for (bool trim : {false, true}) {
        MemoryManager memory;
        ThumbnailLifecycleFactory factory;
        factory.block.store(true);
        ThumbnailService svc;
        svc.attach(&memory);
        svc.set_factory(&factory);
        svc.start();
        Asset asset;
        ThumbnailService::Image img;
        AUREA_CHECK(!svc.video(7, asset, 0, 24, img));
        wait_until([&] { return factory.entered.load(); });
        AUREA_CHECK(factory.entered.load());
        // These calls must return while the backend is still decoding.
        if (trim) (void)svc.reclaim(MemoryManager::kReclaimAll);
        else svc.clear();
        const u32 generation = svc.generation();
        factory.release.store(true);
        wait_until([&] { return factory.live.load() == 0; }, 1000);
        AUREA_CHECK_EQ(factory.live.load(), 0u); // No two-second idle wait after trim.
        AUREA_CHECK_EQ(svc.cached(), 0u);
        AUREA_CHECK_EQ(svc.cached_bytes(), 0u);
        AUREA_CHECK_EQ(memory.used(MemoryClass::Thumbnails), 0u);
        AUREA_CHECK_EQ(svc.generation(), generation);
        wait_until([&] { return svc.video(7, asset, 0, 24, img); });
        AUREA_CHECK_EQ(svc.cached(), 1u);
        AUREA_CHECK_EQ(factory.opened.load(), 2u);
        svc.clear();
        wait_until([&] { return factory.live.load() == 0; }, 1000);
        AUREA_CHECK_EQ(factory.live.load(), 0u);
        svc.stop();
    }
}

AUREA_TEST(Thumbnail, RelinkUsesNewSourceAndCodecAdmissionStaysBounded) {
    ThumbnailLifecycleFactory factory;
    ThumbnailService svc;
    svc.set_factory(&factory);
    svc.start();
    Asset asset;
    asset.sourcePath = "landscape";
    ThumbnailService::Image img;
    wait_until([&] { return svc.video(7, asset, 0, 24, img); });
    AUREA_CHECK(img.width > img.height);
    asset.sourcePath = "portrait";
    wait_until([&] { return svc.video(7, asset, 0, 24, img); });
    AUREA_CHECK(img.width < img.height);
    AUREA_CHECK_EQ(factory.opened.load(), 2u);
    asset.sourcePath = "missing";
    const u32 attempts = factory.attempts.load();
    AUREA_CHECK(!svc.video(8, asset, 0, 24, img));
    wait_until([&] { return factory.attempts.load() > attempts; });
    asset.sourcePath = "landscape";
    wait_until([&] { return svc.video(8, asset, 0, 24, img); });
    AUREA_CHECK(img.width > img.height);
    wait_until([&] { return svc.video(9, asset, 0, 24, img); });
    AUREA_CHECK_EQ(factory.opened.load(), 4u);
    AUREA_CHECK_EQ(factory.peak.load(), 2u);
    svc.stop();
    AUREA_CHECK_EQ(factory.live.load(), 0u);
}

AUREA_TEST(VideoSource, TemporalStillWindowReusesGopFramesThroughEnd) {
    SyntheticConfig cfg; cfg.frameCount = 63; cfg.gop = 63;
    auto decoder = std::make_unique<SyntheticDecoder>(cfg);
    auto* raw = decoder.get();
    VideoSource source(std::move(decoder), MediaPriority::Export);
    source.start();
    for (int base=0; base<63; ++base) {
        const i64 times[] = {raw->pts_of(base), raw->pts_of(std::min(base+3,62)), raw->pts_of(std::max(base-3,0))};
        source.cache().set_required_times(times,3,source.frame_duration_us()/2);
        for (i64 time : times) {
            DecodeRequest request{time, DecodeMode::Still, 0, 1};
            request.retainPreroll = true;
            source.request(request);
            AUREA_CHECK(source.wait_for(time,1500));
            bool exact=false; auto frame=source.frame_for(time,&exact);
            AUREA_CHECK(frame && exact && frame->ptsUs == time);
        }
        AUREA_CHECK(source.cache().stats().frames <= source.cache().config().maxFrames);
    }
    source.stop();
    std::printf("temporal GOP seeks=%u delivered=%u ",raw->seeks.load(),raw->delivered.load());
    AUREA_CHECK(raw->seeks.load() <= 2);
}

AUREA_TEST(VideoSource, PreciseShortIntervalsAdvanceWithoutNominalHalfFrameSeek) {
    struct Decoder : VideoDecoderBackend {
        VideoStreamInfo stream{}; int index=0; std::atomic<int> seeks{0};
        Decoder() { stream.fps=30; stream.durationUs=100000; stream.preciseFrameTiming=true; }
        const VideoStreamInfo& info() const noexcept override { return stream; }
        Status seek_to_keyframe(i64) noexcept override { index=0; ++seeks; return OkStatus; }
        Status next_frame(i64 from, FrameRef& out, i64& pts, bool& eos) noexcept override {
            pts=index*10000; eos=index==10; out.reset(); if(eos) return OkStatus;
            auto frame=frame_at(pts); frame->durationUs=10000; ++index;
            if(pts>=from || frame->covers(from)) out=std::move(frame);
            return OkStatus;
        }
    };
    auto decoder=std::make_unique<Decoder>(); auto* raw=decoder.get();
    VideoSource source(std::move(decoder),MediaPriority::Export); source.start();
    for(i64 time : {0,10000,20000,30000,40000,50000}) {
        source.request({time,DecodeMode::Still,0,1});
        AUREA_CHECK(source.wait_for(time,1500));
    }
    source.stop(); AUREA_CHECK_EQ(raw->seeks.load(),1);
}

AUREA_TEST(VideoSource, SeekEpochRejectsFramesFromOutstandingDecode) {
    SyntheticConfig config; config.decodeCostUs = 30000;
    auto decoder = std::make_unique<SyntheticDecoder>(config);
    VideoSource source(std::move(decoder),MediaPriority::Preview);
    source.start(); source.set_epoch(1);
    source.request(DecodeRequest{0,DecodeMode::Playback,1,1});
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    source.set_epoch(2);
    source.request(DecodeRequest{2000000,DecodeMode::Still,0,1});
    AUREA_CHECK(source.wait_for(2000000,3000));
    bool exact=false;
    (void)source.frame_for(0,&exact);
    AUREA_CHECK(!exact);
    (void)source.frame_for(2000000,&exact);
    AUREA_CHECK(exact);
    source.stop();
}

// Scrub: cada passo do dedo é um alvo novo do MESMO decode. Se cada passo
// trocasse a época, o decode em curso morria a cada evento de toque e nenhum
// quadro chegava enquanto o dedo andava (preview preto no scrub).
AUREA_TEST(Playback, ScrubStepsKeepTheMediaEpochSeekAndLoopChangeIt) {
    PlaybackController pc;
    pc.configure(30.0, FrameIndex{300});
    const u64 epoch = pc.media_epoch();
    const u64 generation = pc.generation();
    pc.begin_scrub(0);
    pc.scrub(FrameIndex{50}, 10'000'000ull);
    pc.scrub(FrameIndex{40}, 20'000'000ull);
    pc.scrub(FrameIndex{90}, 30'000'000ull);
    pc.end_scrub(40'000'000ull);
    AUREA_CHECK(pc.generation() != generation);   // o som ainda vê os saltos
    AUREA_CHECK_EQ(pc.media_epoch(), epoch);
    pc.seek(FrameIndex{10}, 50'000'000ull);
    AUREA_CHECK(pc.media_epoch() != epoch);
    const u64 afterSeek = pc.media_epoch();
    pc.set_loop(true);
    pc.play(0);
    (void)pc.update(20'000'000'000ull);   // passa do fim: dá a volta
    AUREA_CHECK(pc.media_epoch() != afterSeek);
}

// Seek/loop/marca: a época nova aborta o decode em curso, mas os quadros já
// decodificados continuam na tela (o mais próximo) até o alvo novo chegar.
AUREA_TEST(VideoSource, NewEpochKeepsDecodedFramesAsTheFallbackPicture) {
    SyntheticConfig config; config.decodeCostUs = 20000;
    VideoSource source(std::make_unique<SyntheticDecoder>(config), MediaPriority::Preview);
    source.start(); source.set_epoch(1);
    source.request(DecodeRequest{1000000, DecodeMode::Still, 0, 1});
    AUREA_CHECK(source.wait_for(1000000, 3000));
    source.set_epoch(2);
    bool exact = false;
    AUREA_CHECK(static_cast<bool>(source.frame_for(1000000, &exact)));
    AUREA_CHECK(exact);
    source.request(DecodeRequest{5000000, DecodeMode::Still, 0, 1});
    // O alvo novo ainda não saiu: a camada NÃO fica sem imagem.
    AUREA_CHECK(static_cast<bool>(source.frame_for(5000000, &exact)));
    AUREA_CHECK(source.wait_for(5000000, 3000));
    source.stop();
}

// Scrub com GOP longo: o keyframe do seek aparece na hora; o quadro exato
// chega depois, sem a tela esperar a decodificação inteira até o alvo.
AUREA_TEST(VideoSource, ScrubSeekShowsTheKeyframeBeforeTheExactFrame) {
    SyntheticConfig config; config.decodeCostUs = 25000; config.gop = 30;
    VideoSource source(std::make_unique<SyntheticDecoder>(config), MediaPriority::Preview);
    source.start(); source.set_epoch(1);
    const i64 target = 29 * 1000000 / 30;   // último quadro do GOP: ~29 decodes
    source.request(DecodeRequest{target, DecodeMode::Scrub, -1, 1});
    FrameRef shown;
    const auto t0 = std::chrono::steady_clock::now();
    while (!shown && std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(300)) {
        shown = source.frame_for(target, nullptr);
        if (!shown) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    AUREA_CHECK(static_cast<bool>(shown));
    if (shown) AUREA_CHECK(shown->ptsUs < target);   // o keyframe, antes do alvo
    AUREA_CHECK(source.wait_for(target, 5000));
    source.stop();
}

// 0.2.4 (C6): duração declarada falsa não vira horas de timeline.
AUREA_TEST(MediaDuration, DeclaredDurationFarBeyondTheLastSampleIsCut) {
    using aurea::media::reconcile_duration_us;
    constexpr i64 frame = 33'333;
    // Arquivo de 10 s que declara 4,8 h: vale a última amostra + 1 quadro.
    AUREA_CHECK_EQ(reconcile_duration_us(17'417'000'000, 9'966'667, frame), i64{10'000'000});
    // Arredondamento normal do contêiner (até 1 s ou 2 %) fica como declarado.
    AUREA_CHECK_EQ(reconcile_duration_us(10'500'000, 9'966'667, frame), i64{10'500'000});
    AUREA_CHECK_EQ(reconcile_duration_us(3'650'000'000, 3'600'000'000, frame), i64{3'650'000'000});
    // Sem duração declarada: a medida. Sem amostra lida: a declarada.
    AUREA_CHECK_EQ(reconcile_duration_us(0, 4'966'667, frame), i64{5'000'000});
    AUREA_CHECK_EQ(reconcile_duration_us(8'000'000, -1, frame), i64{8'000'000});
    AUREA_CHECK_EQ(reconcile_duration_us(-5, -1, frame), i64{0});
}

AUREA_TEST(MediaDuration, NextTimestampCoversRoundingAndVariableRateGaps) {
    DecodedFrameCache cache;
    cache.configure({4, 128 * 1024});
    const i64 pts[] = {33'333, 66'667, 400'000, 433'333};
    for (usize i = 0; i + 1 < std::size(pts); ++i) {
        auto frame = frame_at(pts[i]);
        frame->durationUs = media::presentation_duration_us(pts[i], pts[i + 1], 33'333);
        AUREA_CHECK(cache.insert(std::move(frame)));
        bool exact = false;
        const auto selected = cache.find(pts[i + 1] - 1, 16'667, &exact);
        AUREA_CHECK(exact && selected && selected->ptsUs == pts[i]);
        AUREA_CHECK(selected && !selected->covers(pts[i + 1]));
    }
    AUREA_CHECK_EQ(media::presentation_duration_us(400'000, 400'000, 0), i64{1});
    AUREA_CHECK_EQ(media::presentation_duration_us(400'000, 390'000, 33'333), i64{33'333});
}

// 0.3.6: MKV de 60 fps (carimbos em ms: 0, 17, 33, 50...) é 60 fps, não 58,8.
AUREA_TEST(MediaDuration, MillisecondTimestampsKeepTheRealFrameRate) {
    using aurea::media::frame_rate_from_sorted_times;
    std::vector<i64> mkv60, mp4_2997, vfr;
    for (i64 i = 0; i < 32; ++i) {
        mkv60.push_back((i * 1000 + 30) / 60 * 1000);                 // ms arredondado
        mp4_2997.push_back(i * 1001 * 1'000'000 / 30000);              // exato em µs
    }
    const f64 a = frame_rate_from_sorted_times(mkv60.data(), mkv60.size());
    const f64 b = frame_rate_from_sorted_times(mp4_2997.data(), mp4_2997.size());
    std::printf("    mkv 60 -> %.3f fps, mp4 29.97 -> %.3f fps\n", a, b);
    AUREA_CHECK(std::fabs(a - 60.0) < 0.1);
    AUREA_CHECK(std::fabs(b - 30000.0 / 1001.0) < 0.01);
    // Taxa variável (gravador de tela com pausas): a mediana, como antes.
    for (i64 t : {0, 33'333, 66'667, 100'000, 500'000, 533'333, 566'667}) vfr.push_back(t);
    AUREA_CHECK(std::fabs(frame_rate_from_sorted_times(vfr.data(), vfr.size()) - 30.0) < 0.1);
    AUREA_CHECK_EQ(frame_rate_from_sorted_times(vfr.data(), 2), 0.0);
}

// Reverso ao vivo com o relógio segurado (PresentationWatchdog, aquecimento do play): o trecho mira
// onde o alvo vai estar e, com ele parado, o quadro esperado nunca chegava.
AUREA_TEST(VideoSource, RealtimeReverseDeliversTheExactFrameWhenTheClockIsHeld) {
    for (const f32 speed : {1.f, 3.5f}) {
        SyntheticConfig cfg;
        cfg.gop = 150;
        cfg.frameCount = 1200;
        cfg.decodeCostUs = 2000; cfg.exactCost = true;
        auto decoder = std::make_unique<SyntheticDecoder>(cfg);
        auto* raw = decoder.get();
        VideoSource source(std::move(decoder), MediaPriority::Preview);
        source.start();
        for (const i64 frame : {800, 610, 433}) {   // do segundo em diante a fonte já sabe quanto um trecho custa
            DecodeRequest r{raw->pts_of(frame), DecodeMode::Playback, -1, speed};
            r.realtime = true;
            bool exact = false;
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
            while (!exact && std::chrono::steady_clock::now() < deadline) {   // como o render: o mesmo pedido a cada volta
                source.request(r);
                const FrameRef shown = source.frame_for(r.targetUs, &exact, -1);
                if (exact) AUREA_CHECK_EQ(shown->ptsUs, r.targetUs);
                std::this_thread::sleep_for(std::chrono::milliseconds(8));
            }
            AUREA_CHECK(exact);
        }
        source.stop();
    }
}

// 1.1.6: time remap de trás para frente (ou muito rápido) com GOP longo. Cada
// pedido novo abandonava o trecho em curso e a imagem congelava.
AUREA_TEST(VideoSource, RealtimeRemapKeepsMovingWithLongGop) {
    struct Case { i32 direction; f64 speed; };
    for (const Case c : {Case{-1, 1.0}, Case{-1, 3.5}, Case{1, 12.0}}) {
        SyntheticConfig cfg;
        cfg.gop = 150;
        cfg.frameCount = 1200;
        cfg.decodeCostUs = 2000; cfg.exactCost = true;
        auto decoder = std::make_unique<SyntheticDecoder>(cfg);
        auto* raw = decoder.get();
        VideoSource source(std::move(decoder), MediaPriority::Preview);
        source.start();
        const i64 start = raw->pts_of(c.direction < 0 ? 800 : 10);
        source.request({start, DecodeMode::Still, 0, 1.f});
        AUREA_CHECK(source.wait_for(start, 5000));
        u32 shownFrames = 0, wrongWay = 0;
        i64 previous = start;
        const auto t0 = std::chrono::steady_clock::now();
        for (;;) {   // como o render: um pedido e um quadro por volta
            const f64 elapsed = std::chrono::duration<f64, std::micro>(std::chrono::steady_clock::now() - t0).count();
            if (elapsed > 2'500'000) break;
            const i64 target = start + static_cast<i64>(elapsed * c.speed) * c.direction;
            DecodeRequest r{target, DecodeMode::Playback, c.direction, static_cast<f32>(c.speed)};
            r.realtime = true;
            source.request(r);
            const FrameRef shown = source.frame_for(target, nullptr, c.direction);
            if (shown && shown->ptsUs != previous) {
                if ((shown->ptsUs - previous) * c.direction < 0) ++wrongWay;
                previous = shown->ptsUs;
                ++shownFrames;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(8));
        }
        std::printf("    remap %+d x%.1f: %u imagens em 2,5 s, %u ao contrario, seeks=%u\n", c.direction, c.speed, shownFrames, wrongWay, raw->seeks.load());
        AUREA_CHECK(shownFrames >= (c.speed > 2.0 && c.direction < 0 ? 10u : 20u));
        AUREA_CHECK_EQ(wrongWay, 0u);
        source.stop();
    }
}
