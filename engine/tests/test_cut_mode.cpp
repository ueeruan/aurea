// =============================================================================
//  AUREACUT: a trilha principal que se fecha sozinha, o que está por cima
//  acompanhando o corte, faixas por família e a duração no fim do conteúdo.
// =============================================================================
#include "TestFramework.hpp"

#include "aurea/Engine.hpp"
#include "aurea/timeline/CutTransition.hpp"

#include <cstdlib>
#include <string>

using namespace aurea;
using namespace aurea::test;

namespace {

struct CutRig {
    Engine e;
    u64 a = 0, b = 0, c = 0;
    CutRig() {
        EngineConfig ec;
        ec.workerCount = 1;
        ec.disableAutosave = true;
        AUREA_CHECK(e.initialize(ec).ok());
        AUREA_CHECK(e.new_project(320, 180, 30.0, nullptr).ok());
        e.set_cut_follow(true);
    }
    ~CutRig() { e.shutdown(); }
    /// Três fotos de 30 quadros e o projeto no AUREACUT.
    void three() {
        a = add(LayerKind::Image, "A", 0, 30);
        b = add(LayerKind::Image, "B", 30, 60);
        c = add(LayerKind::Image, "C", 60, 90);
        AUREA_CHECK(e.set_project_ui_mode(kUiModeCut));
    }
    Composition* comp() { return e.project()->timeline().composition(e.project()->timeline().current()); }
    Layer* L(u64 id) { return comp()->layer(LayerId::unpack(id)); }
    i64 s(u64 id) { return L(id)->start.value; }
    i64 t(u64 id) { return L(id)->end.value; }
    i64 z(u64 id) { return comp()->z_index_of(LayerId::unpack(id)); }
    u64 add(LayerKind kind, const char* name, i64 start, i64 end) {
        const u64 id = comp()->add_layer(kind, name).pack();
        L(id)->start = FrameIndex{start};
        L(id)->end = FrameIndex{end};
        return id;
    }
    void run(CommandType type, u64 layer = 0, i64 at = 0) {
        Command k;
        k.type = type;
        if (type == CommandType::LayerSplit) { k.layer_split.layer = LayerId::unpack(layer); k.layer_split.at = FrameIndex{at}; }
        AUREA_CHECK(e.apply_command(k).ok());
    }
    void undo() { run(CommandType::Undo); }
};

} // namespace

AUREA_TEST(CutMode, EnteringPicksTheMainTrackWithoutMovingAnything) {
    CutRig r;
    r.a = r.add(LayerKind::Video, "A", 0, 30);
    r.b = r.add(LayerKind::Video, "B", 30, 60);
    const u64 over = r.add(LayerKind::Image, "O", 10, 40), text = r.add(LayerKind::Text, "T", 5, 25);
    const u64 song = r.add(LayerKind::Audio, "S", 0, 80);
    AUREA_CHECK(r.e.set_project_ui_mode(kUiModeCut));
    AUREA_CHECK_EQ(r.e.project_ui_mode(), static_cast<u32>(kUiModeCut));
    AUREA_CHECK(!r.e.edit_mode());
    AUREA_CHECK(r.L(r.a)->magneticTrack && r.L(r.b)->magneticTrack);
    AUREA_CHECK_EQ(r.L(r.a)->trackId, r.L(r.b)->trackId);
    AUREA_CHECK(!r.L(over)->magneticTrack && !r.L(text)->magneticTrack && !r.L(song)->magneticTrack);
    AUREA_CHECK(r.s(r.b) == 30 && r.s(over) == 10 && r.s(text) == 5 && r.s(song) == 0);
    AUREA_CHECK_EQ(r.comp()->duration().value, 80);
    AUREA_CHECK(!r.e.cut_prepare());   // nada a refazer
    // Sair solta a trilha principal, nas duas direções, sem mexer no tempo.
    AUREA_CHECK(r.e.set_project_ui_mode(kUiModeEdit));
    AUREA_CHECK(!r.L(r.a)->magneticTrack && r.L(r.a)->trackId == r.L(r.b)->trackId && r.s(r.b) == 30);
}

AUREA_TEST(CutMode, SurvivesSaveAndLoad) {
    CutRig r;
    r.three();
    const char* dir = std::getenv("TEMP");
    const std::string path = std::string(dir ? dir : ".") + "/aurea_test_cut_mode.aurea";
    AUREA_CHECK(r.e.save_project(path.c_str()).ok());
    AUREA_CHECK(r.e.load_project(path.c_str()).ok());
    AUREA_CHECK_EQ(r.e.project_ui_mode(), static_cast<u32>(kUiModeCut));
    for (u32 i = 0; i < 3; ++i) AUREA_CHECK(r.comp()->layer(r.comp()->order().at(i))->magneticTrack);
    std::remove(path.c_str());
}

AUREA_TEST(CutMode, InsertGoesToTheNearestSeamAndPushesTheRest) {
    CutRig r;
    r.three();
    const u64 n = r.add(LayerKind::Image, "N", 0, 20), m = r.add(LayerKind::Image, "M", 0, 10);
    const u64 text = r.add(LayerKind::Text, "T", 35, 50);
    const u64 both[] = {n, m};
    AUREA_CHECK(r.e.cut_insert_main(both, 2, 38));   // dentro do B, mais perto do começo dele
    AUREA_CHECK(r.s(n) == 30 && r.t(n) == 50 && r.s(m) == 50 && r.t(m) == 60);
    AUREA_CHECK(r.s(r.b) == 60 && r.s(r.c) == 90 && r.s(r.a) == 0);
    AUREA_CHECK_EQ(r.s(text), 65);                  // acompanhou o B
    AUREA_CHECK(r.L(n)->magneticTrack && r.z(n) < r.z(text));
    AUREA_CHECK_EQ(r.comp()->duration().value, 120);
    r.undo();
    AUREA_CHECK(r.s(r.b) == 30 && r.s(text) == 35 && !r.L(n)->magneticTrack);
    const u64 end = r.add(LayerKind::Image, "E", 0, 15);
    AUREA_CHECK(r.e.cut_insert_main(&end, 1, -1));
    AUREA_CHECK_EQ(r.s(end), 90);
}

AUREA_TEST(CutMode, FirstMediaOpensAnEmptyMainTrack) {
    CutRig r;
    AUREA_CHECK(r.e.set_project_ui_mode(kUiModeCut));
    const u64 n = r.add(LayerKind::Image, "N", 12, 42);
    AUREA_CHECK(r.e.cut_insert_main(&n, 1, 12));
    AUREA_CHECK(r.L(n)->magneticTrack && r.s(n) == 0 && r.t(n) == 30);
    AUREA_CHECK_EQ(r.comp()->duration().value, 30);
}

AUREA_TEST(CutMode, FollowersMoveWithTheirClipAndMusicStays) {
    CutRig r;
    r.three();
    const u64 text = r.add(LayerKind::Text, "T", 65, 80), fx = r.add(LayerKind::Adjustment, "F", 40, 50);
    const u64 song = r.add(LayerKind::Audio, "S", 0, 90);
    r.L(text)->trackId = r.comp()->new_track_id();
    r.L(fx)->trackId = r.comp()->new_track_id();
    r.L(song)->trackId = r.comp()->new_track_id();
    AUREA_CHECK(r.e.edit_clip_time(r.b, 1, 45));    // apara o fim do B em 15
    AUREA_CHECK(r.s(r.c) == 45 && r.s(text) == 50 && r.t(text) == 65 && r.s(fx) == 40 && r.s(song) == 0);
    r.undo();
    AUREA_CHECK(r.s(r.c) == 60 && r.s(text) == 65);
    AUREA_CHECK(r.e.edit_clip_time(r.b, 0, 36));    // come 6 do começo: o conteúdo anda para trás
    AUREA_CHECK(r.s(r.b) == 30 && r.s(fx) == 34 && r.s(text) == 59);
    r.undo();
    AUREA_CHECK(r.e.ripple_delete(&r.a, 1));
    AUREA_CHECK(r.s(r.b) == 0 && r.s(fx) == 10 && r.s(text) == 35 && r.s(song) == 0);
    r.undo();
    AUREA_CHECK(r.e.reorder_clip(r.c, 0));
    AUREA_CHECK(r.s(r.c) == 0 && r.s(r.a) == 30 && r.s(text) == 5 && r.s(fx) == 70);
    r.undo();
    AUREA_CHECK(r.e.stretch_layer_span(r.b, 30, 45));
    AUREA_CHECK(r.s(r.c) == 45 && r.s(fx) == 35 && r.s(text) == 50);
    r.undo();
    r.e.set_cut_follow(false);
    AUREA_CHECK(r.e.ripple_delete(&r.a, 1));
    AUREA_CHECK(r.s(r.b) == 0 && r.s(text) == 65);
    r.e.set_cut_follow(true);
}

AUREA_TEST(CutMode, SplitKeepsTheTrackAndDuplicateSitsRightAfter) {
    CutRig r;
    r.three();
    r.run(CommandType::LayerSplit, r.b, 40);
    AUREA_CHECK_EQ(r.comp()->order().size(), 4u);
    u32 onMain = 0;
    for (u32 i = 0; i < 4; ++i) onMain += r.comp()->layer(r.comp()->order().at(i))->trackId == r.L(r.a)->trackId;
    AUREA_CHECK_EQ(onMain, 4u);
    r.undo();
    const u64 copy = r.e.cut_duplicate(r.a);
    AUREA_CHECK(copy != 0);
    if (!copy) return;
    AUREA_CHECK(r.s(copy) == 30 && r.t(copy) == 60 && r.s(r.b) == 60 && r.s(r.c) == 90);
    AUREA_CHECK(r.L(copy)->magneticTrack && r.L(copy)->name == r.L(r.a)->name);
    r.undo();
    AUREA_CHECK_EQ(r.s(r.b), 30);
    // Fora da trilha principal: na mesma faixa se couber, senão em outra.
    const u64 t1 = r.add(LayerKind::Text, "T", 0, 10), t2 = r.add(LayerKind::Text, "U", 15, 30);
    r.L(t1)->trackId = r.L(t2)->trackId = r.comp()->new_track_id();
    const u64 blocked = r.e.cut_duplicate(t1);
    AUREA_CHECK(blocked && r.s(blocked) == 10 && r.L(blocked)->trackId != r.L(t1)->trackId);
    const u64 free = r.e.cut_duplicate(t2);
    AUREA_CHECK(free && r.s(free) == 30 && r.L(free)->trackId == r.L(t2)->trackId);
}

AUREA_TEST(CutMode, NewLayersShareTheLanesOfTheirFamily) {
    CutRig r;
    r.three();
    const u64 t1 = r.add(LayerKind::Text, "T1", 0, 90), t2 = r.add(LayerKind::Text, "T2", 0, 90), t3 = r.add(LayerKind::Text, "T3", 0, 90);
    AUREA_CHECK(r.e.cut_place(t1, 0, 20, 0, true));
    AUREA_CHECK(r.e.cut_place(t2, 30, 20, 0, true));
    AUREA_CHECK(r.e.cut_place(t3, 10, 20, 0, true));
    AUREA_CHECK_EQ(r.L(t1)->trackId, r.L(t2)->trackId);
    AUREA_CHECK(r.L(t3)->trackId != r.L(t1)->trackId);
    AUREA_CHECK(r.s(t3) == 10 && r.t(t3) == 30);
    // O efeito entra acima da imagem e abaixo do texto; a camada de imagem, abaixo do efeito.
    const u64 fx = r.add(LayerKind::Adjustment, "F", 0, 90);
    AUREA_CHECK(r.e.cut_place(fx, 0, 30, 0, true));
    const u64 over = r.add(LayerKind::Image, "O", 0, 90);
    AUREA_CHECK(r.e.cut_place(over, 0, 30, 0, true));
    AUREA_CHECK(r.z(r.c) < r.z(over) && r.z(over) < r.z(fx) && r.z(fx) < r.z(t1));
    AUREA_CHECK(r.L(fx)->trackId != r.L(over)->trackId && r.L(fx)->trackId != r.L(t1)->trackId);
    // Arrastar para a faixa de outra família não mistura; para uma faixa nova, separa.
    AUREA_CHECK(r.e.cut_place(t3, 60, 0, over, false));
    AUREA_CHECK(r.L(t3)->trackId != r.L(over)->trackId);
    AUREA_CHECK(r.e.cut_place(t3, 60, 0, t1, false));
    AUREA_CHECK_EQ(r.L(t3)->trackId, r.L(t1)->trackId);
    AUREA_CHECK(r.e.cut_place(t3, 60, 0, Engine::kTrackAbove, false));
    AUREA_CHECK(r.L(t3)->trackId != r.L(t1)->trackId);
    AUREA_CHECK(!r.e.cut_place(r.a, 10, 0, 0, false));   // a trilha principal não anda solta
}

AUREA_TEST(CutMode, NewMusicStopsWhereTheMainTrackStops) {
    CutRig r;
    r.three();
    const u64 music = r.add(LayerKind::Audio, "M", 20, 900), voice = r.add(LayerKind::Audio, "V", 80, 140), late = r.add(LayerKind::Audio, "L", 0, 50);
    AUREA_CHECK(r.e.cut_place(music, -1, 0, 0, true));
    AUREA_CHECK(r.s(music) == 20 && r.t(music) == 90);
    AUREA_CHECK(r.e.cut_place(voice, -1, -1, 0, true));      // a narração nunca perde o final
    AUREA_CHECK(r.s(voice) == 80 && r.t(voice) == 140);
    AUREA_CHECK(r.e.cut_place(late, 200, 0, 0, true));       // depois do vídeo não há onde parar
    AUREA_CHECK(r.s(late) == 200 && r.t(late) == 250);
    AUREA_CHECK(r.e.cut_place(music, 20, 300, 0, false));    // esticar depois continua livre
    AUREA_CHECK_EQ(r.t(music), 320);
}

AUREA_TEST(CutMode, ToOverlayAndBackToMain) {
    CutRig r;
    r.three();
    AUREA_CHECK(r.e.cut_to_overlay(r.b, 5));
    AUREA_CHECK(!r.L(r.b)->magneticTrack && r.s(r.b) == 5 && r.t(r.b) == 35 && r.s(r.c) == 30);
    AUREA_CHECK(r.z(r.b) > r.z(r.c));
    AUREA_CHECK(!r.e.cut_to_overlay(r.b, 5));
    AUREA_CHECK(r.e.cut_insert_main(&r.b, 1, 31));
    AUREA_CHECK(r.L(r.b)->magneticTrack && r.s(r.b) == 30 && r.s(r.c) == 60);
    r.undo(); r.undo();
    AUREA_CHECK(r.s(r.b) == 30 && r.s(r.c) == 60 && r.L(r.b)->magneticTrack);
}

AUREA_TEST(CutMode, TransitionFollowsTheSeamAndLeavesWithIt) {
    CutRig r;
    r.three();
    const u32 preset = cut_transition::kFirstPreset;
    AUREA_CHECK(r.e.set_cut_transition(r.b, r.c, preset, 10));
    const u64 owner = r.e.cut_transition_layer(r.c);
    AUREA_CHECK(owner != 0);
    if (!owner) return;
    AUREA_CHECK(r.e.edit_clip_time(r.a, 1, 20));
    AUREA_CHECK_EQ(r.s(r.c), 50);
    AUREA_CHECK_EQ(r.e.cut_transition(r.c), preset);
    AUREA_CHECK(r.s(owner) < 50 && r.t(owner) > 50);
    AUREA_CHECK(r.e.ripple_delete(&r.b, 1));
    AUREA_CHECK_EQ(r.e.cut_transition_layer(r.c), 0u);
    r.undo();
    AUREA_CHECK_EQ(r.e.cut_transition(r.c), preset);
}

AUREA_TEST(CutMode, LockedClipRefusesTheRipple) {
    CutRig r;
    r.three();
    r.L(r.c)->locked = true;
    const u64 n = r.add(LayerKind::Image, "N", 0, 20);
    AUREA_CHECK(!r.e.cut_insert_main(&n, 1, 0));
    AUREA_CHECK(!r.e.cut_to_overlay(r.a, -1));
    AUREA_CHECK_EQ(r.e.cut_duplicate(r.a), 0u);
    AUREA_CHECK(r.s(r.b) == 30 && r.s(r.c) == 60);
}

AUREA_TEST(CutMode, TheBackdropFollowsItsClip) {
    CutRig r;
    r.three();
    AUREA_CHECK_EQ(r.e.cut_backdrop(r.add(LayerKind::Text, "T", 0, 10)), 0u);
    r.L(r.b)->masks.emplace_back();
    const u64 back = r.e.cut_backdrop(r.b);
    AUREA_CHECK(back != 0);
    if (!back) return;
    AUREA_CHECK(r.L(back)->masks.empty() && r.L(r.b)->masks.size() == 1);   // o fundo cobre o quadro inteiro
    AUREA_CHECK(r.s(back) == 30 && r.t(back) == 60 && r.L(back)->muted && !r.L(back)->magneticTrack);
    AUREA_CHECK_EQ(r.z(back), 0);
    // Outro clipe usa a mesma faixa; repetir no mesmo clipe troca o fundo.
    const u64 next = r.e.cut_backdrop(r.c);
    AUREA_CHECK(next && r.L(next)->trackId == r.L(back)->trackId);
    const u32 count = r.comp()->layers().count();
    const u64 again = r.e.cut_backdrop(r.c);
    AUREA_CHECK(again && r.comp()->layers().count() == count);
    // Aparar o fim e empurrar pelo corte anterior levam o fundo junto.
    AUREA_CHECK(r.e.edit_clip_time(r.b, 1, 50));
    AUREA_CHECK(r.t(back) == r.t(r.b) && r.s(back) == r.s(r.b));
    AUREA_CHECK(r.s(again) == r.s(r.c) && r.t(again) == r.t(r.c));
    // Dividido, o fundo continua cobrindo os dois pedaços.
    const i64 end = r.t(back);
    r.run(CommandType::LayerSplit, r.b, r.s(r.b) + 5);
    AUREA_CHECK_EQ(r.t(back), end);
}
