// =============================================================================
//  Retime óptico e Remapear tempo TOCANDO: PlaybackPlay + render_frame numa
//  superfície de verdade, com um decoder que custa o que custa num celular.
//  Conta os quadros da timeline que foram à tela inteiros, só com o A (o par
//  não chegou) e os descartados.
//    AUREA_FLOW_PLAY=1          mostra todas as cenas (senão só as que travavam)
//    AUREA_FLOW_PLAY_DECODE=us  custo de um quadro no decoder (padrão 9000)
// =============================================================================
namespace {
struct FlowPlayRow {
    f64 seconds = 0.0;
    u32 timeline = 0, complete = 0, pairWait = 0, held = 0, flows = 0;
    u64 seeks = 0;
    f64 worstMs = 0.0, meanMs = 0.0;
};

FlowPlayRow flow_play(FlowTimeRig& rig, f64 seconds) {
    FlowPlayRow row;
    v2140reg::HiddenWindow window(rig.w, rig.h);
    if (!window.hwnd || !rig.e.attach_surface(window.hwnd, rig.w, rig.h).ok()) return row;
    rig.e.renderer().clear_preview_cache();
    seek_frame(rig.e, 0);
    (void)rig.e.render_frame(false);
    std::this_thread::sleep_for(std::chrono::milliseconds(120));
    (void)rig.e.render_frame(false);
    Command play; play.type = CommandType::PlaybackPlay;
    AUREA_CHECK(rig.e.apply_command(play).ok());
    rig.e.renderer().reset_heavy_stats();
    const u64 seeks0 = rig.e.media().stats().seeks;
    const auto t0 = std::chrono::steady_clock::now();
    const i64 first = rig.e.project()->timeline().playhead().value;
    f64 total = 0.0;
    u32 calls = 0;
    const bool trace = std::getenv("AUREA_FLOW_PLAY_TRACE") != nullptr;
    i64 traced = -1;
    u32 tracedBuffer = 0;
    for (;;) {
        const auto a = std::chrono::steady_clock::now();
        (void)rig.e.render_frame(true);
        const f64 ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - a).count();
        row.worstMs = std::max(row.worstMs, ms);
        total += ms; ++calls;
        if (trace) {
            const i64 at = rig.e.project()->timeline().playhead().value;
            const auto& h = rig.e.renderer().heavy_stats();
            bridge::EngineStatusPOD st{};
            rig.e.fill_status(st);
            const u32 pb = st.previewBufferStatus;
            if (pb != tracedBuffer && calls < 400) std::printf("      t=%7.1f ms preparo %08x fluxos %u acertos %u\n", row.seconds * 1e3, pb, h.flowComputed, h.flowCacheHits);
            tracedBuffer = pb;
            if (at != traced && at < 6) std::printf("      t=%7.1f ms agulha %lld inteiros %u A %u desc %u\n", row.seconds * 1e3, static_cast<long long>(at), h.playComplete, h.playPairWait, h.playHeld);
            traced = at;
        }
        row.seconds = std::chrono::duration<f64>(std::chrono::steady_clock::now() - t0).count();
        if (row.seconds >= seconds) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    row.timeline = static_cast<u32>(std::max<i64>(0, rig.e.project()->timeline().playhead().value - first));
    row.seeks = rig.e.media().stats().seeks - seeks0;
    row.meanMs = total / std::max(1u, calls);
    const auto& s = rig.e.renderer().heavy_stats();
    row.complete = s.playComplete; row.pairWait = s.playPairWait; row.held = s.playHeld; row.flows = s.flowComputed;
    Command pause; pause.type = CommandType::PlaybackPause;
    (void)rig.e.apply_command(pause);
    rig.e.detach_surface();
    return row;
}
}

AUREA_TEST(FlowPlaybackGpu, RetimeAndRemapPlayWithoutHolding) {
    AUREA_REQUIRE_GPU();
    const bool all = std::getenv("AUREA_FLOW_PLAY") != nullptr;
    const char* cost = std::getenv("AUREA_FLOW_PLAY_DECODE");
    SyntheticConfig cfg;
    cfg.width = 960; cfg.height = 540; cfg.fps = 30.0; cfg.frameCount = 600; cfg.gop = 30;
    cfg.pattern = SyntheticPattern::MovingSquare;
    cfg.decodeCostUs = cost ? static_cast<u32>(std::atoi(cost)) : 9000;
    cfg.exactCost = true;
    cfg.precise = true;
    if (const char* seek = std::getenv("AUREA_FLOW_PLAY_SEEK")) cfg.seekCostUs = static_cast<u32>(std::atoi(seek));
    enum Kind { Plain, Remap25, Remap100, Remap150, Remap200, RemapRamp, RemapBack50, RemapBack100,
                Retime25, Retime50, Retime100, Retime150, kKinds };
    static const char* const names[kKinds] = {"sem efeito", "remapear 25%", "remapear 100%", "remapear 150%", "remapear 200%",
        "remapear rampa", "remapear volta 50%", "remapear volta 100%", "twixtor 25%", "twixtor 50%", "twixtor 90%", "twixtor 150%"};
    for (u32 k = 0; k < kKinds; ++k) {
        if (!all && k != Remap25 && k != Remap100 && k != Retime50) continue;
        if (const char* only = std::getenv("AUREA_FLOW_PLAY_ONLY"); only && static_cast<u32>(std::atoi(only)) != k) continue;
        FlowTimeRig rig(cfg);
        const u64 id = rig.layer;
        auto remap = [&](std::initializer_list<std::pair<i64, f32>> keys) {
            AUREA_CHECK(rig.e.set_time_remap(id, true));
            for (const auto& [at, value] : keys) AUREA_CHECK(rig.e.set_time_remap_value(id, at, value));
            AUREA_CHECK(rig.e.set_frame_blend(id, 2));
        };
        switch (k) {
            case Remap25: remap({{0, 0.0f}, {200, 50.0f}}); break;
            case Remap100: remap({{0, 0.5f}, {200, 200.5f}}); break;
            case Remap150: remap({{0, 0.0f}, {200, 300.0f}}); break;
            case Remap200: remap({{0, 0.5f}, {200, 400.5f}}); break;
            case RemapRamp: remap({{0, 0.0f}, {20, 45.0f}, {60, 55.0f}, {80, 100.0f}, {200, 130.0f}}); break;
            case RemapBack50: remap({{0, 200.0f}, {200, 100.0f}}); break;
            case RemapBack100: remap({{0, 250.5f}, {200, 50.5f}}); break;
            case Retime25: case Retime50: case Retime100: case Retime150: {
                EffectInstance* fx = rig.add(effect_keys::kOpticalRetime);
                AUREA_CHECK(fx != nullptr);
                if (fx) fx->params[2].constant = ParamValue::scalar(k == Retime25 ? 25.0f : k == Retime50 ? 50.0f : k == Retime100 ? 90.0f : 150.0f);
                break;
            }
            default: break;
        }
        const FlowPlayRow r = flow_play(rig, 2.5);
        std::printf("    %-20s timeline %3u | inteiros %3u  so o A %3u  descartados %3u | fluxos %3u  seeks %3llu | render %5.2f ms, pior %6.2f ms\n",
                    names[k], r.timeline, r.complete, r.pairWait, r.held, r.flows,
                    static_cast<unsigned long long>(r.seeks), r.meanMs, r.worstMs);
        if (all) continue;   // medindo: só a tabela
        // 2,5 s a 30 qps = 75 quadros. A espera de 1,2 s antes do play deixava ~38.
        AUREA_CHECK_MSG(r.timeline >= 50, names[k]);
        AUREA_CHECK_MSG(r.pairWait <= 4 && r.held <= 2, names[k]);
        // Velocidade inteira tocando mostra o quadro da fonte: vetores só no preparo.
        if (k == Remap100) AUREA_CHECK_MSG(r.flows <= 12, names[k]);
    }
}
