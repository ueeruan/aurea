// =============================================================================
//  Luz do objeto e material do texto 3D COM KEYFRAME (pedido da comunidade,
//  10/12/2026: "animar a luz e os reflexos, mudar a direção conforme a fonte
//  de luz; e se der, a textura e o material").
//
//  - Luz do objeto (TrackProperty::ObjectLight): luz e reflexo, giro, exposição
//    e ALTURA da luz (nova, Layer::environmentElevation): consulta, ◆, régua com
//    keyframe, desfazer, salvar e reabrir; projeto sem altura grava como antes.
//  - Material do texto 3D (trilhas MaterialParam da malha): ◆ da cor/metal/
//    rugosidade, a régua com keyframe grava no keyframe, salvar e reabrir.
//  - GPU (Vulkan do host): o texto 3D cromado em dois instantes com o GIRO da
//    luz em keyframe — os brilhos mudam de lugar; a altura também mexe neles.
// =============================================================================
#include "TestFramework.hpp"

#include "aurea/Engine.hpp"
#include "aurea/command/Command.hpp"
#include "aurea/project/Project.hpp"
#include "aurea/project/Serialization.hpp"
#include "aurea/scene3d/StudioEnvironment.hpp"
#include "aurea/scene3d/Text3D.hpp"
#include "aurea/text/Text.hpp"
#include "aurea/timeline/Composition.hpp"
#include "aurea/timeline/Layer.hpp"

#if defined(AUREA_TEST_VULKAN)
#include "CaptureRetry.hpp"
#include "ImageIO.hpp"
#include "VulkanBackend.hpp"
#endif

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using namespace aurea;
using namespace aurea::scene3d;

namespace {

void seek(Engine& e, i64 frame) {
    Command s{};
    s.type = CommandType::PlaybackSeek;
    s.seek.time = tick_at(FrameIndex{frame}, 30.0);
    AUREA_CHECK(e.apply_command(s).ok());
}

void undo(Engine& e) {
    Command u{};
    u.type = CommandType::Undo;
    AUREA_CHECK(e.apply_command(u).ok());
}

std::string temp_path(const char* name) {
    const char* t = std::getenv("TEMP");
    return std::string(t ? t : ".") + "/" + name;
}

struct LightRig {
    Engine e;
    bool ok = false;
    LightRig() {
        EngineConfig ec;
        ec.workerCount = 1;
        ec.disableAutosave = true;
        ok = e.initialize(ec).ok() && e.new_project(320, 180, 30.0, nullptr).ok();
    }
    ~LightRig() { e.shutdown(); }
    Layer* layer(u64 id) {
        Composition* c = e.project()->timeline().composition(e.project()->timeline().current());
        return c ? c->layer(LayerId::unpack(id)) : nullptr;
    }
    u32 tracks(u64 id, TrackProperty property) {
        const Layer* l = layer(id);
        u32 n = 0;
        if (l) for (u32 i = 0; i < l->tracks.size(); ++i) n += l->tracks.at(i).property == property ? 1u : 0u;
        return n;
    }
};

bool near(f32 a, f32 b, f32 eps = 1e-3f) { return std::fabs(a - b) <= eps; }

} // namespace

// -----------------------------------------------------------------------------
// Luz do objeto
// -----------------------------------------------------------------------------

AUREA_TEST(ObjectLightKeys, DefaultsMatchTheOldStaticLight) {
    if (!text::default_font()) return;
    LightRig r;
    AUREA_CHECK(r.ok);
    Text3DSpec spec;
    spec.content = "Luz";
    const Result<u64> id = r.e.add_text3d(spec);
    AUREA_CHECK(id.ok());
    if (!id.ok()) return;
    f32 o[Engine::kObjectLightFloats]{};
    AUREA_CHECK(r.e.query_object_light(*id, o));
    AUREA_CHECK(near(o[0], 1.0f) && near(o[1], 0.0f) && near(o[2], 1.0f) && near(o[3], 0.0f));
    for (u32 p = 0; p < 4; ++p) AUREA_CHECK_EQ(o[4 + p], 0.0f);
    // A faixa: a altura vai de −90 a 90°, a exposição não chega a zero.
    AUREA_CHECK(r.e.set_object_light_param(*id, 3, 200.0f));
    AUREA_CHECK(r.e.set_object_light_param(*id, 2, 0.0f));
    AUREA_CHECK(r.e.query_object_light(*id, o) && near(o[3], 90.0f) && near(o[2], 0.05f));
    AUREA_CHECK(!r.e.set_object_light_param(*id, 4, 1.0f));
    AUREA_CHECK(!r.e.set_object_light_param(*id, 0, std::nanf("")));
    // set_object_environment (o caminho antigo) continua mandando nos valores parados.
    AUREA_CHECK(r.e.set_object_environment(*id, 1, studio_environment_key(4), 2.5f, 45.0f, 1.5f));
    AUREA_CHECK(r.e.query_object_light(*id, o) && near(o[0], 2.5f) && near(o[1], 45.0f) && near(o[2], 1.5f) && near(o[3], 90.0f));
    // O estúdio novo zera a altura junto com o giro (preset limpo).
    AUREA_CHECK(r.e.set_studio_environment(2, *id).ok());
    AUREA_CHECK(r.e.query_object_light(*id, o) && near(o[1], 0.0f) && near(o[3], 0.0f));
}

AUREA_TEST(ObjectLightKeys, KeysUndoSaveAndReopen) {
    if (!text::default_font()) return;
    LightRig r;
    AUREA_CHECK(r.ok);
    Text3DSpec spec;
    spec.content = "Giro";
    const Result<u64> id = r.e.add_text3d(spec);
    AUREA_CHECK(id.ok());
    if (!id.ok()) return;
    AUREA_CHECK(r.e.set_object_environment(*id, 1, studio_environment_key(4), 1.0f, 0.0f, 1.0f));
    f32 o[Engine::kObjectLightFloats]{};
    // ◆ do giro em 0 e 120° no quadro 30: no meio, 60°.
    seek(r.e, 0);
    AUREA_CHECK(r.e.toggle_object_light_key(*id, 1));
    AUREA_CHECK(r.e.query_object_light(*id, o) && o[5] == 2.0f);
    seek(r.e, 30);
    AUREA_CHECK(r.e.set_object_light_param(*id, 1, 120.0f));   // trilha com keyframe: grava o do cabeçote
    AUREA_CHECK(r.e.query_object_light(*id, o) && near(o[1], 120.0f) && o[5] == 2.0f);
    seek(r.e, 15);
    AUREA_CHECK(r.e.query_object_light(*id, o) && near(o[1], 60.0f, 0.5f) && o[5] == 1.0f);
    // O valor parado não mudou (é o do quadro sem trilha).
    AUREA_CHECK(near(r.layer(*id)->environmentRotation, 0.0f));
    // Luz e reflexo e exposição: ◆ separados, cada um a sua trilha.
    seek(r.e, 0);
    AUREA_CHECK(r.e.toggle_object_light_key(*id, 0));
    AUREA_CHECK(r.e.toggle_object_light_key(*id, 2));
    AUREA_CHECK_EQ(r.tracks(*id, TrackProperty::ObjectLight), 3u);
    // Desfazer tira o ◆ da exposição.
    undo(r.e);
    AUREA_CHECK_EQ(r.tracks(*id, TrackProperty::ObjectLight), 2u);
    AUREA_CHECK(r.e.query_object_light(*id, o) && o[6] == 0.0f && o[4] == 2.0f);
    // Altura parada (v85) e keyframes: salvar e reabrir.
    AUREA_CHECK(r.e.set_object_light_param(*id, 3, 35.0f));
    seek(r.e, 30);
    AUREA_CHECK(r.e.set_object_light_param(*id, 0, 3.0f));
    const std::string path = temp_path("aurea_teste_luz_do_objeto.aurea");
    AUREA_CHECK(r.e.save_project(path.c_str()).ok());
    {
        Project saved;
        LoadReport report;
        AUREA_CHECK(ProjectSerializer::load(saved, path.c_str(), LoadOptions{}, &report).ok());
        AUREA_CHECK_EQ(report.timelineVersion, 85u);
    }
    AUREA_CHECK(r.e.load_project(path.c_str()).ok());
    seek(r.e, 30);
    AUREA_CHECK(r.e.query_object_light(*id, o));
    AUREA_CHECK(near(o[0], 3.0f) && near(o[1], 120.0f) && near(o[3], 35.0f));
    AUREA_CHECK(o[4] == 2.0f && o[5] == 2.0f && o[6] == 0.0f && o[7] == 0.0f);
    seek(r.e, 15);
    AUREA_CHECK(r.e.query_object_light(*id, o) && near(o[1], 60.0f, 0.5f) && near(o[0], 2.0f, 0.05f));
    // Tirar os dois ◆ do giro: o último vira o valor parado (o visual não pula).
    seek(r.e, 30);
    AUREA_CHECK(r.e.toggle_object_light_key(*id, 1));
    seek(r.e, 0);
    AUREA_CHECK(r.e.toggle_object_light_key(*id, 1));
    AUREA_CHECK(r.e.query_object_light(*id, o) && o[5] == 0.0f && near(o[1], 0.0f));
    AUREA_CHECK_EQ(r.tracks(*id, TrackProperty::ObjectLight), 1u);
    std::remove(path.c_str());
}

AUREA_TEST(ObjectLightKeys, ProjectWithoutHeightSavesAsBefore) {
    if (!text::default_font()) return;
    LightRig r;
    AUREA_CHECK(r.ok);
    Text3DSpec spec;
    spec.content = "Antigo";
    const Result<u64> id = r.e.add_text3d(spec);
    AUREA_CHECK(id.ok());
    if (!id.ok()) return;
    // Luz própria com giro (o que já existia): o formato não muda.
    AUREA_CHECK(r.e.set_object_environment(*id, 1, studio_environment_key(4), 1.3f, 30.0f, 1.1f));
    const std::string path = temp_path("aurea_teste_luz_do_objeto_antigo.aurea");
    AUREA_CHECK(r.e.save_project(path.c_str()).ok());
    Project saved;
    LoadReport report;
    AUREA_CHECK(ProjectSerializer::load(saved, path.c_str(), LoadOptions{}, &report).ok());
    AUREA_CHECK(report.timelineVersion < 85u);
    AUREA_CHECK(r.e.load_project(path.c_str()).ok());
    const Layer* l = r.layer(*id);
    AUREA_CHECK(l != nullptr);
    if (l) {
        AUREA_CHECK(near(l->environmentIntensity, 1.3f) && near(l->environmentRotation, 30.0f));
        AUREA_CHECK_EQ(l->environmentElevation, 0.0f);
    }
    AUREA_CHECK_EQ(r.tracks(*id, TrackProperty::ObjectLight), 0u);
    std::remove(path.c_str());
}

// -----------------------------------------------------------------------------
// Material do texto 3D
// -----------------------------------------------------------------------------

AUREA_TEST(Text3DMaterialKeys, ColorMetalAndRoughnessKeysFollowTheRuler) {
    if (!text::default_font()) return;
    LightRig r;
    AUREA_CHECK(r.ok);
    Text3DSpec spec;
    spec.content = "Cor";
    spec.color = Vec4{1.0f, 0.0f, 0.0f, 1.0f};
    spec.metallic = 0.0f;
    spec.roughness = 0.4f;
    const Result<u64> id = r.e.add_text3d(spec);
    AUREA_CHECK(id.ok());
    if (!id.ok()) return;
    f32 k[Engine::kText3DMaterialKeyFloats]{};
    AUREA_CHECK(r.e.query_text3d_material_keys(*id, k));
    for (u32 row = 0; row < Engine::kText3DMaterialKeyRows; ++row) AUREA_CHECK_EQ(k[row], 0.0f);
    AUREA_CHECK(near(k[6], 1.0f, 2e-3f) && near(k[7], 0.0f, 2e-3f) && near(k[9], 0.0f) && near(k[10], 0.4f));
    // Sem materiais por região, a lateral e o chanfro não têm ◆.
    AUREA_CHECK(!r.e.toggle_text3d_material_key(*id, Engine::kText3DKeySideRoughness));
    // ◆ da cor e do metal em 0; no quadro 30 a régua grava os keyframes.
    seek(r.e, 0);
    AUREA_CHECK(r.e.toggle_text3d_material_key(*id, Engine::kText3DKeyColor));
    AUREA_CHECK(r.e.toggle_text3d_material_key(*id, Engine::kText3DKeyMetallic));
    AUREA_CHECK(r.e.query_text3d_material_keys(*id, k) && k[0] == 2.0f && k[1] == 2.0f && k[2] == 0.0f);
    AUREA_CHECK_EQ(r.tracks(*id, TrackProperty::MaterialParam), 4u);   // R, G, B e metal
    seek(r.e, 30);
    Text3DSpec next;
    AUREA_CHECK(r.e.query_text3d(*id, next));
    next.color = Vec4{0.0f, 0.0f, 1.0f, 1.0f};
    next.metallic = 1.0f;
    AUREA_CHECK(r.e.set_text3d(*id, next).ok());
    AUREA_CHECK(r.e.query_text3d_material_keys(*id, k) && k[0] == 2.0f && k[1] == 2.0f);
    AUREA_CHECK(near(k[6], 0.0f, 2e-3f) && near(k[8], 1.0f, 2e-3f) && near(k[9], 1.0f));
    seek(r.e, 15);
    AUREA_CHECK(r.e.query_text3d_material_keys(*id, k) && k[0] == 1.0f && k[1] == 1.0f);
    AUREA_CHECK(k[6] > 0.2f && k[6] < 0.9f && k[8] > 0.2f && k[8] < 0.9f && near(k[9], 0.5f, 0.01f));
    // Salvar e reabrir: os keyframes voltam.
    const std::string path = temp_path("aurea_teste_material_texto3d.aurea");
    AUREA_CHECK(r.e.save_project(path.c_str()).ok());
    AUREA_CHECK(r.e.load_project(path.c_str()).ok());
    seek(r.e, 15);
    AUREA_CHECK(r.e.query_text3d_material_keys(*id, k) && k[0] == 1.0f && near(k[9], 0.5f, 0.01f));
    // Tirar os ◆ do metal: a trilha some e a receita volta a mandar.
    seek(r.e, 0);
    AUREA_CHECK(r.e.toggle_text3d_material_key(*id, Engine::kText3DKeyMetallic));
    seek(r.e, 30);
    AUREA_CHECK(r.e.toggle_text3d_material_key(*id, Engine::kText3DKeyMetallic));
    AUREA_CHECK(r.e.query_text3d_material_keys(*id, k) && k[1] == 0.0f && near(k[9], 1.0f));
    AUREA_CHECK_EQ(r.tracks(*id, TrackProperty::MaterialParam), 3u);
    // Materiais por região: a lateral e o chanfro ganham ◆ próprios.
    AUREA_CHECK(r.e.query_text3d(*id, next));
    next.regionMaterials = true;
    AUREA_CHECK(r.e.set_text3d(*id, next).ok());
    AUREA_CHECK(r.e.toggle_text3d_material_key(*id, Engine::kText3DKeyBevelColor));
    AUREA_CHECK(r.e.query_text3d_material_keys(*id, k) && k[4] == 2.0f && k[3] == 0.0f);
    // O Cartoon não usa estas linhas (ele anima o contorno).
    AUREA_CHECK(r.e.apply_text3d_preset(*id, kText3DPresetCartoon));
    AUREA_CHECK(!r.e.query_text3d_material_keys(*id, k));
    std::remove(path.c_str());
}

// -----------------------------------------------------------------------------
// GPU: o brilho anda quando a luz gira
// -----------------------------------------------------------------------------
#if defined(AUREA_TEST_VULKAN)
using namespace aurea::test;
namespace {

struct GpuLightRig {
    Engine e;
    bool ok = false;
    GpuLightRig(u32 w, u32 h) {
        EngineConfig ec;
        ec.backend = new vk::Backend();
        ec.backendConfig.enableValidation = false;
        ec.disableAutosave = true;
        ec.workerCount = 2;
        ok = e.initialize(ec).ok();
        const f32 black[4]{0.0f, 0.0f, 0.0f, 1.0f};
        ok = ok && e.new_project(w, h, 30.0, nullptr, black).ok();
    }
    ~GpuLightRig() { e.shutdown(); }
    Layer* layer(u64 id) { return e.project()->timeline().composition(e.project()->timeline().current())->layer(LayerId::unpack(id)); }
    Image8 capture(u32 maxDim) {
        Image8 img;
        std::vector<u8> rgba;
        u32 w = 0, h = 0;
        AUREA_CHECK(retry_capture([&] { return e.capture_frame_rgba(maxDim, rgba, w, h); }).ok());
        img.width = w;
        img.height = h;
        img.rgba = std::move(rgba);
        return img;
    }
    /// O ambiente do objeto é gerado numa thread: espera os mapas antes de medir.
    Image8 settled(u32 maxDim) {
        Image8 img = capture(maxDim);
        for (int i = 0; i < 40 && e.renderer().environment_pending(); ++i) img = capture(maxDim);
        return capture(maxDim);
    }
};

struct Highlight { f32 x = 0, y = 0; u32 count = 0; };

/// Centro dos pixels mais claros (o brilho do reflexo): limiar = 92 % do mais claro.
Highlight highlight_of(const Image8& img) {
    u32 peak = 0;
    for (usize i = 0; i + 3 < img.rgba.size(); i += 4)
        peak = std::max<u32>(peak, 2u * img.rgba[i] + 5u * img.rgba[i + 1] + img.rgba[i + 2]);
    Highlight h;
    if (peak < 8u * 60u) return h;   // nada claro: sem brilho
    const u32 cut = peak * 92u / 100u;
    f64 sx = 0, sy = 0;
    for (u32 y = 0; y < img.height; ++y)
        for (u32 x = 0; x < img.width; ++x) {
            const usize i = (static_cast<usize>(y) * img.width + x) * 4u;
            const u32 l = 2u * img.rgba[i] + 5u * img.rgba[i + 1] + img.rgba[i + 2];
            if (l < cut) continue;
            sx += x; sy += y; ++h.count;
        }
    if (h.count) { h.x = static_cast<f32>(sx / h.count); h.y = static_cast<f32>(sy / h.count); }
    return h;
}

u32 max_diff(const Image8& a, const Image8& b) {
    u32 m = 0;
    for (usize i = 0; i < std::min(a.rgba.size(), b.rgba.size()); ++i)
        m = std::max<u32>(m, static_cast<u32>(std::abs(static_cast<int>(a.rgba[i]) - static_cast<int>(b.rgba[i]))));
    return m;
}

} // namespace

AUREA_TEST(ObjectLightGpu, KeyframedLightRotationMovesTheHighlights) {
    if (!text::default_font()) return;
    GpuLightRig rig(480, 270);
    if (!rig.ok) { std::printf("(sem GPU Vulkan: pulado) "); return; }
    // Texto cromado com chanfro redondo: as curvas do chanfro pegam as luzes do estúdio.
    Text3DSpec spec;
    spec.content = "O";
    spec.metallic = 1.0f;
    spec.roughness = 0.12f;
    spec.color = Vec4{0.95f, 0.95f, 0.95f, 1.0f};
    spec.bevel = true;
    spec.bevelWidth = 0.06f;
    spec.bevelDepth = 0.06f;
    spec.bevelSegments = 6;
    spec.bevelRoundness = 1.0f;
    const Result<u64> id = rig.e.add_text3d(spec);
    AUREA_CHECK(id.ok());
    if (!id.ok()) return;
    Layer* l = rig.layer(*id);
    l->transform.position = Vec3{240.0f, 135.0f, 0.0f};
    l->transform.scale = Vec3{2.2f, 2.2f, 2.2f};
    l->transform.rotation = Vec3{-12.0f, 18.0f, 0.0f};
    // Luz própria: o estúdio cromado (faixas e ponto quente), giro com keyframe 0° → 140°.
    AUREA_CHECK(rig.e.set_object_environment(*id, 1, studio_environment_key(static_cast<u32>(StudioPreset::ChromeStudio)),
                                              1.0f, 0.0f, 1.0f));
    seek(rig.e, 0);
    AUREA_CHECK(rig.e.toggle_object_light_key(*id, 1));
    seek(rig.e, 30);
    AUREA_CHECK(rig.e.set_object_light_param(*id, 1, 140.0f));

    seek(rig.e, 0);
    const Image8 a = rig.settled(480);
    seek(rig.e, 30);
    const Image8 b = rig.settled(480);
    seek(rig.e, 0);
    const Image8 a2 = rig.capture(480);
    const Highlight ha = highlight_of(a), hb = highlight_of(b);
    const f32 moved = std::hypot(ha.x - hb.x, ha.y - hb.y);
    std::printf("\n    brilho q0 (%.1f, %.1f) n=%u | q30 (%.1f, %.1f) n=%u | andou %.1f px | dif %u | q0 de novo dif %u",
                ha.x, ha.y, ha.count, hb.x, hb.y, hb.count, moved, max_diff(a, b), max_diff(a, a2));
    AUREA_CHECK(ha.count > 0 && hb.count > 0);
    AUREA_CHECK(max_diff(a, a2) <= 2);        // o mesmo instante desenha igual
    AUREA_CHECK(max_diff(a, b) > 40);         // a luz girou: o quadro mudou
    AUREA_CHECK(moved > 3.0f);                // e o brilho mudou de lugar

    // ALTURA da luz (parada, sem keyframe): também tira o brilho do lugar.
    AUREA_CHECK(rig.e.set_object_light_param(*id, 3, 50.0f));
    const Image8 c = rig.settled(480);
    const Highlight hc = highlight_of(c);
    const f32 raised = std::hypot(ha.x - hc.x, ha.y - hc.y);
    std::printf("\n    altura 50 graus: brilho (%.1f, %.1f) n=%u, andou %.1f px, dif %u\n", hc.x, hc.y, hc.count, raised,
                max_diff(a, c));
    AUREA_CHECK(max_diff(a, c) > 40);
    AUREA_CHECK(hc.count > 0 && raised > 3.0f);
}
#endif
