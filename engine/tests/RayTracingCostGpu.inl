// =============================================================================
//  Custo do traçado de raios por ETAPA em 1080p (opt-in: AUREA_RT_COST=1).
//
//  Cenas próprias, sempre com um objeto andando (a cena parada sai do cache):
//   · estúdio: 14 peças, chão espelhado e duas luzes de ponto;
//   · cheia: 160 peças em volta da câmera (o que a sonda paga em desenhos).
//  Mede desligado / Médio / Alto, prévia e vídeo; a mediana de 24 quadros. As
//  imagens vão para AUREA_RT_COST_DIR (para comparar antes e depois).
// =============================================================================
namespace rt_cost {
using rt_test::box;

Layer* piece(Scene3DRig& rig, scene3d::Shape3DKind kind, Vec3 pos, Vec3 scale, Vec3 color, f32 metallic, f32 roughness) {
    const Result<u64> id = rig.e.add_shape3d(static_cast<u32>(kind), "Peca");
    AUREA_CHECK(id.ok());
    Layer* l = id.ok() ? current_comp(rig.e)->layer(LayerId::unpack(*id)) : nullptr;
    if (!l) return nullptr;
    l->transform.position = pos;
    l->transform.scale = scale;
    l->model.materials.clear();
    for (u32 i = 0; i < scene3d::kShape3DMaxParts; ++i) {
        MaterialOverride m;
        m.materialIndex = i;
        m.mask = 1 | 2 | 4;
        m.baseColor = Vec4{color.x, color.y, color.z, 1.0f};
        m.metallic = metallic;
        m.roughness = roughness;
        l->model.materials.push_back(m);
    }
    return l;
}

void slide(Layer* l, f32 from, f32 to) {
    if (!l) return;
    Track& x = l->tracks.get_or_create(TrackProperty::PositionX);
    x.set(FrameIndex{0}, from);
    x.set(FrameIndex{30}, to);
}

void studio(Scene3DRig& rig) {
    using K = scene3d::Shape3DKind;
    AUREA_CHECK(rig.e.set_studio_environment(1).ok());
    (void)rig.e.add_light(0);
    (void)rig.e.add_light(1);
    box(rig, "Chao", Vec3{960, 900, 900}, Vec3{30.0f, 0.2f, 24.0f}, Vec3{}, Vec3{0.9f, 0.9f, 0.92f}, 1.0f, 0.08f);
    static const K kinds[6] = {K::Sphere, K::Torus, K::Cylinder, K::Diamond, K::Capsule, K::Star};
    for (u32 i = 0; i < 12; ++i) {
        const f32 x = 260.0f + 130.0f * static_cast<f32>(i), z = i & 1 ? 1000.0f : 620.0f;
        Layer* l = piece(rig, kinds[i % 6], Vec3{x, 760, z}, Vec3{1.5f, 1.5f, 1.5f},
                         Vec3{0.25f + 0.06f * static_cast<f32>(i), 0.45f, 0.9f - 0.06f * static_cast<f32>(i)},
                         i % 3 == 0 ? 1.0f : 0.0f, 0.08f + 0.07f * static_cast<f32>(i));
        if (i == 4) slide(l, x - 60.0f, x + 60.0f);
    }
    box(rig, "Parede", Vec3{960, 400, 2600}, Vec3{9.0f, 4.0f, 0.3f}, Vec3{}, Vec3{0.75f, 0.2f, 0.15f}, 0.0f, 0.7f);
}

void crowded(Scene3DRig& rig) {
    using K = scene3d::Shape3DKind;
    AUREA_CHECK(rig.e.set_studio_environment(2).ok());
    (void)rig.e.add_light(0);
    static const K kinds[5] = {K::Cube, K::Sphere, K::Torus, K::Star, K::Diamond};
    for (u32 i = 0; i < 160; ++i) {
        // Anéis em volta da câmera (ela olha para +Z a partir de z < 0).
        const f32 ring = static_cast<f32>(i / 32), a = 6.2831853f * static_cast<f32>(i % 32) / 32.0f + ring * 0.1f;
        const Vec3 at{960.0f + std::cos(a) * (1500.0f + 300.0f * ring), 160.0f + 190.0f * ring,
                      -1290.0f + std::sin(a) * (1500.0f + 300.0f * ring)};
        Layer* l = piece(rig, kinds[i % 5], at, Vec3{1.2f, 1.2f, 1.2f},
                         Vec3{0.3f + 0.1f * ring, 0.6f, 0.95f - 0.15f * ring}, i % 4 ? 0.0f : 1.0f, 0.1f + 0.15f * ring);
        if (i == 8) slide(l, at.x - 80.0f, at.x + 80.0f);
    }
}
} // namespace rt_cost

AUREA_TEST(Scene3DRayTracingCost, EveryStageAt1080p) {
    if (!std::getenv("AUREA_RT_COST")) { std::printf("(AUREA_RT_COST=1 para medir) "); return; }
    AUREA_REQUIRE_GPU();
    using namespace rt_cost;
    const char* dir = std::getenv("AUREA_RT_COST_DIR");
    const char* only = std::getenv("AUREA_RT_COST_ONLY");
    const u32 W = 1920, H = 1080;
    for (const bool full : {false, true}) {
        const char* scene = full ? "cheia" : "estudio";
        if (only && std::strcmp(only, scene) != 0) continue;
        Scene3DRig rig(W, H);
        if (full) crowded(rig); else studio(rig);
        TextureDesc td;
        td.width = W; td.height = H;
        td.format = SurfaceFormat::RGBA16F;
        td.sampled = true; td.renderTarget = true; td.transferSrc = true;
        const auto target = rig.e.gpu()->create_texture(td);
        AUREA_CHECK(target.ok());
        if (!target.ok()) return;
        const char* quick = std::getenv("AUREA_RT_COST_MODE");   // só um modo, só a prévia
        for (const bool preview : {true, false}) for (const u32 mode : {0u, 1u, 2u}) {
            if (quick && (!preview || std::strtoul(quick, nullptr, 10) != mode)) continue;
            rt_test::set_rt(rig, mode);
            rig.e.set_offscreen_timers(true);
            std::vector<f64> gpu, cpu;
            std::vector<std::pair<std::string, std::vector<f64>>> passes;
            u32 draws = 0;
            // 24 quadros para a GPU subir o relógio (e as pipelines nascerem), 24 medidos.
            for (int k = 0; k < 48; ++k) {
                seek_frame(rig.e, 1 + k % 24);
                bool ok = false;
                for (int attempt = 0; attempt < 6 && !ok; ++attempt) ok = rig.e.render_offscreen(*target, W, H, preview).ok();
                AUREA_CHECK(ok);
                if (k < 24) continue;
                const Engine::OffscreenMeasure m = rig.e.last_offscreen_measure();
                gpu.push_back(m.gpuMs);
                cpu.push_back(m.prepareMs + m.recordMs + m.submitMs);
                GpuTiming t[64];
                const u32 n = rig.e.last_offscreen_gpu_passes(t, 64);
                std::vector<std::pair<std::string, f64>> sums;
                for (u32 i = 0; i < n; ++i) {
                    const std::string label = t[i].label ? t[i].label : "?";
                    auto it = std::find_if(sums.begin(), sums.end(), [&](const auto& s) { return s.first == label; });
                    if (it == sums.end()) sums.emplace_back(label, t[i].ms); else it->second += t[i].ms;
                }
                for (const auto& s : sums) {
                    auto it = std::find_if(passes.begin(), passes.end(), [&](const auto& p) { return p.first == s.first; });
                    if (it == passes.end()) passes.push_back({s.first, {s.second}}); else it->second.push_back(s.second);
                }
                draws = rig.e.renderer().scene_renderer().stats().rayTracingDraws;
            }
            rig.e.set_offscreen_timers(false);
            auto median = [](std::vector<f64> v) { if (v.empty()) return 0.0; std::sort(v.begin(), v.end()); return v[v.size() / 2]; };
            std::sort(passes.begin(), passes.end(), [&](const auto& a, const auto& b) { return median(a.second) > median(b.second); });
            static const char* names[3] = {"desligado", "medio", "alto"};
            std::printf("\n  %s %s %s: GPU %.2f ms | CPU %.2f ms | desenhos da sonda %u\n     ", scene, preview ? "previa" : "video",
                        names[mode], median(gpu), median(cpu), draws);
            for (usize i = 0; i < passes.size() && i < 9; ++i)
                if (median(passes[i].second) >= 0.03) std::printf(" %s %.2f", passes[i].first.c_str(), median(passes[i].second));
            std::fflush(stdout);
            if (dir) {
                seek_frame(rig.e, 12);
                const Image8 img = rig.capture(W, preview);
                char name[260];
                std::snprintf(name, sizeof(name), "%s/%s_%s_%u.png", dir, scene, preview ? "previa" : "video", mode);
                (void)write_png(name, img);
            }
        }
        rig.e.gpu()->destroy_texture(*target);
    }
    std::printf("\n");
}
