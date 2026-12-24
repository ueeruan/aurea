// =============================================================================
//  INTERFACE DO PROJETO: Composição (padrão) e Edição. A escolha fica no
//  projeto e nenhuma camada muda. Projeto da Edição antiga é convertido ao abrir.
// =============================================================================
#include "TestFramework.hpp"
#include "SyntheticVideo.hpp"

#include "aurea/Engine.hpp"
#include "aurea/core/Time.hpp"
#include "aurea/timeline/CutTransition.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

using namespace aurea;
using namespace aurea::test;

namespace {

struct UiRig {
    Engine e;
    UiRig() {
        EngineConfig ec;
        ec.workerCount = 1;
        ec.disableAutosave = true;
        AUREA_CHECK(e.initialize(ec).ok());
        AUREA_CHECK(e.new_project(320, 180, 30.0, nullptr).ok());
    }
    ~UiRig() { e.shutdown(); }
    Composition* comp() { return e.project()->timeline().composition(e.project()->timeline().current()); }
    Layer* L(u64 id) { return comp()->layer(LayerId::unpack(id)); }
    u64 add(LayerKind kind, const char* name, i64 start, i64 end) {
        const u64 id = comp()->add_layer(kind, name).pack();
        L(id)->start = FrameIndex{start};
        L(id)->end = FrameIndex{end};
        return id;
    }
    void undo() {
        Command u;
        u.type = CommandType::Undo;
        AUREA_CHECK(e.apply_command(u).ok());
    }
};

std::string temp_path(const char* name) {
    const char* dir = std::getenv("TEMP");
    return std::string(dir ? dir : ".") + "/" + name;
}

} // namespace

AUREA_TEST(UiMode, NewProjectOpensInCompositionAndRejectsUnknownModes) {
    UiRig r;
    AUREA_CHECK_EQ(r.e.project_ui_mode(), 0u);
    AUREA_CHECK(!r.e.set_project_ui_mode(kUiModeLegacyEdit));
    AUREA_CHECK(!r.e.set_project_ui_mode(3));
    AUREA_CHECK_EQ(r.e.project_ui_mode(), 0u);
    AUREA_CHECK(!r.e.edit_mode());
}

AUREA_TEST(UiMode, EditKeepsTheFreeLayersAndSurvivesSaveAndLoad) {
    UiRig r;
    const u64 video = r.add(LayerKind::Video, "V", 12, 60);
    AUREA_CHECK(r.e.set_project_ui_mode(kUiModeEdit));
    AUREA_CHECK(!r.e.edit_mode());
    AUREA_CHECK(!r.L(video)->magneticTrack);
    AUREA_CHECK_EQ(r.L(video)->start.value, 12);
    const std::string path = temp_path("aurea_test_ui_mode.aurea");
    AUREA_CHECK(r.e.save_project(path.c_str()).ok());
    UiRig other;
    AUREA_CHECK(other.e.load_project(path.c_str()).ok());
    AUREA_CHECK_EQ(other.e.project_ui_mode(), static_cast<u32>(kUiModeEdit));
    AUREA_CHECK(other.e.set_project_ui_mode(kUiModeComposition));
    AUREA_CHECK(other.e.save_project(path.c_str()).ok());
    AUREA_CHECK(r.e.load_project(path.c_str()).ok());
    AUREA_CHECK_EQ(r.e.project_ui_mode(), 0u);
    std::remove(path.c_str());
}

// ANR da 1.2.3 (nativeProjectUiMode): a thread da tela lê o modo e a profundidade do grupo a cada
// releitura do projeto e esperava a trava do modelo, que o render segura no preparo do quadro.
AUREA_TEST(UiMode, ModeAndGroupDepthAreReadWhileTheModelIsBusy) {
    UiRig r;
    const auto shape = r.e.add_shape(10);
    AUREA_CHECK(shape.ok());
    if (!shape.ok()) return;
    const u64 one[] = {*shape};
    const auto group = r.e.precompose(one, 1);
    AUREA_CHECK(group.ok());
    if (!group.ok()) return;
    AUREA_CHECK(r.e.open_precomp(*group));
    AUREA_CHECK(r.e.set_project_ui_mode(kUiModeEdit));

    std::atomic<bool> release{false}, held{false}, done{false};
    std::thread busy([&] { r.e.hold_model_lock_for_tests(release, &held); });
    while (!held.load()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    u32 mode = 99, depth = 99;
    std::thread ui([&] { mode = r.e.project_ui_mode(); depth = r.e.precomp_depth(); done.store(true); });
    for (int i = 0; i < 2000 && !done.load(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    AUREA_CHECK(done.load());   // com a trava ocupada o tempo todo
    release.store(true);
    ui.join();
    busy.join();
    AUREA_CHECK_EQ(mode, static_cast<u32>(kUiModeEdit));
    AUREA_CHECK_EQ(depth, 1u);
}

// A leitura sem trava nunca devolve o valor de antes: trocar, desfazer, entrar e sair do grupo,
// projeto novo e projeto aberto por cima.
AUREA_TEST(UiMode, ModeAndGroupDepthAreNeverStaleAfterAChange) {
    UiRig r;
    const auto shape = r.e.add_shape(10);
    AUREA_CHECK(shape.ok());
    if (!shape.ok()) return;
    AUREA_CHECK(r.e.set_project_ui_mode(kUiModeEdit));
    AUREA_CHECK_EQ(r.e.project_ui_mode(), static_cast<u32>(kUiModeEdit));
    const u64 one[] = {*shape};
    const auto group = r.e.precompose(one, 1);
    AUREA_CHECK(group.ok());
    if (!group.ok()) return;
    AUREA_CHECK(r.e.open_precomp(*group));
    AUREA_CHECK_EQ(r.e.precomp_depth(), 1u);
    r.undo();   // desfaz o "agrupar" de dentro: volta para fora, e o modo da tela não muda
    AUREA_CHECK_EQ(r.e.precomp_depth(), 0u);
    AUREA_CHECK_EQ(r.e.project_ui_mode(), static_cast<u32>(kUiModeEdit));
    const auto again = r.e.precompose(one, 1);
    AUREA_CHECK(again.ok());
    if (!again.ok()) return;
    AUREA_CHECK(r.e.open_precomp(*again));
    AUREA_CHECK(r.e.close_precomp());
    AUREA_CHECK_EQ(r.e.precomp_depth(), 0u);
    const std::string path = temp_path("aurea_test_ui_mode_fresh.aurea");
    AUREA_CHECK(r.e.save_project(path.c_str()).ok());
    AUREA_CHECK(r.e.open_precomp(*again));
    AUREA_CHECK(r.e.new_project(320, 180, 30.0, nullptr).ok());
    AUREA_CHECK_EQ(r.e.project_ui_mode(), 0u);
    AUREA_CHECK_EQ(r.e.precomp_depth(), 0u);
    AUREA_CHECK(r.e.load_project(path.c_str()).ok());
    AUREA_CHECK_EQ(r.e.project_ui_mode(), static_cast<u32>(kUiModeEdit));
    AUREA_CHECK_EQ(r.e.precomp_depth(), 0u);
    std::remove(path.c_str());
    r.e.shutdown();
    AUREA_CHECK_EQ(r.e.project_ui_mode(), 0u);
}

// Um projeto deixado na Edição antiga (trilha magnética) abre na nova, com as
// camadas no mesmo lugar e sem o ímã que só ela usava.
AUREA_TEST(UiMode, LegacyEditProjectOpensInTheNewEdit) {
    UiRig r;
    const u64 a = r.add(LayerKind::Video, "A", 0, 30), b = r.add(LayerKind::Video, "B", 30, 70);
    r.e.set_edit_mode(true);
    for (const u64 id : {a, b}) { r.L(id)->magneticTrack = true; r.L(id)->trackId = 7; }
    r.e.project()->editor_settings().uiMode = kUiModeLegacyEdit;
    const std::string path = temp_path("aurea_test_ui_mode_legacy.aurea");
    AUREA_CHECK(r.e.save_project(path.c_str()).ok());
    AUREA_CHECK(r.e.load_project(path.c_str()).ok());
    AUREA_CHECK_EQ(r.e.project_ui_mode(), static_cast<u32>(kUiModeEdit));
    AUREA_CHECK(!r.e.edit_mode());
    AUREA_CHECK_EQ(r.comp()->order().size(), 2u);
    const Layer* first = r.comp()->layer(r.comp()->order().at(0));
    const Layer* second = r.comp()->layer(r.comp()->order().at(1));
    AUREA_CHECK(first && second && !first->magneticTrack && !second->magneticTrack);
    AUREA_CHECK(first->trackId == 7u && second->trackId == 7u);
    AUREA_CHECK_EQ(second->start.value, 30); AUREA_CHECK_EQ(second->end.value, 70);
    std::remove(path.c_str());
}

// 1.2.6: na Composição o ímã herdado (Edição antiga, trilha principal) é solto ao abrir, sem
// mexer no tempo; ligado pela pessoa na 1.2.6 em diante, ele fica.
AUREA_TEST(UiMode, CompositionDropsTheInheritedMagnetOnceAndKeepsTheChosenOne) {
    UiRig r;
    const u64 a = r.add(LayerKind::Video, "A", 0, 30), b = r.add(LayerKind::Video, "B", 30, 70);
    r.e.set_edit_mode(true);
    for (const u64 id : {a, b}) { r.L(id)->magneticTrack = true; r.L(id)->trackId = 7; }
    const std::string path = temp_path("aurea_test_ui_mode_magnet.aurea");
    AUREA_CHECK(r.e.save_project(path.c_str()).ok());
    // Gravado já por esta versão: a escolha da pessoa sobrevive.
    AUREA_CHECK(r.e.load_project(path.c_str()).ok());
    AUREA_CHECK(r.e.edit_mode());
    AUREA_CHECK(r.comp()->layer(r.comp()->order().at(1))->magneticTrack);
    // Gravado como a 1.2.5: solto uma vez, com cada camada no mesmo tempo.
    r.e.project()->editor_settings().magnetReviewed = false;
    AUREA_CHECK(r.e.save_project(path.c_str()).ok());
    AUREA_CHECK(r.e.load_project(path.c_str()).ok());
    AUREA_CHECK(!r.e.edit_mode());
    for (u32 i = 0; i < 2; ++i) AUREA_CHECK(!r.comp()->layer(r.comp()->order().at(i))->magneticTrack);
    AUREA_CHECK_EQ(r.comp()->layer(r.comp()->order().at(1))->start.value, 30);
    // Sair da Edição solta a trilha principal quando o ímã da composição não está ligado.
    r.e.set_edit_mode(false);
    AUREA_CHECK(r.e.set_project_ui_mode(kUiModeEdit));
    r.comp()->layer(r.comp()->order().at(0))->magneticTrack = true;
    AUREA_CHECK(r.e.set_project_ui_mode(kUiModeComposition));
    for (u32 i = 0; i < 2; ++i) AUREA_CHECK(!r.comp()->layer(r.comp()->order().at(i))->magneticTrack);
    AUREA_CHECK_EQ(r.comp()->layer(r.comp()->order().at(1))->start.value, 30);
    AUREA_CHECK_EQ(r.comp()->layer(r.comp()->order().at(1))->end.value, 70);
    std::remove(path.c_str());
}

// O olho, o mudo e o solo eram da FAIXA: passam para as camadas dela.
AUREA_TEST(UiMode, LegacyTrackSwitchesMoveToTheLayers) {
    constexpr u32 kAudio = 1, kMuted = 4, kSolo = 8;
    const auto build = [](Composition& c) {
        const LayerId ids[] = {c.add_layer(LayerKind::Video, "V1"), c.add_layer(LayerKind::Video, "V2"),
                               c.add_layer(LayerKind::Audio, "A1"), c.add_layer(LayerKind::Audio, "A2")};
        for (u32 i = 0; i < 4; ++i) c.layer(ids[i])->trackId = i + 1;
        c.layer(ids[1])->audioTrackId = 4;
        return std::vector<LayerId>(ids, ids + 4);
    };
    Composition muted;
    auto id = build(muted);
    muted.restore_edit_track(1, 0); muted.restore_edit_track(2, kMuted);
    muted.restore_edit_track(3, kAudio | kMuted); muted.restore_edit_track(4, kAudio);
    muted.retire_edit_tracks(true);
    AUREA_CHECK(muted.layer(id[0])->visible && muted.layer(id[0])->muted);      // o som do V1 tocava na A1, muda
    AUREA_CHECK(!muted.layer(id[1])->visible && !muted.layer(id[1])->muted);    // o do V2 tocava na A2
    AUREA_CHECK(muted.layer(id[2])->muted && !muted.layer(id[3])->muted);

    Composition solo;
    id = build(solo);
    solo.restore_edit_track(3, kAudio); solo.restore_edit_track(4, kAudio | kSolo);
    solo.retire_edit_tracks(true);
    AUREA_CHECK(solo.layer(id[0])->muted && solo.layer(id[2])->muted);
    AUREA_CHECK(!solo.layer(id[1])->muted && !solo.layer(id[3])->muted);

    // Projeto que estava na Composição: as chaves da faixa não valiam.
    Composition idle;
    id = build(idle);
    idle.restore_edit_track(2, kMuted); idle.restore_edit_track(3, kAudio | kMuted);
    idle.retire_edit_tracks(false);
    for (const LayerId l : id) AUREA_CHECK(idle.layer(l)->visible && !idle.layer(l)->muted);
}

AUREA_TEST(UiMode, ArrangedRowsShareSpaceAndKeepTheStacking) {
    Composition c;
    const auto add = [&](LayerKind kind, i64 from, i64 to) {
        const LayerId id = c.add_layer(kind, "x");
        c.layer(id)->start = FrameIndex{from}; c.layer(id)->end = FrameIndex{to};
        return id;
    };
    const LayerId a = add(LayerKind::Video, 0, 30), b = add(LayerKind::Video, 30, 60);
    const LayerId flash = add(LayerKind::Shape, 70, 80), photo = add(LayerKind::Image, 60, 90);
    const LayerId s1 = add(LayerKind::Audio, 0, 20), s2 = add(LayerKind::Audio, 10, 30), s3 = add(LayerKind::Audio, 40, 50);
    c.arrange_rows();
    AUREA_CHECK_EQ(c.layer(a)->trackId, c.layer(b)->trackId);
    AUREA_CHECK(c.layer(flash)->trackId != c.layer(a)->trackId);
    AUREA_CHECK(c.layer(photo)->trackId != c.layer(a)->trackId);       // estava por cima do flash: continua
    AUREA_CHECK(c.z_index_of(photo) > c.z_index_of(flash));
    AUREA_CHECK(c.layer(s1)->trackId != c.layer(s2)->trackId);
    AUREA_CHECK_EQ(c.layer(s1)->trackId, c.layer(s3)->trackId);
}

AUREA_TEST(UiMode, ToOverlayLeavesTheMainTrackPackedAndUndoesOnce) {
    UiRig r;
    r.e.set_edit_mode(true);
    // Três cortes na trilha principal (modo Edição: cada um entra no fim dela).
    const u64 a = r.comp()->add_layer(LayerKind::Video, "A").pack();
    r.L(a)->start = FrameIndex{0}; r.L(a)->end = FrameIndex{30};
    const u64 b = r.comp()->add_layer(LayerKind::Video, "B").pack();
    r.L(b)->start = FrameIndex{30}; r.L(b)->end = FrameIndex{60}; r.L(b)->trackId = r.L(a)->trackId; r.L(b)->magneticTrack = true;
    const u64 c = r.comp()->add_layer(LayerKind::Video, "C").pack();
    r.L(c)->start = FrameIndex{60}; r.L(c)->end = FrameIndex{90}; r.L(c)->trackId = r.L(a)->trackId; r.L(c)->magneticTrack = true;
    r.L(a)->magneticTrack = true;
    const u32 main = r.L(a)->trackId;
    AUREA_CHECK(r.e.move_clip_to_overlay(b, 15));
    AUREA_CHECK(r.L(b)->trackId != main);
    AUREA_CHECK(!r.L(b)->magneticTrack);
    AUREA_CHECK_EQ(r.L(b)->start.value, 15); AUREA_CHECK_EQ(r.L(b)->end.value, 45);
    AUREA_CHECK_EQ(r.L(c)->start.value, 30);   // o buraco de B fechou
    AUREA_CHECK(r.comp()->z_index_of(LayerId::unpack(b)) > r.comp()->z_index_of(LayerId::unpack(c)));
    r.undo();
    AUREA_CHECK_EQ(r.L(b)->trackId, main);
    AUREA_CHECK_EQ(r.L(b)->start.value, 30);
    AUREA_CHECK_EQ(r.L(c)->start.value, 60);
}

AUREA_TEST(UiMode, ToMainTrackAppendsAtTheEndMagnetic) {
    UiRig r;
    const u64 a = r.add(LayerKind::Video, "A", 0, 30);
    const u64 o = r.add(LayerKind::Image, "O", 5, 20);
    r.e.set_edit_mode(true);
    AUREA_CHECK(!r.e.move_clip_to_main_track(a));   // a própria trilha principal
    AUREA_CHECK(r.e.move_clip_to_main_track(o));
    AUREA_CHECK_EQ(r.L(o)->trackId, r.L(a)->trackId);
    AUREA_CHECK(r.L(o)->magneticTrack);
    AUREA_CHECK_EQ(r.L(o)->start.value, 30); AUREA_CHECK_EQ(r.L(o)->end.value, 45);
    AUREA_CHECK(!r.e.move_clip_to_main_track(o));   // já mora nela
    const u64 t = r.add(LayerKind::Text, "T", 0, 10);
    AUREA_CHECK(!r.e.move_clip_to_main_track(t));   // texto não é trilha principal
}

AUREA_TEST(UiMode, PhotosJoinTheEndOfTheMainTrackForThreeSeconds) {
    UiRig r;
    r.e.set_edit_mode(true);
    std::vector<u8> px(16 * 9 * 4, 200);
    const auto first = r.e.import_image(px.data(), 16, 9, "A", "test://a");
    AUREA_CHECK(first.ok());
    const auto second = r.e.import_image(px.data(), 16, 9, "B", "test://b");
    AUREA_CHECK(second.ok());
    if (!first.ok() || !second.ok()) return;
    const Layer* a = r.L(*first);
    const Layer* b = r.L(*second);
    AUREA_CHECK(a && b);
    if (!a || !b) return;
    AUREA_CHECK(a->magneticTrack && b->magneticTrack);
    AUREA_CHECK_EQ(a->start.value, 0);                   // a primeira foto abre a trilha no zero
    AUREA_CHECK_EQ(a->end.value - a->start.value, 90);
    AUREA_CHECK_EQ(a->trackId, b->trackId);
    AUREA_CHECK_EQ(b->start.value, a->end.value);   // encostada no fim, não no cabeçote
    AUREA_CHECK_EQ(b->end.value - b->start.value, 90);   // 3 s a 30 fps
}

AUREA_TEST(UiMode, CutTransitionSetsBothSidesInOneUndo) {
    UiRig r;
    const u64 a = r.add(LayerKind::Video, "A", 0, 30);
    const u64 b = r.add(LayerKind::Video, "B", 30, 40);
    AUREA_CHECK(r.e.set_cut_transition(a, b, 1, 15));
    AUREA_CHECK_EQ(r.L(a)->transitionOut, 1); AUREA_CHECK_EQ(r.L(a)->transitionOutFrames, 15u);
    AUREA_CHECK_EQ(r.L(b)->transitionIn, 1);  AUREA_CHECK_EQ(r.L(b)->transitionInFrames, 5u);   // metade de B
    AUREA_CHECK_EQ(r.e.cut_transition(b), 1u);
    AUREA_CHECK(!r.e.set_cut_transition(a, b, 9, 15));
    r.undo();
    AUREA_CHECK_EQ(r.L(a)->transitionOut, 0); AUREA_CHECK_EQ(r.L(b)->transitionIn, 0);
}

AUREA_TEST(UiMode, CatalogCutUsesBothAdjacentClipsAcrossTracks) {
    UiRig r;
    const u64 a = r.add(LayerKind::Image, "A", 0, 30);
    const u64 b = r.add(LayerKind::Video, "B", 30, 50);
    const u64 later = r.add(LayerKind::Video, "Later", 51, 80);
    const u64 audio = r.add(LayerKind::Audio, "Audio", 50, 80);
    r.L(a)->trackId = 10;
    r.L(b)->trackId = 20;
    constexpr u32 id = 512;
    AUREA_CHECK(!r.e.set_cut_transition(b, later, id, 15));
    AUREA_CHECK(!r.e.set_cut_transition(b, audio, id, 15));
    AUREA_CHECK(r.e.set_cut_transition(a, b, id, 15, "Aberracao"));
    const u64 adjustmentId = r.e.cut_transition_layer(b);
    const Layer* adjustment = r.L(adjustmentId);
    AUREA_CHECK(adjustment && adjustment->adjustment);
    if (!adjustment) return;
    AUREA_CHECK_EQ(adjustment->kind, LayerKind::Adjustment);
    AUREA_CHECK_EQ(adjustment->name, std::string("Aberracao"));
    AUREA_CHECK(!adjustment->magneticTrack);
    AUREA_CHECK(adjustment->trackId != r.L(a)->trackId && adjustment->trackId != r.L(b)->trackId);
    AUREA_CHECK_EQ(r.comp()->order().at(2).pack(), adjustmentId);
    AUREA_CHECK_EQ(adjustment->start.value, 15);
    AUREA_CHECK_EQ(adjustment->end.value, 45);
    AUREA_CHECK_EQ(r.e.cut_transition(b), id);
    AUREA_CHECK_EQ(r.L(a)->transitionOut, 0);
    AUREA_CHECK_EQ(r.L(b)->transitionIn, 0);
    u64 outgoing = 0, incoming = 0;
    u32 preset = 0, frames = 0;
    AUREA_CHECK(r.e.cut_transition_layer_info(adjustmentId, outgoing, incoming, preset, frames));
    AUREA_CHECK_EQ(outgoing, a);
    AUREA_CHECK_EQ(incoming, b);
    AUREA_CHECK_EQ(preset, id);
    AUREA_CHECK_EQ(frames, 15u);
    AUREA_CHECK_EQ(adjustment->cutOutFrames, 15u);
    AUREA_CHECK_EQ(adjustment->cutInFrames, 15u);
    AUREA_CHECK(r.e.set_cut_transition(a, b, 17, 6, "Zoom"));
    AUREA_CHECK_EQ(r.e.cut_transition_layer(b), adjustmentId);
    AUREA_CHECK_EQ(r.L(adjustmentId)->cutPreset, 17);
    AUREA_CHECK_EQ(r.L(adjustmentId)->start.value, 24);
    AUREA_CHECK_EQ(r.L(adjustmentId)->end.value, 36);
    r.undo();
    AUREA_CHECK_EQ(r.e.cut_transition_layer(b), adjustmentId);
    AUREA_CHECK_EQ(r.e.cut_transition(b), id);

    AUREA_CHECK(r.e.set_cut_transition(a, b, 0, 0));
    AUREA_CHECK_EQ(r.e.cut_transition_layer(b), 0u);
    AUREA_CHECK_EQ(r.e.cut_transition(b), 0u);
    AUREA_CHECK(!r.L(adjustmentId));
    r.undo();
    AUREA_CHECK_EQ(r.e.cut_transition_layer(b), adjustmentId);
}

AUREA_TEST(UiMode, LegacyCatalogCutStillReadsOriginalClipEdges) {
    UiRig r;
    const u64 a = r.add(LayerKind::Image, "A", 0, 30);
    const u64 b = r.add(LayerKind::Video, "B", 30, 50);
    constexpr u16 id = 512;
    r.L(a)->transitionOut = r.L(b)->transitionIn = id;
    r.L(a)->transitionOutFrames = r.L(b)->transitionInFrames = 15;
    AUREA_CHECK_EQ(r.e.cut_transition(b), id);
    AUREA_CHECK_EQ(r.e.cut_transition_layer(b), 0u);
    const auto outgoing = cut_transition::sample_for_clip(*r.comp(), *r.L(a), 28.75, false, true);
    const auto incoming = cut_transition::sample_for_clip(*r.comp(), *r.L(b), 29.5, false, true);
    AUREA_CHECK(outgoing.preset && outgoing.preset == incoming.preset);
    AUREA_CHECK(!outgoing.incoming && incoming.incoming);
    AUREA_CHECK_EQ(outgoing.framesFromCut, -0.25f);
    AUREA_CHECK_EQ(incoming.framesFromCut, 0.0f);
    AUREA_CHECK(!cut_transition::sample_for_clip(*r.comp(), *r.L(a), 29.5, false, true).preset);
    AUREA_CHECK(!cut_transition::sample_for_clip(*r.comp(), *r.L(a), 14.0, false, true).preset);
    r.L(b)->start = FrameIndex{31};
    AUREA_CHECK(!cut_transition::sample_for_clip(*r.comp(), *r.L(a), 29.0, false, true).preset);
    r.L(b)->start = FrameIndex{30};
    AUREA_CHECK(r.e.set_cut_transition(a, b, id, 15));
    AUREA_CHECK(r.e.cut_transition_layer(b) != 0u);
    AUREA_CHECK_EQ(r.L(a)->transitionOutFrames, 0u);
    AUREA_CHECK_EQ(r.L(b)->transitionInFrames, 0u);
    r.undo();
    AUREA_CHECK_EQ(r.e.cut_transition_layer(b), 0u);
    AUREA_CHECK_EQ(r.L(a)->transitionOutFrames, 15u);
    AUREA_CHECK_EQ(r.L(b)->transitionInFrames, 15u);
}

AUREA_TEST(UiMode, CatalogCutKeepsBothSidesForOneFrameClips) {
    UiRig r;
    const u64 a = r.add(LayerKind::Image, "A", 0, 1);
    const u64 b = r.add(LayerKind::Image, "B", 1, 2);
    AUREA_CHECK(r.e.set_cut_transition(a, b, 16, 10));
    const Layer* adjustment = r.L(r.e.cut_transition_layer(b));
    AUREA_CHECK(adjustment);
    if (!adjustment) return;
    AUREA_CHECK_EQ(adjustment->cutOutFrames, 1u);
    AUREA_CHECK_EQ(adjustment->cutInFrames, 1u);
    AUREA_CHECK_EQ(adjustment->start.value, 0);
    AUREA_CHECK_EQ(adjustment->end.value, 2);
}

AUREA_TEST(UiMode, CutAdjustmentReopensWithRemappedSourcesAndDuration) {
    UiRig r;
    const u64 incoming = r.add(LayerKind::Image, "Right", 30, 60);
    const u64 outgoing = r.add(LayerKind::Image, "Left", 0, 30);
    AUREA_CHECK(r.comp()->reorder_layer(LayerId::unpack(outgoing), 0));
    AUREA_CHECK(r.e.set_cut_transition(outgoing, incoming, 771, 12, "Zoom"));
    const std::string path = temp_path("aurea_test_cut_adjustment.aurea");
    AUREA_CHECK(r.e.save_project(path.c_str()).ok());
    AUREA_CHECK(r.e.load_project(path.c_str()).ok());
    std::remove(path.c_str());

    const auto loadedOutgoing = r.comp()->order().at(0).pack();
    const auto loadedIncoming = r.comp()->order().at(1).pack();
    AUREA_CHECK(loadedOutgoing != outgoing && loadedIncoming != incoming);
    const auto adjustmentId = r.e.cut_transition_layer(loadedIncoming);
    u64 a = 0, b = 0;
    u32 preset = 0, frames = 0;
    AUREA_CHECK(r.e.cut_transition_layer_info(adjustmentId, a, b, preset, frames));
    AUREA_CHECK_EQ(a, loadedOutgoing);
    AUREA_CHECK_EQ(b, loadedIncoming);
    AUREA_CHECK_EQ(preset, 771u);
    AUREA_CHECK_EQ(frames, 12u);
    AUREA_CHECK_EQ(r.e.cut_transition(b), 771u);
    const Layer* adjustment = r.L(adjustmentId);
    AUREA_CHECK(adjustment && adjustment->name == "Zoom");
}

AUREA_TEST(UiMode, CopiedCutOwnsOnlyClipsThatWereCopiedWithIt) {
    UiRig r;
    const u64 a = r.add(LayerKind::Image, "Left", 0, 30);
    const u64 b = r.add(LayerKind::Image, "Right", 30, 60);
    AUREA_CHECK(r.e.set_cut_transition(a, b, 16, 10));
    const u64 adjustment = r.e.cut_transition_layer(b);
    const LayerId duplicate = r.comp()->duplicate_layer(LayerId::unpack(adjustment), FrameIndex{20});
    AUREA_CHECK(duplicate.valid());
    if (!duplicate.valid()) return;
    AUREA_CHECK(!r.comp()->layer(duplicate)->cutIncoming.valid());
    AUREA_CHECK_EQ(r.e.cut_transition_layer(b), adjustment);
    AUREA_CHECK_EQ(r.e.copy_layers(&adjustment, 1), 1u);
    AUREA_CHECK_EQ(r.e.paste_layers(60), 1u);
    const Layer* pasted = r.comp()->layer(r.comp()->order().at(4));
    AUREA_CHECK(pasted && !pasted->cutOutgoing.valid());
    AUREA_CHECK_EQ(r.e.cut_transition_layer(b), adjustment);
    const u64 wholeCut[] = {a, b, adjustment};
    AUREA_CHECK_EQ(r.e.copy_layers(wholeCut, 3), 3u);
    AUREA_CHECK_EQ(r.e.paste_layers(70), 3u);
    const u64 copiedOutgoing = r.comp()->order().at(5).pack();
    const u64 copiedIncoming = r.comp()->order().at(6).pack();
    const u64 copiedAdjustment = r.e.cut_transition_layer(copiedIncoming);
    AUREA_CHECK(copiedAdjustment && copiedAdjustment != adjustment);
    u64 boundOutgoing = 0, boundIncoming = 0;
    u32 preset = 0, frames = 0;
    AUREA_CHECK(r.e.cut_transition_layer_info(copiedAdjustment, boundOutgoing, boundIncoming, preset, frames));
    AUREA_CHECK_EQ(boundOutgoing, copiedOutgoing);
    AUREA_CHECK_EQ(boundIncoming, copiedIncoming);
    AUREA_CHECK_EQ(preset, 16u);
    AUREA_CHECK_EQ(frames, 10u);
}

AUREA_TEST(UiMode, AdjacentLegacyCatalogCutsShareTheMiddleClipAndMeetAtNeutral) {
    UiRig r;
    const u64 a = r.add(LayerKind::Image, "A", 0, 20);
    const u64 b = r.add(LayerKind::Image, "B", 20, 32);
    const u64 c = r.add(LayerKind::Image, "C", 32, 50);
    r.L(a)->transitionOut = r.L(b)->transitionIn = 16;
    r.L(b)->transitionOut = r.L(c)->transitionIn = 17;
    r.L(a)->transitionOutFrames = r.L(b)->transitionInFrames = 10;
    r.L(b)->transitionOutFrames = r.L(c)->transitionInFrames = 10;
    const auto sample = [&](f64 time) { return cut_transition::sample_for_clip(*r.comp(), *r.L(b), time, false, true); };
    const auto first = sample(25.0);
    AUREA_CHECK(first.incoming && first.preset && first.preset->id == 16);
    AUREA_CHECK_EQ(first.sideFrames, 5.5f);
    AUREA_CHECK(!sample(25.5).preset);
    const auto last = sample(26.0);
    AUREA_CHECK(!last.incoming && last.preset && last.preset->id == 17);
    AUREA_CHECK_EQ(last.sideFrames, 5.5f);
    r.L(c)->start = FrameIndex{33};   // a disconnected edge no longer consumes space
    const auto withGap = sample(26.0);
    AUREA_CHECK(withGap.incoming && withGap.preset && withGap.preset->id == 16);
    AUREA_CHECK_EQ(withGap.sideFrames, 10.0f);
}

AUREA_TEST(UiMode, FirstMainClipToOverlayLeavesTheRestAsMainTrack) {
    UiRig r;
    r.e.set_edit_mode(true);
    std::vector<u8> px(16 * 9 * 4, 120);
    const auto a = r.e.import_image(px.data(), 16, 9, "A", "test://a");
    const auto b = r.e.import_image(px.data(), 16, 9, "B", "test://b");
    AUREA_CHECK(a.ok() && b.ok());
    if (!a.ok() || !b.ok()) return;
    AUREA_CHECK(r.e.move_clip_to_overlay(*a));
    // O primeiro corte sobe para uma linha acima; o B vira a trilha principal e encosta no zero.
    AUREA_CHECK(r.L(*a)->trackId != r.L(*b)->trackId);
    AUREA_CHECK(r.comp()->z_index_of(LayerId::unpack(*a)) > r.comp()->z_index_of(LayerId::unpack(*b)));
    AUREA_CHECK_EQ(r.L(*b)->start.value, 0);
}

// Edição: uma faixa guarda várias camadas, então os pedaços ficam na mesma
// (inclusive a camada de linha 0, de projeto antigo).
AUREA_TEST(UiMode, SplitKeepsBothPiecesOnTheSameRowInEditing) {
    UiRig r;
    const u64 layer = r.add(LayerKind::Text, "T", 0, 60);
    r.L(layer)->trackId = 0;
    AUREA_CHECK(r.e.set_project_ui_mode(kUiModeEdit));
    Command split;
    split.type = CommandType::LayerSplit;
    split.layer_ref.layer = LayerId::unpack(layer);
    split.layer_split.at = FrameIndex{25};
    AUREA_CHECK(r.e.apply_command(split).ok());
    u32 pieces = 0;
    r.comp()->layers().for_each([&](LayerId, const Layer& l) {
        if (l.trackId != 0 && l.trackId == r.L(layer)->trackId && l.name == r.L(layer)->name) ++pieces;
    });
    AUREA_CHECK_EQ(pieces, 2u);
}

AUREA_TEST(UiMode, ArrangedTracksKeepTheStacking) {
    UiRig r;
    const u64 a = r.add(LayerKind::Video, "A", 0, 30), b = r.add(LayerKind::Video, "B", 30, 60), t = r.add(LayerKind::Text, "T", 10, 40);
    AUREA_CHECK(r.e.arrange_tracks());
    AUREA_CHECK(!r.e.arrange_tracks());
    AUREA_CHECK_EQ(r.L(a)->trackId, r.L(b)->trackId);
    AUREA_CHECK(r.L(a)->trackId >= Engine::kArrangedTrack);
    AUREA_CHECK(r.L(t)->trackId > r.L(a)->trackId);
}

AUREA_TEST(UiMode, DroppingAClipOverwritesInsertsAndCopies) {
    UiRig r;
    AUREA_CHECK(r.e.set_project_ui_mode(kUiModeEdit));
    const u64 a = r.add(LayerKind::Shape, "A", 0, 90), b = r.add(LayerKind::Shape, "B", 0, 20);
    AUREA_CHECK(r.e.arrange_tracks());
    const u32 main = r.L(a)->trackId;
    const auto track = [&](u32 id) {
        std::vector<std::pair<i64, i64>> out;
        r.comp()->layers().for_each([&](LayerId, const Layer& l) { if (l.trackId == id) out.emplace_back(l.start.value, l.end.value); });
        std::sort(out.begin(), out.end());
        return out;
    };
    using Spans = std::vector<std::pair<i64, i64>>;
    // Por cima do meio: os dois lados do clipe coberto ficam.
    AUREA_CHECK_EQ(r.e.drop_clips(&b, 1, 30, a, false, false), b);
    AUREA_CHECK(track(main) == (Spans{{0, 30}, {30, 50}, {50, 90}}));
    r.undo();
    AUREA_CHECK(track(main) == (Spans{{0, 90}}));
    AUREA_CHECK_EQ(r.L(b)->start.value, 0);
    // Empurrando: nada some.
    AUREA_CHECK_EQ(r.e.drop_clips(&b, 1, 30, a, true, false), b);
    AUREA_CHECK(track(main) == (Spans{{0, 30}, {30, 50}, {50, 110}}));
    r.undo();
    // Cópia numa faixa nova: o original não anda.
    r.L(b)->start = FrameIndex{5}; r.L(b)->end = FrameIndex{25};
    const u64 copy = r.e.drop_clips(&b, 1, 10, Engine::kTrackAbove, false, true);
    AUREA_CHECK(copy != 0 && copy != b);
    AUREA_CHECK_EQ(r.L(b)->start.value, 5); AUREA_CHECK_EQ(r.L(copy)->start.value, 15); AUREA_CHECK_EQ(r.L(copy)->end.value, 35);
    AUREA_CHECK(r.L(copy)->trackId != r.L(b)->trackId);
    AUREA_CHECK(r.comp()->z_index_of(LayerId::unpack(copy)) > r.comp()->z_index_of(LayerId::unpack(b)));
    r.undo();
    // Clipe travado no caminho: nada muda.
    r.L(a)->locked = true;
    AUREA_CHECK_EQ(r.e.drop_clips(&b, 1, 30, a, false, false), 0u);
    AUREA_CHECK_EQ(r.L(b)->start.value, 5);
}
