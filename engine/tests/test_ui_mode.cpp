// =============================================================================
//  INTERFACE DO PROJETO (0.2.5): Composição (padrão) e Edição. A escolha fica
//  no projeto; ligar a Edição liga o ímã e escolhe a trilha principal.
// =============================================================================
#include "TestFramework.hpp"
#include "SyntheticVideo.hpp"

#include "aurea/Engine.hpp"
#include "aurea/core/Time.hpp"
#include "aurea/timeline/CutTransition.hpp"

#include <cstdio>
#include <cstdlib>
#include <string>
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
    AUREA_CHECK(!r.e.set_project_ui_mode(3));
    AUREA_CHECK_EQ(r.e.project_ui_mode(), 0u);
    AUREA_CHECK(!r.e.edit_mode());
}

AUREA_TEST(UiMode, StudioKeepsTheFreeLayersAndLeavingEditRestoresTheMagnet) {
    UiRig r;
    const u64 video = r.add(LayerKind::Video, "V", 12, 60);
    AUREA_CHECK(r.e.set_project_ui_mode(2));
    AUREA_CHECK_EQ(r.e.project_ui_mode(), 2u);
    AUREA_CHECK(!r.e.edit_mode());
    AUREA_CHECK(!r.L(video)->magneticTrack);
    AUREA_CHECK_EQ(r.L(video)->start.value, 12);
    AUREA_CHECK(r.e.set_project_ui_mode(1));
    AUREA_CHECK(r.e.edit_mode());
    AUREA_CHECK(r.e.set_project_ui_mode(2));
    AUREA_CHECK_EQ(r.e.project_ui_mode(), 2u);
    AUREA_CHECK(!r.e.edit_mode());
    AUREA_CHECK(!r.L(video)->magneticTrack);
    const std::string path = temp_path("aurea_ui_studio.aurea");
    AUREA_CHECK(r.e.save_project(path.c_str()).ok());
    UiRig other;
    AUREA_CHECK(other.e.load_project(path.c_str()).ok());
    AUREA_CHECK_EQ(other.e.project_ui_mode(), 2u);
    std::remove(path.c_str());
}

AUREA_TEST(UiMode, EditTurnsTheMagnetOnAndAdoptsTheDeepestMediaLine) {
    UiRig r;
    const u64 video = r.add(LayerKind::Video, "V", 0, 60);
    const u64 text = r.add(LayerKind::Text, "T", 0, 30);
    AUREA_CHECK(!r.L(video)->magneticTrack);
    AUREA_CHECK_EQ(r.e.main_track_anchor(), video);
    AUREA_CHECK(r.e.set_project_ui_mode(1));
    AUREA_CHECK_EQ(r.e.project_ui_mode(), 1u);
    AUREA_CHECK(r.e.edit_mode());
    AUREA_CHECK(r.L(video)->magneticTrack);
    AUREA_CHECK(!r.L(text)->magneticTrack);   // texto em outra linha não vira trilha principal
    // Um passo de desfazer devolve o ímã e a linha soltos; a interface fica.
    r.undo();
    AUREA_CHECK(!r.e.edit_mode());
    AUREA_CHECK(!r.L(video)->magneticTrack);
    AUREA_CHECK_EQ(r.e.project_ui_mode(), 1u);
    // 0.3.6: voltar à Composição devolve o ímã como estava antes da Edição (o
    // projeto veio da Composição sem ímã): a Composição não herda o limite da
    // trilha principal. Um passo de desfazer traz o ímã da Edição de volta.
    AUREA_CHECK(r.e.set_project_ui_mode(1));
    AUREA_CHECK(r.e.edit_mode());
    AUREA_CHECK(r.e.set_project_ui_mode(0));
    AUREA_CHECK(!r.e.edit_mode());
    AUREA_CHECK(!r.L(video)->magneticTrack);
    r.undo();
    AUREA_CHECK(r.e.edit_mode());
    AUREA_CHECK(r.L(video)->magneticTrack);
}

// 0.3.6: Composição → Edição → Composição. O vídeo da trilha principal volta a
// andar livre no tempo na Composição (antes ficava magnético e preso no zero),
// e entrar de novo na Edição refaz a trilha principal.
AUREA_TEST(UiMode, CompositionRoundTripFreesTheMainTrack) {
    UiRig r;
    const u64 video = r.add(LayerKind::Video, "V", 0, 60);
    const u64 text = r.add(LayerKind::Text, "T", 0, 30);
    AUREA_CHECK(r.e.set_project_ui_mode(1));
    AUREA_CHECK(r.L(video)->magneticTrack);
    AUREA_CHECK(r.e.set_project_ui_mode(0));
    AUREA_CHECK(!r.e.edit_mode());
    AUREA_CHECK(!r.L(video)->magneticTrack);
    AUREA_CHECK(!r.L(text)->magneticTrack);
    // Na Composição o vídeo se move no tempo sem a regra da trilha (ripple/encosto).
    Command move;
    move.type = CommandType::LayerSetTimeRange;
    move.layer_ref.layer = LayerId::unpack(video);
    move.layer_range.start = FrameIndex{40};
    move.layer_range.end = FrameIndex{100};
    AUREA_CHECK(r.e.apply_command(move).ok());
    AUREA_CHECK_EQ(r.L(video)->start.value, 40);
    AUREA_CHECK_EQ(r.L(video)->end.value, 100);
    // De volta à Edição: o ímã e a trilha principal voltam.
    AUREA_CHECK(r.e.set_project_ui_mode(1));
    AUREA_CHECK(r.e.edit_mode());
    AUREA_CHECK(r.L(video)->magneticTrack);
    // Pedir a mesma interface de novo não regrava o "antes".
    AUREA_CHECK(r.e.set_project_ui_mode(1));
    AUREA_CHECK(r.e.set_project_ui_mode(0));
    AUREA_CHECK(!r.e.edit_mode());
    AUREA_CHECK(!r.L(video)->magneticTrack);
}

// 0.3.6: o ímã que a pessoa já tinha na Composição continua depois da volta.
AUREA_TEST(UiMode, OwnMagnetSurvivesTheRoundTrip) {
    UiRig r;
    const u64 low = r.add(LayerKind::Video, "Baixo", 0, 30);
    const u64 high = r.add(LayerKind::Video, "Alto", 0, 30);
    r.L(high)->magneticTrack = true;
    r.e.set_edit_mode(true);
    AUREA_CHECK(r.e.set_project_ui_mode(1));
    AUREA_CHECK(r.e.set_project_ui_mode(0));
    AUREA_CHECK(r.e.edit_mode());
    AUREA_CHECK(r.L(high)->magneticTrack);
    AUREA_CHECK(!r.L(low)->magneticTrack);
}

// 0.3.6: o "antes" vai no arquivo — salvo na Edição e reaberto, a volta ainda solta o ímã.
AUREA_TEST(UiMode, MagnetBeforeEditSurvivesSaveAndLoad) {
    UiRig r;
    (void)r.add(LayerKind::Video, "V", 0, 60);
    AUREA_CHECK(r.e.set_project_ui_mode(1));
    const std::string path = temp_path("aurea_test_ui_mode_magnet.aurea");
    AUREA_CHECK(r.e.save_project(path.c_str()).ok());
    AUREA_CHECK(r.e.load_project(path.c_str()).ok());
    AUREA_CHECK_EQ(r.e.project_ui_mode(), 1u);
    AUREA_CHECK(r.e.edit_mode());
    u32 magnetic = 0;
    r.comp()->layers().for_each([&](LayerId, const Layer& l) { if (l.magneticTrack) ++magnetic; });
    AUREA_CHECK_EQ(magnetic, 1u);
    AUREA_CHECK(r.e.set_project_ui_mode(0));
    AUREA_CHECK(!r.e.edit_mode());
    magnetic = 0;
    r.comp()->layers().for_each([&](LayerId, const Layer& l) { if (l.magneticTrack) ++magnetic; });
    AUREA_CHECK_EQ(magnetic, 0u);
    std::remove(path.c_str());
}

AUREA_TEST(UiMode, ExistingMagneticChoiceIsKept) {
    UiRig r;
    const u64 low = r.add(LayerKind::Video, "Baixo", 0, 30);
    const u64 high = r.add(LayerKind::Video, "Alto", 0, 30);
    r.L(high)->magneticTrack = true;
    AUREA_CHECK(r.e.set_project_ui_mode(1));
    AUREA_CHECK(!r.L(low)->magneticTrack);
    AUREA_CHECK(r.L(high)->magneticTrack);
}

AUREA_TEST(UiMode, ModeSurvivesSaveAndLoad) {
    UiRig r;
    (void)r.add(LayerKind::Image, "I", 0, 30);
    AUREA_CHECK(r.e.set_project_ui_mode(1));
    const std::string path = temp_path("aurea_test_ui_mode.aurea");
    AUREA_CHECK(r.e.save_project(path.c_str()).ok());
    AUREA_CHECK(r.e.new_project(320, 180, 30.0, nullptr).ok());
    AUREA_CHECK_EQ(r.e.project_ui_mode(), 0u);
    AUREA_CHECK(r.e.load_project(path.c_str()).ok());
    AUREA_CHECK_EQ(r.e.project_ui_mode(), 1u);
    AUREA_CHECK(r.e.edit_mode());
    AUREA_CHECK(r.e.set_project_ui_mode(0));
    AUREA_CHECK(r.e.save_project(path.c_str()).ok());
    AUREA_CHECK(r.e.load_project(path.c_str()).ok());
    AUREA_CHECK_EQ(r.e.project_ui_mode(), 0u);
    std::remove(path.c_str());
}

AUREA_TEST(UiMode, ToOverlayLeavesTheMainTrackPackedAndUndoesOnce) {
    UiRig r;
    AUREA_CHECK(r.e.set_project_ui_mode(1));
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
    AUREA_CHECK_EQ(r.e.main_track_anchor(), a);
    r.undo();
    AUREA_CHECK_EQ(r.L(b)->trackId, main);
    AUREA_CHECK_EQ(r.L(b)->start.value, 30);
    AUREA_CHECK_EQ(r.L(c)->start.value, 60);
}

AUREA_TEST(UiMode, ToMainTrackAppendsAtTheEndMagnetic) {
    UiRig r;
    const u64 a = r.add(LayerKind::Video, "A", 0, 30);
    const u64 o = r.add(LayerKind::Image, "O", 5, 20);
    AUREA_CHECK(r.e.set_project_ui_mode(1));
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
    AUREA_CHECK(r.e.set_project_ui_mode(1));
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
    AUREA_CHECK(r.e.set_project_ui_mode(1));
    std::vector<u8> px(16 * 9 * 4, 120);
    const auto a = r.e.import_image(px.data(), 16, 9, "A", "test://a");
    const auto b = r.e.import_image(px.data(), 16, 9, "B", "test://b");
    AUREA_CHECK(a.ok() && b.ok());
    if (!a.ok() || !b.ok()) return;
    AUREA_CHECK_EQ(r.e.main_track_anchor(), *a);
    AUREA_CHECK(r.e.move_clip_to_overlay(*a));
    // O primeiro corte sobe para uma linha acima; o B vira a trilha principal e encosta no zero.
    AUREA_CHECK_EQ(r.e.main_track_anchor(), *b);
    AUREA_CHECK(r.L(*a)->trackId != r.L(*b)->trackId);
    AUREA_CHECK(r.comp()->z_index_of(LayerId::unpack(*a)) > r.comp()->z_index_of(LayerId::unpack(*b)));
    AUREA_CHECK_EQ(r.L(*b)->start.value, 0);
}

AUREA_TEST(UiMode, SplitKeepsBothPiecesOnTheMainTrackOnlyInEditing) {
    UiRig r;
    AUREA_CHECK(r.e.set_project_ui_mode(1));
    std::vector<u8> px(16 * 9 * 4, 90);
    const auto a = r.e.import_image(px.data(), 16, 9, "A", "test://a");
    AUREA_CHECK(a.ok());
    if (!a.ok()) return;
    Command split;
    split.type = CommandType::LayerSplit;
    split.layer_ref.layer = LayerId::unpack(*a);
    split.layer_split.at = FrameIndex{45};
    AUREA_CHECK(r.e.apply_command(split).ok());
    u32 onMain = 0;
    r.comp()->layers().for_each([&](LayerId, const Layer& l) { if (l.trackId == r.L(*a)->trackId) ++onMain; });
    AUREA_CHECK_EQ(onMain, 2u);
    // Na Composição o pedaço novo continua ganhando a linha dele.
    AUREA_CHECK(r.e.set_project_ui_mode(0));
    split.layer_split.at = FrameIndex{20};
    AUREA_CHECK(r.e.apply_command(split).ok());
    u32 after = 0;
    r.comp()->layers().for_each([&](LayerId, const Layer& l) { if (l.trackId == r.L(*a)->trackId) ++after; });
    AUREA_CHECK_EQ(after, 2u);
}

// Estúdio: uma faixa guarda várias camadas, então os pedaços ficam na mesma
// (inclusive a camada de linha 0, de projeto antigo).
AUREA_TEST(UiMode, StudioSplitKeepsBothPiecesOnTheSameRow) {
    UiRig r;
    const u64 layer = r.add(LayerKind::Text, "T", 0, 60);
    r.L(layer)->trackId = 0;
    AUREA_CHECK(r.e.set_project_ui_mode(2));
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

// Interface de Edição: áudio importado vai para uma LINHA DE ÁUDIO no cabeçote,
// embaixo da trilha principal — nunca para a sequência dos vídeos (no 0.2.5 ele
// entrava encostado no fim da trilha principal). Um segundo áudio no mesmo
// trecho abre outra linha; um que não se sobrepõe reaproveita a primeira.
// Na Composição, nada muda.
AUREA_TEST(UiMode, AudioGoesToAnAudioLineAtThePlayheadOnlyInEditing) {
    SyntheticConfig cfg;
    cfg.width = 64; cfg.height = 36; cfg.frameCount = 60;
    cfg.audioRate = 48000; cfg.audioChannels = 2; cfg.audioFreq = 440.0; cfg.audioSeconds = 2.0;
    SyntheticFactory f(cfg);
    EngineConfig ec;
    ec.workerCount = 1;
    ec.disableAutosave = true;
    ec.mediaFactory = &f;
    Engine e;
    AUREA_CHECK(e.initialize(ec).ok());
    AUREA_CHECK(e.new_project(320, 180, 30.0, nullptr).ok());
    AUREA_CHECK(e.set_project_ui_mode(1));
    auto comp = [&] { return e.project()->timeline().composition(e.project()->timeline().current()); };
    auto seek = [&](i64 frame) {
        Command c;
        c.type = CommandType::PlaybackSeek;
        c.seek.time = tick_at(FrameIndex{frame}, 30.0);
        AUREA_CHECK(e.apply_command(c).ok());
    };
    VideoImport vi;
    vi.sourcePath = "video.mp4"; vi.displayName = "video";
    const auto v1 = e.import_video(vi);
    const auto v2 = e.import_video(vi);
    AUREA_CHECK(v1.ok() && v2.ok());
    if (!v1.ok() || !v2.ok()) { e.shutdown(); return; }
    const Layer* a = comp()->layer(LayerId::unpack(*v1));
    const Layer* b = comp()->layer(LayerId::unpack(*v2));
    AUREA_CHECK(a && b && a->trackId == b->trackId && a->end == b->start);
    const u32 mainTrack = a ? a->trackId : 0;
    const i64 videoEnd = b ? b->end.value : 0;

    seek(20);
    VideoImport ai;
    ai.sourcePath = "musica.m4a"; ai.displayName = "musica";
    const auto s1 = e.import_audio(ai);
    AUREA_CHECK(s1.ok());
    const Layer* m1 = s1.ok() ? comp()->layer(LayerId::unpack(*s1)) : nullptr;
    AUREA_CHECK(m1 != nullptr);
    if (!m1) { e.shutdown(); return; }
    AUREA_CHECK(m1->trackId != mainTrack);
    AUREA_CHECK(!m1->magneticTrack);
    AUREA_CHECK_EQ(m1->start.value, 20);
    const u32 importedTrack = m1->trackId;
    const EditTrack* audioTrack = comp()->edit_track(importedTrack);
    AUREA_CHECK(audioTrack && audioTrack->audio);
    (void)e.query_edit_timeline();
    AUREA_CHECK_EQ(comp()->layer(LayerId::unpack(*s1))->trackId, importedTrack);
    // A trilha principal não andou: o áudio não entrou na sequência.
    AUREA_CHECK_EQ(comp()->layer(LayerId::unpack(*v2))->end.value, videoEnd);
    std::printf("    musica na linha %u (principal %u), %lld..%lld\n", m1->trackId, mainTrack,
                static_cast<long long>(m1->start.value), static_cast<long long>(m1->end.value));

    // Outro áudio no mesmo trecho: outra linha de áudio.
    const auto s2 = e.import_audio(ai);
    const Layer* m2 = s2.ok() ? comp()->layer(LayerId::unpack(*s2)) : nullptr;
    AUREA_CHECK(m2 && m2->trackId != mainTrack && m2->trackId != comp()->layer(LayerId::unpack(*s1))->trackId);
    // Depois do fim do primeiro: volta para a primeira linha de áudio.
    seek(comp()->layer(LayerId::unpack(*s1))->end.value + 5);
    const auto s3 = e.import_audio(ai);
    const Layer* m3 = s3.ok() ? comp()->layer(LayerId::unpack(*s3)) : nullptr;
    AUREA_CHECK(m3 && m3->trackId == comp()->layer(LayerId::unpack(*s1))->trackId);

    // "Extrair áudio" de um corte da trilha principal: linha de áudio, mesmo trecho.
    const auto x = e.extract_audio(*v1);
    AUREA_CHECK(x.ok());
    const Layer* xa = x.ok() ? comp()->layer(LayerId::unpack(*x)) : nullptr;
    AUREA_CHECK(xa && xa->trackId != mainTrack && xa->start == comp()->layer(LayerId::unpack(*v1))->start);

    // Composição: o áudio continua como sempre (no cabeçote, linha dele).
    AUREA_CHECK(e.set_project_ui_mode(0));
    e.shutdown();
}
