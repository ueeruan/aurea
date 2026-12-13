// Lente da câmera 3D: distância focal (mm) → FOV REAL da projeção (sensor full
// frame 36×24, altura 24 mm), keyframe de mm (zoom 24→85), a profundidade de
// campo (parâmetros, lente fina, desfazer, gravação) e o Pick Focus (raio da
// câmera até o modelo). Sem GPU: o render com DOF está em test_gpu.cpp.
#include "TestFramework.hpp"

#include "aurea/Engine.hpp"
#include "aurea/render/Renderer.hpp"
#include "aurea/scene3d/SceneRenderer.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace aurea;

namespace aurea {
// A câmera da cena no instante fracionário (Renderer.cpp; a mesma que o
// render e as partículas usam).
scene3d::SceneCamera particle_camera_at(const Composition& comp, f64 time, u32 w, u32 h) noexcept;
}

namespace {

Composition* comp_of(Engine& e) { return e.project()->timeline().composition(e.project()->timeline().current()); }

void seek(Engine& e, i64 frame) {
    Command c;
    c.type = CommandType::PlaybackSeek;
    c.seek.time = tick_at(FrameIndex{frame}, 30.0);
    AUREA_CHECK(e.apply_command(c).ok());
}

Status lens(Engine& e, u64 cam, u32 param, f32 value) {
    Command c;
    c.type = CommandType::LayerSetCameraParam;
    c.shape_param = ShapeParamPayload{LayerId::unpack(cam), param, value};
    return e.apply_command(c);
}

void key(Engine& e, u64 layer, TrackProperty p, i64 frame, f32 value) {
    Command c;
    c.type = CommandType::KeyframeInsert;
    c.keyframe.track.layer = LayerId::unpack(layer);
    c.keyframe.track.property = p;
    c.keyframe.track.effectIndex = kInvalidIndex;
    c.keyframe.track.effectParamIndex = 0;
    c.keyframe.time = FrameIndex{frame};
    c.keyframe.value = value;
    AUREA_CHECK(e.apply_command(c).ok());
}

struct LensRig {
    Engine e;
    u64 cam = 0;
    bool ok = false;
    LensRig() {
        EngineConfig ec;
        ec.workerCount = 1;
        ec.disableAutosave = true;
        ok = e.initialize(ec).ok() && e.new_project(320, 180, 30.0, nullptr).ok();
        if (!ok) return;
        const Result<u64> r = e.add_camera();
        ok = r.ok();
        if (ok) cam = *r;
        seek(e, 0);
    }
    ~LensRig() { if (ok) e.shutdown(); }
    Layer* camera() { return comp_of(e)->layer(LayerId::unpack(cam)); }
    std::vector<f32> query() {
        std::vector<f32> v(10, 0.0f);
        AUREA_CHECK(e.query_camera_lens(cam, v.data(), static_cast<u32>(v.size())));
        return v;
    }
    /// Deslocamento na tela (px) de um ponto 40 px à direita do centro do plano Z=0.
    f32 projected_offset(i64 frame) {
        const Composition* c = comp_of(e);
        const Mat4 vp = comp_view_projection(*c, FrameIndex{frame});
        const Vec4 p = vp * Vec4{c->width() * 0.5f + 40.0f, c->height() * 0.5f, 0.0f, 1.0f};
        return p.x / p.w - c->width() * 0.5f;
    }
};

/// Triângulo glTF (unlit, dois lados) — o alvo do Pick Focus.
std::string write_lens_triangle() {
    const f32 pos[9] = {-0.5f, -0.5f, 0.0f, 0.5f, -0.5f, 0.0f, 0.0f, 0.5f, 0.0f};
    const u16 idx[3] = {0, 1, 2};
    std::vector<u8> bin(36 + 6 + 2);
    std::memcpy(bin.data(), pos, 36);
    std::memcpy(bin.data() + 36, idx, 6);
    static const char* b64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string enc;
    for (usize i = 0; i < bin.size(); i += 3) {
        const u32 v = (static_cast<u32>(bin[i]) << 16) | (i + 1 < bin.size() ? static_cast<u32>(bin[i + 1]) << 8 : 0u)
                    | (i + 2 < bin.size() ? bin[i + 2] : 0u);
        enc += b64[(v >> 18) & 63];
        enc += b64[(v >> 12) & 63];
        enc += i + 1 < bin.size() ? b64[(v >> 6) & 63] : '=';
        enc += i + 2 < bin.size() ? b64[v & 63] : '=';
    }
    char json[2048];
    std::snprintf(json, sizeof(json),
        R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],)"
        R"("meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":1,"material":0}]}],)"
        R"("materials":[{"doubleSided":true,"pbrMetallicRoughness":{"baseColorFactor":[1,1,1,1]},"extensions":{"KHR_materials_unlit":{}}}],)"
        R"("extensionsUsed":["KHR_materials_unlit"],)"
        R"("buffers":[{"byteLength":%u,"uri":"data:application/octet-stream;base64,%s"}],)"
        R"("bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":36},{"buffer":0,"byteOffset":36,"byteLength":6}],)"
        R"("accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[-0.5,-0.5,0],"max":[0.5,0.5,0]},)"
        R"({"bufferView":1,"componentType":5123,"count":3,"type":"SCALAR"}]})",
        static_cast<unsigned>(bin.size()), enc.c_str());
    const std::string path = "aurea_teste_lente_triangulo.gltf";
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (f) {
        std::fwrite(json, 1, std::strlen(json), f);
        std::fclose(f);
    }
    return path;
}

} // namespace

AUREA_TEST(Scene3DLens, Timeline47CameraLayeringQueryCapacityUndoAndLayerOrder) {
    LensRig rig;
    AUREA_CHECK(rig.ok);
    if (!rig.ok) return;
    auto* comp = comp_of(rig.e);
    const auto shapeId = comp->add_layer(LayerKind::Shape, "2D below camera");
    const auto audioId = comp->add_layer(LayerKind::Audio, "audio stays 2D");
    AUREA_CHECK(comp->reorder_layer(LayerId::unpack(rig.cam), comp->order().size() - 1));
    // 0.3.1: câmera nova no padrão do AE (só vê camadas 3D); a opção liga na lente.
    AUREA_CHECK(!rig.camera()->camera.affectsLayersBelow);
    AUREA_CHECK(!wants_layer_3d(*comp, *comp->layer(shapeId), FrameIndex{0}));
    AUREA_CHECK(lens(rig.e, rig.cam, 7, 1.f).ok());
    comp = comp_of(rig.e);
    AUREA_CHECK(rig.camera()->camera.affectsLayersBelow);
    AUREA_CHECK(wants_layer_3d(*comp, *comp->layer(shapeId), FrameIndex{0}));
    AUREA_CHECK(!wants_layer_3d(*comp, *comp->layer(audioId), FrameIndex{0}));
    // A nine-value legacy caller must never be overwritten by the new slot.
    f32 legacy[10]{}; legacy[9] = 12345.f;
    AUREA_CHECK(rig.e.query_camera_lens(rig.cam, legacy));
    AUREA_CHECK_EQ(legacy[9], 12345.f);
    AUREA_CHECK(!rig.e.query_camera_lens(rig.cam, legacy, 8));
    AUREA_CHECK(rig.e.query_camera_lens(rig.cam, legacy, 10));
    AUREA_CHECK_EQ(legacy[9], 1.f);
    AUREA_CHECK(lens(rig.e, rig.cam, 7, 0.f).ok());
    AUREA_CHECK(!rig.camera()->camera.affectsLayersBelow);
    AUREA_CHECK(!wants_layer_3d(*comp, *comp->layer(shapeId), FrameIndex{0}));
    Command undo; undo.type = CommandType::Undo;
    AUREA_CHECK(rig.e.apply_command(undo).ok());
    comp = comp_of(rig.e);
    AUREA_CHECK(rig.camera()->camera.affectsLayersBelow);
    AUREA_CHECK(wants_layer_3d(*comp, *comp->layer(shapeId), FrameIndex{0}));
    rig.camera()->visible = false;
    AUREA_CHECK(!wants_layer_3d(*comp, *comp->layer(shapeId), FrameIndex{0}));
    rig.camera()->visible = true; rig.camera()->camera.active = false;
    AUREA_CHECK(!wants_layer_3d(*comp, *comp->layer(shapeId), FrameIndex{0}));
    rig.camera()->camera.active = true;
    AUREA_CHECK(!wants_layer_3d(*comp, *comp->layer(shapeId), comp->duration()));
    AUREA_CHECK(comp->reorder_layer(shapeId, comp->order().size() - 1));
    AUREA_CHECK(!wants_layer_3d(*comp, *comp->layer(shapeId), FrameIndex{0}));
}

AUREA_TEST(Scene3DLens, FovComesFromFocalLengthOnAFullFrameSensor) {
    // FOV = 2·atan(24 / 2f): a altura do sensor, porque a projeção é por FOV vertical.
    AUREA_CHECK_NEAR(camera_fov_from_focal(50.0f), 26.9915f, 0.01f);
    AUREA_CHECK_NEAR(camera_fov_from_focal(24.0f), 53.1301f, 0.01f);
    AUREA_CHECK_NEAR(camera_fov_from_focal(14.0f), 81.2026f, 0.02f);
    AUREA_CHECK_NEAR(camera_fov_from_focal(200.0f), 6.8673f, 0.01f);
    const f32 presets[] = {14, 18, 24, 35, 50, 85, 135, 200};
    for (u32 i = 0; i < 8; ++i) {
        // Menor mm = mais aberto; e o inverso é exato.
        if (i + 1 < 8) AUREA_CHECK(camera_fov_from_focal(presets[i]) > camera_fov_from_focal(presets[i + 1]));
        AUREA_CHECK_NEAR(camera_focal_from_fov(camera_fov_from_focal(presets[i])), presets[i], presets[i] * 1e-4f);
    }
}

AUREA_TEST(Scene3DLens, FocalLengthChangesTheRealProjection) {
    LensRig rig;
    if (!rig.ok) return;
    // Câmera nova: mm sincronizado com o FOV e foco no plano da composição.
    AUREA_CHECK_NEAR(rig.camera()->camera.focalLength, camera_focal_from_fov(rig.camera()->camera.fov), 1e-3f);
    AUREA_CHECK_NEAR(rig.camera()->camera.focusDistance, 216.0f, 0.5f);
    AUREA_CHECK(lens(rig.e, rig.cam, 0, 50.0f).ok());
    AUREA_CHECK_NEAR(rig.camera()->camera.fov, 26.9915f, 0.01f);
    std::vector<f32> q = rig.query();
    AUREA_CHECK_NEAR(q[0], 50.0f, 1e-3f);
    AUREA_CHECK_NEAR(q[1], 26.9915f, 0.01f);
    const f32 at50 = rig.projected_offset(0);
    AUREA_CHECK(lens(rig.e, rig.cam, 0, 100.0f).ok());
    const f32 at100 = rig.projected_offset(0);
    AUREA_CHECK(lens(rig.e, rig.cam, 0, 24.0f).ok());
    const f32 at24 = rig.projected_offset(0);
    std::printf("    lente: 40 px do centro -> 24mm %.2f / 50mm %.2f / 100mm %.2f px\n", at24, at50, at100);
    // A projeção escala com a razão das focais (plano fixo, câmera parada).
    AUREA_CHECK_NEAR(at100 / at50, 2.0f, 0.01f);
    AUREA_CHECK_NEAR(at50 / at24, 50.0f / 24.0f, 0.01f);
    // Fora da faixa: recusado sem mexer na lente.
    AUREA_CHECK(!lens(rig.e, rig.cam, 0, 1.0f).ok());
    AUREA_CHECK_NEAR(rig.query()[0], 24.0f, 1e-3f);
}

AUREA_TEST(Scene3DLens, FocalKeyframesAnimateTheZoomInMillimetres) {
    LensRig rig;
    if (!rig.ok) return;
    key(rig.e, rig.cam, TrackProperty::FocalLength, 0, 24.0f);
    key(rig.e, rig.cam, TrackProperty::FocalLength, 60, 85.0f);
    const Layer& l = *rig.camera();
    AUREA_CHECK_NEAR(camera_fov_deg_at(l, 0.0), camera_fov_from_focal(24.0f), 1e-3f);
    AUREA_CHECK_NEAR(camera_fov_deg_at(l, 60.0), camera_fov_from_focal(85.0f), 1e-3f);
    // Interpola em mm (como uma zoom de verdade), não em graus.
    AUREA_CHECK_NEAR(camera_fov_deg_at(l, 30.0), camera_fov_from_focal(54.5f), 1e-2f);
    // Fracionário (subquadro do desfoque de movimento) também.
    AUREA_CHECK_NEAR(camera_fov_deg_at(l, 15.5), camera_fov_from_focal(24.0f + 61.0f * 15.5f / 60.0f), 1e-2f);
    seek(rig.e, 30);
    std::vector<f32> q = rig.query();
    AUREA_CHECK_NEAR(q[0], 54.5f, 1e-2f);
    AUREA_CHECK((static_cast<u32>(q[7]) & 1u) != 0);
    AUREA_CHECK_NEAR(rig.projected_offset(60) / rig.projected_offset(0), 85.0f / 24.0f, 0.01f);
    // Mexer com keyframe = keyframe no cabeçote (não o valor parado).
    AUREA_CHECK(lens(rig.e, rig.cam, 0, 35.0f).ok());
    const Track* focal = rig.camera()->tracks.find(TrackProperty::FocalLength);
    AUREA_CHECK(focal && focal->keys.size() == 3);
    AUREA_CHECK_NEAR(rig.query()[0], 35.0f, 1e-3f);
    // Um passo de desfazer volta o keyframe.
    Command undo;
    undo.type = CommandType::Undo;
    AUREA_CHECK(rig.e.apply_command(undo).ok());
    focal = rig.camera()->tracks.find(TrackProperty::FocalLength);
    AUREA_CHECK(focal && focal->keys.size() == 2);
    AUREA_CHECK_NEAR(rig.query()[0], 54.5f, 1e-2f);
}

AUREA_TEST(Scene3DLens, DepthOfFieldFollowsTheThinLens) {
    // 50 mm f/2.8 focado a 2 m, quadro de 1080 px (540 px/m): diâmetro no
    // infinito = f²/(N(S1−f)) = 2500/(2,8·1950) = 0,4579 mm → raio 10,30 px.
    scene3d::SceneCamera c;
    c.fovY = camera_fov_from_focal(50.0f) * kDeg2Rad;
    c.nearZ = 10.0f;
    c.dof = true;
    c.pixelsPerMeter = 540.0f;
    c.focusDistance = 2.0f * 540.0f;
    c.fStop = 2.8f;
    c.blurAmount = 1.0f;
    const scene3d::DofLens l = scene3d::dof_lens(c, 1080);
    AUREA_CHECK(l.active());
    AUREA_CHECK_NEAR(l.cocScale, 10.30f, 0.02f);
    AUREA_CHECK_NEAR(l.radius_at_depth(c.focusDistance, c.nearZ), 0.0f, 1e-3f);        // plano de foco: nítido
    AUREA_CHECK_NEAR(l.radius_at_depth(4.0f * 540.0f, c.nearZ), 5.15f, 0.02f);          // 4 m: metade do infinito
    AUREA_CHECK_NEAR(l.radius_at_depth(1.0f * 540.0f, c.nearZ), -10.30f, 0.02f);        // 1 m: perto, mesmo raio
    // f/1.4 dobra; força 2 dobra; teleobjetiva desfoca mais que grande-angular.
    c.fStop = 1.4f;
    AUREA_CHECK_NEAR(scene3d::dof_lens(c, 1080).cocScale, 20.60f, 0.05f);
    c.blurAmount = 2.0f;
    AUREA_CHECK_NEAR(scene3d::dof_lens(c, 1080).cocScale, 41.20f, 0.1f);
    c.blurAmount = 1.0f;
    c.fStop = 2.8f;
    c.fovY = camera_fov_from_focal(85.0f) * kDeg2Rad;
    AUREA_CHECK(scene3d::dof_lens(c, 1080).cocScale > 2.5f * 10.30f);
    // Desligado, sem força ou sem foco: nenhum desfoque.
    c.blurAmount = 0.0f;
    AUREA_CHECK(!scene3d::dof_lens(c, 1080).active());
    c.blurAmount = 1.0f;
    c.dof = false;
    AUREA_CHECK(!scene3d::dof_lens(c, 1080).active());
}

AUREA_TEST(Scene3DLens, LensParametersKeyUndoAndSurviveSaveAndReopen) {
    const std::string path = std::string(std::getenv("TEMP") ? std::getenv("TEMP") : ".") + "/aurea_lente_camera.aurea";
    {
        LensRig rig;
        if (!rig.ok) return;
        AUREA_CHECK(lens(rig.e, rig.cam, 1, 1.0f).ok());
        AUREA_CHECK(lens(rig.e, rig.cam, 0, 85.0f).ok());
        AUREA_CHECK(lens(rig.e, rig.cam, 2, 500.0f).ok());
        AUREA_CHECK(lens(rig.e, rig.cam, 3, 1.4f).ok());
        AUREA_CHECK(lens(rig.e, rig.cam, 4, 2.0f).ok());
        AUREA_CHECK(!lens(rig.e, rig.cam, 3, 100.0f).ok());   // f/100 não existe aqui
        key(rig.e, rig.cam, TrackProperty::FocusDistance, 0, 300.0f);
        key(rig.e, rig.cam, TrackProperty::FocusDistance, 60, 900.0f);
        key(rig.e, rig.cam, TrackProperty::CameraBlur, 0, 2.0f);
        seek(rig.e, 30);
        std::vector<f32> q = rig.query();
        AUREA_CHECK_NEAR(q[2], 1.0f, 0.0f);
        AUREA_CHECK_NEAR(q[3], 600.0f, 0.5f);
        AUREA_CHECK_NEAR(q[4], 1.4f, 1e-4f);
        AUREA_CHECK_NEAR(q[5], 2.0f, 1e-4f);
        AUREA_CHECK_NEAR(q[6], 90.0f, 1e-3f);
        AUREA_CHECK_EQ(static_cast<u32>(q[7]), 2u | 8u);
        // Foco animado: mexer grava no cabeçote; desfazer desfaz só isso.
        AUREA_CHECK(lens(rig.e, rig.cam, 2, 700.0f).ok());
        AUREA_CHECK_NEAR(rig.query()[3], 700.0f, 0.5f);
        Command undo;
        undo.type = CommandType::Undo;
        AUREA_CHECK(rig.e.apply_command(undo).ok());
        AUREA_CHECK_NEAR(rig.query()[3], 600.0f, 0.5f);
        // O render lê o mesmo (câmera da cena no instante).
        const scene3d::SceneCamera sc = particle_camera_at(*comp_of(rig.e), 30.0, 320, 180);
        AUREA_CHECK(sc.dof);
        AUREA_CHECK_NEAR(sc.focusDistance, 600.0f, 0.5f);
        AUREA_CHECK_NEAR(sc.fStop, 1.4f, 1e-4f);
        AUREA_CHECK_NEAR(sc.blurAmount, 2.0f, 1e-4f);
        AUREA_CHECK_NEAR(sc.fovY / kDeg2Rad, camera_fov_from_focal(85.0f), 1e-3f);
        AUREA_CHECK(rig.e.save_project(path.c_str()).ok());
    }
    {
        LensRig rig;
        if (!rig.ok) return;
        AUREA_CHECK(rig.e.load_project(path.c_str()).ok());
        const Composition* c = comp_of(rig.e);
        const Layer* cam = nullptr;
        for (u32 i = 0; i < c->order().size(); ++i) {
            const Layer* l = c->layer(c->order().at(i));
            if (l && l->kind == LayerKind::Camera && l->camera.dofEnabled) cam = l;
        }
        AUREA_CHECK(cam != nullptr);
        if (!cam) return;
        AUREA_CHECK_NEAR(cam->camera.focalLength, 85.0f, 1e-3f);
        AUREA_CHECK_NEAR(cam->camera.fov, camera_fov_from_focal(85.0f), 1e-3f);
        AUREA_CHECK_NEAR(cam->camera.aperture, 1.4f, 1e-4f);
        AUREA_CHECK_NEAR(cam->camera.blurAmount, 2.0f, 1e-4f);
        const Track* focus = cam->tracks.find(TrackProperty::FocusDistance);
        AUREA_CHECK(focus && focus->keys.size() == 2);
        const Track* blur = cam->tracks.find(TrackProperty::CameraBlur);
        AUREA_CHECK(blur && blur->keys.size() == 1);
    }
    std::remove(path.c_str());
}

AUREA_TEST(Scene3DLens, PickFocusMeasuresTheDistanceToTheTappedModel) {
    LensRig rig;
    if (!rig.ok) return;
    ModelImport mi;
    mi.path = write_lens_triangle();
    const Result<u64> model = rig.e.import_model(mi);
    AUREA_CHECK(model.ok());
    if (!model.ok()) return;
    // A câmera nova fica a 1,2 × altura (216 px) do plano Z=0, onde o modelo nasce.
    const f32 atPlane = rig.e.pick_focus_distance(rig.cam, 160.0f, 95.0f);
    AUREA_CHECK_NEAR(atPlane, 216.0f, 1.0f);
    // Longe do modelo: nada a focar.
    AUREA_CHECK(rig.e.pick_focus_distance(rig.cam, 2.0f, 2.0f) < 0.0f);
    // Modelo 300 px mais fundo: a distância acompanha (eixo ótico).
    Layer* m = comp_of(rig.e)->layer(LayerId::unpack(*model));
    m->transform.position.z += 300.0f;
    const f32 deeper = rig.e.pick_focus_distance(rig.cam, 160.0f, 92.0f);
    std::printf("    pick focus: plano %.2f px, 300 px atras %.2f px\n", atPlane, deeper);
    AUREA_CHECK_NEAR(deeper, 516.0f, 1.5f);
    // Gravar o medido: DOF focado no modelo.
    AUREA_CHECK(lens(rig.e, rig.cam, 2, deeper).ok());
    AUREA_CHECK_NEAR(rig.query()[3], deeper, 1e-3f);
    std::remove(mi.path.c_str());
}

// Comunidade (2026-10-11): a câmera 3D afeta as camadas 2D ABAIXO dela, sem
// ligar o 3D em cada uma. Câmera nova liga; o parâmetro 7 desliga; camada
// acima da câmera não muda; o valor sobrevive ao salvar e reabrir.
AUREA_TEST(CameraLens, NewCameraAffects2DLayersBelowIt) {
    EngineConfig ec;
    ec.workerCount = 1;
    ec.disableAutosave = true;
    Engine e;
    AUREA_CHECK(e.initialize(ec).ok() && e.new_project(320, 180, 30.0, nullptr).ok());
    std::vector<u8> rgba(16 * 16 * 4, 200);
    const auto below = e.import_image(rgba.data(), 16, 16, "abaixo");
    AUREA_CHECK(below.ok()); if (!below.ok()) return;
    const auto cam = e.add_camera();
    AUREA_CHECK(cam.ok()); if (!cam.ok()) return;
    const auto above = e.import_image(rgba.data(), 16, 16, "acima");
    AUREA_CHECK(above.ok()); if (!above.ok()) return;
    Composition* comp = comp_of(e);
    const Layer* lb = comp->layer(LayerId::unpack(*below));
    const Layer* la = comp->layer(LayerId::unpack(*above));
    AUREA_CHECK(lb && la && !lb->threeD && !la->threeD);
    // 0.3.1: nasce no padrão do AE; o botão 3D da camada manda até a lente ligar a opção.
    AUREA_CHECK(!comp->layer(LayerId::unpack(*cam))->camera.affectsLayersBelow);
    AUREA_CHECK(!wants_layer_3d(*comp, *lb, FrameIndex{0}));
    std::vector<f32> v(10, 0.0f);
    AUREA_CHECK(e.query_camera_lens(*cam, v.data(), static_cast<u32>(v.size())));
    AUREA_CHECK_EQ(v[9], 0.0f);
    AUREA_CHECK(lens(e, *cam, 7, 1.0f).ok());
    comp = comp_of(e);
    lb = comp->layer(LayerId::unpack(*below));
    la = comp->layer(LayerId::unpack(*above));
    AUREA_CHECK(wants_layer_3d(*comp, *lb, FrameIndex{0}));
    AUREA_CHECK(!wants_layer_3d(*comp, *la, FrameIndex{0}));
    AUREA_CHECK(lens(e, *cam, 7, 0.0f).ok());
    AUREA_CHECK(!wants_layer_3d(*comp, *lb, FrameIndex{0}));
    AUREA_CHECK(lens(e, *cam, 7, 1.0f).ok());
    const std::string file = "camera_afeta_abaixo.aurea";
    AUREA_CHECK(e.save_project(file.c_str()).ok());
    AUREA_CHECK(e.load_project(file.c_str()).ok());
    comp = comp_of(e);
    const Layer* reopened = comp->layer(LayerId::unpack(*cam));
    AUREA_CHECK(reopened && reopened->camera.affectsLayersBelow);
    e.shutdown();
    std::remove(file.c_str());
    std::remove((file + ".bak").c_str());
}

// Regressão 0.4.2 (bug #8a): depois do "Reflective Floor" (quase preto, refletividade
// 0,9) os chips Visível / Só sombra / Sem chão mantinham o chão preto e espelhado —
// "Visível" nunca acendia e a sombra das luzes não aparecia nele. Saindo do preset o
// chão volta ao padrão; fora dele, trocar o modo mantém a aparência escolhida.
AUREA_TEST(Scene3DFloor, LeavingReflectiveFloorRestoresTheDefaultLook) {
    LensRig rig;
    AUREA_CHECK(rig.ok);
    if (!rig.ok) return;
    f32 f[8]{};
    AUREA_CHECK(rig.e.apply_reflective_floor());
    AUREA_CHECK(rig.e.query_scene_floor(f));
    AUREA_CHECK(Engine::is_reflective_floor(f));
    for (u32 mode : {1u, 2u, 0u}) {
        AUREA_CHECK(rig.e.apply_reflective_floor());
        AUREA_CHECK(rig.e.set_scene_floor_mode(mode));
        AUREA_CHECK(rig.e.query_scene_floor(f));
        const FloorSettings d;
        AUREA_CHECK_EQ(f[0], static_cast<f32>(mode));
        AUREA_CHECK_EQ(f[1], d.color.r);
        AUREA_CHECK_EQ(f[4], d.roughness);
        AUREA_CHECK_EQ(f[5], d.reflectivity);
        AUREA_CHECK_EQ(f[7], d.fade);
        AUREA_CHECK(!Engine::is_reflective_floor(f));
    }
    // Chão do usuário (não é o preset): só o modo muda.
    AUREA_CHECK(rig.e.set_scene_floor(1u, .3f, .2f, .1f, .4f, .6f, .7f, 9.0f));
    AUREA_CHECK(rig.e.set_scene_floor_mode(2u));
    AUREA_CHECK(rig.e.query_scene_floor(f));
    AUREA_CHECK_EQ(f[0], 2.0f);
    AUREA_CHECK(std::fabs(f[1] - .3f) < 1e-6f && std::fabs(f[4] - .4f) < 1e-6f && std::fabs(f[5] - .6f) < 1e-6f);
    AUREA_CHECK(std::fabs(f[6] - .7f) < 1e-6f && std::fabs(f[7] - 9.0f) < 1e-6f);
    // Um passo de desfazer por toque: volta ao modo 1 com a mesma aparência.
    Command undo; undo.type = CommandType::Undo;
    AUREA_CHECK(rig.e.apply_command(undo).ok());
    AUREA_CHECK(rig.e.query_scene_floor(f));
    AUREA_CHECK_EQ(f[0], 1.0f);
    AUREA_CHECK(std::fabs(f[1] - .3f) < 1e-6f);
}

// 1.2.0 (relatório #22): o ambiente monta peça por peça, sem preset — cada componente
// do chão e a cor da neblina mudam sozinhos, o resto fica, e cada um é um desfazer.
AUREA_TEST(Scene3DFloor, EnvironmentComponentsEditOneAtATime120) {
    LensRig rig;
    AUREA_CHECK(rig.ok);
    if (!rig.ok) return;
    f32 f[8]{}, fog[6]{};
    AUREA_CHECK(rig.e.set_scene_floor(1u, .3f, .2f, .1f, .4f, .6f, .7f, 9.0f));
    AUREA_CHECK(rig.e.set_scene3d_fog(true, 0.002f, 1.5f, .8f, .8f, .85f));
    const f32 want[7]{.5f, .25f, .75f, .15f, .35f, .45f, 30.0f};
    for (u32 i = 0; i < 7; ++i) AUREA_CHECK(rig.e.set_scene_environment_component(i, want[i]));
    AUREA_CHECK(rig.e.query_scene_floor(f));
    AUREA_CHECK_EQ(f[0], 1.0f);
    for (u32 i = 0; i < 7; ++i) AUREA_CHECK(std::fabs(f[i + 1] - want[i]) < 1e-6f);
    AUREA_CHECK(rig.e.set_scene_environment_component(7, .2f));
    AUREA_CHECK(rig.e.set_scene_environment_component(8, .4f));
    AUREA_CHECK(rig.e.set_scene_environment_component(9, .6f));
    AUREA_CHECK(rig.e.query_scene3d_fog(fog));
    AUREA_CHECK(fog[0] > .5f && std::fabs(fog[1] - 0.002f) < 1e-7f && std::fabs(fog[2] - 1.5f) < 1e-6f);
    AUREA_CHECK(std::fabs(fog[3] - .2f) < 1e-6f && std::fabs(fog[4] - .4f) < 1e-6f && std::fabs(fog[5] - .6f) < 1e-6f);
    // Fora da faixa é aparado; parâmetro desconhecido e NaN são recusados.
    AUREA_CHECK(rig.e.set_scene_environment_component(6, 500.0f));
    AUREA_CHECK(rig.e.query_scene_floor(f));
    AUREA_CHECK_EQ(f[7], 100.0f);
    AUREA_CHECK(!rig.e.set_scene_environment_component(10, .5f));
    AUREA_CHECK(!rig.e.set_scene_environment_component(0, std::nanf("")));
    // Um desfazer volta só o último componente.
    Command undo; undo.type = CommandType::Undo;
    AUREA_CHECK(rig.e.apply_command(undo).ok());
    AUREA_CHECK(rig.e.query_scene_floor(f));
    AUREA_CHECK(std::fabs(f[7] - 30.0f) < 1e-6f && std::fabs(f[1] - .5f) < 1e-6f);
}

// 0.4.6: câmera PARALELA (ortográfica). O plano das camadas 2D fica com o mesmo
// enquadramento; um ponto mais fundo não encolhe para o centro (sem perspectiva);
// o modo grava e volta pelo desfazer.
AUREA_TEST(CameraLens, ParallelCameraKeepsTheLayerPlaneAndDropsPerspective) {
    LensRig r;
    AUREA_CHECK(r.ok); if (!r.ok) return;
    const Composition* c = comp_of(r.e);
    auto project = [&](f32 x, f32 z) {
        const Mat4 vp = comp_view_projection(*c, FrameIndex{0});
        const Vec4 p = vp * Vec4{c->width() * 0.5f + x, c->height() * 0.5f, z, 1.0f};
        return p.x / p.w - c->width() * 0.5f;
    };
    const f32 perspNear = project(40.0f, 0.0f), perspDeep = project(40.0f, 600.0f);
    AUREA_CHECK(perspDeep < perspNear - 1.0f);   // perspectiva: o fundo encolhe
    AUREA_CHECK(lens(r.e, r.cam, 8, 1.0f).ok());
    AUREA_CHECK(r.camera()->camera.parallel);
    std::vector<f32> v(11, 0.0f);
    AUREA_CHECK(r.e.query_camera_lens(r.cam, v.data(), 11));
    AUREA_CHECK(v[10] == 1.0f);
    const f32 orthoNear = project(40.0f, 0.0f), orthoDeep = project(40.0f, 600.0f);
    AUREA_CHECK_NEAR(orthoNear, perspNear, 0.05f);   // mesmo enquadramento no plano z = 0
    AUREA_CHECK_NEAR(orthoDeep, orthoNear, 0.05f);   // sem perspectiva
    const scene3d::SceneCamera cam = comp_camera(*c, FrameIndex{0}, c->width(), c->height());
    AUREA_CHECK(cam.orthographic && cam.orthoHeight > 0.0f);
    // A profundidade continua Z reverso: mais perto = maior.
    const Mat4 proj = scene3d::camera_projection(cam, static_cast<f32>(c->width()) / c->height());
    const Vec4 a = proj * Vec4{0, 0, 100.0f, 1}, b = proj * Vec4{0, 0, 5000.0f, 1};
    AUREA_CHECK(a.z / a.w > b.z / b.w && b.z / b.w > 0.0f && a.z / a.w <= 1.0f);
    Command undo; undo.type = CommandType::Undo;
    AUREA_CHECK(r.e.apply_command(undo).ok());
    AUREA_CHECK(!r.camera()->camera.parallel);
}
