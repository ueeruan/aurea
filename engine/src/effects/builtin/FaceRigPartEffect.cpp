// =============================================================================
//  Aurea / effects / builtin / FaceRigPartEffect.cpp
//
//  Parte de um Rig 2D separado (`aurea.rig.part`, effects/FaceRigParts.hpp).
//  Cada camada de parte (cabelo de trás, rosto, olho, boca, franja, óculos...)
//  lê os parâmetros do "Controle do rig" — o aurea.rig.face do nulo — no
//  instante do quadro (EffectResources::layer_effect_values) e deforma a sua
//  imagem por uma grade como o v1: profundidade própria (paralaxe), inclinar em
//  volta do pescoço, corpo e respiração, a pálpebra que desce sobre o olho
//  (o branco e a íris são CORTADOS por ela no fragmento, não achatados), a boca
//  que abre mostrando o miolo e a física do cabelo (mola avaliada numa janela
//  fixa de tempo: preview = export, sem estado entre quadros).
// =============================================================================
#include "BuiltinEffects.hpp"
#include "aurea/effects/FaceRigParts.hpp"
#include "aurea/timeline/Layer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <memory>

namespace aurea {
namespace builtin {
namespace {

using namespace face_rig;

/// Bloco std140 de face_rig_part.vert/.frag (o mesmo nos dois estágios).
struct FaceRigPartUniforms {
    Vec4 region;        ///< saída (px da camada)
    Vec4 inputRegion;   ///< entrada (px da camada)
    Vec4 info;          ///< vértices por linha, largura da textura de dado, giro da moldura (cos, sen; 0,0 = sem giro)
    Vec4 eye;           ///< olho (px da parte): centro, meia largura, meia altura
    Vec4 lid;           ///< fechamento, topo e linha de baixo (frações do raio y), modo
    Vec4 mouth;         ///< boca: centro, meia largura, meia altura; íris: o olhar (px)
    Vec4 mouthK;        ///< abertura, topo e base da faixa da linha
    Vec4 mouthUv;       ///< linha da boca (uv da entrada)
    Vec4 mouthLine;     ///< boca fechada: inclinação, curva, espessura (px)
    Vec4 frame;         ///< moldura da imagem (px da parte): x0, y0, x1, y1; x1 <= x0 = sem moldura
    Vec4 open[3];       ///< olho em peças (EyeShape + LidPose, px da parte): meio, meia largura (0 = não medido), topo, inclinação | curva, baixo, cílio, descida | subida, cara de bravo (o sinal é o lado de dentro), descida dos cantos, 0 ou (olho redondo) 1 + quanto fechou
};

constexpr u32 kGridLines = 36, kLimbGridLines = 64;   // a dobra do cotovelo pede a malha fina

const char* const kRoleLabels[kPartRoleCount] = {
    "Fundo", "Cabelo de trás", "Corpo", "Pescoço", "Rosto", "Orelhas",
    "Branco do olho esquerdo", "Branco do olho direito", "Íris esquerda", "Íris direita",
    "Cílios esquerdos", "Cílios direitos", "Sobrancelha esquerda", "Sobrancelha direita",
    "Nariz", "Boca", "Franja", "Mechas", "Óculos", "Acessório",
    "Braço esquerdo", "Braço direito", "Perna esquerda", "Perna direita",
};

Anchors anchors_of(const ParamValue* v) noexcept {
    return anchors_from([v](u32 i) { return v[i].as_vec2(); });
}

/// Pose dos valores do Controle (mesma regra do aurea.rig.face).
Pose pose_of(const ParamValue* v, f64 seconds) noexcept {
    return pose_from([v](u32 i) { return v[i].v[0]; }, seconds);
}

u32 role_of(const EffectEval& e) noexcept {
    return std::min<u32>(static_cast<u32>(std::max(0.0f, std::round(e.f(kPartParamRole)))), kPartRoleCount - 1);
}

/// O olho medido da peça (px da imagem original).
EyeShape eye_of(const EffectEval& e) noexcept {
    EyeShape s;
    const Vec2 span = e.p2(kPartParamEyeSpan), arc = e.p2(kPartParamEyeArc), bend = e.p2(kPartParamEyeBend);
    s.x = span.x; s.half = span.y; s.top = arc.x; s.low = arc.y; s.slope = bend.x; s.bend = bend.y;
    s.pen = e.p2(kPartParamEyePen).x;
    const u32 flags = static_cast<u32>(std::clamp(std::round(e.p2(kPartParamEyePen).y), 0.0f, 3.0f));
    s.round = flags & 1u;
    s.fold = flags & 2u;
    for (u32 k = 0; k < 2; ++k) { s.tip[k] = e.p2(kPartParamEyeTip0 + 2 * k); s.tipTo[k] = e.p2(kPartParamEyeTip0To + 2 * k); }
    return s;
}

/// A boca aberta medida da peça (px da imagem original).
MouthCut cut_of(const EffectEval& e) noexcept {
    MouthCut c;
    const Vec2 span = e.p2(kPartParamMouthSpan), chord = e.p2(kPartParamMouthChord), rise = e.p2(kPartParamMouthRise);
    c.x = span.x; c.half = span.y; c.y = chord.x; c.slope = chord.y; c.rise = rise.x; c.fall = rise.y;
    c.up = e.p2(kPartParamMouthUp);
    c.low = e.p2(kPartParamMouthLow);
    c.pen = e.p2(kPartParamMouthPen).x;
    c.teeth = e.p2(kPartParamMouthTeeth);
    c.tongue = e.p2(kPartParamMouthTongue);
    const auto code = [](f32 v) { return static_cast<u16>(std::clamp(std::round(v), 0.0f, 65535.0f)); };
    const Vec2 ink = e.p2(kPartParamMouthInk), fill = e.p2(kPartParamMouthFill);
    c.ink = code(ink.x); c.inside = code(ink.y); c.enamel = code(fill.x); c.flesh = code(fill.y);
    return c;
}

/// RGB565 (sRGB) em linear.
Vec3 ink_rgb(u32 v) noexcept {
    const auto channel = [](u32 c, f32 top) { const f32 s = static_cast<f32>(c) / top; return s <= 0.04045f ? s / 12.92f : std::pow((s + 0.055f) / 1.055f, 2.4f); };
    return Vec3{channel(v >> 11, 31.0f), channel(v >> 5 & 63u, 63.0f), channel(v & 31u, 31.0f)};
}

/// Instante do quadro em quadros da composição.
f64 comp_time(const EffectEval& e) noexcept {
    if (std::isfinite(e.compositionTime)) return e.compositionTime;
    if (!e.layer) return e.time_frames();
    return e.time_frames() + static_cast<f64>(e.layer->start.value) - static_cast<f64>(e.layer->offset.value);
}

class FaceRigPartEffect final : public Effect {
public:
    const EffectInfo& info() const noexcept override {
        static const EffectInfo i{kFaceRigPartKey, "Parte do rig 2D", "Distort", EffectClass::Domain};
        return i;
    }

    void declare_parameters(ParameterRegistry& p) const override {
        p.add_enum("role", "Parte", kRoleLabels, kPartRoleCount, kPartFace);
        p.add_float("depth", "Profundidade", 0.0f, -1.0f, 1.0f, kParamAnimatable);
        p.add_layer_ref("controller", "Controle do rig", kParamRefNull);
        p.add_point2("origin", "Origem", Vec2{0.0f, 0.0f}, -65536.0f, 65536.0f, kParamHidden);
        p.add_point2("full_size", "Tamanho da imagem", Vec2{1.0f, 1.0f}, 1.0f, 65536.0f, kParamHidden);
        p.add_point2("lid", "Abertura do olho", Vec2{-0.6f, 0.7f}, -2.0f, 2.0f, kParamHidden);
        p.add_point2("mouth_kind", "Tipo da boca", Vec2{0.0f, 0.0f}, 0.0f, 65536.0f, kParamHidden);
        p.add_point2("mouth_line", "Linha da boca", Vec2{0.0f, 0.0f}, -2.0f, 2.0f, kParamHidden);
        p.add_point2("frame", "Moldura", Vec2{0.0f, 0.0f}, -4.0f, 4.0f, kParamHidden);
        p.add_point2("frame_size", "Tamanho da moldura", Vec2{0.0f, 0.0f}, 0.0f, 65536.0f, kParamHidden);
        p.add_point2("eye_span", "Abertura do olho: largura", Vec2{0.0f, 0.0f}, -65536.0f, 65536.0f, kParamHidden);
        p.add_point2("eye_arc", "Abertura do olho: altura", Vec2{0.0f, 0.0f}, -65536.0f, 65536.0f, kParamHidden);
        p.add_point2("eye_bend", "Abertura do olho: curva", Vec2{0.0f, 0.0f}, -65536.0f, 65536.0f, kParamHidden);
        p.add_point2("eye_pen", "Altura dos cílios", Vec2{0.0f, 0.0f}, 0.0f, 65536.0f, kParamHidden);
        p.add_point2("eye_tip0", "Ponta do cílio", Vec2{0.0f, 0.0f}, -16.0f, 16.0f, kParamHidden);
        p.add_point2("eye_tip0_to", "Ponta do cílio", Vec2{0.0f, 0.0f}, -16.0f, 16.0f, kParamHidden);
        p.add_point2("eye_tip1", "Ponta do cílio", Vec2{0.0f, 0.0f}, -16.0f, 16.0f, kParamHidden);
        p.add_point2("eye_tip1_to", "Ponta do cílio", Vec2{0.0f, 0.0f}, -16.0f, 16.0f, kParamHidden);
        p.add_point2("mouth_span", "Boca aberta: largura", Vec2{0.0f, 0.0f}, -65536.0f, 65536.0f, kParamHidden);
        p.add_point2("mouth_chord", "Boca aberta: cantos", Vec2{0.0f, 0.0f}, -65536.0f, 65536.0f, kParamHidden);
        p.add_point2("mouth_rise", "Boca aberta: altura", Vec2{0.0f, 0.0f}, -65536.0f, 65536.0f, kParamHidden);
        p.add_point2("mouth_up", "Boca aberta: borda de cima", Vec2{2.0f, 1.0f}, 0.1f, 16.0f, kParamHidden);
        p.add_point2("mouth_low", "Boca aberta: borda de baixo", Vec2{2.0f, 1.0f}, 0.1f, 16.0f, kParamHidden);
        p.add_point2("mouth_pen", "Boca aberta: traço", Vec2{0.0f, 0.0f}, 0.0f, 65536.0f, kParamHidden);
        p.add_point2("mouth_teeth", "Boca aberta: dentes", Vec2{0.0f, 0.0f}, -65536.0f, 65536.0f, kParamHidden);
        p.add_point2("mouth_tongue", "Boca aberta: língua", Vec2{0.0f, 0.0f}, 0.0f, 65536.0f, kParamHidden);
        p.add_point2("mouth_ink", "Boca aberta: traço e miolo", Vec2{0.0f, 0.0f}, 0.0f, 65536.0f, kParamHidden);
        p.add_point2("mouth_fill", "Boca aberta: dentes e língua", Vec2{0.0f, 0.0f}, 0.0f, 65536.0f, kParamHidden);
    }

    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat f) const override {
        out.push_back(PipelineKey::graphics(ShaderId::effects_face_rig_part_vert, ShaderId::effects_face_rig_part_frag, f));
    }

    bool needs_full_input() const noexcept override { return true; }

    bool is_identity(const EffectEval& e) const noexcept override {
        return e.count < kPartParamCount || e.values[kPartParamController].ref == 0;
    }

    void resolve_resources(EffectEval& e) const noexcept override {
        e.pathSamples.reset();
        e.aux = TextureHandle{};
        e.auxInfo = Vec4{};
        if (!e.placement || !e.resources || !e.layer || e.count < kPartParamCount) return;
        const u64 ref = e.values[kPartParamController].ref;
        if (!ref) return;
        const u32 type = effect_type_id(kFaceRigKey);
        const f64 now = comp_time(e);
        const f64 fps = e.framesPerSecond > 0.0 && std::isfinite(e.framesPerSecond) ? e.framesPerSecond : 30.0;
        std::array<ParamValue, kParamCount> cv{};
        if (e.resources->layer_effect_values(e.layer, ref, type, now, cv.data(), kParamCount) < kParamCount) return;
        const u32 role = role_of(e);
        const f32 depth = e.f(kPartParamDepth);
        const Vec2 origin = e.p2(kPartParamOrigin);
        const Vec2 full = e.p2(kPartParamFullSize);
        const Vec2 lid = e.p2(kPartParamLid);
        const f32 fullW = std::max(1.0f, full.x), fullH = std::max(1.0f, full.y);
        const f64 seconds = e.time_frames() / fps;
        const Rig rig = rig_of(anchors_of(cv.data()), fullW, fullH);
        Pose pose = pose_of(cv.data(), seconds);
        // Bravo também aperta o olho (a pálpebra desce um pouco e inclina).
        for (u32 k = 0; k < 2; ++k) pose.eyeOpen[k] *= 1.0f - 0.20f * saturate(-pose.brow[k]);
        // Boca medida: abre pela linha dos lábios (o fragmento desenha); a malha só sorri e acompanha a cabeça.
        const u32 mouthKind = role == kPartMouth ? static_cast<u32>(std::clamp(std::round(e.p2(kPartParamMouthKind).x), 0.0f, 3.0f)) : 0u;
        Pose mesh = pose;
        if (mouthKind != kMouthLegacy) mesh.mouthOpen = 0.0f;
        // Aberta no desenho e medida: o fragmento redesenha a boca em outra forma.
        const MouthCut cut = mouthKind == kMouthDrawnOpen ? cut_of(e) : MouthCut{};
        const bool redraw = cut.ok();
        if (mouthKind == kMouthLine || redraw) mesh.smile = 0.0f;   // o traço inteiro é do fragmento
        // O rosto do desenho não estica com a boca: só o queixo desce, inteiro.
        const bool jaw = role == kPartFace && e.p2(kPartParamMouthKind).x > 0.5f;
        if (jaw) mesh.mouthOpen = mesh.smile = 0.0f;
        f32 drop = mouthKind == kMouthLegacy ? 0.0f : mouth_drop(rig, pose.mouthOpen) * (mouthKind == kMouthLine ? 1.35f : 1.0f);
        // Cílios de desenho: a descida e o arco do olho fechado também.
        const bool lash = role == kPartLashL || role == kPartLashR;
        const u32 eyeSide = role == kPartLashR || role == kPartIrisR || role == kPartEyeWhiteR ? 1u : 0u;
        const bool eyePart = role == kPartEyeWhiteL || role == kPartEyeWhiteR || role == kPartIrisL || role == kPartIrisR;
        // Olho em peças: o cílio anda inteiro na borda da pálpebra (no fragmento), que corta
        // o branco e a íris.
        const EyeShape shape = lash || eyePart ? eye_of(e) : EyeShape{};
        const bool lidded = shape.ok();
        const LidPose lids = lid_pose(shape, rig, eyeSide, pose.eyeOpen[eyeSide], pose.smile, pose.brow[eyeSide]);
        if (lash && lidded) { mesh.eyeOpen[eyeSide] = std::max(mesh.eyeOpen[eyeSide], 1.0f); mesh.brow[eyeSide] = 0.0f; }
        const bool drawnLash = lash && !lidded && e.p2(kPartParamMouthKind).x > 0.5f && pose.eyeOpen[eyeSide] < 1.0f;
        if (drawnLash) mesh.eyeOpen[eyeSide] = 1.0f;
        // Física do cabelo: a mola segue a raiz do cabelo pelos parâmetros do
        // Controle nos instantes anteriores (janela fixa: sem estado).
        HairMotion swing;
        if (part_is_hair(role) || role == kPartAccessory) {
            const f32 amount = saturate(cv[kHairPhysics].v[0]);
            std::array<ParamValue, kParamCount> pv{};
            auto drive = [&](f64 t) {
                const f64 at = now + (t - seconds) * fps;
                if (e.resources->layer_effect_values(e.layer, ref, type, at, pv.data(), kParamCount) < kParamCount) return HairDrive{};
                const Rig then = rig_of(anchors_of(pv.data()), fullW, fullH);
                return HairDrive{head_drive(then, pose_of(pv.data(), t)), hair_pull(then, pv[kHairPullX].v[0], pv[kHairPullY].v[0])};
            };
            swing = hair_chain(drive, seconds, amount);
            swing.wind = hair_wind(cv[kIdle].v[0], amount);
            swing.seconds = seconds;
            swing.pull = Vec2{cv[kHairPullX].v[0], cv[kHairPullY].v[0]}.length();
            // O que a pessoa está mexendo agora, só na prévia.
            Vec2 live[kHairLinks]{};
            f32 livePull = 0.0f;
            if (e.resources->live_hair(ref, live, kHairLinks, livePull)) {
                for (u32 l = 0; l < kHairLinks; ++l) swing.link[l] += live[l];
                swing.pull = std::max(swing.pull, livePull);
            }
        }
        const bool still = is_neutral(pose) && swing.still();
        // Recorte girado: a moldura corta sempre, até em repouso.
        const bool turnedFrame = e.p2(kPartParamFrame).x > 0.5f && e.p2(kPartParamFrame).y != 0.0f;
        if (still && !turnedFrame) return;
        // A grade em px da PARTE (o recorte começa em `origin` da imagem original).
        const f32 w = std::max(1.0f, static_cast<f32>(e.placement->layerWidth));
        const f32 h = std::max(1.0f, static_cast<f32>(e.placement->layerHeight));
        if (role == kPartIrisL || role == kPartIrisR) {
            // A íris só anda o que cabe dentro do olho: do tamanho do olho (pupila
            // pequena, olho semicerrado), andar levava o olho inteiro e borrava.
            const Vec2 er = rig.eyeR[role - kPartIrisL];
            const f32 room = std::clamp((er.x - 0.5f * w) / std::max(kGazeReachX * er.x, 1e-3f), 0.0f, 1.0f);
            mesh.gaze = mesh.gaze * room;
            pose.gaze = pose.gaze * room;
        }
        Rig local = rig;
        auto shift = [&](Vec2& v) { v = v - origin; };
        shift(local.face); shift(local.eye[0]); shift(local.eye[1]); shift(local.mouth); shift(local.neck); shift(local.hairTop);
        local.width = w;
        local.height = h;
        std::vector<f32> xs, ys;
        grid_lines(local, role >= kPartArmLeft && role <= kPartLegRight ? kLimbGridLines : kGridLines, xs, ys);
        // A tela do que o fragmento desenha passa da caixa do recorte: cresce até `box`.
        const auto cover = [&](f32 x0, f32 y0, f32 x1, f32 y1) {
            x0 = std::min(x0, 0.0f); y0 = std::min(y0, 0.0f); x1 = std::max(x1, w); y1 = std::max(y1, h);
            for (f32& x : xs) x = x0 + x * (x1 - x0) / w;
            for (f32& y : ys) y = y0 + y * (y1 - y0) / h;
        };
        const f32 mouthHalf = drawn_mouth_half(rig, pose.mouthOpen, pose.smile, pose.mouthForm);
        // "O" aberto é quase tão alto quanto largo: a queda do queixo sozinha deixava um risco.
        const f32 roundness = saturate(-pose.mouthForm);
        const MouthPose lips = redraw ? mouth_pose(cut, rig.faceR.x, std::max(rig.neck.y, rig.mouth.y), drop, pose.mouthOpen, pose.smile, pose.mouthForm) : MouthPose{};
        if (drop > 0.0f && roundness > 0.0f && !redraw) {
            const f32 half = mouthKind == kMouthLine ? mouthHalf : std::max(rig.mouthR.x, 0.5f) * (1.0f - 0.32f * roundness);
            drop += (std::max(drop, 1.9f * half * std::sqrt(saturate(pose.mouthOpen))) - drop) * roundness;
        }
        const f32 pen = std::max(0.028f * rig.faceR.x, 1.0f);
        if (mouthKind == kMouthLine && (drop > 0.0f || pose.smile != 0.0f)) {
            const Vec2 c = local.mouth;
            const f32 side = mouthHalf + pen + 3.0f, bend = 0.55f * mouthHalf + pen + 3.0f;
            cover(c.x - side, c.y - (0.15f + 0.3f * roundness) * drop - bend, c.x + side, c.y + drop + bend);
        }
        if (redraw) {
            const f32 side = lips.half + cut.pen + 3.0f, x = cut.x - origin.x, y = lips.y - origin.y, bend = std::fabs(lips.lift) + std::fabs(lips.slope) + cut.pen + 3.0f;
            cover(x - side, y - std::max(lips.rise, 0.0f) - bend, x + side, y + lips.fall + bend);
        }
        if (drawnLash) {
            const Vec2 c = local.eye[eyeSide], s = local.eyeR[eyeSide];
            const f32 low = c.y + std::max(lid.y, lid.x + 0.1f) * s.y;
            cover(c.x - 1.5f * s.x, c.y - 0.5f * s.x, c.x + 1.5f * s.x, low + 0.5f * s.x);
        }
        if (lash && lidded && (lids.drop > 0.0f || lids.tilt > 0.0f))
            cover(-0.5f * shape.half, -0.2f * shape.half, w + 0.5f * shape.half, std::max(h, shape.low - origin.y + 0.5f * shape.half + 3.0f));
        const bool splitMouth = drop > 0.0f && mouthKind == kMouthLips;
        if (splitMouth) {
            // A tela da boca aberta passa da caixa do recorte (fora dela a imagem é transparente).
            const f32 side = 0.15f * local.mouthR.x + 2.0f;
            for (f32& x : xs) x = -side + x * (w + 2.0f * side) / w;
            for (f32& y : ys) y = -((0.15f + 0.3f * roundness) * drop + 3.0f) + y * (h + drop + 6.0f) / h;
        }
        const u32 nx = static_cast<u32>(xs.size()), ny = static_cast<u32>(ys.size());
        if (nx < 2 || ny < 2) return;
        const u32 count = nx * ny;
        const u32 tw = std::min<u32>(1024u, count), th = (count + tw - 1) / tw;
        auto samples = std::make_shared<std::vector<Vec4>>();
        samples->resize(3 + static_cast<usize>(tw) * th, Vec4{0, 0, 0, 0});
        f32 minX = 1e30f, minY = 1e30f, maxX = -1e30f, maxY = -1e30f;
        u64 key = 1469598103934665603ull ^ 0x50415254ull ^ (static_cast<u64>(role) << 40);
        for (u32 j = 0; j < ny; ++j)
            for (u32 i = 0; i < nx; ++i) {
                const Vec2 rest{xs[i], ys[j]};
                Vec2 from = rest;
                if (mouthKind == kMouthDrawnOpen && drop > 0.0f && !redraw) {
                    // Já aberta: dentes em cima e lábio embaixo inteiros; o meio é que cresce.
                    const f32 t = saturate((rest.y / h - 0.22f) / 0.6f);
                    from.y += drop * (t * t * (3.0f - 2.0f * t) - 0.15f);
                }
                if (jaw) from.y += jaw_dy(rig, origin.y + h, pose.mouthOpen, rest + origin);
                if (role == kPartMouth && mouthKind != kMouthLegacy && mouthKind != kMouthLine && !redraw) {
                    if (pose.smile > 0.0f) from.x += 0.14f * pose.smile * (from.x - local.mouth.x);   // o sorriso também alarga
                    // "O" junta os cantos; "I" estica. Só perto da boca: o recorte não encolhe inteiro.
                    if (pose.mouthForm != 0.0f) {
                        const f32 t = saturate((std::fabs(from.y - local.mouth.y) / std::max(local.mouthR.x, 1.0f) - 1.3f) / 1.1f);
                        const f32 near = 1.0f - t * t * (3.0f - 2.0f * t);
                        from.x += (pose.mouthForm < 0.0f ? 0.32f : 0.10f) * pose.mouthForm * near * (from.x - local.mouth.x);
                    }
                }
                const Vec2 d = part_displace(rig, mesh, role, depth, swing, lid, from + origin) - origin;
                minX = std::min(minX, d.x); maxX = std::max(maxX, d.x);
                minY = std::min(minY, d.y); maxY = std::max(maxY, d.y);
                const Vec4 t{d.x, d.y, rest.x, rest.y};
                (*samples)[3 + static_cast<usize>(j) * nx + i] = t;
                u32 bits[4];
                std::memcpy(bits, &t, sizeof bits);
                for (u32 b : bits) key = (key ^ b) * 1099511628211ull;
            }
        key = (key ^ (static_cast<u64>(nx) << 32 | tw)) * 1099511628211ull;
        (*samples)[0] = Vec4{static_cast<f32>(nx), static_cast<f32>(tw), static_cast<f32>((nx - 1) * (ny - 1) * 6), 0.0f};
        (*samples)[1] = Vec4{minX, minY, maxX - minX, maxY - minY};
        // [2] = pose do fragmento: fechamento do olho da parte e abertura da boca.
        f32 close = 0.0f;
        if (role == kPartEyeWhiteL || role == kPartIrisL) close = 1.0f - pose.eyeOpen[0];
        if (role == kPartEyeWhiteR || role == kPartIrisR) close = 1.0f - pose.eyeOpen[1];
        const u32 side = role == kPartIrisR ? 1u : 0u;
        const bool iris = role == kPartIrisL || role == kPartIrisR;
        if (drawnLash || (lash && lidded)) close = 1.0f - pose.eyeOpen[eyeSide];
        (*samples)[2] = Vec4{close, role == kPartMouth ? pose.mouthOpen : lash ? pose.smile : 0.0f,
                             iris ? pose.gaze.x * kGazeReachX * rig.eyeR[side].x : drop,
                             iris ? pose.gaze.y * kGazeReachY * rig.eyeR[side].y : role == kPartMouth ? pose.mouthForm : 0.0f};
        // A pose do rig (âncoras do Controle) vai junto para a montagem.
        e.auxInfo = Vec4{rig.eye[0].x, rig.eye[0].y, rig.eye[1].x, rig.eye[1].y};
        auto rigBox = std::make_shared<std::vector<Vec4>>(std::move(*samples));
        rigBox->push_back(Vec4{shape.x - origin.x, lidded ? shape.half : 0.0f, shape.top - origin.y, shape.slope});
        rigBox->push_back(Vec4{shape.bend, shape.low - origin.y, shape.pen, lids.drop});
        rigBox->push_back(Vec4{lids.rise, eyeSide ? -lids.tilt : lids.tilt, lids.corner, shape.round ? 1.0f + lids.shut : 0.0f});
        rigBox->push_back(Vec4{rig.eyeR[0].x, rig.eyeR[0].y, rig.eyeR[1].x, rig.eyeR[1].y});
        rigBox->push_back(Vec4{rig.mouth.x, rig.mouth.y, rig.mouthR.x, rig.mouthR.y});
        rigBox->push_back(Vec4{rig.neck.x, rig.neck.y, origin.x, origin.y});
        rigBox->push_back(Vec4{eyePart ? lid_tilt(rig, eyeSide, pose.brow[eyeSide], pose.eyeOpen[eyeSide]) : pose.smile, mouthHalf, rig.faceR.x, drawnLash ? 1.0f : 0.0f});
        e.aux = e.resources->data_texture(key, rigBox->data() + 3, tw, th);
        e.pathSamples = std::move(rigBox);
    }

    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32 margin,
                 LayerImage& out) const override {
        if (!e.pathSamples || e.pathSamples->size() < 10 || !e.aux.valid() || !e.placement || e.count < kPartParamCount) {
            out = in;
            return OkStatus;
        }
        const auto& s = *e.pathSamples;
        const usize tail = s.size() - 4;
        const u32 vertices = static_cast<u32>(s[0].z);
        if (!vertices || !(s[1].z > 0.0f) || !(s[1].w > 0.0f) || !(in.region.w > 0.0f) || !(in.region.h > 0.0f)) {
            out = in;
            return OkStatus;
        }
        const Rect region = spread_region({s[1].x, s[1].y, s[1].z, s[1].w}, 0.0f, 0.0f, e.placement, margin);
        if (region.w <= 0.0f || region.h <= 0.0f) {
            out = in;
            return OkStatus;
        }
        const u32 role = role_of(e);
        const Vec2 origin{s[tail + 2].z, s[tail + 2].w};
        FaceRigPartUniforms u{};
        u.region = {region.x, region.y, region.w, region.h};
        u.inputRegion = {in.region.x, in.region.y, in.region.w, in.region.h};
        u.info = {s[0].x, s[0].y, 0.0f, 0.0f};
        if (e.p2(kPartParamFrame).x > 0.5f) {
            const Vec2 full = e.p2(kPartParamFullSize);
            u.frame = {-origin.x, -origin.y, full.x - origin.x, full.y - origin.y};
            const f32 angle = e.p2(kPartParamFrame).y;
            const Vec2 size = e.p2(kPartParamFrameSize);
            if (angle != 0.0f && size.x > 0.0f && size.y > 0.0f) {
                u.frame = {0.5f * full.x - origin.x, 0.5f * full.y - origin.y, 0.5f * size.x, 0.5f * size.y};
                u.info.z = std::cos(angle);
                u.info.w = std::sin(angle);
            }
        }
        const Vec2 lid = e.p2(kPartParamLid);
        const bool eyeRole = role == kPartEyeWhiteL || role == kPartEyeWhiteR || role == kPartIrisL || role == kPartIrisR;
        if (eyeRole) {
            const u32 eye = (role == kPartEyeWhiteR || role == kPartIrisR) ? 1u : 0u;
            const Vec2 c = (eye ? Vec2{e.auxInfo.z, e.auxInfo.w} : Vec2{e.auxInfo.x, e.auxInfo.y}) - origin;
            const Vec2 r = eye ? Vec2{s[tail].z, s[tail].w} : Vec2{s[tail].x, s[tail].y};
            u.eye = {c.x, c.y, std::max(r.x, 0.5f), std::max(r.y, 0.5f)};
            const bool looking = s[2].z != 0.0f || s[2].w != 0.0f;
            u.lid = {saturate(s[2].x), lid.x, lid.y, s[2].x > 0.0f || looking ? 1.0f : 0.0f};
            u.mouth = {s[2].z, s[2].w, s[tail + 3].x, eye ? -1.0f : 1.0f};   // o olhar (px): a íris só aparece dentro do olho
        }
        for (u32 k = 0; k < 3; ++k) u.open[k] = s[tail - 3 + k];
        if ((role == kPartLashL || role == kPartLashR) && u.open[0].y > 0.0f && (u.open[1].w > 0.0f || u.open[2].y != 0.0f)) {
            u.lid = {saturate(s[2].x), 0.0f, 0.0f, 7.0f};
            const EyeShape shape = eye_of(e);
            u.mouth = {shape.fold ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f};
            // As pontas de fora nascem em cima do traço e giram com ele.
            LidPose at;
            at.drop = u.open[1].w; at.rise = u.open[2].x; at.corner = u.open[2].z; at.shut = u.lid.x;
            at.tilt = role == kPartLashR ? -u.open[2].y : u.open[2].y;
            const f32 k = u.lid.x, now = lash_height(shape, k), out_ = role == kPartLashR ? 1.0f : -1.0f;
            const auto edge = [&](f32 t) { return lid_edge(shape, at, shape.x + t * shape.half); };
            const f32 rise = (edge(out_ * 0.98f) - edge(out_)) / (0.02f * shape.half);
            const f32 turn = out_ * k * (0.5f + 0.45f * clampf(0.35f - rise, 0.0f, 0.8f)), way = turn;
            for (u32 t = 0; t < 2; ++t) {
                const Vec2 to = shape.tipTo[t] * (shape.half * (1.0f - 0.15f * k));
                f32 by = t ? 0.75f * way : way;   // a de cima abre um pouco mais
                if (rise < 0.0f) {
                    // No riso o traço cai para o canto: a ponta segue a queda dele, só um pouco mais
                    // aberta. Apontando para cima ela quebrava num cotovelo.
                    const f32 need = std::atan2(-to.y, out_ * to.x) - std::atan(rise) - (t ? 0.50f : 0.18f);
                    const f32 q = saturate(-rise / 0.25f);
                    by += (out_ * k * std::max(need, 0.0f) - by) * q * q * (3.0f - 2.0f * q);
                }
                const f32 cs = std::cos(by), sn = std::sin(by);
                const f32 ut = clampf(shape.tip[t].x, -1.0f, 1.0f), root = ut + (out_ * (t ? 0.76f : 0.98f) - ut) * k;
                const Vec2 from{shape.x + root * shape.half - origin.x, edge(root) - 0.5f * now - origin.y};
                (t ? u.mouthUv : u.mouthK) = {from.x, from.y, from.x + cs * to.x - sn * to.y, from.y + sn * to.x + cs * to.y};
                (t ? u.mouthLine.y : u.mouthLine.x) = 0.5f * shape.tip[t].y * shape.half * (1.0f - 0.35f * k);
            }
        }
        if (s[tail + 3].w > 0.5f) {
            const u32 eye = role == kPartLashR ? 1u : 0u, ink = static_cast<u32>(std::clamp(std::round(e.p2(kPartParamMouthKind).y), 0.0f, 65535.0f));
            const Vec2 c = (eye ? Vec2{e.auxInfo.z, e.auxInfo.w} : Vec2{e.auxInfo.x, e.auxInfo.y}) - origin;
            const Vec2 r = eye ? Vec2{s[tail].z, s[tail].w} : Vec2{s[tail].x, s[tail].y};
            u.eye = {c.x, c.y, std::max(r.x, 0.5f), std::max(r.y, 0.5f)};
            u.lid = {saturate(s[2].x), lid.x, lid.y, 5.0f};
            u.mouth = {s[2].y, eye ? 1.0f : -1.0f, 0.0f, 0.0f};   // o sorriso vira o arco para cima; lado de fora do olho
            const auto channel = [](u32 v, f32 top) { const f32 c = static_cast<f32>(v) / top; return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); };
            u.mouthUv = {channel(ink >> 11, 31.0f), channel(ink >> 5 & 63u, 63.0f),
                         channel(ink & 31u, 31.0f), clampf(0.085f * r.x, 0.012f * s[tail + 3].z, 0.030f * s[tail + 3].z)};
        }
        const bool drawnMouth = static_cast<u32>(std::max(std::round(e.p2(kPartParamMouthKind).x), 0.0f)) == kMouthLine;
        if (role == kPartMouth && (s[2].y > 0.0f || s[2].w != 0.0f || (drawnMouth && s[tail + 3].x != 0.0f))) {
            const Vec2 c = Vec2{s[tail + 1].x, s[tail + 1].y} - origin;
            const Vec2 r{std::max(s[tail + 1].z, 0.5f), std::max(s[tail + 1].w, 0.5f)};
            u.mouth = {c.x, c.y, r.x, r.y};
            const f32 half = std::max(0.35f * r.y, 0.75f);
            u.mouthK = {saturate(s[2].y), c.y - half, c.y + half, 0.0f};
            u.mouthUv = {(c.x - in.region.x) / in.region.w, (c.y - in.region.y) / in.region.h, 0.0f, 0.0f};
            u.lid.w = 2.0f;
            const Vec2 kind = e.p2(kPartParamMouthKind), line = e.p2(kPartParamMouthLine);
            const u32 k = static_cast<u32>(std::clamp(std::round(kind.x), 0.0f, 3.0f));
            if (k != kMouthLegacy) {
                u.lid.w = k == kMouthLine ? 3.0f : k == kMouthLips ? 4.0f : 0.0f;
                u.mouthK = {saturate(s[2].y), 0.15f * s[2].z, 0.85f * s[2].z, clampf(s[2].w, -1.0f, 1.0f)};
                u.mouthLine = {line.x, line.y, std::max(kind.y, 1.0f), 0.0f};
                if (k == kMouthLine) u.mouthUv = {s[tail + 3].y, s[tail + 3].x, clampf(kind.y, 0.016f * s[tail + 3].z, 0.030f * s[tail + 3].z), s[tail + 3].z};
            }
        }
        if (const MouthCut cut = role == kPartMouth && static_cast<u32>(std::max(std::round(e.p2(kPartParamMouthKind).x), 0.0f)) == kMouthDrawnOpen ? cut_of(e) : MouthCut{}; cut.ok()) {
            const MouthPose m = mouth_pose(cut, s[tail + 3].z, std::max(s[tail + 2].y, s[tail + 1].y), s[2].z, s[2].y, s[tail + 3].x, s[2].w);
            const Vec3 ink = ink_rgb(cut.ink), enamel = ink_rgb(cut.enamel);
            u.lid = {m.act, cut.slope, static_cast<f32>(cut.flesh), m.act > 0.0f ? 6.0f : 0.0f};
            u.mouth = {cut.x - origin.x, m.y - origin.y, m.half, m.slope};
            u.mouthK = {m.rise, m.fall, m.up.x, m.up.y};
            u.mouthUv = {m.low.x, m.low.y, cut.pen, m.lift};
            u.mouthLine = {cut.half, cut.y - origin.y, cut.rise, cut.fall};
            u.eye = {cut.up.x, cut.up.y, cut.low.x, cut.low.y};
            u.open[0] = {ink.x, ink.y, ink.z, m.teeth.x};
            u.open[1] = {static_cast<f32>(cut.inside), m.teeth.y, m.tongue.x, m.tongue.y};
            u.open[2] = {enamel.x, enamel.y, enamel.z, 0.0f};
        }
        u32 tw = 0, th = 0;
        ctx.region_size(region, in.texel_scale_x(), tw, th);
        if (!tw || !th) {
            out = in;
            return OkStatus;
        }
        out = {ctx.texture(info().key, tw, th), region, tw, th};
        if (ctx.geometry_pass(info().key, PassStage::Effects, out.texture, ShaderId::effects_face_rig_part_vert,
                              ShaderId::effects_face_rig_part_frag,
                              {PassTexture{in.texture, {}, CommonSampler::LinearBorder},
                               PassTexture{{}, e.aux, CommonSampler::NearestClamp}},
                              &u, sizeof(u), vertices, false, false) == kInvalidIndex)
            return Errc::PipelineCompileFailed;
        return OkStatus;
    }
};

} // namespace

void register_face_rig_part_effect(EffectRegistry& r) { (void)r.add(std::make_unique<FaceRigPartEffect>()); }

} // namespace builtin
} // namespace aurea
