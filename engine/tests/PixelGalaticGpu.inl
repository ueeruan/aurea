AUREA_TEST(PixelGalatic, LongTrailsUseFourUniqueSourceFrames) {
    EffectRegistry registry;
    register_builtin_effects(registry);
    const auto type = effect_type_id("aurea.stylize.pixel_galatic");
    const auto* effect = registry.find(type);
    const auto* params = registry.params(type);
    AUREA_CHECK(effect && params);
    if (!effect || !params) return;

    std::vector<ParamValue> values;
    for (u32 i = 0; i < params->count(); ++i) values.push_back(params->at(i).defaultValue);
    EffectEval evaluation;
    evaluation.values = values.data();
    evaluation.count = static_cast<u32>(values.size());
    i32 offsets[kMaxTemporalNeighbors]{};
    values[0] = ParamValue::scalar(400);
    AUREA_CHECK_EQ(effect->temporal_neighbors(evaluation, offsets), 4u);
    AUREA_CHECK_EQ(offsets[0], -1);
    AUREA_CHECK(offsets[0] > offsets[1] && offsets[1] > offsets[2]);
    AUREA_CHECK_EQ(offsets[3], -400);
    values[0] = ParamValue::scalar(2);
    AUREA_CHECK_EQ(effect->temporal_neighbors(evaluation, offsets), 2u);
    AUREA_CHECK_EQ(offsets[0], -1);
    AUREA_CHECK_EQ(offsets[1], -2);
}

AUREA_TEST(PixelGalaticGpu, MotionLeavesDeterministicHistoryInPreviewAndExport) {
    AUREA_REQUIRE_GPU();
    Scene scene(96, 72, 30.0);
    SyntheticConfig cfg;
    cfg.width = 96;
    cfg.height = 72;
    cfg.frameCount = 120;
    cfg.pattern = SyntheticPattern::MovingSquare;
    const auto layer = scene.video(cfg, 48, 36);
    const auto firstSource = scene.render(FrameIndex{0});
    const auto source = scene.render(FrameIndex{26});
    auto& effect = scene.add_effect(layer, "aurea.stylize.pixel_galatic");
    const auto trails = render_with_temporal_neighbors(scene, FrameIndex{26}, true);
    AUREA_CHECK(max_diff(source, trails) > .1f);
    AUREA_CHECK(max_diff(firstSource, scene.render(FrameIndex{0})) < .01f);
    (void)scene.render(FrameIndex{80});
    AUREA_CHECK(max_diff(trails, render_with_temporal_neighbors(scene, FrameIndex{26}, true)) < .01f);
    AUREA_CHECK(max_diff(trails, render_with_temporal_neighbors(scene, FrameIndex{26})) < .02f);

    effect.params[16].constant = ParamValue::boolean(true);
    const auto mask = render_with_temporal_neighbors(scene, FrameIndex{26});
    f32 quietest = 1.f;
    f32 brightest = 0.f;
    f32 colorError = 0.f;
    for (usize i = 0; i < mask.px.size(); i += 4) {
        quietest = std::min(quietest, mask.px[i]);
        brightest = std::max(brightest, mask.px[i]);
        colorError = std::max(colorError, std::fabs(mask.px[i] - mask.px[i + 1]));
        colorError = std::max(colorError, std::fabs(mask.px[i] - mask.px[i + 2]));
    }
    AUREA_CHECK(quietest < .02f && brightest > .7f && colorError < .01f);
}

AUREA_TEST(PixelGalaticGpu, GrainRespectsDurationAndTheMotionOnlyToggle) {
    AUREA_REQUIRE_GPU();
    Scene scene(96, 72);
    const auto layer = scene.image(reference_image(96, 72), 48, 36);
    const auto source = scene.render(FrameIndex{2});
    auto& effect = scene.add_effect(layer, "aurea.stylize.pixel_galatic");
    effect.params[9].constant = ParamValue::scalar(70);
    effect.params[10].constant = ParamValue::scalar(5);
    AUREA_CHECK(max_diff(source, scene.render(FrameIndex{2})) < .01f);
    effect.params[12].constant = ParamValue::boolean(false);
    const auto grain = scene.render(FrameIndex{2});
    AUREA_CHECK(max_diff(grain, source) > .1f);
    AUREA_CHECK(max_diff(source, scene.render(FrameIndex{5})) < .01f);
    AUREA_CHECK(max_diff(grain, scene.render(FrameIndex{2})) < .01f);
}

#if defined(AUREA_HAS_FFMPEG) && AUREA_HAS_FFMPEG
#include "aurea/export/OfflineFrameRenderer.hpp"
#include "aurea/export/PortableVideoSource.hpp"

AUREA_TEST(PixelGalaticGpu, ColdExportSeeksIntoVariablePresentationIntervals) {
    AUREA_REQUIRE_GPU();
    class TightDecoder final : public VideoDecoderBackend {
    public:
        TightDecoder(std::unique_ptr<VideoDecoderBackend> decoder, std::atomic<bool>& longInterval)
            : decoder_(std::move(decoder)), longInterval_(longInterval) {}
        const VideoStreamInfo& info() const noexcept override { return decoder_->info(); }
        Status seek_to_keyframe(i64 us) noexcept override { return decoder_->seek_to_keyframe(us); }
        Status next_frame(i64 start, FrameRef& frame, i64& pts, bool& eos) noexcept override {
            const Status status = decoder_->next_frame(start, frame, pts, eos);
            if (frame && frame->durationUs > 200000) longInterval_.store(true, std::memory_order_relaxed);
            return status;
        }
        u32 max_live_frames() const noexcept override { return 5; } // two required cache entries
    private:
        std::unique_ptr<VideoDecoderBackend> decoder_;
        std::atomic<bool>& longInterval_;
    };
    class FixtureFactory final : public VideoSourceFactory {
    public:
        bool probe(const char*, MediaProbe&) override { return false; }
        std::unique_ptr<VideoDecoderBackend> open_video(const Asset&, MediaPriority) override {
            auto source = open_portable_video_source(AUREA_TEST_DATA_DIR "/preview-vfr.mp4");
            if (!source) return nullptr;
            return std::make_unique<TightDecoder>(std::move(source), longInterval);
        }
        std::atomic<bool> longInterval{false};
    } factory;

    constexpr u32 width = 160;
    constexpr u32 height = 90;
    Scene scene(width, height, 30.0);
    SyntheticConfig cfg;
    cfg.width = width;
    cfg.height = height;
    cfg.frameCount = 90;
    const auto layer = scene.video(cfg, 80, 45);
    auto& effect = scene.add_effect(layer, "aurea.stylize.pixel_galatic");
    effect.params[0].constant = ParamValue::scalar(29);

    auto& rig = gpu();
    OfflineFrameRenderer exporter;
    const Status init = exporter.initialize(rig.backend, rig.effects, &factory, nullptr, 64ull << 20, 8'000'000'000ull);
    AUREA_CHECK_MSG(init.ok(), init.message().data());
    if (!init.ok()) return;
    exporter.require_complete_video_frames();
    RenderSettings settings;
    const OffscreenTarget output{rig.target(width, height), width, height};
    auto render = [&] {
        u64 submitted = 0;
        const Status status = exporter.render(scene.project, scene.project.timeline().root(), FrameIndex{54},
                                              output, &Scene::lookup, &scene, settings, submitted);
        AUREA_CHECK_MSG(status.ok(), status.message().data());
        FloatImage image;
        if (!status.ok()) return image;
        rig.backend.wait_idle();
        std::vector<u16> pixels(static_cast<usize>(width) * height * 4);
        AUREA_CHECK(rig.backend.read_texture(output.texture, pixels.data(), width * 8).ok());
        image.width = width;
        image.height = height;
        image.px.reserve(pixels.size());
        for (u16 pixel : pixels) image.px.push_back(half_to_float(pixel));
        return image;
    };

    // Start at 1.8s. The oldest tap is inside a previous 333ms VFR interval,
    // and the cache cannot retain the current frame and four raw taps at once.
    const auto trails = render();
    AUREA_CHECK(factory.longInterval.load(std::memory_order_relaxed));
    AUREA_CHECK(exporter.last_measurements().recordAttempts > 1);
    effect.params[17].constant = ParamValue::scalar(0);
    const auto source = render();
    AUREA_CHECK(max_diff(trails, source) > .05f);
    AUREA_CHECK(!exporter.take_omitted() && !exporter.take_approximate());
}
#endif
