// =============================================================================
//  Aurea / tests / test_deformers.cpp
//
//  1.2.0 (F9) — Deformadores estilo Live2D (aurea.rig.deformers):
//   (a) o warp deforma o conteúdo e o filho segue o pai;
//   (b) keyforms interpolam e um parâmetro move duas grades (e a grade 2D);
//   (c) pêndulo determinístico (scrub fora de ordem = sequência), a saída
//       atrasa e assenta;
//   (d) o aceite: cabeça (warp + keyforms por Angle X) e cabelo pela física,
//       só o parâmetro com keyframe, palco == render;
//   (e) gravar/abrir e projeto antigo sem a seção nova.
//  O desenho na GPU (o conteúdo da camada se move) fica em DeformersGpu.inl.
// =============================================================================
#include "TestFramework.hpp"
#include "aurea/Engine.hpp"
#include "aurea/effects/Deformers.hpp"
#include "aurea/project/Project.hpp"
#include "aurea/project/Serialization.hpp"
#include "aurea/timeline/Layer.hpp"

#include <algorithm>
#include <cstdio>
#include <cmath>
#include <string>
#include <vector>

using namespace aurea;

namespace {

f32 dist(Vec2 a, Vec2 b) { return (a - b).length(); }

DeformerNode grid_node(f32 x0, f32 y0, f32 x1, f32 y1, u32 div = 4, i32 parent = -1) {
    DeformerNode d;
    d.name = "W";
    d.cols = d.rows = div;
    d.x0 = x0; d.y0 = y0; d.x1 = x1; d.y1 = y1;
    d.parent = parent;
    return d;
}

struct DeformerFixture {
    Engine engine;
    u64 layer = 0;
    u32 effect = 0;
    Composition* comp = nullptr;
    bool ok = false;

    DeformerFixture() {
        EngineConfig config;
        config.workerCount = 1;
        config.disableAutosave = true;
        if (!engine.initialize(config).ok() || !engine.new_project(200, 200, 30, "Deform").ok()) return;
        const std::vector<u8> image(100 * 100 * 4, 255);
        const auto imported = engine.import_image(image.data(), 100, 100, "Deform");
        if (!imported.ok()) return;
        layer = *imported;
        comp = engine.project()->timeline().composition(engine.project()->timeline().current());
        Layer* l = comp->layer(LayerId::unpack(layer));
        l->end = FrameIndex{l->start.value + 120};
        Command add;
        add.type = CommandType::EffectAdd;
        add.effect_add.layer = LayerId::unpack(layer);
        add.effect_add.effectType = effect_type_id(deformer::kDeformersKey);
        add.effect_add.index = kInvalidIndex;
        if (!engine.apply_command(add).ok()) return;
        l = comp->layer(LayerId::unpack(layer));
        if (l->effects.empty()) return;
        effect = l->effects.front().id;
        ok = l->effects.front().params.size() == deformer::kParamCount && l->effects.front().deformerRig.empty();
    }
    void seek(i64 frame) {
        Command s;
        s.type = CommandType::PlaybackSeek;
        s.seek.time = tick_at(FrameIndex{frame}, 30.0);
        (void)engine.apply_command(s);
    }
    i32 edit(u32 op, i32 a, i32 b, std::initializer_list<f32> values, bool autoKey = false, bool continuing = false) {
        std::vector<f32> v(values);
        return engine.deformer_edit(layer, effect, op, a, b, v.data(), static_cast<u32>(v.size()), autoKey, continuing);
    }
    Layer& lay() {
        comp = engine.project()->timeline().composition(engine.project()->timeline().current());
        return *comp->layer(LayerId::unpack(layer));
    }
    EffectInstance& fx() { return lay().effects.front(); }
    std::vector<f32> query() {
        std::vector<f32> out(engine.query_deformers(layer, effect, nullptr, 0));
        (void)engine.query_deformers(layer, effect, out.data(), static_cast<u32>(out.size()));
        return out;
    }
    /// Pontos (u, v) do deformador `d` como o palco mostra agora.
    std::vector<Vec2> points(u32 d) {
        const std::vector<f32> q = query();
        std::vector<Vec2> pts;
        if (q.size() < Engine::kDeformerHeader) return pts;
        const u32 nd = static_cast<u32>(q[1]), np = static_cast<u32>(q[2]), nq = static_cast<u32>(q[3]);
        usize o = Engine::kDeformerHeader + np * Engine::kDeformerParamFloats + nq * Engine::kDeformerPendulumFloats;
        for (u32 i = 0; i < nd && o + Engine::kDeformerNodeFloats <= q.size(); ++i) {
            const u32 cols = static_cast<u32>(q[o + 1]), rows = static_cast<u32>(q[o + 2]), keys = static_cast<u32>(q[o + 9]);
            const u32 n = (cols + 1) * (rows + 1);
            o += Engine::kDeformerNodeFloats;
            if (i == d) {
                for (u32 k = 0; k < n; ++k) pts.push_back(Vec2{q[o + k * 2], q[o + k * 2 + 1]});
                return pts;
            }
            o += n * 2 + keys * 2;
        }
        return pts;
    }
    /// Valor efetivo (com o pêndulo) do parâmetro `p` no palco agora.
    f32 effective(u32 p) {
        const std::vector<f32> q = query();
        return q[Engine::kDeformerHeader + p * Engine::kDeformerParamFloats + 5];
    }
};

/// Entrada de teste do pêndulo: degrau suave de −1 a 1 entre os quadros 10 e 16.
void step_input(void*, f64 local, f32 values[deformer::kMaxParams]) {
    for (u32 p = 0; p < deformer::kMaxParams; ++p) values[p] = 0.0f;
    const f64 k = std::clamp((local - 10.0) / 6.0, 0.0, 1.0);
    values[0] = static_cast<f32>(-1.0 + 2.0 * (k * k * (3.0 - 2.0 * k)));
}

DeformerRig pendulum_rig() {
    DeformerRig rig;
    rig.params.push_back(DeformerParam{"Head", -1.0f, 1.0f, 0.0f});
    rig.params.push_back(DeformerParam{"Sway", -1.0f, 1.0f, 0.0f});
    rig.pendulums.push_back(DeformerPendulum{0, 1, 0.5f, 0.5f, 0.3f, true});
    return rig;
}

f32 sway_at(const DeformerRig& rig, f64 t) {
    f32 v[deformer::kMaxParams];
    step_input(nullptr, t, v);
    deformer::simulate(rig, &step_input, nullptr, 0, t, 30.0, 0xF9ull, v);
    return v[1];
}

} // namespace

// --- (a) warp e hierarquia --------------------------------------------------------

AUREA_TEST(Deformers, RestGridIsExactIdentityAndPointBendsInside) {
    DeformerRig rig;
    rig.deformers.push_back(grid_node(0.0f, 0.0f, 1.0f, 1.0f, 4));
    deformer::Solved s;
    deformer::solve(rig, nullptr, s);
    AUREA_CHECK(s.identity);
    for (f32 y : {0.0f, 0.37f, 1.0f})
        for (f32 x : {0.0f, 0.5f, 0.91f}) AUREA_CHECK(dist(deformer::map_point(rig, s, Vec2{x, y}), Vec2{x, y}) < 1e-6f);
    // Mesmo com a forma "movida" de zero (sai pelo patch): a grade regular é a identidade.
    rig.deformers[0].base.assign(deformer::point_count(rig.deformers[0]), Vec2{1e-6f, 0.0f});
    deformer::solve(rig, nullptr, s);
    AUREA_CHECK(!s.identity);
    AUREA_CHECK(dist(deformer::map_point(rig, s, Vec2{0.3f, 0.7f}), Vec2{0.3f + 1e-6f, 0.7f}) < 1e-5f);
    // Ponto do meio (2, 2) para a direita: o centro vai junto, a borda não.
    rig.deformers[0].base.assign(deformer::point_count(rig.deformers[0]), Vec2{});
    rig.deformers[0].base[2 * 5 + 2] = Vec2{0.1f, 0.0f};
    deformer::solve(rig, nullptr, s);
    AUREA_CHECK(dist(deformer::map_point(rig, s, Vec2{0.5f, 0.5f}), Vec2{0.6f, 0.5f}) < 1e-5f);
    AUREA_CHECK(deformer::map_point(rig, s, Vec2{0.45f, 0.5f}).x > 0.5f);
    AUREA_CHECK(dist(deformer::map_point(rig, s, Vec2{0.0f, 0.3f}), Vec2{0.0f, 0.3f}) < 1e-6f);
    AUREA_CHECK(dist(deformer::map_point(rig, s, Vec2{1.0f, 1.0f}), Vec2{1.0f, 1.0f}) < 1e-6f);
}

AUREA_TEST(Deformers, ChildFollowsParentAndOutsideFadesWithinOneCell) {
    DeformerRig rig;
    rig.deformers.push_back(grid_node(0.0f, 0.0f, 1.0f, 1.0f, 4));          // Body
    rig.deformers.push_back(grid_node(0.25f, 0.0f, 0.75f, 0.5f, 4, 0));     // Head (filho)
    // O pai inteiro anda 0.1 para a direita.
    rig.deformers[0].base.assign(deformer::point_count(rig.deformers[0]), Vec2{0.1f, 0.0f});
    deformer::Solved s;
    deformer::solve(rig, nullptr, s);
    const Vec2 inHead{0.5f, 0.25f};
    AUREA_CHECK(dist(deformer::map_point(rig, s, inHead), Vec2{0.6f, 0.25f}) < 1e-5f);
    // A grade do filho, mostrada pelos ancestrais, foi junto.
    const Vec2 childCorner = deformer::map_ancestors(rig, s, 1, s.points[1][0]);
    AUREA_CHECK(dist(childCorner, Vec2{0.35f, 0.0f}) < 1e-5f);
    // O filho dobra por cima do pai: F(p) = W_pai(W_filho(p)).
    rig.deformers[1].base.assign(deformer::point_count(rig.deformers[1]), Vec2{});
    rig.deformers[1].base[2 * 5 + 2] = Vec2{0.0f, 0.05f};   // centro do filho desce
    deformer::solve(rig, nullptr, s);
    const Vec2 f = deformer::map_point(rig, s, inHead);
    AUREA_CHECK(dist(f, Vec2{0.6f, 0.30f}) < 1e-4f);
    const Vec2 viaChild = deformer::warp_one(rig, s, 0, deformer::warp_one(rig, s, 1, inHead));
    AUREA_CHECK(dist(f, viaChild) < 1e-6f);
    // Fora do filho (mais de uma célula): só o pai.
    AUREA_CHECK(dist(deformer::map_point(rig, s, Vec2{0.5f, 0.9f}), Vec2{0.6f, 0.9f}) < 1e-5f);
    // O inverso dos ancestrais volta ao ponto de repouso.
    const Vec2 back = deformer::unmap_ancestors(rig, s, 1, Vec2{0.65f, 0.2f});
    AUREA_CHECK(dist(deformer::map_ancestors(rig, s, 1, back), Vec2{0.65f, 0.2f}) < 1e-5f);
    // Ciclo recusado; o pai de si mesmo também.
    AUREA_CHECK(!deformer::valid_parent(rig, 0, 1));
    AUREA_CHECK(!deformer::valid_parent(rig, 1, 1));
    AUREA_CHECK(deformer::valid_parent(rig, 1, -1));
    AUREA_CHECK_EQ(deformer::depth(rig, 1), 1u);
}

AUREA_TEST(Deformers, EngineDragOnParentMovesChildGridAndUndoes) {
    DeformerFixture f;
    AUREA_CHECK(f.ok);
    if (!f.ok) return;
    AUREA_CHECK_EQ(f.edit(Engine::kDeformerAdd, 0, -1, {4.0f, 4.0f}), 0);
    AUREA_CHECK_EQ(f.edit(Engine::kDeformerAdd, 0, 0, {4.0f, 4.0f}), 1);
    AUREA_CHECK_EQ(f.fx().deformerRig.deformers[1].parent, 0);
    // Grade ajustável: 3..10 (fora disso, limitado).
    AUREA_CHECK_EQ(f.edit(Engine::kDeformerSetGrid, 0, 0, {12.0f, 2.0f}), 0);
    AUREA_CHECK_EQ(f.fx().deformerRig.deformers[0].cols, 10u);
    AUREA_CHECK_EQ(f.fx().deformerRig.deformers[0].rows, 3u);
    AUREA_CHECK_EQ(f.edit(Engine::kDeformerSetGrid, 0, 0, {4.0f, 4.0f}), 0);
    const std::vector<Vec2> before = f.points(1);
    AUREA_CHECK_EQ(before.size(), 25u);
    // Arrastar o ponto do meio do pai (2, 2) para a direita.
    // (Meia célula: mais que isso a grade dobra sobre si mesma, como no Live2D.)
    AUREA_CHECK_EQ(f.edit(Engine::kDeformerMovePoint, 0, 12, {0.56f, 0.5f}), 0);
    AUREA_CHECK_EQ(f.edit(Engine::kDeformerMovePoint, 0, 12, {0.60f, 0.5f}, false, true), 0);
    const std::vector<Vec2> parent = f.points(0);
    AUREA_CHECK(parent.size() == 25 && dist(parent[12], Vec2{0.6f, 0.5f}) < 1e-4f);
    const std::vector<Vec2> after = f.points(1);
    AUREA_CHECK(after.size() == 25 && after[12].x > before[12].x + 0.08f);   // o filho seguiu o pai
    // Arrastar um ponto do FILHO cai onde o dedo está (desfeito pelo pai).
    AUREA_CHECK_EQ(f.edit(Engine::kDeformerMovePoint, 1, 6, {0.55f, 0.45f}), 0);
    AUREA_CHECK(dist(f.points(1)[6], Vec2{0.55f, 0.45f}) < 1e-3f);
    // Desfazer o arrasto do filho e depois o do pai (um passo cada).
    Command undo;
    undo.type = CommandType::Undo;
    AUREA_CHECK(f.engine.apply_command(undo).ok());
    AUREA_CHECK(f.engine.apply_command(undo).ok());
    const std::vector<Vec2> undone = f.points(1);
    AUREA_CHECK(undone.size() == 25 && dist(undone[12], before[12]) < 1e-6f);
    // Ciclo pela API: recusado sem sujar o histórico.
    AUREA_CHECK_EQ(f.edit(Engine::kDeformerSetParent, 0, 1, {}), -1);
    // Apagar o pai: o filho vira raiz.
    AUREA_CHECK_EQ(f.edit(Engine::kDeformerDelete, 0, 0, {}), 0);
    AUREA_CHECK_EQ(f.fx().deformerRig.deformers.size(), 1u);
    AUREA_CHECK_EQ(f.fx().deformerRig.deformers[0].parent, -1);
}

// --- (b) keyforms ---------------------------------------------------------------

AUREA_TEST(Deformers, KeyformsInterpolateAndOneParamMovesTwoGrids) {
    DeformerFixture f;
    AUREA_CHECK(f.ok);
    if (!f.ok) return;
    const i32 angle = f.edit(Engine::kDeformerAddParam, 0, 0, {-30.0f, 30.0f, 0.0f});
    AUREA_CHECK_EQ(angle, 0);
    AUREA_CHECK(f.engine.deformer_rename(f.layer, f.effect, 1, 0, "Angle X"));
    AUREA_CHECK_EQ(f.engine.deformer_names(f.layer, f.effect, 1).front(), std::string("Angle X"));
    AUREA_CHECK_EQ(f.edit(Engine::kDeformerAdd, 0, -1, {4.0f, 4.0f, 0.0f, 0.0f, 0.5f, 1.0f}), 0);
    AUREA_CHECK_EQ(f.edit(Engine::kDeformerAdd, 0, -1, {4.0f, 4.0f, 0.5f, 0.0f, 1.0f, 1.0f}), 1);
    AUREA_CHECK_EQ(f.edit(Engine::kDeformerLink, 0, angle, {0.0f}), 0);
    AUREA_CHECK_EQ(f.edit(Engine::kDeformerLink, 1, angle, {0.0f}), 0);
    AUREA_CHECK_EQ(f.fx().deformerRig.deformers[0].keyforms.size(), 1u);   // a forma de agora, em 0
    const Vec2 rest0 = f.points(0)[12], rest1 = f.points(1)[12];
    // Em 30, as duas grades dobram (o arrasto cria a keyform do valor atual).
    AUREA_CHECK_EQ(f.edit(Engine::kDeformerSetParamValue, angle, 0, {30.0f}), 0);
    AUREA_CHECK_EQ(f.edit(Engine::kDeformerMovePoint, 0, 12, {rest0.x + 0.1f, rest0.y}), 0);
    AUREA_CHECK_EQ(f.edit(Engine::kDeformerMovePoint, 1, 12, {rest1.x, rest1.y + 0.2f}), 0);
    AUREA_CHECK_EQ(f.fx().deformerRig.deformers[0].keyforms.size(), 2u);
    // + Key no mesmo valor não duplica.
    AUREA_CHECK_EQ(f.edit(Engine::kDeformerAddKey, 0, 0, {}), 1);
    AUREA_CHECK_EQ(f.fx().deformerRig.deformers[0].keyforms.size(), 2u);
    // Em 15: metade do caminho nas DUAS grades; em 0: repouso; fora da faixa: limita.
    AUREA_CHECK_EQ(f.edit(Engine::kDeformerSetParamValue, angle, 0, {15.0f}), 0);
    AUREA_CHECK(dist(f.points(0)[12], rest0 + Vec2{0.05f, 0.0f}) < 1e-4f);
    AUREA_CHECK(dist(f.points(1)[12], rest1 + Vec2{0.0f, 0.1f}) < 1e-4f);
    AUREA_CHECK_EQ(f.edit(Engine::kDeformerSetParamValue, angle, 0, {0.0f}), 0);
    AUREA_CHECK(dist(f.points(0)[12], rest0) < 1e-5f);
    AUREA_CHECK_EQ(f.edit(Engine::kDeformerSetParamValue, angle, 0, {99.0f}), 0);
    AUREA_CHECK(dist(f.points(0)[12], rest0 + Vec2{0.1f, 0.0f}) < 1e-4f);
    // −30 sem keyform: segura a mais perto (a de 0).
    AUREA_CHECK_EQ(f.edit(Engine::kDeformerSetParamValue, angle, 0, {-30.0f}), 0);
    AUREA_CHECK(dist(f.points(0)[12], rest0) < 1e-5f);
}

AUREA_TEST(Deformers, LinkedParametersFormA2DGrid) {
    DeformerRig rig;
    rig.params.push_back(DeformerParam{"A", -1.0f, 1.0f, 0.0f});
    rig.params.push_back(DeformerParam{"B", -1.0f, 1.0f, 0.0f});
    DeformerNode d = grid_node(0.0f, 0.0f, 1.0f, 1.0f, 3);
    d.paramA = 0;
    d.paramB = 1;
    const usize n = deformer::point_count(d);
    auto key = [&](f32 a, f32 b, Vec2 off) {
        DeformerKeyform k;
        k.a = a; k.b = b;
        k.offsets.assign(n, off);
        return k;
    };
    d.keyforms = {key(-1, -1, {0.0f, 0.0f}), key(1, -1, {0.2f, 0.0f}), key(-1, 1, {0.0f, 0.4f}), key(1, 1, {0.2f, 0.4f})};
    rig.deformers.push_back(d);
    std::vector<Vec2> off;
    f32 v[deformer::kMaxParams] = {0.0f, 0.0f};
    deformer::shape_at(rig, rig.deformers[0], v, off);
    AUREA_CHECK(dist(off[0], Vec2{0.1f, 0.2f}) < 1e-6f);   // bilinear no meio
    v[0] = 1.0f; v[1] = -1.0f;
    deformer::shape_at(rig, rig.deformers[0], v, off);
    AUREA_CHECK(dist(off[0], Vec2{0.2f, 0.0f}) < 1e-6f);
    AUREA_CHECK_EQ(deformer::keyform_at(rig, rig.deformers[0], v), 1);
    v[0] = 0.5f; v[1] = 0.5f;
    AUREA_CHECK_EQ(deformer::keyform_at(rig, rig.deformers[0], v), -1);
}

AUREA_TEST(Deformers, EngineLinkSecondParameterCompletesTheGrid) {
    DeformerFixture f;
    AUREA_CHECK(f.ok);
    if (!f.ok) return;
    const i32 a = f.edit(Engine::kDeformerAddParam, 0, 0, {-1.0f, 1.0f, 0.0f});
    const i32 b = f.edit(Engine::kDeformerAddParam, 0, 0, {-1.0f, 1.0f, 0.0f});
    AUREA_CHECK_EQ(f.edit(Engine::kDeformerAdd, 0, -1, {3.0f, 3.0f}), 0);
    AUREA_CHECK_EQ(f.edit(Engine::kDeformerLink, 0, a, {0.0f}), 0);
    AUREA_CHECK_EQ(f.edit(Engine::kDeformerLink, 0, b, {1.0f}), 0);
    // B sozinho (sem A) ou igual a A: recusado.
    AUREA_CHECK_EQ(f.edit(Engine::kDeformerLink, 0, a, {1.0f}), -1);
    // Em (1, 0) e depois (1, 1): a grade 2D se completa — (0, 1) também existe.
    AUREA_CHECK_EQ(f.edit(Engine::kDeformerSetParamValue, a, 0, {1.0f}), 0);
    AUREA_CHECK(f.edit(Engine::kDeformerAddKey, 0, 0, {}) >= 0);
    AUREA_CHECK_EQ(f.edit(Engine::kDeformerSetParamValue, b, 0, {1.0f}), 0);
    AUREA_CHECK(f.edit(Engine::kDeformerAddKey, 0, 0, {}) >= 0);
    AUREA_CHECK_EQ(f.fx().deformerRig.deformers[0].keyforms.size(), 4u);
    // Desligar B guarda a linha do valor atual.
    AUREA_CHECK_EQ(f.edit(Engine::kDeformerLink, 0, -1, {1.0f}), 0);
    AUREA_CHECK_EQ(f.fx().deformerRig.deformers[0].keyforms.size(), 2u);
    AUREA_CHECK_EQ(f.fx().deformerRig.deformers[0].paramB, -1);
}

// --- (c) pêndulo ----------------------------------------------------------------

AUREA_TEST(Deformers, PendulumLagsThenSettlesAndIsDeterministic) {
    const DeformerRig rig = pendulum_rig();
    deformer::pendulum_cache_clear();
    std::vector<f32> seq;
    for (i64 t = 0; t <= 120; ++t) seq.push_back(sway_at(rig, static_cast<f64>(t)));
    // Antes do movimento: parado. Durante: o peso fica para trás (negativo).
    AUREA_CHECK(std::fabs(seq[9]) < 1e-6f);
    f32 peak = 0.0f;
    i64 peakAt = 0;
    for (i64 t = 0; t <= 40; ++t)
        if (std::fabs(seq[static_cast<usize>(t)]) > std::fabs(peak)) { peak = seq[static_cast<usize>(t)]; peakAt = t; }
    AUREA_CHECK(peak < -0.15f);
    AUREA_CHECK(peakAt >= 11);   // atrasa: o pico vem depois do começo do movimento
    // Balança para o outro lado (amortecimento 0.3 < 1) e assenta.
    AUREA_CHECK(*std::max_element(seq.begin() + 16, seq.begin() + 60) > 0.02f);
    AUREA_CHECK(std::fabs(seq[120]) < 0.01f);
    // Scrub fora de ordem, cache vazio: o mesmo valor, bit a bit.
    deformer::pendulum_cache_clear();
    for (i64 t : {77, 3, 120, 15, 15, 60, 11, 0, 99, 16})
        AUREA_CHECK_EQ(sway_at(rig, static_cast<f64>(t)), seq[static_cast<usize>(t)]);
    // A volta ao mesmo instante não simula de novo (cache).
    const u64 steps = deformer::pendulum_steps_simulated();
    (void)sway_at(rig, 60.0);
    AUREA_CHECK_EQ(deformer::pendulum_steps_simulated(), steps);
    // Mais amortecimento = menos balanço; reação 0 = nada.
    DeformerRig stiff = rig;
    stiff.pendulums[0].damping = 1.0f;
    f32 over = 0.0f;
    for (i64 t = 16; t < 60; ++t) over = std::max(over, sway_at(stiff, static_cast<f64>(t)));
    AUREA_CHECK(over < *std::max_element(seq.begin() + 16, seq.begin() + 60));
    DeformerRig none = rig;
    none.pendulums[0].reaction = 0.0f;
    AUREA_CHECK_EQ(sway_at(none, 14.0), 0.0f);
}

AUREA_TEST(Deformers, PendulumChainsAndMidFrameStaysOnTheSamePath) {
    DeformerRig rig = pendulum_rig();
    rig.params.push_back(DeformerParam{"Strand", -1.0f, 1.0f, 0.0f});
    rig.pendulums.push_back(DeformerPendulum{1, 2, 0.4f, 0.6f, 0.3f, true});   // cabelo → mecha
    deformer::pendulum_cache_clear();
    f32 v[deformer::kMaxParams];
    f32 strandPeak = 0.0f;
    for (i64 t = 0; t <= 60; ++t) {
        step_input(nullptr, static_cast<f64>(t), v);
        deformer::simulate(rig, &step_input, nullptr, 0, static_cast<f64>(t), 30.0, 0xF9Aull, v);
        strandPeak = std::max(strandPeak, std::fabs(v[2]));
    }
    AUREA_CHECK(strandPeak > 0.02f);   // a mecha balança pela saída do cabelo
    // Meio quadro (desfoque de movimento) fica entre os dois quadros vizinhos.
    auto at = [&](f64 t) {
        step_input(nullptr, t, v);
        deformer::simulate(rig, &step_input, nullptr, 0, t, 30.0, 0xF9Aull, v);
        return v[1];
    };
    const f32 a = at(12.0), b = at(13.0), m = at(12.5);
    AUREA_CHECK(m >= std::min(a, b) - 0.05f && m <= std::max(a, b) + 0.05f);
}

// --- (d) o aceite ------------------------------------------------------------------

AUREA_TEST(Deformers, AcceptanceHeadTurnsByAngleXAndHairSwaysByPhysics) {
    DeformerFixture f;
    AUREA_CHECK(f.ok);
    if (!f.ok) return;
    deformer::pendulum_cache_clear();
    AUREA_CHECK_EQ(f.edit(Engine::kDeformerTemplate, 0, 0, {}), 0);
    const DeformerRig& rig = f.fx().deformerRig;
    AUREA_CHECK_EQ(rig.deformers.size(), 3u);
    AUREA_CHECK_EQ(rig.deformers[1].parent, 0);   // Body → Head → Hair
    AUREA_CHECK_EQ(rig.deformers[2].parent, 1);
    AUREA_CHECK_EQ(rig.pendulums.size(), 1u);
    // Template de novo num rig que já existe: recusado.
    AUREA_CHECK_EQ(f.edit(Engine::kDeformerTemplate, 0, 0, {}), -2);
    // Só Angle X recebe keyframe: 0 no quadro 0, 30 no 10, 30 no 40.
    f.seek(0);
    AUREA_CHECK_EQ(f.edit(Engine::kDeformerSetParamValue, 0, 0, {0.0f}, true), 0);
    f.seek(10);
    AUREA_CHECK_EQ(f.edit(Engine::kDeformerSetParamValue, 0, 0, {30.0f}, true), 0);
    f.seek(40);
    AUREA_CHECK_EQ(f.edit(Engine::kDeformerSetParamValue, 0, 0, {30.0f}, true), 0);
    u32 tracks = 0;
    for (u32 i = 0; i < f.lay().tracks.size(); ++i) {
        const Track& t = f.lay().tracks.at(i);
        if (t.property == TrackProperty::EffectParam && t.effectIndex == f.effect && !t.keys.empty()) {
            ++tracks;
            AUREA_CHECK_EQ(t.effectParamIndex, param_track_key(deformer::value_param(0), 0));
        }
    }
    AUREA_CHECK_EQ(tracks, 1u);
    // Quadro 0: tudo em repouso. Quadro 10: a cabeça virou.
    f.seek(0);
    const std::vector<Vec2> head0 = f.points(1);
    AUREA_CHECK(std::fabs(f.effective(1)) < 1e-6f);
    f.seek(10);
    const std::vector<Vec2> head10 = f.points(1);
    AUREA_CHECK(head0.size() == 36 && head10.size() == 36);
    AUREA_CHECK(head10[14].x > head0[14].x + 0.03f);
    // O cabelo balança sozinho pela física (Hair Sway sem keyframe) e assenta.
    f32 most = 0.0f;
    for (i64 t = 0; t <= 40; ++t) {
        f.seek(t);
        most = std::max(most, std::fabs(f.effective(1)));
    }
    AUREA_CHECK(most > 0.05f);
    f.seek(119);
    AUREA_CHECK(std::fabs(f.effective(1)) < 0.02f);
    // A grade do cabelo se mexe com o balanço (além de seguir a cabeça).
    f.seek(12);
    const f32 sway12 = f.effective(1);
    AUREA_CHECK(std::fabs(sway12) > 0.01f);
    // Palco == render: o palco (query) e o efeito (values_at + solve no
    // planejamento) chegam aos mesmos pontos, em qualquer ordem de quadros.
    const Layer& l = f.lay();
    const EffectInstance& e = f.fx();
    deformer::pendulum_cache_clear();
    auto tess = [&](f64 t) {
        f32 vals[deformer::kMaxParams];
        deformer::values_at(l, e, t, 30.0, vals);
        deformer::Solved s;
        deformer::solve(e.deformerRig, vals, s);
        std::vector<Vec2> grid;
        deformer::tessellate(e.deformerRig, s, 33, grid);
        return grid;
    };
    const std::vector<Vec2> scrubbed = tess(25.0);   // direto (exportação começa do 0; prévia pula)
    deformer::pendulum_cache_clear();
    std::vector<Vec2> seq;
    for (i64 t = 0; t <= 25; ++t) seq = tess(static_cast<f64>(t));
    AUREA_CHECK_EQ(scrubbed.size(), seq.size());
    bool same = scrubbed.size() == seq.size();
    for (usize i = 0; same && i < seq.size(); ++i) same = scrubbed[i] == seq[i];
    AUREA_CHECK_MSG(same, "prévia (scrub) e exportação (sequência) diferem");
    f.seek(25);
    f32 vals[deformer::kMaxParams];
    deformer::values_at(l, e, 25.0, 30.0, vals);
    deformer::Solved s;
    deformer::solve(e.deformerRig, vals, s);
    const std::vector<Vec2> stage = f.points(2);
    AUREA_CHECK_EQ(stage.size(), s.points[2].size());
    f32 worst = 0.0f;
    for (usize k = 0; k < stage.size() && k < s.points[2].size(); ++k)
        worst = std::max(worst, dist(stage[k], deformer::map_ancestors(e.deformerRig, s, 2, s.points[2][k])));
    AUREA_CHECK(worst < 1e-6f);
}

// --- (e) gravar/abrir e projeto antigo ----------------------------------------------

AUREA_TEST(Deformers, RigSurvivesSaveAndOpenAndOldProjectsHaveNoSection) {
    DeformerFixture f;
    AUREA_CHECK(f.ok);
    if (!f.ok) return;
    // Projeto sem rig (o efeito novo começa vazio): nenhuma seção nova.
    {
        std::vector<u8> bytes;
        AUREA_CHECK(ProjectSerializer::encode(*f.engine.project(), SaveOptions{}, bytes).ok());
        Project back;
        LoadReport report;
        AUREA_CHECK(ProjectSerializer::load_bytes(back, bytes.data(), bytes.size(), LoadOptions{}, &report).ok());
        AUREA_CHECK(std::find(report.sectionsRead.begin(), report.sectionsRead.end(), SectionKind::Deformers) == report.sectionsRead.end());
    }
    AUREA_CHECK_EQ(f.edit(Engine::kDeformerTemplate, 0, 0, {}), 0);
    AUREA_CHECK_EQ(f.edit(Engine::kDeformerMovePoint, 2, 3, {0.4f, 0.33f}), 0);
    AUREA_CHECK_EQ(f.edit(Engine::kDeformerSetPendulum, 0, 5, {0.45f}), 0);
    AUREA_CHECK_EQ(f.edit(Engine::kDeformerSetVisible, 0, 0, {0.0f}), 0);
    AUREA_CHECK(f.engine.deformer_rename(f.layer, f.effect, 0, 1, "Cabeça"));
    f.seek(0);
    AUREA_CHECK_EQ(f.edit(Engine::kDeformerSetParamValue, 0, 0, {-10.0f}, true), 0);
    f.seek(20);
    AUREA_CHECK_EQ(f.edit(Engine::kDeformerSetParamValue, 0, 0, {25.0f}, true), 0);
    std::vector<u8> bytes;
    AUREA_CHECK(ProjectSerializer::encode(*f.engine.project(), SaveOptions{}, bytes).ok());
    Project back;
    LoadReport report;
    AUREA_CHECK(ProjectSerializer::load_bytes(back, bytes.data(), bytes.size(), LoadOptions{}, &report).ok());
    AUREA_CHECK(std::find(report.sectionsRead.begin(), report.sectionsRead.end(), SectionKind::Deformers) != report.sectionsRead.end());
    const EffectInstance* loaded = nullptr;
    const Layer* loadedLayer = nullptr;
    back.timeline().for_each_composition([&](CompositionId, Composition& c) {
        for (u32 i = 0; i < c.order().size(); ++i)
            if (const Layer* l = c.layer(c.order().at(i)))
                for (const EffectInstance& e : l->effects)
                    if (e.id == f.effect && e.type == effect_type_id(deformer::kDeformersKey)) { loaded = &e; loadedLayer = l; }
    });
    AUREA_CHECK(loaded != nullptr);
    if (!loaded) return;
    AUREA_CHECK(loaded->deformerRig == f.fx().deformerRig);
    AUREA_CHECK_EQ(loaded->deformerRig.deformers[1].name, std::string("Cabeça"));
    AUREA_CHECK(!loaded->deformerRig.deformers[0].visible);
    // Os valores animados também: a mesma forma no quadro 13.
    f32 a[deformer::kMaxParams], b[deformer::kMaxParams];
    deformer::values_at(f.lay(), f.fx(), 13.0, 30.0, a);
    deformer::values_at(*loadedLayer, *loaded, 13.0, 30.0, b);
    for (u32 p = 0; p < deformer::kMaxParams; ++p) AUREA_CHECK_EQ(a[p], b[p]);
    // Projeto de outra versão: seção com versão desconhecida é pulada (o efeito abre vazio).
}
