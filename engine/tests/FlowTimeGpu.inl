// Retime óptico e Motion Blur por vetores (1.2.0, FlowTimeEffects.cpp; antes
// Flow Retime e Flow Motion Blur): o tempo da fonte segue a velocidade (com
// keyframes) ou o número do quadro, os quadros do meio saem do optical flow e
// o desfoque borra ao longo do movimento da filmagem.
namespace {
struct FlowTimeRig {
    SyntheticFactory factory;
    Engine e;
    u64 layer = 0;
    TextureHandle target{};
    u32 w, h;
    std::vector<u16> half;
    FlowTimeRig(SyntheticPattern pattern, u32 width, u32 height) : FlowTimeRig([&] {
        SyntheticConfig cfg;
        cfg.width = width;
        cfg.height = height;
        cfg.frameCount = 300;
        cfg.pattern = pattern;
        return cfg;
    }()) {}
    explicit FlowTimeRig(const SyntheticConfig& config) : factory(config), w(config.width), h(config.height),
        half(static_cast<usize>(config.width) * config.height * 4) {
        const u32 width = w, height = h;
        EngineConfig ec;
        ec.backend = new vk::Backend();
        ec.backendConfig.framesInFlight = 2;
        ec.mediaFactory = &factory;
        ec.workerCount = 2;
        ec.disableAutosave = true;
        AUREA_CHECK(e.initialize(ec).ok());
        AUREA_CHECK(e.new_project(width, height, 30.0, "flow time").ok());
        VideoImport imp;
        imp.sourcePath = "sintetico";
        imp.displayName = "clipe";
        auto id = e.import_video(imp);
        AUREA_CHECK(id.ok());
        layer = id.ok() ? *id : 0;
        if (Layer* l = model()) {
            l->end = FrameIndex{l->start.value + 400};
            comp()->set_duration(FrameIndex{400});
        }
        TextureDesc d;
        d.width = width;
        d.height = height;
        d.format = SurfaceFormat::RGBA16F;
        d.renderTarget = true;
        d.transferSrc = true;
        target = *e.gpu()->create_texture(d);
    }
    ~FlowTimeRig() {
        if (target.valid()) e.gpu()->destroy_texture(target);
        e.shutdown();
    }
    Composition* comp() { return e.project()->timeline().composition(e.project()->timeline().current()); }
    Layer* model() { return comp() ? comp()->layer(LayerId::unpack(layer)) : nullptr; }
    EffectInstance* add(const char* key) {
        Command c;
        c.type = CommandType::EffectAdd;
        c.effect_add.layer = LayerId::unpack(layer);
        c.effect_add.effectType = effect_type_id(key);
        c.effect_add.index = kInvalidIndex;
        AUREA_CHECK(e.apply_command(c).ok());
        Layer* l = model();
        return l && !l->effects.empty() ? &l->effects.back() : nullptr;
    }
    void render(i64 frame) {
        Command seek;
        seek.type = CommandType::PlaybackSeek;
        seek.seek.time = tick_at(FrameIndex{frame}, 30.0);
        AUREA_CHECK(e.submit_commands(&seek, 1) == 1);
        AUREA_CHECK(e.render_offscreen(target, w, h).ok());
        AUREA_CHECK(e.gpu()->read_texture(target, half.data(), w * 8).ok());
    }
    f64 luma(u32 x, u32 y) const {
        return srgb_encode(half_to_float(half[(static_cast<usize>(y) * w + x) * 4])) * 219.0 + 16.0;
    }
};
}

AUREA_TEST(FlowTimeGpu, RetimeHalfSpeedShowsHalfTheSourceAndKeyframesIntegrate) {
    AUREA_REQUIRE_GPU();
    FlowTimeRig rig(SyntheticPattern::FrameGray, 64, 36);
    EffectInstance* fx = rig.add(effect_keys::kOpticalRetime);
    AUREA_CHECK(fx != nullptr);
    if (!fx) return;
    fx->params[4].constant = ParamValue::scalar(0.0f);   // sem vetores
    fx->params[5].constant = ParamValue::scalar(0.0f);   // quadro mais próximo: o tempo exato
    auto shown = [&](i64 frame) { rig.render(frame); return rig.luma(32, 18); };
    // 50% (o padrão): o quadro 100 da camada mostra o 50 da fonte.
    AUREA_CHECK_NEAR(shown(100), frame_gray_code(50), 0.5);
    AUREA_CHECK_NEAR(shown(40), frame_gray_code(20), 0.5);
    AUREA_CHECK_NEAR(shown(41), frame_gray_code(21), 0.5);
    // 200%: o dobro.
    fx->params[2].constant = ParamValue::scalar(200.0f);
    AUREA_CHECK_NEAR(shown(40), frame_gray_code(80), 0.5);
    // Keyframes segurados: 100% até o quadro 30, depois 25%. No 70: 30 + 40 × 0,25 = 40.
    Layer* l = rig.model();
    Track& t = l->tracks.get_or_create(TrackProperty::EffectParam, fx->id, param_track_key(2, 0));
    t.set(FrameIndex{0}, 100.0f, Interpolation::Hold);
    t.set(FrameIndex{30}, 25.0f, Interpolation::Hold);
    AUREA_CHECK_NEAR(shown(70), frame_gray_code(40), 0.5);
    // Negativo volta no tempo a partir de onde está: 100% até 30, −50% depois.
    // No 50: 30 − 20 × 0,5 = 20; nunca antes do quadro 0 da fonte.
    t.keys.back().value = -50.0f;
    AUREA_CHECK_NEAR(shown(50), frame_gray_code(20), 0.5);
    AUREA_CHECK_NEAR(shown(150), frame_gray_code(0), 0.5);
    l->tracks.remove_if([&](const Track& tr) { return tr.property == TrackProperty::EffectParam && tr.effectIndex == fx->id; });
    // Número do quadro: o quadro da fonte pedido, em qualquer instante.
    fx->params[1].constant = ParamValue::scalar(1.0f);
    fx->params[3].constant = ParamValue::scalar(123.0f);
    AUREA_CHECK_NEAR(shown(10), frame_gray_code(123), 0.5);
    AUREA_CHECK_NEAR(shown(90), frame_gray_code(123), 0.5);
    // Quadros por segundo da entrada: 60 → o quadro 120 da entrada é o 60 da composição (30 qps).
    fx->params[13].constant = ParamValue::scalar(60.0f);
    fx->params[3].constant = ParamValue::scalar(120.0f);
    AUREA_CHECK_NEAR(shown(10), frame_gray_code(60), 0.5);
    // Exibir › Fonte: o clipe como está.
    fx->params[0].constant = ParamValue::scalar(1.0f);
    AUREA_CHECK_NEAR(shown(70), frame_gray_code(70), 0.5);
    fx->params[0].constant = ParamValue::scalar(0.0f);
    // Desligado: o tempo normal.
    fx->enabled = false;
    AUREA_CHECK_NEAR(shown(70), frame_gray_code(70), 0.5);
}

AUREA_TEST(FlowTimeGpu, RetimeMidFramesComeFromOpticalFlow) {
    AUREA_REQUIRE_GPU();
    constexpr u32 W = 192, H = 108;
    FlowTimeRig rig(SyntheticPattern::PanTexture, W, H);
    EffectInstance* fx = rig.add(effect_keys::kOpticalRetime);
    AUREA_CHECK(fx != nullptr);
    if (!fx) return;
    fx->params[2].constant = ParamValue::scalar(25.0f);  // 4× mais lento
    auto error_at = [&](i64 frame, f64 truth) {
        rig.render(frame);
        f64 sum = 0;
        u32 n = 0;
        for (u32 y = 16; y < H - 16; ++y)
            for (u32 x = 16; x < W - 16; ++x) { sum += std::fabs(rig.luma(x, y) - pan_texture_value(x, y, truth)); ++n; }
        return sum / std::max(1u, n);
    };
    // Quadro 82 → fonte 20,5; 85 → 21,25 (frações diferentes do mesmo par).
    const f64 mid = error_at(82, 20.5), quarter = error_at(85, 21.25);
    // Mais próximo (com vetores) e ponderada pelo movimento também acertam o movimento.
    fx->params[5].constant = ParamValue::scalar(0.0f);
    const f64 nearestMid = error_at(82, 20.5), nearestQuarter = error_at(85, 21.25);
    fx->params[5].constant = ParamValue::scalar(2.0f);
    const f64 weightedMid = error_at(82, 20.5);
    // Mistura inteligente e deformação Direto: nada piora no meio do quadro.
    fx->params[5].constant = ParamValue::scalar(1.0f);
    fx->params[7].constant = ParamValue::boolean(true);
    const f64 smartMid = error_at(82, 20.5);
    fx->params[6].constant = ParamValue::scalar(1.0f);
    const f64 forwardMid = error_at(82, 20.5);
    fx->params[6].constant = ParamValue::scalar(0.0f);
    fx->params[7].constant = ParamValue::boolean(false);
    // Sensibilidade 0: os pixels quase não andam — vira mistura.
    fx->params[8].constant = ParamValue::scalar(0.0f);
    const f64 still = error_at(82, 20.5);
    fx->params[8].constant = ParamValue::scalar(70.0f);
    // Trechos marcados: corte entre os quadros 20 e 21 da fonte — o mais próximo, sem mistura.
    Track& marks = rig.model()->tracks.get_or_create(TrackProperty::EffectParam, fx->id, param_track_key(12, 0));
    marks.set(FrameIndex{0}, 0.0f, Interpolation::Hold);
    marks.set(FrameIndex{21}, 1.0f, Interpolation::Hold);
    const f64 cut = error_at(82, 21.0);                    // fonte 20,5 → o quadro 21 (o mais próximo)
    rig.model()->tracks.remove_if([&](const Track& tr) { return tr.property == TrackProperty::EffectParam && tr.effectIndex == fx->id; });
    fx->params[4].constant = ParamValue::scalar(0.0f);   // sem vetores + mistura, para comparar
    const f64 blend = error_at(82, 20.5);
    std::printf("    retime óptico 25%%: erro meio %.2f, quarto %.2f; mais próximo %.2f/%.2f; ponderada %.2f; "
                "inteligente %.2f; direto %.2f; sensibilidade 0 %.2f; corte %.2f; mistura %.2f\n",
                mid, quarter, nearestMid, nearestQuarter, weightedMid, smartMid, forwardMid, still, cut, blend);
    AUREA_CHECK(mid < blend * 0.5);
    AUREA_CHECK(mid < 3.0 && quarter < 3.0);
    AUREA_CHECK(nearestMid < blend * 0.6 && nearestQuarter < 3.5);
    AUREA_CHECK(weightedMid < 3.0 && smartMid < 3.0 && forwardMid < 3.0);
    AUREA_CHECK(still > mid * 1.5);
    AUREA_CHECK(cut < 0.5);
}

AUREA_TEST(FlowTimeGpu, VectorMotionBlurSmearsAlongTheFootageMotion) {
    AUREA_REQUIRE_GPU();
    constexpr u32 W = 192, H = 108;
    FlowTimeRig rig(SyntheticPattern::PanTexture, W, H);
    // Detalhe horizontal: a soma das diferenças entre vizinhos numa linha.
    auto detail = [&](i64 frame) {
        rig.render(frame);
        f64 dx = 0, dy = 0;
        for (u32 y = 20; y < H - 20; ++y)
            for (u32 x = 20; x < W - 20; ++x) {
                dx += std::fabs(rig.luma(x + 1, y) - rig.luma(x, y));
                dy += std::fabs(rig.luma(x, y + 1) - rig.luma(x, y));
            }
        return std::pair<f64, f64>{dx, dy};
    };
    const auto sharp = detail(60);
    EffectInstance* fx = rig.add(effect_keys::kVectorMotionBlur);
    AUREA_CHECK(fx != nullptr);
    if (!fx) return;
    const auto natural = detail(60);                        // 0,5 = 180°, quadro anterior: borrão de câmera (2,6 px)
    fx->params[1].constant = ParamValue::scalar(1.0f);      // próximo quadro: o mesmo movimento constante
    const auto nextFrame = detail(60);
    fx->params[1].constant = ParamValue::scalar(0.0f);
    fx->params[4].constant = ParamValue::scalar(4.0f);      // 4 × um quadro inteiro: ~21 px em x
    const auto blurred = detail(60);
    fx->params[5].constant = ParamValue::scalar(0.0f);      // sensibilidade 0: o rastro quase não anda
    const auto timid = detail(60);
    fx->params[5].constant = ParamValue::scalar(70.0f);
    fx->params[4].constant = ParamValue::scalar(-0.5f);     // negativa: tira desfoque (realça ao longo do movimento)
    const auto sharpened = detail(60);
    fx->params[4].constant = ParamValue::scalar(0.5f);
    fx->params[0].constant = ParamValue::scalar(1.0f);      // Exibir › Fonte sem desfoque
    const auto shownSource = detail(60);
    fx->params[0].constant = ParamValue::scalar(0.0f);
    fx->params[4].constant = ParamValue::scalar(0.0f);
    const auto off = detail(60);
    std::printf("    motion blur por vetores: detalhe x %.0f -> natural %.0f (próximo %.0f) -> forte %.0f (y %.0f -> %.0f); "
                "sensibilidade 0 %.0f; negativo %.0f; fonte %.0f; quantidade 0: %.0f\n",
                sharp.first, natural.first, nextFrame.first, blurred.first, sharp.second, blurred.second,
                timid.first, sharpened.first, shownSource.first, off.first);
    AUREA_CHECK(natural.first < sharp.first);
    AUREA_CHECK_NEAR(nextFrame.first, natural.first, natural.first * 0.05);
    // O movimento é sobretudo em x (5,25 px vs 1,75): o x perde muito mais.
    AUREA_CHECK(blurred.first < sharp.first * 0.8);
    AUREA_CHECK(blurred.first / sharp.first < blurred.second / sharp.second);
    AUREA_CHECK(timid.first > blurred.first * 1.1);
    AUREA_CHECK(sharpened.first > sharp.first);
    AUREA_CHECK_NEAR(shownSource.first, sharp.first, sharp.first * 0.01);
    AUREA_CHECK_NEAR(off.first, sharp.first, sharp.first * 0.01);
}

AUREA_TEST(FlowTimeGpu, RandomEditsShowsShuffledSegmentsOfTheSource) {
    // "Edições aleatórias" (0.2.7): trechos de 3 quadros embaralhados pela
    // semente. Cada quadro mostra o quadro da fonte que a conta compartilhada
    // (effects/RandomEdits.hpp) manda — e o trecho anda junto, quadro a quadro.
    AUREA_REQUIRE_GPU();
    FlowTimeRig rig(SyntheticPattern::FrameGray, 64, 36);
    if (Layer* l = rig.model()) l->end = FrameIndex{l->start.value + 150};
    EffectInstance* fx = rig.add(effect_keys::kRandomEdits);
    AUREA_CHECK(fx != nullptr);
    if (!fx) return;
    fx->params[0].constant = ParamValue::scalar(3.0f);
    fx->params[1].constant = ParamValue::scalar(0.5f);
    auto shown = [&](i64 frame) { rig.render(frame); return rig.luma(32, 18); };
    u32 moved = 0;
    for (i64 frame : {0, 1, 2, 3, 4, 5, 30, 31, 77, 149}) {
        const i64 source = random_edits::frame(frame, 150, 3, 0.5f);
        if (source != frame) ++moved;
        AUREA_CHECK_NEAR(shown(frame), frame_gray_code(static_cast<u32>(source)), 0.5);
    }
    AUREA_CHECK(moved >= 6);
    // Desligado: o tempo normal.
    fx->enabled = false;
    AUREA_CHECK_NEAR(shown(31), frame_gray_code(31), 0.5);
}
