// Caches do renderizador que vivem de um quadro para o outro: a textura
// guardada só pode ser reaproveitada se foi mesmo desenhada, e nunca pode sair
// enquanto o grafo do quadro ainda a lê.

// A mesma foto em três tamanhos no mesmo quadro (camada duplicada e reduzida).
// O cache guarda dois tamanhos por foto: o terceiro destruía a textura do
// primeiro, já no grafo, e aquela camada sumia.
AUREA_TEST(RendererCachesGpu, OneImageAtManySizesKeepsEveryLayer) {
    AUREA_REQUIRE_GPU();
    Scene s(256, 256);
    const LayerId first = s.image(uniform_image(128, 128, 255, 255, 255), 64, 64, 1.0f);
    const AssetId photo = s.comp->layer(first)->source;
    const auto again = [&](f32 x, f32 y, f32 scale) {
        const LayerId id = s.comp->add_layer(LayerKind::Image, "copia");
        Layer* l = s.comp->layer(id);
        l->source = photo;
        l->transform.anchor = Vec3{64, 64, 0};
        l->transform.position = Vec3{x, y, 0};
        l->transform.scale = Vec3{scale, scale, 1};
    };
    again(192, 64, 0.5f);
    again(64, 192, 0.25f);
    again(192, 192, 0.12f);
    for (u32 pass = 0; pass < 3; ++pass) {
        const FloatImage img = s.render();
        AUREA_CHECK(img.v(64, 64).x > 0.95f);
        AUREA_CHECK(img.v(192, 64).x > 0.95f);
        AUREA_CHECK(img.v(64, 192).x > 0.95f);
        AUREA_CHECK(img.v(192, 192).x > 0.95f);
    }
}

// O quadro em que a foto e a máscara aparecem pela primeira vez falha antes de
// chegar à GPU (memória curta, ou o vídeo ao lado sem pixels). As texturas do
// cache ficaram sem conteúdo: o quadro seguinte tem de desenhá-las de novo.
AUREA_TEST(RendererCachesGpu, AFrameThatNeverRanLeavesNoEmptyImageOrMask) {
    AUREA_REQUIRE_GPU();
    Scene s(64, 64);
    const LayerId id = s.image(uniform_image(64, 64, 255, 255, 255), 32, 32);
    s.comp->layer(id)->masks.push_back(rect_mask(0, 8, 8, 48, 48));
    Gpu& g = gpu();
    g.renderer.trim_memory(4, ~0ull >> 1);   // nada livre no pool: todo alvo é novo
    g.renderer.set_transient_allocation_limit(1);
    RenderSettings settings; settings.dither = false; settings.gpuTimers = false;
    FrameSnapshot snapshot; FrameStats stats; RenderTimings timings;
    g.renderer.prepare(*s.comp, s.project, FrameIndex{0}, &s.media, &Scene::lookup, &s, settings,
                       1, 0, DecodeMode::Still, 1.0f, snapshot);
    OffscreenTarget target{g.target(64, 64), 64, 64};
    AUREA_CHECK_EQ(g.renderer.render(snapshot, settings, &target, stats, timings).code(), Errc::OutOfDeviceMemory);
    g.renderer.set_transient_allocation_limit(~0ull);
    // Depois de faltar memoria o render consulta a GPU sem esperar (Timeout) e o
    // motor refaz o quadro 50 ms depois; aqui a espera e explicita.
    g.backend.wait_idle();
    const FloatImage img = s.render();
    AUREA_CHECK(img.v(32, 32).x > 0.95f);
    AUREA_CHECK(img.v(2, 2).x < 0.05f);
}

// Duas camadas em câmera lenta com o rastreio Neural (IA) no mesmo quadro: os
// campos das duas subiam para a MESMA textura antes de qualquer desenho, e a
// primeira camada saía deformada pelos vetores da segunda.
AUREA_TEST(RendererCachesGpu, TwoNeuralRetimesKeepTheirOwnFields) {
    AUREA_REQUIRE_GPU();
    SyntheticConfig cfg;
    cfg.width = 320; cfg.height = 192; cfg.frameCount = 60; cfg.pattern = SyntheticPattern::Hero;
    cfg.hero.radius = 26.0; cfg.hero.vx = 6.0; cfg.hero.vy = 2.0; cfg.hero.startX = 30.0; cfg.hero.startY = 90.0;
    FlowTimeRig rig(cfg);
    EffectInstance* fx = rig.add(effect_keys::kOpticalRetime);
    AUREA_CHECK(fx != nullptr);
    if (!fx) return;
    fx->params[4].constant = ParamValue::scalar(5.0f);
    // A rede roda noutra thread: a prévia parada mostra a GPU até ela terminar.
    const auto settle = [&] {
        for (u32 i = 0; i < 30; ++i) {
            rig.render(9);
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        rig.render(9);
        return rig.half;
    };
    rig.render(9);
    const std::vector<u16> gpuFlow = rig.half;
    const std::vector<u16> alone = settle();
    if (alone == gpuFlow) { std::printf("(rede ausente: pulado) "); return; }
    // A mesma mídia noutro instante, por cima e só na metade direita.
    VideoImport imp;
    imp.sourcePath = "sintetico";
    imp.displayName = "outro";
    const auto other = rig.e.import_video(imp);
    AUREA_CHECK(other.ok());
    if (!other.ok()) return;
    rig.layer = *other;
    fx = rig.add(effect_keys::kOpticalRetime);
    AUREA_CHECK(fx != nullptr);
    if (!fx) return;
    fx->params[4].constant = ParamValue::scalar(5.0f);
    Layer* l = rig.model();
    l->start = FrameIndex{0};
    l->end = FrameIndex{400};
    l->offset = FrameIndex{30};
    l->transform.position.x += 192.0f;
    const std::vector<u16> both = settle();
    f64 worst = 0.0;
    u32 different = 0;
    for (u32 y = 0; y < cfg.height; ++y) for (u32 x = 0; x < 180; ++x) {
        const usize at = (static_cast<usize>(y) * cfg.width + x) * 4;
        const f64 d = std::fabs(half_to_float(both[at]) - half_to_float(alone[at]));
        worst = std::max(worst, d);
        different += d > 1e-3;
    }
    std::printf("(metade esquerda: %u px mudaram, pior %.3f) ", different, worst);
    AUREA_CHECK_EQ(different, 0u);
}

// Posterizar tempo numa camada em 3D: o efeito falhava calado e nada ficava segurado.
AUREA_TEST(RendererCachesGpu, PosterizeTimeHoldsA3DLayer) {
    AUREA_REQUIRE_GPU();
    for (const bool threeD : {false, true}) {
        Scene s(128, 72, 30.0);
        const LayerId id = s.solid(40, 40, Vec4{1, 1, 1, 1}, 64, 36);
        Layer* l = s.comp->layer(id);
        l->threeD = threeD;
        const u32 above = s.add_effect(id, effect_keys::kExposure).id;
        Track& stops = l->tracks.get_or_create(TrackProperty::EffectParam, above, param_track_key(0, 0));
        stops.set(FrameIndex{0}, 0, Interpolation::Linear);
        stops.set(FrameIndex{3}, -3, Interpolation::Linear);
        s.add_effect(id, "aurea.time.posterize_reference").params[0].constant = ParamValue::scalar(10.0f);
        const FloatImage held = s.render(FrameIndex{2});
        const FloatImage next = s.render(FrameIndex{3});
        std::printf("\n    %s: quadro 2 %.3f, quadro 3 %.3f, borda %.3f", threeD ? "3D" : "2D", static_cast<double>(held.v(64, 36).x),
                    static_cast<double>(next.v(64, 36).x), static_cast<double>(held.v(40, 36).x));
        AUREA_CHECK_NEAR(held.v(64, 36).x, 1.0f, .02f);
        AUREA_CHECK_NEAR(next.v(64, 36).x, .125f, .02f);
        AUREA_CHECK_NEAR(held.v(47, 36).x, 1.0f, .02f);   // o tamanho também é o da camada
        AUREA_CHECK_NEAR(held.v(40, 36).x, 0.0f, .02f);
    }
}

// Camada girada em perspectiva: segurar o quadro de agora não pode mudar nada.
AUREA_TEST(RendererCachesGpu, TimeEffectsKeepTheTiltOfA3DLayer) {
    AUREA_REQUIRE_GPU();
    Scene s(128, 72, 30.0);
    const LayerId id = s.solid(60, 40, Vec4{1, 1, 1, 1}, 64, 36);
    s.comp->layer(id)->threeD = true;
    s.comp->layer(id)->transform.rotation = Vec3{20.0f, 50.0f, 0.0f};
    const FloatImage plain = s.render(FrameIndex{10});
    EffectInstance& e = s.add_effect(id, "aurea.time.time_displacement_reference");
    e.params[1].constant = ParamValue::scalar(0.05f);
    const FloatImage held = s.render(FrameIndex{10});
    f64 light = 0.0, off = 0.0;
    for (u32 y = 0; y < 72; ++y) for (u32 x = 0; x < 128; ++x) {
        light += plain.v(x, y).x;
        off += std::fabs(plain.v(x, y).x - held.v(x, y).x);
    }
    std::printf("(camada %.0f px, diferenca %.1f px) ", light, off);
    AUREA_CHECK(light > 500.0);
    AUREA_CHECK(off < light * 0.05);   // só a borda, amostrada outra vez
}

// Time Displacement numa camada em 3D: a camada sumia (0 px) e em 2D aparecia.
AUREA_TEST(RendererCachesGpu, TimeDisplacementKeepsA3DLayerVisible) {
    AUREA_REQUIRE_GPU();
    for (const f32 seconds : {0.0f, 0.05f, 0.2f, 1.0f}) {
        Scene s(128, 72, 30.0);
        const LayerId id = s.solid(40, 40, Vec4{1, 1, 1, 1}, 64, 36);
        EffectInstance& e = s.add_effect(id, "aurea.time.time_displacement_reference");
        e.params[1].constant = ParamValue::scalar(seconds);
        const FloatImage flat = s.render(FrameIndex{10});
        s.comp->layer(id)->threeD = true;
        const FloatImage deep = s.render(FrameIndex{10});
        std::printf("\n    %.2f s: 2D %.3f, 3D %.3f", static_cast<double>(seconds), static_cast<double>(flat.v(64, 36).x),
                    static_cast<double>(deep.v(64, 36).x));
        AUREA_CHECK_NEAR(flat.v(64, 36).x, 1.0f, .02f);
        AUREA_CHECK_NEAR(deep.v(64, 36).x, 1.0f, .02f);
        AUREA_CHECK_NEAR(deep.v(47, 36).x, 1.0f, .02f);   // no lugar e no tamanho da camada
        AUREA_CHECK_NEAR(deep.v(40, 36).x, 0.0f, .02f);
    }
}

namespace neural_redraw {

std::atomic<u32> gRuns{0}, gReady{0};
template <bool kWorks>
bool net(u64, u32, u32, NeuralRetime::Field& out) {
    gRuns.fetch_add(1);
    out.width = out.height = 32;
    out.flow.assign(32 * 32 * 4, 0);
    out.mask.assign(32 * 32 * 4, 0);
    return kWorks;
}

/// Clipes em meia velocidade com o rastreio Neural (IA), cada um num trecho da
/// fonte (outro par de quadros), redesenhados sempre no mesmo quadro.
struct Rig {
    Scene s{64, 64, 30.0};
    std::vector<LayerId> clips;
    Rig(NeuralRetime::TestNet net, u32 count) {
        gRuns.store(0);
        gReady.store(0);
        NeuralRetime::set_net_for_tests(net);
        gpu().renderer.set_neural_ready_callback([](void*) { gReady.fetch_add(1); }, nullptr);
        SyntheticConfig cfg;
        cfg.width = 64; cfg.height = 64; cfg.frameCount = 200;
        clips.push_back(s.video(cfg, 32, 32));
        const AssetId asset = s.comp->layer(clips[0])->source;
        for (u32 i = 0; i < count; ++i) {
            if (i) {
                clips.push_back(s.comp->add_layer(LayerKind::Video, "clipe"));
                Layer* l = s.comp->layer(clips[i]);
                l->source = asset;
                l->end = FrameIndex{100};
                l->offset = FrameIndex{static_cast<i64>(i) * 10};
                l->transform = s.comp->layer(clips[0])->transform;
            }
            s.add_effect(clips[i], effect_keys::kOpticalRetime);
            tracking(i, 5.0f);
        }
    }
    ~Rig() {
        gpu().renderer.set_neural_ready_callback(nullptr, nullptr);
        NeuralRetime::set_net_for_tests(nullptr);
    }
    void tracking(u32 i, f32 v) { s.comp->layer(clips[i])->effects.back().params[4].constant = ParamValue::scalar(v); }
    void redraw(u32 times) {
        for (u32 i = 0; i < times; ++i) {
            (void)s.render(FrameIndex{9});
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }
};

} // namespace neural_redraw

// A rede que falha (sem memória, modelo que não carrega) era recarregada a cada
// redesenho do mesmo quadro parado.
AUREA_TEST(RendererCachesGpu, AFailedNeuralNetWaitsBeforeTryingAgain) {
    AUREA_REQUIRE_GPU();
    neural_redraw::Rig rig(&neural_redraw::net<false>, 1);
    rig.tracking(0, 3.0f);
    rig.redraw(1);   // compila os shaders fora da contagem do tempo
    rig.tracking(0, 5.0f);
    rig.redraw(20);
    const u32 first = neural_redraw::gRuns.load();
    // Sair do Neural e voltar é um pedido novo: não espera.
    rig.tracking(0, 3.0f);
    rig.redraw(2);
    rig.tracking(0, 5.0f);
    rig.redraw(10);
    const u32 chosen = neural_redraw::gRuns.load();
    // Passado 1 s, o próximo redesenho tenta de novo; aí a espera é de 2 s.
    std::this_thread::sleep_for(std::chrono::milliseconds(1100));
    rig.redraw(10);
    const u32 later = neural_redraw::gRuns.load();
    std::this_thread::sleep_for(std::chrono::milliseconds(1100));
    rig.redraw(10);
    std::printf("(rede: %u em 20 redesenhos, %u ao escolher de novo, %u depois de 1 s, %u um segundo depois; avisos: %u) ",
                first, chosen, later, neural_redraw::gRuns.load(), neural_redraw::gReady.load());
    AUREA_CHECK_EQ(first, 1u);
    AUREA_CHECK_EQ(chosen, 2u);
    AUREA_CHECK_EQ(later, 3u);
    AUREA_CHECK_EQ(neural_redraw::gRuns.load(), 3u);
    AUREA_CHECK_EQ(neural_redraw::gReady.load(), 0u);   // a falha não pede redesenho
}

// Só quatro campos ficam guardados. Com seis clipes no mesmo quadro, cada campo
// pronto redesenhava e pedia de novo os que tinham saído: a rede não parava.
AUREA_TEST(RendererCachesGpu, ManyNeuralClipsSettleAndTheNetStops) {
    AUREA_REQUIRE_GPU();
    neural_redraw::Rig rig(&neural_redraw::net<true>, 6);
    rig.redraw(60);
    std::printf("(rede: %u para 6 clipes em 60 redesenhos) ", neural_redraw::gRuns.load());
    AUREA_CHECK_EQ(neural_redraw::gRuns.load(), 6u);
}
