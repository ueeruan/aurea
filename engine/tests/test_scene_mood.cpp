// =============================================================================
//  Aurea / tests / test_scene_mood.cpp
//
//  Painel Ambiente 3D (16/12/2026): ambientes prontos, tipos de chão e os
//  cartões com foto (scene3d/SceneMood.hpp, Engine::apply_scene3d_mood).
// =============================================================================
#include "TestFramework.hpp"

#include "aurea/Engine.hpp"
#include "aurea/scene3d/SceneMood.hpp"

#include <vector>

using namespace aurea;

namespace {

struct Scene {
    Engine e;
    Scene() {
        EngineConfig ec;
        ec.workerCount = 1;
        ec.disableAutosave = true;
        AUREA_CHECK(e.initialize(ec).ok());
        AUREA_CHECK(e.new_project(320, 320, 30.0, nullptr).ok());
    }
    ~Scene() { e.shutdown(); }
    bool undo() {
        Command u;
        u.type = CommandType::Undo;
        return e.apply_command(u).ok();
    }
};

} // namespace

AUREA_TEST(SceneMood, EveryMoodLightsItsOwnCardAndIsOneUndoStep) {
    Scene s;
    const i32 before = s.e.scene3d_mood();
    for (u32 i = 1; i < scene3d::kSceneMoodCount; ++i) {
        AUREA_CHECK(s.e.apply_scene3d_mood(i));
        // Dois ambientes nunca acendem o mesmo cartão.
        AUREA_CHECK_EQ(s.e.scene3d_mood(), static_cast<i32>(i));
        AUREA_CHECK(s.undo());
        AUREA_CHECK_EQ(s.e.scene3d_mood(), before);
    }
    AUREA_CHECK(s.e.apply_scene3d_mood(0));
    AUREA_CHECK_EQ(s.e.scene3d_mood(), 0);
    AUREA_CHECK(!s.e.apply_scene3d_mood(scene3d::kSceneMoodCount));
}

AUREA_TEST(SceneMood, FloorLooksReadBackAndGoBackAndForth) {
    Scene s;
    // Qualquer ordem: o cartão tocado é sempre o que acende.
    for (u32 from = 0; from < scene3d::kFloorLookCount; ++from) {
        for (u32 to = 0; to < scene3d::kFloorLookCount; ++to) {
            AUREA_CHECK(s.e.set_scene_floor_look(from));
            AUREA_CHECK_EQ(s.e.scene_floor_look(), from);
            AUREA_CHECK(s.e.set_scene_floor_look(to));
            AUREA_CHECK_EQ(s.e.scene_floor_look(), to);
        }
    }
    AUREA_CHECK(!s.e.set_scene_floor_look(scene3d::kFloorLookCount));
    // Um passo de desfazer por toque; tocar no mesmo não cria passo.
    AUREA_CHECK(s.e.set_scene_floor_look(2));
    AUREA_CHECK(s.e.set_scene_floor_look(3));
    AUREA_CHECK(s.e.set_scene_floor_look(3));
    AUREA_CHECK(s.undo());
    AUREA_CHECK_EQ(s.e.scene_floor_look(), 2u);
}

AUREA_TEST(SceneMood, CardsAreOpaqueDistinctAndDeterministic) {
    Scene s;
    const u32 counts[3] = {scene3d::kSceneMoodCount, 6, scene3d::kFloorLookCount};
    for (u32 kind = 0; kind < 3; ++kind) {
        std::vector<std::vector<u8>> cards;
        for (u32 i = 0; i < counts[kind]; ++i) {
            std::vector<u8> a, b;
            AUREA_CHECK(s.e.scene_card_preview(kind, i, 64, 44, a));
            AUREA_CHECK(s.e.scene_card_preview(kind, i, 64, 44, b));
            AUREA_CHECK_EQ(a.size(), static_cast<usize>(64 * 44 * 4));
            AUREA_CHECK(a == b);
            for (usize p = 3; p < a.size(); p += 4) if (a[p] != 255) { AUREA_CHECK(false); break; }
            for (const auto& other : cards) AUREA_CHECK(a != other);
            cards.push_back(std::move(a));
        }
        std::vector<u8> none;
        AUREA_CHECK(!s.e.scene_card_preview(kind, counts[kind], 64, 44, none));
    }
}
