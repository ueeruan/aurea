// Cada parâmetro de cada efeito no mínimo e no máximo que o teclado numérico aceita, numa
// camada de 64x36 e numa de 1x1: o quadro sai e nenhum pixel é NaN ou infinito (um pixel assim
// se espalha pelos desfoques seguintes e vira bloco preto no aparelho).
// AUREA_EFFECT_LIMITS_ONLY=trecho limita aos efeitos cuja chave o contém.
#if defined(AUREA_TEST_VULKAN)
AUREA_TEST(EffectLimits, EveryParameterAtItsLimitsKeepsTheFrameFinite) {
    AUREA_REQUIRE_GPU();
    Gpu& g = gpu();
    const char* only = std::getenv("AUREA_EFFECT_LIMITS_ONLY");
    u32 frames = 0, bad = 0;
    for (u32 i = 0; i < g.effects.count(); ++i) {
        const Effect& fx = g.effects.at(i);
        if (effect_perf::skipped(fx)) continue;
        if (only && *only && !std::strstr(fx.info().key, only)) continue;
        const ParameterRegistry& params = g.effects.params_at(i);
        const bool tooBig = std::strstr(fx.info().key, "upscale_reference") != nullptr;
        for (const u32 side : {64u, 1u}) {
            Scene s(64, 36);
            const LayerId id = side == 1 ? s.image(uniform_image(1, 1, 200, 90, 30), 32, 18)
                                         : s.image(quadrants(64, 36), 32, 18);
            EffectInstance base;
            base.id = s.comp->layer(id)->alloc_effect_id();
            base.type = fx.type_id();
            initialize_instance(base, params);
            std::vector<ParamValue> demo(params.count());
            for (u32 p = 0; p < params.count(); ++p) demo[p] = base.params[p].constant;
            if (fx.demo_values(base, demo))
                for (u32 p = 0; p < params.count(); ++p) base.params[p].constant = demo[p];
            auto check = [&](const EffectInstance& instance, const char* what, const char* which) {
                Layer* l = s.comp->layer(id);
                l->effects.clear();
                l->effects.push_back(instance);
                const u32 before = test::Registry::instance().failures();
                const FloatImage img = s.render(FrameIndex{5}, 1, true);
                ++frames;
                if (test::Registry::instance().failures() != before) std::printf("\n      recusado: %s %s=%s camada %ux", fx.info().key, what, which, side);
                for (const f32 v : img.px) {
                    if (std::isfinite(v)) continue;
                    ++bad;
                    std::printf("\n      nao finito: %s %s=%s camada %ux", fx.info().key, what, which, side);
                    break;
                }
            };
            check(base, "demonstracao", "-");
            for (u32 p = 0; p < params.count() && side != 1; ++p) {
                const ParamSpec& spec = params.at(p);
                if (component_count(spec.type) == 0 || spec.type == ParamType::Color || spec.type == ParamType::Bool) continue;
                // Upscale: 30000 % passa da textura da GPU e o efeito recusa de propósito.
                for (const bool high : {false, true}) {
                    if (high && tooBig) continue;
                    EffectInstance e = base;
                    for (f32& v : e.params[p].constant.v) v = high ? spec.typed_max() : spec.typed_min();
                    check(e, spec.id, high ? "max" : "min");
                }
            }
            for (const bool high : {false, true}) {   // todos juntos
                if (high && tooBig) continue;
                EffectInstance e = base;
                for (u32 p = 0; p < params.count(); ++p) {
                    const ParamSpec& spec = params.at(p);
                    if (component_count(spec.type) == 0 || spec.type == ParamType::Color || spec.type == ParamType::Enum) continue;
                    for (f32& v : e.params[p].constant.v) v = high ? spec.typed_max() : spec.typed_min();
                }
                check(e, "todos", high ? "max" : "min");
            }
        }
    }
    std::printf("\n    %u quadros, %u com pixel nao finito\n", frames, bad);
    AUREA_CHECK_EQ(bad, 0u);
}
// A camada que nasce da escala 0 com outro efeito depois: a exportação parava neste
// quadro e a prévia mostrava a camada inteira, no tamanho original.
AUREA_TEST(EffectLimits, ZeroScaleBeforeAnotherEffectIsTransparentNotAnError) {
    AUREA_REQUIRE_GPU();
    for (const Vec2 scale : {Vec2{0.0f, 0.0f}, Vec2{0.0f, 100.0f}}) {
        Scene s(64, 36), empty(64, 36);
        const LayerId id = s.image(quadrants(64, 36), 32, 18);
        EffectInstance& t = s.add_effect(id, effect_keys::kTransform);
        t.params[2].constant.v[0] = scale.x;
        t.params[2].constant.v[1] = scale.y;
        s.add_effect(id, effect_keys::kGaussianBlur).params[0].constant.v[0] = 6.0f;
        const FloatImage got = s.render(FrameIndex{0}, 1, true), want = empty.render(FrameIndex{0}, 1, true);
        f32 worst = 0.0f;
        for (usize i = 0; i < got.px.size(); ++i) worst = std::max(worst, std::fabs(got.px[i] - want.px[i]));
        AUREA_CHECK(got.px.size() == want.px.size() && worst < 1e-4f);
    }
}
#endif
