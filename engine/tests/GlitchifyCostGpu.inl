// =============================================================================
//  Custo do Glitchify por ETAPA em 1080p e prova de imagem (opt-in:
//  AUREA_GLITCHIFY_COST=1). Cada variante exercita um caminho diferente da
//  etapa de canal (sentido, força, canal da chave) e os módulos isolados.
//    AUREA_GLITCHIFY_DUMP=pasta   grava o quadro de cada variante
//    AUREA_GLITCHIFY_REF=pasta    compara com uma gravação anterior
// =============================================================================
#if defined(AUREA_TEST_VULKAN)
AUREA_TEST(GlitchifyCostGpu, EveryModuleAt1080p) {
    if (!std::getenv("AUREA_GLITCHIFY_COST")) { std::printf("(AUREA_GLITCHIFY_COST=1 para medir) "); return; }
    AUREA_REQUIRE_GPU();
    using namespace effect_perf;
    using namespace glitchify_reference;
    struct Variant { const char* name; std::vector<std::pair<u32, f32>> set; i64 frame = 30; };
    const Variant variants[] = {
        {"padrao", {}},
        {"cheio", {{kAmount, 100}, {kPositionWiggle, 20}}},
        {"canal", {{kAmount, 100}, {kColorEnabled, 0}, {kImageEnabled, 0}}},
        {"canal_negativo", {{kAmount, 100}, {kChannelScale, -60}, {kScaleSpeed, 0}, {kColorEnabled, 0}, {kImageEnabled, 0}}},
        {"canal_vertical", {{kAmount, 100}, {kScaleVertical, 1}, {kScaleChannel, 2}, {kScaleOffset, 20}, {kColorEnabled, 0}, {kImageEnabled, 0}}},
        {"canal_forte", {{kAmount, 100}, {kChannelScale, 400}, {kScaleSpeed, 0}, {kScaleChannel, 6}, {kColorEnabled, 0}, {kImageEnabled, 0}}},
        {"cor", {{kAmount, 100}, {kChannelEnabled, 0}, {kImageEnabled, 0}}},
        {"cor_curta", {{kAmount, 100}, {kColorOffset, 1}, {kChannelEnabled, 0}, {kImageEnabled, 0}}},
        {"imagem", {{kAmount, 100}, {kChannelEnabled, 0}, {kColorEnabled, 0}}},
        {"imagem_vertical", {{kAmount, 100}, {kVerticalSort, 1}, {kUseNoise, 0}, {kChannelEnabled, 0}, {kColorEnabled, 0}}},
        {"compressao", {{kAmount, 100}, {kCompressionEnabled, 1}, {kChannelEnabled, 0}, {kColorEnabled, 0}, {kImageEnabled, 0}}},
    };
    const char* dump = std::getenv("AUREA_GLITCHIFY_DUMP");
    const char* ref = std::getenv("AUREA_GLITCHIFY_REF");
    constexpr u32 W = 1920, H = 1080;
    gHeaterLabel = "-";
    for (const Variant& v : variants) {
        Scene s(W, H);
        static const ImagePixels kPlate = plate(W, H);
        const LayerId id = s.image(kPlate, W * 0.5f, H * 0.5f);
        EffectInstance& fx = s.add_effect(id, kKey);
        for (const auto& [index, value] : v.set) fx.params[index].constant = ParamValue::scalar(value);
        const std::vector<u8> rgb = srgb8(s.render(FrameIndex{v.frame}, 1, true));
        if (dump) if (std::FILE* f = std::fopen((std::string(dump) + "/" + v.name + ".rgb").c_str(), "wb")) {
            (void)std::fwrite(rgb.data(), 1, rgb.size(), f);
            std::fclose(f);
        }
        std::string verdict;
        if (ref) if (std::FILE* f = std::fopen((std::string(ref) + "/" + v.name + ".rgb").c_str(), "rb")) {
            std::vector<u8> want(rgb.size());
            const bool ok = std::fread(want.data(), 1, want.size(), f) == want.size();
            std::fclose(f);
            u32 worst = 0;
            u64 changed = 0;
            for (usize k = 0; ok && k < rgb.size(); ++k) {
                const u32 d = static_cast<u32>(std::abs(static_cast<i32>(rgb[k]) - static_cast<i32>(want[k])));
                worst = std::max(worst, d);
                changed += d > 0 ? 1u : 0u;
            }
            char text[120];
            std::snprintf(text, sizeof(text), " | imagem: pior %u/255, %.4f%% mudou", worst, 100.0 * static_cast<f64>(changed) / static_cast<f64>(rgb.size()));
            verdict = ok ? text : " | referencia incompleta";
            // Dois casos mudam de propósito: arredondamento no canal vertical e o
            // deslocamento de cor mais curto que um pedaço.
            const f64 part = static_cast<f64>(changed) / static_cast<f64>(rgb.size());
            const std::string_view name = v.name;
            AUREA_CHECK_MSG(ok && (worst <= 1 || (name == "canal_vertical" && worst <= 3) || (name == "cor_curta" && part <= 0.01)), v.name);
        }
        RenderSettings rs;
        rs.gpuTimers = true;
        rs.finalQuality = true;
        rs.dither = false;
        FrameCost best;
        best.gpu = 1e9f;
        for (u32 r = 0; r < 24; ++r) {
            FrameCost c = frame(s, FrameIndex{v.frame}, rs);
            if (r >= 12 && c.gpu < best.gpu) best = std::move(c);
        }
        gpu().backend.wait_idle();
        std::printf("\n    %-16s GPU %8.3f ms, %2u passes%s\n       ", v.name, best.gpu, best.passes, verdict.c_str());
        for (const auto& [label, ms] : best.byPass) std::printf(" %s %.3f", label.c_str() + (std::strncmp(label.c_str(), "glitchify-ref-", 14) ? 0 : 14), ms);
        std::fflush(stdout);
    }
    std::printf("\n");
}
#endif
