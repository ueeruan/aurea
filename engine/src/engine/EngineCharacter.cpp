// =============================================================================
//  Aurea / engine / EngineCharacter.cpp
//
//  AUREA LIVE2D: a API do estúdio de personagem. A UI só conhece a camada que a
//  pessoa tocou (a imagem com o rig ou a pré-composição "Rig — …"); aqui se
//  acha o Controle, e as regras de keyframe, expressões, movimentos prontos e
//  "Copiar de um vídeo" (character/AutoRig.hpp) são as mesmas nas plataformas.
// =============================================================================
#include "aurea/Engine.hpp"

#include "aurea/core/Log.hpp"
#include "aurea/character/AutoRig.hpp"
#include "aurea/effects/EffectRegistry.hpp"
#include "aurea/effects/FaceRigLimbs.hpp"
#include "aurea/media/MediaManager.hpp"
#include "aurea/media/ThumbnailService.hpp"
#include "aurea/timeline/LayerWorld.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <limits>
#include <new>
#include <thread>

namespace aurea {

using namespace face_rig;

/// O último vídeo copiado: as medidas ficam para os ajustes (intensidade,
/// suavidade, espelho) sem ler o vídeo de novo.
struct Engine::CharacterMotion {
    u64 layer = 0, control = 0, session = 0;
    u32 effect = 0;
    f64 fps = 30.0;
    std::vector<character::MotionSample> samples;
    std::vector<i64> local;       ///< tempo local do Controle de cada medida
};

/// O cabelo que a pessoa está mexendo: um personagem por vez.
struct Engine::CharacterLive {
    u64 layer = 0, session = 0, clock = 0;
    HairLive hair;
    Vec2 hand{};   ///< a mão no quadradinho do cabelo, −1..1
};

/// Onde moram os parâmetros do personagem.
struct Engine::CharacterControl {
    Composition* comp = nullptr;      ///< composição do Controle
    CompositionId compId{};
    LayerId layerId{};
    Layer* layer = nullptr;
    EffectInstance* effect = nullptr;
    const Layer* outer = nullptr;     ///< a pré-composição, quando há
    f64 ratio = 1.0;                  ///< fps de dentro / fps de fora
    [[nodiscard]] FrameIndex local(i64 outerFrame) const noexcept {
        if (!outer) return layer->local_time(FrameIndex{outerFrame});
        return layer->local_time(FrameIndex{static_cast<i64>(std::floor(outer->source_frame(FrameIndex{outerFrame}) * ratio + 1e-6))});
    }
    [[nodiscard]] bool locked() const noexcept { return layer->locked || (outer && outer->locked); }
};

namespace {

static_assert(Engine::kCharacterParams == kParamCount);

std::atomic<f32> gMotionProgress{1.0f};
std::atomic<bool> gMotionCancel{false};

EffectInstance* rig_effect(Layer& l) noexcept {
    for (EffectInstance& e : l.effects)
        if (e.type == effect_type_id(kFaceRigKey) && e.params.size() >= kParamCount) return &e;
    return nullptr;
}

bool scalar_param(u32 p) noexcept { return p < kFirstAnchor || p == kHairPhysics || p == kHairPullX || p == kHairPullY || p == kMouthForm || (p > kPartsRig && p < kLimbPoints); }

/// O tamanho da imagem original está nas partes ligadas ao Controle.
Vec2 control_size(const Composition& comp, LayerId control) noexcept {
    Vec2 size{1024.0f, 1024.0f};
    for (const LayerId id : comp.order().raw()) {
        const Layer* l = comp.layer(id);
        if (!l) continue;
        for (const EffectInstance& part : l->effects)
            if (part.type == effect_type_id(kFaceRigPartKey) && part.params.size() > kPartParamFullSize && part.params[kPartParamController].constant.ref == control.pack())
                size = Vec2{part.params[kPartParamFullSize].constant.v[0], part.params[kPartParamFullSize].constant.v[1]};
    }
    return Vec2{std::max(size.x, 1.0f), std::max(size.y, 1.0f)};
}

/// Os ossos guardados no Controle, em px: as âncoras são frações.
Rig control_rig(const Composition& comp, LayerId control, const EffectInstance& e) noexcept {
    const Vec2 size = control_size(comp, control);
    Anchors a;
    limbs_from([&](u32 p) { return Vec2{e.params[p].constant.v[0], e.params[p].constant.v[1]}; }, a.limb);
    return rig_of(a, size.x, size.y);
}

/// O personagem inteiro num instante: ossos e pose, como as partes leem.
struct Moment { Rig rig; Pose pose; f32 hair = 0.0f, idle = 0.0f; };
Moment moment_of(const Composition& comp, LayerId control, const Layer& l, const EffectInstance& e, const ParameterRegistry& specs, FrameIndex local) noexcept {
    std::array<ParamValue, kParamCount> v{};
    for (u32 p = 0; p < kParamCount; ++p) v[p] = evaluate_param(l.tracks, e, p, specs.at(p), local);
    const Vec2 size = control_size(comp, control);
    Moment m;
    m.rig = rig_of(anchors_from([&](u32 i) { return v[i].as_vec2(); }), size.x, size.y);
    m.pose = pose_from([&](u32 i) { return v[i].v[0]; }, static_cast<f64>(local.value) / std::max(comp.fps(), 1.0));
    m.hair = saturate(v[kHairPhysics].v[0]);
    m.idle = v[kIdle].v[0];
    return m;
}

/// Os quadradinhos: o que o x e o y de cada um mexem.
constexpr u32 kNoParam = kParamCount;
struct PadAxes { u32 x, y; };
PadAxes pad_axes(u32 pad) noexcept {
    switch (pad) {
        case Engine::kPadHead: return {kTurn, kNod};
        case Engine::kPadEyes: return {kGazeX, kGazeY};
        case Engine::kPadMouth: return {kSmile, kMouthOpen};
        case Engine::kPadHair: return {kHairPullX, kHairPullY};
        case Engine::kPadArmLeft: case Engine::kPadArmRight: return {kElbowLeft + pad - Engine::kPadArmLeft, kArmLiftLeft + pad - Engine::kPadArmLeft};
        case Engine::kPadLegLeft: case Engine::kPadLegRight: return {kLegLiftLeft + pad - Engine::kPadLegLeft, kKneeLeft + pad - Engine::kPadLegLeft};
        default: return {kBodySway, kNoParam};
    }
}
/// Quanto o parâmetro anda com o ponto na borda: `way` = −1 ou 1 na tela. O braço e
/// a perna abrem para o lado em que estão na imagem.
f32 pad_reach(u32 param, f32 way) noexcept {
    switch (param) {
        case kTurn: case kNod: return 30.0f;
        case kBodySway: return 10.0f;
        case kElbowLeft: return 100.0f;
        case kElbowRight: return -100.0f;
        case kArmLiftLeft: case kArmLiftRight: return way < 0.0f ? -120.0f : -60.0f;
        case kLegLiftLeft: return way < 0.0f ? -60.0f : -45.0f;
        case kLegLiftRight: return way > 0.0f ? 60.0f : 45.0f;
        case kKneeLeft: case kKneeRight: return -80.0f;
        default: return 1.0f;
    }
}
f32 pad_shown(u32 param, f32 value) noexcept {
    const f32 way = value * pad_reach(param, 1.0f) < 0.0f ? -1.0f : 1.0f;
    return clampf(value / pad_reach(param, way), -1.0f, 1.0f);
}

/// Grava um valor como a UI gravaria: com keyframes (ou com `key`), um
/// keyframe no instante; sem, o valor parado.
void write_param(Layer& l, EffectInstance& e, const ParameterRegistry& specs, u32 p, f32 value, FrameIndex local, bool key) noexcept {
    const ParamSpec& spec = specs.at(p);
    value = clampf(value, spec.minValue, spec.maxValue);
    Track* t = l.tracks.find(TrackProperty::EffectParam, e.id, param_track_key(p, 0));
    if (key || (t && !t->keys.empty())) {
        if (!t) {
            if (l.tracks.size() >= kMaxTrackCount) return;
            t = &l.tracks.get_or_create(TrackProperty::EffectParam, e.id, param_track_key(p, 0));
            t->staticValue = e.params[p].constant.v[0];
        }
        t->set(local, value);
        return;
    }
    e.params[p].constant.v[0] = value;
    if (t) t->staticValue = value;
}

f32 read_param(const Layer& l, const EffectInstance& e, const ParameterRegistry& specs, u32 p, FrameIndex local) noexcept {
    return evaluate_param(l.tracks, e, p, specs.at(p), local).v[0];
}

/// Expressões prontas: parâmetro e valor. O que não aparece volta ao repouso.
struct Value { u32 param; f32 value; };
constexpr u32 kFaceParams[] = {kEyeOpenLeft, kEyeOpenRight, kMouthOpen, kSmile, kBrowLeft, kBrowRight, kGazeX, kGazeY, kNod, kTilt};
constexpr u32 kExpressionCount = 10;
struct ExpressionPreset { Value v[8]; u32 count; };
const ExpressionPreset& expression_preset(u32 i) noexcept {
    static constexpr ExpressionPreset k[kExpressionCount] = {
        // neutro
        {{}, 0},
        // feliz
        {{{kSmile, 0.8f}, {kBrowLeft, 0.35f}, {kBrowRight, 0.35f}, {kEyeOpenLeft, 0.9f}, {kEyeOpenRight, 0.9f}}, 5},
        // rindo
        {{{kSmile, 1.0f}, {kMouthOpen, 0.55f}, {kEyeOpenLeft, 0.0f}, {kEyeOpenRight, 0.0f}, {kBrowLeft, 0.6f}, {kBrowRight, 0.6f}, {kNod, -5.0f}}, 7},
        // triste
        {{{kSmile, -0.7f}, {kBrowLeft, 0.45f}, {kBrowRight, 0.45f}, {kEyeOpenLeft, 0.65f}, {kEyeOpenRight, 0.65f}, {kGazeY, 0.6f}, {kNod, 8.0f}}, 7},
        // bravo
        {{{kSmile, -0.55f}, {kBrowLeft, -1.0f}, {kBrowRight, -1.0f}, {kEyeOpenLeft, 0.78f}, {kEyeOpenRight, 0.78f}, {kNod, 4.0f}}, 6},
        // surpreso
        {{{kMouthOpen, 0.6f}, {kBrowLeft, 1.0f}, {kBrowRight, 1.0f}, {kNod, -5.0f}}, 4},
        // tímido
        {{{kSmile, 0.4f}, {kGazeX, -0.8f}, {kGazeY, 0.45f}, {kEyeOpenLeft, 0.72f}, {kEyeOpenRight, 0.72f}, {kNod, 6.0f}, {kTilt, -7.0f}}, 7},
        // piscadinha
        {{{kSmile, 0.6f}, {kEyeOpenRight, 0.0f}, {kBrowRight, -0.3f}, {kBrowLeft, 0.4f}, {kTilt, 5.0f}}, 5},
        // sono
        {{{kEyeOpenLeft, 0.28f}, {kEyeOpenRight, 0.28f}, {kBrowLeft, -0.15f}, {kBrowRight, -0.15f}, {kNod, 9.0f}, {kGazeY, 0.4f}}, 6},
        // convencido
        {{{kSmile, 0.45f}, {kBrowLeft, 0.9f}, {kBrowRight, -0.45f}, {kEyeOpenRight, 0.75f}, {kEyeOpenLeft, 0.9f}, {kGazeX, 0.5f}, {kTilt, -4.0f}}, 7},
    };
    return k[i];
}

/// Movimentos prontos: ondas por parâmetro que começam e terminam no valor de
/// agora. `turns` = voltas por segundo (0 = segura o valor).
struct Wave { u32 param; f32 amount; f32 turns; f32 phase; bool positive; };
constexpr u32 kMotionCount = 11;
struct MotionPreset { Wave w[10]; u32 count; };
const MotionPreset& motion_preset(u32 i) noexcept {
    static constexpr MotionPreset k[kMotionCount] = {
        // sim
        {{{kNod, 13.0f, 1.5f, 0.0f, true}, {kEyeOpenLeft, -0.15f, 1.5f, 0.0f, true}, {kEyeOpenRight, -0.15f, 1.5f, 0.0f, true}}, 3},
        // não
        {{{kTurn, 17.0f, 1.2f, 0.0f, false}, {kGazeX, 0.35f, 1.2f, 0.12f, false}, {kTilt, 2.0f, 1.2f, 0.25f, false}}, 3},
        // falar
        {{{kMouthOpen, 0.62f, 3.3f, 0.0f, true}, {kMouthOpen, 0.25f, 2.1f, 0.3f, true}, {kNod, 2.5f, 0.9f, 0.0f, false},
          {kTurn, 4.0f, 0.4f, 0.0f, false}, {kBrowLeft, 0.35f, 0.7f, 0.0f, true}, {kBrowRight, 0.35f, 0.7f, 0.0f, true}}, 6},
        // dançar
        {{{kTilt, 9.0f, 1.0f, 0.0f, false}, {kBodySway, 5.0f, 1.0f, 0.06f, false}, {kNod, 5.0f, 2.0f, 0.0f, true},
          {kTurn, 7.0f, 0.5f, 0.0f, false}, {kSmile, 0.6f, 0.0f, 0.0f, true},
          {kArmLiftLeft, 30.0f, 1.0f, 0.0f, true}, {kArmLiftRight, 30.0f, 1.0f, 0.5f, true},
          {kElbowLeft, 28.0f, 1.0f, 0.1f, true}, {kElbowRight, 28.0f, 1.0f, 0.6f, true}, {kKneeLeft, 5.0f, 2.0f, 0.0f, true}}, 10},
        // olhar em volta
        {{{kTurn, 18.0f, 0.35f, 0.0f, false}, {kGazeX, 0.9f, 0.35f, 0.06f, false}, {kNod, 4.0f, 0.2f, 0.0f, false}}, 3},
        // rir
        {{{kNod, -7.0f, 3.2f, 0.0f, true}, {kMouthOpen, 0.5f, 3.2f, 0.0f, true}, {kBodySway, 1.6f, 3.2f, 0.0f, false},
          {kSmile, 1.0f, 0.0f, 0.0f, true}, {kEyeOpenLeft, -0.9f, 0.0f, 0.0f, true}, {kEyeOpenRight, -0.9f, 0.0f, 0.0f, true}}, 6},
        // balançar
        {{{kTilt, 6.0f, 0.25f, 0.0f, false}, {kBodySway, 4.0f, 0.25f, 0.08f, false}, {kTurn, 5.0f, 0.15f, 0.0f, false}}, 3},
        // tremer
        {{{kTurn, 3.0f, 9.0f, 0.0f, false}, {kTilt, 2.0f, 7.0f, 0.2f, false}, {kMouthOpen, 0.25f, 0.0f, 0.0f, true},
          {kBrowLeft, 0.8f, 0.0f, 0.0f, true}, {kBrowRight, 0.8f, 0.0f, 0.0f, true}}, 5},
        // acenar (o braço que acena sobe em character_motion: depende do desenho)
        {{{kHandRight, 16.0f, 2.2f, 0.1f, false}, {kElbowRight, 14.0f, 2.2f, 0.0f, false}, {kTilt, 4.0f, 0.5f, 0.0f, false},
          {kSmile, 0.7f, 0.0f, 0.0f, true}, {kBodySway, 1.5f, 0.5f, 0.1f, false}}, 5},
        // comemorar
        {{{kArmLiftLeft, 14.0f, 2.0f, 0.0f, true}, {kArmLiftRight, 14.0f, 2.0f, 0.0f, true}, {kHandLeft, 12.0f, 2.0f, 0.1f, false},
          {kHandRight, 12.0f, 2.0f, 0.1f, false}, {kSmile, 1.0f, 0.0f, 0.0f, true}, {kMouthOpen, 0.45f, 0.0f, 0.0f, true},
          {kNod, -6.0f, 2.0f, 0.0f, true}, {kBodySway, 2.5f, 1.0f, 0.0f, false}}, 8},
        // andar no lugar
        {{{kLegLiftLeft, 13.0f, 0.9f, 0.0f, false}, {kLegLiftRight, -13.0f, 0.9f, 0.0f, false}, {kKneeLeft, 20.0f, 0.9f, 0.2f, true},
          {kKneeRight, 20.0f, 0.9f, 0.7f, true}, {kArmLiftLeft, -13.0f, 0.9f, 0.0f, false}, {kArmLiftRight, 13.0f, 0.9f, 0.0f, false},
          {kElbowLeft, 12.0f, 0.9f, 0.5f, true}, {kElbowRight, 12.0f, 0.9f, 0.0f, true}, {kBodySway, 2.0f, 0.9f, 0.0f, false}, {kNod, 2.5f, 1.8f, 0.0f, true}}, 10},
    };
    return k[i];
}

character::MotionOptions options_from(const f32* o, u32 n) noexcept {
    const auto at = [&](u32 i, f32 def) { return o && i < n && std::isfinite(o[i]) ? o[i] : def; };
    character::MotionOptions r;
    r.strength = clampf(at(0, 1.0f), 0.0f, 2.0f);
    r.smoothing = saturate(at(1, 0.4f));
    r.mirror = at(2, 0.0f) > 0.5f;
    r.head = at(3, 1.0f) > 0.5f;
    r.eyes = at(4, 1.0f) > 0.5f;
    r.mouth = at(5, 1.0f) > 0.5f;
    r.brows = at(6, 1.0f) > 0.5f;
    r.body = at(7, 1.0f) > 0.5f;
    return r;
}

/// Quadro decodificado → RGB pequeno, com conta inteira nos formatos comuns de
/// vídeo (8 bits). Os outros passam pelo conversor das miniaturas.
bool small_picture(const DecodedFrame& f, u32 height, ThumbnailService::Image& out) {
    const bool three = f.format == PixelFormat::YUV420P, nv21 = f.format == PixelFormat::NV21;
    const u32 vw = f.visibleWidth ? f.visibleWidth : f.width, vh = f.visibleHeight ? f.visibleHeight : f.height;
    const u32 chroma = (f.width + 1) / 2;
    const bool plain = (three || nv21 || f.format == PixelFormat::NV12) && vw && vh && f.planes[0] && f.planes[1]
        && f.planeCount >= (three ? 3u : 2u) && (!three || (f.planes[2] && f.strides[2] >= chroma)) && f.strides[0] >= f.width
        && f.strides[1] >= chroma * (three ? 1u : 2u) && static_cast<u64>(f.cropLeft) + vw <= f.width && static_cast<u64>(f.cropTop) + vh <= f.height;
    const bool sideways = f.rotation == 90 || f.rotation == 270;
    const f64 wide = plain ? std::round(static_cast<f64>(height) * (sideways ? vh : vw) / (sideways ? vw : vh)) : 0.0;
    if (!plain || wide < 1.0 || wide > 4096.0) return frame_to_thumbnail(f, height, out);
    out.width = static_cast<u32>(wide);
    out.height = height;
    out.rgba.resize(static_cast<usize>(out.width) * height * 4);
    // Deitado, a coluna da saída escolhe a linha do quadro (e vice-versa).
    const auto index = [](u32 i, u32 n, u32 size, u32 from, bool flip) {
        const u32 k = std::min(size - 1, static_cast<u32>((static_cast<u64>(i) * 2 + 1) * size / (static_cast<u64>(n) * 2)));
        return from + (flip ? size - 1 - k : k);
    };
    const bool flipX = f.rotation == 180 || f.rotation == 270, flipY = f.rotation == 90 || f.rotation == 180;
    std::vector<u32> across(out.width);
    for (u32 x = 0; x < out.width; ++x)
        across[x] = sideways ? index(x, out.width, vh, f.cropTop, flipY) : index(x, out.width, vw, f.cropLeft, flipX);
    f32 kr = 0.2126f, kb = 0.0722f;
    f.color.coefficients(kr, kb);
    const f32 kg = 1.0f - kr - kb, ys = f.color.fullRange ? 1.0f : 255.0f / 219.0f, cs = f.color.fullRange ? 1.0f : 255.0f / 224.0f;
    const auto fixed = [](f32 v) { return static_cast<i32>(std::lround(v * 65536.0f)); };
    const i32 yk = fixed(ys), y0 = f.color.fullRange ? 0 : 16, rv = fixed(2.0f * (1.0f - kr) * cs), bu = fixed(2.0f * (1.0f - kb) * cs),
              gu = fixed(2.0f * (1.0f - kb) * kb / kg * cs), gv = fixed(2.0f * (1.0f - kr) * kr / kg * cs);
    const auto byte = [](i32 v) { return static_cast<u8>(std::clamp((v + 32768) >> 16, 0, 255)); };
    for (u32 oy = 0; oy < height; ++oy) {
        const u32 along = sideways ? index(oy, height, vw, f.cropLeft, flipX) : index(oy, height, vh, f.cropTop, flipY);
        u8* o = &out.rgba[static_cast<usize>(oy) * out.width * 4];
        for (u32 ox = 0; ox < out.width; ++ox, o += 4) {
            const u32 sx = sideways ? along : across[ox], sy = sideways ? across[ox] : along;
            const u8* c = f.planes[1] + static_cast<usize>(sy / 2) * f.strides[1];
            i32 u, v;
            if (three) { u = c[sx / 2]; v = f.planes[2][static_cast<usize>(sy / 2) * f.strides[2] + sx / 2]; }
            else { u = c[sx / 2 * 2 + (nv21 ? 1 : 0)]; v = c[sx / 2 * 2 + (nv21 ? 0 : 1)]; }
            u -= 128;
            v -= 128;
            const i32 l = (f.planes[0][static_cast<usize>(sy) * f.strides[0] + sx] - y0) * yk;
            o[0] = byte(l + rv * v);
            o[1] = byte(l - gu * u - gv * v);
            o[2] = byte(l + bu * u);
            o[3] = 255;
        }
    }
    return true;
}

/// Mede quadros seguidos em trechos paralelos. Cada trecho parte do último rosto
/// conhecido (a mesma pessoa, mesmo com outras na cena) e daí segue quadro a quadro.
class MotionReader {
public:
    static constexpr u32 kRun = 8;

    /// `most` = trechos paralelos que a memória dos quadros deixa ter.
    bool start(u32 most) {
        trackers_.resize(std::clamp(std::min(std::thread::hardware_concurrency() / 2u, most), 1u, 4u));
        for (character::FaceTracker& t : trackers_) if (!t.load()) return false;
        return true;
    }
    [[nodiscard]] u32 capacity() const noexcept { return static_cast<u32>(trackers_.size()) * kRun; }

    void measure(std::vector<character::Picture>& pictures, u32 count, std::vector<character::MotionSample>& out) {
        std::vector<character::MotionSample> result(count);
        const u32 runs = (count + kRun - 1) / kRun;
        std::vector<character::Face> last(runs);
        const auto work = [&](u32 r) {
            character::FaceTracker& tracker = trackers_[r];
            character::Face face, previous;
            u32 lost = 0;
            for (u32 i = r * kRun; i < std::min(count, (r + 1) * kRun); ++i) {
                if (gMotionCancel.load(std::memory_order_relaxed)) return;
                bool found = false;
                if (previous.found) found = tracker.track(pictures[i], previous, face, 1);
                else if (i == r * kRun && last_.found) {
                    // Longe do último rosto conhecido: a segunda volta acerta o recorte.
                    found = tracker.track(pictures[i], last_, face, 1);
                    if (found && r) { previous = face; found = tracker.track(pictures[i], previous, face, 1); }
                } else if (lost % 4 == 0) found = tracker.detect(pictures[i], face, 1, false);
                previous = found ? face : character::Face{};
                lost = found ? 0 : lost + 1;
                if (found) result[i] = character::measure(face);
            }
            last[r] = previous;
        };
        std::vector<std::thread> pool;
        // Sem thread livre no processo o std::thread lança: a faixa dele roda aqui.
        u32 started = 1;
        try {
            pool.reserve(runs);
            for (; started < runs; ++started) pool.emplace_back([&work, r = started] { work(r); });
        } catch (...) {
        }
        work(0);
        for (u32 r = started; r < runs; ++r) work(r);
        for (std::thread& t : pool) t.join();
        if (runs) last_ = last[runs - 1];
        out.insert(out.end(), result.begin(), result.end());
    }

private:
    std::vector<character::FaceTracker> trackers_;
    character::Face last_;
};

/// Lê o vídeo nos instantes pedidos e mede o rosto em cada um. false = cancelado
/// ou ilegível.
bool measure_video(VideoSourceFactory& factory, const Asset& asset, const std::vector<i64>& targetUs, f64 fps,
                   std::vector<character::MotionSample>& out) {
    auto dec = factory.open_video(asset, MediaPriority::Thumbnail);
    if (!dec) return false;
    const i64 halfFrame = static_cast<i64>(5e5 / fps);
    // O primeiro quadro em `want` (ou o seguinte), depois de um salto.
    const auto first_frame = [&](i64 want, FrameRef& frame, i64& pts) {
        if (!dec->seek_to_keyframe(want).ok()) return false;
        bool eos = false;
        for (i32 guard = 0; guard < 600 && !eos; ++guard) {
            FrameRef f;
            if (!dec->next_frame(want - halfFrame, f, pts, eos).ok()) return false;
            if (f && pts >= want - halfFrame) { frame = std::move(f); return true; }
        }
        return false;
    };
    // A altura em que o vídeo é lido sai do rosto do primeiro quadro: com o corpo
    // inteiro na cena o rosto fica pequeno e a pálpebra some em 2 px (o olho
    // treme e pisca sozinho). Lido maior, o rosto fica com ~200 px, até 1280.
    const u32 tall = asset.video.height ? asset.video.height : 576u;
    u32 height = std::clamp(tall, 240u, 576u);
    if (tall > 576u) {
        FrameRef frame;
        i64 pts = 0;
        ThumbnailService::Image probe;
        character::FaceTracker look;
        character::Picture picture;
        character::Face face;
        const u32 at = std::min(tall, 1280u);
        if (first_frame(targetUs.front(), frame, pts) && small_picture(*frame.get(), at, probe) && probe.width && look.load()) {
            picture.assign(probe.rgba.data(), probe.width, probe.height);
            if (look.detect(picture, face, 2, false)) {
                const f32 size = std::hypot(face.p[10].x - face.p[152].x, face.p[10].y - face.p[152].y);
                if (size > 1.0f) height = static_cast<u32>(std::clamp(200.0f * static_cast<f32>(at) / size, 576.0f, static_cast<f32>(at)));
            }
        }
    }
    // Quadros guardados por vez: ~48 MB de pirâmides RGB, qualquer que seja a altura.
    const f64 aspect = asset.video.width && asset.video.height ? static_cast<f64>(asset.video.width) / asset.video.height : 9.0 / 16.0;
    const f64 perPicture = static_cast<f64>(height) * height * aspect * 3.0 * 1.34;
    MotionReader reader;
    if (!reader.start(static_cast<u32>(std::max(1.0, 48.0e6 / (perPicture * MotionReader::kRun))))) return false;
    i64 lastPts = std::numeric_limits<i64>::min();
    std::vector<character::Picture> pictures(reader.capacity());
    ThumbnailService::Image img;
    std::vector<u32> source;                       // quadro pedido → quadro medido
    std::vector<character::MotionSample> measured;
    u32 waiting = 0, taken = 0;
    u64 spent[3] = {};                             // decodificar, converter, medir
    const auto flush = [&] {
        const u64 t = monotonic_ns();
        reader.measure(pictures, waiting, measured);
        waiting = 0;
        spent[2] += monotonic_ns() - t;
        gMotionProgress.store(0.02f + 0.94f * static_cast<f32>(source.size()) / static_cast<f32>(targetUs.size()), std::memory_order_relaxed);
    };
    for (usize i = 0; i < targetUs.size(); ++i) {
        if (gMotionCancel.load(std::memory_order_relaxed)) return false;
        const i64 want = targetUs[i];
        // Vídeo com menos quadros que a composição: o mesmo quadro de novo.
        if (i > 0 && want >= targetUs[i - 1] && want <= lastPts) { source.push_back(source.back()); continue; }
        if (i == 0 || want < lastPts - halfFrame) {
            if (!dec->seek_to_keyframe(want).ok()) break;
            lastPts = std::numeric_limits<i64>::min();
        }
        u64 t = monotonic_ns();
        FrameRef frame;
        bool eos = false;
        for (i32 guard = 0; guard < 600 && !eos; ++guard) {
            FrameRef f;
            i64 pts = 0;
            if (!dec->next_frame(want - halfFrame, f, pts, eos).ok()) { eos = true; break; }
            if (!f) continue;
            lastPts = pts;
            if (pts >= want - halfFrame) { frame = std::move(f); break; }
        }
        u64 now = monotonic_ns();
        spent[0] += now - t;
        if (!frame || !small_picture(*frame.get(), height, img) || !img.width) break;
        pictures[waiting++].assign(img.rgba.data(), img.width, img.height);
        spent[1] += monotonic_ns() - now;
        source.push_back(taken++);
        if (waiting == reader.capacity()) flush();
    }
    if (waiting) flush();
    if (gMotionCancel.load(std::memory_order_relaxed)) return false;
    out.clear();
    out.reserve(source.size());
    for (const u32 k : source) out.push_back(measured[k]);
    AUREA_LOG_INFO("movimento do video: %u quadros a %u px, decodificar %u ms, converter %u ms, medir %u ms", taken, height,
                   static_cast<u32>(spent[0] / 1000000u), static_cast<u32>(spent[1] / 1000000u), static_cast<u32>(spent[2] / 1000000u));
    return out.size() >= 2;
}

} // namespace

bool Engine::character_rig_locked(u64 layerId, CompositionId& comp, LayerId& control) noexcept {
    CharacterControl c;
    if (!character_control_locked(layerId, c) || c.locked() || c.effect->params[kPartsRig].constant.v[0] < 0.5f) return false;
    comp = c.compId;
    control = c.layerId;
    return true;
}

bool Engine::character_control_locked(u64 layerId, CharacterControl& out) noexcept {
    out = CharacterControl{};
    if (!project_) return false;
    Timeline& timeline = project_->timeline();
    Composition* comp = timeline.composition(timeline.current());
    Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    if (!l) return false;
    if (EffectInstance* e = rig_effect(*l)) {
        out.comp = comp;
        out.compId = timeline.current();
        out.layerId = LayerId::unpack(layerId);
        out.layer = l;
        out.effect = e;
        return true;
    }
    // 20/12/2026 (Discord 1.2.4, item 2): uma PARTE do personagem (dentro do
    // "Rig — …") manda no Controle dela. Antes o painel Live2D tratava a parte
    // como imagem solta e oferecia "Criar personagem"/"Ajustar pontos" nela,
    // empilhando um segundo rig numa peça já recortada.
    for (const EffectInstance& part : l->effects) {
        if (part.type != effect_type_id(kFaceRigPartKey) || part.params.size() <= kPartParamController) continue;
        const u64 ref = part.params[kPartParamController].constant.ref;
        Layer* c = ref ? comp->layer(LayerId::unpack(ref)) : nullptr;
        EffectInstance* e = c && c != l && c->kind == LayerKind::Null ? rig_effect(*c) : nullptr;
        if (!e || e->params[kPartsRig].constant.v[0] < 0.5f) break;
        out.comp = comp;
        out.compId = timeline.current();
        out.layerId = LayerId::unpack(ref);
        out.layer = c;
        out.effect = e;
        return true;
    }
    if (l->kind != LayerKind::Composition) return false;
    Composition* inner = timeline.composition(l->nested.composition);
    if (!inner || inner == comp || !(comp->fps() > 0.0)) return false;
    for (const LayerId id : inner->order().raw()) {
        Layer* c = inner->layer(id);
        EffectInstance* e = c && c->kind == LayerKind::Null ? rig_effect(*c) : nullptr;
        if (!e || e->params[kPartsRig].constant.v[0] < 0.5f) continue;
        out.comp = inner;
        out.compId = l->nested.composition;
        out.layerId = id;
        out.layer = c;
        out.effect = e;
        out.outer = l;
        out.ratio = inner->fps() / comp->fps();
        return true;
    }
    return false;
}

/// Em volta de toda edição da pose: se a cabeça andou, o cabelo corre atrás dela.
struct Engine::CharacterKick {
    Engine& e;
    u64 layer;
    const CharacterControl& c;
    const ParameterRegistry& specs;
    Vec2 before{};
    [[nodiscard]] Vec2 now() const noexcept {
        const Moment m = moment_of(*c.comp, c.layerId, *c.layer, *c.effect, specs, c.local(e.playback_.current().value));
        const f32 x = read_param(*c.layer, *c.effect, specs, kHairPullX, c.local(e.playback_.current().value));
        const f32 y = read_param(*c.layer, *c.effect, specs, kHairPullY, c.local(e.playback_.current().value));
        return head_drive(m.rig, m.pose) + hair_pull(m.rig, x, y);
    }
    CharacterKick(Engine& engine, u64 layerId, const CharacterControl& control, const ParameterRegistry& registry) noexcept
        : e(engine), layer(layerId), c(control), specs(registry), before(now()) {}
    ~CharacterKick() {
        const Vec2 d = now() - before;
        if (d.length() < 0.05f || e.playback_.playing()) return;
        if (CharacterLive* live = e.character_live_for(layer)) live->hair.kick(d);
    }
};

Engine::CharacterLive* Engine::character_live_for(u64 layerId) noexcept {
    if (!characterLive_ || characterLive_->layer != layerId || characterLive_->session != projectSession_) {
        characterLive_.reset(new (std::nothrow) CharacterLive{});
        if (!characterLive_) return nullptr;
        characterLive_->layer = layerId;
        characterLive_->session = projectSession_;
        characterLive_->clock = monotonic_ns();
    }
    return characterLive_.get();
}

bool Engine::character_live_locked(u64 now, LiveHair& out) noexcept {
    out = LiveHair{};
    CharacterControl c;
    CharacterLive& live = *characterLive_;
    if (live.session != projectSession_ || !character_control_locked(live.layer, c)) {
        characterLive_.reset();
        return true;
    }
    const bool before = live.hair.moving();
    (void)live.hair.step(now > live.clock ? static_cast<f64>(now - live.clock) * 1e-9 : 0.0);
    live.clock = std::max(live.clock, now);
    if (!live.hair.active()) {
        characterLive_.reset();
        return true;   // o último quadro, já sem nada ao vivo
    }
    const ParameterRegistry* specs = effectRegistry_.params(effect_type_id(kFaceRigKey));
    if (!specs) return false;
    out.on = true;
    out.composition = c.compId.pack();
    out.control = c.layerId.pack();
    static_assert(LiveHair::kLinks == kHairLinks);
    live.hair.links(saturate(read_param(*c.layer, *c.effect, *specs, kHairPhysics, c.local(playback_.current().value))), out.link);
    out.pull = saturate(live.hand.length());
    return before || live.hair.moving();
}

u32 Engine::query_character_pads(u64 layerId, f32* out, u32 capacity) noexcept {
    if (!out || capacity < kPadFloats) return kPadFloats;
    std::fill(out, out + kPadFloats, 0.0f);
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    CharacterControl c;
    const ParameterRegistry* specs = effectRegistry_.params(effect_type_id(kFaceRigKey));
    if (!specs || !character_control_locked(layerId, c) || !c.outer || c.locked()) return kPadFloats;
    const FrameIndex local = c.local(playback_.current().value);
    const Moment m = moment_of(*c.comp, c.layerId, *c.layer, *c.effect, *specs, local);
    const Rig& r = m.rig;
    const f32 width = std::max(1.0f, static_cast<f32>(c.comp->width())), height = std::max(1.0f, static_cast<f32>(c.comp->height()));
    const FrameIndex inner{local.value - c.layer->offset.value + c.layer->start.value};
    HairMotion swing;
    CharacterLive* live = characterLive_ && characterLive_->layer == layerId && characterLive_->session == projectSession_ ? characterLive_.get() : nullptr;
    if (live) live->hair.links(m.hair, swing.link);
    const Vec2 kept = hair_pull(r, read_param(*c.layer, *c.effect, *specs, kHairPullX, local), read_param(*c.layer, *c.effect, *specs, kHairPullY, local));
    for (Vec2& l : swing.link) l += kept;
    swing.pull = saturate(std::max(live ? live->hand.length() : 0.0f, kept.length() / std::max(0.8f * r.faceR.x, 1.0f)));
    swing.wind = hair_wind(m.idle, m.hair);
    swing.seconds = static_cast<f64>(local.value) / std::max(c.comp->fps(), 1.0);
    // Onde o ponto de repouso `p` da parte `role` está agora, em fração da caixa da camada.
    const auto place = [&](u32 role, Vec2 p, Vec2& uv) {
        for (const LayerId id : c.comp->order().raw()) {
            const Layer* l = c.comp->layer(id);
            if (!l || !l->visible) continue;
            for (const EffectInstance& part : l->effects) {
                if (part.type != effect_type_id(kFaceRigPartKey) || part.params.size() <= kPartParamLid
                    || part.params[kPartParamController].constant.ref != c.layerId.pack()
                    || static_cast<u32>(std::lround(part.params[kPartParamRole].constant.v[0])) != role) continue;
                const auto point = [&](u32 i) { return part.params[i].constant.as_vec2(); };
                const Vec2 q = part_displace(r, m.pose, role, part.params[kPartParamDepth].constant.v[0], swing, point(kPartParamLid), p) - point(kPartParamOrigin);
                const Vec4 w = world::world_2d_frac(*c.comp, *l, static_cast<f64>(inner.value)) * Vec4{q.x, q.y, 0.0f, 1.0f};
                uv = Vec2{w.x / width, w.y / height};
                return std::isfinite(uv.x) && std::isfinite(uv.y);
            }
        }
        return false;
    };
    const auto keyed = [&](u32 p) {
        if (p >= kParamCount) return 0.0f;
        const Track* t = c.layer->tracks.find(TrackProperty::EffectParam, c.effect->id, param_track_key(p, 0));
        return !t || t->keys.empty() ? 0.0f : t->find_exact(local) != kInvalidIndex ? 2.0f : 1.0f;
    };
    u32 count = 0;
    const auto add = [&](u32 pad, u32 role, Vec2 p, u32 side) {
        Vec2 uv;
        if (!place(role, p, uv)) return false;
        const PadAxes axes = pad_axes(pad);
        f32 x = pad_shown(axes.x, read_param(*c.layer, *c.effect, *specs, axes.x, local));
        f32 y = axes.y < kParamCount ? pad_shown(axes.y, read_param(*c.layer, *c.effect, *specs, axes.y, local)) : 0.0f;
        if (pad == kPadHair && live) {
            // Solto, o ponto balança junto com o cabelo.
            const Vec2 full = hair_pull(r, 1.0f, 1.0f), at = live->hair.x[1];
            const bool hand = live->hand.x != 0.0f || live->hand.y != 0.0f;
            x = hand ? live->hand.x : clampf(x + at.x / std::max(full.x, 1.0f), -1.0f, 1.0f);
            y = hand ? live->hand.y : clampf(y + at.y / std::max(full.y, 1.0f), -1.0f, 1.0f);
        }
        const f32 row[kPadStride] = {static_cast<f32>(pad), uv.x, uv.y, static_cast<f32>(side), x, y,
                                     std::max(keyed(axes.x), keyed(axes.y)), axes.y < kParamCount ? 0.0f : 1.0f};
        std::copy(row, row + kPadStride, out + kPadHeader + count * kPadStride);
        ++count;
        return true;
    };
    // De cima para baixo em cada lado.
    (void)add(kPadHead, kPartFace, Vec2{r.face.x - 0.35f * r.faceR.x, r.face.y - 0.15f * r.faceR.y}, 0);
    (void)add(kPadEyes, kPartIrisR, r.eye[1], 1);
    const Vec2 strand{r.face.x - 0.98f * r.faceR.x, r.face.y + 0.55f * r.faceR.y};
    if (!add(kPadHair, kPartHairBack, strand, 0)) (void)add(kPadHair, kPartHairFront, Vec2{r.face.x - 0.4f * r.faceR.x, r.eye[0].y - 1.6f * r.eyeR[0].y}, 0);
    (void)add(kPadMouth, kPartMouth, r.mouth, 1);
    (void)add(kPadBody, kPartBody, Vec2{r.neck.x + 0.15f * r.faceR.x, std::min(r.neck.y + 0.75f * r.faceR.y, 0.97f * r.height)}, 1);
    for (u32 l = 0; l < kLimbCount; ++l) {
        const LimbBones& b = r.limb[l];
        if (b.found) (void)add(kPadArmLeft + l, kPartArmLeft + l, b.bends ? b.end : b.mid, l & 1u);
    }
    out[0] = static_cast<f32>(count);
    out[1] = live && (live->hair.moving()) ? 1.0f : 0.0f;
    return kPadFloats;
}

bool Engine::character_pad_move(u64 layerId, u32 pad, f32 x, f32 y, u32 phase) noexcept {
    if (pad >= kPadCount || phase > 2 || !std::isfinite(x) || !std::isfinite(y)) return false;
    x = clampf(x, -1.0f, 1.0f);
    y = clampf(y, -1.0f, 1.0f);
    const PadAxes axes = pad_axes(pad);
    if (pad == kPadHair) {
        std::lock_guard<std::mutex> lock(modelMutex_);
        drain_commands_locked();
        CharacterControl c;
        const ParameterRegistry* specs = effectRegistry_.params(effect_type_id(kFaceRigKey));
        if (!specs || !character_control_locked(layerId, c) || c.locked()) return false;
        const auto keyed = [&](u32 p) {
            const Track* t = c.layer->tracks.find(TrackProperty::EffectParam, c.effect->id, param_track_key(p, 0));
            return t && !t->keys.empty();
        };
        if (!keyed(axes.x) && !keyed(axes.y)) {
            CharacterLive* live = character_live_for(layerId);
            if (!live) return false;
            const Moment m = moment_of(*c.comp, c.layerId, *c.layer, *c.effect, *specs, c.local(playback_.current().value));
            const Vec2 rest{pad_shown(kHairPullX, read_param(*c.layer, *c.effect, *specs, kHairPullX, c.local(playback_.current().value))),
                            pad_shown(kHairPullY, read_param(*c.layer, *c.effect, *specs, kHairPullY, c.local(playback_.current().value)))};
            live->hand = phase == 2 ? Vec2{} : Vec2{x, y};
            live->hair.pull = phase == 2 ? Vec2{} : hair_pull(m.rig, x, y) - hair_pull(m.rig, rest.x, rest.y);
            request_render();
            return true;
        }
    }
    if (phase == 2) return true;
    const u32 params[2] = {axes.x, axes.y};
    const f32 values[2] = {x * pad_reach(axes.x, x < 0.0f ? -1.0f : 1.0f),
                           axes.y < kParamCount ? (axes.y == kMouthOpen ? std::max(y, 0.0f) : y * pad_reach(axes.y, y < 0.0f ? -1.0f : 1.0f)) : 0.0f};
    return character_set(layerId, params, values, axes.y < kParamCount ? 2 : 1, phase == 1, false);
}

u32 Engine::query_character(u64 layerId, f32* out, u32 capacity) noexcept {
    if (!out || capacity < kCharacterFloats) return kCharacterFloats;
    std::fill(out, out + kCharacterFloats, 0.0f);
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    CharacterControl c;
    const ParameterRegistry* specs = effectRegistry_.params(effect_type_id(kFaceRigKey));
    if (!specs || !character_control_locked(layerId, c)) return kCharacterFloats;
    const FrameIndex local = c.local(playback_.current().value);
    out[0] = c.outer || c.effect->params[kPartsRig].constant.v[0] > 0.5f ? 2.0f : 1.0f;
    out[1] = c.effect->params[kPlaced].constant.v[0];
    out[2] = character_ && character_->layer == layerId && character_->session == projectSession_
                     && character_->control == c.layerId.pack() ? static_cast<f32>(character_->samples.size()) : 0.0f;
    out[3] = c.locked() ? 1.0f : 0.0f;
    for (u32 p = 0; p < kParamCount; ++p) {
        if (!scalar_param(p)) continue;
        out[kCharacterHeader + p] = read_param(*c.layer, *c.effect, *specs, p, local);
        const Track* t = c.layer->tracks.find(TrackProperty::EffectParam, c.effect->id, param_track_key(p, 0));
        out[kCharacterHeader + kCharacterParams + p] = !t || t->keys.empty() ? 0.0f : t->find_exact(local) != kInvalidIndex ? 2.0f : 1.0f;
    }
    out[kCharacterHeader + kLimbsFound] = out[0] > 1.5f ? c.effect->params[kLimbsFound].constant.v[0] : 0.0f;
    return kCharacterFloats;
}

Result<u64> Engine::character_create(u64 layerId, bool alive) noexcept {
    u64 control = 0;
    auto made = split_character(layerId, kInvalidIndex, &control, alive);
    if (!made.ok()) AUREA_LOG_WARN("personagem nao criado (%d): %s", static_cast<int>(made.status().code()), std::string(made.status().detail()).c_str());
    return made;
}

bool Engine::character_set(u64 layerId, const u32* params, const f32* values, u32 count, bool continuing, bool key) noexcept {
    if (!params || !values || !count || count > kParamCount) return false;
    for (u32 i = 0; i < count; ++i) if (!scalar_param(params[i]) || !std::isfinite(values[i])) return false;
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    CharacterControl c;
    const ParameterRegistry* specs = effectRegistry_.params(effect_type_id(kFaceRigKey));
    if (!specs || !character_control_locked(layerId, c) || c.locked()) return false;
    if (!continuing) history_.before_mutation(*c.comp, c.compId, "mexer no personagem");
    bump_model_revision_locked();
    const FrameIndex local = c.local(playback_.current().value);
    const CharacterKick kick(*this, layerId, c, *specs);
    for (u32 i = 0; i < count; ++i) write_param(*c.layer, *c.effect, *specs, params[i], values[i], local, key);
    project_->mark_dirty();
    request_render();
    return true;
}

bool Engine::character_expression(u64 layerId, u32 expression) noexcept {
    if (expression >= kExpressionCount) return false;
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    CharacterControl c;
    const ParameterRegistry* specs = effectRegistry_.params(effect_type_id(kFaceRigKey));
    if (!specs || !character_control_locked(layerId, c) || c.locked()) return false;
    history_.before_mutation(*c.comp, c.compId, "expressão do personagem");
    bump_model_revision_locked();
    const FrameIndex local = c.local(playback_.current().value);
    const ExpressionPreset& preset = expression_preset(expression);
    const CharacterKick kick(*this, layerId, c, *specs);
    const auto track = [&](u32 p) { return c.layer->tracks.find(TrackProperty::EffectParam, c.effect->id, param_track_key(p, 0)); };
    // Com keyframes no rosto, a expressão entra nos 6 quadros antes do cabeçote.
    bool animated = false;
    for (u32 p : kFaceParams) if (const Track* t = track(p)) animated = animated || !t->keys.empty();
    const FrameIndex from{std::max(local.value - 6, c.layer->offset.value)};
    for (u32 p : kFaceParams) {
        f32 value = p == kEyeOpenLeft || p == kEyeOpenRight ? 1.0f : 0.0f;
        for (u32 i = 0; i < preset.count; ++i) if (preset.v[i].param == p) value = preset.v[i].value;
        if (animated && from < local) {
            const f32 before = read_param(*c.layer, *c.effect, *specs, p, from);
            if (Track* t = track(p))
                t->keys.erase(std::remove_if(t->keys.begin(), t->keys.end(), [&](const Keyframe& k) { return k.time.value > from.value && k.time < local; }), t->keys.end());
            write_param(*c.layer, *c.effect, *specs, p, before, from, true);
        }
        write_param(*c.layer, *c.effect, *specs, p, value, local, animated);
    }
    project_->mark_dirty();
    request_render();
    return true;
}

bool Engine::character_motion(u64 layerId, u32 motion, f32 seconds) noexcept try {
    if (motion >= kMotionCount || !std::isfinite(seconds) || seconds <= 0.0f) return false;
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    CharacterControl c;
    const ParameterRegistry* specs = effectRegistry_.params(effect_type_id(kFaceRigKey));
    if (!specs || !character_control_locked(layerId, c) || c.locked()) return false;
    const f64 fps = c.comp->fps() > 0.0 ? c.comp->fps() : 30.0;
    const i64 from = c.local(playback_.current().value).value;
    const i64 frames = std::clamp<i64>(static_cast<i64>(std::llround(static_cast<f64>(seconds) * fps)), 4, 3600);
    history_.before_mutation(*c.comp, c.compId, "movimento do personagem");
    bump_model_revision_locked();
    const MotionPreset& preset = motion_preset(motion);
    const f32 fade = std::min(0.22f * seconds, 0.35f);
    // Membro que a imagem não tem não ganha keyframe; acenar e comemorar partem de
    // uma pose (o braço sobe, balança lá em cima e volta).
    const Rig rig = control_rig(*c.comp, c.layerId, *c.effect);
    const bool onlyLeft = motion == 8 && !rig.limb[kArmRight].found && rig.limb[kArmLeft].found;
    std::vector<Wave> waves;
    for (u32 i = 0; i < preset.count; ++i) {
        Wave w = preset.w[i];
        if (w.param >= kArmLiftLeft && w.param <= kFootRight) {
            const u32 at = (w.param - kArmLiftLeft) ^ (onlyLeft ? 1u : 0u);
            w.param = kArmLiftLeft + at;
            if (!rig.limb[(at >= 6u ? 2u : 0u) + (at & 1u)].found) continue;
        }
        waves.push_back(w);
    }
    f32 hold[kLimbParams];
    bool held[kLimbParams];
    if ((motion == 8 || motion == 9) && body_pose(rig, motion == 8 ? 3u : 2u, hold, held))
        for (u32 i = 0; i < kLimbParams; ++i)
            if (held[i]) waves.push_back({kArmLiftLeft + i, hold[i] - read_param(*c.layer, *c.effect, *specs, kArmLiftLeft + i, FrameIndex{from}), 0.0f, 0.0f, true});
    for (u32 i = 0; i < waves.size(); ++i) {
        const u32 p = waves[i].param;
        bool done = false;
        for (u32 k = 0; k < i; ++k) done = done || waves[k].param == p;
        if (done) continue;
        const f32 base = read_param(*c.layer, *c.effect, *specs, p, FrameIndex{from});
        std::vector<f32> curve(static_cast<usize>(frames) + 1);
        for (i64 f = 0; f <= frames; ++f) {
            const f32 t = static_cast<f32>(static_cast<f64>(f) / fps);
            f32 v = 0.0f;
            for (u32 k = i; k < waves.size(); ++k) {
                const Wave& w = waves[k];
                if (w.param != p) continue;
                const f32 phase = 2.0f * kPi * (w.turns * t + w.phase);
                v += w.amount * (w.turns <= 0.0f ? 1.0f : w.positive ? 0.5f - 0.5f * std::cos(phase) : std::sin(phase));
            }
            const f32 in = saturate(t / fade), out = saturate((seconds - t) / fade);
            curve[static_cast<usize>(f)] = base + v * in * in * (3.0f - 2.0f * in) * out * out * (3.0f - 2.0f * out);
        }
        write_curve_locked(c, p, curve, from, 0.01f * (specs->at(p).maxValue - specs->at(p).minValue));
    }
    project_->mark_dirty();
    request_render();
    return true;
} catch (const std::bad_alloc&) {
    return false;
}

bool Engine::character_body_pose(u64 layerId, u32 pose) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    CharacterControl c;
    const ParameterRegistry* specs = effectRegistry_.params(effect_type_id(kFaceRigKey));
    if (!specs || !character_control_locked(layerId, c) || c.locked() || c.effect->params[kPartsRig].constant.v[0] < 0.5f) return false;
    f32 degrees[kLimbParams];
    bool on[kLimbParams];
    if (!body_pose(control_rig(*c.comp, c.layerId, *c.effect), pose, degrees, on)) return false;
    history_.before_mutation(*c.comp, c.compId, "pose do corpo");
    const CharacterKick kick(*this, layerId, c, *specs);
    bump_model_revision_locked();
    const FrameIndex local = c.local(playback_.current().value);
    // Com keyframes nos membros, a pose entra nos 10 quadros antes do cabeçote.
    bool animated = false;
    const auto track = [&](u32 p) { return c.layer->tracks.find(TrackProperty::EffectParam, c.effect->id, param_track_key(p, 0)); };
    for (u32 i = 0; i < kLimbParams; ++i) if (const Track* t = track(kArmLiftLeft + i)) animated = animated || !t->keys.empty();
    const FrameIndex from{std::max(local.value - 10, c.layer->offset.value)};
    for (u32 i = 0; i < kLimbParams; ++i) {
        if (!on[i]) continue;
        const u32 p = kArmLiftLeft + i;
        if (animated && from < local) {
            const f32 before = read_param(*c.layer, *c.effect, *specs, p, from);
            if (Track* t = track(p))
                t->keys.erase(std::remove_if(t->keys.begin(), t->keys.end(), [&](const Keyframe& k) { return k.time.value > from.value && k.time < local; }), t->keys.end());
            write_param(*c.layer, *c.effect, *specs, p, before, from, true);
        }
        write_param(*c.layer, *c.effect, *specs, p, degrees[i], local, animated);
    }
    project_->mark_dirty();
    request_render();
    return true;
}

/// Troca os keyframes do trecho por `curve` (um valor por quadro local).
void Engine::write_curve_locked(CharacterControl& c, u32 param, const std::vector<f32>& curve, i64 from, f32 tolerance) {
    const ParameterRegistry* specs = effectRegistry_.params(effect_type_id(kFaceRigKey));
    if (!specs || curve.empty()) return;
    const ParamSpec& spec = specs->at(param);
    Track* t = c.layer->tracks.find(TrackProperty::EffectParam, c.effect->id, param_track_key(param, 0));
    if (!t) {
        if (c.layer->tracks.size() >= kMaxTrackCount) return;
        t = &c.layer->tracks.get_or_create(TrackProperty::EffectParam, c.effect->id, param_track_key(param, 0));
        t->staticValue = c.effect->params[param].constant.v[0];
    }
    const i64 to = from + static_cast<i64>(curve.size()) - 1;
    std::vector<Keyframe> keys;
    for (const Keyframe& k : t->keys) if (k.time.value < from) keys.push_back(k);
    for (const u32 i : character::reduce_keys(curve, tolerance)) {
        Keyframe k;
        k.time = FrameIndex{from + static_cast<i64>(i)};
        k.value = clampf(curve[i], spec.minValue, spec.maxValue);
        keys.push_back(k);
    }
    for (const Keyframe& k : t->keys) if (k.time.value > to) keys.push_back(k);
    t->keys = std::move(keys);
    t->lastIndex = 0u;
}

bool Engine::write_motion_locked(CharacterControl& c, const CharacterMotion& m, const character::MotionOptions& options) {
    character::MotionCurves curves;
    if (m.local.size() != m.samples.size() || !character::solve_motion(m.samples, m.fps, options, curves)) return false;
    const i64 from = m.local.front(), to = m.local.back();
    if (to <= from) return false;
    for (u32 ch = 0; ch < character::kMotionChannels; ++ch) {
        if (!character::motion_channel_on(ch, options)) continue;
        // Um valor por quadro do Controle (os fps de dentro e de fora podem diferir).
        const std::vector<f32>& v = curves.value[ch];
        std::vector<f32> curve(static_cast<usize>(to - from) + 1);
        usize k = 0;
        for (i64 f = from; f <= to; ++f) {
            while (k + 2 < m.local.size() && m.local[k + 1] <= f) ++k;
            const f32 span = static_cast<f32>(std::max<i64>(m.local[k + 1] - m.local[k], 1));
            curve[static_cast<usize>(f - from)] = v[k] + (v[k + 1] - v[k]) * saturate(static_cast<f32>(f - m.local[k]) / span);
        }
        write_curve_locked(c, character::motion_params()[ch], curve, from, character::motion_tolerance(ch));
    }
    return true;
}

f32 Engine::character_progress() const noexcept { return gMotionProgress.load(std::memory_order_relaxed); }
void Engine::character_cancel() noexcept { gMotionCancel.store(true, std::memory_order_relaxed); }

Result<u32> Engine::character_copy_video(u64 layerId, u64 videoLayerId, const std::string& videoPath, const f32* options, u32 count) noexcept try {
    std::lock_guard<std::recursive_mutex> admission(sourceImportMutex_);
    struct Done { ~Done() { gMotionProgress.store(1.0f, std::memory_order_relaxed); } } done;
    gMotionCancel.store(false, std::memory_order_relaxed);
    gMotionProgress.store(0.01f, std::memory_order_relaxed);
    const character::MotionOptions wanted = options_from(options, count);
    VideoSourceFactory* factory = config_.mediaFactory;
    if (!factory) return Status{Errc::InvalidState, "sem decodificador"};

    // 1) O que ler: a camada de vídeo, nos quadros em que ela e o personagem
    // aparecem juntos; ou um arquivo, a partir do cabeçote.
    Asset asset;
    i64 fileUs = 0;
    if (!videoLayerId) {
        MediaProbe probe;
        if (videoPath.empty() || !factory->probe(videoPath.c_str(), probe) || !probe.hasVideo) return Status{Errc::IoError, "video ilegivel"};
        asset.kind = AssetKind::Video;
        asset.sourcePath = videoPath;
        asset.video.width = probe.video.display_width();
        asset.video.height = probe.video.display_height();
        asset.video.fps = probe.video.fps;
        fileUs = probe.video.durationUs;
        if (fileUs <= 0) return Status{Errc::IoError, "video sem duracao"};
    }
    constexpr i64 kMaxFrames = 7200;
    std::vector<i64> targetUs, outerFrames;
    f64 fps = 30.0;
    u64 session = 0;
    CompositionId compId{};
    {
        std::lock_guard<std::mutex> lock(modelMutex_);
        drain_commands_locked();
        CharacterControl c;
        if (!character_control_locked(layerId, c)) return Status{Errc::NotFound, "camada sem personagem"};
        if (c.locked()) return Status{Errc::InvalidState, "camada travada"};
        const Composition* comp = current_composition();
        const Layer* target = comp->layer(LayerId::unpack(layerId));
        fps = comp->fps() > 0.0 ? comp->fps() : 30.0;
        session = projectSession_;
        compId = project_->timeline().current();
        if (videoLayerId) {
            const Layer* v = comp->layer(LayerId::unpack(videoLayerId));
            const Asset* a = v && v->kind == LayerKind::Video ? project_->asset(v->source) : nullptr;
            if (!a || !a->has_video()) return Status{Errc::InvalidArgument, "escolha uma camada de video"};
            asset = *a;
            asset.sourcePath = resolve_asset_path(asset.sourcePath);
            const i64 from = std::max(v->start.value, target->start.value), to = std::min({v->end.value, target->end.value, from + kMaxFrames});
            for (i64 f = from; f < to; ++f) {
                outerFrames.push_back(f);
                targetUs.push_back(static_cast<i64>(std::llround(std::max(0.0, v->source_frame(FrameIndex{f})) * 1e6 / fps)));
            }
        } else {
            const i64 from = std::max(playback_.current().value, target->start.value);
            const i64 frames = std::min(static_cast<i64>(std::floor(static_cast<f64>(fileUs) * fps / 1e6)), kMaxFrames);
            for (i64 f = 0; f < frames; ++f) {
                outerFrames.push_back(from + f);
                targetUs.push_back(static_cast<i64>(std::llround(static_cast<f64>(f) * 1e6 / fps)));
            }
        }
    }
    if (targetUs.size() < 2) return Status{Errc::InvalidArgument, "o video e o personagem nao aparecem juntos"};

    // 2) Fora do lock: decodificar e medir.
    auto motion = std::make_shared<CharacterMotion>();
    motion->fps = fps;
    if (!measure_video(*factory, asset, targetUs, fps, motion->samples)) {
        if (gMotionCancel.load(std::memory_order_relaxed)) return Status{Errc::Cancelled};
        return Status{Errc::IoError, "video ilegivel"};
    }
    u32 seen = 0;
    for (const character::MotionSample& s : motion->samples) seen += s.found ? 1u : 0u;
    if (seen < 2) return Status{Errc::NotFound, "nenhum rosto no video"};
    outerFrames.resize(motion->samples.size());

    // 3) Os keyframes.
    std::lock_guard<std::mutex> lock(modelMutex_);
    if (!project_ || session != projectSession_ || compId != project_->timeline().current()) return Status{Errc::Cancelled};
    drain_commands_locked();
    CharacterControl c;
    if (!character_control_locked(layerId, c) || c.locked()) return Status{Errc::Cancelled};
    Composition* comp = current_composition();
    Layer* target = comp->layer(LayerId::unpack(layerId));
    const i64 needed = outerFrames.back() + 1;
    if (!videoLayerId && target->end.value < needed) {
        // O vídeo é mais longo que o personagem: ele dura até o fim do vídeo.
        history_.before_mutation(*comp, compId, "duração do personagem");
        target->end = FrameIndex{needed};
        if (comp->duration().value < needed) {
            comp->set_duration(FrameIndex{needed});
            configure_playback_locked(comp);
        }
    }
    history_.before_mutation(*c.comp, c.compId, "copiar movimento do vídeo");
    bump_model_revision_locked();
    if (c.outer) {
        const i64 innerEnd = static_cast<i64>(std::ceil(c.outer->source_frame(FrameIndex{needed - 1}) * c.ratio)) + 1;
        if (c.comp->duration().value < innerEnd) c.comp->set_duration(FrameIndex{innerEnd});
        for (const LayerId id : c.comp->order().raw())
            if (Layer* l = c.comp->layer(id); l && l->end.value < innerEnd) l->end = FrameIndex{innerEnd};
    }
    motion->layer = layerId;
    motion->control = c.layerId.pack();
    motion->effect = c.effect->id;
    motion->session = session;
    motion->local.reserve(outerFrames.size());
    for (const i64 f : outerFrames) motion->local.push_back(c.local(f).value);
    if (!write_motion_locked(c, *motion, wanted)) return Status{Errc::InvalidArgument, "movimento vazio"};
    // Quem manda agora é o vídeo: a piscada e o balanço automáticos param.
    if (const ParameterRegistry* specs = effectRegistry_.params(effect_type_id(kFaceRigKey))) {
        const FrameIndex local{motion->local.front()};
        if (wanted.eyes) write_param(*c.layer, *c.effect, *specs, kAutoBlink, 0.0f, local, false);
        if (wanted.head) write_param(*c.layer, *c.effect, *specs, kIdle, 0.0f, local, false);
    }
    character_ = std::move(motion);
    project_->mark_dirty();
    request_render();
    return seen;
} catch (const std::bad_alloc&) {
    return Status{Errc::OutOfMemory};
}

bool Engine::character_retune(u64 layerId, const f32* options, u32 count, bool continuing) noexcept try {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    CharacterControl c;
    if (!character_ || character_->layer != layerId || character_->session != projectSession_ || !character_control_locked(layerId, c)
        || c.locked() || character_->control != c.layerId.pack() || character_->effect != c.effect->id) return false;
    if (!continuing) history_.before_mutation(*c.comp, c.compId, "ajustar movimento do vídeo");
    bump_model_revision_locked();
    const bool ok = write_motion_locked(c, *character_, options_from(options, count));
    project_->mark_dirty();
    request_render();
    return ok;
} catch (const std::bad_alloc&) {
    return false;
}

u32 Engine::character_pose_key(u64 layerId) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    CharacterControl c;
    const ParameterRegistry* specs = effectRegistry_.params(effect_type_id(kFaceRigKey));
    if (!specs || !character_control_locked(layerId, c) || c.locked()) return 0;
    constexpr u32 kPose[] = {kTurn, kNod, kTilt, kEyeOpenLeft, kEyeOpenRight, kMouthOpen, kSmile, kBrowLeft, kBrowRight, kBodySway, kGazeX, kGazeY,
                               kArmLiftLeft, kArmLiftRight, kElbowLeft, kElbowRight, kHandLeft, kHandRight,
                               kLegLiftLeft, kLegLiftRight, kKneeLeft, kKneeRight, kFootLeft, kFootRight, kHairPullX, kHairPullY, kMouthForm};
    const FrameIndex local = c.local(playback_.current().value);
    const u32 id = c.effect->id;
    const auto track = [&](u32 p) { return c.layer->tracks.find(TrackProperty::EffectParam, id, param_track_key(p, 0)); };
    bool here = false;
    for (const u32 p : kPose) if (const Track* t = track(p)) here = here || t->find_exact(local) != kInvalidIndex;
    history_.before_mutation(*c.comp, c.compId, here ? "tirar pose" : "gravar pose");
    bump_model_revision_locked();
    for (const u32 p : kPose) {
        const f32 value = read_param(*c.layer, *c.effect, *specs, p, local);
        // Cabelo solto não ganha keyframe: com ele, puxar passaria a prender a pose.
        if (!here && (p == kHairPullX || p == kHairPullY) && value == 0.0f && !track(p)) continue;
        if (!here) { write_param(*c.layer, *c.effect, *specs, p, value, local, true); continue; }
        Track* t = track(p);
        if (!t) continue;
        t->keys.erase(std::remove_if(t->keys.begin(), t->keys.end(), [&](const Keyframe& k) { return k.time == local; }), t->keys.end());
        if (t->keys.empty()) t->staticValue = c.effect->params[p].constant.v[0] = value;   // sem keyframes: fica a pose vista
    }
    c.layer->tracks.remove_if([id](const Track& t) {
        return t.property == TrackProperty::EffectParam && t.effectIndex == id && t.keys.empty() && scalar_param(t.effectParamIndex / 4u);
    });
    project_->mark_dirty();
    request_render();
    return here ? 2 : 1;
}

bool Engine::character_clear_keys(u64 layerId) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    CharacterControl c;
    const ParameterRegistry* specs = effectRegistry_.params(effect_type_id(kFaceRigKey));
    if (!specs || !character_control_locked(layerId, c) || c.locked()) return false;
    history_.before_mutation(*c.comp, c.compId, "limpar animação do personagem");
    bump_model_revision_locked();
    const u32 id = c.effect->id;
    c.layer->tracks.remove_if([id](const Track& t) {
        return t.property == TrackProperty::EffectParam && t.effectIndex == id && scalar_param(t.effectParamIndex / 4u);
    });
    for (u32 p = 0; p < kParamCount; ++p)
        if (scalar_param(p) && p != kHairPhysics && p != kBreathing && p != kBreathingRate) c.effect->params[p].constant = specs->at(p).defaultValue;
    project_->mark_dirty();
    request_render();
    return true;
}

} // namespace aurea
