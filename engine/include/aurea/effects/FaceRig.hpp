#pragma once
// =============================================================================
//  Aurea / effects / FaceRig.hpp
//
//  "Rig 2D de rosto" (`aurea.rig.face`): o rosto de QUALQUER imagem (foto ou
//  anime) anima por parâmetros, como um rig de parâmetros 2D — virar, acenar,
//  inclinar, abrir/fechar cada olho, abrir a boca, sorrir, sobrancelhas, corpo
//  e respiração. Sem IA: os pontos (âncoras) saem dos pixels da camada
//  (`auto_place`) ou da mão do usuário ("Ajustar pontos").
//
//  A deformação é um campo analítico (`displace`) avaliado nos vértices de uma
//  grade densa que segue as linhas dos olhos e da boca; a GPU desenha a grade
//  num passe só (shaders/effects/face_rig.*). O mesmo cálculo serve aos testes
//  e ao palco. Tudo em px da camada; as âncoras ficam nos parâmetros ocultos em
//  FRAÇÃO da caixa da camada (a mesma pose em qualquer resolução).
// =============================================================================
#include "aurea/core/Math.hpp"
#include "aurea/core/Types.hpp"

#include <vector>

namespace aurea::face_rig {

inline constexpr const char* kFaceRigKey = "aurea.rig.face";

/// Índices dos parâmetros (ordem gravada no projeto: só cresce no fim).
enum Param : u32 {
    kTurn = 0,        ///< virar a cabeça (graus, −30..30; + = para a direita da imagem)
    kNod,             ///< acenar (graus; + = olhar para baixo)
    kTilt,            ///< inclinar (graus; + = horário na tela)
    kEyeOpenLeft,     ///< olho do lado ESQUERDO da imagem, 0..1
    kEyeOpenRight,    ///< olho do lado direito da imagem, 0..1
    kMouthOpen,       ///< 0..1
    kSmile,           ///< −1..1
    kBrowLeft,        ///< −1..1 (+ = sobe)
    kBrowRight,
    kBodySway,        ///< graus, −10..10
    kBreathing,       ///< quantidade 0..1
    kBreathingRate,   ///< respirações por minuto
    // --- Âncoras (ocultas, fração da camada) ---------------------------------
    kFaceCenter,
    kFaceSize,        ///< raios (x, y) da elipse do rosto
    kEyeLeft,
    kEyeLeftSize,     ///< meia largura, meia altura
    kEyeRight,
    kEyeRightSize,
    kMouth,
    kMouthSize,
    kNeck,            ///< queixo/pescoço: pivô da inclinação
    kHairTop,         ///< topo do cabelo
    kPlaced,          ///< 0 = padrão, 1 = só olhos achados, 2 = olhos e boca, 3 = ajustado à mão
    // --- v2: partes separadas (FaceRigParts.hpp) ---------------------------------
    kHairPhysics,     ///< "Física do cabelo" 0..1 (só no Controle do rig)
    kPartsRig,        ///< oculto: 1 = este efeito é o Controle do rig das partes
    // --- Aurea Live2D ------------------------------------------------------------
    kGazeX,           ///< olhar para os lados, −1..1 (+ = direita da imagem)
    kGazeY,           ///< olhar para cima/baixo, −1..1 (+ = baixo)
    kAutoBlink,       ///< piscar sozinho, 0..1
    kIdle,            ///< "Vida": balanço leve sem keyframes, 0..1
    // --- Corpo inteiro: braços e pernas (esquerdo = lado esquerdo da IMAGEM) -------
    kArmLiftLeft,     ///< graus; + = afasta do corpo
    kArmLiftRight,
    kElbowLeft,       ///< graus; + = dobra
    kElbowRight,
    kHandLeft,        ///< graus; + = para fora
    kHandRight,
    kLegLiftLeft,
    kLegLiftRight,
    kKneeLeft,
    kKneeRight,
    kFootLeft,
    kFootRight,
    kLimbPoints,      ///< ocultos, fração da camada: raiz, meio, ponta e extremidade dos 4 membros
    kArmSize = kLimbPoints + 16,   ///< oculto: meia largura dos braços (esquerdo, direito), fração da largura
    kLegSize,         ///< oculto: meia largura das pernas
    kLimbsFound,      ///< oculto: bits 0–3 = membro separado (braço E, braço D, perna E, perna D); 4–7 = cotovelo/joelho; 8–11 = mão/pé
    // --- Cabelo puxado (quadradinho do palco) ---------------------------------------
    kHairPullX,       ///< −1..1 (+ = direita da imagem)
    kHairPullY,       ///< −1..1 (+ = baixo)
    kMouthForm,       ///< −1 redonda ("o", "u") .. 0 a do desenho .. 1 esticada ("i", "e")
    kParamCount,
};

/// Membros do corpo, na ordem dos parâmetros.
enum Limb : u32 { kArmLeft = 0, kArmRight, kLegLeft, kLegRight, kLimbCount };
/// Os ossos de um membro em repouso.
struct LimbBones {
    Vec2 root{}, mid{}, end{}, tip{};   ///< ombro/quadril, cotovelo/joelho, punho/tornozelo, ponta
    f32 radius = 0.0f;                  ///< meia largura
    bool found = false, bends = false, hand = false;
};

inline constexpr u32 kFirstAnchor = kFaceCenter;
inline constexpr u32 kAnchorCount = kHairTop - kFaceCenter + 1;   // 10 pontos
/// Alças do palco: o centro/canto de cada parte (fração da camada).
enum Handle : u32 {
    kHandleFace = 0,      ///< centro do rosto
    kHandleFaceEdge,      ///< canto da elipse (centro + raios)
    kHandleEyeLeft,
    kHandleEyeLeftEdge,
    kHandleEyeRight,
    kHandleEyeRightEdge,
    kHandleMouth,
    kHandleMouthEdge,
    kHandleNeck,
    kHandleHairTop,
    kHandleCount,
};

/// O rig em px da camada.
struct Rig {
    Vec2 face{}, faceR{};
    Vec2 eye[2]{}, eyeR[2]{};    ///< 0 = esquerda da imagem, 1 = direita
    Vec2 mouth{}, mouthR{};
    Vec2 neck{}, hairTop{};
    f32 width = 1.0f, height = 1.0f;   ///< caixa da camada
    LimbBones limb[kLimbCount];
};

/// Pose no instante (ângulos em radianos; respiração já avaliada no tempo).
struct Pose {
    f32 turn = 0.0f, nod = 0.0f, tilt = 0.0f;
    f32 eyeOpen[2] = {1.0f, 1.0f};
    f32 mouthOpen = 0.0f, smile = 0.0f;
    f32 mouthForm = 0.0f;   ///< −1 redonda .. 1 esticada
    f32 brow[2] = {0.0f, 0.0f};
    f32 sway = 0.0f;
    f32 breath = 0.0f;   ///< deslocamento da respiração agora, em fração do raio y do rosto
    Vec2 gaze{};         ///< −1..1
    f32 limb[kLimbCount][3] = {};   ///< raiz, meio e ponta (rad)
};

/// Âncoras em fração da camada (o que os parâmetros guardam).
struct Anchors {
    Vec2 face{0.5f, 0.45f}, faceR{0.30f, 0.33f};
    Vec2 eye[2]{{0.38f, 0.40f}, {0.62f, 0.40f}};
    Vec2 eyeR[2]{{0.060f, 0.045f}, {0.060f, 0.045f}};
    Vec2 mouth{0.5f, 0.58f}, mouthR{0.050f, 0.016f};
    Vec2 neck{0.5f, 0.80f}, hairTop{0.5f, 0.04f};
    LimbBones limb[kLimbCount];      ///< raio em fração da LARGURA
};

/// Os membros guardados nos parâmetros: `get(i)` = o parâmetro como Vec2.
template <class Get>
void limbs_from(Get&& get, LimbBones (&limb)[kLimbCount]) noexcept {
    const u32 bits = static_cast<u32>(clampf(get(kLimbsFound).x, 0.0f, 4095.0f) + 0.5f);
    for (u32 l = 0; l < kLimbCount; ++l) {
        LimbBones& b = limb[l];
        b.found = (bits >> l & 1u) != 0u;
        b.bends = (bits >> (4u + l) & 1u) != 0u;
        b.hand = (bits >> (8u + l) & 1u) != 0u;
        b.root = get(kLimbPoints + 4u * l);
        b.mid = get(kLimbPoints + 4u * l + 1u);
        b.end = get(kLimbPoints + 4u * l + 2u);
        b.tip = get(kLimbPoints + 4u * l + 3u);
        const Vec2 size = get(l < kLegLeft ? kArmSize : kLegSize);
        b.radius = (l & 1u) ? size.y : size.x;
    }
}
/// As âncoras guardadas nos parâmetros: `get(i)` = o parâmetro como Vec2.
template <class Get>
[[nodiscard]] Anchors anchors_from(Get&& get) noexcept {
    Anchors a;
    a.face = get(kFaceCenter);
    a.faceR = get(kFaceSize);
    a.eye[0] = get(kEyeLeft);
    a.eyeR[0] = get(kEyeLeftSize);
    a.eye[1] = get(kEyeRight);
    a.eyeR[1] = get(kEyeRightSize);
    a.mouth = get(kMouth);
    a.mouthR = get(kMouthSize);
    a.neck = get(kNeck);
    a.hairTop = get(kHairTop);
    limbs_from(get, a.limb);
    return a;
}
/// O inverso: `put(i, Vec2)`.
template <class Put>
void limbs_to(Put&& put, const LimbBones (&limb)[kLimbCount]) noexcept {
    u32 bits = 0;
    for (u32 l = 0; l < kLimbCount; ++l) {
        const LimbBones& b = limb[l];
        bits |= (b.found ? 1u : 0u) << l | (b.found && b.bends ? 1u : 0u) << (4u + l) | (b.found && b.hand ? 1u : 0u) << (8u + l);
        put(kLimbPoints + 4u * l, b.root);
        put(kLimbPoints + 4u * l + 1u, b.mid);
        put(kLimbPoints + 4u * l + 2u, b.end);
        put(kLimbPoints + 4u * l + 3u, b.tip);
    }
    put(kArmSize, Vec2{limb[kArmLeft].radius, limb[kArmRight].radius});
    put(kLegSize, Vec2{limb[kLegLeft].radius, limb[kLegRight].radius});
    put(kLimbsFound, Vec2{static_cast<f32>(bits), 0.0f});
}

/// Âncoras proporcionais de uma caixa de rosto (fração): olhos a 42 % da altura
/// e a 30 %/70 % da largura, boca a 70 %. É o padrão e o plano B da busca.
[[nodiscard]] Anchors proportional_anchors(f32 x0, f32 y0, f32 x1, f32 y1) noexcept;
[[nodiscard]] Rig rig_of(const Anchors& a, f32 width, f32 height) noexcept;
[[nodiscard]] bool is_neutral(const Pose& p) noexcept;
/// Respiração no instante (`seconds`): 0..amount, começando em 0.
[[nodiscard]] f32 breath_at(f32 amount, f32 perMinute, f64 seconds) noexcept;

/// Fechamento da piscada automática no instante (0 aberto..1 fechado): intervalos
/// irregulares, mas sempre os mesmos (prévia = export).
[[nodiscard]] f32 blink_at(f32 amount, f64 seconds) noexcept;
/// Soma o balanço de "Vida" à pose.
void add_idle(Pose& pose, f32 amount, f64 seconds) noexcept;

/// Pose dos parâmetros: `f(i)` = valor do parâmetro `i` no instante.
template <class Get>
[[nodiscard]] Pose pose_from(Get&& f, f64 seconds) noexcept {
    Pose p;
    p.turn = clampf(f(kTurn), -60.0f, 60.0f) * kDeg2Rad;
    p.nod = clampf(f(kNod), -60.0f, 60.0f) * kDeg2Rad;
    p.tilt = clampf(f(kTilt), -60.0f, 60.0f) * kDeg2Rad;
    const f32 open = 1.0f - blink_at(f(kAutoBlink), seconds);
    p.eyeOpen[0] = clampf(f(kEyeOpenLeft), 0.0f, 1.5f) * open;   // > 1 = arregalado
    p.eyeOpen[1] = clampf(f(kEyeOpenRight), 0.0f, 1.5f) * open;
    p.mouthOpen = saturate(f(kMouthOpen));
    p.smile = clampf(f(kSmile), -1.0f, 1.0f);
    p.mouthForm = clampf(f(kMouthForm), -1.0f, 1.0f);
    p.brow[0] = clampf(f(kBrowLeft), -1.0f, 1.0f);
    p.brow[1] = clampf(f(kBrowRight), -1.0f, 1.0f);
    p.sway = clampf(f(kBodySway), -30.0f, 30.0f) * kDeg2Rad;
    p.breath = breath_at(f(kBreathing), f(kBreathingRate), seconds);
    p.gaze = Vec2{clampf(f(kGazeX), -1.0f, 1.0f), clampf(f(kGazeY), -1.0f, 1.0f)};
    for (u32 side = 0; side < 2; ++side) {
        p.limb[kArmLeft + side][0] = clampf(f(kArmLiftLeft + side), -180.0f, 180.0f) * kDeg2Rad;
        p.limb[kArmLeft + side][1] = clampf(f(kElbowLeft + side), -150.0f, 150.0f) * kDeg2Rad;
        p.limb[kArmLeft + side][2] = clampf(f(kHandLeft + side), -90.0f, 90.0f) * kDeg2Rad;
        p.limb[kLegLeft + side][0] = clampf(f(kLegLiftLeft + side), -90.0f, 90.0f) * kDeg2Rad;
        p.limb[kLegLeft + side][1] = clampf(f(kKneeLeft + side), -120.0f, 120.0f) * kDeg2Rad;
        p.limb[kLegLeft + side][2] = clampf(f(kFootLeft + side), -60.0f, 60.0f) * kDeg2Rad;
    }
    add_idle(p, f(kIdle), seconds);
    return p;
}

/// Ponto deformado do ponto de repouso `p` (px da camada). Pose neutra = `p`.
[[nodiscard]] Vec2 displace(const Rig& rig, const Pose& pose, Vec2 p) noexcept;

// --- Peças do campo, também usadas pelas partes separadas (FaceRigParts) ----
/// Linhas do olho em repouso: faixa de pele acima, topo (cílios), linha de baixo.
struct EyeLines {
    f32 band, top, low;
};
[[nodiscard]] EyeLines eye_lines(Vec2 center, Vec2 radius) noexcept;
/// Profundidade (fração do raio do rosto) da superfície em `p` (virar/acenar).
[[nodiscard]] f32 depth_at(const Rig& rig, Vec2 p) noexcept;
/// Deslocamento vertical da boca (abrir e sorrir) no ponto `p`.
/// Quanto a boca abre no total (px) com `open` (0..1): 15 % para cima, 85 % para baixo.
[[nodiscard]] f32 mouth_drop(const Rig& rig, f32 open) noexcept;
[[nodiscard]] f32 mouth_dy(const Rig& rig, f32 open, f32 smile, Vec2 p) noexcept;
/// Deslocamento vertical da sobrancelha do olho `eye` no ponto `p`.
[[nodiscard]] f32 brow_dy(const Rig& rig, u32 eye, f32 brow, Vec2 p) noexcept;

/// Grade de repouso: linhas uniformes mais as linhas-chave dos olhos, da
/// sobrancelha e da boca (a dobra do campo cai em cima de uma linha da grade —
/// olho pequeno de foto também fecha certo). `xs`/`ys` em px, crescentes.
void grid_lines(const Rig& rig, u32 uniform, std::vector<f32>& xs, std::vector<f32>& ys);

/// Busca das âncoras nos pixels (RGBA8 sem pré-multiplicar, `w`×`h`). Sem IA:
/// silhueta pelo alfa, pele, o par de manchas escuras mais simétrico no alto do
/// rosto (olhos) e uma mancha escura/vermelha horizontal abaixo (boca).
/// Devolve 2 = olhos e boca, 1 = só olhos, 0 = proporções (plano B).
u32 auto_place(const u8* rgba, u32 w, u32 h, Anchors& out);

} // namespace aurea::face_rig
