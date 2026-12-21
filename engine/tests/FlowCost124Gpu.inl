// 1.2.4 (item 9 da lista do Discord): custo por quadro do Remapear tempo com
// "Movimento", do Retime óptico e do Motion Blur por vetores em 1080p, no
// export, na prévia parada e na prévia tocando (AUREA_FLOW_AS_PLAYING=1 faz
// o render_offscreen da prévia seguir as regras da reprodução — só medida).
// Opt-in: AUREA_FLOW_COST=1 (mede; não compara nada). Saída em
// AUREA_FLOW_COST_OUT (tsv) se dada.
namespace {
struct FlowCostRow {
    std::string scene, mode;
    f64 wallMs = 0, wallMax = 0, gpuMs = 0, mediaMs = 0;
    u32 frames = 0;
};

FlowCostRow flow_cost_run(FlowTimeRig& rig, const char* scene, const char* mode, bool preview, i64 first, bool noCache) {
    // Três quadros seguidos, em ciclo (o mesmo quadro duas vezes não desenha de
    // novo), o MENOR de 12: a GPU do PC é dividida com o emulador e com os
    // testes de outras sessões, e o mínimo é o número que não depende disso.
    FlowCostRow row;
    row.scene = scene;
    row.mode = mode;
    rig.e.set_offscreen_timers(true);
    // Sem o cache do par: todo quadro calcula os vetores (o caso do desfoque
    // em 1×, onde cada quadro tem um par novo, e o pior caso do retime).
    rig.e.set_flow_cache_enabled(!noCache);
    std::vector<f64> works, gpus;
    for (int k = 0; k < 15; ++k) {
        Command seek;
        seek.type = CommandType::PlaybackSeek;
        seek.seek.time = tick_at(FrameIndex{first + k % 3}, 30.0);
        AUREA_CHECK(rig.e.submit_commands(&seek, 1) == 1);
        bool ok = false;
        f64 ms = 0.0;
        for (int attempt = 0; attempt < 4 && !ok; ++attempt) {
            const auto t0 = std::chrono::steady_clock::now();
            ok = rig.e.render_offscreen(rig.target, rig.w, rig.h, preview).ok();
            ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
        }
        AUREA_CHECK(ok);
        if (k < 3) continue;   // aquece pipelines, decoder e o cache do par
        const Engine::OffscreenMeasure m = rig.e.last_offscreen_measure();
        // A fonte sintética "decodifica" na CPU: o tempo esperando por ela não
        // é do efeito.
        works.push_back(std::max(0.0, ms - m.mediaWaitMs));
        row.mediaMs += m.mediaWaitMs;
        if (m.gpuMeasured) gpus.push_back(m.gpuMs);
        ++row.frames;
    }
    std::sort(works.begin(), works.end());
    std::sort(gpus.begin(), gpus.end());
    row.wallMs = works.empty() ? 0.0 : works.front();
    row.wallMax = works.empty() ? 0.0 : works[works.size() / 2];   // mediana
    row.gpuMs = gpus.empty() ? 0.0 : gpus.front();
    if (row.frames) row.mediaMs /= row.frames;
    rig.e.set_offscreen_timers(false);
    rig.e.set_flow_cache_enabled(true);
    return row;
}

void flow_cost_env(const char* name, const char* value) {
#ifdef _WIN32
    _putenv_s(name, value ? value : "");
#else
    if (value) setenv(name, value, 1); else unsetenv(name);
#endif
}
} // namespace

AUREA_TEST(FlowCost124Gpu, PerFrameCost1080p) {
    if (!std::getenv("AUREA_FLOW_COST")) { std::printf("(AUREA_FLOW_COST=1 para medir) "); return; }
    AUREA_REQUIRE_GPU();
    std::vector<FlowCostRow> rows;
    HeroScene scene;            // objeto rápido sobre panorâmica: vetores em todo o quadro
    scene.pan = -40.0;
    scene.radius = 90.0; scene.vx = 70.0; scene.vy = 12.0; scene.startX = 300.0; scene.startY = 560.0;
    SyntheticConfig cfg = hero_clip(scene);
    cfg.frameCount = 90;
    struct Mode { const char* name; bool preview; bool playing; };
    const Mode modes[3] = {{"export", false, false}, {"previa-parada", true, false}, {"previa-tocando", true, true}};
    constexpr i64 kFirst = 41;   // 25%: 10,25 / 10,5 / 10,75 da fonte (o par 10 → 11)
    enum Scene { Plain, Remap, RemapBlur, Retime25, Retime25NoCache, Retime50, VBlur, Retime25VBlur, kScenes };
    static const char* const kNames[kScenes] = {"sem-efeito", "remap25-movimento", "remap25-mov+desfoque",
                                                "retime25-deforma", "retime25-sem-cache", "retime50-padrao",
                                                "vblur-padrao-sem-cache", "retime25+vblur"};
    // Antes (regras da 1.2.3, AUREA_FLOW_124_OFF) e depois, no mesmo processo;
    // o PSNR compara o último quadro das duas (o desenho aprovado não muda).
    auto psnr = [](const std::vector<u16>& x, const std::vector<u16>& y) {
        f64 acc = 0.0;
        usize n = 0;
        for (usize i = 0; i + 3 < x.size() && i + 3 < y.size(); i += 4)
            for (usize c = 0; c < 3; ++c) {
                const f64 d = (srgb_encode(half_to_float(x[i + c])) - srgb_encode(half_to_float(y[i + c]))) * 255.0;
                acc += d * d;
                ++n;
            }
        const f64 mse = n ? acc / static_cast<f64>(n) : 0.0;
        return mse <= 1e-12 ? 99.0 : 10.0 * std::log10(255.0 * 255.0 / mse);
    };
    for (const Mode& md : modes) {
        flow_cost_env("AUREA_FLOW_AS_PLAYING", md.playing ? "1" : nullptr);
        for (u32 s = 0; s < kScenes; ++s) {
            // v = 2 (só tocando): a 1.2.4 sem o desfoque em meia resolução.
            std::vector<u16> last[3];
            for (u32 v = 0; v < (md.playing ? 3u : 2u); ++v) {
                flow_cost_env("AUREA_FLOW_124_OFF", v == 0 ? "1" : nullptr);
                flow_cost_env("AUREA_FLOW_HALF_BLUR_OFF", v == 2 ? "1" : nullptr);
                FlowTimeRig rig(cfg);
                const u64 id = rig.layer;
                if (s == Remap || s == RemapBlur) {
                    AUREA_CHECK(rig.e.set_time_remap(id, true));
                    AUREA_CHECK(rig.e.set_time_remap_value(id, 0, 0.0f));
                    AUREA_CHECK(rig.e.set_time_remap_value(id, 200, 50.0f));   // 25%
                    AUREA_CHECK(rig.e.set_frame_blend(id, 2));
                    if (s == RemapBlur) AUREA_CHECK(rig.e.set_vector_blur(id, 1.0f));
                }
                if (s == Retime25 || s == Retime25NoCache || s == Retime50 || s == Retime25VBlur) {
                    EffectInstance* fx = rig.add(effect_keys::kOpticalRetime);
                    AUREA_CHECK(fx != nullptr);
                    if (fx && s != Retime50) fx->params[2].constant = ParamValue::scalar(25.0f);
                }
                if (s == VBlur || s == Retime25VBlur) AUREA_CHECK(rig.add(effect_keys::kVectorMotionBlur) != nullptr);
                FlowCostRow row = flow_cost_run(rig, kNames[s], md.name, md.preview, kFirst,
                                                s == Retime25NoCache || s == VBlur || s == Retime50);
                row.mode += v == 0 ? "/antes" : (v == 1 ? "/depois" : "/depois-inteiro");
                AUREA_CHECK(rig.e.gpu()->read_texture(rig.target, rig.half.data(), rig.w * 8).ok());
                last[v] = rig.half;
                std::printf("    %-22s %-22s %7.2f ms/quadro (mediana %7.2f) | GPU %6.2f ms | fonte %5.1f ms\n",
                            row.scene.c_str(), row.mode.c_str(), row.wallMs, row.wallMax, row.gpuMs, row.mediaMs);
                rows.push_back(row);
            }
            std::printf("    %-22s %-22s PSNR antes x depois %.2f dB\n", kNames[s], md.name, psnr(last[0], last[1]));
            if (md.playing)
                std::printf("    %-22s %-22s PSNR meia x inteira %.2f dB\n", kNames[s], md.name, psnr(last[2], last[1]));
        }
    }
    flow_cost_env("AUREA_FLOW_124_OFF", nullptr);
    flow_cost_env("AUREA_FLOW_HALF_BLUR_OFF", nullptr);
    flow_cost_env("AUREA_FLOW_AS_PLAYING", nullptr);
    if (const char* out = std::getenv("AUREA_FLOW_COST_OUT")) {
        if (FILE* f = std::fopen(out, "w")) {
            std::fprintf(f, "cena\tmodo\tms_quadro\tms_max\tgpu_ms\tfonte_ms\n");
            for (const FlowCostRow& r : rows)
                std::fprintf(f, "%s\t%s\t%.3f\t%.3f\t%.3f\t%.3f\n", r.scene.c_str(), r.mode.c_str(), r.wallMs, r.wallMax, r.gpuMs, r.mediaMs);
            std::fclose(f);
        }
    }
}
