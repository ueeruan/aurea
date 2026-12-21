// =============================================================================
//  1.2.4 (bug 1 do Discord): Time Slice, Tempo amplo (WideTime) e Bolas (Ball
//  Action) derrubavam o app. Mede a memória de GPU que cada efeito pede num
//  vídeo 1080p/4K e numa pré-composição: quadros guardados, planos de upload
//  e texturas do grafo do quadro.
// =============================================================================

namespace temporal_memory {

struct Probe {
    u64 used = 0;        ///< memória de GPU viva depois do quadro (backend)
    u64 transient = 0;   ///< texturas do grafo do quadro (físicas distintas)
    u64 slices = 0;      ///< faixas guardadas (TimeSlice/Tempo amplo)
    u32 textures = 0, buffers = 0;
    u64 reserved = 0;
    u32 sliceW = 0, sliceH = 0;
    bool done = false;
};

inline Probe probe_frame(Scene& s, FrameIndex t, bool finalQuality, u32 den = 1) {
    Gpu& g = gpu();
    const SliceFrame f = time_slice_frame(s, t, false, finalQuality, den);
    Probe p;
    const GpuMemoryStats ms = g.backend.memory_stats();
    p.used = ms.usedBytes;
    p.textures = ms.textureCount;
    p.buffers = ms.bufferCount;
    p.reserved = ms.reservedBytes;
    p.transient = g.renderer.graph_stats().transientBytes;
    const HeavyStats hs = g.renderer.heavy_stats();
    p.slices = hs.sliceCacheBytes;
    p.sliceW = hs.lastSliceWidth;
    p.sliceH = hs.lastSliceHeight;
    p.done = f.exactVideo && !f.incomplete;
    return p;
}

/// O pior quadro até a prévia parada (ou o export) fechar todas as amostras.
inline Probe probe_settle(Scene& s, FrameIndex t, bool finalQuality, u32 den = 1, int maxFrames = 400) {
    Probe worst;
    for (int i = 0; i < maxFrames; ++i) {
        const Probe p = probe_frame(s, t, finalQuality, den);
        worst.used = std::max(worst.used, p.used);
        worst.transient = std::max(worst.transient, p.transient);
        worst.slices = std::max(worst.slices, p.slices);
        worst.textures = std::max(worst.textures, p.textures);
        worst.buffers = std::max(worst.buffers, p.buffers);
        worst.reserved = std::max(worst.reserved, p.reserved);
        worst.sliceW = p.sliceW; worst.sliceH = p.sliceH;
        if (p.done) { worst.done = true; break; }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return worst;
}

inline u64 mb(u64 b) { return b >> 20; }

inline void print_probe(const char* name, u64 base, const Probe& p) {
    std::printf("\n    %-44s +%5llu MB vivos (grafo %4llu MB, faixas %4llu MB %ux%u, %u texturas, %u buffers, reservado %llu MB)%s", name,
                static_cast<unsigned long long>(mb(p.used > base ? p.used - base : 0)),
                static_cast<unsigned long long>(mb(p.transient)), static_cast<unsigned long long>(mb(p.slices)),
                p.sliceW, p.sliceH, p.textures, p.buffers, static_cast<unsigned long long>(mb(p.reserved)), p.done ? "" : " [incompleto]");
}

inline SyntheticConfig video_cfg(u32 w, u32 h) {
    SyntheticConfig cfg;
    cfg.width = w;
    cfg.height = h;
    cfg.frameCount = 240;
    cfg.gop = 30;
    cfg.pattern = SyntheticPattern::FrameGray;
    return cfg;
}

/// Vídeo `w`×`h` numa composição do mesmo tamanho; `nested` = dentro de uma
/// pré-composição (o efeito vai na camada da pré-composição).
inline LayerId temporal_scene(Scene& s, u32 w, u32 h, bool nested) {
    const LayerId video = s.video(video_cfg(w, h), w * 0.5f, h * 0.5f);
    if (!nested) return video;
    auto& timeline = s.project.timeline();
    const CompositionId childId = timeline.create_composition("pre", w, h, 30.0);
    s.comp = timeline.composition(timeline.root());
    Composition* child = timeline.composition(childId);
    const LayerId inner = child->add_layer(LayerKind::Video, "video");
    *child->layer(inner) = *s.comp->layer(video);
    s.comp->remove_layer(video);
    const LayerId id = s.comp->add_layer(LayerKind::Composition, "pre");
    Layer* l = s.comp->layer(id);
    l->nested.composition = childId;
    l->end = FrameIndex{240};
    l->transform.anchor = Vec3{w * 0.5f, h * 0.5f, 0};
    l->transform.position = Vec3{w * 0.5f, h * 0.5f, 0};
    return id;
}

} // namespace temporal_memory

// Memória de GPU pedida por quadro (prévia ao adicionar, prévia parada até
// fechar e export até fechar), acima da mesma cena sem o efeito. Antes da
// correção (20/12/2026, host com NVIDIA): Tempo amplo 30+30 em 4K +6 GB no
// 1o quadro e +9,7 GB parado; em 1080p +1,9 GB; TimeSlice 32+interpolar
// 1080p +1,5 GB; Tempo amplo 30+30 numa pré-composição 1080p +1,2 GB e 61
// decoders. Depois: ~0,1–0,55 GB e no máximo 8 instantes com vídeo.
AUREA_TEST(Gpu, TemporalEffectsMemoryStaysBounded) {
    AUREA_REQUIRE_GPU();
    using namespace temporal_memory;
    struct Case { const char* name; u32 w, h; bool nested; int kind; bool max; };
    // kind: 0 TimeSlice, 1 Tempo amplo, 2 Bolas (o Ball Action)
    const Case cases[] = {
        {"TimeSlice 12 (padrao) 1080p", 1920, 1080, false, 0, false},
        {"TimeSlice 32+interp 1080p", 1920, 1080, false, 0, true},
        {"TimeSlice 12 (padrao) 4K", 3840, 2160, false, 0, false},
        {"Tempo amplo 3+3 (padrao) 1080p", 1920, 1080, false, 1, false},
        {"Tempo amplo 30+30 nativo 1080p", 1920, 1080, false, 1, true},
        {"Tempo amplo 30+30 nativo 4K", 3840, 2160, false, 1, true},
        {"Bolas (demo) 1080p", 1920, 1080, false, 2, false},
        {"Bolas espaco 1 tam 400 1080p", 1920, 1080, false, 2, true},
        {"Bolas (demo) 4K", 3840, 2160, false, 2, false},
        {"TimeSlice 12 pre-comp 1080p", 1920, 1080, true, 0, false},
        {"Tempo amplo 30+30 pre-comp 1080p", 1920, 1080, true, 1, true},
    };
    Renderer& r = gpu().renderer;
    for (const Case& c : cases) {
        Scene s(c.w, c.h, 30.0);
        const LayerId id = temporal_scene(s, c.w, c.h, c.nested);
        r.release_project_resources();
        r.reset_heavy_stats();
        gpu().backend.wait_idle();
        const Probe base = probe_settle(s, FrameIndex{60}, false);
        if (c.kind == 0) {
            EffectInstance& e = s.add_effect(id, effect_keys::kTimeSlice);
            if (c.max) { e.params[1].constant = ParamValue::scalar(32.0f); e.params[3].constant = ParamValue::boolean(true); }
        } else if (c.kind == 1) {
            EffectInstance& e = s.add_effect(id, effect_keys::kWideTime);
            if (c.max) {
                e.params[0].constant = ParamValue::scalar(30.0f);
                e.params[1].constant = ParamValue::scalar(30.0f);
                e.params[2].constant = ParamValue::boolean(true);
            }
        } else {
            EffectInstance& e = s.add_effect(id, effect_keys::kBallGrid);
            e.params[5].constant = ParamValue::scalar(c.max ? 1.0f : 6.0f);
            e.params[1].constant = ParamValue::scalar(3.0f);
            e.params[2].constant = ParamValue::scalar(28.0f);
            e.params[0].constant = ParamValue::scalar(5.0f);
            if (c.max) e.params[6].constant = ParamValue::scalar(400.0f);
        }
        const u32 openedBefore = s.factory ? s.factory->opened.load() : 0u;
        const Probe first = probe_frame(s, FrameIndex{60}, false);
        const Probe preview = probe_settle(s, FrameIndex{60}, false);
        const u32 openedPreview = (s.factory ? s.factory->opened.load() : 0u) - openedBefore;
        // Trocar de efeito: tirado o efeito, as faixas da camada saem no quadro seguinte.
        Layer* layer = s.comp->layer(id);
        const std::vector<EffectInstance> saved = layer->effects;
        layer->effects.clear();
        (void)probe_frame(s, FrameIndex{60}, false);
        const Probe removed = probe_frame(s, FrameIndex{60}, false);
        layer->effects = saved;
        r.release_project_resources();
        gpu().backend.wait_idle();
        const Probe exported = probe_settle(s, FrameIndex{60}, true);
        std::printf("\n  %s (base %llu MB, %u decoder(s) a mais)", c.name, static_cast<unsigned long long>(mb(base.used)),
                    openedPreview);
        print_probe("1o quadro da previa (ao adicionar)", base.used, first);
        print_probe("previa parada ate fechar", base.used, preview);
        print_probe("sem o efeito (trocado)", base.used, removed);
        print_probe("export ate fechar", base.used, exported);
        AUREA_CHECK_MSG(preview.done && exported.done, "a prévia parada e o export deviam fechar todas as amostras");
        // Teto: as faixas guardadas, os planos de upload de um quadro (64 MB)
        // e quatro alvos do tamanho da composição para o grafo do quadro.
        const u64 comp = static_cast<u64>(c.w) * c.h * 8u;
        const u64 limit = r.slice_cache_budget() + (64ull << 20) + 4u * comp + (32ull << 20);
        const u64 worst = std::max({first.used, preview.used, exported.used});
        AUREA_CHECK_MSG(worst <= base.used + limit, "o efeito pediu memória de GPU acima do teto");
        AUREA_CHECK(std::max({first.slices, preview.slices, exported.slices}) <= r.slice_cache_budget());
        if (c.kind != 2 && !c.nested) {
            AUREA_CHECK_MSG(removed.used <= base.used + 4u * comp + (32ull << 20),
                            "sem o efeito, as faixas da camada deviam sair");
        }
        if (c.nested) AUREA_CHECK_MSG(openedPreview <= 9, "cada instante da pré-composição abria um decoder");
        r.release_project_resources();
        gpu().backend.wait_idle();
    }
}
