// Retime óptico "Neural (IA)" com o editor parado, no motor de verdade (backend
// de mentira, rede trocada por uma de teste). Os redesenhos do mesmo quadro
// estão em RendererCachesGpu.inl.
namespace neural_idle {

std::atomic<u32> gRuns{0};
template <bool kWorks>
bool net(u64, u32, u32, NeuralRetime::Field& out) {
    gRuns.fetch_add(1);
    out.width = out.height = 32;
    out.flow.assign(32 * 32 * 4, 0);
    out.mask.assign(32 * 32 * 4, 0);
    return kWorks;
}

} // namespace neural_idle

// Parado, a prévia adianta os próximos quadros. Eles entram no cache com o
// fluxo da GPU antes de a rede acabar: pedir a rede ali era conta jogada fora,
// um quadro atrás do outro. Depois disso o editor tem de ficar quieto.
AUREA_TEST(NeuralRetimeIdle, PreparingTheNextFramesDoesNotRunTheNetAndTheEditorRests) {
    for (const auto net : {&neural_idle::net<true>, &neural_idle::net<false>}) {
        neural_idle::gRuns.store(0);
        NeuralRetime::set_net_for_tests(net);
        test::SyntheticConfig video;
        video.width = 64; video.height = 64; video.frameCount = 200;
        test::SyntheticFactory factory(video);
        Engine engine;
        auto* backend = new test::MockBackend;
        auto config = headless_config();
        config.backend = backend;
        config.mediaFactory = &factory;
        config.initialPreviewScale = PreviewScale::Full;
        AUREA_CHECK(engine.initialize(config).ok());
        AUREA_CHECK(engine.new_project(64, 64, 30., "neural parado").ok());
        engine.renderer().set_preview_cache_budget(12 * 64 * 64 * 4);
        VideoImport import;
        import.sourcePath = "sintetico";
        const auto id = engine.import_video(import);
        AUREA_CHECK(id.ok());
        if (!id.ok()) return;
        Command add;
        add.type = CommandType::EffectAdd;
        add.effect_add.layer = LayerId::unpack(*id);
        add.effect_add.effectType = effect_type_id(effect_keys::kOpticalRetime);
        add.effect_add.index = kInvalidIndex;
        AUREA_CHECK(engine.apply_command(add).ok());
        auto& timeline = engine.project()->timeline();
        Layer* layer = timeline.composition(timeline.current())->layer(LayerId::unpack(*id));
        layer->effects.back().params[4].constant = ParamValue::scalar(5.0f);   // Neural (IA)
        int window = 0;
        AUREA_CHECK(engine.attach_surface(&window, 64, 64).ok());
        Command seek;
        seek.type = CommandType::PlaybackSeek;
        seek.seek.time = tick_at(FrameIndex{9}, 30.);
        AUREA_CHECK_EQ(engine.submit_commands(&seek, 1), 1u);
        engine.start_render_thread();
        for (u32 i = 0; i < 800 && engine.renderer().preview_cached_count() < 12; ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        const u32 cached = engine.renderer().preview_cached_count(), frames = backend->framesSubmitted;
        std::this_thread::sleep_for(std::chrono::milliseconds(1000));
        std::printf("(adiantados: %u, rede: %u, quadros em 1 s parado: %u) ", cached, neural_idle::gRuns.load(),
                    backend->framesSubmitted - frames);
        AUREA_CHECK(cached >= 12);
        AUREA_CHECK_EQ(neural_idle::gRuns.load(), 0u);
        AUREA_CHECK_EQ(backend->framesSubmitted, frames);
        engine.stop_render_thread();
        engine.shutdown();
        NeuralRetime::set_net_for_tests(nullptr);
    }
}
