// =============================================================================
//  Aurea / tests / test_puppet_rig.cpp
//
//  1.1.6 — rig do Fantoche: balanço (física das cadeias), tipos de pino
//  (goma, dobra, sobreposição), parâmetros do rig e a seção PuppetRig.
//
//  Com AUREA_RIG_PREVIEW_DIR definido, `PuppetRig.PreviewFrames` grava uma
//  sequência PPM do balanço (rasterizada na CPU) para virar GIF.
// =============================================================================
#include "TestFramework.hpp"
#include "aurea/Engine.hpp"
#include "aurea/effects/Puppet.hpp"
#include "aurea/project/Project.hpp"
#include "aurea/project/Serialization.hpp"
#include "aurea/timeline/Layer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using namespace aurea;

namespace {

/// Cadeia vertical de 4 pinos (raiz em cima) numa camada que anda em x.
struct SwayScene {
    i64 moveStart = 10, moveEnd = 16;
    f32 distance = 200.0f;
    f32 rotateDeg = 0.0f;
    bool oscillate = false;
};

void sample_scene(void* user, i64 frame, puppet::SwayFrame& out) {
    const SwayScene& s = *static_cast<const SwayScene*>(user);
    f32 x = 0.0f, rot = 0.0f;
    if (s.oscillate) {
        x = s.distance * std::sin(static_cast<f32>(frame) * 0.12f);
    } else {
        const f32 k = std::clamp(static_cast<f32>(frame - s.moveStart) / static_cast<f32>(s.moveEnd - s.moveStart), 0.0f, 1.0f);
        x = s.distance * k;
        rot = s.rotateDeg * k * kDeg2Rad;
    }
    const f32 c = std::cos(rot), sn = std::sin(rot);
    out.m[0] = c; out.m[1] = sn; out.m[2] = -sn; out.m[3] = c; out.m[4] = x; out.m[5] = 0.0f;
    for (u32 i = 0; i < puppet::kMaxPins; ++i) out.pins[i] = Vec2{};
    for (u32 i = 0; i < 4; ++i) out.pins[i] = Vec2{100.0f, 100.0f * static_cast<f32>(i)};
}

puppet::SwayChain chain4(bool lockRoot = true, f32 wind = 0.0f, u32 seed = 1, bool autoSway = false) {
    puppet::SwayChain c;
    c.count = 4;
    for (u32 i = 0; i < 4; ++i) c.pins[i] = i;
    c.p = puppet::sway_preset(puppet::kPresetMedium);
    c.p.wave = 0.0f;
    c.p.randomness = 0.0f;
    c.p.wind = wind;
    c.p.seed = seed;
    c.p.autoSway = autoSway;
    c.p.lockRoot = lockRoot;
    if (wind != 0.0f) c.p.randomness = 50.0f;
    return c;
}

std::array<Vec2, puppet::kMaxPins> offsets_at(const std::vector<puppet::SwayChain>& chains, SwayScene& scene, f64 t,
                                               u64 hash = 1) {
    std::array<Vec2, puppet::kMaxPins> out{};
    puppet::sway_offsets(chains, &sample_scene, &scene, 0, t, 30.0, hash, out.data());
    return out;
}

f32 dist(Vec2 a, Vec2 b) { return (a - b).length(); }

struct RigFixture {
    Engine engine;
    u64 layer = 0;
    u32 effect = 0;
    Composition* comp = nullptr;
    bool ok = false;

    RigFixture() {
        EngineConfig config;
        config.workerCount = 1;
        config.disableAutosave = true;
        if (!engine.initialize(config).ok() || !engine.new_project(200, 200, 30, "Rig").ok()) return;
        const std::vector<u8> image(100 * 100 * 4, 255);
        const auto imported = engine.import_image(image.data(), 100, 100, "Rig");
        if (!imported.ok()) return;
        layer = *imported;
        comp = engine.project()->timeline().composition(engine.project()->timeline().current());
        Layer* l = comp->layer(LayerId::unpack(layer));
        l->end = FrameIndex{l->start.value + 90};
        Command add;
        add.type = CommandType::EffectAdd;
        add.effect_add.layer = LayerId::unpack(layer);
        add.effect_add.effectType = effect_type_id(puppet::kPuppetKey);
        add.effect_add.index = kInvalidIndex;
        if (!engine.apply_command(add).ok()) return;
        l = comp->layer(LayerId::unpack(layer));
        if (l->effects.empty()) return;
        effect = l->effects.front().id;
        ok = l->effects.front().params.size() == puppet::kParamCount;
    }
    void seek(i64 frame) {
        Command s;
        s.type = CommandType::PlaybackSeek;
        s.seek.time = tick_at(FrameIndex{frame}, 30.0);
        (void)engine.apply_command(s);
    }
    /// Posição (u, v) do pino `pin` no palco agora.
    Vec2 pin(u32 pin) {
        std::vector<f32> out(puppet::kMaxPins * Engine::kPuppetPinFloats);
        const u32 n = engine.query_puppet(layer, effect, out.data(), static_cast<u32>(out.size()));
        for (u32 k = 0; k * Engine::kPuppetPinFloats < n; ++k)
            if (static_cast<u32>(out[k * Engine::kPuppetPinFloats]) == pin)
                return Vec2{out[k * Engine::kPuppetPinFloats + 1], out[k * Engine::kPuppetPinFloats + 2]};
        return Vec2{-1.0f, -1.0f};
    }
    i32 edit(u32 op, i32 a, i32 b, std::initializer_list<f32> values, bool autoKey = false) {
        std::vector<f32> v(values);
        return engine.puppet_rig_edit(layer, effect, op, a, b, v.data(), static_cast<u32>(v.size()), autoKey, false);
    }
    const EffectInstance& fx() { return comp->layer(LayerId::unpack(layer))->effects.front(); }
};

} // namespace

// --- Balanço -------------------------------------------------------------------

AUREA_TEST(PuppetRig, ChainTipLagsThenSettles) {
    puppet::sway_cache_clear();
    SwayScene scene;
    const std::vector<puppet::SwayChain> chains{chain4()};
    // Parada antes do movimento: nada balança (a gravidade é relativa ao desenho).
    const auto still = offsets_at(chains, scene, 8.0);
    AUREA_CHECK(still[3].length() < 0.05f);
    // No meio do movimento para a direita, a ponta fica para trás.
    const auto moving = offsets_at(chains, scene, 14.0);
    std::printf("    ponta no meio do movimento: %.2f px (x)\n", moving[3].x);
    AUREA_CHECK(moving[3].x < -3.0f);
    AUREA_CHECK(std::fabs(moving[3].x) > std::fabs(moving[1].x));   // a ponta atrasa mais que o meio
    // Depois de parar, passa do ponto (balança) e assenta.
    f32 overshoot = 0.0f;
    for (i64 f = 16; f < 60; ++f) overshoot = std::max(overshoot, offsets_at(chains, scene, static_cast<f64>(f))[3].x);
    std::printf("    passou do ponto: %.2f px; aos 8 s: %.4f px\n", overshoot, offsets_at(chains, scene, 240.0)[3].length());
    AUREA_CHECK(overshoot > 1.0f);
    AUREA_CHECK(offsets_at(chains, scene, 240.0)[3].length() < 0.5f);
}

AUREA_TEST(PuppetRig, DeterministicRegardlessOfScrubOrder) {
    SwayScene scene;
    scene.oscillate = true;
    scene.distance = 120.0f;
    const std::vector<puppet::SwayChain> chains{chain4(true, 40.0f, 3, true)};
    puppet::sway_cache_clear();
    std::vector<std::array<Vec2, puppet::kMaxPins>> forward;
    for (i64 f = 0; f <= 60; ++f) forward.push_back(offsets_at(chains, scene, static_cast<f64>(f)));
    const auto midForward = offsets_at(chains, scene, 37.5);

    // Do zero, fora de ordem; e de novo com o cache já cheio, de trás para a frente.
    puppet::sway_cache_clear();
    const i64 order[] = {60, 5, 33, 12, 59, 0, 47, 21, 34};
    bool same = true;
    for (i64 f : order) {
        const auto o = offsets_at(chains, scene, static_cast<f64>(f));
        for (u32 i = 0; i < 4; ++i) same &= o[i].x == forward[f][i].x && o[i].y == forward[f][i].y;
    }
    for (i64 f = 60; f >= 0; --f) {
        const auto o = offsets_at(chains, scene, static_cast<f64>(f));
        for (u32 i = 0; i < 4; ++i) same &= o[i].x == forward[f][i].x && o[i].y == forward[f][i].y;
    }
    AUREA_CHECK_MSG(same, "o balanço mudou com a ordem do scrub");
    puppet::sway_cache_clear();
    const auto midScrub = offsets_at(chains, scene, 37.5);
    AUREA_CHECK(midScrub[3].x == midForward[3].x && midScrub[3].y == midForward[3].y);
    // Cache de outra entrada (hash diferente) e do zero: o mesmo resultado.
    const auto other = offsets_at(chains, scene, 44.0, 999);
    AUREA_CHECK(other[3].x == forward[44][3].x && other[3].y == forward[44][3].y);
    // Voltar no tempo não resimula do início.
    const u64 before = puppet::sway_steps_simulated();
    (void)offsets_at(chains, scene, 20.0);
    AUREA_CHECK_EQ(puppet::sway_steps_simulated(), before);
}

AUREA_TEST(PuppetRig, SeedChangesTheWindPattern) {
    puppet::sway_cache_clear();
    SwayScene scene;
    scene.distance = 0.0f;
    const std::vector<puppet::SwayChain> a{chain4(true, 60.0f, 1)}, b{chain4(true, 60.0f, 2)}, a2{chain4(true, 60.0f, 1)};
    f32 diff = 0.0f, same = 0.0f, swing = 0.0f;
    for (i64 f = 30; f < 120; ++f) {
        const auto oa = offsets_at(a, scene, static_cast<f64>(f), 11);
        const auto ob = offsets_at(b, scene, static_cast<f64>(f), 12);
        const auto oa2 = offsets_at(a2, scene, static_cast<f64>(f), 13);
        diff = std::max(diff, dist(oa[3], ob[3]));
        same = std::max(same, dist(oa[3], oa2[3]));
        swing = std::max(swing, oa[3].length());
    }
    std::printf("    vento: ponta até %.2f px; sementes 1 x 2 diferem %.2f px\n", swing, diff);
    AUREA_CHECK(swing > 2.0f);
    AUREA_CHECK(diff > 0.5f);
    AUREA_CHECK(same == 0.0f);
}

AUREA_TEST(PuppetRig, LockRootKeepsTheRootFixed) {
    puppet::sway_cache_clear();
    SwayScene scene;
    scene.rotateDeg = 40.0f;
    const std::vector<puppet::SwayChain> locked{chain4(true, 30.0f)}, loose{chain4(false, 30.0f)};
    f32 lockedRoot = 0.0f, looseRoot = 0.0f;
    for (i64 f = 0; f < 40; ++f) {
        lockedRoot = std::max(lockedRoot, offsets_at(locked, scene, static_cast<f64>(f), 21)[0].length());
        looseRoot = std::max(looseRoot, offsets_at(loose, scene, static_cast<f64>(f), 22)[0].length());
    }
    std::printf("    raiz travada: %.4f px; solta: %.2f px\n", lockedRoot, looseRoot);
    AUREA_CHECK(lockedRoot == 0.0f);
    AUREA_CHECK(looseRoot > 0.2f);
}

// --- Tipos de pino --------------------------------------------------------------

AUREA_TEST(PuppetRig, BendRotatesAroundAndPositionPinsStayExact) {
    puppet::Mesh mesh;
    puppet::build_mesh(200.0f, 200.0f, 400, 0.0f, mesh);
    std::vector<puppet::Pin> pins(3);
    pins[0].rest = pins[0].pos = Vec2{30.0f, 30.0f};
    pins[1].rest = pins[1].pos = Vec2{170.0f, 30.0f};
    pins[2].rest = pins[2].pos = Vec2{100.0f, 170.0f};
    pins[2].type = puppet::kPinBend;
    pins[2].angle = 35.0f * kDeg2Rad;
    pins[2].radius = 90.0f;
    std::vector<Vec2> out;
    puppet::deform(mesh, pins, 0.0f, out);
    f32 nearMove = 0.0f, pinErr = 0.0f;
    for (usize i = 0; i < out.size(); ++i) {
        if (dist(mesh.rest[i], pins[2].rest) < 40.0f) nearMove = std::max(nearMove, dist(out[i], mesh.rest[i]));
        for (u32 p = 0; p < 2; ++p)
            if (dist(mesh.rest[i], pins[p].rest) < 0.5f) pinErr = std::max(pinErr, dist(out[i], pins[p].pos));
    }
    std::printf("    dobra: vizinhança andou %.2f px; pinos de posição erram %.4f px\n", nearMove, pinErr);
    AUREA_CHECK(nearMove > 2.0f);
    AUREA_CHECK(pinErr < 0.5f);

    // Goma: a região engomada deforma menos ao puxar um pino.
    std::vector<puppet::Pin> pull(2);
    pull[0].rest = pull[0].pos = Vec2{20.0f, 100.0f};
    pull[1].rest = Vec2{180.0f, 100.0f};
    pull[1].pos = Vec2{180.0f, 160.0f};
    std::vector<Vec2> soft, starched;
    puppet::deform(mesh, pull, 0.0f, soft);
    pull.push_back(puppet::Pin{});
    pull[2].rest = pull[2].pos = Vec2{100.0f, 100.0f};
    pull[2].type = puppet::kPinStarch;
    pull[2].amount = 1.0f;
    pull[2].radius = 60.0f;
    puppet::deform(mesh, pull, 0.0f, starched);
    // Distorção na região engomada: quanto as arestas perto do centro esticam.
    auto stretch = [&](const std::vector<Vec2>& d) {
        f32 worst = 0.0f;
        for (usize t = 0; t + 2 < mesh.tris.size(); t += 3)
            for (u32 k = 0; k < 3; ++k) {
                const u32 i = mesh.tris[t + k], j = mesh.tris[t + (k + 1) % 3];
                if (dist(mesh.rest[i], Vec2{100.0f, 100.0f}) > 40.0f) continue;
                const f32 r = dist(mesh.rest[i], mesh.rest[j]);
                if (r > 1e-3f) worst = std::max(worst, std::fabs(dist(d[i], d[j]) / r - 1.0f));
            }
        return worst;
    };
    std::printf("    goma: estica %.3f (sem) x %.3f (com)\n", stretch(soft), stretch(starched));
    AUREA_CHECK(stretch(starched) < stretch(soft));
    bool changed = false;
    for (usize i = 0; i < soft.size(); ++i) changed |= dist(soft[i], starched[i]) > 0.05f;
    AUREA_CHECK(changed);
}

AUREA_TEST(PuppetRig, ChildChainRidesOnItsParent) {
    // Caule 0..2 e folha 2..4 (raiz da folha = pino do meio do caule). A camada
    // anda de lado: o pino 2 balança no caule e a folha vai junto com ele.
    struct Ctx { Vec2 pins[5]; } ctx{{{0, 200}, {0, 100}, {0, 0}, {40, -10}, {80, -30}}};
    struct Sampler {
        static void fn(void* user, i64 frame, puppet::SwayFrame& out) {
            const Ctx& c = *static_cast<const Ctx*>(user);
            const f32 x = frame < 10 ? 0.0f : frame < 20 ? static_cast<f32>(frame - 10) * 20.0f : 200.0f;
            out.m[0] = 1; out.m[1] = 0; out.m[2] = 0; out.m[3] = 1; out.m[4] = x; out.m[5] = 0;
            for (u32 i = 0; i < puppet::kMaxPins; ++i) out.pins[i] = i < 5 ? c.pins[i] : Vec2{};
        }
    };
    std::vector<puppet::SwayChain> chains(2);
    chains[0].count = 3;
    for (u32 i = 0; i < 3; ++i) chains[0].pins[i] = i;
    chains[0].p.wave = 0; chains[0].p.randomness = 0; chains[0].p.autoSway = false;
    chains[1].count = 3;
    chains[1].pins[0] = 2; chains[1].pins[1] = 3; chains[1].pins[2] = 4;
    chains[1].p = chains[0].p;
    chains[1].p.stiffness = 100.0f;   // folha dura: anda quase só com o galho
    puppet::sway_cache_clear();
    Vec2 off[puppet::kMaxPins];
    puppet::sway_offsets(chains, &Sampler::fn, &ctx, 0, 20.0, 30.0, 501, off);
    std::printf("    galho: %.2f px; folha: %.2f / %.2f px\n", off[2].x, off[3].x, off[4].x);
    AUREA_CHECK(std::fabs(off[2].x) > 5.0f);
    // A folha acompanha o pino do galho (mesmo lado, mesma ordem de grandeza).
    AUREA_CHECK(off[3].x * off[2].x > 0.0f);
    AUREA_CHECK(std::fabs(off[3].x - off[2].x) < 0.5f * std::fabs(off[2].x));
    // Sem a hierarquia (folha solta com raiz fixa) a ponta não teria o desvio do galho.
    std::vector<puppet::SwayChain> loose = chains;
    loose[1].pins[0] = 5;   // raiz num pino fora das cadeias, parado
    puppet::sway_cache_clear();
    Vec2 off2[puppet::kMaxPins];
    puppet::sway_offsets(loose, &Sampler::fn, &ctx, 0, 20.0, 30.0, 502, off2);
    AUREA_CHECK(std::fabs(off2[3].x) < std::fabs(off[3].x));
}

AUREA_TEST(PuppetRig, OverlapDrawsTheFrontLast) {
    puppet::Mesh mesh;
    puppet::build_mesh(200.0f, 200.0f, 200, 0.0f, mesh);
    std::vector<puppet::Pin> pins(1);
    std::vector<u32> order;
    puppet::draw_order(mesh, pins, order);
    AUREA_CHECK(order.empty());   // sem sobreposição: a ordem da malha (e o passe sem mistura)
    pins[0].rest = pins[0].pos = Vec2{150.0f, 150.0f};
    pins[0].type = puppet::kPinOverlap;
    pins[0].amount = 1.0f;
    pins[0].radius = 50.0f;
    puppet::draw_order(mesh, pins, order);
    AUREA_CHECK_EQ(order.size(), mesh.tris.size() / 3);
    if (order.empty()) return;
    const u32 last = order.back();
    const Vec2 c = (mesh.rest[mesh.tris[last * 3]] + mesh.rest[mesh.tris[last * 3 + 1]] + mesh.rest[mesh.tris[last * 3 + 2]]) / 3.0f;
    AUREA_CHECK(dist(c, pins[0].rest) < 50.0f);
}

// --- Parâmetros e projeto -------------------------------------------------------

AUREA_TEST(PuppetRig, ParameterSliderInterpolatesKeyedPoses) {
    RigFixture f;
    AUREA_CHECK(f.ok);
    if (!f.ok) return;
    AUREA_CHECK_EQ(f.engine.puppet_add_pin(f.layer, f.effect, 0.3f, 0.3f), 0);
    AUREA_CHECK_EQ(f.engine.puppet_add_pin(f.layer, f.effect, 0.7f, 0.7f), 1);
    const Vec2 base = f.pin(0);
    // Pose no zero não grava (−3); parâmetro −1..1.
    const i32 p = f.edit(Engine::kPuppetRigAddParam, 0, 1, {});
    AUREA_CHECK_EQ(p, 0);
    AUREA_CHECK_EQ(f.edit(Engine::kPuppetRigPoseMovePin, p, 0, {base.x + 0.1f, base.y}), -3);
    AUREA_CHECK_EQ(f.edit(Engine::kPuppetRigSetParamValue, p, 0, {1.0f}), 0);
    AUREA_CHECK_EQ(f.edit(Engine::kPuppetRigPoseMovePin, p, 0, {base.x + 0.1f, base.y}), 0);
    AUREA_CHECK_NEAR(f.pin(0).x, base.x + 0.1f, 1e-5);
    AUREA_CHECK_EQ(f.edit(Engine::kPuppetRigSetParamValue, p, 0, {0.5f}), 0);
    AUREA_CHECK_NEAR(f.pin(0).x, base.x + 0.05f, 1e-5);
    AUREA_CHECK_NEAR(f.pin(1).x, 0.7f, 1e-5);   // pino fora da pose não anda
    // Lado −1: pose própria.
    AUREA_CHECK_EQ(f.edit(Engine::kPuppetRigSetParamValue, p, 0, {-1.0f}), 0);
    AUREA_CHECK_NEAR(f.pin(0).x, base.x, 1e-5);
    AUREA_CHECK_EQ(f.edit(Engine::kPuppetRigPoseMovePin, p, 0, {base.x - 0.2f, base.y + 0.1f}), 0);
    AUREA_CHECK_EQ(f.edit(Engine::kPuppetRigSetParamValue, p, 0, {-0.5f}), 0);
    AUREA_CHECK_NEAR(f.pin(0).x, base.x - 0.1f, 1e-5);
    AUREA_CHECK_NEAR(f.pin(0).y, base.y + 0.05f, 1e-5);
    // Arrastar o pino com o parâmetro ligado move a base (o pino fica sob o dedo).
    AUREA_CHECK(f.engine.puppet_move_pin(f.layer, f.effect, 0, 0.2f, 0.2f, false, false));
    AUREA_CHECK_NEAR(f.pin(0).x, 0.2f, 1e-5);
    AUREA_CHECK_EQ(f.edit(Engine::kPuppetRigSetParamValue, p, 0, {0.0f}), 0);
    AUREA_CHECK_NEAR(f.pin(0).x, 0.3f, 1e-5);

    // Animado com keys: 0 no quadro 0, 1 no quadro 30; no meio, entre as poses.
    f.seek(0);
    AUREA_CHECK_EQ(f.edit(Engine::kPuppetRigSetParamValue, p, 0, {0.0f}, true), 0);
    f.seek(30);
    AUREA_CHECK_EQ(f.edit(Engine::kPuppetRigSetParamValue, p, 0, {1.0f}, true), 0);
    f.seek(15);
    std::vector<f32> rig(f.engine.query_puppet_rig(f.layer, f.effect, nullptr, 0));
    AUREA_CHECK(!rig.empty());
    if (rig.empty()) return;
    (void)f.engine.query_puppet_rig(f.layer, f.effect, rig.data(), static_cast<u32>(rig.size()));
    const u32 paramRow = Engine::kPuppetRigHeader + 2 * Engine::kPuppetRigPinFloats + puppet::kMaxChains * Engine::kPuppetRigChainFloats;
    const f32 mid = rig[paramRow + 2];
    std::printf("    parâmetro no quadro 15: %.3f\n", mid);
    AUREA_CHECK(rig[paramRow] == 1.0f && rig[paramRow + 4] == 1.0f);
    AUREA_CHECK(mid > 0.05f && mid < 0.95f);
    AUREA_CHECK_NEAR(f.pin(0).x, 0.3f + 0.1f * mid, 1e-4);

    // Desfazer volta o passo do parâmetro; o nome se troca e se mantém.
    AUREA_CHECK(f.engine.puppet_rig_rename(f.layer, f.effect, 0, "Sorriso"));
    AUREA_CHECK_EQ(f.engine.puppet_rig_names(f.layer, f.effect).front(), std::string("Sorriso"));
}

AUREA_TEST(PuppetRig, ChainsAndPosesSurviveSaveAndOpen) {
    RigFixture f;
    AUREA_CHECK(f.ok);
    if (!f.ok) return;
    for (u32 i = 0; i < 20; ++i)   // passa dos 16 pinos antigos: o banco novo
        AUREA_CHECK_EQ(f.engine.puppet_add_pin(f.layer, f.effect, 0.1f + 0.04f * static_cast<f32>(i), 0.5f), static_cast<i32>(i));
    AUREA_CHECK_EQ(f.edit(Engine::kPuppetRigAddChain, 0, 0, {17.0f, 18.0f, 19.0f, 3.0f}), 0);
    AUREA_CHECK_EQ(f.edit(Engine::kPuppetRigApplyPreset, 0, puppet::kPresetHeavy, {}), 0);
    AUREA_CHECK_EQ(f.edit(Engine::kPuppetRigSetChainField, 0, puppet::kChainWind, {45.0f}), 0);
    AUREA_CHECK_EQ(f.edit(Engine::kPuppetRigSetPinType, 5, 0, {static_cast<f32>(puppet::kPinBend)}), static_cast<i32>(puppet::kPinBend));
    AUREA_CHECK_EQ(f.edit(Engine::kPuppetRigSetPinAngle, 5, -1, {25.0f}), 0);
    const i32 p = f.edit(Engine::kPuppetRigAddParam, 0, 1, {});
    AUREA_CHECK_EQ(f.edit(Engine::kPuppetRigSetParamValue, p, 0, {1.0f}), 0);
    AUREA_CHECK_EQ(f.edit(Engine::kPuppetRigPoseMovePin, p, 2, {0.3f, 0.2f}), 0);
    AUREA_CHECK_EQ(f.edit(Engine::kPuppetRigSetPinAngle, 5, p, {40.0f}), 0);
    AUREA_CHECK(f.engine.puppet_rig_rename(f.layer, f.effect, static_cast<u32>(p), "Cabeça"));

    std::vector<puppet::SwayChain> chains;
    puppet::chains_of(f.fx(), chains);
    AUREA_CHECK_EQ(chains.size(), 1u);
    if (chains.size() == 1) {
        AUREA_CHECK_EQ(chains[0].count, 4u);
        AUREA_CHECK_EQ(chains[0].pins[0], 17u);
        AUREA_CHECK_EQ(chains[0].pins[3], 3u);
        AUREA_CHECK_NEAR(chains[0].p.wind, 45.0f, 1e-5);
        AUREA_CHECK_NEAR(chains[0].p.stiffness, puppet::sway_preset(puppet::kPresetHeavy).stiffness, 1e-5);
    }

    std::vector<u8> bytes;
    AUREA_CHECK(ProjectSerializer::encode(*f.engine.project(), SaveOptions{}, bytes).ok());
    Project back;
    AUREA_CHECK(ProjectSerializer::load_bytes(back, bytes.data(), bytes.size(), LoadOptions{}, nullptr).ok());
    const EffectInstance* loaded = nullptr;
    back.timeline().for_each_composition([&](CompositionId, Composition& c) {
        for (u32 i = 0; i < c.order().size(); ++i)
            if (const Layer* l = c.layer(c.order().at(i)))
                for (const EffectInstance& e : l->effects) if (e.id == f.effect && !e.puppetRig.empty()) loaded = &e;
    });
    AUREA_CHECK(loaded != nullptr);
    if (!loaded) return;
    AUREA_CHECK(loaded->puppetRig == f.fx().puppetRig);
    AUREA_CHECK_EQ(loaded->puppetRig.front().name, std::string("Cabeça"));
    AUREA_CHECK_EQ(loaded->params.size(), f.fx().params.size());
    bool params = loaded->params.size() == f.fx().params.size();
    for (usize i = 0; params && i < loaded->params.size(); ++i)
        for (u32 c = 0; c < 4; ++c) params &= loaded->params[i].constant.v[c] == f.fx().params[i].constant.v[c];
    AUREA_CHECK_MSG(params, "parâmetros do rig mudaram ao reabrir");

    // Apagar um pino o tira da cadeia e das poses.
    AUREA_CHECK(f.engine.puppet_remove_pin(f.layer, f.effect, 18));
    puppet::chains_of(f.fx(), chains);
    AUREA_CHECK(chains.size() == 1 && chains[0].count == 3);
}

AUREA_TEST(PuppetRig, OldProjectsOpenWithLegacyParams) {
    // Fantoche gravado antes da 1.1.6: 75 parâmetros, sem a seção PuppetRig.
    RigFixture f;
    AUREA_CHECK(f.ok);
    if (!f.ok) return;
    AUREA_CHECK_EQ(f.engine.puppet_add_pin(f.layer, f.effect, 0.4f, 0.4f), 0);
    Layer* l = f.comp->layer(LayerId::unpack(f.layer));
    l->effects.front().params.resize(puppet::kLegacyParamCount);
    std::vector<u8> bytes;
    AUREA_CHECK(ProjectSerializer::encode(*f.engine.project(), SaveOptions{}, bytes).ok());
    Project back;
    AUREA_CHECK(ProjectSerializer::load_bytes(back, bytes.data(), bytes.size(), LoadOptions{}, nullptr).ok());
    // O leitor aceita; o motor completa com os padrões ao abrir (sem balanço,
    // sem tipo: posição), e o Fantoche sem nada novo segue identidade.
    std::vector<puppet::SwayChain> chains;
    EffectInstance padded = l->effects.front();
    padded.params.resize(puppet::kParamCount);
    puppet::chains_of(padded, chains);
    AUREA_CHECK(chains.empty());
}

// --- Prévia (fora do repositório) -----------------------------------------------

AUREA_TEST(PuppetRig, PreviewFrames) {
    const char* dir = std::getenv("AUREA_RIG_PREVIEW_DIR");
    if (!dir || !*dir) return;
    // Uma "planta": caule e duas folhas num quadro 160×240; a camada vai e
    // volta e venta. Cadeias: caule (5 pinos) e as folhas, presas em pinos do
    // caule (a folha segue o balanço do galho).
    const u32 W = 160, H = 240, CW = 480, CH = 300;
    std::vector<f32> cover(W * H, 0.0f);
    std::vector<u8> rgb(W * H * 3, 0);
    auto paint = [&](f32 x, f32 y, f32 r, u8 cr, u8 cg, u8 cb) {
        for (i32 yy = static_cast<i32>(y - r); yy <= static_cast<i32>(y + r); ++yy)
            for (i32 xx = static_cast<i32>(x - r); xx <= static_cast<i32>(x + r); ++xx) {
                if (xx < 0 || yy < 0 || xx >= static_cast<i32>(W) || yy >= static_cast<i32>(H)) continue;
                if ((xx - x) * (xx - x) + (yy - y) * (yy - y) > r * r) continue;
                const u32 k = static_cast<u32>(yy) * W + static_cast<u32>(xx);
                cover[k] = 1.0f;
                rgb[k * 3] = cr; rgb[k * 3 + 1] = cg; rgb[k * 3 + 2] = cb;
            }
    };
    for (f32 y = 20.0f; y < 236.0f; y += 1.0f) paint(80.0f + 6.0f * std::sin(y * 0.03f), y, 7.0f, 70, 150, 60);
    for (f32 t = 0.0f; t < 1.0f; t += 0.01f) {
        paint(80.0f + 60.0f * t, 120.0f - 30.0f * t * t, 12.0f * (1.0f - t) + 3.0f, 60, 190, 80);
        paint(80.0f - 55.0f * t, 70.0f - 25.0f * t * t, 10.0f * (1.0f - t) + 3.0f, 90, 200, 90);
    }
    for (f32 y = 8.0f; y < 30.0f; y += 1.0f) paint(80.0f, y, 14.0f - 0.3f * (y - 8.0f), 240, 120, 150);   // flor
    f32 rows[puppet::kOutline];
    puppet::outline_rows(cover.data(), W, H, 0.5f, rows);
    std::vector<u8> cells;
    const bool outlined = puppet::outline_cells(rows, cells);
    puppet::Mesh mesh;
    puppet::build_mesh(static_cast<f32>(W), static_cast<f32>(H), 500, 3.0f, mesh, outlined ? cells.data() : nullptr,
                       outlined ? puppet::kOutline : 0u, outlined ? puppet::kOutline : 0u);

    // Pinos: caule 0..4 (base → flor), folha da direita 5..6 (raiz = 2),
    // folha da esquerda 7..8 (raiz = 3).
    constexpr u32 kPins = 9;
    const Vec2 all[kPins] = {{80, 232}, {80, 175}, {80, 120}, {80, 70}, {80, 22},
                             {110, 112}, {138, 92}, {54, 64}, {28, 47}};
    struct Ctx { Vec2 pins[kPins]; } ctx{};
    for (u32 i = 0; i < kPins; ++i) ctx.pins[i] = all[i];
    struct Sampler {
        static void fn(void* user, i64 frame, puppet::SwayFrame& out) {
            const Ctx& c = *static_cast<const Ctx*>(user);
            const f32 t = static_cast<f32>(frame) / 30.0f;
            const f32 x = 160.0f + 120.0f * std::sin(t * 2.2f) * (t < 3.0f ? 1.0f : 0.0f);
            out.m[0] = 1; out.m[1] = 0; out.m[2] = 0; out.m[3] = 1; out.m[4] = x; out.m[5] = 40.0f;
            for (u32 i = 0; i < puppet::kMaxPins; ++i) out.pins[i] = i < kPins ? c.pins[i] : Vec2{};
        }
    };
    std::vector<puppet::SwayChain> chains(3);
    chains[0].count = 5;
    for (u32 i = 0; i < 5; ++i) chains[0].pins[i] = i;
    chains[0].p = puppet::sway_preset(puppet::kPresetLight);
    chains[0].p.wind = 25.0f;
    chains[1].count = 3;
    chains[1].pins[0] = 2; chains[1].pins[1] = 5; chains[1].pins[2] = 6;
    chains[1].p = puppet::sway_preset(puppet::kPresetMedium);
    chains[1].p.seed = 7;
    chains[2].count = 3;
    chains[2].pins[0] = 3; chains[2].pins[1] = 7; chains[2].pins[2] = 8;
    chains[2].p = puppet::sway_preset(puppet::kPresetMedium);
    chains[2].p.seed = 11;
    puppet::sway_cache_clear();
    u32 written = 0;
    for (i64 frame = 0; frame < 150; ++frame) {
        Vec2 off[puppet::kMaxPins];
        puppet::sway_offsets(chains, &Sampler::fn, &ctx, 0, static_cast<f64>(frame), 30.0, 77, off);
        puppet::SwayFrame now;
        Sampler::fn(&ctx, frame, now);
        std::vector<puppet::Pin> pins;
        for (u32 i = 0; i < kPins; ++i) {
            puppet::Pin p;
            p.rest = ctx.pins[i];
            p.pos = ctx.pins[i] + off[i];
            pins.push_back(p);
        }
        std::vector<Vec2> def;
        puppet::deform(mesh, pins, 0.0f, def);
        std::vector<u8> canvas(CW * CH * 3);
        for (u32 y = 0; y < CH; ++y)
            for (u32 x = 0; x < CW; ++x) {
                const u8 g = static_cast<u8>(232 - y / 12);
                canvas[(y * CW + x) * 3] = g; canvas[(y * CW + x) * 3 + 1] = g; canvas[(y * CW + x) * 3 + 2] = static_cast<u8>(g + 10);
            }
        // Rasteriza cada triângulo deformado amostrando a imagem em repouso.
        for (usize t = 0; t + 2 < mesh.tris.size(); t += 3) {
            Vec2 d[3], r[3];
            for (u32 k = 0; k < 3; ++k) {
                d[k] = def[mesh.tris[t + k]] + Vec2{now.m[4], now.m[5]};
                r[k] = mesh.rest[mesh.tris[t + k]];
            }
            const f32 area = (d[1].x - d[0].x) * (d[2].y - d[0].y) - (d[2].x - d[0].x) * (d[1].y - d[0].y);
            if (std::fabs(area) < 1e-6f) continue;
            const i32 x0 = std::max(0, static_cast<i32>(std::floor(std::min({d[0].x, d[1].x, d[2].x}))));
            const i32 x1 = std::min(static_cast<i32>(CW) - 1, static_cast<i32>(std::ceil(std::max({d[0].x, d[1].x, d[2].x}))));
            const i32 y0 = std::max(0, static_cast<i32>(std::floor(std::min({d[0].y, d[1].y, d[2].y}))));
            const i32 y1 = std::min(static_cast<i32>(CH) - 1, static_cast<i32>(std::ceil(std::max({d[0].y, d[1].y, d[2].y}))));
            for (i32 y = y0; y <= y1; ++y)
                for (i32 x = x0; x <= x1; ++x) {
                    const Vec2 p{static_cast<f32>(x) + 0.5f, static_cast<f32>(y) + 0.5f};
                    const f32 w0 = ((d[1].x - p.x) * (d[2].y - p.y) - (d[2].x - p.x) * (d[1].y - p.y)) / area;
                    const f32 w1 = ((d[2].x - p.x) * (d[0].y - p.y) - (d[0].x - p.x) * (d[2].y - p.y)) / area;
                    const f32 w2 = 1.0f - w0 - w1;
                    if (w0 < -1e-4f || w1 < -1e-4f || w2 < -1e-4f) continue;
                    const Vec2 s = r[0] * w0 + r[1] * w1 + r[2] * w2;
                    const i32 sx = static_cast<i32>(s.x), sy = static_cast<i32>(s.y);
                    if (sx < 0 || sy < 0 || sx >= static_cast<i32>(W) || sy >= static_cast<i32>(H)) continue;
                    const u32 k = static_cast<u32>(sy) * W + static_cast<u32>(sx);
                    if (cover[k] < 0.5f) continue;
                    for (u32 ch = 0; ch < 3; ++ch) canvas[(static_cast<u32>(y) * CW + static_cast<u32>(x)) * 3 + ch] = rgb[k * 3 + ch];
                }
        }
        // Pinos das cadeias (pontos escuros).
        for (u32 i = 0; i < kPins; ++i) {
            const Vec2 p = ctx.pins[i] + off[i] + Vec2{now.m[4], now.m[5]};
            for (i32 dy = -2; dy <= 2; ++dy)
                for (i32 dx = -2; dx <= 2; ++dx) {
                    const i32 x = static_cast<i32>(p.x) + dx, y = static_cast<i32>(p.y) + dy;
                    if (x < 0 || y < 0 || x >= static_cast<i32>(CW) || y >= static_cast<i32>(CH)) continue;
                    const u32 k = (static_cast<u32>(y) * CW + static_cast<u32>(x)) * 3;
                    canvas[k] = 30; canvas[k + 1] = 40; canvas[k + 2] = 60;
                }
        }
        char path[512];
        std::snprintf(path, sizeof(path), "%s/sway_%03d.ppm", dir, static_cast<int>(frame));
        if (std::FILE* fp = std::fopen(path, "wb")) {
            std::fprintf(fp, "P6\n%u %u\n255\n", CW, CH);
            std::fwrite(canvas.data(), 1, canvas.size(), fp);
            std::fclose(fp);
            ++written;
        }
    }
    std::printf("    prévia: %u quadros em %s\n", written, dir);
    AUREA_CHECK_EQ(written, 150u);
}
