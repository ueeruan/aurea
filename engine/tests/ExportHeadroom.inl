// =============================================================================
//  1.2.6 (P0): "o app fecha ao exportar" no iPhone, com um efeito simples.
//
//  O iOS mata o processo no limite de memória sem nenhuma alocação falhar. O
//  motor lê a folga e recusa a textura que passaria do piso; daí a recuperação
//  de sempre (soltar caches, cena em etapas) termina o vídeo. Aqui a folga é
//  dada pelo teste: sobrando, apertada e quase no fim.
// =============================================================================
AUREA_TEST(ExportHeadroom, OneSimpleEffectAt1080pFinishesWithAlmostNoMemoryLeft) {
    if (!gpu_ok()) { std::printf("(sem GPU Vulkan: pulado) "); return; }
    std::vector<u64> expected;
    for (const u64 megabytes : {4096ull, 420ull, 200ull}) {
        const std::atomic<u64> room{megabytes << 20};
        gRigExportHeadroom = &room;
        SyntheticConfig cfg;
        cfg.width = 1920; cfg.height = 1080; cfg.gop = 30;
        cfg.pattern = SyntheticPattern::FrameGray;
        constexpr i64 kFrames = 24;
        {
            Rig r(cfg, 30.0, kFrames, 3);
            gRigExportHeadroom = nullptr;
            AUREA_CHECK(r.ok);
            if (!r.ok) return;
            AUREA_CHECK(r.add_effect(r.video_layer(), effect_keys::kGlow) != nullptr);
            const Outcome o = run_export(r, 1080, 30, false, 120);
            AUREA_CHECK_MSG(o.finished && o.p.result == Errc::Ok, "o video tinha de terminar");
            AUREA_CHECK(r.cap.finished && !r.cap.aborted);
            AUREA_CHECK_EQ(r.cap.hashes.size(), static_cast<usize>(kFrames));
            AUREA_CHECK(r.cap.ptsMonotonic);
            u32 same = 0;
            std::vector<u64> got(r.cap.hashes.begin(), r.cap.hashes.end());
            if (expected.empty()) expected = got;
            for (usize i = 0; i < std::min(got.size(), expected.size()); ++i) same += got[i] == expected[i];
            std::printf("\n    folga %llu MB: %.1f s, %u quadros, %u iguais ao de memoria sobrando",
                static_cast<unsigned long long>(megabytes), o.seconds, o.p.framesDone, same);
            AUREA_CHECK_MSG(same == expected.size(), "a guarda nao pode mudar a imagem");
        }
    }
}
