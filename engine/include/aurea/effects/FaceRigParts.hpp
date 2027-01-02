#pragma once
// =============================================================================
//  Aurea / effects / FaceRigParts.hpp
//
//  Rig 2D de rosto v2 — "separar em partes": como um artista de rig 2D, a
//  imagem da camada vira uma camada por parte (cabelo de trás, corpo,
//  pescoço, rosto, olhos em branco/íris/cílios, sobrancelhas, nariz, boca,
//  franja, mechas, óculos), com o que fica ESCONDIDO atrás de cada parte
//  preenchido (pele sob os olhos e a franja, cabelo atrás do rosto, roupa sob
//  as mechas). Sem IA: cores (Lab) + as âncoras do v1 + topologia.
//
//  As partes somam de volta a imagem: compor todas, de trás para a frente, na
//  pose de repouso, reproduz a entrada (o teste mede). A animação usa os mesmos
//  parâmetros do `aurea.rig.face` (lidos do "Controle do rig"), cada parte com
//  a sua profundidade, mais a física do cabelo (mola amortecida avaliada numa
//  janela fixa de tempo: o mesmo quadro dá sempre o mesmo resultado).
// =============================================================================
#include "aurea/effects/FaceRig.hpp"

#include <cmath>
#include <functional>
#include <vector>

namespace aurea::face_rig {

inline constexpr const char* kFaceRigPartKey = "aurea.rig.part";

/// Papel de uma parte. A ORDEM é a de desenho (de trás para a frente) e é
/// gravada no projeto (parâmetro "role" do aurea.rig.part): só cresce no fim.
enum PartRole : u32 {
    kPartBackground = 0,   ///< fundo de foto sem transparência
    kPartHairBack,
    kPartBody,
    kPartNeck,
    kPartFace,             ///< pele do rosto
    kPartEars,
    kPartEyeWhiteL,        ///< L = lado esquerdo da IMAGEM (como face_rig::kEyeOpenLeft)
    kPartEyeWhiteR,
    kPartIrisL,
    kPartIrisR,
    kPartLashL,            ///< cílios / pálpebra de cima
    kPartLashR,
    kPartBrowL,
    kPartBrowR,
    kPartNose,
    kPartMouth,            ///< lábios + miolo
    kPartHairFront,        ///< franja
    kPartSideLocks,        ///< mechas na frente do rosto e dos ombros
    kPartGlasses,
    kPartAccessory,        ///< laço, presilha, chapéu: preso à cabeça
    // Corpo inteiro (FaceRigLimbs.hpp). A ordem de DESENHO deles é a da lista de
    // partes: perna atrás do corpo, braço na frente dele (ou de tudo).
    kPartArmLeft,          ///< com a mão
    kPartArmRight,
    kPartLegLeft,          ///< com o pé
    kPartLegRight,
    kPartRoleCount,
};

/// Parâmetros do `aurea.rig.part` (cada camada de parte). A ordem é gravada
/// no projeto: só cresce no fim.
enum PartParam : u32 {
    kPartParamRole = 0,      ///< oculto: PartRole
    kPartParamDepth,         ///< profundidade (paralaxe), animável
    kPartParamController,    ///< camada "Controle do rig" (nulo com o aurea.rig.face)
    kPartParamOrigin,        ///< oculto: canto do recorte na imagem original (px)
    kPartParamFullSize,      ///< oculto: tamanho da imagem original (px)
    kPartParamLid,           ///< oculto: abertura medida do olho (PartSet::lid)
    kPartParamMouthKind,     ///< oculto: boca: x = MouthKind, y = espessura do traço / altura dos lábios (px); cílios: x = 1 num desenho, y = a cor do traço (RGB565)
    kPartParamMouthLine,     ///< oculto: linha entre os lábios: inclinação e curva (frações da meia largura)
    kPartParamFrame,         ///< oculto: x = 1 quando a imagem tem fundo: nada passa da moldura dela; y = giro da moldura (rad)
    kPartParamFrameSize,     ///< oculto: tamanho da imagem antes de girar (px): a moldura, centrada na girada
    // Olho de desenho em peças (EyeShape, px da imagem original), nas peças do olho; tudo
    // 0 = projeto antigo ou olho sem cílio.
    kPartParamEyeSpan,       ///< oculto: meio e meia largura da abertura
    kPartParamEyeArc,        ///< oculto: topo da abertura e linha de baixo, no meio
    kPartParamEyeBend,       ///< oculto: inclinação e curva da borda de cima
    kPartParamEyePen,        ///< oculto: altura do cílio (x); y = 1: olho redondo
    kPartParamEyeTip0,       ///< oculto: 1ª ponta do cílio: raiz (u da borda), largura (em meias larguras do olho)
    kPartParamEyeTip0To,     ///< oculto: da raiz à ponta (em meias larguras)
    kPartParamEyeTip1,
    kPartParamEyeTip1To,
    // Boca que já nasce aberta num desenho (MouthCut, px da imagem original), na peça da
    // boca; tudo 0 = projeto antigo ou boca que não se deixou medir.
    kPartParamMouthSpan,     ///< oculto: meio e meia largura
    kPartParamMouthChord,    ///< oculto: linha entre os cantos: altura no meio e inclinação
    kPartParamMouthRise,     ///< oculto: quanto a borda de cima sobe e a de baixo desce dessa linha
    kPartParamMouthUp,       ///< oculto: forma da borda de cima
    kPartParamMouthLow,      ///< oculto: forma da borda de baixo
    kPartParamMouthPen,      ///< oculto: traço do contorno
    kPartParamMouthTeeth,    ///< oculto: dentes: altura no meio e quanto cresce até os cantos
    kPartParamMouthTongue,   ///< oculto: língua: altura e meia largura
    kPartParamMouthInk,      ///< oculto: cor do traço e do miolo (RGB565)
    kPartParamMouthFill,     ///< oculto: cor dos dentes e da língua (RGB565)
    kPartParamCount,
};

/// Nome da parte em português (nome da camada criada).
[[nodiscard]] const char* part_name(u32 role) noexcept;
/// Profundidade padrão da parte (paralaxe ao virar/acenar; em raios do rosto).
[[nodiscard]] f32 part_default_depth(u32 role) noexcept;
[[nodiscard]] bool part_is_hair(u32 role) noexcept;
/// Parte da cabeça (gira com "Inclinar" em volta do pescoço)?
[[nodiscard]] bool part_in_head(u32 role) noexcept;

/// Uma parte: recorte RGBA8 de alfa reto, na caixa (x0, y0, w, h) da imagem.
struct Part {
    u32 role = kPartFace;
    u32 x0 = 0, y0 = 0, w = 0, h = 0;
    std::vector<u8> rgba;
};

/// Como a boca do desenho abre.
enum MouthKind : u32 {
    kMouthLegacy = 0,   ///< projeto antigo: a faixa da linha estica
    kMouthLine,         ///< boca fechada num traço
    kMouthLips,         ///< boca fechada com lábios (foto)
    kMouthDrawnOpen,    ///< já aberta na imagem
};

/// A boca aberta do desenho (px da imagem original). Com u = -1..1 de canto a canto, a
/// linha dos cantos é y + slope·u; a borda de cima fica `rise` acima dela e a de baixo
/// `fall` abaixo, cada uma com a forma (1 - |u|^a)^b. Mexendo, o desenho é refeito com
/// outra forma e as mesmas cores, dentes e traço: nada estica.
struct MouthCut {
    f32 x = 0.0f, half = 0.0f;       ///< half 0 = não medida
    f32 y = 0.0f, slope = 0.0f;
    f32 rise = 0.0f, fall = 0.0f;
    Vec2 up{2.0f, 1.0f}, low{2.0f, 1.0f};
    f32 pen = 0.0f;
    Vec2 teeth{}, tongue{};
    u16 ink = 0, inside = 0, enamel = 0, flesh = 0;   ///< RGB565
    [[nodiscard]] bool ok() const noexcept { return half > 2.0f && rise + fall > 2.0f; }
};

/// A forma da boca agora (px da imagem original).
struct MouthPose {
    f32 half = 0.0f, y = 0.0f, slope = 0.0f, lift = 0.0f;   ///< lift: os cantos sobem lift·(u² - 0,4)
    f32 rise = 0.0f, fall = 0.0f;
    Vec2 up{}, low{}, teeth{}, tongue{};
    f32 act = 0.0f;                  ///< 0 = a própria imagem
};

/// A boca medida na parte separada (px da imagem original).
struct MouthShape {
    u32 kind = kMouthLegacy;
    Vec2 center{};            ///< meio da linha entre os lábios
    f32 half = 0.0f;          ///< meia largura
    f32 slope = 0.0f, curve = 0.0f;   ///< y = center.y + half·(slope·u + curve·u²), u = -1..1
    f32 thick = 0.0f;         ///< espessura do traço, ou altura dos lábios
    MouthCut cut;             ///< kMouthDrawnOpen num desenho
};

/// O olho de desenho medido (px da imagem original). A borda de baixo da pálpebra de
/// cima, com u = -1..1 de canto a canto: y = top + slope·u + bend·u². Fechando, ela desce
/// até `low`, presa nos cantos: a pele cobre, o cílio anda inteiro, o olho não deforma.
struct EyeShape {
    f32 x = 0.0f, half = 0.0f;       ///< meio e meia largura da abertura; half 0 = não medido
    f32 top = 0.0f, low = 0.0f;      ///< no meio: borda de cima e linha de baixo
    f32 slope = 0.0f, bend = 0.0f;
    f32 pen = 0.0f;                  ///< altura do cílio acima da borda
    bool round = false;              ///< olho redondo de contorno fino: no lugar de u², o arco de elipse (lid_curve)
    Vec2 tip[2]{}, tipTo[2]{};       ///< pontas de fora do cílio: raiz (u) e largura; da raiz à ponta. Em meias larguras; largura 0 = não há
    bool fold = false;               ///< a dobra da pálpebra anda na peça do cílio
    [[nodiscard]] bool ok() const noexcept { return half > 0.5f && low - top > 1.0f; }
};

struct PartSet {
    u32 width = 0, height = 0;     ///< tamanho da imagem original
    std::vector<Part> parts;       ///< só as partes não vazias, na ordem de desenho
    /// Papel dominante de cada pixel (diagnóstico/testes; 255 = transparente).
    std::vector<u8> labels;
    bool glasses = false;
    /// Abertura medida de cada olho (topo e linha de baixo do branco + íris), em
    /// frações do raio y do olho a partir do centro: o "lid" das partes do olho.
    Vec2 lid[2]{{-0.6f, 0.7f}, {-0.6f, 0.7f}};
    EyeShape eye[2];               ///< só desenho com cílio; senão vale o `lid`
    MouthShape mouth;
    bool drawing = false;          ///< desenho com traço: o olho fechado vira um arco de tinta
};

/// Cor do traço de uma parte (média dos pixels mais escuros), em RGB565 sRGB.
[[nodiscard]] u32 ink_of(const Part& part);
/// Boca de desenho na pose: meia largura (px) com a abertura e o sorriso.
[[nodiscard]] f32 drawn_mouth_half(const Rig& rig, f32 open, f32 smile, f32 form = 0.0f) noexcept;

/// Andamento (0..1) para a barra da UI; pode ser nulo.
using SplitProgress = void (*)(void* ctx, f32 done);

/// Separa a imagem (RGBA8 de alfa reto, `w`×`h`) em partes, com o fundo de
/// cada uma preenchido onde outra a cobre. Determinístico. false = imagem
/// vazia/pequena demais.
bool split_parts(const u8* rgba, u32 w, u32 h, const Anchors& anchors, PartSet& out,
                 SplitProgress progress = nullptr, void* progressCtx = nullptr);

/// A que parte pertence cada pixel, vindo de fora (o autotrace do Aurea Live2D,
/// character/CharacterTrace.hpp) ou da busca por cor de `split_parts`.
struct PartLabels {
    std::vector<u8> role;        ///< PartRole por pixel; 255 = transparente
    std::vector<u8> faceShape;   ///< o rosto inteiro, com a testa que a franja esconde
    std::vector<u8> source;      ///< 1 = cor limpa da parte (sem traço): fonte do preenchimento
    Vec2 iris[2]{}, irisR[2]{};  ///< px
    bool irisFound[2]{};
    f32 chinY = 0.0f;
    f32 neckX = 0.0f, neckHalf = 0.0f;   ///< a coluna do pescoço (px)
    bool glasses = false;
    Vec2 mouthL{}, mouthR{};     ///< cantos dos lábios (px); iguais = a largura do recorte
    bool drawing = false;        ///< desenho com traço: o contorno solto vai com a parte da frente
    i32 mouthOpen = -1;          ///< 1 = boca aberta na imagem, 0 = fechada, -1 = não medido
    std::vector<u8> hairBrow;    ///< sobrancelha desenhada por cima da franja: 1 = esquerda, 2 = direita (vazio = nenhuma)
    bool traced = false;         ///< veio do autotrace (formas de preenchimento mais justas)
};

/// Monta as partes a partir dos rótulos: alfa, preenchimento e recorte.
bool build_parts(const u8* rgba, u32 w, u32 h, const Anchors& anchors, PartLabels& labels, PartSet& out,
                 SplitProgress progress = nullptr, void* progressCtx = nullptr);

/// Mede a linha dos lábios na parte da boca. `open`: o de PartLabels::mouthOpen.
[[nodiscard]] MouthShape measure_mouth(const Part& part, i32 open, Vec2 left = {}, Vec2 right = {});
/// A boca aberta do desenho, pela diferença para a pele que está por baixo (`face`).
[[nodiscard]] MouthCut measure_open_mouth(const Part& mouth, const Part& face);
/// A forma da boca aberta numa pose. `chin` = altura do queixo.
[[nodiscard]] MouthPose mouth_pose(const MouthCut& c, f32 faceR, f32 chin, f32 drop, f32 open, f32 smile, f32 form) noexcept;
/// Descida do queixo do desenho ao abrir a boca: o contorno de baixo desce inteiro e liso.
[[nodiscard]] f32 jaw_dy(const Rig& r, f32 chin, f32 open, Vec2 p) noexcept;

/// Mede o olho `eye` no mapa de papéis. `image` = RGBA8; `skin(x, y, rgb)` = a pele do rosto
/// por baixo do pixel (false = não há). `edge`, se pedido: a borda de cima de cada coluna a
/// partir de `edgeX` (-1 = coluna sem olho).
[[nodiscard]] EyeShape measure_eye(const u8* image, const std::vector<u8>& role, u32 w, u32 h, const Rig& rig, u32 eye,
                                   const std::function<bool(i32, i32, u8 (&)[3])>& skin,
                                   std::vector<i32>* edge = nullptr, i32* edgeX = nullptr);

/// O olho na pose: o que o fragmento precisa (px). `drop` = quanto a pálpebra desceu no meio,
/// `rise` = quanto a de baixo subiu, `corner` = quanto os cantos desceram.
struct LidPose { f32 drop = 0.0f, rise = 0.0f, tilt = 0.0f, corner = 0.0f, shut = 0.0f; };
/// A forma da borda em repouso: 0 no meio, 1 nos cantos.
[[nodiscard]] f32 lid_curve(bool round, f32 u) noexcept;
/// A borda da pálpebra de cima na coluna `x` (sem a cara de bravo). Igual ao `lid_at` do fragmento.
[[nodiscard]] f32 lid_edge(const EyeShape& s, const LidPose& p, f32 x) noexcept;
/// Altura do cílio com o olho `shut` fechado: inteira aberto, perto da metade fechado (contorno fino não muda).
[[nodiscard]] f32 lash_height(const EyeShape& s, f32 shut) noexcept;
[[nodiscard]] LidPose lid_pose(const EyeShape& s, const Rig& rig, u32 eye, f32 open, f32 smile, f32 brow) noexcept;

/// Composição das partes (sobre, de trás para a frente) na pose de repouso,
/// em luz LINEAR como o renderer: RGBA linear de alfa PRÉ-multiplicado (0..1),
/// `width`×`height`×4.
void composite_parts(const PartSet& set, std::vector<f32>& premultiplied);

/// Preenchimento "de artista" (CPU, determinístico): os pixels com
/// `known[i] == 0` dentro de `region[i] != 0` recebem a cor que continua a do
/// redor (pirâmide empurra-puxa + difusão de membrana). `rgb` = 3 floats por
/// pixel, alterados só na região.
void membrane_fill(std::vector<f32>& rgb, const std::vector<u8>& known, const std::vector<u8>& region, u32 w, u32 h);
/// Depois de membrane_fill: a rede de preenchimento (ai/Inpaint) continua o desenho
/// perto do que se vê e nas cores que já existem em volta; o resto fica liso.
/// false = rede indisponível (nada muda).
bool inpaint_fill(std::vector<f32>& rgb, const std::vector<u8>& known, const std::vector<u8>& region, u32 w, u32 h);

// -----------------------------------------------------------------------------
//  Movimento das partes
// -----------------------------------------------------------------------------

/// Inclinação da pálpebra (px no canto de dentro do olho) com a sobrancelha brava.
[[nodiscard]] f32 lid_tilt(const Rig& rig, u32 eye, f32 brow, f32 open) noexcept;

/// Movimento do cabelo no instante. A mecha é uma corrente: cada elo segue o de
/// cima com atraso, e o balanço DESCE até a ponta em vez de ir como um bloco só.
inline constexpr u32 kHairLinks = 4;
struct HairMotion {
    Vec2 link[kHairLinks]{};   ///< quanto cada elo fica para trás (px), da raiz à ponta
    f32 pull = 0.0f;           ///< quanto a mão puxa, 0..1: o cabelo pode ir mais longe
    f32 wind = 0.0f;           ///< onda leve de "Vida", 0..1,5
    f64 seconds = 0.0;
    HairMotion() = default;
    HairMotion(Vec2 all) { for (Vec2& l : link) l = all; }
    [[nodiscard]] bool still() const noexcept {
        for (const Vec2& l : link) if (std::fabs(l.x) >= 1e-3f || std::fabs(l.y) >= 1e-3f) return false;
        return !(wind > 0.0f);
    }
};
/// Força da onda: só com "Vida", na medida do "Cabelo solto".
[[nodiscard]] inline f32 hair_wind(f32 idle, f32 physics) noexcept {
    const f32 h = saturate(physics);
    return saturate(idle) * (h < 0.5f ? 2.0f * h : 0.5f + h);
}

/// Ponto de REPOUSO `p` (px da imagem original) da parte `role` → deformado.
/// `swing` = movimento do cabelo já avaliado no instante;
/// `lid` = abertura medida do olho (PartSet::lid) para os cílios.
[[nodiscard]] Vec2 part_displace(const Rig& rig, const Pose& pose, u32 role, f32 depth, const HairMotion& swing, Vec2 lid, Vec2 p) noexcept;
/// Quanto do balanço do cabelo o ponto recebe (0 na raiz, 1 na ponta).
[[nodiscard]] f32 hair_hang(const Rig& rig, u32 role, Vec2 p) noexcept;
/// Linha da pálpebra do olho `eye` no x de repouso, com fechamento `k` (0..1):
/// o branco e a íris só aparecem ABAIXO dela (cortados, não achatados).
[[nodiscard]] f32 lid_line(const Rig& rig, u32 eye, f32 k, f32 x, Vec2 lid) noexcept;
/// Onde a raiz do cabelo vai com a pose (px): é o que puxa a mola.
[[nodiscard]] Vec2 head_drive(const Rig& rig, const Pose& pose) noexcept;

/// Física do cabelo: corrente de molas amortecidas que segue `drive(t)` (px, t
/// em s) e devolve quanto cada elo fica para trás no instante `now`. Simula
/// sempre a mesma janela antes de `now` partindo do repouso: sem estado entre
/// quadros (preview = export, ir e voltar dá o mesmo). `amount` 0..1.
template <class Drive>
[[nodiscard]] HairMotion hair_chain(Drive&& drive, f64 now, f32 amount) noexcept;

/// Quanto a íris anda com o olhar, em raios do olho.
inline constexpr f32 kGazeReachX = 0.34f, kGazeReachY = 0.30f;

inline constexpr f64 kHairLookbackSeconds = 2.4;
inline constexpr f64 kHairStepSeconds = 1.0 / 60.0;
inline constexpr u32 kHairStepsPerSample = 2;   ///< a cabeça é lida a 30 Hz e interpolada
inline constexpr f32 kHairFrequency = 1.5f;     ///< Hz do primeiro elo
inline constexpr f32 kHairLinkFrequency = 2.3f; ///< Hz dos elos seguintes
inline constexpr f32 kHairDamping = 0.36f;      ///< razão de amortecimento

/// O que puxa a corrente num instante (px): a cabeça, e a mão no cabelo.
struct HairDrive {
    Vec2 head{}, pull{};
    HairDrive() = default;
    HairDrive(Vec2 h) : head(h) {}
    HairDrive(Vec2 h, Vec2 p) : head(h), pull(p) {}
};
/// kHairPullX/Y (−1..1) em px.
[[nodiscard]] inline Vec2 hair_pull(const Rig& r, f32 x, f32 y) noexcept {
    return Vec2{clampf(x, -1.0f, 1.0f) * 0.80f * r.faceR.x, clampf(y, -1.0f, 1.0f) * 0.40f * r.faceR.y};
}
/// Atraso da corrente (px) → quanto o cabelo anda: estica pouco, balança de lado.
[[nodiscard]] inline Vec2 hair_lag(Vec2 d, f32 amount) noexcept {
    d = d * (saturate(amount) * 1.6f);
    d.y *= 0.35f;
    return std::isfinite(d.x) && std::isfinite(d.y) ? d : Vec2{};
}
/// Um passo da corrente atrás de `u`. Euler semi-implícito (estável neste passo).
inline void hair_step(Vec2 u, Vec2 (&x)[kHairLinks], Vec2 (&v)[kHairLinks], f32 dt) noexcept {
    for (u32 l = 0; l < kHairLinks; ++l) {
        const f32 w = 2.0f * kPi * (l ? kHairLinkFrequency : kHairFrequency);
        v[l] += ((u - x[l]) * (w * w) - v[l] * (2.0f * kHairDamping * w)) * dt;
        x[l] += v[l] * dt;
        u = x[l];
    }
}

/// A mesma corrente AO VIVO: o que a pessoa acabou de mexer com o projeto
/// parado. Começa e termina em zero, só vale na prévia e nunca é salva.
struct HairLive {
    Vec2 pull{};                                ///< a mão no cabelo agora (px)
    Vec2 x[kHairLinks]{}, v[kHairLinks]{};      ///< elos em volta da cabeça (px)
    /// A cabeça andou `d` (px): o cabelo fica onde estava e corre atrás.
    void kick(Vec2 d) noexcept { if (std::isfinite(d.x) && std::isfinite(d.y)) for (Vec2& p : x) p = p - d; }
    [[nodiscard]] bool active() const noexcept { return pull.x != 0.0f || pull.y != 0.0f || moving(); }
    [[nodiscard]] bool moving() const noexcept {
        for (u32 l = 0; l < kHairLinks; ++l) if ((x[l] - pull).length() > 0.15f || v[l].length() > 1.5f) return true;
        return false;
    }
    /// Anda `seconds`; devolve se ainda se mexe.
    bool step(f64 seconds) noexcept {
        const f64 span = std::min(std::max(seconds, 0.0), 0.1);
        const u32 steps = static_cast<u32>(std::ceil(span / kHairStepSeconds));
        for (u32 s = 0; s < steps; ++s) hair_step(pull, x, v, static_cast<f32>(span / steps));
        if (moving()) return true;
        for (u32 l = 0; l < kHairLinks; ++l) { x[l] = pull; v[l] = Vec2{}; }
        return false;
    }
    void links(f32 amount, Vec2 (&out)[kHairLinks]) const noexcept {
        for (u32 l = 0; l < kHairLinks; ++l) out[l] = pull + hair_lag(x[l] - pull, amount);
    }
};

template <class Drive>
HairMotion hair_chain(Drive&& drive, f64 now, f32 amount) noexcept {
    HairMotion out;
    if (!std::isfinite(now)) return out;
    if (!(amount > 0.0f)) return HairMotion{HairDrive{drive(now)}.pull};
    constexpr u32 samples = static_cast<u32>(kHairLookbackSeconds / (kHairStepSeconds * kHairStepsPerSample) + 0.5);
    constexpr f64 sampleSeconds = kHairStepSeconds * kHairStepsPerSample;
    const f32 dt = static_cast<f32>(kHairStepSeconds);
    const f64 t0 = now - static_cast<f64>(samples) * sampleSeconds;
    HairDrive u{drive(t0)};
    Vec2 x[kHairLinks], v[kHairLinks]{};
    for (Vec2& p : x) p = u.head + u.pull;
    for (u32 i = 1; i <= samples; ++i) {
        const HairDrive before = u, next{drive(t0 + static_cast<f64>(i) * sampleSeconds)};
        for (u32 s = 1; s <= kHairStepsPerSample; ++s) {
            const f32 k = static_cast<f32>(s) / static_cast<f32>(kHairStepsPerSample);
            u.head = before.head + (next.head - before.head) * k;
            u.pull = before.pull + (next.pull - before.pull) * k;
            hair_step(u.head + u.pull, x, v, dt);
        }
    }
    for (u32 l = 0; l < kHairLinks; ++l) out.link[l] = u.pull + hair_lag(x[l] - u.head - u.pull, amount);
    return out;
}

} // namespace aurea::face_rig
