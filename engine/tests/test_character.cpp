// =============================================================================
//  Aurea / tests / test_character.cpp
//
//  AUREA LIVE2D: "Copiar de um vídeo" (character/AutoRig.hpp) e a API do
//  estúdio de personagem (Engine::character_*). Sem GPU e sem vídeo: as medidas
//  são sintéticas; o leitor de vídeo é conferido na bancada com arquivos reais.
// =============================================================================
#include "TestFramework.hpp"

#include "aurea/character/CharacterTrace.hpp"
#include "aurea/effects/Puppet.hpp"
#include "aurea/Engine.hpp"
#include "aurea/character/AutoRig.hpp"
#include "aurea/character/CharacterScan.hpp"
#include "aurea/effects/EffectRegistry.hpp"
#include "aurea/effects/FaceRig.hpp"
#include "aurea/effects/FaceRigPartEdit.hpp"
#include "aurea/effects/FaceRigParts.hpp"
#include "FaceRigFixture.hpp"
#include "../src/character/TraceTools.hpp"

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
        const f32 lid = i >= 60 && i < 64 ? 0.004f : 0.04f;
        m.lid[0] = lid + 0.0006f * noise;
        m.lid[1] = lid + 0.0006f * noise;
        m.mouth = 0.03f + 0.025f * std::sin(t * 12.0f);
        // Um "o" (boca 25% mais estreita) dos quadros 150 a 170; o resto, a boca dela.
        m.width = (i >= 150 && i < 170 ? 0.27f : 0.36f) + 0.002f * noise;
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
        face_rig_fixture::wait_seeds(e);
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
    // A boca arredonda no "o" e volta ao formato do desenho no resto da fala.
    const std::vector<f32>& form = c.value[channel_of(face_rig::kMouthForm)];
    AUREA_CHECK_EQ(form.size(), samples.size());
    if (form.size() != samples.size()) return;
    f32 calm = 0.0f;
    for (usize i = 20; i < 140; ++i) calm = std::max(calm, std::fabs(form[i]));
    std::printf("boca \"o\" %.2f, fora dele %.2f ", form[160], calm);
    AUREA_CHECK(form[160] < -0.8f);
    AUREA_CHECK(calm < 0.1f);
}

AUREA_TEST(Character, MirrorSwapsTheSidesAndStrengthScales) {
    std::vector<character::MotionSample> samples = talker(120);
    for (u32 i = 60; i < 64; ++i) { samples[i].blink[1] = 0.12f; samples[i].lid[1] = 0.04f; }   // só o olho da esquerda da imagem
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

AUREA_TEST(Character, PartLayerLeadsToItsControlNotToANewRig) {
    // Discord 1.2.4 (item 2): dentro do "Rig — …", tocar numa parte e abrir o Live2D
    // oferecia "Criar personagem"/"Ajustar pontos" de novo. A parte é do personagem.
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
    if (!img.ok()) { e.shutdown(); return; }
    const auto made = e.character_create(*img);
    AUREA_CHECK(made.ok());
    if (!made.ok()) { e.shutdown(); return; }
    AUREA_CHECK(e.open_precomp(*made));
    const std::vector<u64> faces = e.search_layers("Rosto");
    AUREA_CHECK(!faces.empty());
    if (faces.empty()) { e.shutdown(); return; }
    std::array<f32, Engine::kCharacterFloats> q{};
    AUREA_CHECK_EQ(e.query_character(faces.front(), q.data(), Engine::kCharacterFloats), Engine::kCharacterFloats);
    AUREA_CHECK(q[0] > 1.5f);   // existe e está separado: o painel mostra os controles
    // Mexer pela parte grava no Controle (o mesmo que a pré-composição lê).
    const u32 turn = face_rig::kTurn;
    const f32 v = 12.0f;
    AUREA_CHECK(e.character_set(faces.front(), &turn, &v, 1, false, false));
    AUREA_CHECK(e.close_precomp());
    AUREA_CHECK_EQ(e.query_character(*made, q.data(), Engine::kCharacterFloats), Engine::kCharacterFloats);
    AUREA_CHECK_NEAR(q[Engine::kCharacterHeader + face_rig::kTurn], 12.0f, 1e-3f);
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

// -----------------------------------------------------------------------------
//  Recorte de um desenho a traço (18/12/2026): um personagem com contorno preto
//  cuja verdade se conhece ponto a ponto.
// -----------------------------------------------------------------------------
namespace {

enum Ink : u8 { kInkBack, kInkHair, kInkFace, kInkEar, kInkRing, kInkNeck, kInkBody, kInkEye, kInkMouth, kInkStrand };

/// Cabelo loiro, fundo vermelho, orelhas com contorno e brinco preto. `what` = o
/// elemento de cada pixel (com o contorno dele); `line` = miolo do contorno. Com
/// `strands`, duas mechas dos lados do pescoço: uma passa por trás dele, outra termina em ponta.
std::vector<u8> lined_face(u32 W, u32 H, std::vector<u8>& what, std::vector<u8>& line, bool strands = false) {
    constexpr f32 pen = 3.0f;
    std::vector<u8> px(static_cast<usize>(W) * H * 4, 255);
    what.assign(static_cast<usize>(W) * H, kInkBack);
    line.assign(static_cast<usize>(W) * H, 0);
    const f32 s = static_cast<f32>(W) / 360.0f;
    const auto ball = [](f32 x, f32 y, f32 cx, f32 cy, f32 rx, f32 ry) {   // distância com sinal, aproximada
        const f32 a = (x - cx) / rx, b = (y - cy) / ry, k = std::sqrt(a * a + b * b);
        return k < 1e-4f ? -std::min(rx, ry) : (k - 1.0f) * k / std::sqrt(a * a / (rx * rx) + b * b / (ry * ry));
    };
    for (u32 y = 0; y < H; ++y)
        for (u32 x = 0; x < W; ++x) {
            f32 rgb[3]{};
            for (u32 sub = 0; sub < 16; ++sub) {
                const f32 fx = (x + (sub % 4 + 0.5f) / 4.0f) / s, fy = (y + (sub / 4 + 0.5f) / 4.0f) / s, t = pen / s;
                u8 k = kInkBack;
                f32 c[3] = {220, 20, 40};
                bool ink = false;
                const auto put = [&](f32 d, u8 who, f32 r, f32 g, f32 b) {
                    if (d > t) return;
                    k = who;
                    ink = d > -t;
                    c[0] = ink ? 12.0f : r; c[1] = ink ? 10.0f : g; c[2] = ink ? 12.0f : b;
                };
                put(ball(fx, fy, 180, 170, 140, 145), kInkHair, 235, 214, 160);
                if (strands) {
                    const f32 off = std::fabs(fx - 180);
                    put(std::max({15 - off, off - 50, fy - 366, 300 - fy}), kInkStrand, 235, 214, 160);
                    put(std::max(std::fabs(off - 62) - 18 * (392 - fy) / 92, 300 - fy), kInkStrand, 235, 214, 160);
                }
                put(std::max(std::fabs(fx - 180) - 120, (strands ? 410 : 372) - fy), kInkBody, 238, 238, 244);
                put(std::max(std::fabs(fx - 180) - 30, std::fabs(fy - 345) - (strands ? 72 : 36)), kInkNeck, 232, 200, 190);
                for (const f32 side : {-1.0f, 1.0f}) put(ball(fx, fy, 180 + side * 112, 236, 22, 34), kInkEar, 248, 226, 218);
                for (const f32 side : {-1.0f, 1.0f}) put(ball(fx, fy, 180 + side * 118, 276, 9, 15), kInkRing, 40, 38, 46);
                put(ball(fx, fy, 180, 220, 104, 118), kInkFace, 248, 226, 218);
                if (ball(fx, fy, 180, 220, 104, 118) < t) put(fy - 150 - 16 * std::fabs(std::sin(fx * 0.05f)), kInkHair, 235, 214, 160);
                if (strands) put(std::max(std::fabs(fx - 100) - std::min(14.0f, 0.42f * (284 - fy)), 150 - fy), kInkStrand, 235, 214, 160);   // ponta sobre a bochecha
                for (const f32 side : {-1.0f, 1.0f}) {
                    const f32 d = ball(fx, fy, 180 + side * 46, 232, 24, 22);
                    if (d < 0) { k = kInkEye; ink = false; c[0] = c[1] = c[2] = 252; }
                    if (ball(fx, fy, 180 + side * 46, 232, 13, 19) < 0) { c[0] = 60; c[1] = 90; c[2] = 170; }
                    if (ball(fx, fy, 180 + side * 46, 232, 6, 9) < 0) c[0] = c[1] = c[2] = 14;
                    if (std::fabs(d) < 3 && fy < 228) { k = kInkEye; c[0] = c[1] = c[2] = 14; }
                    if (std::fabs(fy - 192 - 0.01f * (fx - 180 - side * 46) * (fx - 180 - side * 46)) < 2 && std::fabs(fx - 180 - side * 46) < 26) { k = kInkFace; c[0] = 90; c[1] = 60; c[2] = 40; }
                }
                if (std::fabs(fy - 296) < 1.6f && std::fabs(fx - 180) < 17) { k = kInkMouth; c[0] = 150; c[1] = 50; c[2] = 60; }
                for (u32 q = 0; q < 3; ++q) rgb[q] += c[q] / 16.0f;
                if (sub == 10) { what[static_cast<usize>(y) * W + x] = k; line[static_cast<usize>(y) * W + x] = ink; }
            }
            for (u32 q = 0; q < 3; ++q) px[(static_cast<usize>(y) * W + x) * 4 + q] = static_cast<u8>(rgb[q] + 0.5f);
        }
    return px;
}

} // namespace

AUREA_TEST(Character, FlatAreasStopAtTheLineAndSmallGapsDoNotJoinThem) {
    // Duas áreas da MESMA cor, separadas por um traço com um vão de 3 px.
    constexpr u32 W = 120, H = 80;
    std::vector<character::trace::Lab> lab(W * H, character::trace::to_lab(240, 210, 160));
    std::vector<u8> vis(W * H, 1), wall(W * H, 0);
    for (u32 y = 0; y < H; ++y) for (u32 x = 58; x < 62; ++x) if (y < 38 || y > 40) { wall[y * W + x] = 1; lab[y * W + x] = character::trace::to_lab(10, 10, 10); }
    const character::trace::Flats f = character::trace::flat_regions(lab, vis, wall, W, H, 6.0f);
    const i32 a = f.id[20 * W + 20], b = f.id[20 * W + 100];
    AUREA_CHECK(a >= 0 && b >= 0 && a != b);
    if (a < 0 || b < 0) return;
    AUREA_CHECK(f.area[static_cast<usize>(a)] > 4000u && f.area[static_cast<usize>(b)] > 4000u);
    AUREA_CHECK(f.core[static_cast<usize>(a)] > 20.0f);
    for (u32 i = 0; i < W * H; ++i) if (wall[i]) AUREA_CHECK(f.id[i] < 0);
}

AUREA_TEST(Character, LinedDrawingGivesEachElementItsWholeOutline) {
    constexpr u32 W = 720, H = 880;
    std::vector<u8> what, line;
    const std::vector<u8> px = lined_face(W, H, what, line);
    face_rig::PartLabels labels;
    face_rig::Anchors anchors;
    const bool found = character::scan_character(px.data(), W, H, nullptr, labels, anchors);
    AUREA_CHECK(found);
    if (!found) return;
    AUREA_CHECK(labels.drawing);
    // Cada elemento no papel dele, inclusive o contorno e o brinco (que anda com a orelha).
    const auto share = [&](u8 element, std::initializer_list<u32> roles) {
        u32 all = 0, hit = 0;
        for (usize i = 0; i < what.size(); ++i) {
            if (what[i] != element) continue;
            ++all;
            for (const u32 r : roles) if (labels.role[i] == r) { ++hit; break; }
        }
        return static_cast<f32>(hit) / static_cast<f32>(std::max(all, 1u));
    };
    const f32 ear = share(kInkEar, {face_rig::kPartEars}), ring = share(kInkRing, {face_rig::kPartEars}), hair = share(kInkHair, {face_rig::kPartHairFront, face_rig::kPartHairBack}),
              mouth = share(kInkMouth, {face_rig::kPartMouth}), face = share(kInkFace, {face_rig::kPartFace, face_rig::kPartBrowL, face_rig::kPartBrowR, face_rig::kPartNose}),
              body = share(kInkBody, {face_rig::kPartBody}), back = share(kInkBack, {face_rig::kPartBackground, 255u});
    // Traço rasgado: miolo do contorno de UM elemento com outra peça a 2 px, dentro do mesmo contorno.
    u32 ink = 0, torn = 0;
    const auto group = [](u8 r) { return r == face_rig::kPartHairFront || r == face_rig::kPartHairBack || r == face_rig::kPartSideLocks ? static_cast<u8>(face_rig::kPartHairBack) : r; };
    for (u32 y = 2; y + 2 < H; ++y)
        for (u32 x = 2; x + 2 < W; ++x) {
            const usize i = static_cast<usize>(y) * W + x;
            if (!line[i]) continue;
            ++ink;
            bool bad = false;
            for (i32 dy = -2; dy <= 2; ++dy)
                for (i32 dx = -2; dx <= 2; ++dx) {
                    const usize q = static_cast<usize>(static_cast<i32>(y) + dy) * W + static_cast<usize>(static_cast<i32>(x) + dx);
                    bad |= line[q] && what[q] == what[i] && group(labels.role[q]) != group(labels.role[i]);
                }
            torn += bad;
        }
    const f32 tear = static_cast<f32>(torn) / static_cast<f32>(std::max(ink, 1u));
    std::printf("\n    orelha %.3f brinco %.3f cabelo %.3f rosto %.3f boca %.3f corpo %.3f fundo %.3f, traco rasgado %.2f%% ", ear, ring, hair, face, mouth, body, back, 100.0f * tear);
    if (const char* f = std::getenv("AUREA_TEST_DUMP")) if (FILE* o = std::fopen(f, "wb")) { std::fwrite(px.data(), 1, px.size(), o); std::fwrite(labels.role.data(), 1, labels.role.size(), o); std::fclose(o); }
    AUREA_CHECK(ear > 0.95f);
    AUREA_CHECK(ring > 0.95f);
    AUREA_CHECK(hair > 0.97f);
    AUREA_CHECK(face > 0.95f);
    AUREA_CHECK(mouth > 0.85f);
    AUREA_CHECK(body > 0.97f);
    AUREA_CHECK(back > 0.985f);
    AUREA_CHECK(tear < 0.03f);

    const std::vector<u8> role = labels.role;   // build_parts consome os rótulos
    face_rig::PartSet set;
    const bool built = face_rig::build_parts(px.data(), W, H, anchors, labels, set);
    AUREA_CHECK(built && role.size() == what.size());
    if (!built) return;
    // Em repouso as peças somam de volta a imagem.
    std::vector<f32> pm;
    face_rig::composite_parts(set, pm);
    f64 sum = 0.0;
    for (usize i = 0; i < what.size(); ++i)
        for (u32 k = 0; k < 3; ++k) {
            const f32 c = px[i * 4 + k] / 255.0f;
            sum += std::fabs(static_cast<f64>(pm[i * 4 + k]) - (c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f)));
        }
    AUREA_CHECK(sum / static_cast<f64>(what.size() * 3) < 5e-4);
    // Reamostradas (qualquer giro ou movimento de meio pixel), duas peças que dividem o
    // mesmo traço não deixam a de baixo riscar por entre elas.
    std::vector<f32> moved(what.size() * 3, 0.0f);
    for (const face_rig::Part& p : set.parts)
        for (u32 y = p.y0; y < p.y0 + p.h + 1 && y < H; ++y)
            for (u32 x = p.x0; x < p.x0 + p.w + 1 && x < W; ++x) {
                f32 c[4] = {0, 0, 0, 0};
                for (u32 k = 0; k < 4; ++k) {
                    const i64 sx = static_cast<i64>(x) - (k & 1) - p.x0, sy = static_cast<i64>(y) - (k >> 1) - p.y0;
                    if (sx < 0 || sy < 0 || sx >= p.w || sy >= p.h) continue;
                    const u8* q = &p.rgba[(static_cast<usize>(sy) * p.w + static_cast<usize>(sx)) * 4];
                    for (u32 j = 0; j < 3; ++j) c[j] += q[j] / 255.0f * (q[3] / 255.0f) / 4.0f;
                    c[3] += q[3] / 255.0f / 4.0f;
                }
                f32* m = &moved[(static_cast<usize>(y) * W + x) * 3];
                for (u32 j = 0; j < 3; ++j) m[j] = m[j] * (1.0f - c[3]) + c[j];
            }
    u32 inside = 0, leak = 0;
    for (u32 y = 2; y + 2 < H; ++y)
        for (u32 x = 2; x + 2 < W; ++x) {
            bool dark = true;
            for (i32 dy = -2; dy <= 1; ++dy)
                for (i32 dx = -2; dx <= 1; ++dx) dark = dark && px[(static_cast<usize>(static_cast<i32>(y) + dy) * W + static_cast<usize>(static_cast<i32>(x) + dx)) * 4] < 40;
            if (!dark) continue;
            ++inside;
            // Meio pixel entre duas peças deixa passar no máximo 25 % da camada de baixo.
            leak += moved[(static_cast<usize>(y) * W + x) * 3] > 0.12f;
        }
    std::printf("vazamento no traco %u/%u ", leak, inside);
    AUREA_CHECK(inside > 1000u);
    AUREA_CHECK(leak == 0u);
    // Giro: sob 6 px de orelha há rosto (sem fresta), e o cabelo escondido não tem a cor do fundo.
    const auto at = [&](u32 role, u32 x, u32 y) -> const u8* {
        for (const face_rig::Part& p : set.parts)
            if (p.role == role) return x >= p.x0 && y >= p.y0 && x < p.x0 + p.w && y < p.y0 + p.h ? &p.rgba[(static_cast<usize>(y - p.y0) * p.w + (x - p.x0)) * 4] : nullptr;
        return nullptr;
    };
    // Na ponta da orelha o rosto afina de propósito: ali ele apareceria do lado de fora.
    std::vector<u8> closed(role.size());
    for (usize i = 0; i < role.size(); ++i) closed[i] = role[i] == face_rig::kPartEars || role[i] == face_rig::kPartFace || role[i] == face_rig::kPartHairFront;
    const std::vector<f32> tip = character::trace::inner_distance(closed, W, H);
    u32 seam = 0, holes = 0, hidden = 0, red = 0;
    for (u32 y = 0; y < H; ++y)
        for (u32 x = 6; x + 6 < W; ++x) {
            const usize i = static_cast<usize>(y) * W + x;
            if (role[i] == face_rig::kPartEars && tip[i] > 12.0f && (role[i - 6] == face_rig::kPartFace || role[i + 6] == face_rig::kPartFace)) {
                ++seam;
                const u8* p = at(face_rig::kPartFace, x, y);
                holes += !p || p[3] < 200;
            }
            if (role[i] == face_rig::kPartHairFront || role[i] == face_rig::kPartFace) {
                const u8* p = at(face_rig::kPartHairBack, x, y);
                if (!p || p[3] < 250) continue;
                ++hidden;
                red += p[0] > 150 && p[1] < 70;
            }
        }
    std::printf("fresta %u/%u, fundo no cabelo escondido %u/%u ", holes, seam, red, hidden);
    AUREA_CHECK(seam > 50u);
    AUREA_CHECK(holes * 20u < seam);
    AUREA_CHECK(hidden > 1000u);
    AUREA_CHECK(red * 100u < hidden);
}

AUREA_TEST(Character, StrandsKeepTheirTipsAndGoOnBehindTheNeck) {
    constexpr u32 W = 720, H = 880;
    std::vector<u8> what, line;
    const std::vector<u8> px = lined_face(W, H, what, line, true);
    face_rig::PartLabels labels;
    face_rig::Anchors anchors;
    const bool found = character::scan_character(px.data(), W, H, nullptr, labels, anchors);
    AUREA_CHECK(found);
    if (!found) return;
    if (const char* f = std::getenv("AUREA_TEST_DUMP2")) if (FILE* o = std::fopen(f, "wb")) { std::fwrite(px.data(), 1, px.size(), o); std::fwrite(labels.role.data(), 1, labels.role.size(), o); std::fclose(o); }
    const auto hair = [](u8 r) { return r == face_rig::kPartHairFront || r == face_rig::kPartHairBack || r == face_rig::kPartSideLocks; };
    // A ponta: os dois lados do contorno se juntam e não sobra área lisa dentro dela.
    u32 tip = 0, kept = 0, cheek = 0, cheekKept = 0;
    for (u32 y = 530; y < H; ++y)
        for (u32 x = 0; x < W; ++x) {
            const usize i = static_cast<usize>(y) * W + x;
            if (what[i] != kInkStrand || (y >= 600 && y < 730)) continue;
            const bool mine = hair(labels.role[i]);
            if (y < 600) { ++cheek; cheekKept += mine; }
            else { ++tip; kept += mine; }
        }
    face_rig::PartSet set;
    const bool built = face_rig::build_parts(px.data(), W, H, anchors, labels, set);
    AUREA_CHECK(built);
    if (!built) return;
    const auto solid = [&](u32 x, u32 y) {
        for (const face_rig::Part& p : set.parts) {
            if (p.role != face_rig::kPartHairBack && p.role != face_rig::kPartSideLocks) continue;
            if (x >= p.x0 && y >= p.y0 && x < p.x0 + p.w && y < p.y0 + p.h && p.rgba[(static_cast<usize>(y - p.y0) * p.w + (x - p.x0)) * 4 + 3] > 200) return true;
        }
        return false;
    };
    // Atrás do pescoço, com mecha dos dois lados, não sobra furo por onde o fundo apareça.
    u32 neck = 0, open = 0;
    for (u32 y = 690; y < 720; ++y)
        for (u32 x = 304; x < 416; ++x) {
            if (what[static_cast<usize>(y) * W + x] != kInkNeck) continue;
            ++neck;
            open += !solid(x, y);
        }
    std::printf("\n    ponta %u/%u e %u/%u no cabelo, atras do pescoco %u/%u abertos ", kept, tip, cheekKept, cheek, open, neck);
    AUREA_CHECK(cheek > 60u);
    AUREA_CHECK(cheekKept * 100u > cheek * 90u);
    AUREA_CHECK(tip > 100u);
    AUREA_CHECK(kept * 100u > tip * 90u);
    AUREA_CHECK(neck > 1000u);
    AUREA_CHECK(open * 50u < neck);
}

AUREA_TEST(Character, HostileFacesAnchorsAndPinsStayInsideTheImage) {
    // Pontos arrastados para fora, rosto cortado pela borda, imagem de 16 px, vazia ou
    // só ruído: pode recusar, nunca sair da imagem nem devolver número que não existe.
    u32 seed = 0x51AB7u;
    const auto rnd = [&](f32 lo, f32 hi) {
        seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5;
        return lo + (hi - lo) * static_cast<f32>(seed >> 8) / 16777215.0f;
    };
    const u32 sizes[][2] = {{16, 16}, {17, 160}, {160, 17}, {97, 131}, {1, 1}, {3, 400}};
    u32 split = 0, traced = 0, built = 0;
    character::PersonMap map;   // cabelo em cima, rosto no meio, roupa embaixo, com ruído
    map.p.assign(static_cast<usize>(character::PersonMap::kSize) * character::PersonMap::kSize * character::kPersonClassCount, 0.02f);
    for (usize i = 0; i < map.p.size() / character::kPersonClassCount; ++i) {
        const usize y = i / character::PersonMap::kSize;
        map.p[i * character::kPersonClassCount + (y < 70 ? character::kPersonHair : y < 170 ? character::kPersonFace : character::kPersonClothes)] = rnd(0.5f, 0.9f);
    }
    for (const auto& s : sizes) {
        const u32 W = s[0], H = s[1];
        map.center = Vec2{0.5f * W, 0.5f * H};
        map.side = static_cast<f32>(std::max(W, H));
        for (u32 content = 0; content < 4; ++content) {
            std::vector<u8> px(static_cast<usize>(W) * H * 4);
            for (usize i = 0; i < px.size(); ++i)
                px[i] = content == 0 ? 0 : content == 1 ? 255 : content == 2 && i % 4 == 3 ? 255 : static_cast<u8>(rnd(0.0f, 255.9f));
            for (u32 round = 0; round < 6; ++round) {
                const f32 far_ = round < 2 ? 1.0f : 50.0f;
                const auto point = [&] { return round == 5 ? Vec2{0.0f, 0.0f} : Vec2{rnd(-far_, 1.0f + far_), rnd(-far_, 1.0f + far_)}; };
                const auto size = [&] { return round == 5 ? Vec2{0.0f, 0.0f} : Vec2{rnd(0.0f, 0.6f * far_), rnd(0.0f, 0.6f * far_)}; };
                face_rig::Anchors a;
                if (round) {
                    a.face = point(); a.faceR = size(); a.mouth = point(); a.mouthR = size(); a.neck = point(); a.hairTop = point();
                    for (u32 e = 0; e < 2; ++e) { a.eye[e] = point(); a.eyeR[e] = size(); }
                    for (auto& l : a.limb) { l.found = true; l.bends = round % 2 == 0; l.root = point(); l.mid = point(); l.end = point(); l.tip = point(); l.radius = size().x; }
                }
                face_rig::PartSet set;
                if (face_rig::split_parts(px.data(), W, H, a, set)) {
                    ++split;
                    for (const auto& part : set.parts)
                        AUREA_CHECK(part.w > 0 && part.h > 0 && part.x0 + part.w <= W && part.y0 + part.h <= H
                                    && part.rgba.size() == static_cast<usize>(part.w) * part.h * 4);
                    const face_rig::Rig rig = face_rig::rig_of(a, static_cast<f32>(W), static_cast<f32>(H));
                    face_rig::Pose pose;
                    const Vec2 q = face_rig::displace(rig, pose, Vec2{0.3f * W, 0.4f * H});
                    AUREA_CHECK(std::isfinite(q.x) && std::isfinite(q.y));
                }
                character::Face face;
                face.found = true;
                face.drawn = round % 2 == 1;
                const Vec2 c = round ? Vec2{rnd(-0.5f, 1.5f) * W, rnd(-0.5f, 1.5f) * H} : Vec2{0.5f * W, 0.5f * H};
                const f32 r = round == 5 ? 0.0f : (round == 4 ? 20.0f : 0.5f) * static_cast<f32>(std::min(W, H));
                for (auto& p : face.p) p = Vec3{c.x + rnd(-r, r), c.y + rnd(-r, r), rnd(-r, r)};
                character::Trace trace;
                if (character::trace_character(px.data(), W, H, face, map, round % 3 ? character::PersonMap{} : map, trace)) {
                    ++traced;
                    AUREA_CHECK(trace.role.size() == static_cast<usize>(W) * H);
                    const face_rig::Anchors found = trace.anchors;
                    face_rig::PartLabels labels = character::labels_from_trace(std::move(trace));
                    face_rig::PartSet parts;
                    built += face_rig::build_parts(px.data(), W, H, found, labels, parts);
                }
            }
        }
    }
    // Rosto de verdade (oval, olhos, boca e cores lisas) empurrado para fora da borda, minúsculo e enorme.
    for (u32 round = 0; round < 24; ++round) {
        const u32 W = round % 3 == 0 ? 64 : round % 3 == 1 ? 97 : 160, H = round % 2 ? 131 : 90;
        const f32 r = static_cast<f32>(std::min(W, H)) * (round % 4 == 0 ? 0.12f : round % 4 == 1 ? 0.3f : round % 4 == 2 ? 0.7f : 3.0f);
        const Vec2 c = round < 8 ? Vec2{0.5f * W, 0.5f * H} : Vec2{rnd(0.0f, 1.0f) * W, rnd(0.0f, 1.0f) * H};
        character::Face face;
        face.found = true;
        face.drawn = round % 2 == 1;
        for (auto& q : face.p) q = Vec3{c.x + rnd(-0.5f, 0.5f) * r, c.y + rnd(-0.5f, 0.5f) * r, 0.0f};
        const auto ring = [&](const auto& ids, Vec2 o, Vec2 e) {
            for (usize i = 0; i < ids.size(); ++i) {
                const f32 k = 6.2831853f * static_cast<f32>(i) / static_cast<f32>(ids.size());
                face.p[ids[i]] = Vec3{c.x + r * (o.x + e.x * std::sin(k)), c.y + r * (o.y - e.y * std::cos(k)), 0.0f};
            }
        };
        ring(character::face_oval(), Vec2{0.0f, 0.0f}, Vec2{0.8f, 1.0f});
        ring(character::eye_ring(0), Vec2{-0.35f, -0.1f}, Vec2{0.15f, 0.08f});
        ring(character::eye_ring(1), Vec2{0.35f, -0.1f}, Vec2{0.15f, 0.08f});
        ring(character::lips_ring(), Vec2{0.0f, 0.5f}, Vec2{0.2f, 0.06f});
        face.p[10] = Vec3{c.x, c.y - r, 0.0f};
        face.p[152] = Vec3{c.x, c.y + r, 0.0f};
        std::vector<u8> px(static_cast<usize>(W) * H * 4);
        for (u32 y = 0; y < H; ++y) for (u32 x = 0; x < W; ++x) {
            const f32 u = (static_cast<f32>(x) - c.x) / r, v = (static_cast<f32>(y) - c.y) / r;
            const bool skin = std::hypot(u / 0.8f, v) < 1.0f && v > -0.5f, hair = !skin && std::hypot(u, v + 0.2f) < 1.3f && v < 0.3f;
            const bool eye = skin && std::hypot((std::fabs(u) - 0.35f) / 0.15f, (v + 0.1f) / 0.08f) < 1.0f;
            const u8 rgb[3] = {static_cast<u8>(eye ? 30 : skin ? 235 : hair ? 70 : v > 0.9f ? 40 : 250),
                               static_cast<u8>(eye ? 40 : skin ? 195 : hair ? 40 : v > 0.9f ? 60 : 250),
                               static_cast<u8>(eye ? 90 : skin ? 170 : hair ? 30 : v > 0.9f ? 150 : 250)};
            u8* q = px.data() + (static_cast<usize>(y) * W + x) * 4;
            q[0] = rgb[0]; q[1] = rgb[1]; q[2] = rgb[2];
            q[3] = round % 5 == 0 && !skin && !hair && v <= 0.9f ? 0 : 255;
        }
        map.center = c;
        map.side = 3.0f * r;
        character::Trace trace;
        if (!character::trace_character(px.data(), W, H, face, map, map, trace)) continue;
        ++traced;
        AUREA_CHECK(trace.role.size() == static_cast<usize>(W) * H);
        const face_rig::Anchors found = trace.anchors;
        face_rig::PartLabels labels = character::labels_from_trace(std::move(trace));
        face_rig::PartSet parts;
        if (!face_rig::build_parts(px.data(), W, H, found, labels, parts)) continue;
        ++built;
        for (const auto& part : parts.parts)
            AUREA_CHECK(part.w > 0 && part.h > 0 && part.x0 + part.w <= W && part.y0 + part.h <= H
                        && part.rgba.size() == static_cast<usize>(part.w) * part.h * 4);
    }
    // Malha: pinos em cima uns dos outros, fora da camada, raio zero, todos os tipos.
    for (u32 round = 0; round < 60; ++round) {
        const f32 w = round % 3 ? rnd(1.0f, 4000.0f) : 1.0f, h = round % 4 ? rnd(1.0f, 4000.0f) : 1.0f;
        puppet::Mesh mesh;
        puppet::build_mesh(w, h, static_cast<u32>(rnd(0.0f, 1500.0f)), rnd(0.0f, 100.0f), mesh);
        std::vector<puppet::Pin> pins(1 + round % puppet::kMaxPins);
        for (auto& p : pins) {
            p.rest = round % 5 == 0 ? Vec2{w * 0.5f, h * 0.5f} : Vec2{rnd(-w, 2 * w), rnd(-h, 2 * h)};
            p.pos = Vec2{rnd(-50 * w, 50 * w), rnd(-50 * h, 50 * h)};
            p.type = static_cast<u32>(rnd(0.0f, static_cast<f32>(puppet::kPinTypeCount) - 0.01f));
            p.angle = rnd(-12.0f, 12.0f); p.amount = rnd(-1.0f, 1.0f); p.radius = round % 2 ? 0.0f : rnd(0.0f, w);
        }
        std::vector<Vec2> out;
        puppet::deform(mesh, pins, round % 7 == 0 ? 1.0f : rnd(0.0f, 1.0f), out);
        std::vector<u32> order;
        puppet::draw_order(mesh, pins, order);
        bool finite = out.size() == mesh.rest.size();
        for (const Vec2& v : out) finite &= std::isfinite(v.x) && std::isfinite(v.y);
        AUREA_CHECK(finite);
        for (const u32 t : order) if (t * 3 >= mesh.tris.size()) { AUREA_CHECK(false); break; }
    }
    std::printf("%u recortes, %u autotraces, %u montagens; ", split, traced, built);
    AUREA_CHECK(split > 0u && traced > 0u && built > 0u);
}

// -----------------------------------------------------------------------------
//  Corrigir partes e criar sem animação (24/12/2026)
// -----------------------------------------------------------------------------
AUREA_TEST(Character, PaintingAPartMovesOnlyThatPieceAndKeepsTheDrawing) {
    constexpr u32 W = 360, H = 440;
    face_rig_fixture::Truth truth;
    const std::vector<u8> px = face_rig_fixture::anime_face(W, H, truth);
    face_rig::PartSet set;
    face_rig::Anchors anchors;
    AUREA_CHECK_EQ(face_rig::auto_place(px.data(), W, H, anchors), 2u);
    AUREA_CHECK(face_rig::split_parts(px.data(), W, H, anchors, set));
    std::vector<f32> before;
    face_rig::composite_parts(set, before);
    face_rig::PartEditor edit;
    AUREA_CHECK(edit.open(face_rig::PartSet{set}, face_rig::rig_of(anchors, W, H)));
    // Um ponto do cabelo da frente vira acessório (o laço que a separação confundiu).
    Vec2 at{};
    for (u32 y = 0; y < H && at.x == 0.0f; ++y)
        for (u32 x = W / 4; x < 3 * W / 4; ++x) {
            bool all = true;
            for (i32 d = -14; d <= 14 && all; d += 7)
                for (i32 e = -14; e <= 14 && all; e += 7) all = edit.role_at(static_cast<i32>(x) + d, static_cast<i32>(y) + e) == face_rig::kPartHairFront;
            if (all) { at = Vec2{static_cast<f32>(x), static_cast<f32>(y)}; break; }
        }
    AUREA_CHECK(at.x > 0.0f);
    AUREA_CHECK(!edit.changed());
    AUREA_CHECK(edit.stroke(at, at, 10.0f, face_rig::kPartAccessory, false, true));
    AUREA_CHECK(edit.stroke(at, at + Vec2{4.0f, 0.0f}, 10.0f, face_rig::kPartAccessory, false, false));
    edit.lift(10.0f);
    AUREA_CHECK_EQ(edit.steps(), 1u);
    AUREA_CHECK_EQ(edit.role_at(static_cast<i32>(at.x), static_cast<i32>(at.y)), static_cast<u32>(face_rig::kPartAccessory));
    // Desfazer e pintar de novo dá o mesmo.
    AUREA_CHECK(edit.undo());
    AUREA_CHECK(!edit.changed());
    AUREA_CHECK(edit.stroke(at, at, 10.0f, face_rig::kPartAccessory, false, true));
    edit.lift(10.0f);
    std::vector<u8> look(W * H * 4);
    edit.view(face_rig::kPartAccessory, W, H, look.data());
    const usize mid = (static_cast<usize>(at.y) * W + static_cast<usize>(at.x)) * 4;
    AUREA_CHECK(std::abs(static_cast<i32>(look[mid]) - static_cast<i32>(px[mid])) <= 2);
    std::vector<u32> touched;
    AUREA_CHECK(edit.apply(touched));
    AUREA_CHECK(std::find(touched.begin(), touched.end(), static_cast<u32>(face_rig::kPartAccessory)) != touched.end());
    AUREA_CHECK(touched.size() <= 4);
    std::vector<f32> after;
    face_rig::composite_parts(edit.set(), after);
    f32 worst = 0.0f;
    for (usize i = 0; i < after.size(); ++i) worst = std::max(worst, std::fabs(after[i] - before[i]));
    std::printf("\n    %zu partes tocadas, erro da soma %.4f ", touched.size(), worst);
    AUREA_CHECK(worst < 0.02f);
    // O que não foi tocado continua byte a byte.
    for (const face_rig::Part& p : set.parts) {
        if (std::find(touched.begin(), touched.end(), p.role) != touched.end()) continue;
        const auto it = std::find_if(edit.set().parts.begin(), edit.set().parts.end(), [&](const face_rig::Part& q) { return q.role == p.role; });
        AUREA_CHECK(it != edit.set().parts.end() && it->rgba == p.rgba);
    }
    // Tirar do personagem: some da soma.
    AUREA_CHECK(edit.stroke(at, at, 6.0f, face_rig::PartEditor::kErase, false, true));
    edit.lift(6.0f);
    AUREA_CHECK(edit.apply(touched));
    face_rig::composite_parts(edit.set(), after);
    if (!edit.has(face_rig::kPartBackground)) AUREA_CHECK_NEAR(after[mid + 3], 0.0f, 1e-3f);
}

AUREA_TEST(Character, CanBeBornStillAndHaveItsPartsCorrectedInOneUndoStep) {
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
    AUREA_CHECK(!e.character_parts_open(*img).ok());   // ainda não é personagem
    const auto made = e.character_create(*img, false);
    AUREA_CHECK(made.ok());
    if (!made.ok()) { e.shutdown(); return; }
    std::array<f32, Engine::kCharacterFloats> q{};
    (void)e.query_character(*made, q.data(), Engine::kCharacterFloats);
    for (const u32 p : {face_rig::kAutoBlink, face_rig::kIdle, face_rig::kBreathing}) AUREA_CHECK_EQ(q[Engine::kCharacterHeader + p], 0.0f);
    AUREA_CHECK(e.character_parts_open(*made).ok());
    u32 info[Engine::kPartsInfo]{};
    AUREA_CHECK(e.character_parts_info(info));
    AUREA_CHECK_EQ(info[0], 360u);
    AUREA_CHECK_EQ(info[3], 0u);
    const auto inner = [&]() -> const Composition* {
        const auto& timeline = e.project()->timeline();
        const Layer* rig = timeline.composition(timeline.current())->layer(LayerId::unpack(*made));
        return rig ? timeline.composition(rig->nested.composition) : nullptr;
    };
    const u32 before = inner()->layers().count();
    const u64 state = [&] { u64 h = 0; inner()->layers().for_each([&](LayerId, const Layer& l) { h = h * 31 + l.source.pack(); }); return h; }();
    // Um pedaço do cabelo vira acessório, que ainda não existia.
    const bool had = (info[4] >> face_rig::kPartAccessory) & 1u;
    const f32 x = truth.face.x / 360.0f, y = (truth.face.y - 0.8f * truth.faceR.y) / 440.0f;
    AUREA_CHECK(e.character_parts_role_at(x, y) != 255u);
    AUREA_CHECK(e.character_parts_stroke(x, y, x, y, 0.03f, face_rig::kPartAccessory, false, 0));
    AUREA_CHECK(e.character_parts_stroke(x, y, x, y, 0.03f, face_rig::kPartAccessory, false, 2));
    const auto done = e.character_parts_apply();
    AUREA_CHECK(done.ok());
    AUREA_CHECK(done.ok() && *done >= 2u);
    AUREA_CHECK_EQ(inner()->layers().count(), before + (had ? 0u : 1u));
    AUREA_CHECK_EQ(e.character_parts_role_at(x, y), static_cast<u32>(face_rig::kPartAccessory));
    AUREA_CHECK(e.character_parts_info(info));
    AUREA_CHECK_EQ(info[3], 0u);
    // Reaberto, o motor lê das partes gravadas o que a pessoa pintou.
    AUREA_CHECK(e.character_parts_open(*made).ok());
    AUREA_CHECK_EQ(e.character_parts_role_at(x, y), static_cast<u32>(face_rig::kPartAccessory));
    Command u;
    u.type = CommandType::Undo;
    AUREA_CHECK(e.apply_command(u).ok());
    AUREA_CHECK_EQ(inner()->layers().count(), before);
    const u64 back = [&] { u64 h = 0; inner()->layers().for_each([&](LayerId, const Layer& l) { h = h * 31 + l.source.pack(); }); return h; }();
    AUREA_CHECK_EQ(back, state);
    e.character_parts_close();
    AUREA_CHECK(!e.character_parts_info(info));
    e.shutdown();
}
