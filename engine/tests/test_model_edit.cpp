// =============================================================================
//  "Model Edit by Aurea" / AureaEdita (20/12/2026): regras puras do estilo
//  medido (autoedit/ModelEdit.hpp) e o estilo montado pelo motor nos dois
//  modos (Modelos = voltas em ciclo; AureaEdita = clipes como estão).
// =============================================================================
#include "TestFramework.hpp"
#include "SyntheticVideo.hpp"

#include "aurea/Engine.hpp"
#include "aurea/autoedit/ModelEdit.hpp"
#include "aurea/command/Command.hpp"
#include "aurea/effects/EffectRegistry.hpp"
#include "aurea/project/Project.hpp"
#include "aurea/timeline/Composition.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

using namespace aurea;
namespace mdl = aurea::autoedit::model;
using aurea::test::SyntheticConfig;
using aurea::test::SyntheticFactory;

namespace {

EngineConfig model_headless() {
    EngineConfig cfg;
    cfg.workerCount = 2;
    cfg.memoryBudgetBytes = 64ull * 1024 * 1024;
    cfg.disableAutosave = true;
    return cfg;
}

Composition* model_comp(Engine& e) { return e.project()->timeline().composition(e.project()->timeline().current()); }

std::vector<const Layer*> video_layers(Composition* c) {
    std::vector<const Layer*> out;
    c->layers().for_each([&](LayerId, const Layer& l) { if (l.kind == LayerKind::Video) out.push_back(&l); });
    std::sort(out.begin(), out.end(), [](const Layer* a, const Layer* b) { return a->start.value < b->start.value; });
    return out;
}

u32 count_type(const Layer& l, Engine& e, const char* key) {
    const EffectTypeId t = e.effects().find_key(key);
    return static_cast<u32>(std::count_if(l.effects.begin(), l.effects.end(), [&](const EffectInstance& x) { return x.type == t; }));
}

} // namespace

AUREA_TEST(ModelEdit, BeatGridFillsAroundTheMarks) {
    // Marcas a cada 16 quadros entre 40 e 104: a grade sai para trás até 0 e para a frente até 200.
    const std::vector<f64> g = mdl::beat_grid({40, 56, 72, 88, 104}, 0, 200, 30);
    AUREA_CHECK(!g.empty());
    AUREA_CHECK(g.front() <= 8.0 + 1e-9 && g.front() >= 0.0);
    AUREA_CHECK(g.back() >= 200.0);
    for (usize i = 1; i < g.size(); ++i) AUREA_CHECK_NEAR(g[i] - g[i - 1], 16.0, 1e-9);
    // Sem marcas: 108 BPM a partir do início.
    const std::vector<f64> d = mdl::beat_grid({}, 10, 100, 30);
    AUREA_CHECK_NEAR(d.front(), 10.0, 1e-9);
    AUREA_CHECK_NEAR(d[1] - d[0], 30.0 * 60.0 / 108.0, 1e-9);
}

AUREA_TEST(ModelEdit, ArrangeLoopsTheClipsLikeTheOriginal) {
    const std::vector<f64> g = mdl::beat_grid({}, 0, 400, 30);
    const auto one = mdl::arrange_blocks(1, g, 4);
    AUREA_CHECK_EQ(one.size(), static_cast<usize>(4));
    for (const auto& b : one) {
        AUREA_CHECK_EQ(b.clip, 0u);
        AUREA_CHECK(b.loopSource && b.whipIn && b.whipOut);
        AUREA_CHECK_EQ(b.beats.size(), static_cast<usize>(4));
    }
    AUREA_CHECK_NEAR(one[1].start, one[0].end, 1e-9);
    const auto two = mdl::arrange_blocks(2, g, 4);
    AUREA_CHECK_EQ(two[0].clip, 0u);
    AUREA_CHECK_EQ(two[1].clip, 1u);
    AUREA_CHECK_EQ(two[2].clip, 0u);
    AUREA_CHECK(mdl::vivid_look(two[0].index) && !mdl::vivid_look(two[1].index));
}

AUREA_TEST(ModelEdit, PlacedClipsSnapCutsToTheBeat) {
    const std::vector<f64> beats{0, 16, 32, 48, 64, 80, 96, 112, 128, 144};
    // O corte em 69 vai para a batida 64; o clipe longo (64..144) vira duas voltas.
    const auto b = mdl::placed_blocks({{0, 69}, {69, 144}}, beats);
    AUREA_CHECK_EQ(b.size(), static_cast<usize>(3));
    AUREA_CHECK_NEAR(b[0].end, 64.0, 1e-9);
    AUREA_CHECK_NEAR(b[1].start, 64.0, 1e-9);
    AUREA_CHECK(b[1].whipIn && !b[1].whipOut && b[1].loopSource);
    AUREA_CHECK(!b[2].whipIn && b[2].whipOut && !b[2].loopSource);
    AUREA_CHECK_EQ(b[2].clip, 1u);
}

AUREA_TEST(ModelEdit, WhipOnlyAtCuts) {
    mdl::Block cut;
    cut.start = 0; cut.end = 64; cut.beats = {0, 14, 31, 47};
    mdl::Block inner = cut;
    inner.whipIn = inner.whipOut = false;
    // No corte: borrão forte e exposição baixa; no meio de um clipe, nada disso.
    const mdl::Sample a = mdl::sample(cut, 0.0), b = mdl::sample(inner, 0.0);
    AUREA_CHECK(a.blurH > 0.02f);
    AUREA_CHECK(a.exposure < -0.5f);
    AUREA_CHECK(b.blurH < a.blurH * 0.25f);
    AUREA_CHECK(b.exposure > a.exposure + 0.4f);
    // A batida da 2ª volta (14 no molde) é rápida; o meio da batida, lento.
    AUREA_CHECK(mdl::sample(cut, 16.0).speed > 1.0f);
    AUREA_CHECK(mdl::sample(cut, 24.0).speed < 0.5f);
    // Zoom alterna: dentro na 1ª batida, fora na 2ª.
    AUREA_CHECK(mdl::sample(cut, 12.0).zoom > mdl::sample(cut, 28.0).zoom + 0.15f);
    // RGB no tempo só na entrada da 3ª volta em diante.
    mdl::Block third = cut;
    third.index = 2;
    f32 peak = 0;
    for (f64 f = 0; f < 8; f += 1) peak = std::max(peak, mdl::sample(third, f).rgb);
    AUREA_CHECK(peak > 50.0f);
    AUREA_CHECK_NEAR(mdl::sample(cut, 3.0).rgb, 0.0f, 1e-6f);
}

AUREA_TEST(ModelEdit, SourceCurveFollowsTheRampAndFitsTheClip) {
    mdl::Block b;
    b.start = 0; b.end = 64; b.beats = {0, 14, 31, 47};
    const auto c = mdl::source_curve(b, 100, 1e9);
    AUREA_CHECK_EQ(c.size(), static_cast<usize>(64));
    AUREA_CHECK_NEAR(c.front(), 100.0, 1e-9);
    // A volta medida usa ~45 quadros da fonte em 64 (câmera lenta média ~0,7×).
    AUREA_CHECK(c.back() - c.front() > 38.0 && c.back() - c.front() < 50.0);
    AUREA_CHECK(std::is_sorted(c.begin(), c.end()));
    // Clipe curto: a curva encolhe e não passa do fim.
    const auto s = mdl::source_curve(b, 0, 20);
    AUREA_CHECK(s.back() <= 20.0 + 1e-9);
    AUREA_CHECK(s.back() > 15.0);
}

AUREA_TEST(ModelEdit, LooksAndSimplify) {
    const std::string v = mdl::look_cube(true), m = mdl::look_cube(false);
    AUREA_CHECK(v.find("LUT_3D_SIZE 17") != std::string::npos);
    AUREA_CHECK_EQ(static_cast<usize>(std::count(v.begin(), v.end(), '\n')), static_cast<usize>(4 + 17 * 17 * 17));
    AUREA_CHECK(v != m);
    std::vector<mdl::Key> line;
    for (i64 f = 0; f <= 10; ++f) line.push_back({f, 2.0 * f});
    AUREA_CHECK_EQ(mdl::simplify(line, 0.01).size(), static_cast<usize>(2));
    line[5].value += 1;
    AUREA_CHECK(mdl::simplify(line, 0.01).size() >= 3);
}

AUREA_TEST(ModelEdit, ModelsTabLoopsOneClipIntoFourTurns) {
    SyntheticConfig cfg;
    cfg.width = 576; cfg.height = 1024; cfg.frameCount = 450;
    SyntheticFactory factory(cfg);
    EngineConfig config = model_headless();
    config.mediaFactory = &factory;
    Engine e;
    AUREA_CHECK(e.initialize(config).ok());
    AUREA_CHECK(e.new_project(1080, 1440, 30, "Model").ok());
    VideoImport vi;
    vi.sourcePath = "paqueta.mp4";
    vi.displayName = "paqueta.mp4";
    AUREA_CHECK(e.import_video(vi).ok());
    const std::string out = e.model_edit(R"({"arrange":true,"blocks":4})");
    AUREA_CHECK(out.find("\"ok\":true") != std::string::npos);
    Composition* c = model_comp(e);
    const auto vids = video_layers(c);
    AUREA_CHECK_EQ(vids.size(), static_cast<usize>(4));
    for (const Layer* l : vids) {
        AUREA_CHECK(l->timeRemapEnabled);
        AUREA_CHECK_EQ(l->frameBlend, static_cast<u8>(2));
        AUREA_CHECK_EQ(count_type(*l, e, effect_keys::kMotionTile), 1u);
        AUREA_CHECK_EQ(count_type(*l, e, effect_keys::kCubeLut), 1u);
        AUREA_CHECK_EQ(count_type(*l, e, effect_keys::kGaussianBlur), 2u);
        // Cada volta volta ao começo do clipe (o loop da edit original).
        AUREA_CHECK_NEAR(l->source_frame_f(static_cast<f64>(l->start.value)), 0.0, 1.0);
    }
    // As voltas emendam, ~4×4 batidas de 108 BPM.
    for (usize i = 1; i < vids.size(); ++i) AUREA_CHECK_EQ(vids[i]->start.value, vids[i - 1]->end.value);
    AUREA_CHECK_NEAR(static_cast<f64>(c->duration().value), 16 * 30.0 * 60.0 / 108.0, 2.0);
    // RGB no tempo numa camada de ajuste (3ª e 4ª voltas).
    u32 adjust = 0;
    c->layers().for_each([&](LayerId, const Layer& l) {
        if (l.adjustment && count_type(l, e, effect_keys::kTimeWarpRgb)) ++adjust;
    });
    AUREA_CHECK_EQ(adjust, 1u);
    // Um passo de desfazer volta ao clipe sozinho.
    Command undo;
    undo.type = CommandType::Undo;
    AUREA_CHECK(e.apply_command(undo).ok());
    AUREA_CHECK_EQ(video_layers(model_comp(e)).size(), static_cast<usize>(1));
    AUREA_CHECK(!video_layers(model_comp(e)).front()->timeRemapEnabled);
    e.shutdown();
}

AUREA_TEST(ModelEdit, AureaEditaKeepsThePlacementAndDoesNotStack) {
    SyntheticConfig cfg;
    cfg.width = 1920; cfg.height = 1080; cfg.frameCount = 600;
    SyntheticFactory factory(cfg);
    EngineConfig config = model_headless();
    config.mediaFactory = &factory;
    Engine e;
    AUREA_CHECK(e.initialize(config).ok());
    AUREA_CHECK(e.new_project(1080, 1920, 30, "AureaEdita").ok());
    VideoImport vi;
    vi.sourcePath = "a.mp4"; vi.displayName = "a.mp4";
    const auto a = e.import_video(vi);
    vi.sourcePath = "b.mp4"; vi.displayName = "b.mp4";
    const auto b = e.import_video(vi);
    AUREA_CHECK(a.ok() && b.ok());
    auto range = [&](u64 id, i64 s, i64 z) {
        Command r;
        r.type = CommandType::LayerSetTimeRange;
        r.layer_range.layer = LayerId::unpack(id);
        r.layer_range.start = FrameIndex{s};
        r.layer_range.end = FrameIndex{z};
        r.layer_range.offset = FrameIndex{s};
        r.layer_range.setOffset = 1;
        AUREA_CHECK(e.apply_command(r).ok());
    };
    range(*a, 0, 69);
    range(*b, 69, 200);
    // Quem edita marca as batidas (a cada 16 quadros).
    for (i64 f = 0; f <= 192; f += 16) AUREA_CHECK(e.toggle_marker(f));
    const std::string out = e.model_edit("{}");
    AUREA_CHECK(out.find("\"ok\":true") != std::string::npos);
    auto vids = video_layers(model_comp(e));
    AUREA_CHECK_EQ(vids.size(), static_cast<usize>(2));
    AUREA_CHECK_EQ(vids[0]->end.value, 64);   // corte puxado para a batida
    AUREA_CHECK_EQ(vids[1]->start.value, 64);
    AUREA_CHECK(vids[1]->timeRemapEnabled);
    // De novo: a cadeia do estilo é trocada, não empilhada.
    AUREA_CHECK(e.model_edit("{}").find("\"ok\":true") != std::string::npos);
    vids = video_layers(model_comp(e));
    for (const Layer* l : vids) {
        AUREA_CHECK_EQ(count_type(*l, e, effect_keys::kMotionTile), 1u);
        AUREA_CHECK_EQ(count_type(*l, e, effect_keys::kGaussianBlur), 2u);
    }
    e.shutdown();
}
