// =============================================================================
//  Aurea / tests / test_perf_stress.cpp
//
//  18/12/2026 (pedido do dono: "a edição deve ser leve, sem travar mesmo com
//  MUITOS 3D pesados e milhares de efeitos"). Projeto de estresse com o motor e
//  a GPU Vulkan reais do host: N modelos glTF pesados + M camadas de imagem com
//  10 efeitos cada. Mede o que a pessoa sente ao editar:
//    - quadro da prévia (CPU do prepare + GPU), com a escala que o AUTO escolher;
//    - um passo de arrasto de slider (EffectSetParam), um passo de transform,
//      adicionar efeito, desfazer e refazer;
//    - quanto a interface espera o lock do modelo (read_status e um comando)
//      enquanto a prévia desenha em outra thread.
//  Só roda com AUREA_STRESS=1 (é pesado); AUREA_STRESS_MODELS / _LAYERS mudam
//  o tamanho.
// =============================================================================
#include "TestFramework.hpp"
#include "CaptureRetry.hpp"

#if defined(AUREA_TEST_VULKAN)

#include "VulkanBackend.hpp"

#include "aurea/Engine.hpp"
#include "aurea/command/History.hpp"
#include "aurea/effects/EffectRegistry.hpp"
#include "aurea/effects/Parameter.hpp"
#include "aurea/project/Project.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

using namespace aurea;

namespace {

f64 now_ms() {
    return std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

u32 env_u32(const char* name, u32 fallback) {
    const char* v = std::getenv(name);
    if (!v || !*v) return fallback;
    return static_cast<u32>(std::strtoul(v, nullptr, 10));
}

struct Stat { f64 p50 = 0, p95 = 0, max = 0; };
Stat stat_of(std::vector<f64> v) {
    Stat s;
    if (v.empty()) return s;
    std::sort(v.begin(), v.end());
    s.p50 = v[v.size() / 2];
    s.p95 = v[std::min(v.size() - 1, v.size() * 95 / 100)];
    s.max = v.back();
    return s;
}
void print(const char* what, const Stat& s) {
    std::printf("\n    %-44s p50 %8.2f  p95 %8.2f  max %8.2f ms", what, s.p50, s.p95, s.max);
}

bool add_demo_effect(Engine& e, Layer* l, const char* key) {
    const EffectTypeId type = effect_type_id(key);
    const Effect* fx = e.effects().find(type);
    const ParameterRegistry* params = e.effects().params(type);
    if (!fx || !params || !l) return false;
    EffectInstance inst;
    inst.id = l->alloc_effect_id();
    inst.type = type;
    initialize_instance(inst, *params);
    std::vector<ParamValue> values(params->count());
    for (u32 p = 0; p < params->count(); ++p) values[p] = inst.params[p].constant;
    if (fx->demo_values(inst, values)) {
        for (u32 p = 0; p < params->count(); ++p) inst.params[p].constant = values[p];
    }
    l->effects.push_back(std::move(inst));
    return true;
}

std::vector<u8> plate(u32 w, u32 h, u32 seed) {
    std::vector<u8> px(static_cast<usize>(w) * h * 4);
    for (u32 y = 0; y < h; ++y)
        for (u32 x = 0; x < w; ++x) {
            u8* p = &px[(static_cast<usize>(y) * w + x) * 4];
            p[0] = static_cast<u8>((x * 255 / w + seed * 37) & 255);
            p[1] = static_cast<u8>((y * 255 / h + seed * 11) & 255);
            p[2] = static_cast<u8>(((x ^ y) + seed) & 255);
            p[3] = 255;
        }
    return px;
}

} // namespace

AUREA_TEST(PerfStress, HeavyProjectEditingStaysLight) {
    const char* on = std::getenv("AUREA_STRESS");
    if (!on || !*on || *on == '0') {
        std::printf("(pulado: AUREA_STRESS=1 para medir) ");
        return;
    }
    const u32 models = env_u32("AUREA_STRESS_MODELS", 40);
    const u32 layers = env_u32("AUREA_STRESS_LAYERS", 200);
    const u32 fxPerLayer = 10;

    Engine e;
    EngineConfig ec;
    ec.backend = new vk::Backend();
    ec.backendConfig.enableValidation = false;
    ec.backendConfig.framesInFlight = 2;
    ec.workerCount = 4;
    ec.disableAutosave = true;
    ec.memoryBudgetBytes = 2048ull << 20;
    AUREA_CHECK(e.initialize(ec).ok());
    AUREA_CHECK(e.new_project(1920, 1080, 30.0, "estresse").ok());
    if (!e.gpu()) return;
    Composition* comp = e.project()->timeline().composition(e.project()->timeline().current());
    comp->set_duration(FrameIndex{300});

    // ---- montar ----
    const f64 tBuild0 = now_ms();
    const std::string helmet = std::string(AUREA_TEST_DATA_DIR) + "/gltf/DamagedHelmet.glb";
    const std::string fox = std::string(AUREA_TEST_DATA_DIR) + "/gltf/Fox.glb";
    std::vector<u64> modelIds;
    for (u32 i = 0; i < models; ++i) {
        ModelImport mi;
        mi.path = (i % 4 == 3) ? fox : helmet;
        auto id = e.import_model(mi);
        if (!id.ok()) {
            if (modelIds.size() + 30 > i) std::printf("\n    modelo %u recusado: %.*s | %.*s", i, (int)id.status().message().size(), id.status().message().data(), (int)id.status().detail().size(), id.status().detail().data());
            continue;
        }
        modelIds.push_back(*id);
        Layer* l = comp->layer(LayerId::unpack(*id));
        l->transform.position.x = 160.0f + 200.0f * static_cast<f32>(i % 9);
        l->transform.position.y = 140.0f + 200.0f * static_cast<f32>((i / 9) % 5);
        Track& rot = l->tracks.get_or_create(TrackProperty::RotationY);
        rot.set(FrameIndex{0}, 0.0f);
        rot.set(FrameIndex{300}, 360.0f);
    }
    const f64 tModels = now_ms();
    static const char* kFx[] = {
        effect_keys::kExposure, effect_keys::kSaturation, effect_keys::kGaussianBlur, effect_keys::kGlow,
        effect_keys::kCurves,   effect_keys::kInvert,     effect_keys::kSharpen,      effect_keys::kColorama,
        effect_keys::kWaveWarp, effect_keys::kLumaKey,
    };
    std::vector<u64> layerIds;
    for (u32 i = 0; i < layers; ++i) {
        const std::vector<u8> px = plate(256, 144, i);
        auto id = e.import_image(px.data(), 256, 144, "camada");
        if (!id.ok()) {
            if (i < 3 || i == layers - 1) std::printf("\n    camada %u recusada: %.*s | %.*s", i, (int)id.status().message().size(), id.status().message().data(), (int)id.status().detail().size(), id.status().detail().data());
            continue;
        }
        layerIds.push_back(*id);
        Layer* l = comp->layer(LayerId::unpack(*id));
        l->end = FrameIndex{300};
        l->transform.position.x = static_cast<f32>(64 + (i * 97) % 1800);
        l->transform.position.y = static_cast<f32>(48 + (i * 53) % 1000);
        l->transform.scale = Vec3{0.5f, 0.5f, 1};
        Track& px2 = l->tracks.get_or_create(TrackProperty::PositionX);
        px2.set(FrameIndex{0}, l->transform.position.x);
        px2.set(FrameIndex{300}, l->transform.position.x + 120.0f);
        for (u32 k = 0; k < fxPerLayer; ++k) (void)add_demo_effect(e, l, kFx[(i + k) % fxPerLayer]);
    }
    const f64 tBuild1 = now_ms();
    {
        Command seek;
        seek.type = CommandType::PlaybackSeek;
        seek.seek.time = tick_at(FrameIndex{0}, 30.0);
        (void)e.apply_command(seek);
    }
    u32 fxTotal = 0;
    comp->layers().for_each([&](LayerId, const Layer& l) { fxTotal += static_cast<u32>(l.effects.size()); });
    std::printf("\n    projeto: %zu modelos 3D, %zu camadas, %u efeitos; montar %.0f ms (modelos %.0f ms)", modelIds.size(),
                layerIds.size(), fxTotal, tBuild1 - tBuild0, tModels - tBuild0);

    TextureDesc d;
    d.width = 1920;
    d.height = 1080;
    d.format = SurfaceFormat::RGBA16F;
    d.renderTarget = true;
    d.transferSrc = true;
    const TextureHandle target = *e.gpu()->create_texture(d);
    e.set_offscreen_timers(true);

    auto seek_to = [&](i64 f) {
        Command c;
        c.type = CommandType::PlaybackSeek;
        c.seek.time = tick_at(FrameIndex{f}, 30.0);
        (void)e.apply_command(c);
    };

    // ---- 1. prévia, quadro a quadro (a escala é a do AUTO) ----
    std::vector<f64> wall, prep, gpu, rec, sub, wait;
    std::vector<std::pair<std::string, f64>> passMs;
    GpuTiming passes[256];
    Engine::OffscreenMeasure last{};
    for (u32 i = 0; i < 40; ++i) {
        seek_to(static_cast<i64>(i * 3 % 300));
        const f64 t0 = now_ms();
        const Status s = e.render_offscreen(target, 1920, 1080, true);
        const f64 t1 = now_ms();
        if (!s.ok() || i < 8) continue;
        const Engine::OffscreenMeasure m = e.last_offscreen_measure();
        wall.push_back(t1 - t0);
        prep.push_back(m.prepareMs);
        rec.push_back(m.recordMs);
        sub.push_back(m.submitMs);
        wait.push_back(m.gpuWaitMs);
        last = m;
        if (m.gpuMeasured) {
            gpu.push_back(m.gpuMs);
            const u32 np = e.last_offscreen_gpu_passes(passes, 256);
            for (u32 k = 0; k < np; ++k) {
                const std::string label = passes[k].label ? passes[k].label : "?";
                auto it = std::find_if(passMs.begin(), passMs.end(), [&](const auto& p) { return p.first == label; });
                if (it == passMs.end()) passMs.emplace_back(label, passes[k].ms);
                else it->second += passes[k].ms;
            }
        }
    }
    const EngineStatus st = e.read_status();
    std::printf("\n    escala da previa: %u/%u (auto %u)", st.previewNumerator, st.previewDenominator, st.previewAuto);
    print("previa: quadro inteiro (parede)", stat_of(wall));
    print("previa: CPU do prepare", stat_of(prep));
    print("previa: GPU", stat_of(gpu));
    print("previa: CPU gravando o FrameGraph", stat_of(rec));
    print("previa: CPU submetendo", stat_of(sub));
    print("previa: CPU esperando a GPU", stat_of(wait));
    std::printf("\n    passes %u (cortados %u) draws %u camadas %u efeitos %u draws3D %u tri3D %u transient %llu MB",
                last.passesExecuted, last.passesCulled, last.drawCalls, last.layersRendered, last.activeEffects,
                last.draws3D, last.triangles3D, static_cast<unsigned long long>(last.transientBytes >> 20));
    std::sort(passMs.begin(), passMs.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
    const f64 nf = std::max<f64>(1.0, static_cast<f64>(gpu.size()));
    for (usize k = 0; k < passMs.size() && k < 8; ++k)
        std::printf("\n      %-36s %7.3f ms/quadro", passMs[k].first.c_str(), passMs[k].second / nf);

    // ---- 1b. editar UMA camada com a prévia parada (o caso do arrasto) ----
    {
        seek_to(30);
        for (u32 w = 0; w < 3; ++w) (void)e.render_offscreen(target, 1920, 1080, true);
        u32 h0 = 0, s0 = 0;
        e.renderer().layer_fx_cache_stats(h0, s0);
        const LayerId one = LayerId::unpack(layerIds[layerIds.size() / 3]);
        const EffectId oneFx = EffectId{comp->layer(one)->effects.front().id, 0};
        std::vector<f64> ew, er, eg;
        for (u32 i = 0; i < 20; ++i) {
            Command c;
            c.type = CommandType::EffectSetParam;
            c.effect_param.layer = one;
            c.effect_param.effect = oneFx;
            c.effect_param.paramIndex = 0;
            c.effect_param.value = 0.02f * static_cast<f32>(i + 1);
            (void)e.apply_command(c);
            const f64 t0 = now_ms();
            if (!e.render_offscreen(target, 1920, 1080, true).ok()) continue;
            ew.push_back(now_ms() - t0);
            const Engine::OffscreenMeasure m = e.last_offscreen_measure();
            er.push_back(m.recordMs);
            if (m.gpuMeasured) eg.push_back(m.gpuMs);
        }
        u32 h1 = 0, s1 = 0;
        e.renderer().layer_fx_cache_stats(h1, s1);
        print("parado, slider numa camada: quadro (parede)", stat_of(ew));
        print("parado, slider numa camada: CPU gravando", stat_of(er));
        print("parado, slider numa camada: GPU", stat_of(eg));
        std::printf("\n    cache de efeitos: %u acertos, %u guardados, %.1f MB", h1 - h0, s1 - s0,
                    static_cast<f64>(e.renderer().layer_fx_cache_bytes()) / 1048576.0);
    }

    // ---- 2. edições, como a UI manda ----
    const LayerId editLayer = LayerId::unpack(layerIds[layerIds.size() / 2]);
    const Layer* el = comp->layer(editLayer);
    const EffectId editFx = EffectId{el->effects.front().id, 0};
    std::vector<f64> slider, transform, addFx, undo, redo;
    for (u32 i = 0; i < 30; ++i) {
        Command c;
        c.type = CommandType::EffectSetParam;
        c.effect_param.layer = editLayer;
        c.effect_param.effect = editFx;
        c.effect_param.paramIndex = 0;
        c.effect_param.value = 0.01f * static_cast<f32>(i);
        const f64 t0 = now_ms();
        (void)e.apply_command(c);
        slider.push_back(now_ms() - t0);
    }
    for (u32 i = 0; i < 30; ++i) {
        Command c;
        c.type = CommandType::LayerSetTransform;
        const Layer* l = comp->layer(editLayer);
        const Transform& t = l->transform;
        c.transform = TransformPayload{editLayer, t.position.x + 1.0f, t.position.y, t.position.z,
                                       t.scale.x, t.scale.y, t.scale.z, t.rotation.x, t.rotation.y, t.rotation.z,
                                       t.anchor.x, t.anchor.y, t.anchor.z, t.opacity};
        const f64 t0 = now_ms();
        (void)e.apply_command(c);
        transform.push_back(now_ms() - t0);
    }
    for (u32 i = 0; i < 10; ++i) {
        Command c;
        c.type = CommandType::EffectAdd;
        c.effect_add.layer = editLayer;
        c.effect_add.effectType = effect_type_id(effect_keys::kExposure);
        c.effect_add.index = 9999;
        const f64 t0 = now_ms();
        (void)e.apply_command(c);
        addFx.push_back(now_ms() - t0);
    }
    for (u32 i = 0; i < 20; ++i) {
        Command c;
        c.type = CommandType::Undo;
        const f64 t0 = now_ms();
        (void)e.apply_command(c);
        undo.push_back(now_ms() - t0);
    }
    for (u32 i = 0; i < 20; ++i) {
        Command c;
        c.type = CommandType::Redo;
        const f64 t0 = now_ms();
        (void)e.apply_command(c);
        redo.push_back(now_ms() - t0);
    }
    print("editar: 1 passo de slider de efeito", stat_of(slider));
    print("editar: 1 passo de mover camada", stat_of(transform));
    print("editar: adicionar efeito", stat_of(addFx));
    print("desfazer", stat_of(undo));
    print("refazer", stat_of(redo));
    std::printf("\n    historico: %u acoes, %.1f MB guardados (teto %.0f MB); 1 copia do projeto = %.2f MB",
                e.history().depth(), static_cast<f64>(e.history().bytes()) / 1048576.0,
                static_cast<f64>(e.history().budget_bytes()) / 1048576.0,
                static_cast<f64>(History::estimate_bytes(*comp)) / 1048576.0);

    // ---- 3. a interface esperando enquanto a prévia desenha ----
    std::atomic<bool> done{false};
    std::thread render([&] {
        for (u32 f = 0; f < 60; ++f) {
            Command seek;
            seek.type = CommandType::PlaybackSeek;
            seek.seek.time = tick_at(FrameIndex{static_cast<i64>(f * 5 % 300)}, 30.0);
            (void)e.submit_commands(&seek, 1);
            (void)e.render_offscreen(target, 1920, 1080, true);
        }
        done = true;
    });
    std::vector<f64> statusWait, cmdWait;
    u32 n = 0;
    while (!done) {
        f64 t0 = now_ms();
        (void)e.read_status();
        statusWait.push_back(now_ms() - t0);
        if ((++n % 4) == 0) {
            Command c;
            c.type = CommandType::EffectSetParam;
            c.effect_param.layer = editLayer;
            c.effect_param.effect = editFx;
            c.effect_param.paramIndex = 0;
            c.effect_param.value = 0.001f * static_cast<f32>(n % 100);
            t0 = now_ms();
            (void)e.apply_command(c);
            cmdWait.push_back(now_ms() - t0);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
    }
    render.join();
    print("UI: read_status com a previa desenhando", stat_of(statusWait));
    print("UI: slider com a previa desenhando", stat_of(cmdWait));
    std::printf("\n");

    e.gpu()->destroy_texture(target);
    e.shutdown();
}

// 18/12/2026: o cache dos efeitos por camada da prévia devolve EXATAMENTE o que
// um quadro sem cache desenharia — depois de mexer noutra camada, mover uma
// camada e desfazer.
AUREA_TEST(PerfStress, LayerFxCacheMatchesFreshRender) {
    Engine e;
    EngineConfig ec;
    ec.backend = new vk::Backend();
    ec.backendConfig.enableValidation = false;
    ec.backendConfig.framesInFlight = 2;
    ec.workerCount = 2;
    ec.disableAutosave = true;
    AUREA_CHECK(e.initialize(ec).ok());
    AUREA_CHECK(e.new_project(640, 360, 30.0, "cache").ok());
    if (!e.gpu()) return;
    Composition* comp = e.project()->timeline().composition(e.project()->timeline().current());
    comp->set_duration(FrameIndex{60});
    std::vector<LayerId> ids;
    for (u32 i = 0; i < 4; ++i) {
        const std::vector<u8> px = plate(128, 72, i + 3);
        auto id = e.import_image(px.data(), 128, 72, "camada");
        AUREA_CHECK(id.ok());
        if (!id.ok()) return;
        ids.push_back(LayerId::unpack(*id));
        Layer* l = comp->layer(ids.back());
        l->end = FrameIndex{60};
        l->transform.position = Vec3{100.0f + 140.0f * static_cast<f32>(i), 180.0f, 0.0f};
        (void)add_demo_effect(e, l, effect_keys::kGaussianBlur);
        (void)add_demo_effect(e, l, effect_keys::kGlow);
        (void)add_demo_effect(e, l, effect_keys::kWaveWarp);
    }
    Command seek;
    seek.type = CommandType::PlaybackSeek;
    seek.seek.time = tick_at(FrameIndex{10}, 30.0);
    (void)e.apply_command(seek);
    // A montagem acima mexeu direto no modelo: uma edição global avisa o cache.
    Command touch;
    touch.type = CommandType::LayerSetVisible;
    touch.layer_visible.layer = ids[3];
    touch.layer_visible.visible = true;
    (void)e.apply_command(touch);

    auto capture = [&](std::vector<u8>& out) {
        u32 w = 0, h = 0;
        out.clear();
        AUREA_CHECK(aurea::test::retry_capture([&] { return e.capture_preview_frame_rgba(640, out, w, h); }).ok());
    };
    auto fresh = [&](std::vector<u8>& out) {
        e.renderer().set_layer_fx_cache_budget(0);
        capture(out);
        e.renderer().set_layer_fx_cache_budget(64ull << 20);
    };
    auto max_diff = [](const std::vector<u8>& a, const std::vector<u8>& b) {
        if (a.size() != b.size() || a.empty()) return 999;
        int m = 0;
        for (usize k = 0; k < a.size(); ++k) m = std::max(m, std::abs(int(a[k]) - int(b[k])));
        return m;
    };
    std::vector<u8> a0, a1, ref;
    std::vector<u8> z0;
    fresh(z0);
    capture(a0);
    std::printf("\n    sem cache x com cache (cold): %d", max_diff(z0, a0));
    capture(a1);
    AUREA_CHECK(max_diff(a0, a1) <= 1);
    u32 h0 = 0, s0 = 0;
    e.renderer().layer_fx_cache_stats(h0, s0);
    AUREA_CHECK(s0 >= 4u);
    AUREA_CHECK(h0 >= 4u);

    // Slider numa camada: as outras três vêm do cache e a imagem é a mesma.
    Command set;
    set.type = CommandType::EffectSetParam;
    set.effect_param.layer = ids[0];
    set.effect_param.effect = EffectId{comp->layer(ids[0])->effects.front().id, 0};
    set.effect_param.paramIndex = 0;
    set.effect_param.value = 40.0f;   // raio do desfoque: bem visível
    AUREA_CHECK(e.apply_command(set).ok());
    std::vector<u8> b;
    capture(b);
    u32 h1 = 0, s1 = 0;
    e.renderer().layer_fx_cache_stats(h1, s1);
    AUREA_CHECK(h1 - h0 >= 3u);
    fresh(ref);
    std::printf("\n    b x ref %d, a0 x b %d, a0 x ref %d", max_diff(b, ref), max_diff(a0, b), max_diff(a0, ref));
    AUREA_CHECK(max_diff(b, ref) <= 1);
    AUREA_CHECK(max_diff(a0, b) > 1);   // a camada editada mudou de verdade

    // Mover uma camada (outra matriz) e desfazer (época global).
    Command move;
    move.type = CommandType::LayerSetPosition;
    move.position.layer = ids[1];
    move.position.x = 260.0f;
    move.position.y = 120.0f;
    AUREA_CHECK(e.apply_command(move).ok());
    std::vector<u8> c;
    capture(c);
    fresh(ref);
    AUREA_CHECK(max_diff(c, ref) <= 1);
    Command undo;
    undo.type = CommandType::Undo;
    AUREA_CHECK(e.apply_command(undo).ok());
    AUREA_CHECK(e.apply_command(undo).ok());
    std::vector<u8> d;
    capture(d);
    fresh(ref);
    AUREA_CHECK(max_diff(d, ref) <= 1);
    AUREA_CHECK(max_diff(d, a0) <= 1);
    e.shutdown();
}

AUREA_TEST(PerfStress, SceneCacheMatchesFreshRender) {
    Engine e;
    EngineConfig ec;
    ec.backend = new vk::Backend();
    ec.backendConfig.enableValidation = false;
    ec.backendConfig.framesInFlight = 2;
    ec.workerCount = 2;
    ec.disableAutosave = true;
    AUREA_CHECK(e.initialize(ec).ok());
    AUREA_CHECK(e.new_project(640, 360, 30.0, "cache 3d").ok());
    if (!e.gpu()) return;
    Composition* comp = e.project()->timeline().composition(e.project()->timeline().current());
    comp->set_duration(FrameIndex{60});
    const std::string helmet = std::string(AUREA_TEST_DATA_DIR) + "/gltf/DamagedHelmet.glb";
    std::vector<LayerId> models;
    for (u32 i = 0; i < 3; ++i) {
        ModelImport mi;
        mi.path = helmet;
        auto id = e.import_model(mi);
        AUREA_CHECK(id.ok());
        if (!id.ok()) return;
        models.push_back(LayerId::unpack(*id));
        Layer* l = comp->layer(models.back());
        l->end = FrameIndex{60};
        l->transform.position = Vec3{140.0f + 180.0f * static_cast<f32>(i), 180.0f, 0.0f};
    }
    std::vector<LayerId> flat;
    for (u32 i = 0; i < 2; ++i) {
        const std::vector<u8> px = plate(96, 54, i + 5);
        auto id = e.import_image(px.data(), 96, 54, "camada");
        AUREA_CHECK(id.ok());
        if (!id.ok()) return;
        flat.push_back(LayerId::unpack(*id));
        Layer* l = comp->layer(flat.back());
        l->end = FrameIndex{60};
        l->transform.position = Vec3{200.0f + 240.0f * static_cast<f32>(i), 300.0f, 0.0f};
        (void)add_demo_effect(e, l, effect_keys::kGaussianBlur);
    }
    Command seek;
    seek.type = CommandType::PlaybackSeek;
    seek.seek.time = tick_at(FrameIndex{5}, 30.0);
    (void)e.apply_command(seek);
    Command touch;
    touch.type = CommandType::LayerSetVisible;
    touch.layer_visible.layer = flat[1];
    touch.layer_visible.visible = true;
    (void)e.apply_command(touch);

    auto capture = [&](std::vector<u8>& out) {
        u32 w = 0, h = 0;
        out.clear();
        AUREA_CHECK(aurea::test::retry_capture([&] { return e.capture_preview_frame_rgba(640, out, w, h); }).ok());
    };
    auto fresh = [&](std::vector<u8>& out) {
        e.renderer().set_layer_fx_cache_budget(0);
        capture(out);
        e.renderer().set_layer_fx_cache_budget(64ull << 20);
    };
    auto max_diff = [](const std::vector<u8>& a, const std::vector<u8>& b) {
        if (a.size() != b.size() || a.empty()) return 999;
        int m = 0;
        for (usize k = 0; k < a.size(); ++k) m = std::max(m, std::abs(int(a[k]) - int(b[k])));
        return m;
    };
    // Texturas do capacete sobem em segundo plano: espera a cena ficar pronta.
    std::vector<u8> a0, a1, ref;
    for (u32 k = 0; k < 40; ++k) {
        capture(a0);
        capture(a1);
        if (max_diff(a0, a1) <= 1) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    u32 h0 = 0, s0 = 0;
    capture(a0);
    e.renderer().layer_fx_cache_stats(h0, s0);

    // Slider na camada 2D: a cena 3D vem do cache e a imagem é a de sempre.
    Command set;
    set.type = CommandType::EffectSetParam;
    set.effect_param.layer = flat[0];
    set.effect_param.effect = EffectId{comp->layer(flat[0])->effects.front().id, 0};
    set.effect_param.paramIndex = 0;
    set.effect_param.value = 30.0f;
    AUREA_CHECK(e.apply_command(set).ok());
    std::vector<u8> b;
    capture(b);
    u32 h1 = 0, s1 = 0;
    e.renderer().layer_fx_cache_stats(h1, s1);
    fresh(ref);
    std::printf("\n    3d: acertos %u->%u, b x ref %d, a0 x b %d", h0, h1, max_diff(b, ref), max_diff(a0, b));
    AUREA_CHECK(h1 - h0 >= 2u);   // a cena e a outra camada 2D
    AUREA_CHECK(max_diff(b, ref) <= 1);
    AUREA_CHECK(max_diff(a0, b) > 1);

    // Mover um modelo (comando de uma camada só): a cena é refeita.
    Command move;
    move.type = CommandType::LayerSetPosition;
    move.position.layer = models[1];
    move.position.x = 320.0f;
    move.position.y = 100.0f;
    AUREA_CHECK(e.apply_command(move).ok());
    std::vector<u8> c;
    capture(c);
    fresh(ref);
    std::printf("\n    3d movido: c x ref %d, b x c %d", max_diff(c, ref), max_diff(b, c));
    AUREA_CHECK(max_diff(c, ref) <= 1);
    AUREA_CHECK(max_diff(b, c) > 1);
    Command undo;
    undo.type = CommandType::Undo;
    AUREA_CHECK(e.apply_command(undo).ok());
    std::vector<u8> d;
    capture(d);
    AUREA_CHECK(max_diff(d, b) <= 1);
    e.shutdown();
}

#endif // AUREA_TEST_VULKAN
