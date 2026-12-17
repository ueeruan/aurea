// =============================================================================
//  Aurea / tests / test_character.cpp
//
//  AUREA LIVE2D: "Copiar de um vídeo" (character/AutoRig.hpp) e a API do
//  estúdio de personagem (Engine::character_*). Sem GPU e sem vídeo: as medidas
//  são sintéticas; o leitor de vídeo é conferido na bancada com arquivos reais.
// =============================================================================
#include "TestFramework.hpp"

#include "aurea/Engine.hpp"
#include "aurea/character/AutoRig.hpp"
#include "aurea/effects/EffectRegistry.hpp"
#include "aurea/effects/FaceRig.hpp"
#include "aurea/effects/FaceRigParts.hpp"
#include "FaceRigFixture.hpp"

#include <array>
#include <cmath>
#include <cstdio>
#include <vector>

using namespace aurea;

namespace {

/// Uma pessoa falando: repouso torto de propósito (nem a cabeça nem os olhos
/// dela em zero), tremor do rastreio, uma piscada de 4 quadros em 60 e 5
/// quadros perdidos.
std::vector<character::MotionSample> talker(u32 frames) {
    std::vector<character::MotionSample> s(frames);
    for (u32 i = 0; i < frames; ++i) {
        const f32 t = static_cast<f32>(i) / 30.0f;
        const f32 noise = (i % 2 ? 1.0f : -1.0f);
        character::MotionSample& m = s[i];
        m.found = i < 100 || i >= 105;
        m.yaw = 4.0f + 18.0f * std::sin(t * 1.6f) + 0.35f * noise;
        m.pitch = -6.0f + 7.0f * std::sin(t * 0.9f) + 0.35f * noise;
        m.roll = 3.0f + 0.2f * noise;
        const f32 blink = i >= 60 && i < 64 ? 0.75f : 0.12f;
        m.blink[0] = blink + 0.01f * noise;
        m.blink[1] = blink + 0.01f * noise;
        m.mouth = 0.25f + 0.22f * std::sin(t * 12.0f);
        m.smile = 0.1f;
        m.brow[0] = m.brow[1] = 0.05f;
        m.center = Vec2{1.0f, 1.0f};
    }
    return s;
}

u32 channel_of(u32 param) {
    for (u32 i = 0; i < character::kMotionChannels; ++i) if (character::motion_params()[i] == param) return i;
    return 0;
}

/// Motor sem tela com uma imagem e o rig de rosto nela.
struct Studio {
    Engine e;
    u64 layer = 0;
    Studio() {
        EngineConfig ec;
        ec.workerCount = 1;
        ec.disableAutosave = true;
        AUREA_CHECK(e.initialize(ec).ok());
        AUREA_CHECK(e.new_project(320, 320, 30.0, nullptr).ok());
        std::vector<u8> rgba(320u * 320u * 4u, 200);
        const auto img = e.import_image(rgba.data(), 320, 320, "personagem");
        AUREA_CHECK(img.ok());
        layer = img.ok() ? *img : 0;
        Command add;
        add.type = CommandType::EffectAdd;
        add.effect_add = EffectAddPayload{LayerId::unpack(layer), effect_type_id(face_rig::kFaceRigKey), kInvalidIndex};
        AUREA_CHECK(e.apply_command(add).ok());
    }
    ~Studio() { e.shutdown(); }
    void seek(i64 frame) {
        Command s;
        s.type = CommandType::PlaybackSeek;
        s.seek.time = tick_at(FrameIndex{frame}, 30.0);
        AUREA_CHECK(e.apply_command(s).ok());
    }
    bool undo() {
        Command u;
        u.type = CommandType::Undo;
        return e.apply_command(u).ok();
    }
    std::array<f32, Engine::kCharacterFloats> state() {
        std::array<f32, Engine::kCharacterFloats> q{};
        AUREA_CHECK_EQ(e.query_character(layer, q.data(), Engine::kCharacterFloats), Engine::kCharacterFloats);
        return q;
    }
    f32 value(u32 p) { return state()[Engine::kCharacterHeader + p]; }
    f32 keyed(u32 p) { return state()[Engine::kCharacterHeader + Engine::kCharacterParams + p]; }
};

} // namespace

AUREA_TEST(Character, VideoMotionFollowsTheHeadKeepsTheBlinkAndHasNoDelay) {
    const std::vector<character::MotionSample> samples = talker(240);
    character::MotionCurves c;
    AUREA_CHECK(character::solve_motion(samples, 30.0, character::MotionOptions{}, c));
    const std::vector<f32>& turn = c.value[channel_of(face_rig::kTurn)];
    const std::vector<f32>& eye = c.value[channel_of(face_rig::kEyeOpenLeft)];
    AUREA_CHECK_EQ(turn.size(), samples.size());
    AUREA_CHECK_EQ(eye.size(), samples.size());
    if (turn.size() != samples.size() || eye.size() != samples.size()) return;
    // A curva da cabeça é a da pessoa, sem atraso: a melhor correlação é em 0.
    const auto score = [&](i32 lag) {
        f32 sum = 0.0f;
        for (i32 i = 20; i < 95; ++i) sum += turn[static_cast<usize>(i + lag)] * std::sin(static_cast<f32>(i) / 30.0f * 1.6f);
        return sum;
    };
    i32 best = 0;
    for (i32 lag = -6; lag <= 6; ++lag) if (score(lag) > score(best)) best = lag;
    f32 jitter = 0.0f;
    for (usize i = 2; i < 95; ++i) jitter = std::max(jitter, std::fabs(turn[i] - 2.0f * turn[i - 1] + turn[i - 2]));
    const f32 open = eye[40], shut = std::min(eye[61], eye[62]);
    std::printf("\n    atraso %d quadros, tremor %.3f°, olho %.2f -> %.2f ", best, jitter, open, shut);
    AUREA_CHECK(best >= -1 && best <= 1);
    AUREA_CHECK(jitter < 0.6f);   // o tremor posto é 1,4°
    AUREA_CHECK(open > 0.85f && shut < 0.25f);
    // Os quadros perdidos são atravessados sem salto.
    for (usize i = 98; i < 108; ++i) AUREA_CHECK(std::fabs(turn[i] - turn[i - 1]) < 3.0f);
    // Menos keyframes, a mesma curva.
    const f32 tol = character::motion_tolerance(channel_of(face_rig::kTurn));
    const std::vector<u32> keys = character::reduce_keys(turn, tol);
    AUREA_CHECK(keys.size() >= 2 && keys.size() < turn.size() / 2);
    f32 worst = 0.0f;
    for (usize k = 0; k + 1 < keys.size(); ++k)
        for (u32 i = keys[k]; i <= keys[k + 1]; ++i) {
            const f32 u = static_cast<f32>(i - keys[k]) / static_cast<f32>(keys[k + 1] - keys[k]);
            worst = std::max(worst, std::fabs(turn[keys[k]] + (turn[keys[k + 1]] - turn[keys[k]]) * u - turn[i]));
        }
    std::printf("%zu keyframes de %zu, erro %.3f° ", keys.size(), turn.size(), worst);
    AUREA_CHECK(worst <= tol + 1e-3f);
}

AUREA_TEST(Character, MirrorSwapsTheSidesAndStrengthScales) {
    std::vector<character::MotionSample> samples = talker(120);
    for (u32 i = 60; i < 64; ++i) samples[i].blink[1] = 0.12f;   // só o olho da esquerda da imagem
    character::MotionOptions o;
    character::MotionCurves a, b, half;
    AUREA_CHECK(character::solve_motion(samples, 30.0, o, a));
    o.mirror = true;
    AUREA_CHECK(character::solve_motion(samples, 30.0, o, b));
    o.mirror = false;
    o.strength = 0.5f;
    AUREA_CHECK(character::solve_motion(samples, 30.0, o, half));
    const u32 t = channel_of(face_rig::kTurn), l = channel_of(face_rig::kEyeOpenLeft), r = channel_of(face_rig::kEyeOpenRight);
    for (usize i = 0; i < 100; i += 7) {
        AUREA_CHECK_NEAR(a.value[t][i], -b.value[t][i], 1e-3f);
        AUREA_CHECK_NEAR(a.value[t][i] * 0.5f, half.value[t][i], 0.25f);
    }
    AUREA_CHECK_NEAR(a.value[l][62], b.value[r][62], 1e-3f);
    AUREA_CHECK(a.value[l][62] < 0.3f && a.value[r][62] > 0.8f);
}

AUREA_TEST(Character, SlidersExpressionsAndMotionsAreKeyframesAndUndo) {
    Studio s;
    auto q = s.state();
    AUREA_CHECK_EQ(q[0], 1.0f);
    AUREA_CHECK_EQ(s.keyed(face_rig::kTurn), 0.0f);
    // Sem keyframes: o valor parado; fora da faixa, corta. Um gesto = um passo.
    const u32 pad[2] = {face_rig::kTurn, face_rig::kNod};
    f32 v[2] = {12.0f, -90.0f};
    AUREA_CHECK(s.e.character_set(s.layer, pad, v, 2, false, false));
    v[0] = 15.0f;
    AUREA_CHECK(s.e.character_set(s.layer, pad, v, 2, true, false));
    AUREA_CHECK_NEAR(s.value(face_rig::kTurn), 15.0f, 1e-4f);
    AUREA_CHECK_NEAR(s.value(face_rig::kNod), -30.0f, 1e-4f);
    AUREA_CHECK(s.undo());
    AUREA_CHECK_NEAR(s.value(face_rig::kTurn), 0.0f, 1e-4f);
    // Um parâmetro que não é do estúdio é recusado.
    const u32 hidden = face_rig::kPlaced;
    AUREA_CHECK(!s.e.character_set(s.layer, &hidden, v, 1, false, false));
    // Expressão sem animação: valores parados; a seguinte limpa a anterior.
    AUREA_CHECK(s.e.character_expression(s.layer, 5));
    AUREA_CHECK(s.value(face_rig::kMouthOpen) > 0.4f);
    AUREA_CHECK(s.e.character_expression(s.layer, 1));
    AUREA_CHECK_NEAR(s.value(face_rig::kMouthOpen), 0.0f, 1e-4f);
    AUREA_CHECK(s.value(face_rig::kSmile) > 0.5f);
    AUREA_CHECK_EQ(s.keyed(face_rig::kSmile), 0.0f);
    // Movimento pronto: começa e termina no valor de agora.
    s.seek(10);
    AUREA_CHECK(s.e.character_motion(s.layer, 1, 2.0f));
    AUREA_CHECK_EQ(s.keyed(face_rig::kTurn), 2.0f);
    AUREA_CHECK_NEAR(s.value(face_rig::kTurn), 0.0f, 1e-3f);
    f32 most = 0.0f;
    for (i64 f = 10; f <= 70; f += 3) { s.seek(f); most = std::max(most, std::fabs(s.value(face_rig::kTurn))); }
    AUREA_CHECK(most > 10.0f);
    s.seek(70);
    AUREA_CHECK_NEAR(s.value(face_rig::kTurn), 0.0f, 1e-3f);
    AUREA_CHECK_NEAR(s.value(face_rig::kSmile), 0.8f, 1e-3f);
    // Com animação, a expressão entra nos 6 quadros antes e não mexe no resto.
    const u32 smile = face_rig::kSmile;
    f32 one = 0.2f;
    AUREA_CHECK(s.e.character_set(s.layer, &smile, &one, 1, false, true));
    s.seek(90);
    AUREA_CHECK(s.e.character_expression(s.layer, 2));
    AUREA_CHECK_NEAR(s.value(face_rig::kSmile), 1.0f, 1e-4f);
    s.seek(84);
    AUREA_CHECK_NEAR(s.value(face_rig::kSmile), 0.2f, 1e-4f);
    AUREA_CHECK(s.undo());
    s.seek(90);
    AUREA_CHECK_NEAR(s.value(face_rig::kSmile), 0.2f, 1e-4f);
    // Limpar: sem keyframes e de volta ao repouso; Desfazer traz tudo.
    AUREA_CHECK(s.e.character_clear_keys(s.layer));
    AUREA_CHECK_EQ(s.keyed(face_rig::kTurn), 0.0f);
    AUREA_CHECK_NEAR(s.value(face_rig::kSmile), 0.0f, 1e-4f);
    AUREA_CHECK(s.undo());
    AUREA_CHECK(s.keyed(face_rig::kTurn) > 0.0f);
}

/// "Gravar pose" (o losango do painel): um keyframe de cada controle; de novo, tira.
AUREA_TEST(Character, PoseKeyRecordsAndRemovesWholePose) {
    Studio s;
    const u32 turn = face_rig::kTurn;
    f32 v = 20.0f;
    s.seek(0);
    AUREA_CHECK(s.e.character_set(s.layer, &turn, &v, 1, false, false));
    AUREA_CHECK_EQ(s.e.character_pose_key(s.layer), 1u);
    AUREA_CHECK_EQ(s.keyed(face_rig::kTurn), 2.0f);
    AUREA_CHECK_EQ(s.keyed(face_rig::kGazeX), 2.0f);
    AUREA_CHECK_EQ(s.keyed(face_rig::kAutoBlink), 0.0f);   // piscar sozinho não é pose
    // Andou e mexeu: com a pose animada, mexer já grava no cabeçote.
    s.seek(30);
    v = -20.0f;
    AUREA_CHECK(s.e.character_set(s.layer, &turn, &v, 1, false, false));
    s.seek(15);
    AUREA_CHECK(std::fabs(s.value(face_rig::kTurn)) < 19.0f);
    // Tirar a pose do quadro 30 (um Desfazer traz de volta).
    s.seek(30);
    AUREA_CHECK_EQ(s.e.character_pose_key(s.layer), 2u);
    AUREA_CHECK_NEAR(s.value(face_rig::kTurn), 20.0f, 1e-4f);
    AUREA_CHECK(s.undo());
    AUREA_CHECK_NEAR(s.value(face_rig::kTurn), -20.0f, 1e-4f);
    AUREA_CHECK_EQ(s.e.character_pose_key(s.layer), 2u);
    // A última pose tirada: sem keyframes e o rosto fica como estava.
    s.seek(0);
    AUREA_CHECK_EQ(s.e.character_pose_key(s.layer), 2u);
    AUREA_CHECK_EQ(s.keyed(face_rig::kTurn), 0.0f);
    AUREA_CHECK_NEAR(s.value(face_rig::kTurn), 20.0f, 1e-4f);
    AUREA_CHECK_EQ(s.e.character_pose_key(999999), 0u);
}

AUREA_TEST(Character, RefusesWhatItCannotDo) {
    Studio s;
    const f32 o[8] = {1.0f, 0.4f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f};
    AUREA_CHECK(!s.e.character_copy_video(s.layer, s.layer, "", o, 8).ok());   // sem decodificador
    AUREA_CHECK(!s.e.character_retune(s.layer, o, 8, false));                  // nada copiado
    AUREA_CHECK(!s.e.character_expression(s.layer, 99));
    AUREA_CHECK(!s.e.character_motion(s.layer, 0, 0.0f));
    AUREA_CHECK_NEAR(s.e.character_progress(), 1.0f, 1e-6f);
    // Uma imagem sem rosto não vira personagem, e nada muda no projeto.
    AUREA_CHECK(!s.e.character_create(s.layer).ok());
    AUREA_CHECK_EQ(s.state()[0], 1.0f);
}

AUREA_TEST(Character, StagePadsMoveThePartsAndPulledHairNeverTouchesTheProject) {
    Engine e;
    EngineConfig ec;
    ec.workerCount = 1;
    ec.disableAutosave = true;
    AUREA_CHECK(e.initialize(ec).ok());
    AUREA_CHECK(e.new_project(360, 440, 30.0, nullptr).ok());
    face_rig_fixture::Truth truth;
    const std::vector<u8> px = face_rig_fixture::anime_face(360, 440, truth);
    const auto img = e.import_image(px.data(), 360, 440, "personagem");
    AUREA_CHECK(img.ok());
    std::array<f32, Engine::kPadFloats> p{};
    // Imagem comum: nenhum quadradinho.
    AUREA_CHECK_EQ(e.query_character_pads(*img, p.data(), Engine::kPadFloats), Engine::kPadFloats);
    AUREA_CHECK(p[0] == 0.0f);
    const auto made = e.character_create(*img);
    AUREA_CHECK(made.ok());
    if (!made.ok()) { e.shutdown(); return; }
    const u64 who = *made;
    const auto read = [&] { (void)e.query_character_pads(who, p.data(), Engine::kPadFloats); };
    const auto row = [&](u32 pad) -> const f32* {
        for (u32 i = 0; i < static_cast<u32>(p[0]); ++i)
            if (p[Engine::kPadHeader + i * Engine::kPadStride] == static_cast<f32>(pad)) return &p[Engine::kPadHeader + i * Engine::kPadStride];
        return nullptr;
    };
    const auto value = [&](u32 param) {
        std::array<f32, Engine::kCharacterFloats> q{};
        (void)e.query_character(who, q.data(), Engine::kCharacterFloats);
        return q[Engine::kCharacterHeader + param];
    };
    // Sem a "Vida": a cabeça fica no lugar do desenho.
    const u32 idle = face_rig::kIdle;
    const f32 off = 0.0f;
    AUREA_CHECK(e.character_set(who, &idle, &off, 1, false, false));
    read();
    std::printf("\n    %.0f quadradinhos ", p[0]);
    const f32* head = row(Engine::kPadHead);
    const f32* eyes = row(Engine::kPadEyes);
    const f32* hair = row(Engine::kPadHair);
    AUREA_CHECK(head && eyes && hair && row(Engine::kPadMouth));
    if (!head || !eyes || !hair) { e.shutdown(); return; }
    // A linha do olhar chega no olho desenhado.
    AUREA_CHECK_NEAR(eyes[1] * 360.0f, truth.eye[1].x, 12.0f);
    AUREA_CHECK_NEAR(eyes[2] * 440.0f, truth.eye[1].y, 12.0f);
    // Arrastar a cabeça: um passo só de desfazer, e a parte anda junto com o controle.
    const f32 eyeX = eyes[1];
    AUREA_CHECK(e.character_pad_move(who, Engine::kPadHead, 0.4f, 0.0f, 0));
    AUREA_CHECK(e.character_pad_move(who, Engine::kPadHead, 0.8f, 0.1f, 1));
    AUREA_CHECK(e.character_pad_move(who, Engine::kPadHead, 0.0f, 0.0f, 2));
    read();
    AUREA_CHECK_NEAR(row(Engine::kPadHead)[4], 0.8f, 0.01f);
    AUREA_CHECK(row(Engine::kPadEyes)[1] > eyeX + 0.01f);
    AUREA_CHECK(p[1] == 1.0f);   // a cabeça virou de repente: o cabelo balança
    const auto undo = [&] { Command u; u.type = CommandType::Undo; return e.apply_command(u).ok(); };
    AUREA_CHECK(undo());
    AUREA_CHECK_NEAR(value(face_rig::kTurn), 0.0f, 1e-4f);
    // Puxar o cabelo: o ponto vai com o dedo, o projeto não muda e soltar não deixa nada para desfazer.
    AUREA_CHECK(e.character_pad_move(who, Engine::kPadMouth, 0.0f, 0.6f, 0));
    const f32 mouth = value(face_rig::kMouthOpen);
    AUREA_CHECK(mouth > 0.3f);
    AUREA_CHECK(e.character_pad_move(who, Engine::kPadHair, -0.5f, 0.2f, 0));
    AUREA_CHECK(e.character_pad_move(who, Engine::kPadHair, -1.0f, 0.3f, 1));
    read();
    AUREA_CHECK_NEAR(row(Engine::kPadHair)[4], -1.0f, 1e-4f);
    AUREA_CHECK_NEAR(value(face_rig::kHairPullX), 0.0f, 1e-6f);
    AUREA_CHECK(e.character_pad_move(who, Engine::kPadHair, 0.0f, 0.0f, 2));
    AUREA_CHECK(undo());
    AUREA_CHECK_NEAR(value(face_rig::kMouthOpen), 0.0f, 1e-4f);
    // Com keyframes no cabelo, o quadradinho grava de verdade.
    const u32 pull[2] = {face_rig::kHairPullX, face_rig::kHairPullY};
    const f32 at[2] = {0.5f, 0.0f};
    AUREA_CHECK(e.character_set(who, pull, at, 2, false, true));
    AUREA_CHECK(e.character_pad_move(who, Engine::kPadHair, -0.5f, 0.0f, 0));
    AUREA_CHECK_NEAR(value(face_rig::kHairPullX), -0.5f, 0.01f);
    // O que não existe é recusado.
    AUREA_CHECK(!e.character_pad_move(who, Engine::kPadCount, 0.0f, 0.0f, 0));
    AUREA_CHECK(!e.character_pad_move(*img + 999, Engine::kPadHead, 0.0f, 0.0f, 0));
    e.shutdown();
}

AUREA_TEST(Character, LowMemoryShrinksTheArtInsteadOfRefusingTheCharacter) {
    // A mesma arte, com muita e com pouca memória: o personagem sai nos dois casos e no mesmo lugar.
    constexpr u32 W = 1080, H = 1320;
    face_rig_fixture::Truth truth;
    const std::vector<u8> px = face_rig_fixture::anime_face(W, H, truth);
    Vec2 eye[2]{};
    u32 width[2]{};
    for (u32 k = 0; k < 2; ++k) {
        Engine e;
        EngineConfig ec;
        ec.workerCount = 1;
        ec.disableAutosave = true;
        ec.memoryBudgetBytes = k ? 96ull << 20 : 1024ull << 20;
        AUREA_CHECK(e.initialize(ec).ok());
        AUREA_CHECK(e.new_project(W, H, 30.0, nullptr).ok());
        const auto img = e.import_image(px.data(), W, H, "personagem");
        AUREA_CHECK(img.ok());
        const auto made = e.character_create(*img);
        AUREA_CHECK(made.ok());
        if (!made.ok()) { e.shutdown(); return; }
        const u32 idle = face_rig::kIdle;
        const f32 off = 0.0f;
        AUREA_CHECK(e.character_set(*made, &idle, &off, 1, false, false));
        std::array<f32, Engine::kPadFloats> p{};
        (void)e.query_character_pads(*made, p.data(), Engine::kPadFloats);
        for (u32 i = 0; i < static_cast<u32>(p[0]); ++i) {
            const f32* row = &p[Engine::kPadHeader + i * Engine::kPadStride];
            if (row[0] == static_cast<f32>(Engine::kPadEyes)) eye[k] = Vec2{row[1], row[2]};
        }
        const auto& timeline = e.project()->timeline();
        const Layer* rig = timeline.composition(timeline.current())->layer(LayerId::unpack(*made));
        const Composition* inner = rig ? timeline.composition(rig->nested.composition) : nullptr;
        AUREA_CHECK(inner != nullptr);
        if (inner) inner->layers().for_each([&](LayerId, const Layer& l) {
            if (l.kind == LayerKind::Image && !l.effects.empty())
                width[k] = static_cast<u32>(l.effects[0].params[face_rig::kPartParamFullSize].constant.v[0]);
        });
        e.shutdown();
    }
    std::printf("\n    arte de %u px: %u com folga, %u com pouca memoria ", W, width[0], width[1]);
    AUREA_CHECK_EQ(width[0], W);
    AUREA_CHECK(width[1] >= 480u && width[1] < W);
    AUREA_CHECK_NEAR(eye[0].x, eye[1].x, 0.012f);
    AUREA_CHECK_NEAR(eye[0].y, eye[1].y, 0.012f);
}
