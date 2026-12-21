// =============================================================================
//  Rig 2D (personagem desenhado): pesos da pele, pose de montagem intacta,
//  osso girado mexe só a região dele, IK de 2 ossos, API do motor (montar,
//  posar com keyframe, desfazer), salvar/reabrir e o quadro na GPU.
// =============================================================================
#include "TestFramework.hpp"

#include "aurea/Engine.hpp"
#include "aurea/project/Project.hpp"
#include "aurea/project/Serialization.hpp"
#include "aurea/render/Renderer.hpp"
#include "aurea/timeline/Rig.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <vector>

using namespace aurea;

namespace {

/// Braço deitado: ombro (0) → cotovelo (1) → mão (2), numa imagem 200×100.
RigData arm() {
    RigData r;
    r.joints = {RigJoint{0, kInvalidIndex, Vec2{10, 50}}, RigJoint{1, 0, Vec2{100, 50}}, RigJoint{2, 1, Vec2{190, 50}}};
    r.nextJointId = 3;
    return r;
}

Vec2 posed(const RigData& r, const std::vector<f32>& deg, u32 i) {
    std::vector<rig::Affine> b;
    std::vector<Vec2> p;
    rig::pose(r, deg, b);
    rig::posed_joints(r, b, p);
    return p[i];
}

} // namespace

AUREA_TEST(Rig, SkinWeightsAreNormalizedWithFourInfluencesAtMost) {
    RigData r = arm();
    r.joints.push_back(RigJoint{3, 1, Vec2{100, 95}});   // galho no cotovelo
    rig::SkinMesh m;
    rig::build_skin(r, 200.0f, 100.0f, 32, m);
    AUREA_CHECK(!m.rest.empty());
    AUREA_CHECK_EQ(m.weight.size(), m.rest.size() * rig::kMaxInfluences);
    AUREA_CHECK_EQ(m.tris.size() % 3, static_cast<usize>(0));
    f32 worst = 0.0f;
    for (usize v = 0; v < m.rest.size(); ++v) {
        f32 s = 0.0f;
        for (u32 k = 0; k < rig::kMaxInfluences; ++k) {
            const f32 w = m.weight[v * rig::kMaxInfluences + k];
            AUREA_CHECK(w >= 0.0f && w <= 1.0f);
            s += w;
            // A raiz não é osso: nenhum vértice segue o índice dela com peso.
            if (w > 0.0f) AUREA_CHECK(m.bone[v * rig::kMaxInfluences + k] != 0u);
        }
        worst = std::max(worst, std::fabs(s - 1.0f));
    }
    std::printf("    %zu vertices, maior erro da soma %.2e\n", m.rest.size(), static_cast<double>(worst));
    AUREA_CHECK(worst < 1e-5f);
    // Sem osso (uma junta só): malha vazia — a imagem desenha como sempre.
    RigData one;
    one.joints = {RigJoint{0, kInvalidIndex, Vec2{5, 5}}};
    rig::build_skin(one, 200.0f, 100.0f, 32, m);
    AUREA_CHECK(m.rest.empty());
}

AUREA_TEST(Rig, BindPoseLeavesTheImageUndeformed) {
    const RigData r = arm();
    rig::SkinMesh m;
    rig::build_skin(r, 200.0f, 100.0f, 32, m);
    std::vector<rig::Affine> bones;
    rig::pose(r, std::vector<f32>(r.joints.size(), 0.0f), bones);
    std::vector<Vec2> out;
    rig::deform(m, bones, out);
    f32 worst = 0.0f;
    for (usize v = 0; v < out.size(); ++v) worst = std::max(worst, (out[v] - m.rest[v]).length());
    std::printf("    maior deslocamento na montagem: %.2e px\n", static_cast<double>(worst));
    AUREA_CHECK(worst < 1e-4f);
}

AUREA_TEST(Rig, RotatingABoneMovesOnlyItsSkinnedRegion) {
    const RigData r = arm();
    rig::SkinMesh m;
    rig::build_skin(r, 200.0f, 100.0f, 32, m);
    std::vector<f32> deg{0.0f, 0.0f, 45.0f};   // gira o antebraço (cotovelo → mão)
    std::vector<rig::Affine> bones;
    rig::pose(r, deg, bones);
    std::vector<Vec2> out;
    rig::deform(m, bones, out);
    f32 upperMax = 0.0f, handMin = 1e9f;
    for (usize v = 0; v < out.size(); ++v) {
        const f32 moved = (out[v] - m.rest[v]).length();
        if (m.rest[v].x <= 60.0f) upperMax = std::max(upperMax, moved);
        if (m.rest[v].x >= 170.0f) handMin = std::min(handMin, moved);
    }
    std::printf("    braco (x<=60) andou no maximo %.3f px; mao (x>=170) no minimo %.1f px\n",
                static_cast<double>(upperMax), static_cast<double>(handMin));
    AUREA_CHECK(upperMax < 0.5f);
    AUREA_CHECK(handMin > 30.0f);
    // A mão foi para onde o osso aponta (45° em volta do cotovelo, y para baixo).
    const Vec2 hand = posed(r, deg, 2);
    AUREA_CHECK_NEAR(hand.x, 100.0f + 90.0f * std::cos(0.7853982f), 1e-3f);
    AUREA_CHECK_NEAR(hand.y, 50.0f + 90.0f * std::sin(0.7853982f), 1e-3f);
}

AUREA_TEST(Rig, TwoBoneIkReachesTheTarget) {
    const RigData r = arm();
    for (Vec2 target : {Vec2{120, 120}, Vec2{60, 90}, Vec2{150, 10}}) {
        std::vector<f32> deg(3, 0.0f);
        deg[2] = 10.0f;   // dobra de partida: define o lado do cotovelo
        std::vector<rig::Affine> bones;
        rig::pose(r, deg, bones);
        f32 dp = 0, dj = 0;
        AUREA_CHECK(rig::ik_two_bone(r, bones, 2, target, dp, dj));
        deg[1] += dp;
        deg[2] += dj;
        const Vec2 tip = posed(r, deg, 2);
        std::printf("    alvo (%.0f,%.0f): ponta em (%.3f,%.3f)\n", static_cast<double>(target.x), static_cast<double>(target.y),
                    static_cast<double>(tip.x), static_cast<double>(tip.y));
        AUREA_CHECK((tip - target).length() < 0.05f);
        // Os ossos não esticam (transformações rígidas).
        AUREA_CHECK_NEAR((posed(r, deg, 1) - posed(r, deg, 0)).length(), 90.0f, 1e-2f);
    }
    // Fora do alcance: a ponta estica na direção do alvo, no alcance máximo.
    std::vector<f32> deg{0.0f, 0.0f, 20.0f};
    std::vector<rig::Affine> bones;
    rig::pose(r, deg, bones);
    f32 dp = 0, dj = 0;
    AUREA_CHECK(rig::ik_two_bone(r, bones, 2, Vec2{10, 400}, dp, dj));
    deg[1] += dp;
    deg[2] += dj;
    const Vec2 tip = posed(r, deg, 2);
    AUREA_CHECK_NEAR(tip.x, 10.0f, 0.2f);
    AUREA_CHECK_NEAR(tip.y, 50.0f + 180.0f, 0.2f);
    // Sem avô: não há IK.
    AUREA_CHECK(!rig::ik_two_bone(r, bones, 1, Vec2{0, 0}, dp, dj));
    // FK: o osso aponta para o alvo.
    rig::pose(r, std::vector<f32>(3, 0.0f), bones);
    AUREA_CHECK_NEAR(rig::fk_delta(r, bones, 1, Vec2{10, 150}), 90.0f, 1e-3f);
}

AUREA_TEST(Rig, LongIkBendsAnInitiallyStraightChainWithoutMovingItsSibling) {
    RigData r;
    r.joints = {
        {30, kInvalidIndex, {20, 60}}, {31, 30, {55, 60}}, {32, 31, {90, 60}},
        {33, 32, {125, 60}}, {34, 33, {160, 60}}, {35, 30, {30, 90}},
    };
    std::vector<f32> deg(r.joints.size(), 0.0f);
    const auto drag = [&](Vec2 target) {
        std::vector<rig::Affine> bones;
        rig::pose(r, deg, bones);
        std::array<rig::JointDelta, rig::kMaxJoints> changes{};
        const u32 count = rig::drag_deltas(r, bones, 4, target, changes);
        AUREA_CHECK_EQ(count, 4u);
        for (u32 i = 0; i < count; ++i) {
            AUREA_CHECK_EQ(changes[i].index, i + 1);
            deg[changes[i].index] += changes[i].degrees;
        }
        for (u32 i = 1; i <= 4; ++i)
            AUREA_CHECK_NEAR((posed(r, deg, i) - posed(r, deg, i - 1)).length(), 35.0f, 1e-3f);
        AUREA_CHECK((posed(r, deg, 0) - Vec2{20, 60}).length() < 1e-4f);
        AUREA_CHECK((posed(r, deg, 5) - Vec2{30, 90}).length() < 1e-4f);
    };
    drag({115, 60});
    AUREA_CHECK((posed(r, deg, 4) - Vec2{115, 60}).length() < 0.1f);
    drag({150, 90});
    AUREA_CHECK((posed(r, deg, 4) - Vec2{150, 90}).length() < 0.1f);
    drag({20, 250});
    AUREA_CHECK((posed(r, deg, 4) - Vec2{20, 200}).length() < 0.1f);
}

AUREA_TEST(Rig, LongIkClampsTargetsInsideTheMinimumReach) {
    RigData r;
    r.joints = {{0, kInvalidIndex, {}}, {1, 0, {10, 0}}, {2, 1, {90, 0}},
                {3, 2, {100, 0}}, {4, 3, {110, 0}}};
    std::vector<f32> deg(r.joints.size(), 0.0f);
    std::vector<rig::Affine> bones;
    rig::pose(r, deg, bones);
    std::array<rig::JointDelta, rig::kMaxJoints> changes{};
    const u32 count = rig::drag_deltas(r, bones, 4, {0, 1}, changes);
    AUREA_CHECK_EQ(count, 4u);
    for (u32 i = 0; i < count; ++i) deg[changes[i].index] += changes[i].degrees;
    AUREA_CHECK((posed(r, deg, 4) - Vec2{0, 50}).length() < 0.1f);
}

AUREA_TEST(Rig, LongIkConvergesNearFullExtension) {
    constexpr u32 tip = 16;
    RigData r;
    r.joints.push_back({0, kInvalidIndex, {}});
    std::vector<f32> deg(tip + 1, 0.0f);
    for (u32 j = 1; j <= tip; ++j) {
        r.joints.push_back({j, j - 1, {30.0f * j, 0.0f}});
        deg[j] = j % 3 == 0 ? -105.0f : 45.0f;
    }
    std::vector<rig::Affine> bones;
    rig::pose(r, deg, bones);
    std::array<rig::JointDelta, rig::kMaxJoints> changes{};
    const Vec2 target{479.5f, 0.0f};
    const u32 count = rig::drag_deltas(r, bones, tip, target, changes);
    AUREA_CHECK_EQ(count, tip);
    for (u32 i = 0; i < count; ++i) deg[changes[i].index] += changes[i].degrees;
    AUREA_CHECK((posed(r, deg, tip) - target).length() < 0.08f);
    for (u32 j = 1; j <= tip; ++j)
        AUREA_CHECK_NEAR((posed(r, deg, j) - posed(r, deg, j - 1)).length(), 30.0f, 1e-3f);
}

namespace {

struct RigEngine {
    Engine e;
    u64 layer = 0;
    RigEngine() {
        EngineConfig ec;
        ec.workerCount = 1;
        ec.disableAutosave = true;
        AUREA_CHECK(e.initialize(ec).ok());
        AUREA_CHECK(e.new_project(320, 180, 30.0, nullptr).ok());
        std::vector<u8> rgba(200u * 100u * 4u, 255);
        auto id = e.import_image(rgba.data(), 200, 100, "boneco");
        AUREA_CHECK(id.ok());
        layer = id.ok() ? *id : 0;
    }
    ~RigEngine() { e.shutdown(); }
    void seek(i64 f) {
        Command c;
        c.type = CommandType::PlaybackSeek;
        c.seek.time = tick_at(FrameIndex{f}, 30.0);
        AUREA_CHECK(e.apply_command(c).ok());
    }
    std::vector<f32> joints(bool bind) {
        std::vector<f32> v(e.query_rig(layer, bind, nullptr, 0));
        e.query_rig(layer, bind, v.data(), static_cast<u32>(v.size()));
        return v;
    }
};

} // namespace

AUREA_TEST(Rig, EngineBuildsPosesWithKeyframesAndUndo) {
    RigEngine r;
    // Imagem 200×100 encaixada na composição 320×180 (escala 1,6): tudo em px
    // da composição, como a UI manda; o motor converte para px da imagem.
    const i32 a = r.e.rig_add_joint(r.layer, -1, 70, 90);
    const i32 b = r.e.rig_add_joint(r.layer, a, 160, 90);
    const i32 c = r.e.rig_add_joint(r.layer, b, 250, 90);
    AUREA_CHECK(a >= 0 && b >= 0 && c >= 0);
    AUREA_CHECK_EQ(r.e.rig_add_joint(r.layer, 99, 0, 0), -1);   // pai inexistente
    std::vector<f32> j = r.joints(true);
    AUREA_CHECK_EQ(j.size(), static_cast<usize>(3 * Engine::kRigJointFloats));
    AUREA_CHECK_NEAR(j[Engine::kRigJointFloats * 2 + 2], 250.0f, 1e-3f);
    AUREA_CHECK_NEAR(j[Engine::kRigJointFloats * 2 + 1], static_cast<f32>(b), 1e-6f);
    AUREA_CHECK_NEAR(j[1], -1.0f, 1e-6f);
    // Mover na montagem: a junta anda; arrastar continua no mesmo passo.
    AUREA_CHECK(r.e.rig_move_joint(r.layer, static_cast<u32>(c), 240, 90, false));
    AUREA_CHECK(r.e.rig_move_joint(r.layer, static_cast<u32>(c), 250, 90, true));

    // Animar no quadro 15: puxa a mão (ponta com avô = IK) para baixo.
    r.seek(15);
    AUREA_CHECK(r.e.rig_pose_joint(r.layer, static_cast<u32>(c), 180, 160, false));
    j = r.joints(false);
    std::printf("    mao posada em (%.2f, %.2f)\n", static_cast<double>(j[12]), static_cast<double>(j[13]));
    AUREA_CHECK_NEAR(j[Engine::kRigJointFloats * 2 + 2], 180.0f, 0.1f);
    AUREA_CHECK_NEAR(j[Engine::kRigJointFloats * 2 + 3], 160.0f, 0.1f);
    AUREA_CHECK_NEAR(j[Engine::kRigJointFloats * 2 + 4], 1.0f, 1e-6f);   // keyframe no playhead
    // Outro instante sem keyframe: a trilha de um key só segura o valor.
    r.seek(0);
    AUREA_CHECK(r.e.rig_pose_joint(r.layer, static_cast<u32>(b), 160, 20, false));   // cotovelo: FK do braço
    r.seek(8);   // no meio: interpolado entre 0 e 15
    j = r.joints(false);
    AUREA_CHECK_NEAR(j[Engine::kRigJointFloats * 2 + 4], 0.0f, 1e-6f);
    // Desfazer tira o último keyframe; desfazer de novo, o primeiro.
    Command undo;
    undo.type = CommandType::Undo;
    AUREA_CHECK(r.e.apply_command(undo).ok());
    AUREA_CHECK(r.e.apply_command(undo).ok());
    r.seek(15);
    j = r.joints(false);
    AUREA_CHECK_NEAR(j[Engine::kRigJointFloats * 2 + 2], 250.0f, 1e-2f);
    AUREA_CHECK_NEAR(j[Engine::kRigJointFloats * 2 + 3], 90.0f, 1e-2f);
    // Apagar o cotovelo: a mão passa para o ombro.
    AUREA_CHECK(r.e.rig_remove_joint(r.layer, static_cast<u32>(b)));
    j = r.joints(true);
    AUREA_CHECK_EQ(j.size(), static_cast<usize>(2 * Engine::kRigJointFloats));
    AUREA_CHECK_NEAR(j[Engine::kRigJointFloats + 1], static_cast<f32>(a), 1e-6f);
    AUREA_CHECK(r.e.rig_clear(r.layer));
    AUREA_CHECK_EQ(r.e.query_rig(r.layer, true, nullptr, 0), 0u);
}

AUREA_TEST(Rig, EngineCommitsAllChainBonesAsOneUndoableDrag) {
    RigEngine r;
    const i32 root = r.e.rig_add_joint(r.layer, -1, 30, 100);
    i32 joint = root;
    for (u32 i = 1; i <= 4; ++i) joint = r.e.rig_add_joint(r.layer, joint, 30.0f + 55.0f * i, 100);
    AUREA_CHECK(joint >= 0);
    AUREA_CHECK(r.e.rig_add_joint(r.layer, root, 45, 50) >= 0);
    r.seek(12);
    const u32 tip = 4 * Engine::kRigJointFloats;
    AUREA_CHECK(r.e.rig_pose_joint(r.layer, static_cast<u32>(joint), 183, 123, false));
    AUREA_CHECK(r.e.rig_pose_joint(r.layer, static_cast<u32>(joint), 175, 139, true));
    auto j = r.joints(false);
    AUREA_CHECK_EQ(j.size(), static_cast<usize>(6 * Engine::kRigJointFloats));
    if (j.size() != 6 * Engine::kRigJointFloats) return;
    AUREA_CHECK_NEAR(j[tip + 2], 175.0f, 0.15f);
    AUREA_CHECK_NEAR(j[tip + 3], 139.0f, 0.15f);
    for (u32 i = 1; i <= 4; ++i) AUREA_CHECK_EQ(j[i * Engine::kRigJointFloats + 4], 1.0f);
    AUREA_CHECK_EQ(j[tip + Engine::kRigJointFloats + 4], 0.0f);

    Command undo;
    undo.type = CommandType::Undo;
    AUREA_CHECK(r.e.apply_command(undo).ok());
    j = r.joints(false);
    AUREA_CHECK_NEAR(j[tip + 2], 250.0f, 1e-3f);
    AUREA_CHECK_NEAR(j[tip + 3], 100.0f, 1e-3f);
    AUREA_CHECK_EQ(j[tip + 4], 0.0f);
}

// Esqueleto automático: juntas sobre a parte VISÍVEL do desenho (alfa),
// pernas só no corpo inteiro, e a mão puxa o braço (IK) logo de cara.
AUREA_TEST(Rig, AutoHumanoidSitsOnTheVisibleCharacterAndPoses) {
    Engine e;
    EngineConfig ec;
    ec.workerCount = 1;
    ec.disableAutosave = true;
    AUREA_CHECK(e.initialize(ec).ok());
    AUREA_CHECK(e.new_project(1080, 1920, 30.0, nullptr).ok());
    // 200×400 transparente com o "personagem" opaco em x 50..150, y 20..380.
    std::vector<u8> rgba(200u * 400u * 4u, 0);
    for (u32 y = 20; y < 380; ++y)
        for (u32 x = 50; x < 150; ++x) rgba[(static_cast<usize>(y) * 200 + x) * 4 + 3] = 255;
    auto id = e.import_image(rgba.data(), 200, 400, "personagem");
    AUREA_CHECK(id.ok());
    if (!id.ok()) return;
    const u64 layer = *id;
    AUREA_CHECK_EQ(e.rig_auto_humanoid(layer), 14u);   // alto e estreito: corpo inteiro
    std::vector<f32> j(e.query_rig(layer, true, nullptr, 0));
    e.query_rig(layer, true, j.data(), static_cast<u32>(j.size()));
    AUREA_CHECK_EQ(j.size(), static_cast<usize>(14 * Engine::kRigJointFloats));
    // A mão esquerda (junta 6) é ponta com avô: puxar faz IK e grava keyframe.
    const f32 hx = j[6 * Engine::kRigJointFloats + 2], hy = j[6 * Engine::kRigJointFloats + 3];
    AUREA_CHECK(e.rig_pose_joint(layer, 6, hx - 20.0f, hy - 60.0f, false));
    std::vector<f32> posed(j.size());
    e.query_rig(layer, false, posed.data(), static_cast<u32>(posed.size()));
    AUREA_CHECK(std::fabs(posed[6 * Engine::kRigJointFloats + 3] - hy) > 10.0f);
    AUREA_CHECK_NEAR(posed[6 * Engine::kRigJointFloats + 4], 1.0f, 1e-6f);
    // De novo troca o esqueleto (e tira os keyframes); busto largo sai sem pernas.
    std::vector<u8> wide(400u * 300u * 4u, 255);
    auto bust = e.import_image(wide.data(), 400, 300, "busto");
    AUREA_CHECK(bust.ok());
    if (bust.ok()) AUREA_CHECK_EQ(e.rig_auto_humanoid(*bust), 10u);
    AUREA_CHECK_EQ(e.rig_auto_humanoid(layer), 14u);
    e.query_rig(layer, false, posed.data(), static_cast<u32>(posed.size()));
    AUREA_CHECK_NEAR(posed[6 * Engine::kRigJointFloats + 3], hy, 1e-2f);
    AUREA_CHECK_EQ(e.rig_auto_humanoid(0), 0u);
    e.shutdown();
}

AUREA_TEST(Rig, SerializationRoundTripKeepsJointsAndPose) {
    auto p = Project::create_new(320, 180, 30.0, "rig");
    AUREA_CHECK(p.ok());
    Project project = std::move(*p);
    Composition* comp = project.timeline().composition(project.timeline().root());
    const LayerId id = comp->add_layer(LayerKind::Image, "boneco");
    Layer* l = comp->layer(id);
    l->rig = arm();
    l->rig.joints[2].pos = Vec2{187.25f, 61.5f};
    l->rig.nextJointId = 7;
    Track& t = l->tracks.get_or_create(TrackProperty::RigBone, kInvalidIndex, 2);
    t.set(FrameIndex{0}, 0.0f);
    t.set(FrameIndex{12}, 33.5f);
    std::vector<u8> bytes;
    AUREA_CHECK(ProjectSerializer::encode(project, SaveOptions{}, bytes).ok());
    Project back;
    LoadReport report;
    AUREA_CHECK(ProjectSerializer::load_bytes(back, bytes.data(), bytes.size(), LoadOptions{}, &report).ok());
    AUREA_CHECK_EQ(report.timelineVersion, kTimelineSectionVersion);
    const Composition* bc = back.timeline().composition(back.timeline().root());
    const Layer* bl = bc ? bc->layer(id) : nullptr;
    AUREA_CHECK(bl != nullptr);
    if (!bl) return;
    AUREA_CHECK(bl->rig == l->rig);
    std::vector<f32> deg;
    rig::sample_angles(*bl, FrameIndex{6}, deg);
    AUREA_CHECK_NEAR(deg[2], 16.75f, 1e-4f);
    AUREA_CHECK_NEAR(deg[1], 0.0f, 1e-6f);
}

// =============================================================================
//  20/12/2026 — criador de OSSOS: raiz que anda, giro parado e ◆, raio de
//  influência, mover a ponta com as de baixo, nomes, camadas presas a um
//  osso 2D (seguem na cadeia de pais) e o arquivo (seção Bones2D).
// =============================================================================

namespace {

/// Ponto (px da camada) levado à composição pela matriz da camada.
Vec2 comp_point(const Composition& comp, const Layer& l, FrameIndex t, Vec2 p) {
    const Mat4 m = layer_world_matrix(comp, l, t);
    return Vec2{m.col[0].x * p.x + m.col[1].x * p.y + m.col[3].x, m.col[0].y * p.x + m.col[1].y * p.y + m.col[3].y};
}

std::vector<f32> bones_of(Engine& e, u64 layer) {
    std::vector<f32> v(e.query_rig_bones(layer, nullptr, 0));
    e.query_rig_bones(layer, v.data(), static_cast<u32>(v.size()));
    return v;
}

f32* bone_row(std::vector<f32>& v, u32 i) { return v.data() + Engine::kRigBonesHeader + i * Engine::kRigBoneFloats; }

} // namespace

AUREA_TEST(Bones2D, RootMoveCarriesTheWholeSkeletonAndStaticAngleCounts) {
    RigData r = arm();
    std::vector<f32> deg{0.0f, 90.0f, 0.0f};
    std::vector<Vec2> move{Vec2{5.0f, -3.0f}, Vec2{}, Vec2{}};
    std::vector<rig::Affine> b;
    std::vector<Vec2> p;
    rig::pose(r, deg, move, b);
    rig::posed_joints(r, b, p);
    AUREA_CHECK_NEAR(p[0].x, 15.0f, 1e-4f);   // a raiz anda
    AUREA_CHECK_NEAR(p[0].y, 47.0f, 1e-4f);
    AUREA_CHECK_NEAR(p[1].x, 15.0f, 1e-3f);   // ombro girou 90°: cotovelo embaixo da raiz
    AUREA_CHECK_NEAR(p[1].y, 137.0f, 1e-3f);
    AUREA_CHECK_NEAR(p[2].y, 227.0f, 1e-3f);
    AUREA_CHECK(rig::posed(deg, move));
    AUREA_CHECK(!rig::posed(std::vector<f32>(3, 0.0f), std::vector<Vec2>(3)));
    // Giro parado (sem chave) na junta; com chave, a trilha manda.
    Layer l;
    l.kind = LayerKind::Image;
    l.rig = arm();
    l.rig.joints[1].angle = 30.0f;
    l.rig.joints[0].move = Vec2{2.0f, 4.0f};
    std::vector<Vec2> m;
    rig::sample_pose(l, 0.0, deg, m);
    AUREA_CHECK_NEAR(deg[1], 30.0f, 1e-6f);
    AUREA_CHECK_NEAR(m[0].x, 2.0f, 1e-6f);
    AUREA_CHECK_NEAR(m[1].x, 0.0f, 1e-6f);   // só a raiz anda
    l.tracks.get_or_create(TrackProperty::RigBone, kInvalidIndex, 1).set(FrameIndex{0}, -10.0f);
    l.tracks.get_or_create(TrackProperty::RigBone, rig::kRootX, 0).set(FrameIndex{0}, 7.0f);
    rig::sample_pose(l, 0.0, deg, m);
    AUREA_CHECK_NEAR(deg[1], -10.0f, 1e-6f);
    AUREA_CHECK_NEAR(m[0].x, 7.0f, 1e-6f);
    AUREA_CHECK_NEAR(m[0].y, 4.0f, 1e-6f);   // y sem chave: o parado
    rig::Affine a;
    AUREA_CHECK(rig::joint_affine(l, 2, 0.0, a));
    AUREA_CHECK(!rig::joint_affine(l, 9, 0.0, a));
    std::vector<u32> tree;
    rig::subtree(l.rig, 1, tree);
    AUREA_CHECK_EQ(tree.size(), static_cast<usize>(2));
}

AUREA_TEST(Bones2D, InfluenceRadiusWidensTheBlendAroundTheJoint) {
    RigData r = arm();
    auto mixed = [&](f32 radius) {
        r.influence = radius;
        rig::SkinMesh m;
        rig::build_skin(r, 200.0f, 100.0f, 32, m);
        u32 n = 0;   // vértices que seguem mais de um osso
        for (usize v = 0; v < m.rest.size(); ++v)
            if (m.weight[v * rig::kMaxInfluences + 1] > 1e-3f) ++n;
        return n;
    };
    const u32 thin = mixed(2.0f), wide = mixed(60.0f), automatic = mixed(0.0f);
    std::printf("    vertices misturados: raio 2 = %u, 60 = %u, auto = %u\n", thin, wide, automatic);
    AUREA_CHECK(wide > thin);
    AUREA_CHECK(automatic > thin && automatic < wide);
    r.influence = 60.0f;
    AUREA_CHECK_NEAR(rig::influence_radius(r, 200.0f, 100.0f), 60.0f, 1e-6f);
    r.influence = 0.0f;
    AUREA_CHECK_NEAR(rig::influence_radius(r, 200.0f, 100.0f), 10.0f, 1e-6f);
}

AUREA_TEST(Bones2D, EngineCreatesChainsRenamesAnglesKeysAndOneUndoPerGesture) {
    RigEngine r;
    Command undo;
    undo.type = CommandType::Undo;
    // Arrastar no vazio: raiz + osso no MESMO desfazer.
    const i32 root = r.e.rig_add_joint(r.layer, -1, 70, 90, false);
    const i32 a = r.e.rig_add_joint(r.layer, root, 72, 90, true);
    AUREA_CHECK(root >= 0 && a >= 0);
    AUREA_CHECK(r.e.rig_move_joint_tree(r.layer, static_cast<u32>(a), 160, 90, true));
    const i32 b = r.e.rig_add_joint(r.layer, a, 250, 90, false);
    AUREA_CHECK(b >= 0);
    std::vector<f32> v = bones_of(r.e, r.layer);
    AUREA_CHECK_EQ(v.size(), static_cast<usize>(Engine::kRigBonesHeader + 3 * Engine::kRigBoneFloats));
    AUREA_CHECK_NEAR(v[1], 3.0f, 1e-6f);
    AUREA_CHECK_NEAR(v[3], 1.0f, 1e-6f);   // raio automático
    AUREA_CHECK_NEAR(v[4], 1.0f, 1e-6f);   // imagem: deforma
    AUREA_CHECK_NEAR(bone_row(v, 0)[1], -1.0f, 1e-6f);
    AUREA_CHECK_NEAR(bone_row(v, 2)[2], 2.0f, 1e-6f);   // nível na árvore
    AUREA_CHECK(r.e.apply_command(undo).ok());           // tira o 3º osso
    AUREA_CHECK(r.e.apply_command(undo).ok());           // tira raiz e 1º osso juntos
    AUREA_CHECK_EQ(r.e.query_rig(r.layer, true, nullptr, 0), 0u);
    Command redo;
    redo.type = CommandType::Redo;
    AUREA_CHECK(r.e.apply_command(redo).ok());
    AUREA_CHECK(r.e.apply_command(redo).ok());
    AUREA_CHECK_EQ(r.e.query_rig(r.layer, true, nullptr, 0), static_cast<u32>(3 * Engine::kRigJointFloats));

    // Mover a ponta do 1º osso na montagem: gira em volta da raiz e a junta de baixo vai junto.
    AUREA_CHECK(r.e.rig_move_joint_tree(r.layer, static_cast<u32>(a), 70, 180, false));
    std::vector<f32> j = r.joints(true);
    AUREA_CHECK_NEAR(j[Engine::kRigJointFloats + 2], 70.0f, 0.05f);
    AUREA_CHECK_NEAR(j[Engine::kRigJointFloats + 3], 180.0f, 0.05f);
    AUREA_CHECK_NEAR(j[2 * Engine::kRigJointFloats + 2], 70.0f, 0.05f);    // girou 90° com o osso
    AUREA_CHECK_NEAR(j[2 * Engine::kRigJointFloats + 3], 270.0f, 0.05f);
    AUREA_CHECK(r.e.apply_command(undo).ok());

    // Nome: limpo e com desfazer.
    AUREA_CHECK(r.e.rig_rename_joint(r.layer, static_cast<u32>(a), "  Braço\n esquerdo "));
    auto names = r.e.rig_joint_names(r.layer);
    AUREA_CHECK_EQ(names.size(), static_cast<usize>(3));
    AUREA_CHECK(names[1] == "Braço  esquerdo");

    // Ângulo sem chave = parado (vale em qualquer quadro); ◆ grava a chave.
    r.seek(10);
    AUREA_CHECK(r.e.rig_set_joint_angle(r.layer, static_cast<u32>(b), 45.0f, false));
    AUREA_CHECK(!r.e.rig_set_joint_angle(r.layer, static_cast<u32>(root), 45.0f, false));   // raiz não gira
    r.seek(0);
    v = bones_of(r.e, r.layer);
    AUREA_CHECK_NEAR(bone_row(v, 2)[3], 45.0f, 1e-4f);
    AUREA_CHECK_NEAR(bone_row(v, 2)[5], 0.0f, 1e-6f);   // não animado
    AUREA_CHECK(r.e.rig_toggle_joint_key(r.layer, static_cast<u32>(b)));   // key em 0 com 45°
    r.seek(20);
    AUREA_CHECK(r.e.rig_set_joint_angle(r.layer, static_cast<u32>(b), -45.0f, false));   // animado: key em 20
    r.seek(10);
    v = bones_of(r.e, r.layer);
    AUREA_CHECK_NEAR(bone_row(v, 2)[5], 1.0f, 1e-6f);
    AUREA_CHECK_NEAR(bone_row(v, 2)[4], 0.0f, 1e-6f);
    AUREA_CHECK(std::fabs(bone_row(v, 2)[3]) < 44.0f);   // interpolado entre +45 e −45
    // Tirar as duas keys: a última deixa o valor parado (nada pula).
    r.seek(0);
    AUREA_CHECK(r.e.rig_toggle_joint_key(r.layer, static_cast<u32>(b)));
    r.seek(20);
    AUREA_CHECK(r.e.rig_toggle_joint_key(r.layer, static_cast<u32>(b)));
    r.seek(5);
    v = bones_of(r.e, r.layer);
    AUREA_CHECK_NEAR(bone_row(v, 2)[3], -45.0f, 1e-4f);
    AUREA_CHECK_NEAR(bone_row(v, 2)[5], 0.0f, 1e-6f);

    // Raiz: deslocamento parado e, no Animar, arrastar a raiz grava key x/y.
    AUREA_CHECK(r.e.rig_set_root_move(r.layer, static_cast<u32>(root), 10.0f, -5.0f, false));
    v = bones_of(r.e, r.layer);
    AUREA_CHECK_NEAR(bone_row(v, 0)[6], 10.0f, 1e-5f);
    AUREA_CHECK_NEAR(bone_row(v, 0)[7], -5.0f, 1e-5f);
    j = r.joints(false);
    std::vector<f32> bind = r.joints(true);
    AUREA_CHECK(std::fabs(j[2] - bind[2]) > 1.0f);   // a raiz posada saiu do lugar
    AUREA_CHECK(r.e.rig_pose_joint(r.layer, static_cast<u32>(root), bind[2], bind[3], false));
    v = bones_of(r.e, r.layer);
    AUREA_CHECK_NEAR(bone_row(v, 0)[8], 1.0f, 1e-6f);   // key no playhead
    AUREA_CHECK_NEAR(bone_row(v, 0)[6], 0.0f, 1e-3f);

    // Raio de influência: régua (um passo) e volta ao automático.
    AUREA_CHECK(r.e.rig_set_influence(r.layer, 33.0f, false));
    AUREA_CHECK(r.e.rig_set_influence(r.layer, 40.0f, true));
    v = bones_of(r.e, r.layer);
    AUREA_CHECK_NEAR(v[2], 40.0f, 1e-5f);
    AUREA_CHECK_NEAR(v[3], 0.0f, 1e-6f);
    AUREA_CHECK(r.e.apply_command(undo).ok());
    v = bones_of(r.e, r.layer);
    AUREA_CHECK_NEAR(v[3], 1.0f, 1e-6f);
}

AUREA_TEST(Bones2D, LayerAttachedToABoneFollowsItsRotationAndTheFile) {
    RigEngine r;
    const i32 root = r.e.rig_add_joint(r.layer, -1, 70, 90);
    const i32 a = r.e.rig_add_joint(r.layer, root, 160, 90);
    AUREA_CHECK(root >= 0 && a >= 0);
    auto shape = r.e.add_shape(0);
    AUREA_CHECK(shape.ok());
    if (!shape.ok()) return;
    Composition* comp = r.e.project()->timeline().composition(r.e.project()->timeline().current());
    const Layer* s = comp->layer(LayerId::unpack(*shape));
    const Layer* img = comp->layer(LayerId::unpack(r.layer));
    AUREA_CHECK(s && img);
    if (!s || !img) return;
    const Vec2 before = comp_point(*comp, *s, FrameIndex{0}, Vec2{0, 0});
    AUREA_CHECK(r.e.set_layer_parent_bone(*shape, r.layer, a).ok());
    AUREA_CHECK_EQ(r.e.layer_parent_bone(*shape), a);
    AUREA_CHECK(!r.e.set_layer_parent_bone(*shape, r.layer, 77).ok());   // junta que não existe
    s = comp->layer(LayerId::unpack(*shape));
    // Na montagem (osso parado) a camada não anda ao ser presa.
    const Vec2 attached = comp_point(*comp, *s, FrameIndex{0}, Vec2{0, 0});
    AUREA_CHECK_NEAR(attached.x, before.x, 0.05f);
    AUREA_CHECK_NEAR(attached.y, before.y, 0.05f);
    AUREA_CHECK_EQ(r.e.rig_attached_layers(r.layer, a).size(), static_cast<usize>(1));
    std::vector<f32> v = bones_of(r.e, r.layer);
    AUREA_CHECK_NEAR(bone_row(v, 1)[10], 1.0f, 1e-6f);
    // Girar o osso 90°: a camada gira em volta da raiz junto com ele.
    AUREA_CHECK(r.e.rig_set_joint_angle(r.layer, static_cast<u32>(a), 90.0f, false));
    s = comp->layer(LayerId::unpack(*shape));
    img = comp->layer(LayerId::unpack(r.layer));
    const std::vector<f32> bind = r.joints(true);
    const Vec2 pivot{bind[2], bind[3]};
    const Vec2 turned = comp_point(*comp, *s, FrameIndex{0}, Vec2{0, 0});
    const Vec2 d0 = attached - pivot, d1 = turned - pivot;
    std::printf("    presa: (%.1f, %.1f) -> (%.1f, %.1f), pivo (%.1f, %.1f)\n", static_cast<double>(attached.x),
                static_cast<double>(attached.y), static_cast<double>(turned.x), static_cast<double>(turned.y),
                static_cast<double>(pivot.x), static_cast<double>(pivot.y));
    AUREA_CHECK_NEAR(d1.length(), d0.length(), 0.1f);
    AUREA_CHECK_NEAR(d0.x * d1.x + d0.y * d1.y, 0.0f, 0.5f);   // 90°
    // Arquivo: nome, giro parado, raio e o vínculo voltam iguais.
    AUREA_CHECK(r.e.rig_rename_joint(r.layer, static_cast<u32>(a), "Braço"));
    AUREA_CHECK(r.e.rig_set_influence(r.layer, 25.0f, false));
    std::vector<u8> bytes;
    AUREA_CHECK(ProjectSerializer::encode(*r.e.project(), SaveOptions{}, bytes).ok());
    Project back;
    LoadReport report;
    AUREA_CHECK(ProjectSerializer::load_bytes(back, bytes.data(), bytes.size(), LoadOptions{}, &report).ok());
    AUREA_CHECK(std::find(report.sectionsRead.begin(), report.sectionsRead.end(), SectionKind::Bones2D) != report.sectionsRead.end());
    const Composition* bc = back.timeline().composition(back.timeline().current());
    const Layer* bl = bc ? bc->layer(LayerId::unpack(r.layer)) : nullptr;
    const Layer* bs = bc ? bc->layer(LayerId::unpack(*shape)) : nullptr;
    AUREA_CHECK(bl && bs);
    if (!bl || !bs) return;
    img = comp->layer(LayerId::unpack(r.layer));
    AUREA_CHECK(bl->rig == img->rig);
    AUREA_CHECK(bl->rig.joints[1].name == "Braço");
    AUREA_CHECK_NEAR(bl->rig.joints[1].angle, 90.0f, 1e-6f);
    AUREA_CHECK_NEAR(bl->rig.influence, 25.0f, 1e-6f);
    AUREA_CHECK_EQ(bs->parentBone, a);
    const Vec2 reopened = comp_point(*bc, *bs, FrameIndex{0}, Vec2{0, 0});
    AUREA_CHECK_NEAR(reopened.x, turned.x, 0.05f);
    AUREA_CHECK_NEAR(reopened.y, turned.y, 0.05f);
    // Apagar a junta: a camada passa para a junta de cima (a raiz).
    AUREA_CHECK(r.e.rig_remove_joint(r.layer, static_cast<u32>(a)));
    AUREA_CHECK_EQ(r.e.layer_parent_bone(*shape), root);
    // Soltar.
    AUREA_CHECK(r.e.set_layer_parent_bone(*shape, r.layer, -1).ok());
    AUREA_CHECK_EQ(r.e.layer_parent_bone(*shape), -1);
}

AUREA_TEST(Bones2D, ShapeAndTextLayersCanHoldASkeleton) {
    RigEngine r;
    auto shape = r.e.add_shape(0);
    AUREA_CHECK(shape.ok());
    if (!shape.ok()) return;
    const i32 root = r.e.rig_add_joint(*shape, -1, 100, 100);
    const i32 tip = r.e.rig_add_joint(*shape, root, 150, 100);
    AUREA_CHECK(root >= 0 && tip >= 0);
    std::vector<f32> v = bones_of(r.e, *shape);
    AUREA_CHECK_NEAR(v[4], 0.0f, 1e-6f);   // forma: esqueleto só para prender camadas
    AUREA_CHECK(r.e.rig_set_joint_angle(*shape, static_cast<u32>(tip), 30.0f, false));
    v = bones_of(r.e, *shape);
    AUREA_CHECK_NEAR(bone_row(v, 1)[3], 30.0f, 1e-5f);
}


#if defined(AUREA_TEST_VULKAN)

#include "VulkanBackend.hpp"

namespace {

bool rig_vulkan_ok() {
    static const int ok = [] {
        vk::Backend b;
        BackendConfig cfg;
        cfg.enableValidation = false;
        const bool r = b.initialize(cfg).ok();
        if (r) b.shutdown();
        return r ? 1 : 0;
    }();
    return ok != 0;
}

f32 rig_half(u16 h) {
    const u32 sign = (h & 0x8000u) << 16, exp = (h >> 10) & 0x1Fu, mant = h & 0x3FFu;
    u32 bits = 0;
    if (exp == 0) {
        if (mant != 0) {
            u32 e = 113, m = mant;
            while (!(m & 0x400u)) { m <<= 1; --e; }
            bits = sign | (e << 23) | ((m & 0x3FFu) << 13);
        } else bits = sign;
    } else if (exp == 31) bits = sign | 0x7F800000u | (mant << 13);
    else bits = sign | ((exp + 112) << 23) | (mant << 13);
    f32 f;
    std::memcpy(&f, &bits, 4);
    return f;
}

} // namespace

AUREA_TEST(RigGpu, PosedRigChangesTheRenderedFrame) {
    if (!rig_vulkan_ok()) {
        std::printf("(sem GPU Vulkan: pulado) ");
        return;
    }
    Engine e;
    EngineConfig ec;
    ec.backend = new vk::Backend();
    ec.backendConfig.enableValidation = false;
    ec.disableAutosave = true;
    ec.workerCount = 2;
    AUREA_CHECK(e.initialize(ec).ok());
    AUREA_CHECK(e.new_project(256, 256, 30.0, nullptr).ok());
    // Imagem 256×256 (encaixe 1:1): faixa vermelha opaca nas linhas 104..151,
    // o resto transparente. px da imagem = px da composição.
    std::vector<u8> rgba(256u * 256u * 4u, 0);
    for (u32 y = 104; y < 152; ++y)
        for (u32 x = 0; x < 256; ++x) { u8* p = &rgba[(static_cast<usize>(y) * 256 + x) * 4]; p[0] = 255; p[3] = 255; }
    auto id = e.import_image(rgba.data(), 256, 256, "barra");
    AUREA_CHECK(id.ok());
    const u64 layer = id.ok() ? *id : 0;
    auto grab = [&] {
        std::vector<u8> px;
        u32 w = 0, h = 0;
        AUREA_CHECK(e.capture_frame_rgba(256, px, w, h).ok());
        AUREA_CHECK(w == 256 && h == 256);
        return px;
    };
    auto red = [](const std::vector<u8>& px, u32 x, u32 y) { const u8* p = &px[(static_cast<usize>(y) * 256 + x) * 4]; return p[0] > 128 && p[1] < 60; };
    auto red_below = [&](const std::vector<u8>& px) {
        u32 n = 0;
        for (u32 y = 170; y < 256; ++y)
            for (u32 x = 0; x < 256; ++x) n += red(px, x, y) ? 1u : 0u;
        return n;
    };
    const i32 a = e.rig_add_joint(layer, -1, 24, 128);
    const i32 b = e.rig_add_joint(layer, a, 128, 128);
    const i32 c = e.rig_add_joint(layer, b, 232, 128);
    AUREA_CHECK(a >= 0 && b >= 0 && c >= 0);
    const std::vector<u8> bind = grab();   // montagem: igual à imagem
    AUREA_CHECK(red(bind, 228, 128));
    AUREA_CHECK_EQ(red_below(bind), 0u);
    // Puxa a mão para baixo (IK): o antebraço desce.
    AUREA_CHECK(e.rig_pose_joint(layer, static_cast<u32>(c), 128, 232, false));
    const std::vector<u8> posedPx = grab();
    u32 changed = 0;
    for (usize i = 0; i < posedPx.size(); i += 4) changed += posedPx[i] != bind[i] ? 1u : 0u;
    const u32 below = red_below(posedPx);
    std::printf("    %u pixels mudaram; %u pixels vermelhos abaixo de y=170\n", changed, below);
    AUREA_CHECK(!red(posedPx, 228, 128));
    AUREA_CHECK(below > 300u);
    AUREA_CHECK(changed > 2000u);
    // Montagem aberta: o PREVIEW volta a mostrar a imagem sem deformação. A
    // captura (capture_frame_rgba) segue o contrato do export — que sempre
    // mostra a pose —, então a montagem é lida de um quadro de prévia.
    auto grab_preview = [&] {
        std::vector<u8> px(256u * 256u * 4u, 0);
        TextureDesc d;
        d.width = d.height = 256;
        d.format = SurfaceFormat::RGBA16F;
        d.renderTarget = true;
        d.sampled = true;
        d.transferSrc = true;
        auto t = e.gpu()->create_texture(d);
        AUREA_CHECK(t.ok());
        if (!t.ok()) return px;
        std::vector<u16> half(px.size());
        AUREA_CHECK(e.render_offscreen(*t, 256, 256, true).ok());
        AUREA_CHECK(e.gpu()->read_texture(*t, half.data(), 256 * 8).ok());
        e.gpu()->destroy_texture(*t);
        auto enc = [](f32 v) {
            v = std::clamp(v, 0.0f, 1.0f);
            return static_cast<u8>(std::lround((v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f) * 255.0f));
        };
        for (usize i = 0; i < px.size(); i += 4) {
            const f32 a = rig_half(half[i + 3]);
            const f32 inv = a > 1e-5f ? 1.0f / a : 0.0f;   // pré-multiplicado
            for (usize c = 0; c < 3; ++c) px[i + c] = enc(rig_half(half[i + c]) * inv);
            px[i + 3] = static_cast<u8>(std::lround(std::clamp(a, 0.0f, 1.0f) * 255.0f));
        }
        return px;
    };
    e.set_rig_setup_layer(layer);
    const std::vector<u8> setup = grab_preview();
    AUREA_CHECK(red(setup, 228, 128));
    AUREA_CHECK_EQ(red_below(setup), 0u);
    e.set_rig_setup_layer(0);
    e.shutdown();
}

#endif
