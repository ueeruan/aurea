#include "EffectThumbnails.hpp"
#include "aurea/render/Renderer.hpp"
#include "aurea/plugins/PluginSimulation.hpp"
#include "CutTransitionOptical.hpp"
// Omega aparência: inclinação da camada (P0-6) e preenchimento em degradê (P1-4).
#include "aurea/core/LayerSkew.hpp"
#include "aurea/timeline/ShapeFill.hpp"
#include "aurea/timeline/PrecompControls.hpp"
#include "aurea/effects/RandomEdits.hpp"
#include "aurea/effects/TimeTaps.hpp"
#include "aurea/render/PreviewCachePolicy.hpp"
#include "aurea/render/ShutterPlan.hpp"
#include "aurea/effects/Constellation.hpp"
#include "aurea/effects/Particular.hpp"
#include "aurea/render/MotionBlurBounds.hpp"
#include "aurea/media/P010Upload.hpp"
#include "aurea/media/ImageCache.hpp"
#include "aurea/media/ImageResample.hpp"
#include "aurea/ai/RotoMatte.hpp"
#include "aurea/ai/RotoService.hpp"
#include "aurea/ai/BackgroundRemoval.hpp"
#include <bit>
#include "aurea/timeline/GridLayout.hpp"
#include "aurea/timeline/LayerWorld.hpp"
#include "aurea/render/MaskRaster.hpp"
#include "aurea/text/TextGradient.hpp"
#include "aurea/audio/Audio.hpp"
#include "aurea/audio/Spectrum.hpp"
#include "aurea/expr/Expression.hpp"

#include "aurea/scene3d/Animation.hpp"
#include "aurea/scene3d/Text3D.hpp"
#include "aurea/text/TextTransform.hpp"
#include "aurea/scene3d/Shape3D.hpp"
#include "aurea/scene3d/PartEffects.hpp"
#include "aurea/scene3d/Explode3D.hpp"
#include "aurea/scene3d/RepeatLayout.hpp"
#include "aurea/scene3d/Copies3D.hpp"
#include "aurea/scene3d/Deform3D.hpp"
#include "aurea/scene3d/ForceField3D.hpp"
#include "aurea/scene3d/Physics3D.hpp"
#include "aurea/timeline/CameraMotion.hpp"
#include "aurea/scene3d/RigPose.hpp"
#include "aurea/rig/Mocap.hpp"
#include "aurea/scene3d/StudioEnvironment.hpp"
#include "aurea/text/Text.hpp"
#include "aurea/text/FontManager.hpp"
#include "aurea/text/TextAnimator.hpp"
#include "aurea/text/TextMotion.hpp"
#include "aurea/timeline/LayerAnimator.hpp"
#include "aurea/timeline/Rig.hpp"
#include "aurea/rig/Ik.hpp"
#include "aurea/timeline/ShapeGeometry.hpp"
#include "aurea/tracking/MotionGeometry.hpp"
#include "aurea/vector/Vector.hpp"
#include "aurea/core/Log.hpp"
#include "aurea/core/Time.hpp"
#include "aurea/core/SafeAlloc.hpp"
#include "aurea/project/Project.hpp"
#include "aurea/hyper/Hyper.hpp"
#include "effects/builtin/HyperFx.hpp"
#include "hyper/neural/NeuralRetime.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <optional>
#include <cstring>
#include <limits>
#include <new>
#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif
#include <functional>
#include <unordered_map>
#include <vector>

namespace aurea {
namespace {

constexpr SurfaceFormat kWorkFormat = SurfaceFormat::RGBA16F;
// Prévia em memória (SDR): 4 B/px. Ver preview_cache_capacity.
constexpr SurfaceFormat kPreviewCacheFormat = SurfaceFormat::RGBA8_sRGB;
constexpr u32 kPreviewCacheBytesPerPixel = 4;

bool transient_effect_failure(Status status) noexcept {
    return status.code()==Errc::Busy || status.code()==Errc::PipelineCompileFailed;
}

// Preparation can recurse and can be interleaved with other prepared frames.
// The sink points only at the snapshot or render invocation currently owned.
struct EffectFailureScope {
    Status*& sink;
    bool& preparing;
    Status* previous;
    bool previousPreparing;
    EffectFailureScope(Status*& current,bool& mode,Status& target,bool planning) noexcept
        : sink(current),preparing(mode),previous(current),previousPreparing(mode) {
        sink=&target;
        preparing=planning;
    }
    ~EffectFailureScope() {
        if (preparing && previousPreparing && previous && !sink->ok() &&
            (previous->ok() || (transient_effect_failure(*previous) && !transient_effect_failure(*sink))))
            *previous=*sink;
        sink=previous;
        preparing=previousPreparing;
    }
};

struct CaptureRenderPhases {
    bool enabled;
    u64 started, previous;
    explicit CaptureRenderPhases(bool trace) noexcept
        : enabled(trace), started(trace ? monotonic_ns() : 0), previous(started) {}
    void mark(const char* phase) noexcept {
        if (!enabled) return;
        const u64 now = monotonic_ns();
        AUREA_LOG_INFO("capture-render phase=%s elapsed_ms=%.3f phase_ms=%.3f", phase,
            static_cast<double>(now - started) * 1e-6, static_cast<double>(now - previous) * 1e-6);
        previous = now;
    }
    ~CaptureRenderPhases() { mark("returned"); }
};

// Capture may prepare the environment before the graph has built its planes.
// Ask the effect plan which of those planes will become raster extrusions.
bool scene_uses_environment(const FrameSnapshot& snapshot, const scene3d::SceneFrame& group) noexcept {
    if (scene3d::SceneRenderer::uses_environment(group)) return true;
    for (const u32 index : group.planeLayers) {
        if (index >= snapshot.plans.size()) continue;
        const auto& plan = snapshot.plans[index];
        for (EffectEval eval : plan.evals) {
            eval.values = plan.values.data() + eval.valueOffset;
            if (raster_extrude::options_from(eval).depth > 0) return true;
        }
    }
    return false;
}

// A CFR boundary must land on the last frame's actual timestamp. Using half
// a frame before EOF can be one microsecond outside the decoder's tolerance
// (30 fps: 9,983,334 vs 9,966,667), making an export wait until its timeout.
i64 last_source_timestamp(const VideoStreamInfo& info, i64 frameUs) noexcept {
    if(info.durationUs<=0)return 0;
    if(info.preciseFrameTiming)return info.durationUs-1;
    if(std::isfinite(info.fps)&&info.fps>0){
        const f64 index=std::max(0.0,std::ceil(info.durationUs*info.fps/1e6-1e-6)-1.0);
        return std::clamp<i64>(static_cast<i64>(std::llround(index*1e6/info.fps)),0,info.durationUs-1);
    }
    return std::max<i64>(0,info.durationUs-std::max<i64>(1,frameUs));
}

// Instante da fonte (us) que uma camada de vídeo pede no quadro de fonte
// `sourceFrame` (em quadros da composição): a MESMA conta do prepare — grade
// da fonte quando o arquivo não traz intervalos, preso ao último quadro.
i64 video_media_us(f64 sourceFrame, f64 compFps, const VideoStreamInfo& info, i64 frameUs) noexcept {
    i64 us = static_cast<i64>(std::llround(sourceFrame * 1e6 / compFps));
    if (info.fps > 0.0 && !info.preciseFrameTiming) {
        const f64 idx = std::floor(static_cast<f64>(us) * info.fps / 1e6 + 1e-3);
        us = static_cast<i64>(std::llround(idx * 1e6 / info.fps));
    }
    if (info.durationUs > 0) us = std::clamp<i64>(us, 0, last_source_timestamp(info, frameUs));
    return us;
}

// O quadro APROXIMADO `f` (o cache não tem o de `targetUs`) pode representar
// a camada agora? Só se é um quadro que ela mostra em algum instante: nada de
// antes do ponto de entrada nem de depois do de saída — no corte de um split
// esse quadro é a imagem da outra metade; num seek, o keyframe de fora do
// trecho. `direction` ≠ 0 (camada acabando de entrar, tocando ou arrastando):
// também nada adiante do alvo no sentido em que a fonte anda — um quadro de
// outro ponto deste clipe que sobrou no cache seria o "futuro" piscando antes
// do começo. Exceção: o começo do arquivo (alguns têm o 1º pts > 0, e antes
// dele não existe quadro nenhum — o 1º É a imagem do início).
bool video_fallback_allowed(const Layer& l, const DecodedFrame& f, i64 targetUs, f64 compFps,
                            const VideoStreamInfo& info, i64 frameUs, i32 direction) noexcept {
    frameUs = std::max<i64>(1, frameUs);
    const i64 half = frameUs / 2;
    // Velocidade fixa ou animada (nunca negativa): a fonte é monotônica no
    // trecho, as pontas bastam. A curva de tempo vai e volta: os valores dos
    // keyframes entram também (o trecho fica, no máximo, mais largo).
    f64 lo = l.source_frame(l.start);
    f64 hi = l.source_frame(FrameIndex{std::max(l.start.value, l.end.value - 1)});
    if (lo > hi) std::swap(lo, hi);
    if (l.timeRemapEnabled) {
        for (const Keyframe& k : l.timeRemap.keys) {
            lo = std::min(lo, static_cast<f64>(k.value));
            hi = std::max(hi, static_cast<f64>(k.value));
        }
    }
    if (!std::isfinite(lo) || !std::isfinite(hi)) return true;
    const i64 loUs = video_media_us(lo, compFps, info, frameUs);
    const i64 hiUs = video_media_us(hi, compFps, info, frameUs);
    const i64 begin = f.durationUs > 0 ? f.ptsUs : f.ptsUs - half;
    const i64 end = f.durationUs > 0 ? f.ptsUs + f.durationUs : f.ptsUs + half + 1;
    if (end <= loUs || begin > hiUs) return false;
    if (direction > 0 && f.ptsUs > targetUs && f.ptsUs > 2 * frameUs) return false;
    if (direction < 0 && end <= targetUs) return false;
    return true;
}

/// As máscaras de canal do RGB no tempo: uma amostra contribui exatamente um
/// canal, e as três somadas refazem a cor inteira (o alfa entra dividido por
/// três no shader de composição).
constexpr Vec3 kChannelMasks[3] = {Vec3{1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, 0, 1}};

f32 srgb_to_linear(f32 c) noexcept {
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

/// float → half (IEEE 754 binary16), arredondando para o mais próximo.
u16 to_half(f32 f) noexcept {
    u32 x;
    std::memcpy(&x, &f, 4);
    const u32 sign = (x >> 16) & 0x8000u;
    i32 exp = static_cast<i32>((x >> 23) & 0xFF) - 127 + 15;
    u32 mant = x & 0x7FFFFFu;
    if (exp <= 0) {
        if (exp < -10) return static_cast<u16>(sign);
        mant = (mant | 0x800000u) >> (1 - exp);
        return static_cast<u16>(sign | ((mant + 0x1000u) >> 13));
    }
    if (exp >= 31) return static_cast<u16>(sign | 0x7C00u);
    const u32 h = sign | (static_cast<u32>(exp) << 10) | (mant >> 13);
    return static_cast<u16>(h + ((mant >> 12) & 1u));
}

/// Maior fator de escala de uma matriz 2D (comprimento da maior coluna).
f32 max_scale(const Mat4& m) noexcept {
    const f32 sx = std::sqrt(m.col[0].x * m.col[0].x + m.col[0].y * m.col[0].y);
    const f32 sy = std::sqrt(m.col[1].x * m.col[1].x + m.col[1].y * m.col[1].y);
    return std::max(sx, sy);
}

/// Densidade de trabalho da layer: texels por pixel da layer, arredondada
/// PARA CIMA à potência de 2 (1, 1/2, 1/4...). Duas razões para o degrau:
/// qualidade nunca abaixo do que a tela mostra, e poucas resoluções distintas
/// — uma layer com zoom animado não cria textura nova a cada frame.
f32 texel_scale_for(f32 onScreenScale) noexcept {
    if (!(onScreenScale > 0.0f)) return 1.0f;
    f32 k = 1.0f;
    while (k * 0.5f >= onScreenScale && k > 1.0f / 32.0f) k *= 0.5f;
    return k;
}

/// Cena do modelo (glTF: metros, Y para cima, +Z para o observador) → espaço
/// da layer (pixels, Y para baixo, Z para dentro): giro de 180° em X (troca Y
/// e Z sem espelhar — a face da frente continua da frente), escala de
/// metros para pixels e o pivô no centro da caixa do modelo.
Mat4 layer_from_model(const Model3DData& m) noexcept {
    Mat4 flip;
    flip.col[1] = Vec4{0, -1, 0, 0};
    flip.col[2] = Vec4{0, 0, -1, 0};
    return flip * Mat4::scale(Vec3{m.unitScale, m.unitScale, m.unitScale}) * Mat4::translation(-m.pivot);
}

/// Uma cópia (repetidor, espalhar ou física: Copies3D.hpp) na instância.
void place_replica(scene3d::SceneInstance& instance, const Model3DData& model, const scene3d::copies3d::Copy& copy) noexcept {
    instance.world = copy.world * layer_from_model(model);
    instance.replicaOpacity = copy.opacity;
    instance.replicaTint = copy.tint;
}

Mat4 layer_matrix(const Layer& l, FrameIndex local) noexcept {
    const TrackSet& t = l.tracks;
    auto s = [&](TrackProperty p, f32 fallback) noexcept {
        const Track* tr = t.find(p);
        return tr ? tr->value_or(local, fallback) : fallback;
    };
    Vec3 pos{s(TrackProperty::PositionX, l.transform.position.x),
             s(TrackProperty::PositionY, l.transform.position.y), 0.0f};
    // 0.4.6: caminho de movimento curvo (bézier espacial da posição).
    if (Vec3 sp; spatial_position(t, l.positionTangents, l.transform.position, static_cast<f64>(local.value), sp)) { pos.x = sp.x; pos.y = sp.y; }
    const Vec3 scale{s(TrackProperty::ScaleX, l.transform.scale.x),
                     s(TrackProperty::ScaleY, l.transform.scale.y), 1.0f};
    const f32 rot = s(TrackProperty::RotationZ, l.transform.rotation.z) * kDeg2Rad;
    const Vec3 anchor{s(TrackProperty::AnchorX, l.transform.anchor.x),
                      s(TrackProperty::AnchorY, l.transform.anchor.y), 0.0f};
    // Omega aparência (P0-6): inclinação entre a escala e a âncora (LayerSkew.hpp).
    const f32 kx = s(TrackProperty::SkewX, l.transform.skewX), ky = s(TrackProperty::SkewY, l.transform.skewY);
    if (has_skew(kx, ky))
        return Mat4::translation(pos) * Mat4::from_quat(Quat::from_axis_angle(Vec3{0, 0, 1}, rot))
             * Mat4::scale(scale) * skew_matrix(kx, ky) * Mat4::translation(-anchor);
    return Mat4::translation(pos) * Mat4::from_quat(Quat::from_axis_angle(Vec3{0, 0, 1}, rot))
         * Mat4::scale(scale) * Mat4::translation(-anchor);
}

// AE animation (2026-11-11): as matrizes da camada, a cadeia de pais, o
// cache do quadro e a regra do 3D moraram aqui; agora estão em
// timeline/LayerWorld.cpp (as mesmas contas para render, expressões e UI).
using world::sample_frac;
using world::layer_matrix_frac;
using world::layer_matrix_3d_frac;
using world::under_layering_camera;
using world::wants_3d;
using world::parenting_basis;
using world::WorldMatrixCacheScope;
using world::world_chain_frac;
using world::world_2d_frac;
using world::world_3d_frac;

f32 layer_opacity(const Layer& l, FrameIndex local, f64 fps) noexcept {
    const Track* tr = l.tracks.find(TrackProperty::Opacity);
    const f32 v = tr ? tr->value_or(local, l.transform.opacity) : l.transform.opacity;
    const f32 an = layeranim::has_whole(l) ? layeranim::whole_offset(l, static_cast<f64>(local.value), fps).opacity : 1.0f;
    return std::clamp(v * an, 0.0f, 1.0f);
}

/// Matriz clip ← composição: pixels da composição (y para baixo) → NDC do
/// Vulkan (y para baixo também, então só escala e desloca).
Mat4 clip_from_comp(f32 w, f32 h) noexcept {
    Mat4 m;
    m.col[0] = Vec4{2.0f / w, 0, 0, 0};
    m.col[1] = Vec4{0, 2.0f / h, 0, 0};
    m.col[3] = Vec4{-1.0f, -1.0f, 0, 1};
    return m;
}

struct LayerPush {
    Mat4 clipFromLayer;
    Vec4 region;
    Vec4 uvRect;
    Vec4 params;
};
static_assert(sizeof(LayerPush) <= binding::kPushConstantBytes, "push constants do layer.vert");

constexpr u32 kMotionTransformBatch = 32;   // std140 array in composite/layer_motion.vert
static_assert(sizeof(Mat4) == 64 && kMotionTransformBatch * sizeof(Mat4) <= binding::kMaxUniformBytes);

struct YuvUniforms {
    Vec4 coeffs;
    Vec4 transfer;
    Vec4 crop;
    Vec4 rot;
    Vec4 sampling;
    Vec4 texel;
};

/// Composição ← clip (inversa de clip_from_comp).
Mat4 comp_from_clip(f32 w, f32 h) noexcept {
    Mat4 m;
    m.col[0] = Vec4{w * 0.5f, 0, 0, 0};
    m.col[1] = Vec4{0, h * 0.5f, 0, 0};
    m.col[3] = Vec4{w * 0.5f, h * 0.5f, 0, 1};
    return m;
}

// 0.5.2 "Prender a um osso": a cadeia de pais é uma função solta, sem os
// modelos. Durante o quadro (Renderer::prepare, prévia e export) o renderer
// abre o mesmo acesso aos modelos do desenho; fora dele (consultas da UI) a
// camada segue o modelo inteiro. O osso de cada (modelo, junta, instante) é
// calculado uma vez por quadro.
struct BoneLookup {
    std::shared_ptr<const scene3d::SceneAsset> (*fn)(void* ctx, AssetId id) = nullptr;
    void* ctx = nullptr;
    struct Entry { const Layer* layer; i32 node; f64 time; Mat4 frame; };
    std::vector<Entry> frames;
};
thread_local BoneLookup* tBoneLookup = nullptr;

/// A pose do modelo no instante (o mesmo caminho de `place_model`: clipe,
/// rig do usuário e o layout das formas/textos 3D, que movem os nós).
void evaluate_model_pose(const Composition& comp, const Layer& l, const scene3d::SceneAsset& asset, f64 time,
                         scene3d::Pose& pose, scene3d::PoseWorkspace* workspace) {
    const f64 materialTime = time - static_cast<f64>(l.start.value) + static_cast<f64>(l.offset.value);
    // Prévia do Motion Capture: a captura parte da T-pose (sem o clipe do arquivo).
    const i32 clip = rig::active_preview(l.model.mocapPreview) ? -1 : l.model.animationClip;
    f32 t = 0.0f;
    if (clip >= 0 && clip < static_cast<i32>(asset.animations.size())) {
        const f64 fps = comp.fps() > 0.0 ? comp.fps() : 30.0;
        // v75: Evolução (keyframe ou valor parado) e Repetir do painel 3D; sem
        // eles, o mesmo laço de sempre (model_clip_seconds, Layer.hpp).
        t = model_clip_seconds(l, asset.animations[static_cast<usize>(clip)].duration, materialTime, fps);
    }
    // Rig posado pelo usuário (trilhas BonePose: rotação, translação e IK de
    // dois ossos — 0.3.6): entra antes das juntas, igual na prévia e no export.
    scene3d::evaluate_rig_pose(asset, l, clip, t, materialTime, pose, workspace);
    scene3d::apply_text3d_layout(asset, l, materialTime, pose.nodeWorld);
    // Formas 3D: o layout das partes (Shape 3D Layout) antes das trilhas de cada parte.
    scene3d::apply_shape3d_layout(asset, l, materialTime, pose.nodeWorld);
    // Formas 3D: cada parte com o transform das trilhas dela (mesmo caminho no export).
    scene3d::apply_shape3d_parts(asset, l, materialTime, pose.nodeWorld);
}

/// A junta `node` do modelo `parent` no espaço da camada dele (px), sem escala:
/// posição e giro do osso. Identidade sem o acesso aos modelos ou sem a junta.
Mat4 bone_frame(const Composition& comp, const Layer& parent, i32 node, f64 time) noexcept {
    BoneLookup* lookup = tBoneLookup;
    if (!lookup || parent.kind != LayerKind::Model3D || node < 0) return Mat4::identity();
    for (const auto& e : lookup->frames)
        if (e.layer == &parent && e.node == node && e.time == time) return e.frame;
    {
        const std::shared_ptr<const scene3d::SceneAsset> asset = lookup->fn(lookup->ctx, parent.model.scene);
        if (!asset || static_cast<usize>(node) >= asset->nodes.size()) return Mat4::identity();
        scene3d::Pose pose;
        evaluate_model_pose(comp, parent, *asset, time, pose, nullptr);
        if (static_cast<usize>(node) >= pose.nodeWorld.size()) return Mat4::identity();
        Mat4 m = layer_from_model(parent.model) * pose.nodeWorld[static_cast<usize>(node)];
        // Só posição e giro: a escala do arquivo (cm do Mixamo, ×100 da camada)
        // não pode encolher o que vai preso no osso.
        for (u32 c = 0; c < 3; ++c) {
            const Vec3 v{m.col[c].x, m.col[c].y, m.col[c].z};
            const f32 len = v.length();
            if (len > 1e-8f && std::isfinite(len)) m.col[c] = Vec4{v.x / len, v.y / len, v.z / len, 0};
        }
        if (lookup->frames.size() < 64) lookup->frames.push_back(BoneLookup::Entry{&parent, node, time, m});
        return m;
    }
}

/// Mundo 3D da camada com a cadeia de pais (cada pai no próprio tempo).
Mat4 world_3d(const Composition& comp, const Layer& l, FrameIndex time) noexcept {
    return world_3d_frac(comp, l, static_cast<f64>(time.value));
}

/// Modelo 3D no instante (fracionário): mundo com a cadeia de pais e pose da
/// animação no relógio da TIMELINE (tempo local × velocidade do clipe).
void place_model_pose(const Composition& comp, const Layer& l, const scene3d::SceneAsset& asset, f64 time,
                      scene3d::SceneInstance& inst, scene3d::PoseWorkspace* workspace) {
    inst.world = world_3d_frac(comp, l, time) * layer_from_model(l.model);
    inst.materials = l.model.materials;
    const f64 materialTime = time - static_cast<f64>(l.start.value) + static_cast<f64>(l.offset.value);
    for (u32 i = 0; i < l.tracks.size(); ++i) {
        const auto& track = l.tracks.at(i);
        // v76: 6..8 cor da emissão e 9 força (a única que passa de 1).
        if (track.property != TrackProperty::MaterialParam || track.effectIndex >= asset.materials.size()
            || track.effectParamIndex >= kMaterialParamCount) continue;
        MaterialOverride* target = nullptr;
        for (auto& over : inst.materials) if (over.materialIndex == track.effectIndex) { target = &over; break; }
        if (!target) {
            const auto& source = asset.materials[track.effectIndex];
            MaterialOverride over; over.materialIndex = track.effectIndex; over.baseColor = source.baseColor; over.metallic = source.metallic; over.roughness = source.roughness;
            over.emissive = source.emissive; over.emissiveStrength = source.emissiveStrength;
            inst.materials.push_back(over); target = &inst.materials.back();
        }
        const u32 p = track.effectParamIndex;
        set_material_override_field(*target, p,
            std::clamp(sample_frac(track, materialTime, material_override_field(*target, p)), material_param_min(p), material_param_max(p)));
        target->mask |= 1u << p;

    }
    // 0.5.4 Cartoon: o contorno (material do texto com toon 2). Largura em px
    // da COMPOSIÇÃO → NDC, então a prévia em meia resolução e o export em 4K
    // desenham o mesmo traço proporcional. Trilha Text3DOutline: 0 largura,
    // 1..3 cor sRGB; sem keyframe, a receita (o próprio material).
    inst.outlineNdc = Vec2{0.0f, 0.0f};
    for (const auto& m : asset.materials) {
        if (m.toon != 2) continue;
        f32 width = m.toonParam;
        Vec4 color = m.baseColor;
        for (u32 i = 0; i < l.tracks.size(); ++i) {
            const auto& track = l.tracks.at(i);
            if (track.property != TrackProperty::Text3DOutline) continue;
            const u32 p = track.effectParamIndex;
            if (p == 0) {
                width = std::clamp(sample_frac(track, materialTime, width), 0.0f, scene3d::kText3DOutlineMaxWidth);
            } else if (p <= 3) {
                f32& c = p == 1 ? color.x : p == 2 ? color.y : color.z;
                const f32 srgb = std::clamp(sample_frac(track, materialTime, Color::linear_to_srgb(c)), 0.0f, 1.0f);
                c = Color::srgb_to_linear(srgb);
            }
        }
        if (!std::isfinite(width)) width = 0.0f;
        const f32 cw = static_cast<f32>(std::max<u32>(1u, static_cast<u32>(comp.width())));
        const f32 ch = static_cast<f32>(std::max<u32>(1u, static_cast<u32>(comp.height())));
        inst.outlineNdc = Vec2{2.0f * width / cw, 2.0f * width / ch};
        inst.outlineColor = Vec4{color.x, color.y, color.z, 1.0f};
        break;
    }
    scene3d::Pose pose;
    evaluate_model_pose(comp, l, asset, time, pose, workspace);
    // Animação de texto 3D (animadores por letra/palavra/linha): mesmo caminho no export.
    scene3d::apply_text3d_animators(asset, l, materialTime, comp.fps(), pose.nodeWorld, inst.nodeOpacity, &inst.nodeFill);
    // Animar parte 3D / Esconder partes 3D: por último (os animadores refazem a opacidade).
    scene3d::apply_part_effects(asset, l, materialTime, pose.nodeWorld, inst.nodeOpacity);
    if (!asset.skins.empty() && scene3d::has_part_effects(l)) scene3d::rebuild_skin_matrices(asset, pose);
    // Explosão: no asset fraturado as peças seguem o nó de origem (já posado
    // acima) e voam; o interior ganha o brilho do quadro (Explode3D.hpp).
    scene3d::explode3d::apply(asset, l, materialTime, comp.fps(), inst.world, pose.nodeWorld, inst.nodeOpacity, inst.materials);
    inst.nodeWorld = std::move(pose.nodeWorld);
    inst.jointMatrices = std::move(pose.jointMatrices);
    inst.skinJointOffset = std::move(pose.skinJointOffset);
    inst.morphWeights = std::move(pose.morphWeights);
}

void place_model(const Composition& comp, const Layer& l, const scene3d::SceneAsset& asset, f64 time,
                 scene3d::SceneInstance& inst, scene3d::PoseWorkspace* workspace = nullptr) {
    place_model_pose(comp, l, asset, time, inst, workspace);
    // Queda com física das PARTES (letras, peças da forma, malhas do modelo): a
    // pose e o lugar são os do começo da queda; material e opacidade, os do instante.
    const EffectInstance* physics = scene3d::physics3d::find(l);
    if (!physics || scene3d::explode3d::fractured_of(asset) || scene3d::copies3d::active(l, asset)) return;
    const f64 local = time - static_cast<f64>(l.start.value) + static_cast<f64>(l.offset.value);
    const auto clock = scene3d::physics3d::clock(l, *physics, local, comp.fps());
    if (!clock.running) return;
    std::vector<u32> parts;
    scene3d::physics3d::part_bodies(asset, parts);
    scene3d::SceneInstance start;
    place_model_pose(comp, l, asset, time - local + clock.startFrame, start, workspace);
    scene3d::physics3d::apply_parts(asset, parts, start.world, scene3d::physics3d::settings(comp, l, *physics),
        scene3d::physics3d::use_sphere(l, *physics, asset), clock.seconds, start.nodeWorld);
    inst.world = start.world;
    inst.nodeWorld = std::move(start.nodeWorld);
}

/// O que Copies3D precisa das outras camadas: o modelo e a pose dele no instante.
scene3d::copies3d::Access model_access(const Composition& comp, std::shared_ptr<const scene3d::SceneAsset> (*fn)(void*, AssetId),
                                       void* ctx, scene3d::PoseWorkspace* workspace) {
    scene3d::copies3d::Access access;
    access.asset = [fn, ctx](const Layer& l) { return fn ? fn(ctx, l.model.scene) : nullptr; };
    access.pose = [&comp, workspace](const Layer& l, const scene3d::SceneAsset& asset, f64 time, std::vector<Mat4>& nodeWorld) {
        scene3d::SceneInstance placed;
        place_model_pose(comp, l, asset, time, placed, workspace);
        nodeWorld = std::move(placed.nodeWorld);
    };
    return access;
}

// Layer transforms, camera, shadows and environment can change independently
// of an immutable model's bind pose. Deformers and material tracks still take
// the evaluated path at their exact timeline time, including export samples.
bool can_share_static_pose(const Layer& layer, const scene3d::SceneAsset& asset) {
    if (layer.model.animationClip >= 0 && layer.model.animationClip < static_cast<i32>(asset.animations.size())) return false;
    if (!layer.model.materials.empty()) return false;
    // Cartoon: a largura do contorno depende do tamanho da composição (place_model).
    for (const auto& m : asset.materials) if (m.toon == 2) return false;
    if (scene3d::has_part_effects(layer)) return false;
    if (scene3d::explode3d::find(layer)) return false;   // Explosão: as peças andam por quadro
    if (scene3d::physics3d::find(layer) && !scene3d::copies3d::active(layer, asset)) return false;   // as partes caem
    if (scene3d::has_bone_pose(layer)) return false;
    for (u32 i = 0; i < layer.tracks.size(); ++i) {
        const auto property = layer.tracks.at(i).property;
        if (property == TrackProperty::MaterialParam || property == TrackProperty::Text3DOutline
            || (asset.shapeParts && property == TrackProperty::ShapePart)) return false;
    }
    if (!asset.textGlyphLayout && !asset.shapeParts) return true;
    if (layeranim::has_units(layer)) return false;
    if (asset.textGlyphLayout && text::has_animators(layer.text)) return false;
    for (const auto& effect : layer.effects) {
        if (effect.enabled && ((asset.textGlyphLayout && effect.type == effect_type_id(effect_keys::kText3DLayout)) ||
            (asset.shapeParts && effect.type == effect_type_id(effect_keys::kShape3DLayout)))) return false;
    }
    return true;
}

bool has_only_model_transform_animation(const Layer& layer) {
    if (layer.kind != LayerKind::Model3D || layer.timeRemapEnabled) return false;
    for (const auto& effect : layer.effects) if (effect.enabled) return false;
    bool animated = false;
    for (u32 i = 0; i < layer.tracks.size(); ++i) {
        const auto& track = layer.tracks.at(i);
        if (!track.animated()) continue;
        switch (track.property) {
            case TrackProperty::PositionX: case TrackProperty::PositionY: case TrackProperty::PositionZ:
            case TrackProperty::ScaleX: case TrackProperty::ScaleY: case TrackProperty::ScaleZ:
            case TrackProperty::RotationX: case TrackProperty::RotationY: case TrackProperty::RotationZ:
                animated = true;
                break;
            default:
                return false;
        }
    }
    return animated;
}

/// FOV vertical (graus) da câmera no instante local: a trilha de distância
/// focal (mm) manda quando tem keyframe — uma zoom 24→85 mm interpola em mm,
/// como uma lente de verdade, e a projeção sai de FOV = 2·atan(24 / 2f);
/// senão a trilha de FOV; senão o valor parado (sincronizado com o mm).
f32 camera_fov_frac(const Layer& l, f64 local) noexcept {
    if (const Track* focal = l.tracks.find(TrackProperty::FocalLength); focal && focal->driven())
        return camera_fov_from_focal(sample_frac(*focal, local, l.camera.focalLength));
    const Track* fov = l.tracks.find(TrackProperty::Fov);
    return fov ? sample_frac(*fov, local, l.camera.fov) : l.camera.fov;
}

/// Grupo que deixa a câmera de fora atravessar (CompositionRef::cameraPassThrough):
/// enquanto a composição de DENTRO é preparada, a câmera dela é a de fora,
/// levada para o espaço do grupo (vista × mundo do grupo). Vale só durante o
/// `prepare` da filha (salvo e restaurado em volta dele).
struct CameraPassThrough {
    const Composition* child = nullptr;
    const Composition* parent = nullptr;
    const Layer* group = nullptr;
    f64 parentTime0 = 0.0, childTime0 = 0.0, rate = 1.0;   ///< tempo de fora = t0 + (tempo de dentro − c0) × rate
    bool groupVolume = false;
    bool useDefaultCamera = false;
    const CameraPassThrough* ancestor = nullptr;
};
thread_local CameraPassThrough g_cameraPassThrough;
/// 1.2.4 (bug 1 do Discord): escala do alvo da pré-composição de cada instante
/// do TimeSlice/Tempo amplo/tempo do pacote (1 = o tamanho de sempre). Todas
/// as amostras ficam vivas até o passe que as soma; ver compose_nested_target.
thread_local f32 g_nestedSampleScale = 1.0f;

/// A camada existe no instante FRACIONÁRIO? As amostras do obturador vão até
/// ±meio quadro em volta do quadro desenhado: no 1º quadro da câmera metade
/// delas caía no quadro −1, a câmera "sumia" e entrava a câmera padrão —
/// a cópia fantasma parada quando a câmera tem pai (beta 12/10, câmera presa
/// a um nulo). Um quadro de folga nas bordas mantém a mesma câmera.
bool contains_time_frac(const Layer& l, f64 timeF) noexcept {
    // Shutter samples around an integer frame share that frame's camera.
    // An exact cut must still release the preceding camera at its end.
    return l.contains_time(FrameIndex{static_cast<i64>(std::floor(timeF + 0.5))});
}

using CameraCandidates = std::unordered_map<const Composition*, std::vector<const Layer*>>;

const Layer* active_camera_frac(const Composition& comp, f64 timeF, CameraCandidates* candidates = nullptr) {
    const auto& order = comp.order();
    const auto isCamera = [](const Layer* layer) {
        return layer && layer->kind == LayerKind::Camera && layer->camera.active && layer->visible;
    };
    // Walk topmost first, including cuts made between shutter samples.
    if (candidates) {
        auto [entry, first] = candidates->try_emplace(&comp);
        auto& cameras = entry->second;
        if (first) {
            for (u32 i = order.size(); i-- > 0;) {
                const Layer* layer = comp.layer(order.at(i));
                if (isCamera(layer)) cameras.push_back(layer);
            }
        }
        for (const Layer* camera : cameras)
            if (contains_time_frac(*camera, timeF)) return camera;
    } else {
        for (u32 i = order.size(); i-- > 0;) {
            const Layer* layer = comp.layer(order.at(i));
            if (isCamera(layer) && contains_time_frac(*layer, timeF)) return layer;
        }
    }
    return nullptr;
}

bool has_active_camera(const Composition& comp, FrameIndex time) noexcept {
    const auto& order = comp.order();
    for (u32 i = 0; i < order.size(); ++i) {
        const Layer* l = comp.layer(order.at(i));
        if (l && l->kind == LayerKind::Camera && l->camera.active && l->visible && l->contains_time(time)) return true;
    }
    return false;
}

bool has_effective_camera(const Composition& comp, f64 time, const CameraPassThrough* through,
                          CameraCandidates* candidates = nullptr) {
    if (through && through->child == &comp && through->parent) {
        const f64 outer = through->parentTime0 + (time - through->childTime0) * through->rate;
        if (has_effective_camera(*through->parent, outer, through->ancestor, candidates)) return true;
        if (through->groupVolume || through->useDefaultCamera) return false;
    }
    return active_camera_frac(comp, time, candidates) != nullptr;
}

// Projected particles are rasterized back into the source plane. Keep this
// inverse separate from effects appended later to compFromLayer, so those
// effects still transform the generated pixels exactly once.
bool inverse_projected_plane(const Mat4& matrix, Mat4& inverse) noexcept {
    const tracking::Homography plane{{matrix.col[0].x, matrix.col[1].x, matrix.col[3].x,
        matrix.col[0].y, matrix.col[1].y, matrix.col[3].y,
        matrix.col[0].w, matrix.col[1].w, matrix.col[3].w}};
    tracking::Homography result;
    if (!plane.inverse(result)) return false;
    const auto& h = result.m;
    inverse.col[0] = Vec4{static_cast<f32>(h[0]), static_cast<f32>(h[3]), 0, static_cast<f32>(h[6])};
    inverse.col[1] = Vec4{static_cast<f32>(h[1]), static_cast<f32>(h[4]), 0, static_cast<f32>(h[7])};
    inverse.col[2] = Vec4{0, 0, 1, 0};
    inverse.col[3] = Vec4{static_cast<f32>(h[2]), static_cast<f32>(h[5]), 0, static_cast<f32>(h[8])};
    return true;
}

// Raster effects build once at the nominal pose. Map every sample's viewport
// into that pose so they retain pixels revealed by any part of the exposure.
Rect shutter_viewport(const Mat4& nominal, std::span<const Mat4> samples, u32 width, u32 height) noexcept {
    const f32 w = static_cast<f32>(width), h = static_cast<f32>(height);
    f32 left = 0, top = 0, right = w, bottom = h;
    for (const Mat4& sample : samples) {
        Mat4 inverse;
        if (!inverse_projected_plane(sample, inverse)) continue;
        const Mat4 fromSample = nominal * inverse;
        for (const Vec2 corner : {Vec2{0, 0}, Vec2{w, 0}, Vec2{0, h}, Vec2{w, h}}) {
            const Vec4 p = fromSample * Vec4{corner.x, corner.y, 0, 1};
            if (!(p.w > 1e-6f)) continue;
            const f32 x = p.x / p.w, y = p.y / p.w;
            if (!std::isfinite(x) || !std::isfinite(y)) continue;
            left = std::min(left, x); top = std::min(top, y);
            right = std::max(right, x); bottom = std::max(bottom, y);
        }
    }
    const f32 spanX = right - left, spanY = bottom - top;
    return std::isfinite(spanX) && std::isfinite(spanY) ? Rect{left, top, spanX, spanY} : Rect{};
}

/// Inversa de uma matriz afim (3×3 + translação); singular = identidade.
Mat4 affine_inverse(const Mat4& m) noexcept {
    const f32 a = m.col[0].x, b = m.col[1].x, c = m.col[2].x;
    const f32 d = m.col[0].y, e = m.col[1].y, f = m.col[2].y;
    const f32 g = m.col[0].z, h = m.col[1].z, k = m.col[2].z;
    const f32 A = e * k - f * h, B = -(d * k - f * g), C = d * h - e * g;
    const f32 det = a * A + b * B + c * C;
    if (std::fabs(det) < 1e-12f) return Mat4::identity();
    const f32 inv = 1.0f / det;
    Mat4 r;
    r.col[0] = Vec4{A * inv, B * inv, C * inv, 0};
    r.col[1] = Vec4{-(b * k - c * h) * inv, (a * k - c * g) * inv, -(a * h - b * g) * inv, 0};
    r.col[2] = Vec4{(b * f - c * e) * inv, -(a * f - c * d) * inv, (a * e - b * d) * inv, 0};
    const Vec3 t{m.col[3].x, m.col[3].y, m.col[3].z};
    const Vec3 rt = r.transform_point(t);
    r.col[3] = Vec4{-rt.x, -rt.y, -rt.z, 1};
    return r;
}

scene3d::SceneCamera camera_for_frac_own(const Composition& comp, f64 timeF, u32 w, u32 h, CameraCandidates* candidates);

/// Câmera da composição no instante: a camada de câmera ATIVA visível; sem
/// ela, a padrão (plano Z=0 em escala 1:1 com a composição). Dentro de um
/// grupo que a câmera atravessa, a câmera de fora.
scene3d::SceneCamera camera_for_frac(const Composition& comp, f64 timeF, u32 w, u32 h,
                                    CameraCandidates* candidates = nullptr) {
    const CameraPassThrough pt = g_cameraPassThrough;
    if (pt.child != &comp || !pt.parent || !pt.group) return camera_for_frac_own(comp, timeF, w, h, candidates);
    const f64 outer = pt.parentTime0 + (timeF - pt.childTime0) * pt.rate;
    if (!pt.groupVolume && !pt.useDefaultCamera && !has_effective_camera(*pt.parent, outer, pt.ancestor, candidates))
        return camera_for_frac_own(comp, timeF, w, h, candidates);
    const u32 parentW = pt.parent->width(), parentH = pt.parent->height();
    scene3d::SceneCamera cam = [&] {
        struct RestoreCameraPassThrough {
            CameraPassThrough previous;
            ~RestoreCameraPassThrough() { g_cameraPassThrough = previous; }
        } restore{pt};
        g_cameraPassThrough = pt.ancestor ? *pt.ancestor : CameraPassThrough{};
        return camera_for_frac(*pt.parent, outer, parentW, parentH, candidates);
    }();
    // The child raster may have a different aspect. Keep the parent's field
    // of view in normalized screen coordinates before compositing the child.
    const f32 aspectCorrection = (static_cast<f32>(w) / std::max(1u, h))
        / (static_cast<f32>(std::max(1u, parentW)) / std::max(1u, parentH));
    cam.imageTransform = cam.imageTransform * Mat4::scale(Vec3{aspectCorrection, 1.f, 1.f});
    const Mat4 group = world_3d_frac(*pt.parent, *pt.group, outer);
    cam.view = cam.view * group;
    cam.position = affine_inverse(group).transform_point(cam.position);
    cam.pixelsPerMeter = scene3d::scene_pixels_per_meter(comp.height());
    return cam;
}

f64 flow_retime_timeline(const Layer& l, const EffectInstance& e, f64 timelineTime, f64 compFps = 0.0) noexcept;
bool flow_retime_repeats_frames(const Layer& l, const EffectInstance& e, f64 timelineTime) noexcept;

/// 1.2.7: a câmera rastreada tem um keyframe por quadro da FONTE. Com Retime
/// óptico (ou Hyper Motion) no clipe a imagem mostra outro instante; a câmera
/// tem que ser lida nele, senão ela treme em cima do vídeo.
f64 tracked_camera_time(const Composition& comp, const Layer& camera, f64 timeF) noexcept {
    const Layer* source = camera.cameraTrackSource.valid() ? comp.layer(camera.cameraTrackSource) : nullptr;
    if (!source || source->kind != LayerKind::Video) return timeF;
    static const EffectTypeId retimeType = effect_type_id(effect_keys::kOpticalRetime);
    static const EffectTypeId hyperType = effect_type_id(hyper::effect_keys::kHyperMotion);
    for (const EffectInstance& e : source->effects) {
        if (!e.enabled || (e.type != retimeType && e.type != hyperType)) continue;
        const f64 shown = flow_retime_timeline(*source, e, timeF, comp.fps());
        return flow_retime_repeats_frames(*source, e, timeF) ? std::floor(shown + 1e-3) : shown;
    }
    return timeF;
}

scene3d::SceneCamera camera_for_frac_own(const Composition& comp, f64 timeF, u32 w, u32 h, CameraCandidates* candidates) {
    scene3d::SceneCamera cam = scene3d::default_camera(w, h);
    cam.pixelsPerMeter = scene3d::scene_pixels_per_meter(comp.height());
    // Como no After Effects: a câmera visível mais de CIMA no instante (0.3.0;
    // antes, a de baixo). Várias câmeras com trechos diferentes = cortes.
    if (const Layer* l = active_camera_frac(comp, timeF, candidates)) {
        const f64 posed = tracked_camera_time(comp, *l, timeF);
        const f64 local = posed - static_cast<f64>(l->start.value) + static_cast<f64>(l->offset.value);
        const Mat4 wm = world_3d_frac(comp, *l, posed);
        const Vec3 right{wm.col[0].x, wm.col[0].y, wm.col[0].z};
        const Vec3 up{wm.col[1].x, wm.col[1].y, wm.col[1].z};
        Vec3 z = Vec3{wm.col[2].x, wm.col[2].y, wm.col[2].z}.normalized();
        // Parent scale followed by child rotation can shear the world basis.
        // A camera keeps its transformed forward/up directions, but its view
        // must be rigid: independently normalizing the axes still distorts it.
        if (z.length_sq() < kEpsilon) z = right.cross(up).normalized();
        if (z.length_sq() < kEpsilon) z = Vec3{0, 0, 1};
        Vec3 x = up.cross(z).normalized();
        if (x.length_sq() < kEpsilon) x = (right - z * right.dot(z)).normalized();
        if (x.length_sq() < kEpsilon)
            x = (std::fabs(z.y) < 0.9f ? Vec3{0, 1, 0} : Vec3{1, 0, 0}).cross(z).normalized();
        const Vec3 y = z.cross(x).normalized();
        const Vec3 t{wm.col[3].x, wm.col[3].y, wm.col[3].z};
        Mat4 v;
        v.col[0] = Vec4{x.x, y.x, z.x, 0};
        v.col[1] = Vec4{x.y, y.y, z.y, 0};
        v.col[2] = Vec4{x.z, y.z, z.z, 0};
        v.col[3] = Vec4{-x.dot(t), -y.dot(t), -z.dot(t), 1};
        cam.view = v;
        cam.position = t;
        cam.fovY = std::clamp(camera_fov_frac(*l, local), 1.0f, 170.0f) * kDeg2Rad;
        const EffectInstance* motion = camera_motion::find(*l);   // "Movimento de câmera"
        if (motion) cam.fovY = camera_motion::field_of_view(*l, *motion, cam.fovY, local);
        cam.nearZ = std::max(0.1f, l->camera.nearPlane);
        // 0.4.6: câmera paralela. A altura visível é a da perspectiva no plano
        // das camadas 2D (o centro da composição em z = 0): trocar de
        // Perspectiva para Paralela não muda o enquadramento delas.
        if (l->camera.parallel) {
            const Vec4 c = v * Vec4{static_cast<f32>(comp.width()) * 0.5f, static_cast<f32>(comp.height()) * 0.5f, 0.0f, 1.0f};
            const f32 depth = c.z > 1.0f ? c.z : std::max(1.0f, l->camera.focusDistance);
            cam.orthographic = true;
            cam.orthoHeight = 2.0f * depth * std::tan(cam.fovY * 0.5f);
        }
        // Lente: profundidade de campo no instante (preview e export iguais).
        if (l->camera.dofEnabled) {
            auto lens = [&](TrackProperty p, f32 fallback) {
                const Track* t = l->tracks.find(p);
                const f32 v = t ? sample_frac(*t, local, fallback) : fallback;
                return std::isfinite(v) ? v : fallback;
            };
            cam.dof = true;
            cam.focusDistance = std::max(0.01f, lens(TrackProperty::FocusDistance, l->camera.focusDistance));
            if (const f32 focus = motion ? camera_motion::focus_distance(comp, *l, *motion, v, timeF) : -1.0f; focus > 0.0f)
                cam.focusDistance = focus;
            cam.fStop = std::clamp(lens(TrackProperty::Aperture, l->camera.aperture), 0.5f, 64.0f);
            cam.blurAmount = std::clamp(lens(TrackProperty::CameraBlur, l->camera.blurAmount), 0.0f, 4.0f);
        }
        const Vec2 sourceSize = l->camera.trackingSourceSize;
        const Layer* source = comp.layer(l->cameraTrackSource);
        if (source && sourceSize.x > 0 && sourceSize.y > 0) {
            // Reframe the solved source's calibrated image into composition
            // pixels. Includes translation, nonuniform scale and Z rotation;
            // all 3D paths (meshes, planes, particles, hit testing) share it.
            Mat4 aspectCorrection = Mat4::identity();
            aspectCorrection.col[0].x = (static_cast<f32>(w) / std::max(1u, h)) / (sourceSize.x / sourceSize.y);
            cam.imageTransform = clip_from_comp(static_cast<f32>(w), static_cast<f32>(h))
                * world_2d_frac(comp, *source, timeF) * comp_from_clip(sourceSize.x, sourceSize.y) * aspectCorrection;
        }
    }
    return cam;
}

scene3d::SceneCamera camera_for(const Composition& comp, FrameIndex time, u32 w, u32 h) noexcept {
    return camera_for_frac(comp, static_cast<f64>(time.value), w, h);
}

/// Composição (px) ← mundo, com a câmera no instante fracionário.
Mat4 comp_view_projection_frac(const Composition& comp, f64 time, u32 w, u32 h) noexcept {
    const scene3d::SceneCamera cam = camera_for_frac(comp, time, w, h);
    return comp_from_clip(static_cast<f32>(w), static_cast<f32>(h))
         * cam.imageTransform * scene3d::camera_projection(cam, static_cast<f32>(w) / static_cast<f32>(std::max(1u, h))) * cam.view;
}

/// Gancho das expressões (toComp/fromComp numa camada 3D): a MESMA projeção do desenho.
Mat4 expression_comp_projection(const Composition& comp, f64 time) noexcept {
    return comp_view_projection_frac(comp, time, std::max(1u, comp.width()), std::max(1u, comp.height()));
}
[[maybe_unused]] const bool kLayerWorldHooks = [] {
    world::set_bone_frame_provider(&bone_frame);
    world::set_comp_projection_provider(&expression_comp_projection);
    return true;
}();

} // namespace

f32 camera_fov_deg_at(const Layer& camera, f64 localFrame) noexcept { return camera_fov_frac(camera, localFrame); }
scene3d::SceneCamera comp_camera(const Composition& comp, FrameIndex time, u32 w, u32 h) noexcept { return camera_for(comp, time, w, h); }

namespace {
/// Raio × caixa (slab): entra antes de `limit`?
bool ray_hits_box(Vec3 o, Vec3 d, const scene3d::Aabb& b, f32 limit) noexcept {
    if (!b.valid()) return false;
    f32 t0 = 0.0f, t1 = limit;
    const f32 oo[3]{o.x, o.y, o.z}, dd[3]{d.x, d.y, d.z};
    const f32 lo[3]{b.min.x, b.min.y, b.min.z}, hi[3]{b.max.x, b.max.y, b.max.z};
    for (int a = 0; a < 3; ++a) {
        if (std::fabs(dd[a]) < 1e-12f) {
            if (oo[a] < lo[a] || oo[a] > hi[a]) return false;
            continue;
        }
        f32 n = (lo[a] - oo[a]) / dd[a], f = (hi[a] - oo[a]) / dd[a];
        if (n > f) std::swap(n, f);
        t0 = std::max(t0, n);
        t1 = std::min(t1, f);
        if (t0 > t1) return false;
    }
    return true;
}
/// Möller-Trumbore, dos dois lados (a face de trás também serve ao foco).
bool ray_hits_triangle(Vec3 o, Vec3 d, Vec3 a, Vec3 b, Vec3 c, f32& t) noexcept {
    const Vec3 e1 = b - a, e2 = c - a;
    const Vec3 p = d.cross(e2);
    const f32 det = e1.dot(p);
    if (std::fabs(det) < 1e-12f) return false;
    const f32 inv = 1.0f / det;
    const Vec3 s = o - a;
    const f32 u = s.dot(p) * inv;
    if (u < 0.0f || u > 1.0f) return false;
    const Vec3 q = s.cross(e1);
    const f32 v = d.dot(q) * inv;
    if (v < 0.0f || u + v > 1.0f) return false;
    t = e2.dot(q) * inv;
    return t > 0.0f;
}
} // namespace

bool scene_ray(const scene3d::SceneCamera& cam, u32 width, u32 height, f32 compX, f32 compY,
               Vec3& origin, Vec3& dir) noexcept {
    if (!std::isfinite(compX) || !std::isfinite(compY)) return false;
    const u32 w = std::max(1u, width), h = std::max(1u, height);
    // px da composição → clip, desfazendo o enquadramento da fonte rastreada
    // (afim no plano x/y do clip; identidade numa câmera comum).
    f32 nx = 2.0f * compX / static_cast<f32>(w) - 1.0f, ny = 2.0f * compY / static_cast<f32>(h) - 1.0f;
    {
        const Mat4& m = cam.imageTransform;
        const f32 a = m.col[0].x, b = m.col[1].x, c = m.col[0].y, d = m.col[1].y;
        const f32 det = a * d - b * c;
        if (std::fabs(det) < 1e-9f) return false;
        const f32 px = nx - m.col[3].x, py = ny - m.col[3].y;
        nx = (d * px - b * py) / det;
        ny = (-c * px + a * py) / det;
    }
    const f32 aspect = static_cast<f32>(w) / static_cast<f32>(h);
    const f32 t = std::tan(cam.fovY * 0.5f);
    const Mat4& v = cam.view;
    const Vec3 ax{v.col[0].x, v.col[1].x, v.col[2].x}, ay{v.col[0].y, v.col[1].y, v.col[2].y},
               az{v.col[0].z, v.col[1].z, v.col[2].z};
    if (cam.orthographic && cam.orthoHeight > 0.0f) {
        // Paralela: raios paralelos ao eixo, saindo do ponto do plano da câmera.
        const f32 half = cam.orthoHeight * 0.5f;
        origin = cam.position + ax * (nx * aspect * half) + ay * (ny * half);
        dir = az.normalized();
        return std::isfinite(dir.x) && std::isfinite(dir.y) && std::isfinite(dir.z);
    }
    dir = (ax * (nx * aspect * t) + ay * (ny * t) + az).normalized();
    origin = cam.position;
    return std::isfinite(dir.x) && std::isfinite(dir.y) && std::isfinite(dir.z);
}

bool ray_hits_model_layer(const Composition& comp, const Layer& l, FrameIndex time, const scene3d::SceneAsset& asset,
                          Vec3 origin, Vec3 dir, f32& best) noexcept {
    scene3d::SceneInstance inst;
    place_model(comp, l, asset, static_cast<f64>(time.value), inst);
    bool any = false;
    std::vector<Vec3> pts;
    for (usize n = 0; n < asset.nodes.size(); ++n) {
        const scene3d::Node& node = asset.nodes[n];
        if (!node.inScene) continue;
        if (node.mesh < 0 || static_cast<usize>(node.mesh) >= asset.meshes.size()) continue;
        const Mat4 m = inst.world * (n < inst.nodeWorld.size() ? inst.nodeWorld[n] : Mat4::identity());
        const bool skinNode = node.skin >= 0 && static_cast<usize>(node.skin) < inst.skinJointOffset.size();
        for (const scene3d::Primitive& prim : asset.meshes[static_cast<usize>(node.mesh)].primitives) {
            const bool sk = skinNode && prim.skinned() && prim.joints.size() >= prim.positions.size() * 4
                         && prim.weights.size() >= prim.positions.size();
            if (!sk && !ray_hits_box(origin, dir, prim.bounds.transformed(m), best)) continue;
            // Pose do quadro: skin na CPU (as mesmas matrizes do render);
            // morph fica na forma base (aproximação do foco).
            pts.resize(prim.positions.size());
            const usize first = sk ? inst.skinJointOffset[static_cast<usize>(node.skin)] : 0;
            for (usize k = 0; k < prim.positions.size(); ++k) {
                const Vec3 pos = prim.positions[k];
                if (!sk) { pts[k] = m.transform_point(pos); continue; }
                const Vec4 wt = prim.weights[k];
                const f32 ws[4]{wt.x, wt.y, wt.z, wt.w};
                Vec3 acc{0, 0, 0};
                for (usize j = 0; j < 4; ++j) {
                    const usize joint = first + prim.joints[k * 4 + j];
                    if (ws[j] <= 0.0f || joint >= inst.jointMatrices.size()) continue;
                    acc = acc + inst.jointMatrices[joint].transform_point(pos) * ws[j];
                }
                pts[k] = inst.world.transform_point(acc);
            }
            const usize tris = prim.indices.size() / 3;
            for (usize k = 0; k < tris; ++k) {
                const u32 i0 = prim.indices[k * 3], i1 = prim.indices[k * 3 + 1], i2 = prim.indices[k * 3 + 2];
                if (i0 >= pts.size() || i1 >= pts.size() || i2 >= pts.size()) continue;
                f32 hit = 0.0f;
                if (ray_hits_triangle(origin, dir, pts[i0], pts[i1], pts[i2], hit) && hit < best) { best = hit; any = true; }
            }
        }
    }
    return any;
}

bool pick_scene_point(const Composition& comp, FrameIndex time, f32 compX, f32 compY,
                      std::shared_ptr<const scene3d::SceneAsset> (*lookup)(void* ctx, AssetId id), void* ctx,
                      Vec3& outWorld) noexcept {
    if (!lookup) return false;
    const u32 w = std::max(1u, comp.width()), h = std::max(1u, comp.height());
    Vec3 origin, dir;
    if (!scene_ray(camera_for(comp, time, w, h), w, h, compX, compY, origin, dir)) return false;
    f32 best = std::numeric_limits<f32>::max();
    const OrderedIds<LayerId>& order = comp.order();
    for (u32 i = 0; i < order.size(); ++i) {
        const Layer* l = comp.layer(order.at(i));
        if (!l || !l->visible || !l->contains_time(time) || l->kind != LayerKind::Model3D) continue;
        const std::shared_ptr<const scene3d::SceneAsset> asset = lookup(ctx, l->model.scene);
        if (asset) (void)ray_hits_model_layer(comp, *l, time, *asset, origin, dir, best);
    }
    if (!(best < std::numeric_limits<f32>::max())) return false;
    outWorld = origin + dir * best;
    return true;
}

scene3d::SceneCamera scene_editor_camera(u32 width, u32 height, const SceneEditorView& editor) noexcept {
    scene3d::SceneCamera cam = scene3d::default_camera(width, height);
    if (editor.kind == SceneViewKind::DefaultCamera) return cam;
    if (editor.kind != SceneViewKind::Orbit) {
        // Vistas ortogonais: eixos fixos (x direita, y baixo, z frente da vista),
        // olhando o centro da composição, sem perspectiva.
        Vec3 x{1, 0, 0}, y{0, 1, 0}, z{0, 0, 1};
        switch (editor.kind) {
            case SceneViewKind::Back:   z = {0, 0, -1}; break;
            case SceneViewKind::Left:   z = {1, 0, 0};  break;
            case SceneViewKind::Right:  z = {-1, 0, 0}; break;
            case SceneViewKind::Top:    z = {0, 1, 0};  y = {0, 0, -1}; break;
            case SceneViewKind::Bottom: z = {0, -1, 0}; y = {0, 0, 1};  break;
            default: break;
        }
        x = y.cross(z).normalized();
        const f32 h = static_cast<f32>(std::max(1u, height));
        const Vec3 target{width * 0.5f + editor.targetX, height * 0.5f + editor.targetY, editor.targetZ};
        // Longe o bastante para a cena toda ficar na frente (o far ortográfico é 1e6).
        const Vec3 position = target - z * (h * 50.0f);
        cam.position = position;
        cam.view.col[0] = Vec4{x.x, y.x, z.x, 0};
        cam.view.col[1] = Vec4{x.y, y.y, z.y, 0};
        cam.view.col[2] = Vec4{x.z, y.z, z.z, 0};
        cam.view.col[3] = Vec4{-x.dot(position), -y.dot(position), -z.dot(position), 1};
        cam.orthographic = true;
        cam.orthoHeight = h * std::clamp(editor.distance, 0.05f, 30.0f);
        cam.dof = false;
        return cam;
    }
    const f32 yaw = editor.yaw * kDeg2Rad, pitch = editor.pitch * kDeg2Rad;
    const f32 distance = static_cast<f32>(std::max(1u, height)) * editor.distance;
    const Vec3 target{width * 0.5f + editor.targetX, height * 0.5f + editor.targetY, editor.targetZ};
    const Vec3 position = target + Vec3{std::sin(yaw) * std::cos(pitch) * distance,
        -std::sin(pitch) * distance, -std::cos(yaw) * std::cos(pitch) * distance};
    const Vec3 z = (target - position).normalized();
    const Vec3 x = Vec3{0, 1, 0}.cross(z).normalized();
    const Vec3 y = z.cross(x).normalized();
    cam.position = position;
    cam.view.col[0] = Vec4{x.x, y.x, z.x, 0};
    cam.view.col[1] = Vec4{x.y, y.y, z.y, 0};
    cam.view.col[2] = Vec4{x.z, y.z, z.z, 0};
    cam.view.col[3] = Vec4{-x.dot(position), -y.dot(position), -z.dot(position), 1};
    if (editor.orthographic) {
        // Aurea PC (Numpad 5): a mesma órbita sem perspectiva. A altura visível é a
        // que a perspectiva mostra no plano do alvo, então alternar não muda o zoom.
        // A câmera recua (como nas vistas ortogonais fixas) para a cena ficar na frente.
        const Vec3 back = target - z * (static_cast<f32>(std::max(1u, height)) * 50.0f);
        cam.position = back;
        cam.view.col[3] = Vec4{-x.dot(back), -y.dot(back), -z.dot(back), 1};
        cam.orthographic = true;
        cam.orthoHeight = 2.0f * distance * std::tan(cam.fovY * 0.5f);
        cam.dof = false;
    }
    return cam;
}

Mat4 scene_editor_projection(u32 width, u32 height, const SceneEditorView& editor) noexcept {
    const auto cam = scene_editor_camera(width, height, editor);
    return comp_from_clip(static_cast<f32>(width), static_cast<f32>(height))
        * cam.imageTransform * scene3d::camera_projection(cam, static_cast<f32>(width) / std::max(1u, height)) * cam.view;
}

Mat4 comp_view_projection(const Composition& comp, FrameIndex time) noexcept {
    const u32 w = std::max(1u, comp.width()), h = std::max(1u, comp.height());
    const scene3d::SceneCamera cam = camera_for(comp, time, w, h);
    return comp_from_clip(static_cast<f32>(w), static_cast<f32>(h))
         * cam.imageTransform * scene3d::camera_projection(cam, static_cast<f32>(w) / static_cast<f32>(h)) * cam.view;
}

Mat4 layer_world_3d(const Composition& comp, const Layer& l, FrameIndex time) noexcept { return world_3d(comp, l, time); }
bool wants_layer_3d(const Composition& comp, const Layer& l, FrameIndex time) noexcept { return wants_3d(comp, l, time); }

// Partículas (8.2, ParticleScene.cpp): as MESMAS contas de mundo e câmera,
// num instante fracionário da timeline.
Mat4 particle_world_3d_at(const Composition& comp, const Layer& l, f64 time, f64 parentTime) noexcept {
    return world_chain_frac(comp, l, time, true, parentTime);
}
Mat4 particle_world_2d_at(const Composition& comp, const Layer& l, f64 time, f64 parentTime) noexcept {
    return world_chain_frac(comp, l, time, false, parentTime);
}
scene3d::SceneCamera particle_camera_at(const Composition& comp, f64 time, u32 w, u32 h) noexcept {
    return camera_for_frac(comp, time, w, h);
}

Mat4 layer_comp_matrix(const Composition& comp, const Layer& l, FrameIndex time, bool* perspective) noexcept {
    const bool is3d = wants_3d(comp, l, time);
    if (perspective) *perspective = is3d;
    if (!is3d) return layer_world_matrix(comp, l, time);
    const u32 w = std::max(1u, comp.width()), h = std::max(1u, comp.height());
    const scene3d::SceneCamera cam = camera_for(comp, time, w, h);
    return comp_from_clip(static_cast<f32>(w), static_cast<f32>(h))
         * cam.imageTransform * scene3d::camera_projection(cam, static_cast<f32>(w) / static_cast<f32>(h)) * cam.view
         * world_3d(comp, l, time);
}

Mat4 layer_world_matrix(const Composition& comp, const Layer& l, FrameIndex time) noexcept {
    if (wants_3d(comp, l, time)) return world_3d(comp, l, time);
    return world_2d_frac(comp, l, static_cast<f64>(time.value));
}

// Sistemas pesados (8E): o export é sempre cheio; o preview segue o bloco
// explícito ou a escada da escala única.
HeavyQuality resolve_heavy(const RenderSettings& s) noexcept {
    if (s.finalQuality) {
        HeavyQuality q = HeavyQuality::full();
        q.exportFrame = true;
        return q;
    }
    if (s.heavyExplicit) return s.heavy;
    const u32 den = std::max(1u, s.previewDenominator) / std::max(1u, s.previewNumerator);
    return HeavyQuality::from_scale(s.heavyScale, den);
}

// =============================================================================
// Ciclo de vida
// =============================================================================
std::shared_ptr<const scene3d::SceneInstance> Renderer::static_model_pose(const std::shared_ptr<const scene3d::SceneAsset>& asset) {
    constexpr u64 budget = 8ull * 1024 * 1024;
    auto found = staticPoses_.find(asset.get());
    if (found != staticPoses_.end() && !found->second.owner.expired()) {
        found->second.used = ++staticPoseUse_;
        return found->second.pose;
    }
    // Weak owners avoid retaining an imported model's geometry and textures
    // after deletion. Address reuse can never return another asset's pose.
    for (auto it = staticPoses_.begin(); it != staticPoses_.end();) {
        if (it->second.owner.expired()) { staticPoseBytes_ -= it->second.bytes; it = staticPoses_.erase(it); }
        else ++it;
    }
    u64 bytes = sizeof(scene3d::SceneInstance) + asset->nodes.size() * (sizeof(Mat4) + sizeof(std::vector<f32>));
    for (const auto& node : asset->nodes) bytes += node.morphWeights.size() * sizeof(f32);
    for (const auto& skin : asset->skins) bytes += sizeof(u32) + skin.joints.size() * sizeof(Mat4);
    if (bytes > budget) return nullptr;
    auto evict = [&] {
        const auto oldest = std::min_element(staticPoses_.begin(), staticPoses_.end(),
            [](const auto& a, const auto& b) { return a.second.used < b.second.used; });
        staticPoseBytes_ -= oldest->second.bytes; staticPoses_.erase(oldest);
    };
    while (!staticPoses_.empty() && (staticPoseBytes_ + bytes > budget || staticPoses_.size() >= 64)) evict();
    scene3d::Pose evaluated;
    scene3d::evaluate_pose(*asset, -1, 0, evaluated, &poseWorkspace_);
    auto pose = std::make_shared<scene3d::SceneInstance>();
    pose->nodeWorld = std::move(evaluated.nodeWorld);
    pose->jointMatrices = std::move(evaluated.jointMatrices);
    pose->skinJointOffset = std::move(evaluated.skinJointOffset);
    pose->morphWeights = std::move(evaluated.morphWeights);
    bytes = sizeof(scene3d::SceneInstance) + pose->nodeWorld.capacity() * sizeof(Mat4)
        + pose->jointMatrices.capacity() * sizeof(Mat4) + pose->skinJointOffset.capacity() * sizeof(u32)
        + pose->morphWeights.capacity() * sizeof(std::vector<f32>);
    for (const auto& weights : pose->morphWeights) bytes += weights.capacity() * sizeof(f32);
    if (bytes > budget) return nullptr;
    while (!staticPoses_.empty() && staticPoseBytes_ + bytes > budget) evict();
    staticPoses_.emplace(asset.get(), StaticPoseEntry{asset, pose, bytes, ++staticPoseUse_});
    staticPoseBytes_ += bytes;
    return pose;
}

Renderer::Renderer() {
    draws_.reserve(64);
    framesInFlight_.reserve(16);
    timingScratch_.resize(1024);   // um por passe: 50 camadas com efeitos passam de 190
}

Renderer::~Renderer() { shutdown(); }

Status Renderer::initialize(GPUBackend& backend, const EffectRegistry& effects) noexcept {
    backend_ = &backend;
    failedGraphFrame_ = 0;
    effects_ = &effects;
    // Tipos que o prepare consulta por camada: resolvidos uma vez (a busca
    // por chave é linear no registro).
    posterizeType_ = effects.find_key(effect_keys::kPosterizeTime);
    lowFpsType_ = effects.find_key(effect_keys::kLowFps);
    randomEditsType_ = effects.find_key(effect_keys::kRandomEdits);
    echoType_ = effects.find_key(effect_keys::kEchoTrail);
    rgbTimeType_ = effects.find_key(effect_keys::kTimeWarpRgb);
    motionDetectType_ = effects.find_key(effect_keys::kMotionDetect);
    datamoshType_ = effects.find_key(effect_keys::kDatamosh);
    timeSliceType_ = effects.find_key(effect_keys::kTimeSlice);
    wideTimeType_ = effects.find_key(effect_keys::kWideTime);
    if (const Status s = shaders_.initialize(backend); !s.ok()) {
        shaders_.shutdown();
        backend_ = nullptr;
        return s;
    }

    // PRÉ-AQUECIMENTO DA ABERTURA (Fase 8I, §60): só o que TODO projeto usa
    // — vídeo, forma, vetor, texto, máscara, pilha de cor, composição e
    // saída. Efeitos e 3D (antes: todos os ~40 pipelines aqui, pagos em toda
    // abertura mesmo sem projeto) são compilados quando o projeto aberto os
    // tem (scan_for_warmup), fora do playback. O 3D sobe só as texturas
    // neutras de 1 px; os pipelines dele esperam a primeira camada 3D.
    if (const Status s = scene3d_.initialize(backend, shaders_); !s.ok()) {
        AUREA_LOG_ERROR("renderer: 3D indisponivel: %s", s.message().data());
    }
    warmPending_.clear();
    warmedEffects_.clear();
    warmupProject_ = nullptr;
    warmupScanRevision_ = 0;
    flowPipelinesQueued_ = false;
    warmSceneQualities_ = warmedSceneSamples_ = 0;
    warmedForProject_ = 0;
    std::vector<PipelineKey> keys;
    keys.push_back(PipelineKey::fullscreen(ShaderId::effects_color_stack_frag, kWorkFormat));
    keys.push_back(PipelineKey::graphics(ShaderId::text_glyph_vert, ShaderId::text_glyph_frag, kWorkFormat, true,
                                         BlendMode::Normal));
    keys.push_back(PipelineKey::fullscreen(ShaderId::video_yuv_planar_frag, kWorkFormat));
    keys.push_back(PipelineKey::fullscreen(ShaderId::video_rgba_to_linear_frag, kWorkFormat));
    keys.push_back(PipelineKey::fullscreen(ShaderId::shape_shape_frag, kWorkFormat));
    keys.push_back(PipelineKey::graphics(ShaderId::vector_path_vert, ShaderId::vector_path_frag, kWorkFormat, true, BlendMode::Normal));
    keys.push_back(PipelineKey::graphics(ShaderId::rig_mesh_vert, ShaderId::rig_mesh_frag, kWorkFormat, true, BlendMode::Normal));
    keys.push_back(PipelineKey::fullscreen(ShaderId::common_copy_frag, kWorkFormat));
    keys.push_back(PipelineKey::fullscreen(ShaderId::common_copy_frag, kPreviewCacheFormat));
    keys.push_back(PipelineKey::fullscreen(ShaderId::mask_raster_frag, SurfaceFormat::R8));
    keys.push_back(PipelineKey::fullscreen(ShaderId::mask_apply_frag, kWorkFormat));
    keys.push_back(PipelineKey::fullscreen(ShaderId::mask_track_matte_frag, kWorkFormat));
    keys.push_back(PipelineKey::graphics(ShaderId::composite_layer_vert, ShaderId::composite_layer_frag,
                                         kWorkFormat, true, BlendMode::Normal));
    keys.push_back(PipelineKey::graphics(ShaderId::composite_layer_vert, ShaderId::composite_layer_frag,
                                         kWorkFormat, true, BlendMode::Add));
    // Modos que leem o fundo: cópia do fundo (sem blend) + quad com blend.frag.
    keys.push_back(PipelineKey::graphics(ShaderId::composite_layer_vert, ShaderId::composite_layer_frag, kWorkFormat));
    keys.push_back(PipelineKey::graphics(ShaderId::composite_layer_vert, ShaderId::composite_blend_frag, kWorkFormat));
    for (SurfaceFormat f : {SurfaceFormat::RGBA8, SurfaceFormat::BGRA8}) {
        keys.push_back(PipelineKey::graphics(ShaderId::composite_layer_vert, ShaderId::composite_output_frag, f));
    }
    // Export (planos Y em R8 e CbCr em RG8) não entra: compila no primeiro
    // quadro do export, que não é tempo real.
    // In a 32-bit Android process the GLES driver can spend many seconds in
    // glCompileShader. Keep the first frame viable and compile optional
    // project pipelines on demand.
    const auto& startupCaps = backend.capabilities();
    // Keep the essential onscreen pipeline checks on older Metal runtimes,
    // while deferring optional text, mask and video pipelines to first use.
    const bool legacyMetal = startupCaps.apiName == "Metal" && startupCaps.apiMajor > 0 && startupCaps.apiMajor < 17;
    const bool limitedStartup = legacyMetal || (sizeof(void*) == 4 && startupCaps.apiName == "OpenGL ES");
    if (startupPrewarm_ && !limitedStartup) {
        prewarmed_ = shaders_.prewarm(keys.data(), static_cast<u32>(keys.size()));
    } else {
        // Export only needs the compositor here. Preview also needs one of
        // the two output formats to be ready before reporting success.
        const PipelineKey essentials[] = {
            PipelineKey::graphics(ShaderId::composite_layer_vert, ShaderId::composite_layer_frag,
                                  kWorkFormat, true, BlendMode::Normal),
            PipelineKey::graphics(ShaderId::composite_layer_vert, ShaderId::composite_output_frag, SurfaceFormat::RGBA8),
            PipelineKey::graphics(ShaderId::composite_layer_vert, ShaderId::composite_output_frag, SurfaceFormat::BGRA8),
        };
        prewarmed_ = shaders_.prewarm(essentials, startupPrewarm_ ? 3u : 1u);
    }
    AUREA_LOG_INFO("renderer: %u pipelines pre-aquecidos", prewarmed_);
    // 0.3.0 (Huawei P30 lite, prévia que nunca aparece): sem o pipeline que
    // compõe camadas e o de saída, nenhum quadro chega à tela. Antes o backend
    // seguia "pronto" e a prévia ficava preta para sempre; falhar aqui faz o
    // motor largar a GPU e o Android tentar OpenGL ES (aurea_jni.cpp).
    const bool composite = shaders_.has_pipeline(PipelineKey::graphics(ShaderId::composite_layer_vert,
        ShaderId::composite_layer_frag, kWorkFormat, true, BlendMode::Normal));
    const bool output = !startupPrewarm_ || shaders_.has_pipeline(PipelineKey::graphics(ShaderId::composite_layer_vert,
                            ShaderId::composite_output_frag, SurfaceFormat::RGBA8))
                     || shaders_.has_pipeline(PipelineKey::graphics(ShaderId::composite_layer_vert,
                            ShaderId::composite_output_frag, SurfaceFormat::BGRA8));
    if (!composite || !output) {
        AUREA_LOG_ERROR("renderer: pipelines basicos nao compilaram (composicao=%d saida=%d): %s",
                        composite ? 1 : 0, output ? 1 : 0, shaders_.last_error().c_str());
        return Status{Errc::PipelineCompileFailed, "os shaders basicos nao compilaram nesta GPU"};
    }
    return OkStatus;
}

void Renderer::scan_for_warmup(const Project& project) noexcept {
    if (!effects_ || !shaders_.ready() || lightOpen_) return;
    // Sem alocação no caso comum: tudo já visto → nenhuma inserção.
    warmSceneQualities_ = 0;
    // 0.5.3: o conjunto do fluxo óptico (video_flow + flow_vector_blur, abaixo) não é
    // de nenhum Effect::pipelines(): os 12 pipelines eram compilados no meio do
    // primeiro quadro que usava o fluxo (10 de uma vez, medido nos logs do PC).
    // Quem pode pedir fluxo: "movimento de pixels" (frameBlend 2), desfoque vetorial
    // e os efeitos Retime óptico / Motion Blur por vetores (video_flow_fx).
    const EffectTypeId flowRetimeType = effect_type_id(effect_keys::kOpticalRetime);
    const EffectTypeId flowBlurType = effect_type_id(effect_keys::kVectorMotionBlur);
    bool wantFlow = false;
    project.timeline().for_each_composition([&](CompositionId, const Composition& c) {
        bool want3d = c.floor().mode != 0 || (c.environment().showBackground
            && (c.environment().hdri.valid() || c.environment().studioPreset != 0));
        c.layers().for_each([&](LayerId, const Layer& l) {
            if (l.kind == LayerKind::Model3D) want3d = true;
            if (l.frameBlend == 2 || l.vectorBlur > 0.0f) wantFlow = true;
            for (const EffectInstance& e : l.effects) {
                if (!e.enabled) continue;
                if (e.type == flowRetimeType || e.type == flowBlurType) wantFlow = true;
                const auto it = std::lower_bound(warmedEffects_.begin(), warmedEffects_.end(), e.type);
                if (it != warmedEffects_.end() && *it == e.type) continue;
                warmedEffects_.insert(it, e.type);
                if (const Effect* fx = effects_->find(e.type)) {
                    const usize first = warmPending_.size();
                    fx->pipelines(warmPending_, kWorkFormat);
                    // O efeito pede o MSAA que quer; o passe usa o que o aparelho tem.
                    for (usize k = first; k < warmPending_.size(); ++k)
                        if (warmPending_[k].sampleCount > 1)
                            warmPending_[k].sampleCount = static_cast<u8>(shaders_.msaa_samples(warmPending_[k].sampleCount));
                }
            }
        });
        if (want3d) warmSceneQualities_ |= 1u << std::min(c.post_process().quality3d, kScene3DQualityCount - 1);
    });
    // A biblioteca de pipelines vive tanto quanto o renderer. Uma única fila
    // para o fluxo evita doze buscas de cache repetidas em cada edição.
    if (wantFlow && !flowPipelinesQueued_) {
        flowPipelinesQueued_ = true;
        for (const ShaderId id : {ShaderId::video_flow_luma_frag, ShaderId::effects_downsample_frag,
                                  ShaderId::video_flow_search_frag, ShaderId::video_flow_lk_frag,
                                  ShaderId::video_flow_smooth_frag, ShaderId::video_flow_fill_frag,
                                  ShaderId::video_flow_cut_frag, ShaderId::video_flow_pack_frag,
                                  ShaderId::video_flow_refine_frag, ShaderId::video_flow_warp_frag,
                                  ShaderId::video_flow_tile_frag, ShaderId::video_flow_vblur_frag,
                                  // 1.2.0.1: o DIS roda em toda qualidade; antes compilava no
                                  // primeiro quadro com o Retime óptico, no thread de render.
                                  ShaderId::video_flow_dis_patch_frag, ShaderId::video_flow_dis_dense_frag,
                                  ShaderId::video_flow_var_frag})
            warmPending_.push_back(PipelineKey::fullscreen(id, kWorkFormat));
    }
}

void Renderer::warm_scene_pipelines(const FrameSnapshot& snapshot) noexcept {
    if (snapshot.temporalEligible && !heavyQ_.exportFrame) {
        TemporalReconstruction::warmup_pipelines(backend_->capabilities(), warmPending_);
    }
    // The project scan runs before render quality has been resolved. Keep its
    // composition qualities, then derive the SAME sample count as the draw.
    // Actual snapshots also cover a direct play/quality change before a paused
    // scan, and nested compositions have independent quality settings.
    const auto visit = [&](auto&& self, const FrameSnapshot& frame) -> void {
        for (const auto& group : frame.scenes) {
            // Simple planes compile their own variants on demand. Prewarming
            // the full model/post stack delayed the first saved frame in GLES.
            if (scene_uses_environment(frame, group))
                warmSceneQualities_ |= 1u << std::min(group.post.quality, kScene3DQualityCount - 1);
        }
        for (const auto& child : frame.nested) if (child) self(self, *child);
    };
    visit(visit, snapshot);
    const auto warmQuality = [&](const HeavyQuality& quality) {
        scene3d_.set_post_quality(quality.msaaSamples, quality.fxaa, quality.bloomStartDiv, quality.bloomLevels);
        const u32 samples = scene3d_.pass_samples();
        const u32 bit = 1u << samples;
        if (warmedSceneSamples_ & bit) return;
        scene3d_.collect_pipelines(warmPending_);
        warmedSceneSamples_ |= bit;
    };
    // 18/12/2026 (export com um objeto 3D parado em 0%; vitals da 1.2.2 com
    // "Out of memory" em create_pipeline < prewarm < flush_warmup no export):
    // o export não aquece a matriz inteira do 3D (~85 pipelines PBR em 4×/8×,
    // a maior parte variantes que o projeto nunca desenha). Cada pipeline que
    // o quadro usa compila na hora, no mesmo render — a imagem não muda.
    if (heavyQ_.exportFrame) return;
    for (u32 tier = 0; tier < kScene3DQualityCount; ++tier) {
        if (!(warmSceneQualities_ & (1u << tier))) continue;
        HeavyQuality quality = heavyQ_;
        apply_scene3d_quality(quality, static_cast<Scene3DQuality>(tier));
        warmQuality(quality);
        if (tier == static_cast<u32>(Scene3DQuality::Auto) && !heavyQ_.exportFrame) {
            // Auto can move between exactly these two profiles as load/heat
            // changes. Compile both before its first playback, never the
            // unrelated Low (1x) or Ultra export (8x) profiles.
            for (const u32 samples : {2u, 4u}) {
                quality.msaaSamples = samples;
                warmQuality(quality);
            }
        }
    }
}

void Renderer::flush_warmup() noexcept {
    if (warmPending_.empty()) return;
    // Só o que ainda não existe: vários efeitos dividem pipelines.
    const u64 started = monotonic_ns();   // 0.5.3: o tempo desta compilação vai para o log
    u32 processed = 0;
    const u32 made = shaders_.prewarm(warmPending_.data(), static_cast<u32>(warmPending_.size()), &processed);
    warmedForProject_ += made;
    if (made) AUREA_LOG_INFO("renderer: %u pipelines do projeto pre-aquecidos em %.1f ms", made,
                             static_cast<double>(monotonic_ns() - started) * 1e-6);
    // 1.0.6: parou porque a UI pediu o renderMutex_ (set_yield): o resto fica
    // para o próximo quadro. Parada pelo export (set_abort) descarta como antes
    // (o que faltar compila no primeiro uso).
    if (processed < warmPending_.size() && shaders_.yield_requested()) {
        warmPending_.erase(warmPending_.begin(), warmPending_.begin() + processed);
        return;
    }
    warmPending_.clear();
}

void Renderer::flush_warmup_preview(const RenderSettings& settings) noexcept {
    // Export (finalQuality) pré-aquece a fila dele de uma vez (os efeitos do
    // projeto; a matriz do 3D ele não enfileira — warm_scene_pipelines).
    if (warmPending_.empty()) return;
    const bool bounded = settings.prewarmLowMemory || (backend_ && backend_->capabilities().boundedPipelinePrewarm);
    if (settings.finalQuality) {
        // Na GPU que prende memória por pipeline, o export não compila a fila
        // inteira antes do quadro 0: cada quadro compila só o que desenha.
        if (backend_ && backend_->capabilities().boundedPipelinePrewarm) warmPending_.clear();
        else flush_warmup();
        return;
    }
    if (settings.prewarmHold) return;   // fica na fila; compila no uso ou no próximo quadro calmo
    // Compilador lento (PowerVR): tocando, só o que o quadro usa; a fila espera
    // o quadro parado.
    if (settings.previewPlaying && warmSlowCompiler_) return;
    const u64 budget = settings.previewPlaying ? kPreviewPrewarmPlayingNs : kPreviewPrewarmPausedNs;
    // 18/12/2026 (fecha ao abrir projeto, 1.2.2: 53 quedas em create_pipeline <
    // prewarm, quase todas Mali de 8 GB): o limite por projeto vale também na
    // GPU que prende memória por pipeline (GPUCapabilities::boundedPipelinePrewarm).
    if (!bounded) { flush_warmup_budget(budget); return; }
    if (warmedForProject_ >= kLowMemoryPrewarmCap) { warmPending_.clear(); return; }
    const usize room = kLowMemoryPrewarmCap - warmedForProject_;
    if (warmPending_.size() <= room) { flush_warmup_budget(budget); return; }
    // Só os primeiros da fila (os da cena aberta entram primeiro); o resto no uso.
    std::vector<PipelineKey> rest(warmPending_.begin() + static_cast<std::ptrdiff_t>(room), warmPending_.end());
    warmPending_.resize(room);
    flush_warmup_budget(budget);
    warmPending_.insert(warmPending_.end(), rest.begin(), rest.end());
    if (warmedForProject_ >= kLowMemoryPrewarmCap) warmPending_.clear();
}

void Renderer::flush_warmup_budget(u64 budgetNs) noexcept {
    if (warmPending_.empty()) return;
    const u64 started = monotonic_ns();
    usize done = 0;
    u32 made = 0;
    bool stopped = false;   // set_abort (export) ou set_yield (UI esperando o mutex)
    while (done < warmPending_.size()) {
        const u64 before = monotonic_ns();
        u32 processed = 0;
        const u32 created = shaders_.prewarm(warmPending_.data() + done, 1, &processed);
        if (!processed) { stopped = true; break; }
        done += processed;
        if (created) {
            made += created;
            warmCompileNs_ += monotonic_ns() - before;
            ++warmCompileCount_;
        }
        // Aprende uma vez por renderer (o driver não fica mais rápido no meio
        // da sessão). Compilador rápido: tudo de uma vez, como antes.
        if (!warmSlowCompiler_ && warmCompileCount_ >= 4 && warmCompileNs_ / warmCompileCount_ >= kSlowPipelineCompileNs) {
            warmSlowCompiler_ = true;
            AUREA_LOG_WARN("renderer: compilador de pipeline lento (%.0f ms em media); a previa pre-aquece aos poucos",
                           static_cast<double>(warmCompileNs_ / warmCompileCount_) * 1e-6);
        }
        if (warmSlowCompiler_ && monotonic_ns() - started >= budgetNs) break;
    }
    warmedForProject_ += made;
    if (made) AUREA_LOG_INFO("renderer: %u pipelines do projeto pre-aquecidos em %.1f ms (faltam %zu)", made,
                             static_cast<double>(monotonic_ns() - started) * 1e-6, warmPending_.size() - done);
    // Mesma regra do flush_warmup: parada do export descarta; a da UI e o
    // fim do orçamento deixam o resto para o próximo quadro.
    if (stopped && !shaders_.yield_requested()) { warmPending_.clear(); return; }
    warmPending_.erase(warmPending_.begin(), warmPending_.begin() + static_cast<std::ptrdiff_t>(done));
}

void Renderer::shutdown() noexcept {
    shutdown_impl(false);
}

void Renderer::shutdown_after_gpu_done() noexcept {
    shutdown_impl(true);
}

void Renderer::shutdown_impl(bool gpuDone) noexcept {
    cancel_preview_graph();
    staticPoses_.clear(); staticPoseBytes_ = 0; poseWorkspace_ = {};
    if (!backend_) return;
    if (!gpuDone) backend_->wait_idle();
    framesInFlight_.clear();
    release_project_resources_impl(gpuDone);
    if (glyphAtlas_.valid()) backend_->destroy_texture(glyphAtlas_);
    glyphAtlas_ = TextureHandle{};
    if (particleQuad_.valid()) backend_->destroy_buffer(particleQuad_);
    particleQuad_ = BufferHandle{};
    if (previewSrcTex_.valid()) backend_->destroy_texture(previewSrcTex_);
    previewSrcTex_ = TextureHandle{};
    previewSrcDirty_ = !previewSrc_.empty();
    for (u32 i = 0; i < kGlyphRing; ++i) {
        if (glyphBuf_[i].valid()) backend_->destroy_buffer(glyphBuf_[i]);
        glyphBuf_[i] = BufferHandle{};
        glyphCap_[i] = 0;
        if (maskBuf_[i].valid()) backend_->destroy_buffer(maskBuf_[i]);
        maskBuf_[i] = BufferHandle{};
        maskCap_[i] = 0;
        if (vecBuf_[i].valid()) backend_->destroy_buffer(vecBuf_[i]);
        vecBuf_[i] = BufferHandle{};
        vecCap_[i] = 0;
        if (particleBuf_[i].valid()) backend_->destroy_buffer(particleBuf_[i]);
        particleBuf_[i] = BufferHandle{};
        particleCap_[i] = 0;
    }
    vectorCache_.clear();
    scene3d_.shutdown();
    pool_.clear();
    failedGraphFrame_ = 0;
    shaders_.shutdown();
    backend_ = nullptr;
}

void Renderer::forget_device() noexcept {
    cancel_preview_graph();
    if (simulations_) simulations_->forget();
    simulations_.reset();
    simulationPending_ = false;
    temporalPreview_.clear(nullptr);
    staticPoses_.clear(); staticPoseBytes_ = 0; poseWorkspace_ = {};
    previewFrames_.clear();
    previewCacheKey_ = 0;
    previewCacheCapacity_ = 0;
    previewCacheRevision_ = previewCacheComposition_ = 0;
    previewCacheHit_ = false;
    publish_preview_buffer_ranges();
    glyphAtlas_ = TextureHandle{};
    particleQuad_ = BufferHandle{};
    glyphAtlasGen_ = 0;
    glyphAtlasRev_ = 0;
    for (u32 i = 0; i < kGlyphRing; ++i) {
        glyphBuf_[i] = BufferHandle{}; glyphCap_[i] = 0;
        maskBuf_[i] = BufferHandle{}; maskCap_[i] = 0;
        vecBuf_[i] = BufferHandle{}; vecCap_[i] = 0;
        particleBuf_[i] = BufferHandle{}; particleCap_[i] = 0;
    }
    maskCache_.clear();
    vecFrameBuf_ = BufferHandle{};
    particleFrameBuf_ = BufferHandle{};
    framesInFlight_.clear();
    planar_.clear();
    release_slice_cache(false);   // dispositivo perdido: os handles não valem mais
    layerFxCache_.clear();
    layerFxCacheBytes_ = 0;
    flowCache_.clear();
    heavyStats_.flowCacheBytes = 0;
    images_.clear();
    sceneImages_.clear();
    luts_.clear();
    spectra_.clear();
    depthTex_.clear();
    rotoRefinedTex_.clear();
    depthState_.clear();
    uploads_.clear();
    particleExtraBufs_.forget();
    particleStatics_.clear();
    scene3d_.forget_device();
    pool_.forget();
    failedGraphFrame_ = 0;
    shaders_.forget_device();
    backend_ = nullptr;
}

void Renderer::release_project_resources() noexcept {
    release_project_resources_impl(false);
}

void Renderer::release_project_resources_impl(bool gpuDone) noexcept {
    cancel_preview_graph();
    simulations_.reset();
    simulationPending_ = false;
    cutoutViewOverride_ = 0;
    cutoutViewTrack_ = 0;
    staticPoses_.clear(); staticPoseBytes_ = 0; poseWorkspace_ = {};
    warmSceneQualities_ = 0;
    renderInstancePath_.clear();
    nestedNamespaces_.clear();
    nestSalt_ = 0;
    signatures_.clear();   // assinaturas de duplicados: eram das fontes do projeto
    heldVideo_.clear();    // 0.5.4: quadros guardados das camadas do projeto que sai
    if (!backend_) return;
    incomplete_ = false;
    incompleteMarks_ = pairWaitMarks_ = 0;
    // Called between frames under the engine's render mutex. Complete the old
    // project's submissions before releasing their imported images/buffers.
    if (!gpuDone) backend_->wait_idle();
    clear_preview_cache();
    // Imported native buffers are backend caches, outside planar_/images_.
    // Leaving them behind retained entire closed decoder pools after reload.
    // The export renderer shares the backend import cache with preview. Its
    // certified teardown releases only its own resources; a global import
    // trim could invalidate another renderer's retained handles.
    if (!gpuDone) (void)backend_->trim_external_images();
    pool_.clear();
    failedGraphFrame_ = 0;
    for (auto& [k, p] : planar_) {
        for (TextureHandle& t : p.plane) if (t.valid()) backend_->destroy_texture(t);
    }
    for (auto& [k, i] : images_) {
        destroy_image_linear(i);
        backend_->destroy_texture(i.texture);
    }
    for (auto& [k, l] : luts_) backend_->destroy_texture(l.texture);
    for (auto& [k, i] : sceneImages_) backend_->destroy_texture(i.texture);
    sceneImages_.clear();
    for (auto& [k, s] : spectra_) backend_->destroy_texture(s.texture);
    for (auto& [k, f] : flowCache_) for (TextureHandle& t : f.tex) if (t.valid()) backend_->destroy_texture(t);
    flowCache_.clear();
    heavyStats_.flowCacheBytes = 0;
    // Retime óptico Neural: as texturas do campo e a rede (o projeto fechou).
    for (NeuralTextures& t : neuralTex_) {
        if (t.flow.valid()) backend_->destroy_texture(t.flow);
        if (t.mask.valid()) backend_->destroy_texture(t.mask);
    }
    neuralTex_.clear();
    if (neural_) neural_->clear();
    neuralTracking_.clear();
    for (auto& [k, m] : maskCache_) for (TextureHandle& t : m.tex) if (t.valid()) backend_->destroy_texture(t);
    maskCache_.clear();
    release_slice_cache(true);
    trim_layer_fx_cache(0, true);
    planar_.clear();
    images_.clear();
    luts_.clear();
    spectra_.clear();
    // Projeto fechado: os blocos de som eram dele. Os mapas de profundidade também.
    spectrumBlocks_.reset();
    ownAudio_.reset();
    audioViz_.clear();
    audioPeaks_.clear();
    release_depth(true);
    spectrumFactory_ = nullptr;
    uploads_.clear();
    particleExtraBufs_.release(*backend_);
    particleStatics_.clear();
    scene3d_.release_all();
    // Backends may defer destruction even after the first wait. Drain those
    // releases now, so the next project does not overlap the old one's VRAM.
    if (!gpuDone) backend_->wait_idle();
}

void Renderer::clear_preview_cache() noexcept {
    cancel_preview_graph();
    temporalPreview_.clear(backend_);
    previewCacheRevision_ = previewCacheComposition_ = 0;
    // Withdraw the UI snapshot before releasing any GPU resources.
    publish_preview_buffer_ranges();
    if (backend_) for (auto& frame : previewFrames_)
        if (frame.texture.valid()) backend_->destroy_texture(frame.texture);
    previewFrames_.clear();
    previewCacheKey_ = 0;
    previewCacheCapacity_ = 0;
    previewCacheHit_ = false;
}

u32 Renderer::release_preview_cache() noexcept {
    u32 n = 0;
    for (const auto& frame : previewFrames_) if (frame.texture.valid()) ++n;
    clear_preview_cache();
    return n;
}

void Renderer::set_low_memory_device(bool low) noexcept {
    lowMemoryDevice_ = low;
    if (roto_) roto_->set_max_bytes(low ? ai::RotoService::kLowMemoryMaxBytes : ai::RotoService::kMaxBytes);
}

SceneExposureSampling Renderer::export_scene_sampling() const noexcept {
    if (exportSceneSamplingSet_) return exportSceneSampling_;
#if defined(__ANDROID__) || (defined(__APPLE__) && TARGET_OS_IPHONE)
    return kMobileSceneExposureSampling;
#else
    return kDesktopSceneExposureSampling;
#endif
}

void Renderer::set_preview_cache_budget(u64 bytes) noexcept {
    // O teto vem da faixa de RAM (preview_cache_budget); 1 GiB só impede um
    // valor absurdo. Crescer não descarta nada; encolher (pressão) libera já.
    const u64 bounded = std::min<u64>(bytes, 1ull << 30);
    if (bounded < previewCacheBudget_) clear_preview_cache();
    previewCacheBudget_ = bounded;
}

void Renderer::invalidate_preview_frames(i64 start, i64 end) noexcept {
    // Edição local: só os quadros em [start, end) deixam de valer; o resto do
    // cache segue servindo. O slot volta a ser o primeiro da fila de despejo.
    bool changed = false;
    for (auto& f : previewFrames_) {
        if (f.time >= start && f.time < end) { f.complete = false; f.time = -1; f.used = 0; changed = true; }
    }
    if (changed) publish_preview_buffer_ranges();
}

u32 Renderer::configure_preview_cache(u32 width, u32 height, const RenderSettings& s) noexcept {
    if (s.previewCacheBypass) return previewCacheCapacity_;
    if (!s.previewCacheRevision || s.finalQuality || s.rawPlayback || !backend_) {
        clear_preview_cache();
        return 0;
    }
    const u32 num = std::max(1u, s.previewNumerator), den = std::max(1u, s.previewDenominator);
    const u32 w = std::max(1u, width * num / den), h = std::max(1u, height * num / den);
    u64 key = 1469598103934665603ull;
    auto add = [&](u64 value) { key = (key ^ value) * 1099511628211ull; };
    auto number = [&](f32 value) { add(std::bit_cast<u32>(value)); };
    add(s.previewCacheRevision); add(s.previewCacheComposition); add(w); add(h);
    add(rigSetupLayer_); add(s.sceneEditor.enabled); add(static_cast<u64>(s.sceneEditor.kind));
    number(s.sceneEditor.yaw); number(s.sceneEditor.pitch); number(s.sceneEditor.distance);
    number(s.sceneEditor.targetX); number(s.sceneEditor.targetY); number(s.sceneEditor.targetZ);
    number(s.heavyScale);
    const PreviewQuality q = effective_quality(s);
    number(q.motionBlurSamples); number(q.flowResolution); number(q.ssao);
    number(q.shadowResolution); number(q.particles); number(q.blurSamples); number(q.lodBias);
    const HeavyQuality heavy = resolve_heavy(s);
    number(heavy.particles); number(heavy.flow); number(heavy.lodBias); number(heavy.effects);
    add(heavy.flowBlurSamples); add(heavy.shadowMapSize); add(heavy.shadowFilter);
    add(heavy.msaaSamples); add(heavy.fxaa); add(heavy.bloomStartDiv); add(heavy.bloomLevels);
    add(heavy.screenEffectDiv); add(heavy.reflectionSteps); add(heavy.volumetricSteps);
    if (key != previewCacheKey_) { clear_preview_cache(); previewCacheKey_ = key; }
    previewCacheRevision_ = s.previewCacheRevision;
    previewCacheComposition_ = s.previewCacheComposition;
    previewCacheCapacity_ = preview_cache_capacity(w, h, previewCacheBudget_, kPreviewCacheBytesPerPixel);
    return previewCacheCapacity_;
}

bool Renderer::preview_cached(FrameIndex time) const noexcept {
    for (const auto& f : previewFrames_) if (f.time == time.value && f.complete) return true;
    return false;
}

u32 Renderer::preview_cached_count() const noexcept {
    return static_cast<u32>(std::count_if(previewFrames_.begin(), previewFrames_.end(),
        [](const auto& f) { return f.complete; }));
}

void Renderer::publish_preview_buffer_ranges() noexcept {
    // Only the render thread reads previewFrames_. Sorting/grouping is done
    // outside the UI mutex; publication copies a fixed, tiny snapshot.
    std::array<i64, kPreviewCacheMaxFrames> frames{};
    u32 frameCount = 0;
    if (previewCacheRevision_) for (const auto& frame : previewFrames_) {
        if (frame.complete && frame.texture.valid() && frame.time >= 0
            && frame.time < std::numeric_limits<i64>::max() && frameCount < frames.size())
            frames[frameCount++] = frame.time;
    }
    std::sort(frames.begin(), frames.begin() + frameCount);
    std::array<i64, kPreviewCacheMaxFrames * 2> ranges{};
    u32 rangeCount = 0;
    for (u32 i = 0; i < frameCount; ++i) {
        const i64 frame = frames[i];
        if (rangeCount && frame <= ranges[rangeCount * 2 - 1])
            ranges[rangeCount * 2 - 1] = std::max(ranges[rangeCount * 2 - 1], frame + 1);
        else {
            ranges[rangeCount * 2] = frame;
            ranges[rangeCount * 2 + 1] = frame + 1;
            ++rangeCount;
        }
    }
    std::lock_guard<std::mutex> lock(previewRangesMutex_);
    previewRangePairs_ = ranges;
    previewRangeCount_ = rangeCount;
    previewRangeRevision_ = previewCacheRevision_;
    previewRangeComposition_ = previewCacheComposition_;
}

u32 Renderer::copy_preview_buffer_ranges(u64 revision, u64 composition,
                                         i64* outPairs, u32 capacityRanges) const noexcept {
    if (!outPairs || !capacityRanges || !revision) return 0;
    std::lock_guard<std::mutex> lock(previewRangesMutex_);
    if (revision != previewRangeRevision_ || composition != previewRangeComposition_) return 0;
    const u32 count = std::min(capacityRanges, previewRangeCount_);
    std::copy_n(previewRangePairs_.begin(), count * 2, outPairs);
    return count;
}

PreviewQuality Renderer::effective_quality(const RenderSettings& s) noexcept {
    if (s.finalQuality) return PreviewQuality{};   // export: nada do preview entra
    PreviewQuality q = s.quality;
    const f32 h = std::clamp(s.heavyScale, 0.0f, 1.0f);
    q.motionBlurSamples = std::min(q.motionBlurSamples, h);
    q.flowResolution = std::min(q.flowResolution, h);
    q.ssao = std::min(q.ssao, h);
    q.shadowResolution = std::min(q.shadowResolution, h);
    q.particles = std::min(q.particles, h);
    q.blurSamples = std::min(q.blurSamples, h);
    return q;
}

// =============================================================================
// EffectResources
// =============================================================================
TextureHandle Renderer::curve_lut(const CurveData& curve) noexcept {
    if (!backend_) return TextureHandle{};
    const u64 key = curve.hash();
    if (auto it = luts_.find(key); it != luts_.end()) {
        it->second.lastFrame = frameNumber_;
        return it->second.texture;
    }
    TextureDesc d;
    d.width = 256;
    d.height = 1;
    d.format = SurfaceFormat::RGBA16F;
    d.sampled = true;
    d.transferDst = true;
    d.debugName = "lut-curvas";
    auto tex = backend_->create_texture(d);
    if (!tex.ok()) return TextureHandle{};

    // Canal = mestra ∘ canal (a mestra age sobre R, G e B, depois cada canal).
    PendingUpload up;
    up.texture = *tex;
    up.bytesPerRow = 256 * 8;
    up.data.resize(256 * 8);
    u16* px = reinterpret_cast<u16*>(up.data.data());
    for (u32 i = 0; i < 256; ++i) {
        const f32 x = static_cast<f32>(i) / 255.0f;
        const f32 m = std::clamp(curve.evaluate(0, x), 0.0f, 1.0f);
        px[i * 4 + 0] = to_half(std::clamp(curve.evaluate(1, m), 0.0f, 1.0f));
        px[i * 4 + 1] = to_half(std::clamp(curve.evaluate(2, m), 0.0f, 1.0f));
        px[i * 4 + 2] = to_half(std::clamp(curve.evaluate(3, m), 0.0f, 1.0f));
        px[i * 4 + 3] = to_half(1.0f);
    }
    uploads_.push_back(std::move(up));
    luts_[key] = LutTexture{*tex, frameNumber_};
    return *tex;
}

TextureHandle Renderer::cube_lut(AssetId id) noexcept {
    if (!backend_ || !cubeLookup_) return {};
    const u64 key = id.pack() ^ 0x435542455f4c5554ull;
    if (auto it = luts_.find(key); it != luts_.end()) {
        it->second.lastFrame = frameNumber_;
        return it->second.texture;
    }
    const auto cube = cubeLookup_(cubeCtx_, id);
    if (!cube || cube->values.empty()) return {};
    TextureDesc desc;
    desc.width = std::min<u32>(1024u, static_cast<u32>(cube->values.size()));
    desc.height = static_cast<u32>((cube->values.size() + desc.width - 1) / desc.width);
    desc.format = SurfaceFormat::RGBA16F; desc.sampled = true; desc.transferDst = true;
    desc.debugName = "cube-lut";
    auto tex = backend_->create_texture(desc); if (!tex.ok()) return {};
    PendingUpload up; up.texture = *tex; up.bytesPerRow = desc.width * 8;
    up.data.resize(usize(desc.width) * desc.height * 8);
    auto* target = reinterpret_cast<u16*>(up.data.data());
    for (usize i = 0; i < cube->values.size(); ++i) {
        const Vec4 v = cube->values[i];
        target[i*4] = to_half(v.x); target[i*4+1] = to_half(v.y);
        target[i*4+2] = to_half(v.z); target[i*4+3] = to_half(1);
    }
    uploads_.push_back(std::move(up)); luts_[key] = LutTexture{*tex, frameNumber_};
    return *tex;
}

// 0.4.6: imagem de plugin ("textures"). Mesma faxina das LUTs (sem uso por
// muitos quadros = sai da GPU; o plugin guarda os pixels e sobe de novo).
TextureHandle Renderer::image_texture(u64 key, const u8* rgba, u32 width, u32 height, bool srgb) noexcept {
    if (!backend_ || !rgba || width == 0 || height == 0 || width > 8192 || height > 8192) return {};
    key ^= 0x504c5547494d4721ull;
    if (auto it = luts_.find(key); it != luts_.end()) {
        it->second.lastFrame = frameNumber_;
        return it->second.texture;
    }
    TextureDesc d;
    d.width = width;
    d.height = height;
    d.format = srgb ? SurfaceFormat::RGBA8_sRGB : SurfaceFormat::RGBA8;
    d.sampled = true;
    d.transferDst = true;
    d.debugName = "plugin-imagem";
    auto tex = backend_->create_texture(d);
    if (!tex.ok()) return {};
    PendingUpload up;
    up.texture = *tex;
    up.bytesPerRow = width * 4;
    up.data.assign(rgba, rgba + usize(width) * height * 4);
    uploads_.push_back(std::move(up));
    luts_[key] = LutTexture{*tex, frameNumber_};
    return *tex;
}

// Malha de deformação: grade tesselada em px da camada (float cheio — meia
// precisão erraria 2 px numa camada de 4000).
TextureHandle Renderer::data_texture(u64 key, const Vec4* texels, u32 width, u32 height) noexcept {
    return cache_data_texture(key ^ 0x4d4553485f574152ull, texels, width, height, false);
}

TextureHandle Renderer::upload_effect_data(u64 key, const Vec4* texels, u32 width, u32 height) noexcept {
    return cache_data_texture(key ^ 0x504c5547494e4441ull, texels, width, height, true);
}

TextureHandle Renderer::cache_data_texture(u64 key, const Vec4* texels, u32 width, u32 height, bool uploadNow) noexcept {
    if (!backend_ || !texels || width == 0 || height == 0 || width > 4096 || height > 4096) return {};
    if (auto it = luts_.find(key); it != luts_.end()) {
        it->second.lastFrame = frameNumber_;
        return it->second.texture;
    }
    TextureDesc d;
    d.width = width;
    d.height = height;
    d.format = SurfaceFormat::RGBA32F;
    d.sampled = true;
    d.transferDst = true;
    d.debugName = uploadNow ? "plugin-parameter-data" : "malha-deformacao";
    auto tex = backend_->create_texture(d);
    if (!tex.ok()) return {};
    const u32 rowBytes = width * sizeof(Vec4);
    if (uploadNow) {
        if (const Status uploaded = backend_->upload_texture(*tex, texels, rowBytes); !uploaded.ok()) {
            backend_->destroy_texture(*tex);
            return {};
        }
    } else {
        PendingUpload up;
        up.texture = *tex;
        up.bytesPerRow = rowBytes;
        up.data.resize(usize(rowBytes) * height);
        std::memcpy(up.data.data(), texels, up.data.size());
        uploads_.push_back(std::move(up));
    }
    luts_[key] = LutTexture{*tex, frameNumber_};
    // Malha animada = uma grade por quadro: só as últimas ficam (a faxina de
    // 240 quadros das LUTs guardaria dezenas de MB na reprodução).
    meshDataKeys_.push_back(key);
    for (usize i = 0; meshDataKeys_.size() > 12 && i < meshDataKeys_.size();) {
        auto it = luts_.find(meshDataKeys_[i]);
        if (it == luts_.end()) { meshDataKeys_.erase(meshDataKeys_.begin() + static_cast<std::ptrdiff_t>(i)); continue; }
        if (it->second.lastFrame + 2 >= frameNumber_) { ++i; continue; }
        backend_->destroy_texture(it->second.texture);
        luts_.erase(it);
        meshDataKeys_.erase(meshDataKeys_.begin() + static_cast<std::ptrdiff_t>(i));
    }
    return *tex;
}

namespace {

/// A camada tem som que toca no instante `t`? (vídeo com trilha ou áudio,
/// dentro do intervalo, não congelada)
bool layer_sounds_at(const Layer& l, const Project& project, FrameIndex t) noexcept {
    if (l.kind != LayerKind::Video && l.kind != LayerKind::Audio) return false;
    if (t.value < l.start.value || t.value >= l.end.value) return false;
    const Asset* a = project.asset(l.source);
    if (!a || !a->has_audio()) return false;
    return l.speed > 0.0f || (l.timeRemapEnabled && !l.timeRemap.keys.empty());
}

} // namespace

// 0.3.1 (plugins "shader3d"): o mundo de uma camada ligada a um parâmetro
// "layer" — nulo, câmera, luz —, na composição que está sendo planejada.
bool Renderer::layer_world(const Layer* host, u64 ref, f64 compTime, LayerWorldInfo& out) noexcept {
    out = LayerWorldInfo{};
    if (!planComp_ || !host || !ref) return false;
    const Composition& comp = *planComp_;
    const Layer* l = comp.layer(LayerId::unpack(ref));
    if (!l || l == host || !l->visible || !contains_time_frac(*l, compTime)) return false;
    const f64 local = compTime - static_cast<f64>(l->start.value) + static_cast<f64>(l->offset.value);
    out.worldFromLayer = world_3d_frac(comp, *l, compTime);
    auto anchor = [&](TrackProperty property, f32 fallback) {
        const Track* track = l->tracks.find(property);
        return track ? sample_frac(*track, local, fallback) : fallback;
    };
    const Vec4 pivot{anchor(TrackProperty::AnchorX, l->transform.anchor.x), anchor(TrackProperty::AnchorY, l->transform.anchor.y),
                     anchor(TrackProperty::AnchorZ, l->transform.anchor.z), 1.0f};
    const Vec4 p = out.worldFromLayer * pivot;
    out.position = Vec3{p.x, p.y, p.z};
    out.kind = static_cast<u16>(l->kind);
    out.threeD = l->threeD;
    if (l->kind == LayerKind::Camera) out.fovY = std::clamp(camera_fov_frac(*l, local), 1.0f, 170.0f) * kDeg2Rad;
    out.valid = std::isfinite(out.position.x) && std::isfinite(out.position.y) && std::isfinite(out.position.z);
    return out.valid;
}

// Rig 2D v2: cada parte lê o "Controle do rig" (os parâmetros do aurea.rig.face
// do nulo) no instante pedido — também em instantes passados, para a física do
// cabelo. Mesma composição do planejamento; sem estado.
u32 Renderer::layer_effect_values(const Layer* host, u64 ref, u32 type, f64 compTime, ParamValue* out,
                                  u32 capacity) noexcept {
    if (!planComp_ || !host || !ref || !out || !capacity || !effects_ || !std::isfinite(compTime)) return 0;
    const Layer* l = planComp_->layer(LayerId::unpack(ref));
    if (!l || l == host) return 0;
    const ParameterRegistry* params = effects_->params(type);
    if (!params) return 0;
    for (const EffectInstance& inst : l->effects) {
        if (inst.type != type || !inst.enabled) continue;
        const f64 local = compTime - static_cast<f64>(l->start.value) + static_cast<f64>(l->offset.value);
        // Parâmetro que o projeto antigo ainda não tinha: o padrão dele.
        const u32 n = std::min(capacity, params->count());
        for (u32 p = 0; p < n; ++p)
            out[p] = p < inst.params.size() ? evaluate_param_f(l->tracks, inst, p, params->at(p), local) : params->at(p).defaultValue;
        return n;
    }
    return 0;
}

bool Renderer::live_hair(u64 ref, Vec2* links, u32 count, f32& pull) noexcept {
    if (!planHair_.on || !planComp_ || ref != planHair_.control || planComp_->id().pack() != planHair_.composition) return false;
    for (u32 i = 0; i < count; ++i) links[i] = planHair_.link[std::min(i, LiveHair::kLinks - 1)];
    pull = planHair_.pull;
    return true;
}

void Renderer::temporal_failure(Status failure) noexcept {
    effect_failure(failure);
}

void Renderer::effect_failure(Status failure) noexcept {
    if (failure.ok() || !effectFailureSink_) return;
    if (effectFailureSink_->ok() ||
        (transient_effect_failure(*effectFailureSink_) && !transient_effect_failure(failure)))
        *effectFailureSink_=failure;
    if (preparingEffects_) return;
    mark_incomplete(__FILE__, __LINE__);
    if (failure.code() == Errc::OutOfDeviceMemory || failure.code() == Errc::OutOfMemory ||
        failure.code() == Errc::BudgetExceeded)
        mark_incomplete_memory(__FILE__, __LINE__);
    else if (!transient_effect_failure(failure))
        mark_unavailable(__FILE__, __LINE__);
}

// Fantoche (balanço): o mundo 2D da camada no instante, com a cadeia de pais —
// a mesma conta do render (world_2d_frac), em instantes passados também.
bool Renderer::host_world_2d(const Layer* host, f64 compTime, Mat4& out) noexcept {
    out = Mat4::identity();
    if (!planComp_ || !host || !std::isfinite(compTime)) return false;
    out = world::world_2d_frac(*planComp_, *host, compTime);
    return true;
}

bool Renderer::motion_state(const Layer *host, u64 ref, f64 time, bool allSources,
                            EffectMotionState &out) noexcept {
    if (!planComp_ || !host || !std::isfinite(time))
        return false;
    const Layer *layer = ref ? planComp_->layer(LayerId::unpack(ref)) : host;
    if (!layer)
        return false;
    const f64 local = time - layer->start.value + layer->offset.value;
    auto value = [&](TrackProperty property, f32 fallback) {
        return layer->tracks.sample_or_f(property, local, fallback);
    };
    out.position = {value(TrackProperty::PositionX, layer->transform.position.x),
                    value(TrackProperty::PositionY, layer->transform.position.y),
                    value(TrackProperty::PositionZ, layer->transform.position.z)};
    out.anchor = {value(TrackProperty::AnchorX, layer->transform.anchor.x),
                  value(TrackProperty::AnchorY, layer->transform.anchor.y),
                  value(TrackProperty::AnchorZ, layer->transform.anchor.z)};
    out.scale = {value(TrackProperty::ScaleX, layer->transform.scale.x),
                 value(TrackProperty::ScaleY, layer->transform.scale.y),
                 value(TrackProperty::ScaleZ, layer->transform.scale.z)};
    out.rotation = {value(TrackProperty::RotationX, layer->transform.rotation.x),
                    value(TrackProperty::RotationY, layer->transform.rotation.y),
                    value(TrackProperty::RotationZ, layer->transform.rotation.z)};
    if (allSources) {
        const Mat4 m = world_3d_frac(*planComp_, *layer, time);
        const Vec4 position = m * Vec4{out.anchor.x, out.anchor.y, out.anchor.z, 1};
        out.position = {position.x, position.y, position.z};
        out.scale = {Vec3{m.col[0].x, m.col[0].y, m.col[0].z}.length(),
                     Vec3{m.col[1].x, m.col[1].y, m.col[1].z}.length(),
                     Vec3{m.col[2].x, m.col[2].y, m.col[2].z}.length()};
        const f32 sx = std::max(out.scale.x, 1e-8f), sy = std::max(out.scale.y, 1e-8f),
                  sz = std::max(out.scale.z, 1e-8f);
        out.rotation = {std::atan2(m.col[1].z / sy, m.col[2].z / sz) * kRad2Deg,
                        std::asin(std::clamp(-m.col[0].z / sx, -1.f, 1.f)) * kRad2Deg,
                        std::atan2(m.col[0].y, m.col[0].x) * kRad2Deg};
    }
    return true;
}

std::vector<Vec4> Renderer::repeat_path(const Layer* host, u32 count, f32 phase, u64 guideId) noexcept {
    std::vector<Vec4> result;
    if (!planComp_ || !host || count == 0) return result;
    const auto& comp=*planComp_;
    const auto& order=comp.order(); const Layer* guide=nullptr;
    if (guideId) guide = comp.layer(LayerId::unpack(guideId));
    else for(u32 i=1;i<order.size();++i) if(comp.layer(order.at(i))==host) { guide=comp.layer(order.at(i-1)); break; }
    if (guide == host) return result;
    if(!guide) return result;
    vector::Contour contour;
    if(guide->kind==LayerKind::Shape) {
        const auto& shape=guide->shape;
        const Vec2 center{shape.bounds.x+shape.bounds.w*.5f,shape.bounds.y+shape.bounds.h*.5f};
        const Vec2 size{shape.bounds.w,shape.bounds.h};
        if(shape.shapeType==kShapeVector) {
            if(!vector::guide_contour(shape.vector,guide->tracks,double(guide->local_time(planTime_).value),contour))return result;
        } else if(shape.shapeType==0)vector::flatten(vector::make_rect(center,size,shape.cornerRadius),.25f,contour);
        else if(shape.shapeType==1)vector::flatten(vector::make_ellipse(center,size),.25f,contour);
        else if(shape.shapeType==2){contour.pts=shape.path;contour.closed=shape.filled;}
    }
    if(contour.pts.empty()&&!guide->masks.empty()) {
        std::vector<MaskPoint> points;std::vector<Vec4> edges;
        const auto& mask=guide->masks.front();
        mask::evaluate_path(mask,double(guide->local_time(planTime_).value),points);
        mask::flatten(points,mask.closed,.25f,{},edges);
        contour.closed=mask.closed;
        for(const auto& edge:edges)contour.pts.push_back({edge.x,edge.y});
        if(!mask.closed&&!edges.empty())contour.pts.push_back({edges.back().z,edges.back().w});
    }
    auto affine=[](const Mat4& m){return vector::Affine2{m.col[0].x,m.col[0].y,m.col[1].x,m.col[1].y,m.col[3].x,m.col[3].y};};
    // Camada de ajuste: o plano dela é o da composição (os pixels são os da
    // pilha abaixo), não o do sólido que a representa na timeline. O mesmo no
    // fundo do Copiar fundo (os efeitos depois dele).
    const Mat4 hostMatrix = host == compSpaceHost_ ? compSpaceFromHost_
                          : host->adjustment ? Mat4::identity() : layer_world_matrix(comp,*host,planTime_);
    const auto toHost=affine(hostMatrix).inverse()*affine(layer_world_matrix(comp,*guide,planTime_));
    for(auto& point:contour.pts)point=toHost.apply(point);
    const double length=vector::length_of(contour); if(length<1e-6)return result;
    // Teto de 2048 amostras: a Constelação põe até 2000 pontos no caminho; a
    // Repetição (64 cópias) e o Mover no caminho (1) já pedem menos que isso.
    count=std::min(count,2048u); result.reserve(count);
    for(u32 i=0;i<count;++i) {
        double unit=double(i)/double(contour.closed?count:std::max(1u,count-1))+phase;
        unit=contour.closed?unit-std::floor(unit):std::clamp(unit,0.,1.);
        Vec2 point,tangent; if(!vector::sample_at(contour,unit*length,point,tangent))return {};
        result.push_back({point.x,point.y,std::atan2(tangent.y,tangent.x),0});
    }
    return result;
}

namespace {
/// `RenderLayer::windowMode` do Liquid Glass: a janela é a forma do vidro, não
/// o recorte do resultado (1..4 são os modos do mask/track_matte.frag).
constexpr u8 kWindowGlass = 5;

/// O plano em que os efeitos depois do Copiar fundo rodam: a caixa da camada.
struct CopyBackgroundSpace {
    bool valid = false;
    Mat4 compFromLocal = Mat4::identity();
    f32 width = 0.0f, height = 0.0f;
    Vec2 relativeScale{1.0f, 1.0f}, relativeBias{0.0f, 0.0f};
};

/// A matriz 2D inversa, ou falso se a camada estiver achatada ou em perspectiva.
bool invert_affine(const Mat4& m, Mat4& out) noexcept {
    if (std::fabs(m.col[0].w) > 1e-6f || std::fabs(m.col[1].w) > 1e-6f || std::fabs(m.col[3].w - 1.0f) > 1e-6f) return false;
    const f32 a = m.col[0].x, b = m.col[0].y, c = m.col[1].x, d = m.col[1].y;
    const f32 det = a * d - b * c;
    if (!std::isfinite(det) || std::fabs(det) < 1e-9f) return false;
    const f32 inv = 1.0f / det, tx = m.col[3].x, ty = m.col[3].y;
    out = Mat4::identity();
    out.col[0].x = d * inv;  out.col[0].y = -b * inv;
    out.col[1].x = -c * inv; out.col[1].y = a * inv;
    out.col[3].x = (c * ty - d * tx) * inv;
    out.col[3].y = (b * tx - a * ty) * inv;
    return true;
}

/// A caixa natural da camada, mais o que os efeitos leem em volta dela: um
/// desfoque no vidro precisa do fundo além da borda. Efeito só de cor não pede
/// margem. Com a janela invertida o resultado vale fora da camada, então a caixa
/// cobre o quadro; a densidade segue a da tela, e a textura não cresce com isso.
CopyBackgroundSpace copy_background_space(const RenderLayer& window, const EffectPlan& windowPlan,
                                          const EffectPlan& backdropPlan, u8 mode, f32 compW, f32 compH) noexcept {
    CopyBackgroundSpace space;
    const f32 lw = static_cast<f32>(window.source.width), lh = static_cast<f32>(window.source.height);
    if (lw < 1.0f || lh < 1.0f || window.planeGroup >= 0) return space;
    const Mat4 m = windowPlan.hasFold ? window.compFromLayer * windowPlan.foldMatrix : window.compFromLayer;
    Mat4 layerFromComp;
    if (!invert_affine(m, layerFromComp)) return space;
    // O quadro da composição no plano da camada.
    f32 fx0 = std::numeric_limits<f32>::max(), fy0 = fx0, fx1 = -fx0, fy1 = -fx0;
    for (const Vec2 corner : {Vec2{0, 0}, Vec2{compW, 0}, Vec2{compW, compH}, Vec2{0, compH}}) {
        const Vec4 p = layerFromComp * Vec4{corner.x, corner.y, 0, 1};
        fx0 = std::min(fx0, p.x); fy0 = std::min(fy0, p.y);
        fx1 = std::max(fx1, p.x); fy1 = std::max(fy1, p.y);
    }
    f32 windowMargin = 0.0f, reach = 0.0f;
    bool neighbors = false;
    for (const EffectEval& e : windowPlan.evals) windowMargin += std::max(0.0f, e.effect->input_margin(e));
    for (const EffectEval& e : backdropPlan.evals) {
        reach += std::max(0.0f, e.effect->input_margin(e));
        neighbors |= e.effect->effect_class() != EffectClass::PerPixel;
    }
    const f32 pad = windowMargin + (neighbors ? std::max(reach, std::max(32.0f, 0.1f * std::max(lw, lh))) : 0.0f);
    f32 x0 = -pad, y0 = -pad, x1 = lw + pad, y1 = lh + pad;
    if (mode == 2 || mode == 4) {
        x0 = std::min(x0, fx0); y0 = std::min(y0, fy0);
        x1 = std::max(x1, fx1); y1 = std::max(y1, fy1);
    } else {
        // Além do quadro não há fundo para ler. Fora dele a camada nem aparece.
        const f32 cx0 = std::max(x0, fx0), cy0 = std::max(y0, fy0), cx1 = std::min(x1, fx1), cy1 = std::min(y1, fy1);
        if (cx1 > cx0 && cy1 > cy0) { x0 = cx0; y0 = cy0; x1 = cx1; y1 = cy1; }
    }
    x0 = std::floor(x0); y0 = std::floor(y0); x1 = std::ceil(x1); y1 = std::ceil(y1);
    space.width = std::max(1.0f, x1 - x0);
    space.height = std::max(1.0f, y1 - y0);
    space.compFromLocal = m * Mat4::translation(Vec3{x0, y0, 0.0f});
    space.relativeScale = Vec2{lw / space.width, lh / space.height};
    space.relativeBias = Vec2{-x0 / space.width, -y0 / space.height};
    space.valid = true;
    return space;
}
} // namespace

DepthMapResult Renderer::depth_map_below(const DepthMapRequest& request) noexcept {
    DepthMapResult none;
    none.failed = false;
    if (!planComp_ || !request.host) return none;
    const Composition& comp = *planComp_;
    const Layer& adj = *request.host;
    const OrderedIds<LayerId>& order = comp.order();
    u32 at = order.size();
    for (u32 i = 0; i < order.size(); ++i) if (comp.layer(order.at(i)) == &adj) { at = i; break; }
    // A de cima entre as que ela ajusta: a logo abaixo (escopo 1), uma das
    // escolhidas (escopo 2) ou a foto/vídeo mais alta abaixo (escopo 0).
    const Layer* src = nullptr;
    for (u32 i = at; i-- > 0;) {
        const Layer* c = comp.layer(order.at(i));
        if (!c || !c->visible || !c->contains_time(planTime_) || c->adjustment || (c->guide && planFinal_)) continue;
        if (adj.adjustmentScope == 2 && std::find(adj.adjustmentTargets.begin(), adj.adjustmentTargets.end(), order.at(i))
                                            == adj.adjustmentTargets.end()) continue;
        if (c->kind == LayerKind::Image || c->kind == LayerKind::Video) { src = c; break; }
        if (adj.adjustmentScope == 1) break;
    }
    // Camada 3D: a projeção não é afim; o efeito devolve o quadro intacto.
    if (!src || wants_3d(comp, *src, planTime_)) return none;
    u32 w = 0, h = 0;
    if (src->kind == LayerKind::Image) {
        const ImagePixels* px = planImageLookup_ ? planImageLookup_(planImageCtx_, src->source) : nullptr;
        if (px) { w = px->width; h = px->height; }
    } else if (const Asset* asset = planProject_ ? planProject_->asset(src->source) : nullptr) {
        w = asset->video.width; h = asset->video.height;
    }
    if (!w || !h) return none;
    DepthMapRequest r = request;
    r.host = src;
    r.localTime = src->local_time(planTime_);
    r.stateSalt = 0xAD7A000000000000ull ^ reinterpret_cast<uintptr_t>(&adj);
    DepthMapResult result = depth_map(r);
    if (!result.texture.valid()) return result;
    // px do quadro → px da fonte: a inversa da matriz 2D dela (com os pais).
    const Mat4 m = world_2d_frac(comp, *src, static_cast<f64>(planTime_.value));
    const f32 a = m.col[0].x, b = m.col[0].y, c = m.col[1].x, d = m.col[1].y;
    const f32 det = a * d - b * c;
    if (!std::isfinite(det) || std::fabs(det) < 1e-9f) return none;
    const f32 inv = 1.0f / det;
    const f32 tx = m.col[3].x, ty = m.col[3].y;
    result.mapX = Vec4{d * inv, -c * inv, (c * ty - d * tx) * inv, static_cast<f32>(w)};
    result.mapY = Vec4{-b * inv, a * inv, (b * tx - a * ty) * inv, static_cast<f32>(h)};
    // Copiar fundo no plano da camada: quem pede fala em px desse plano.
    if (&adj == compSpaceHost_) {
        const Mat4& q = compSpaceFromHost_;
        auto through = [&q](Vec4 row) {
            return Vec4{row.x * q.col[0].x + row.y * q.col[0].y, row.x * q.col[1].x + row.y * q.col[1].y,
                        row.x * q.col[3].x + row.y * q.col[3].y + row.z, row.w};
        };
        result.mapX = through(result.mapX);
        result.mapY = through(result.mapY);
    }
    return result;
}

TextureHandle Renderer::audio_spectrum(const AudioSpectrumRequest& request) noexcept {
    if (!backend_ || !planComp_ || !planProject_ || !planMedia_) return TextureHandle{};
    VideoSourceFactory* factory = planMedia_->factory();
    if (!factory) return TextureHandle{};
    const Composition& comp = *planComp_;
    const Project& project = *planProject_;
    const FrameIndex t = planTime_;

    // 1. Qual camada toca: a própria, a mais próxima abaixo, ou a primeira.
    const OrderedIds<LayerId>& order = comp.order();
    const Layer* source = nullptr;
    i32 hostIndex = -1;
    for (u32 i = 0; i < order.size() && hostIndex < 0; ++i) {
        if (comp.layer(order.at(i)) == request.host) hostIndex = static_cast<i32>(i);
    }
    if (request.source != AudioSpectrumSource::FirstWithAudio && request.host
        && layer_sounds_at(*request.host, project, t)) {
        source = request.host;
    } else if (request.source == AudioSpectrumSource::ThisLayer) {
        return TextureHandle{};
    }
    if (!source && request.source == AudioSpectrumSource::Automatic && hostIndex > 0) {
        for (i32 i = hostIndex - 1; i >= 0 && !source; --i) {
            const Layer* l = comp.layer(order.at(static_cast<u32>(i)));
            if (l && layer_sounds_at(*l, project, t)) source = l;
        }
    }
    if (!source) {
        for (u32 i = 0; i < order.size() && !source; ++i) {
            const Layer* l = comp.layer(order.at(i));
            if (l && layer_sounds_at(*l, project, t)) source = l;
        }
    }
    if (!source) return TextureHandle{};
    const Asset* asset = project.asset(source->source);
    if (!asset) return TextureHandle{};

    // 2. A amostra da fonte no instante — a MESMA conta do vídeo e do mixer.
    const f64 fps = comp.fps() > 0.0 ? comp.fps() : 30.0;
    const f64 srcFrame = source->source_frame_f(static_cast<f64>(t.value));
    if (!std::isfinite(srcFrame)) return TextureHandle{};
    const i64 center = static_cast<i64>(std::llround(srcFrame * audio::kMixRate / fps));
    const i64 first = center - static_cast<i64>(audio::kSpectrumWindow / 2);
    const i64 length = asset->audio.sampleCount.value > 0 && asset->audio.sampleRate > 0
                     ? asset->audio.sampleCount.value * static_cast<i64>(audio::kMixRate) / asset->audio.sampleRate
                     : audio::frame_to_sample(asset->duration.value, asset->timebaseFps > 0.0 ? asset->timebaseFps : fps);
    if (length <= 0 || first + static_cast<i64>(audio::kSpectrumWindow) <= 0 || first >= length) return TextureHandle{};

    const u32 bands = std::clamp(request.bands, 1u, kAudioSpectrumMaxBands);
    const f32 gain = std::isfinite(request.gain) && request.gain > 0.0f ? request.gain : 1.0f;
    u32 gainBits = 0;
    std::memcpy(&gainBits, &gain, sizeof(gainBits));
    const u64 assetKey = source->source.pack();
    u64 key = assetKey * 0x9E3779B97F4A7C15ull;
    key ^= static_cast<u64>(first) * 0xBF58476D1CE4E5B9ull + 0x94D049BB133111EBull;
    key ^= (static_cast<u64>(bands) << 32) ^ gainBits;
    key ^= key >> 29;
    if (auto it = spectra_.find(key); it != spectra_.end()) {
        it->second.lastFrame = frameNumber_;
        return it->second.texture;
    }

    // 3. O trecho, decodificado agora (blocos ficam para os quadros vizinhos).
    if (!spectrumBlocks_ || spectrumFactory_ != factory) {
        spectrumBlocks_ = std::make_unique<audio::AudioBlockCache>(factory, 8ull << 20, false);
        spectrumFactory_ = factory;
    }
    if (!spectrumBlocks_->knows(assetKey)) {
        spectrumBlocks_->register_asset(assetKey, audio::AudioAssetRef{asset->sourcePath, length});
    }
    f32 mono[audio::kSpectrumWindow];
    std::shared_ptr<const audio::AudioBlock> block;
    i64 blockIndex = -1;
    for (u32 i = 0; i < audio::kSpectrumWindow; ++i) {
        const i64 s = first + static_cast<i64>(i);
        mono[i] = 0.0f;
        if (s < 0 || s >= length) continue;
        const i64 b = s / static_cast<i64>(audio::kBlockFrames);
        if (b != blockIndex) {
            blockIndex = b;
            block = spectrumBlocks_->fetch(assetKey, b);
        }
        if (!block) continue;
        const usize k = static_cast<usize>(s - b * static_cast<i64>(audio::kBlockFrames)) * audio::kMixChannels;
        if (k + 1 < block->pcm.size()) mono[i] = 0.5f * (block->pcm[k] + block->pcm[k + 1]);
    }

    // 4. A análise → textura `bands`×1 (R = faixa, G = nível).
    f32 magnitudes[kAudioSpectrumMaxBands];
    f32 level = 0.0f;
    audio::analyze_spectrum(mono, audio::kSpectrumWindow, bands, gain, magnitudes, &level);

    TextureDesc d;
    d.width = bands;
    d.height = 1;
    d.format = SurfaceFormat::RGBA16F;
    d.sampled = true;
    d.transferDst = true;
    d.debugName = "espectro-audio";
    auto tex = backend_->create_texture(d);
    if (!tex.ok()) return TextureHandle{};
    PendingUpload up;
    up.texture = *tex;
    up.bytesPerRow = bands * 8;
    up.data.resize(static_cast<usize>(bands) * 8);
    u16* px = reinterpret_cast<u16*>(up.data.data());
    for (u32 i = 0; i < bands; ++i) {
        px[i * 4 + 0] = to_half(magnitudes[i]);
        px[i * 4 + 1] = to_half(level);
        px[i * 4 + 2] = to_half(0.0f);
        px[i * 4 + 3] = to_half(1.0f);
    }
    uploads_.push_back(std::move(up));
    spectra_[key] = LutTexture{*tex, frameNumber_};
    return *tex;
}

// =============================================================================
// Fase 1 — prepare (sob o lock do modelo)
// =============================================================================
namespace {

/// Aprimorar: a chave dos vizinhos no cache das faixas (camada ^ sal), separada
/// da do TimeSlice da mesma camada (cada um solta as suas entradas).
constexpr u64 kNeighborSliceSalt = 0xE7A4'0000'0000'0000ull;
constexpr u64 kCompactNeighborSliceSalt = 0xE7A5'0000'0000'0000ull;

// PixelGalatic evaluates its trail below full resolution. Keep its source
// history compact when there is no other effect that can read those pixels.
bool compact_video_neighbors(const EffectPlan* plan) noexcept {
    return plan && plan->evals.size() == 1 && plan->evals.front().effect
        && plan->evals.front().effect->type_id() == effect_type_id("aurea.stylize.pixel_galatic");
}

/// Parâmetro de efeito no instante LOCAL da camada (trilha, se houver).
f32 flow_fx_param(const Layer& l, const EffectInstance& e, u32 i, f64 local, f32 fallback, bool stepped) noexcept {
    f32 v = i < e.params.size() ? e.params[i].constant.as_float() : fallback;
    if (const Track* t = l.tracks.find(TrackProperty::EffectParam, e.id, param_track_key(i, 0)))
        v = stepped ? t->value_or(FrameIndex{static_cast<i64>(std::floor(local))}, v) : t->value_or_f(local, v);
    return std::isfinite(v) ? v : fallback;
}

/// Retime óptico: o instante da timeline cuja FONTE toca em `timelineTime`. A
/// velocidade (%) anda dentro da camada desde a entrada: ∫ velocidade dτ.
/// Hyper Motion (0.3.2): a câmera lenta xN anda dentro da camada (1, 2, 4, 8).
f64 hyper_motion_slow(const Layer& l, const EffectInstance& e, f64 local) noexcept {
    static constexpr f64 kSlow[4] = {1.0, 2.0, 4.0, 8.0};
    return kSlow[std::clamp(static_cast<i32>(std::lround(flow_fx_param(l, e, 0, local, 0.0f, true))), 0, 3)];
}

/// Retime óptico (1.2.0), índices fixos dos parâmetros (FlowTimeEffects.cpp).
namespace retime_param {
inline constexpr u32 kDisplay = 0, kMode = 1, kSpeed = 2, kFrame = 3, kTracking = 4, kInterp = 5, kWarping = 6, kSmart = 7,
                     kSensitivity = 8, kPrep = 9, kRgba = 10, kBlurComp = 11, kMarks = 12, kInputFps = 13, kDuplicates = 14,
                     kDuplicateSensitivity = 15;
}
/// Motion Blur por vetores (1.2.0).
namespace vblur_param {
inline constexpr u32 kDisplay = 0, kTrack = 1, kPrep = 2, kRgba = 3, kAmount = 4, kSensitivity = 5, kQuality = 6;
}

/// Sensibilidade ao movimento (0..100) → alcance máximo do vetor em px do
/// nível base. 70 (o padrão) = 32 px, o teto de antes; 100 = sem limite útil.
f32 flow_reach(f32 sensitivity) noexcept {
    const f32 s = std::clamp(sensitivity, 0.0f, 100.0f) / 100.0f;
    return s >= 0.999f ? 0.0f : 0.5f + 54.0f * std::pow(s, 1.5f);
}

/// Sem vetores + Mais próximo: a imagem repete quadros inteiros.
bool flow_retime_repeats_frames(const Layer& l, const EffectInstance& e, f64 timelineTime) noexcept {
    if (e.type != effect_type_id(effect_keys::kOpticalRetime)) return false;
    const f64 local = timelineTime - static_cast<f64>(l.start.value) + static_cast<f64>(l.offset.value);
    const bool vectors = flow_fx_param(l, e, retime_param::kSensitivity, local, 70.0f, false) >= 0.5f
        && flow_fx_param(l, e, retime_param::kTracking, local, 4.0f, true) >= 0.5f;
    return !vectors && flow_fx_param(l, e, retime_param::kInterp, local, 1.0f, true) < 0.5f;
}

f64 flow_retime_timeline(const Layer& l, const EffectInstance& e, f64 timelineTime, f64 compFps) noexcept {
    const f64 elapsed = std::max(0.0, timelineTime - static_cast<f64>(l.start.value));
    const f64 l0 = static_cast<f64>(l.offset.value);
    if (e.type == effect_type_id(hyper::effect_keys::kHyperMotion))
        return static_cast<f64>(l.start.value) + elapsed / hyper_motion_slow(l, e, l0);
    // Exibir › Fonte: o clipe como está (é onde se marcam os trechos).
    if (flow_fx_param(l, e, retime_param::kDisplay, l0 + elapsed, 0.0f, true) >= 0.5f) return timelineTime;
    // Número do quadro: o quadro da fonte pedido (na taxa da entrada, se dada).
    if (flow_fx_param(l, e, retime_param::kMode, l0 + elapsed, 0.0f, true) >= 0.5f) {
        f64 frame = std::max(0.0, static_cast<f64>(flow_fx_param(l, e, retime_param::kFrame, l0 + elapsed, 0.0f, false)));
        const f64 inputFps = flow_fx_param(l, e, retime_param::kInputFps, l0 + elapsed, 0.0f, true);
        if (inputFps > 0.5 && compFps > 0.0) frame *= compFps / inputFps;
        return static_cast<f64>(l.start.value - l.offset.value) + frame;
    }
    auto speed = [&](f64 local) {
        return std::clamp(static_cast<f64>(flow_fx_param(l, e, retime_param::kSpeed, local, 50.0f, false)), -10000.0, 10000.0) / 100.0;
    };
    // Negativo volta no tempo a partir de onde está, nunca antes do quadro 0 da fonte.
    const f64 earliest = static_cast<f64>(l.start.value - l.offset.value);
    const Track* t = l.tracks.find(TrackProperty::EffectParam, e.id, param_track_key(retime_param::kSpeed, 0));
    if (!t || t->keys.empty()) return std::max(earliest, static_cast<f64>(l.start.value) + elapsed * speed(l0));
    // Integrate between keyframes. The number of evaluations depends on the
    // curve, even if a single segment spans hours of footage.
    const f64 end = l0 + elapsed;
    f64 cursor = l0, distance = 0.0;
    auto next = std::upper_bound(t->keys.begin(), t->keys.end(), cursor,
        [](f64 time, const Keyframe& key) { return time < static_cast<f64>(key.time.value); });
    for (; next != t->keys.end() && cursor < end; ++next) {
        const f64 boundary = std::min(end, static_cast<f64>(next->time.value));
        const f64 width = boundary - cursor;
        if (next == t->keys.begin() || (next - 1)->interp == Interpolation::Hold) {
            distance += width * speed(cursor);
        } else {
            constexpr int samples = 16;
            const f64 step = width / samples;
            for (int i = 0; i < samples; ++i) distance += step * speed(cursor + (i + 0.5) * step);
        }
        cursor = boundary;
    }
    if (cursor < end) distance += (end - cursor) * speed(cursor);
    return std::max(earliest, static_cast<f64>(l.start.value) + distance);
}

/// Os efeitos de tempo por optical flow da camada de vídeo no instante.
struct VideoFlowFx {
    const EffectInstance* retime = nullptr;
    f64 srcTimeline = 0.0;   ///< o instante da timeline que a fonte mostra
    f64 rate = 1.0;          ///< velocidade do retime agora (prefetch e direção)
    u8 frameBlend = 0;       ///< 0 repete, 1 mistura, 2 movimento
    f32 flowBase = 0.0f;     ///< base do optical flow (0 = padrão)
    u8 flowQuality = 1;      ///< 0 rápida, 1 boa, 2 melhor, 3 neural
    f32 flowBias = 0.5f;     ///< Fantasma (0) ↔ Deformação (1)
    f32 vectorAmount = 0.0f; ///< desfoque vetorial (0 = não)
    f64 shutter = 0.5;       ///< obturador em fração de quadro
    /// Retime óptico "Substituir quadros duplicados" (0.3.0) e a sensibilidade (0..100).
    bool replaceDuplicates = false;
    f32 duplicateSensitivity = 10.0f;
    /// 1.2.0: rastreio e quadro intermediário (Retime óptico / Motion Blur por vetores).
    FlowControls ctl{};
    /// Motion Blur por vetores › Rastrear: quadro anterior (o par é anterior → atual).
    bool trackPrevious = false;
    /// Retime óptico › Compensar desfoque (0 = não): a fração de obturador por
    /// quadro de saída; o desfoque acrescentado é o que a velocidade muda.
    f32 blurCompensation = 0.0f;
    /// Retime óptico › Fonte: marcar trechos — os dois quadros da fonte em
    /// trechos diferentes não se misturam (o mais próximo); 3/4 = sem vetores.
    u8 markA = 0, markB = 0;
};

/// 1.0.2 — ajuste do optical flow por qualidade (Rápida, Boa, Melhor, Neural).
/// `AUREA_FLOW_ABLATE` (só diagnóstico: testes de qualidade) desliga partes
/// para medir cada uma: 1 deformação antiga, 2 sem guia de cor, 4 sem DIS
/// (Lucas-Kanade), 8 sem contexto no tempo, 16 uma hipótese só, 32 subida sem
/// guia, 64 sem regularizar o nível base, 128 liga a busca em dois níveis,
/// 256 base antiga (Melhor = 576), 512 DIS em todas, 1024 liga o contexto no
/// tempo. 1+2+4+16+32+64+256 = 375 reproduz o algoritmo de antes da 1.0.2.
struct FlowTuning {
    bool dis = false;
    f32 stride = 4.0f;
    u32 patchIters = 8;
    u32 varIters = 5;
    f32 varAlpha = 0.003f;
    f32 varGamma = 1.0f;
    f32 baseOverride = 0.0f;      ///< só para medir (AUREA_FLOW_TUNE)
    f32 temporalWeight = 0.25f;   ///< peso máximo da previsão do par anterior
    // Contexto no tempo: medido sem ganho na média (ajuda o HUD de jogo,
    // atrapalha braço com oclusão) e deixa o quadro depender da ordem em que
    // os pares foram calculados — desligado; 1024 em AUREA_FLOW_ABLATE liga.
    // Busca em dois níveis: medida, perdeu para a busca num nível só (o
    // segundo nível, mais fino, troca o vetor certo por outro de bloco
    // parecido em textura que se repete) — desligada; 128 liga.
    bool guide = true, level0Smooth = true, twoSearch = false, temporal = false, softRefine = true, hyp2 = true;
    bool legacyWarp = false, legacyBase = false;
};

FlowTuning flow_tuning(u8 quality) noexcept {
    FlowTuning t;
    // DIS em todas as qualidades (medido em tests/test_flow_live_action.cpp:
    // ganha do Lucas-Kanade em braço, oclusão, borrão e HUD de jogo). A
    // qualidade muda a densidade dos blocos e as iterações, não a base: com
    // blocos de 8 px, base maior que ~400 px no lado maior perdeu nas cenas
    // de filmagem real (ruído de sensor, 4:2:0 e borrão de obturador).
    t.dis = true;
    if (quality == 0) {
        t.stride = 4.0f;
        t.patchIters = 6;
        t.varIters = 3;
    } else if (quality == 1) {
        t.stride = 3.0f;
        t.patchIters = 8;
        t.varIters = 5;
    } else {
        t.stride = 3.0f;
        t.patchIters = 12;
        t.varIters = 8;
    }
    u32 off = 0;
    if (const char* e = std::getenv("AUREA_FLOW_ABLATE")) off = static_cast<u32>(std::strtoul(e, nullptr, 0));
    if (off & 1u) t.legacyWarp = true;
    if (off & 2u) t.guide = false;
    if (off & 4u) t.dis = false;
    if (off & 8u) t.temporal = false;
    if (off & 16u) t.hyp2 = false;
    if (off & 32u) t.softRefine = false;
    if (off & 64u) t.level0Smooth = false;
    if (off & 128u) t.twoSearch = true;
    if (off & 256u) t.legacyBase = true;
    if (off & 512u) t.dis = true;
    if (off & 1024u) t.temporal = true;
    // Ajuste fino só para medir (testes): "passo:iterações:var:α:γ:base:λtempo".
    if (const char* e = std::getenv("AUREA_FLOW_TUNE")) {
        f32 v[7] = {t.stride, static_cast<f32>(t.patchIters), static_cast<f32>(t.varIters), t.varAlpha, t.varGamma, 0.0f, t.temporalWeight};
        const char* c = e;
        for (int i = 0; i < 7 && c && *c; ++i) {
            char* end = nullptr;
            const f32 x = std::strtof(c, &end);
            if (end != c) v[i] = x;
            const char* colon = std::strchr(c, ':');
            c = colon ? colon + 1 : nullptr;
        }
        t.stride = std::max(2.0f, v[0]);
        t.patchIters = static_cast<u32>(std::max(0.0f, v[1]));
        t.varIters = static_cast<u32>(std::max(0.0f, v[2]));
        t.varAlpha = v[3];
        t.varGamma = v[4];
        t.baseOverride = v[5];
        t.temporalWeight = v[6];
    }
    return t;
}

/// 1.2.4 (item 9 do Discord: retime e motion blur pesados e "estranhos").
/// `AUREA_FLOW_124_OFF` volta às regras da 1.2.3 — só para medir antes/depois.
bool flow_124_on() noexcept { return std::getenv("AUREA_FLOW_124_OFF") == nullptr; }
/// Só medida (tests/FlowCost124Gpu.inl): o render_offscreen da prévia segue as
/// regras da reprodução (qualidade, base e deformação de quem está tocando).
bool flow_measure_as_playing() noexcept { return std::getenv("AUREA_FLOW_AS_PLAYING") != nullptr; }
/// 1.2.4 (aprovado pelo dono em 20/12): o desfoque vetorial em meia resolução
/// só na prévia TOCANDO. `AUREA_FLOW_HALF_BLUR_OFF` desliga (só para medir).
bool flow_half_blur(bool exportFrame, bool playing) noexcept {
    return !exportFrame && (playing || flow_measure_as_playing()) && flow_124_on()
        && std::getenv("AUREA_FLOW_HALF_BLUR_OFF") == nullptr;
}

bool flow_has_wide_gap(i64 first, i64 second) noexcept {
    return first >= 0 && second >= 0 && std::max(first, second) - std::min(first, second) > 45'000;
}

/// O quadro intermediário pelo fluxo (flow_warp.frag): duas hipóteses por lado
/// ou uma trajetória comum em intervalos mais longos. `bias` controla a mistura.
/// flow_warp.frag `ctl.w`: 0 = o algoritmo com hipóteses e confiança; ≥ 100 =
/// deformação pura com a média adaptativa dos vetores de raio w − 100 (px do
/// nível base). Medido no anime (build/reference/.../anime): raio 4 tira os
/// "cacos" de um corpo que salta sem borrar o fundo parado; 16 já borra.
/// `AUREA_FLOW_PURE` força o valor, só para medir.
f32 flow_pure(const FlowControls& ctl) noexcept {
    static const f32 forced = [] {
        const char* e = std::getenv("AUREA_FLOW_PURE");
        return e && *e ? std::strtof(e, nullptr) : -1.0f;
    }();
    constexpr f32 kPureRadius = 4.0f;
    // 1.2.4: com a média num passe só (flow_interpolate), a prévia tocando
    // custa o mesmo com ou sem ela — volta o raio aprovado (sem "cacos" ao tocar).
    const bool draft = ctl.draft && !flow_124_on();
    return forced >= 0.0f ? forced : (ctl.pure ? 100.0f + (draft ? 0.0f : kPureRadius) : 0.0f);
}

bool flow_interpolate(EffectBuildContext& ctx, PassStage stage, FGTexture target, FGTexture a, FGTexture b, FGTexture flow,
                      u32 baseW, u32 baseH, u32 w, u32 h, f32 t, f32 bias, const FlowTuning& tune,
                      bool wideSourceGap = false, const FlowControls& ctl = {}) noexcept {
    const bool coherent = wideSourceGap && !tune.legacyWarp;
    FGTexture tile[2]{flow, flow};
    const f32 pure = flow_pure(ctl);
    // 1.2.4: deformação pura com média — a média sai num passe na grade do
    // campo (flow_warp.frag, image.w = 3) e a deformação lê a média pronta
    // (ctl.w ≥ 300) no lugar dos blocos, que ela não usa.
    const bool pureWarp = pure >= 100.0f && !tune.legacyWarp && flow_124_on();
    const bool presmooth = pureWarp && pure > 100.0f;
    f32 ctlW = pure;
    if (presmooth) {
        const TextureDesc fdesc = ctx.graph().desc(flow);
        const FGTexture smoothed = ctx.texture("flow-media", std::max(1u, fdesc.width), std::max(1u, fdesc.height));
        struct { Vec4 blend; Vec4 image; Vec4 ctl; } sp{
            Vec4{0.0f, 1.0f / static_cast<f32>(baseW), 1.0f / static_cast<f32>(baseH), 0.0f},
            Vec4{1.0f / static_cast<f32>(std::max(1u, fdesc.width)), 1.0f / static_cast<f32>(std::max(1u, fdesc.height)), 1.0f, 3.0f},
            Vec4{0.0f, std::max(0.0f, ctl.reach), 0.0f, pure}};
        const PassTexture st[5] = {PassTexture{a}, PassTexture{b}, PassTexture{flow}, PassTexture{flow}, PassTexture{flow}};
        if (ctx.fullscreen_pass("flow-media", stage, smoothed, ShaderId::video_flow_warp_frag, st, 5, &sp, sizeof(sp)) == kInvalidIndex)
            return false;
        tile[0] = smoothed;
        ctlW = 300.0f;
    }
    if (tune.hyp2 && !tune.legacyWarp && !coherent && !pureWarp) {
        constexpr u32 kTile = 8;
        const u32 tileW = std::max(1u, baseW / kTile), tileH = std::max(1u, baseH / kTile);
        for (u32 dir = 0; dir < 2; ++dir) {
            const FGTexture coarse = ctx.texture("flow-blocos-quadro", tileW, tileH);
            struct { Vec4 grid; Vec4 scale; } tp{Vec4{1.0f / static_cast<f32>(tileW), 1.0f / static_cast<f32>(tileH), 8.0f, 0},
                                                 Vec4{1.0f, 4096.0f, static_cast<f32>(dir), 0}};
            if (ctx.fullscreen_pass("flow-blocos-quadro", stage, coarse, ShaderId::video_flow_tile_frag, {PassTexture{flow}}, &tp, sizeof(tp))
                == kInvalidIndex)
                return false;
            tile[dir] = ctx.texture("flow-vizinhos-quadro", tileW, tileH);
            struct { Vec4 grid; Vec4 scale; } np{Vec4{3.0f / static_cast<f32>(tileW), 3.0f / static_cast<f32>(tileH), 3.0f, 0},
                                                 Vec4{1.0f, 4096.0f, 0, 0}};
            if (ctx.fullscreen_pass("flow-vizinhos-quadro", stage, tile[dir], ShaderId::video_flow_tile_frag,
                                    {PassTexture{coarse, {}, CommonSampler::NearestClamp}}, &np, sizeof(np)) == kInvalidIndex)
                return false;
        }
    }
    struct { Vec4 blend; Vec4 image; Vec4 ctl; } wp{
        Vec4{t, 1.0f / static_cast<f32>(baseW), 1.0f / static_cast<f32>(baseH), std::clamp(bias, 0.0f, 1.0f)},
        Vec4{1.0f / static_cast<f32>(std::max(w, 1u)), 1.0f / static_cast<f32>(std::max(h, 1u)),
             tune.hyp2 ? 2.0f : 1.0f, tune.legacyWarp ? 0.0f : (coherent ? 2.0f : 1.0f)},
        Vec4{static_cast<f32>(std::min<u8>(ctl.interp, 2)), std::max(0.0f, ctl.reach), ctl.smart ? 1.0f : 0.0f, ctlW}};
    // A média (1.2.4) é lida no meio do texel, como o campo: bilinear.
    const PassTexture wt[5] = {PassTexture{a}, PassTexture{b}, PassTexture{flow},
                               PassTexture{tile[0], {}, presmooth ? CommonSampler::LinearClamp : CommonSampler::NearestClamp},
                               PassTexture{tile[1], {}, CommonSampler::NearestClamp}};
    return ctx.fullscreen_pass("flow-deforma", stage, target, ShaderId::video_flow_warp_frag, wt, 5, &wp, sizeof(wp)) != kInvalidIndex;
}

// Twixtor/RSMB: acha o maior vetor de cada bloco e da vizinhança (dois passes
// minúsculos) e borra por rastro. Devolve false se algum passe não gravou.
// 1.2.0: `amount` negativo tira desfoque; `reach` (Sensibilidade, px do nível
// base; 0 = o máximo) limita o rastro; `backward` = o quadro mostrado é o B do
// par (Rastrear › Quadro anterior) e o campo lido é o BA.
bool flow_vector_blur(EffectBuildContext& ctx, PassStage stage, FGTexture target, FGTexture image, FGTexture flow, u32 baseW, u32 baseH,
                      f32 amount, u32 samples, f32 time, f32 reach = 32.0f, bool backward = false, bool half = false) noexcept {
    // Rastro máximo: alcançado pela vizinhança 3×3 de um bloco (1,5 bloco para
    // cada lado). Além de 32 px o bloco cresce para a vizinhança alcançar.
    const f32 kMaxLength = reach > 0.0f ? std::clamp(reach, 0.5f, 48.0f) : 48.0f;
    const u32 kTile = kMaxLength > 32.0f ? 24u : 16u;   // px do nível base por bloco
    constexpr f32 kDeadZone = 0.12f;      // abaixo disto o vetor é ruído do fluxo
    const f32 magnitude = std::fabs(amount);
    const u32 tileW = std::max(1u, baseW / kTile), tileH = std::max(1u, baseH / kTile);
    const FGTexture tiles = ctx.texture("flow-blocos", tileW, tileH);
    const FGTexture nearby = ctx.texture("flow-vizinhos", tileW, tileH);
    struct { Vec4 grid; Vec4 scale; } tp{Vec4{1.0f / static_cast<f32>(tileW), 1.0f / static_cast<f32>(tileH), 8.0f, 0},
                                         Vec4{magnitude, kMaxLength, backward ? 1.0f : 0.0f, 0}};
    if (ctx.fullscreen_pass("flow-blocos", stage, tiles, ShaderId::video_flow_tile_frag, {PassTexture{flow}}, &tp, sizeof(tp)) == kInvalidIndex)
        return false;
    struct { Vec4 grid; Vec4 scale; } np{Vec4{3.0f / static_cast<f32>(tileW), 3.0f / static_cast<f32>(tileH), 3.0f, 0},
                                         Vec4{1.0f, kMaxLength, 0, 0}};
    if (ctx.fullscreen_pass("flow-vizinhos", stage, nearby, ShaderId::video_flow_tile_frag,
                            {PassTexture{tiles, {}, CommonSampler::NearestClamp}}, &np, sizeof(np)) == kInvalidIndex)
        return false;
    struct { Vec4 blur; Vec4 limits; Vec4 extra; } vp{Vec4{amount, 1.0f / static_cast<f32>(baseW), 1.0f / static_cast<f32>(baseH),
                                                           static_cast<f32>(std::clamp<u32>(samples, 8u, 64u))},
                                                      Vec4{kMaxLength, kDeadZone, time, backward ? 1.0f : 0.0f}, Vec4{0, 0, 0, 0}};
    // 1.2.4 (prévia TOCANDO, aprovado pelo dono em 20/12): o desfoque em meia
    // resolução e um passe que monta o quadro inteiro (flow_vblur.frag,
    // extra.x = 1). Negativo (tira desfoque) fica sempre inteiro. A prévia
    // parada e o export continuam no passe único de sempre.
    const TextureDesc td = ctx.graph().desc(target);
    if (half && amount > 0.0f && td.width >= 64 && td.height >= 64) {
        const FGTexture halfTex = ctx.texture("desfoque-vetorial-meio", (td.width + 1) / 2, (td.height + 1) / 2);
        if (ctx.fullscreen_pass("desfoque-vetorial-meio", stage, halfTex, ShaderId::video_flow_vblur_frag,
                                {PassTexture{image}, PassTexture{flow}, PassTexture{nearby, {}, CommonSampler::NearestClamp},
                                 PassTexture{image}}, &vp, sizeof(vp)) == kInvalidIndex)
            return false;
        vp.extra = Vec4{1.0f, 1.0f / static_cast<f32>(td.width), 1.0f / static_cast<f32>(td.height), 0.0f};
        return ctx.fullscreen_pass("desfoque-vetorial-monta", stage, target, ShaderId::video_flow_vblur_frag,
                                   {PassTexture{image}, PassTexture{flow}, PassTexture{nearby, {}, CommonSampler::NearestClamp},
                                    PassTexture{halfTex}}, &vp, sizeof(vp)) != kInvalidIndex;
    }
    return ctx.fullscreen_pass("desfoque-vetorial", stage, target, ShaderId::video_flow_vblur_frag,
                               {PassTexture{image}, PassTexture{flow}, PassTexture{nearby, {}, CommonSampler::NearestClamp},
                                PassTexture{image}}, &vp, sizeof(vp)) != kInvalidIndex;
}

VideoFlowFx video_flow_fx(const Layer& l, f64 timelineTime, f64 compShutter, f64 compFps = 0.0) noexcept {
    VideoFlowFx fx;
    fx.srcTimeline = timelineTime;
    fx.frameBlend = l.frameBlend;
    fx.vectorAmount = l.vectorBlur;
    fx.shutter = compShutter;
    const EffectTypeId retimeType = effect_type_id(effect_keys::kOpticalRetime);
    const EffectTypeId blurType = effect_type_id(effect_keys::kVectorMotionBlur);
    const EffectTypeId hyperType = effect_type_id(hyper::effect_keys::kHyperMotion);
    // 1.2.0 — Qualidade do rastreio do Retime óptico → qualidade interna do
    // fluxo e base da pirâmide (lado maior, px). Médio/Alto/Melhor/Neural são
    // os Rápida/Boa/Melhor/Neural de antes (projeto antigo converte igual);
    // Rascunho é o mais leve (base 192). Com o DIS, base 576/768 foi medida
    // e perdeu em filmagem real (ver flow_tuning): Melhor fica em 384 com
    // blocos mais densos e mais iterações.
    static constexpr u8 kRetimeQ[6] = {0, 0, 0, 1, 2, 3};
    static constexpr f32 kRetimeBase[6] = {0.0f, 192.0f, 256.0f, 384.0f, 384.0f, 384.0f};
    // Motion Blur por vetores: Rascunho / Normal / Alta (= Rápida/Boa/Melhor de antes).
    static constexpr f32 kBlurBase[3] = {256.0f, 384.0f, 384.0f};
    const f64 local = timelineTime - static_cast<f64>(l.start.value) + static_cast<f64>(l.offset.value);
    auto param = [&](const EffectInstance& e, u32 i, f32 fallback, bool stepped) {
        return flow_fx_param(l, e, i, local, fallback, stepped);
    };
    auto choice = [&](const EffectInstance& e, u32 i, i32 fallback, i32 last) {
        return std::clamp(static_cast<i32>(std::lround(param(e, i, static_cast<f32>(fallback), true))), 0, last);
    };
    for (const EffectInstance& e : l.effects) {
        if (!e.enabled) continue;
        if (e.type == hyperType && !fx.retime) {
            // Hyper Motion: o mesmo caminho do Retime óptico (instante da fonte,
            // quadros duplicados, direção do decoder), com os vetores de bloco
            // do Hyper no lugar do optical flow (frameBlend 3).
            fx.retime = &e;
            fx.srcTimeline = flow_retime_timeline(l, e, timelineTime);
            fx.rate = 1.0 / hyper_motion_slow(l, e, local);
            fx.frameBlend = 3;
            fx.replaceDuplicates = param(e, 1, 1.0f, true) >= 0.5f;
            fx.duplicateSensitivity = 10.0f;
            continue;
        }
        if (e.type == retimeType && !fx.retime) {
            using namespace retime_param;
            // Exibir › Fonte: o clipe sem retime (onde se marcam os trechos).
            if (param(e, kDisplay, 0.0f, true) >= 0.5f) continue;
            fx.retime = &e;
            fx.srcTimeline = flow_retime_timeline(l, e, timelineTime, compFps);
            const bool byFrame = param(e, kMode, 0.0f, true) >= 0.5f;
            fx.rate = byFrame ? 1.0 : std::clamp(std::fabs(static_cast<f64>(param(e, kSpeed, 50.0f, false))), 1.0, 10000.0) / 100.0;
            const f32 sensitivity = param(e, kSensitivity, 70.0f, false);
            // Sensibilidade 0 = nenhum pixel anda: o mesmo que sem vetores (a
            // mistura comum), como o retime de referência medido no host OFX.
            const i32 tracking = sensitivity < 0.5f ? 0 : choice(e, kTracking, 4, 5);
            const i32 interp = choice(e, kInterp, 1, 2);
            // Sem vetores: Mais próximo repete o quadro; Mistura e Ponderada dissolvem.
            fx.frameBlend = tracking == 0 ? static_cast<u8>(interp == 0 ? 0 : 1) : u8{2};
            if (tracking > 0) {
                fx.flowQuality = kRetimeQ[tracking];
                fx.flowBase = kRetimeBase[tracking];
            }
            const bool forward = param(e, kWarping, 0.0f, true) >= 0.5f;
            // Inverso (o padrão dos plugins de retime): deformação pura — os dois
            // quadros sempre deformados pelos vetores, sem dissolver no lugar
            // (o fantasma que o dono viu no anime). Direto: o algoritmo com
            // hipóteses e oclusão, confiando nos vetores, com a mistura inteligente.
            fx.flowBias = forward ? 1.0f : 0.5f;
            fx.ctl.pure = !forward && tracking > 0;
            // Lista do efeito: 0 Mais próximo, 1 Mistura, 2 Ponderada; no shader
            // (FlowControls::interp): 0 mistura, 1 mais próximo, 2 ponderada.
            static constexpr u8 kInterpMode[3] = {1, 0, 2};
            fx.ctl.interp = tracking == 0 ? u8{0} : kInterpMode[interp];
            fx.ctl.smart = forward || param(e, kSmart, 0.0f, true) >= 0.5f;
            fx.ctl.reach = flow_reach(sensitivity);
            fx.ctl.prep = static_cast<u8>(choice(e, kPrep, 0, 2));
            fx.ctl.rgba = param(e, kRgba, 0.0f, true) >= 0.5f;
            fx.blurCompensation = std::clamp(param(e, kBlurComp, 0.0f, false), 0.0f, 4.0f);
            if (fx.blurCompensation > 1e-4f && std::fabs(fx.rate - 1.0) > 1e-3) {
                // O obturador cobre `comp` de um quadro de saída; o retime já
                // traz o desfoque de 1× da fonte — acrescenta (ou tira) o resto.
                fx.vectorAmount = static_cast<f32>(std::clamp((fx.rate - 1.0) / fx.rate, -4.0, 4.0));
                fx.shutter = fx.blurCompensation;
            }
            fx.replaceDuplicates = param(e, kDuplicates, 0.0f, true) >= 0.5f;
            fx.duplicateSensitivity = std::clamp(param(e, kDuplicateSensitivity, 10.0f, true), 0.0f, 100.0f);
            // Trechos marcados: a marca de cada quadro da fonte em volta da
            // posição mostrada (as marcas se animam com Exibir › Fonte, onde o
            // instante local É o quadro da fonte).
            const f64 srcLocal = fx.srcTimeline - static_cast<f64>(l.start.value) + static_cast<f64>(l.offset.value);
            const f64 f0 = std::floor(srcLocal + 1e-6);
            fx.markA = static_cast<u8>(std::clamp(static_cast<i32>(std::lround(flow_fx_param(l, e, kMarks, f0, 0.0f, true))), 0, 4));
            fx.markB = static_cast<u8>(std::clamp(static_cast<i32>(std::lround(flow_fx_param(l, e, kMarks, f0 + 1.0, 0.0f, true))), 0, 4));
            if (fx.markA != fx.markB) fx.frameBlend = 0;             // corte: nunca mistura dois trechos
            else if (fx.markA == 3) fx.frameBlend = 0;               // sem vetores, o mais próximo
            else if (fx.markA == 4) fx.frameBlend = 1;               // sem vetores, mistura
        } else if (e.type == blurType) {
            using namespace vblur_param;
            if (param(e, kDisplay, 0.0f, true) >= 0.5f) continue;   // Fonte sem desfoque
            const f32 amount = std::clamp(param(e, kAmount, 0.5f, false), -1.0f, 4.0f);
            if (std::fabs(amount) < 1e-4f) continue;
            // Sensibilidade 0 = nenhum pixel anda: a fonte sem desfoque (o
            // desfoque de referência medido no host OFX devolve a fonte exata).
            if (!fx.retime && param(e, kSensitivity, 70.0f, false) < 0.5f) continue;
            // Quantidade = fração do quadro que o obturador cobre (0,5 = 180°);
            // negativa tira desfoque (o sinal vai junto até o shader).
            fx.vectorAmount = amount < 0.0f ? -1.0f : 1.0f;
            fx.shutter = std::fabs(amount);
            fx.blurCompensation = 0.0f;
            fx.trackPrevious = !fx.retime && param(e, kTrack, 0.0f, true) < 0.5f;
            if (!fx.retime) {
                fx.ctl.reach = flow_reach(param(e, kSensitivity, 70.0f, false));
                fx.ctl.prep = param(e, kPrep, 0.0f, true) >= 0.5f ? u8{2} : u8{0};
                fx.ctl.rgba = param(e, kRgba, 0.0f, true) >= 0.5f;
            }
            if (fx.flowBase <= 0.0f) {
                fx.flowQuality = static_cast<u8>(choice(e, kQuality, 1, 2));
                fx.flowBase = kBlurBase[fx.flowQuality];
            }
        }
    }
    return fx;
}

/// O corte dos contornos da camada vetorial no instante (Progresso do
/// desenho): o primeiro efeito ligado que age na geometria
/// (`Effect::edits_vector_geometry`) manda. A regra mora no efeito e em
/// vector::build_mesh; aqui só se avaliam os valores dele, como no plano.
vector::DrawProgress vector_draw_progress(const Layer& l, const EffectRegistry* registry, f64 local,
                                          u32 endEffect = kInvalidIndex) noexcept {
    vector::DrawProgress none;
    if (!registry) return none;
    std::vector<ParamValue> values;
    // Copiar fundo: só os efeitos antes dele cortam a malha (a janela).
    const u32 end = std::min<u32>(endEffect, static_cast<u32>(l.effects.size()));
    for (u32 i = 0; i < end; ++i) {
        const EffectInstance& inst = l.effects[i];
        if (!inst.enabled) continue;
        const Effect* fx = registry->find(inst.type);
        if (!fx || !fx->edits_vector_geometry()) continue;
        const ParameterRegistry* params = registry->params(inst.type);
        if (!params) continue;
        values.clear();
        for (u32 p = 0; p < params->count(); ++p) values.push_back(evaluate_param_f(l.tracks, inst, p, params->at(p), local));
        EffectEval e;
        e.effect = fx;
        e.instance = &inst;
        e.values = values.data();
        e.count = params->count();
        e.effectIndex = i;
        e.localTime = FrameIndex{static_cast<i64>(std::floor(local))};
        e.fractionalTime = local;
        e.layer = &l;
        vector::DrawProgress out;
        if (fx->vector_progress(e, out)) return out;
    }
    return none;
}

// =============================================================================
// CAMADA DE AJUSTE COM EFEITO DE TEMPO (0.1.8 BETA 2). Numa camada comum os
// efeitos de tempo pedem a FONTE noutro instante ao decoder; numa camada de
// ajuste a fonte é a composição abaixo, e o passado dela só existe
// renderizando-a de novo naquele instante. Aqui só se leem os parâmetros (a
// mesma conta do caminho da camada comum); o prepare pede os fundos.
// =============================================================================
struct AdjustTimeTypes { EffectTypeId echo, rgb, motionDetect, datamosh, wide = 0; };

struct AdjustTimeAsk {
    f64 shown = 0.0;          ///< instante da composição mostrado no lugar do atual
    bool replaced = false;
    u8 frameBlend = 0;        ///< 0 repete, 1 mistura, 2 movimento
    f32 flowBase = 0.0f;
    u8 flowQuality = 1;
    f32 flowBias = 0.5f;
    f32 vector = 0.0f;        ///< Motion Blur por vetores (quantidade; negativa tira desfoque)
    FlowControls flowCtl{};
    f64 travel = 0.0;         ///< quadros do fundo que o obturador cobre
    bool rgb = false;
    f64 rgbAt[3]{};
    i64 historyDelay = 0;
    struct Echo { f64 at; f32 weight; Vec3 mask; };
    std::vector<Echo> echo;
    std::vector<RenderLayer::TemporalSample> slices;
    bool bare = false;        ///< efeito que lê o alfa: a pilha sem a cor de fundo
    std::vector<i32> neighbors;   ///< Aprimorar: a composição abaixo em t ± k
    [[nodiscard]] bool any() const noexcept {
        return replaced || rgb || historyDelay > 0 || !echo.empty() || bare || vector != 0.0f || frameBlend > 0
            || !neighbors.empty() || !slices.empty();
    }
};

/// Vizinhos pedidos pelos efeitos ativos, com orçamento compartilhado entre a
/// prévia e a exportação e sem decodificar duas vezes o mesmo instante.
void temporal_neighbor_offsets(const Layer& l, const EffectRegistry& registry, f64 localTime, f64 fps,
                               std::vector<i32>& out, u32 firstEffect = 0, u32 endEffect = kInvalidIndex,
                               bool playing = false) {
    out.clear();
    // Copiar fundo: a janela olha os efeitos antes dele; o fundo, os de depois.
    const u32 end = std::min<u32>(endEffect, static_cast<u32>(l.effects.size()));
    for (u32 k = firstEffect; k < end; ++k) {
        const EffectInstance& inst = l.effects[k];
        if (!inst.enabled) continue;
        const Effect* fx = registry.find(inst.type);
        if (!fx || !fx->wants_neighbors() || (playing && !fx->neighbors_in_playback())) continue;
        const ParameterRegistry* specs = registry.params(inst.type);
        if (!specs) continue;
        std::vector<ParamValue> values;
        values.reserve(specs->count());
        for (u32 p = 0; p < specs->count(); ++p)
            values.push_back(evaluate_param_f(l.tracks, inst, p, specs->at(p), localTime));
        EffectEval evaluation;
        evaluation.effect = fx; evaluation.instance = &inst; evaluation.layer = &l;
        evaluation.values = values.data(); evaluation.count = specs->count();
        evaluation.localTime = FrameIndex{static_cast<i64>(std::floor(localTime))};
        evaluation.fractionalTime = localTime;
        evaluation.framesPerSecond = fps;
        i32 offsets[kMaxTemporalNeighbors]{};
        const u32 n = std::min<u32>(fx->temporal_neighbors(evaluation, offsets), kMaxTemporalNeighbors);
        for (u32 sample = 0; sample < n; ++sample) {
            const i32 offset = offsets[sample];
            if (offset == 0 || offset < -kMaxTemporalNeighborOffset || offset > kMaxTemporalNeighborOffset) continue;
            if (std::find(out.begin(), out.end(), offset) != out.end()) continue;
            out.push_back(offset);
            if (out.size() == kMaxTemporalNeighbors) return;
        }
    }
}

/// Efeitos que leem o ALFA da camada (desenham fora dela ou no transparente):
/// numa camada de ajuste de tudo abaixo eles veem a pilha SEM a cor de fundo
/// (como no After Effects, onde o fundo da composição não é pixel de camada).
bool adjust_reads_alpha(EffectTypeId t) noexcept {
    static const EffectTypeId kTypes[] = {
        effect_type_id(effect_keys::kDropShadow), effect_type_id(effect_keys::kBorder),
        effect_type_id(effect_keys::kShadowStudio3), effect_type_id("aurea.key.solid_matte"),
        effect_type_id("aurea.stylize.stroke"), effect_type_id("aurea.stylize.stroke_outline"),
        effect_type_id("aurea.stylize.bevel_alpha"), effect_type_id("aurea.key.matte_choker"),
        effect_type_id("aurea.key.matte_refine"),
        // As sombras que o catálogo oferece hoje no lugar das de cima.
        effect_type_id("aurea.stylize.drop_shadow_reference"), effect_type_id("aurea.stylize.radial_shadow_reference"),
        effect_type_id("aurea.light.drop_shadow"),
    };
    return std::find(std::begin(kTypes), std::end(kTypes), t) != std::end(kTypes);
}

AdjustTimeAsk adjust_time_ask(const Layer& l, const EffectRegistry& registry, const EffectPlan& plan, FrameIndex time,
                              FrameIndex layerTime, f64 fps, f64 compShutter, bool allBelow, AdjustTimeTypes types,
                              u32 firstEffect = 0) {
    AdjustTimeAsk ask;
    const FrameIndex local = l.local_time(layerTime);
    // COPIAR FUNDO: o fundo só vê os efeitos depois do Copiar fundo (os de
    // antes moldam a janela). Numa camada de ajuste, todos.
    const std::span<const EffectInstance> effects(l.effects.data() + std::min<usize>(firstEffect, l.effects.size()),
                                                  l.effects.size() - std::min<usize>(firstEffect, l.effects.size()));
    // Posterizar tempo / Low FPS: o prepare já travou `layerTime`.
    ask.shown = static_cast<f64>(layerTime.value);
    ask.replaced = layerTime != time;
    const EffectTypeId sliceType = effect_type_id(effect_keys::kTimeSlice);
    for (const EffectInstance& instance : effects) {
        if (!instance.enabled || instance.type != sliceType) continue;
        const ParameterRegistry* specs = registry.params(sliceType);
        if (!specs || specs->count() < 4) break;
        const f32 direction = evaluate_param(l.tracks, instance, 0, specs->at(0), local).v[0];
        const i32 count = std::clamp(evaluate_param(l.tracks, instance, 1, specs->at(1), local).as_int(), 1, 32);
        const f32 offset = evaluate_param(l.tracks, instance, 2, specs->at(2), local).v[0];
        const bool interpolate = evaluate_param(l.tracks, instance, 3, specs->at(3), local).as_bool();
        const f32 angle = (std::isfinite(direction) ? direction : 90.f) * kDeg2Rad;
        const f64 base = ask.shown + (std::isfinite(offset) ? offset : 0.f);
        for (i32 index = 0; index < count; ++index) {
            const f64 at = base + (count > 1 ? -.5 * count + static_cast<f64>(index) * count / (count - 1) : 0.0);
            const f64 lower = std::floor(at), fraction = at - lower;
            RenderLayer::TemporalSample sample;
            sample.slice = Vec4{std::cos(angle), std::sin(angle), static_cast<f32>(index), static_cast<f32>(count)};
            sample.time = std::floor(at + .5);
            sample.weight = 1.f;
            if (interpolate && fraction > .001 && fraction < .999) {
                sample.time = lower;
                sample.weight = static_cast<f32>(1.0 - fraction);
                ask.slices.push_back(sample);
                sample.time = lower + 1.0;
                sample.weight = static_cast<f32>(fraction);
            }
            ask.slices.push_back(sample);
        }
        break;
    }
    // Remapear tempo: a curva da camada diz que quadro da "fonte" (a
    // composição abaixo, com o quadro 0 na entrada da camada) toca agora.
    const EffectTypeId remapType = effect_type_id(effect_keys::kTimeRemap);
    const bool remap = l.timeRemapEnabled && !l.timeRemap.keys.empty()
        && std::any_of(effects.begin(), effects.end(), [&](const EffectInstance& e) { return e.enabled && e.type == remapType; });
    const EffectTypeId retimeType = effect_type_id(effect_keys::kOpticalRetime);
    const EffectTypeId flowBlurType = effect_type_id(effect_keys::kVectorMotionBlur);
    const EffectTypeId hyperMotionType = effect_type_id(hyper::effect_keys::kHyperMotion);
    const bool flowFx = std::any_of(effects.begin(), effects.end(), [&](const EffectInstance& e) {
        return e.enabled && (e.type == retimeType || e.type == flowBlurType || e.type == hyperMotionType);
    });
    const VideoFlowFx flow = flowFx ? video_flow_fx(l, ask.shown, compShutter, fps) : VideoFlowFx{};
    auto shown_at = [&](f64 timeline) {
        f64 t = flow.retime ? flow_retime_timeline(l, *flow.retime, timeline, fps) : timeline;
        if (remap) t = static_cast<f64>(l.start.value - l.offset.value) + l.source_frame_f(t);
        return t;
    };
    if (remap || flow.retime) {
        ask.shown = shown_at(static_cast<f64>(layerTime.value));
        ask.replaced = true;
    }
    if (flowFx) {
        ask.frameBlend = flow.retime ? flow.frameBlend : 0;
        ask.flowBase = flow.flowBase;
        ask.flowQuality = flow.flowQuality;
        ask.flowBias = flow.flowBias;
        ask.flowCtl = flow.ctl;
        if (flow.vectorAmount != 0.0f) {
            const f64 h = flow.shutter * 0.5, t0 = static_cast<f64>(layerTime.value);
            const f64 c = shown_at(t0);
            ask.travel = std::fabs(c - shown_at(t0 - h)) + std::fabs(shown_at(t0 + h) - c);
            ask.vector = flow.vectorAmount;
        }
    }
    // RGB no tempo: cada canal de um instante (o mesmo do caminho comum).
    if (types.rgb) {
        if (const ParameterRegistry* rp = registry.params(types.rgb); rp && rp->count() >= 6) {
            for (const EffectInstance& inst : effects) {
                if (!inst.enabled || inst.type != types.rgb) continue;
                const bool seconds = evaluate_param(l.tracks, inst, 3, rp->at(3), local).as_enum() == 1;
                const f32 amount = std::clamp(evaluate_param(l.tracks, inst, 4, rp->at(4), local).v[0] / 100.0f, 0.0f, 1.0f);
                const f64 unit = seconds ? fps : 1.0;
                if (amount >= 0.01f) {
                    ask.rgb = true;
                    for (u32 c = 0; c < 3; ++c)
                        ask.rgbAt[c] = static_cast<f64>(time.value)
                            + static_cast<f64>(evaluate_param(l.tracks, inst, c, rp->at(c), local).v[0]) * unit * amount;
                }
                break;
            }
        }
    }
    // O passado: Detectar movimento, Datamosh e quem pede `history_delay_frames`.
    const ParameterRegistry* mp = types.motionDetect ? registry.params(types.motionDetect) : nullptr;
    const ParameterRegistry* dp = types.datamosh ? registry.params(types.datamosh) : nullptr;
    const u32 holdIndex = dp ? dp->find("hold_frames") : kInvalidIndex;
    for (const EffectInstance& inst : effects) {
        if (!inst.enabled) continue;
        if (types.datamosh && inst.type == types.datamosh && dp && holdIndex < dp->count()) {
            const f32 q = evaluate_param(l.tracks, inst, holdIndex, dp->at(holdIndex), local).v[0];
            const i64 hold = std::isfinite(q) ? std::clamp<i64>(std::llround(q), 1, kDatamoshMaxHold) : 12;
            ask.historyDelay = ((local.value % hold) + hold) % hold + 1;
            break;
        }
        if (inst.type == types.motionDetect && mp && mp->count() >= 1) {
            const f32 d = evaluate_param(l.tracks, inst, 0, mp->at(0), local).v[0];
            ask.historyDelay = std::isfinite(d) ? std::clamp<i64>(std::llround(d), 1, kMotionDetectMaxDelay) : 1;
            break;
        }
        const Effect* fx = registry.find(inst.type);
        const ParameterRegistry* specs = fx && fx->wants_history() ? registry.params(inst.type) : nullptr;
        if (!specs) continue;
        std::vector<ParamValue> values;
        values.reserve(specs->count());
        for (u32 p = 0; p < specs->count(); ++p) values.push_back(evaluate_param(l.tracks, inst, p, specs->at(p), local));
        EffectEval evaluation;
        evaluation.effect = fx; evaluation.instance = &inst; evaluation.layer = &l;
        evaluation.values = values.data(); evaluation.count = specs->count();
        evaluation.localTime = local; evaluation.framesPerSecond = fps;
        const f64 delay = fx->history_delay_frames(evaluation);
        if (std::isfinite(delay) && delay >= 1.0) {
            ask.historyDelay = std::clamp<i64>(static_cast<i64>(std::floor(delay)), 1, 1200);
            break;
        }
    }
    // Eco e rastro: cópias atrasadas que vão sumindo (somadas, como numa
    // pré-composição) e o atraso RGB. Com o RGB no tempo ligado, ele manda.
    if (types.echo && !ask.rgb) {
        if (const ParameterRegistry* ep = registry.params(types.echo); ep && ep->count() >= 4) {
            for (const EffectInstance& inst : effects) {
                if (!inst.enabled || inst.type != types.echo) continue;
                const u32 count = static_cast<u32>(std::clamp(evaluate_param(l.tracks, inst, 0, ep->at(0), local).v[0], 0.0f, 16.0f) + 0.5f);
                const f32 delay = evaluate_param(l.tracks, inst, 1, ep->at(1), local).v[0];
                const f32 decay = evaluate_param(l.tracks, inst, 2, ep->at(2), local).v[0];
                const f32 rgbDelay = evaluate_param(l.tracks, inst, 3, ep->at(3), local).v[0];
                if (count == 0 && !(rgbDelay > 0.0f)) break;
                const f64 t0 = static_cast<f64>(time.value);
                if (rgbDelay > 0.0f) {
                    const f64 d = std::clamp(static_cast<f64>(rgbDelay), 0.0, 60.0);
                    ask.echo.push_back({t0, 1.0f, Vec3{1, 0, 0}});
                    ask.echo.push_back({t0 - d, 1.0f, Vec3{0, 1, 0}});
                    ask.echo.push_back({t0 - 2.0 * d, 1.0f, Vec3{0, 0, 1}});
                } else {
                    ask.echo.push_back({t0, 1.0f, Vec3{0, 0, 0}});
                }
                const f64 d = std::clamp(static_cast<f64>(delay), 0.25, 120.0);
                f32 w = 1.0f;
                for (u32 k = 1; k <= std::min<u32>(count, 16u); ++k) {
                    w *= std::clamp(decay, 0.0f, 1.0f);
                    if (w < 0.01f) break;
                    ask.echo.push_back({t0 - static_cast<f64>(k) * d, w, Vec3{0, 0, 0}});
                }
                break;
            }
        }
    }
    // TEMPO AMPLO (0.3.0): o uso do AE — numa camada de ajuste, a média da
    // composição abaixo de t − trás a t + frente (pesos iguais). Cada quadro é
    // um fundo re-renderizado; com mais quadros que o orçamento do quadro
    // (24 fundos), a janela é amostrada em passo uniforme, pesos iguais. Aqui
    // a amostra já é o quadro inteiro da composição abaixo em cada instante;
    // o "Desfoque nativo" (subamostras) vale para a camada que se move.
    if (types.wide && ask.echo.empty() && !ask.rgb) {
        if (const ParameterRegistry* wp = registry.params(types.wide); wp && wp->count() >= 4) {
            for (const EffectInstance& inst : effects) {
                if (!inst.enabled || inst.type != types.wide) continue;
                const i32 fwd = std::clamp(evaluate_param(l.tracks, inst, 0, wp->at(0), local).as_int(), 0, 30);
                const i32 back = std::clamp(evaluate_param(l.tracks, inst, 1, wp->at(1), local).as_int(), 0, 30);
                if (fwd + back == 0) break;
                const i32 stride = (fwd + back + 1 + 22) / 23;   // ≤ 23 fundos extras + o de agora
                std::vector<i32> offsets;   // o de agora e as pontas sempre entram
                for (i32 k = -back; k <= fwd; ++k)
                    if (k % stride == 0 || k == -back || k == fwd) offsets.push_back(k);
                const f32 w = 1.0f / static_cast<f32>(offsets.size());
                const f64 t0 = static_cast<f64>(time.value);
                for (const i32 k : offsets) ask.echo.push_back({t0 + static_cast<f64>(k), w, Vec3{0, 0, 0}});
                break;
            }
        }
    }
    if (allBelow)
        for (const EffectEval& ev : plan.evals) ask.bare |= ev.effect && adjust_reads_alpha(ev.effect->type_id());
    // Aprimorar: os vizinhos são quadros da composição abaixo (t ± k).
    temporal_neighbor_offsets(l, registry, static_cast<f64>(local.value), fps, ask.neighbors, firstEffect);
    return ask;
}

} // namespace

void Renderer::prepare(const Composition& comp, const Project& project, FrameIndex time,
                       MediaManager* media, const ImagePixels* (*imageLookup)(void*, AssetId),
                       void* imageCtx, const RenderSettings& settings, u64 frameNumber,
                       i32 playDirection, DecodeMode decodeMode, f32 speed, FrameSnapshot& out,
                       f64 exactTime, LayerId prefixLayer, u32 prefixEnd, const CompositionRef* instance) {
    if (previewGraph_.active) return;
    out.effectFailure=OkStatus;
    EffectFailureScope failureScope{effectFailureSink_,preparingEffects_,out.effectFailure,true};
    const f64 compositionTime = std::isfinite(exactTime) ? exactTime : static_cast<f64>(time.value);
    if (prepareDepth_==0) { effectSourceDepth_=0; effectVideoSlots_.clear(); }
    struct EffectSourceScope {
        u32& depth; bool entered;
        EffectSourceScope(u32& value,bool prefix):depth(value),entered(prefix) { if (entered) ++depth; }
        ~EffectSourceScope() { if (entered) --depth; }
    } effectSourceScope{effectSourceDepth_,prefixLayer.valid()};
    out.temporalPrefixLayer.reset();
    out.precompControlLayers.clear();
    out.temporalSourceLayer = 0;
    if (const Layer* prefix = comp.layer(prefixLayer); prefix && prefixEnd != kInvalidIndex) {
        out.temporalPrefixLayer = std::make_unique<Layer>(*prefix);
        out.temporalPrefixLayer->effects.resize(std::min<usize>(prefixEnd,prefix->effects.size()));
        out.temporalPrefixLayer->transform.opacity=1.f;
        // Track mattes and composition blends happen after the effect stack.
        out.temporalPrefixLayer->matteMode=MatteMode::None;
        out.temporalPrefixLayer->matteSource={};
        out.temporalPrefixLayer->clipToBelow=false;
        out.temporalPrefixLayer->preserveTransparency=false;
        out.temporalPrefixLayer->blendMode=BlendMode::Normal;
        if (prefix->adjustment || prefix->kind==LayerKind::Adjustment) out.temporalPrefixLayer->masks.clear();
        out.temporalPrefixLayer->tracks.remove_if([](const Track& track) { return track.property==TrackProperty::Opacity; });
    }
    // Omega grid: o mundo de cada pai uma vez por quadro (cadeias sem teto).
    const WorldMatrixCacheScope worldCacheScope;
    // 0.5.2: camadas presas a um osso leem a pose do modelo pai.
    const BoneAttachScope boneScope(modelLookup_, modelCtx_);
    // Campo de força: os objetos em volta do dono na posição movida.
    const scene3d::force_field3d::Scope forceScope(modelLookup_, modelCtx_);
    frameNumber_ = frameNumber;
    // O espectro de áudio (EffectResources) precisa saber DE QUE composição,
    // projeto e instante o planejamento é — dentro de uma pré-composição, os
    // dela. Guarda o de fora e devolve ao sair.
    struct PlanScope {
        Renderer& r;
        const Composition* comp;
        const Project* project;
        MediaManager* media;
        FrameIndex time;
        PlanScope(Renderer& self, const Composition& c, const Project& p, MediaManager* m, FrameIndex t)
            : r(self), comp(self.planComp_), project(self.planProject_), media(self.planMedia_), time(self.planTime_) {
            r.planComp_ = &c; r.planProject_ = &p; r.planMedia_ = m; r.planTime_ = t;
        }
        ~PlanScope() { r.planComp_ = comp; r.planProject_ = project; r.planMedia_ = media; r.planTime_ = time; }
    } planScope{*this, comp, project, media, time};
    planHair_ = settings.finalQuality ? LiveHair{} : settings.liveHair;
    // O mapa de profundidade (RendererDepth.cpp) lê os pixels das imagens e
    // precisa saber se o quadro é de export; numa pré-composição, o mesmo.
    struct DepthScope {
        Renderer& r;
        const ImagePixels* (*lookup)(void*, AssetId);
        void* ctx;
        bool final;
        bool defer;
        bool waitImages;
        FrameSnapshot& snap;
        DepthScope(Renderer& self, const ImagePixels* (*l)(void*, AssetId), void* c, bool f, bool d, bool w, FrameSnapshot& o)
            : r(self), lookup(self.planImageLookup_), ctx(self.planImageCtx_), final(self.planFinal_), defer(self.planDeferLocalAi_),
              waitImages(self.planWaitImages_), snap(o) {
            r.planImageLookup_ = l; r.planImageCtx_ = c; r.planFinal_ = f; r.planDeferLocalAi_ = d; r.planWaitImages_ = w;
        }
        ~DepthScope() { r.planImageLookup_ = lookup; r.planImageCtx_ = ctx; r.planFinal_ = final; r.planDeferLocalAi_ = defer; r.planWaitImages_ = waitImages;
            // Fotos a caminho (mapas, texturas 3D, partículas): o quadro espera
            // por elas como espera o vídeo.
            if (r.prepareDepth_ == 0) { snap.missingVideoFrames += r.imagesPending_; r.imagesPending_ = 0; }
        }
    } depthScope{*this, imageLookup, imageCtx, settings.finalQuality, settings.deferLocalAi, settings.waitImages, out};
    planPlayback_ = decodeMode == DecodeMode::Playback;
    // FUNDO DE UMA CAMADA DE AJUSTE noutro instante (efeitos de tempo): só as
    // camadas abaixo dela (no escopo dela). Vale só para ESTA composição: as
    // pré-composições lá dentro se desenham inteiras.
    const u32 stackLimit = backdropLimit_;
    const u32 stackFrom = backdropFrom_;
    std::vector<LayerId> stackOnly;
    stackOnly.swap(backdropOnly_);
    const bool stackBare = backdropBare_;
    backdropLimit_ = ~0u;
    backdropFrom_ = 0;
    backdropBare_ = false;
    if (prepareDepth_ == 0) {
        // Um eco de 16 cópias sobre outro eco de 16 seriam 256 composições:
        // o teto vale por quadro inteiro, igual na prévia e no export.
        backdropBudget_ = 24;
        effectSampleCount_ = 0;
        CompositionId rootComposition{};
        project.timeline().for_each_composition([&](CompositionId id, const Composition& candidate) {
            if (&candidate == &comp) rootComposition = id;
        });
        renderInstancePath_.assign(1, rootComposition.pack());
        localAiPending_ = 0;
        ++imagePrepare_;
        imageFrameBytes_ = 0;
        imagesPending_ = 0;
        quality_ = effective_quality(settings);
        // Child snapshots and all of their uploads coexist until the same
        // frame fence. A per-composition budget would multiply with nesting.
        exposureBytesRemaining_ = exposureStateBudget_;
    }
    // The live editor supplies its full model revision even while the image
    // cache is bypassed. Offline rendering supplies an immutable scene revision.
    if (prepareDepth_ == 0) {
        const bool changed = warmupProject_ != &project || warmupScanRevision_ != settings.warmupRevision;
        if (changed || (!settings.warmupRevision && decodeMode != DecodeMode::Playback)) {
            warmupProject_ = &project;
            warmupScanRevision_ = settings.warmupRevision;
            scan_for_warmup(project);
        }
    }
    // Expressões: a timeline do quadro (camada dona, outras camadas) e o memo
    // por (propriedade, quadro). O quadro é preparado sob o lock do modelo.
    const expr::Scope exprScope(project.timeline());
    out.layers.clear();
    out.nested.clear();
    out.sceneExposureBatches.clear();
    out.glyphs.clear();
    out.maskData.clear();
    out.vec.clear();
    out.particleData.clear();
    // Malhas vetoriais de camadas que saíram de cena há tempo: fora do cache.
    if (prepareDepth_ == 0 && vectorCache_.size() > 32) {
        for (auto it = vectorCache_.begin(); it != vectorCache_.end();) {
            if (it->second.lastFrame + 300 < frameNumber) it = vectorCache_.erase(it);
            else ++it;
        }
    }
    // A held sample protects a visible clip while its decoder refills. Keep
    // only a short grace period after it leaves the snapshot: each retired
    // clip otherwise pins a native decoder buffer on a timeline of fast cuts.
    constexpr u64 heldClipGraceFrames = 2;
    if (prepareDepth_ == 0 && !heldVideo_.empty()) {
        for (auto it = heldVideo_.begin(); it != heldVideo_.end();) {
            if (it->second.lastFrame > frameNumber || frameNumber - it->second.lastFrame > heldClipGraceFrames)
                it = heldVideo_.erase(it);
            else ++it;
        }
    }
    out.target = FGTexture{};
    out.cachedComposition = {};
    out.temporalEligible = false;
    out.cutTransition = {};
    out.temporalModelSpace = false;
    out.temporalComposition = comp.id().pack();
    out.temporalRevision = settings.previewCacheRevision;
    out.temporalContentKey = 0;
    out.compWidth = comp.width();
    out.compHeight = comp.height();
    // O alvo é pré-multiplicado: fundo transparente limpa em (0,0,0,0). Limpar
    // com a cor guardada e alfa 0 somava essa cor às bordas semitransparentes
    // (fundo branco "sem fundo" clareava tudo no preview e no PNG).
    const Color bg = comp.background();
    out.background = comp.transparent_background() || stackBare
        ? Vec4{0.0f, 0.0f, 0.0f, 0.0f}
        : Vec4{srgb_to_linear(bg.r), srgb_to_linear(bg.g), srgb_to_linear(bg.b), 1.0f};
    out.time = time;
    out.playbackPtsUs = -1;
    out.playbackStream = {};
    out.playbackDecode = {};
    out.videoLayers = 0;
    out.staleVideoFrames = 0;
    out.missingVideoFrames = 0;
    out.videoSourceWaits.clear();
    out.culledLayers = 0;

    const f32 previewFactor = static_cast<f32>(settings.previewNumerator)
                            / static_cast<f32>(std::max(1u, settings.previewDenominator));
    // Câmera da cena para camadas 2D que vivem no espaço 3D.
    scene3d::SceneCamera cam3d = settings.sceneEditor.enabled && !settings.finalQuality
        ? scene_editor_camera(out.compWidth, out.compHeight, settings.sceneEditor) : camera_for(comp, time, out.compWidth, out.compHeight);
    cam3d.pixelsPerMeter = scene3d::scene_pixels_per_meter(comp.height());
    const Mat4 viewProj3d = cam3d.imageTransform * scene3d::camera_projection(cam3d, static_cast<f32>(out.compWidth) / static_cast<f32>(std::max(1u, out.compHeight))) * cam3d.view;
    const Mat4 compFromClip = comp_from_clip(static_cast<f32>(out.compWidth), static_cast<f32>(out.compHeight));
    // 0.3.1 (plugins "shader3d"): a câmera da cena inteira, sempre (ativa ou padrão).
    const auto fillSceneCamera = [&](LayerPlacement& p) noexcept {
        p.sceneCameraValid = true;
        p.sceneView = cam3d.view;
        p.sceneCompFromWorld = compFromClip * viewProj3d;
        p.sceneCameraPosition = cam3d.position;
        p.sceneFovY = cam3d.fovY;
        p.sceneNearZ = cam3d.nearZ;
    };
    const CameraPassThrough inheritedCamera = g_cameraPassThrough;
    const bool effectCameraActive = has_effective_camera(comp, compositionTime, &inheritedCamera);
    const f64 fps = comp.fps() > 0.0 ? comp.fps() : 30.0;

    // A ORDEM DO CORE É A ORDEM DE COMPOSIÇÃO: `order()` do fundo para a
    // frente. Nenhuma lista paralela, nenhum reordenamento por tipo.
    const OrderedIds<LayerId>& order = comp.order();
    const u32 n = order.size();
    u32 used = 0;
    out.scenes.clear();
    // The panorama is a bottom layer, even in a camera-only scene. Never
    // repeat it in subsequent 3D groups (which would hide lower 2D layers).
    if (stackFrom == 0 && stackOnly.empty() && comp.environment().background_at(time)) {
        out.scenes.emplace_back();
        out.scenes.back().environment.showBackground = true;
        RenderLayer sky;
        sky.id = LayerId{0xFFFFFFFEu, nestSalt_ + 1};
        sky.source.kind = LayerSource::Kind::Scene3D; sky.source.sceneGroup = 0;
        sky.source.width = out.compWidth; sky.source.height = out.compHeight;
        sky.compFromLayer = Mat4::identity(); sky.texelScale = previewFactor;
        out.layers.push_back(std::move(sky));
        if (out.plans.empty()) out.plans.emplace_back();
        out.plans[0].clear(); ++used;
    }
    // Layers 3D CONSECUTIVAS na pilha formam um grupo (uma cena, uma
    // profundidade compartilhada: elas se ocluem). Qualquer layer 2D entre
    // elas fecha o grupo — a ordem da pilha continua sendo a lei.
    bool groupOpen = false;
    std::vector<u32> fxSceneGroups;   // grupos 3D próprios de modelos com efeitos (recorte de Z, 0.3.1)
    // Solo (só no preview): com alguma camada visível em solo, as outras que
    // desenham ficam de fora. Câmera e luz não entram na regra (a cena
    // continua enquadrada e iluminada, como no AE).
    bool anySolo = false;
    // Dentro de uma pré-composição os ids se repetem (cada composição tem a
    // sua tabela): decoder, texto e caches precisam de uma chave própria.
    auto render_id = [this](LayerId id) {
        return nestSalt_ == 0 ? id : LayerId{0x40000000u | ((nestSalt_ & 0x3FFFu) << 16) | (id.index & 0xFFFFu), id.generation};
    };
    // Track matte: camadas usadas como matte por alguma outra. Elas não
    // desenham por conta própria (mesmo com o olho desligado, recortam).
    std::vector<u64> mattes;
    // Camadas lidas como IMAGEM por um efeito de outra (o mapa do Mapa de
    // deslocamento): entram no quadro mesmo com o olho desligado; aí só
    // servem de entrada (como a matte), não desenham por conta própria.
    std::vector<u64> inputLayers, sourceInputLayers;
    for (u32 i = 0; i < n; ++i) {
        const LayerId id = order.at(i);
        const Layer* l = comp.layer(id);
        if (!l) continue;
        if (!settings.finalQuality && l->visible && l->solo && l->kind != LayerKind::Camera && l->kind != LayerKind::Light)
            anySolo = true;
        if (l->matteMode != MatteMode::None && l->matteSource.valid() && l->matteSource != id)
            mattes.push_back(l->matteSource.pack());
        if (!l->contains_time(time)) continue;
        if (effects_) {
            for (const EffectInstance& inst : l->effects) {
                const Effect* fx = inst.enabled ? effects_->find(inst.type) : nullptr;
                for (u32 slot = 0; fx && slot < fx->input_layer_count(); ++slot) {
                    const i32 k = fx->input_layer_param_at(slot);
                    if (k < 0 || static_cast<u32>(k) >= inst.params.size()) continue;
                    const u64 ref = inst.params[static_cast<u32>(k)].constant.ref;
                    if (!ref || ref == id.pack()) continue;
                    auto& requests = fx->input_layer_uses_source(slot) ? sourceInputLayers : inputLayers;
                    requests.push_back(ref);
                }
            }
        }
        // A camada que cobre o material de um objeto 3D também é entrada.
        if (l->kind == LayerKind::Model3D) {
            for (const MaterialOverride& over : l->model.materials)
                if (over.textureLayer && over.textureLayer != id.pack()) inputLayers.push_back(over.textureLayer);
        }
    }
    std::sort(mattes.begin(), mattes.end());
    std::sort(inputLayers.begin(), inputLayers.end());
    std::sort(sourceInputLayers.begin(), sourceInputLayers.end());
    // Escopo 1 de uma camada de ajuste: onde começa o último desenho da pilha
    // (um grupo 3D conta como um). ~0u = nada que ela possa ajustar.
    u32 lastDrawOrder = ~0u;
    // MÁSCARA DE RECORTE: a base de cada recortada NESTE instante. A pilha é a
    // das camadas que existem no tempo (fora do trecho dela a camada não conta):
    // o 2º pedaço de uma base dividida recorta as de cima no trecho dele, o 1º
    // no dele. Uma base escondida (olho, opacidade 0, solo) continua sendo a
    // base — e não desenha nada, então as recortadas somem junto (como no
    // Photoshop). Recortada sem base válida embaixo: não aparece. Contado no
    // próprio laço (nenhuma alocação por quadro).
    i32 clipBaseIndex = -1;
    bool clipBaseOk = false;
    // COPIAR FUNDO: a camada passa DUAS vezes pelo laço. A 1ª é a JANELA (fonte,
    // máscaras, track matte e os efeitos antes do Copiar fundo; não desenha);
    // a 2ª, logo depois, é o FUNDO: uma camada de ajuste de tudo abaixo com os
    // efeitos depois dele, que a composição recorta pela janela.
    u32 copyBgPass = ~0u;        // ordem da camada cuja próxima passada é o fundo
    u32 copyBgFirst = 0;         // primeiro efeito do fundo
    i32 copyBgWindow = -1;       // a janela em out.layers
    f32 copyBgOpacity = 1.0f;    // a opacidade da camada (vale no fundo)
    u8  copyBgMode = 1;          // modo do mask/track_matte.frag
    f32 copyBgMix = 0.0f;        // "Misturar com a camada" (0..1)
    bool copyBgGlass = false;    // Liquid Glass: a camada vira o vidro (ver kWindowGlass)
    const bool editorialCut = stackLimit == ~0u && stackFrom == 0 && stackOnly.empty()
        && !stackBare && !prefixLayer.valid();
    u32 cutAdjustmentIndex = kInvalidIndex;
    struct AreaVideoDecoder {
        AssetId asset{};
        LayerId decoder{};
        f64 frame = 0;
        f32 speed = 0;
        bool reversed = false;
        bool loop = false;
    };
    std::array<AreaVideoDecoder, 8> areaVideoDecoders{};
    usize areaVideoCount = 0;
    // Muitas fotos empilhadas (200 importadas de uma vez): as que estão atrás de
    // uma foto opaca não gastam leitura nem GPU. Só nas composições inteiras e
    // simples, onde pular a de trás não muda nenhum pixel.
    std::vector<u8> coveredImages;
    if (imageLookup && n > 1 && inputLayers.empty() && sourceInputLayers.empty() && !anySolo && !instance
        && stackLimit == ~0u && stackFrom == 0 && stackOnly.empty() && !stackBare && !prefixLayer.valid()
        && settings.viewSelection == 0 && !settings.sceneEditor.enabled)
        find_covered_images(comp, time, compositionTime, imageLookup, imageCtx, mattes, coveredImages);
    // As fotos que entram nos próximos instantes já começam a ser lidas.
    if (imageLookup && decodeMode == DecodeMode::Playback && playDirection >= 0 && stackOnly.empty() && !stackBare) {
        struct Soon { i64 start; const ImagePixels* px; };
        std::array<Soon, 6> soon{};
        usize count = 0;
        const i64 until = time.value + static_cast<i64>(std::llround(fps * 1.5 * std::clamp(static_cast<f64>(speed), 1.0, 4.0)));
        for (u32 i = 0; i < n; ++i) {
            const Layer* l = comp.layer(order.at(i));
            if (!l || l->kind != LayerKind::Image || !l->visible || l->start.value <= time.value || l->start.value > until
                || (l->guide && settings.finalQuality) || images_.contains(l->source.pack())) continue;
            const ImagePixels* px = imageLookup(imageCtx, l->source);
            if (!px || !px->backing) continue;
            usize at = count;
            while (at > 0 && soon[at - 1].start > l->start.value) --at;
            if (at >= soon.size()) continue;
            if (count < soon.size()) ++count;
            for (usize k = count - 1; k > at; --k) soon[k] = soon[k - 1];
            soon[at] = Soon{l->start.value, px};
        }
        for (usize k = 0; k < count; ++k) prefetch_image_pixels(soon[k].px);
    }
    // Flare 3D: a luz mora na cena e quem decide o que a cobre é a profundidade,
    // não a pilha. Ele sai depois das camadas 3D vizinhas de cima — antes, um
    // flare no meio delas partia o grupo em dois (os objetos paravam de se cobrir)
    // e um flare embaixo ficava sempre escondido. Vazio = a ordem da pilha.
    std::vector<u32> drawOrder;
    if (effects_) {
        const auto flareType = effect_type_id(effect_keys::kSceneFlare);
        const auto isFlare = [&](const Layer* l) {
            return l && l->kind == LayerKind::Light && std::any_of(l->effects.begin(), l->effects.end(),
                [flareType](const EffectInstance& fx) { return fx.enabled && fx.type == flareType; });
        };
        const auto sharesScene = [&](const Layer* l) {
            if (!l || !contains_time_frac(*l, compositionTime) || !l->visible) return true;
            if (l->kind == LayerKind::Camera || l->kind == LayerKind::Light || l->kind == LayerKind::Null) return true;
            return !l->adjustment && !l->clipToBelow && l->matteMode == MatteMode::None && l->blendMode == BlendMode::Normal
                && (l->kind == LayerKind::Model3D || l->threeD);
        };
        std::vector<u32> waiting;
        for (u32 i = 0; i < n; ++i) if (isFlare(comp.layer(order.at(i)))) { waiting.push_back(i); break; }
        if (!waiting.empty()) {
            waiting.clear();
            drawOrder.reserve(n);
            const auto flush = [&] { drawOrder.insert(drawOrder.end(), waiting.begin(), waiting.end()); waiting.clear(); };
            for (u32 i = 0; i < n; ++i) {
                const Layer* l = comp.layer(order.at(i));
                if (isFlare(l)) { waiting.push_back(i); continue; }
                if (!sharesScene(l)) flush();
                drawOrder.push_back(i);
            }
            flush();
        }
    }
    for (u32 drawStep = 0; drawStep < n; ++drawStep) {
        const u32 i = drawOrder.empty() ? drawStep : drawOrder[drawStep];
        if (i >= stackLimit) continue;
        const LayerId id = order.at(i);
        const bool temporalHost = id == prefixLayer && out.temporalPrefixLayer;
        const Layer* l = temporalHost ? out.temporalPrefixLayer.get() : comp.layer(id);
        // Effects sample their input source outside the layer's composition
        // interval as well. Keep start/offset intact for the media clock.
        if (!l || (!temporalHost && !contains_time_frac(*l,compositionTime))) continue;
        if (lightOpen_ && (l->kind == LayerKind::Model3D || l->threeD
            || std::any_of(l->effects.begin(), l->effects.end(), [](const EffectInstance& e) { return e.enabled; }))) continue;
        if (instance && l->precompExposed) {
            std::unique_ptr<Layer> edited;
            for (const auto& value : instance->overrides) {
                if (value.target != id || !(l->precompExposed & precomp_control_bit(value.kind) & available_precomp_controls(*l))) continue;
                if (temporalHost && value.kind == PrecompControl::Opacity) continue;
                if (!edited) edited = std::make_unique<Layer>(*l);
                apply_precomp_value(*edited, value);
            }
            if (edited) {
                l = edited.get();
                out.precompControlLayers.push_back(std::move(edited));
            }
        }
        u64 clipBaseOf = 0;          // id com sal da base; 0 = não recortada
        bool clipHidden = false;     // recortada sem base válida embaixo
        bool clipHasChild = false;   // a próxima camada no instante é recortada por esta
        if (l->clipToBelow && can_be_clip_child(*l)) {
            if (clipBaseIndex >= 0 && clipBaseOk) clipBaseOf = render_id(order.at(static_cast<u32>(clipBaseIndex))).pack();
            else clipHidden = true;
        } else if (drawOrder.empty() || l->kind != LayerKind::Light || i == drawStep) {   // flare adiado não vira base
            clipBaseIndex = static_cast<i32>(i);
            clipBaseOk = can_be_clip_base(*l);
            for (u32 j = i + 1; clipBaseOk && j < n; ++j) {
                const Layer* above = comp.layer(order.at(j));
                if (!above || !above->contains_time(time)) continue;
                clipHasChild = above->clipToBelow && can_be_clip_child(*above);
                break;
            }
        }
        if (nestSalt_ && id.index > 0xFFFFu) { mark_incomplete(__FILE__, __LINE__); continue; }
        const bool isMatte = std::binary_search(mattes.begin(), mattes.end(), id.pack());
        const bool isCompositedInput = std::binary_search(inputLayers.begin(), inputLayers.end(), id.pack());
        const bool isSourceInput = (l->kind == LayerKind::Image || l->kind == LayerKind::Video)
            && std::binary_search(sourceInputLayers.begin(), sourceInputLayers.end(), id.pack());
        const bool isInput = isCompositedInput || isSourceInput;
        if (!l->visible && !isMatte && !isInput) continue;
        // Fundo de camada de ajuste de escopo 1/2: fora do escopo, só como
        // matte ou entrada de outra (não desenha).
        const bool outsideStack = i < stackFrom
            || (!stackOnly.empty() && std::find(stackOnly.begin(), stackOnly.end(), id) == stackOnly.end());
        if (outsideStack && !isMatte && !isInput) continue;
        // Guia: referência de trabalho no editor, nunca no arquivo final.
        const bool guideOnly = l->guide && settings.finalQuality;
        if (guideOnly && !isSourceInput) continue;
        if (anySolo && !l->solo && !isMatte && !isInput) continue;
        // Omega chrome (área 02): "só as escolhidas" da coluna de modos (prévia,
        // raiz): as outras que desenham ficam de fora; câmera e luz ficam.
        const bool omegaChosen = settings.viewSelection != 0 && !settings.finalQuality && prepareDepth_ == 0
            && std::find(settings.viewSelectionIds, settings.viewSelectionIds + std::min<u32>(settings.viewSelectionCount, 64u),
                         id.pack()) != settings.viewSelectionIds + std::min<u32>(settings.viewSelectionCount, 64u);
        if (settings.viewSelection == 1 && !settings.finalQuality && prepareDepth_ == 0 && settings.viewSelectionCount > 0
            && !omegaChosen && !isMatte && !isInput && l->kind != LayerKind::Camera && l->kind != LayerKind::Light) continue;
        const bool inputOnly = isInput && (!l->visible || (anySolo && !l->solo) || outsideStack || guideOnly);
        const bool mediaOnly = isSourceInput && inputOnly && !isMatte && !isCompositedInput;
        if (clipHidden && !isMatte && !isInput) continue;   // recortada sem base: nada aparece
        if (!coveredImages.empty() && coveredImages[i] == 1) { ++out.culledLayers; continue; }
        if (editorialCut && !isMatte && !inputOnly && (l->transitionIn >= cut_transition::kFirstPreset
                                                     || l->transitionOut >= cut_transition::kFirstPreset)) {
            const auto sample = cut_transition::sample_for_clip(comp, *l, compositionTime, anySolo,
                                                                 !settings.finalQuality);
            if (sample.preset) out.cutTransition = sample;
        }
        // POSTERIZAR TEMPO (Fase 7.3 §26): o tempo da camada é travado numa
        // taxa menor ANTES de tudo. Trava o TEMPO DA TIMELINE, não o "tempo
        // local": quem decide o quadro do vídeo é `source_frame(timelineTime)`,
        // então travar o tempo local deixaria o vídeo andando normalmente — e
        // o efeito não seria um efeito, seria um nome no painel.
        FrameIndex layerTime = time;
        // Efeitos de tempo do pacote do AE (FxTime.cpp / TimeTaps.hpp): os
        // instantes somados mais abaixo, junto do Tempo amplo.
        std::vector<time_taps::Tap> packTaps;
        if (effects_ && !l->effects.empty()) {
            const EffectTypeId posterize = posterizeType_;
            const ParameterRegistry* pp = posterize ? effects_->params(posterize) : nullptr;
            // The AE reference (aurea.time.posterize_reference) is not here: it
            // asks for the layer INPUT at the held time through the effect's own
            // temporal checkout (ReferenceBatchA.cpp), so the transform and the
            // effects below it keep running, as in After Effects.
            if (pp && pp->count() >= 2) {
                for (const EffectInstance& inst : l->effects) {
                    if (!inst.enabled || inst.type != posterize) continue;
                    const f32 fps = evaluate_param(l->tracks, inst, 0, pp->at(0), l->local_time(time)).v[0];
                    const bool hold = evaluate_param(l->tracks, inst, 1, pp->at(1), l->local_time(time)).as_bool();
                    const f64 step = comp.fps() / std::max(fps, 0.01f);
                    if (step > 1.0) {
                        const f64 v = static_cast<f64>(time.value) / step;
                        layerTime = FrameIndex{static_cast<i64>((hold ? std::floor(v) : std::round(v)) * step)};
                    }
                    break;   // um Posterizar por camada: o primeiro ligado manda
                }
            }
            // LOW FPS: o mesmo travamento, com ritmo irregular — a fronteira de
            // cada quadro segurado anda um sorteio (até meio passo) para frente
            // ou para trás. O tremido é o próprio efeito (TemporalEffects.cpp).
            const ParameterRegistry* lp = lowFpsType_ ? effects_->params(lowFpsType_) : nullptr;
            if (layerTime == time && lp && lp->count() >= 5) {
                for (const EffectInstance& inst : l->effects) {
                    if (!inst.enabled || inst.type != lowFpsType_) continue;
                    const FrameIndex lt = l->local_time(time);
                    const f32 fps = evaluate_param(l->tracks, inst, 0, lp->at(0), lt).v[0];
                    const f32 irregular = std::clamp(evaluate_param(l->tracks, inst, 3, lp->at(3), lt).v[0] * .01f, 0.f, 1.f);
                    const f32 seed = evaluate_param(l->tracks, inst, 4, lp->at(4), lt).v[0];
                    const f64 step = comp.fps() / std::max(fps, 0.01f);
                    if (step > 1.0) {
                        const f64 v = static_cast<f64>(time.value) / step;
                        const f64 cell = std::floor(v);
                        const f64 h = std::sin((cell + 1.0) * 12.9898 + static_cast<f64>(seed) * 78.233) * 43758.5453;
                        const f64 shift = (h - std::floor(h) - 0.5) * irregular;
                        const f64 k = std::floor(v - shift);
                        layerTime = FrameIndex{std::min(time.value, static_cast<i64>(std::max(0.0, k) * step))};
                    }
                    break;
                }
            }
            // EDIÇÕES ALEATÓRIAS (0.2.7): a camada em trechos de N quadros,
            // remontados numa ordem embaralhada pela semente
            // (effects/RandomEdits.hpp). Depois do Posterizar/Low FPS: o
            // trecho escolhido ainda anda no ritmo travado.
            const ParameterRegistry* rp = randomEditsType_ ? effects_->params(randomEditsType_) : nullptr;
            if (rp && rp->count() >= 2) {
                for (const EffectInstance& inst : l->effects) {
                    if (!inst.enabled || inst.type != randomEditsType_) continue;
                    const FrameIndex lt = l->local_time(layerTime);
                    const i64 length = std::max<i64>(1, evaluate_param(l->tracks, inst, 0, rp->at(0), lt).as_int());
                    const f32 seed = evaluate_param(l->tracks, inst, 1, rp->at(1), lt).v[0];
                    const i64 duration = l->end.value - l->start.value;
                    const i64 elapsed = layerTime.value - l->start.value;
                    layerTime = FrameIndex{l->start.value + random_edits::frame(elapsed, duration, length, seed)};
                    break;
                }
            }
            // TEMPO DO PACOTE DO AE: congelar, pegar quadro, inverter, reparar,
            // corte em dissolução, média, RGB no tempo e rastro. Um quadro só
            // troca o tempo da camada aqui; vários são somados com o conteúdo
            // de cada instante (vídeo e pré-composição) mais abaixo.
            for (const EffectInstance& inst : l->effects) {
                if (!inst.enabled || !time_taps::handles(inst.type)) continue;
                const ParameterRegistry* tp = effects_->params(inst.type);
                if (!tp) continue;
                const FrameIndex lt = l->local_time(layerTime);
                std::vector<ParamValue> values;
                values.reserve(tp->count());
                for (u32 p = 0; p < tp->count(); ++p) values.push_back(evaluate_param(l->tracks, inst, p, tp->at(p), lt));
                std::vector<time_taps::Tap> taps;
                const i64 duration = std::max<i64>(1, l->end.value - l->start.value);
                if (!time_taps::plan(inst.type, values.data(), tp->count(), layerTime.value - l->start.value, duration, taps) || taps.empty()) break;
                const time_taps::Tap& t0 = taps.front();
                if (taps.size() == 1 && std::fabs(t0.weight - 1.0f) < 1e-6f && t0.mask.x + t0.mask.y + t0.mask.z == 0.0f)
                    layerTime = FrameIndex{l->start.value + static_cast<i64>(t0.at)};
                else
                    packTaps = std::move(taps);
                break;   // um efeito de tempo do pacote por camada: o primeiro ligado manda
            }
        }
        const FrameIndex local = l->local_time(layerTime);
        const f64 layerTimeF = static_cast<f64>(layerTime.value) + (layerTime == time ? compositionTime-time.value : 0.0);
        const f64 localF = layerTimeF-l->start.value+l->offset.value;

        const LayerId rid = render_id(id);
        RenderLayer rl;
        rl.matteOnly = isMatte || inputOnly;
        rl.clipBase = clipBaseOf;
        rl.clipParent = clipHasChild;
        // No grupo de recorte a camada é um desenho 2D próprio (como a matte):
        // não vira plano da cena 3D nem divide a cena de outro modelo.
        const bool clipInvolved = rl.clipBase != 0 || rl.clipParent;
        if (l->matteMode != MatteMode::None && l->matteSource.valid() && l->matteSource.pack() != id.pack()) {
            rl.matteMode = l->matteMode;
            rl.matteId = render_id(l->matteSource).pack();
        }
        // COPIAR FUNDO (ver acima). Esta passada é o fundo da camada anterior?
        const bool copyBgBackdrop = copyBgPass == i;
        copyBgPass = ~0u;
        // O 1º Copiar fundo ligado divide a pilha: a janela fica com os efeitos
        // antes dele. Camada 2D comum só: na de ajuste, 3D, luz, partículas,
        // matte/entrada de outra e no grupo de recorte (o fundo do grupo seria
        // ambíguo) ele é neutro e a camada sai inteira.
        u32 copyBgAt = kInvalidIndex;
        f32 copyBgOwnOnly = 1.0f;   // sem efeito depois: a camada inteira nesta opacidade
        if (!copyBgBackdrop && effects_ && !l->adjustment && !rl.matteOnly && !clipInvolved
            && (l->kind == LayerKind::Shape || l->kind == LayerKind::Image || l->kind == LayerKind::Video
                || l->kind == LayerKind::Text || l->kind == LayerKind::Composition)) {
            static constexpr EffectTypeId kCopyBg = effect_type_id(effect_keys::kCopyBackground);
            const ParameterRegistry* cp = effects_->params(kCopyBg);
            // LIQUID GLASS em texto e forma: a silhueta da camada é a peça de
            // vidro e os efeitos a partir dele agem no fundo. Mesma divisão do
            // Copiar fundo, com a janela como forma em vez de recorte.
            static constexpr EffectTypeId kGlass = effect_type_id(effect_keys::kLiquidLens);
            const ParameterRegistry* gp = effects_->params(kGlass);
            copyBgGlass = false;
            for (u32 k = 0; cp && cp->count() >= 2 && k < l->effects.size(); ++k) {
                const EffectInstance& inst = l->effects[k];
                if (inst.enabled && inst.type == kGlass && gp) {
                    const u32 shape = gp->find("shape"), ref = gp->find("shape_layer"), amount = gp->find("mix");
                    if (shape == kInvalidIndex || ref == kInvalidIndex || amount == kInvalidIndex) continue;
                    const u32 form = evaluate_param(l->tracks, inst, shape, gp->at(shape), local).as_enum();
                    const bool silhouette = form == 4u
                        || (form == 0u && (l->kind == LayerKind::Text || l->kind == LayerKind::Shape));
                    if (!silhouette || evaluate_param(l->tracks, inst, ref, gp->at(ref), local).ref != 0
                        || !(evaluate_param(l->tracks, inst, amount, gp->at(amount), local).v[0] > 0.0f)) continue;
                    copyBgAt = k;
                    copyBgGlass = true;
                    copyBgMode = kWindowGlass;
                    copyBgMix = 0.0f;
                    break;
                }
                if (!inst.enabled || inst.type != kCopyBg) continue;
                copyBgAt = k;
                copyBgMode = static_cast<u8>(std::clamp(evaluate_param(l->tracks, inst, 0, cp->at(0), local).as_int(), 0, 3) + 1);
                const f32 mix = evaluate_param(l->tracks, inst, 1, cp->at(1), local).v[0] / 100.0f;
                copyBgMix = std::isfinite(mix) ? std::clamp(mix, 0.0f, 1.0f) : 0.0f;
                break;
            }
            if (copyBgAt != kInvalidIndex && !copyBgGlass) {
                bool after = false;
                for (u32 k = copyBgAt + 1; k < l->effects.size() && !after; ++k)
                    after = l->effects[k].enabled && effects_->find(l->effects[k].type) != nullptr;
                if (!after) {
                    // Nada depois dele: a janela mostra o próprio fundo e só a
                    // cor da camada na mistura pedida aparece (0 % = nada).
                    if (copyBgMix <= 0.0f) continue;
                    copyBgAt = kInvalidIndex;
                    copyBgOwnOnly = copyBgMix;
                }
            }
        }
        // A janela não lê os efeitos de tempo do fundo (eco, RGB no tempo...).
        const EffectInstance* const copyBgEnd = l->effects.data() + std::min<usize>(copyBgAt, l->effects.size());
        // Margem além da que a âncora do texto conta (animadores, fundo, sombra):
        // a fonte cresce em volta, o texto não anda.
        // (Vetor: a caixa do conteúdo, que pode começar em coordenada negativa.)
        Vec2 srcShift{0.0f, 0.0f};
        text::CaptionMotionState captionMotion;
        f32 captionEm = 0.0f;
        rl.id = rid;
        rl.renderEpoch = l->renderEpoch;
        rl.blend = l->blendMode;
        rl.preserveAlpha = l->preserveTransparency;
        // AE layers: QUALIDADE da camada, só na prévia (o export sai em Melhor).
        // Rascunho = densidade menor, amostra por vizinho e sem os efeitos
        // pesados; Arame = só o contorno da caixa (ver `wireframe` adiante).
        // A amostragem bicúbica vale em Melhor, prévia e export.
        const u8 layerQuality = (settings.finalQuality || mediaOnly) ? u8{0} : std::min<u8>(l->quality, u8{2});
        const bool draftQuality = layerQuality == 1;
        rl.sampleFilter = draftQuality ? u8{1} : (layerQuality == 0 && l->sampling == 1 ? u8{2} : u8{0});
        rl.opacity = temporalHost ? 1.f : layer_opacity(*l, local, fps);
        // Omega chrome (área 02): "camada escolhida a 50 %" (prévia): 0,5 fixo.
        if (!temporalHost) {
            if (settings.viewSelection == 2 && omegaChosen) rl.opacity = 0.5f;
            rl.opacity *= grid::evaluate(comp,*l,static_cast<f64>(time.value)).opacity;
        }
        rl.opacity *= copyBgOwnOnly;   // Copiar fundo sem efeito depois: só a mistura com a camada
        // Opacidade 0 não tira a camada de quem a lê como IMAGEM (o mapa do
        // Mapa de deslocamento escondido pela opacidade, feedback 10/12): como
        // no AE, ela só deixa de desenhar.
        if (rl.opacity <= 0.0f) {
            if (!isInput) continue;
            rl.matteOnly = true;
        }

        if (l->kind == LayerKind::Light && effects_) {
            const auto type = effect_type_id(effect_keys::kSceneFlare);
            const bool flare = std::any_of(l->effects.begin(), l->effects.end(), [type](const EffectInstance& fx) {
                return fx.enabled && fx.type == type;
            });
            if (!flare) continue;
            const Vec4 clip = viewProj3d * world_3d(comp, *l, time) * Vec4{0, 0, 0, 1};
            // A source behind the camera or inside its near plane has no visible flare.
            if (!(clip.w > 1e-4f && clip.z >= 0 && clip.z <= clip.w)) continue;
            const Vec4 screen = compFromClip * clip;
            if (!std::isfinite(screen.x / screen.w) || !std::isfinite(screen.y / screen.w)) continue;
            rl.source.kind = LayerSource::Kind::Solid;
            rl.source.solid = {0, 0, 0, 0};
            rl.source.width = out.compWidth; rl.source.height = out.compHeight;
            rl.compFromLayer = Mat4::identity(); rl.texelScale = previewFactor;
            LayerPlacement placement;
            placement.compWidth = placement.layerWidth = out.compWidth;
            placement.compHeight = placement.layerHeight = out.compHeight;
            placement.sceneFlare = true;
            placement.flarePosition = {screen.x / screen.w, screen.y / screen.w};
            const Vec4 source = world_3d(comp, *l, time) * Vec4{0, 0, 0, 1};
            const Vec3 eye = cam3d.position;
            const Vec4 nearer = viewProj3d * Vec4{source.x + (eye.x - source.x) * .02f, source.y + (eye.y - source.y) * .02f,
                                                  source.z + (eye.z - source.z) * .02f, 1.0f};
            placement.flareDepth = nearer.w > 1e-4f ? nearer.z / nearer.w : clip.z / clip.w;
            if (out.plans.size() <= used) out.plans.emplace_back();
            EffectGraph::plan_f(*l, *effects_, localF, previewFactor, placement, this, out.plans[used], fps, &comp);
            if (out.plans[used].empty()) continue;
            groupOpen = false;
            out.layers.push_back(std::move(rl)); ++used;
            lastDrawOrder = i;
            continue;
        }

        if (l->adjustment || copyBgBackdrop) {
            // Camada de ajuste: o "conteúdo" é a composição acumulada abaixo
            // dela, no quadro inteiro (px da camada = px da composição). Os
            // efeitos são planejados como os de qualquer camada; a montagem
            // acontece na composição, quando o fundo já existe.
            // COPIAR FUNDO: o fundo é uma camada de ajuste de tudo abaixo com os
            // efeitos depois do Copiar fundo; sem máscara e sem track matte
            // próprios (já estão na janela) e com a opacidade final da camada.
            rl.source.kind = LayerSource::Kind::Adjustment;
            rl.adjustScope = copyBgBackdrop || l->cutPreset ? u8{0} : l->adjustmentScope;
            if (l->cutPreset && stackOnly.empty() && !rl.matteOnly) {
                rl.cutTransition = cut_transition::sample_for_adjustment(
                    comp, *l, i, compositionTime, anySolo, !settings.finalQuality);
                if (rl.cutTransition.preset) {
                    const LayerId activeClip = render_id(rl.cutTransition.incoming ? l->cutIncoming : l->cutOutgoing);
                    if (std::none_of(out.layers.begin(), out.layers.end(), [activeClip](const RenderLayer& below) {
                            return below.id == activeClip && !below.matteOnly;
                        })) rl.cutTransition = {};
                }
            }
            if (copyBgBackdrop) {
                rl.matteMode = MatteMode::None;
                rl.matteId = 0;
                rl.opacity = copyBgOpacity;
                rl.windowIndex = copyBgWindow;
                rl.windowMode = copyBgMode;
                rl.windowLayerMix = copyBgMix;
            }
            if (rl.adjustScope == 2)
                for (LayerId t : l->adjustmentTargets) rl.adjustTargets.push_back(render_id(t).pack());
            rl.source.width = out.compWidth;
            rl.source.height = out.compHeight;
            rl.compFromLayer = Mat4::identity();
            rl.texelScale = previewFactor;
            // Modo de mistura da camada de ajuste: o resultado dos efeitos é
            // misturado ao fundo por ele (Tela, Clarear...) e depois pesado pela
            // opacidade. Normal = o de sempre (o resultado substitui o fundo).
            rl.blend = l->blendMode;
            // Máscaras da camada de ajuste: limitam ONDE os efeitos valem. Fora
            // delas o fundo fica intacto (antes eram ignoradas). No fundo do
            // Copiar fundo as máscaras já moldaram a janela.
            if (!copyBgBackdrop && !l->masks.empty()) {
                rl.maskFirst = static_cast<u32>(out.maskData.size());
                rl.maskCount = mask::build_block(*l, localF, Vec2{0.0f, 0.0f},
                                                 0.2f / std::max(rl.texelScale, 1e-3f), out.maskData, rl.maskStart, rl.maskKey);
            }
            if (out.plans.size() <= used) out.plans.emplace_back();
            LayerPlacement pl;
            pl.compFromLayer = Mat4::identity();
            pl.compWidth = out.compWidth;
            pl.compHeight = out.compHeight;
            pl.layerWidth = out.compWidth;
            pl.layerHeight = out.compHeight;
            fillSceneCamera(pl);
            // 0.4.1 (Reflective Floor): a camada de ajuste 3D é um plano no mundo.
            if (l->threeD && !copyBgBackdrop) {
                pl.layerWorldValid = true;
                pl.layerWorld = world_3d(comp, *l, time);
            }
            // Copiar fundo: só os efeitos depois dele, no plano da camada (Repetição
            // no caminho, mapa de profundidade: ver compSpaceHost_). A primeira
            // passada só mede a margem que eles leem.
            compSpaceHost_ = copyBgBackdrop ? l : nullptr;
            compSpaceFromHost_ = Mat4::identity();
            EffectGraph::plan_f(*l, *effects_, localF, rl.texelScale, pl, this, out.plans[used], fps, nullptr,
                              copyBgBackdrop ? copyBgFirst : 0u, kInvalidIndex, draftQuality);
            // O vidro roda no plano da composição: a sombra e a refração passam
            // da caixa da camada.
            if (copyBgBackdrop && copyBgMode != kWindowGlass && copyBgWindow >= 0
                && static_cast<usize>(copyBgWindow) < out.layers.size()) {
                const CopyBackgroundSpace space = copy_background_space(
                    out.layers[static_cast<usize>(copyBgWindow)], out.plans[static_cast<usize>(copyBgWindow)],
                    out.plans[used], copyBgMode, static_cast<f32>(out.compWidth), static_cast<f32>(out.compHeight));
                if (space.valid) {
                    rl.windowLocal = true;
                    rl.windowFromLocal = space.compFromLocal;
                    rl.windowLocalW = space.width;
                    rl.windowLocalH = space.height;
                    rl.texelScale = texel_scale_for(std::min(max_scale(space.compFromLocal), 4.0f) * previewFactor);
                    pl.compFromLayer = space.compFromLocal;
                    pl.layerWidth = static_cast<u32>(space.width);
                    pl.layerHeight = static_cast<u32>(space.height);
                    pl.relativeScale = space.relativeScale;
                    pl.relativeBias = space.relativeBias;
                    compSpaceFromHost_ = space.compFromLocal;
                    EffectGraph::plan_f(*l, *effects_, localF, rl.texelScale, pl, this, out.plans[used], fps, nullptr, copyBgFirst,
                                      kInvalidIndex, draftQuality);
                }
            }
            compSpaceHost_ = nullptr;
            compSpaceFromHost_ = Mat4::identity();
            EffectPlan& adjustPlan = out.plans[used];
            // Só Transform/Agitar/Oscilar... (dobrados na matriz): a pilha fica
            // sem etapa, mas a geometria do fundo muda (antes a camada saía).
            if (adjustPlan.hasFold)
                for (auto& column : adjustPlan.foldMatrix.col) column.z = 0.0f;   // 2D: sem profundidade
            // TEMPO e ALFA: a entrada é a composição abaixo em OUTRO instante
            // ou sem a cor de fundo — renderizada de novo, só com as camadas
            // abaixo (no escopo). Determinístico: o mesmo quadro dá o mesmo
            // resultado no scrub, na reprodução e no export.
            AdjustTimeAsk ask = adjust_time_ask(*l, *effects_, adjustPlan, time, layerTime, fps,
                static_cast<f64>(comp.motion_blur().shutterAngle) / 360.0, rl.adjustScope == 0,
                AdjustTimeTypes{echoType_, rgbTimeType_, motionDetectType_, datamoshType_, wideTimeType_},
                copyBgBackdrop ? copyBgFirst : 0u);
            // Tempo do pacote do AE com vários instantes (média, rastro, RGB no tempo, corte em
            // dissolução): na camada de ajuste somam-se os fundos, como no Tempo amplo. Acima do
            // orçamento de 24 fundos por quadro, os instantes vão para uma grade uniforme.
            if (!packTaps.empty() && ask.echo.empty() && ask.slices.empty() && !ask.rgb) {
                const f64 now = static_cast<f64>(layerTime.value - l->start.value);
                f64 reach = 0.0;
                for (const time_taps::Tap& tap : packTaps) reach = std::max(reach, std::fabs(tap.at - now));
                const f64 stride = packTaps.size() > 23 ? std::max(1.0, std::ceil((reach + 1.0) / 23.0)) : 1.0;
                for (const time_taps::Tap& tap : packTaps)
                    ask.echo.push_back({static_cast<f64>(l->start.value) + now + std::trunc((tap.at - now) / stride) * stride,
                                        tap.weight, tap.mask});
            }
            const bool canAdjust = !(rl.adjustScope == 1 && lastDrawOrder == ~0u);
            if (ask.any() && canAdjust && prepareDepth_ < 8) {
                const u32 targets = rl.adjustScope == 2 ? static_cast<u32>(l->adjustmentTargets.size()) : 1u;
                rl.adjustTime.resize(targets);
                for (u32 target = 0; target < targets; ++target) {
                    // (instante, sem fundo) -> índice em out.nested, por alvo.
                    std::vector<std::pair<std::pair<i64, bool>, u32>> made;
                    auto backdropAt = [&](f64 at, u32 purpose, bool bare) -> u32 {
                        const i64 frame = std::max<i64>(0, static_cast<i64>(std::floor(at + 1e-6)));
                        if (frame == time.value && !bare) return ~0u;   // o fundo de agora
                        for (const auto& [key, index] : made) if (key.first == frame && key.second == bare) return index;
                        if (backdropBudget_ == 0) return ~0u;
                        --backdropBudget_;
                        auto snap = std::make_unique<FrameSnapshot>();
                        const u32 savedSalt = nestSalt_;
                        const usize savedPathSize = renderInstancePath_.size();
                        renderInstancePath_.push_back(id.pack());
                        renderInstancePath_.push_back(0x7D000000ull + (static_cast<u64>(target) << 8) + purpose);
                        auto ns = nestedNamespaces_.find(renderInstancePath_);
                        if (ns == nestedNamespaces_.end()) {
                            if (nestedNamespaces_.size() >= 0x3FFFu) {
                                renderInstancePath_.resize(savedPathSize);
                                mark_incomplete(__FILE__, __LINE__);
                                return ~0u;
                            }
                            const u32 next = static_cast<u32>(nestedNamespaces_.size()) + 1u;
                            ns = nestedNamespaces_.emplace(renderInstancePath_, next).first;
                        }
                        nestSalt_ = ns->second;
                        backdropLimit_ = i;
                        backdropFrom_ = rl.adjustScope == 1 ? lastDrawOrder : 0u;
                        backdropOnly_.clear();
                        if (rl.adjustScope == 2) backdropOnly_.push_back(l->adjustmentTargets[target]);
                        backdropBare_ = bare || rl.adjustScope != 0;
                        ++prepareDepth_;
                        prepare(comp, project, FrameIndex{frame}, media, imageLookup, imageCtx, settings, frameNumber,
                                playDirection, decodeMode, speed, *snap, static_cast<f64>(frame), {}, kInvalidIndex, instance);
                        --prepareDepth_;
                        nestSalt_ = savedSalt;
                        renderInstancePath_.resize(savedPathSize);
                        frameNumber_ = frameNumber;
                        out.videoLayers += snap->videoLayers;
                        out.staleVideoFrames += snap->staleVideoFrames;
                        out.missingVideoFrames += snap->missingVideoFrames;
                        out.videoSourceWaits.insert(out.videoSourceWaits.end(),
                            snap->videoSourceWaits.begin(), snap->videoSourceWaits.end());
                        const u32 index = static_cast<u32>(out.nested.size());
                        out.nested.push_back(std::move(snap));
                        made.push_back({{frame, bare}, index});
                        return index;
                    };
                    RenderLayer::AdjustTime& at = rl.adjustTime[target];
                    for (const auto& requested : ask.slices) {
                        auto sample = requested;
                        sample.nested = backdropAt(sample.time, 0x80 + static_cast<u32>(at.echo.size()), false);
                        at.echo.push_back(sample);
                    }
                    if (ask.replaced) at.now = backdropAt(ask.shown, 0, false);
                    const f64 base = std::floor(ask.shown + 1e-6);
                    const f64 frac = ask.shown - base;
                    if (ask.frameBlend >= 1 && frac > 0.01 && frac < 0.99) {
                        at.next = backdropAt(base + 1.0, 1, false);
                        at.blendT = static_cast<f32>(frac);
                        at.blendMode = (ask.frameBlend == 2 && !settings.finalQuality && std::min(settings.flowPolicyScale, settings.heavyScale) <= 0.25f)
                            ? u8{1} : ask.frameBlend;
                    }
                    if (ask.vector != 0.0f && ask.travel > 1e-8) {
                        if (at.next == ~0u) at.next = backdropAt(base + 1.0, 1, false);
                        at.vectorBlur = static_cast<f32>(std::clamp(ask.vector, -4.0f, 4.0f) * ask.travel);
                    }
                    at.flowBase = ask.flowBase;
                    at.flowQuality = ask.flowQuality;
                    at.flowBias = ask.flowBias;
                    at.flowCtl = ask.flowCtl;
                    if (ask.rgb) {
                        at.rgb = true;
                        for (u32 c = 0; c < 3; ++c) at.channel[c] = backdropAt(ask.rgbAt[c], 2 + c, false);
                    }
                    if (ask.historyDelay > 0) {
                        at.hasHistory = true;
                        at.history = backdropAt(static_cast<f64>(time.value - ask.historyDelay), 5, false);
                    }
                    if (ask.bare) at.bare = backdropAt(static_cast<f64>(time.value), 6, true);
                    for (u32 k = 0; ask.slices.empty() && k < ask.echo.size(); ++k) {
                        RenderLayer::TemporalSample sample;
                        sample.weight = ask.echo[k].weight;
                        sample.mask = ask.echo[k].mask;
                        sample.time = ask.echo[k].at;
                        sample.nested = backdropAt(ask.echo[k].at, 7 + k, false);
                        at.echo.push_back(sample);
                    }
                    // Aprimorar: a composição abaixo nos quadros vizinhos. Fora
                    // da composição (antes do 0) não há vizinho: o lado some.
                    for (u32 k = 0; k < ask.neighbors.size(); ++k) {
                        const f64 at0 = static_cast<f64>(time.value + ask.neighbors[k]);
                        if (at0 < 0.0 || at0 >= static_cast<f64>(comp.duration().value)) continue;
                        RenderLayer::NeighborSample nb;
                        nb.offset = ask.neighbors[k];
                        nb.time = at0;
                        nb.nested = backdropAt(at0, 0x40 + k, false);
                        if (nb.nested != ~0u) at.neighbors.push_back(std::move(nb));
                    }
                }
            }
            const bool timeLive = std::any_of(rl.adjustTime.begin(), rl.adjustTime.end(),
                [](const RenderLayer::AdjustTime& t) { return t.active(); });
            if (rl.cutTransition.preset && cutAdjustmentIndex != kInvalidIndex) {
                // Independent tracks can have cuts at the same time. Keep the
                // closest one, with the higher adjustment winning a tie.
                auto& previous = out.layers[cutAdjustmentIndex].cutTransition;
                const auto position = [](const cut_transition::Sample& sample) {
                    return std::abs(sample.framesFromCut) / sample.sideFrames;
                };
                if (position(previous) < position(rl.cutTransition)) rl.cutTransition = {};
                else previous = {};
            }
            if (adjustPlan.empty() && !adjustPlan.hasFold && !timeLive && !rl.cutTransition.preset) {
                adjustPlan.clear();
                rl.adjustTime.clear();
                if (rl.maskCount > 0) out.maskData.resize(rl.maskFirst);
                // Copiar fundo com os efeitos de depois neutros neste instante:
                // a janela mostra o fundo intacto; só a cor da camada na mistura
                // pedida aparece (a janela vira um desenho comum).
                if (copyBgBackdrop && copyBgMix > 0.0f && copyBgWindow >= 0
                    && static_cast<usize>(copyBgWindow) < out.layers.size()) {
                    RenderLayer& window = out.layers[static_cast<usize>(copyBgWindow)];
                    window.windowOnly = false;
                    window.opacity = copyBgOpacity * copyBgMix;
                }
                continue;
            }
            groupOpen = false;   // fecha o grupo 3D: o que vem acima vê o ajuste
            // O ajuste de tudo abaixo vira um desenho: um escopo 1 acima dele
            // não tem camada para ajustar (a montagem faz o mesmo).
            if (rl.adjustScope == 0) lastDrawOrder = ~0u;
            if (rl.cutTransition.preset) cutAdjustmentIndex = static_cast<u32>(out.layers.size());
            out.layers.push_back(std::move(rl));
            ++used;
            continue;
        }

        // Grupo que a câmera de fora atravessa: a filha já sai projetada pela
        // câmera daqui (com o transform do grupo dentro dela) — a camada entra
        // chapada, sem transform próprio.
        bool cameraThrough = false;
        bool particularSheet = false;   // camada do Particular (ver LayerPlacement::particleSpace)
        bool sceneFx = false;           // modelo 3D com efeitos de camada (ver LayerKind::Model3D)
        switch (l->kind) {
            case LayerKind::Video: {
                const Asset* asset = project.asset(l->source);
                if (!asset || !asset->has_video()) continue;
                rl.source.kind = LayerSource::Kind::Video;
                rl.source.width = asset->video.width;
                rl.source.height = asset->video.height;
                ++out.videoLayers;
                break;
            }
            case LayerKind::Image: {
                const ImagePixels* px = imageLookup ? imageLookup(imageCtx, l->source) : nullptr;
                if (!px || !px->width || !px->height) { mark_incomplete(__FILE__, __LINE__); continue; }
                rl.source.kind = LayerSource::Kind::Image;
                rl.source.image = l->source;
                rl.source.pixels = px;
                rl.source.width = px->width;
                rl.source.height = px->height;
                // RIG 2D: a malha presa aos ossos, na pose do instante. Na
                // montagem (todos os ângulos 0) a imagem sai intacta pelo
                // caminho de sempre. A textura da camada vira a CAIXA da pose
                // (um braço pode sair do retângulo da imagem) e a origem da
                // camada não anda (srcShift, como na camada vetorial).
                if (l->rig.active() && (settings.finalQuality || rigSetupLayer_.load(std::memory_order_relaxed) != id.pack())) {
                    std::vector<f32> deg;
                    std::vector<Vec2> rootMove;   // 20/12/2026: a raiz também anda (Ossos)
                    rig::sample_pose(*l, static_cast<f64>(local.value), deg, rootMove);
                    if (rig::posed(deg, rootMove)) {
                        std::vector<rig::Affine> bones;
                        rig::pose(l->rig, deg, rootMove, bones);
                        rig::SkinMesh mesh;
                        rig::build_skin(l->rig, static_cast<f32>(px->width), static_cast<f32>(px->height), 32, mesh);
                        std::vector<Vec2> moved;
                        rig::deform(mesh, bones, moved);
                        Vec2 mn{1e30f, 1e30f}, mx{-1e30f, -1e30f};
                        for (Vec2 q : moved) {
                            mn = Vec2{std::min(mn.x, q.x), std::min(mn.y, q.y)};
                            mx = Vec2{std::max(mx.x, q.x), std::max(mx.y, q.y)};
                        }
                        mn = mn - Vec2{1.0f, 1.0f};
                        mx = mx + Vec2{1.0f, 1.0f};
                        if (!mesh.tris.empty() && mx.x - mn.x < 16384.0f && mx.y - mn.y < 16384.0f) {
                            rl.source.rigImageW = px->width;
                            rl.source.rigImageH = px->height;
                            rl.source.width = static_cast<u32>(std::max(1.0f, std::ceil(mx.x - mn.x)));
                            rl.source.height = static_cast<u32>(std::max(1.0f, std::ceil(mx.y - mn.y)));
                            srcShift = Vec2{-mn.x, -mn.y};
                            rl.source.rigFirst = static_cast<u32>(out.vec.size());
                            rl.source.rigCount = static_cast<u32>(mesh.tris.size());
                            out.vec.reserve(out.vec.size() + mesh.tris.size());
                            for (u32 vi : mesh.tris)
                                out.vec.push_back(Vec4{moved[vi].x - mn.x, moved[vi].y - mn.y, mesh.uv[vi].x, mesh.uv[vi].y});
                        }
                    }
                }
                break;
            }
            case LayerKind::Shape: {
                ShapeData animated;
                const ShapeData* shp = &l->shape;
                // Tamanho, raio, lados, raio interno e contorno animáveis
                // (TrackProperty::ShapeParam, os índices de ShapeSetParam).
                if (l->shape.shapeType != kShapeVector) {
                    auto pick = [&](u32 p, f32& dst, f32 lo, f32 hi, bool round = false) {
                        const Track* tr = l->tracks.find(TrackProperty::ShapeParam, 0, p);
                        if (!tr) return;
                        if (shp != &animated) { animated = l->shape; shp = &animated; }
                        // Empty tracks retain the source's centering after
                        // its final key is frozen, without rebasing anchors.
                        if (tr->keys.empty()) return;
                        const f32 v = tr->sample_f(localF);
                        dst = std::clamp(round ? std::round(v) : v, lo, hi);
                    };
                    ShapeData& a = animated;
                    pick(1, a.cornerRadius, 0.0f, 100000.0f);
                    pick(2, a.points, 1.0f, 64.0f, true);
                    pick(3, a.innerRadius, 0.05f, 0.95f);
                    pick(4, a.strokeWidth, 0.0f, 500.0f);
                    pick(5, a.bounds.w, 1.0f, 16384.0f);
                    pick(6, a.bounds.h, 1.0f, 16384.0f);
                    // Parâmetros das formas paramétricas (7..14): a faixa é a de
                    // shape::clamp_param. Não mexem na caixa (sem srcShift).
                    bool paramAnimated = false;
                    for (u32 p = shape::kParamDepth; p < shape::kParamTotal; ++p) {
                        const Track* tr = l->tracks.find(TrackProperty::ShapeParam, 0, p);
                        if (!tr || tr->keys.empty()) continue;
                        if (f32* dst = shape::param_field(a, p)) {
                            if (shp != &animated && !paramAnimated) animated = l->shape;
                            *dst = shape::clamp_param(p, tr->sample(local));
                            paramAnimated = true;
                        }
                    }
                    if (shp == &animated) {
                        // O centro da forma continua na posição da camada
                        // mesmo com o tamanho animado (a âncora é parada).
                        srcShift = Vec2{a.bounds.w * 0.5f - l->transform.anchor.x, a.bounds.h * 0.5f - l->transform.anchor.y};
                    } else if (paramAnimated) {
                        shp = &animated;
                    }
                }
                const ShapeData& sh = *shp;
                if (sh.shapeType == kShapeVector) {
                    // Densidade provável na tela (a mesma conta do texelScale
                    // adiante): tolerância do achatamento e largura do AA.
                    const Mat4 wm = world_2d_frac(comp, *l, compositionTime);
                    const f32 want = std::min(max_scale(wm), 4.0f) * previewFactor;
                    f32 dens = 1.0f;
                    while (dens < want && dens < 4.0f) dens *= 2.0f;
                    dens = std::max(dens, texel_scale_for(want));
                    const f64 lf = localF;
                    const auto& sourceGroups = sh.vector.groups;
                    bool evaluateGroups = !l->vectorDrivers.empty();
                    for (u32 ti = 0; !evaluateGroups && ti < l->tracks.size(); ++ti)
                        evaluateGroups = l->tracks.at(ti).property == TrackProperty::VectorParam;
                    // Modifiers carry time in seconds, even with no scalar tracks.
                    evaluateGroups = evaluateGroups || std::any_of(sourceGroups.begin(), sourceGroups.end(),
                        [](const VectorGroup& g) { return !g.modifiers.empty(); });
                    std::vector<VectorGroup> evaluated;
                    if (evaluateGroups) {
                        evaluated.reserve(sourceGroups.size());
                        for (u32 gi = 0; gi < sourceGroups.size(); ++gi)
                            evaluated.push_back(vector::evaluate_group(sourceGroups[gi], l->tracks, gi, lf, comp.fps()));
                    }
                    // Morph paths are still sampled by content_hash/build_mesh at lf.
                    const auto& ev = evaluateGroups ? evaluated : sourceGroups;
                    // Progresso do desenho: o efeito corta os contornos aqui, na malha.
                    const vector::DrawProgress draw = vector_draw_progress(*l, effects_, lf, copyBgAt);
                    const u64 key = vector::content_hash(ev, lf, draw) ^ (static_cast<u64>(dens * 64.0f) * 0x9E3779B97F4A7C15ull);
                    VectorCacheEntry& ce = vectorCache_[rid.pack()];
                    if (ce.key != key || ce.lastFrame == 0) {
                        ++heavyStats_.vectorTessellations;
                        vector::VectorMesh mesh;
                        vector::build_mesh(ev, lf, dens, mesh, draw);
                        ce.verts = std::move(mesh.verts);
                        ce.paints = std::move(mesh.paints);
                        ce.min = mesh.min;
                        ce.max = mesh.max;
                        // Store texture-local positions once per mesh, including its border.
                        const Vec2 origin = ce.min - Vec2{1.0f, 1.0f};
                        for (usize vi = 0; vi + 1 < ce.verts.size(); vi += 2) {
                            ce.verts[vi].x -= origin.x;
                            ce.verts[vi].y -= origin.y;
                        }
                        ce.key = key;
                    } else {
                        ++heavyStats_.vectorCacheHits;
                    }
                    ce.lastFrame = frameNumber + 1;
                    if (ce.verts.empty()) continue;
                    // Textura = caixa do conteúdo (+1 px); a camada continua na origem dela.
                    const Vec2 mn = ce.min - Vec2{1.0f, 1.0f}, mx = ce.max + Vec2{1.0f, 1.0f};
                    rl.source.kind = LayerSource::Kind::Vector;
                    rl.source.width = static_cast<u32>(std::max(1.0f, std::ceil(mx.x - mn.x)));
                    rl.source.height = static_cast<u32>(std::max(1.0f, std::ceil(mx.y - mn.y)));
                    srcShift = Vec2{-mn.x, -mn.y};
                    rl.source.vecFirst = static_cast<u32>(out.vec.size());
                    rl.source.vecCount = static_cast<u32>(ce.verts.size() / 2);
                    out.vec.reserve(out.vec.size() + ce.verts.size() + ce.paints.size());
                    out.vec.insert(out.vec.end(), ce.verts.begin(), ce.verts.end());
                    rl.source.paintFirst = static_cast<u32>(out.vec.size());
                    out.vec.insert(out.vec.end(), ce.paints.begin(), ce.paints.end());
                    break;
                }
                // Omega aparência (P1-4): o preenchimento no instante — cor
                // animável (trilhas ShapeParam 32..35) ou degradê.
                const shape_fill::Eval fillEval = shape_fill::evaluate(*l, localF);
                const bool gradient = fillEval.kind == 1;
                const bool fill = shape_fill::paints(fillEval);
                const bool stroke = sh.strokeWidth > 0.0f && sh.strokeColor.w > 0.0f;
                if (!fill && !stroke) continue;   // nada a desenhar
                auto premul = [](Vec4 c) {
                    return Vec4{srgb_to_linear(c.x) * c.w, srgb_to_linear(c.y) * c.w, srgb_to_linear(c.z) * c.w, c.w};
                };
                rl.source.width = static_cast<u32>(std::max(1.0f, sh.bounds.w));
                rl.source.height = static_cast<u32>(std::max(1.0f, sh.bounds.h));
                if (sh.shapeType == 0 && sh.cornerRadius <= 0.0f && !stroke && !gradient) {
                    // Retângulo reto sem contorno: um clear basta (o caminho mais barato).
                    rl.source.kind = LayerSource::Kind::Solid;
                    rl.source.solid = premul(fillEval.color);
                    break;
                }
                rl.source.kind = LayerSource::Kind::Shape;
                rl.source.shapeType = sh.shapeType;
                rl.source.shapeFill = premul(fillEval.color);
                // Degradê: as duas cores (lineares, pré-multiplicadas), as pontas
                // (relativas à caixa) e o tipo + 1 (0 = sem degradê) no shape.frag.
                rl.source.shapeGrad0 = premul(fillEval.color0);
                rl.source.shapeGrad1 = premul(fillEval.color1);
                rl.source.shapeGradPoints = Vec4{fillEval.start.x, fillEval.start.y, fillEval.end.x, fillEval.end.y};
                rl.source.shapeGradInfo = Vec4{gradient ? static_cast<f32>(fillEval.type) + 1.0f : 0.0f, 0.0f, 0.0f, 0.0f};
                rl.source.shapeStroke = premul(sh.strokeColor);
                rl.source.shapeStrokeWidth = stroke ? sh.strokeWidth : 0.0f;
                {
                    const shape::SdfParams sp = shape::sdf_params(sh, fill, rl.source.shapeStrokeWidth);
                    rl.source.shapeParams = sp.shape;
                    rl.source.shapeExtra = sp.extra;
                    rl.source.shapeMore = sp.more;
                    rl.source.shapeBlob = sp.blob;
                }
                break;
            }
            case LayerKind::Model3D: {
                std::shared_ptr<const scene3d::SceneAsset> asset =
                    modelLookup_ ? modelLookup_(modelCtx_, l->model.scene) : nullptr;
                if (!asset) { mark_incomplete(__FILE__, __LINE__); continue; }
                // Explosão (Explode3D.hpp): com progresso > 0 o modelo é trocado
                // pelas peças da fratura (cache); progresso 0 = o original.
                u64 modelKey = l->model.scene.pack();
                bool explodeHollow = false;
                std::shared_ptr<const scene3d::explode3d::Fractured> explodePieces;
                if (scene3d::explode3d::find(*l)) {
                    const f64 explodeTime = static_cast<f64>(time.value) - static_cast<f64>(l->start.value)
                                          + static_cast<f64>(l->offset.value);
                    const auto active = scene3d::explode3d::resolve(*l, asset, modelKey, explodeTime, comp.fps());
                    if (active.exploding) {
                        explodePieces = active.fractured;
                        asset = scene3d::explode3d::asset_of(active.fractured);
                        modelKey = active.fractured->key;
                        explodeHollow = !(active.values.spec.thickness > 0.0f);
                    }
                }
                scene3d::SceneInstance inst;
                // Deformar 3D: a malha refinada (cache) entra no lugar e a pilha vai
                // na instância. As peças da Explosão não deformam.
                if (!explodePieces && !asset->volumetricCloud && scene3d::deform3d::active(*l)) {
                    auto stack = scene3d::deform3d::evaluate(*l, localF, comp.fps());
                    if (stack || scene3d::deform3d::animated(*l)) {
                        if (auto fine = scene3d::deform3d::refine(asset, modelKey, scene3d::deform3d::mesh_detail(*l)); fine.valid()) {
                            asset = std::move(fine.asset);
                            modelKey = fine.key;
                            inst.deform = std::move(stack);
                        }
                    }
                }
                fill_object_environment(*l, inst, static_cast<f64>(time.value) - static_cast<f64>(l->start.value)
                                                      + static_cast<f64>(l->offset.value));
                // Matriz 3D para qualquer pai (num pai 2D comum ela é a mesma
                // da 2D): o mesmo mundo que world_3d e o parentesco usam.
                if (can_share_static_pose(*l, *asset)) inst.sharedPose = static_model_pose(asset);
                if (inst.sharedPose) inst.world = world_3d_frac(comp, *l, compositionTime) * layer_from_model(l->model);
                else place_model(comp, *l, *asset, static_cast<f64>(time.value), inst, &poseWorkspace_);
                inst.layerKey = rid.pack();
                // Trocar textura 3D: a imagem de cada parte, já na GPU.
                if (scene3d::has_part_textures(*l) && imageLookup) {
                    std::vector<scene3d::PartTexture> swaps;
                    const f64 materialTime = static_cast<f64>(time.value) - static_cast<f64>(l->start.value)
                                           + static_cast<f64>(l->offset.value);
                    scene3d::collect_part_textures(*asset, *l, materialTime, swaps, comp.fps());
                    for (const scene3d::PartTexture& swap : swaps) {
                        const TextureHandle tex = scene_image_texture(
                            swap.image, imageLookup(imageCtx, AssetId::unpack(swap.image)), frameNumber);
                        if (tex.valid())
                            inst.nodeTextures.push_back(scene3d::SceneNodeTexture{swap.node, tex, swap.repeat, swap.offset, swap.rotation});
                        // Explosão: as peças levam a textura trocada do nó de onde saíram.
                        if (tex.valid() && explodePieces)
                            for (u32 piece = 0; piece < explodePieces->source.size(); ++piece)
                                if (explodePieces->source[piece] == swap.node)
                                    inst.nodeTextures.push_back(scene3d::SceneNodeTexture{
                                        explodePieces->firstFragment + piece, tex, swap.repeat, swap.offset, swap.rotation});
                    }
                }
                // 0.3.6 TEXTURA DO MATERIAL: a imagem já na GPU; a camada fica
                // pelo id e vira imagem em compose_layers (desenhada antes da
                // cena, no mesmo grafo). Camada que não vale (ela mesma, 3D,
                // sumiu) não entra: o material fica com o mapa do arquivo.
                for (const MaterialOverride& over : l->model.materials) {
                    if (!over.has_texture() || over.materialIndex >= asset->materials.size()) continue;
                    scene3d::SceneMaterialTexture own;
                    own.material = over.materialIndex;
                    own.keepColor = (over.mask & 7u) != 0;
                    if (over.textureLayer) {
                        const LayerId texLayer = LayerId::unpack(over.textureLayer);
                        const Layer* texSource = comp.layer(texLayer);
                        if (!texSource || !material_texture_source_ok(id, texLayer, *texSource)) continue;
                        own.sourceLayer = over.textureLayer;
                    } else {
                        if (!imageLookup) continue;
                        own.texture = scene_image_texture(over.textureImage,
                            imageLookup(imageCtx, AssetId::unpack(over.textureImage)), frameNumber);
                        if (!own.texture.valid()) continue;
                    }
                    inst.materialTextures.push_back(own);
                }
                inst.motionBlur = l->motionBlur;
                inst.castShadows = l->model.castShadows;
                inst.unlitColors = l->model.unlitColors;
                inst.sceneLightsFileUnlit = l->model.sceneLightsFileUnlit;
                inst.fileLobes = l->model.fileLobes;
                inst.doubleSided = model_interior_visible(l->model.interior, asset->shapeParts) || explodeHollow;
                inst.assetKey = modelKey;
                inst.asset = std::move(asset);
                inst.celBands = repeat_layout::toon_bands(*l, localF);
                if (inst.asset && inst.asset->volumetricCloud)
                    inst.cloud = scene3d::cloud3d::evaluate(*l, localF, comp.fps());
                // EFEITOS DA CAMADA (Raios de luz, Brilho, Reflexo de lente...)
                // num modelo / texto 3D / forma 3D: valem sobre o RESULTADO 3D
                // desta camada. Ela ganha uma cena só dela (do tamanho da
                // composição: px da camada = px da composição, como a camada de
                // ajuste) e os efeitos rodam nessa imagem. Antes o grupo saía
                // sem plano e os efeitos não faziam nada. Layout de texto/forma
                // 3D, animadores e ajudantes são identidade no plano: sem efeito
                // de imagem, o modelo continua no grupo compartilhado como antes.
                if (effects_ && !l->effects.empty() && l->modelEffects) {
                    if (out.plans.size() <= used) out.plans.emplace_back();
                    LayerPlacement pl;
                    pl.compFromLayer = Mat4::identity();
                    pl.compWidth = pl.layerWidth = out.compWidth;
                    pl.compHeight = pl.layerHeight = out.compHeight;
                    EffectGraph::plan_f(*l, *effects_, localF, previewFactor, pl, this, out.plans[used], fps, &comp);
                    sceneFx = !out.plans[used].empty() || out.plans[used].hasFold;
                    if (!sceneFx) out.plans[used].clear();
                }
                const bool copied = scene3d::copies3d::active(*l, *inst.asset);
                auto appendModel = [&](scene3d::SceneFrame& scene) {
                    if (!copied) {
                        scene.instances.push_back(std::move(inst));
                        return;
                    }
                    if (!inst.sharedPose) {
                        auto pose = std::make_shared<scene3d::SceneInstance>();
                        pose->nodeWorld = std::move(inst.nodeWorld);
                        pose->jointMatrices = std::move(inst.jointMatrices);
                        pose->skinJointOffset = std::move(inst.skinJointOffset);
                        pose->morphWeights = std::move(inst.morphWeights);
                        pose->materials = std::move(inst.materials);
                        pose->nodeOpacity = std::move(inst.nodeOpacity);
                        pose->nodeFill = std::move(inst.nodeFill);
                        pose->outlineNdc = inst.outlineNdc;
                        pose->outlineColor = inst.outlineColor;
                        inst.sharedPose = std::move(pose);
                    }
                    std::vector<scene3d::copies3d::Copy> copies;
                    scene3d::copies3d::evaluate(comp, *l, *inst.asset, compositionTime,
                        model_access(comp, modelLookup_, modelCtx_, &poseWorkspace_), copies);
                    scene.instances.reserve(scene.instances.size() + copies.size());
                    for (u32 index = 0; index < copies.size(); ++index) {
                        scene3d::SceneInstance& copy = scene.instances.emplace_back(inst);
                        copy.replicaIndex = index + 1;
                        place_replica(copy, l->model, copies[index]);
                    }
                };
                if (groupOpen && !out.scenes.empty() && !sceneFx && !clipInvolved) {
                    appendModel(out.scenes.back());
                    continue;   // entra no grupo aberto; nenhuma layer nova na pilha
                }
                // Com efeitos o objeto sai da cena comum, mas o chão fica nela (os
                // efeitos não podem pegar o chão). Sem cena aberta, ela nasce aqui,
                // por baixo: é onde caem a sombra e o reflexo dele (ver o recorte
                // entre grupos, depois do laço).
                if (sceneFx && !clipInvolved && comp.floor().mode != 0 && !(groupOpen && !out.scenes.empty())) {
                    out.scenes.emplace_back();
                    RenderLayer floorGroup;
                    floorGroup.id = rid;
                    floorGroup.source.kind = LayerSource::Kind::Scene3D;
                    floorGroup.source.sceneGroup = static_cast<u32>(out.scenes.size() - 1);
                    floorGroup.source.width = out.compWidth;
                    floorGroup.source.height = out.compHeight;
                    floorGroup.compFromLayer = Mat4::identity();
                    floorGroup.texelScale = previewFactor;
                    EffectPlan objectFx = std::move(out.plans[used]);
                    out.plans[used].clear();
                    out.layers.push_back(std::move(floorGroup));
                    ++used;
                    if (out.plans.size() <= used) out.plans.emplace_back();
                    out.plans[used] = std::move(objectFx);
                }
                out.scenes.emplace_back();
                appendModel(out.scenes.back());
                rl.source.kind = LayerSource::Kind::Scene3D;
                rl.source.sceneGroup = static_cast<u32>(out.scenes.size() - 1);
                if (sceneFx) fxSceneGroups.push_back(rl.source.sceneGroup);
                rl.source.width = out.compWidth;
                rl.source.height = out.compHeight;
                rl.compFromLayer = Mat4::identity();
                rl.texelScale = previewFactor;
                // Com efeitos a cena é só desta camada: o 3D seguinte abre outra
                // (os efeitos não podem pegar os vizinhos).
                groupOpen = !sceneFx && !clipInvolved;
                break;
            }
            case LayerKind::Camera:
            case LayerKind::Light:
                continue;   // não desenham; entram na cena depois do laço
            case LayerKind::Text: {
                TextData captionText;
                TrackSet captionTracks;
                const TextData* textData = &l->text;
                const TrackSet* textTracks = &l->tracks;
                if (!l->captions.empty()) {
                    const auto* segment = text::active_caption(l->captions, local.value);
                    if (!segment) continue;
                    captionText = l->text;
                    captionTracks = l->tracks;
                    text::resolve_caption_block(l->captionOptions, *segment, std::min(comp.width(), comp.height()),
                                                captionText, captionTracks, fps);
                    const auto motion = segment->look ? segment->look->motion : l->captionOptions.motion;
                    if (motion != text::CaptionMotion::None) {
                        captionMotion = text::evaluate_caption_motion(motion, segment->start, segment->end, localF, fps);
                        captionEm = captionText.size;
                    }
                    textData = &captionText; textTracks = &captionTracks;
                } else if (l->captionOptions.motion != text::CaptionMotion::None) {
                    captionMotion = text::evaluate_caption_motion(l->captionOptions.motion, l->offset.value,
                        l->offset.value + l->end.value - l->start.value, localF, fps);
                    captionEm = l->text.size;
                }
                if (captionMotion.opacity <= 0.0f) continue;
                // AE animation (v68): o key do texto-fonte congelado no instante
                // (conteúdo, trechos e estilo). Prévia e export passam por aqui.
                TextData sourceText;
                const bool sourceKeyed = l->captions.empty() && text::apply_source_text(*textData, local.value, sourceText);
                if (sourceKeyed) textData = &sourceText;
                // v70: a expressão do texto-fonte troca o conteúdo no instante.
                TextData expressionText;
                if (l->captions.empty() && l->text.sourceExpression && l->text.sourceExpressionEnabled) {
                    expressionText = *textData;
                    if (expr::apply_source_expression(*l, localF, expressionText)) textData = &expressionText;
                }
                TextData evaluatedTracking;
                bool trackingDriven = false;
                if (const Track* tracking = textTracks->find(TrackProperty::TextTracking); tracking && tracking->driven()) {
                    evaluatedTracking = *textData;
                    evaluatedTracking.tracking = std::clamp(tracking->value_or_f(localF, textData->tracking), -1000.f, 1000.f);
                    textData = &evaluatedTracking;
                    trackingDriven = true;
                }
                // 0.4.6: texto dinâmico (contador/timecode) no instante.
                TextData dynamicText;
                if (textData->dynamic) {
                    std::string expanded = text::expand_dynamic(*textData, localF,
                        static_cast<f64>(l->end.value - l->start.value), layerTimeF, fps);
                    if (expanded != textData->content) {
                        dynamicText = *textData;
                        dynamicText.content = std::move(expanded);
                        textData = &dynamicText;
                    }
                }
                const auto font = text::FontManager::instance().font_for(*textData);
                if (!font || textData->content.empty() || (textData->color.w <= 0.0f && textData->strokeWidth <= 0.0f)) continue;
                const TextData& T = *textData;
                // Animadores de CAMADA por letra/palavra/linha entram no mesmo GlyphAnim.
                const bool unitAnim = layeranim::has_units(*l);
                const bool textEffect = text::has_rig_animators(T);
                const bool animated = text::has_animators(T) || unitAnim;
                // O contorno cabe na distância do atlas (16 px da base × escala).
                const f32 strokeMax = text::kGlyphSpread * std::max(1.0f, T.size) / text::kGlyphBasePx - 1.0f;
                const f32 stroke = std::clamp(T.strokeWidth, 0.0f, std::max(0.0f, strokeMax));
                // Margem: contorno, fundo, sombra e o quanto os animadores podem
                // levar uma letra para fora da caixa (maior valor parado/keyframe).
                f32 pad = stroke > 0.0f ? stroke + 2.0f : 2.0f;
                if (T.background) pad = std::max(pad, std::max(0.0f, T.backgroundPadding) + 2.0f);
                if (T.shadow) {
                    pad = std::max(pad, std::max(std::fabs(T.shadowOffset.x), std::fabs(T.shadowOffset.y)) + std::max(0.0f, T.shadowBlur) + stroke + 2.0f);
                }
                if (animated) {
                    auto maxAbs = [&](u32 ai, u32 p, f32 v) {
                        f32 m = std::fabs(v);
                        if (const Track* tr = textTracks->find(TrackProperty::TextAnimParam, ai, p)) {
                            for (const Keyframe& k : tr->keys) m = std::max(m, std::fabs(k.value));
                            // Expressão: o limite dos keyframes não vale; mede o valor do quadro.
                            if (tr->has_expression()) m = std::max(m, std::fabs(tr->value_or(local, v)));
                        }
                        return m;
                    };
                    f32 extra = 0;
                    for (u32 ai = 0; ai < T.animators.size(); ++ai) {
                        const TextAnimator& a = T.animators[ai];
                        if (!a.enabled) continue;
                        if (a.motion) { extra += text::motion_padding(a, ai, *textTracks, T.size, T.content.size()); continue; }
                        if (a.props & kTextPropPosition) extra += std::max({maxAbs(ai, text::kPosX, a.position.x), maxAbs(ai, text::kPosY, a.position.y), maxAbs(ai, text::kPosZ, a.position.z) * 0.5f});
                        if (a.props & kTextPropScale) extra += T.size * std::max(0.0f, std::max(maxAbs(ai, text::kScaleX, a.scale.x), maxAbs(ai, text::kScaleY, a.scale.y)) / 100.0f - 1.0f);
                        if (a.props & kTextPropRotation) extra += T.size * 0.5f;
                        if (a.props & kTextPropBlur) extra += maxAbs(ai, text::kBlur, a.blur) * 2.0f;
                        if (a.props & kTextPropStrokeWidth) extra += std::min(std::max(0.0f, strokeMax), maxAbs(ai, text::kStrokeWidth, a.strokeWidth));
                        if (a.props & kTextPropTracking) extra += maxAbs(ai, text::kTracking, a.tracking) * static_cast<f32>(std::min<usize>(T.content.size(), 200));
                    }
                    pad += std::min(extra, 4000.0f);
                }
                if (unitAnim) pad += layeranim::glyph_padding(*l, T.size, T.content.size());
                if (textEffect) {
                    const auto extent = text::measure(*font, T);
                    pad += text::rig_padding(*l, localF, std::max(extent.width, extent.height));
                }
                // Deslocamento de caractere troca as letras antes do layout.
                TextData shaped;
                const TextData* src = &T;
                if (animated) {
                    if (text::has_content_animators(T)) {
                        shaped = T;
                        text::apply_text_content(T, *textTracks, localF, fps, shaped);
                        src = &shaped;
                    }
                }
                text::TextLayout L;
                const Mat4 shownWorld = world_3d_frac(comp, *l, compositionTime);
                const f32 shownScale = std::max(Vec3{shownWorld.col[0].x, shownWorld.col[0].y, shownWorld.col[0].z}.length(),
                                                Vec3{shownWorld.col[1].x, shownWorld.col[1].y, shownWorld.col[1].z}.length());
                if (!text::layout_quads(*font, *src, pad, L, T.size * shownScale)) continue;
                {
                    const f32 s = pad - (T.strokeWidth > 0.0f ? T.strokeWidth + 2.0f : 2.0f);   // a mesma margem de recenter_text
                    srcShift = l->captions.empty() ? Vec2{s, s} : Vec2{L.width * .5f - l->transform.anchor.x, L.height * .5f - l->transform.anchor.y};
                    // Texto-fonte com key: a âncora é a do texto de base. O ponto
                    // de alinhamento do texto do key cai no do texto de base
                    // (centralizado cresce pelos dois lados, como no AE) e a
                    // margem do contorno do key não empurra as letras.
                    // Letter spacing com keyframes (ou expressão) vale o mesmo:
                    // a âncora é a do espaçamento parado, então sem isto o texto
                    // centralizado crescia só para a direita durante a animação.
                    if (sourceKeyed || (trackingDriven && l->captions.empty())) {
                        const TextData& base = l->text;
                        const f32 strokeDelta = (T.strokeWidth > 0.0f ? T.strokeWidth + 2.0f : 2.0f)
                                              - (base.strokeWidth > 0.0f ? base.strokeWidth + 2.0f : 2.0f);
                        srcShift = srcShift + Vec2{strokeDelta, strokeDelta};
                        if (T.boxMode == 0) {
                            const auto baseFont = text::FontManager::instance().font_for(base);
                            const f32 wb = baseFont ? text::measure(*baseFont, base).width : 0.0f;
                            const f32 wk = text::measure(*font, T).width;
                            auto at = [](u32 align, f32 w) { return align == 1 ? w * 0.5f : align == 2 ? w : 0.0f; };
                            srcShift.x -= at(base.alignment, wb) - at(T.alignment, wk);
                        }
                    }
                }
                rl.source.kind = LayerSource::Kind::Text;
                rl.source.width = static_cast<u32>(std::ceil(L.width));
                rl.source.height = static_cast<u32>(std::ceil(L.height));
                // 0.5.2 PREENCHIMENTO COM TEXTURA: os parâmetros num registro do
                // mesmo buffer, ANTES dos glifos da camada (fora do intervalo
                // desenhado); cada glifo do preenchimento aponta para ele
                // (extra.z = 1, extra.y = distância até o registro). Imagem que
                // não carregou: a cor lisa (nenhum registro).
                i64 textureRecord = -1;
                if (T.texture.active()) {
                    const TextTexture tt = sanitized(T.texture);
                    TextureHandle fillImage{};
                    f32 aspect = 1.0f;
                    if (tt.kind == kTextTextureImage) {
                        const ImagePixels* px = imageLookup ? imageLookup(imageCtx, AssetId::unpack(tt.image)) : nullptr;
                        if (px && px->width && px->height) {
                            fillImage = scene_image_texture(tt.image, px, frameNumber);
                            aspect = static_cast<f32>(px->width) / static_cast<f32>(px->height);
                        }
                    }
                    if (tt.kind != kTextTextureImage || fillImage.valid()) {
                        GlyphInstance rec;
                        rec.rect = Vec4{tt.kind == kTextTextureImage ? 0.0f : static_cast<f32>(tt.kind), tt.scale,
                                        tt.rotation * kDeg2Rad, static_cast<f32>(tt.mapping)};
                        rec.uv = Vec4{tt.offset.x, tt.offset.y, tt.contrast, tt.brightness};
                        rec.fill = tt.tint;
                        rec.stroke = Vec4{text_texture_phase(tt, localF / fps), tt.relief,
                                          tt.lightAngle * kDeg2Rad, static_cast<f32>(tt.seed)};
                        rec.xform.col[0] = Vec4{L.pad + L.contentWidth * 0.5f, L.pad + L.contentHeight * 0.5f,
                                                std::max(1.0f, T.size), fillImage.valid() ? 1.0f : 0.0f};
                        rec.xform.col[1] = Vec4{tt.stroke ? 1.0f : 0.0f, aspect, std::max(1.0f, L.contentWidth),
                                                std::max(1.0f, L.contentHeight)};
                        rec.xform.col[2] = Vec4{0, 0, 0, 0};
                        rec.xform.col[3] = Vec4{0, 0, 0, 0};
                        textureRecord = static_cast<i64>(out.glyphs.size());
                        out.glyphs.push_back(rec);
                        rl.source.textFillImage = fillImage;
                    }
                }
                const auto prism = effects_ ? text::prepare_prism(*l, L, *effects_, localF, out.glyphs)
                                            : text::PrismDrawData{};
                const bool prismMoves = !prism.transforms.empty();
                rl.source.glyphFirst = static_cast<u32>(out.glyphs.size());
                // Perspectiva do 3D por caractere: a distância da câmera padrão.
                rl.source.textPersp = Vec4{L.width * 0.5f, L.height * 0.5f, static_cast<f32>(std::max(1u, comp.height())) * 1.2f, 0};
                if (!wants_3d(comp, *l, time) && std::any_of(T.animators.begin(), T.animators.end(), [](const TextAnimator& a) { return a.enabled && a.aeModel != 0 && a.rig == 0; })) {
                    // 3D por letra sem câmera: a câmera padrão do After Effects (39,6° na largura, no centro da composição).
                    const Mat4 layerToComp = world_2d_frac(comp, *l, compositionTime);
                    const f32 det = layerToComp.col[0].x * layerToComp.col[1].y - layerToComp.col[1].x * layerToComp.col[0].y;
                    if (std::fabs(det) > 1e-6f) {
                        const f32 cx = static_cast<f32>(comp.width()) * 0.5f - layerToComp.col[3].x, cy = static_cast<f32>(comp.height()) * 0.5f - layerToComp.col[3].y;
                        rl.source.textPersp = Vec4{(cx * layerToComp.col[1].y - cy * layerToComp.col[1].x) / det, (cy * layerToComp.col[0].x - cx * layerToComp.col[0].y) / det,
                                                   static_cast<f32>(std::max(1u, comp.width())) * 0.5f / std::tan(19.8f * kDeg2Rad), 0};
                    }
                }
                auto lin = [](Vec4 c) { return Vec4{srgb_to_linear(c.x), srgb_to_linear(c.y), srgb_to_linear(c.z), c.w}; };
                const Vec4 strokeCol = lin(T.strokeColor);
                std::vector<text::GlyphUnits> units(L.quads.size());
                for (usize g = 0; g < L.quads.size(); ++g) units[g] = text::GlyphUnits{L.quads[g].charIndex, L.quads[g].wordIndex, L.quads[g].lineIndex};
                // Desfoque de movimento POR LETRA: um conjunto de glifos por instante do obturador.
                u32 sets = 1;
                ShutterPlan textShutter;
                if (animated && l->motionBlur && comp.motion_blur().enabled && comp.motion_blur().shutterAngle > 0.0f) {
                    const MotionBlurSettings& mb = comp.motion_blur();
                    textShutter = shutter_window(mb, l->transform.motionBlurAmount);
                    if (textShutter.duration > 0)
                        sets = shutter_sample_count(mb, settings.finalQuality, effective_quality(settings).motionBlurSamples, 0, true);
                }
                // Texto no caminho: cada letra vai para o seu ponto do caminho-guia
                // (pelo centro do avanço), girada pela tangente. O animador age
                // antes, no lugar de origem da letra.
                std::vector<Mat4> onPath;
                if (T.pathLayer != 0 || T.pathMask != kInvalidIndex) {
                    vector::Contour C;
                    bool havePath = false;
                    const Mask* pathMask = nullptr;
                    for (const Mask& m : l->masks) if (m.id == T.pathMask) { pathMask = &m; break; }
                    if (pathMask) {
                        // Máscara desta camada: os pontos já estão no espaço da camada.
                        std::vector<MaskPoint> points;
                        std::vector<Vec4> edges;
                        mask::evaluate_path(*pathMask, localF, points);
                        mask::flatten(points, pathMask->closed, 0.1f, srcShift, edges);
                        C.closed = pathMask->closed;
                        for (const Vec4& e : edges) C.pts.push_back(Vec2{e.x, e.y});
                        if (!pathMask->closed && !edges.empty()) C.pts.push_back(Vec2{edges.back().z, edges.back().w});
                        havePath = C.pts.size() >= 2;
                    } else if (T.pathMask == kInvalidIndex && T.pathLayer != 0) {
                        const Layer* guide = comp.layer(LayerId::unpack(T.pathLayer));
                        if (guide && guide != l && guide->kind == LayerKind::Shape && guide->shape.shapeType == kShapeVector
                            && vector::guide_contour(guide->shape.vector, guide->tracks, static_cast<f64>(guide->local_time(time).value), C)) {
                            auto aff = [](const Mat4& mm) { return vector::Affine2{mm.col[0].x, mm.col[0].y, mm.col[1].x, mm.col[1].y, mm.col[3].x, mm.col[3].y}; };
                            // Guia → composição → camada de texto → textura do texto.
                            const vector::Affine2 toText = aff(layer_world_matrix(comp, *l, time)).inverse() * aff(layer_world_matrix(comp, *guide, time));
                            for (Vec2& p : C.pts) p = toText.apply(p) + srcShift;
                            havePath = true;
                        }
                    }
                    if (havePath) {
                        f32 base0 = 0.0f;
                        for (const text::GlyphQuad& q : L.quads) if (q.lineIndex == 0) { base0 = q.baseline; break; }
                        // Margens animáveis (trilhas próprias; parado = os valores da camada).
                        auto margin = [&](TrackProperty p, f32 fallback) {
                            const Track* tr = textTracks->find(p);
                            const f32 v = tr && tr->driven() ? tr->value_or(local, fallback) : fallback;
                            return std::isfinite(v) ? std::clamp(v, -100000.0f, 100000.0f) : fallback;
                        };
                        const f32 firstMargin = margin(TrackProperty::TextPathFirstMargin, T.pathOffset);
                        const f32 lastMargin = margin(TrackProperty::TextPathLastMargin, T.pathLastMargin);
                        // Centro de cada letra ao longo do caminho, linha a linha.
                        std::vector<f64> along(L.quads.size(), 0.0);
                        if (T.pathLegacyLayout) {
                            for (usize g = 0; g < L.quads.size(); ++g)
                                along[g] = static_cast<f64>(firstMargin) + static_cast<f64>(L.quads[g].penX + L.quads[g].advance * 0.5f - L.pad);
                        } else {
                            const f64 pathLength = vector::length_of(C);
                            const u32 lines = std::max(1u, L.lines);
                            std::vector<f32> lo(lines, 1e30f), hi(lines, -1e30f);
                            for (const text::GlyphQuad& q : L.quads) {
                                const u32 li = std::min(q.lineIndex, lines - 1);
                                lo[li] = std::min(lo[li], q.penX);
                                hi[li] = std::max(hi[li], q.penX + q.advance);
                            }
                            std::vector<f32> xs;
                            std::vector<usize> members;
                            std::vector<f64> placed;
                            for (u32 li = 0; li < lines; ++li) {
                                if (lo[li] > hi[li]) continue;
                                xs.clear(); members.clear();
                                for (usize g = 0; g < L.quads.size(); ++g) {
                                    if (std::min(L.quads[g].lineIndex, lines - 1) != li) continue;
                                    members.push_back(g);
                                    xs.push_back(L.quads[g].penX + L.quads[g].advance * 0.5f - lo[li]);
                                }
                                placed.assign(xs.size(), 0.0);
                                vector::path_line_positions(pathLength, firstMargin, lastMargin, T.alignment, T.pathForceAlign,
                                                            xs.data(), xs.size(), hi[li] - lo[li], placed.data());
                                for (usize i = 0; i < members.size(); ++i) along[members[i]] = placed[i];
                            }
                        }
                        onPath.assign(L.quads.size(), Mat4::identity());
                        for (usize g = 0; g < L.quads.size(); ++g) {
                            const text::GlyphQuad& q = L.quads[g];
                            const f32 xc = q.penX + q.advance * 0.5f;
                            Vec2 pos;
                            f32 ang = 0.0f;
                            if (!vector::place_on_path_at(C, along[g], T.pathReverse, T.pathPerpendicular, q.baseline - base0, pos, ang)) {
                                onPath.clear();
                                break;
                            }
                            onPath[g] = Mat4::translation(Vec3{pos.x, pos.y, 0}) * Mat4::from_quat(Quat::from_axis_angle(Vec3{0, 0, 1}, ang * kDeg2Rad))
                                      * Mat4::translation(Vec3{-xc, -q.baseline, 0});
                        }
                    }
                }
                auto pathM = [&](usize g) { return onPath.empty() ? Mat4::identity() : onPath[g]; };
                // A span or a fit-to-box layout can make individual glyphs
                // smaller than T.size. Their distance field shrinks too; a
                // wider stroke would turn the entire atlas cell into a box.
                auto glyphStroke = [&](const text::GlyphQuad& q, const text::GlyphAnim& a) {
                    return std::clamp(stroke + a.strokeAdd, 0.0f, std::max(0.0f, text::kGlyphSpread * q.k - 1.0f));
                };
                const bool outlinePass = stroke > 0 || std::any_of(T.animators.begin(), T.animators.end(),
                    [](const TextAnimator& a) { return a.enabled && (a.props & kTextPropStrokeWidth); });
                std::vector<text::GlyphAnim> anim;
                const Vec4 emptyBounds{1e30f, 1e30f, -1e30f, -1e30f};
                std::vector<Vec4> wordBounds(std::max(1u, L.words), emptyBounds), lineBounds(std::max(1u, L.lines), emptyBounds);
                Vec4 allBounds = emptyBounds;   // 0.4.6: agrupamento "Tudo" do Text Animator Pro
                for (const auto& q : L.quads) {
                    auto extend = [&](Vec4& b) { b.x = std::min(b.x, q.x0); b.y = std::min(b.y, q.y0); b.z = std::max(b.z, q.x1); b.w = std::max(b.w, q.y1); };
                    if (q.wordIndex < wordBounds.size()) extend(wordBounds[q.wordIndex]);
                    if (q.lineIndex < lineBounds.size()) extend(lineBounds[q.lineIndex]);
                    extend(allBounds);
                }
                auto glyphMatrix = [&](const text::GlyphQuad& q, const text::GlyphAnim& a) {
                    f32 x0 = q.x0, x1 = q.x1, y0 = q.y0, y1 = q.y1;
                    const Vec4* group = a.anchorGrouping == 1 && q.wordIndex < wordBounds.size() ? &wordBounds[q.wordIndex]
                                  : a.anchorGrouping == 2 && q.lineIndex < lineBounds.size() ? &lineBounds[q.lineIndex]
                                  : a.anchorGrouping == 3 ? &allBounds : nullptr;
                    if (group) {
                        x0 = group->x; y0 = group->y; x1 = group->z; y1 = group->w;
                    }
                    // Alinhamento do agrupamento (Pro): −1..1 da meia caixa a partir do centro.
                    Vec3 pivot{(x0 + x1) * 0.5f + a.groupAlign.x * (x1 - x0) * 0.5f,
                               (y0 + y1) * 0.5f + a.groupAlign.y * (y1 - y0) * 0.5f, 0};
                    if (a.aeModel) {
                        // Medido no After Effects: centro do avanço (sem o tracking) na linha de
                        // base; palavra e linha na linha de base; "tudo" no centro da caixa. Em Y,
                        // 100 % de alinhamento andam 1,2 altura do H, em qualquer agrupamento.
                        const f32 own = std::max(0.0f, q.advance - T.tracking * T.size / 1000.0f);
                        f32 cx = q.penX + own * 0.5f, half = own * 0.5f;
                        if (group) { cx = (x0 + x1) * 0.5f; half = std::max(0.0f, (x1 - x0) * 0.5f - text::kGlyphSpread * q.k); }
                        const f32 cy = a.anchorGrouping == 3 ? (y0 + y1) * 0.5f : q.baseline;
                        pivot = Vec3{cx + a.groupAlign.x * half, cy + a.groupAlign.y * L.capHeight * 1.2f, 0};
                    }
                    // Ponto de âncora (Pro): o glifo sai do lugar por −âncora e
                    // gira/escala em volta de pivô + âncora.
                    const Vec3 anchor{a.anchor.x, a.anchor.y, 0};
                    Mat4 m = Mat4::translation(pivot + a.translate + Vec3{a.trackingShift, 0, 0});
                    if (a.rotation.x != 0 || a.rotation.y != 0 || a.rotation.z != 0)
                        m = m * Mat4::from_quat(Quat::from_euler_zyx(a.rotation.x * kDeg2Rad, a.rotation.y * kDeg2Rad, a.rotation.z * kDeg2Rad));
                    m = m * a.skewTransform;
                    return m * Mat4::scale(Vec3{a.scale.x, a.scale.y, 1}) * Mat4::translation(-pivot - anchor);
                };
                // O After Effects mistura a opacidade por letra em gama; aqui a composição é em
                // luz linear. Sem saber o fundo, supõe contraste: texto claro sobre escuro, e o inverso.
                auto shownOpacity = [](const text::GlyphAnim& a, const text::GlyphQuad& g) {
                    if (!a.aeModel || a.opacity <= 0.0f || a.opacity >= 1.0f) return a.opacity;
                    const f32 luma = std::clamp(0.2126f * g.color.x + 0.7152f * g.color.y + 0.0722f * g.color.z, 0.0f, 1.0f);
                    const f32 light = std::pow(a.opacity, 2.2f), dark = 1.0f - std::pow(1.0f - a.opacity, 2.2f);
                    return dark + (light - dark) * luma;
                };
                std::vector<Mat4> textTransforms;
                auto evaluateGlyphs = [&](f64 lt) {
                    text::evaluate_text_animators(T, *textTracks, lt, fps, units, L.chars, L.words, L.lines, anim);
                    if (unitAnim) {
                        const f32 align = T.alignment == 1 ? .5f : T.alignment == 2 ? 1.f : 0.f;
                        layeranim::apply_to_glyphs(*l, lt, fps, units, L.chars, L.words, L.lines, align, anim);
                    }
                    if (textEffect) text::evaluate_text_rigs(*l, lt, L, anim, textTransforms);
                };
                if (sets > 1) {
                    std::vector<std::array<Vec2, 4>> previous(L.quads.size());
                    std::vector<std::array<f64, 4>> distance(L.quads.size());
                    f64 travel = 0;
                    // `travel` is the combined path, which is zero when a glyph
                    // move and a layer move cancel: those still need every instant.
                    std::vector<text::GlyphAnim> firstAnim;
                    std::vector<Mat4> firstRig;
                    bool glyphsChange = false;
                    // Glyphs, not meshes, dominate this probe. Preview still
                    // samples both shutter ends but does less work per letter.
                    const u32 probes = settings.finalQuality ? 17u : 9u;
                    const bool projected = wants_3d(comp, *l, time);
                    for (u32 p = 0; p < probes; ++p) {
                        const f64 unit = p == 0 || p + 1 == probes ? static_cast<f64>(p) / (probes - 1)
                            : (p + .23 * std::sin(p * 2.399963229728653)) / (probes - 1);
                        const f64 offset = textShutter.begin + textShutter.duration * unit;
                        evaluateGlyphs(local.value + offset);
                        if (p == 0) { firstAnim = anim; firstRig = textTransforms; }
                        else if (!glyphsChange) {
                            const auto same = [](f32 x, f32 y) { return std::abs(x - y) <= 1e-4f; };
                            const auto same2 = [&](const Vec2& x, const Vec2& y) { return same(x.x, y.x) && same(x.y, y.y); };
                            const auto same3 = [&](const Vec3& x, const Vec3& y) { return same(x.x, y.x) && same(x.y, y.y) && same(x.z, y.z); };
                            const auto same4 = [&](const Vec4& x, const Vec4& y) { return same(x.x, y.x) && same(x.y, y.y) && same(x.z, y.z) && same(x.w, y.w); };
                            glyphsChange = firstAnim.size() != anim.size() || firstRig.size() != textTransforms.size();
                            for (usize g = 0; g < anim.size() && !glyphsChange; ++g) {
                                const text::GlyphAnim& x = firstAnim[g];
                                const text::GlyphAnim& y = anim[g];
                                glyphsChange = !same3(x.translate, y.translate) || !same2(x.scale, y.scale) || !same3(x.rotation, y.rotation)
                                    || !same(x.skew, y.skew) || !same2(x.anchor, y.anchor) || !same2(x.groupAlign, y.groupAlign)
                                    || !same(x.trackingShift, y.trackingShift) || !same(x.opacity, y.opacity) || !same(x.blur, y.blur)
                                    || !same(x.strokeAdd, y.strokeAdd) || !same(x.fillOpacity, y.fillOpacity)
                                    || !same(x.strokeOpacity, y.strokeOpacity) || !same4(x.fill, y.fill) || !same4(x.stroke, y.stroke);
                            }
                            for (usize g = 0; g < textTransforms.size() && !glyphsChange; ++g)
                                for (u32 c = 0; c < 4 && !glyphsChange; ++c) glyphsChange = !same4(firstRig[g].col[c], textTransforms[g].col[c]);
                        }
                        const f64 t = time.value + offset;
                        const Mat4 world = (projected
                            ? (settings.sceneEditor.enabled && !settings.finalQuality
                                ? scene_editor_projection(out.compWidth, out.compHeight, settings.sceneEditor)
                                : comp_view_projection_frac(comp, t, out.compWidth, out.compHeight)) * world_3d_frac(comp, *l, t)
                            : world_2d_frac(comp, *l, t)) * Mat4::translation(Vec3{-srcShift.x, -srcShift.y, 0});
                        for (usize g = 0; g < L.quads.size(); ++g) {
                            const auto& q = L.quads[g];
                            const Mat4 matrix = world * pathM(g) * (prismMoves ? prism.transforms[g] : Mat4::identity())
                                * (textEffect ? textTransforms[g] : Mat4::identity()) * glyphMatrix(q, anim[g]);
                            const Vec4 corners[4]{{q.x0,q.y0,0,1},{q.x1,q.y0,0,1},{q.x0,q.y1,0,1},{q.x1,q.y1,0,1}};
                            for (u32 c = 0; c < 4; ++c) {
                                const Vec4 v = matrix * corners[c];
                                if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.w) || v.w < 1e-5f) { travel = ShutterPlan::kUnmeasuredPath; continue; }
                                const Vec2 point{v.x / v.w, v.y / v.w};
                                if (p) distance[g][c] += (point - previous[g][c]).length() * previewFactor;
                                previous[g][c] = point;
                                travel = std::max(travel, distance[g][c]);
                            }
                        }
                    }
                    sets = shutter_sample_count(comp.motion_blur(), settings.finalQuality,
                        effective_quality(settings).motionBlurSamples, travel, glyphsChange);
                    // With effects each instant covers the whole animator canvas
                    // (no crop) and may run the chain again: unbounded here, it
                    // stalled the preview on the phone. Export keeps every sample.
                    if (!settings.finalQuality) sets = std::min(sets, l->effects.empty() ? 12u : 6u);
                }
                // Charge the same frame allowance as 3D samples, including
                // already prepared children. No admission means no allocation.
                const u64 bytesPerSet = (static_cast<u64>(L.quads.size()) * (1u + (T.shadow ? 1u : 0u) + (outlinePass ? 1u : 0u)) + 1u) * sizeof(GlyphInstance);
                const u32 admitted = static_cast<u32>(std::min<u64>(ShutterPlan::kHardLimit,
                    exposureBytesRemaining_ / std::max<u64>(1, bytesPerSet)));
                if (sets > admitted) {
                    // 1.1.6 (E4-9 "final frame exceeds its resource budget" no
                    // export): o texto com motion blur que não cabia inteiro
                    // zerava o quadro e o export parava em todo degrau. Agora
                    // sai com as amostras que cabem e as telas avisam
                    // (kReducedMotionBlur -> kExportBlurReduced); sem nenhuma,
                    // ainda é falta de memória.
                    if (settings.finalQuality && admitted == 0) {
                        mark_incomplete_memory(__FILE__, __LINE__);
                        sets = 0;
                    } else {
                        sets = std::max(1u, admitted);
                        if (settings.finalQuality) reductions_ |= kReducedMotionBlur;
                    }
                }
                exposureBytesRemaining_ -= std::min(exposureBytesRemaining_, bytesPerSet * sets);
                textShutter.count = sets;
                for (u32 si = 0; si < sets; ++si) {
                    const f64 lt = localF + (sets > 1 ? textShutter.offset(si) : 0.0);
                    evaluateGlyphs(lt);
                    // Composite each instant at full opacity, then average its
                    // premultiplied result. Weighting glyphs changes their overlap.
                    const f32 w = 1.0f;
                    // Fundo (caixa arredondada atrás do texto): uv.x < 0 marca "sólido".
                    if (T.background && T.backgroundColor.w > 0.0f && onPath.empty()) {
                        const f32 bp = std::max(0.0f, T.backgroundPadding);
                        GlyphInstance b;
                        b.rect = Vec4{L.pad - bp, L.pad - bp, L.pad + L.contentWidth + bp, L.pad + L.contentHeight + bp};
                        b.uv = Vec4{-1.0f, std::max(0.0f, T.backgroundRadius), 0, 0};
                        b.fill = lin(T.backgroundColor);
                        b.fill.w *= w;
                        b.misc = Vec4{0, 0, 1, 0};
                        out.glyphs.push_back(b);
                    }
                    // Sombra: os mesmos glifos (com a animação), deslocados, desfocados pelo SDF.
                    if (T.shadow && T.shadowColor.w > 0.0f) {
                        const Vec4 sc = lin(T.shadowColor);
                        for (usize g = 0; g < L.quads.size(); ++g) {
                            const text::GlyphQuad& q = L.quads[g];
                            const text::GlyphAnim& a = anim[g];
                            GlyphInstance gi;
                            gi.rect = Vec4{q.x0, q.y0, q.x1, q.y1};
                            gi.uv = Vec4{q.u0, q.v0, q.u1, q.v1};
                            gi.fill = sc;
                            gi.fill.w *= shownOpacity(a, q) * w;
                            gi.stroke = sc;
                            gi.stroke.w *= shownOpacity(a, q) * w;
                            gi.xform = Mat4::translation(Vec3{T.shadowOffset.x, T.shadowOffset.y, 0}) * pathM(g)
                                * (prismMoves ? prism.transforms[g] : Mat4::identity())
                                * (textEffect ? textTransforms[g] : Mat4::identity()) * glyphMatrix(q, a);
                            gi.misc = Vec4{0, 0, q.k, glyphStroke(q, a)};
                            gi.extra = Vec4{std::max(0.0f, T.shadowBlur) * 0.5f + a.blur, 0, 0, 0};
                            out.glyphs.push_back(gi);
                        }
                    }
                    const usize textGlyphStart = out.glyphs.size();
                    if (si == 0) rl.source.glyphBlendFrom = static_cast<u32>(textGlyphStart - rl.source.glyphFirst);
                    for (usize g = 0; g < L.quads.size(); ++g) {
                        const text::GlyphQuad& q = L.quads[g];
                        const text::GlyphAnim& a = anim[g];
                        GlyphInstance gi;
                        gi.rect = Vec4{q.x0, q.y0, q.x1, q.y1};
                        gi.uv = Vec4{q.u0, q.v0, q.u1, q.v1};
                        Vec4 fill = lin(q.color);
                        if (a.fill.w > 0.0f) {
                            const Vec4 af = lin(Vec4{a.fill.x, a.fill.y, a.fill.z, 1});
                            fill = Vec4{fill.x + (af.x - fill.x) * a.fill.w, fill.y + (af.y - fill.y) * a.fill.w, fill.z + (af.z - fill.z) * a.fill.w, fill.w};
                        }
                        Vec4 sc = strokeCol;
                        if (a.stroke.w > 0.0f) {
                            const Vec4 as = lin(Vec4{a.stroke.x, a.stroke.y, a.stroke.z, 1});
                            sc = Vec4{sc.x + (as.x - sc.x) * a.stroke.w, sc.y + (as.y - sc.y) * a.stroke.w, sc.z + (as.z - sc.z) * a.stroke.w, sc.w};
                        }
                        // A fade multiplies fill and stroke alike and is not a
                        // see-through fill: only the fill's own alpha opens the core.
                        const f32 strokeKnockout = 1.0f - std::clamp(fill.w * a.fillOpacity, 0.0f, 1.0f);
                        fill.w *= shownOpacity(a, q) * a.fillOpacity * w;
                        sc.w *= shownOpacity(a, q) * a.strokeOpacity * w;
                        gi.fill = fill;
                        gi.stroke = sc;
                        gi.xform = pathM(g) * (prismMoves ? prism.transforms[g] : Mat4::identity())
                            * (textEffect ? textTransforms[g] : Mat4::identity()) * glyphMatrix(q, a);
                        const f32 prismLink = prism.enabled ? -static_cast<f32>(out.glyphs.size() - prism.firstGlyph - g) : 0.f;
                        gi.misc = Vec4{strokeKnockout, prismLink, q.k, glyphStroke(q, a)};
                        gi.extra = Vec4{a.blur, 0, textureRecord >= 0 ? 1.0f : 0.0f, prism.stroke};
                        out.glyphs.push_back(gi);
                    }
                    // Mistura entre caracteres: cada letra (traço e preenchimento juntos)
                    // entra sobre as anteriores, a ordem por caractere do AE.
                    if (outlinePass && prism.stroke == 0.f && T.renderOrder != 1 && T.interCharBlend == 0) {
                        // "Preenchimento e traço" do AE. 0 (padrão): todos os
                        // traços atrás de todos os preenchimentos — intercalar
                        // por letra deixava o traço grosso da letra seguinte
                        // apagar parte da vizinha (kerning/escrita cursiva).
                        // 2: todos os traços por cima. 1: por caractere (cada
                        // instância já desenha traço e preenchimento juntos).
                        const bool strokesOnTop = T.renderOrder == 2;
                        const usize end = out.glyphs.size();
                        for (usize gi = textGlyphStart; gi < end; ++gi) {
                            GlyphInstance second = out.glyphs[gi];
                            if (second.misc.y < 0.f) second.misc.y -= static_cast<f32>(out.glyphs.size() - gi);
                            if (strokesOnTop) {
                                // O preenchimento fica no lugar e não abre o miolo do traço.
                                out.glyphs[gi].stroke = Vec4{};
                                out.glyphs[gi].misc.w = 0;
                                second.fill = Vec4{};
                                second.misc.x = 1.0f;
                            } else {
                                out.glyphs[gi].fill = Vec4{};
                                second.stroke = Vec4{};
                                second.misc.w = 0;
                            }
                            out.glyphs.push_back(second);
                        }
                    }
                    if (si == 0) rl.source.glyphCount = static_cast<u32>(out.glyphs.size()) - rl.source.glyphFirst;
                }
                if (textureRecord >= 0) {
                    for (usize gi = rl.source.glyphFirst; gi < out.glyphs.size(); ++gi)
                        if (out.glyphs[gi].extra.z > 0.5f) out.glyphs[gi].extra.y = static_cast<f32>(textureRecord - static_cast<i64>(gi));
                }
                rl.source.glyphSets = sets;
                rl.source.glyphBlend = blend_is_stencil(static_cast<BlendMode>(T.interCharBlend)) || T.interCharBlend > static_cast<u16>(kLastBlendMode)
                    ? u16{0} : T.interCharBlend;
                if (!onPath.empty() || animated || prismMoves) {
                    // Extend animated bounds without changing the original
                    // raster grid: an opacity-only animator must not move the
                    // glyphs to a fractional texel and filter them twice.
                    Vec2 bmin{1e30f, 1e30f}, bmax{-1e30f, -1e30f};
                    for (usize gi = rl.source.glyphFirst; gi < out.glyphs.size(); ++gi) {
                        const GlyphInstance& G = out.glyphs[gi];
                        for (Vec2 c : {Vec2{G.rect.x, G.rect.y}, Vec2{G.rect.z, G.rect.y}, Vec2{G.rect.x, G.rect.w}, Vec2{G.rect.z, G.rect.w}}) {
                            const Vec4 q = G.xform * Vec4{c.x, c.y, 0, 1};
                            bmin = Vec2{std::min(bmin.x, q.x), std::min(bmin.y, q.y)};
                            bmax = Vec2{std::max(bmax.x, q.x), std::max(bmax.y, q.y)};
                        }
                    }
                    if (bmin.x <= bmax.x) {
                        const bool pathBounds = !onPath.empty();
                        const f32 left = pathBounds ? bmin.x - pad : std::floor(std::min(0.f, bmin.x));
                        const f32 top = pathBounds ? bmin.y - pad : std::floor(std::min(0.f, bmin.y));
                        const f64 width = std::ceil(pathBounds ? bmax.x - bmin.x + 2.0 * pad
                            : std::max<f64>(rl.source.width, bmax.x) - left);
                        const f64 height = std::ceil(pathBounds ? bmax.y - bmin.y + 2.0 * pad
                            : std::max<f64>(rl.source.height, bmax.y) - top);
                        if (!std::isfinite(width) || !std::isfinite(height) || width <= 0 || height <= 0
                            || width >= std::numeric_limits<u32>::max() || height >= std::numeric_limits<u32>::max()) {
                            mark_incomplete(__FILE__, __LINE__);
                            continue;
                        }
                        const Vec2 S{-left, -top};
                        const Mat4 st = Mat4::translation(Vec3{S.x, S.y, 0});
                        for (usize gi = rl.source.glyphFirst; gi < out.glyphs.size(); ++gi) out.glyphs[gi].xform = st * out.glyphs[gi].xform;
                        rl.source.width = static_cast<u32>(width);
                        rl.source.height = static_cast<u32>(height);
                        srcShift = srcShift + S;
                        rl.source.textPersp.x = pathBounds ? rl.source.width * .5f : rl.source.textPersp.x + S.x;
                        rl.source.textPersp.y = pathBounds ? rl.source.height * .5f : rl.source.textPersp.y + S.y;
                    }
                }
                break;
            }
            case LayerKind::ParticleSystem: {
                // Partículas analíticas: o shader resolve tudo a partir do
                // tempo local — aqui só o bloco de parâmetros.
                // Os keyframes de ParticleParam ja entraram: sem trilha, o valor
                // parado do campo.
                const ParticleData pd = sampled_particles(*l, local);
                if (pd.emitterType == static_cast<u32>(ParticleEmitter::Particular)) {
                    particularSheet = true;
                    // Particular (o sistema do app antigo): a camada é uma
                    // folha transparente do tamanho da composição e o efeito
                    // `aurea.generate.particular` desenha as partículas nela.
                    rl.source.kind = LayerSource::Kind::Solid;
                    rl.source.solid = Vec4{0, 0, 0, 0};
                    rl.source.width = comp.width();
                    rl.source.height = comp.height();
                    break;
                }
                const f32 lw = static_cast<f32>(comp.width()), lh = static_cast<f32>(comp.height());
                const f32 tsec = static_cast<f32>(localF / fps);
                const f32 rate = std::clamp(pd.rate, 0.1f, 1000000.0f);   // o shader analítico aceita milhões
                const f32 life = std::clamp(pd.lifetime, 0.05f, 60.0f);
                // Preview: a fração do bloco de qualidade (8E); export = todas.
                const u32 cap = std::max<u32>(1u, static_cast<u32>(static_cast<f64>(pd.maxParticles)
                                                                    * std::clamp(resolve_heavy(settings).particles, 0.05f, 1.0f)));
                // Uma primaria vive `life`; com o estouro, `burst` nascem no
                // instante zero. O aux multiplica as instancias (cada primaria
                // gera `auxCount` secundarias), e o teto de particulas manda.
                const u32 auxMul = 1u + std::min<u32>(pd.auxCount, 16u);
                const u32 flowSlots = std::min<u32>(cap / auxMul,
                                                   static_cast<u32>(std::ceil(rate * life * 1.25f)) + 1u);
                const u32 slots = std::min<u32>(cap / auxMul, flowSlots + pd.burst);
                auto lin = [](Vec4 c) { return Vec4{srgb_to_linear(c.x), srgb_to_linear(c.y), srgb_to_linear(c.z), c.w}; };
                rl.source.kind = LayerSource::Kind::Particles;
                rl.source.width = comp.width();
                rl.source.height = comp.height();
                // Bloco 0..6: o que ja existia (taxa, vida, forcas, cor, origem).
                rl.source.particleBlock[0] = Vec4{rate, life, pd.speed, pd.spread * kDeg2Rad};
                // Gravidade do modelo: y para CIMA (−980 = cai); a tela tem y para baixo.
                rl.source.particleBlock[1] = Vec4{pd.gravity.x, -pd.gravity.y, pd.startSize, pd.endSize};
                rl.source.particleBlock[2] = Vec4{pd.startOpacity, pd.endOpacity, pd.direction * kDeg2Rad, static_cast<f32>(pd.seed % 1000003u)};
                rl.source.particleBlock[3] = Vec4{pd.emitterSize.x, pd.emitterSize.y, tsec, static_cast<f32>(slots)};
                rl.source.particleBlock[4] = lin(pd.startColor);
                rl.source.particleBlock[5] = lin(pd.endColor);
                rl.source.particleBlock[6] = Vec4{lw * 0.5f + pd.emitterOffset.x, lh * 0.5f + pd.emitterOffset.y, 0, 0};
                // Bloco 8..: Aurea Particular.
                rl.source.particleBlock[7] = Vec4{static_cast<f32>(pd.emitterType), pd.emitterRadius,
                                                  pd.emitterRotation * kDeg2Rad, pd.emitterDepth};
                rl.source.particleBlock[8] = Vec4{static_cast<f32>(pd.gridX), static_cast<f32>(pd.gridY),
                                                  pd.emitFill ? 1.0f : 0.0f, static_cast<f32>(pd.burst)};
                rl.source.particleBlock[9] = Vec4{pd.lifeRandom, pd.speedRandom, pd.inheritVelocity,
                                                  static_cast<f32>(pd.particleType)};
                rl.source.particleBlock[10] = Vec4{pd.softness, pd.rotation * kDeg2Rad,
                                                   pd.rotationRandom * kDeg2Rad, pd.spin * kDeg2Rad};
                rl.source.particleBlock[11] = Vec4{pd.drag, pd.wind.x, -pd.wind.y, pd.turbulence};
                rl.source.particleBlock[12] = Vec4{pd.turbulenceScale, pd.turbulenceSpeed,
                                                   pd.vortex * kDeg2Rad, pd.attractor};
                rl.source.particleBlock[13] = Vec4{pd.trailLength, pd.trailTaper,
                                                   static_cast<f32>(pd.auxCount), pd.auxAt};
                rl.source.particleBlock[14] = Vec4{pd.auxLife, pd.auxSpeed, pd.auxSize, pd.auxSpread * kDeg2Rad};
                rl.source.particleBlock[15] = Vec4{static_cast<f32>(pd.collision), pd.collisionY,
                                                   pd.collisionBounce, 0.0f};
                rl.source.particleBlock[16] = lin(pd.auxColor);
                // "Velocity from motion": a velocidade da CAMADA no instante,
                // em px/s — o shader soma uma fracao dela a velocidade inicial.
                {
                    // A posicao da camada sai do MESMO `tracks` que o resto do
                    // renderizador le (nao do campo estatico do Transform): com
                    // keyframe, o campo nao acompanha.
                    const FrameIndex next{local.value + 1};
                    const f32 x0 = l->tracks.sample_or(TrackProperty::PositionX, local, l->transform.position.x);
                    const f32 y0 = l->tracks.sample_or(TrackProperty::PositionY, local, l->transform.position.y);
                    const f32 x1 = l->tracks.sample_or(TrackProperty::PositionX, next, l->transform.position.x);
                    const f32 y1 = l->tracks.sample_or(TrackProperty::PositionY, next, l->transform.position.y);
                    const f32 dt = static_cast<f32>(1.0 / std::max(1.0, fps));
                    rl.source.particleBlock[17] = Vec4{(x1 - x0) / dt, -(y1 - y0) / dt, 0, 0};
                }
                rl.source.particleBlock[18] = Vec4{lw / std::max(1.0f, lh), static_cast<f32>(flowSlots), 0, 0};
                // Quantas instancias sao FLUXO continuo; o resto e estouro.
                rl.source.particleBlock[19] = Vec4{static_cast<f32>(flowSlots), 0, 0, 0};
                // O estouro entra alem das slots do fluxo continuo: com taxa 0
                // (so estouro) `slots` seria 1 e o burst nao teria onde caber.
                rl.source.particleSlots = std::min<u32>(cap, slots * auxMul);
                rl.source.particleAdditive = pd.blendMode == 1;
                // 8.2: fonte de emissão, textura, malha, curvas... (isolado).
                prepare_particle_extras(comp, *l, pd, layerTime, imageLookup, imageCtx, frameNumber, rid, rl.source);
                break;
            }
            case LayerKind::Composition: {
                // Pré-composição: a filha no tempo da FONTE da camada (entrada,
                // velocidade, reverso), convertido para a taxa dela.
                const Composition* child = project.timeline().composition(l->nested.composition);
                if (!child || child == &comp || prepareDepth_ >= 8) continue;
                const f64 childFps = child->fps() > 0.0 ? child->fps() : fps;
                const f64 childTimeF = l->source_frame_f(layerTimeF) * childFps / fps;
                const i64 cf = static_cast<i64>(std::floor(childTimeF + 1e-6));
                if (cf < 0 || cf >= child->duration().value) continue;
                auto snapChild = std::make_unique<FrameSnapshot>();
                const u32 savedSalt = nestSalt_;
                const usize savedPathSize = renderInstancePath_.size();
                renderInstancePath_.push_back(id.pack());
                renderInstancePath_.push_back(l->nested.composition.pack());
                auto ns = nestedNamespaces_.find(renderInstancePath_);
                if (ns == nestedNamespaces_.end()) {
                    // The packed format reserves 14 bits for the namespace.
                    // Never wrap and silently alias a still-live decoder/cache.
                    if (nestedNamespaces_.size() >= 0x3FFFu) {
                        renderInstancePath_.resize(savedPathSize);
                        mark_incomplete(__FILE__, __LINE__);
                        continue;
                    }
                    const u32 next = static_cast<u32>(nestedNamespaces_.size()) + 1u;
                    ns = nestedNamespaces_.emplace(renderInstancePath_, next).first;
                }
                nestSalt_ = ns->second;
                ++prepareDepth_;
                RenderSettings childSettings = settings;
                childSettings.sceneEditor.enabled = false;
                const CameraPassThrough savedThrough = g_cameraPassThrough;
                const bool childHasCamera = has_active_camera(*child, FrameIndex{cf});
                bool groupVolume = false;
                if (l->threeD && !l->force2D && !childHasCamera) {
                    child->layers().for_each([&](LayerId, const Layer& layer) {
                        groupVolume |= layer.visible && layer.kind == LayerKind::Model3D;
                    });
                }
                const bool preserve3D = l->nested.cameraPassThrough;
                const bool matchingCanvas = child->width() == comp.width() && child->height() == comp.height();
                cameraThrough = (preserve3D && (!childHasCamera || has_effective_camera(comp, compositionTime, &savedThrough))) || (groupVolume && matchingCanvas
                    && !(settings.sceneEditor.enabled && !settings.finalQuality));
                if (cameraThrough) {
                    CameraPassThrough pt;
                    pt.child = child;
                    pt.parent = &comp;
                    pt.group = l;
                    pt.parentTime0 = compositionTime;
                    pt.childTime0 = childTimeF;
                    const f64 localStep = l->source_frame_f(layerTimeF + 0.125) - l->source_frame_f(layerTimeF - 0.125);
                    pt.rate = std::abs(localStep) >= 1e-3 ? 0.25 * fps / childFps / localStep : 0.0;
                    pt.groupVolume = groupVolume;
                    pt.useDefaultCamera = preserve3D && !childHasCamera;
                    pt.ancestor = &savedThrough;
                    g_cameraPassThrough = pt;
                }
                const CachedCompositionFrame cached = !cameraThrough && l->nested.overrides.empty() &&
                    !settings.finalQuality && settings.nestedCacheLookup
                    ? settings.nestedCacheLookup(settings.nestedCacheContext, child->id(), FrameIndex{cf})
                    : CachedCompositionFrame{};
                if (cached.texture.valid()) {
                    snapChild->compWidth = child->width();
                    snapChild->compHeight = child->height();
                    snapChild->time = FrameIndex{cf};
                    snapChild->cachedComposition = cached;
                } else {
                    prepare(*child, project, FrameIndex{cf}, media, imageLookup, imageCtx, childSettings, frameNumber,
                            playDirection, decodeMode, speed, *snapChild, childTimeF, {}, kInvalidIndex,
                            l->nested.overrides.empty() ? nullptr : &l->nested);
                }
                g_cameraPassThrough = savedThrough;
                --prepareDepth_;
                nestSalt_ = savedSalt;
                renderInstancePath_.resize(savedPathSize);
                frameNumber_ = frameNumber;
                out.videoLayers += snapChild->videoLayers;
                out.staleVideoFrames += snapChild->staleVideoFrames;
                out.missingVideoFrames += snapChild->missingVideoFrames;
                out.videoSourceWaits.insert(out.videoSourceWaits.end(),
                    snapChild->videoSourceWaits.begin(), snapChild->videoSourceWaits.end());
                out.culledLayers += snapChild->culledLayers;
                if (preserve3D && snapChild->scenes.empty()) cameraThrough = false;
                // Keep a single 3D stack in the same depth pass as adjacent
                // parent geometry. A pre-comp with raster dependencies still
                // uses the inherited camera in its isolated render.
                if (preserve3D && cameraThrough && !clipInvolved && !isInput && !rl.matteOnly && rl.matteMode == MatteMode::None
                    && rl.blend == BlendMode::Normal && rl.opacity == 1.f && l->masks.empty()
                    && !rl.preserveAlpha && !l->transitionIn && !l->transitionOut
                    && l->effects.empty() && !l->motionBlur && !comp.motion_blur().enabled && !snapChild->cutTransition.preset
                    && snapChild->effectFailure.ok() && snapChild->scenes.size() == 1
                    && !snapChild->layers.empty() && snapChild->layers.front().source.kind == LayerSource::Kind::Scene3D) {
                    auto& innerScene = snapChild->scenes.front();
                    const bool wholeStack = snapChild->layers.size() == 1 + innerScene.planeLayers.size();
                    const bool plainPlans = std::all_of(snapChild->plans.begin(), snapChild->plans.end(),
                        [](const EffectPlan& plan) { return plan.empty() && !plan.hasFold; });
                    const auto& childEnvironment = child->environment();
                    const auto& childPost = child->post_process();
                    bool requiresIsolation = childEnvironment.hdri.valid() || childEnvironment.studioPreset != 0
                        || childEnvironment.intensity != 1.f || childPost.fog || childPost.colorGrade
                        || childPost.vignette || childPost.dof || childPost.toneMapper != 0 || childPost.exposure != 1.f;
                    child->layers().for_each([&](LayerId, const Layer& entry) {
                        if (entry.visible && entry.contains_time(FrameIndex{cf})) {
                            requiresIsolation |= entry.kind == LayerKind::Light || entry.transitionIn || entry.transitionOut;
                        }
                    });
                    const bool plainPlanes = std::all_of(innerScene.planeLayers.begin(), innerScene.planeLayers.end(),
                        [&](u32 index) {
                            const auto& plane = snapChild->layers[index];
                            return (plane.source.kind == LayerSource::Kind::Solid || plane.source.kind == LayerSource::Kind::Image)
                                && !plane.maskCount && !plane.matteOnly && !plane.windowOnly && plane.blurMatrices.empty();
                        });
                    if (wholeStack && plainPlans && plainPlanes && innerScene.particleLayers.empty()
                        && (!innerScene.instances.empty() || !innerScene.planeLayers.empty())
                        && innerScene.blurFrames.empty() && !innerScene.velocity.enabled && !requiresIsolation
                        && innerScene.ambientLight == Vec3{} && innerScene.floor.mode == 0
                        && !innerScene.environment.showBackground && !scene3d::scene_uses_layer_textures(innerScene)) {
                        const Mat4 groupWorld = world_3d_frac(comp, *l, compositionTime);
                        const bool shared = groupOpen && !out.scenes.empty();
                        auto& scene = shared ? out.scenes.back() : out.scenes.emplace_back();
                        const u32 sceneIndex = static_cast<u32>(out.scenes.size() - 1);
                        for (auto& instance : innerScene.instances) {
                            instance.world = groupWorld * instance.world;
                            scene.instances.push_back(std::move(instance));
                        }
                        if (!shared) {
                            rl.source.kind = LayerSource::Kind::Scene3D;
                            rl.source.sceneGroup = sceneIndex;
                            rl.source.width = out.compWidth;
                            rl.source.height = out.compHeight;
                            rl.compFromLayer = Mat4::identity();
                            rl.texelScale = previewFactor;
                            if (out.plans.size() <= used) out.plans.emplace_back();
                            out.plans[used++].clear();
                            out.layers.push_back(std::move(rl));
                        }
                        for (u32 index : innerScene.planeLayers) {
                            auto plane = std::move(snapChild->layers[index]);
                            plane.worldFromLayer = groupWorld * plane.worldFromLayer;
                            plane.compFromLayer = compFromClip * viewProj3d * plane.worldFromLayer;
                            plane.planeGroup = static_cast<i32>(sceneIndex);
                            scene.planeLayers.push_back(used);
                            if (out.plans.size() <= used) out.plans.emplace_back();
                            out.plans[used++].clear();
                            out.layers.push_back(std::move(plane));
                        }
                        groupOpen = true;
                        if (!shared) lastDrawOrder = i;
                        continue;
                    }
                }
                rl.source.kind = LayerSource::Kind::Nested;
                rl.source.width = child->width();
                rl.source.height = child->height();
                rl.source.nestedIndex = static_cast<u32>(out.nested.size());
                out.nested.push_back(std::move(snapChild));
                break;
            }
            default:
                continue;   // partículas: fora desta fase
        }
        if (rl.source.kind == LayerSource::Kind::Scene3D) {
            // O grupo compartilhado não tem efeitos de layer; o modelo com
            // efeitos (sceneFx) já planejou os dele sobre a cena só dele.
            if (out.plans.size() <= used) out.plans.emplace_back();
            if (!sceneFx) out.plans[used].clear();
            out.layers.push_back(std::move(rl));
            ++used;
            lastDrawOrder = i;
            continue;
        }

        // Transform da layer, com a cadeia de pais (cada pai no próprio tempo).
        Mat4 m = cameraThrough ? Mat4::scale(Vec3{
            static_cast<f32>(out.compWidth) / std::max(1u, rl.source.width),
            static_cast<f32>(out.compHeight) / std::max(1u, rl.source.height), 1.f})
            : world_2d_frac(comp, *l, compositionTime);
        // Particular: a rotação (X/Y/Z, orientação), a posição Z e os pais vão
        // para o espaço 3D das partículas; a folha fica parada na composição.
        // 0.3.1: Aurora e Constelação (com "Seguir a câmera 3D") são efeitos 3D
        // como o Particular — a camada 3D NÃO vira um plano que a câmera move:
        // fica chapada na composição e o efeito é que vive no mundo (o céu pela
        // orientação da câmera; a rede pelo mundo da camada e a câmera).
        const bool envSheet = !cameraThrough && !particularSheet && l->kind != LayerKind::Adjustment
            && std::any_of(l->effects.begin(), l->effects.end(), [&](const EffectInstance& effect) {
                if (!effect.enabled || !effects_) return false;
                if (effect.type != effect_type_id(effect_keys::kAurora)
                    && effect.type != effect_type_id(effect_keys::kConstellation)) return false;
                const ParameterRegistry* specs = effects_->params(effect.type);
                const u32 follow = specs ? specs->find("follow_camera") : kInvalidIndex;
                if (follow == kInvalidIndex || follow >= specs->count()) return false;
                return effect.params.size() <= follow || effect.params[follow].constant.v[0] > 0.5f;
            }) && wants_3d(comp, *l, time);
        const bool inheritedGroupPlane = inheritedCamera.child == &comp && inheritedCamera.groupVolume && !l->adjustment;
        const bool inScene3d = !cameraThrough && !particularSheet && !envSheet
            && (wants_3d(comp, *l, time) || inheritedGroupPlane);
        Mat4 particularWorld = Mat4::identity();
        if (particularSheet) {
            particularWorld = world_3d(comp, *l, time);
            m = Mat4::identity();
        }
        if (inScene3d) {
            // Rotação X/Y, profundidade, nulo 3D na cadeia: a MESMA câmera dos
            // modelos 3D (padrão = plano Z=0 1:1 com a composição).
            m = compFromClip * viewProj3d * world_3d_frac(comp, *l, compositionTime);
        }
        const Mat4 shiftM = Mat4::translation(Vec3{-srcShift.x, -srcShift.y, 0});
        const bool shifted = srcShift.x != 0.0f || srcShift.y != 0.0f;
        const bool animatedCaptionPose = captionMotion.offsetEm != Vec2{} || captionMotion.scale != Vec2{1, 1};
        Mat4 sourcePose = shiftM;
        if (animatedCaptionPose) {
            const Vec3 center{rl.source.width * 0.5f, rl.source.height * 0.5f, 0};
            const Vec2 offset = captionMotion.offsetEm * captionEm;
            sourcePose = sourcePose * Mat4::translation(center + Vec3{offset.x, offset.y, 0})
                       * Mat4::scale(Vec3{captionMotion.scale.x, captionMotion.scale.y, 1}) * Mat4::translation(-center);
        }
        const bool hasSourcePose = shifted || animatedCaptionPose;
        if (hasSourcePose) m = m * sourcePose;
        rl.opacity *= captionMotion.opacity;
        Mat4 particleLayerFromComp = Mat4::identity();
        const bool cameraEmitter = !particularSheet && (effectCameraActive || inScene3d)
            && std::any_of(l->effects.begin(), l->effects.end(), [](const EffectInstance& effect) {
                return effect.enabled && effect.type == effect_type_id(effect_keys::kParticular);
            }) && inverse_projected_plane(m, particleLayerFromComp);
        // Aurora/Constelação na folha chapada: px da composição -> px da camada (2D).
        if (envSheet && !cameraEmitter && !inverse_projected_plane(m, particleLayerFromComp))
            particleLayerFromComp = Mat4::identity();
        // Transições de entrada/saída: ajuste procedural perto das bordas.
        const bool legacyIn = l->transitionIn > 0 && l->transitionIn <= 5;
        const bool legacyOut = l->transitionOut > 0 && l->transitionOut <= 5;
        if (!temporalHost && (legacyIn || legacyOut)) {
            const f32 cw = static_cast<f32>(comp.width()), chh = static_cast<f32>(comp.height());
            const Vec4 c4 = m * Vec4{static_cast<f32>(rl.source.width) * 0.5f, static_cast<f32>(rl.source.height) * 0.5f, 0, 1};
            const Vec3 center{c4.w != 0.0f ? c4.x / c4.w : c4.x, c4.w != 0.0f ? c4.y / c4.w : c4.y, 0};
            auto apply = [&](u16 type, f32 u, f32 dirSign) {
                // u: 0 = fora de cena, 1 = no lugar; curva suave (ease in-out).
                const f32 e = u * u * (3.0f - 2.0f * u);
                switch (type) {
                    case 1: rl.opacity *= e; break;
                    case 2: m = Mat4::translation(Vec3{0, (1.0f - e) * chh * 0.25f * dirSign, 0}) * m; rl.opacity *= std::min(1.0f, e * 1.5f); break;
                    case 3: m = Mat4::translation(Vec3{-(1.0f - e) * cw * 0.25f * dirSign, 0, 0}) * m; rl.opacity *= std::min(1.0f, e * 1.5f); break;
                    case 4: {
                        const f32 k = 0.6f + 0.4f * e;
                        m = Mat4::translation(center) * Mat4::scale(Vec3{k, k, 1}) * Mat4::translation(-center) * m;
                        rl.opacity *= e;
                        break;
                    }
                    case 5: {
                        const f32 k = 0.5f + 0.5f * e;
                        const f32 a = (1.0f - e) * 1.5708f * dirSign;
                        m = Mat4::translation(center) * Mat4::from_quat(Quat::from_axis_angle(Vec3{0, 0, 1}, a))
                          * Mat4::scale(Vec3{k, k, 1}) * Mat4::translation(-center) * m;
                        rl.opacity *= e;
                        break;
                    }
                    default: break;
                }
            };
            if (legacyIn && l->transitionInFrames > 0) {
                const f32 u = static_cast<f32>(time.value - l->start.value) / static_cast<f32>(l->transitionInFrames);
                if (u < 1.0f) apply(l->transitionIn, std::clamp(u, 0.0f, 1.0f), 1.0f);
            }
            if (legacyOut && l->transitionOutFrames > 0) {
                const f32 u = static_cast<f32>(l->end.value - 1 - time.value) / static_cast<f32>(l->transitionOutFrames);
                if (u < 1.0f) apply(l->transitionOut, std::clamp(u, 0.0f, 1.0f), -1.0f);
            }
            if (rl.opacity <= 0.0f) {
                if (!isInput) continue;
                rl.matteOnly = true;
            }
        }
        rl.compFromLayer = m;
        // Densidade na tela: no 2D, a escala da matriz; no 3D, a PROJEÇÃO dos
        // cantos (com a divisão pela profundidade) — perto da câmera a camada
        // aparece maior e precisa de mais texels.
        f32 onScreen = max_scale(m);
        if (inScene3d && rl.source.width > 0 && rl.source.height > 0) {
            const f32 lw = static_cast<f32>(rl.source.width), lh = static_cast<f32>(rl.source.height);
            Vec2 q[4];
            bool ok = true;
            const Vec2 corners[4] = {{0, 0}, {lw, 0}, {lw, lh}, {0, lh}};
            for (int k = 0; k < 4 && ok; ++k) {
                const Vec4 c = m * Vec4{corners[k].x, corners[k].y, 0, 1};
                ok = c.w > 1e-4f;
                if (ok) q[k] = Vec2{c.x / c.w, c.y / c.w};
            }
            if (ok) {
                auto len = [](Vec2 a, Vec2 b) { return std::hypot(a.x - b.x, a.y - b.y); };
                onScreen = std::max({len(q[0], q[1]) / lw, len(q[3], q[2]) / lw, len(q[0], q[3]) / lh, len(q[1], q[2]) / lh});
            } else {
                // Atravessa a câmera (0.3.0, "fecha quando um objeto passa
                // pela câmera"): era 4 — texto/forma/vetor 4× mais densos, 16×
                // a memória (até 8192² em RGBA16F, com efeitos e máscaras na
                // mesma densidade) justo no quadro do cruzamento. A parte
                // visível é cortada pelo plano próximo: a densidade normal basta.
                onScreen = 1.0f;
            }
        }
        rl.texelScale = texel_scale_for((mediaOnly ? 1.0f : std::min(onScreen, 4.0f)) * previewFactor);
        // AE layers: ARAME (Wireframe) na prévia. A camada vira só o contorno
        // da caixa dela (a forma SDF retângulo, sem preenchimento): nada de
        // decode, efeito, máscara, desfoque ou eco. Modelo/cena 3D e camada
        // de ajuste não têm caixa 2D: seguem como estão.
        const bool wireframe = layerQuality == 2 && rl.source.width > 0 && rl.source.height > 0
            && rl.source.kind != LayerSource::Kind::None && rl.source.kind != LayerSource::Kind::Adjustment;
        if (wireframe) {
            const u32 bw = rl.source.width, bh = rl.source.height;
            rl.source = LayerSource{};
            rl.source.kind = LayerSource::Kind::Shape;
            rl.source.width = bw;
            rl.source.height = bh;
            // ~2 px da composição na tela, qualquer que seja a escala da camada.
            const f32 stroke = std::clamp(4.0f / std::max(onScreen, 1e-3f), 0.5f, 256.0f);
            ShapeData box;
            box.shapeType = 0;
            box.bounds = Rect{0.0f, 0.0f, static_cast<f32>(bw), static_cast<f32>(bh)};
            box.filled = false;
            box.strokeWidth = stroke;
            const Vec4 wire{srgb_to_linear(0.36f), srgb_to_linear(0.78f), srgb_to_linear(1.0f), 1.0f};
            rl.source.shapeType = 0;
            rl.source.shapeFill = Vec4{0.0f, 0.0f, 0.0f, 0.0f};
            rl.source.shapeStroke = wire;
            rl.source.shapeStrokeWidth = stroke;
            const shape::SdfParams sp = shape::sdf_params(box, false, stroke);
            rl.source.shapeParams = sp.shape;
            rl.source.shapeExtra = sp.extra;
            rl.source.shapeMore = sp.more;
            rl.source.shapeBlob = sp.blob;
            rl.opacity = 1.0f;
            rl.blend = BlendMode::Normal;
            rl.preserveAlpha = false;
            rl.sampleFilter = 0;
        } else if (draftQuality) {
            // Rascunho: metade da densidade de trabalho (a mesma conta, um degrau abaixo).
            rl.texelScale = std::max(1.0f / 32.0f, texel_scale_for(std::min(onScreen, 1.0f) * previewFactor) * 0.5f);
        }
        // Vetor (texto na GPU, forma SDF): não há "pixel da fonte" — ampliado,
        // a camada é desenhada mais densa (até 4×) e continua nítida.
        if (rl.source.kind == LayerSource::Kind::Text || rl.source.kind == LayerSource::Kind::Shape
            || rl.source.kind == LayerSource::Kind::Vector) {
            const f32 want = std::min(onScreen, 4.0f) * previewFactor;
            // A smaller final output still gets at least one texel per
            // projected pixel, without forcing a full-size vector intermediate.
            f32 k = settings.finalQuality && previewFactor < 1.0f ? texel_scale_for(want) : 1.0f;
            while (k < want && k < 4.0f) k *= 2.0f;
            rl.texelScale = std::max(rl.texelScale, k);
        }
        // Máscaras: o caminho no instante, achatado a 0,2 texel da densidade de
        // trabalho (px da camada → px da fonte: a margem do texto).
        if (!l->masks.empty() && !wireframe && !mediaOnly) {
            rl.maskFirst = static_cast<u32>(out.maskData.size());
            rl.maskCount = mask::build_block(*l, localF, srcShift,
                                             0.2f / std::max(rl.texelScale, 1e-3f), out.maskData, rl.maskStart, rl.maskKey);
            Mat4 maskFromComp;
            if (l->maskOnComposition && !inScene3d && !cameraThrough && !particularSheet && !envSheet
                && world::invert(*l->maskOnComposition, maskFromComp)) {
                rl.maskFromSource = Mat4::translation(Vec3{srcShift.x, srcShift.y, 0}) * maskFromComp * rl.compFromLayer;
            }
        }

        // Exposure starts at phase/360 and lasts angle/360 frames. Sample
        // density follows projected motion; quality never shifts this clock.
        ShutterPlan layerShutter = l->motionBlur && !cameraThrough
            ? shutter_window(comp.motion_blur(), l->transform.motionBlurAmount) : ShutterPlan{};
        rl.blurSourceTransform = sourcePose;
        // A folha da Aurora/Constelação fica chapada na composição: o obturador
        // dela é o 2D (como plano 3D a câmera arrastava a imagem inteira).
        const bool spatialShutter = l->motionBlur && comp.motion_blur().enabled && !envSheet && wants_3d(comp, *l, time);
        auto shutterMatrix = [&](f64 offset) {
            const f64 ts = compositionTime + offset;
            Mat4 matrix = spatialShutter
                ? (settings.sceneEditor.enabled && !settings.finalQuality ? scene_editor_projection(out.compWidth, out.compHeight, settings.sceneEditor)
                    : comp_view_projection_frac(comp, ts, out.compWidth, out.compHeight)) * world_3d_frac(comp, *l, ts)
                : world_2d_frac(comp, *l, ts);
            return hasSourcePose ? matrix * sourcePose : matrix;
        };
        if (l->motionBlur && comp.motion_blur().enabled && !cameraThrough && !wireframe) {
            const MotionBlurSettings& mb = comp.motion_blur();
            // Scene planes are resampled on the group's clock below.
            const f64 travel = shutter_projected_path(layerShutter, static_cast<f32>(rl.source.width),
                static_cast<f32>(rl.source.height), shutterMatrix, previewFactor);
            const u32 limit = !settings.finalQuality && l->kind == LayerKind::Text
                ? (l->effects.empty() ? 12u : 6u) : ShutterPlan::kHardLimit;
            const u32 k = rl.source.glyphSets > 1 ? rl.source.glyphSets
                : shutter_sample_count(mb, settings.finalQuality, effective_quality(settings).motionBlurSamples, travel, false, limit);
            layerShutter.count = k;
            // Animated text on a still layer: the glyph instants integrate in
            // the source and the effects run once, as on any other layer.
            const bool glyphBlurOnly = rl.source.glyphSets > 1 && travel < .01 && !l->effects.empty();
            if (layerShutter.duration > 0.0 && k > 1 && !glyphBlurOnly) {
                rl.blurMatrices.resize(k);
                for (u32 i = 0; i < k; ++i) {
                    rl.blurMatrices[i] = shutterMatrix(layerShutter.offset(i));
                }
            }
        }
        // Eco e RGB no tempo (transform 2D com pais, em instantes passados).
        // Eco e rastro: o efeito "Eco e rastro" (parâmetros no instante, com
        // keyframes) manda; sem ele, os campos antigos da camada.
        u32 echoCount = l->echoCount;
        f32 echoDelay = l->echoDelay, echoDecay = l->echoDecay, rgbDelay = l->rgbDelay;
        f32 echoStart = 1.0f;   // AE 2026: intensidade inicial (1 = como antes)
        u8 echoOp = 0;          // AE 2026: operador do eco (0 = somar, como antes)
        if (effects_) {
            const EffectTypeId echoType = echoType_;
            const ParameterRegistry* ep = effects_->params(echoType);
            for (const EffectInstance& inst : l->effects) {
                if (&inst >= copyBgEnd) break;   // Copiar fundo: o de depois é do fundo
                if (!inst.enabled || inst.type != echoType || !ep || ep->count() < 4) continue;
                echoCount = static_cast<u32>(std::clamp(evaluate_param(l->tracks, inst, 0, ep->at(0), local).v[0], 0.0f, 16.0f) + 0.5f);
                echoDelay = evaluate_param(l->tracks, inst, 1, ep->at(1), local).v[0];
                echoDecay = evaluate_param(l->tracks, inst, 2, ep->at(2), local).v[0];
                rgbDelay = evaluate_param(l->tracks, inst, 3, ep->at(3), local).v[0];
                if (ep->count() > 4) {
                    const f32 s = evaluate_param(l->tracks, inst, 4, ep->at(4), local).v[0];
                    echoStart = std::isfinite(s) ? std::clamp(s / 100.0f, 0.0f, 1.0f) : 1.0f;
                }
                // AE 2026: operador do eco (0 somar = o de sempre).
                if (ep->count() > 5) echoOp = static_cast<u8>(std::min<u32>(evaluate_param(l->tracks, inst, 5, ep->at(5), local).as_enum(), 6u));
                break;
            }
        }
        // AE layers: Rascunho e Arame tiram o eco e o RGB no tempo (efeitos de
        // tempo são os pesados) da prévia.
        if (wireframe || draftQuality) { echoCount = 0; rgbDelay = 0.0f; }
        if ((echoCount > 0 || rgbDelay > 0.0f) && !wants_3d(comp, *l, time)) {
            const f64 t0 = static_cast<f64>(time.value);
            rl.blurMatrices.clear();
            if (rgbDelay > 0.0f) {
                const f64 d = std::clamp(static_cast<f64>(rgbDelay), 0.0, 60.0);
                rl.temporal.push_back({world_2d_frac(comp, *l, t0), echoStart, Vec3{1, 0, 0}, t0});
                rl.temporal.push_back({world_2d_frac(comp, *l, t0 - d), echoStart, Vec3{0, 1, 0}, t0 - d});
                rl.temporal.push_back({world_2d_frac(comp, *l, t0 - 2.0 * d), echoStart, Vec3{0, 0, 1}, t0 - 2.0 * d});
            } else {
                rl.temporal.push_back({m, echoStart, Vec3{0, 0, 0}, t0});
            }
            if (hasSourcePose && rgbDelay > 0.0f) for (auto& t : rl.temporal) t.m = t.m * sourcePose;
            if (echoCount > 0) {
                const u32 n = std::min<u32>(echoCount, 16u);
                const f64 d = std::clamp(static_cast<f64>(echoDelay), 0.25, 120.0);
                f32 w = echoStart;
                for (u32 i = 1; i <= n; ++i) {
                    w *= std::clamp(echoDecay, 0.0f, 1.0f);
                    if (w < 0.01f) break;
                    rl.temporal.push_back({world_2d_frac(comp, *l, t0 - static_cast<f64>(i) * d) * sourcePose, w, Vec3{0, 0, 0},
                                           t0 - static_cast<f64>(i) * d});
                }
            }
            // AE 2026: o operador vale para as cópias do eco; com o RGB no
            // tempo (canais em amostras separadas) elas continuam somando.
            if (echoOp != 0 && echoCount > 0 && !(rgbDelay > 0.0f))
                for (auto& t : rl.temporal) t.echoOp = echoOp;
        }

        // RGB NO TEMPO (Fase 7.3 §25): cada canal de cor vem de um INSTANTE
        // diferente da camada. Aqui só se leem os parâmetros; as fontes extras
        // são buscadas no bloco de vídeo, que é quem fala com o decoder.
        //
        // Com o Eco ligado junto, o RGB no tempo MANDA: os dois somam imagem
        // inteira por caminhos diferentes e o resultado estouraria. Trocar é
        // mais honesto que somar e mentir sobre a intensidade.
        bool rgbOn = false;
        f32 rgbOffsets[3] = {0.0f, 0.0f, 0.0f};
        f32 rgbUnit = 1.0f;
        f32 rgbAmount = 0.0f;
        if (effects_ && !wants_3d(comp, *l, time) && !wireframe && !draftQuality) {
            const EffectTypeId rgbType = rgbTimeType_;
            const ParameterRegistry* rp = rgbType ? effects_->params(rgbType) : nullptr;
            for (const EffectInstance& inst : l->effects) {
                if (&inst >= copyBgEnd) break;   // Copiar fundo: o de depois é do fundo
                if (!inst.enabled || inst.type != rgbType || !rp || rp->count() < 6) continue;
                rgbOffsets[0] = evaluate_param(l->tracks, inst, 0, rp->at(0), local).v[0];
                rgbOffsets[1] = evaluate_param(l->tracks, inst, 1, rp->at(1), local).v[0];
                rgbOffsets[2] = evaluate_param(l->tracks, inst, 2, rp->at(2), local).v[0];
                const bool seconds = evaluate_param(l->tracks, inst, 3, rp->at(3), local).as_enum() == 1;
                rgbAmount = std::clamp(evaluate_param(l->tracks, inst, 4, rp->at(4), local).v[0] / 100.0f, 0.0f, 1.0f);
                rgbUnit = seconds ? static_cast<f32>(comp.fps()) : 1.0f;
                rgbOn = rgbAmount >= 0.01f;
                break;   // um RGB no tempo por camada
            }
        }
        if (rgbOn) {
            // O deslocamento por canal já está aplicado nas fontes extras; a
            // camada não precisa de amostras de matriz.
            rl.temporal.clear();
        }
        // TIMESLICE: N faixas, cada uma num instante. Só vídeo e pré-composição
        // têm conteúdo que muda no tempo; o desenho recorta cada amostra na
        // faixa dela (composite/time_slice.frag). Manda sobre Eco e RGB no tempo.
        if (effects_ && timeSliceType_ && !wants_3d(comp, *l, time)
            && (rl.source.kind == LayerSource::Kind::Video || rl.source.kind == LayerSource::Kind::Nested)) {
            const ParameterRegistry* sp = effects_->params(timeSliceType_);
            for (const EffectInstance& inst : l->effects) {
                if (&inst >= copyBgEnd) break;   // Copiar fundo: o de depois é do fundo
                if (!inst.enabled || inst.type != timeSliceType_ || !sp || sp->count() < 4) continue;
                const f32 dir = evaluate_param(l->tracks, inst, 0, sp->at(0), local).v[0];
                const i32 n = std::clamp(evaluate_param(l->tracks, inst, 1, sp->at(1), local).as_int(), 1, 32);
                const f32 off = evaluate_param(l->tracks, inst, 2, sp->at(2), local).v[0];
                const bool interp = evaluate_param(l->tracks, inst, 3, sp->at(3), local).as_bool();
                const f32 rad = (std::isfinite(dir) ? dir : 90.0f) * kDeg2Rad;
                const f64 base = static_cast<f64>(time.value) + (std::isfinite(off) ? static_cast<f64>(off) : 0.0);
                rl.temporal.clear();
                rl.blurMatrices.clear();
                rgbOn = false;
                for (i32 s = 0; s < n; ++s) {
                    const f64 rel = n > 1 ? -0.5 * n + static_cast<f64>(s) * n / (n - 1) : 0.0;
                    const f64 at = base + rel;
                    const Vec4 slice{std::cos(rad), std::sin(rad), static_cast<f32>(s), static_cast<f32>(n)};
                    const f64 lo = std::floor(at + 1e-6), frac = at - lo;
                    if (interp && frac > 1e-3 && frac < 1.0 - 1e-3) {
                        RenderLayer::TemporalSample a{m, static_cast<f32>(1.0 - frac), Vec3{0, 0, 0}, lo};
                        RenderLayer::TemporalSample b{m, static_cast<f32>(frac), Vec3{0, 0, 0}, lo + 1.0};
                        a.slice = slice; b.slice = slice;
                        rl.temporal.push_back(std::move(a));
                        rl.temporal.push_back(std::move(b));
                    } else {
                        RenderLayer::TemporalSample a{m, 1.0f, Vec3{0, 0, 0}, std::floor(at + 0.5)};
                        a.slice = slice;
                        rl.temporal.push_back(std::move(a));
                    }
                }
                break;   // um TimeSlice por camada
            }
        }
        // DESLOCAMENTO NO TEMPO (0.4.5, o Time Displacement do AE): cada pixel
        // vem de um instante diferente, pelo brilho do mapa — branco = o
        // deslocamento máximo para a frente, preto = para trás, cinza 50% =
        // agora. Os instantes são NÍVEIS (de −máx a +máx na "Resolução do
        // tempo", no máximo 31): cada um é uma amostra com o conteúdo daquele
        // instante, como as faixas do TimeSlice, e o shader dá a cada pixel o
        // peso do nível dele (composite/time_displace.frag). Manda sobre Eco,
        // RGB no tempo e TimeSlice.
        if (effects_ && !wants_3d(comp, *l, time)
            && (rl.source.kind == LayerSource::Kind::Video || rl.source.kind == LayerSource::Kind::Nested)) {
            static const EffectTypeId kDisplaceType = effect_type_id("aurea.time.time_displacement");
            const ParameterRegistry* dp = effects_->params(kDisplaceType);
            for (const EffectInstance& inst : l->effects) {
                if (&inst >= copyBgEnd) break;   // Copiar fundo: o de depois é do fundo
                if (!inst.enabled || inst.type != kDisplaceType || !dp || dp->count() < 6) continue;
                const u32 source = std::min(evaluate_param(l->tracks, inst, 0, dp->at(0), local).as_enum(), 4u);
                const u64 mapRef = evaluate_param(l->tracks, inst, 1, dp->at(1), local).ref;
                const f32 maxSec = evaluate_param(l->tracks, inst, 2, dp->at(2), local).v[0];
                const f32 res = evaluate_param(l->tracks, inst, 3, dp->at(3), local).v[0];
                const bool invert = evaluate_param(l->tracks, inst, 4, dp->at(4), local).as_bool();
                const bool smooth = evaluate_param(l->tracks, inst, 5, dp->at(5), local).as_bool();
                if (!std::isfinite(maxSec) || std::fabs(maxSec) < 1e-4f) break;
                const f64 perSide = std::round(std::fabs(static_cast<f64>(maxSec))
                                               * std::clamp(std::isfinite(res) ? static_cast<f64>(res) : 15.0, 0.1, 120.0));
                const i32 n = 2 * static_cast<i32>(std::clamp(perSide, 1.0, 15.0)) + 1;
                // Sem camada no mapa, o mapa é a própria camada.
                const u32 mapMode = source == 0 && !mapRef ? 1u : source;
                rl.temporal.clear();
                rl.blurMatrices.clear();
                rgbOn = false;
                rl.timeDisplaceMap = mapMode == 0 ? mapRef : 0;
                const f64 fps = comp.fps() > 0.0 ? comp.fps() : 30.0;
                for (i32 s = 0; s < n; ++s) {
                    const f64 offset = static_cast<f64>(maxSec) * (2.0 * s / (n - 1) - 1.0) * fps;
                    RenderLayer::TemporalSample a{m, 1.0f, Vec3{0, 0, 0}, std::floor(static_cast<f64>(time.value) + offset + 0.5)};
                    a.slice = Vec4{0.0f, 0.0f, static_cast<f32>(s), static_cast<f32>(n)};
                    a.displace = Vec4{1.0f, static_cast<f32>(mapMode), invert ? 1.0f : 0.0f, smooth ? 1.0f : 0.0f};
                    rl.temporal.push_back(std::move(a));
                }
                break;   // um Deslocamento no tempo por camada
            }
        }
        // TEMPO AMPLO (CC Wide Time, 0.3.0): média de pesos iguais das amostras
        // de t − trás a t + frente. Vídeo e pré-composição trazem o CONTEÚDO de
        // cada instante (`content`: o decoder/a filha, como as faixas do
        // TimeSlice); com "Incluir movimento" cada amostra também vai para o
        // transform daquele instante. "Desfoque nativo" preenche o intervalo
        // entre passos com subamostras: no conteúdo, os dois quadros vizinhos
        // misturados pela fração. Manda sobre Eco, RGB no tempo e o desfoque.
        if (effects_ && wideTimeType_ && !wants_3d(comp, *l, time)) {
            const ParameterRegistry* wp = effects_->params(wideTimeType_);
            for (const EffectInstance& inst : l->effects) {
                if (&inst >= copyBgEnd) break;   // Copiar fundo: o de depois é do fundo
                if (!inst.enabled || inst.type != wideTimeType_ || !wp || wp->count() < 4) continue;
                const i32 fwd = std::clamp(evaluate_param(l->tracks, inst, 0, wp->at(0), local).as_int(), 0, 30);
                const i32 back = std::clamp(evaluate_param(l->tracks, inst, 1, wp->at(1), local).as_int(), 0, 30);
                const bool native = evaluate_param(l->tracks, inst, 2, wp->at(2), local).as_bool();
                const bool motion = evaluate_param(l->tracks, inst, 3, wp->at(3), local).as_bool();
                const bool content = rl.source.kind == LayerSource::Kind::Video || rl.source.kind == LayerSource::Kind::Nested;
                if (fwd + back == 0 || (!content && !motion)) break;
                const u32 span = static_cast<u32>(fwd + back);
                const u32 sub = native ? std::clamp<u32>(comp.motion_blur().samples / std::max<u32>(1u, span / 4u + 1u), 2u, 8u) : 1u;
                const u32 total = span * sub + 1u;
                const f32 w = 1.0f / static_cast<f32>(total);
                const f64 t0 = static_cast<f64>(time.value);
                rl.temporal.clear();
                rl.blurMatrices.clear();
                rgbOn = false;
                for (u32 j = 0; j < total; ++j) {
                    const f64 ts = t0 - static_cast<f64>(back) + static_cast<f64>(j) / static_cast<f64>(sub);
                    const bool now = std::fabs(ts - t0) < 1e-9;
                    const Mat4 sm = (!motion || now) ? m : world_2d_frac(comp, *l, ts) * shiftM;
                    if (!content) { rl.temporal.push_back({sm, w, Vec3{0, 0, 0}, ts}); continue; }
                    const f64 lo = std::floor(ts + 1e-6), frac = ts - lo;
                    RenderLayer::TemporalSample a{sm, w * static_cast<f32>(frac > 1e-3 ? 1.0 - frac : 1.0), Vec3{0, 0, 0}, lo};
                    a.content = true;
                    rl.temporal.push_back(std::move(a));
                    if (frac > 1e-3) {
                        RenderLayer::TemporalSample b{sm, w * static_cast<f32>(frac), Vec3{0, 0, 0}, lo + 1.0};
                        b.content = true;
                        rl.temporal.push_back(std::move(b));
                    }
                }
                break;   // um Tempo amplo por camada
            }
        }
        // TEMPO DO PACOTE DO AE (vários instantes): a mesma soma do Tempo amplo,
        // cada instante com o peso e a máscara de canal do efeito (FxTime.cpp).
        if (!packTaps.empty() && !wants_3d(comp, *l, time)
            && (rl.source.kind == LayerSource::Kind::Video || rl.source.kind == LayerSource::Kind::Nested)) {
            rl.temporal.clear();
            rl.blurMatrices.clear();
            rgbOn = false;
            for (const time_taps::Tap& tap : packTaps) {
                RenderLayer::TemporalSample a{m, tap.weight, tap.mask, static_cast<f64>(l->start.value) + tap.at};
                a.content = true;
                rl.temporal.push_back(std::move(a));
            }
        }
        // DETECTAR MOVIMENTO: o atraso (quadros) do primeiro efeito ligado. A
        // fonte nesse instante é buscada no bloco de vídeo (o decoder); a
        // comparação acontece na cadeia de efeitos (EffectGraph::build).
        i64 motionDelay = 0;
        if (effects_
            && (l->kind == LayerKind::Video || rl.source.kind == LayerSource::Kind::Nested)) {
            const ParameterRegistry* mp = effects_->params(motionDetectType_);
            const ParameterRegistry* dp = datamoshType_ ? effects_->params(datamoshType_) : nullptr;
            const u32 holdIndex = dp ? dp->find("hold_frames") : kInvalidIndex;
            for (const EffectInstance& inst : l->effects) {
                if (&inst >= copyBgEnd) break;   // Copiar fundo: o de depois é do fundo
                // DATAMOSH: a referência fica presa por Q quadros e renova — no
                // quadro local n, a fonte em n − ((n mod Q) + 1). Um quadro de
                // histórico por camada: vale o primeiro efeito que pede.
                if (inst.enabled && datamoshType_ && inst.type == datamoshType_ && dp && holdIndex < dp->count()) {
                    const f32 q = evaluate_param(l->tracks, inst, holdIndex, dp->at(holdIndex), local).v[0];
                    const i64 hold = std::isfinite(q) ? std::clamp<i64>(std::llround(q), 1, kDatamoshMaxHold) : 12;
                    motionDelay = ((local.value % hold) + hold) % hold + 1;
                    break;
                }
                const Effect* temporal=inst.enabled ? effects_->find(inst.type) : nullptr;
                if (temporal && temporal->wants_history() && inst.type!=motionDetectType_ && inst.type!=datamoshType_) {
                    const ParameterRegistry* specs=effects_->params(inst.type);
                    if (specs) {
                        std::vector<ParamValue> values;
                        values.reserve(specs->count());
                        for (u32 p=0;p<specs->count();++p) values.push_back(evaluate_param(l->tracks,inst,p,specs->at(p),local));
                        EffectEval evaluation;
                        evaluation.effect=temporal;evaluation.instance=&inst;evaluation.layer=l;
                        evaluation.values=values.data();evaluation.count=specs->count();
                        evaluation.localTime=local;evaluation.framesPerSecond=fps;
                        const f64 delay=temporal->history_delay_frames(evaluation);
                        if (std::isfinite(delay) && delay>=1.0) {
                            motionDelay=std::clamp<i64>(static_cast<i64>(std::floor(delay)),1,1200);
                            break;
                        }
                    }
                }
                if (!inst.enabled || inst.type != motionDetectType_ || !mp || mp->count() < 1) continue;
                const f32 d = evaluate_param(l->tracks, inst, 0, mp->at(0), local).v[0];
                motionDelay = std::isfinite(d) ? std::clamp<i64>(std::llround(d), 1, kMotionDetectMaxDelay) : 1;
                break;
            }
        }

        // APRIMORAR (temporal, 0.3.0): os vizinhos no tempo da FONTE que o
        // efeito pede (Effect::temporal_neighbors). Só vídeo e pré-composição
        // têm outro quadro; foto, texto e forma ficam no espacial. O vídeo
        // busca os quadros no bloco do decoder; a pré-composição, logo abaixo.
        rl.neighbors.clear();
        if (effects_ && (rl.source.kind == LayerSource::Kind::Video || rl.source.kind == LayerSource::Kind::Nested)) {
            std::vector<i32> offsets;
            temporal_neighbor_offsets(*l, *effects_, localF, fps, offsets, 0u, copyBgAt, planPlayback_);
            for (const i32 off : offsets) {
                RenderLayer::NeighborSample nb;
                nb.offset = off;
                rl.neighbors.push_back(std::move(nb));
            }
        }

        // PRÉ-COMPOSIÇÃO COM EFEITO DE TEMPO (beta 2140): o vídeo busca o
        // passado no decoder; a pré-composição não tem decoder — o passado
        // dela é a FILHA renderizada naquele instante. Sem isto, o eco somava
        // N cópias do quadro de agora (estourava), o Detectar movimento
        // comparava o quadro com ele mesmo (preto) e o RGB no tempo juntava
        // três canais iguais (nada). Cada instante extra é uma filha a mais em
        // `out.nested`, com o mesmo mapeamento de tempo da principal (entrada,
        // velocidade, reverso, remapeamento) e um espaço de ids próprio por
        // vaga: decoders e caches da filha principal não são puxados para trás.
        if (rl.source.kind == LayerSource::Kind::Nested && prepareDepth_ < 8
            && (rgbOn || motionDelay > 0 || !rl.temporal.empty() || !rl.neighbors.empty())) {
            const Composition* child = project.timeline().composition(l->nested.composition);
            if (child && child != &comp) {
                const f64 childFps = child->fps() > 0.0 ? child->fps() : fps;
                const i64 lastChild = std::max<i64>(0, child->duration().value - 1);
                // Mesmo deslocamento da camada (Posterizar tempo age em layerTime).
                const f64 layerShift = static_cast<f64>(layerTime.value - time.value);
                auto childFrame = [&](f64 compTime) {
                    const i64 t = static_cast<i64>(std::floor(compTime + layerShift + 1e-6));
                    const f64 f = l->source_frame(FrameIndex{t}) * childFps / fps;
                    return std::clamp<i64>(std::isfinite(f) ? static_cast<i64>(std::floor(f + 1e-6)) : 0, 0, lastChild);
                };
                const i64 mainCf = std::clamp<i64>(static_cast<i64>(std::floor(l->source_frame(layerTime) * childFps / fps + 1e-6)), 0, lastChild);
                std::vector<std::pair<i64, u32>> made;   // quadro da filha → índice
                u32 slot = 0;
                auto nestedAtFrame = [&](i64 cf) -> u32 {
                    if (cf == mainCf) return rl.source.nestedIndex;
                    for (const auto& [frame, index] : made) if (frame == cf) return index;
                    auto snap = std::make_unique<FrameSnapshot>();
                    const u32 savedSalt = nestSalt_;
                    const usize savedPathSize = renderInstancePath_.size();
                    renderInstancePath_.push_back(id.pack());
                    renderInstancePath_.push_back(l->nested.composition.pack());
                    renderInstancePath_.push_back(0x7E000000ull + slot++);   // vaga temporal
                    auto ns = nestedNamespaces_.find(renderInstancePath_);
                    if (ns == nestedNamespaces_.end()) {
                        if (nestedNamespaces_.size() >= 0x3FFFu) {
                            renderInstancePath_.resize(savedPathSize);
                            mark_incomplete(__FILE__, __LINE__);
                            return ~0u;
                        }
                        const u32 next = static_cast<u32>(nestedNamespaces_.size()) + 1u;
                        ns = nestedNamespaces_.emplace(renderInstancePath_, next).first;
                    }
                    nestSalt_ = ns->second;
                    ++prepareDepth_;
                    RenderSettings childSettings = settings;
                    childSettings.sceneEditor.enabled = false;
                    const CameraPassThrough savedThrough = g_cameraPassThrough;
                    g_cameraPassThrough = CameraPassThrough{};
                    prepare(*child, project, FrameIndex{cf}, media, imageLookup, imageCtx, childSettings, frameNumber,
                            playDirection, decodeMode, speed, *snap, static_cast<f64>(cf), {}, kInvalidIndex,
                            l->nested.overrides.empty() ? nullptr : &l->nested);
                    g_cameraPassThrough = savedThrough;
                    --prepareDepth_;
                    nestSalt_ = savedSalt;
                    renderInstancePath_.resize(savedPathSize);
                    frameNumber_ = frameNumber;
                    out.videoLayers += snap->videoLayers;
                    out.staleVideoFrames += snap->staleVideoFrames;
                    out.missingVideoFrames += snap->missingVideoFrames;
                    out.videoSourceWaits.insert(out.videoSourceWaits.end(),
                        snap->videoSourceWaits.begin(), snap->videoSourceWaits.end());
                    const u32 index = static_cast<u32>(out.nested.size());
                    out.nested.push_back(std::move(snap));
                    made.emplace_back(cf, index);
                    return index;
                };
                auto nestedAt = [&](f64 compTime) -> u32 { return nestedAtFrame(childFrame(compTime)); };
                if (rgbOn) {
                    for (u32 c = 0; c < 3; ++c)
                        rl.source.nestedChannel[c] = nestedAt(static_cast<f64>(time.value)
                                                              + static_cast<f64>(rgbOffsets[c] * rgbUnit * rgbAmount));
                }
                if (motionDelay > 0) rl.source.nestedHistory = nestedAt(static_cast<f64>(time.value - motionDelay));
                // 1.2.4 (bug 1 do Discord): cada instante da filha é uma vaga com
                // ids próprios, logo com DECODERS próprios para o vídeo de dentro.
                // Tempo amplo 30+30 numa pré-composição com vídeo abria 61 por
                // quadro; com todos em uso no quadro nenhum cede o lugar, e o
                // aparelho (teto 4–8 sessões) ficava sem codec e sem memória.
                // Com vídeo dentro: no máximo kMaxNestedVideoInstants instantes
                // distintos (pontas incluídas); os outros usam o mais próximo.
                {
                    constexpr usize kMaxNestedVideoInstants = 8;
                    std::vector<i64> frames;
                    frames.reserve(rl.temporal.size());
                    for (const RenderLayer::TemporalSample& sample : rl.temporal) frames.push_back(childFrame(sample.time));
                    std::vector<i64> distinct = frames;
                    std::sort(distinct.begin(), distinct.end());
                    distinct.erase(std::unique(distinct.begin(), distinct.end()), distinct.end());
                    if (distinct.size() > kMaxNestedVideoInstants) {
                        bool hasVideo = false;
                        const auto scan = [&](auto&& self, const Composition& c, u32 depth) -> void {
                            if (hasVideo || depth > 8) { hasVideo |= depth > 8; return; }
                            c.layers().for_each([&](LayerId, const Layer& inner) {
                                if (hasVideo) return;
                                if (inner.kind == LayerKind::Video) hasVideo = true;
                                else if (inner.kind == LayerKind::Composition)
                                    if (const Composition* g = project.timeline().composition(inner.nested.composition); g && g != &c)
                                        self(self, *g, depth + 1);
                            });
                        };
                        scan(scan, *child, 0);
                        if (hasVideo) {
                            std::vector<i64> reps(kMaxNestedVideoInstants);
                            for (usize r = 0; r < reps.size(); ++r)
                                reps[r] = distinct[static_cast<usize>(std::llround(static_cast<f64>(r) * (distinct.size() - 1)
                                                                                   / static_cast<f64>(reps.size() - 1)))];
                            for (i64& f : frames) {
                                i64 best = reps.front();
                                for (const i64 r : reps) if (std::llabs(r - f) < std::llabs(best - f)) best = r;
                                f = best;
                            }
                        }
                    }
                    for (usize s = 0; s < rl.temporal.size(); ++s) rl.temporal[s].nested = nestedAtFrame(frames[s]);
                }
                // Aprimorar: os vizinhos são quadros da FILHA (±k na grade dela).
                // Na ponta da filha o vizinho cairia no próprio quadro: sai.
                std::vector<RenderLayer::NeighborSample> kept;
                for (RenderLayer::NeighborSample& nb : rl.neighbors) {
                    const i64 cf = mainCf + nb.offset;
                    if (cf < 0 || cf > lastChild) continue;
                    nb.nested = nestedAtFrame(cf);
                    if (nb.nested != ~0u && nb.nested != rl.source.nestedIndex) kept.push_back(std::move(nb));
                }
                rl.neighbors = std::move(kept);
            } else {
                rl.neighbors.clear();
            }
        } else if (rl.source.kind == LayerSource::Kind::Nested) {
            rl.neighbors.clear();
        }

        // Partículas (8.2, ParticleScene.cpp): cena 3D, espaço mundo, emissão no
        // nascimento e desfoque por tempo. No espaço da composição a textura
        // já sai no lugar (composição ← camada = identidade).
        if (rl.source.kind == LayerSource::Kind::Particles) {
            prepare_particle_space(comp, *l, local, settings, inScene3d, rl, out);
            if (rl.particle.compSpace) {
                m = Mat4::identity();
                rl.compFromLayer = m;
                rl.texelScale = texel_scale_for(previewFactor);
            }
        }

        // Plano de efeitos ANTES do decode: é ele que diz se a camada pode
        // alcançar a tela (Fase 8C §19–22).
        if (out.plans.size() <= used) out.plans.emplace_back();
        {
            LayerPlacement placement;
            placement.compFromLayer = m;
            placement.compWidth = out.compWidth;
            placement.compHeight = out.compHeight;
            placement.layerWidth = rl.source.width;
            placement.layerHeight = rl.source.height;
            placement.sourceShift = srcShift;
            // The effect planner receives the projected 3D plane matrix.
            placement.inScene3d = inScene3d;
            fillSceneCamera(placement);
            if (l->threeD) {
                placement.layerWorldValid = true;
                placement.layerWorld = world_3d(comp, *l, time);
            }
            if (effectCameraActive) {
                placement.cameraActive = true;
                placement.cameraView = cam3d.view;
                placement.cameraFovY = cam3d.fovY;
            }
            if (particularSheet || cameraEmitter || envSheet) {
                placement.particleSpace = true;
                placement.worldFromLayer = particularSheet ? particularWorld : world_3d(comp, *l, time) * shiftM;
                placement.compFromWorld = compFromClip * viewProj3d;
                placement.particleLayerFromComp = particleLayerFromComp;
                const f64 previousTime = static_cast<f64>(time.value) - 1.0;
                const Mat4 previousCamera = settings.sceneEditor.enabled && !settings.finalQuality
                    ? compFromClip * viewProj3d
                    : comp_view_projection_frac(comp, previousTime, out.compWidth, out.compHeight);
                placement.previousParticleProjection = previousCamera * world_3d_frac(comp, *l, previousTime);
                if (!particularSheet) placement.previousParticleProjection = placement.previousParticleProjection * shiftM;
                // Linhas da vista = eixos da câmera no mundo.
                const Mat4& v = cam3d.view;
                placement.camRight = Vec3{v.col[0].x, v.col[1].x, v.col[2].x};
                placement.camUp = Vec3{v.col[0].y, v.col[1].y, v.col[2].y};
                if (particularSheet) {
                    rl.blurMatrices.clear();   // a folha não se move: o movimento é das partículas
                    rl.temporal.clear();
                }
                if (particularSheet && l->motionBlur && comp.motion_blur().enabled) {
                    placement.shutterAngle = comp.motion_blur().shutterAngle
                                           * motion_blur_amount(l->transform.motionBlurAmount);
                    placement.shutterPhase = comp.motion_blur().shutterPhase
                                           * motion_blur_amount(l->transform.motionBlurAmount);
                }
            }
            // Copiar fundo: a janela só com os efeitos antes dele.
            if (!inScene3d && rl.temporal.empty() && !rl.blurMatrices.empty())
                placement.exposureViewport = shutter_viewport(m, rl.blurMatrices, out.compWidth, out.compHeight);
            if (wireframe || mediaOnly) out.plans[used].clear();
            else EffectGraph::plan_f(*l, *effects_, localF, rl.texelScale, placement, this, out.plans[used], fps, &comp,
                                   0u, copyBgAt, draftQuality);
            // 1.2.0 (F1): Partículas 3D no modo Subquadros — o obturador das
            // formas. Quantas amostras: a mesma regra de trajeto das camadas
            // (velocidade das partículas + movimento da camada/pais/câmera);
            // cada instante leva o espaço 3D e a câmera reais dele.
            if (!wireframe && !mediaOnly) {
                EffectPlan& fxPlan = out.plans[used];
                const EffectTypeId particularType = effect_type_id(effect_keys::kParticular);
                for (const EffectEval& fx : fxPlan.evals) {
                    if (!fx.effect || fx.effect->type_id() != particularType) continue;
                    EffectEval probe = fx;
                    probe.placement = &fxPlan.placement;
                    particular::SubframeShutter need;
                    if (!particular::subframe_shutter(probe, need)) continue;
                    ShutterPlan window;
                    window.begin = need.beginFrames;
                    window.duration = need.durationFrames;
                    const bool editorCamera = settings.sceneEditor.enabled && !settings.finalQuality;
                    const LayerPlacement& base = fxPlan.placement;
                    const auto worldAt = [&](f64 offset) {
                        const Mat4 world = world_3d_frac(comp, *l, compositionTime + offset);
                        return particularSheet ? world : world * shiftM;
                    };
                    const auto cameraAt = [&](f64 offset) {
                        return camera_for_frac(comp, compositionTime + offset, out.compWidth, out.compHeight);
                    };
                    const auto compFromWorldAt = [&](const scene3d::SceneCamera& cam) {
                        return compFromClip * cam.imageTransform
                             * scene3d::camera_projection(cam, static_cast<f32>(out.compWidth)
                                                              / static_cast<f32>(std::max(1u, out.compHeight)))
                             * cam.view;
                    };
                    f64 travel = need.pixelsPerSecond * window.duration / fps * previewFactor;
                    if (base.particleSpace) {
                        travel += shutter_projected_path(window, static_cast<f32>(rl.source.width),
                            static_cast<f32>(rl.source.height), [&](f64 offset) {
                                const Mat4 camera = editorCamera ? base.compFromWorld : compFromWorldAt(cameraAt(offset));
                                return camera * worldAt(offset);
                            }, previewFactor);
                    }
                    const u32 limit = std::clamp<u32>(particular::kSubframeVertexBudget
                        / std::max(1u, need.verticesPerSample), 1u, ShutterPlan::kHardLimit);
                    window.count = shutter_sample_count(comp.motion_blur(), settings.finalQuality,
                        effective_quality(settings).motionBlurSamples, travel, need.changing || travel >= .01, limit);
                    if (window.count < 2) break;
                    auto samples = std::make_shared<std::vector<ParticleShutterSample>>(window.count);
                    for (u32 si = 0; si < window.count; ++si) {
                        ParticleShutterSample& sample = (*samples)[si];
                        sample.offset = window.offset(si);
                        if (!base.particleSpace) continue;
                        sample.worldFromLayer = worldAt(sample.offset);
                        if (editorCamera) {
                            sample.compFromWorld = base.compFromWorld;
                            sample.camRight = base.camRight;
                            sample.camUp = base.camUp;
                        } else {
                            const scene3d::SceneCamera cam = cameraAt(sample.offset);
                            sample.compFromWorld = compFromWorldAt(cam);
                            sample.camRight = Vec3{cam.view.col[0].x, cam.view.col[1].x, cam.view.col[2].x};
                            sample.camUp = Vec3{cam.view.col[0].y, cam.view.col[1].y, cam.view.col[2].y};
                        }
                    }
                    fxPlan.placement.particleShutter = std::move(samples);
                    break;   // um obturador por camada (o do primeiro Particular em Subquadros)
                }
            }
            // 1.2.6: Constelação (3D) no obturador da camada: o giro, o ruído, os
            // keyframes e a câmera 3D mexem a rede dentro do quadro.
            if (!wireframe && !mediaOnly && l->motionBlur && !cameraThrough && comp.motion_blur().enabled) {
                EffectPlan& fxPlan = out.plans[used];
                const EffectTypeId constellationType = effect_type_id(effect_keys::kConstellation);
                const ShutterPlan window = shutter_window(comp.motion_blur(), l->transform.motionBlurAmount);
                for (EffectEval& fx : fxPlan.evals) {
                    if (window.duration <= 0.0) break;
                    if (!fx.effect || fx.effect->type_id() != constellationType || !fx.aux.valid() || !fx.values) continue;
                    if (fx.effectIndex >= l->effects.size() || l->effects[fx.effectIndex].type != constellationType) continue;
                    const EffectInstance& instance = l->effects[fx.effectIndex];
                    const ParameterRegistry* params = effects_->params(instance.type);
                    if (!params || params->count() != fx.count) continue;
                    const bool editorCamera = settings.sceneEditor.enabled && !settings.finalQuality;
                    // A camada que anda já é borrada como imagem (blurMatrices):
                    // aí o mundo dela fica no instante do quadro, sem somar duas vezes.
                    const bool holdWorld = !rl.blurMatrices.empty();
                    const f64 baseTime = fx.time_frames();
                    std::vector<EffectEval> instants;
                    std::vector<LayerPlacement> places;
                    std::vector<ParamValue> values;
                    const auto sample = [&](ShutterPlan plan) {
                        instants.assign(plan.count, fx);
                        places.assign(plan.count, fxPlan.placement);
                        values.assign(static_cast<usize>(plan.count) * fx.count, ParamValue{});
                        for (u32 si = 0; si < plan.count; ++si) {
                            const f64 offset = plan.offset(si);
                            ParamValue* v = values.data() + static_cast<usize>(si) * fx.count;
                            for (u32 q = 0; q < fx.count; ++q) {
                                // Só o que a trilha muda dentro do quadro: o resto
                                // é o valor que o plano já resolveu.
                                const ParamValue at = evaluate_param_f(l->tracks, instance, q, params->at(q), localF + offset);
                                const ParamValue now = evaluate_param_f(l->tracks, instance, q, params->at(q), localF);
                                v[q] = std::memcmp(at.v, now.v, sizeof(at.v)) != 0 ? at : fx.values[q];
                            }
                            LayerPlacement& place = places[si];
                            if (!editorCamera) {
                                const scene3d::SceneCamera cam = camera_for_frac(comp, compositionTime + offset, out.compWidth, out.compHeight);
                                place.sceneView = cam.view;
                                place.sceneFovY = cam.fovY;
                                place.sceneCompFromWorld = compFromClip * cam.imageTransform
                                    * scene3d::camera_projection(cam, static_cast<f32>(out.compWidth)
                                                                     / static_cast<f32>(std::max(1u, out.compHeight)))
                                    * cam.view;
                                if (place.cameraActive) {
                                    place.cameraView = cam.view;
                                    place.cameraFovY = cam.fovY;
                                }
                            }
                            if (place.particleSpace && !holdWorld)
                                place.worldFromLayer = world_3d_frac(comp, *l, compositionTime + offset) * shiftM;
                            EffectEval& eval = instants[si];
                            eval.values = v;
                            eval.placement = &place;
                            eval.instance = &instance;
                            eval.layer = l;
                            eval.resources = this;
                            eval.fractionalTime = baseTime + offset;
                            eval.localTime = FrameIndex{static_cast<i64>(std::floor(eval.fractionalTime))};
                        }
                    };
                    ShutterPlan probe = window;
                    probe.count = 5;
                    sample(probe);
                    // 5 instantes no meio das fatias cobrem 4/5 do obturador.
                    const f64 travel = constellation::shutter_path(instants.data(), probe.count) * 1.25 * rl.texelScale;
                    ShutterPlan exposure = window;
                    exposure.count = shutter_sample_count(comp.motion_blur(), settings.finalQuality,
                        effective_quality(settings).motionBlurSamples, travel, false,
                        constellation::shutter_sample_limit(fx, settings.finalQuality));
                    if (exposure.count < 2) continue;
                    sample(exposure);
                    fx.resources = this;
                    (void)constellation::resolve_shutter(fx, instants);
                }
            }
            // Integrate the actual parameter curves; interpolating matrices
            // shrinks rotating objects and incorrectly anticipates Hold keys.
            const u32 foldIndex = out.plans[used].foldEffectIndex;
            if (layerShutter.duration > 0 && foldIndex < l->effects.size()
                && !inScene3d && !particularSheet && rl.temporal.empty() && !rgbOn) {
                const EffectInstance& instance = l->effects[foldIndex];
                const Effect* effect = effects_->find(instance.type);
                const ParameterRegistry* params = effects_->params(instance.type);
                std::vector<ParamValue> values(params ? params->count() : 0);
                auto matrixAt = [&](f64 offset) {
                    Mat4 fold = Mat4::identity();
                    if (effect && params) {
                        for (u32 p = 0; p < params->count(); ++p)
                            values[p] = evaluate_param_f(l->tracks, instance, p, params->at(p), localF + offset);
                        EffectEval eval;
                        eval.effect = effect; eval.instance = &instance; eval.layer = l;
                        eval.values = values.data(); eval.count = static_cast<u32>(values.size());
                        eval.fractionalTime = localF + offset; eval.framesPerSecond = fps;
                        eval.localTime = FrameIndex{static_cast<i64>(std::floor(eval.fractionalTime))};
                        eval.placement = &placement; eval.texelScale = rl.texelScale;
                        effect->resolve_resources(eval); // e.g. integrated oscillator phase at this sample
                        f32 opacity = 1.f;
                        (void)effect->fold_into_composite(eval, fold, opacity);
                    }
                    return shutterMatrix(offset) * fold;
                };
                const f64 travel = shutter_projected_path(layerShutter, static_cast<f32>(rl.source.width),
                    static_cast<f32>(rl.source.height), matrixAt, previewFactor);
                layerShutter.count = rl.source.glyphSets > 1 ? rl.source.glyphSets
                    : shutter_sample_count(comp.motion_blur(), settings.finalQuality,
                        effective_quality(settings).motionBlurSamples, travel);
                if (layerShutter.count > 1) {
                    rl.blurMatrices.resize(layerShutter.count);
                    for (u32 si = 0; si < layerShutter.count; ++si) rl.blurMatrices[si] = matrixAt(layerShutter.offset(si));
                    rl.blurIncludesFold = true;
                } else rl.blurMatrices.clear();
                const EffectPlan& plan = out.plans[used];
                out.plans[used].placement.exposureViewport = rl.blurMatrices.empty() ? Rect{} : shutter_viewport(
                    m * (plan.hasFold ? plan.foldMatrix : Mat4::identity()), rl.blurMatrices, out.compWidth, out.compHeight);
            }
        }
        if (!inScene3d) {
            // 2D composition has no depth. A domain effect can carry Z (for
            // its 3D orbit mode); keep XY and homogeneous W but do not let
            // that residual Z clip the entire 2D layer outside the GPU range.
            auto flatten = [](Mat4& matrix) { for (auto& column : matrix.col) column.z = 0.f; };
            flatten(rl.compFromLayer);
            for (auto& matrix : rl.blurMatrices) flatten(matrix);
            for (auto& sample : rl.temporal) flatten(sample.m);
            if (out.plans[used].hasFold) flatten(out.plans[used].foldMatrix);
        }
        // FORA DA TELA: a caixa da camada (com o Transform dobrado) não toca a
        // composição e nada na pilha dela pode trazer pixel para dentro (só
        // efeitos de cor, sem desfoque/eco/RGB no tempo, sem perspectiva) —
        // então ela não decodifica, não sobe textura e não gera passe. Vale
        // também para matte: uma matte fora da tela recorta exatamente como
        // uma matte ausente (nada no normal, tudo no invertido).
        // (A janela do Copiar fundo nunca sai: fora da tela ela ainda recorta —
        // a invertida vale para o quadro todo.)
        if (!isSourceInput && !prefixLayer.valid() && !inScene3d && rl.blurMatrices.empty() && rl.temporal.empty() && !rgbOn && copyBgAt == kInvalidIndex
            && rl.source.width > 0 && rl.source.height > 0) {
            const EffectPlan& plan = out.plans[used];
            bool colorOnly = true;
            for (const EffectStage& st : plan.stages) colorOnly &= st.kind == EffectStage::Kind::FusedColor;
            if (colorOnly) {
                const Mat4 mm = plan.hasFold ? m * plan.foldMatrix : m;
                const f32 lw = static_cast<f32>(rl.source.width), lh = static_cast<f32>(rl.source.height);
                f32 x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
                bool affine = true;
                for (const Vec2 c : {Vec2{0, 0}, Vec2{lw, 0}, Vec2{0, lh}, Vec2{lw, lh}}) {
                    const Vec4 q = mm * Vec4{c.x, c.y, 0, 1};
                    affine &= std::fabs(q.w - 1.0f) < 1e-4f;
                    x0 = std::min(x0, q.x); x1 = std::max(x1, q.x);
                    y0 = std::min(y0, q.y); y1 = std::max(y1, q.y);
                }
                // 2 px de folga: o filtro bilinear da borda.
                const f32 cw = static_cast<f32>(out.compWidth), chh = static_cast<f32>(out.compHeight);
                if (affine && (x1 < -2.0f || y1 < -2.0f || x0 > cw + 2.0f || y0 > chh + 2.0f)) {
                    if (rl.maskCount > 0) out.maskData.resize(rl.maskFirst);
                    ++out.culledLayers;
                    continue;
                }
            }
        }

        // Vídeo: pede o frame e pega o melhor disponível AGORA (nunca espera).
        if (rl.source.kind == LayerSource::Kind::Video && media) {
            const Asset* asset = project.asset(l->source);
            const VideoFlowFx flowFx = video_flow_fx(*l,layerTimeF,
                static_cast<f64>(comp.motion_blur().shutterAngle)/360.0, fps);
            LayerId decoderId=rid;
            const bool areaView = !l->effects.empty() &&
                l->effects.back().type == effect_type_id(effect_keys::kAreaDeepLight) &&
                (l->effects.size() == 1 || (l->effects.size() == 2 &&
                    l->effects[0].type == effect_type_id(effect_keys::kRotobrush) &&
                    l->effects[0].params.size() > ai::kRotoAreaSplitParam &&
                    l->effects[0].params[ai::kRotoAreaSplitParam].constant.v[0] > .5f));
            if (effectSourceDepth_>0 && asset) {
                std::vector<u64> path;
                for (usize part=0;part<renderInstancePath_.size();) {
                    if (part+1<renderInstancePath_.size()
                        && (renderInstancePath_[part+1]&0xFFFF000000000000ull)==0xC470000000000000ull) {
                        part+=2;
                    } else path.push_back(renderInstancePath_[part++]);
                }
                path.push_back(id.pack());path.push_back(l->source.pack());
                const f64 sourceSeconds=l->source_frame_f(flowFx.srcTimeline)/fps;
                i64 sourceFrame=0;
                if (asset->video.variableFrameRate && !asset->video.sampleTimestamps.empty()) {
                    const f64 ticks=sourceSeconds*std::max(1u,asset->video.timescale);
                    const auto end=std::upper_bound(asset->video.sampleTimestamps.begin(),asset->video.sampleTimestamps.end(),ticks);
                    sourceFrame=std::max<i64>(0,end-asset->video.sampleTimestamps.begin()-1);
                } else if (asset->video.variableFrameRate) {
                    // Missing timestamp metadata must not merge two potentially different VFR frames.
                    sourceFrame=static_cast<i64>(std::llround(sourceSeconds*1e6));
                } else sourceFrame=static_cast<i64>(std::floor(sourceSeconds*std::max(1.0,asset->video.fps)+1e-3));
                auto& slots=effectVideoSlots_[path];
                auto sample=slots.find(sourceFrame);
                if (sample==slots.end()) sample=slots.emplace(sourceFrame,static_cast<u32>(slots.size())).first;
                path.push_back(0xDEC0000000000000ull|sample->second);
                auto ns=nestedNamespaces_.find(path);
                if (ns==nestedNamespaces_.end()) {
                    if (nestedNamespaces_.size()>=0x3FFFu) {
                        mark_incomplete_memory(__FILE__,__LINE__);++out.missingVideoFrames;continue;
                    }
                    ns=nestedNamespaces_.emplace(std::move(path),static_cast<u32>(nestedNamespaces_.size())+1u).first;
                }
                decoderId=LayerId{0x40000000u|((ns->second&0x3FFFu)<<16)|(id.index&0xFFFFu),id.generation};
                rl.source.videoCacheKey=decoderId.pack();
            } else if (asset && !temporalHost && !flowFx.retime && flowFx.frameBlend == 0 &&
                       flowFx.vectorAmount == 0.f && !l->timeRemapEnabled && !l->speed_track() &&
                       l->rgbDelay == 0.f && l->echoCount == 0 && areaView) {
                // Light, material passes and split foreground/background can
                // share the decoded source. Require an exact timing match and
                // fall back to separate streams after an independent edit.
                // The table is local to this composition invocation, and
                // decoder IDs already carry its salted nested identity.
                const f64 at = l->source_frame_f(flowFx.srcTimeline);
                if (std::isfinite(at)) {
                    const auto end = areaVideoDecoders.begin() + areaVideoCount;
                    const auto shared = std::find_if(areaVideoDecoders.begin(), end, [&](const AreaVideoDecoder& other) {
                        return other.asset == l->source && other.frame == at && other.speed == l->speed &&
                               other.reversed == l->reversed && other.loop == l->loopMedia;
                    });
                    if (shared != end) decoderId = shared->decoder;
                    else if (areaVideoCount < areaVideoDecoders.size())
                        areaVideoDecoders[areaVideoCount++] = {l->source, rid, at, l->speed, l->reversed, l->loopMedia};
                    rl.source.videoCacheKey = decoderId.pack();
                }
            }
            VideoSource* src = media->source_for(decoderId, l->source, *asset, frameNumber, settings.finalQuality);
            const u32 missingBefore = out.missingVideoFrames;
            const u32 staleBefore = out.staleVideoFrames;
            // Fora do `if (src)`: o quadro mostrado da camada fica guardado com a
            // grade da fonte dele (0.5.4, heldVideo_ abaixo).
            VideoStreamInfo streamInfo{};
            const bool continuousVideo = settings.previewPlaying && !settings.finalQuality &&
                decodeMode == DecodeMode::Playback && prepareDepth_ == 0 && !temporalHost &&
                !flowFx.retime && !flowFx.frameBlend && flowFx.vectorAmount == 0.f &&
                !l->timeRemapEnabled && !l->loopMedia;
            PreviewVideoStep previewStep{comp.id().pack(), settings.mediaGeneration,
                settings.previewPlaybackGeneration};
            if (src) {
                src->set_epoch(settings.mediaGeneration);
                streamInfo = src->info();
                // Retime óptico / Motion Blur por vetores (0.1.8): o instante da fonte, o
                // modo dos quadros e o desfoque vetorial vêm dos efeitos, se houver.

                const f64 srcFrameF = l->source_frame_f(flowFx.srcTimeline);
                u8 frameBlend = flowFx.frameBlend;
                i64 mediaUs = static_cast<i64>(std::llround(srcFrameF * 1e6 / fps));
                const i64 dur = streamInfo.durationUs;
                if (dur > 0 && l->loopMedia) mediaUs = ((mediaUs % dur) + dur) % dur;
                mediaUs = std::clamp<i64>(mediaUs, 0, dur > 0 ? dur - 1 : std::numeric_limits<i64>::max());
                const i64 sourceMomentUs = mediaUs;
                // Mistura de quadros: posição FRACIONÁRIA na grade da fonte.
                i64 nextUs = -1;
                f32 blendT = 0.0f;
                f64 shutterTravel = 0.0;
                if (flowFx.vectorAmount != 0.0f) {
                    if (flowFx.retime) {
                        // Retime: o obturador cobre o tempo da fonte que o retime anda.
                        const f64 h = flowFx.shutter * 0.5, t0 = layerTimeF;
                        const f64 before = l->source_frame_f(flow_retime_timeline(*l, *flowFx.retime, t0 - h, fps));
                        const f64 after = l->source_frame_f(flow_retime_timeline(*l, *flowFx.retime, t0 + h, fps));
                        shutterTravel = std::fabs(srcFrameF - before) + std::fabs(after - srcFrameF);
                    } else {
                        shutterTravel = l->source_shutter_travel(layerTimeF, flowFx.shutter);
                    }
                }
                const bool wantVector = flowFx.vectorAmount != 0.0f && shutterTravel > 1e-8;
                // Motion Blur por vetores › Rastrear: quadro anterior — o par é
                // anterior → atual (no primeiro quadro do clipe, o próximo).
                bool backward = false;
                // 2.0.0: TOCANDO em que a fonte anda um número inteiro de quadros
                // por quadro de saída (1×, 2×…) ou ~2× ou mais, o intermediário
                // não acrescenta suavidade e custava um par de vetores novo POR
                // QUADRO, o caso mais caro. A prévia mostra o quadro da fonte; o
                // quadro parado e o export continuam calculando o intermediário.
                bool quickSource = false;
                if (frameBlend == 2 && !wantVector && (settings.previewPlaying || settings.previewWarming) && !settings.finalQuality && playDirection != 0
                    && !flowFx.replaceDuplicates && fps > 0.0 && streamInfo.fps > 0.0 && (flowFx.retime || l->timeRemapEnabled)) {
                    const f64 ahead = layerTimeF + playDirection;
                    const f64 b = l->source_frame_f(flowFx.retime ? flow_retime_timeline(*l, *flowFx.retime, ahead, fps) : ahead);
                    const f64 step = std::fabs(b - srcFrameF) * streamInfo.fps / fps;
                    quickSource = step >= 1.75 || (step > 0.5 && std::fabs(step - std::round(step)) <= 0.02);
                    if (quickSource) frameBlend = 0;
                }
                const bool nearest = (flowFx.retime || quickSource) && frameBlend == 0 && !wantVector;
                // Longe de 0 e de 0,5: a fase parada num deles não fica trocando de quadro.
                const f64 nearestAt = quickSource ? 0.6 : 0.5;
                if (streamInfo.preciseFrameTiming && (frameBlend >= 1 || wantVector || nearest)) {
                    bool currentReady = false;
                    const FrameRef current = src->frame_for(mediaUs, &currentReady);
                    if (currentReady && current && current->durationUs > 0) {
                        const i64 next = current->ptsUs + current->durationUs;
                        const f64 fraction = static_cast<f64>(mediaUs - current->ptsUs) / current->durationUs;
                        const bool between = frameBlend >= 1 && fraction > 0.01 && fraction < 0.99;
                        const i64 previous = current->ptsUs - current->durationUs;
                        if (wantVector && !between && flowFx.trackPrevious && previous >= 0) {
                            mediaUs = previous;
                            nextUs = current->ptsUs;
                            blendT = 0.0f;
                            backward = true;
                        } else if (dur <= 0 || next < dur) {
                            if (nearest && fraction >= nearestAt) {
                                mediaUs = next;
                            } else if (between || wantVector) {
                                nextUs = next;
                                blendT = between ? static_cast<f32>(fraction) : 0.0f;
                            }
                        }
                    }
                } else if (frameBlend >= 1 || wantVector) {
                    if (const f64 srcFps = streamInfo.fps; srcFps > 0.0) {
                        const f64 pos = srcFrameF / fps * srcFps;
                        const f64 idx = std::floor(pos + 1e-3);
                        const f64 frac = pos - idx;
                        const i64 us = static_cast<i64>(std::llround((idx + 1.0) * 1e6 / srcFps));
                        const bool inside = streamInfo.durationUs <= 0 || us < streamInfo.durationUs;
                        const bool between = frameBlend >= 1 && frac > 0.01 && frac < 0.99;
                        if (wantVector && !between && flowFx.trackPrevious && idx >= 1.0) {
                            mediaUs = static_cast<i64>(std::llround((idx - 1.0) * 1e6 / srcFps));
                            nextUs = static_cast<i64>(std::llround(idx * 1e6 / srcFps));
                            blendT = 0.0f;
                            backward = true;
                        } else if (inside && (between || wantVector)) {
                            nextUs = us;
                            blendT = between ? static_cast<f32>(frac) : 0.0f;
                        }
                    }
                }
                // Na grade de quadros da FONTE: o quadro que está na tela no
                // instante t (piso), não o "mais próximo". Composição a 60 sobre
                // vídeo a 30 cai a cada dois quadros exatamente entre dois
                // quadros da fonte — a meia distância de ambos, nenhum era
                // "exato", e o export esperava o decoder até estourar o prazo.
                if (const f64 srcFps = streamInfo.fps; srcFps > 0.0 && !streamInfo.preciseFrameTiming) {
                    const f64 rounding = nearest ? 1.0 - nearestAt + srcFps * 0.5e-6 : 1e-3;
                    const f64 idx = std::floor(static_cast<f64>(mediaUs) * srcFps / 1e6 + rounding);
                    mediaUs = static_cast<i64>(std::llround(idx * 1e6 / srcFps));
                }
                if (dur > 0) mediaUs = std::clamp<i64>(mediaUs, 0, last_source_timestamp(streamInfo,src->frame_duration_us()));
                // FLOW RETIME, "Substituir quadros duplicados" (0.3.0): o quadro da
                // fonte que REPETE o anterior (30 dentro de 60, quadro perdido ou
                // congelado) é refeito pelo optical flow entre os quadros
                // DISTINTOS em volta — P, o começo da série repetida, e N, o
                // primeiro diferente depois dela; na posição fracionária `pos` da
                // fonte, o instante entre os dois é t = (pos − P)/(N − P). A
                // decisão vem das assinaturas de luma (uma por quadro da fonte,
                // guardadas): a que falta faz a prévia mostrar o quadro como está
                // e o export esperar o quadro chegar.
                bool duplicateMissing = false;
                i64 duplicateWantUs = -1;
                auto useDuplicatePair = [&](i64 from, i64 to) {
                    if (to <= from) return;
                    const f64 t = static_cast<f64>(sourceMomentUs - from) / static_cast<f64>(to - from);
                    mediaUs = from;
                    nextUs = t > 1e-3 ? to : -1;
                    blendT = nextUs >= 0 ? static_cast<f32>(std::clamp(t, 0.0, 1.0)) : 0.0f;
                    if (nextUs >= 0 && frameBlend == 0) frameBlend = 2;
                };
                if (flowFx.retime && flowFx.replaceDuplicates && streamInfo.preciseFrameTiming && dur > 0) {
                    // Reach real presentation intervals through the decoder.
                    // Its advertised average FPS does not identify VFR neighbors.
                    bool exactCenter = false;
                    const FrameRef center = src->frame_for(sourceMomentUs, &exactCenter);
                    if (exactCenter && center && center->durationUs > 0) {
                        auto adjacent = [&](i64 us) -> FrameRef {
                            if (us < 0 || us >= dur) return {};
                            bool exact = false;
                            FrameRef candidate = src->frame_for(us, &exact);
                            if (exact && candidate) return candidate;
                            if (duplicateWantUs < 0) duplicateWantUs = us;
                            duplicateMissing = true;
                            return {};
                        };
                        auto same = [&](const FrameRef& a, const FrameRef& b) {
                            const u64 assetKey = l->source.pack();
                            const FrameSignature* sa = frame_signature(assetKey, a->ptsUs, a.get());
                            const FrameSignature* sb = frame_signature(assetKey, b->ptsUs, b.get());
                            return sa && sb && signatures_match(*sa, *sb, flowFx.duplicateSensitivity);
                        };
                        constexpr int reach = 6;
                        FrameRef first = center;
                        for (int i = 0; i < reach; ++i) {
                            FrameRef prev = adjacent(first->ptsUs - 1);
                            if (!prev || prev->ptsUs >= first->ptsUs || !same(prev, first)) break;
                            first = std::move(prev);
                        }
                        FrameRef previous = center, next;
                        for (int i = 0; i < reach && !duplicateMissing && previous->durationUs > 0; ++i) {
                            FrameRef candidate = adjacent(previous->ptsUs + previous->durationUs);
                            if (!candidate || candidate->ptsUs <= previous->ptsUs) break;
                            if (!same(previous, candidate)) {
                                next = std::move(candidate);
                                break;
                            }
                            previous = std::move(candidate);
                        }
                        if (next && (first->ptsUs < center->ptsUs || previous->ptsUs > center->ptsUs))
                            useDuplicatePair(first->ptsUs, next->ptsUs);
                    }
                } else if (flowFx.retime && flowFx.replaceDuplicates && dur > 0 && streamInfo.fps > 0.0
                           && (!asset || !asset->video.variableFrameRate)) {
                    const f64 srcFps = streamInfo.fps;
                    const i64 lastIndex = static_cast<i64>(std::max(0.0, std::ceil(static_cast<f64>(dur) * srcFps / 1e6 - 1e-6) - 1.0));
                    const i64 base = std::clamp<i64>(static_cast<i64>(std::floor(sourceMomentUs * srcFps / 1e6 + 1e-3)), 0, lastIndex);
                    auto usOf = [&](i64 i) { return static_cast<i64>(std::llround(static_cast<f64>(i) * 1e6 / srcFps)); };
                    const u64 assetKey = l->source.pack();
                    // A assinatura do quadro i; `pending` = o quadro ainda não chegou.
                    // Quadro presente sem pixels legíveis na CPU: sem assinatura,
                    // e conta como distinto (nunca prende o export).
                    auto sigOf = [&](i64 i, bool& pending) -> const FrameSignature* {
                        const i64 us = usOf(i);
                        if (const FrameSignature* s = find_signature(assetKey, us)) return s;
                        bool ex = false;
                        const FrameRef f = src->frame_for(us, &ex);
                        if (f && ex) return frame_signature(assetKey, us, f.get());
                        if (duplicateWantUs < 0) duplicateWantUs = us;
                        duplicateMissing = true;
                        pending = true;
                        return nullptr;
                    };
                    // 1 = repete o anterior, 0 = distinto, −1 = ainda não se sabe.
                    auto dupAt = [&](i64 i) -> int {
                        if (i <= 0) return 0;
                        bool pending = false;
                        const FrameSignature* a = sigOf(i, pending);
                        const FrameSignature* b = sigOf(i - 1, pending);
                        if (pending) return -1;
                        if (!a || !b) return 0;
                        return signatures_match(*a, *b, flowFx.duplicateSensitivity) ? 1 : 0;
                    };
                    constexpr i64 kReach = 6;   // série repetida mais longa que se refaz
                    bool known = true;
                    i64 first = base;
                    for (i64 k = 0; k < kReach; ++k) {
                        const int d = dupAt(first);
                        if (d < 0) { known = false; break; }
                        if (d == 0) break;
                        --first;
                    }
                    i64 next = base + 1;
                    for (i64 k = 0; known && k < kReach && next <= lastIndex; ++k) {
                        const int d = dupAt(next);
                        if (d < 0) { known = false; break; }
                        if (d == 0) break;
                        ++next;
                    }
                    if (known && next <= lastIndex && first < next && !(first == base && next == base + 1))
                        useDuplicatePair(usOf(first), usOf(next));
                }
                bool foregroundPinned = false;
                if (!settings.finalQuality) {
                    for (const auto& effect : out.plans[used].evals) {
                        if (effect.foregroundSourceTimeUs < 0) continue;
                        // Keep video and matte together while the AI worker catches
                        // up. An old mask over a newer moving subject cuts off limbs.
                        mediaUs = effect.foregroundSourceTimeUs;
                        nextUs = -1;
                        blendT = 0;
                        foregroundPinned = true;
                        break;
                    }
                }
                DecodeRequest req;
                i64 requiredTimes[8] = {mediaUs};
                u32 requiredCount = 1;
                if (nextUs >= 0) requiredTimes[requiredCount++] = nextUs;
                // Com mistura: primeiro o quadro atual; com ele no cache, o
                // seguinte (os dois precisam estar lá ao mesmo tempo).
                bool haveA = false;
                if (nextUs >= 0) (void)src->frame_for(mediaUs, &haveA);
                req.targetUs = nextUs >= 0 && haveA ? nextUs : mediaUs;
                req.mode = decodeMode;
                // Clipe reverso ou congelado: o decoder não tem embalo para a frente.
                req.direction = (l->speed == 0.0f || l->timeRemapEnabled) ? 0 : (l->reversed ? -playDirection : playDirection);
                f32 remapSlope = -1.0f;
                if (flowFx.retime && playDirection != 0) {
                    // Retime óptico: a direção é a do tempo da fonte no próximo quadro.
                    const f64 b = l->source_frame_f(flow_retime_timeline(*l, *flowFx.retime,
                                                                        layerTimeF + playDirection, fps));
                    req.direction = b > srcFrameF + 1e-6 ? 1 : (b < srcFrameF - 1e-6 ? -1 : 0);
                    remapSlope = static_cast<f32>(std::abs(b - srcFrameF));
                } else if (l->timeRemapEnabled && playDirection != 0) {
                    // Time remap (§16): a direção do DECODER é a da curva no
                    // próximo quadro — subindo, prefetch à frente; descendo,
                    // janela para trás; parada, só o alvo.
                    const f64 a = l->source_frame(layerTime);
                    const f64 b = l->source_frame(FrameIndex{layerTime.value + playDirection});
                    req.direction = b > a + 1e-6 ? 1 : (b < a - 1e-6 ? -1 : 0);
                    remapSlope = static_cast<f32>(std::abs(b - a));
                }
                // Com remap quem manda no consumo da fonte é a curva: em 4x a
                // janela de 1x esvaziava antes do decoder alcançar o alvo.
                req.speed = speed * (remapSlope >= 0.0f ? std::max(0.05f, remapSlope)
                    : std::max(0.0f, l->speed) * static_cast<f32>(flowFx.rate));
                req.realtime = decodeMode == DecodeMode::Playback && !settings.finalQuality && playDirection != 0;
                // Decode an adjacent reverse pair in one backward window,
                // instead of seeking to A and then forward again to B.
                if (decodeMode == DecodeMode::Playback && req.direction < 0 && nextUs > mediaUs
                    && nextUs - mediaUs <= src->frame_duration_us() * 3 / 2
                    && src->has_backward_window())
                    req.targetUs = nextUs;
                // O pedido do quadro principal: quem pede um quadro EXTRA (vizinho
                // do Aprimorar, assinatura de duplicado) só pede se ninguém trocou.
                const i64 mainTargetUs = req.targetUs;
                const DecodeMode mainMode = req.mode;
                if (continuousVideo && !foregroundPinned) {
                    previewStep.targetUs = mediaUs;
                    previewStep.direction = req.direction;
                }
                bool exact = false;
                rl.source.frame = src->frame_for(mediaUs, &exact,
                    decodeMode == DecodeMode::Playback && !settings.finalQuality ? req.direction : 0);
                // QUADRO DE OUTRO TRECHO (o fantasma do corte): sem o exato, a
                // fonte devolve o mais próximo que tem no cache — e na entrada
                // de um clipe isso pode ser o keyframe do seek ou o quadro antes
                // do ponto de entrada (no split, a imagem da PRIMEIRA metade),
                // ou o que sobrou de outro ponto do clipe (parado lá antes do
                // play). Ia para a tela por um instante e, depois do prazo, para
                // o arquivo exportado. Aproximado só vale se é um quadro deste
                // trecho e não está adiante do alvo na entrada ou durante a
                // reprodução contínua.
                // Sem candidato a camada fica sem quadro: a prévia segura a
                // imagem inteira anterior (PreviewRefill) e o export espera.
                if (rl.source.frame && !exact) {
                    const bool moving = (decodeMode == DecodeMode::Playback || decodeMode == DecodeMode::Scrub)
                                     && req.direction != 0;
                    const i64 entryFrames = std::max<i64>(2, static_cast<i64>(std::llround(fps * 0.5)));
                    const bool entering = moving && layerTime.value - l->start.value < entryFrames
                                       && !(settings.finalQuality && settings.approximateAhead);
                    if (!video_fallback_allowed(*l, *rl.source.frame.get(), mediaUs, fps, streamInfo,
                                                src->frame_duration_us(), entering ? req.direction : previewStep.direction)) {
                        rl.source.frame.reset();
                    } else if (previewStep.direction != 0) {
                        const auto prior = heldVideo_.find(rid.pack());
                        if (prior != heldVideo_.end()) {
                            const HeldVideoFrame& held = prior->second;
                            if (held.frame && held.asset == l->source.pack() && frameNumber - held.lastFrame == 1 &&
                                preview_video_hold_preferred(held.step, previewStep, held.frame->ptsUs, rl.source.frame->ptsUs) &&
                                video_fallback_allowed(*l, *held.frame.get(), mediaUs, fps, held.info,
                                                       held.frameUs, previewStep.direction)) {
                                rl.source.frame = held.frame;
                            }
                        }
                    }
                }
                if (nextUs >= 0) {
                    bool exactB = false;
                    FrameRef b = src->frame_for(nextUs, &exactB);
                    if (exact && exactB) {
                        rl.source.frameB = std::move(b);
                        rl.source.blendT = blendT;
                        // Aparelho em estado crítico: o preview mistura em vez de
                        // calcular o movimento de pixels (o export mantém o modo).
                        rl.source.blendMode = (frameBlend == 2 && !settings.finalQuality && std::min(settings.flowPolicyScale, settings.heavyScale) <= 0.25f) ? 1 : frameBlend;
                        rl.source.flowBase = flowFx.flowBase;
                        rl.source.flowQuality = flowFx.flowQuality;
                        rl.source.flowBias = flowFx.flowBias;
                        rl.source.flowCtl = flowFx.ctl;
                        rl.source.flowCtl.backward = backward;
                        // Flow spans this actual source pair, not one timeline
                        // frame. Normalize the remapped shutter by its PTS span
                        // so VFR, different frame rates, ramps and freezes agree.
                        const i64 pairUs = rl.source.frameB->ptsUs - rl.source.frame->ptsUs;
                        rl.source.vectorBlur = wantVector && pairUs > 0 && fps > 0.0
                            ? static_cast<f32>(std::clamp(flowFx.vectorAmount, -4.0f, 4.0f) * shutterTravel * 1e6 / (fps * std::llabs(pairUs)))
                            : 0.0f;
                        // Hyper Motion: tela parada (os dois quadros iguais pela
                        // assinatura de luma) = cópia, sem estimar movimento.
                        if (rl.source.blendMode == 3 && flowFx.replaceDuplicates && rl.source.vectorBlur <= 0.0f) {
                            const u64 assetKey = l->source.pack();
                            const FrameSignature* sa = find_signature(assetKey, rl.source.frame->ptsUs);
                            if (!sa) sa = frame_signature(assetKey, rl.source.frame->ptsUs, rl.source.frame.get());
                            const FrameSignature* sb = find_signature(assetKey, rl.source.frameB->ptsUs);
                            if (!sb) sb = frame_signature(assetKey, rl.source.frameB->ptsUs, rl.source.frameB.get());
                            if (sa && sb && signatures_match(*sa, *sb, 2.0f)) {
                                rl.source.frameB.reset();
                                rl.source.blendT = 0.0f;
                                rl.source.blendMode = 0;
                            }
                        }
                    } else if (exact && settings.previewPlaying && !settings.finalQuality) {
                        // A is current. Present it while B arrives, but do not
                        // store this temporary image as a completed pre-render.
                        // Rastrear anterior: o A é o quadro ANTERIOR; o atual,
                        // mesmo sem o par, é o que a tela mostra.
                        // 1.2.4 (item 9): o `b` aqui NÃO é o quadro pedido (é o
                        // mais próximo que o cache tem) — fica o A, que é exato.
                        if (backward && b && !flow_124_on()) rl.source.frame = std::move(b);
                        mark_incomplete(__FILE__, __LINE__);
                        // O A já é a imagem inteira: a tela pode mostrá-lo. Com o
                        // desfoque vetorial, não: o A cru (nítido) no meio dos
                        // quadros borrados piscava; a tela repete o último
                        // completo, como faz quando falta o quadro sem efeito.
                        if (!(wantVector && flow_124_on())) ++pairWaitMarks_;
                    } else {
                        exact = false;
                    }
                }
                rl.source.frameExact = exact;

                // RGB NO TEMPO: as fontes extras da MESMA camada, uma por
                // canal. Aqui, e não no acúmulo do desfoque de movimento,
                // porque só aqui o decoder é consultado — e o cache de quadros
                // faz as três leituras custarem o mesmo que uma quando os
                // instantes são próximos, que é sempre o caso.
                if (rgbOn) {
                    const i64 dur2 = streamInfo.durationUs;
                    i64 chanUs[3] = {0, 0, 0};
                    for (u32 c = 0; c < 3; ++c) {
                        const f64 shifted = static_cast<f64>(time.value)
                                          + static_cast<f64>(rgbOffsets[c] * rgbUnit * rgbAmount);
                        f64 us = l->source_frame(FrameIndex{static_cast<i64>(std::llround(shifted))}) * 1e6 / fps;
                        if (const f64 srcFps = streamInfo.fps; srcFps > 0.0 && !streamInfo.preciseFrameTiming) {
                            us = std::llround(std::floor(us * srcFps / 1e6 + 1e-3) * 1e6 / srcFps);
                        }
                        if (dur2 > 0) us = std::clamp<f64>(us, 0.0, static_cast<f64>(last_source_timestamp(streamInfo,src->frame_duration_us())));
                        chanUs[c] = static_cast<i64>(std::llround(us));
                        requiredTimes[requiredCount++] = chanUs[c];
                    }
                    // O canal MAIS ANTIGO do próximo quadro (um quadro da fonte
                    // adiante) já passou pelo decoder; sem esta reserva o cache
                    // o despejava (o mais longe do foco, que está no canal mais
                    // novo) e TODO quadro do export voltava ao keyframe para
                    // buscá-lo: ~90x mais lento, e em aparelho com GOP longo o
                    // prazo de 4 s estourava ("quadros de video indisponiveis").
                    if (requiredCount < 6) {
                        const i64 oldest = std::min(chanUs[0], std::min(chanUs[1], chanUs[2]));
                        requiredTimes[requiredCount++] = oldest + src->frame_duration_us();
                    }
                    // One decoder has one active target. Submitting A/R/G/B
                    // every prepare cancelled earlier channels before delivery.
                    // Request the first missing sample and retain the completed
                    // ones; the next prepare advances to the next missing sample.
                    bool requestedMissing = !exact;
                    req.mode = DecodeMode::Still;
                    req.direction = 0;
                    req.retainPreroll = true;
                    for (u32 c = 0; c < 3; ++c) {
                        bool ex = false;
                        rl.source.channel[c].frame = src->frame_for(chanUs[c], &ex);
                        rl.source.channel[c].mask = kChannelMasks[c];
                        if (!ex && !requestedMissing) {
                            req.targetUs = chanUs[c];
                            requestedMissing = true;
                        }
                        // O quadro APROXIMADO serve para o preview (melhor um
                        // canal fora do lugar do que um buraco), mas o export
                        // ESPERA: um RGB no tempo que mostrasse o quadro atual
                        // no vermelho não seria o efeito, seria um bug.
                        if (!rl.source.channel[c].frame || !ex) ++out.missingVideoFrames;
                    }
                    rl.source.channelCount = 3;
                }
                // TIMESLICE em vídeo: o quadro da fonte de cada faixa. O decoder
                // segura poucos quadros; o que já virou textura (sliceCache_)
                // não é pedido de novo. Um pedido por prepare, como o RGB no
                // tempo: o próximo prepare avança para a próxima faixa que falta.
                //   frame + sourceUs >= 0 → quadro exato novo: converter e guardar
                //   frame + sourceUs <  0 → aproximado: só a prévia, não guarda
                //   sem frame             → já está no cache da GPU
                // TOCANDO, nenhuma faixa vira pedido: o pedido Still trocava o
                // alvo do decoder a cada quadro (a faixa mais antiga que faltava
                // fica ATRÁS do playhead: seek ao keyframe), o pedido do quadro
                // atual voltava no prepare seguinte, cortava o decode da faixa
                // (descartada no caminho) e o seguinte pedia de novo — o decoder
                // vivia de seek e a prévia congelava. Tocando, as faixas entram
                // quando passam pela janela do playback (as de trás já viraram
                // textura quando estavam à frente); a que ainda não chegou sai
                // aproximada. Parado, o render seguinte busca o resto.
                if (rl.per_sample_content()) {
                    bool requestedMissing = !exact || (settings.previewPlaying && !settings.finalQuality);
                    const u64 sliceKey = rl.id.pack();
                    for (RenderLayer::TemporalSample& sample : rl.temporal) {
                        f64 us = l->source_frame(FrameIndex{static_cast<i64>(std::llround(sample.time))}) * 1e6 / fps;
                        if (const f64 srcFps = streamInfo.fps; srcFps > 0.0 && !streamInfo.preciseFrameTiming)
                            us = std::llround(std::floor(us * srcFps / 1e6 + 1e-3) * 1e6 / srcFps);
                        us = std::max(us, 0.0);
                        if (streamInfo.durationUs > 0)
                            us = std::min(us, static_cast<f64>(last_source_timestamp(streamInfo, src->frame_duration_us())));
                        const i64 sliceUs = static_cast<i64>(std::llround(us));
                        sample.sourceUs = sliceUs;
                        sample.frame.reset();
                        if (has_slice_texture(sliceKey, sliceUs)) continue;
                        bool ex = false;
                        FrameRef f = src->frame_for(sliceUs, &ex);
                        if (f && ex) { sample.frame = std::move(f); continue; }
                        // Faixa que falta NÃO conta como quadro de vídeo faltando:
                        // o decoder não segura todas ao mesmo tempo, e o export só
                        // renderiza quando nada falta. O desenho marca o quadro
                        // como incompleto; o render guarda as faixas que já
                        // chegaram e o export tenta de novo até fechar todas.
                        // A prévia mostra a aproximada enquanto isso (parada, o
                        // quadro também fica incompleto: ver finish_render).
                        if (f && !settings.finalQuality) { sample.frame = std::move(f); sample.sourceUs = -1; }
                        if (!requestedMissing) {
                            req.targetUs = sliceUs;
                            req.mode = DecodeMode::Still;
                            req.direction = 0;
                            req.retainPreroll = true;
                            requestedMissing = true;
                            if (requiredCount < 8) requiredTimes[requiredCount++] = sliceUs;
                        }
                    }
                }
                // APRIMORAR: os vizinhos no tempo — quadros da FONTE ±k em volta
                // do que está na tela. O exato vira textura no MESMO cache das
                // faixas do TimeSlice (o que já virou textura não é pedido de
                // novo); um pedido ao decoder por prepare, só depois do quadro
                // atual. Tocando, usamos só o que o decoder principal tem em
                // cache, sem interromper a reprodução. Para VFR, um quadro é
                // exato quando seu intervalo de apresentação cobre o instante.
                if (!rl.neighbors.empty()) {
                    const bool grid = !streamInfo.preciseFrameTiming && streamInfo.fps > 0.0;
                    const i64 frameUs = src->frame_duration_us() > 0 ? src->frame_duration_us()
                        : static_cast<i64>(std::llround(1e6 / std::max(1.0, streamInfo.fps)));
                    const i64 lastUs = streamInfo.durationUs > 0 ? last_source_timestamp(streamInfo, src->frame_duration_us())
                                                                 : std::numeric_limits<i64>::max() / 4;
                    const i64 baseUs = rl.source.frame ? rl.source.frame->ptsUs : mediaUs;
                    const f64 baseIndex = grid ? std::floor(static_cast<f64>(baseUs) * streamInfo.fps / 1e6 + 0.5) : 0.0;
                    const u64 sliceKey = rl.id.pack() ^ (compact_video_neighbors(&out.plans[used])
                        ? kCompactNeighborSliceSalt : kNeighborSliceSalt);
                    const bool mayAsk = settings.finalQuality || !settings.previewPlaying;
                    bool asked = req.targetUs != mainTargetUs || req.mode != mainMode;
                    std::vector<RenderLayer::NeighborSample> kept;
                    kept.reserve(rl.neighbors.size());
                    for (RenderLayer::NeighborSample& nb : rl.neighbors) {
                        i64 us = grid ? static_cast<i64>(std::llround((baseIndex + nb.offset) * 1e6 / streamInfo.fps))
                                      : baseUs + static_cast<i64>(nb.offset) * frameUs;
                        if (!grid && rl.source.frame) {
                            if (nb.offset == -1) us = baseUs - 1;
                            if (nb.offset == 1 && rl.source.frame->durationUs > 0)
                                us = baseUs + rl.source.frame->durationUs;
                        }
                        if (us < 0 || us > lastUs || us == baseUs) continue;   // além da fonte: esse lado não tem vizinho
                        nb.sourceUs = us;
                        nb.frame.reset();
                        if (has_slice_texture(sliceKey, us)) { kept.push_back(std::move(nb)); continue; }
                        bool ex = false;
                        FrameRef f = src->frame_for(us, &ex);
                        if (f && ex) {
                            if (f->ptsUs != baseUs) { nb.frame = std::move(f); kept.push_back(std::move(nb)); }
                            continue;
                        }
                        if (!mayAsk) {
                            if (nb.offset == -1) {
                                const auto held = heldVideo_.find(rid.pack());
                                if (held != heldVideo_.end() && held->second.asset == l->source.pack() && held->second.frame) {
                                    const FrameRef& prior = held->second.frame;
                                    if (prior->ptsUs < baseUs && (prior->covers(us)
                                            || (grid && std::abs(prior->ptsUs - us) <= frameUs / 2))) {
                                        nb.frame = prior;
                                        kept.push_back(std::move(nb));
                                        continue;
                                    }
                                }
                            }
                            if (!grid && f && (f->ptsUs - baseUs) * nb.offset > 0) {
                                nb.sourceUs = f->ptsUs;
                                nb.frame = std::move(f);
                                kept.push_back(std::move(nb));
                            }
                            continue;
                        }
                        if (mayAsk && exact && !asked) {
                            req.targetUs = us;
                            req.mode = DecodeMode::Still;
                            req.direction = 0;
                            req.retainPreroll = true;
                            if (requiredCount < 8) requiredTimes[requiredCount++] = us;
                            asked = true;
                        }
                        // The render stores available neighbors before retrying.
                        // The decoder only needs to hold the current picture and
                        // the next requested neighbor, even for long trails.
                        kept.push_back(std::move(nb));
                    }
                    rl.neighbors = std::move(kept);
                }
                // Substituir duplicados: a assinatura que falta (um pedido por prepare).
                if (duplicateMissing && duplicateWantUs >= 0) {
                    if (requiredCount < 8) requiredTimes[requiredCount++] = duplicateWantUs;
                    const bool asked = req.targetUs != mainTargetUs || req.mode != mainMode;
                    if ((settings.finalQuality || !settings.previewPlaying) && exact && !asked) {
                        req.targetUs = duplicateWantUs;
                        req.mode = DecodeMode::Still;
                        req.direction = 0;
                        req.retainPreroll = true;
                    }
                    if (settings.finalQuality) ++out.missingVideoFrames;
                    else if (!settings.previewPlaying) mark_incomplete(__FILE__, __LINE__);
                }
                // DETECTAR MOVIMENTO: a mesma fonte `motionDelay` quadros da
                // timeline ANTES (no começo do clipe, presa ao primeiro quadro:
                // sem passado, sem movimento). O cache guarda os dois juntos;
                // tocando, o quadro de trás acabou de passar pelo decoder.
                if (motionDelay > 0) {
                    f64 us = l->source_frame(FrameIndex{layerTime.value - motionDelay}) * 1e6 / fps;
                    if (const f64 srcFps = streamInfo.fps; srcFps > 0.0 && !streamInfo.preciseFrameTiming) {
                        us = std::llround(std::floor(us * srcFps / 1e6 + 1e-3) * 1e6 / srcFps);
                    }
                    us = std::max(us, 0.0);
                    if (streamInfo.durationUs > 0)
                        us = std::min(us, static_cast<f64>(last_source_timestamp(streamInfo, src->frame_duration_us())));
                    const i64 histUs = static_cast<i64>(std::llround(us));
                    if (requiredCount < 8) requiredTimes[requiredCount++] = histUs;
                    // O de trás do PRÓXIMO quadro (um quadro da fonte adiante):
                    // sem a reserva o cache o despejava e o export voltava ao
                    // keyframe a cada quadro (o mesmo cuidado do RGB no tempo).
                    if (requiredCount < 8) requiredTimes[requiredCount++] = histUs + src->frame_duration_us();
                    bool histExact = false;
                    rl.source.historyFrame = src->frame_for(histUs, &histExact);
                    // Preview tocando: não interrompe o decoder para buscar o
                    // passado (um quadro aproximado serve). Parado, no scrub e
                    // no export, o decoder vai buscá-lo — depois do atual.
                    if (!histExact && exact && rl.source.channelCount == 0
                        && (settings.finalQuality || decodeMode != DecodeMode::Playback)) {
                        req.targetUs = histUs;
                        req.mode = DecodeMode::Still;
                        req.direction = 0;
                        req.retainPreroll = true;
                    }
                    // O export (e o quadro parado) ESPERA o quadro exato:
                    // comparar com o quadro errado inventaria (ou apagaria)
                    // movimento. Tocando, o aproximado passa (sem engasgo).
                    if ((!rl.source.historyFrame || !histExact)
                        && (settings.finalQuality || decodeMode != DecodeMode::Playback)) ++out.missingVideoFrames;
                }
                src->cache().set_required_times(requiredTimes, requiredCount, src->frame_duration_us() / 2);
                src->request(req);
                if (out.playbackPtsUs < 0 && rl.source.frame) {
                    out.playbackStream = streamInfo;
                    out.playbackDecode = src->stats();
                    out.playbackTargetUs = mediaUs;
                    out.playbackPtsUs = rl.source.frame->ptsUs;
                    out.playbackDurationUs = rl.source.frame->durationUs;
                    out.playbackPixelFormat = static_cast<u32>(rl.source.frame->format);
                }
                if (!rl.source.frame) ++out.missingVideoFrames;
                else if (!exact) ++out.staleVideoFrames;
            }
            if (!src) ++out.missingVideoFrames;
            if (settings.finalQuality && (out.missingVideoFrames != missingBefore
                    || out.staleVideoFrames != staleBefore)) {
                const auto sourceStats = src ? src->stats() : VideoSource::Stats{};
                const auto startup = src ? MediaManager::SourceStartup::Ready : media->source_startup(decoderId, l->source);
                out.videoSourceWaits.push_back({decoderId, l->source,
                    sourceStats.framesDelivered + sourceStats.framesDiscarded,
                    startup == MediaManager::SourceStartup::Opening,
                    out.missingVideoFrames != missingBefore,
                    out.staleVideoFrames != staleBefore,
                    startup == MediaManager::SourceStartup::Failed});
            }
            // 0.5.4 ("coloquei 3 vídeos e alguns não apareciam", iPhone): a camada
            // que JÁ mostrou um quadro não some da prévia enquanto o decoder dela
            // é recusado, reaberto, trocado pelo proxy ou espera a vez de abrir —
            // o último quadro dela fica (marcado como aproximado: a prévia
            // continua tentando, nada disso vai para o cache de prévia nem para o
            // export, que tem o próprio caminho e espera o quadro exato). Mesma
            // regra do aproximado do cache: só um quadro do trecho desta camada,
            // e nada "do futuro" logo na entrada de um clipe tocando.
            if (!settings.finalQuality) {
                const u64 heldKey = rid.pack();
                if (rl.source.frame) {
                    HeldVideoFrame& held = heldVideo_[heldKey];
                    if (held.frame.get() != rl.source.frame.get()) {
                        held.frame = rl.source.frame;
                        held.info = streamInfo;
                        held.frameUs = src ? src->frame_duration_us() : 0;
                    }
                    held.asset = l->source.pack();
                    held.lastFrame = frameNumber;
                    held.step = previewStep;
                } else if (auto it = heldVideo_.find(heldKey); it != heldVideo_.end() && it->second.frame
                           && it->second.asset == l->source.pack() && rl.source.channelCount == 0
                           && it->second.step.composition == previewStep.composition
                           && !rl.per_sample_content() && rl.neighbors.empty() && motionDelay <= 0
                           && out.missingVideoFrames == missingBefore + 1 && out.staleVideoFrames == staleBefore) {
                    HeldVideoFrame& held = it->second;
                    const i64 frameUs = held.frameUs > 0 ? held.frameUs
                        : static_cast<i64>(std::llround(1e6 / std::max(1.0, held.info.fps > 0.0 ? held.info.fps : fps)));
                    const i64 targetUs = video_media_us(l->source_frame(layerTime), fps, held.info, frameUs);
                    const bool moving = (decodeMode == DecodeMode::Playback || decodeMode == DecodeMode::Scrub)
                                     && playDirection != 0;
                    const i64 entryFrames = std::max<i64>(2, static_cast<i64>(std::llround(fps * 0.5)));
                    if (!src && continuousVideo && l->speed != 0.f) {
                        previewStep.targetUs = targetUs;
                        previewStep.direction = l->reversed ? -playDirection : playDirection;
                    }
                    const i32 direction = moving && (previewStep.direction != 0 || layerTime.value - l->start.value < entryFrames)
                        ? (l->reversed ? -playDirection : playDirection) : 0;
                    const bool mayHold = previewStep.direction == 0 ||
                        (frameNumber - held.lastFrame == 1 && previewStep.follows(held.step));
                    if (mayHold && video_fallback_allowed(*l, *held.frame.get(), targetUs, fps, held.info, frameUs, direction)) {
                        rl.source.frame = held.frame;
                        rl.source.frameExact = false;
                        rl.source.frameB.reset();
                        held.lastFrame = frameNumber;
                        held.step = previewStep;
                        out.missingVideoFrames = missingBefore;
                        ++out.staleVideoFrames;
                    }
                }
            }
            if (!rl.source.frame) {
                // Ainda nada decodificado (primeiro frame a caminho): a layer
                // fica de fora deste frame; o callback da fonte acorda o render.
                continue;
            }
        }

        // Imagem nova: sobe uma vez (a cópia dos pixels só acontece aqui).
        if (rl.source.kind == LayerSource::Kind::Image && backend_ && l->kind == LayerKind::Image) {
            const u64 key = l->source.pack();
            // Rig posado: `width/height` viram a CAIXA da pose (maior que a
            // foto); a textura é a foto, no tamanho dos pixels. Com a caixa, o
            // envio lia além do fim dos pixels e o app fechava ao dobrar um osso.
            const bool posed = rl.source.rigCount > 0;
            const u32 imgW = posed ? rl.source.rigImageW : rl.source.width;
            const u32 imgH = posed ? rl.source.rigImageH : rl.source.height;
            const ImageUpload sent = ensure_image_texture(key, rl.source.pixels, imgW, imgH,
                                                          posed ? 4.0f : rl.texelScale, frameNumber, "imagem");
            if (sent == ImageUpload::Pending || sent == ImageUpload::Missing) {
                // A foto está vindo do arquivo: a camada fica de fora deste
                // preparo, como o vídeo sem quadro (a tela segura a imagem
                // anterior e o cache acorda o render quando ela chega).
                if (sent == ImageUpload::Pending) ++out.missingVideoFrames;
                else mark_incomplete(__FILE__, __LINE__);
                continue;
            }
            // A foto que cobria as outras chegou e tem transparência: as de
            // baixo ficaram de fora deste preparo, então ele não vale.
            if (!coveredImages.empty() && coveredImages[i] == 2 && image_coverage(rl.source.pixels) != 1) ++out.missingVideoFrames;
            rl.source.pixels = nullptr;   // não vale fora do lock
        }

        // Camada 2D no espaço 3D: entra na cena (profundidade de verdade com os
        // modelos e as outras camadas 3D vizinhas na pilha). Com eco ou modo de
        // mistura ela continua na composição, como antes. Com DESFOQUE ela fica
        // na cena: a cena vira K sub-quadros e o plano vai em cada um na matriz
        // do sub-quadro. Fora da cena as faces de um cubo de camadas perdiam a
        // profundidade e se desenhavam na ordem da pilha (as de trás por cima).
        // Partículas 3D entram no grupo como billboards (ParticleScene), não
        // como plano.
        const bool particles = rl.source.kind == LayerSource::Kind::Particles;
        // Partículas 3D (folha do Particular) vizinhas de camadas 3D: entram na cena,
        // e a profundidade decide o que fica na frente. Sem vizinho 3D, a folha de sempre.
        if (particularSheet && !clipInvolved && rl.matteMode == MatteMode::None && !rl.matteOnly && l->masks.empty()
            && rl.blend == BlendMode::Normal && rl.temporal.empty() && !out.plans[used].hasFold
            && out.plans[used].evals.size() == 1 && copyBgAt == kInvalidIndex) {
            EffectEval only = out.plans[used].evals.front();
            only.placement = &out.plans[used].placement;
            auto neighbor3d = [&](i64 step) {
                for (i64 k = static_cast<i64>(i) + step; k >= 0 && k < static_cast<i64>(order.size()); k += step) {
                    const Layer* o = comp.layer(order.at(static_cast<u32>(k)));
                    if (!o || !o->visible || !o->contains_time(time)) continue;
                    if (o->kind == LayerKind::Camera || o->kind == LayerKind::Light || o->kind == LayerKind::Null) continue;
                    return o->kind == LayerKind::Model3D || wants_3d(comp, *o, time);
                }
                return false;
            };
            if (only.effect->scene_capable(only) && (neighbor3d(-1) || neighbor3d(1))) {
                rl.effectInScene = true;
                rl.particle.inScene = true;
                // 1.2.0 (F1): Subquadros dentro da cena — o grupo amostra o
                // obturador (o `changing` dele) e cada subquadro desloca o
                // tempo do efeito (scene_particle_draws). A folha não desenha.
                if (only.effect->type_id() == effect_type_id(effect_keys::kParticular)
                    && only.count > particular::kBlurMode && only.e(particular::kBlurMode) == particular::kBlurSubframes
                    && l->motionBlur && comp.motion_blur().enabled && only.placement->shutterAngle > 0.0f) {
                    rl.particle.blur = true;
                    rl.particle.blurAmount = motion_blur_amount(l->transform.motionBlurAmount);
                    rl.particle.fps = static_cast<f32>(fps);
                }
            }
        }
        const bool asPlane = (inScene3d || rl.effectInScene) && rl.temporal.empty() && rl.blend == BlendMode::Normal
                          && (!particles || rl.particle.inScene) && !out.plans[used].hasFold
                          && rl.matteMode == MatteMode::None && !rl.matteOnly && !clipInvolved
                          && copyBgAt == kInvalidIndex;   // a janela do Copiar fundo é um desenho 2D próprio
        if (asPlane) {
            if (!groupOpen || out.scenes.empty()) {
                out.scenes.emplace_back();
                RenderLayer g;
                g.id = rid;
                g.source.kind = LayerSource::Kind::Scene3D;
                g.source.sceneGroup = static_cast<u32>(out.scenes.size() - 1);
                g.source.width = out.compWidth;
                g.source.height = out.compHeight;
                g.compFromLayer = Mat4::identity();
                g.texelScale = previewFactor;
                // O plano de efeitos desta camada vai com ela (índice seguinte).
                EffectPlan planeFx = std::move(out.plans[used]);
                out.plans[used].clear();
                out.layers.push_back(std::move(g));
                ++used;
                if (out.plans.size() <= used) out.plans.emplace_back();
                out.plans[used] = std::move(planeFx);
                groupOpen = true;
                if (!rl.matteOnly) lastDrawOrder = i;
            }
            if (particles || rl.effectInScene) {
                out.scenes.back().particleLayers.push_back(used);
            } else {
                rl.planeGroup = static_cast<i32>(out.scenes.size() - 1);
                out.plans[used].placement.scenePlane = true;
                // O mundo da camada (o mesmo de `m`, sem a projeção): as luzes
                // da composição iluminam o plano pela normal dele.
                rl.worldFromLayer = world_3d_frac(comp, *l, compositionTime);
                if (shifted) rl.worldFromLayer = rl.worldFromLayer * shiftM;
                rl.acceptsLights = l->acceptsLights;
                out.scenes.back().planeLayers.push_back(used);
            }
        } else {
            groupOpen = false;
            if (!rl.matteOnly && !rl.particle.inScene) lastDrawOrder = i;
        }
        out.layers.push_back(std::move(rl));
        ++used;
        if (copyBgAt != kInvalidIndex) {
            // COPIAR FUNDO: esta foi a janela (não desenha; a opacidade da
            // camada vale no fundo). A próxima passada desta MESMA camada monta
            // o fundo: o --i desfaz o ++i do laço.
            RenderLayer& window = out.layers.back();
            window.windowOnly = true;
            copyBgOpacity = window.opacity;
            window.opacity = 1.0f;
            copyBgWindow = static_cast<i32>(out.layers.size() - 1);
            copyBgFirst = copyBgGlass ? copyBgAt : copyBgAt + 1;
            copyBgPass = i;
            --drawStep;
        }
    }
    // Plan temporal source prefixes after every layer kind has produced its plan.
    // Recursive preparation must run after plan_f releases its thread-local scratch.
    if (prefixLayer.valid()) {
        out.temporalSourceLayer = render_id(prefixLayer).pack();
        for (auto &plan : out.plans)
            plan.placement.preserveFullExtent = true;
    }
    // Só existe quando há pedido temporal: na STL do MSVC um mapa vazio já aloca (2 por quadro, sem uso).
    std::optional<std::unordered_map<u64,u32>> temporalSourceOrder;
    for (u32 planIndex = 0; planIndex < out.layers.size() && planIndex < out.plans.size(); ++planIndex) {
        auto &plan = out.plans[planIndex];
        const bool hasRequests = std::any_of(plan.evals.begin(),plan.evals.end(),[](const EffectEval& eval) {
            return eval.temporalSamples && !eval.temporalSamples->empty();
        });
        if (!hasRequests) continue;
        if (!temporalSourceOrder) {
            temporalSourceOrder.emplace().reserve(order.size());
            for (u32 index=0;index<order.size();++index) temporalSourceOrder->emplace(render_id(order.at(index)).pack(),index);
        }
        // plan_f intentionally clears all planning-only pointers. Render IDs
        // remain stable, including the namespace of a nested composition.
        const auto source = temporalSourceOrder->find(out.layers[planIndex].id.pack());
        if (source==temporalSourceOrder->end()) {
            temporal_failure(Status{Errc::InvalidState,"temporal source layer is absent"});
            continue;
        }
        const u32 sourceOrder=source->second;
        const LayerId id=order.at(sourceOrder);
        const Layer* l=id==prefixLayer && out.temporalPrefixLayer ? out.temporalPrefixLayer.get() : comp.layer(id);
        if (!l) continue;
        auto &evals = plan.evals;
        for (auto &eval : evals) {
            if (!eval.temporalSamples)
                continue;
            if ((l->adjustment || l->kind == LayerKind::Adjustment) && l->adjustmentScope != 0) {
                temporal_failure(Status{Errc::NotSupported,
                                        "temporal checkout requires the complete adjustment backdrop"});
                continue;
            }
            u32 sampleSlot = 0;
            for (auto &request : *eval.temporalSamples) {
                const u32 slot = sampleSlot++;
                // The source format supports 10,000 checkouts. Nested effects share this
                // per-frame ceiling and report exhaustion instead of dropping final samples.
                if (effectSampleCount_ >= 10000 || prepareDepth_ >= 32) {
                    mark_incomplete_memory(__FILE__, __LINE__);
                    break;
                }
                ++effectSampleCount_;
                const u32 savedSalt = nestSalt_;
                const usize savedPath = renderInstancePath_.size();
                renderInstancePath_.push_back(id.pack());
                renderInstancePath_.push_back(0xC470000000000000ull |
                                              (static_cast<u64>(eval.effectIndex) << 32) | slot);
                auto ns = nestedNamespaces_.find(renderInstancePath_);
                if (ns == nestedNamespaces_.end()) {
                    if (nestedNamespaces_.size() >= 0x3FFFu) {
                        renderInstancePath_.resize(savedPath);
                        mark_incomplete_memory(__FILE__, __LINE__);
                        break;
                    }
                    ns = nestedNamespaces_
                             .emplace(renderInstancePath_, static_cast<u32>(nestedNamespaces_.size()) + 1u)
                             .first;
                }
                nestSalt_ = ns->second;
                auto sample = std::make_unique<FrameSnapshot>();
                if (l->adjustment || l->kind == LayerKind::Adjustment) {
                    backdropOnly_.clear();
                    backdropLimit_ = sourceOrder + 1;
                    backdropBare_ = false;
                } else {
                    backdropOnly_.assign(1, id);
                    backdropBare_ = true;
                }
                ++prepareDepth_;
                RenderSettings sampleSettings = settings;
                sampleSettings.previewCacheBypass = true;
                sampleSettings.cachedComposition = {};
                sampleSettings.cachedCompositionPixels = nullptr;
                prepare(comp, project, FrameIndex{static_cast<i64>(std::floor(request.time))}, media,
                        imageLookup, imageCtx, sampleSettings, frameNumber, playDirection, decodeMode, speed,
                        *sample, request.time, id, eval.effectIndex, instance);
                --prepareDepth_;
                nestSalt_ = savedSalt;
                renderInstancePath_.resize(savedPath);
                const bool adjustmentSource=l->adjustment || l->kind==LayerKind::Adjustment;
                if (!adjustmentSource) {
                    for (u32 index=0;index<sample->layers.size();++index) {
                        const RenderLayer& historical=sample->layers[index];
                        if (historical.id.pack()!=sample->temporalSourceLayer) continue;
                        // O suporte da cena 3D vem antes e leva o mesmo id: quem diz onde a
                        // camada está é o plano (ou o efeito na cena) que vem depois dele.
                        if (historical.source.kind==LayerSource::Kind::Scene3D
                            && std::any_of(sample->layers.begin()+index+1,sample->layers.end(),[&](const RenderLayer& other) {
                                return other.id.pack()==sample->temporalSourceLayer && (other.planeGroup>=0 || other.effectInScene); }))
                            continue;
                        const EffectPlan* prefix=index<sample->plans.size()? &sample->plans[index] : nullptr;
                        const Vec2 shift=prefix ? prefix->placement.sourceShift : Vec2{};
                        const Mat4 originalFromRaster=Mat4::translation(Vec3{-shift.x,-shift.y,0});
                        const bool localImage=historical.temporal.empty() && historical.blurMatrices.empty()
                            && historical.source.glyphSets<=1 && !historical.clipBase && !historical.clipParent
                            && historical.matteMode==MatteMode::None && historical.planeGroup<0
                            && !historical.effectInScene;
                        if (localImage) {
                            // A terminal prefix transform is folded into the draw matrix,
                            // so retain that transform while cancelling the host transform.
                            request.layerFromCoordinates=originalFromRaster
                                * (prefix && prefix->hasFold ? prefix->foldMatrix : Mat4::identity());
                        } else {
                            Mat4 base=historical.compFromLayer;
                            if (historical.planeGroup>=0 || historical.effectInScene) {
                                // A cena 3D devolve a imagem já projetada, sem profundidade: a volta é a
                                // homografia do plano da camada. Com o Z da câmera na inversa o ponto caía
                                // fora do recorte (a camada sumia) ou o efeito falhava calado.
                                for (Vec4& column : base.col) column.z=0;
                                base.col[2]=Vec4{0,0,1,0};
                            }
                            if (base.col[2].z==0 && base.col[0].z==0 && base.col[1].z==0) base.col[2].z=1;
                            Mat4 inverse;
                            if (!world::invert(base,inverse)) {
                                temporal_failure(Status{Errc::OutOfRange,"temporal compositor base is singular"});
                            } else {
                                request.coordinates=TemporalCoordinates::Composition;
                                request.layerFromCoordinates=originalFromRaster*inverse;
                            }
                        }
                        break;
                    }
                }
                out.videoLayers += sample->videoLayers;
                out.staleVideoFrames += sample->staleVideoFrames;
                out.missingVideoFrames += sample->missingVideoFrames;
                out.videoSourceWaits.insert(out.videoSourceWaits.end(), sample->videoSourceWaits.begin(),
                                            sample->videoSourceWaits.end());
                request.snapshot = static_cast<u32>(out.nested.size());
                out.nested.push_back(std::move(sample));
            }
        }
    }
    // Warm the nearest cuts in playback order. Opening every clip in this
    // window can consume all decoder sessions before the first cut arrives.
    if (media && !settings.finalQuality && playDirection != 0 && decodeMode == DecodeMode::Playback
        && stackLimit == ~0u) {
        const u64 ahead = static_cast<u64>(std::ceil(fps * 1.5 * std::max(1.0f, speed)));
        struct Cut {
            u64 distance = std::numeric_limits<u64>::max();
            FrameIndex entry{};
            LayerId id{};
            const Layer* layer = nullptr;
            const Asset* asset = nullptr;
        };
        std::array<Cut, 2> cuts{};
        for (u32 i = n; i > 0; --i) {
            const LayerId id = order.at(i - 1);
            const Layer* l = comp.layer(id);
            if (!l || l->kind != LayerKind::Video || !l->visible || (anySolo && !l->solo) || l->end <= l->start) continue;
            const FrameIndex entry = playDirection > 0 ? l->start : FrameIndex{l->end.value - 1};
            if (playDirection > 0 ? entry <= time : entry >= time) continue;
            const u64 entryFrame = static_cast<u64>(entry.value);
            const u64 currentFrame = static_cast<u64>(time.value);
            const u64 distance = playDirection > 0 ? entryFrame - currentFrame : currentFrame - entryFrame;
            if (distance > ahead || distance >= cuts.back().distance) continue;
            const Asset* asset = project.asset(l->source);
            if (!asset) continue;
            usize slot = cuts.size() - 1;
            while (slot > 0 && distance < cuts[slot - 1].distance) {
                cuts[slot] = cuts[slot - 1];
                --slot;
            }
            cuts[slot] = {distance, entry, id, l, asset};
        }
        for (const Cut& cut : cuts) {
            if (!cut.layer) break;
            VideoSource* src = media->source_for(render_id(cut.id), cut.layer->source, *cut.asset, frameNumber,
                                                false, MediaManager::SourceUse::CutPreroll);
            if (!src) continue;
            src->set_epoch(settings.mediaGeneration);
            const VideoStreamInfo info = src->info();
            i64 us = static_cast<i64>(std::llround(cut.layer->source_frame(cut.entry) * 1e6 / fps));
            if (info.fps > 0.0 && !info.preciseFrameTiming) {
                const f64 idx = std::floor(static_cast<f64>(us) * info.fps / 1e6 + 1e-3);
                us = static_cast<i64>(std::llround(idx * 1e6 / info.fps));
            }
            if (info.durationUs > 0) us = std::clamp<i64>(us, 0, last_source_timestamp(info, src->frame_duration_us()));
            bool ready = false;
            (void)src->frame_for(us, &ready);
            if (ready) continue;
            src->cache().set_required_times(&us, 1, src->frame_duration_us() / 2);
            DecodeRequest req;
            req.targetUs = us;
            req.mode = DecodeMode::Still;
            req.direction = 0;
            req.speed = 1.0f;
            src->request(req);
        }
    }
    for (u32 k = used; k < out.plans.size(); ++k) out.plans[k].clear();
    // Track matte: a matte de cada camada neste snapshot (ausente = −1).
    if (std::any_of(out.layers.begin(), out.layers.end(), [](const RenderLayer& layer) { return layer.matteMode != MatteMode::None; })) {
        std::vector<std::pair<u64, u32>> matteIndices;
        for (u32 j = 0; j < out.layers.size(); ++j) {
            if (out.layers[j].matteOnly) matteIndices.emplace_back(out.layers[j].id.pack(), j);
        }
        // Pair order keeps the first snapshot entry when a layer emits two draws.
        std::sort(matteIndices.begin(), matteIndices.end());
        for (RenderLayer& rl : out.layers) {
            if (rl.matteMode == MatteMode::None) continue;
            const auto index = std::lower_bound(matteIndices.begin(), matteIndices.end(), std::pair<u64, u32>{rl.matteId, 0});
            if (index != matteIndices.end() && index->first == rl.matteId) rl.matteIndex = static_cast<i32>(index->second);
        }
    }
    // 0.3.1 (eixo Z errado em modelo 3D com efeito): o modelo com efeitos tem
    // um grupo 3D só dele, desenhado na ordem das camadas — sem profundidade
    // com o resto da cena, ele aparecia na frente (ou atrás) de tudo. Agora
    // cada par (grupo com efeitos, outro grupo 3D da mesma composição) se
    // RECORTA: um recebe os objetos do outro como recorte (só profundidade).
    // O que está mais perto da câmera aparece, em qualquer ordem de camadas;
    // os efeitos do modelo continuam valendo só sobre ele.
    if (!fxSceneGroups.empty() && out.scenes.size() > 1) {
        const usize groups = out.scenes.size();
        std::vector<usize> own(groups);
        std::vector<bool> isFx(groups, false);
        for (usize g = 0; g < groups; ++g) own[g] = out.scenes[g].instances.size();
        for (u32 g : fxSceneGroups) if (g < groups) isFx[g] = true;
        auto cut = [&](usize from, usize into) {
            for (usize k = 0; k < own[from]; ++k) {
                const scene3d::SceneInstance& src = out.scenes[from].instances[k];
                if (src.holdout || !src.asset) continue;
                scene3d::SceneInstance h = src;
                h.holdout = true;
                // A sombra continua: o objeto com efeitos projeta no chão e nos
                // vizinhos, e recebe a deles. Só a cor é que fica no grupo dele.
                h.ownEnvironment = false;   // sem cor: não pede mapas de ambiente
                h.nodeTextures.clear();
                h.materialTextures.clear();   // recorte: sem cor, sem camada para ler
                h.nodeFill.clear();
                out.scenes[into].instances.push_back(std::move(h));
            }
        };
        for (usize a = 0; a < groups; ++a)
            for (usize b = a + 1; b < groups; ++b) {
                if (!isFx[a] && !isFx[b]) continue;
                if (own[a]) cut(a, b);
                if (own[b]) cut(b, a);
            }
    }
    if (!out.scenes.empty()) fill_scene_context(comp, time, out, cam3d);
    // O chão fica na cena comum: num grupo com efeitos ele viraria parte do objeto.
    if (!fxSceneGroups.empty() && out.scenes.size() > fxSceneGroups.size())
        for (u32 g : fxSceneGroups) if (g < out.scenes.size()) out.scenes[g].floor.mode = 0;
    // A shared exposure clock, with a fixed CPU admission budget. Rigid models
    // share their immutable pose; only deforming models need sampled geometry.
    if (!out.scenes.empty() && comp.motion_blur().enabled && comp.motion_blur().shutterAngle > 0.0f) {
        const MotionBlurSettings& mb = comp.motion_blur();
        // Nested render IDs keep the original slot and generation. Resolve
        // only layers participating in exposure, even in a large timeline.
        static_assert(kMaxLayerCount <= 0x10000u);
        auto sourceLayer = [&](u64 key) -> const Layer* {
            LayerId id = LayerId::unpack(key);
            if (nestSalt_ != 0) id.index &= 0xFFFFu;
            return render_id(id).pack() == key ? comp.layer(id) : nullptr;
        };
        u64& stateBudget = exposureBytesRemaining_;
        auto poseBytes = [](const scene3d::SceneInstance& in) {
            const auto& p = in.pose();
            u64 bytes = p.nodeWorld.size() * sizeof(Mat4) + p.jointMatrices.size() * sizeof(Mat4)
                + p.skinJointOffset.size() * sizeof(u32) + p.materials.size() * sizeof(MaterialOverride)
                + p.nodeOpacity.size() * sizeof(f32) + p.nodeFill.size() * sizeof(Vec4)
                + p.morphWeights.size() * sizeof(std::vector<f32>);
            for (const auto& weights : p.morphWeights) bytes += weights.size() * sizeof(f32);
            return bytes;
        };
        struct ExposureCamera {
            scene3d::SceneCamera camera;
            Mat4 clip;
            Mat4 pixels;
        };
        const bool editorCamera = settings.sceneEditor.enabled && !settings.finalQuality;
        const Mat4 compFromClip = comp_from_clip(static_cast<f32>(out.compWidth), static_cast<f32>(out.compHeight));
        const Mat4 editorProjection = editorCamera ? scene_editor_projection(out.compWidth, out.compHeight, settings.sceneEditor)
                                                  : Mat4::identity();
        const f32 aspect = static_cast<f32>(out.compWidth) / std::max(1u, out.compHeight);
        // 1.1.4: o unordered_map do MSVC aloca ao ser construído; o quadro sem
        // amostra fora do instante (o caso comum) não deve alocar nada.
        std::optional<CameraCandidates> cameraCandidates;
        auto evaluateCamera = [&](f64 instant) {
            if (!editorCamera && instant != static_cast<f64>(time.value) && !cameraCandidates) cameraCandidates.emplace();
            const auto camera = editorCamera || instant == static_cast<f64>(time.value) ? cam3d
                : camera_for_frac(comp, instant, out.compWidth, out.compHeight, &*cameraCandidates);
            const Mat4 lens = scene3d::camera_projection(camera, aspect);
            return ExposureCamera{camera, camera.imageTransform * lens * camera.view,
                editorCamera ? editorProjection : compFromClip * camera.imageTransform * lens * camera.view};
        };
        // Every layer with the same exposure time sees the same camera,
        // including camera cuts, expressions, and pass-through compositions.
        // Bound storage when a project has many different blur amounts.
        std::unordered_map<f64, ExposureCamera> exposureCameras;
        const auto center = evaluateCamera(time.value);
        auto cameraAt = [&](f64 offset) -> ExposureCamera {
            if (editorCamera || offset == 0.0) return center;
            const f64 instant = time.value + offset;
            if (const auto found = exposureCameras.find(instant); found != exposureCameras.end()) return found->second;
            const auto evaluated = evaluateCamera(instant);
            if (exposureCameras.size() < 512) exposureCameras.emplace(instant, evaluated);
            return evaluated;
        };
        // 0.3.2 MOTION BLUR 3D RÁPIDO (MotionBlurSettings::vectorBlur): o grupo
        // sai de UMA cena no centro do obturador + o passe de velocidade e a
        // reconstrução (SceneRenderer). Vale igual no preview e no export. Só
        // quando a velocidade representa o movimento; senão (falso) o grupo
        // segue na acumulação — que só sobe a qualidade:
        //   • deformação (animação/skin/morph/material animado/texto ou forma
        //     animados/efeito de partes) e partículas com desfoque: `changing`;
        //   • trajeto curvo (giro rápido, ida e volta): `vectorFits`;
        //   • planos 2D na cena (blurMatrices próprios, tapam modelos) e
        //     partículas na cena: o passe de velocidade não os desenha;
        //   • transparente (vidro, fade de letra, opacidade editada): a
        //     velocidade é de UMA superfície por pixel;
        //   • recorte entre grupos (holdout): o objeto recortado borra no
        //     grupo dele, com outras amostras;
        //   • chão com a câmera andando: o chão não entra no passe de
        //     velocidade (com a câmera parada ele é fundo parado, certo);
        //   • rastro maior que 2× o bloco da reconstrução.
        const u32 targetW = std::max(1u, static_cast<u32>(std::lround(out.compWidth * previewFactor)));
        const u32 targetH = std::max(1u, static_cast<u32>(std::lround(out.compHeight * previewFactor)));
        const f64 vectorLimit = scene3d::velocity_max_length(targetW, targetH) * .95;
        const f32 exposureQuality = effective_quality(settings).motionBlurSamples;
        // Use the same quality tier as the composed-frame cache. Switching
        // only by playback state would mix exact and adaptive frames in it.
        const bool adaptiveVelocity = !settings.finalQuality && !editorCamera && prepareDepth_ == 0
            && out.scenes.size() == 1 && out.nested.empty()
            && (previewFactor <= .75f || exposureQuality <= .75f);
        auto mayBlend = [](const scene3d::SceneInstance& in) {
            const auto& p = in.pose();
            // SceneRenderer: nó com opacidade < 255/255 mistura (e ≤ 0,004 nem desenha).
            for (f32 a : p.nodeOpacity) if (a > .004f && a < 254.5f / 255.f) return true;
            for (const auto& o : p.materials) if ((o.mask & 8) && o.baseColor.w < 1.f) return true;
            if (in.asset) for (const auto& m : in.asset->materials)
                if (m.alphaMode == scene3d::AlphaMode::Blend || m.transmission > 0.f) return true;
            return false;
        };
        auto tryVector = [&](scene3d::SceneFrame& f, f64 travel) -> bool {
            if (travel > vectorLimit || !f.planeLayers.empty() || !f.particleLayers.empty()) return false;
            for (const auto& in : f.instances) {
                if (in.holdout || in.replicaIndex || in.deform || mayBlend(in)) return false;
                // The automatic tier uses rigid, self-contained geometry only.
                if (!mb.vectorBlur && (!in.nodeTextures.empty() || !in.materialTextures.empty()
                    || (in.asset && in.asset->volumetricCloud) || in.pose().outlineNdc.x != 0.f
                    || in.pose().outlineNdc.y != 0.f)) return false;
            }
            const ShutterPlan window = shutter_window(mb);
            if (window.duration <= 0.0) return false;
            const f64 begin = window.begin, end = window.begin + window.duration, mid = begin + window.duration * .5;
            const Mat4 cameraBegin = cameraAt(begin).clip, cameraEnd = cameraAt(end).clip;
            bool cameraMoves = false;
            for (int c = 0; c < 4; ++c) {
                const Vec4 a = cameraBegin.col[c], b = cameraEnd.col[c];
                cameraMoves |= a.x != b.x || a.y != b.y || a.z != b.z || a.w != b.w;
            }
            if (cameraMoves && f.floor.mode != 0) return false;
            f.blurFrames.clear();
            f.velocity.enabled = true;
            const auto middle = cameraAt(mid);
            f.velocity.viewProjCenter = middle.clip;
            f.velocity.viewProjBegin = cameraBegin;
            f.velocity.viewProjEnd = cameraEnd;
            // Obturador fora do centro do quadro (fase ≠ −ângulo/2): a cena vai
            // para o centro do obturador, como a média das amostras faria.
            if (mid != 0.0) f.camera = middle.camera;
            for (auto& in : f.instances) {
                const Layer* layer = sourceLayer(in.layerKey);
                const f32 amount = layer && in.motionBlur ? motion_blur_amount(layer->transform.motionBlurAmount) : 0.f;
                const bool moves = layer && in.asset && amount > 0.f;
                if (mid != 0.0) {
                    if (moves) in.world = world_3d_frac(comp, *layer, time.value + mid * amount) * layer_from_model(layer->model);
                    // Sem desfoque (ou "quanto" ≠ 1): a câmera do próprio
                    // instante, como nas amostras da acumulação.
                    const auto camera = cameraAt(mid * amount);
                    in.cameraOverride = amount != 1.f;
                    in.sampleViewProj = camera.clip; in.sampleView = camera.camera.view;
                    in.sampleCameraPosition = camera.camera.position;
                }
                in.velocity = moves;
                if (!moves) continue;
                const f64 b = begin * amount, e = end * amount;
                in.velocityBegin = cameraAt(b).clip * world_3d_frac(comp, *layer, time.value + b) * layer_from_model(layer->model);
                in.velocityEnd = cameraAt(e).clip * world_3d_frac(comp, *layer, time.value + e) * layer_from_model(layer->model);
            }
            return true;
        };
        for (scene3d::SceneFrame& f : out.scenes) {
            f.blurFrames.clear();
            f.velocity = scene3d::SceneVelocity{};
            ShutterPlan shutter = shutter_window(mb);
            bool changing = false;
            // 0.3.2: o caminho rápido (vetores) vale para este grupo? Começa no
            // pedido da composição; cada caso que a velocidade não representa
            // devolve o grupo à acumulação (a qualidade só sobe).
            // A panning camera reveals rays outside the reference viewport.
            // The isolated panorama must sample those rays from its cubemap.
            // The built-in studio key casts shadows even without a light
            // layer. Allow an isolated model to carry its own shading, while
            // shadows cast between models still need shutter sampling.
            const bool receivesOtherShadows = f.instances.size() > 1
                && std::any_of(f.lights.begin(), f.lights.end(), [](const scene3d::SceneLight& light) {
                    return light.castShadows;
                });
            const bool preferVector = mb.vectorBlur || (adaptiveVelocity && f.floor.mode == 0
                && !f.post.fog && !f.camera.dof && !receivesOtherShadows);
            bool vectorFits = preferVector && !f.environment.showBackground;
            f64 travel = 0;
            // The panorama lives in its own bottom group, even with no models.
            // Track camera rays on that group so rotations enter the shutter.
            if (f.environment.showBackground && shutter.duration > 0.0) {
                const f32 width = static_cast<f32>(out.compWidth);
                const f32 height = static_cast<f32>(out.compHeight);
                const Mat4 clipFromComp = clip_from_comp(width, height);
                const Mat4 skyCenter = cameraAt(shutter.begin + shutter.duration * .5).clip;
                const auto skyAt = [&](f64 offset) {
                    const Mat4 view = cameraAt(offset).clip;
                    bool sameRays = true;
                    for (u32 c = 0; c < 3; ++c) {
                        const auto& a = skyCenter.col[c];
                        const auto& b = view.col[c];
                        sameRays &= a.x == b.x && a.y == b.y && a.w == b.w;
                    }
                    if (sameRays) return Mat4::identity();
                    Mat4 rayTransform;
                    if (!scene3d::velocity_sky_reprojection(skyCenter, view, rayTransform)) {
                        Mat4 invalid;
                        invalid.col[3].w = 0;
                        return invalid;
                    }
                    // Express the ray homography in composition pixels and
                    // move its divisor from z into the homogeneous w.
                    Mat4 clipTransform;
                    for (u32 c = 0; c < 3; ++c) {
                        const auto& ray = rayTransform.col[c];
                        clipTransform.col[c == 2 ? 3 : c] = Vec4{ray.x, ray.y, 0, ray.z};
                    }
                    return compFromClip * clipTransform * clipFromComp;
                };
                travel = shutter_projected_path(shutter, width, height, skyAt, previewFactor);
            }
            u32 minimum = 1;
            u64 bytesPerSample = sizeof(scene3d::SceneFrame) + f.instances.size() * sizeof(scene3d::SceneInstance)
                + f.lights.size() * sizeof(scene3d::SceneLight);
            u64 poseBytesPerSample = bytesPerSample;
            u64 geometryBytesPerSample = 0;
            bool sharedGeometry = true;
            std::vector<bool> deforming(f.instances.size(), false);
            // Replicas use the same layer transform and parameters at each probe.
            // Keep only the current layer's probes so memory stays bounded.
            struct RepeatProbe {
                f64 offset;
                std::vector<scene3d::copies3d::Copy> copies;
            };
            const auto copyAccess = model_access(comp, modelLookup_, modelCtx_, &poseWorkspace_);
            std::array<RepeatProbe, 24> repeatProbes;
            const Layer* repeatProbeLayer = nullptr;
            usize repeatProbeCount = 0;
            for (usize i = 0; i < f.instances.size(); ++i) {
                const auto& in = f.instances[i];
                const Layer* layer = sourceLayer(in.layerKey);
                const bool samplesModelTime = layer && in.motionBlur
                    && motion_blur_amount(layer->transform.motionBlurAmount) > 0.f;
                const scene3d::Animation* sampledClip = samplesModelTime && in.asset
                    && layer->model.animationClip >= 0 && layer->model.animationClip < static_cast<i32>(in.asset->animations.size())
                    ? &in.asset->animations[static_cast<usize>(layer->model.animationClip)] : nullptr;
                std::vector<bool> sampledMorphNodes;
                if (sampledClip) for (const auto& channel : sampledClip->channels) {
                    if (channel.path != scene3d::AnimPath::Weights || channel.node < 0
                        || static_cast<usize>(channel.node) >= in.asset->nodes.size()) continue;
                    if (sampledMorphNodes.empty()) sampledMorphNodes.resize(in.asset->nodes.size(), false);
                    sampledMorphNodes[static_cast<usize>(channel.node)] = true;
                }
                // Upload pools retain resources until the fence. Graph draw
                // state is per sample, while an unchanged pose shares one
                // immutable GPU upload per submission.
                const u64 jointBytes = in.pose().jointMatrices.size() * sizeof(Mat4);
                if (jointBytes) geometryBytesPerSample += std::max<u64>(4096, jointBytes);
                const bool bends = in.deform || (samplesModelTime && scene3d::deform3d::animated(*layer));
                // Cópias do mesmo objeto deformado leem o mesmo fluxo na GPU.
                const bool bendsHere = bends && in.replicaIndex <= 1;
                if (in.asset) for (usize n = 0; n < in.asset->nodes.size(); ++n) {
                    const auto& node = in.asset->nodes[n];
                    if (!node.inScene) continue;
                    if (node.mesh < 0 || static_cast<usize>(node.mesh) >= in.asset->meshes.size()) continue;
                    const auto& mesh = in.asset->meshes[static_cast<usize>(node.mesh)];
                    const auto& weights = n < in.pose().morphWeights.size() && !in.pose().morphWeights[n].empty()
                        ? in.pose().morphWeights[n] : mesh.morphWeights;
                    bool uploadsMorph = std::any_of(weights.begin(), weights.end(), [](f32 weight) {
                        return std::fabs(weight) > 1e-5f;
                    });
                    // Zero weights use the undeformed GPU mesh. A sampled
                    // weight channel can become active between exposure times,
                    // even when the center pose is zero; admit it conservatively.
                    uploadsMorph |= !sampledMorphNodes.empty() && sampledMorphNodes[n];
                    for (const auto& primitive : mesh.primitives) {
                        bytesPerSample += 4096; // draw lists, instance matrices, material/camera uniforms, shadow/reflection state
                        if ((uploadsMorph && !primitive.morphTargets.empty()) || bendsHere)
                            geometryBytesPerSample += (static_cast<u64>(primitive.positions.size()) * (sizeof(Vec3) + kMeshShadingStride) + 255u) & ~255ull;
                    }
                }
                if (!layer || !in.asset || !in.motionBlur || motion_blur_amount(layer->transform.motionBlurAmount) <= 0.f) continue;
                deforming[i] = (layer->model.animationClip >= 0 && layer->model.animationClip < static_cast<i32>(in.asset->animations.size()))
                    // Texto/forma 3D só deforma quando o conteúdo anima (animadores,
                    // partes): parado, era tratado como deformando e o motion blur
                    // fazia 16 cenas por quadro sem nada mudar (0.2.7).
                    || ((in.asset->textGlyphLayout || in.asset->shapeParts) && !can_share_static_pose(*layer, *in.asset))
                    || scene3d::has_part_effects(*layer) || scene3d::explode3d::find(*layer) != nullptr
                    || (!in.replicaIndex && scene3d::physics3d::find(*layer) != nullptr)
                    || (bends && scene3d::deform3d::animated(*layer));
                for (u32 t = 0; t < layer->tracks.size(); ++t)
                    if (layer->tracks.at(t).property == TrackProperty::MaterialParam && layer->tracks.at(t).animated()) deforming[i] = true;
                changing |= deforming[i] || (in.replicaIndex && (layer->animated() || scene3d::copies3d::moves(comp, *layer)));
                if (deforming[i]) {
                    sharedGeometry = false;
                    const u64 bytes = poseBytes(in);
                    bytesPerSample += bytes;
                    poseBytesPerSample += bytes;
                }
                const ShutterPlan own = shutter_window(mb, layer->transform.motionBlurAmount);
                const auto& bounds = in.asset->bounds;
                if (!bounds.valid()) { changing = true; continue; }
                if (in.replicaIndex && layer != repeatProbeLayer) {
                    repeatProbeLayer = layer;
                    repeatProbeCount = 0;
                }
                // The front and back of the bounds share the same transform
                // at each probe. Evaluate it once, including any parent rig.
                std::array<std::pair<f64, Mat4>, 24> pathTransforms;
                usize transformCount = 0;
                const auto modelAt = [&](f64 offset) {
                    for (usize i = 0; i < transformCount; ++i)
                        if (pathTransforms[i].first == offset) return pathTransforms[i].second;
                    const Mat4 matrix = [&] {
                        const Mat4 camera = cameraAt(offset).pixels;
                        const f64 instant = time.value + offset;
                        if (in.replicaIndex) {
                            const auto placed = [&](const std::vector<scene3d::copies3d::Copy>& copies) {
                                return in.replicaIndex <= copies.size()
                                    ? camera * (copies[in.replicaIndex - 1].world * layer_from_model(layer->model)) : camera * in.world;
                            };
                            for (usize i = 0; i < repeatProbeCount; ++i)
                                if (repeatProbes[i].offset == offset) return placed(repeatProbes[i].copies);
                            std::vector<scene3d::copies3d::Copy> copies;
                            scene3d::copies3d::evaluate(comp, *layer, *in.asset, instant, copyAccess, copies);
                            const Mat4 matrix = placed(copies);
                            if (repeatProbeCount < repeatProbes.size()) {
                                repeatProbes[repeatProbeCount].offset = offset;
                                repeatProbes[repeatProbeCount++].copies = std::move(copies);
                            }
                            return matrix;
                        }
                        return camera * world_3d_frac(comp, *layer, instant) * layer_from_model(layer->model);
                    }();
                    if (transformCount < pathTransforms.size()) pathTransforms[transformCount++] = {offset, matrix};
                    return matrix;
                };
                for (f32 z : {bounds.min.z, bounds.max.z}) {
                    const Mat4 origin = Mat4::translation(Vec3{bounds.min.x, bounds.min.y, z});
                    const auto matrixAt = [&](f64 offset) { return modelAt(offset) * origin; };
                    const f32 bw = bounds.max.x - bounds.min.x, bh = bounds.max.y - bounds.min.y;
                    const f64 path = shutter_projected_path(own, bw, bh, matrixAt, previewFactor);
                    travel = std::max(travel, path);
                    // Caminho rápido (vetores): o rastro é a RETA entre as
                    // pontas do obturador. Trajeto bem mais longo que a reta
                    // (giro rápido, ida e volta) não cabe nela.
                    if (preferVector && own.duration > 0.0 && path >= .01) {
                        const f64 chord = shutter_projected_chord(bw, bh, matrixAt(own.begin),
                            matrixAt(own.begin + own.duration), previewFactor);
                        if (chord < 0.0 || !std::isfinite(path) || path > chord * 1.15 + 1.0) vectorFits = false;
                    }
                }
            }
            for (u32 pi : f.particleLayers) if (pi < out.layers.size() && out.layers[pi].particle.blur) changing = true;
            for (u32 pi : f.planeLayers) if (pi < out.layers.size())
                minimum = std::max(minimum, static_cast<u32>(out.layers[pi].blurMatrices.size()));
            // 1.1.4: no export, o teto e o passo do grupo 3D da plataforma
            // (celular: 32 amostras, 1 px) e o teto de uma nova tentativa
            // depois de estouro de GPU/memória (avisado). A prévia não muda.
            const SceneExposureSampling sceneSampling = settings.finalQuality
                ? export_scene_sampling() : SceneExposureSampling{};
            const u32 sceneCap = std::clamp<u32>(sceneSampling.cap, 2u, ShutterPlan::kHardLimit);
            const u32 desired = shutter_sample_count(mb, settings.finalQuality,
                exposureQuality, travel, changing, sceneCap, sceneSampling.spacing);
            // A second geometry pass and reconstruction also have a cost.
            // Keep exact sampling for small adaptive exposures.
            if (vectorFits && !changing && travel >= .01 && (mb.vectorBlur || desired >= 8) && tryVector(f, travel))
                continue;
            const bool batchEligible = settings.boundedSceneExposure && settings.finalQuality
                && prepareDepth_ == 0 && out.nested.empty() && f.planeLayers.empty() && f.particleLayers.empty()
                && !scene3d::scene_uses_layer_textures(f);   // 0.3.6: a camada precisa do mesmo grafo
            // The preview keeps its existing admission to avoid increasing
            // interactive work. A final frame can reclaim the overestimate
            // only when every sample keeps the original immutable pose.
            const u64 fixedUploadBytes = settings.finalQuality && sharedGeometry ? geometryBytesPerSample : 0;
            bytesPerSample += geometryBytesPerSample - fixedUploadBytes;
            const u64 batchBudget = std::min(stateBudget, settings.sceneExposureBatchBudgetBytes);
            const u64 budgetAfterUpload = batchBudget - std::min(batchBudget, fixedUploadBytes);
            // 1.0.7.1 ("nem um cubo 3D com motion blur exporta no celular"): o
            // lote também é escolhido pelo CUSTO de GPU, não só pela memória da
            // CPU. Um cubo cabe inteiro no orçamento de bytes e ia com todas as
            // amostras (16–128 cenas 3D completas: sombra 4096, MSAA, AO) num
            // envio só, que passava do vigia do driver (reset da GPU, Mali e
            // Adreno) ou do prazo do quadro. Em lotes, cada envio tem a cerca
            // e as mesmas amostras somam a mesma imagem.
            u32 required = std::max(minimum, desired);
            bool blurReduced = false;
            if (settings.finalQuality) {
                // Planos 2D na cena são reamostrados no relógio da cena.
                required = std::min(required, sceneCap);
                if (exportRetryBlurCap_ && required > std::max(1u, exportRetryBlurCap_)) {
                    required = std::max(1u, exportRetryBlurCap_);
                    blurReduced = true;
                }
            }
            const u64 nonBatchAdmission = stateBudget - std::min(stateBudget, fixedUploadBytes);
            const u32 nonBatchAdmitted = static_cast<u32>(std::min<u64>(ShutterPlan::kHardLimit,
                nonBatchAdmission / std::max<u64>(1, bytesPerSample)));
            // 1.1.4: um grupo que só cabe em lotes (a pose por amostra é bem
            // menor que a amostra inteira) vai em lotes, em vez de perder amostras.
            const bool batchExposure = batchEligible && desired > 1
                && (bytesPerSample > budgetAfterUpload / desired
                    || desired > scene_exposure_samples_per_submission(out.compWidth, out.compHeight)
                    || (required > 1 && nonBatchAdmitted < required));
            const u64 admittedBytes = batchExposure ? poseBytesPerSample : bytesPerSample;
            const u64 fixedAdmission = batchExposure ? 0 : fixedUploadBytes;
            const u64 admissionBudget = stateBudget - std::min(stateBudget, fixedAdmission);
            const u32 admitted = static_cast<u32>(std::min<u64>(ShutterPlan::kHardLimit,
                admissionBudget / std::max<u64>(1, admittedBytes)));
            u32 sceneLimit = settings.finalQuality ? required : admitted;
            if (settings.finalQuality && required > 1 && admitted < required) {
                // 1.1.4 (P0-1): o orçamento fixo do quadro (32 MiB) não cabe as
                // amostras pedidas — grupo 3D numa pré-composição, 2D/texto no
                // mesmo grupo, partículas, materiais com textura de camada. Antes
                // o quadro virava BudgetExceeded e TODA tentativa falhava igual
                // (nenhum degrau muda esse orçamento). Agora sai com as amostras
                // que cabem (ou sem desfoque nesse grupo) e as telas avisam.
                sceneLimit = admitted;
                blurReduced = true;
                static std::atomic<u32> budgetLogs{0};
                if (budgetLogs.fetch_add(1, std::memory_order_relaxed) < 8)
                    AUREA_LOG_WARN("motion blur 3D: grupo com %u amostras de %u (orcamento do quadro)",
                                   admitted, required);
            }
            shutter.count = std::min(sceneLimit, std::max(minimum, shutter_sample_count(mb, settings.finalQuality,
                exposureQuality, travel, changing, std::max(sceneLimit, 1u), sceneSampling.spacing)));
            if (blurReduced) reductions_ |= kReducedMotionBlur;
            if (shutter.count <= 1) continue;
            stateBudget -= fixedAdmission + admittedBytes * shutter.count;
            if (batchExposure) out.sceneExposureBatches.push_back(FrameSnapshot::SceneExposureBatch{
                static_cast<u32>(&f - out.scenes.data()), 0, bytesPerSample - poseBytesPerSample, fixedUploadBytes});
            std::vector<std::shared_ptr<const scene3d::SceneInstance>> poses;
            poses.reserve(f.instances.size());
            for (auto& base : f.instances) {
                // Transfer ownership once; even the shared pose must not copy
                // an already resident dense model's vectors for every frame.
                auto pose = std::make_shared<scene3d::SceneInstance>(std::move(base));
                base = scene3d::SceneInstance{};
                base.asset = pose->asset; base.assetKey = pose->assetKey; base.world = pose->world;
                base.layerKey = pose->layerKey; base.motionBlur = pose->motionBlur; base.castShadows = pose->castShadows;
                base.doubleSided = pose->doubleSided;
                base.unlitColors = pose->unlitColors;
                base.sceneLightsFileUnlit = pose->sceneLightsFileUnlit;
                base.fileLobes = pose->fileLobes;
                base.replicaIndex = pose->replicaIndex;
                base.replicaOpacity = pose->replicaOpacity;
                base.replicaTint = pose->replicaTint;
                base.celBands = pose->celBands;
                base.cloud = pose->cloud;
                base.deform = pose->deform;
                // O recorte tem de sobreviver: sem isto a cópia de um objeto com
                // efeitos, nos outros grupos, saía colorida por cima dele e o
                // efeito "sumia" assim que o desfoque abria as amostras.
                base.holdout = pose->holdout;
                base.ownEnvironment = pose->ownEnvironment; base.environment = pose->environment;
                // "Trocar textura 3D" fica na instância (não na pose): sem esta
                // cópia os sub-quadros do desfoque saíam com o material original.
                base.nodeTextures = pose->nodeTextures;
                base.materialTextures = pose->materialTextures;   // 0.3.6: textura do material
                base.sharedPose = pose;
                poses.push_back(std::move(pose));
            }
            for (u32 pi : f.particleLayers) {
                if (pi >= out.layers.size()) continue;
                auto& ps = out.layers[pi].particle;
                ps.subs.resize(shutter.count);
                for (u32 s = 0; s < shutter.count; ++s) {
                    const f64 offset = ps.blur ? shutter.offset(s) * ps.blurAmount : 0.;
                    const auto camera = cameraAt(offset);
                    auto& sub = ps.subs[s]; sub.shift = static_cast<f32>(offset / std::max(1.f, ps.fps));
                    sub.clip = camera.clip;
                    const Mat4& view = camera.camera.view;
                    sub.right = Vec4{view.col[0].x, view.col[1].x, view.col[2].x, 0};
                    sub.down = Vec4{view.col[0].y, view.col[1].y, view.col[2].y, 0};
                }
            }
            // Resample planes on exactly the scene clock. Selecting the nearest
            // sample from a different-sized exposure introduces temporal judder.
            for (u32 pi : f.planeLayers) {
                if (pi >= out.layers.size()) continue;
                auto& plane = out.layers[pi];
                if (plane.blurMatrices.empty()) continue;
                const Layer* layer = sourceLayer(plane.id.pack());
                if (!layer) continue;
                const auto own = shutter_window(mb, layer->transform.motionBlurAmount);
                ShutterPlan plan = own; plan.count = shutter.count;
                plane.blurMatrices.resize(shutter.count);
                for (u32 s = 0; s < shutter.count; ++s) {
                    const f64 offset = plan.offset(s);
                    plane.blurMatrices[s] = cameraAt(offset).pixels * world_3d_frac(comp, *layer, time.value + offset)
                        * plane.blurSourceTransform;
                }
            }
            f.blurFrames.resize(shutter.count);
            for (u32 s = 0; s < shutter.count; ++s) {
                auto& sf = f.blurFrames[s];
                sf.subFrame = shutter.offset(s);
                const auto sampleCamera = cameraAt(sf.subFrame);
                sf.camera = sampleCamera.camera;
                sf.lights = f.lights; sf.ambientLight = f.ambientLight; sf.environment = f.environment; sf.post = f.post;
                sf.shadow = f.shadow; sf.floor = f.floor;
                sf.instances.reserve(f.instances.size());
                const Layer* repeatLayer = nullptr;
                std::vector<scene3d::copies3d::Copy> repeatCopies;
                u32 repeatToon = 0;
                for (usize i = 0; i < f.instances.size(); ++i) {
                    const auto& base = f.instances[i];
                    scene3d::SceneInstance in;
                    in.asset = base.asset; in.assetKey = base.assetKey; in.world = base.world;
                    in.layerKey = base.layerKey; in.motionBlur = base.motionBlur; in.castShadows = base.castShadows;
                    in.doubleSided = base.doubleSided;
                    in.unlitColors = base.unlitColors;
                    in.sceneLightsFileUnlit = base.sceneLightsFileUnlit;
                    in.fileLobes = base.fileLobes;
                    in.replicaIndex = base.replicaIndex;
                    in.replicaOpacity = base.replicaOpacity;
                    in.replicaTint = base.replicaTint;
                    in.celBands = base.celBands;
                    in.cloud = base.cloud;
                    in.deform = base.deform;
                    in.holdout = base.holdout;
                    in.ownEnvironment = base.ownEnvironment; in.environment = base.environment;
                    in.nodeTextures = base.nodeTextures;
                    in.materialTextures = base.materialTextures;
                    in.sharedPose = poses[i];
                    const Layer* layer = sourceLayer(base.layerKey);
                    const f32 amount = layer && in.motionBlur ? motion_blur_amount(layer->transform.motionBlurAmount) : 0.f;
                    const f64 offset = sf.subFrame * amount;
                    if (layer && in.asset && amount > 0) {
                        const f64 instant = time.value + offset;
                        const f64 local = instant - layer->start.value + layer->offset.value;
                        if (in.replicaIndex && layer != repeatLayer) {
                            repeatLayer = layer;
                            scene3d::copies3d::evaluate(comp, *layer, *in.asset, instant,
                                model_access(comp, modelLookup_, modelCtx_, &poseWorkspace_), repeatCopies);
                            repeatToon = repeat_layout::toon_bands(*layer, local);
                        }
                        const bool isReplica = in.replicaIndex && in.replicaIndex <= repeatCopies.size();
                        if (scene3d::deform3d::animated(*layer) && scene3d::explode3d::fractured_of(*in.asset) == nullptr)
                            in.deform = scene3d::deform3d::evaluate(*layer, local, comp.fps());
                        if (deforming[i]) {
                            in.sharedPose.reset();
                            place_model(comp, *layer, *in.asset, instant, in, &poseWorkspace_);
                        } else if (!isReplica) {
                            in.world = world_3d_frac(comp, *layer, instant) * layer_from_model(layer->model);
                        }
                        in.celBands = isReplica ? repeatToon : repeat_layout::toon_bands(*layer, local);
                        if (in.asset->volumetricCloud)
                            in.cloud = scene3d::cloud3d::evaluate(*layer, local, comp.fps());
                        if (isReplica)
                            place_replica(in, layer->model, repeatCopies[in.replicaIndex - 1]);
                    }
                    // A layer with blur off (or amount zero) retains its center
                    // camera too. Other blurred objects in the group cannot smear it.
                    const auto camera = amount == 1.f ? sampleCamera : cameraAt(offset);
                    in.cameraOverride = amount != 1.f;
                    in.sampleViewProj = camera.clip; in.sampleView = camera.camera.view;
                    in.sampleCameraPosition = camera.camera.position;
                    sf.instances.push_back(std::move(in));
                }
            }
        }
    }
    // Other groups and sampled glyphs still occupy their immutable CPU state.
    // Admit only uploads that fit beside all of that state at the batch fence.
    for (auto& batch : out.sceneExposureBatches) {
        const u64 budget = std::min(exposureBytesRemaining_, settings.sceneExposureBatchBudgetBytes);
        const u64 sampleBudget = budget - std::min(budget, batch.sharedGeometryBytes);
        batch.samplesPerBatch = static_cast<u32>(std::min<u64>(
            std::min<u64>(ShutterPlan::kHardLimit, scene_exposure_samples_per_submission(out.compWidth, out.compHeight)),
            sampleBudget / std::max<u64>(1, batch.renderBytesPerSample)));
        // 1.1.4: um lote lento neste export já reduziu os próximos (render_bounded_scene_exposures).
        if (sceneExposureBatchCap_) batch.samplesPerBatch = std::min(batch.samplesPerBatch, sceneExposureBatchCap_);
        // Sem espaço para um lote: uma amostra por envio (mais lento, completo).
        if (!batch.samplesPerBatch) batch.samplesPerBatch = 1;
    }
    // A materialized adjustment already performs the cut at its position in
    // the stack. An imported legacy edge may coexist but must not warp again.
    if (cutAdjustmentIndex != kInvalidIndex) out.cutTransition = {};
    if (!settings.finalQuality && settings.previewPlaying && settings.previewCacheRevision && !out.cutTransition.preset
        && cutAdjustmentIndex == kInvalidIndex
        && prepareDepth_ == 0 && out.scenes.size() == 1 && out.nested.empty()) {
        const auto& scene = out.scenes.front();
        bool eligible = !scene.instances.empty() && scene.blurFrames.empty() && !scene.velocity.enabled
            && !scene.camera.dof && !scene.environment.showBackground && scene.planeLayers.empty()
            && scene.particleLayers.empty() && !scene3d::scene_uses_layer_textures(scene);
        bool modelSpace = false;
        u64 content = 1469598103934665603ull;
        const auto add = [&](u64 value) { content = (content ^ value) * 1099511628211ull; };
        // A seek or scrub can land numerically on the next frame. Preserve
        // continuity only within the same playback generation.
        add(settings.previewPlaybackGeneration);
        for (const auto& instance : scene.instances) {
            const auto* layer = comp.layer(LayerId::unpack(instance.layerKey));
            eligible &= layer && instance.asset && !instance.holdout && !instance.cameraOverride
                && !instance.replicaIndex && !instance.celBands && !instance.deform;
            if (!eligible) break;
            if (layer->animated()) {
                // A single immutable model pose lets every depth sample use
                // the same model-to-world transform. A floor has its own space.
                modelSpace = scene.instances.size() == 1 && scene.floor.mode == 0
                    && instance.sharedPose && has_only_model_transform_animation(*layer);
                if (!modelSpace) { eligible = false; break; }
            }
            eligible &= can_share_static_pose(*layer, *instance.asset)
                && instance.nodeTextures.empty() && instance.materialTextures.empty();
            for (const auto& material : instance.asset->materials)
                eligible &= material.alphaMode == scene3d::AlphaMode::Opaque
                    && (!modelSpace || material.transmission <= 0.f);
            for (f32 opacity : instance.pose().nodeOpacity) eligible &= opacity == 1.f;
            add(instance.layerKey); add(instance.assetKey);
            add(reinterpret_cast<uintptr_t>(instance.asset.get()));
            add(reinterpret_cast<uintptr_t>(instance.sharedPose.get()));
            if (!modelSpace)
                for (const auto& column : instance.world.col)
                    for (f32 value : {column.x, column.y, column.z, column.w}) add(std::bit_cast<u32>(value));
        }
        comp.layers().for_each([&](LayerId id, const Layer& layer) {
            if (modelSpace && id.pack() == scene.instances.front().layerKey) return;
            if (layer.kind != LayerKind::Camera && layer.animated()) eligible = false;
        });
        out.temporalEligible = eligible;
        out.temporalModelSpace = eligible && modelSpace;
        out.temporalContentKey = content;
    }
}

void Renderer::fill_scene_context(const Composition& comp, FrameIndex time, FrameSnapshot& out, const scene3d::SceneCamera& camera) noexcept {
    // Câmera: a camada de câmera ATIVA visível no instante (com pais, inclusive
    // nulo 3D — rig de órbita); sem ela, a padrão.
    const scene3d::SceneCamera cam = camera;
    std::vector<scene3d::SceneLight> lights;
    // Camadas 2D em 3D: só as luzes DE VERDADE da composição (inclusive a
    // ambiente), com a intensidade do AE (1 = cor cheia de frente). Nenhuma
    // luz = plano sem iluminação, como no 2D.
    scene3d::PlaneLightBlock planeLight;
    bool planeLit = false;
    bool hasAmbient = false;   // 0.5.2: luz ambiente também nos modelos 3D (e sem a luz-chave padrão)
    u32 planeCount = 0;
    const OrderedIds<LayerId>& order = comp.order();
    for (u32 i = 0; i < order.size(); ++i) {
        const Layer* l = comp.layer(order.at(i));
        if (!l || l->kind != LayerKind::Light || !l->visible || !l->contains_time(time)) continue;
        const FrameIndex local = l->local_time(time);
        planeLit = true;
        const Vec3 color{l->tracks.sample_or(TrackProperty::LightColorR, local, l->light.color.x),
            l->tracks.sample_or(TrackProperty::LightColorG, local, l->light.color.y),
            l->tracks.sample_or(TrackProperty::LightColorB, local, l->light.color.z)};
        const f32 intensity = std::max(0.0f, l->tracks.sample_or(TrackProperty::LightIntensity, local, l->light.intensity));
        if (l->light.kind == LightKind::Ambient) {
            hasAmbient = true;
            planeLight.ambient = Vec4{planeLight.ambient.x + color.x * intensity, planeLight.ambient.y + color.y * intensity,
                                      planeLight.ambient.z + color.z * intensity, 0.0f};
            continue;
        }

        // Sample the animated light and its parent transform once for the
        // planar and mesh renderers. Each still gets its own intensity units.
        scene3d::SceneLight s;
        const Mat4 world = world_3d(comp, *l, time);
        s.kind = l->light.kind == LightKind::Point ? scene3d::LightKindGpu::Point
               : l->light.kind == LightKind::Spot ? scene3d::LightKindGpu::Spot : scene3d::LightKindGpu::Directional;
        s.position = Vec3{world.col[3].x, world.col[3].y, world.col[3].z};
        s.direction = Vec3{world.col[2].x, world.col[2].y, world.col[2].z}.normalized();
        s.color = color;
        s.intensity = intensity;
        s.range = l->light.range;
        s.outerCone = std::clamp(l->tracks.sample_or(TrackProperty::LightConeAngle, local, l->light.coneAngle), 1.0f, 179.0f) * 0.5f * kDeg2Rad;
        s.innerCone = s.outerCone * (1.0f - std::clamp(l->tracks.sample_or(TrackProperty::LightPenumbra, local, l->light.penumbra), 0.0f, 1.0f));
        s.castShadows = l->light.castShadows;
        s.shadowBias = l->light.shadowBias;
        s.shadowStrength = l->light.shadowStrength;
        const bool directional = s.kind == scene3d::LightKindGpu::Directional;
        if (planeCount < scene3d::kPlaneMaxLights) {
            planeLight.lightPos[planeCount] = directional ? Vec4{-s.direction, 0.0f}
                : Vec4{s.position, s.kind == scene3d::LightKindGpu::Point ? 1.0f : 2.0f};
            planeLight.lightColor[planeCount] = Vec4{color * intensity, std::isfinite(s.range) ? std::max(0.0f, s.range) : 0.0f};
            planeLight.lightSpot[planeCount] = Vec4{s.direction, std::cos(s.outerCone)};
            planeLight.lightSpot2[planeCount] = Vec4{std::cos(s.innerCone), 0, 0, 0};
            ++planeCount;
        }
        // Ponto/spot: candela → pixels². A queda 1/d² do shader trabalha em pixels.
        if (!directional) {
            const f32 ppm = scene3d::scene_pixels_per_meter(comp.height());
            s.intensity *= ppm * ppm;
        }
        lights.push_back(s);
    }
    // 0.5.2: uma luz ambiente é iluminação escolhida — com ela (e sem outra
    // luz) a cena fica só com a ambiente e o ambiente do grupo, como no AE.
    if (lights.empty() && !hasAmbient) {
        // Sem luz no projeto: uma luz-chave suave do alto à esquerda, na
        // frente. IMPORTOU → APARECE, sem montar iluminação.
        scene3d::SceneLight key;
        key.kind = scene3d::LightKindGpu::Directional;
        key.direction = Vec3{0.45f, 1.0f, 0.75f}.normalized();
        key.color = Vec3{1.0f, 0.97f, 0.92f};
        key.intensity = 1.2f;   // o ambiente de estúdio já tem a caixa de luz principal
        key.castShadows = true;
        lights.push_back(key);
    }
    // Ambiente da composição: intensidade, giro e o HDRI (se houver).
    scene3d::SceneEnvironment env;
    const EnvironmentSettings& es = comp.environment();
    env.intensity = std::max(0.0f, es.intensity);
    env.rotation = es.rotation * kDeg2Rad;
    if (es.hdri.valid() && hdriLookup_) {
        env.hdri = hdriLookup_(hdriCtx_, es.hdri);
        env.hdriKey = es.hdri.pack();
        // Nulo = ainda carregando; vazio = arquivo ausente (fica o estúdio neutro).
        if (!env.hdri) mark_incomplete(__FILE__, __LINE__);
        else if (env.hdri->rgb.empty()) env.hdri.reset();
    } else if (es.studioPreset != 0) {
        // v32: estúdio procedural — o MESMO caminho de um HDRI (chave própria).
        env.hdri = scene3d::studio_hdri(es.studioPreset);
        if (env.hdri) env.hdriKey = scene3d::studio_environment_key(es.studioPreset);
    }
    // v32: chão do grupo 3D.
    scene3d::SceneFloor sceneFloor;
    {
        const FloorSettings& fl = comp.floor();
        sceneFloor.mode = std::min(fl.mode, 2u);
        sceneFloor.color = Vec3{fl.color.r, fl.color.g, fl.color.b};
        sceneFloor.roughness = fl.roughness;
        sceneFloor.reflectivity = fl.reflectivity;
        sceneFloor.contactShadow = fl.contactShadow;
        sceneFloor.wetness = fl.wetness;
        sceneFloor.puddleSize = fl.puddleSize;
        sceneFloor.fade = fl.fade;
    }
    // Pós do grupo (v31): exposição, tone map, bloom e o nível de qualidade.
    const PostProcessSettings& pp = comp.post_process();
    scene3d::ScenePost post;
    post.toneMapper = std::min(pp.toneMapper, 5u);
    post.bloom = pp.bloom;
    post.bloomIntensity = std::clamp(pp.bloomIntensity, 0.0f, 4.0f);
    post.bloomThreshold = std::max(0.0f, pp.bloomThreshold);
    post.quality = std::min(pp.quality3d, kScene3DQualityCount - 1);
    // 0.4.6: neblina volumétrica (os campos `fog` da composição, já salvos no
    // projeto desde a v31; fogColor.w = força dos raios do sol).
    post.fog = pp.fog;
    post.fogColor = Vec3{pp.fogColor.x, pp.fogColor.y, pp.fogColor.z};
    post.fogDensity = std::isfinite(pp.fogDensity) ? std::clamp(pp.fogDensity, 0.0f, 0.05f) : 0.0f;
    post.fogRays = std::isfinite(pp.fogColor.w) ? std::clamp(pp.fogColor.w, 0.0f, 8.0f) : 1.0f;
    if (pp.fogHeightEnabled && std::isfinite(pp.fogHeightMeters) && pp.fogHeightMeters > 0.0f &&
        std::isfinite(pp.fogBaseHeightMeters)) {
        const f32 pixelsPerMeter = scene3d::scene_pixels_per_meter(comp.height());
        post.fogBaseY = static_cast<f32>(comp.height()) * 0.5f - pp.fogBaseHeightMeters * pixelsPerMeter;
        post.fogHeight = pp.fogHeightMeters * pixelsPerMeter;
    }
    post.ao = pp.aoEnabled;
    post.aoStrength = std::isfinite(pp.aoStrength) ? std::clamp(pp.aoStrength, 0.0f, 3.0f) : 1.0f;
    post.aoRadius = std::isfinite(pp.aoRadius) ? std::clamp(pp.aoRadius, 0.02f, 0.2f) : 0.07f;
    post.contactShadowStrength = std::isfinite(pp.contactShadowStrength)
        ? std::clamp(pp.contactShadowStrength, 0.0f, 2.0f) : 1.0f;
    // 1.2.0 F2: traçado de raios (beta). Desligado = o renderizador de sempre.
    post.rayTracing = std::min(pp.rayTracing, kRayTracingModeCount - 1u);
    post.rayTracingGi = std::isfinite(pp.rayTracingGi) ? std::clamp(pp.rayTracingGi, 0.0f, 2.0f) : 1.0f;
    post.rayTracingVersion = pp.rayTracingVersion;
    const f32 groupExposure = std::isfinite(pp.exposure) ? std::clamp(pp.exposure, 0.01f, 64.0f) : 1.0f;
    // Sombra da composição (ShadowSettings): só pisos e viés — o nível de
    // qualidade escolhe mapa e amostras.
    scene3d::SceneShadowSettings shadow;
    {
        const ShadowSettings& sh = comp.shadows();
        shadow.normalBias = std::isfinite(sh.normalBias) ? std::clamp(sh.normalBias, 0.0f, 1.0f) : 0.02f;
        shadow.softShadows = sh.softShadows;
        shadow.pcfSamples = std::min(sh.pcfSamples, 32u);
        // 1024 é o padrão gravado em todo projeto: só um valor MAIOR (escolha
        // explícita) vira piso — senão o calor/AUTO não consegue baixar a 512.
        shadow.mapResolution = sh.mapResolution > 1024u ? std::min(sh.mapResolution, 4096u) : 0u;
    }
    planeLight.cameraPos.w = planeLit ? 1.0f : 0.0f;
    planeLight.lightCount = Vec4{static_cast<f32>(planeCount), 0, 0, 0};
    for (scene3d::SceneFrame& f : out.scenes) {
        f.camera = cam;
        f.lights = lights;
        f.ambientLight = Vec3{planeLight.ambient.x, planeLight.ambient.y, planeLight.ambient.z};
        for (scene3d::SceneFrame& b : f.blurFrames) b.ambientLight = f.ambientLight;
        f.planeLight = planeLight;
        f.shadow = shadow;
        for (scene3d::SceneFrame& b : f.blurFrames) b.shadow = shadow;
        f.environment.exposure = groupExposure;
        f.post = post;
        f.floor = sceneFloor;
        for (scene3d::SceneFrame& b : f.blurFrames) b.floor = sceneFloor;
        f.environment.intensity = env.intensity;
        f.environment.rotation = env.rotation;
        f.environment.hdri = env.hdri;
        f.environment.hdriKey = env.hdriKey;
        f.environment.backgroundBlur = std::isfinite(es.backgroundBlur) ? std::clamp(es.backgroundBlur, 0.0f, 1.0f) : 0.0f;
    }
}

// =============================================================================
// Fase 2 — render (sem lock)
// =============================================================================
// Ambiente POR OBJETO (v22): o objeto escolhe entre o do projeto e o dele. O
// estado é do objeto; os mapas na GPU são compartilhados por HDRI (ver
// SceneRenderer::environment_set).
void Renderer::fill_object_environment(const Layer& l, scene3d::SceneInstance& inst, f64 layerTime) noexcept {
    if (l.environmentSource != static_cast<u32>(Layer::EnvironmentSource::Custom)) return;
    // Luz do objeto com keyframe (TrackProperty::ObjectLight): sem trilha, o
    // valor parado da camada — o mesmo desenho de antes.
    f32 v[kObjectLightParamCount];
    for (u32 p = 0; p < kObjectLightParamCount; ++p) v[p] = object_light_static(l, p);
    for (u32 i = 0; i < l.tracks.size(); ++i) {
        const auto& track = l.tracks.at(i);
        if (track.property != TrackProperty::ObjectLight || track.effectParamIndex >= kObjectLightParamCount) continue;
        const u32 p = track.effectParamIndex;
        v[p] = object_light_clamp(p, sample_frac(track, layerTime, v[p]));
    }
    scene3d::SceneEnvironment e;
    e.intensity = std::max(0.0f, v[0]);
    e.exposure = std::max(0.01f, v[2]);
    e.rotation = std::fmod(v[1], 360.0f) * kDeg2Rad;
    e.elevation = std::clamp(v[3], -90.0f, 90.0f) * kDeg2Rad;
    const AssetId hdri = AssetId::unpack(l.environmentAsset);
    if (const u32 preset = scene3d::studio_preset_of_key(l.environmentAsset); preset != 0) {
        // v32: estúdio procedural no objeto (a chave do preset no lugar do asset).
        e.hdri = scene3d::studio_hdri(preset);
        if (e.hdri) e.hdriKey = l.environmentAsset;
    } else if (hdri.valid() && hdriLookup_) {
        e.hdri = hdriLookup_(hdriCtx_, hdri);
        e.hdriKey = hdri.pack();
        if (!e.hdri) mark_incomplete(__FILE__, __LINE__);
        else if (e.hdri->rgb.empty()) e.hdri.reset();
    }
    inst.environment = std::move(e);
    inst.ownEnvironment = true;
}
namespace {
[[nodiscard]] std::pair<bool, bool> plugin_depth_requests(const FrameSnapshot& snap) noexcept {
    bool full = false, half = false;
    if (!snap.scenes.empty()) for (const auto& plan : snap.plans) for (const auto& eval : plan.evals) {
        if (!eval.effect) continue;
        const auto resolution = eval.effect->scene_depth_for(eval);
        full |= resolution == SceneDepthResolution::Full;
        half |= resolution == SceneDepthResolution::Half;
    }
    return {full, half};
}
}

#include "RendererSceneExposure.inl"
#include "RendererSceneTargets.inl"
#include "RendererGraphSegments.inl"
#include "RendererPreviewGraph.inl"

void Renderer::upload_glyphs(FrameSnapshot& snap) noexcept {
    // Todos os snapshots (pré-composições incluídas) num buffer só do quadro.
    usize total = 0;
    std::vector<FrameSnapshot*>& all = snapAll_;       // listas do renderer: sem alocar por quadro
    std::vector<FrameSnapshot*>& stack = snapStack_;
    all.clear();
    stack.assign(1, &snap);
    while (!stack.empty()) {
        FrameSnapshot* s = stack.back();
        stack.pop_back();
        s->glyphBase = static_cast<u32>(total);
        total += s->glyphs.size();
        all.push_back(s);
        for (auto& c : s->nested) if (c) stack.push_back(c.get());
    }
    glyphFrameBuf_ = BufferHandle{};
    if (total == 0) return;
    const u32 slot = glyphSlot_++ % kGlyphRing;
    const usize bytes = total * sizeof(GlyphInstance);
    if (glyphCap_[slot] < bytes) {
        if (glyphBuf_[slot].valid()) backend_->destroy_buffer(glyphBuf_[slot]);
        BufferDesc bd;
        bd.bytes = std::max<usize>(bytes * 2, 1024 * sizeof(GlyphInstance));
        bd.usage = BufferUsage::Storage;
        bd.access = MemoryAccess::Upload;
        bd.debugName = "glifos";
        auto b = backend_->create_buffer(bd);
        glyphBuf_[slot] = b.ok() ? *b : BufferHandle{};
        glyphCap_[slot] = b.ok() ? bd.bytes : 0;
    }
    void* ptr = nullptr;
    if (!glyphBuf_[slot].valid() || !backend_->map_buffer(glyphBuf_[slot], ptr).ok() || !ptr) { mark_incomplete_memory(__FILE__, __LINE__); return; }
    auto* dst = static_cast<GlyphInstance*>(ptr);
    for (FrameSnapshot* s : all) std::copy(s->glyphs.begin(), s->glyphs.end(), dst + s->glyphBase);
    backend_->unmap_buffer(glyphBuf_[slot]);
    glyphFrameBuf_ = glyphBuf_[slot];
}

void Renderer::upload_vectors(FrameSnapshot& snap) noexcept {
    // Todas as malhas do quadro (pré-composições incluídas) num buffer só.
    usize total = 0;
    std::vector<FrameSnapshot*>& all = snapAll_;       // listas do renderer: sem alocar por quadro
    std::vector<FrameSnapshot*>& stack = snapStack_;
    all.clear();
    stack.assign(1, &snap);
    while (!stack.empty()) {
        FrameSnapshot* s = stack.back();
        stack.pop_back();
        s->vecBase = static_cast<u32>(total);
        total += s->vec.size();
        all.push_back(s);
        for (auto& c : s->nested) if (c) stack.push_back(c.get());
    }
    vecFrameBuf_ = BufferHandle{};
    if (total == 0) return;
    const u32 slot = vecSlot_++ % kGlyphRing;
    const usize bytes = total * sizeof(Vec4);
    if (vecCap_[slot] < bytes) {
        if (vecBuf_[slot].valid()) backend_->destroy_buffer(vecBuf_[slot]);
        BufferDesc bd;
        bd.bytes = std::max<usize>(bytes * 2, 4096 * sizeof(Vec4));
        bd.usage = BufferUsage::Storage;
        bd.access = MemoryAccess::Upload;
        bd.debugName = "vetores";
        auto b = backend_->create_buffer(bd);
        vecBuf_[slot] = b.ok() ? *b : BufferHandle{};
        vecCap_[slot] = b.ok() ? bd.bytes : 0;
    }
    void* ptr = nullptr;
    if (!vecBuf_[slot].valid() || !backend_->map_buffer(vecBuf_[slot], ptr).ok() || !ptr) { mark_incomplete_memory(__FILE__, __LINE__); return; }
    auto* dst = static_cast<Vec4*>(ptr);
    for (FrameSnapshot* s : all) std::copy(s->vec.begin(), s->vec.end(), dst + s->vecBase);
    backend_->unmap_buffer(vecBuf_[slot]);
    vecFrameBuf_ = vecBuf_[slot];
}

void Renderer::flush_uploads() noexcept {
    usize retained = 0;
    for (usize i = 0; i < uploads_.size(); ++i) {
        PendingUpload& up = uploads_[i];
        const auto desc = backend_->texture_desc(up.texture);
        if (!desc.width) continue; // trimmed since the failed attempt
        // Video/atlas preparation may have queued a newer version while an
        // earlier upload was waiting for memory. Retain only the newest copy.
        bool superseded = false;
        for (usize j = i + 1; j < uploads_.size(); ++j)
            if (uploads_[j].texture == up.texture) { superseded = true; break; }
        if (superseded) continue;
        const u64 pixelBytes = desc.bytes_per_pixel();
        const u64 rowBytes = static_cast<u64>(desc.width) * pixelBytes;
        const u64 stride = up.bytesPerRow ? up.bytesPerRow : rowBytes;
        // The backend accepts a raw pointer, so only this owner can check the
        // allocation extent. Compare by division to avoid hostile-size overflow.
        const bool enough = desc.height && pixelBytes && stride >= rowBytes && stride % pixelBytes == 0
            && rowBytes <= up.size()
            && static_cast<u64>(desc.height - 1) <= (up.size() - rowBytes) / stride;
        if (!enough) AUREA_LOG_ERROR("upload com pixels insuficientes: %s %u x %u, passo %u, bytes %zu",
            desc.debugName ? desc.debugName : "textura", desc.width, desc.height, up.bytesPerRow, up.size());
        const Status s = enough ? backend_->upload_texture(up.texture, up.bytes(), up.bytesPerRow)
                                : Status{Errc::InvalidArgument, "pixels insuficientes para a textura"};
        // Sem blit linear no formato: fica sem mips (correto, só mais serrilhado).
        if (s.ok() && up.mips && !backend_->generate_mipmaps(up.texture).ok())
            AUREA_LOG_WARN("3D: mips nao gerados para a textura trocada");
        if (!s.ok()) {
            mark_incomplete(__FILE__, __LINE__);
            AUREA_LOG_WARN("upload de textura falhou: %s", s.message().data());
            if (retained != i) uploads_[retained] = std::move(up);
            ++retained;
        }
    }
    uploads_.resize(retained);
}

bool Renderer::build_video_source(const RenderLayer& layer, u32 layerIndex, u32 w, u32 h,
                                  FGTexture target, u64 frameNumber) noexcept {
    return build_video_source(layer, layerIndex, w, h, target, frameNumber, layer.source.frame.get());
}

bool Renderer::build_video_source(const RenderLayer& layer, u32 layerIndex, u32 w, u32 h,
                                  FGTexture target, u64 frameNumber, DecodedFrame* f) noexcept {
    if (!f || !f->width || !f->height) return false;
    (void)layerIndex;

    YuvUniforms u{};
    f32 kr = 0.2126f, kb = 0.0722f;
    f->color.coefficients(kr, kb);
    u.coeffs = Vec4{kr, kb, f->color.fullRange ? 1.0f : 0.0f, static_cast<f32>(f->color.bitDepth)};
    const bool hdr = f->color.hdr();
    // HDR no preview SDR: tone map com pico de 1000 nits (o padrão de
    // masterização dos celulares) sobre o branco de referência de 203 nits.
    u.transfer = Vec4{static_cast<f32>(static_cast<u8>(f->color.transfer)),
                      static_cast<f32>(static_cast<u8>(f->color.primaries)),
                      hdr ? 1.0f : 0.0f, 1000.0f / 203.0f};
    const f32 cw = static_cast<f32>(std::max(1u, f->width));
    const f32 ch = static_cast<f32>(std::max(1u, f->height));
    const f32 vw = static_cast<f32>(f->visibleWidth ? f->visibleWidth : f->width);
    const f32 vh = static_cast<f32>(f->visibleHeight ? f->visibleHeight : f->height);
    u.crop = Vec4{static_cast<f32>(f->cropLeft) / cw, static_cast<f32>(f->cropTop) / ch, vw / cw, vh / ch};
    switch (f->rotation) {
        case 90:  u.rot = Vec4{0.0f, -1.0f, 1.0f, 0.0f}; break;
        case 180: u.rot = Vec4{-1.0f, 0.0f, 0.0f, -1.0f}; break;
        case 270: u.rot = Vec4{0.0f, 1.0f, -1.0f, 0.0f}; break;
        default:  u.rot = Vec4{1.0f, 0.0f, 0.0f, 1.0f}; break;
    }
    const f32 dispW = (f->rotation == 90 || f->rotation == 270) ? vh : vw;
    const bool taps = dispW / static_cast<f32>(std::max(1u, w)) >= 2.0f;
    // Tamanho de um pixel de SAÍDA em uv da fonte (já sem a rotação, que só
    // troca os eixos: a caixa de redução é quadrada o bastante para isso).
    u.texel = Vec4{1.0f / cw, 1.0f / ch, (vw / cw) / static_cast<f32>(std::max(1u, (f->rotation % 180) ? h : w)),
                   (vh / ch) / static_cast<f32>(std::max(1u, (f->rotation % 180) ? w : h))};

    if (f->hardwareBuffer) {
        // ZERO-COPY: o AHardwareBuffer do decoder vira textura sem passar pela
        // CPU. O backend cacheia a importação por buffer (o ImageReader
        // recicla um conjunto fixo), então importar custa ~0 em regime.
        ExternalImageDesc ext;
        ext.nativeHandle = f->hardwareBuffer;
        ext.width = f->width;
        ext.height = f->height;
        ext.format = f->format;
        ext.matrix = f->color.matrix;
        ext.fullRange = f->color.fullRange;
        auto imported = backend_->import_external_image(ext);
        if (imported.ok()) {
            u.sampling = Vec4{0.0f, 1.0f, taps ? 1.0f : 0.0f, imported->rgb ? 1.0f : 0.0f};
            PipelineKey key = PipelineKey::fullscreen(ShaderId::video_yuv_external_frag, kWorkFormat);
            key.immutableSampler = imported->sampler.id;
            auto pipe = shaders_.pipeline(key);
            if (pipe.ok()) {
                TextureDesc d;
                d.width = f->width;
                d.height = f->height;
                d.format = SurfaceFormat::RGBA8;
                const FGTexture extTex = graph_.import_texture("frame-do-decoder", imported->texture, d);
                void* ubo = arena_.alloc(sizeof(u), 16);
                if (!ubo) return false;
                std::memcpy(ubo, &u, sizeof(u));
                struct Cap { PipelineHandle p; FGTexture t; u64 sampler; void* ubo; } cap{*pipe, extTex, imported->sampler.id, ubo};
                const u32 pass = graph_.add_raster_pass("cor-do-video", PassStage::Decode, target, LoadOp::DontCare,
                                                        Vec4{0, 0, 0, 0}, [cap](PassContext& pc) {
                    pc.cmds.bind_pipeline(cap.p);
                    pc.cmds.bind_texture(0, pc.texture(cap.t), SamplerHandle{cap.sampler});
                    pc.cmds.set_uniforms(cap.ubo, sizeof(YuvUniforms));
                    pc.cmds.draw(3);
                });
                if (pass == kInvalidIndex) return false;
                graph_.read(pass, extTex);
                lastZeroCopy_ = true;
                return true;
            }
        }
        AUREA_LOG_WARN("importacao zero-copy indisponivel; tentando planos de CPU");
    }

    // FALLBACK: planos na CPU (aparelho sem importação de AHardwareBuffer, ou
    // host de testes). Uma textura por plano, persistente por layer, sobe a
    // cada frame novo.
    if (!f->prepare_cpu_planes()) return false;
    // RGBA da CPU: o vídeo de sempre é RGBA8 opaco; a sequência de imagens
    // (ImageSequence.hpp) também traz RGBA16F (PNG 16 bits, EXR) e alfa.
    const bool halfRgba = f->format == PixelFormat::RGBA16F;
    const bool rgb = f->format == PixelFormat::RGBA8 || halfRgba;
    // Com alfa (ou meia precisão, que pode passar de 1): rgba_to_linear, que
    // mantém o alfa. A conversão de vídeo força alfa 1 e corta acima do branco.
    const bool keepAlpha = rgb && (halfRgba || f->alpha != FrameAlpha::Opaque);
    const bool tenBit = f->format == PixelFormat::P010;
    const bool halfP010 = tenBit && !backend_->capabilities().r16UnormSampled;
    const bool threePlane = f->format == PixelFormat::YUV420P;
    const bool twoPlane = f->format == PixelFormat::NV12 || f->format == PixelFormat::NV21 || tenBit;
    if (!rgb && !threePlane && !twoPlane) return false;
    const u32 planes = rgb ? 1u : (threePlane ? 3u : 2u);
    if (f->planeCount < planes) return false;
    // Check the published layout before any driver reads it. In particular,
    // an RGBA row is four bytes per coded pixel, including native row padding.
    for (u32 p = 0; p < planes; ++p) {
        const u64 width = p == 0 ? f->width : (static_cast<u64>(f->width) + 1) / 2;
        const u64 bytesPerPixel = rgb ? (halfRgba ? 8u : 4u) : ((p && !threePlane ? 2u : 1u) * (tenBit ? 2u : 1u));
        if (!f->planes[p] || f->strides[p] < width * bytesPerPixel) return false;
    }
    // O quadro seguinte da mistura sobe em texturas próprias (senão o upload
    // dele sobrescreveria o do atual antes do passe de cor) — e o mesmo vale
    // para as fontes do RGB no tempo, que são três quadros da MESMA camada no
    // mesmo frame. Sem o sal por fonte, as três dividiriam uma textura só e o
    // passe de junção leria três vezes o último quadro que subiu: o efeito
    // pareceria funcionar (dois canais "certos" por coincidência) e estaria
    // errado no único canal que ele existe para mudar.
    u64 salt = 0;
    if (sliceSalt_) {
        // TimeSlice: cada faixa convertida no mesmo quadro tem planos próprios
        // (o upload de uma não pode sobrescrever o da outra antes do passe).
        salt = sliceSalt_;
    } else if (f == layer.source.frameB.get()) {
        salt = 0x8000000000000000ull;
    } else if (f == layer.source.historyFrame.get() && f != layer.source.frame.get()) {
        salt = 0x4000000000000000ull;   // Detectar movimento: o quadro anterior, textura própria
    } else if (f != layer.source.frame.get()) {
        for (u32 c = 0; c < layer.source.channelCount; ++c) {
            if (f == layer.source.channel[c].frame.get()) { salt = 0x00C0FFEE00ull + c; break; }
        }
    }
    const u64 key = (layer.source.videoCacheKey ? layer.source.videoCacheKey : layer.id.pack()) ^ salt;
    PlanarTextures& pt = planar_[key];
    if (pt.width != f->width || pt.height != f->height || pt.format != f->format || pt.halfP010 != halfP010) {
        pt.contentId = 0;
        for (TextureHandle& t : pt.plane) {
            if (t.valid()) backend_->destroy_texture(t);
            t = TextureHandle{};
        }
        pt.width = pt.height = 0;
        for (u32 p = 0; p < planes; ++p) {
            TextureDesc d;
            d.width = p == 0 ? f->width : (f->width + 1) / 2;
            d.height = p == 0 ? f->height : (f->height + 1) / 2;
            d.format = rgb ? (halfRgba ? SurfaceFormat::RGBA16F : SurfaceFormat::RGBA8)
                          : (p == 0 || threePlane ? (tenBit ? (halfP010 ? SurfaceFormat::R16F : SurfaceFormat::R16) : SurfaceFormat::R8)
                                                : (tenBit ? (halfP010 ? SurfaceFormat::RG16F : SurfaceFormat::RG16) : SurfaceFormat::RG8));
            d.sampled = true;
            d.transferDst = true;
            d.debugName = "plano-de-video";
            auto tex = backend_->create_texture(d);
            if (!tex.ok()) {
                for (TextureHandle& created : pt.plane) {
                    if (created.valid()) backend_->destroy_texture(created);
                    created = TextureHandle{};
                }
                return false;
            }
            pt.plane[p] = *tex;
        }
        // Publish dimensions only when the full plane set exists. Allocation
        // failure must retry on the next frame, even at the same resolution.
        pt.width = f->width;
        pt.height = f->height;
        pt.format = f->format;
        pt.halfP010 = halfP010;
    }
    pt.lastFrame = frameNumber;
    if (pt.contentId != f->content_id()) {
        // One temporary plane shared by the Y/CbCr uploads. Nothing is pinned
        // per layer or decoded frame, and allocation failure is recoverable.
        // upload_texture consumes/copies CPU data before it returns on every
        // backend; GPU submissions retain their own transfer storage.
        std::unique_ptr<u16[]> halfPlane;
        media::P010Plane halfSources[2];
        media::P010HalfUploadPlan halfPlans[2];
        usize halfSamples = 0;
        if (halfP010) {
            for (u32 p = 0; p < planes; ++p) {
                halfSources[p] = {f->planes[p], p == 0 ? f->width : f->width / 2 + f->width % 2,
                    p == 0 ? f->height : f->height / 2 + f->height % 2, p == 0 ? 1u : 2u, f->strides[p]};
                if (!media::plan_p010_half_upload(halfSources[p], halfPlans[p]).ok()) return false;
                halfSamples = std::max(halfSamples, halfPlans[p].samples);
            }
            halfPlane.reset(new (std::nothrow) u16[halfSamples]);
            if (!halfPlane) return false;
        }
        for (u32 p = 0; p < planes; ++p) {
            if (!f->planes[p]) return false;
            const u64 uploadStart = monotonic_ns();
            const void* bytes = f->planes[p];
            u32 stride = f->strides[p];
            if (halfP010) {
                if (!media::convert_p010_half_plane(halfSources[p], {halfPlane.get(), halfSamples}).ok()) return false;
                bytes = halfPlane.get(); stride = halfPlans[p].rowBytes;
            }
            const Status uploaded = backend_->upload_texture(pt.plane[p], bytes, stride);
            videoUploadMs_ += static_cast<f32>((monotonic_ns() - uploadStart) * 1e-6);
            if (!uploaded.ok()) return false;
            videoPlaneUploadBytes_ += static_cast<u64>(stride) * (p == 0 ? f->height : (f->height + 1) / 2);
        }
        // Publish only after every plane succeeds; a partial upload must retry.
        pt.contentId = f->content_id();
    }

    if (keepAlpha) {
        // Linear e pré-multiplicado, como o resto do espaço de trabalho: alfa
        // reto é multiplicado aqui; EXR (já linear e pré-multiplicado) passa
        // direto. Sequência não tem recorte nem rotação de contêiner.
        struct { Vec4 flags; Vec4 texel; } rp{
            Vec4{f->color.transfer == TransferFunction::Linear ? 1.0f : 0.0f,
                 f->alpha == FrameAlpha::Premultiplied ? 1.0f : 0.0f,
                 f->alpha == FrameAlpha::Opaque ? 1.0f : 0.0f, taps ? 1.0f : 0.0f},
            Vec4{1.0f / cw, 1.0f / ch, 1.0f / static_cast<f32>(std::max(1u, w)), 1.0f / static_cast<f32>(std::max(1u, h))}};
        EffectBuildContext actx(graph_, shaders_, arena_, *this, kWorkFormat, 4096);
        return actx.fullscreen_pass("cor-da-sequencia", PassStage::Decode, target, ShaderId::video_rgba_to_linear_frag,
                                    {PassTexture{{}, pt.plane[0], CommonSampler::LinearClamp}}, &rp, sizeof(rp)) != kInvalidIndex;
    }

    const f32 layoutKind = f->format == PixelFormat::NV21 ? 1.0f : (threePlane ? 2.0f : 0.0f);
    // P010 amostrado como unorm16: código de 10 bits = amostra * 65535 / (64 * 1023).
    const f32 codeScale = halfP010 ? media::kP010HalfCodeScale : (tenBit ? 65535.0f / (64.0f * 1023.0f) : 1.0f);
    u.sampling = Vec4{halfP010 ? 3.0f : layoutKind, codeScale, taps ? 1.0f : 0.0f, rgb ? 1.0f : 0.0f};

    EffectBuildContext ctx(graph_, shaders_, arena_, *this, kWorkFormat, 4096);
    const SamplerHandle lin = shaders_.sampler(CommonSampler::LinearClamp);
    (void)lin;
    return ctx.fullscreen_pass("cor-do-video", PassStage::Decode, target, ShaderId::video_yuv_planar_frag,
                               {PassTexture{{}, pt.plane[0], CommonSampler::LinearClamp},
                                PassTexture{{}, rgb ? pt.plane[0] : pt.plane[1], CommonSampler::LinearClamp},
                                PassTexture{{}, rgb ? pt.plane[0] : (threePlane ? pt.plane[2] : pt.plane[1]), CommonSampler::LinearClamp}},
                               &u, sizeof(u)) != kInvalidIndex;
}

FGTexture Renderer::video_flow(u64 layerKey, u64 pairKey, FGTexture a, FGTexture b, u32 w, u32 h, f32 baseSide, u32& baseW, u32& baseH,
                               u64 frameNumber, u8 quality, i64 ptsA, i64 ptsB, const FlowControls& ctl) noexcept {
    // 1.2.0.1: na prévia o rastreio é o "Bom" (parada) ou o "Rápido" (tocando),
    // com a base da pirâmide ≤ 384/256 e, tocando, sem o refinamento 2,5×. O
    // "Melhor" (base 768, 12+8 iterações, ~140 passes por par) passava de
    // 300 ms por quadro num celular comum e a prévia congelava. O export não muda.
    const bool previewFlow = !heavyQ_.exportFrame;
    const bool playingFlow = previewFlow && (planPlayback_ || flow_measure_as_playing());
    if (previewFlow) quality = std::min<u8>(quality, playingFlow ? 0 : 1);
    const FlowTuning tune = flow_tuning(quality);
    // 1.2.0: preparo da imagem do rastreio e RGB+A (flow_luma.frag, z).
    const f32 lumaMode = 1.0f + static_cast<f32>(std::min<u8>(ctl.prep, 2)) + (ctl.rgba ? 4.0f : 0.0f);
    // Base da pirâmide com o lado maior ≤ 384 (o flow não precisa de 4K); o
    // Retime óptico / Motion Blur por vetores pedem 256 (rápido) ou 768 (melhor).
    // legacyBase (só medida): a base de antes da 1.0.2 (Melhor = 576).
    const f32 asked = tune.baseOverride > 0.0f && baseSide > 0.0f ? tune.baseOverride
                    : (tune.legacyBase && quality == 2 && baseSide > 0.0f ? 576.0f : baseSide);
    f32 side = asked > 0.0f ? std::clamp(asked, 128.0f, 1024.0f) : 384.0f;
    if (previewFlow) side = std::min(side, playingFlow ? 256.0f : 384.0f);
    const f32 base = std::max(96.0f, side * std::clamp(heavyQ_.flow, 0.25f, 1.0f));
    const f32 s = std::min(1.0f, base / static_cast<f32>(std::max(w, h)));
    u32 lw = std::max(8u, static_cast<u32>(std::lround(static_cast<f32>(w) * s)));
    u32 lh = std::max(8u, static_cast<u32>(std::lround(static_cast<f32>(h) * s)));
    baseW = lw;
    baseH = lh;
    const u32 pyramidW = lw, pyramidH = lh;
    // O campo final fica 2,5× mais fino que a pirâmide (nunca maior que o vídeo).
    // Keep one smooth, low-resolution field for wide gaps. The fine pass
    // selects different motion candidates on opposite sides of an occlusion
    // and can split a moving contour when source endpoints are far apart.
    const f32 fineScale = (flow_has_wide_gap(ptsA, ptsB) && !tune.legacyWarp) || playingFlow
        ? s : std::min(1.0f, base * 2.5f / static_cast<f32>(std::max(w, h)));
    const u32 fineW = std::max(lw, static_cast<u32>(std::lround(static_cast<f32>(w) * fineScale)));
    const u32 fineH = std::max(lh, static_cast<u32>(std::lround(static_cast<f32>(h) * fineScale)));
    TextureDesc fd;
    fd.width = fineW;
    fd.height = fineH;
    fd.format = kWorkFormat;
    fd.sampled = true;
    fd.renderTarget = true;
    fd.debugName = "flow-cache";
    FlowCache& fc = flowCache_[layerKey];
    fc.lastFrame = frameNumber;
    if (fc.width != fineW || fc.height != fineH) {
        for (TextureHandle& t : fc.tex) {
            if (!t.valid()) continue;
            backend_->destroy_texture(t);
            heavyStats_.flowCacheBytes -= std::min<u64>(heavyStats_.flowCacheBytes, static_cast<u64>(fc.width) * fc.height * 8);
        }
        fc = FlowCache{};
        fc.width = fineW;
        fc.height = fineH;
        fc.lastFrame = frameNumber;
    }
    for (u32 i = 0; i < 2 && flowCacheEnabled_; ++i) {
        if (fc.tex[i].valid() && fc.key[i] == pairKey) {
            ++flowHits_;
            ++heavyStats_.flowCacheHits;
            return graph_.import_texture("flow-cache", fc.tex[i], fd);
        }
    }
    ++flowMisses_;
    ++heavyStats_.flowComputed;
    const u32 slot = fc.next;
    fc.next ^= 1u;
    // 1.0.2 — contexto no tempo: o outro slot guarda o par ANTERIOR (o quadro
    // de chegada dele é o de partida deste) na mesma grade.
    const u32 prevSlot = slot ^ 1u;
    const bool havePrior = tune.temporal && flowCacheEnabled_ && ptsA >= 0 && fc.tex[prevSlot].valid() && fc.key[prevSlot] != 0
                        && fc.ptsB[prevSlot] == ptsA && fc.ptsA[prevSlot] < ptsA;
    if (!fc.tex[slot].valid()) {
        // Orçamento do cache (todas as camadas): antes de criar, solta as
        // camadas paradas há mais tempo.
        trim_flow_cache(layerKey, static_cast<u64>(fineW) * fineH * 8);
        auto t = backend_->create_texture(fd);
        if (!t.ok()) return FGTexture{};
        fc.tex[slot] = *t;
        heavyStats_.flowCacheBytes += static_cast<u64>(fineW) * fineH * 8;   // RGBA16F
    }
    // A chave só vale com os passes gravados: um fluxo que falhou não pode
    // ser servido do cache como válido nos quadros seguintes.
    fc.key[slot] = 0;
    fc.ptsA[slot] = fc.ptsB[slot] = -1;
    bool recorded = true;
    EffectBuildContext ctx(graph_, shaders_, arena_, *this, kWorkFormat, 4096);
    FGTexture levels[6], guides[6];
    u32 sizes[6][2];
    levels[0] = ctx.texture("flow-nivel", lw, lh);
    sizes[0][0] = lw;
    sizes[0][1] = lh;
    const Vec4 lumaParams{1.0f / static_cast<f32>(lw), 1.0f / static_cast<f32>(lh), lumaMode, 0};
    recorded &= ctx.fullscreen_pass("flow-luma", PassStage::Decode, levels[0], ShaderId::video_flow_luma_frag,
                                    {PassTexture{a}, PassTexture{b}}, &lumaParams, sizeof(lumaParams)) != kInvalidIndex;
    // 1.0.2: a guia de cor (CbCr dos dois quadros) na mesma pirâmide.
    if (tune.guide) {
        guides[0] = ctx.texture("flow-cor", lw, lh);
        const Vec4 chromaParams{1.0f / static_cast<f32>(lw), 1.0f / static_cast<f32>(lh), 1.0f, 1.0f};
        recorded &= ctx.fullscreen_pass("flow-cor", PassStage::Decode, guides[0], ShaderId::video_flow_luma_frag,
                                        {PassTexture{a}, PassTexture{b}}, &chromaParams, sizeof(chromaParams)) != kInvalidIndex;
    } else {
        guides[0] = levels[0];
    }
    u32 n = 1;
    while (n < 6 && std::min(lw, lh) >= 12) {
        const u32 nw = (lw + 1) / 2, nh = (lh + 1) / 2;
        struct { Vec4 uvMap; Vec4 texel; } dp{Vec4{1, 1, 0, 0}, Vec4{1.0f / static_cast<f32>(lw), 1.0f / static_cast<f32>(lh), 0, 0}};
        levels[n] = ctx.texture("flow-nivel", nw, nh);
        recorded &= ctx.fullscreen_pass("flow-reduz", PassStage::Decode, levels[n], ShaderId::effects_downsample_frag,
                                        {PassTexture{levels[n - 1]}}, &dp, sizeof(dp)) != kInvalidIndex;
        if (tune.guide) {
            guides[n] = ctx.texture("flow-cor", nw, nh);
            recorded &= ctx.fullscreen_pass("flow-reduz-cor", PassStage::Decode, guides[n], ShaderId::effects_downsample_frag,
                                            {PassTexture{guides[n - 1]}}, &dp, sizeof(dp)) != kInvalidIndex;
        } else {
            guides[n] = levels[n];
        }
        sizes[n][0] = lw = nw;
        sizes[n][1] = lh = nh;
        ++n;
    }
    const f32 chroma = tune.guide ? 1.0f : 0.0f;
    // Previsão do par anterior, por sentido, na grade base (flow_temporal.frag).
    FGTexture prior[2]{};
    if (havePrior) {
        TextureDesc pd = fd;
        const FGTexture prev = graph_.import_texture("flow-cache", fc.tex[prevSlot], pd);
        for (u32 dir = 0; dir < 2 && recorded; ++dir) {
            struct { Vec4 flags; Vec4 texel; } tp{Vec4{static_cast<f32>(dir), 0, 0, 1.0f},
                                                  Vec4{1.0f / static_cast<f32>(pyramidW), 1.0f / static_cast<f32>(pyramidH), 0, 0}};
            prior[dir] = ctx.texture("flow-previsao", pyramidW, pyramidH);
            recorded &= ctx.fullscreen_pass("flow-previsao", PassStage::Decode, prior[dir], ShaderId::video_flow_temporal_frag,
                                            {PassTexture{prev, {}, CommonSampler::LinearClamp}, PassTexture{prev}}, &tp, sizeof(tp)) != kInvalidIndex;
        }
    }
    // 0.1.8: os DOIS sentidos (atual → seguinte e seguinte → atual), cada nível
    // regularizado. O quadro intermediário usa os dois para saber quem aparece
    // e quem some (flow_warp.frag); o nível base dos dois vai junto para o
    // cache (RG/BA).
    FGTexture baseFlow[2]{};
    // Busca de vetor (movimento grande): o maior nível com até 128 px no lado
    // maior e, em 1.0.2, também o seguinte (até 256 px) — a primeira acha o
    // objeto que corre, a segunda acerta onde ele está antes do refinamento
    // fino. Com o preview já reduzido pelo orçamento, a busca fica de fora; no
    // export (orçamento cheio) ela sempre roda.
    u32 searchLevel = n, searchLevel2 = n;
    for (u32 i = 0; i < n && heavyQ_.flow >= 0.75f; ++i)
        if (std::max(sizes[i][0], sizes[i][1]) <= 128u) { searchLevel = i; break; }
    if (tune.twoSearch && searchLevel < n && searchLevel > 1 && std::max(sizes[searchLevel - 1][0], sizes[searchLevel - 1][1]) <= 256u)
        searchLevel2 = searchLevel - 1;
    for (u32 dir = 0; dir < 2 && recorded; ++dir) {
        FGTexture flow{};
        bool haveFlow = false;
        for (u32 i = n; i-- > 0;) {
            const f32 fw = static_cast<f32>(sizes[i][0]), fh = static_cast<f32>(sizes[i][1]);
            if ((i == searchLevel || i == searchLevel2) && haveFlow) {
                struct { Vec4 texel; Vec4 flags; } bp{Vec4{1.0f / fw, 1.0f / fh, fw, fh}, Vec4{static_cast<f32>(dir), 0, 0, 0}};
                const FGTexture searched = ctx.texture("flow-busca", sizes[i][0], sizes[i][1]);
                recorded &= ctx.fullscreen_pass("flow-busca", PassStage::Decode, searched, ShaderId::video_flow_search_frag,
                                                {PassTexture{levels[i]}, PassTexture{flow}}, &bp, sizeof(bp)) != kInvalidIndex;
                flow = searched;
            }
            if (tune.dis) {
                // DIS: busca inversa por bloco → densificação → refinamento variacional.
                const f32 stride = tune.stride;
                const u32 gw = std::max(1u, static_cast<u32>(std::ceil(fw / stride)));
                const u32 gh = std::max(1u, static_cast<u32>(std::ceil(fh / stride)));
                struct { Vec4 texel; Vec4 patch; Vec4 prior; } pp{
                    Vec4{1.0f / fw, 1.0f / fh, fw, fh},
                    Vec4{stride, static_cast<f32>(tune.patchIters), static_cast<f32>(dir), haveFlow ? 1.0f : 0.0f},
                    Vec4{fw / static_cast<f32>(pyramidW), havePrior ? 1.0f : 0.0f, static_cast<f32>(gw), static_cast<f32>(gh)}};
                const FGTexture patches = ctx.texture("flow-blocos-dis", gw, gh);
                recorded &= ctx.fullscreen_pass("flow-dis-blocos", PassStage::Decode, patches, ShaderId::video_flow_dis_patch_frag,
                                                {PassTexture{levels[i]}, PassTexture{haveFlow ? flow : levels[i]},
                                                 PassTexture{havePrior ? prior[dir] : levels[i]}}, &pp, sizeof(pp)) != kInvalidIndex;
                struct { Vec4 texel; Vec4 patch; Vec4 grid; } dp{Vec4{1.0f / fw, 1.0f / fh, fw, fh},
                                                                 Vec4{stride, static_cast<f32>(dir), chroma, 0},
                                                                 Vec4{static_cast<f32>(gw), static_cast<f32>(gh), 0, 0}};
                const FGTexture dense = ctx.texture("flow-denso", sizes[i][0], sizes[i][1]);
                recorded &= ctx.fullscreen_pass("flow-dis-denso", PassStage::Decode, dense, ShaderId::video_flow_dis_dense_frag,
                                                {PassTexture{patches, {}, CommonSampler::NearestClamp}, PassTexture{levels[i]},
                                                 PassTexture{guides[i]}}, &dp, sizeof(dp)) != kInvalidIndex;
                FGTexture cur = dense;
                struct { Vec4 texel; Vec4 weights; Vec4 eps; } vp{Vec4{1.0f / fw, 1.0f / fh, fw, fh},
                                                                  Vec4{tune.varAlpha, tune.varGamma, 0.06f, static_cast<f32>(dir)},
                                                                  Vec4{0.01f, 0.05f, chroma, 0}};
                for (u32 k = 0; k < tune.varIters && recorded; ++k) {
                    const FGTexture next = ctx.texture("flow-var", sizes[i][0], sizes[i][1]);
                    const PassTexture vt[4] = {PassTexture{levels[i]}, PassTexture{guides[i]},
                                               PassTexture{dense, {}, CommonSampler::NearestClamp},
                                               PassTexture{cur, {}, CommonSampler::NearestClamp}};
                    recorded &= ctx.fullscreen_pass("flow-var", PassStage::Decode, next, ShaderId::video_flow_var_frag, vt, 4,
                                                    &vp, sizeof(vp)) != kInvalidIndex;
                    cur = next;
                }
                flow = cur;
                haveFlow = true;
                continue;
            }
            struct { Vec4 texel; Vec4 flags; } lp{Vec4{1.0f / fw, 1.0f / fh, fw, fh},
                                                  Vec4{haveFlow ? 1.0f : 0.0f, 6.0f, static_cast<f32>(dir), 5e-4f}};
            const FGTexture raw = ctx.texture("flow-bruto", sizes[i][0], sizes[i][1]);
            recorded &= ctx.fullscreen_pass("flow-lk", PassStage::Decode, raw, ShaderId::video_flow_lk_frag,
                                            {PassTexture{levels[i]}, PassTexture{haveFlow ? flow : levels[i]}}, &lp, sizeof(lp)) != kInvalidIndex;
            // Regulariza os níveis de cima (é onde o erro de um nível vira o
            // ponto de partida do seguinte). 1.0.2: o base também, com raio
            // menor e guiado pela cor (o contorno fica onde a COR muda).
            if (i == 0 && !tune.level0Smooth) {
                flow = raw;
                haveFlow = true;
                continue;
            }
            struct { Vec4 texel; Vec4 flags; } sp{Vec4{1.0f / fw, 1.0f / fh, fw, fh},
                                                  Vec4{static_cast<f32>(dir), i == 0 ? 0.04f : 0.06f, tune.guide ? 1.0f : 0.0f, i == 0 ? 1.0f : 0.0f}};
            const FGTexture smooth = ctx.texture("flow", sizes[i][0], sizes[i][1]);
            recorded &= ctx.fullscreen_pass("flow-suave", PassStage::Decode, smooth, ShaderId::video_flow_smooth_frag,
                                            {PassTexture{raw, {}, CommonSampler::NearestClamp}, PassTexture{levels[i]},
                                             PassTexture{guides[i]}}, &sp, sizeof(sp)) != kInvalidIndex;
            flow = smooth;
            haveFlow = true;
        }
        baseFlow[dir] = flow;
    }
    // Oclusão: onde a ida e volta não fecha (o pixel some no outro quadro), o
    // fluxo vem dos vizinhos coerentes de cor parecida (flow_fill.frag).
    FGTexture filled[2]{};
    for (u32 dir = 0; dir < 2 && recorded; ++dir) {
        const f32 fw = static_cast<f32>(sizes[0][0]), fh = static_cast<f32>(sizes[0][1]);
        struct { Vec4 texel; Vec4 flags; } fp{Vec4{1.0f / fw, 1.0f / fh, fw, fh}, Vec4{static_cast<f32>(dir), 0.8f, chroma, 0}};
        filled[dir] = ctx.texture("flow-preenchido", sizes[0][0], sizes[0][1]);
        recorded &= ctx.fullscreen_pass("flow-oclusao", PassStage::Decode, filled[dir], ShaderId::video_flow_fill_frag,
                                        {PassTexture{baseFlow[dir], {}, CommonSampler::LinearClamp},
                                         PassTexture{baseFlow[dir ^ 1u], {}, CommonSampler::LinearClamp},
                                         PassTexture{levels[0]}, PassTexture{guides[0]}}, &fp, sizeof(fp)) != kInvalidIndex;
    }
    // Filtro no tempo: onde este par e a previsão do anterior quase concordam,
    // o fluxo puxa para a previsão (sem o tremido de um par para o outro).
    if (havePrior) {
        for (u32 dir = 0; dir < 2 && recorded; ++dir) {
            struct { Vec4 flags; Vec4 texel; } tp{Vec4{static_cast<f32>(dir), tune.temporalWeight, 0.35f, 0.0f},
                                                  Vec4{1.0f / static_cast<f32>(pyramidW), 1.0f / static_cast<f32>(pyramidH), 0, 0}};
            const FGTexture steady = ctx.texture("flow-tempo", pyramidW, pyramidH);
            recorded &= ctx.fullscreen_pass("flow-tempo", PassStage::Decode, steady, ShaderId::video_flow_temporal_frag,
                                            {PassTexture{filled[dir], {}, CommonSampler::NearestClamp},
                                             PassTexture{prior[dir], {}, CommonSampler::NearestClamp}}, &tp, sizeof(tp)) != kInvalidIndex;
            filled[dir] = steady;
        }
    }
    // O nível base dos dois sentidos vai para a textura do cache, antes
    // refinado na grade fina quando ela é maior que a pirâmide.
    const FGTexture packed = graph_.import_texture("flow-cache", fc.tex[slot], fd);
    const bool refine = fineW > pyramidW || fineH > pyramidH;
    const FGTexture joined = refine ? ctx.texture("flow-base", pyramidW, pyramidH) : packed;
    const FGTexture cut = ctx.texture("flow-corte", 1, 1);
    const Vec4 cutParams{1.0f / static_cast<f32>(pyramidW), 1.0f / static_cast<f32>(pyramidH), 0, 0};
    if (recorded)
        recorded &= ctx.fullscreen_pass("flow-corte", PassStage::Decode, cut, ShaderId::video_flow_cut_frag,
                                        {PassTexture{filled[0], {}, CommonSampler::LinearClamp},
                                         PassTexture{levels[0], {}, CommonSampler::LinearClamp}}, &cutParams, sizeof(cutParams)) != kInvalidIndex;
    recorded &= recorded && ctx.fullscreen_pass("flow-junta", PassStage::Decode, joined, ShaderId::video_flow_pack_frag,
                                                {PassTexture{filled[0], {}, CommonSampler::NearestClamp},
                                                 PassTexture{filled[1], {}, CommonSampler::NearestClamp},
                                                 PassTexture{cut, {}, CommonSampler::NearestClamp}}, nullptr, 0) != kInvalidIndex;
    if (refine && recorded) {
        const FGTexture fineLuma = ctx.texture("flow-luma-fina", fineW, fineH);
        const Vec4 fineLumaParams{1.0f / static_cast<f32>(fineW), 1.0f / static_cast<f32>(fineH), lumaMode, 0};
        recorded &= ctx.fullscreen_pass("flow-luma-fina", PassStage::Decode, fineLuma, ShaderId::video_flow_luma_frag,
                                        {PassTexture{a}, PassTexture{b}}, &fineLumaParams, sizeof(fineLumaParams)) != kInvalidIndex;
        FGTexture fineChroma = fineLuma;
        if (tune.guide) {
            fineChroma = ctx.texture("flow-cor-fina", fineW, fineH);
            const Vec4 fineChromaParams{1.0f / static_cast<f32>(fineW), 1.0f / static_cast<f32>(fineH), 1.0f, 1.0f};
            recorded &= ctx.fullscreen_pass("flow-cor-fina", PassStage::Decode, fineChroma, ShaderId::video_flow_luma_frag,
                                            {PassTexture{a}, PassTexture{b}}, &fineChromaParams, sizeof(fineChromaParams)) != kInvalidIndex;
        }
        struct { Vec4 base; Vec4 fine; Vec4 flags; } rp{
            Vec4{1.0f / static_cast<f32>(pyramidW), 1.0f / static_cast<f32>(pyramidH), static_cast<f32>(pyramidW), static_cast<f32>(pyramidH)},
            Vec4{1.0f / static_cast<f32>(fineW), 1.0f / static_cast<f32>(fineH), 0, 0},
            Vec4{chroma, tune.softRefine ? 0.08f : 0.0f, tune.softRefine ? 0.04f : 1e-4f, 0}};
        const PassTexture rt[5] = {PassTexture{joined, {}, CommonSampler::LinearClamp}, PassTexture{fineLuma, {}, CommonSampler::LinearClamp},
                                   PassTexture{fineChroma, {}, CommonSampler::LinearClamp}, PassTexture{levels[0], {}, CommonSampler::LinearClamp},
                                   PassTexture{guides[0], {}, CommonSampler::LinearClamp}};
        recorded &= recorded && ctx.fullscreen_pass("flow-refina", PassStage::Decode, packed, ShaderId::video_flow_refine_frag, rt, 5,
                                                    &rp, sizeof(rp)) != kInvalidIndex;
    }
    if (!recorded) return FGTexture{};
    fc.key[slot] = pairKey;
    fc.ptsA[slot] = ptsA;
    fc.ptsB[slot] = ptsB;
    return packed;
}

void Renderer::set_neural_ready_callback(void (*fn)(void*), void* ctx) noexcept {
    neuralReadyFn_ = fn;
    neuralReadyCtx_ = ctx;
    if (neural_) neural_->set_ready_callback(fn, ctx);
}

bool Renderer::neural_interpolate(const RenderLayer& layer, u64 pairKey, FGTexture a, FGTexture b, FGTexture target) noexcept {
    DecodedFrame* fa = layer.source.frame.get();
    DecodedFrame* fb = layer.source.frameB.get();
    if (!fa || !fb) return false;
    // Prévia tocando: a rede não acompanha; fica o fluxo da GPU (Melhor).
    if (!heavyQ_.exportFrame && planPlayback_) return false;
    if (!NeuralRetime::supported(*fa, *fb)) return false;
    if (!neural_) {
        neural_ = std::make_unique<NeuralRetime>();
        neural_->set_ready_callback(neuralReadyFn_, neuralReadyCtx_);
    }
    const f32 t = layer.source.blendT;
    const u64 key = NeuralRetime::key_of(pairKey, t);
    NeuralRetime::Field field;
    // O campo que já está na GPU serve de novo: a rede guarda poucos campos, e com
    // mais camadas que isso cada campo pronto pedia outra vez os que tinham saído.
    const auto onGpu = std::find_if(neuralTex_.begin(), neuralTex_.end(), [&](const NeuralTextures& n) { return n.key == key; });
    if (onGpu != neuralTex_.end()) {
        field.key = key;
        field.width = onGpu->width;
        field.height = onGpu->height;
        field.validU = onGpu->validU;
        field.validV = onGpu->validV;
    } else {
        // Export: o quadro espera a rede. Prévia parada: pede e mostra a GPU até ficar
        // pronta. Quadro adiantado: vai para o cache antes de a rede acabar, não pede.
        // Dois pedidos por quadro (o que roda e o da fila): pedindo todas as camadas de
        // uma vez, um campo pronto empurrava o outro para fora antes de ser lido.
        if (neuralAskFrame_ != renderFrameNumber_) { neuralAskFrame_ = renderFrameNumber_; neuralAsked_ = 0; }
        bool ready = false, scheduled = false;
        if (heavyQ_.exportFrame) ready = neural_->compute(key, *fa, *fb, t, field);
        else if (cacheOnlyFrame_ || neuralAsked_ >= 2) ready = neural_->find(key, field);
        else ready = neural_->request(key, *fa, *fb, t, field, scheduled);
        neuralAsked_ += scheduled ? 1u : 0u;
        if (!ready) return false;
    }
    EffectBuildContext ctx(graph_, shaders_, arena_, *this, kWorkFormat, 4096);
    if (field.copyA || field.copyB) {
        // Quadros iguais ou corte de cena: o quadro de origem, sem rede.
        struct { Vec4 image; } np{Vec4{0, 0, 1, 1}};
        return ctx.fullscreen_pass("neural-copia", PassStage::Decode, target, ShaderId::video_flow_neural_warp_frag,
                                   {PassTexture{field.copyA ? a : b}, PassTexture{field.copyA ? a : b}, PassTexture{a}, PassTexture{a}},
                                   &np, sizeof(np)) != kInvalidIndex;
    }
    if (!field.width || !field.height) return false;
    // Os pares que nem este quadro nem o anterior usaram saem (outra cena, outro tamanho).
    for (auto it = neuralTex_.begin(); it != neuralTex_.end();) {
        if (it->key == field.key || it->lastFrame + 1 >= renderFrameNumber_) { ++it; continue; }
        backend_->destroy_texture(it->flow);
        backend_->destroy_texture(it->mask);
        it = neuralTex_.erase(it);
    }
    NeuralTextures* slot = nullptr;
    for (NeuralTextures& t : neuralTex_) if (t.key == field.key) slot = &t;
    // Só o par da própria camada: o de outra ainda pode ser lido neste quadro.
    if (!slot) for (NeuralTextures& t : neuralTex_)
        if (t.layer == layer.id.pack() && t.lastFrame != renderFrameNumber_ && t.width == field.width && t.height == field.height) { slot = &t; break; }
    if (!slot) {
        TextureDesc td;
        td.width = field.width;
        td.height = field.height;
        td.format = SurfaceFormat::RGBA16F;
        td.sampled = true;
        td.debugName = "neural-campo";
        auto ft = backend_->create_texture(td);
        auto mt = backend_->create_texture(td);
        if (!ft.ok() || !mt.ok()) {
            if (ft.ok()) backend_->destroy_texture(*ft);
            if (mt.ok()) backend_->destroy_texture(*mt);
            return false;
        }
        neuralTex_.push_back(NeuralTextures{*ft, *mt, field.width, field.height});
        slot = &neuralTex_.back();
        slot->layer = layer.id.pack();
    }
    slot->lastFrame = renderFrameNumber_;
    if (slot->key != field.key) {
        slot->key = 0;
        if (!backend_->upload_texture(slot->flow, field.flow.data(), field.width * 8).ok()
            || !backend_->upload_texture(slot->mask, field.mask.data(), field.width * 8).ok()) return false;
        slot->key = field.key;
        slot->validU = field.validU;
        slot->validV = field.validV;
    }
    TextureDesc td;
    td.width = field.width;
    td.height = field.height;
    td.format = SurfaceFormat::RGBA16F;
    td.sampled = true;
    td.debugName = "neural-campo";
    const FGTexture flowTex = graph_.import_texture("neural-campo", slot->flow, td);
    const FGTexture maskTex = graph_.import_texture("neural-mascara", slot->mask, td);
    struct { Vec4 image; } np{Vec4{1.0f, 1.0f, field.validU, field.validV}};
    return ctx.fullscreen_pass("neural-deforma", PassStage::Decode, target, ShaderId::video_flow_neural_warp_frag,
                               {PassTexture{a}, PassTexture{b}, PassTexture{flowTex, {}, CommonSampler::LinearClamp},
                                PassTexture{maskTex, {}, CommonSampler::LinearClamp}}, &np, sizeof(np)) != kInvalidIndex;
}

void Renderer::trim_flow_cache(u64 keepLayer, u64 incomingBytes) noexcept {
    // LRU por camada: o flow de uma camada é um par de texturas pequenas
    // (≤ 384 px), mas 30 camadas com flow num projeto longo somam. Acima do
    // orçamento, sai a camada usada há mais tempo (nunca a que pede agora).
    while (heavyStats_.flowCacheBytes + incomingBytes > flowCacheBudget_) {
        auto victim = flowCache_.end();
        for (auto it = flowCache_.begin(); it != flowCache_.end(); ++it) {
            if (it->first == keepLayer) continue;
            if (victim == flowCache_.end() || it->second.lastFrame < victim->second.lastFrame) victim = it;
        }
        if (victim == flowCache_.end()) break;
        for (TextureHandle& t : victim->second.tex) {
            if (!t.valid()) continue;
            backend_->destroy_texture(t);   // o backend adia a destruição até a GPU soltar
            heavyStats_.flowCacheBytes -= std::min<u64>(heavyStats_.flowCacheBytes,
                                                        static_cast<u64>(victim->second.width) * victim->second.height * 8);
        }
        flowCache_.erase(victim);
        ++heavyStats_.flowCacheEvictions;
    }
}

bool Renderer::build_source(const RenderLayer& layer, u32 layerIndex, bool hasEffects, LayerImage& out,
                            std::vector<FrameRef>& framesUsed, u64 frameNumber, u32 glyphSet,
                            FGTexture* pluginDepth) noexcept {
    if (layer.source.kind == LayerSource::Kind::Nested) {
        if (!currentSnap_ || layer.source.nestedIndex >= currentSnap_->nested.size()) return false;
        if (!compose_nested_target(*currentSnap_, layer.source.nestedIndex, frameNumber)) return false;
        const FrameSnapshot* child = currentSnap_->nested[layer.source.nestedIndex].get();
        if (!child || !child->target.valid()) return false;
        out.texture = child->target;
        out.region = Rect{0.0f, 0.0f, static_cast<f32>(layer.source.width), static_cast<f32>(layer.source.height)};
        // The child was rendered at the composition's working resolution.
        // Projecting/scaling its parent does not resize that texture. Describing
        // it with the parent's texelScale made a neutral mask resample the child
        // at another resolution, breaking thin details and antialiased edges.
        const TextureDesc actual = graph_.desc(child->target);
        out.width = actual.width;
        out.height = actual.height;
        // Efeitos de tempo: a filha nos outros instantes (ver `prepare`), no
        // mesmo tamanho — a mesma junção/histórico do caminho do vídeo.
        auto other = [&](u32 index) -> FGTexture {
            if (index == ~0u || index >= currentSnap_->nested.size()) return FGTexture{};
            if (!compose_nested_target(*currentSnap_, index, frameNumber)) return FGTexture{};
            const FrameSnapshot* s = currentSnap_->nested[index].get();
            if (!s || !s->target.valid()) return FGTexture{};
            const TextureDesc& d = graph_.desc(s->target);
            return d.width == actual.width && d.height == actual.height ? s->target : FGTexture{};
        };
        if (layer.source.nestedChannel[0] != ~0u) {
            const FGTexture chan[3] = {other(layer.source.nestedChannel[0]), other(layer.source.nestedChannel[1]),
                                       other(layer.source.nestedChannel[2])};
            bool ok = chan[0].valid() && chan[1].valid() && chan[2].valid();
            if (ok) {
                TextureDesc md = actual;
                md.sampled = true;
                md.renderTarget = true;
                md.transferSrc = false;
                md.debugName = "rgb-no-tempo-pre";
                const FGTexture merged = graph_.create_texture("rgb-no-tempo-pre", md);
                EffectBuildContext rctx(graph_, shaders_, arena_, *this, kWorkFormat,
                                        std::min<u32>(backend_->capabilities().maxTexture2D, 8192));
                ok = rctx.fullscreen_pass("rgb-no-tempo-pre", PassStage::Decode, merged, ShaderId::effects_rgb_merge_frag,
                                          {PassTexture{chan[0], {}, CommonSampler::LinearClamp},
                                           PassTexture{chan[1], {}, CommonSampler::LinearClamp},
                                           PassTexture{chan[2], {}, CommonSampler::LinearClamp}},
                                          nullptr, 0) != kInvalidIndex;
                if (ok) out.texture = merged;
            }
            if (!ok) mark_incomplete(__FILE__, __LINE__);
        }
        if (layer.source.nestedHistory != ~0u) {
            const FGTexture past = other(layer.source.nestedHistory);
            if (past.valid()) out.history = past;
            else mark_incomplete(__FILE__, __LINE__);
        }
        // Aprimorar: a filha nos quadros vizinhos.
        for (const RenderLayer::NeighborSample& n : layer.neighbors) {
            if (out.neighbors.count >= kMaxTemporalNeighbors) break;
            const FGTexture t = other(n.nested);
            if (!t.valid()) { mark_incomplete(__FILE__, __LINE__); continue; }
            out.neighbors.texture[out.neighbors.count] = t;
            out.neighbors.offset[out.neighbors.count] = static_cast<i16>(n.offset);
            ++out.neighbors.count;
        }
        return true;
    }
    if (layer.source.kind == LayerSource::Kind::Scene3D) {
        // O grupo 3D renderiza no tamanho do alvo da composição (resolução de
        // preview incluída) e cobre a composição inteira.
        if (!currentScenes_ || layer.source.sceneGroup >= currentScenes_->size()) return false;
        if (!pluginDepth && layer.source.sceneGroup < pluginSceneImages_.size()
            && pluginSceneImages_[layer.source.sceneGroup].valid()) {
            out = pluginSceneImages_[layer.source.sceneGroup];
            return true;
        }
        const scene3d::SceneFrame& group = (*currentScenes_)[layer.source.sceneGroup];
        for (const auto& staged : stagedSceneTargets_) {
            if (staged.owner != currentSnap_ || staged.scene != layer.source.sceneGroup || !staged.texture.valid()) continue;
            const TextureDesc desc = backend_->texture_desc(staged.texture);
            out.texture = graph_.import_texture("3d-captura-concluida", staged.texture, desc);
            out.region = Rect{0, 0, static_cast<f32>(layer.source.width), static_cast<f32>(layer.source.height)};
            out.width = desc.width; out.height = desc.height;
            if (pluginDepth && staged.depth.valid())
                *pluginDepth = graph_.import_texture("3d-captura-depth", staged.depth, backend_->texture_desc(staged.depth));
            return true;
        }
        if (layer.source.sceneGroup < boundedSceneTextures_.size()
            && boundedSceneTextures_[layer.source.sceneGroup].valid()) {
            const TextureHandle texture = boundedSceneTextures_[layer.source.sceneGroup];
            out.texture = graph_.import_texture("3d-exposicao-concluida", texture, backend_->texture_desc(texture));
            out.region = Rect{0, 0, static_cast<f32>(layer.source.width), static_cast<f32>(layer.source.height)};
            out.width = compTargetW_; out.height = compTargetH_;
            if (pluginDepth) {
                // The exposure batches hold integrated colour. Recover the
                // depth of the same scene at the exact centre frame.
                configure_scene_quality(group);
                FGTexture centerColor;
                if (!scene3d_.build(graph_, arena_, group, compTargetW_, compTargetH_, frameNumber,
                                    centerColor, nullptr, nullptr, 0, pluginDepth)) *pluginDepth = {};
            }
            return true;
        }
        FGTexture tex{};
        const std::vector<scene3d::ScenePlane>* planes =
            layer.source.sceneGroup < groupPlanes_.size() && !groupPlanes_[layer.source.sceneGroup].empty() ? &groupPlanes_[layer.source.sceneGroup] : nullptr;
        configure_scene_quality(group);
        // Every precomposition has its own environment. Final rendering must
        // resolve each group's maps before its passes capture the handles.
        if (heavyQ_.exportFrame && scene3d::SceneRenderer::uses_environment(group, planes))
            scene3d_.finish_environment(group.environment);
        struct SceneStatsSink {
            Renderer* r;
            ~SceneStatsSink() {
                const scene3d::SceneStats& st = r->scene3d_.stats();
                r->heavyStats_.lastSceneDrawCalls = st.drawCalls;
                r->heavyStats_.lastSceneShadowDrawCalls = st.shadowDrawCalls;
                r->heavyStats_.lastSceneInstancedDraws = st.instancedDraws;
                r->heavyStats_.lastSceneVisible = st.visiblePrimitives;
                r->heavyStats_.lastSceneCulled = st.culledPrimitives;
                r->heavyStats_.lastSceneTriangles = st.triangles;
                r->heavyStats_.lastShadowMapSize = st.shadowMapSize;
            }
        } sink{this};
        // Partículas 3D do grupo (8.2): billboards no passe da cena, com a
        // câmera de cada (sub)quadro.
        scene3d::SceneParticleDraw* parts = nullptr;
        if (group.blurFrames.empty()) {
            const u32 np = scene_particle_draws(group, group, parts);
            const auto& caps = backend_->capabilities();
            bool temporal = !pluginDepth && !heavyQ_.exportFrame && compositionDepth_ == 0 && currentSnap_
                && currentSnap_->temporalEligible && compTargetW_ < currentSnap_->compWidth
                && (scene3d_.pass_samples() == 1 || caps.depthResolveSampleZero)
                && temporalPreview_.admit(*backend_, shaders_, compTargetW_, compTargetH_,
                    lowMemoryDevice_ ? std::min<u64>(temporalBudget_, 16ull << 20) : temporalBudget_);
            TemporalReconstruction::Frame history;
            Vec2 jitter{};
            if (temporal) {
                history.composition = currentSnap_->temporalComposition;
                history.revision = currentSnap_->temporalRevision;
                history.quality = currentSnap_->temporalContentKey ^ previewCacheKey_;
                history.time = currentSnap_->time.value;
                history.modelSpace = currentSnap_->temporalModelSpace;
                history.viewProjection = group.camera.imageTransform * scene3d::camera_projection(group.camera,
                    static_cast<f32>(compTargetW_) / compTargetH_) * group.camera.view;
                if (history.modelSpace) history.viewProjection = history.viewProjection * group.instances.front().world;
                if (temporalPreview_.can_reuse(history)) jitter = TemporalReconstruction::jitter(history.time);
                const Mat4 jittered = Mat4::translation(Vec3{2.f * jitter.x / compTargetW_,
                    2.f * jitter.y / compTargetH_, 0.f}) * history.viewProjection;
                if (!rig::inverse(jittered, history.inverseJitteredViewProjection)) {
                    temporal = false;
                    jitter = {};
                }
                history.jitterPixels = jitter;
            }
            // 18/12/2026 (otimização geral): a cena 3D parada que não mudou
            // (editando camadas 2D por cima) vem pronta do cache — o passe PBR
            // de dezenas de modelos é o maior custo da prévia.
            LayerFxCacheEntry* sceneEntry = nullptr;
            u64 sceneKey = 0;
            if (layerFxCacheEpoch_ && !pluginDepth && compositionDepth_ == 0 && currentSnap_ && !planes && np == 0
                && !group.velocity.enabled && group.planeLayers.empty() && group.particleLayers.empty()
                && !scene3d::scene_uses_layer_textures(group)) {
                sceneKey = scene_cache_key(group, layer.source.sceneGroup);
                sceneEntry = &layerFxCache_[kSceneCacheTag + layer.source.sceneGroup];
                sceneEntry->lastFrame = frameNumber;
                if (sceneEntry->key == sceneKey && sceneEntry->tex.valid()) {
                    if (sceneEntry->fgFrame != frameNumber) {
                        sceneEntry->fg = graph_.import_texture("3d-cache", sceneEntry->tex, sceneEntry->desc);
                        sceneEntry->fgFrame = frameNumber;
                    }
                    ++layerFxCacheHits_;
                    out.texture = sceneEntry->fg;
                    out.region = Rect{0.0f, 0.0f, static_cast<f32>(layer.source.width), static_cast<f32>(layer.source.height)};
                    out.width = compTargetW_;
                    out.height = compTargetH_;
                    return true;
                }
            }
            FGTexture depth;
            if (!scene3d_.build(graph_, arena_, group, compTargetW_, compTargetH_, frameNumber, tex,
                    planes, parts, np, pluginDepth ? pluginDepth : temporal ? &depth : nullptr, nullptr, jitter)) return false;
            if (temporal && depth.valid()) tex = temporalPreview_.build(graph_, shaders_, tex, depth, history);
            if (sceneEntry && layerFxCacheStore_ && jitter.x == 0.0f && jitter.y == 0.0f && tex.valid()
                && !scene3d_.incomplete() && !incomplete_ && !environment_pending()) {
                EffectBuildContext sctx(graph_, shaders_, arena_, *this, kWorkFormat,
                                        std::min<u32>(backend_->capabilities().maxTexture2D, 8192));
                const FGTexture stored = store_layer_fx_cache(*sceneEntry, kSceneCacheTag + layer.source.sceneGroup,
                                                              sceneKey, tex, sctx, frameNumber);
                if (stored.valid()) tex = stored;
            }
        } else {
            // Desfoque: K cenas no obturador, média aditiva (peso 1/K, cor
            // pré-multiplicada) num alvo do tamanho da composição.
            const u32 k = static_cast<u32>(group.blurFrames.size());
            auto pAdd = shaders_.pipeline(PipelineKey::graphics(
                ShaderId::composite_layer_vert, ShaderId::composite_layer_frag, kWorkFormat, true, BlendMode::Add));
            if (!pAdd.ok()) return false;
            auto* built = arena_.make<u32>(0);
            if (!built) return false;
            TextureDesc ad;
            ad.width = compTargetW_;
            ad.height = compTargetH_;
            ad.format = kWorkFormat;
            ad.sampled = true;
            ad.renderTarget = true;
            tex = graph_.create_texture("3d-desfoque", ad);
            FGTexture integratedHdr{};
            // Consume each sample before building the next one. Keeping all K
            // outputs alive until a final pass used >1 GB at 1080p/64 samples.
            // Planos com desfoque: cada sub-quadro leva o plano na matriz do
            // mesmo instante do obturador (a cena copia a lista no build).
            bool planeBlur = false;
            if (planes && currentSnap_) {
                for (const scene3d::ScenePlane& p : *planes) {
                    planeBlur |= p.sourceLayer < currentSnap_->layers.size() && !currentSnap_->layers[p.sourceLayer].blurMatrices.empty();
                }
            }
            const Mat4 clipComp = clip_from_comp(static_cast<f32>(currentSnap_ ? currentSnap_->compWidth : layer.source.width),
                                                 static_cast<f32>(currentSnap_ ? currentSnap_->compHeight : layer.source.height));
            scene3d::SceneRenderer::ExposureShadow exposureShadow;
            if (pluginDepth) {
                // Motion blur has no single depth. Capture geometry at the exact
                // center frame, while colour keeps its original shutter samples.
                FGTexture centerColor;
                const u32 np = scene_particle_draws(group, group, parts);
                if (!scene3d_.build(graph_, arena_, group, compTargetW_, compTargetH_, frameNumber,
                        centerColor, planes, parts, np, pluginDepth)) *pluginDepth = {};
            }
            for (u32 s = 0; s < k; ++s) {
                FGTexture sample, sampleHdr;
                const std::vector<scene3d::ScenePlane>* samplePlanes = planes;
                if (planeBlur) {
                    blurPlanes_.assign(planes->begin(), planes->end());
                    for (scene3d::ScenePlane& p : blurPlanes_) {
                        if (p.sourceLayer >= currentSnap_->layers.size()) continue;
                        const std::vector<Mat4>& bm = currentSnap_->layers[p.sourceLayer].blurMatrices;
                        if (bm.empty()) continue;
                        const usize si = std::min<usize>(bm.size() - 1, static_cast<usize>(s) * bm.size() / k);
                        p.clipFromLayer = clipComp * bm[si];
                        // A PAREDE PERIÓDICA DO MOTION TILE não é desenhada com
                        // `clipFromLayer`: o quad cobre o quadro inteiro e cada
                        // raio é resolvido pela INVERSA (NDC → camada) gravada
                        // no plano. Essa inversa era a do instante do quadro, e
                        // todas as amostras do obturador desenhavam a parede na
                        // MESMA pose — a média saía igual ao quadro sem desfoque
                        // ("com Motion Tile o motion blur não funciona"). Regrava
                        // com a matriz da amostra, o mesmo produto que o desfoque
                        // 2D usa para mover a camada.
                        if (p.periodic.count)
                            (void)motion_tile::periodic_inverse(bm[si], currentSnap_->compWidth,
                                                               currentSnap_->compHeight, p.periodic);
                        const Vec4 c = p.clipFromLayer * Vec4{p.region.x + p.region.z * 0.5f, p.region.y + p.region.w * 0.5f, p.extrusion.count?p.extrusion.params.x*.5f:0.f, 1};
                        p.viewDepth = c.w;
                    }
                    samplePlanes = &blurPlanes_;
                }
                const u32 np = scene_particle_draws(group, group.blurFrames[s], parts);
                if (!scene3d_.build(graph_, arena_, group.blurFrames[s], compTargetW_, compTargetH_, frameNumber, sample, samplePlanes,
                                    parts, np, nullptr, &sampleHdr, {}, &exposureShadow)) {
                    mark_incomplete(__FILE__, __LINE__); continue;
                }
                struct Cap {
                    FGTexture sample; const u32* count; PipelineHandle p; u64 sampler; f32 w; f32 h; bool hdr = false;
                } cap{sample, built, *pAdd, shaders_.sampler(CommonSampler::LinearClamp).id,
                      static_cast<f32>(layer.source.width), static_cast<f32>(layer.source.height)};
                const LoadOp load = *built == 0 ? LoadOp::Clear : LoadOp::Load;
                ++*built;
                auto accumulate = [&](FGTexture target, FGTexture source, bool hdr = false) {
                cap.sample = source;
                cap.hdr = hdr;
                const u32 pass = graph_.add_raster_pass("3d-desfoque", PassStage::Composite, target, load, Vec4{0, 0, 0, 0},
                                                        [cap](PassContext& pc) {
                    pc.cmds.bind_pipeline(cap.p);
                    pc.cmds.bind_texture(0, pc.texture(cap.sample), SamplerHandle{cap.sampler});
                    LayerPush push;
                    push.clipFromLayer = clip_from_comp(cap.w, cap.h);
                    push.region = Vec4{0.0f, 0.0f, cap.w, cap.h};
                    push.uvRect = Vec4{0.0f, 0.0f, 1.0f, 1.0f};
                    push.params = Vec4{1.0f / static_cast<f32>(*cap.count), 0, 0, cap.hdr ? -1.f : 0.f};
                    pc.cmds.push_constants(&push, sizeof(push));
                    pc.cmds.draw(6);
                });
                graph_.read(pass, source);
                };
                accumulate(tex, sample);
                if (sampleHdr.valid()) {
                    if (!integratedHdr.valid()) integratedHdr = graph_.create_texture("3d-exposicao-hdr", ad);
                    accumulate(integratedHdr, sampleHdr, true);
                }
            }
            if (*built == 0) return false;
            if (integratedHdr.valid()) {
                const FGTexture encoded = graph_.create_texture("3d-exposicao-resolve", ad);
                struct Encode { FGTexture src; PipelineHandle pipeline; u64 sampler; f32 w; f32 h; } cap{
                    integratedHdr, *pAdd, shaders_.sampler(CommonSampler::LinearClamp).id,
                    static_cast<f32>(layer.source.width), static_cast<f32>(layer.source.height)};
                const u32 pass = graph_.add_raster_pass("3d-exposicao-resolve", PassStage::Composite, encoded,
                    LoadOp::Clear, Vec4{}, [cap](PassContext& pc) {
                        pc.cmds.bind_pipeline(cap.pipeline);
                        pc.cmds.bind_texture(0, pc.texture(cap.src), SamplerHandle{cap.sampler});
                        LayerPush push;
                        push.clipFromLayer = clip_from_comp(cap.w, cap.h);
                        push.region = Vec4{0,0,cap.w,cap.h}; push.uvRect = Vec4{0,0,1,1};
                        push.params = Vec4{1,0,0,-2};
                        pc.cmds.push_constants(&push, sizeof(push)); pc.cmds.draw(6);
                    });
                graph_.read(pass, integratedHdr);
                integratedHdr = encoded;
            }
            tex = scene3d_.finish_exposure(graph_, group, compTargetW_, compTargetH_, tex, integratedHdr);
            if (!tex.valid()) return false;
        }
        out.texture = tex;
        out.region = Rect{0.0f, 0.0f, static_cast<f32>(layer.source.width), static_cast<f32>(layer.source.height)};
        out.width = compTargetW_;
        out.height = compTargetH_;
        return true;
    }
    const u32 maxTex = std::min<u32>(backend_->capabilities().maxTexture2D, 8192);
    const f32 k = layer.texelScale;
    u32 w = std::max(1u, static_cast<u32>(std::ceil(static_cast<f32>(layer.source.width) * k)));
    u32 h = std::max(1u, static_cast<u32>(std::ceil(static_cast<f32>(layer.source.height) * k)));
    if (w > maxTex || h > maxTex) {
        const f32 r = static_cast<f32>(maxTex) / static_cast<f32>(std::max(w, h));
        w = std::max(1u, static_cast<u32>(static_cast<f32>(w) * r));
        h = std::max(1u, static_cast<u32>(static_cast<f32>(h) * r));
    }
    TextureDesc d;
    d.width = w;
    d.height = h;
    d.format = kWorkFormat;
    d.sampled = true;
    d.renderTarget = true;

    out.region = Rect{0.0f, 0.0f, static_cast<f32>(layer.source.width), static_cast<f32>(layer.source.height)};
    out.width = w;
    out.height = h;

    switch (layer.source.kind) {
        case LayerSource::Kind::Video: {
            const bool shared=layer.source.videoCacheKey && layer.source.frame && !layer.source.frameB
                && !layer.source.historyFrame && !layer.source.channelCount && layer.neighbors.empty();
            const std::array<u64,4> key{layer.source.videoCacheKey,
                layer.source.frame ? layer.source.frame->content_id() : 0,w,h};
            if (shared) {
                const auto cached=effectVideoImages_.find(key);
                if (cached!=effectVideoImages_.end()) { out=cached->second; return true; }
            }
            out.texture = graph_.create_texture("layer-video", d);
            if (!build_video_source(layer, layerIndex, w, h, out.texture, frameNumber)) {
                mark_incomplete(__FILE__, __LINE__);
                videoSourceFailed_ = true;
                return false;
            }
            if (layer.source.frame->hardwareBuffer) framesUsed.push_back(layer.source.frame);

            // RGB NO TEMPO (Fase 7.3 §25): a textura da camada vira a JUNÇÃO
            // de três fontes, uma por canal de cor. Um passe de tela cheia
            // (rgb_merge.frag) lê o mesmo uv nas três — elas cobrem exatamente
            // a mesma área, então não há matriz nenhuma para acertar.
            if (layer.source.channelCount > 0) {
                bool built = true;
                FGTexture chan[LayerSource::kMaxChannelFrames]{};
                for (u32 c = 0; c < layer.source.channelCount && built; ++c) {
                    if (!layer.source.channel[c].frame) { built = false; break; }
                    chan[c] = graph_.create_texture("rgb-no-tempo-canal", d);
                    built = build_video_source(layer, layerIndex, w, h, chan[c], frameNumber,
                                               layer.source.channel[c].frame.get());
                    if (layer.source.channel[c].frame->hardwareBuffer) framesUsed.push_back(layer.source.channel[c].frame);
                }
                if (built && layer.source.channelCount == 3) {
                    const FGTexture merged = graph_.create_texture("rgb-no-tempo", d);
                    EffectBuildContext rctx(graph_, shaders_, arena_, *this, kWorkFormat, maxTex);
                    const u32 pass = rctx.fullscreen_pass(
                        "rgb-no-tempo", PassStage::Decode, merged, ShaderId::effects_rgb_merge_frag,
                        {PassTexture{chan[0], {}, CommonSampler::LinearClamp},
                         PassTexture{chan[1], {}, CommonSampler::LinearClamp},
                         PassTexture{chan[2], {}, CommonSampler::LinearClamp}},
                        nullptr, 0);
                    if (pass != kInvalidIndex) out.texture = merged;
                    else mark_incomplete(__FILE__, __LINE__);
                }
                // Sem os três quadros (decoder atrasado), a camada sai da fonte
                // principal: melhor mostrar o quadro atual do que um buraco.
                // That fallback is presentable, but cannot complete a cached
                // preview or an exact capture/export while GPU uploads retry.
                if (!built || layer.source.channelCount != 3) mark_incomplete(__FILE__, __LINE__);
            }
            // DETECTAR MOVIMENTO: a fonte no instante anterior, na mesma área e
            // densidade; a cadeia de efeitos a leva até o efeito.
            if (layer.source.historyFrame) {
                const FGTexture past = graph_.create_texture("layer-video-anterior", d);
                if (build_video_source(layer, layerIndex, w, h, past, frameNumber, layer.source.historyFrame.get())) {
                    out.history = past;
                    if (layer.source.historyFrame->hardwareBuffer) framesUsed.push_back(layer.source.historyFrame);
                } else mark_incomplete(__FILE__, __LINE__);
            }
            // APRIMORAR: os vizinhos no tempo, na mesma área e densidade; a
            // cadeia de efeitos os leva até o efeito (LayerImage::neighbors).
            for (u32 k = 0; k < layer.neighbors.size() && out.neighbors.count < kMaxTemporalNeighbors; ++k) {
                const FGTexture t = neighbor_video_texture(layer, layerIndex, layer.neighbors[k], k, w, h, frameNumber);
                if (!t.valid()) { mark_incomplete(__FILE__, __LINE__); continue; }
                out.neighbors.texture[out.neighbors.count] = t;
                out.neighbors.offset[out.neighbors.count] = static_cast<i16>(layer.neighbors[k].offset);
                ++out.neighbors.count;
            }
            if (!layer.neighbors.empty()) {
                // Fora da janela: os vizinhos desta camada que não serviram neste
                // quadro nem no anterior saem (memória de ~7 quadros por camada).
                const u64 key = layer.id.pack();
                std::lock_guard<std::mutex> sl(sliceMutex_);
                for (auto it = sliceCache_.begin(); it != sliceCache_.end();) {
                    if ((it->layer == (key ^ kNeighborSliceSalt) || it->layer == (key ^ kCompactNeighborSliceSalt))
                            && it->lastFrame + 1 < frameNumber) {
                        if (it->tex.valid()) backend_->destroy_texture(it->tex);
                        it = sliceCache_.erase(it);
                    } else {
                        ++it;
                    }
                }
            }
            // Quadro seguinte da fonte: mistura, movimento de pixels e/ou
            // desfoque vetorial (os dois últimos pelo optical flow, em cache).
            if (layer.source.frameB) {
                const FGTexture b = graph_.create_texture("layer-video-seguinte", d);
                if (!build_video_source(layer, layerIndex, w, h, b, frameNumber, layer.source.frameB.get())) {
                    mark_incomplete(__FILE__, __LINE__);
                    return true;
                }
                if (layer.source.frameB->hardwareBuffer) framesUsed.push_back(layer.source.frameB);
                EffectBuildContext ctx(graph_, shaders_, arena_, *this, kWorkFormat, maxTex);
                // HYPER MOTION (0.3.2): vetores de bloco 16x16 nos dois sentidos,
                // em cache por par de quadros (a câmera lenta x8 usa o mesmo par
                // em 8 quadros seguidos), e o quadro do meio com oclusão.
                if (layer.source.blendMode == 3 && layer.source.blendT > 0.0f && layer.source.vectorBlur <= 0.0f) {
                    u32 fw = 0, fh = 0;
                    const u32 blockSize = hyper::fx::motion_block_size(ctx);
                    hyper::fx::field_size(w, h, fw, fh, blockSize);
                    TextureDesc fd;
                    fd.width = fw;
                    fd.height = fh;
                    fd.format = kWorkFormat;
                    fd.sampled = true;
                    fd.renderTarget = true;
                    fd.debugName = "hyper-campo-cache";
                    u64 pair = (static_cast<u64>(layer.source.frame->ptsUs) * 1000003ull) ^ static_cast<u64>(layer.source.frameB->ptsUs)
                             ^ (static_cast<u64>(w) << 40) ^ (static_cast<u64>(h) << 52) ^ 0x48595045524d4f54ull;
                    for (const DecodedFrame* source : {layer.source.frame.get(), layer.source.frameB.get()})
                        pair ^= source->content_id() + 0x9e3779b97f4a7c15ull + (pair << 6) + (pair >> 2);
                    pair ^= static_cast<u64>(blockSize) * 0x9e3779b97f4a7c15ull;
                    const u64 cacheLayer = layer.id.pack() ^ 0x4859504552000000ull;
                    FlowCache& fc = flowCache_[cacheLayer];
                    fc.lastFrame = frameNumber;
                    if (fc.width != fw || fc.height != fh) {
                        for (TextureHandle& t : fc.tex) {
                            if (!t.valid()) continue;
                            backend_->destroy_texture(t);
                            heavyStats_.flowCacheBytes -= std::min<u64>(heavyStats_.flowCacheBytes, static_cast<u64>(fc.width) * fc.height * 8);
                        }
                        fc = FlowCache{};
                        fc.width = fw;
                        fc.height = fh;
                        fc.lastFrame = frameNumber;
                    }
                    FGTexture field{};
                    for (u32 i = 0; i < 2 && flowCacheEnabled_; ++i)
                        if (fc.tex[i].valid() && fc.key[i] == pair) field = graph_.import_texture("hyper-campo-cache", fc.tex[i], fd);
                    if (field.valid()) ++heavyStats_.flowCacheHits;
                    if (!field.valid()) {
                        const u32 slot = fc.next;
                        fc.next ^= 1u;
                        if (!fc.tex[slot].valid()) {
                            trim_flow_cache(cacheLayer, static_cast<u64>(fw) * fh * 8);
                            if (auto t = backend_->create_texture(fd); t.ok()) {
                                fc.tex[slot] = *t;
                                heavyStats_.flowCacheBytes += static_cast<u64>(fw) * fh * 8;
                            }
                        }
                        fc.key[slot] = 0;
                        if (fc.tex[slot].valid()) {
                            const FGTexture target = graph_.import_texture("hyper-campo-cache", fc.tex[slot], fd);
                            if (hyper::fx::bidirectional_field(ctx, out.texture, b, w, h, target, PassStage::Decode)) {
                                fc.key[slot] = pair;
                                field = target;
                                ++heavyStats_.flowComputed;
                            }
                        }
                    }
                    const FGTexture moved = field.valid()
                        ? hyper::fx::interpolate(ctx, out.texture, b, field, FGTexture{}, w, h, layer.source.blendT, PassStage::Decode)
                        : FGTexture{};
                    if (moved.valid()) {
                        out.texture = moved;
                        return true;
                    }
                    // Sem campo (passe não compilou, textura não criou): a mistura.
                    mark_incomplete(__FILE__, __LINE__);
                }
                const bool needFlow = (layer.source.blendMode == 2 && layer.source.blendT > 0.0f) || layer.source.vectorBlur != 0.0f;
                const FlowControls& flowCtl = layer.source.flowCtl;
                FGTexture flow{}, neuralFrame{};
                u32 baseW = 0, baseH = 0;
                bool wideSourceGap = false;
                if (needFlow) {
                    const i64 ptsA = layer.source.frame->ptsUs;
                    const i64 ptsB = layer.source.frameB->ptsUs;
                    f32 flowBase = layer.source.flowBase;
                    wideSourceGap = layer.source.blendMode == 2 && layer.source.blendT > 0.0f && flow_has_wide_gap(ptsA, ptsB);
                    if (wideSourceGap && flowBase > 192.0f) {
                        // Long source gaps can move an object beyond the patch
                        // search radius. Estimate on a coarser grid, then warp
                        // the original-resolution images as usual.
                        const i64 gap = std::max(ptsA, ptsB) - std::min(ptsA, ptsB);
                        const f32 scale = std::clamp(33'333.0f / static_cast<f32>(gap), 0.5f, 1.0f);
                        flowBase = std::max(192.0f, flowBase * scale);
                    }
                    u64 pair = (static_cast<u64>(ptsA) * 1000003ull) ^ static_cast<u64>(ptsB)
                             ^ (static_cast<u64>(w) << 40) ^ (static_cast<u64>(h) << 52);
                    // A proxy and its original share timestamps and output
                    // dimensions, but not pixels. Decoder reopen/relink must
                    // never reuse motion estimated from the previous source.
                    // Content IDs also remain stable for cached decoded frames.
                    for (const DecodedFrame* source : {layer.source.frame.get(), layer.source.frameB.get()})
                        pair ^= source->content_id() + 0x9e3779b97f4a7c15ull + (pair << 6) + (pair >> 2);
                    pair ^= static_cast<u64>(std::lround(flowBase)) << 20;
                    // A qualidade muda o fluxo com a mesma base (Boa e Melhor).
                    pair ^= static_cast<u64>(layer.source.flowQuality) * 0xD6E8FEB86659FD93ull;
                    // O preparo da imagem muda os vetores (1.2.0).
                    pair ^= (static_cast<u64>(flowCtl.prep) + (flowCtl.rgba ? 4ull : 0ull)) * 0xA24BAED4963EE407ull;
                    // Trocar o rastreio (sair do Neural e voltar) é um pedido novo: a
                    // rede que falhou tenta já, sem esperar o intervalo.
                    if (neural_) {
                        const auto [seen, first] = neuralTracking_.try_emplace(layer.id.pack(), layer.source.flowQuality);
                        if (!first && seen->second != layer.source.flowQuality) {
                            seen->second = layer.source.flowQuality;
                            neural_->retry_failures();
                        }
                    }
                    // Neural: com o quadro da rede pronto, o fluxo da GPU só
                    // roda se o desfoque vetorial precisar dele.
                    if (layer.source.flowQuality == 3 && layer.source.blendMode == 2 && layer.source.blendT > 0.0f) {
                        const FGTexture moved = graph_.create_texture("layer-video-neural", d);
                        if (neural_interpolate(layer, pair, out.texture, b, moved)) neuralFrame = moved;
                    }
                    if (!neuralFrame.valid() || layer.source.vectorBlur != 0.0f) {
                        flow = video_flow(layer.id.pack(), pair, out.texture, b, w, h, flowBase, baseW, baseH, frameNumber,
                                          layer.source.flowQuality, ptsA, ptsB, flowCtl);
                        if (!flow.valid() && layer.source.vectorBlur != 0.0f) mark_incomplete(__FILE__, __LINE__);
                    }
                }
                // Smooth Motion sem fluxo válido (passe não compilou, textura do
                // cache não criou) cai na mistura: antes a layer ia preta/lixo.
                bool warped = false;
                if (neuralFrame.valid()) {
                    out.texture = neuralFrame;
                    warped = true;
                } else if (layer.source.blendT > 0.0f && layer.source.blendMode == 2 && flow.valid()) {
                    const FGTexture moved = graph_.create_texture("layer-video-movimento", d);
                    FlowControls warpCtl = flowCtl;
                    warpCtl.draft = !heavyQ_.exportFrame && (planPlayback_ || flow_measure_as_playing());
                    if (flow_interpolate(ctx, PassStage::Decode, moved, out.texture, b, flow, baseW, baseH, w, h, layer.source.blendT,
                                         layer.source.flowBias, flow_tuning(layer.source.flowQuality), wideSourceGap, warpCtl)) {
                        out.texture = moved;
                        warped = true;
                    }
                }
                if (!warped && layer.source.blendT > 0.0f && layer.source.blendMode >= 1) {
                    // Mistura: alvo novo que LÊ os dois (vídeo opaco: A·(1−t) + B·t).
                    auto pNormal = shaders_.pipeline(PipelineKey::graphics(
                        ShaderId::composite_layer_vert, ShaderId::composite_layer_frag, kWorkFormat, true, BlendMode::Normal));
                    if (pNormal.ok()) {
                        const FGTexture mix = graph_.create_texture("layer-video-mistura", d);
                        struct Cap { PipelineHandle p; FGTexture a; FGTexture b; u64 sampler; f32 w; f32 h; f32 t; }
                            cap{*pNormal, out.texture, b, shaders_.sampler(CommonSampler::LinearClamp).id, static_cast<f32>(w),
                                static_cast<f32>(h), layer.source.blendT};
                        const u32 pass = graph_.add_raster_pass("mistura-de-quadros", PassStage::Decode, mix, LoadOp::Clear,
                                                                Vec4{0, 0, 0, 0}, [cap](PassContext& pc) {
                            pc.cmds.bind_pipeline(cap.p);
                            LayerPush push;
                            push.clipFromLayer = clip_from_comp(cap.w, cap.h);
                            push.region = Vec4{0.0f, 0.0f, cap.w, cap.h};
                            push.uvRect = Vec4{0.0f, 0.0f, 1.0f, 1.0f};
                            pc.cmds.bind_texture(0, pc.texture(cap.a), SamplerHandle{cap.sampler});
                            push.params = Vec4{1.0f, 0, 0, 0};
                            pc.cmds.push_constants(&push, sizeof(push));
                            pc.cmds.draw(6);
                            pc.cmds.bind_texture(0, pc.texture(cap.b), SamplerHandle{cap.sampler});
                            push.params = Vec4{cap.t, 0, 0, 0};
                            pc.cmds.push_constants(&push, sizeof(push));
                            pc.cmds.draw(6);
                        });
                        graph_.read(pass, out.texture);
                        graph_.read(pass, b);
                        out.texture = mix;
                    }
                }
                // Rastrear › Quadro anterior: o par é anterior → atual e o quadro mostrado é o B.
                if (flowCtl.backward && !warped && layer.source.blendT <= 0.0f) out.texture = b;
                if (layer.source.vectorBlur != 0.0f && flow.valid()) {
                    // Borrão ao longo do vetor de cada pixel, obturador centrado no quadro.
                    const FGTexture blurred = graph_.create_texture("layer-video-desfoque-vetorial", d);
                    // Export uses 64 samples; preview follows its adaptive budget.
                    if (flow_vector_blur(ctx, PassStage::Decode, blurred, out.texture, flow, baseW, baseH, layer.source.vectorBlur,
                                         heavyQ_.flowBlurSamples, warped ? layer.source.blendT : 0.0f, flowCtl.reach,
                                         flowCtl.backward && !warped, flow_half_blur(heavyQ_.exportFrame, planPlayback_)))
                        out.texture = blurred;
                    else mark_incomplete(__FILE__, __LINE__); // Retain valid preview pixels; export retries the requested blur.
                }
            }
            if (shared) effectVideoImages_[key]=out;
            return true;
        }
        case LayerSource::Kind::Text: {
            // Glifos instanciados no atlas SDF, na densidade da layer na tela.
            if (!glyphFrameBuf_.valid() || !glyphAtlas_.valid() || layer.source.glyphCount == 0 || !currentSnap_) return false;
            bool canCrop = !hasEffects;
            if (hasEffects && layerIndex < currentSnap_->plans.size()) {
                const auto& evals = currentSnap_->plans[layerIndex].evals;
                canCrop = !evals.empty() && evals.front().effect &&
                    evals.front().effect->type_id() == effect_type_id(effect_keys::kMotionTile);
            }
            if (boundedTextSurfaceEnabled_ && canCrop) {
                // Animator padding is a virtual canvas, not occupied pixels.
                // Bound ALL shutter instants on the original raster grid, so
                // every sample has the same reusable physical descriptor.
                const Rect canvas = out.region;
                const f32 kx = out.texel_scale_x(), ky = out.texel_scale_y();
                f32 x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
                bool finite = kx > 0.f && ky > 0.f;
                const usize begin = layer.source.glyphFirst;
                const usize count = static_cast<usize>(layer.source.glyphCount) * std::max(1u, layer.source.glyphSets);
                if (begin > currentSnap_->glyphs.size() || count > currentSnap_->glyphs.size() - begin) finite = false;
                if (finite) for (usize n = begin; n < begin + count; ++n) {
                    const GlyphInstance& glyph = currentSnap_->glyphs[n];
                    const f32 margin = glyph.uv.x >= 0.f ? std::max(0.f, glyph.extra.x * 1.5f) : 0.f;
                    for (const f32 gy : {glyph.rect.y - margin, glyph.rect.w + margin})
                        for (const f32 gx : {glyph.rect.x - margin, glyph.rect.z + margin}) {
                            const Vec4 q = glyph.xform * Vec4{gx, gy, 0, 1};
                            const f32 f = layer.source.textPersp.z;
                            const f32 hw = f > 0.f ? std::max(.05f, (f + q.z) / f) : 1.f;
                            const f32 px = layer.source.textPersp.x + (q.x - layer.source.textPersp.x) / hw;
                            const f32 py = layer.source.textPersp.y + (q.y - layer.source.textPersp.y) / hw;
                            if (!std::isfinite(px) || !std::isfinite(py)) { finite = false; continue; }
                            x0 = std::min(x0, px); y0 = std::min(y0, py);
                            x1 = std::max(x1, px); y1 = std::max(y1, py);
                        }
                }
                if (finite && x1 >= x0 && y1 >= y0) {
                    // Two transparent texels retain bilinear sampling at the
                    // crop edges. Outside the crop still samples transparent.
                    const u32 left = static_cast<u32>(std::clamp(std::floor(x0 * kx) - 2.f, 0.f, static_cast<f32>(w - 1)));
                    const u32 top = static_cast<u32>(std::clamp(std::floor(y0 * ky) - 2.f, 0.f, static_cast<f32>(h - 1)));
                    u32 right = static_cast<u32>(std::clamp(std::ceil(x1 * kx) + 2.f, static_cast<f32>(left + 1), static_cast<f32>(w)));
                    u32 bottom = static_cast<u32>(std::clamp(std::ceil(y1 * ky) + 2.f, static_cast<f32>(top + 1), static_cast<f32>(h)));
                    // Multiplos de 16 (como MotionBlurBounds): texto animado
                    // reutiliza o alvo do pool em vez de alocar um por quadro.
                    right = std::min(w, left + ((right - left + 15u) / 16u) * 16u);
                    bottom = std::min(h, top + ((bottom - top + 15u) / 16u) * 16u);
                    if (right - left < w || bottom - top < h) {
                        d.width = right - left; d.height = bottom - top;
                        out.virtualSourceRegion = canvas;
                        out.region = Rect{left / kx, top / ky, d.width / kx, d.height / ky};
                        out.width = d.width; out.height = d.height;
                    }
                }
            }
            auto pipe = shaders_.pipeline(PipelineKey::graphics(ShaderId::text_glyph_vert, ShaderId::text_glyph_frag, kWorkFormat, true,
                                                                BlendMode::Normal));
            if (!pipe.ok()) return false;
            const u32 sets = glyphSet == kInvalidIndex ? std::max(1u, layer.source.glyphSets) : 1u;
            struct Cap { PipelineHandle p; TextureHandle atlas; u64 sampler; BufferHandle buf; Mat4 clip; Vec4 params; u32 count;
                         TextureHandle fill; u64 fillSampler; };
            const Mat4 clip = clip_from_comp(out.region.w, out.region.h)
                * Mat4::translation(Vec3{-out.region.x, -out.region.y, 0});
            const Vec4 persp = layer.source.textPersp;
            // 0.5.2: a imagem do preenchimento com textura (repete além da borda).
            const bool hasFillImage = layer.source.textFillImage.valid();
            // v72, mistura entre caracteres (Inter-Character Blending do AE): cada
            // glifo num alvo próprio, misturado sobre os anteriores com blend.frag
            // (ping-pong, o fundo lido como textura). Só quando o modo não é Normal
            // e o texto cabe no limite de passes; senão o desenho único de sempre.
            constexpr u32 kMaxBlendedGlyphs = 256;
            const u32 blendFrom = std::min(layer.source.glyphBlendFrom, layer.source.glyphCount);
            PipelineHandle glyphBlendP{};
            if (layer.source.glyphBlend != 0 && layer.source.glyphCount - blendFrom > 1
                && layer.source.glyphCount - blendFrom <= kMaxBlendedGlyphs) {
                auto b = shaders_.pipeline(PipelineKey::graphics(ShaderId::composite_layer_vert, ShaderId::composite_blend_frag, kWorkFormat));
                if (b.ok()) glyphBlendP = *b;
                else mark_incomplete(__FILE__, __LINE__);   // pipeline compilando: este quadro sai no Normal
            }
            auto drawRange = [&](FGTexture target, u32 set, u32 first, u32 count) {
                Cap cap{*pipe, glyphAtlas_, shaders_.sampler(CommonSampler::LinearClamp).id, glyphFrameBuf_, clip,
                        Vec4{static_cast<f32>(currentSnap_->glyphBase + layer.source.glyphFirst + set * layer.source.glyphCount + first), persp.x, persp.y, persp.z},
                        count, hasFillImage ? layer.source.textFillImage : glyphAtlas_,
                        shaders_.sampler(hasFillImage ? CommonSampler::LinearRepeat : CommonSampler::LinearClamp).id};
                graph_.add_raster_pass("texto", PassStage::Decode, target, LoadOp::Clear, Vec4{0, 0, 0, 0}, [cap](PassContext& pc) {
                    pc.cmds.bind_pipeline(cap.p);
                    pc.cmds.bind_texture(0, cap.atlas, SamplerHandle{cap.sampler});
                    pc.cmds.bind_texture(1, cap.fill, SamplerHandle{cap.fillSampler});
                    pc.cmds.bind_storage_buffer(cap.buf);
                    struct { Mat4 m; Vec4 params; } push{cap.clip, cap.params};
                    pc.cmds.push_constants(&push, sizeof(push));
                    pc.cmds.draw(6, cap.count);
                });
            };
            auto drawSet = [&](FGTexture target, u32 set) {
                const u32 count = layer.source.glyphCount;
                if (!glyphBlendP.valid()) { drawRange(target, set, 0, count); return; }
                // Fundo, sombra e o primeiro glifo: "sobre" o transparente sai igual em todo modo.
                FGTexture acc = graph_.create_texture("texto-mistura", d);
                drawRange(acc, set, 0, blendFrom + 1);
                struct BlendCap { PipelineHandle p; FGTexture glyph, below; u64 sampler; Mat4 clip; Vec4 region; Vec4 params; };
                for (u32 g = blendFrom + 1; g < count; ++g) {
                    const FGTexture glyph = graph_.create_texture("texto-letra", d);
                    drawRange(glyph, set, g, 1);
                    const FGTexture next = g + 1 == count ? target : graph_.create_texture("texto-mistura", d);
                    // Dissolver: uma semente por letra (o mesmo sorteio em todo quadro).
                    const BlendCap bc{glyphBlendP, glyph, acc, shaders_.sampler(CommonSampler::NearestClamp).id, clip,
                                      Vec4{out.region.x, out.region.y, out.region.w, out.region.h},
                                      Vec4{1.0f, static_cast<f32>(layer.source.glyphBlend), static_cast<f32>((g * 2654435761u) >> 12), 0.0f}};
                    const u32 pass = graph_.add_raster_pass("texto-mistura-letra", PassStage::Decode, next, LoadOp::Clear, Vec4{0, 0, 0, 0},
                                                            [bc](PassContext& pc) {
                        pc.cmds.bind_pipeline(bc.p);
                        LayerPush push;
                        push.clipFromLayer = bc.clip;
                        push.region = bc.region;
                        push.uvRect = Vec4{0.0f, 0.0f, 1.0f, 1.0f};
                        push.params = bc.params;
                        pc.cmds.bind_texture(0, pc.texture(bc.glyph), SamplerHandle{bc.sampler});
                        pc.cmds.bind_texture(1, pc.texture(bc.below), SamplerHandle{bc.sampler});
                        pc.cmds.push_constants(&push, sizeof(push));
                        pc.cmds.draw(6);
                    });
                    graph_.read(pass, glyph);
                    graph_.read(pass, acc);
                    acc = next;
                }
            };
            if (sets == 1) {
                out.texture = graph_.create_texture("layer-texto", d);
                drawSet(out.texture, glyphSet == kInvalidIndex ? 0 : glyphSet);
                return true;
            }
            // Keep one full-opacity sample and the accumulator live; average
            // only after compositing all overlapping glyphs in each instant.
            auto pAdd = shaders_.pipeline(PipelineKey::graphics(
                ShaderId::composite_layer_vert, ShaderId::composite_layer_frag, kWorkFormat, true, BlendMode::Add));
            if (!pAdd.ok()) return false;
            out.texture = graph_.create_texture("layer-texto", d);
            for (u32 si = 0; si < sets; ++si) {
                const FGTexture sample = graph_.create_texture("texto-instante", d);
                drawSet(sample, si);
                struct Acc { FGTexture sample; PipelineHandle p; u64 sampler; f32 w; f32 h; f32 weight; } acc{sample, *pAdd,
                    shaders_.sampler(CommonSampler::LinearClamp).id, static_cast<f32>(layer.source.width), static_cast<f32>(layer.source.height), 1.f / sets};
                const u32 pass = graph_.add_raster_pass("texto-desfoque", PassStage::Decode, out.texture,
                    si == 0 ? LoadOp::Clear : LoadOp::Load, Vec4{0, 0, 0, 0}, [acc](PassContext& pc) {
                    pc.cmds.bind_pipeline(acc.p);
                    pc.cmds.bind_texture(0, pc.texture(acc.sample), SamplerHandle{acc.sampler});
                    LayerPush push;
                    push.clipFromLayer = clip_from_comp(acc.w, acc.h);
                    push.region = Vec4{0.0f, 0.0f, acc.w, acc.h};
                    push.uvRect = Vec4{0.0f, 0.0f, 1.0f, 1.0f};
                    push.params = Vec4{acc.weight, 0, 0, 0};
                    pc.cmds.push_constants(&push, sizeof(push));
                    pc.cmds.draw(6);
                });
                graph_.read(pass, sample);
            }
            return true;
        }
        case LayerSource::Kind::Image: {
            if (layer.source.rigCount > 0) {
                // Rig 2D: a imagem linear no tamanho dela (o mesmo caminho,
                // com o cache de densidade) e depois a malha deformada, que
                // amostra a imagem, na textura da caixa da pose.
                if (!vecFrameBuf_.valid() || !currentSnap_) return false;
                auto pipe = shaders_.pipeline(PipelineKey::graphics(ShaderId::rig_mesh_vert, ShaderId::rig_mesh_frag, kWorkFormat, true,
                                                                    BlendMode::Normal));
                if (!pipe.ok()) return false;
                RenderLayer flat = layer;
                flat.source.rigCount = 0;
                flat.source.width = layer.source.rigImageW;
                flat.source.height = layer.source.rigImageH;
                LayerImage img;
                if (!build_source(flat, layerIndex, hasEffects, img, framesUsed, frameNumber) || !img.texture.valid()) return false;
                out.texture = graph_.create_texture("layer-rig", d);
                struct Cap { PipelineHandle p; BufferHandle buf; FGTexture src; u64 sampler; Mat4 clip; Vec4 params; u32 count; } cap{
                    *pipe, vecFrameBuf_, img.texture, shaders_.sampler(CommonSampler::LinearClamp).id,
                    clip_from_comp(static_cast<f32>(layer.source.width), static_cast<f32>(layer.source.height)),
                    Vec4{static_cast<f32>(currentSnap_->vecBase + layer.source.rigFirst), 0, 0, 0}, layer.source.rigCount};
                const u32 pass = graph_.add_raster_pass("rig", PassStage::Decode, out.texture, LoadOp::Clear, Vec4{0, 0, 0, 0},
                                                        [cap](PassContext& pc) {
                    pc.cmds.bind_pipeline(cap.p);
                    pc.cmds.bind_storage_buffer(cap.buf);
                    pc.cmds.bind_texture(0, pc.texture(cap.src), SamplerHandle{cap.sampler});
                    struct { Mat4 m; Vec4 params; } push{cap.clip, cap.params};
                    pc.cmds.push_constants(&push, sizeof(push));
                    pc.cmds.draw(cap.count);
                });
                graph_.read(pass, img.texture);
                return true;
            }
            auto it = images_.find(layer.source.image.pack());
            if (it == images_.end()) return false;
            // A imagem não muda: a versão linear nesta densidade, se já existe,
            // é importada pronta — nenhum passe (mesmos pixels: o mesmo passe
            // de conversão, só que feito uma vez).
            ImageTexture& img = it->second;
            TextureDesc ld = d;
            ld.debugName = "imagem-linear";
            ImageTexture::Linear* lin = nullptr;
            for (ImageTexture::Linear& L : img.linear) {
                if (L.tex.valid() && L.w == w && L.h == h) lin = &L;
            }
            if (lin) {
                lin->lastFrame = frameNumber;
                if (lin->fgFrame == frameNumber) {   // outra camada da mesma imagem, neste quadro
                    out.texture = lin->fg;
                    ++imageLinearHits_;
                    return true;
                }
                out.texture = graph_.import_texture("layer-imagem", lin->tex, ld);
                lin->fg = out.texture;
                lin->fgFrame = frameNumber;
                ++imageLinearHits_;
                return out.texture.valid();
            }
            // Tamanho novo: ocupa o slot vazio ou o menos usado (a textura
            // velha sai depois da GPU terminar com ela).
            ImageTexture::Linear* slot = &img.linear[0];
            for (ImageTexture::Linear& L : img.linear) {
                if (!L.tex.valid()) { slot = &L; break; }
                if (L.lastFrame < slot->lastFrame) slot = &L;
            }
            // Terceiro tamanho da mesma foto no quadro: os dois guardados já estão
            // no grafo, e destruir um apagava a camada que o usa. Este sai numa
            // textura só do quadro.
            const bool keep = !slot->tex.valid() || slot->lastFrame != frameNumber;
            if (keep) {
                if (slot->tex.valid()) backend_->destroy_texture(slot->tex);
                *slot = ImageTexture::Linear{};
                auto t = backend_->create_texture(ld);
                if (!t.ok()) return false;
                slot->tex = *t;
                slot->w = w;
                slot->h = h;
                slot->lastFrame = frameNumber;
                out.texture = graph_.import_texture("layer-imagem", slot->tex, ld);
            } else {
                out.texture = graph_.create_texture("layer-imagem", ld);
            }
            EffectBuildContext ctx(graph_, shaders_, arena_, *this, kWorkFormat, maxTex);
            // 0.3.0 (PNG do Ibis Paint "esticado e com linhas"): o tamanho do
            // texel vai junto. Com ele o shader filtra a cor JÁ pré-multiplicada
            // (a cor guardada nos pixels transparentes não vaza para as bordas)
            // e, reduzindo 2× ou mais, usa as quatro amostras da sequência — um
            // toque só serrilhava o traço fino de um canvas grande.
            const f32 iw = static_cast<f32>(std::max(1u, img.width >> img.level)), ih = static_cast<f32>(std::max(1u, img.height >> img.level));
            const bool shrink = iw / static_cast<f32>(std::max(1u, w)) >= 2.0f || ih / static_cast<f32>(std::max(1u, h)) >= 2.0f;
            const Vec4 flags[2]{Vec4{0.0f, 0.0f, 0.0f, shrink ? 1.0f : 0.0f},
                                Vec4{1.0f / iw, 1.0f / ih, 1.0f / static_cast<f32>(std::max(1u, w)), 1.0f / static_cast<f32>(std::max(1u, h))}};
            const u32 pass = ctx.fullscreen_pass("imagem", PassStage::Decode, out.texture, ShaderId::video_rgba_to_linear_frag,
                                                 {PassTexture{{}, img.texture, CommonSampler::LinearClamp}},
                                                 &flags, sizeof(flags));
            if (pass == kInvalidIndex) {
                // Pipeline ainda compilando: o slot não fica "pronto" sem conteúdo.
                if (keep) {
                    backend_->destroy_texture(slot->tex);
                    *slot = ImageTexture::Linear{};
                }
                return false;
            }
            ++imageLinearBuilds_;
            if (!keep) return true;
            // Escreve uma textura que sobrevive ao quadro: o passe nunca é
            // podado (senão o próximo quadro importaria lixo).
            graph_.mark_side_effect(pass);
            slot->builtFrame = frameNumber;
            slot->fg = out.texture;
            slot->fgFrame = frameNumber;
            return true;
        }
        case LayerSource::Kind::Solid: {
            // Sólido: um clear, sem shader. Sem efeitos, 1x1 basta — a
            // composição estica. Com efeitos (blur, glow), a textura precisa da
            // densidade da layer: um blur sobre 1 texel não tem vizinhança.
            if (!hasEffects) {
                d.width = d.height = 1;
                out.width = out.height = 1;
            }
            out.texture = graph_.create_texture("layer-solida", d);
            graph_.add_raster_pass("solido", PassStage::Decode, out.texture, LoadOp::Clear, layer.source.solid,
                                   [](PassContext&) {});
            return true;
        }
        case LayerSource::Kind::Shape: {
            out.texture = graph_.create_texture("layer-forma", d);
            EffectBuildContext ctx(graph_, shaders_, arena_, *this, kWorkFormat, maxTex);
            // Mesma ordem do bloco `Params` de shaders/shape/shape.frag.
            struct ShapeBlock {
                Vec4 size, shape, fill, stroke, extra, more, blob;
                // Omega aparência (P1-4): degradê do preenchimento.
                Vec4 grad0, grad1, gradPoints, gradInfo;
            } block{};
            const f32 lw = static_cast<f32>(layer.source.width), lh = static_cast<f32>(layer.source.height);
            block.size = Vec4{lw, lh, lw / static_cast<f32>(w), static_cast<f32>(layer.source.shapeType)};
            block.shape = layer.source.shapeParams;
            block.fill = layer.source.shapeFill;
            block.stroke = layer.source.shapeStroke;
            block.extra = Vec4{layer.source.shapeStrokeWidth, layer.source.shapeExtra.y, layer.source.shapeExtra.z, layer.source.shapeExtra.w};
            block.more = layer.source.shapeMore;
            block.blob = layer.source.shapeBlob;
            block.grad0 = layer.source.shapeGrad0;
            block.grad1 = layer.source.shapeGrad1;
            block.gradPoints = layer.source.shapeGradPoints;
            block.gradInfo = layer.source.shapeGradInfo;
            return ctx.fullscreen_pass("forma", PassStage::Decode, out.texture, ShaderId::shape_shape_frag, {},
                                       &block, sizeof(block)) != kInvalidIndex;
        }
        case LayerSource::Kind::Vector: {
            // Triângulos da CPU com a distância até a borda: AA exato no shader.
            if (!vecFrameBuf_.valid() || layer.source.vecCount == 0 || !currentSnap_) return false;
            auto pipe = shaders_.pipeline(PipelineKey::graphics(ShaderId::vector_path_vert, ShaderId::vector_path_frag, kWorkFormat, true,
                                                                BlendMode::Normal));
            if (!pipe.ok()) return false;
            out.texture = graph_.create_texture("layer-vetor", d);
            struct Cap { PipelineHandle p; BufferHandle buf; Mat4 clip; Vec4 params; u32 count; } cap{
                *pipe, vecFrameBuf_, clip_from_comp(static_cast<f32>(layer.source.width), static_cast<f32>(layer.source.height)),
                Vec4{static_cast<f32>(currentSnap_->vecBase + layer.source.vecFirst), static_cast<f32>(currentSnap_->vecBase + layer.source.paintFirst), 0, 0},
                layer.source.vecCount};
            graph_.add_raster_pass("vetor", PassStage::Decode, out.texture, LoadOp::Clear, Vec4{0, 0, 0, 0}, [cap](PassContext& pc) {
                pc.cmds.bind_pipeline(cap.p);
                pc.cmds.bind_storage_buffer(cap.buf);
                struct { Mat4 m; Vec4 params; } push{cap.clip, cap.params};
                pc.cmds.push_constants(&push, sizeof(push));
                pc.cmds.draw(cap.count);
            });
            return true;
        }
        case LayerSource::Kind::Particles: {
            out.texture = graph_.create_texture("layer-particulas", d);
            // Desfoque (8.2): K subamostras de tempo somadas com peso 1/K.
            const u32 nsub = layer.particle.flags ? std::max<u32>(1u, static_cast<u32>(layer.particle.subs.size())) : 1u;
            if (layer.particle.flags && !particleFrameBuf_.valid()) return false;
            // 8.2: dados extras da camada (binding AUREA_DATA) — ver particle_extras_bind.
            const ParticleExtrasBind px = particle_extras_bind(layer.source, frameNumber);
            PipelineKey pkey = PipelineKey::graphics(
                ShaderId::particles_particles_vert, ShaderId::particles_particles_frag, kWorkFormat, true,
                layer.source.particleAdditive || nsub > 1 ? BlendMode::Add : BlendMode::Normal);
            // Partícula de MALHA: profundidade de verdade entre as malhas (teste
            // e escrita, Z reverso, limpa em 0) num alvo próprio. Com desfoque
            // (subamostras somadas no mesmo passe) a profundidade de uma
            // subamostra taparia a seguinte: aí vale só a soma, sem depth.
            const bool meshDepth = px.mesh && nsub == 1;
            if (meshDepth) {
                pkey.hasDepth = true;
                pkey.depthTest = true;
                pkey.depthWrite = true;
                pkey.depthCompare = CompareOp::GreaterOrEqual;
                pkey.depthFormat = SurfaceFormat::Depth32F;
                pkey.cull = CullMode::None;
            }
            auto pipe = shaders_.pipeline(pkey);
            if (!pipe.ok()) return false;
            if (!particleQuad_.valid()) {
                BufferDesc bd;
                bd.bytes = 6 * sizeof(u16);
                bd.usage = BufferUsage::Index | BufferUsage::TransferDst;
                bd.access = MemoryAccess::GpuOnly;
                bd.debugName = "particulas-quad";
                auto b = backend_->create_buffer(bd);
                if (!b.ok()) return false;
                const u16 idx[6] = {0, 1, 2, 1, 3, 2};
                if (!backend_->write_buffer(*b, 0, idx, sizeof(idx)).ok()) {
                    backend_->destroy_buffer(*b);
                    return false;
                }
                particleQuad_ = *b;
            }
            // O push constant leva a matriz e os slots; os PARAMETROS vao
            // como uniformes (20 vec4 = 320 B, acima do limite garantido de
            // push constant que e 128 B).
            // Push de 112 B (ParticleScene.hpp): sem bits de modo = o 2D de sempre.
            ParticlePush* pushes = arena_.alloc_array<ParticlePush>(nsub);
            if (!pushes) return false;
            for (u32 s = 0; s < nsub; ++s) pushes[s] = particle_push(layer, s, 1.0f / static_cast<f32>(nsub));
            struct Cap {
                PipelineHandle p; ParticlePush* clip; Vec4 params[LayerSource::kParticleBlocks];
                u32 slots; BufferHandle quad; u32 subs; BufferHandle history;
                u32 meshVerts; BufferHandle extras; TextureHandle tex; u64 sampler;   // 8.2 extras
            } cap{*pipe, pushes, {}, layer.source.particleSlots, particleQuad_, nsub,
                  layer.particle.flags ? particleFrameBuf_ : BufferHandle{},
                  px.mesh ? px.meshVertices : 0u, px.buffer, px.texture, shaders_.sampler(CommonSampler::LinearClamp).id};
            for (u32 i = 0; i < LayerSource::kParticleBlocks; ++i) cap.params[i] = layer.source.particleBlock[i];
            particle_extras_params(px, cap.params);
            heavyStats_.lastParticleSlots += layer.source.particleSlots;
            ++heavyStats_.lastParticleLayers;
            auto draw = [cap](PassContext& pc) {
                pc.cmds.bind_pipeline(cap.p);
                pc.cmds.set_uniforms(cap.params, sizeof(cap.params));
                if (cap.history.valid()) pc.cmds.bind_storage_buffer_at(1, cap.history);
                // O binding do storage buffer sobrevive entre passes: liga sempre
                // (inválido = o nulo do backend; o shader não lê sem extras.z).
                pc.cmds.bind_storage_buffer(cap.extras);
                if (cap.tex.valid()) pc.cmds.bind_texture(0, cap.tex, SamplerHandle{cap.sampler});
                if (!cap.meshVerts) pc.cmds.bind_index_buffer(cap.quad, 0, IndexType::U16);
                for (u32 s = 0; s < cap.subs; ++s) {
                    pc.cmds.push_constants(&cap.clip[s], sizeof(ParticlePush));
                    // Malha instanciada: gl_VertexIndex = vértice da malha,
                    // instância = partícula (a mesma conta do quad).
                    if (cap.meshVerts) pc.cmds.draw(cap.meshVerts, cap.slots, 0);
                    else pc.cmds.draw_indexed(6, cap.slots, 0, 0, 0);
                }
            };
            if (meshDepth) {
                TextureDesc dd = d;
                dd.format = SurfaceFormat::Depth32F;
                dd.sampled = false;
                dd.debugName = "particulas-profundidade";
                const FGTexture depth = graph_.create_texture("particulas-profundidade", dd);
                graph_.add_raster_pass_depth("particulas", PassStage::Decode, out.texture, LoadOp::Clear, Vec4{0, 0, 0, 0},
                                             depth, LoadOp::Clear, false, 0.0f, draw);
            } else {
                graph_.add_raster_pass("particulas", PassStage::Decode, out.texture, LoadOp::Clear, Vec4{0, 0, 0, 0}, draw);
            }
            return true;
        }
        case LayerSource::Kind::None: break;
    }
    return false;
}

// =============================================================================
// Aurea Particular 8.2 — dados extras (render/ParticleExtras)
// =============================================================================
void Renderer::prepare_particle_extras(const Composition& comp, const Layer& layer, const ParticleData& pd,
                                       FrameIndex time, const ImagePixels* (*imageLookup)(void*, AssetId),
                                       void* imageCtx, u64 frameNumber, LayerId rid, LayerSource& src) noexcept {
    src.particleExtras.reset();
    // Só liga com algum recurso do 8.2 em uso: sem ele o shader nem lê o
    // buffer e o quadro é exatamente o de antes (projeto antigo não muda).
    const bool sourced = pd.emitterSource != 0 && pd.emitterType >= static_cast<u32>(ParticleEmitter::Layer)
                      && pd.emitterType <= static_cast<u32>(ParticleEmitter::Mesh);
    const bool texture = pd.particleType == static_cast<u32>(ParticleShape::Texture) && pd.textureAsset != 0;
    const bool mesh = pd.particleType == static_cast<u32>(ParticleShape::Money)
                   || (pd.particleType == static_cast<u32>(ParticleShape::Mesh) && pd.meshSource != 0);
    const bool look = pd.colorStopCount > 0 || pd.sizeCurveCount > 0 || pd.opacityCurveCount > 0
                   || pd.sizeRandom > 0.0f || pd.opacityRandom > 0.0f || pd.colorRandom > 0.0f
                   || pd.auxProbability < 1.0f || pd.trailWidth != 1.0f || pd.trailOpacity < 1.0f
                   || pd.collision >= static_cast<u32>(ParticleCollision::Sphere);
    if (!sourced && !texture && !mesh && !look) return;
    auto fd = std::make_shared<particles::FrameData>();
    particles::BuildContext ctx;
    ctx.comp = &comp;
    ctx.time = time;
    ctx.imageLookup = imageLookup;
    ctx.imageCtx = imageCtx;
    ctx.waitImages = planWaitImages_;
    ctx.imagesPending = &imagesPending_;
    ctx.modelLookup = modelLookup_;
    ctx.modelCtx = modelCtx_;
    ctx.frameNumber = frameNumber;
    particles::build_frame(ctx, layer, pd, particleStatics_, *fd);
    fd->layerKey = rid.pack();
    // Imagem da partícula: a MESMA RGBA8 (sRGB, alfa reto) das camadas de
    // imagem, no mesmo mapa — uma imagem usada como camada e como partícula
    // sobe uma vez só. O shader converte para linear na hora de amostrar.
    if (fd->texture.valid() && backend_) {
        const ImagePixels* px = imageLookup ? imageLookup(imageCtx, fd->texture) : nullptr;
        if (px && ensure_image_texture(fd->texture.pack(), px, px->width, px->height, 4.0f, frameNumber,
                                       "imagem-particula") == ImageUpload::Pending)
            ++imagesPending_;   // volta quando a foto chegar do arquivo
    }
    heavyStats_.particleExtraCpuBytes = particleStatics_.resident_bytes();
    src.particleExtras = std::move(fd);
}

void Renderer::particle_extras_params(const ParticleExtrasBind& b, Vec4* params) noexcept {
    // extras (bloco 19): slots do fluxo (já), 1º vec4 do cabeçalho, dados prontos, passe de malha.
    params[19].y = static_cast<f32>(b.headerBase);
    params[19].z = b.on ? 1.0f : 0.0f;
    params[19].w = b.mesh ? 1.0f : 0.0f;
}

Renderer::ParticleExtrasBind Renderer::particle_extras_bind(const LayerSource& src, u64 frameNumber) noexcept {
    ParticleExtrasBind b;
    if (!src.particleExtras || !backend_) return b;
    const particles::FrameData& fd = *src.particleExtras;
    b.buffer = particleExtraBufs_.upload(*backend_, fd, frameNumber, b.headerBase);
    if (!b.buffer.valid()) return b;   // sem buffer: o caminho de antes (nunca lixo)
    b.on = true;
    if (fd.texture.valid()) {
        auto it = images_.find(fd.texture.pack());
        if (it != images_.end()) {
            b.texture = it->second.texture;
            it->second.lastFrame = frameNumber_;   // o relógio das imagens é o do prepare
        }
    }
    b.mesh = fd.meshMode && fd.meshVertices >= 3;
    b.meshVertices = fd.meshVertices;
    ++heavyStats_.lastParticleExtraLayers;
    heavyStats_.particleExtraGpuBytes = particleExtraBufs_.resident_bytes();
    return b;
}

void Renderer::upload_masks(FrameSnapshot& snap) noexcept {
    // Blocos de todas as pré-composições num buffer só do quadro (como os glifos).
    usize total = 0;
    std::vector<FrameSnapshot*>& all = snapAll_;       // listas do renderer: sem alocar por quadro
    std::vector<FrameSnapshot*>& stack = snapStack_;
    all.clear();
    stack.assign(1, &snap);
    while (!stack.empty()) {
        FrameSnapshot* s = stack.back();
        stack.pop_back();
        s->maskBase = static_cast<u32>(total);
        total += s->maskData.size();
        all.push_back(s);
        for (auto& c : s->nested) if (c) stack.push_back(c.get());
    }
    maskFrameBuf_ = BufferHandle{};
    if (total == 0) return;
    const u32 slot = maskSlot_++ % kGlyphRing;
    const usize bytes = total * sizeof(Vec4);
    if (maskCap_[slot] < bytes) {
        if (maskBuf_[slot].valid()) backend_->destroy_buffer(maskBuf_[slot]);
        BufferDesc bd;
        bd.bytes = std::max<usize>(bytes * 2, 1024 * sizeof(Vec4));
        bd.usage = BufferUsage::Storage;
        bd.access = MemoryAccess::Upload;
        bd.debugName = "mascaras";
        auto b = backend_->create_buffer(bd);
        maskBuf_[slot] = b.ok() ? *b : BufferHandle{};
        maskCap_[slot] = b.ok() ? bd.bytes : 0;
    }
    void* ptr = nullptr;
    if (!maskBuf_[slot].valid() || !backend_->map_buffer(maskBuf_[slot], ptr).ok() || !ptr) { mark_incomplete_memory(__FILE__, __LINE__); return; }
    auto* dst = static_cast<Vec4*>(ptr);
    for (FrameSnapshot* s : all) std::copy(s->maskData.begin(), s->maskData.end(), dst + s->maskBase);
    backend_->unmap_buffer(maskBuf_[slot]);
    maskFrameBuf_ = maskBuf_[slot];
}

void Renderer::apply_masks(const RenderLayer& layer, LayerImage& img, u64 frameNumber) noexcept {
    if (layer.maskCount == 0 || !img.valid() || !currentSnap_) return;
    const u32 w = img.width, h = img.height;
    const f32 k = img.region.w > 0.0f ? static_cast<f32>(w) / img.region.w : 1.0f;
    // A cobertura depende do bloco (caminho, modos, feather...), do tamanho e
    // da região: com tudo igual, a textura do quadro anterior serve.
    u64 key = layer.maskKey ^ (static_cast<u64>(w) << 40) ^ (static_cast<u64>(h) << 20);
    for (f32 v : {img.region.x, img.region.y, img.region.w, img.region.h}) {
        u32 b;
        std::memcpy(&b, &v, 4);
        key = (key ^ b) * 1099511628211ull;
    }
    const auto& matrix = layer.maskFromSource.col;
    const Vec4 maskX{matrix[0].x, matrix[1].x, matrix[3].x, 0};
    const Vec4 maskY{matrix[0].y, matrix[1].y, matrix[3].y, 0};
    for (f32 v : {maskX.x, maskX.y, maskX.z, maskY.x, maskY.y, maskY.z}) {
        u32 bits;
        std::memcpy(&bits, &v, sizeof(bits));
        key = (key ^ bits) * 1099511628211ull;
    }
    key |= 1ull;
    TextureDesc md;
    md.width = w;
    md.height = h;
    md.format = SurfaceFormat::R8;
    md.sampled = true;
    md.renderTarget = true;
    md.debugName = "cobertura-da-mascara";
    MaskCache& mc = maskCache_[layer.id.pack()];
    mc.lastFrame = frameNumber;
    if (mc.width != w || mc.height != h) {
        for (TextureHandle& t : mc.tex) if (t.valid()) backend_->destroy_texture(t);
        mc = MaskCache{};
        mc.width = w;
        mc.height = h;
        mc.lastFrame = frameNumber;
    }
    FGTexture cov{};
    for (u32 i = 0; i < 2; ++i) {
        if (mc.tex[i].valid() && mc.key[i] == key) {
            ++maskHits_;
            ++heavyStats_.maskCacheHits;
            cov = graph_.import_texture("cobertura-da-mascara", mc.tex[i], md);
            break;
        }
    }
    if (!cov.valid()) {
        if (!maskFrameBuf_.valid()) return;
        auto pipe = shaders_.pipeline(PipelineKey::fullscreen(ShaderId::mask_raster_frag, SurfaceFormat::R8));
        if (!pipe.ok()) { mark_incomplete(__FILE__, __LINE__); return; }
        // A que um quadro em voo pode estar lendo nunca é a que se escreve.
        const u32 slot = mc.next;
        mc.next ^= 1u;
        if (!mc.tex[slot].valid()) {
            auto t = backend_->create_texture(md);
            if (!t.ok()) return;
            mc.tex[slot] = *t;
        }
        mc.key[slot] = 0;
        ++maskMisses_;
        ++heavyStats_.maskRasterizations;
        cov = graph_.import_texture("cobertura-da-mascara", mc.tex[slot], md);
        const f32 maskScale = std::max({1e-3f, std::hypot(maskX.x, maskY.x), std::hypot(maskX.y, maskY.y)});
        struct { Vec4 region; Vec4 info; Vec4 maskX; Vec4 maskY; } u{Vec4{img.region.x, img.region.y, img.region.w, img.region.h},
                                             Vec4{static_cast<f32>(currentSnap_->maskBase + layer.maskFirst),
                                                  static_cast<f32>(layer.maskCount), k / maskScale, layer.maskStart}, maskX, maskY};
        void* ubo = arena_.alloc(sizeof(u), 16);
        if (!ubo) { mark_incomplete_memory(__FILE__, __LINE__); return; }
        std::memcpy(ubo, &u, sizeof(u));
        mc.key[slot] = key;
        struct Cap { PipelineHandle p; BufferHandle buf; void* ubo; } cap{*pipe, maskFrameBuf_, ubo};
        graph_.add_raster_pass("mascara-raster", PassStage::Mask, cov, LoadOp::DontCare, Vec4{0, 0, 0, 0},
                               [cap](PassContext& pc) {
            pc.cmds.bind_pipeline(cap.p);
            pc.cmds.bind_storage_buffer(cap.buf);
            pc.cmds.set_uniforms(cap.ubo, sizeof(u));
            pc.cmds.draw(3);
        });
    }
    TextureDesc od;
    od.width = w;
    od.height = h;
    od.format = kWorkFormat;
    od.sampled = true;
    od.renderTarget = true;
    const FGTexture masked = graph_.create_texture("layer-mascarada", od);
    EffectBuildContext ctx(graph_, shaders_, arena_, *this, kWorkFormat, 8192);
    if (ctx.fullscreen_pass("mascara", PassStage::Mask, masked, ShaderId::mask_apply_frag,
                            {PassTexture{img.texture}, PassTexture{cov}}, nullptr, 0) != kInvalidIndex) {
        img.texture = masked;
    }
}

FGTexture Renderer::draw_to_comp(const CompositeDraw& d, const TextureDesc& compDesc, f32 compW, f32 compH,
                                 const char* name) noexcept {
    auto pNormal = shaders_.pipeline(PipelineKey::graphics(
        ShaderId::composite_layer_vert, ShaderId::composite_layer_frag, kWorkFormat, true, BlendMode::Normal));
    if (!pNormal.ok()) { mark_incomplete(__FILE__, __LINE__); return FGTexture{}; }
    TextureDesc td = compDesc;
    td.transferSrc = false;
    const FGTexture t = graph_.create_texture(name, td);
    struct Cap { CompositeDraw d; PipelineHandle p; f32 w, h; } cap{d, *pNormal, compW, compH};
    const u32 pass = graph_.add_raster_pass(name, PassStage::Composite, t, LoadOp::Clear, Vec4{0, 0, 0, 0},
                                            [cap](PassContext& pc) {
        pc.cmds.bind_pipeline(cap.p);
        LayerPush push;
        push.clipFromLayer = clip_from_comp(cap.w, cap.h) * cap.d.compFromLayer;
        push.region = Vec4{cap.d.region.x, cap.d.region.y, cap.d.region.w, cap.d.region.h};
        push.uvRect = Vec4{0.0f, 0.0f, 1.0f, 1.0f};
        push.params = Vec4{cap.d.opacity, 0.0f, 0.0f, 0.0f};
        pc.cmds.bind_texture(0, pc.texture(cap.d.texture), SamplerHandle{cap.d.sampler});
        pc.cmds.push_constants(&push, sizeof(push));
        pc.cmds.draw(6);
    });
    graph_.read(pass, d.texture);
    return t;
}

FGTexture Renderer::adjust_full_frame(const LayerImage& fin, const Mat4& fold, f32 opacity, Vec4 under,
                                      const TextureDesc& compDesc, f32 compW, f32 compH) noexcept {
    auto pNormal = shaders_.pipeline(PipelineKey::graphics(
        ShaderId::composite_layer_vert, ShaderId::composite_layer_frag, kWorkFormat, true, BlendMode::Normal));
    if (!pNormal.ok() || !fin.valid()) { mark_incomplete(__FILE__, __LINE__); return FGTexture{}; }
    TextureDesc td = compDesc;
    td.transferSrc = false;
    td.sampled = true;
    td.renderTarget = true;
    const FGTexture t = graph_.create_texture("ajuste-quadro", td);
    struct Cap { PipelineHandle p; FGTexture src; u64 sampler; Mat4 m; Vec4 region; f32 w, h, opacity; } cap{
        *pNormal, fin.texture, shaders_.sampler(CommonSampler::LinearBorder).id, fold,
        Vec4{fin.region.x, fin.region.y, fin.region.w, fin.region.h}, compW, compH, std::clamp(opacity, 0.0f, 1.0f)};
    const u32 pass = graph_.add_raster_pass("ajuste-quadro", PassStage::Composite, t, LoadOp::Clear, under,
                                            [cap](PassContext& pc) {
        pc.cmds.bind_pipeline(cap.p);
        LayerPush push;
        push.clipFromLayer = clip_from_comp(cap.w, cap.h) * cap.m;
        push.region = cap.region;
        push.uvRect = Vec4{0.0f, 0.0f, 1.0f, 1.0f};
        push.params = Vec4{cap.opacity, 0.0f, 0.0f, 0.0f};
        pc.cmds.bind_texture(0, pc.texture(cap.src), SamplerHandle{cap.sampler});
        pc.cmds.push_constants(&push, sizeof(push));
        pc.cmds.draw(6);
    });
    graph_.read(pass, fin.texture);
    return t;
}

FGTexture Renderer::copy_background_local(FGTexture src, const RenderLayer& layer, u32 width, u32 height,
                                          const TextureDesc& compDesc, f32 compW, f32 compH) noexcept {
    Mat4 localFromComp;
    auto pNormal = shaders_.pipeline(PipelineKey::graphics(
        ShaderId::composite_layer_vert, ShaderId::composite_layer_frag, kWorkFormat, true, BlendMode::Normal));
    if (!src.valid() || !pNormal.ok() || !invert_affine(layer.windowFromLocal, localFromComp)) return FGTexture{};
    TextureDesc td = compDesc;
    td.transferSrc = false;
    td.sampled = true;
    td.renderTarget = true;
    td.width = width;
    td.height = height;
    const FGTexture t = graph_.create_texture("copiar-fundo-local", td);
    struct Cap { PipelineHandle p; FGTexture src; u64 sampler; Mat4 clip; f32 w, h; } cap{
        *pNormal, src, shaders_.sampler(CommonSampler::LinearClamp).id,
        clip_from_comp(layer.windowLocalW, layer.windowLocalH) * localFromComp, compW, compH};
    const u32 pass = graph_.add_raster_pass("copiar-fundo-local", PassStage::Composite, t, LoadOp::Clear, Vec4{0, 0, 0, 0},
                                            [cap](PassContext& pc) {
        pc.cmds.bind_pipeline(cap.p);
        LayerPush push;
        push.clipFromLayer = cap.clip;
        push.region = Vec4{0.0f, 0.0f, cap.w, cap.h};
        push.uvRect = Vec4{0.0f, 0.0f, 1.0f, 1.0f};
        push.params = Vec4{1.0f, 0.0f, 0.0f, 0.0f};
        pc.cmds.bind_texture(0, pc.texture(cap.src), SamplerHandle{cap.sampler});
        pc.cmds.push_constants(&push, sizeof(push));
        pc.cmds.draw(6);
    });
    graph_.read(pass, src);
    return t;
}

void Renderer::adjust_time_input(const FrameSnapshot& snap, const RenderLayer& layer, u32 target, LayerImage& in,
                                 const TextureDesc& compDesc, u64 frameNumber) noexcept {
    if (target >= layer.adjustTime.size() || !in.valid()) return;
    const RenderLayer::AdjustTime& at = layer.adjustTime[target];
    if (!at.active()) return;
    // Um fundo re-renderizado (pré-composição da mesma composição, no mesmo
    // tamanho do alvo). Faltou (orçamento, recurso a caminho): o de agora.
    auto backdrop = [&](u32 index, FGTexture present) -> FGTexture {
        if (index == ~0u) return present;
        if (!compose_nested_target(snap, index, frameNumber)) { mark_incomplete(__FILE__, __LINE__); return present; }
        const FrameSnapshot* s = index < snap.nested.size() ? snap.nested[index].get() : nullptr;
        if (!s || !s->target.valid()) { mark_incomplete(__FILE__, __LINE__); return present; }
        const TextureDesc& d = graph_.desc(s->target);
        if (d.width != in.width || d.height != in.height) { mark_incomplete(__FILE__, __LINE__); return present; }
        return s->target;
    };
    const u32 maxTex = std::min<u32>(backend_->capabilities().maxTexture2D, 8192);
    EffectBuildContext ctx(graph_, shaders_, arena_, *this, kWorkFormat, maxTex);
    TextureDesc d = compDesc;
    d.transferSrc = false;
    d.sampled = true;
    d.renderTarget = true;
    d.width = in.width;
    d.height = in.height;
    const f32 w = static_cast<f32>(in.width), h = static_cast<f32>(in.height);
    auto pNormal = shaders_.pipeline(PipelineKey::graphics(
        ShaderId::composite_layer_vert, ShaderId::composite_layer_frag, kWorkFormat, true, BlendMode::Normal));
    auto pAdd = shaders_.pipeline(PipelineKey::graphics(
        ShaderId::composite_layer_vert, ShaderId::composite_layer_frag, kWorkFormat, true, BlendMode::Add));
    // 0. Sem a cor de fundo (efeitos que leem o alfa da pilha).
    if (at.bare != ~0u) in.texture = backdrop(at.bare, in.texture);
    // 1. O instante mostrado (Posterizar, Low FPS, Remapear tempo, Retime óptico).
    const FGTexture present = in.texture;
    if (at.now != ~0u) in.texture = backdrop(at.now, present);
    // 1b. O quadro seguinte: mistura, movimento de pixels, desfoque vetorial.
    if (at.next != ~0u) {
        const FGTexture b = backdrop(at.next, FGTexture{});
        if (b.valid()) {
            FGTexture flow{};
            u32 baseW = 0, baseH = 0;
            if ((at.blendMode == 2 && at.blendT > 0.0f) || at.vectorBlur != 0.0f) {
                // O fundo muda com qualquer edição: o fluxo é deste quadro
                // (a chave leva o número do quadro; nada velho sai do cache).
                u64 pair = frameNumber * 0x9E3779B97F4A7C15ull ^ (static_cast<u64>(at.now) << 32) ^ at.next;
                pair ^= static_cast<u64>(std::lround(at.flowBase)) << 20;
                pair ^= static_cast<u64>(at.flowQuality) * 0xD6E8FEB86659FD93ull;
                pair ^= (static_cast<u64>(at.flowCtl.prep) + (at.flowCtl.rgba ? 4ull : 0ull)) * 0xA24BAED4963EE407ull;
                const u64 key = layer.id.pack() ^ (0xAD7ull << 52) ^ (static_cast<u64>(target) << 44);
                flow = video_flow(key, pair, in.texture, b, in.width, in.height, at.flowBase, baseW, baseH, frameNumber,
                                  std::min<u8>(at.flowQuality, 2), -1, -1, at.flowCtl);
                if (!flow.valid()) mark_incomplete(__FILE__, __LINE__);
            }
            bool warped = false;
            if (at.blendT > 0.0f && at.blendMode == 2 && flow.valid()) {
                const FGTexture moved = graph_.create_texture("ajuste-movimento", d);
                FlowControls warpCtl = at.flowCtl;
                warpCtl.draft = !heavyQ_.exportFrame && (planPlayback_ || flow_measure_as_playing());
                if (flow_interpolate(ctx, PassStage::Effects, moved, in.texture, b, flow, baseW, baseH, in.width, in.height, at.blendT,
                                     at.flowBias, flow_tuning(std::min<u8>(at.flowQuality, 2)), false, warpCtl)) {
                    in.texture = moved;
                    warped = true;
                }
            }
            if (!warped && at.blendT > 0.0f && at.blendMode >= 1 && pNormal.ok()) {
                const FGTexture mix = graph_.create_texture("ajuste-mistura", d);
                struct Cap { PipelineHandle p; FGTexture a; FGTexture b; u64 sampler; f32 w; f32 h; f32 t; }
                    cap{*pNormal, in.texture, b, shaders_.sampler(CommonSampler::LinearClamp).id, w, h, at.blendT};
                const u32 pass = graph_.add_raster_pass("ajuste-mistura", PassStage::Effects, mix, LoadOp::Clear,
                                                        Vec4{0, 0, 0, 0}, [cap](PassContext& pc) {
                    pc.cmds.bind_pipeline(cap.p);
                    LayerPush push;
                    push.clipFromLayer = clip_from_comp(cap.w, cap.h);
                    push.region = Vec4{0.0f, 0.0f, cap.w, cap.h};
                    push.uvRect = Vec4{0.0f, 0.0f, 1.0f, 1.0f};
                    pc.cmds.bind_texture(0, pc.texture(cap.a), SamplerHandle{cap.sampler});
                    push.params = Vec4{1.0f, 0, 0, 0};
                    pc.cmds.push_constants(&push, sizeof(push));
                    pc.cmds.draw(6);
                    pc.cmds.bind_texture(0, pc.texture(cap.b), SamplerHandle{cap.sampler});
                    push.params = Vec4{cap.t, 0, 0, 0};
                    pc.cmds.push_constants(&push, sizeof(push));
                    pc.cmds.draw(6);
                });
                graph_.read(pass, in.texture);
                graph_.read(pass, b);
                in.texture = mix;
            }
            if (at.vectorBlur != 0.0f && flow.valid()) {
                const FGTexture blurred = graph_.create_texture("ajuste-desfoque-vetorial", d);
                if (flow_vector_blur(ctx, PassStage::Effects, blurred, in.texture, flow, baseW, baseH, at.vectorBlur,
                                     heavyQ_.flowBlurSamples, warped ? at.blendT : 0.0f, at.flowCtl.reach, false,
                                     flow_half_blur(heavyQ_.exportFrame, planPlayback_)))
                    in.texture = blurred;
                else mark_incomplete(__FILE__, __LINE__);
            }
        }
    }
    const bool timeSliced = !at.echo.empty() && at.echo.front().slice.w > 0.f;
    if (timeSliced) {
        auto pipeline = shaders_.pipeline(PipelineKey::graphics(
            ShaderId::composite_layer_vert, ShaderId::composite_time_slice_frag, kWorkFormat, true, BlendMode::Add));
        const u32 count = static_cast<u32>(at.echo.size());
        FGTexture* sources = arena_.alloc_array<FGTexture>(count);
        Vec4* slices = arena_.alloc_array<Vec4>(count);
        f32* weights = arena_.alloc_array<f32>(count);
        if (pipeline.ok() && sources && slices && weights) {
            for (u32 index = 0; index < count; ++index) {
                sources[index] = backdrop(at.echo[index].nested, present);
                slices[index] = at.echo[index].slice;
                weights[index] = at.echo[index].weight;
            }
            const FGTexture sliced = graph_.create_texture("adjustment-time-slice", d);
            struct SliceCapture {
                PipelineHandle pipeline; FGTexture* sources; Vec4* slices; f32* weights;
                u32 count; u64 sampler; f32 width, height;
            } capture{*pipeline, sources, slices, weights, count,
                shaders_.sampler(CommonSampler::LinearClamp).id, w, h};
            const u32 pass = graph_.add_raster_pass("adjustment-time-slice", PassStage::Effects, sliced,
                LoadOp::Clear, Vec4{}, [capture](PassContext& context) {
                    struct SlicePush { Mat4 clip; Vec4 region, uv, params, slice; } push;
                    static_assert(sizeof(SlicePush) <= binding::kPushConstantBytes);
                    push.clip = clip_from_comp(capture.width, capture.height);
                    push.region = Vec4{0, 0, capture.width, capture.height};
                    push.uv = Vec4{0, 0, 1, 1};
                    context.cmds.bind_pipeline(capture.pipeline);
                    for (u32 index = 0; index < capture.count; ++index) {
                        push.params = Vec4{capture.weights[index], 0, 0, 0};
                        push.slice = capture.slices[index];
                        context.cmds.bind_texture(0, context.texture(capture.sources[index]), SamplerHandle{capture.sampler});
                        context.cmds.push_constants(&push, sizeof(push));
                        context.cmds.draw(6);
                    }
                });
            for (u32 index = 0; index < count; ++index) graph_.read(pass, sources[index]);
            in.texture = sliced;
        } else mark_incomplete(__FILE__, __LINE__);
    }
    // 2. RGB no tempo: um canal de cada instante.
    if (at.rgb && !timeSliced) {
        const FGTexture chan[3] = {backdrop(at.channel[0], in.texture), backdrop(at.channel[1], in.texture),
                                   backdrop(at.channel[2], in.texture)};
        const FGTexture merged = graph_.create_texture("ajuste-rgb-no-tempo", d);
        if (ctx.fullscreen_pass("ajuste-rgb-no-tempo", PassStage::Effects, merged, ShaderId::effects_rgb_merge_frag,
                                {PassTexture{chan[0], {}, CommonSampler::LinearClamp},
                                 PassTexture{chan[1], {}, CommonSampler::LinearClamp},
                                 PassTexture{chan[2], {}, CommonSampler::LinearClamp}}, nullptr, 0) != kInvalidIndex)
            in.texture = merged;
        else mark_incomplete(__FILE__, __LINE__);
    }
    // 3. Eco: as cópias atrasadas somadas com o peso (e o canal do atraso RGB),
    //    como o eco de uma pré-composição.
    if (!at.echo.empty() && !timeSliced && pAdd.ok()) {
        const u32 k = static_cast<u32>(at.echo.size());
        FGTexture* sources = arena_.alloc_array<FGTexture>(k);
        Vec4* params = arena_.alloc_array<Vec4>(k);
        if (sources && params) {
            for (u32 s = 0; s < k; ++s) {
                sources[s] = backdrop(at.echo[s].nested, in.texture);
                params[s] = Vec4{at.echo[s].weight, at.echo[s].mask.x, at.echo[s].mask.y, at.echo[s].mask.z};
            }
            const FGTexture acc = graph_.create_texture("ajuste-eco", d);
            struct Cap { PipelineHandle p; const FGTexture* src; const Vec4* params; u32 k; u64 sampler; f32 w, h; }
                cap{*pAdd, sources, params, k, shaders_.sampler(CommonSampler::LinearClamp).id, w, h};
            const u32 pass = graph_.add_raster_pass("ajuste-eco", PassStage::Effects, acc, LoadOp::Clear, Vec4{0, 0, 0, 0},
                                                    [cap](PassContext& pc) {
                pc.cmds.bind_pipeline(cap.p);
                LayerPush push;
                push.clipFromLayer = clip_from_comp(cap.w, cap.h);
                push.region = Vec4{0.0f, 0.0f, cap.w, cap.h};
                push.uvRect = Vec4{0.0f, 0.0f, 1.0f, 1.0f};
                for (u32 s = 0; s < cap.k; ++s) {
                    pc.cmds.bind_texture(0, pc.texture(cap.src[s]), SamplerHandle{cap.sampler});
                    push.params = cap.params[s];
                    pc.cmds.push_constants(&push, sizeof(push));
                    pc.cmds.draw(6);
                }
            });
            for (u32 s = 0; s < k; ++s) {
                bool seen = false;
                for (u32 q = 0; q < s; ++q) seen |= sources[q] == sources[s];
                if (!seen) graph_.read(pass, sources[s]);
            }
            in.texture = acc;
        }
    }
    // 4. O passado (Detectar movimento, Datamosh, Glitch de vídeo): o
    //    EffectGraph o leva pelas etapas anteriores até o efeito que pede.
    if (at.hasHistory) in.history = backdrop(at.history, present);
    // 5. Aprimorar: a composição abaixo nos quadros vizinhos.
    in.neighbors = TemporalNeighbors{};
    for (const RenderLayer::NeighborSample& n : at.neighbors) {
        if (in.neighbors.count >= kMaxTemporalNeighbors) break;
        const FGTexture t = backdrop(n.nested, FGTexture{});
        if (!t.valid()) continue;
        in.neighbors.texture[in.neighbors.count] = t;
        in.neighbors.offset[in.neighbors.count] = static_cast<i16>(n.offset);
        ++in.neighbors.count;
    }
}

bool Renderer::compose_nested_target(const FrameSnapshot& parent, u32 index, u64 frameNumber) noexcept {
    if (index >= parent.nested.size() || !parent.nested[index] || compositionDepth_ >= 8) return false;
    FrameSnapshot& child = *parent.nested[index];
    if (child.target.valid()) return true;
    // A escala vale só para este alvo; a filha compõe as dela a partir dele.
    const f64 sampleScale = std::clamp(static_cast<f64>(g_nestedSampleScale), 0.05, 1.0);
    g_nestedSampleScale = 1.0f;
    const u32 minSide = sampleScale < 1.0 ? 16u : 1u;
    TextureDesc desc;
    desc.width = std::max(minSide, static_cast<u32>(std::lround(static_cast<f64>(child.compWidth) * compTargetW_ / std::max(1u, parent.compWidth) * sampleScale)));
    desc.height = std::max(minSide, static_cast<u32>(std::lround(static_cast<f64>(child.compHeight) * compTargetH_ / std::max(1u, parent.compHeight) * sampleScale)));
    desc.format = kWorkFormat;
    desc.renderTarget = desc.sampled = true;
    if (child.cachedComposition.texture.valid()) {
        const TextureHandle texture = child.cachedComposition.texture;
        const TextureDesc cached = backend_->texture_desc(texture);
        child.target = graph_.import_texture("prerender-group", texture, cached);
        if (cached.width != desc.width || cached.height != desc.height) {
            EffectBuildContext context(graph_, shaders_, arena_, *this, kWorkFormat,
                std::min<u32>(backend_->capabilities().maxTexture2D, 8192));
            const FGTexture scaled = graph_.create_texture("prerender-group-scale", desc);
            if (context.fullscreen_pass("prerender-group-scale", PassStage::Decode, scaled,
                ShaderId::common_copy_frag, {PassTexture{child.target}}, nullptr, 0) == kInvalidIndex) return false;
            child.target = scaled;
        }
        return true;
    }
    child.target = graph_.create_texture("pre-composicao", desc);
    const auto* savedSnapshot = currentSnap_;
    const auto* savedScenes = currentScenes_;
    const u32 savedWidth = compTargetW_, savedHeight = compTargetH_;
    auto savedPlanes = std::move(groupPlanes_);
    std::vector<CompositeDraw> childDraws;
    compose_layers(child, child.target, desc, frameNumber, childDraws, compositionDepth_ + 1);
    groupPlanes_ = std::move(savedPlanes);
    currentSnap_ = savedSnapshot;
    currentScenes_ = savedScenes;
    compTargetW_ = savedWidth; compTargetH_ = savedHeight;
    return true;
}

bool Renderer::checkout_effect_sample(FrameSnapshot &parent, u32 index, u64 frameNumber, LayerImage &out,
                                      Mat4 &matrix, f32 &opacity) noexcept {
    if (index >= parent.nested.size() || !parent.nested[index])
        return false;
    FrameSnapshot &child = *parent.nested[index];
    TextureDesc desc;
    desc.width = std::max(1u, compTargetW_);
    desc.height = std::max(1u, compTargetH_);
    desc.format = kWorkFormat;
    desc.sampled = true;
    desc.renderTarget = true;
    const FGTexture target = graph_.create_texture("effect-checkout", desc);
    const auto *savedSnapshot = currentSnap_;
    const auto *savedScenes = currentScenes_;
    const u32 savedWidth = compTargetW_, savedHeight = compTargetH_;
    auto savedPlanes = std::move(groupPlanes_);
    std::vector<CompositeDraw> draws;
    compose_layers(child, target, desc, frameNumber, draws, compositionDepth_);
    groupPlanes_ = std::move(savedPlanes);
    currentSnap_ = savedSnapshot;
    currentScenes_ = savedScenes;
    compTargetW_ = savedWidth;
    compTargetH_ = savedHeight;
    if (child.temporalPrefixLayer &&
        (child.temporalPrefixLayer->adjustment || child.temporalPrefixLayer->kind == LayerKind::Adjustment)) {
        out = {target, Rect{0, 0, static_cast<f32>(child.compWidth), static_cast<f32>(child.compHeight)},
               desc.width, desc.height};
        matrix = Mat4::identity();
        opacity = 1.f;
        return true;
    }
    for (const auto &draw : draws) {
        if (draw.layer != child.temporalSourceLayer || !draw.texture.valid())
            continue;
        const TextureDesc &image = graph_.desc(draw.texture);
        out = {draw.texture, draw.region, image.width, image.height};
        matrix = draw.compFromLayer;
        opacity = draw.opacity;
        return true;
    }
    return false;
}

void Renderer::compose_layers(FrameSnapshot& snap, FGTexture comp, const TextureDesc& compDesc, u64 frameNumber,
                              std::vector<CompositeDraw>& draws, u32 depth) noexcept {
    const auto& cut = snap.cutTransition;
    if (!cut.preset || std::abs(cut.framesFromCut) >= cut.sideFrames) {
        compose_layers_content(snap, comp, compDesc, frameNumber, draws, depth);
        return;
    }

    EffectBuildContext ctx(graph_, shaders_, arena_, *this, kWorkFormat,
                           std::min<u32>(backend_->capabilities().maxTexture2D, 8192));
    TextureDesc sourceDesc = compDesc;
    sourceDesc.transferSrc = false;
    sourceDesc.sampled = true;
    const FGTexture source = graph_.create_texture("cut-transition-source", sourceDesc);
    compose_layers_content(snap, source, sourceDesc, frameNumber, draws, depth);
    const LayerImage plate{source, Rect{0.0f, 0.0f, static_cast<f32>(snap.compWidth), static_cast<f32>(snap.compHeight)},
                           compDesc.width, compDesc.height};
    if (!build_cut_transition(ctx, cut, plate, comp)) {
        mark_incomplete(__FILE__, __LINE__);
        const Vec4 identity{1, 1, 0, 0};
        (void)ctx.fullscreen_pass("cut-transition-fallback", PassStage::Composite, comp, ShaderId::common_copy_frag,
                                  {PassTexture{source}}, &identity, sizeof(identity));
    }
}

bool Renderer::build_cut_transition(EffectBuildContext& ctx, const cut_transition::Sample& cut,
                                    const LayerImage& plate, FGTexture target) noexcept {
    const auto& preset = *cut.preset;
    if (const auto* profile = cut_transition::optical_profile(preset.id); profile && effects_) {
        return cut_transition::build_optical_cut(ctx, *effects_, *profile, cut.incoming,
                                                 std::abs(cut.framesFromCut) / cut.sideFrames,
                                                 cut.sideFrames, plate, target);
    }
    const auto strength_at = [&](f32 offset) {
        const f32 progress = std::clamp(1.0f - offset / cut.sideFrames, 0.0f, 1.0f);
        if (preset.motionCurve.back() == 0.0f) return std::pow(progress, preset.curve);
        const f32 sample = progress * static_cast<f32>(preset.motionCurve.size() - 1);
        const usize index = static_cast<usize>(sample);
        const usize next = std::min(index + 1, preset.motionCurve.size() - 1);
        const f32 mix = sample - static_cast<f32>(index);
        return preset.motionCurve[index] * (1.0f - mix) + preset.motionCurve[next] * mix;
    };
    // Sample only the camera transform. Re-rendering the complete image at
    // every shutter tap would repeat decoders, simulation, and layered effects.
    cut_transition::CutUniforms params{};
    const f32 distance = std::abs(cut.framesFromCut);
    const f32 direction = cut.incoming ? -1.0f : 1.0f;
    const f32 strength = strength_at(distance);
    const bool wideShutter = preset.shutter > 1.0f;
    const u32 taps = preset.shutter <= 0.0f ? 1u : wideShutter && strength > 0.56f ? 13u : 5u;
    for (u32 tap = 0; tap < taps; ++tap) {
        const f32 shutterPhase = taps == 1 ? 0.0f : static_cast<f32>(tap) / static_cast<f32>(taps - 1);
        // At the cut, take the exposure along this clip's path. A centered
        // shutter would clamp half the taps to one transform and leave a sharp ghost.
        const f32 shutterOffset = wideShutter ? shutterPhase * preset.shutter * std::max(strength, 0.0f)
                                              : (shutterPhase - 0.5f) * preset.shutter;
        const f32 weight = strength_at(distance + shutterOffset);
        const f32 jitter = preset.style == cut_transition::Style::Shake ? std::sin(distance * 1.83f + shutterOffset) : 1.0f;
        const f32 zoom = std::clamp(1.0f + (preset.zoom - 1.0f) * weight, 0.15f, 8.0f);
        params.motion[tap] = {preset.shiftX * weight * direction * jitter,
                              preset.shiftY * weight * direction * jitter,
                              preset.radians * weight * direction * jitter, 1.0f / zoom};
    }
    params.geometry = {plate.region.w / std::max(1.0f, plate.region.h),
                       0.5f / std::max(1u, plate.width), 0.5f / std::max(1u, plate.height), static_cast<f32>(taps)};
    params.glitch = {static_cast<f32>(preset.style), strength * preset.distortion,
                     strength * preset.chromatic, preset.divisions};
    params.controls = {preset.perspective * strength * direction, static_cast<f32>(preset.id),
                       std::floor(cut.framesFromCut), strength};

    return ctx.fullscreen_pass("cut-transition", PassStage::Composite, target, ShaderId::effects_cut_transition_frag,
                               {PassTexture{plate.texture}}, &params, sizeof(params)) != kInvalidIndex;
}

FGTexture Renderer::merge_plugin_depth(FGTexture first, FGTexture second, bool half, FGTexture target) noexcept {
    auto desc = graph_.desc(first);
    if (half) {
        desc.width = (desc.width + 1) / 2;
        desc.height = (desc.height + 1) / 2;
    }
    auto key = PipelineKey::fullscreen(ShaderId::scene3d_plugin_depth_frag, SurfaceFormat::RGBA16F);
    key.hasDepth = true;
    key.depthOnly = true;
    key.depthTest = true;
    key.depthWrite = true;
    key.depthCompare = CompareOp::Always;
    const auto pipeline = shaders_.pipeline(key);
    if (!pipeline.ok()) return {};
    if (!target.valid()) target = graph_.create_texture("plugin-scene-depth", desc);
    const auto nearest = shaders_.sampler(CommonSampler::NearestClamp);
    if (!second.valid()) second = first;
    const u32 pass = graph_.add_raster_pass_depth("plugin-scene-depth", PassStage::Scene3D,
        {}, LoadOp::DontCare, Vec4{}, target, LoadOp::Clear, true, 0.0f,
        [first, second, half, pipeline = *pipeline, nearest](PassContext& pc) {
            pc.cmds.bind_pipeline(pipeline);
            pc.cmds.bind_texture(0, pc.texture(first), nearest);
            pc.cmds.bind_texture(1, pc.texture(second), nearest);
            const Vec4 options{half ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f};
            pc.cmds.push_constants(&options, sizeof(options));
            pc.cmds.draw(3);
        });
    if (pass == kInvalidIndex) return {};
    graph_.read(pass, first);
    if (second != first) graph_.read(pass, second);
    return target;
}

void Renderer::compose_layers_content(FrameSnapshot& snap, FGTexture comp, const TextureDesc& compDesc, u64 frameNumber,
                                      std::vector<CompositeDraw>& draws, u32 depth) noexcept {
    struct DepthScope {
        u32& depth;
        u32 previous;
        ~DepthScope() { depth = previous; }
    } restoreDepth{compositionDepth_, compositionDepth_};
    compositionDepth_ = depth;
    struct SceneImageScope {
        std::span<const LayerImage>& images;
        std::span<const LayerImage> previous;
        ~SceneImageScope() { images = previous; }
    } restoreImages{pluginSceneImages_, pluginSceneImages_};
    pluginSceneImages_ = {};
    const Vec2 rasterPerCompPixel{static_cast<f32>(compDesc.width) / std::max(1u, snap.compWidth),
                                  static_cast<f32>(compDesc.height) / std::max(1u, snap.compHeight)};
    EffectBuildContext ctx(graph_, shaders_, arena_, *this, kWorkFormat,
                           std::min<u32>(backend_->capabilities().maxTexture2D, 8192), rasterPerCompPixel);
    struct CheckoutContext { Renderer* renderer; FrameSnapshot* snapshot; u64 frame; } checkout{this,&snap,frameNumber};
    ctx.set_temporal_checkout(&checkout,[](void* opaque,u32 index,LayerImage& image,Mat4& matrix,f32& opacity) {
        auto& owner=*static_cast<CheckoutContext*>(opaque);
        return owner.renderer->checkout_effect_sample(*owner.snapshot,index,owner.frame,image,matrix,opacity);
    });
    // Start a fresh graph generation. Each child is produced at its first
    // consumer, so streamed siblings can release their full-resolution targets.
    for (std::unique_ptr<FrameSnapshot>& child : snap.nested) {
        if (child) child->target = {};
    }
    // Estado da composição em curso (a recursão acima trocou).
    currentScenes_ = &snap.scenes;
    currentSnap_ = &snap;
    compTargetW_ = compDesc.width;
    compTargetH_ = compDesc.height;

    // --- Layers: fonte → máscaras → efeitos → desenho na composição.
    // Camadas 2D que vivem numa cena 3D: imagem (com efeitos) primeiro; o
    // grupo as desenha com profundidade junto dos modelos.
    groupPlanes_.assign(snap.scenes.size(), {});
    for (u32 i = 0; i < snap.layers.size(); ++i) {
        const RenderLayer& layer = snap.layers[i];
        if (layer.planeGroup < 0 || static_cast<usize>(layer.planeGroup) >= groupPlanes_.size()) continue;
        LayerImage src;
        const bool hasEffects = i < snap.plans.size() && !snap.plans[i].empty();
        if (!build_source(layer, i, hasEffects || layer.maskCount > 0, src, framesInFlight_, frameNumber)) {
            mark_incomplete(__FILE__, __LINE__);
            continue;
        }
        apply_masks(layer, src, frameNumber);
        LayerImage fin = src;
        motion_tile::PeriodicPlane periodic;
        raster_extrude::Options extrusionOptions;
        // 3D Shatter num plano da cena: o efeito devolve a camada intacta e o
        // grupo desenha as peças como geometria (scene3d/shatter.vert).
        const EffectEval* shatterItem=nullptr;
        if (i<snap.plans.size()) for (const EffectEval& item:snap.plans[i].evals) {
            EffectEval eval=item;eval.values=snap.plans[i].values.data()+item.valueOffset;
            const auto options=raster_extrude::options_from(eval);
            if(options.depth>0)extrusionOptions=options;
            if(shatter3d::is_shatter(item.effect->type_id()))shatterItem=&item;
        }
        bool periodicReady = false;
        if (hasEffects) {
            const auto& plan = snap.plans[i];
            const auto& last = plan.stages.back();
            // Only the terminal domain operation can move to plane sampling.
            // Later effects and a folded downstream transform retain the
            // established raster graph; its sampling region remains meaningful.
            const bool terminalTile = !plan.hasFold && last.kind == EffectStage::Kind::Single && last.count == 1
                && plan.evals[last.begin].effect->type_id() == effect_type_id(effect_keys::kMotionTile);
            if (terminalTile && !(extrusionOptions.depth>0)) {
                EffectPlan prefix = plan;
                prefix.stages.pop_back();
                (void)EffectGraph::build(prefix, ctx, src, fin);
                EffectEval eval = plan.evals[last.begin];
                eval.values = plan.values.data() + eval.valueOffset;
                eval.placement = &plan.placement;
                periodicReady = motion_tile::build_scene_plane(ctx, eval, fin, periodic);
            }
            if (!periodicReady) {
                const Status built=EffectGraph::build(plan,ctx,src,fin);
                if(extrusionOptions.depth>0 && !built.ok()){mark_incomplete(__FILE__,__LINE__);continue;}
            }
        }
        scene3d::ScenePlane p;
        p.texture = periodicReady ? periodic.textures[0] : fin.texture;
        if (periodicReady) p.periodic = periodic;
        // Sólido otimizado (1×1): clamp, como na composição (a borda transparente
        // viraria um degradê).
        p.sampler = shaders_.sampler(periodicReady
            ? (periodic.flags.x > .5f ? CommonSampler::LinearClamp : CommonSampler::LinearRepeat)
            : (layer.source.kind == LayerSource::Kind::Solid && fin.width == 1)
                ? CommonSampler::LinearClamp : CommonSampler::LinearBorder).id;
        p.clipFromLayer = clip_from_comp(static_cast<f32>(snap.compWidth), static_cast<f32>(snap.compHeight)) * layer.compFromLayer;
        p.region = Vec4{fin.region.x, fin.region.y, fin.region.w, fin.region.h};
        p.opacity = layer.opacity;
        if (extrusionOptions.depth>0) {
            const auto& plan=snap.plans[i];
            const Mat4 fold=plan.hasFold?plan.foldMatrix:Mat4::identity();
            p.clipFromLayer=p.clipFromLayer*fold;
            p.opacity*=plan.hasFold?plan.foldOpacity:1.f;
            if (!raster_extrude::build_volume(ctx,fin,extrusionOptions,p.clipFromLayer,layer.worldFromLayer*fold,p.extrusion)) {
                mark_incomplete(__FILE__,__LINE__);continue;
            }
            if(!p.extrusion.count)continue;
        }
        if (shatterItem && !p.extrusion.count && !periodicReady) {
            EffectEval eval=*shatterItem;
            eval.values=snap.plans[i].values.data()+eval.valueOffset;
            eval.placement=&snap.plans[i].placement;
            p.shatter.pieces=shatter3d::fill(eval,fin,p.shatter.uniforms);
        }
        // 1.1.6 Relevo 3D (IA): a malha da profundidade no lugar do quad. O
        // olho de referência é a câmera padrão da composição no espaço da
        // camada (vista dali, a malha cobre o quadro da camada plana).
        if (!p.extrusion.count && !periodicReady && i<snap.plans.size()) for (const EffectEval& item:snap.plans[i].evals) {
            if(!depth_relief::is_relief(item.effect->type_id()))continue;
            EffectEval eval=item;
            eval.values=snap.plans[i].values.data()+eval.valueOffset;
            const scene3d::SceneCamera eyeCamera=scene3d::default_camera(snap.compWidth,snap.compHeight);
            const Vec4 eye=affine_inverse(layer.worldFromLayer)*Vec4{eyeCamera.position.x,eyeCamera.position.y,eyeCamera.position.z,1.0f};
            p.relief.uniforms.eye=Vec4{eye.x,eye.y,eye.z,std::isfinite(eye.z)?1.0f:0.0f};
            const auto& placement=snap.plans[i].placement;
            if(depth_relief::fill(eval,fin,static_cast<f32>(placement.layerWidth),static_cast<f32>(placement.layerHeight),p.relief))p.shatter.pieces=0;
            break;
        }
        const Vec4 c = p.clipFromLayer * Vec4{fin.region.x + fin.region.w * 0.5f, fin.region.y + fin.region.h * 0.5f, p.extrusion.count?p.extrusion.params.x*.5f:0.f, 1};
        p.viewDepth = c.w;
        p.sourceLayer = i;
        // Luzes da composição (o bloco do grupo) no mundo desta camada.
        if (static_cast<usize>(layer.planeGroup) < snap.scenes.size()) p.light = snap.scenes[static_cast<usize>(layer.planeGroup)].planeLight;
        p.light.worldFromLayer = layer.worldFromLayer;
        // "Aceita luzes" desligado (o padrão, e todo projeto anterior à v45):
        // o plano sai como no 2D mesmo com luz na composição — as luzes de
        // um projeto do 2138 eram para os modelos e não podem lavar as imagens.
        if (!layer.acceptsLights) p.light.cameraPos.w = 0.0f;
        groupPlanes_[static_cast<usize>(layer.planeGroup)].push_back(p);
    }
    const f32 compW = static_cast<f32>(snap.compWidth), compH = static_cast<f32>(snap.compHeight);
    // Uma camada até o desenho na composição (fonte, máscaras, efeitos,
    // desfoque/eco acumulados). false = fora deste quadro.
    auto make_draw = [&](u32 i, CompositeDraw& draw) -> bool {
        const RenderLayer& layer = snap.layers[i];
        LayerImage src;
        const bool hasEffects = i < snap.plans.size() && !snap.plans[i].empty();
        if (layer.source.kind == LayerSource::Kind::Text && layer.source.glyphSets > 1 && layer.temporal.empty()
            && (!hasEffects || !layer.blurMatrices.empty())) {
            // Sample glyph animation and layer motion together. Blurring text
            // locally first and its layer second convolves unrelated times.
            const u32 count = layer.source.glyphSets;
            auto pipeline = shaders_.pipeline(PipelineKey::graphics(
                ShaderId::composite_layer_vert, ShaderId::composite_layer_frag, kWorkFormat, true, BlendMode::Add));
            if (!pipeline.ok()) { mark_incomplete(__FILE__, __LINE__); return false; }
            FGTexture integrated{};
            MotionBlurBounds bounds{Rect{0,0,compW,compH},compDesc.width,compDesc.height};
            const EffectPlan* plan = i < snap.plans.size() ? &snap.plans[i] : nullptr;
            for (u32 s = 0; s < count; ++s) {
                LayerImage sample;
                if (!build_source(layer, i, hasEffects || layer.maskCount > 0, sample, framesInFlight_, frameNumber, s)) {
                    mark_incomplete(__FILE__, __LINE__); return false;
                }
                apply_masks(layer, sample, frameNumber);
                LayerImage final = sample;
                if (hasEffects && !EffectGraph::build(*plan, ctx, sample, final).ok()) { mark_incomplete(__FILE__, __LINE__); return false; }
                if (s == 0) {
                    // Every glyph set has the same layout and effect plan. Its
                    // final region bounds all its pixels, including padding,
                    // masks and effect expansion; only the glyph pixels vary.
                    if (motionBlurCropEnabled_) {
                        const Mat4 fold = plan && plan->hasFold && !layer.blurIncludesFold ? plan->foldMatrix : Mat4::identity();
                        const std::span<const Mat4> matrices = layer.blurMatrices.empty()
                            ? std::span<const Mat4>{&layer.compFromLayer,1} : std::span<const Mat4>{layer.blurMatrices};
                        bounds = motion_blur_bounds(final.region,matrices,fold,snap.compWidth,snap.compHeight,
                            compDesc.width,compDesc.height);
                    }
                    TextureDesc desc = compDesc; desc.transferSrc = false;
                    desc.width = bounds.width; desc.height = bounds.height;
                    integrated = graph_.create_texture("texto-exposicao",desc);
                }
                Mat4 matrix = s < layer.blurMatrices.size() ? layer.blurMatrices[s] : layer.compFromLayer;
                if (plan && plan->hasFold && !layer.blurIncludesFold) matrix = matrix * plan->foldMatrix;
                struct TextSample { FGTexture texture; PipelineHandle pipeline; u64 sampler; Mat4 matrix; Vec4 region; f32 weight; } cap{
                    final.texture, *pipeline, shaders_.sampler(CommonSampler::LinearBorder).id,
                    clip_from_comp(bounds.region.w,bounds.region.h)
                        * Mat4::translation(Vec3{-bounds.region.x,-bounds.region.y,0}) * matrix,
                    Vec4{final.region.x, final.region.y, final.region.w, final.region.h}, 1.f / count};
                const u32 pass = graph_.add_raster_pass("texto-exposicao", PassStage::Composite, integrated,
                    s == 0 ? LoadOp::Clear : LoadOp::Load, Vec4{}, [cap](PassContext& pc) {
                        pc.cmds.bind_pipeline(cap.pipeline);
                        pc.cmds.bind_texture(0, pc.texture(cap.texture), SamplerHandle{cap.sampler});
                        LayerPush push;
                        push.clipFromLayer = cap.matrix; push.region = cap.region;
                        push.uvRect = Vec4{0,0,1,1}; push.params = Vec4{cap.weight,0,0,0};
                        pc.cmds.push_constants(&push, sizeof(push)); pc.cmds.draw(6);
                    });
                graph_.read(pass, final.texture);
            }
            draw.texture = integrated; draw.region = bounds.region;
            draw.compFromLayer = Mat4::identity(); draw.blend = layer.blend;
            draw.opacity = layer.opacity * (plan && plan->hasFold ? plan->foldOpacity : 1.f);
            draw.sampler = shaders_.sampler(CommonSampler::LinearClamp).id;
            return true;
        }
        if (!build_source(layer, i, hasEffects || layer.maskCount > 0, src, framesInFlight_, frameNumber)) {
            // Camada fora deste quadro por recurso ainda não pronto (pipeline
            // compilando, textura a caminho): o próximo quadro tenta de novo.
            mark_incomplete(__FILE__, __LINE__);
            return false;
        }
        const LayerImage raw = src;   // antes das máscaras: base das amostras do eco numa pré-composição
        // Máscaras ANTES dos efeitos (como no AE): o blur vê a borda recortada.
        apply_masks(layer, src, frameNumber);
        LayerImage fin = src;
        // 18/12/2026 (otimização geral): o resultado dos efeitos de uma camada que
        // não mudou desde o quadro anterior vem do cache — arrastar UMA camada num
        // projeto com milhares de efeitos refaz só os efeitos dela.
        u64 fxKey = hasEffects && depth == 0 && layerFxCacheEpoch_ && currentSnap_ == &snap
            ? layer_fx_cache_key(snap, i, src) : 0;
        if (fxKey) {
            // O tamanho do alvo (tela, captura) muda a densidade dos efeitos.
            fxKey ^= (static_cast<u64>(compDesc.width) << 32 | compDesc.height) * 0x9e3779b97f4a7c15ull;
            if (!fxKey) fxKey = 1;
        }
        LayerFxCacheEntry* fxEntry = nullptr;
        if (fxKey) {
            fxEntry = &layerFxCache_[layer.id.pack()];
            fxEntry->lastFrame = frameNumber;
        }
        if (fxEntry && fxEntry->key == fxKey && fxEntry->tex.valid()) {
            if (fxEntry->fgFrame != frameNumber) {
                fxEntry->fg = graph_.import_texture("camada-efeitos-cache", fxEntry->tex, fxEntry->desc);
                fxEntry->fgFrame = frameNumber;
            }
            fin = fxEntry->image;
            fin.texture = fxEntry->fg;
            ++layerFxCacheHits_;
        } else if (hasEffects) {
            const bool incompleteBefore = incomplete_;
            incomplete_ = false;
            (void)EffectGraph::build(snap.plans[i], ctx, src, fin);
            const bool fxIncomplete = incomplete_;
            incomplete_ = incomplete_ || incompleteBefore;
            if (fxEntry) {
                // Guarda no quadro da tela parada (não tocando nem preenchendo a
                // prévia adiante): a cópia custa um passe só da camada refeita.
                if (layerFxCacheStore_ && !fxIncomplete && fin.valid()) {
                    const FGTexture stored = store_layer_fx_cache(*fxEntry, layer.id.pack(), fxKey, fin.texture, ctx, frameNumber);
                    if (stored.valid()) {
                        fxEntry->image = fin;
                        fxEntry->image.texture = FGTexture{};
                        fxEntry->image.history = FGTexture{};
                        fxEntry->image.neighbors = TemporalNeighbors{};
                        fin.texture = stored;
                    }
                }
            }
        }
        draw.texture = fin.texture;
        draw.region = fin.region;
        draw.compFromLayer = layer.compFromLayer;
        draw.opacity = layer.opacity;
        draw.blend = layer.blend;
        draw.sampler = shaders_.sampler(layer.source.kind == LayerSource::Kind::Solid && fin.width == 1
                                        ? CommonSampler::LinearClamp
                                        : layer.sampleFilter == 1 ? CommonSampler::NearestClamp : CommonSampler::LinearBorder).id;
        // AE layers: amostragem bicúbica (layer.frag, blend Normal/Somar de hardware).
        draw.filter = layer.sampleFilter == 2 ? u8{2} : u8{0};
        if (i < snap.plans.size() && snap.plans[i].hasFold) {
            draw.compFromLayer = draw.compFromLayer * snap.plans[i].foldMatrix;
            draw.opacity *= snap.plans[i].foldOpacity;
        }
        // 1.2.4 (bug 1 do Discord): a camada de vídeo deixou de pedir instantes
        // (efeito apagado, desligado ou trocado): as faixas dela saem agora, não
        // 4 s depois (parada, a prévia nem chega à varredura).
        if (!layer.per_sample_content() && layer.source.kind == LayerSource::Kind::Video) {
            std::lock_guard<std::mutex> sl(sliceMutex_);
            const u64 key = layer.id.pack();
            for (auto it = sliceCache_.begin(); it != sliceCache_.end();) {
                if (it->layer != key || it->fgFrame == frameNumber) { ++it; continue; }
                if (it->tex.valid()) backend_->destroy_texture(it->tex);
                it = sliceCache_.erase(it);
            }
        }
        // TIMESLICE: uma faixa por amostra, cada uma com a imagem do SEU
        // instante (máscaras e efeitos da camada aplicados a cada uma),
        // recortada no shader (composite/time_slice.frag) e somada num alvo do
        // tamanho da composição. Sem interpolar, cada pixel recebe uma amostra
        // de peso 1; com interpolar, duas cujos pesos somam 1.
        if (layer.per_sample_content()
            && (layer.source.kind == LayerSource::Kind::Video || layer.source.kind == LayerSource::Kind::Nested)) {
            // Tempo amplo: a mesma busca por instante, desenhada inteira
            // (composite_layer.frag com o peso) em vez de recortada na faixa.
            const bool wide = layer.temporal.front().slice.w <= 0.0f;
            // Deslocamento no tempo: os níveis com o peso de cada pixel tirado
            // do mapa (composite/time_displace.frag), na mesma soma.
            const bool displace = !wide && layer.temporal.front().displace.x > 0.5f;
            const FGTexture currentImage = draw.texture;   // o quadro de agora (o mapa "a própria camada")
            auto pSlice = shaders_.pipeline(PipelineKey::graphics(ShaderId::composite_layer_vert,
                wide ? ShaderId::composite_layer_frag
                     : displace ? ShaderId::composite_time_displace_frag : ShaderId::composite_time_slice_frag,
                kWorkFormat, true, BlendMode::Add));
            const u32 k = static_cast<u32>(layer.temporal.size());
            FGTexture* perSample = pSlice.ok() ? arena_.alloc_array<FGTexture>(k) : nullptr;
            if (!perSample) { mark_incomplete(__FILE__, __LINE__); return true; }
            const bool video = layer.source.kind == LayerSource::Kind::Video;
            const u64 sliceKey = layer.id.pack();
            const u32 maxTexSlice = std::min<u32>(backend_->capabilities().maxTexture2D, 8192);
            u32 sw = std::max(1u, static_cast<u32>(std::ceil(static_cast<f32>(layer.source.width) * layer.texelScale)));
            u32 sh = std::max(1u, static_cast<u32>(std::ceil(static_cast<f32>(layer.source.height) * layer.texelScale)));
            if (sw > maxTexSlice || sh > maxTexSlice) {
                const f32 r = static_cast<f32>(maxTexSlice) / static_cast<f32>(std::max(sw, sh));
                sw = std::max(1u, static_cast<u32>(static_cast<f32>(sw) * r));
                sh = std::max(1u, static_cast<u32>(static_cast<f32>(sh) * r));
            }
            // 0.5.3 ("Timeslice cannot render export at 1080p"): cada instante
            // guardado é a fonte inteira em RGBA16F (1080p = 16 MB; 12 faixas =
            // 190 MB, 32 = 506 MB), fora do orçamento do export. No aparelho a
            // GPU acabava no meio do quadro, a recuperação jogava fora todas as
            // faixas e o mesmo pico voltava: só o degrau de 720p passava. Agora
            // os instantes que um quadro usa cabem em `sliceCacheBudget_` (o
            // export passa uma parte do orçamento dele): acima disso as faixas
            // perdem densidade, nunca o quadro. A conta usa o número de faixas
            // (estável de um quadro para o outro; interpolar soma 1 instante),
            // então o tamanho guardado não oscila.
            if (video) {
                const f32 bands = layer.temporal.front().slice.w;
                const u64 slots = bands > 0.0f ? static_cast<u64>(bands) + 1u : static_cast<u64>(k);
                const u64 need = slots * sw * sh * 8u;
                if (need > sliceCacheBudget_) {
                    const f64 r = std::sqrt(static_cast<f64>(sliceCacheBudget_) / static_cast<f64>(need));
                    sw = std::max(16u, static_cast<u32>(static_cast<f64>(sw) * r));
                    sh = std::max(16u, static_cast<u32>(static_cast<f64>(sh) * r));
                }
            }
            TextureDesc sd;
            sd.width = sw; sd.height = sh; sd.format = kWorkFormat;
            sd.sampled = true; sd.renderTarget = true; sd.debugName = "timeslice-faixa";
            // 1.2.4 (bug 1 do Discord: TimeSlice e Tempo amplo fechavam o app,
            // Jetsam no iPhone): cada conversão sobe a fonte INTEIRA em planos
            // próprios (4K NV12 = 12 MB, P010 = 25 MB, mais a cópia de envio) e
            // o orçamento acima só conta a faixa já reduzida. Na prévia parada
            // cada amostra que faltava convertia o MESMO quadro aproximado de
            // novo, e o export convertia todos os quadros exatos que o decoder
            // tinha: o Tempo amplo 30+30 em 4K pedia +6 GB no 1o quadro (medido
            // em TemporalEffectsMemoryGpu). Agora: (1) por quadro, no máximo
            // `kSliceConvertBytes` de planos por camada (pelo menos uma
            // conversão; o resto fica para o render seguinte, o quadro sai
            // incompleto e a prévia/o export refazem); (2) o mesmo quadro
            // aproximado é convertido uma vez só; (3) os planos de upload são
            // por conversão do quadro, não por amostra (no máximo os do teto).
            constexpr u64 kSliceConvertBytes = 64ull << 20;
            u64 convertBytes = 0;
            u32 conversions = 0;
            constexpr u32 kApproxSlots = 8;
            const DecodedFrame* approxFrame[kApproxSlots]{};
            FGTexture approxImage[kApproxSlots]{};
            u32 approxCount = 0;
            const auto admitConversion = [&](const DecodedFrame& f) noexcept {
                const u64 px = static_cast<u64>(f.width) * f.height;
                const u64 bytes = f.format == PixelFormat::RGBA16F ? px * 8u
                                : f.format == PixelFormat::RGBA8 ? px * 4u
                                : f.format == PixelFormat::P010 ? px * 3u : px * 3u / 2u;
                if (convertBytes > 0 && convertBytes + bytes > kSliceConvertBytes) return false;
                convertBytes += bytes;
                return true;
            };
            const auto convertedThisFrame = [&](i64 us) noexcept {
                std::lock_guard<std::mutex> sl(sliceMutex_);
                for (const SliceTexture& e : sliceCache_)
                    if (e.layer == sliceKey && e.us == us && e.tex.valid() && e.fgFrame == frameNumber
                        && e.w == sw && e.h == sh) return true;
                return false;
            };
            // 1.2.4: na pré-composição cada instante é um alvo do tamanho da
            // filha, todos vivos até o passe que soma (Tempo amplo 30+30 em
            // 1080p = 61 alvos, ~1 GB). Acima de `sliceCacheBudget_` os alvos
            // dos instantes perdem densidade, como as faixas do vídeo.
            f32 nestedScale = 1.0f;
            if (!video && currentSnap_) {
                u64 need = 0;
                for (u32 s = 0; s < k; ++s) {
                    const u32 n = layer.temporal[s].nested;
                    if (n == ~0u || n == layer.source.nestedIndex || n >= currentSnap_->nested.size() || !currentSnap_->nested[n]) continue;
                    bool seen = false;
                    for (u32 p = 0; p < s && !seen; ++p) seen = layer.temporal[p].nested == n;
                    if (seen) continue;
                    const FrameSnapshot& c = *currentSnap_->nested[n];
                    const u64 cw = static_cast<u64>(c.compWidth) * compTargetW_ / std::max(1u, currentSnap_->compWidth);
                    const u64 ch = static_cast<u64>(c.compHeight) * compTargetH_ / std::max(1u, currentSnap_->compHeight);
                    need += cw * ch * 8u;
                }
                if (need > sliceCacheBudget_)
                    nestedScale = static_cast<f32>(std::sqrt(static_cast<f64>(sliceCacheBudget_) / static_cast<f64>(need)));
            }
            for (u32 s = 0; s < k; ++s) {
                perSample[s] = draw.texture;
                const RenderLayer::TemporalSample& sample = layer.temporal[s];
                FGTexture image{};
                if (video) {
                    bool convert = false;
                    if (sample.frame && sample.sourceUs >= 0 && !convertedThisFrame(sample.sourceUs)
                        && !admitConversion(*sample.frame.get())) {
                        // 1.2.4: passou do teto de conversões deste quadro. Fica para
                        // o próximo render (o decoder ainda tem o quadro ou o pede de
                        // novo); este sai incompleto, como a faixa que ainda não chegou.
                    } else if (sample.frame && sample.sourceUs >= 0) {
                        // Quadro exato novo: vira textura persistente da faixa.
                        std::lock_guard<std::mutex> sl(sliceMutex_);
                        SliceTexture* entry = nullptr;
                        for (SliceTexture& e : sliceCache_) if (e.layer == sliceKey && e.us == sample.sourceUs) entry = &e;
                        if (entry && (entry->w != sw || entry->h != sh)) {
                            backend_->destroy_texture(entry->tex);
                            *entry = SliceTexture{};
                            entry->layer = sliceKey; entry->us = sample.sourceUs;
                        }
                        if (!entry) {
                            sliceCache_.push_back(SliceTexture{});
                            entry = &sliceCache_.back();
                            entry->layer = sliceKey; entry->us = sample.sourceUs;
                        }
                        if (!entry->tex.valid()) {
                            auto t = backend_->create_texture(sd);
                            if (t.ok()) { entry->tex = *t; entry->w = sw; entry->h = sh; }
                            // 0.5.3: faixa sem textura é falta de MEMÓRIA (a escada do
                            // export desce), não "incompleto" (esperava até o vigia).
                            else mark_incomplete_memory(__FILE__, __LINE__);
                        }
                        if (entry->tex.valid()) {
                            entry->lastFrame = frameNumber;
                            if (entry->fgFrame == frameNumber) image = entry->fg;   // mesma faixa duas vezes
                            else {
                                image = graph_.import_texture("timeslice-faixa", entry->tex, sd);
                                entry->fg = image; entry->fgFrame = frameNumber;
                                entry->created = frameNumber;
                                sliceGraphFrame_ = frameNumber;
                                convert = true;
                            }
                        }
                    } else if (sample.frame) {
                        // Aproximado (prévia): transitório, nunca guardado. O
                        // quadro não entra no cache da prévia como pronto e,
                        // parado, fica incompleto (finish_render).
                        // 1.2.4: as amostras que faltam recebem quase sempre o MESMO
                        // quadro (o mais próximo que o decoder tem): uma conversão só.
                        for (u32 a = 0; a < approxCount; ++a)
                            if (approxFrame[a] == sample.frame.get()) { image = approxImage[a]; break; }
                        if (!image.valid() && approxCount < kApproxSlots && admitConversion(*sample.frame.get())) {
                            image = graph_.create_texture("timeslice-aproximada", sd);
                            convert = true;
                        }
                        sliceApprox_ = true;
                    } else {
                        // Já convertida antes: só importa.
                        bool resample = false;
                        {
                            std::lock_guard<std::mutex> sl(sliceMutex_);
                            for (SliceTexture& e : sliceCache_) {
                                if (e.layer != sliceKey || e.us != sample.sourceUs || !e.tex.valid()) continue;
                                e.lastFrame = frameNumber;
                                if (e.fgFrame != frameNumber) {
                                    TextureDesc ed = sd;
                                    ed.width = e.w; ed.height = e.h;
                                    e.fg = graph_.import_texture("timeslice-faixa", e.tex, ed);
                                    e.fgFrame = frameNumber;
                                }
                                image = e.fg;
                                resample = e.w != sw || e.h != sh;
                                break;
                            }
                        }
                        if (resample) {
                            // Densidade mudou (AUTO, refino parado, zoom): a faixa
                            // guardada é o instante CERTO noutra resolução. Destruir
                            // e pedir ao decoder fazia o refino e o render seguinte
                            // (na densidade de antes) desfazerem um ao outro sem
                            // fim; reamostrar para o tamanho pedido basta.
                            const FGTexture stored = image;
                            const Vec4 copyMap{1.0f, 1.0f, 0.0f, 0.0f};
                            image = graph_.create_texture("timeslice-reamostrada", sd);
                            if (ctx.fullscreen_pass("timeslice-reamostrada", PassStage::Decode, image, ShaderId::common_copy_frag,
                                    {PassTexture{stored, {}, CommonSampler::LinearClamp}}, &copyMap, sizeof(copyMap)) == kInvalidIndex)
                                image = FGTexture{};
                        }
                    }
                    if (convert) {
                        // Planos de upload por conversão (1.2.4), não por amostra.
                        sliceSalt_ = 0x511CE00000ull + conversions++;
                        const bool built = build_video_source(layer, i, sw, sh, image, frameNumber, sample.frame.get());
                        sliceSalt_ = 0;
                        if (built && sample.sourceUs < 0 && approxCount < kApproxSlots) {
                            approxFrame[approxCount] = sample.frame.get();
                            approxImage[approxCount++] = image;
                        }
                        if (!built) {
                            image = FGTexture{};
                            // 0.5.3: a faixa guardada nunca foi escrita. Deixada no cache,
                            // `has_slice_texture` a dava como pronta e o instante não era
                            // pedido de novo (faixa preta/lixo no export).
                            if (sample.sourceUs >= 0) {
                                std::lock_guard<std::mutex> sl(sliceMutex_);
                                for (SliceTexture& e : sliceCache_)
                                    if (e.layer == sliceKey && e.us == sample.sourceUs && e.created == frameNumber && e.tex.valid()) {
                                        backend_->destroy_texture(e.tex);
                                        e.tex = TextureHandle{};
                                    }
                            }
                        }
                        else if (sample.frame->hardwareBuffer) framesInFlight_.push_back(sample.frame);
                    }
                    if (!image.valid()) { mark_incomplete(__FILE__, __LINE__); continue; }
                } else {
                    const u32 n = sample.nested;
                    if (n == ~0u || n == layer.source.nestedIndex) continue;
                    g_nestedSampleScale = nestedScale;
                    const bool composed = compose_nested_target(*currentSnap_, n, frameNumber);
                    g_nestedSampleScale = 1.0f;
                    if (!composed) { mark_incomplete(__FILE__, __LINE__); continue; }
                    const FrameSnapshot* other = currentSnap_ && n < currentSnap_->nested.size() ? currentSnap_->nested[n].get() : nullptr;
                    if (!other || !other->target.valid()) { mark_incomplete(__FILE__, __LINE__); continue; }
                    image = other->target;
                }
                LayerImage sampleImg = raw;
                sampleImg.texture = image;
                // Os vizinhos do Aprimorar são do quadro de agora, não deste instante.
                sampleImg.neighbors = TemporalNeighbors{};
                if (video) { sampleImg.width = sw; sampleImg.height = sh; }
                else if (nestedScale < 1.0f) {
                    const TextureDesc& d = graph_.desc(image);
                    sampleImg.width = d.width; sampleImg.height = d.height;
                }
                apply_masks(layer, sampleImg, frameNumber);
                LayerImage sampleFin = sampleImg;
                if (hasEffects) (void)EffectGraph::build(snap.plans[i], ctx, sampleImg, sampleFin);
                perSample[s] = sampleFin.texture;
            }
            // Orçamento das faixas guardadas (`sliceCacheBudget_`, 384 MB na
            // prévia); saem primeiro as que este quadro não usou (refeitas pelo
            // decoder se voltarem a ser pedidas).
            {
                std::lock_guard<std::mutex> sl(sliceMutex_);
                u64 bytes = 0;
                for (const SliceTexture& e : sliceCache_) if (e.tex.valid()) bytes += static_cast<u64>(e.w) * e.h * 8u;
                while (bytes > sliceCacheBudget_) {
                    auto oldest = sliceCache_.end();
                    for (auto it = sliceCache_.begin(); it != sliceCache_.end(); ++it)
                        if (it->tex.valid() && it->lastFrame < frameNumber && (oldest == sliceCache_.end() || it->lastFrame < oldest->lastFrame)) oldest = it;
                    if (oldest == sliceCache_.end()) break;
                    bytes -= std::min<u64>(bytes, static_cast<u64>(oldest->w) * oldest->h * 8u);
                    backend_->destroy_texture(oldest->tex);
                    sliceCache_.erase(oldest);
                }
                sliceCache_.erase(std::remove_if(sliceCache_.begin(), sliceCache_.end(),
                    [](const SliceTexture& e) { return !e.tex.valid(); }), sliceCache_.end());
                heavyStats_.sliceCacheBytes = bytes;
                heavyStats_.lastSliceWidth = sw;
                heavyStats_.lastSliceHeight = sh;
            }
            const Mat4 fold = (i < snap.plans.size() && snap.plans[i].hasFold) ? snap.plans[i].foldMatrix : Mat4::identity();
            // Eixo das faixas em uv da região: a projeção do retângulo inteiro
            // na direção pedida (px) cobre exatamente [0, 1].
            const Vec4 dir = layer.temporal.front().slice;
            const f32 rw = std::max(1e-3f, draw.region.w), rh = std::max(1e-3f, draw.region.h);
            const f32 denom = std::max(1e-6f, rw * std::fabs(dir.x) + rh * std::fabs(dir.y));
            const Vec2 axis{rw * dir.x / denom, rh * dir.y / denom};
            TextureDesc accDesc = compDesc;
            accDesc.transferSrc = false;
            const FGTexture acc = graph_.create_texture("timeslice", accDesc);
            struct SlicePush { Mat4 clipFromLayer; Vec4 region; Vec4 uvRect; Vec4 params; Vec4 slice; };
            static_assert(sizeof(SlicePush) <= binding::kPushConstantBytes, "push constants do time_slice.frag");
            // O mapa do Deslocamento no tempo: a camada do mapa (desenhada antes,
            // do tamanho da composição) ou o quadro de agora da própria camada.
            FGTexture mapTex = currentImage;
            bool mapInComp = false;
            Vec4 displaceInfo{};
            if (displace) {
                displaceInfo = layer.temporal.front().displace;
                if (displaceInfo.y < 0.5f) {
                    const LayerImage* map = ctx.layer_input(layer.timeDisplaceMap);
                    if (map && map->texture.valid()) { mapTex = map->texture; mapInComp = true; }
                    else displaceInfo.y = 1.0f;   // mapa ainda não desenhado (laço A↔B): a própria camada
                }
            }
            struct Cap {
                const RenderLayer* layer; Mat4 fold; u32 k; PipelineHandle p; u64 sampler; Rect region;
                f32 w, h; const FGTexture* perSample; Vec2 axis; bool wide; bool displace; FGTexture map;
                Vec4 displaceInfo; bool mapInComp; u64 mapSampler;
            } cap{&layer, fold, k, *pSlice, draw.sampler, draw.region, compW, compH, perSample, axis, wide,
                  displace, mapTex, displaceInfo, mapInComp, shaders_.sampler(CommonSampler::LinearClamp).id};
            const u32 pass = graph_.add_raster_pass(wide ? "tempo-amplo" : "timeslice", PassStage::Composite, acc, LoadOp::Clear,
                                                    Vec4{0, 0, 0, 0}, [cap](PassContext& pc) {
                const Mat4 clip = clip_from_comp(cap.w, cap.h);
                pc.cmds.bind_pipeline(cap.p);
                if (cap.displace) pc.cmds.bind_texture(1, pc.texture(cap.map), SamplerHandle{cap.mapSampler});
                for (u32 s = 0; s < cap.k; ++s) {
                    const auto& sample = cap.layer->temporal[s];
                    pc.cmds.bind_texture(0, pc.texture(cap.perSample[s]), SamplerHandle{cap.sampler});
                    if (cap.displace) {
                        // params = mapa, nível, número de níveis, opções (1 inverter, 2 suavizar, 4 mapa na composição).
                        SlicePush push;
                        push.clipFromLayer = clip * (sample.m * cap.fold);
                        push.region = Vec4{cap.region.x, cap.region.y, cap.region.w, cap.region.h};
                        push.uvRect = Vec4{0.0f, 0.0f, 1.0f, 1.0f};
                        push.params = Vec4{cap.displaceInfo.y, sample.slice.z, sample.slice.w,
                                           (cap.displaceInfo.z > 0.5f ? 1.0f : 0.0f) + (cap.displaceInfo.w > 0.5f ? 2.0f : 0.0f)
                                           + (cap.mapInComp ? 4.0f : 0.0f)};
                        push.slice = Vec4{0.0f, 0.0f, 0.0f, 0.0f};
                        pc.cmds.push_constants(&push, sizeof(push));
                        pc.cmds.draw(6);
                        continue;
                    }
                    if (cap.wide) {
                        LayerPush push;
                        push.clipFromLayer = clip * (sample.m * cap.fold);
                        // Máscara de canal: os efeitos de tempo do pacote (RGB no tempo, rastro colorido).
                        push.params = Vec4{sample.weight, sample.mask.x, sample.mask.y, sample.mask.z};
                        push.region = Vec4{cap.region.x, cap.region.y, cap.region.w, cap.region.h};
                        push.uvRect = Vec4{0.0f, 0.0f, 1.0f, 1.0f};
                        pc.cmds.push_constants(&push, sizeof(push));
                        pc.cmds.draw(6);
                        continue;
                    }
                    SlicePush push;
                    push.clipFromLayer = clip * (sample.m * cap.fold);
                    push.region = Vec4{cap.region.x, cap.region.y, cap.region.w, cap.region.h};
                    push.uvRect = Vec4{0.0f, 0.0f, 1.0f, 1.0f};
                    push.params = Vec4{sample.weight, 0, 0, 0};
                    push.slice = Vec4{cap.axis.x, cap.axis.y, sample.slice.z, sample.slice.w};
                    pc.cmds.push_constants(&push, sizeof(push));
                    pc.cmds.draw(6);
                }
            });
            for (u32 s = 0; s < k; ++s) {
                bool seen = false;
                for (u32 r = 0; r < s && !seen; ++r) seen = perSample[r] == perSample[s];
                if (!seen) graph_.read(pass, perSample[s]);
            }
            if (displace) {
                bool seen = false;
                for (u32 r = 0; r < k && !seen; ++r) seen = perSample[r] == mapTex;
                if (!seen) graph_.read(pass, mapTex);
            }
            draw.texture = acc;
            draw.region = Rect{0, 0, compW, compH};
            draw.compFromLayer = Mat4::identity();
            draw.sampler = shaders_.sampler(CommonSampler::LinearClamp).id;
            return true;
        }
        if (!layer.blurMatrices.empty() || !layer.temporal.empty()) {
            // Acumula as amostras no tempo (pré-multiplicadas, com peso, soma
            // aditiva) num alvo do tamanho da composição: desfoque = média
            // (peso 1/K); eco = soma com queda; RGB = um canal por amostra.
            // AE 2026: o operador do eco troca a mistura FIXA das amostras —
            // máximo/mínimo (Lighten/Darken = operação max/min do hardware),
            // tela, "sobre" (compor atrás/na frente) ou média. Somar (0) é o de
            // sempre: mesmo pipeline, mesma ordem, mesmos pesos.
            const u8 echoOp = !layer.temporal.empty() && !layer.per_sample_content() ? layer.temporal.front().echoOp : u8{0};
            const BlendMode accBlend = echoOp == 1 ? BlendMode::Lighten : echoOp == 2 ? BlendMode::Darken
                                     : echoOp == 3 ? BlendMode::Screen : (echoOp == 4 || echoOp == 5) ? BlendMode::Normal
                                     : BlendMode::Add;
            auto pAdd = shaders_.pipeline(PipelineKey::graphics(
                ShaderId::composite_layer_vert, ShaderId::composite_layer_frag, kWorkFormat, true, accBlend));
            if (pAdd.ok()) {
                const bool temporal = !layer.temporal.empty();
                const u32 k = static_cast<u32>(temporal ? layer.temporal.size() : layer.blurMatrices.size());
                const Mat4 fold = (i < snap.plans.size() && snap.plans[i].hasFold && !(layer.blurIncludesFold && layer.temporal.empty()))
                                ? snap.plans[i].foldMatrix : Mat4::identity();
                MotionBlurBounds bounds{Rect{0,0,compW,compH}, compDesc.width, compDesc.height};
                // The transformed source/effect rectangle encloses every pixel
                // emitted by a sample. Crop its union on the output pixel grid;
                // do not reduce sample count, exposure duration or weights.
                if (motionBlurCropEnabled_ && !temporal)
                    bounds = motion_blur_bounds(draw.region, layer.blurMatrices, fold,
                        snap.compWidth, snap.compHeight, compDesc.width, compDesc.height);
                TextureDesc accDesc = compDesc;
                accDesc.width = bounds.width; accDesc.height = bounds.height;
                accDesc.transferSrc = false;
                const FGTexture acc = graph_.create_texture("desfoque de movimento", accDesc);
                // ECO NUMA PRÉ-COMPOSIÇÃO: cada amostra é a filha NAQUELE
                // instante (com as máscaras e os efeitos da camada), não a
                // imagem de agora repetida — que somava N cópias iguais.
                FGTexture* perSample = nullptr;
                if (temporal && layer.source.kind == LayerSource::Kind::Nested && currentSnap_) {
                    perSample = arena_.alloc_array<FGTexture>(k);
                    for (u32 s = 0; perSample && s < k; ++s) {
                        perSample[s] = draw.texture;
                        const u32 n = layer.temporal[s].nested;
                        if (n == ~0u || n == layer.source.nestedIndex) continue;
                        if (!compose_nested_target(*currentSnap_, n, frameNumber)) { mark_incomplete(__FILE__, __LINE__); continue; }
                        const FrameSnapshot* other = n < currentSnap_->nested.size() ? currentSnap_->nested[n].get() : nullptr;
                        if (!other || !other->target.valid()) { mark_incomplete(__FILE__, __LINE__); continue; }
                        LayerImage sample = raw;
                        sample.texture = other->target;
                        sample.neighbors = TemporalNeighbors{};   // os vizinhos são do quadro de agora
                        apply_masks(layer, sample, frameNumber);
                        LayerImage sampleFin = sample;
                        if (hasEffects) (void)EffectGraph::build(snap.plans[i], ctx, sample, sampleFin);
                        perSample[s] = sampleFin.texture;
                    }
                }
                // Eco "mesclar": a média ponderada (pesos somam 1). Eco "mínimo":
                // o alvo começa no alto e cada amostra zera o que NÃO cobre (faixas
                // de opacidade 0 em volta), para o vazio de uma cópia contar como
                // 0, como nos outros operadores.
                f32 echoNorm = 1.0f;
                if (echoOp == 6) {
                    f32 sum = 0.0f;
                    for (const auto& t : layer.temporal) sum += t.weight;
                    echoNorm = sum > 1e-6f ? 1.0f / sum : 1.0f;
                }
                const bool echoMin = echoOp == 2;
                PipelineHandle pMotion{};
                if (!temporal && k > 1) {
                    auto batch = shaders_.pipeline(PipelineKey::graphics(ShaderId::composite_layer_motion_vert,
                        ShaderId::composite_layer_frag, kWorkFormat, true, BlendMode::Add));
                    if (batch.ok()) pMotion = *batch;
                }
                struct Cap {
                    const RenderLayer* layer; Mat4 fold; u32 k; PipelineHandle p, motion; FGTexture src; u64 sampler; Rect region;
                    Rect bounds; const FGTexture* perSample; f32 norm; bool reverse; bool cover;
                } cap{&layer, fold, k, *pAdd, pMotion, draw.texture, draw.sampler, draw.region, bounds.region, perSample,
                      echoNorm, echoOp == 4, echoMin};
                const u32 pass = graph_.add_raster_pass("desfoque de movimento", PassStage::Composite, acc, LoadOp::Clear,
                                                        echoMin ? Vec4{60000.0f, 60000.0f, 60000.0f, 60000.0f} : Vec4{0, 0, 0, 0},
                                                        [cap](PassContext& pc) {
                    const Mat4 clip = clip_from_comp(cap.bounds.w, cap.bounds.h)
                        * Mat4::translation(Vec3{-cap.bounds.x, -cap.bounds.y, 0});
                    if (cap.motion.valid()) {
                        pc.cmds.bind_pipeline(cap.motion);
                        pc.cmds.bind_texture(0, pc.texture(cap.src), SamplerHandle{cap.sampler});
                        LayerPush push{};
                        push.region = Vec4{cap.region.x, cap.region.y, cap.region.w, cap.region.h};
                        push.uvRect = Vec4{0, 0, 1, 1};
                        push.params = Vec4{1.0f / static_cast<f32>(cap.k), 0, 0, 0};
                        pc.cmds.push_constants(&push, sizeof(push));
                        std::array<Mat4, kMotionTransformBatch> matrices;
                        for (u32 begin = 0; begin < cap.k; begin += kMotionTransformBatch) {
                            const u32 count = std::min(kMotionTransformBatch, cap.k - begin);
                            for (u32 s = 0; s < count; ++s)
                                matrices[s] = clip * (cap.layer->blurMatrices[begin + s] * cap.fold);
                            pc.cmds.set_uniforms(matrices.data(), sizeof(matrices));
                            pc.cmds.draw(6, count);
                        }
                        return;
                    }
                    pc.cmds.bind_pipeline(cap.p);
                    pc.cmds.bind_texture(0, pc.texture(cap.src), SamplerHandle{cap.sampler});
                    for (u32 j = 0; j < cap.k; ++j) {
                        // Compor atrás: a mais velha primeiro, a de agora por cima.
                        const u32 s = cap.reverse ? cap.k - 1 - j : j;
                        if (cap.perSample) pc.cmds.bind_texture(0, pc.texture(cap.perSample[s]), SamplerHandle{cap.sampler});
                        LayerPush push;
                        // The snapshot stays alive through graph execution. Use
                        // its samples directly, without another per-layer copy.
                        if (!cap.layer->temporal.empty()) {
                            const auto& sample = cap.layer->temporal[s];
                            push.clipFromLayer = clip * (sample.m * cap.fold);
                            push.params = Vec4{sample.weight * cap.norm, sample.mask.x, sample.mask.y, sample.mask.z};
                        } else {
                            push.clipFromLayer = clip * (cap.layer->blurMatrices[s] * cap.fold);
                            push.params = Vec4{1.0f / static_cast<f32>(cap.k), 0, 0, 0};
                        }
                        push.region = Vec4{cap.region.x, cap.region.y, cap.region.w, cap.region.h};
                        push.uvRect = Vec4{0.0f, 0.0f, 1.0f, 1.0f};
                        if (cap.cover) {
                            // Fora da caixa da cópia: quatro faixas com opacidade 0 (o
                            // shader devolve 0) que, no mínimo, zeram o que ela não
                            // cobre. 64 caixas de cada lado cobrem o quadro em qualquer
                            // escala usual. A caixa em si vai abaixo, com o amostrador
                            // de sempre (texturas pequenas esticadas não esmaecem).
                            constexpr f32 kE = 64.0f;
                            const Rect r = cap.region;
                            const Vec4 strips[4] = {
                                Vec4{r.x - r.w * kE, r.y - r.h * kE, r.w * kE, r.h * (2.0f * kE + 1.0f)},
                                Vec4{r.x + r.w, r.y - r.h * kE, r.w * kE, r.h * (2.0f * kE + 1.0f)},
                                Vec4{r.x, r.y - r.h * kE, r.w, r.h * kE},
                                Vec4{r.x, r.y + r.h, r.w, r.h * kE},
                            };
                            LayerPush zero = push;
                            zero.params = Vec4{0.0f, 0.0f, 0.0f, 0.0f};
                            for (const Vec4& strip : strips) {
                                zero.region = strip;
                                pc.cmds.push_constants(&zero, sizeof(zero));
                                pc.cmds.draw(6);
                            }
                        }
                        pc.cmds.push_constants(&push, sizeof(push));
                        pc.cmds.draw(6);
                    }
                });
                graph_.read(pass, draw.texture);
                if (perSample) for (u32 s = 0; s < k; ++s) if (perSample[s] != draw.texture) graph_.read(pass, perSample[s]);
                draw.texture = acc;
                draw.region = bounds.region;
                draw.compFromLayer = Mat4::identity();
                draw.sampler = shaders_.sampler(CommonSampler::LinearClamp).id;
            } else mark_incomplete(__FILE__, __LINE__);
        }
        return true;
    };
    // Camadas lidas como IMAGEM por efeitos (o mapa do Mapa de deslocamento):
    // antes de tudo, cada uma sozinha num alvo do tamanho da composição, no
    // mesmo instante. Só depois de todas desenhadas elas viram entrada — um
    // mapa que aponta de volta para quem o lê (A↔B) não entra em laço: lá
    // dentro a outra ainda não existe e o efeito devolve a imagem intacta.
    std::vector<EffectBuildContext::LayerInput> layerInputs;
    {
        std::vector<u64> wanted, wantedSources, effectMaps;
        for (u32 i = 0; i < snap.plans.size() && i < snap.layers.size(); ++i) {
            for (const EffectEval& ev : snap.plans[i].evals) {
                for (u32 slot = 0; ev.effect && slot < ev.effect->input_layer_count(); ++slot) {
                    const i32 k = ev.effect->input_layer_param_at(slot);
                    if (k < 0 || static_cast<u32>(k) >= ev.count || !ev.values[k].ref) continue;
                    if (ev.effect->own_layer_reads_input()
                        && same_layer_reference(ev.values[k].ref, snap.layers[i].id)) {
                        // A própria camada é o mesmo que "Nenhuma (esta camada)":
                        // o efeito lê a imagem que chega a ele.
                        snap.plans[i].values[ev.valueOffset + static_cast<u32>(k)].ref = 0;
                        continue;
                    }
                    auto& requests = ev.effect->input_layer_uses_source(slot) ? wantedSources : wanted;
                    requests.push_back(ev.values[k].ref);
                    effectMaps.push_back(ev.values[k].ref);
                }
            }
        }
        // O mapa do Deslocamento no tempo (declarativo: não está nos planos).
        for (const RenderLayer& layer : snap.layers) if (layer.timeDisplaceMap) wanted.push_back(layer.timeDisplaceMap);
        // 0.3.6 TEXTURA DO MATERIAL: a camada que cobre um material de objeto
        // 3D, desenhada aqui (antes de qualquer cena) e lida pelo passe 3D. O
        // filtro abaixo deixa de fora o que mora numa cena (plano 2D em 3D,
        // partícula na cena): a cena leria a própria saída — ciclo no grafo.
        // Uma imagem velha (de outro grafo) nunca sobra na instância.
        auto each_material_texture = [&](auto&& fn) {
            for (scene3d::SceneFrame& scene : snap.scenes) {
                for (scene3d::SceneInstance& inst : scene.instances) for (auto& t : inst.materialTextures) fn(t);
                for (scene3d::SceneFrame& sub : scene.blurFrames)
                    for (scene3d::SceneInstance& inst : sub.instances) for (auto& t : inst.materialTextures) fn(t);
            }
        };
        each_material_texture([&](scene3d::SceneMaterialTexture& t) {
            t.layerImage = FGTexture{};
            if (t.sourceLayer) wanted.push_back(t.sourceLayer);
        });
        std::vector<u64> sceneInputs;
        const auto contains_input = [](std::span<const u64> refs, LayerId id) {
            for (const u64 ref : refs) {
                const LayerId target = LayerId::unpack(ref);
                if (target == id || ((id.index & 0x40000000u) && target.generation == id.generation
                    && (target.index & 0xFFFFu) == (id.index & 0xFFFFu))) return true;
            }
            return false;
        };
        for (u32 i = 0; i < snap.layers.size() && (!wanted.empty() || !wantedSources.empty()); ++i) {
            const RenderLayer& layer = snap.layers[i];
            if ((layer.source.kind == LayerSource::Kind::Image || layer.source.kind == LayerSource::Kind::Video)
                && contains_input(wantedSources, layer.id)) {
                LayerImage source;
                if (build_source(layer, i, false, source, framesInFlight_, frameNumber) && source.valid())
                    layerInputs.push_back({layer.id.pack(), source, true});
                else
                    mark_incomplete(__FILE__, __LINE__);
            }
            if (layer.planeGroup >= 0 || layer.particle.inScene || layer.source.kind == LayerSource::Kind::Adjustment) continue;
            EffectBuildContext::LayerInput probe;
            probe.layer = layer.id.pack();
            if (!contains_input(wanted, layer.id)) continue;
            CompositeDraw d;
            if (!make_draw(i, d)) continue;
            // Efeito que lê a camada (mapa do deslocamento etc.): como no AE, a
            // opacidade da camada não entra no mapa — escondida pela opacidade
            // ela ainda desloca. A textura de material segue a opacidade.
            if (contains_input(effectMaps, layer.id)) d.opacity = 1.0f;
            const FGTexture t = draw_to_comp(d, compDesc, compW, compH, "camada-de-entrada");
            if (!t.valid()) continue;
            probe.image = LayerImage{t, Rect{0.0f, 0.0f, compW, compH}, compDesc.width, compDesc.height};
            layerInputs.push_back(probe);
            if (layer.source.kind == LayerSource::Kind::Scene3D) sceneInputs.push_back(probe.layer);
        }
        each_material_texture([&](scene3d::SceneMaterialTexture& t) {
            if (!t.sourceLayer) return;
            const LayerId a = LayerId::unpack(t.sourceLayer);
            for (const EffectBuildContext::LayerInput& in : layerInputs) {
                if (in.sourceOnly) continue;
                // Uma cena 3D nunca vira textura de outra (o grupo leria a si mesmo).
                if (std::find(sceneInputs.begin(), sceneInputs.end(), in.layer) != sceneInputs.end()) continue;
                const LayerId b = LayerId::unpack(in.layer);
                if (in.layer == t.sourceLayer || ((b.index & 0x40000000u) && a.generation == b.generation
                                                  && (a.index & 0xFFFFu) == (b.index & 0xFFFFu))) {
                    t.layerImage = in.image.texture;
                    break;
                }
            }
        });
    }
    ctx.set_layer_inputs(layerInputs);
    // Stage after resolving plane and material inputs. A depth-dependent
    // shader in either input path would create a scene dependency cycle.
    const auto [fullPluginDepth, halfPluginDepth] = plugin_depth_requests(snap);
    if (fullPluginDepth || halfPluginDepth) {
        auto* prepared = arena_.alloc_array<LayerImage>(snap.scenes.size());
        if (prepared) {
            std::fill_n(prepared, snap.scenes.size(), LayerImage{});
            FGTexture combined{};
            Mat4 clipFromWorld;
            EffectSceneDepth binding;
            bool usable = true;
            for (u32 i = 0; i < snap.layers.size(); ++i) {
                const auto& layer = snap.layers[i];
                const u32 group = layer.source.sceneGroup;
                if (layer.source.kind != LayerSource::Kind::Scene3D || group >= snap.scenes.size() ||
                    prepared[group].valid()) continue;
                const auto& scene = snap.scenes[group];
                if (scene.instances.empty() && groupPlanes_[group].empty()) continue;
                FGTexture surface{};
                if (!build_source(layer, i, true, prepared[group], framesInFlight_, frameNumber,
                                  kInvalidIndex, &surface) || !surface.valid()) {
                    usable = false;
                    break;
                }
                const auto& camera = scene.camera;
                const Mat4 clip = camera.imageTransform * scene3d::camera_projection(camera,
                    static_cast<f32>(compDesc.width) / compDesc.height) * camera.view;
                if (!combined.valid()) {
                    clipFromWorld = clip;
                    binding.camera = camera.position;
                    usable = rig::inverse(clip, binding.worldFromClip);
                    combined = surface;
                } else {
                    usable = std::equal(clip.col, clip.col + 4, clipFromWorld.col);
                    if (usable) combined = merge_plugin_depth(combined, surface, false);
                }
                if (!usable || !combined.valid()) break;
            }
            pluginSceneImages_ = {prepared, snap.scenes.size()};
            if (usable && combined.valid()) {
                if (halfPluginDepth) binding.half = merge_plugin_depth(combined, {}, true);
                if (fullPluginDepth) binding.full = combined;
                ctx.set_scene_depth(binding);
            }
        }
    }
    // A full-size matte/window is declared just before its first consumer.
    // Declaring every producer here would keep their textures live together
    // across the frame graph even when each belongs to a separate layer.
    struct DependencyTexture {
        FGTexture matte{}, window{};
        bool mattePrepared = false, windowPrepared = false;
    };
    const auto dependencyCount = snap.layers.size();
    DependencyTexture* dependencies = nullptr;
    const bool hasDependencies = std::any_of(snap.layers.begin(), snap.layers.end(), [](const RenderLayer& layer) {
        return layer.matteIndex >= 0 || layer.windowIndex >= 0;
    });
    if (hasDependencies) {
        dependencies = arena_.alloc_array<DependencyTexture>(dependencyCount);
        if (!dependencies) { mark_incomplete_memory(__FILE__, __LINE__); return; }
        std::fill_n(dependencies, dependencyCount, DependencyTexture{});
    }
    auto prepare_matte = [&](i32 index) -> FGTexture {
        if (index < 0 || static_cast<usize>(index) >= dependencyCount) return {};
        const RenderLayer& layer = snap.layers[index];
        if (!layer.matteOnly || layer.planeGroup >= 0) return {};
        auto& entry = dependencies[index];
        if (entry.mattePrepared) return entry.matte;
        entry.mattePrepared = true;
        CompositeDraw d;
        if (make_draw(static_cast<u32>(index), d))
            entry.matte = draw_to_comp(d, compDesc, compW, compH, "track-matte-fonte");
        return entry.matte;
    };
    // COPIAR FUNDO: cada janela sozinha num alvo do tamanho da composição, como
    // a matte (transform, máscaras, efeitos antes do Copiar fundo, desfoque de
    // movimento e o track matte DELA). Não entra na composição por conta própria.
    auto prepare_window = [&](i32 index) -> FGTexture {
        if (index < 0 || static_cast<usize>(index) >= dependencyCount) return {};
        const RenderLayer& layer = snap.layers[index];
        if (!layer.windowOnly || layer.planeGroup >= 0) return {};
        auto& entry = dependencies[index];
        if (entry.windowPrepared) return entry.window;
        entry.windowPrepared = true;
        FGTexture m{};
        if (layer.matteMode != MatteMode::None) {
            const bool inverted = layer.matteMode == MatteMode::AlphaInverted || layer.matteMode == MatteMode::LumaInverted;
            m = prepare_matte(layer.matteIndex);
            if (!m.valid() && !inverted) return {};  // a matte ausente apaga a janela
        }
        CompositeDraw d;
        if (!make_draw(static_cast<u32>(index), d)) return {};
        FGTexture t = draw_to_comp(d, compDesc, compW, compH, "copiar-fundo-janela");
        if (t.valid() && m.valid()) {
            TextureDesc td = compDesc;
            td.transferSrc = false;
            const FGTexture cut = graph_.create_texture("copiar-fundo-janela-matte", td);
            const Vec4 mode{static_cast<f32>(static_cast<u8>(layer.matteMode)), 0, 0, 0};
            t = ctx.fullscreen_pass("copiar-fundo-janela-matte", PassStage::Composite, cut, ShaderId::mask_track_matte_frag,
                                    {PassTexture{t}, PassTexture{m}}, &mode, sizeof(mode)) == kInvalidIndex ? FGTexture{} : cut;
            if (!t.valid()) mark_incomplete(__FILE__, __LINE__);
        }
        entry.window = t;
        return t;
    };
    // Consume large finished sources before declaring more layer effects.
    // Even four expanded Motion Tile/glow outputs can exhaust the remaining
    // headroom beside full-resolution scenes, precomps and decoded video.
    // The consumer is declared before later independent producers, so the
    // stable graph order releases its source and permits physical slot reuse.
    // Keeping every layer's
    // motion-blur accumulator alive until one final hardware blend required
    // 1.5 GiB for 96 full-HD RGBA16F layers. A sampled backdrop also lets dense
    // shutter stacks with blends or full-stack adjustments consume one layer
    // at a time. Directed adjustments rewrite earlier sources; stencils and
    // preserve-alpha can defer the composition's background itself.
    const bool readsBackdrop = std::any_of(snap.layers.begin(), snap.layers.end(), [](const RenderLayer& layer) {
        return layer.source.kind == LayerSource::Kind::Adjustment || layer.blend != BlendMode::Normal;
    });
    const bool streamLayers = snap.layers.size() >= 8
        && (!readsBackdrop || std::count_if(snap.layers.begin(), snap.layers.end(), [](const RenderLayer& layer) {
            return !layer.blurMatrices.empty() || layer.source.glyphSets > 1 || layer.matteIndex >= 0 || layer.windowIndex >= 0;
        }) >= 4)
        && std::none_of(snap.layers.begin(), snap.layers.end(), [](const RenderLayer& layer) {
            return layer.preserveAlpha || blend_is_stencil(layer.blend)
                || (layer.source.kind == LayerSource::Kind::Adjustment && (layer.adjustScope != 0 || layer.cutTransition.preset));
        });
    FGTexture streamedBackdrop{};
    u32 streamedDraws = 0;
    u64 pendingSourceBytes = 0;
    constexpr u64 kSmallSourceBatchBytes = 512 * 1024;
    constexpr u32 kSmallSourceBatchLayers = 32;
    auto push_draw = [&](const CompositeDraw& d, bool simpleSource = false) {
        draws.push_back(d);
        if (!streamLayers) return;
        if (!readsBackdrop && simpleSource && d.texture.valid()) {
            // Cheap sources can share a render pass while adding at most one
            // small batch to the live textures ahead of a large source.
            pendingSourceBytes += graph_.desc(d.texture).estimated_bytes();
            if (pendingSourceBytes < kSmallSourceBatchBytes
                && draws.size() - streamedDraws < kSmallSourceBatchLayers) return;
        }
        composite_draws(snap, comp, compDesc, draws, ctx, streamedDraws, false,
                        readsBackdrop ? &streamedBackdrop : nullptr);
        streamedDraws = static_cast<u32>(draws.size());
        pendingSourceBytes = 0;
    };
    // MÁSCARA DE RECORTE: a base abre um grupo; as recortadas seguidas entram
    // nele como source-atop (cada uma com a própria mistura e opacidade). O
    // grupo monta num alvo próprio, transparente, e entra na cena com a
    // mistura e a opacidade da base. Sem nenhuma recortada desenhada no
    // quadro, a base vai sozinha, exatamente como sempre.
    u64 clipOpen = 0;                         // id da base do grupo aberto
    CompositeDraw clipBaseDraw;
    std::vector<CompositeDraw> clipDraws;
    auto close_clip = [&] {
        if (!clipOpen) return;
        clipOpen = 0;
        if (clipDraws.size() <= 1) {
            clipDraws.clear();
            push_draw(clipBaseDraw);
            return;
        }
        TextureDesc gd = compDesc;
        gd.transferSrc = false;
        gd.sampled = true;
        gd.renderTarget = true;
        const FGTexture group = graph_.create_texture("recorte-grupo", gd);
        composite_draws(snap, group, compDesc, clipDraws, ctx, 0, true);
        clipDraws.clear();
        CompositeDraw g;
        g.texture = group;
        g.region = Rect{0.0f, 0.0f, compW, compH};
        g.compFromLayer = Mat4::identity();
        g.opacity = clipBaseDraw.opacity;
        g.blend = clipBaseDraw.blend;
        g.preserveAlpha = clipBaseDraw.preserveAlpha;
        g.sampler = shaders_.sampler(CommonSampler::LinearClamp).id;
        g.layer = clipBaseDraw.layer;
        push_draw(g);
    };
    for (u32 i = 0; i < snap.layers.size(); ++i) {
        const RenderLayer& layer = snap.layers[i];
        if (layer.planeGroup >= 0 || layer.matteOnly || layer.windowOnly || layer.particle.inScene) continue;   // na cena 3D / só recorta
        if (!layer.clipBase) close_clip();   // fora da cadeia: o grupo aberto termina aqui
        CompositeDraw draw;
        if (layer.source.kind == LayerSource::Kind::Adjustment && (layer.adjustScope == 1 || layer.adjustScope == 2)) {
            // Ajuste SÓ em camadas escolhidas: a logo abaixo (escopo 1; um
            // grupo conta como uma) ou as da lista (escopo 2, a do app
            // antigo). Cada uma vai sozinha para um alvo do tamanho da
            // composição, os efeitos rodam nela e o resultado toma o lugar
            // dela na pilha. A opacidade do ajuste mistura original e ajustado.
            auto adjust_draw = [&](usize at, u32 target) {
                const CompositeDraw below = draws[at];
                const FGTexture lc = draw_to_comp(below, compDesc, compW, compH, "ajuste-camada-abaixo");
                if (!lc.valid()) return;
                LayerImage in;
                in.texture = lc;
                in.region = Rect{0.0f, 0.0f, compW, compH};
                in.width = compDesc.width;
                in.height = compDesc.height;
                // Efeitos de tempo: a camada (só ela) noutros instantes.
                adjust_time_input(snap, layer, target, in, compDesc, frameNumber);
                LayerImage fin = in;
                const EffectPlan& plan = snap.plans[i];
                (void)EffectGraph::build(plan, ctx, in, fin);
                if (!fin.valid()) return;
                const bool masked = layer.maskCount > 0;
                if (masked) apply_masks(layer, fin, frameNumber);
                CompositeDraw orig;
                orig.texture = lc;
                orig.region = Rect{0.0f, 0.0f, compW, compH};
                orig.blend = below.blend;
                orig.sampler = shaders_.sampler(CommonSampler::LinearClamp).id;
                orig.layer = below.layer;
                CompositeDraw fx = orig;
                fx.texture = fin.texture;
                fx.region = fin.region;
                if (plan.hasFold) fx.compFromLayer = plan.foldMatrix;
                // A opacidade da camada de ajuste mistura original e ajustado;
                // a dobrada (Piscar, Cintilar, opacidade do Transform) é a do
                // conteúdo ajustado, como numa pré-composição.
                const f32 op = std::clamp(layer.opacity, 0.0f, 1.0f);
                const f32 content = std::clamp(plan.hasFold ? plan.foldOpacity : 1.0f, 0.0f, 1.0f);
                if (masked) {
                    // Com máscara: o original inteiro e, por cima, o ajustado
                    // recortado (transparente fora da máscara) na opacidade.
                    fx.opacity = op * content;
                    draws[at] = orig;
                    draws.insert(draws.begin() + static_cast<std::ptrdiff_t>(at) + 1, fx);
                } else if (op >= 0.999f) {
                    fx.opacity = content;
                    draws[at] = fx;
                } else {
                    orig.opacity = 1.0f - op;
                    fx.opacity = op * content;
                    draws[at] = orig;
                    draws.insert(draws.begin() + static_cast<std::ptrdiff_t>(at) + 1, fx);
                }
            };
            if (layer.adjustScope == 1) {
                if (!draws.empty() && draws.back().adjustPlan == kInvalidIndex) adjust_draw(draws.size() - 1, 0);
                continue;
            }
            for (usize at = draws.size(); at-- > 0;) {
                const CompositeDraw& d = draws[at];
                if (d.adjustPlan != kInvalidIndex || !d.layer) continue;
                const auto hit = std::find(layer.adjustTargets.begin(), layer.adjustTargets.end(), d.layer);
                if (hit == layer.adjustTargets.end()) continue;
                adjust_draw(at, static_cast<u32>(hit - layer.adjustTargets.begin()));
            }
            continue;
        }
        if (layer.source.kind == LayerSource::Kind::Adjustment) {
            // Camada de ajuste: montada na composição, sobre o fundo acumulado.
            draw.adjustPlan = i;
            draw.opacity = layer.opacity;
            draw.blend = layer.blend;
            if (layer.windowIndex >= 0) {
                // COPIAR FUNDO: o resultado só dentro da janela (sem ela neste
                // quadro — recurso a caminho, matte ausente —, nada muda).
                const FGTexture window = prepare_window(layer.windowIndex);
                if (!window.valid()) continue;
                draw.windowMatte = window;
                draw.windowMode = layer.windowMode;
                push_draw(draw);
                if (layer.windowLayerMix > 0.0f) {
                    // "Misturar com a camada": a cor da própria camada por cima.
                    CompositeDraw own;
                    own.texture = window;
                    own.region = Rect{0.0f, 0.0f, compW, compH};
                    own.compFromLayer = Mat4::identity();
                    own.opacity = layer.opacity * layer.windowLayerMix;
                    own.blend = layer.blend;
                    own.sampler = shaders_.sampler(CommonSampler::LinearClamp).id;
                    own.layer = layer.id.pack();
                    push_draw(own);
                }
                continue;
            }
            push_draw(draw);
            continue;
        }
        if (layer.matteMode != MatteMode::None) {
            const bool inverted = layer.matteMode == MatteMode::AlphaInverted || layer.matteMode == MatteMode::LumaInverted;
            const FGTexture m = prepare_matte(layer.matteIndex);
            // Sem matte no instante: nada aparece através dela (ou tudo, no invertido).
            if (!m.valid() && !inverted) continue;
            if (!make_draw(i, draw)) continue;
            if (m.valid()) {
                const FGTexture lc = draw_to_comp(draw, compDesc, compW, compH, "track-matte-camada");
                TextureDesc td = compDesc;
                td.transferSrc = false;
                const FGTexture out = graph_.create_texture("track-matte", td);
                const Vec4 mode{static_cast<f32>(static_cast<u8>(layer.matteMode)), 0, 0, 0};
                if (!lc.valid() || ctx.fullscreen_pass("track-matte", PassStage::Composite, out, ShaderId::mask_track_matte_frag,
                                                       {PassTexture{lc}, PassTexture{m}}, &mode, sizeof(mode)) == kInvalidIndex) {
                    mark_incomplete(__FILE__, __LINE__);
                    continue;
                }
                draw.texture = out;
                draw.region = Rect{0.0f, 0.0f, compW, compH};
                draw.compFromLayer = Mat4::identity();
                draw.opacity = 1.0f;   // já aplicada no alvo da camada
                draw.sampler = shaders_.sampler(CommonSampler::LinearClamp).id;
            }
        } else if (!make_draw(i, draw)) {
            continue;
        }
        draw.layer = layer.id.pack();
        draw.preserveAlpha = layer.preserveAlpha;
        if (layer.clipBase) {
            // A base não desenhou neste quadro (escondida, fora da tela, matte):
            // a recortada some com ela.
            if (layer.clipBase != clipOpen) continue;
            draw.clipAtop = true;
            clipDraws.push_back(draw);
            continue;
        }
        if (layer.clipParent) {
            clipOpen = draw.layer;
            clipBaseDraw = draw;
            CompositeDraw inner = draw;   // dentro do grupo: a base inteira, sem a mistura dela
            inner.opacity = 1.0f;
            inner.blend = BlendMode::Normal;
            inner.preserveAlpha = false;   // vale no grupo inteiro, na cena (close_clip)
            clipDraws.assign(1, inner);
            continue;
        }
        const auto sourceKind = layer.source.kind;
        const bool simpleSource = (sourceKind == LayerSource::Kind::Solid
            || sourceKind == LayerSource::Kind::Shape || sourceKind == LayerSource::Kind::Image)
            && layer.blurMatrices.empty() && layer.temporal.empty()
            && layer.maskCount == 0 && layer.matteMode == MatteMode::None
            && (i >= snap.plans.size() || snap.plans[i].empty());
        push_draw(draw, simpleSource);
    }
    close_clip();

    if (streamedBackdrop.valid()) {
        const Vec4 uv{1, 1, 0, 0};
        if (ctx.fullscreen_pass("composicao-final", PassStage::Composite, comp, ShaderId::common_copy_frag,
                                {PassTexture{streamedBackdrop, {}, CommonSampler::NearestClamp}}, &uv, sizeof(uv)) == kInvalidIndex)
            mark_incomplete(__FILE__, __LINE__);
    } else if (!streamedDraws || streamedDraws < draws.size())
        composite_draws(snap, comp, compDesc, draws, ctx, streamedDraws);
}

// =============================================================================
// Composição da pilha
//
// Normal é blend de hardware: todos os desenhos Normal seguidos vão num passe
// só, no mesmo alvo (nenhuma leitura do destino). Add também passa pelo shader:
// a soma de hardware somava o ALFA (1 + 0,6 = 1,6 sobre fundo opaco) e quem
// despré-multiplica depois (captura, export) escurecia a cor. Um modo que
// precisa do fundo (Add, Multiply, Overlay, Hue...) ou uma camada de ajuste corta
// o lote: o passe seguinte escreve um alvo NOVO com a cópia do fundo e, por
// cima, o quad da camada com blend.frag lendo o fundo como textura. O último
// desses passes escreve direto no alvo final (nenhuma cópia extra no fim) e
// o que sobra da pilha continua nele com LoadOp::Load. Sem nenhum modo desses
// no quadro, o caminho é exatamente o de antes: um passe, zero texturas a mais.
// =============================================================================
void Renderer::composite_draws(FrameSnapshot& snap, FGTexture comp, const TextureDesc& compDesc,
                               const std::vector<CompositeDraw>& draws, EffectBuildContext& ctx,
                               u32 firstDraw, bool isolated, FGTexture* streamedBackdrop) noexcept {
    auto pNormal = shaders_.pipeline(PipelineKey::graphics(
        ShaderId::composite_layer_vert, ShaderId::composite_layer_frag, kWorkFormat, true, BlendMode::Normal));
    auto pAdd = shaders_.pipeline(PipelineKey::graphics(
        ShaderId::composite_layer_vert, ShaderId::composite_layer_frag, kWorkFormat, true, BlendMode::Add));
    const f32 compW = static_cast<f32>(snap.compWidth), compH = static_cast<f32>(snap.compHeight);
    const u32 count = static_cast<u32>(draws.size());
    auto hardware = [](const CompositeDraw& d) noexcept {
        // Recortada: source-atop lê o alfa do destino (passe com blend.frag).
        // Preservar transparência: o mesmo source-atop, sobre a pilha abaixo.
        return d.adjustPlan == kInvalidIndex && d.blend == BlendMode::Normal && !d.clipAtop && !d.preserveAlpha;
    };
    u32 lastRead = kInvalidIndex;   // último desenho que lê o fundo
    for (u32 i = firstDraw; i < count; ++i) if (!hardware(draws[i])) lastRead = i;
    PipelineHandle copyP{}, blendP{};
    if (lastRead != kInvalidIndex) {
        auto c = shaders_.pipeline(PipelineKey::graphics(ShaderId::composite_layer_vert, ShaderId::composite_layer_frag, kWorkFormat));
        auto b = shaders_.pipeline(PipelineKey::graphics(ShaderId::composite_layer_vert, ShaderId::composite_blend_frag, kWorkFormat));
        if (c.ok() && b.ok()) { copyP = *c; blendP = *b; }
        else mark_incomplete(__FILE__, __LINE__);   // pipeline compilando: este quadro cai no Normal, o próximo tenta de novo
    }
    const bool readsBackdrop = lastRead != kInvalidIndex && copyP.valid() && blendP.valid();
    // Máscara/Excluir (referência) recortam as CAMADAS abaixo, não a cor de fundo da
    // composição: a pilha monta sobre transparente e o fundo entra por baixo
    // num último passe (fundo + resultado "sobre" ele).
    const bool bgUnder = !isolated && readsBackdrop && pNormal.ok() && firstDraw == 0 && snap.background.w > 0.0f
        && std::any_of(draws.begin() + firstDraw, draws.end(), [&snap](const CompositeDraw& d) {
               // + Estêncil/Silhueta luma. Preservar transparência também: a cor de
               // fundo da composição não é "imagem abaixo" (o AE não pinta sobre ela).
               if (d.adjustPlan == kInvalidIndex) return blend_is_stencil(d.blend) || d.preserveAlpha;
               return d.adjustPlan < snap.layers.size() && snap.layers[d.adjustPlan].cutTransition.preset;
           });
    // Grupo de recorte: isolado sobre transparente (o fundo entra com a cena).
    const Vec4 stackClear = bgUnder || isolated ? Vec4{0.0f, 0.0f, 0.0f, 0.0f} : snap.background;
    TextureDesc pingDesc = compDesc;
    pingDesc.transferSrc = false;
    pingDesc.sampled = true;
    pingDesc.renderTarget = true;
    // O alvo final (import do export/captura) pode não ser amostrável: o
    // fundo lido é sempre uma textura do grafo.
    FGTexture cur = streamedBackdrop ? *streamedBackdrop : comp;
    if (!cur.valid() || (readsBackdrop && !streamedBackdrop))
        cur = graph_.create_texture("composicao-fundo", pingDesc);
    bool fresh = firstDraw == 0; // later normal batches load the existing backdrop
    u32 batchBegin = firstDraw;

    struct HwCap {
        CompositeDraw* draws; u32 count; PipelineHandle normal; PipelineHandle add; f32 compW; f32 compH;
    };
    auto flush = [&](u32 end) -> bool {
        if (end == batchBegin && !fresh) return true;
        u32 n = 0;
        for (u32 i = batchBegin; i < end; ++i) n += draws[i].adjustPlan == kInvalidIndex ? 1u : 0u;
        CompositeDraw* arr = n ? arena_.alloc_array<CompositeDraw>(n) : nullptr;
        if (n && !arr) { mark_incomplete_memory(__FILE__, __LINE__); return false; }
        u32 k = 0;
        for (u32 i = batchBegin; i < end; ++i) if (draws[i].adjustPlan == kInvalidIndex) arr[k++] = draws[i];
        const HwCap cap{arr, n, pNormal.ok() ? *pNormal : PipelineHandle{}, pAdd.ok() ? *pAdd : PipelineHandle{}, compW, compH};
        const u32 pass = graph_.add_raster_pass("composicao", PassStage::Composite, cur, fresh ? LoadOp::Clear : LoadOp::Load,
                                                stackClear, [cap](PassContext& pc) {
            const Mat4 clip = clip_from_comp(cap.compW, cap.compH);
            PipelineHandle bound{};
            for (u32 i = 0; i < cap.count; ++i) {
                const CompositeDraw& d = cap.draws[i];
                // Os modos que leem o fundo só chegam aqui se o pipeline deles
                // ainda não existe: Add cai na soma de hardware, o resto no Normal.
                // Máscara/Excluir sem o pipeline: não pinta (a camada nunca aparece).
                if (blend_is_stencil(d.blend)) continue;
                // Recortada sem o pipeline: não pinta (por cima sairia sem recorte).
                if (d.clipAtop || d.preserveAlpha) continue;
                const PipelineHandle p = d.blend == BlendMode::Add && cap.add.valid() ? cap.add : cap.normal;
                if (!p.valid()) continue;
                if (!(p == bound)) { pc.cmds.bind_pipeline(p); bound = p; }
                LayerPush push;
                push.clipFromLayer = clip * d.compFromLayer;
                push.region = Vec4{d.region.x, d.region.y, d.region.w, d.region.h};
                push.uvRect = Vec4{0.0f, 0.0f, 1.0f, 1.0f};
                // AE layers: máscara de canal (2,2,2) = amostra bicúbica no layer.frag.
                push.params = d.filter == 2 ? Vec4{d.opacity, 2.0f, 2.0f, 2.0f} : Vec4{d.opacity, 0.0f, 0.0f, 0.0f};
                pc.cmds.bind_texture(0, pc.texture(d.texture), SamplerHandle{d.sampler});
                pc.cmds.push_constants(&push, sizeof(push));
                pc.cmds.draw(6);
            }
        });
        for (u32 i = 0; i < n; ++i) graph_.read(pass, arr[i].texture);
        fresh = false;
        return true;
    };

    struct ReadCap {
        PipelineHandle copy, blend;
        FGTexture backdrop{}, src{};
        u64 copySampler = 0, srcSampler = 0;
        Mat4 compFromLayer = Mat4::identity();
        Vec4 region{};
        f32 opacity = 1.0f, mode = 0.0f, compW = 0.0f, compH = 0.0f;
        f32 masked = 0.0f;   ///< ajuste com máscara: fora dela o fundo fica
        f32 atop = 0.0f;     ///< recortada: source-atop (alfa do grupo = o da base)
        bool drawSrc = false;
        bool copyBackdrop = true;   ///< false = BlendMode::Mask: fora da camada fica transparente
    };
    for (u32 i = firstDraw; readsBackdrop && i < count; ++i) {
        const CompositeDraw& d = draws[i];
        if (hardware(d)) continue;
        if (!flush(i)) return;
        batchBegin = i + 1;
        ReadCap* rc = arena_.make<ReadCap>();
        if (!rc) { mark_incomplete_memory(__FILE__, __LINE__); return; }
        rc->copy = copyP;
        rc->blend = blendP;
        rc->backdrop = cur;
        rc->copySampler = shaders_.sampler(CommonSampler::NearestClamp).id;
        rc->compW = compW;
        rc->compH = compH;
        rc->opacity = d.opacity;
        if (d.adjustPlan != kInvalidIndex) {
            // Os efeitos da camada de ajuste sobre o fundo acumulado (px da
            // composição, na resolução do alvo). Resultado misturado ao fundo
            // pela opacidade.
            LayerImage in;
            in.texture = cur;
            in.region = Rect{0.0f, 0.0f, compW, compH};
            in.width = compDesc.width;
            in.height = compDesc.height;
            const RenderLayer* adjustLayer = d.adjustPlan < snap.layers.size() ? &snap.layers[d.adjustPlan] : nullptr;
            // Efeitos de tempo / que leem o alfa: o fundo noutro instante ou
            // sem a cor de fundo (ver RenderLayer::AdjustTime).
            if (adjustLayer) adjust_time_input(snap, *adjustLayer, 0, in, compDesc, renderFrameNumber_);
            const bool bare = adjustLayer && !adjustLayer->adjustTime.empty() && adjustLayer->adjustTime[0].bare != ~0u;
            // COPIAR FUNDO: os efeitos rodam no plano da camada, como numa camada
            // comum. O fundo noutros instantes vira esse plano junto.
            const bool local = adjustLayer && adjustLayer->windowLocal;
            const Mat4 compFromPlan = local ? adjustLayer->windowFromLocal : Mat4::identity();
            bool planReady = true;
            if (local) {
                u32 lw = 0, lh = 0;
                ctx.region_size(Rect{0.0f, 0.0f, adjustLayer->windowLocalW, adjustLayer->windowLocalH},
                                adjustLayer->texelScale, lw, lh);
                auto toLocal = [&](FGTexture t) { return copy_background_local(t, *adjustLayer, lw, lh, compDesc, compW, compH); };
                const FGTexture image = toLocal(in.texture);
                planReady = image.valid();
                if (planReady) {
                    in.texture = image;
                    in.region = Rect{0.0f, 0.0f, adjustLayer->windowLocalW, adjustLayer->windowLocalH};
                    in.width = lw;
                    in.height = lh;
                    if (in.history.valid()) in.history = toLocal(in.history);
                    for (u32 k = 0; k < in.neighbors.count; ++k)
                        if (in.neighbors.texture[k].valid()) in.neighbors.texture[k] = toLocal(in.neighbors.texture[k]);
                } else mark_incomplete(__FILE__, __LINE__);
            }
            if (planReady && adjustLayer && adjustLayer->cutTransition.preset) {
                const FGTexture transitioned = ctx.texture("cut-adjustment-result", in.width, in.height);
                if (build_cut_transition(ctx, adjustLayer->cutTransition, in, transitioned)) in.texture = transitioned;
                else mark_incomplete(__FILE__, __LINE__);
            }
            LayerImage fin = in;
            const EffectPlan& plan = snap.plans[d.adjustPlan];
            // LIQUID GLASS: a máscara da camada de ajuste, ou a silhueta do
            // texto/forma, é a FORMA do vidro. Sozinho na pilha ele já respeita
            // a forma (e a sombra passa dela); com outros efeitos o recorte
            // continua valendo para eles.
            const bool glassWindow = d.windowMode == kWindowGlass && d.windowMatte.valid();
            const bool wantsShape = std::any_of(plan.evals.begin(), plan.evals.end(),
                [](const EffectEval& ev) { return ev.effect && ev.effect->consumes_layer_mask(ev); });
            bool shapeGiven = false;
            if (planReady && wantsShape && !local) {
                LayerImage shape;
                shape.region = Rect{0.0f, 0.0f, compW, compH};
                shape.width = compDesc.width;
                shape.height = compDesc.height;
                if (glassWindow) shape.texture = d.windowMatte;
                else if (adjustLayer && adjustLayer->maskCount > 0) {
                    TextureDesc td = compDesc;
                    td.transferSrc = false;
                    td.sampled = true;
                    td.renderTarget = true;
                    shape.texture = graph_.create_texture("forma-do-vidro", td);
                    (void)graph_.add_raster_pass("forma-do-vidro", PassStage::Mask, shape.texture, LoadOp::Clear,
                                                 Vec4{1, 1, 1, 1}, [](PassContext&) {});
                    apply_masks(*adjustLayer, shape, renderFrameNumber_);
                }
                if (shape.texture.valid()) {
                    ctx.set_layer_mask(shape);
                    shapeGiven = plan.evals.size() == 1;
                }
            }
            if (planReady) (void)EffectGraph::build(plan, ctx, in, fin);
            else fin.texture = FGTexture{};
            ctx.set_layer_mask(LayerImage{});
            bool finInPlan = local;
            if (fin.valid() && (plan.hasFold || bare)) {
                // A geometria dobrada (Transform, Agitar, Oscilar, Tremor... no
                // fim da pilha) leva o fundo INTEIRO, e o que ela descobre
                // mostra a cor de fundo — antes a borda descoberta mantinha o
                // fundo parado por baixo (imagem dupla) e só Transform na
                // pilha nem chegava aqui. Sem fundo (efeito de alfa), a cor de
                // fundo volta por baixo do resultado.
                // A opacidade dobrada (Piscar, Cintilar, opacidade do
                // Transform) é a do CONTEÚDO, como numa pré-composição: o
                // fundo aparece por baixo.
                const FGTexture full = adjust_full_frame(fin, plan.hasFold ? compFromPlan * plan.foldMatrix : compFromPlan,
                                                         plan.hasFold ? plan.foldOpacity : 1.0f,
                                                         snap.background, compDesc, compW, compH);
                if (full.valid()) {
                    fin.texture = full;
                    fin.region = Rect{0.0f, 0.0f, compW, compH};
                    fin.width = compDesc.width;
                    fin.height = compDesc.height;
                    finInPlan = false;
                }
            }
            if (adjustLayer && adjustLayer->maskCount > 0 && !shapeGiven && fin.valid() && !(fin.texture == cur)) {
                apply_masks(*adjustLayer, fin, renderFrameNumber_);
                rc->masked = 1.0f;
            }
            if (d.windowMode != 0 && d.windowMatte.valid() && !(glassWindow && shapeGiven) && fin.valid() && !(fin.texture == cur)) {
                // COPIAR FUNDO: o fundo com os efeitos só dentro da janela (alfa
                // ou luma dela, invertidos ou não); fora dela o fundo fica
                // intacto — entra "sobre" o fundo, como o ajuste com máscara.
                FGTexture full = fin.texture;
                if (finInPlan || !(fin.region.x == 0.0f && fin.region.y == 0.0f && fin.region.w == compW && fin.region.h == compH
                      && fin.width == compDesc.width && fin.height == compDesc.height)) {
                    CompositeDraw fd;
                    fd.texture = fin.texture;
                    fd.region = fin.region;
                    if (finInPlan) fd.compFromLayer = compFromPlan;
                    fd.sampler = shaders_.sampler(CommonSampler::LinearBorder).id;
                    full = draw_to_comp(fd, compDesc, compW, compH, "copiar-fundo-efeitos");
                }
                TextureDesc td = compDesc;
                td.transferSrc = false;
                const FGTexture cut = graph_.create_texture("copiar-fundo", td);
                const Vec4 mode{glassWindow ? 1.0f : static_cast<f32>(d.windowMode), 0, 0, 0};
                if (full.valid() && ctx.fullscreen_pass("copiar-fundo", PassStage::Composite, cut, ShaderId::mask_track_matte_frag,
                                                        {PassTexture{full}, PassTexture{d.windowMatte}}, &mode, sizeof(mode)) != kInvalidIndex) {
                    fin.texture = cut;
                    fin.region = Rect{0.0f, 0.0f, compW, compH};
                    fin.width = compDesc.width;
                    fin.height = compDesc.height;
                    rc->masked = 1.0f;
                } else {
                    // Sem o recorte o efeito sairia no quadro todo: este quadro
                    // fica com o fundo intacto e o próximo tenta de novo.
                    mark_incomplete(__FILE__, __LINE__);
                    fin.texture = cur;
                    fin.region = Rect{0.0f, 0.0f, compW, compH};
                }
            }
            rc->drawSrc = fin.valid() && !(fin.texture == cur) ;
            rc->src = fin.texture;
            rc->region = Vec4{fin.region.x, fin.region.y, fin.region.w, fin.region.h};
            rc->compFromLayer = Mat4::identity();
            rc->opacity = d.opacity;
            rc->srcSampler = shaders_.sampler(CommonSampler::LinearClamp).id;
            // 100 + modo: a mistura da camada de ajuste com o modo dela.
            rc->mode = 100.0f + static_cast<f32>(static_cast<u16>(d.blend));
        } else {
            rc->drawSrc = d.texture.valid();
            rc->src = d.texture;
            rc->region = Vec4{d.region.x, d.region.y, d.region.w, d.region.h};
            rc->compFromLayer = d.compFromLayer;
            rc->srcSampler = d.sampler;
            rc->mode = static_cast<f32>(static_cast<u16>(d.blend));
            // Máscara (referência): só sobra o fundo sob o alfa da camada — o que
            // está fora do quad dela some, então o fundo não é copiado.
            rc->copyBackdrop = !blend_keeps_inside_only(d.blend);   // Mask e Estêncil luma
            rc->atop = d.clipAtop || d.preserveAlpha ? 1.0f : 0.0f;
            if (d.blend == BlendMode::Dissolve || d.blend == BlendMode::DancingDissolve) {
                // Semente do ruído (params.z): fixa por camada; o dançante
                // soma o quadro. Inteiro < 2^20, exato em f32.
                u64 seed = (d.layer ^ (d.layer >> 29)) * 0x9E3779B97F4A7C15ull;
                if (d.blend == BlendMode::DancingDissolve)
                    seed += static_cast<u64>(snap.time.value) * 0xBF58476D1CE4E5B9ull;
                rc->masked = static_cast<f32>((seed >> 40) & 0xFFFFFu);
            }
        }
        const FGTexture next = i == lastRead && !bgUnder && !streamedBackdrop
            ? comp : graph_.create_texture("composicao-mistura", pingDesc);
        const u32 pass = graph_.add_raster_pass("mistura", PassStage::Composite, next, LoadOp::Clear, Vec4{0, 0, 0, 0},
                                                [rc](PassContext& pc) {
            const Mat4 clip = clip_from_comp(rc->compW, rc->compH);
            // 1) o fundo, texel a texel (mesmo tamanho, amostra no centro).
            LayerPush push;
            if (rc->copyBackdrop) {
            pc.cmds.bind_pipeline(rc->copy);
            push.clipFromLayer = clip;
            push.region = Vec4{0.0f, 0.0f, rc->compW, rc->compH};
            push.uvRect = Vec4{0.0f, 0.0f, 1.0f, 1.0f};
            push.params = Vec4{1.0f, 0.0f, 0.0f, 0.0f};
            pc.cmds.bind_texture(0, pc.texture(rc->backdrop), SamplerHandle{rc->copySampler});
            pc.cmds.push_constants(&push, sizeof(push));
            pc.cmds.draw(6);
            }
            if (!rc->drawSrc) return;
            // 2) a camada, com a cor final calculada contra o fundo.
            pc.cmds.bind_pipeline(rc->blend);
            push.clipFromLayer = clip * rc->compFromLayer;
            push.region = rc->region;
            push.uvRect = Vec4{0.0f, 0.0f, 1.0f, 1.0f};   // também sem a cópia do fundo (Máscara)
            push.params = Vec4{rc->opacity, rc->mode, rc->masked, rc->atop};
            pc.cmds.bind_texture(0, pc.texture(rc->src), SamplerHandle{rc->srcSampler});
            pc.cmds.bind_texture(1, pc.texture(rc->backdrop), SamplerHandle{rc->copySampler});
            pc.cmds.push_constants(&push, sizeof(push));
            pc.cmds.draw(6);
        });
        graph_.read(pass, cur);
        if (rc->drawSrc && !(rc->src == cur)) graph_.read(pass, rc->src);
        cur = next;
        fresh = false;
    }
    if (!flush(count)) return;
    if (streamedBackdrop) *streamedBackdrop = cur;
    if (bgUnder && pNormal.ok() && !(cur == comp)) {
        // A cor de fundo por baixo da pilha já recortada pelas máscaras.
        struct BgCap { PipelineHandle p; FGTexture src; u64 sampler; f32 compW, compH; };
        const BgCap bc{*pNormal, cur, shaders_.sampler(CommonSampler::NearestClamp).id, compW, compH};
        const u32 pass = graph_.add_raster_pass("composicao-fundo-final", PassStage::Composite, comp, LoadOp::Clear,
                                                snap.background, [bc](PassContext& pc) {
            pc.cmds.bind_pipeline(bc.p);
            LayerPush push;
            push.clipFromLayer = clip_from_comp(bc.compW, bc.compH);
            push.region = Vec4{0.0f, 0.0f, bc.compW, bc.compH};
            push.uvRect = Vec4{0.0f, 0.0f, 1.0f, 1.0f};
            push.params = Vec4{1.0f, 0.0f, 0.0f, 0.0f};
            pc.cmds.bind_texture(0, pc.texture(bc.src), SamplerHandle{bc.sampler});
            pc.cmds.push_constants(&push, sizeof(push));
            pc.cmds.draw(6);
        });
        graph_.read(pass, cur);
    }
}

void Renderer::prepare_raw(LayerId id, const Layer& layer, const Asset& asset, i64 mediaUs,
                           MediaManager& media, u64 frameNumber, DecodeMode mode,
                           i32 direction, f32 speed, u64 epoch, FrameSnapshot& out) {
    if (previewGraph_.active) return;
    out = FrameSnapshot{};
    out.compWidth = std::max(1u, asset.video.width);
    out.compHeight = std::max(1u, asset.video.height);
    out.videoLayers = 1;
    RenderLayer video;
    video.id = id;
    video.source.kind = LayerSource::Kind::Video;
    // finalQuality=true here means original media, never a proxy.
    if (auto* source = media.source_for(id, layer.source, asset, frameNumber, true)) {
        source->set_epoch(epoch);
        const auto info = source->info();
        out.compWidth = std::max(1u, info.display_width());
        out.compHeight = std::max(1u, info.display_height());
        source->cache().set_required_times(&mediaUs, 1, source->frame_duration_us() / 2);
        DecodeRequest request;
        request.targetUs = mediaUs;
        request.mode = mode;
        request.direction = direction;
        request.speed = speed;
        source->request(request);
        video.source.frame = source->frame_for(mediaUs, &video.source.frameExact);
        out.playbackStream = info;
        out.playbackDecode = source->stats();
        out.playbackTargetUs = mediaUs;
        if (video.source.frame) {
            out.playbackPtsUs = video.source.frame->ptsUs;
            out.playbackDurationUs = video.source.frame->durationUs;
            out.playbackPixelFormat = static_cast<u32>(video.source.frame->format);
        }
    }
    video.source.width = out.compWidth;
    video.source.height = out.compHeight;
    out.missingVideoFrames = !video.source.frame;
    out.staleVideoFrames = video.source.frame && !video.source.frameExact;
    out.layers.push_back(std::move(video));
}

Status Renderer::prepare_capture_resources(FrameSnapshot& snapshot, const RenderSettings& settings) noexcept {
    if (!backend_ || !settings.finalQuality) return Errc::InvalidState;
    if (previewGraph_.active) return Errc::Busy;
    const auto cancelled = [&] {
        return settings.cancelFlag && settings.cancelFlag->load(std::memory_order_acquire);
    };
    if (cancelled()) return Errc::Cancelled;
    const bool traceEnabled = settings.offscreenFenceDeadline != nullptr;
    struct EnvironmentTraceScope {
        scene3d::SceneRenderer& scene;
        bool previous;
        EnvironmentTraceScope(scene3d::SceneRenderer& value, bool enabled) noexcept
            : scene(value), previous(scene.set_environment_trace(enabled)) {}
        ~EnvironmentTraceScope() { (void)scene.set_environment_trace(previous); }
    } trace(scene3d_, traceEnabled);
    quality_ = effective_quality(settings);
    heavyQ_ = resolve_heavy(settings);
    const u64 pipelinesStarted = traceEnabled ? monotonic_ns() : 0;
    warm_scene_pipelines(snapshot);
    if (backend_->capabilities().boundedPipelinePrewarm) warmPending_.clear();   // Mali: compila no uso (flush_warmup_preview)
    else flush_warmup();
    if (traceEnabled && monotonic_ns() - pipelinesStarted > 5000000ull)
        AUREA_LOG_INFO("capture-resource pipeline-warmup_ms=%.3f", static_cast<double>(monotonic_ns() - pipelinesStarted) * 1e-6);
    if (cancelled()) return Errc::Cancelled;
    // Mark all required environments as recent in the same next main frame.
    // Serial jobs reuse ordinary GPU caches instead of retaining a second set
    // of full-resolution CPU maps for every nested composition/object.
    const u64 frame = backend_->last_submitted_frame() + 1;
    const auto instances = [&](const scene3d::SceneFrame& group) -> Status {
        for (const auto& instance : group.instances) if (instance.ownEnvironment) {
            if (cancelled()) return Errc::Cancelled;
            const Status status = scene3d_.prepare_environment(instance.environment, frame, true);
            if (!status.ok()) return status;
        }
        return OkStatus;
    };
    const auto visit = [&](auto&& self, const FrameSnapshot& value) -> Status {
        for (const auto& group : value.scenes) {
            if (cancelled()) return Errc::Cancelled;
            configure_scene_quality(group);
            if (scene_uses_environment(value, group)) {
                const Status environment = scene3d_.prepare_environment(group.environment, frame);
                if (!environment.ok()) return environment;
            }
            const Status main = instances(group);
            if (!main.ok()) return main;
            for (const auto& sample : group.blurFrames) {
                const Status subframe = instances(sample);
                if (!subframe.ok()) return subframe;
            }
        }
        for (const auto& child : value.nested) if (child) {
            const Status nested = self(self, *child);
            if (!nested.ok()) return nested;
        }
        return OkStatus;
    };
    const Status ready = visit(visit, snapshot);
    return ready;
}

u64 Renderer::simulation_progress() const noexcept {
    return simulations_ ? simulations_->progress() : 0;
}

Status Renderer::prepare_simulations(FrameSnapshot& snapshot, const RenderSettings& settings) noexcept {
    simulationPending_ = false;
    const u64 deadline = monotonic_ns() + (settings.finalQuality ? 120'000'000ull : 8'000'000ull);
    if (simulations_) simulations_->begin_batch();
    const auto visit = [&](auto&& self, FrameSnapshot& current) -> Status {
        for (auto& plan : current.plans) for (auto& eval : plan.evals) {
            if (!eval.simulation) continue;
            if (!simulations_) {
                simulations_ = std::make_unique<plugins::SimulationCache>(*backend_);
                simulations_->begin_batch();
            }
            const Status prepared = simulations_->prepare(*eval.simulation, shaders_, deadline,
                                                           settings.cancelFlag, eval.simulationState);
            if (!prepared.ok()) return prepared;
        }
        for (auto& child : current.nested)
            if (child) if (const Status prepared = self(self, *child); !prepared.ok()) return prepared;
        return OkStatus;
    };
    const Status result = visit(visit, snapshot);
    simulationPending_ = result.code() == Errc::Busy;
    return result;
}

Status Renderer::render(FrameSnapshot& snap, const RenderSettings& settings,
                        const OffscreenTarget* offscreen, FrameStats& stats,
                        RenderTimings& timings) noexcept {
    if (!backend_) return Status{Errc::InvalidState, "renderer sem backend"};
    CaptureRenderPhases capturePhases((offscreen && settings.offscreenFenceDeadline) || std::getenv("AUREA_RENDER_PHASES") != nullptr);
    // 18/12/2026: cache dos efeitos por camada — só na prévia do editor (o motor
    // manda a época), nunca no export, com cabelo ao vivo ou sem orçamento.
    layerFxCacheEpoch_ = (!settings.finalQuality && !settings.liveHair.on && layerFxCacheBudget_ > 0)
        ? settings.layerFxCacheEpoch : 0;
    // Grava só quando o MESMO instante volta a ser desenhado (editando parado):
    // arrastar a agulha muda o instante a cada quadro e não ganharia nada.
    const bool sameInstant = snap.time.value == layerFxLastTime_ && settings.previewCacheComposition == layerFxLastComp_;
    layerFxLastTime_ = snap.time.value;
    layerFxLastComp_ = settings.previewCacheComposition;
    cacheOnlyFrame_ = settings.previewCacheOnly;
    layerFxCacheStore_ = !settings.previewPlaying && !settings.previewCacheOnly && sameInstant;
    settle_layer_fx_cache(false);   // nada de quadro anterior fica pela metade
    if (layerFxCacheEpoch_) {
        u64 h = 0xcbf29ce484222325ull;
        auto mix = [&h](const void* p, usize n) {
            const u8* b = static_cast<const u8*>(p);
            for (usize k = 0; k < n; ++k) { h ^= b[k]; h *= 0x100000001b3ull; }
        };
        const HeavyQuality heavy = resolve_heavy(settings);
        const u64 rig = rigSetupLayer_.load(std::memory_order_relaxed);
        mix(&settings.layerFxCacheEpoch, sizeof(u64));
        mix(&settings.previewCacheComposition, sizeof(u64));
        mix(&settings.previewNumerator, sizeof(u32));
        mix(&settings.previewDenominator, sizeof(u32));
        mix(&settings.heavyScale, sizeof(f32));
        mix(&settings.flowPolicyScale, sizeof(f32));
        mix(&settings.quality, sizeof(settings.quality));
        mix(&heavy, sizeof(heavy));
        mix(&settings.approximateAhead, sizeof(bool));
        mix(&settings.previewPlaying, sizeof(bool));
        mix(&rig, sizeof(rig));
        layerFxCacheSalt_ = h;
    }
    // Camadas apagadas ou de outra composição: saem depois de ~10 s sem uso.
    if (!layerFxCache_.empty() && (frameNumber_ & 255u) == 0 && renderFrameNumber_ > 600)
        trim_layer_fx_cache(renderFrameNumber_ - 600, false);
    struct EnvironmentTraceScope {
        scene3d::SceneRenderer& scene;
        bool previous;
        EnvironmentTraceScope(scene3d::SceneRenderer& value, bool enabled) noexcept
            : scene(value), previous(scene.set_environment_trace(enabled)) {}
        ~EnvironmentTraceScope() { (void)scene.set_environment_trace(previous); }
    } environmentTrace(scene3d_, capturePhases.enabled);
    if (previewGraph_.active) return Status{Errc::Busy, "preview graph continuation active"};
    if (!settings.previewPlaying || settings.finalQuality || !snap.temporalEligible)
        temporalPreview_.clear(backend_);
    if (settings.cancelFlag && settings.cancelFlag->load(std::memory_order_acquire)) {
        snap.release_video_frames(); return Errc::Cancelled;
    }
    Status renderEffectFailure=snap.effectFailure;
    EffectFailureScope failureScope{effectFailureSink_,preparingEffects_,renderEffectFailure,false};
    if (!renderEffectFailure.ok()) {
        effect_failure(renderEffectFailure);
        if (settings.finalQuality && !transient_effect_failure(renderEffectFailure)) {
            snap.release_video_frames();
            return renderEffectFailure;
        }
    }
    if (const Status ready = reclaim_failed_transients(); !ready.ok()) {
        snap.release_video_frames(); return ready;
    }
    capturePhases.mark("reclaim");
    if (!settings.rawPlayback && !settings.cachedComposition.valid()) {
        const Status sim = prepare_simulations(snap, settings);
        if (!sim.ok()) {
            snap.release_video_frames();
            if (sim.code() != Errc::Busy) return sim;
            mark_incomplete(__FILE__, __LINE__);
            return OkStatus;
        }
    } else simulationPending_ = false;
    capturePhases.mark("plugin-compute");
    // Pipelines que a varredura do projeto pediu: antes de pegar a imagem da
    // swapchain (compilar segurando a imagem atrasaria a apresentação).
    quality_ = effective_quality(settings);
    heavyQ_ = resolve_heavy(settings);
    if (!settings.rawPlayback && !settings.cachedComposition.valid()) {
        warm_scene_pipelines(snap);
        flush_warmup_preview(settings);
    }
    capturePhases.mark("pipeline-warmup");
    const u64 t0 = monotonic_ns();
    const u64 effectsBypassedBefore = EffectGraph::bypassed_total();
    scene3d_.reset_incomplete();
    videoSourceFailed_ = false;
    sliceApprox_ = false;
    videoUploadMs_ = 0;
    heavyScale_ = settings.finalQuality ? 1.0f : settings.heavyScale;
    heavyStats_.lastParticleSlots = heavyStats_.lastParticleLayers = 0;
    heavyStats_.lastParticleExtraLayers = 0;
    heavyStats_.lastSceneDrawCalls = heavyStats_.lastSceneShadowDrawCalls = heavyStats_.lastSceneInstancedDraws = 0;
    heavyStats_.lastSceneVisible = heavyStats_.lastSceneCulled = heavyStats_.lastSceneTriangles = 0;
    heavyStats_.lastShadowMapSize = 0;

    struct CompletedSceneExposures {
        Renderer& renderer;
        std::unique_ptr<TextureHandle[]> storage;
        std::span<TextureHandle> textures{};
        ~CompletedSceneExposures() {
            renderer.boundedSceneTextures_ = {};
            for (const auto texture : textures) if (texture.valid()) renderer.pool_.release(texture);
        }
    } completed{*this};
    FrameStats exposureStats;
    timings.sceneExposureRecordMs = timings.sceneExposureWaitMs = 0;
    timings.sceneExposureBatches = 0;
    timings.gpuProfileFragmented = false;
    struct CompletedSceneTargets {
        Renderer& renderer;
        std::unique_ptr<StagedSceneTarget[]> storage;
        std::span<StagedSceneTarget> targets{};
        ~CompletedSceneTargets() {
            renderer.stagedSceneTargets_ = {};
            for (const auto& target : targets) for (const auto texture : {target.texture, target.depth})
                if (texture.valid()) {
                    if (target.pendingFrame) renderer.pool_.retire(texture, target.pendingFrame);
                    else renderer.pool_.release(texture);
                }
        }
    } staged{*this};
    if (settings.stageUnblurredScenes && settings.finalQuality && offscreen && offscreen->texture.valid()) {
        const u32 count = unblurred_scene_target_count(snap, 0);
        if (count) {
            staged.storage.reset(new (std::nothrow) StagedSceneTarget[count]{});
            if (!staged.storage) { mark_incomplete(__FILE__, __LINE__); snap.release_video_frames(); return Errc::OutOfMemory; }
            staged.targets = {staged.storage.get(), count};
            Status status = render_staged_scene_targets(snap, settings, offscreen->width, offscreen->height,
                staged.targets, exposureStats, timings);
            if (!renderEffectFailure.ok() && !transient_effect_failure(renderEffectFailure))
                status=renderEffectFailure;
            if (!status.ok()) {
                if (status.code() == Errc::OutOfDeviceMemory) failedGraphFrame_ = backend_->last_submitted_frame();
                mark_incomplete(__FILE__, __LINE__); snap.release_video_frames(); return status;
            }
            // Cold scene resources retain the existing exact-capture retry
            // contract. Do not present or read an unfinished stage as pixels.
            if (scene3d_.incomplete() || std::any_of(staged.targets.begin(), staged.targets.end(),
                [](const StagedSceneTarget& target) { return !target.texture.valid(); })) {
                mark_incomplete(__FILE__, __LINE__); snap.release_video_frames(); return OkStatus;
            }
            stagedSceneTargets_ = staged.targets;
        }
    }
    if (!snap.sceneExposureBatches.empty()) {
        completed.storage.reset(new (std::nothrow) TextureHandle[snap.scenes.size()]{});
        if (!completed.storage) {
            mark_incomplete(__FILE__, __LINE__); snap.release_video_frames();
            return Status{Errc::OutOfMemory, "resultados de exposicao 3D"};
        }
        completed.textures = {completed.storage.get(), snap.scenes.size()};
        const u32 num = std::max(1u, settings.previewNumerator), den = std::max(1u, settings.previewDenominator);
        u32 width = offscreen && offscreen->texture.valid() ? offscreen->width : std::max(1u, snap.compWidth * num / den);
        u32 height = offscreen && offscreen->texture.valid() ? offscreen->height : std::max(1u, snap.compHeight * num / den);
        const u32 maxTexture = backend_->capabilities().maxTexture2D;
        if ((!offscreen || !offscreen->texture.valid()) && (width > maxTexture || height > maxTexture)) {
            const f32 factor = static_cast<f32>(maxTexture) / std::max(width, height);
            width = std::max(1u, static_cast<u32>(width * factor)); height = std::max(1u, static_cast<u32>(height * factor));
        }
        Status prepared = render_bounded_scene_exposures(snap, settings, width, height,
            completed.textures, exposureStats, timings);
        if (settings.finalQuality && !renderEffectFailure.ok() && !transient_effect_failure(renderEffectFailure))
            prepared=renderEffectFailure;
        if (!prepared.ok()) {
            if (prepared.code() == Errc::OutOfDeviceMemory) failedGraphFrame_ = backend_->last_submitted_frame();
            mark_incomplete(__FILE__, __LINE__); snap.release_video_frames();
            // 1.0.7.1: amostra 3D incompleta com upload ou ambiente ainda a
            // caminho é transitória: o quadro fica incompleto e o export espera
            // e refaz (como render_staged_scene_targets), em vez de falhar.
            // 1.1.4: o modelo cujo upload falhou por memória e espera a nova
            // tentativa (SceneRenderer::model) também é transitório.
            if (prepared.code() == Errc::InvalidState
                && (pending_uploads() != 0 || environment_pending() || scene3d_.model_retry_pending()))
                return OkStatus;
            return prepared;
        }
        boundedSceneTextures_ = completed.textures;
    }
    capturePhases.mark("scene-stages");
    if (settings.finalQuality && !renderEffectFailure.ok() && !transient_effect_failure(renderEffectFailure)) {
        snap.release_video_frames();
        return renderEffectFailure;
    }

    // SceneStatsSink reports cumulative builds within the main GPU frame.
    // Merge completed earlier submissions once, after that sink has run.
    const HeavyStats stagedStats = heavyStats_;
    heavyStats_.lastSceneDrawCalls = heavyStats_.lastSceneShadowDrawCalls = heavyStats_.lastSceneInstancedDraws = 0;
    heavyStats_.lastSceneVisible = heavyStats_.lastSceneCulled = heavyStats_.lastSceneTriangles = 0;
    heavyStats_.lastShadowMapSize = 0;

    if (settings.cancelFlag && settings.cancelFlag->load(std::memory_order_acquire)) {
        snap.release_video_frames(); return Errc::Cancelled;
    }

    FrameBegin fb;
    // Alvo offscreen (export, captura): frame SEM swapchain. Com begin_frame o
    // backend adquiria uma imagem da tela e a apresentava vazia a cada quadro
    // exportado — e disputava a superfície com o ciclo de vida do app.
    const bool offscreenFrame = (offscreen && offscreen->texture.valid()) || settings.previewCacheOnly;
    const u64 acquireStarted = monotonic_ns();
    if (const Status s = offscreenFrame ? backend_->begin_offscreen_frame(fb) : backend_->begin_frame(fb); !s.ok()) {
        // Sem imagem de swapchain neste vsync (superfície em recriação): os
        // frames de vídeo deste snapshot só são soltos — não houve GPU.
        snap.release_video_frames();
        return s;
    }
    const u64 tBegin = monotonic_ns();
    timings.acquireWaitMs = static_cast<f32>(static_cast<f64>(tBegin - acquireStarted) * 1e-6);
    capturePhases.mark("begin-frame");

    // RAW never touches the text subsystem.
    if (!settings.rawPlayback) {
        // Revisão própria deste renderer (não o `dirty` global): o renderer do
        // export também sobe o atlas, e apagar o flag por ele deixava a
        // textura da prévia sem os glifos que só o export rasterizou.
        bool dirty = text::glyph_atlas_revision() != glyphAtlasRev_;
        if (!glyphAtlas_.valid()) {
            TextureDesc d;
            d.width = d.height = text::kGlyphAtlasSize;
            d.format = SurfaceFormat::R8;
            d.sampled = true;
            d.transferDst = true;
            d.debugName = "atlas-de-glifos";
            auto t = backend_->create_texture(d);
            if (t.ok()) glyphAtlas_ = *t;
            dirty = true;
        }
        if (glyphAtlas_.valid() && dirty) {
            PendingUpload up;
            up.texture = glyphAtlas_;
            up.bytesPerRow = text::kGlyphAtlasSize;
            glyphAtlasRev_ = text::copy_glyph_atlas(up.data, &glyphAtlasGen_);
            uploads_.push_back(std::move(up));
            ++heavyStats_.glyphAtlasUploads;
            heavyStats_.glyphAtlasUploadBytes += static_cast<u64>(text::kGlyphAtlasSize) * text::kGlyphAtlasSize;
        }
        u32 rasterized = 0, resets = 0;
        text::glyph_atlas_stats(rasterized, resets);
        heavyStats_.glyphsRasterized += rasterized - glyphRasterSeen_;
        heavyStats_.glyphAtlasResets += resets - glyphResetSeen_;
        glyphRasterSeen_ = rasterized;
        glyphResetSeen_ = resets;
    }
    flush_uploads();
    capturePhases.mark("uploads");
    pool_.begin_frame(*backend_, fb.frameNumber);
    graph_.reset();
    effectVideoImages_.clear();
    arena_.reset();
    draws_.clear();
    lastZeroCopy_ = false;
    framesInFlight_.clear();

    // --- Alvo da composição: resolução de PREVIEW, coordenadas de COMPOSIÇÃO.
    u32 cw = 0, ch = 0;
    if (settings.cachedComposition.valid()) {
        const auto desc = backend_->texture_desc(settings.cachedComposition);
        cw = desc.width; ch = desc.height;
    } else if (offscreen && offscreen->texture.valid()) {
        cw = offscreen->width;
        ch = offscreen->height;
    } else {
        const u32 num = std::max(1u, settings.previewNumerator);
        const u32 den = std::max(1u, settings.previewDenominator);
        cw = std::max(1u, snap.compWidth * num / den);
        ch = std::max(1u, snap.compHeight * num / den);
        const u32 maxTex = backend_->capabilities().maxTexture2D;
        if (cw > maxTex || ch > maxTex) {
            const f32 r = static_cast<f32>(maxTex) / static_cast<f32>(std::max(cw, ch));
            cw = std::max(1u, static_cast<u32>(static_cast<f32>(cw) * r));
            ch = std::max(1u, static_cast<u32>(static_cast<f32>(ch) * r));
        }
    }
    TextureDesc compDesc;
    compDesc.width = cw;
    compDesc.height = ch;
    compDesc.format = kWorkFormat;
    compDesc.sampled = true;
    compDesc.renderTarget = true;
    compDesc.transferSrc = true;
    // Quadro guardado da prévia: RGBA8 sRGB (4 B/px, metade do RGBA16F). A
    // saída já limita a [0,1] e codifica em sRGB, então o quadro em memória é o
    // mesmo que a tela mostraria; a composição continua em 16F linear.
    TextureDesc cacheDesc = compDesc;
    cacheDesc.format = kPreviewCacheFormat;
    PreviewFrame* cached = nullptr;
    previewCacheHit_ = false;
    const bool usePreviewCache = !settings.cachedComposition.valid() && !settings.previewCacheBypass
        && (!offscreen || offscreen->display.valid()) && !settings.finalQuality && !settings.rawPlayback
        && settings.previewCacheRevision && previewCacheCapacity_;
    if (usePreviewCache) {
        for (auto& f : previewFrames_) if (f.time == snap.time.value) { cached = &f; break; }
        if (!cached && previewFrames_.size() >= previewCacheCapacity_) {
            cached = &*std::min_element(previewFrames_.begin(), previewFrames_.end(),
                [](const auto& a, const auto& b) { return a.used < b.used; });
            // Poll; never stall playback or allocate replacements above the
            // budget while a prior submission is still reading this slot.
            if (!backend_->wait_frame(cached->gpuFrame, 0).ok()) cached = nullptr;
            else {
                cached->complete = false; cached->time = -1;
                publish_preview_buffer_ranges();
            }
        }
        if (!cached && previewFrames_.size() < previewCacheCapacity_) {
            previewFrames_.push_back({}); cached = &previewFrames_.back();
        }
        if (cached && !cached->texture.valid()) {
            auto texture = backend_->create_texture(cacheDesc);
            if (texture.ok()) cached->texture = *texture;
        }
        if (cached) {
            cached->time = snap.time.value;
            cached->used = ++previewCacheUse_;
            cached->gpuFrame = fb.frameNumber;
            previewCacheHit_ = cached->complete && cached->texture.valid();
            if (!cached->texture.valid()) cached = nullptr;
        }
    }
    const FGTexture cacheTex = cached ? graph_.import_texture("preview-cache", cached->texture, cacheDesc) : FGTexture{};
    if (settings.cachedComposition.valid() && settings.cachedCompositionPixels) {
        // Inside the opened frame: backend copies CPU bytes into its ordinary
        // upload stream. No synchronous submit/readback on the UI/display path.
        const Status uploaded = backend_->upload_texture(settings.cachedComposition, settings.cachedCompositionPixels, cw * 8);
        if (!uploaded.ok()) {
            pool_.end_frame();
            (void)backend_->discard_frame();
            snap.release_video_frames(); return uploaded;
        }
    }
    TextureHandle uploadedNested{};
    const auto uploadNested = [&](auto&& visit, FrameSnapshot& frame) -> Status {
        const auto& cached = frame.cachedComposition;
        if (cached.texture.valid() && cached.pixels && cached.texture != uploadedNested) {
            const TextureDesc desc = backend_->texture_desc(cached.texture);
            const Status uploaded = backend_->upload_texture(cached.texture, cached.pixels, desc.width * 8);
            if (!uploaded.ok()) return uploaded;
            uploadedNested = cached.texture;
        }
        for (auto& child : frame.nested) if (child) {
            const Status uploaded = visit(visit, *child);
            if (!uploaded.ok()) return uploaded;
        }
        return OkStatus;
    };
    if (const Status uploaded = uploadNested(uploadNested, snap); !uploaded.ok()) {
        pool_.end_frame();
        (void)backend_->discard_frame();
        snap.release_video_frames();
        return uploaded;
    }
    const FGTexture comp = settings.cachedComposition.valid()
                         ? graph_.import_texture("prerender-540p", settings.cachedComposition, compDesc)
                         : previewCacheHit_ ? cacheTex
                         : (offscreen && offscreen->texture.valid())
                         ? graph_.import_texture("composicao", offscreen->texture, compDesc)
                         : graph_.create_texture("composicao", compDesc);
    Status previewSourceStatus = OkStatus;
    currentScenes_ = &snap.scenes;
    if (offscreen) {
        const auto scene = std::find_if(snap.scenes.begin(), snap.scenes.end(), [&](const scene3d::SceneFrame& group) {
            return scene_uses_environment(snap, group);
        });
        if (scene != snap.scenes.end()) scene3d_.finish_environment(scene->environment);
    }
    capturePhases.mark("scene-environment");
    compTargetW_ = cw;
    compTargetH_ = ch;

    if (previewCacheHit_ || settings.cachedComposition.valid()) {
        // The complete composition already contains text, effects and 3D.
        // Only the ordinary output pass (zoom, pan, display transform) remains.
    } else if (settings.rawPlayback) {
        const bool decoded = !snap.layers.empty() && build_video_source(snap.layers.front(), 0, cw, ch, comp, fb.frameNumber);
        if (decoded && snap.layers.front().source.frame->hardwareBuffer)
            framesInFlight_.push_back(snap.layers.front().source.frame);
        if (!decoded) {
            // Missing RAW pixels are not a successful black video frame. Keep
            // the last visible picture on backends that can discard safely,
            // and let Engine retry without advancing presentation telemetry.
            mark_incomplete(__FILE__, __LINE__);
            previewSourceStatus = Status{Errc::DecodeFailed, "frame RAW indisponivel para GPU"};
        }
    } else {
    upload_glyphs(snap);
    upload_masks(snap);
    upload_vectors(snap);
    upload_particle_history(snap);
    renderFrameNumber_ = fb.frameNumber;   // o relógio dos buffers extras das partículas (2D e cena)
    compose_layers(snap, comp, compDesc, fb.frameNumber, draws_, 0);
    }
    if (!offscreenFrame && fb.backbuffer.valid() && !previewCacheHit_ && videoSourceFailed_) {
        // A missing main source must not remove a video layer for one display
        // tick. Auxiliary temporal samples retain their existing valid-source
        // fallback; this applies only to absent/unusable main video pixels.
        mark_incomplete(__FILE__, __LINE__);
        previewSourceStatus = Status{Errc::DecodeFailed, "pixels principais do video indisponiveis"};
    }
    // A raiz de novo (as pré-composições trocaram o estado em curso).
    currentScenes_ = &snap.scenes;
    currentSnap_ = &snap;
    compTargetW_ = cw;
    compTargetH_ = ch;
    EffectBuildContext ctx(graph_, shaders_, arena_, *this, kWorkFormat,
                           std::min<u32>(backend_->capabilities().maxTexture2D, 8192));
    if (cached && !previewCacheHit_) {
        // Composição nova: uma cópia para o quadro guardado (RGBA8 sRGB).
        const Vec4 copyMap{1.0f, 1.0f, 0.0f, 0.0f};
        const u32 copy = ctx.fullscreen_pass("previa-cache", PassStage::Output, cacheTex, ShaderId::common_copy_frag,
                                             {PassTexture{comp, {}, CommonSampler::NearestClamp}},
                                             &copyMap, sizeof(copyMap));
        if (copy == kInvalidIndex) { cached->complete = false; cached->time = -1; cached = nullptr; }
        else graph_.mark_side_effect(copy);   // ninguém lê o slot neste quadro
    }

    // --- Saída.
    // Teste do passe de saída sem swapchain (OffscreenTarget::display): o
    // alvo, o tamanho e a rotação vêm do alvo; tudo o mais é o caminho da tela.
    const bool displayTest = offscreen && offscreen->display.valid() && !offscreen->yPlane.valid();
    if ((!offscreen && !settings.previewCacheOnly && fb.backbuffer.valid()) || displayTest) {
        const TextureHandle bbTex = displayTest ? offscreen->display : fb.backbuffer;
        const u32 bbW = displayTest ? offscreen->displayWidth : fb.backbufferWidth;
        const u32 bbH = displayTest ? offscreen->displayHeight : fb.backbufferHeight;
        const SurfaceFormat bbFormat = displayTest ? backend_->texture_desc(offscreen->display).format : fb.backbufferFormat;
        const SurfaceRotation rotation = displayTest ? offscreen->displayRotation : fb.rotation;
        TextureDesc bbDesc;
        bbDesc.width = bbW;
        bbDesc.height = bbH;
        bbDesc.format = bbFormat;
        const FGTexture bb = graph_.import_texture("swapchain", bbTex, bbDesc);
        auto pOut = shaders_.pipeline(PipelineKey::graphics(ShaderId::composite_layer_vert,
                                                            ShaderId::composite_output_frag, bbFormat));
        if (!pOut.ok()) {
            mark_incomplete(__FILE__, __LINE__);
            previewSourceStatus = pOut.status();
        }
        // A composição encaixada (letterbox) no espaço LÓGICO do display, e a
        // pré-rotação aplicada no clip: o compositor do sistema não precisa
        // girar a imagem (o que custaria um passe a mais por frame, dele).
        const bool swap = rotation == SurfaceRotation::Rotate90 || rotation == SurfaceRotation::Rotate270;
        const f32 dispW = static_cast<f32>(swap ? bbH : bbW);
        const f32 dispH = static_cast<f32>(swap ? bbW : bbH);
        const f32 compW = static_cast<f32>(snap.compWidth), compH = static_cast<f32>(snap.compHeight);
        const f32 fit = std::min(dispW / compW, dispH / compH) * std::max(0.01f, settings.viewportZoom);
        const f32 ox = (dispW - compW * fit) * 0.5f + settings.viewportPan.x;
        const f32 oy = (dispH - compH * fit) * 0.5f + settings.viewportPan.y;
        Mat4 dispFromComp = Mat4::translation(Vec3{ox, oy, 0}) * Mat4::scale(Vec3{fit, fit, 1});
        Mat4 clip = clip_from_comp(dispW, dispH) * dispFromComp;
        f32 angle = 0.0f;
        switch (rotation) {
            case SurfaceRotation::Rotate90:  angle = 90.0f; break;
            case SurfaceRotation::Rotate180: angle = 180.0f; break;
            case SurfaceRotation::Rotate270: angle = 270.0f; break;
            default: break;
        }
        if (angle != 0.0f) clip = Mat4::from_quat(Quat::from_axis_angle(Vec3{0, 0, 1}, angle * kDeg2Rad)) * clip;

        const Vec4 bg = settings.editorBackground;
        // AE layers (B10): as guias do visor vão no mesmo bloco (output.frag).
        const Vec4 guides{settings.finalQuality ? 0.0f : static_cast<f32>(settings.previewGuides & 31u),
                          settings.guideGridSpacing, compW, compH};
        const u32 rgb = settings.guideGridRgb;
        const Vec4 gridStyle{static_cast<f32>((rgb >> 16) & 255u) / 255.f,
                             static_cast<f32>((rgb >> 8) & 255u) / 255.f,
                             static_cast<f32>(rgb & 255u) / 255.f,
                             static_cast<f32>(settings.guideGridBlend)};
        const Vec4 displayParams[] = {bg, guides, gridStyle};
        void* ubo = arena_.alloc(sizeof(displayParams), 16);
        if (ubo) std::memcpy(ubo, displayParams, sizeof(displayParams));
        else mark_incomplete_memory(__FILE__, __LINE__);
        // Largura da composição em pixels do display: o shader de saída troca a
        // amostra única por uma média de área quando a imagem encolhe (zoom
        // pequeno, preview em tela menor que o alvo) — sem cintilar.
        // Fundo transparente: xadrez atrás da composição (só na tela; o export
        // lê a composição com alfa). Casas de ~1/40 do lado menor do display.
        const f32 checker = snap.background.w < 0.5f
            ? std::max(6.0f, std::round(std::min(dispW, dispH) / 40.0f)) : 0.0f;
        struct Cap { PipelineHandle p; FGTexture comp; u64 sampler; Mat4 clip; f32 w, h; f32 dither; void* ubo; f32 dispW; f32 checker; }
            // Omega chrome (área 02): pixels reais = vizinho mais próximo na saída.
            cap{pOut.ok() ? *pOut : PipelineHandle{}, comp,
                shaders_.sampler(settings.pixelPreview && !settings.finalQuality ? CommonSampler::NearestClamp
                                                                                : CommonSampler::LinearClamp).id,
                clip, compW, compH, settings.dither ? 1.0f : 0.0f, ubo, compW * fit, checker};
        const Vec4 clear = settings.pasteboard;
        const u32 pass = graph_.add_raster_pass("saida", PassStage::Output, bb, LoadOp::Clear, clear,
                                                [cap](PassContext& pc) {
            if (!cap.p.valid() || !cap.ubo) return;
            pc.cmds.bind_pipeline(cap.p);
            LayerPush push;
            push.clipFromLayer = cap.clip;
            push.region = Vec4{0.0f, 0.0f, cap.w, cap.h};
            push.uvRect = Vec4{0.0f, 0.0f, 1.0f, 1.0f};
            const f32 texelsPerPixel = static_cast<f32>(pc.desc(cap.comp).width) / std::max(1.0f, cap.dispW);
            push.params = Vec4{cap.dither, texelsPerPixel, cap.checker, 0};
            pc.cmds.bind_texture(0, pc.texture(cap.comp), SamplerHandle{cap.sampler});
            pc.cmds.set_uniforms(cap.ubo, sizeof(displayParams));
            pc.cmds.push_constants(&push, sizeof(push));
            pc.cmds.draw(6);
        });
        graph_.read(pass, comp);
        // O alvo de teste é uma textura comum (não há apresentação): fica
        // legível para o `read_texture` de quem chamou.
        graph_.set_output(bb, displayTest ? ResourceState::ShaderRead : ResourceState::Present);
    } else if (offscreen && offscreen->yPlane.valid() && offscreen->uvPlane.valid()) {
        // Export: composição → NV12 na GPU (o encoder recebe planos prontos).
        const u32 ow = cw, oh = ch;
        FGTexture yuvSource = comp;
        if (offscreen->enhanceDetail) {
            const FGTexture enhanced = ctx.texture("export-detail", ow, oh);
            struct DetailUniforms { Vec4 geometry; Vec4 detail; } detail{
                Vec4{static_cast<f32>(cw), static_cast<f32>(ch), 1.0f / cw, 1.0f / ch},
                Vec4{hyper::kDetailStrength * 0.01f, 0.0f, 0.0f, 0.0f}};
            if (ctx.fullscreen_pass("export-detail", PassStage::Output, enhanced, ShaderId::effects_adaptive_detail_frag,
                    {PassTexture{comp, {}, CommonSampler::LinearClamp}}, &detail, sizeof(detail)) != kInvalidIndex)
                yuvSource = enhanced;
        }
        // Empacotado: 4 bytes por fragmento num RGBA8 de 1/4 da largura (a
        // memória é a mesma do R8/RG8; o custo do passe era por fragmento).
        const bool packed = offscreen->packedYuv && (ow % 4u) == 0;
        TextureDesc yd;
        yd.width = packed ? ow / 4 : ow;
        yd.height = oh;
        yd.format = packed ? SurfaceFormat::RGBA8 : SurfaceFormat::R8;
        yd.renderTarget = true;
        yd.transferSrc = true;
        TextureDesc uvd = yd;
        uvd.width = packed ? ow / 4 : ow / 2;
        uvd.height = oh / 2;
        uvd.format = packed ? SurfaceFormat::RGBA8 : SurfaceFormat::RG8;
        const ShaderId yuvShader = packed ? ShaderId::export_yuv_encode_packed_frag : ShaderId::export_yuv_encode_frag;
        const FGTexture yTex = graph_.import_texture("export-y", offscreen->yPlane, yd);
        const FGTexture uvTex = graph_.import_texture("export-cbcr", offscreen->uvPlane, uvd);
        struct YuvUniforms { Vec4 cfg; Vec4 matrix; };
        const f32 dither = offscreen->encodeDither ? 1.0f : 0.0f;
        const YuvUniforms uy{Vec4{0.0f, dither, 0, 0}, Vec4{0.2126f, 0.0722f, 0, 0}};
        const YuvUniforms uc{Vec4{1.0f, dither, 0, 0}, Vec4{0.2126f, 0.0722f, 0, 0}};
        // surface-direct confirmado no 1o pacote: só o R'G'B' (sem NV12 nem readback).
        const bool nv12 = !(offscreen->rgbOnly && offscreen->rgb.valid());
        if (nv12) {
            const u32 py = ctx.fullscreen_pass("export-y", PassStage::Output, yTex, yuvShader,
                                               {PassTexture{yuvSource, {}, CommonSampler::NearestClamp}}, &uy, sizeof(uy));
            const u32 pc = ctx.fullscreen_pass("export-cbcr", PassStage::Output, uvTex, yuvShader,
                                               {PassTexture{yuvSource, {}, CommonSampler::NearestClamp}}, &uc, sizeof(uc));
            if (py != kInvalidIndex) graph_.mark_side_effect(py);
            if (pc != kInvalidIndex) graph_.mark_side_effect(pc);
        }
        if (offscreen->rgb.valid()) {
            // surface-direct: o MESMO R'G'B' de 8 bits que o NV12 codifica, num
            // alvo com memória de AHardwareBuffer que a Surface do encoder lê.
            const TextureDesc have = backend_->texture_desc(offscreen->rgb);
            if (have.width == ow && have.height == oh) {
                TextureDesc rd;
                rd.width = ow; rd.height = oh;
                // O formato do próprio alvo: RGBA8 no AHardwareBuffer (Android),
                // BGRA8 no CVPixelBuffer (iOS) — o pipeline segue o alvo.
                rd.format = have.format == SurfaceFormat::BGRA8 ? SurfaceFormat::BGRA8 : SurfaceFormat::RGBA8;
                rd.sampled = true; rd.renderTarget = true;
                const FGTexture rgbTex = graph_.import_texture("export-rgb", offscreen->rgb, rd);
                const YuvUniforms ur{Vec4{0.0f, dither, 0, 0}, Vec4{0.2126f, 0.0722f, 0, 0}};
                const u32 pr = ctx.fullscreen_pass("export-rgb", PassStage::Output, rgbTex, ShaderId::export_rgb_encode_frag,
                    {PassTexture{yuvSource, {}, CommonSampler::NearestClamp}}, &ur, sizeof(ur));
                if (pr != kInvalidIndex) graph_.mark_side_effect(pr);
            }
        }
        graph_.set_output(comp, ResourceState::ShaderRead);
    } else {
        graph_.set_output(comp, ResourceState::ShaderRead);
    }

    RenderCompletion completion;
    completion.frame = fb;
    completion.exposureStats = exposureStats;
    completion.stagedStats = stagedStats;
    completion.cached = cached;
    completion.targets = staged.targets;
    completion.effectsBefore = effectsBypassedBefore;
    completion.began = tBegin;
    completion.buildFrame = fb.frameNumber;
    completion.width = cw; completion.height = ch;
    completion.offscreen = offscreenFrame;
    capturePhases.mark("graph-build");
    const bool terminalEffectFailure=settings.finalQuality && !renderEffectFailure.ok()
        && !transient_effect_failure(renderEffectFailure);
    const bool canSegmentOffscreen = settings.allowGraphSegments && offscreenFrame
        && offscreen && offscreen->texture.valid();
    u32 passesPerSegment = 0;
#if defined(__ANDROID__)
    // Keep Android Vulkan's split budget, with a fence before reusing each
    // frame context. Some drivers crash recording multiple primaries per frame.
    if (canSegmentOffscreen && settings.finalQuality)
        passesPerSegment = backend_->export_pass_budget();
#endif
    Status result = previewSourceStatus;
    if (terminalEffectFailure) result = renderEffectFailure;
    else if (result.ok() && !passesPerSegment) result = graph_.compile(pool_);
    capturePhases.mark("graph-compile");
    bool frameOpen = true;
    bool segmented = false;
    if (!terminalEffectFailure && result.code() == Errc::OutOfDeviceMemory && settings.allowGraphSegments
        && !offscreen && !offscreenFrame && fb.backbuffer.valid()
        && backend_->can_discard_frame() && backend_->can_lease_presentable_frame()
        && !incomplete_ && !scene3d_.incomplete()
        && EffectGraph::bypassed_total() == effectsBypassedBefore) {
        const Status lease = backend_->begin_presentable_frame_lease();
        if (lease.ok()) {
            auto& pending = previewGraph_;
            pending.active = pending.initial = true;
            pending.snapshot = &snap;
            pending.settings = settings;
            pending.completion = completion;
            timings.gpuProfileFragmented = true;
            read_timings(timings);
            pending.timings = timings;
            stats = {};
            pending.started = monotonic_ns();
            pending.activeRecordNs = pending.started - tBegin;
            pending.exposureCount = static_cast<u32>(completed.textures.size());
            pending.exposureTextures = std::move(completed.storage);
            completed.textures = {};
            pending.stagedCount = static_cast<u32>(staged.targets.size());
            pending.stagedTargets = std::move(staged.storage);
            staged.targets = {};
            backend_->begin_external_image_scope();
            graph_.release(pool_);
            pool_.end_frame();
            const Status submitted = backend_->discard_frame();
            pending.waitingFrame = backend_->last_submitted_frame();
            if (!submitted.ok()) {
                cancel_preview_graph();
                return submitted;
            }
            // Ownership spans turns: do not release FrameRefs, reset the CPU
            // arena, publish a cache slot or count presentation before final.
            return Status{Errc::Busy, "preview graph continuation pending"};
        }
    }
    if (!terminalEffectFailure && canSegmentOffscreen
        && ((result.ok() && passesPerSegment) || result.code() == Errc::OutOfDeviceMemory)) {
        const u32 batch = result.ok() ? passesPerSegment : 1u;
        result = render_segmented_graph(settings, fb, timings, frameOpen, batch);
        segmented = result.ok();
        if (cached) cached->gpuFrame = fb.frameNumber;
    }
    if (result.ok()) {
        if (!segmented) graph_.execute(*fb.commands, settings.gpuTimers);
        // Export: os planos NV12 vão para os buffers de leitura no mesmo frame.
        if (offscreen && offscreen->yReadback.valid() && offscreen->uvReadback.valid()
            && offscreen->yPlane.valid() && offscreen->uvPlane.valid()
            && !(offscreen->rgbOnly && offscreen->rgb.valid())) {
            fb.commands->end_render_pass();
            fb.commands->copy_texture_to_buffer(offscreen->yPlane, offscreen->yReadback);
            fb.commands->copy_texture_to_buffer(offscreen->uvPlane, offscreen->uvReadback);
        }
    } else {
        AUREA_LOG_ERROR("FrameGraph nao compilou: %s", result.message().data());
    }
    capturePhases.mark("graph-execute");
    completion.frame = fb;
    const Status finished = finish_render(snap, settings, offscreen, result, frameOpen, completion, stats, timings);
    capturePhases.mark("submit");
    return finished;
}

Status Renderer::finish_render(FrameSnapshot& snap, const RenderSettings& settings,
    const OffscreenTarget* offscreen, Status result, bool frameOpen, RenderCompletion& completion,
    FrameStats& stats, RenderTimings& timings) noexcept {
    graph_.release(pool_);
    pool_.end_frame();

    const u64 tRecorded = monotonic_ns();
    // Relatório #5 ("metade dos quadros sai preta tocando"): um quadro que deixou
    // camada de fora (vídeo sem quadro, 3D ou efeito a caminho) ia para a tela assim
    // mesmo. Tocando, com um quadro completo já na tela, ele é descartado e a tela
    // repete o último bom — até 12 seguidos, para nunca congelar.
    // 1.2.2: "o A na tela enquanto o B do par chega" (mistura/movimento de pixels,
    // Retime óptico, Time Remap com mistura) não é quadro faltando: a imagem está
    // inteira. Antes ele também era descartado, e tocando o par quase nunca vinha
    // a tempo — a tela repetia o quadro velho até 12 vezes ("o app ficou lento").
    // Ele segue fora do cache de prévia (incomplete_ abaixo); o export não passa aqui.
    const bool onlyPairWait = incomplete_ && pairWaitMarks_ > 0 && pairWaitMarks_ == incompleteMarks_;
    const bool incompleteNow = (incomplete_ && !onlyPairWait) || scene3d_.incomplete() || snap.missingVideoFrames > 0
        || EffectGraph::bypassed_total() != completion.effectsBefore;
    const bool holdLast = result.ok() && settings.previewPlaying && incompleteNow && presentedComplete_
        && heldIncomplete_ < 12;
    const bool discardPresentation = (!result.ok() || holdLast) && !completion.offscreen
        && completion.frame.backbuffer.valid() && backend_->can_discard_frame();
    if (!completion.offscreen && completion.frame.backbuffer.valid()) {
        if (discardPresentation && holdLast) ++heldIncomplete_;
        else if (result.ok()) { heldIncomplete_ = 0; presentedComplete_ = presentedComplete_ || !incompleteNow; }
        if (result.ok() && !incompleteNow) presentedComplete_ = true;
        if (!settings.previewPlaying) heldIncomplete_ = 0;
    }
    if (!completion.offscreen && settings.previewPlaying && !settings.previewCacheOnly && result.ok()) {
        if (holdLast) ++heavyStats_.playHeld;
        else if (snap.time.value != heavyStats_.lastPlayFrame) {
            heavyStats_.lastPlayFrame = snap.time.value;
            if (onlyPairWait) ++heavyStats_.playPairWait; else ++heavyStats_.playComplete;
        }
    }
    const Status endStatus = frameOpen ? (discardPresentation ? backend_->discard_frame() : backend_->end_frame()) : OkStatus;
    if (frameOpen && endStatus.ok() && completion.offscreen && settings.offscreenFenceSubmitted)
        settings.offscreenFenceSubmitted(settings.offscreenFenceContext, completion.frame.frameNumber);
    if (result.code() == Errc::OutOfDeviceMemory && endStatus.ok())
        failedGraphFrame_ = backend_->last_submitted_frame();
    settle_layer_fx_cache(result.ok() && endStatus.ok());
    if (!endStatus.ok()) for (auto& target : completion.targets)
        if (target.texture.valid()) target.pendingFrame = completion.frame.frameNumber;
    // TimeSlice com faixa aproximada: parado (e no scrub, no preparo do buffer,
    // na captura), o quadro fica INCOMPLETO — o render seguinte pede a próxima
    // faixa ao decoder. Antes ele saía "pronto": o Engine não redesenhava
    // quando a faixa chegava, a prévia parada ficava com as aproximadas e o
    // play começava sem as faixas de trás. Tocando, passa sem redesenho a cada
    // quadro decodificado. Nos dois casos não entra no cache como pronto.
    if (sliceApprox_ && !settings.previewPlaying) mark_incomplete(__FILE__, __LINE__);
    if (!incomplete_ && scene3d_.incomplete()) {
        incompleteFile_ = scene3d_.incomplete_file(); incompleteLine_ = scene3d_.incomplete_line();
    } else if (!incomplete_ && EffectGraph::bypassed_total() != completion.effectsBefore) {
        incompleteFile_ = "efeito ignorado (EffectGraph)"; incompleteLine_ = 0;
    }
    incomplete_ = incomplete_ || scene3d_.incomplete()
        || EffectGraph::bypassed_total() != completion.effectsBefore;
    temporalPreview_.complete(result.ok() && endStatus.ok() && !incomplete_ && !unavailable_
        && !snap.missingVideoFrames && !snap.staleVideoFrames && !environment_pending());
    // 0.5.2 (E1): o que o 3D nunca vai ter (modelo que falhou ao subir) não
    // segura o quadro: ele sai como a prévia mostra e o export avisa.
    if (scene3d_.unavailable()) mark_unavailable(scene3d_.unavailable_file(), scene3d_.unavailable_line());
    if (completion.cached) completion.cached->complete = result.ok() && endStatus.ok() && !incomplete_
        && !sliceApprox_ && !snap.missingVideoFrames && !snap.staleVideoFrames
        && EffectGraph::bypassed_total() == completion.effectsBefore
        && !scene3d_.incomplete()
        && (snap.scenes.empty() || !environment_pending());
    if (completion.cached) publish_preview_buffer_ranges();
    if (!result.ok() || !endStatus.ok()) drop_unrecorded_caches(completion.buildFrame);
    if (!uploads_.empty()) {
        // Intermediate image/flow caches built from an unavailable upload are
        // not reusable after that upload succeeds. Destruction is GPU-deferred.
        for (auto& [key, image] : images_) destroy_image_linear(image);
        for (auto& [key, flow] : flowCache_)
            for (auto texture : flow.tex) if (texture.valid()) backend_->destroy_texture(texture);
        flowCache_.clear();
        heavyStats_.flowCacheBytes = 0;
    }
    const u64 tEnd = monotonic_ns();

    // External images remain owned by the decoder until GPU completion. CPU
    // planes have already been copied into backend staging by upload_texture;
    // keeping those ImageReader buffers across GPU frames starves temporal effects.
    for (FrameRef& fr : framesInFlight_) {
        DecodedFrame* raw = fr.detach();
        if (raw) backend_->defer_until_gpu_done([](void* p) { static_cast<DecodedFrame*>(p)->release(); }, raw);
    }
    framesInFlight_.clear();
    snap.release_video_frames();

    collect_resources(completion.buildFrame);

    timings.videoUploadMs = videoUploadMs_;
    timings.cpuRecordMs = static_cast<f32>(static_cast<f64>(tRecorded - completion.began) * 1e-6) + timings.sceneExposureRecordMs;
    timings.presentMs = static_cast<f32>(static_cast<f64>(tEnd - tRecorded) * 1e-6);
    read_timings(timings);

    heavyStats_.lastSceneDrawCalls += completion.stagedStats.lastSceneDrawCalls;
    heavyStats_.lastSceneShadowDrawCalls += completion.stagedStats.lastSceneShadowDrawCalls;
    heavyStats_.lastSceneInstancedDraws += completion.stagedStats.lastSceneInstancedDraws;
    heavyStats_.lastSceneVisible += completion.stagedStats.lastSceneVisible;
    heavyStats_.lastSceneCulled += completion.stagedStats.lastSceneCulled;
    heavyStats_.lastSceneTriangles += completion.stagedStats.lastSceneTriangles;
    heavyStats_.lastShadowMapSize = std::max(heavyStats_.lastShadowMapSize, completion.stagedStats.lastShadowMapSize);

    stats.passesExecuted = graph_.stats().passesExecuted + completion.exposureStats.passesExecuted;
    stats.passesCulled = graph_.stats().passesCulled + completion.exposureStats.passesCulled;
    stats.drawCalls = static_cast<u32>(draws_.size()) + graph_.stats().passesExecuted + completion.exposureStats.drawCalls;
    stats.layersRendered = static_cast<u32>(draws_.size());
    stats.previewWidth = completion.width;
    stats.previewHeight = completion.height;
    stats.gpuMs = timings.gpuMeasured ? timings.gpuTotalMs : 0.0f;
    stats.gpuMemoryBytes = backend_->memory_stats().usedBytes;
    ++framesRendered_;

    if (!result.ok()) return result;
    return endStatus;
}

void Renderer::set_effect_preview_source(std::vector<u8> rgba, u32 width, u32 height) noexcept {
    if (previewGraph_.active) return;
    if (width == 0 || height == 0) {   // sem foto: volta para a cartela de teste
        if (previewSrcTex_.valid()) backend_->destroy_texture(previewSrcTex_);
        previewSrcTex_ = TextureHandle{};
        previewSrc_.clear();
        previewSrcW_ = previewSrcH_ = 0;
        previewSrcDirty_ = false;
        return;
    }
    if (rgba.size() < static_cast<usize>(width) * height * 4) return;
    if (previewSrcTex_.valid() && (width != previewSrcW_ || height != previewSrcH_)) {
        backend_->destroy_texture(previewSrcTex_);
        previewSrcTex_ = TextureHandle{};
    }
    previewSrc_ = std::move(rgba);
    previewSrcW_ = width;
    previewSrcH_ = height;
    previewSrcDirty_ = true;
}

Status Renderer::render_effect_preview(const EffectRegistry& effects, EffectTypeId type,
                                       u32 width, u32 height, std::vector<u8>& outRgba,
                                       bool comparison, bool pluginAdmission) noexcept {
    // A prévia estática de sempre: um quadro, foto (ou cartela), sem fonte da CPU.
    PreviewFrameSpec spec;
    spec.comparison = comparison;
    spec.pluginAdmission = pluginAdmission;
    if (comparison) { spec.localTime = 18; spec.clipProgress = 0.5f; }
    return render_effect_preview_impl(effects, type, width, height, spec, outRgba);
}

Status Renderer::render_effect_preset_preview(const EffectRegistry& effects, EffectTypeId type, u32 width, u32 height,
                                              const u8* sourceRgba, const EffectPreset* preset,
                                              std::vector<u8>& outRgba) noexcept {
    if (!sourceRgba || !preset) return Status{Errc::InvalidArgument, "miniatura sem fonte ou preset"};
    PreviewFrameSpec spec;
    spec.source = sourceRgba;
    spec.preset = preset;
    return render_effect_preview_impl(effects, type, width, height, spec, outRgba);
}

Status Renderer::render_effect_preview_impl(const EffectRegistry& effects, EffectTypeId type, u32 width, u32 height,
                                            const PreviewFrameSpec& spec, std::vector<u8>& outRgba) noexcept {
    const bool comparison = spec.comparison;
    if (!backend_) return Status{Errc::InvalidState, "renderer sem backend"};
    if (previewGraph_.active) return Status{Errc::Busy, "preview graph continuation active"};
    if (const Status ready = reclaim_failed_transients(); !ready.ok()) return ready;
    if (width == 0 || height == 0) return Status{Errc::InvalidArgument, "previa sem tamanho"};
    const Effect* effect = effects.find(type);
    if (!effect) return Status{Errc::NotFound, "efeito desconhecido"};
    const ParameterRegistry* params = effects.params(type);
    if (!params) return Status{Errc::NotFound, "efeito sem parametros"};
    // Um quadro solto não diz nada sobre efeito que precisa de uma SEQUÊNCIA
    // (eco, remapeamento de tempo) nem de um histograma do quadro inteiro.
    // Não é falha: é um efeito que a cartela não representa, e a UI mostra a
    // cartela genérica em vez de uma imagem que mentiria. A SEQUÊNCIA animada
    // (render_effect_preview_sequence) representa: ela entra com o resultado
    // temporal já montado ou com o quadro passado (`spec.allowTemporal`).
    if (!spec.allowTemporal
        && (effect->effect_class() == EffectClass::Temporal || effect->effect_class() == EffectClass::Global)) {
        return Status{Errc::NotImplemented, "efeito sem previa de um quadro"};
    }

    // Fontes vindas da CPU (cenas procedurais da sequência, histórico, resultado
    // temporal): texturas nossas, destruídas em qualquer saída depois do quadro.
    struct OwnedTextures {
        GPUBackend* backend;
        TextureHandle handles[1 + kMaxTemporalNeighbors]{};
        u32 count = 0;
        ~OwnedTextures() { for (u32 i = 0; i < count; ++i) if (handles[i].valid()) backend->destroy_texture(handles[i]); }
    } owned{backend_};
    // A cena escolhida não é a foto: o mapa de profundidade da foto não vale.
    struct DepthGate {
        bool& flag; bool saved;
        ~DepthGate() { flag = saved; }
    } depthGate{previewDepthFromPhoto_, previewDepthFromPhoto_};
    if (spec.source || spec.forcePlate) previewDepthFromPhoto_ = false;

    // --- A instância: valores PADRÃO da declaração, um efeito, sem keyframes.
    EffectInstance instance;
    initialize_instance(instance, *params);
    std::vector<ParamValue> values(params->count());
    for (u32 i = 0; i < params->count(); ++i) values[i] = instance.params[i].constant;
    // A prévia mostra o efeito LIGADO: com os padrões de fábrica (quase sempre
    // neutros) a cartela sairia intacta e a prévia não diria nada. Miniatura
    // de look: os valores do preset no lugar dos de demonstração.
    if (spec.preset) {
        for (const EffectPresetValue& pv : spec.preset->values) {
            if (pv.param >= values.size() || !std::isfinite(pv.value)) continue;
            const ParamSpec& ps = params->at(pv.param);
            ParamValue& dst = values[pv.param];
            if (ps.type == ParamType::Bool) dst = ParamValue::boolean(pv.value >= 0.5f);
            else if (ps.type == ParamType::Int || ps.type == ParamType::Enum) dst.v[0] = std::round(pv.value);
            else dst.v[std::min<u32>(pv.component, 3u)] = pv.value;
        }
    } else {
        (void)effect->demo_values(instance, values);
        if (spec.tuning) effect_thumb_apply(*spec.tuning, *params, values);
    }
    // Sequência animada: os parâmetros de demonstração andam desde o padrão
    // (ver effect_preview_apply_sweep).
    if (std::isfinite(spec.sweep)) effect_preview_apply_sweep(*params, instance, values, spec.sweep);

    // A camada cobre o quadro inteiro, sem transformação: é o caso mais simples
    // e o que faz todo efeito de domínio (Motion Tile) se comportar.
    LayerPlacement placement;
    placement.compFromLayer = Mat4::identity();
    placement.compWidth = width;
    placement.compHeight = height;
    placement.layerWidth = width;
    placement.layerHeight = height;

    EffectEval eval;
    eval.effect = effect;
    eval.instance = &instance;
    eval.resources = this;
    eval.values = values.data();
    eval.valueOffset = 0;
    eval.count = static_cast<u32>(values.size());
    eval.effectIndex = 0;
    eval.localTime = FrameIndex{spec.localTime};
    eval.clipProgress = spec.clipProgress;
    eval.texelScale = 1.0f;
    eval.placement = &placement;
    effect->plan_simulation(eval);
    if (spec.pluginAdmission && eval.simulation) {
        eval.localTime = FrameIndex{1};
        effect->plan_simulation(eval);
    }
    plugins::SimulationCache admission(*backend_);
    if (eval.simulation) {
        if (!simulations_ && !spec.pluginAdmission)
            simulations_ = std::make_unique<plugins::SimulationCache>(*backend_);
        auto& cache = spec.pluginAdmission ? admission : *simulations_;
        cache.begin_batch();
        const Status ready = cache.prepare(*eval.simulation, shaders_, monotonic_ns() + 800'000'000ull,
                                          nullptr, eval.simulationState);
        if (!ready.ok()) return ready;
    }

    FrameBegin fb;
    // Offscreen: a cartela é renderizada e lida de volta, não vai para a tela.
    // Abrir um frame com superfície aqui apresentaria o quadro da PRÉVIA no
    // lugar do quadro da tela — e a prévia roda fora da thread de render.
    if (const Status s = backend_->begin_offscreen_frame(fb); !s.ok()) return s;

    // Preview de efeito NUNCA é rebaixado pelo calor: a cartela é 320×200 e
    // roda uma vez. O que o aparelho mostra tem de ser o que o efeito faz.
    heavyScale_ = 1.0f;
    quality_ = PreviewQuality{};
    heavyQ_ = HeavyQuality::full();

    pool_.begin_frame(*backend_, fb.frameNumber);
    graph_.reset();
    effectVideoImages_.clear();
    arena_.reset();
    draws_.clear();
    currentScenes_ = nullptr;
    currentSnap_ = nullptr;
    compTargetW_ = width;
    compTargetH_ = height;

    const u32 maxTex = std::min<u32>(backend_->capabilities().maxTexture2D, 8192);

    // --- A entrada: a cartela de demonstração, no formato de trabalho.
    TextureDesc inDesc;
    inDesc.width = width;
    inDesc.height = height;
    inDesc.format = kWorkFormat;
    inDesc.sampled = true;
    inDesc.renderTarget = true;
    auto plateDesc = [&]() noexcept {
        TextureDesc d = inDesc;
        d.debugName = "previa-do-efeito";
        return d;
    };
    const FGTexture plate = graph_.create_texture("cartela", inDesc);

    EffectBuildContext ctx(graph_, shaders_, arena_, *this, kWorkFormat, maxTex);
    // A foto de base (quando o app mandou uma): sobe uma vez, vira linear e é
    // recortada no formato pedido, CENTRALIZADA (a amostra de 0.2.4 é um
    // objeto no meio do quadro; o corte puxado para o rosto, 0,35, saiu junto
    // com a foto antiga). Mesma conta em RendererDepth.cpp (depth_map_preview).
    // Sem foto, a cartela de teste do shader.
    // Uma imagem RGBA8 sRGB (alfa reto) da CPU, do tamanho pedido, sobe e vira
    // linear no formato de trabalho — o mesmo passe da foto.
    auto upload_cpu = [&](const u8* rgba, const char* name, FGTexture target) noexcept -> bool {
        if (!rgba || owned.count >= 1 + kMaxTemporalNeighbors) return false;
        TextureDesc d;
        d.width = width;
        d.height = height;
        d.format = SurfaceFormat::RGBA8;
        d.sampled = true;
        d.transferDst = true;
        d.debugName = name;
        auto t = backend_->create_texture(d);
        if (!t.ok()) return false;
        owned.handles[owned.count++] = *t;
        if (!backend_->upload_texture(*t, rgba, width * 4).ok()) return false;
        const Vec4 flags[2]{Vec4{0.0f, 0.0f, 0.0f, 0.0f}, Vec4{0.0f, 0.0f, 0.0f, 0.0f}};   // rgba_to_linear: flags + texel
        return ctx.fullscreen_pass(name, PassStage::Decode, target, ShaderId::video_rgba_to_linear_frag,
                                   {PassTexture{{}, *t, CommonSampler::LinearClamp}}, &flags, sizeof(flags)) != kInvalidIndex;
    };
    bool usedPhoto = false;
    if (spec.source) {
        usedPhoto = upload_cpu(spec.source, "cena-da-previa", plate);
        if (!usedPhoto) {
            graph_.release(pool_);
            pool_.end_frame();
            (void)backend_->end_frame();
            return Status{Errc::OutOfDeviceMemory, "cena da previa nao subiu"};
        }
    }
    if (!usedPhoto && !spec.forcePlate && previewSrcW_ > 0 && previewSrcH_ > 0) {
        if (!previewSrcTex_.valid()) {
            TextureDesc d;
            d.width = previewSrcW_;
            d.height = previewSrcH_;
            d.format = SurfaceFormat::RGBA8;
            d.sampled = true;
            d.transferDst = true;
            d.debugName = "foto-das-previas";
            auto t = backend_->create_texture(d);
            if (t.ok()) {
                previewSrcTex_ = *t;
                previewSrcDirty_ = true;
            }
        }
        if (previewSrcTex_.valid() && previewSrcDirty_) {
            previewSrcDirty_ = !backend_->upload_texture(previewSrcTex_, previewSrc_.data(), previewSrcW_ * 4).ok();
        }
        if (previewSrcTex_.valid() && !previewSrcDirty_) {
            TextureDesc ld = inDesc;
            ld.width = previewSrcW_;
            ld.height = previewSrcH_;
            const FGTexture lin = graph_.create_texture("foto-linear", ld);
            const Vec4 flags[2]{Vec4{0.0f, 0.0f, 0.0f, 0.0f}, Vec4{0.0f, 0.0f, 0.0f, 0.0f}};   // rgba_to_linear: flags + texel
            const f32 src = static_cast<f32>(previewSrcW_) / static_cast<f32>(previewSrcH_);
            const f32 dst = static_cast<f32>(width) / static_cast<f32>(height);
            Vec4 map{1.0f, 1.0f, 0.0f, 0.0f};   // uv = v_uv * xy + zw
            if (dst > src) {                     // mais largo: corta em cima/embaixo
                map.y = src / dst;
                map.w = (1.0f - map.y) * 0.5f;
            } else {                             // mais alto: corta dos lados
                map.x = dst / src;
                map.z = (1.0f - map.x) * 0.5f;
            }
            usedPhoto = ctx.fullscreen_pass("foto", PassStage::Decode, lin, ShaderId::video_rgba_to_linear_frag,
                                            {PassTexture{{}, previewSrcTex_, CommonSampler::LinearClamp}}, &flags, sizeof(flags)) != kInvalidIndex
                     && ctx.fullscreen_pass("foto-recorte", PassStage::Decode, plate, ShaderId::common_copy_frag,
                                            {PassTexture{lin, {}, CommonSampler::LinearClamp}}, &map, sizeof(map)) != kInvalidIndex;
        }
    }
    if (!usedPhoto) {
        const Vec4 size{static_cast<f32>(width), static_cast<f32>(height), 0.0f, 0.0f};
        if (ctx.fullscreen_pass("cartela", PassStage::Effects, plate, ShaderId::effects_preview_plate_frag,
                                {}, &size, sizeof(size)) == kInvalidIndex) {
            graph_.release(pool_);
            pool_.end_frame();
            (void)backend_->end_frame();
            return Status{Errc::PipelineCompileFailed, "cartela nao compilou"};
        }
    }

    // Recurso resolvido fora do grafo (o mapa de profundidade da foto das
    // prévias); sem camada nem projeto, os outros devolvem vazio.
    const usize previewUploadsFrom = uploads_.size();
    effect->resolve_resources(eval);

    const LayerImage input{plate, Rect{0.0f, 0.0f, static_cast<f32>(width), static_cast<f32>(height)}, width, height};
    LayerImage result;
    Status built = OkStatus;
    EffectBuildContext::NeighborImage neighborImages[kMaxTemporalNeighbors]{};
    u32 neighborCount = 0;

    // Sequência: a captura da cena (sem efeito), o resultado temporal montado
    // fora (o eco, o RGB no tempo... somados na CPU sobre a cena que anda) e o
    // quadro PASSADO para quem compara com ele (Detectar movimento, Datamosh).
    if (spec.sourceOnly) {
        result = input;
    } else if (spec.result) {
        const FGTexture done = graph_.create_texture("resultado-temporal", inDesc);
        if (!upload_cpu(spec.result, "resultado-temporal", done)) {
            graph_.release(pool_);
            pool_.end_frame();
            (void)backend_->end_frame();
            return Status{Errc::OutOfDeviceMemory, "resultado temporal nao subiu"};
        }
        result = LayerImage{done, input.region, width, height};
    } else if (spec.history && effect->wants_history()) {
        const FGTexture past = graph_.create_texture("historico-da-previa", inDesc);
        if (upload_cpu(spec.history, "historico-da-previa", past)) {
            ctx.set_history(LayerImage{past, input.region, width, height});
        }
    } else if (effect->wants_neighbors()) {
        for (u32 k = 0; k < std::min(spec.neighborCount, kMaxTemporalNeighbors); ++k) {
            const FGTexture neighbor = graph_.create_texture("vizinho-da-previa", inDesc);
            if (!upload_cpu(spec.neighbors[k], "vizinho-da-previa", neighbor)) {
                graph_.release(pool_);
                pool_.end_frame();
                (void)backend_->end_frame();
                return Status{Errc::OutOfDeviceMemory, "vizinho da previa nao subiu"};
            }
            neighborImages[neighborCount++] = {LayerImage{neighbor, input.region, width, height}, spec.neighborOffsets[k]};
        }
        ctx.set_neighbors({neighborImages, neighborCount});
    }

    // EFEITO NEUTRO: a prévia é a própria cartela. Isto não é um atalho — é a
    // resposta certa para os controles de expressão (que existem no painel e
    // não desenham nada) e para qualquer efeito nos valores de demonstração
    // que não mudam a imagem. Sem esta linha, eles apareceriam como "sem
    // prévia", que para um efeito que não muda nada é simplesmente falso.
    if (!result.valid() && effect->is_identity(eval)) {
        const FGTexture same = graph_.create_texture("previa", plateDesc());
        const Vec4 copyMap{1.0f, 1.0f, 0.0f, 0.0f};
        if (ctx.fullscreen_pass("previa", PassStage::Output, same, ShaderId::common_copy_frag,
                                {PassTexture{input.texture, {}, CommonSampler::LinearClamp}},
                                &copyMap, sizeof(copyMap)) == kInvalidIndex) {
            graph_.release(pool_);
            pool_.end_frame();
            (void)backend_->end_frame();
            return Status{Errc::PipelineCompileFailed, "copia da cartela nao compilou"};
        }
        result.texture = same;
        result.region = input.region;
        result.width = width;
        result.height = height;
    }

    // Um efeito POR PIXEL não monta passe nenhum: ele devolve uma operação de
    // cor, e o grafo funde as operações vizinhas num passe só. Aqui não há
    // vizinhas — a operação roda sozinha no MESMO `color_stack.frag`, com a
    // mesma estrutura de uniforms. Sem isto, metade do catálogo (exposição,
    // saturação, níveis, curvas) não teria prévia.
    ColorOp single{};
    if (result.valid()) {
        // já resolvido acima: efeito neutro
    } else if (effect->color_op(eval, single)) {
        struct ColorStackUniforms {
            f32 header[4];
            f32 ops[kMaxFusedColorOps * 16];
        };
        static_assert(sizeof(ColorStackUniforms) == 16 + kMaxFusedColorOps * 64,
                      "layout std140 do color_stack.frag");
        ColorStackUniforms u{};
        u.header[0] = 1.0f;
        std::memcpy(u.ops, single.p, sizeof(single.p));
        u.ops[0] = static_cast<f32>(static_cast<u32>(single.code));
        TextureDesc fxDesc;
        fxDesc.width = width;
        fxDesc.height = height;
        fxDesc.format = kWorkFormat;
        fxDesc.sampled = true;
        fxDesc.renderTarget = true;
        result.texture = graph_.create_texture("efeito", fxDesc);
        result.region = input.region;
        result.width = width;
        result.height = height;
        if (ctx.fullscreen_pass("efeito", PassStage::Effects, result.texture, ShaderId::effects_color_stack_frag,
                                {PassTexture{input.texture, {}, CommonSampler::NearestClamp},
                                 PassTexture{{}, single.lut, CommonSampler::LinearClamp}},
                                &u, sizeof(u)) == kInvalidIndex) {
            built = Status{Errc::PipelineCompileFailed, "color stack nao compilou"};
            result = LayerImage{};
        }
    } else {
        built = effect->build(ctx, eval, input, 0.0f, result);
    }
    if (!built.ok() || !result.valid()) {
        graph_.release(pool_);
        pool_.end_frame();
        (void)backend_->end_frame();
        return built.ok() ? Status{Errc::NotImplemented, "efeito sem saida"} : built;
    }

    // --- O que sai na tela: a JANELA DO QUADRO lida da região de saída. Um
    // efeito de domínio devolve uma região maior (ou em outro lugar); sem este
    // passe a prévia mostraria o canto da textura em vez da imagem.
    //
    // A textura de saída é NOSSA, não do grafo: ela precisa sobreviver ao fim
    // do frame para ser lida de volta (o grafo devolveria a física ao pool).
    TextureDesc outDesc = inDesc;
    outDesc.sampled = true;
    outDesc.renderTarget = true;
    outDesc.transferSrc = true;
    outDesc.debugName = "previa-de-efeito";
    auto made = backend_->create_texture(outDesc);
    if (!made.ok()) {
        graph_.release(pool_);
        pool_.end_frame();
        (void)backend_->end_frame();
        return made.status();
    }
    const TextureHandle shownHandle = *made;
    const FGTexture shown = graph_.import_texture("previa", shownHandle, outDesc);
    {
        const Vec4 uvMap = EffectBuildContext::uv_map(Rect{0.0f, 0.0f, static_cast<f32>(width), static_cast<f32>(height)},
                                                      result.region);
        struct PreviewMap { Vec4 effectMap; Vec4 size; };
        const PreviewMap compare{uvMap, Vec4{static_cast<f32>(width), static_cast<f32>(height), spec.effectOnly ? 0.0f : 0.5f,
            spec.tuning && spec.source && effect_thumb_cutout(spec.tuning->scene) ? 1.0f : 0.0f}};
        const auto copy = comparison
            ? ctx.fullscreen_pass("previa-comparada", PassStage::Output, shown, ShaderId::effects_preview_compare_frag,
                {PassTexture{input.texture, {}, CommonSampler::LinearClamp}, PassTexture{result.texture, {}, CommonSampler::LinearClamp}}, &compare, sizeof(compare))
            : ctx.fullscreen_pass("previa", PassStage::Output, shown, ShaderId::common_copy_frag,
                {PassTexture{result.texture, {}, CommonSampler::LinearClamp}}, &uvMap, sizeof(uvMap));
        if (copy == kInvalidIndex) {
            graph_.release(pool_);
            pool_.end_frame();
            (void)backend_->end_frame();
            backend_->destroy_texture(shownHandle);
            return Status{Errc::PipelineCompileFailed, "copia da previa nao compilou"};
        }
    }
    graph_.set_output(shown, ResourceState::TransferSrc);

    // Textura de DADO pedida no planejamento DESTA prévia (data_texture: a
    // Constelação, a paleta do Quantizar cores): fora do laço de render
    // ninguém a mandaria para a GPU antes do passe que a lê, e a prévia sairia
    // com a textura vazia. Sobe aqui, no frame aberto, antes dos passes; só os
    // pedidos novos — os da composição seguem para o próximo quadro.
    {
        usize keep = std::min(previewUploadsFrom, uploads_.size());
        for (usize i = keep; i < uploads_.size(); ++i) {
            PendingUpload& up = uploads_[i];
            if (backend_->upload_texture(up.texture, up.bytes(), up.bytesPerRow).ok()) continue;
            if (keep != i) uploads_[keep] = std::move(up);
            ++keep;
        }
        uploads_.resize(keep);
    }

    const Status compiled = graph_.compile(pool_);
    if (compiled.ok()) {
        graph_.execute(*fb.commands, false);
    } else {
        AUREA_LOG_ERROR("previa de efeito nao compilou: %s", compiled.message().data());
    }
    graph_.release(pool_);
    pool_.end_frame();
    const Status ended = backend_->end_frame();
    if (compiled.code() == Errc::OutOfDeviceMemory && ended.ok())
        failedGraphFrame_ = backend_->last_submitted_frame();
    if (!compiled.ok() || !ended.ok()) {
        backend_->destroy_texture(shownHandle);
        return compiled.ok() ? ended : compiled;
    }

    // --- Leitura de volta: RGBA16F pré-multiplicado → RGBA8 sRGB de alfa reto.
    std::vector<u16> half(static_cast<usize>(width) * height * 4);
    const Status read = backend_->read_texture(shownHandle, half.data(), width * 8);
    backend_->destroy_texture(shownHandle);
    if (!read.ok()) return read;

    auto h2f = [](u16 h) noexcept {
        const u32 sign = static_cast<u32>(h & 0x8000u) << 16;
        const u32 exp = (h >> 10) & 0x1Fu;
        const u32 mant = h & 0x3FFu;
        u32 bits;
        if (exp == 0) {
            if (mant == 0) {
                bits = sign;
            } else {
                u32 e = 113, m = mant;
                while (!(m & 0x400u)) { m <<= 1; --e; }
                bits = sign | (e << 23) | ((m & 0x3FFu) << 13);
            }
        } else if (exp == 31) {
            bits = sign | 0x7F800000u | (mant << 13);
        } else {
            bits = sign | ((exp + 112u) << 23) | (mant << 13);
        }
        f32 f;
        std::memcpy(&f, &bits, 4);
        return f;
    };
    auto encode = [](f32 v) noexcept {
        const f32 c = std::clamp(v, 0.0f, 1.0f);
        const f32 e = c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
        return static_cast<u8>(std::lround(std::clamp(e, 0.0f, 1.0f) * 255.0f));
    };
    outRgba.resize(static_cast<usize>(width) * height * 4);
    for (usize i = 0; i < static_cast<usize>(width) * height; ++i) {
        const f32 a = h2f(half[i * 4 + 3]);
        const f32 inv = a > 1e-5f ? 1.0f / a : 0.0f;   // o trabalho é pré-multiplicado
        outRgba[i * 4 + 0] = encode(h2f(half[i * 4 + 0]) * inv);
        outRgba[i * 4 + 1] = encode(h2f(half[i * 4 + 1]) * inv);
        outRgba[i * 4 + 2] = encode(h2f(half[i * 4 + 2]) * inv);
        outRgba[i * 4 + 3] = static_cast<u8>(std::lround(std::clamp(a, 0.0f, 1.0f) * 255.0f));
    }
    return OkStatus;
}

bool Renderer::has_slice_texture(u64 layer, i64 us) const noexcept {
    std::lock_guard<std::mutex> sl(sliceMutex_);
    for (const SliceTexture& s : sliceCache_) if (s.layer == layer && s.us == us && s.tex.valid()) return true;
    return false;
}

u64 Renderer::layer_fx_cache_key(const FrameSnapshot& snap, u32 index, const LayerImage& src) const noexcept {
    // 18/12/2026: só o que é função PURA de (camada, instante, fonte, valores).
    // Qualquer coisa que leia outros quadros, outras camadas ou estado vivo fica
    // de fora (chave 0 = sem cache).
    if (index >= snap.layers.size() || index >= snap.plans.size() || !effects_) return 0;
    const RenderLayer& l = snap.layers[index];
    const EffectPlan& plan = snap.plans[index];
    const LayerSource& s = l.source;
    switch (s.kind) {
        case LayerSource::Kind::Video:
            if (!s.frame || !s.frameExact || s.frameB || s.historyFrame || s.channelCount || s.blendMode || s.vectorBlur > 0.0f)
                return 0;
            break;
        case LayerSource::Kind::Image:
        case LayerSource::Kind::Solid:
        case LayerSource::Kind::Shape:
        case LayerSource::Kind::Vector:
            break;
        case LayerSource::Kind::Text:
            if (s.glyphSets != 1) return 0;
            break;
        default:
            return 0;
    }
    if (!l.temporal.empty() || !l.blurMatrices.empty() || !l.neighbors.empty() || l.planeGroup >= 0 || l.effectInScene
        || l.windowOnly || l.windowIndex >= 0 || l.windowLocal || l.timeDisplaceMap || plan.evals.empty())
        return 0;
    u64 h = layerFxCacheSalt_ ^ 0x9e3779b97f4a7c15ull;
    auto mix = [&h](const void* p, usize n) {
        const u8* b = static_cast<const u8*>(p);
        for (usize k = 0; k < n; ++k) { h ^= b[k]; h *= 0x100000001b3ull; }
    };
    const u64 id = l.id.pack();
    mix(&id, sizeof(id));
    mix(&l.renderEpoch, sizeof(l.renderEpoch));
    mix(&l.compFromLayer, sizeof(l.compFromLayer));
    mix(&l.texelScale, sizeof(l.texelScale));
    mix(&snap.time, sizeof(snap.time));
    mix(&snap.compWidth, sizeof(snap.compWidth));
    mix(&snap.compHeight, sizeof(snap.compHeight));
    mix(&src.region, sizeof(src.region));
    mix(&src.width, sizeof(src.width));
    mix(&src.height, sizeof(src.height));
    mix(&src.virtualSourceRegion, sizeof(src.virtualSourceRegion));
    mix(&src.tiled, sizeof(src.tiled));
    if (src.history.valid() || src.neighbors.texture[0].valid()) return 0;
    if (s.kind == LayerSource::Kind::Video) {
        const u64 content = s.frame->content_id();
        mix(&content, sizeof(content));
    } else if (s.kind == LayerSource::Kind::Image) {
        const u64 asset = s.image.pack();
        mix(&asset, sizeof(asset));
        mix(&s.width, sizeof(s.width));
        mix(&s.height, sizeof(s.height));
    } else if (s.kind == LayerSource::Kind::Solid) {
        mix(&s.solid, sizeof(s.solid));
    } else if (s.kind == LayerSource::Kind::Text) {
        if (static_cast<usize>(s.glyphFirst) + s.glyphCount > snap.glyphs.size()) return 0;
        if (s.glyphCount) mix(snap.glyphs.data() + s.glyphFirst, sizeof(GlyphInstance) * s.glyphCount);
        mix(&s.textFillImage, sizeof(s.textFillImage));
    }
    for (const EffectEval& e : plan.evals) {
        if (!e.effect || e.effect->wants_history() || e.effect->wants_neighbors()
            || e.effect->effect_class() == EffectClass::Temporal) return 0;
        // Lê a profundidade da cena: muda com qualquer objeto 3D, não só com a camada.
        if (!snap.scenes.empty() && e.effect->scene_depth_for(e) != SceneDepthResolution::None) return 0;
        if (e.simulation || e.simulationState.valid() || e.aux.valid() || e.auxExtra[0].valid() || e.auxExtra[1].valid()
            || e.pathSamples || e.temporalSamples) return 0;
        for (const TextureHandle& t : e.auxImages) if (t.valid()) return 0;
        const EffectTypeId type = e.effect->type_id();
        const ParameterRegistry* specs = effects_->params(type);
        if (e.count && !e.values) return 0;
        for (u32 p = 0; p < e.count; ++p)
            if (specs && p < specs->count() && specs->at(p).type == ParamType::LayerReference && e.values[p].ref) return 0;
        mix(&type, sizeof(type));
        mix(&e.localTime, sizeof(e.localTime));
        mix(&e.compositionTime, sizeof(e.compositionTime));
        mix(&e.fractionalTime, sizeof(e.fractionalTime));
        mix(&e.clipProgress, sizeof(e.clipProgress));
        mix(&e.texelScale, sizeof(e.texelScale));
        mix(&e.effectIndex, sizeof(e.effectIndex));
        mix(&e.auxInfo, sizeof(e.auxInfo));
        if (e.count) mix(e.values, sizeof(ParamValue) * e.count);
    }
    for (const EffectStage& st : plan.stages) {
        mix(&st.kind, sizeof(st.kind)); mix(&st.begin, sizeof(st.begin)); mix(&st.count, sizeof(st.count));
        mix(&st.margin, sizeof(st.margin)); mix(&st.after, sizeof(st.after)); mix(&st.hasAfter, sizeof(st.hasAfter));
    }
    mix(&plan.placement, sizeof(plan.placement));
    return h ? h : 1;
}

FGTexture Renderer::store_layer_fx_cache(LayerFxCacheEntry& entry, u64 mapKey, u64 key, FGTexture image,
                                         EffectBuildContext& ctx, u64 frameNumber) noexcept {
    if (!image.valid() || !backend_) return {};
    TextureDesc d = graph_.desc(image);
    d.sampled = true;
    d.renderTarget = true;
    d.transferSrc = false;
    const u64 bytes = static_cast<u64>(d.width) * d.height * 8u;
    if (bytes > layerFxCacheBudget_ / 4) return {};
    const bool sameShape = entry.tex.valid() && entry.desc.width == d.width && entry.desc.height == d.height
        && entry.desc.format == d.format;
    if (!sameShape) {
        // Espaço só com o que não foi desenhado neste quadro nem no anterior:
        // tirar uma camada que ainda vai ser desenhada faria o cache girar
        // em falso (grava, apaga, grava...). Sem espaço, não guarda.
        const u64 own = entry.tex.valid() ? static_cast<u64>(entry.desc.width) * entry.desc.height * 8u : 0;
        while (layerFxCacheBytes_ - std::min(layerFxCacheBytes_, own) + bytes > layerFxCacheBudget_) {
            auto oldest = layerFxCache_.end();
            for (auto it = layerFxCache_.begin(); it != layerFxCache_.end(); ++it)
                if (&it->second != &entry && it->second.tex.valid() && it->second.lastFrame + 1 < frameNumber
                    && (oldest == layerFxCache_.end() || it->second.lastFrame < oldest->second.lastFrame))
                    oldest = it;
            if (oldest == layerFxCache_.end()) return {};
            backend_->destroy_texture(oldest->second.tex);
            layerFxCacheBytes_ -= std::min<u64>(layerFxCacheBytes_,
                static_cast<u64>(oldest->second.desc.width) * oldest->second.desc.height * 8u);
            layerFxCache_.erase(oldest);
        }
        if (entry.tex.valid()) {
            backend_->destroy_texture(entry.tex);
            layerFxCacheBytes_ -= std::min(layerFxCacheBytes_, own);
            entry.tex = TextureHandle{};
            entry.key = 0;
        }
    }
    if (!entry.tex.valid()) {
        auto t = backend_->create_texture(d);
        if (!t.ok()) return {};
        entry.tex = *t; entry.desc = d; layerFxCacheBytes_ += bytes;
    }
    const FGTexture stored = graph_.import_texture("camada-efeitos-cache", entry.tex, entry.desc);
    const Vec4 copyMap{1.0f, 1.0f, 0.0f, 0.0f};   // uv inteiro, sem deslocamento
    if (ctx.fullscreen_pass("camada-efeitos-cache", PassStage::Composite, stored, ShaderId::common_copy_frag,
            {PassTexture{image, {}, CommonSampler::NearestClamp}}, &copyMap, sizeof(copyMap)) == kInvalidIndex) {
        entry.key = 0;
        return {};
    }
    // Só vale depois que o quadro termina na GPU (um grafo cancelado deixaria
    // a textura sem conteúdo).
    entry.key = 0;
    entry.pendingKey = key;
    layerFxCachePending_.push_back(mapKey);
    entry.fg = stored;
    entry.fgFrame = frameNumber;
    ++layerFxCacheStores_;
    return stored;
}

namespace {
struct SceneKeyHash {
    u64 h;
    void bytes(const void* p, usize n) noexcept {
        const u8* b = static_cast<const u8*>(p);
        for (usize k = 0; k < n; ++k) { h ^= b[k]; h *= 0x100000001b3ull; }
    }
    template <class T> void pod(const T& v) noexcept {
        static_assert(std::is_trivially_copyable_v<T>, "chave da cena: tipo com dono");
        bytes(&v, sizeof(T));
    }
    template <class T> void list(const std::vector<T>& v) noexcept {
        static_assert(std::is_trivially_copyable_v<T>, "chave da cena: tipo com dono");
        const u64 n = v.size(); pod(n);
        if (n) bytes(v.data(), n * sizeof(T));
    }
    void ptr(const void* p) noexcept { const auto v = reinterpret_cast<std::uintptr_t>(p); pod(v); }
    void environment(const scene3d::SceneEnvironment& e) noexcept {
        pod(e.showBackground); pod(e.hdriKey); ptr(e.hdri.get());
        pod(e.intensity); pod(e.exposure); pod(e.rotation); pod(e.elevation); pod(e.backgroundBlur);
        pod(e.sky); pod(e.ground);
    }
};
} // namespace

u64 Renderer::scene_cache_key(const scene3d::SceneFrame& f, u32 group) const noexcept {
    if (!currentSnap_) return 0;
    SceneKeyHash k{layerFxCacheSalt_ ^ 0x3d3d3d3d5ce5ce5cull};
    k.pod(currentSnap_->time.value);
    k.pod(compTargetW_); k.pod(compTargetH_); k.pod(group);
    k.pod(f.camera); k.environment(f.environment); k.pod(f.post); k.pod(f.floor);
    k.list(f.lights); k.pod(f.ambientLight); k.pod(f.planeLight); k.pod(f.shadow);
    k.pod(f.velocity); k.pod(f.subFrame);
    for (const scene3d::SceneInstance& inst : f.instances) {
        const scene3d::SceneInstance& pose = inst.pose();
        k.ptr(inst.sharedPose.get());
        k.list(pose.nodeWorld); k.list(pose.jointMatrices); k.list(pose.skinJointOffset);
        const u64 morphs = pose.morphWeights.size(); k.pod(morphs);
        for (const auto& w : pose.morphWeights) k.list(w);
        k.pod(inst.cameraOverride); k.pod(inst.sampleViewProj); k.pod(inst.sampleView); k.pod(inst.sampleCameraPosition);
        k.ptr(inst.asset.get()); k.pod(inst.assetKey); k.pod(inst.world);
        k.list(inst.materials);
        k.pod(inst.outlineNdc); k.pod(inst.outlineColor);
        k.list(inst.nodeOpacity); k.list(inst.nodeFill); k.list(inst.nodeTextures);
        const u64 mats = inst.materialTextures.size(); k.pod(mats);
        for (const auto& t : inst.materialTextures) { k.pod(t.material); k.pod(t.texture); k.pod(t.sourceLayer); k.pod(t.keepColor); }
        k.pod(inst.castShadows); k.pod(inst.holdout); k.pod(inst.doubleSided); k.pod(inst.unlitColors);
        k.pod(inst.sceneLightsFileUnlit); k.pod(inst.fileLobes); k.pod(inst.layerKey); k.pod(inst.replicaIndex); k.pod(inst.celBands);
        const u64 bends = inst.deform ? inst.deform->ops.size() + 1 : 0; k.pod(bends);
        if (inst.deform) k.list(inst.deform->ops);
        k.ptr(inst.cloud.get()); k.pod(inst.replicaOpacity); k.pod(inst.replicaTint); k.pod(inst.motionBlur);
        k.pod(inst.ownEnvironment); k.environment(inst.environment);
        k.pod(inst.velocity); k.pod(inst.velocityBegin); k.pod(inst.velocityEnd);
    }
    return k.h ? k.h : 1;
}

void Renderer::settle_layer_fx_cache(bool ok) noexcept {
    for (const u64 id : layerFxCachePending_) {
        auto it = layerFxCache_.find(id);
        if (it == layerFxCache_.end()) continue;
        it->second.key = ok ? it->second.pendingKey : 0;
        it->second.pendingKey = 0;
    }
    layerFxCachePending_.clear();
}

void Renderer::trim_layer_fx_cache(u64 frameNumber, bool all) noexcept {
    for (auto it = layerFxCache_.begin(); it != layerFxCache_.end();) {
        LayerFxCacheEntry& e = it->second;
        if (all || e.lastFrame < frameNumber) {
            if (e.tex.valid() && backend_) backend_->destroy_texture(e.tex);
            it = layerFxCache_.erase(it);
        } else ++it;
    }
    layerFxCacheBytes_ = 0;
    for (const auto& [k, e] : layerFxCache_)
        if (e.tex.valid()) layerFxCacheBytes_ += static_cast<u64>(e.desc.width) * e.desc.height * 8u;
}

void Renderer::release_slice_cache(bool destroy) noexcept {
    std::lock_guard<std::mutex> sl(sliceMutex_);
    if (destroy && backend_) for (SliceTexture& s : sliceCache_) if (s.tex.valid()) backend_->destroy_texture(s.tex);
    sliceCache_.clear();
}

// =============================================================================
// APRIMORAR: o vizinho no tempo de uma camada de vídeo. O quadro exato da
// fonte é convertido UMA vez para uma textura persistente no cache das faixas
// (chave própria: camada + sal, para não brigar com o TimeSlice da mesma
// camada) e reaproveitado enquanto estiver na janela dos vizinhos: tocando,
// cada quadro converte só o vizinho novo da frente. O que saiu da janela (não
// usado há 2 quadros) é solto na hora — a memória fica em ~7 quadros por camada.
// =============================================================================
FGTexture Renderer::neighbor_video_texture(const RenderLayer& layer, u32 layerIndex, const RenderLayer::NeighborSample& n,
                                           u32 slot, u32 w, u32 h, u64 frameNumber) noexcept {
    if (n.sourceUs < 0 || !backend_) return FGTexture{};
    const bool compact = currentSnap_ && layerIndex < currentSnap_->plans.size()
        && compact_video_neighbors(&currentSnap_->plans[layerIndex]);
    constexpr u32 historyEdge = 960;
    const u32 longEdge = std::max(w, h);
    if (compact && longEdge > historyEdge) {
        w = std::max(1u, w * historyEdge / longEdge);
        h = std::max(1u, h * historyEdge / longEdge);
    }
    TextureDesc sd;
    sd.width = w;
    sd.height = h;
    sd.format = kWorkFormat;
    sd.sampled = true;
    sd.renderTarget = true;
    sd.debugName = "aprimorar-vizinho";
    const u64 key = layer.id.pack() ^ (compact ? kCompactNeighborSliceSalt : kNeighborSliceSalt);
    FGTexture image{};
    bool convert = false;
    bool resample = false;
    {
        std::lock_guard<std::mutex> sl(sliceMutex_);
        SliceTexture* entry = nullptr;
        for (SliceTexture& e : sliceCache_) {
            if (e.layer == key && e.us == n.sourceUs && e.tex.valid()) { entry = &e; break; }
        }
        if (!entry && n.frame) {
            auto t = backend_->create_texture(sd);
            if (!t.ok()) return FGTexture{};
            sliceCache_.push_back(SliceTexture{});
            entry = &sliceCache_.back();
            entry->layer = key;
            entry->us = n.sourceUs;
            entry->tex = *t;
            entry->w = w;
            entry->h = h;
            convert = true;
        }
        if (!entry) return FGTexture{};
        entry->lastFrame = frameNumber;
        if (convert) {
            image = graph_.import_texture("aprimorar-vizinho", entry->tex, sd);
            entry->fg = image;
            entry->fgFrame = frameNumber;
            entry->created = frameNumber;
            sliceGraphFrame_ = frameNumber;
        } else if (entry->fgFrame == frameNumber) {
            image = entry->fg;
            resample = entry->w != w || entry->h != h;
        } else {
            TextureDesc ed = sd;
            ed.width = entry->w;
            ed.height = entry->h;
            image = graph_.import_texture("aprimorar-vizinho", entry->tex, ed);
            entry->fg = image;
            entry->fgFrame = frameNumber;
            resample = entry->w != w || entry->h != h;
        }
    }
    if (convert) {
        sliceSalt_ = 0x5E1A0000000ull + slot;   // planos de CPU próprios por vizinho
        const bool built = build_video_source(layer, layerIndex, w, h, image, frameNumber, n.frame.get());
        sliceSalt_ = 0;
        if (!built) {
            // Conversão que não gravou: a entrada não pode ficar como pronta.
            std::lock_guard<std::mutex> sl(sliceMutex_);
            for (auto it = sliceCache_.begin(); it != sliceCache_.end(); ++it) {
                if (it->layer != key || it->us != n.sourceUs) continue;
                if (it->tex.valid()) backend_->destroy_texture(it->tex);
                sliceCache_.erase(it);
                break;
            }
            return FGTexture{};
        }
        if (n.frame->hardwareBuffer) framesInFlight_.push_back(n.frame);
    }
    if (resample) {
        // A densidade mudou (AUTO, zoom): o instante certo noutra resolução.
        const FGTexture stored = image;
        const Vec4 copyMap{1.0f, 1.0f, 0.0f, 0.0f};
        EffectBuildContext ctx(graph_, shaders_, arena_, *this, kWorkFormat, std::min<u32>(backend_->capabilities().maxTexture2D, 8192));
        image = graph_.create_texture("aprimorar-vizinho-reamostrado", sd);
        if (ctx.fullscreen_pass("aprimorar-vizinho-reamostrado", PassStage::Decode, image, ShaderId::common_copy_frag,
                                {PassTexture{stored, {}, CommonSampler::LinearClamp}}, &copyMap, sizeof(copyMap)) == kInvalidIndex)
            return FGTexture{};
    }
    return image;
}

// =============================================================================
// FLOW RETIME, "Substituir quadros duplicados": a assinatura de cada quadro da
// fonte — 32×18 células, cada uma a soma de 2×2 amostras de luma — vem dos
// planos de CPU do quadro uma vez só (no decode por hardware sem planos, uma
// cópia para a CPU por quadro-fonte) e fica guardada por asset + instante
// (até 512 por asset, sai a menos usada). Comparar dois quadros é comparar
// 576 números: nada na GPU, nada esperando.
// =============================================================================
const Renderer::FrameSignature* Renderer::find_signature(u64 asset, i64 pts) noexcept {
    const auto track = signatures_.find(asset);
    if (track == signatures_.end()) return nullptr;
    const auto it = track->second.frames.find(pts);
    if (it == track->second.frames.end()) return nullptr;
    it->second.used = ++track->second.clock;
    return &it->second;
}

const Renderer::FrameSignature* Renderer::frame_signature(u64 asset, i64 pts, DecodedFrame* f) noexcept {
    if (const FrameSignature* s = find_signature(asset, pts)) return s;
    if (!f || f->width == 0 || f->height == 0) return nullptr;
    if ((!f->planes[0] || f->planeCount == 0) && !f->prepare_cpu_planes()) return nullptr;
    if (!f->planes[0] || f->strides[0] == 0) return nullptr;
    const bool rgba = f->format == PixelFormat::RGBA8;
    const bool tenBit = f->format == PixelFormat::P010;
    const bool yuv = f->format == PixelFormat::NV12 || f->format == PixelFormat::NV21
                  || f->format == PixelFormat::YUV420P || tenBit;
    if (!rgba && !yuv) return nullptr;
    // RGBA da cópia para a CPU já vem só com a área visível.
    const u32 x0 = rgba ? 0u : f->cropLeft, y0 = rgba ? 0u : f->cropTop;
    const u32 vw = !rgba && f->visibleWidth ? std::min(f->visibleWidth, f->width - std::min(x0, f->width)) : f->width;
    const u32 vh = !rgba && f->visibleHeight ? std::min(f->visibleHeight, f->height - std::min(y0, f->height)) : f->height;
    if (vw == 0 || vh == 0) return nullptr;
    const u8* plane = f->planes[0];
    const usize stride = f->strides[0];
    auto luma = [&](u32 x, u32 y) -> u32 {
        x = std::min(x, vw - 1) + x0;
        y = std::min(y, vh - 1) + y0;
        const u8* row = plane + static_cast<usize>(y) * stride;
        if (rgba) {
            const u8* p = row + static_cast<usize>(x) * 4;
            return (54u * p[0] + 183u * p[1] + 19u * p[2]) >> 8;
        }
        if (tenBit) return row[static_cast<usize>(x) * 2 + 1];   // byte alto do P010
        return row[x];
    };
    FrameSignature s;
    s.pts = pts;
    for (u32 cy = 0; cy < 18; ++cy) {
        for (u32 cx = 0; cx < 32; ++cx) {
            const u32 px = static_cast<u32>((static_cast<u64>(cx) * 2 + 1) * vw / 64);
            const u32 py = static_cast<u32>((static_cast<u64>(cy) * 2 + 1) * vh / 36);
            const u32 qx = px > 0 ? px - 1 : 0, qy = py > 0 ? py - 1 : 0;
            s.luma[cy * 32 + cx] = static_cast<u16>(luma(qx, qy) + luma(px, qy) + luma(qx, py) + luma(px, py));
        }
    }
    SignatureTrack& track = signatures_[asset];
    if (track.frames.size() >= 512) {
        auto oldest = track.frames.begin();
        for (auto it = track.frames.begin(); it != track.frames.end(); ++it)
            if (it->second.used < oldest->second.used) oldest = it;
        track.frames.erase(oldest);
    }
    s.used = ++track.clock;
    auto [it, inserted] = track.frames.insert_or_assign(pts, s);
    (void)inserted;
    return &it->second;
}

bool Renderer::signatures_match(const FrameSignature& a, const FrameSignature& b, f32 sensitivity) noexcept {
    // Em quartos de código: a média das diferenças e as células que mudaram de
    // verdade (> 6 códigos — um objeto pequeno andando num quadro parado).
    u32 sum = 0, moved = 0;
    for (u32 i = 0; i < kSignatureCells; ++i) {
        const u32 d = static_cast<u32>(std::abs(static_cast<i32>(a.luma[i]) - static_cast<i32>(b.luma[i])));
        sum += d;
        moved += d > 24u ? 1u : 0u;
    }
    const f32 s = std::clamp(std::isfinite(sensitivity) ? sensitivity : 10.0f, 0.0f, 100.0f);
    const f32 mad = static_cast<f32>(sum) / (4.0f * static_cast<f32>(kSignatureCells));   // códigos
    return mad <= 0.15f + 0.05f * s
        && static_cast<f32>(moved) <= static_cast<f32>(kSignatureCells) * (0.004f + 0.0006f * s);
}

void Renderer::collect_resources(u64 frameNumber) noexcept {
    // Upload textures are per clip and can hold several full-resolution
    // planes. Promptly retire sets that no longer participate across cuts.
    // The backend defers their physical destruction past the submission.
    constexpr u64 inactivePlaneGraceFrames = 2;
    for (auto it = planar_.begin(); it != planar_.end();) {
        const u64 last = it->second.lastFrame;
        if (frameNumber <= last || frameNumber - last <= inactivePlaneGraceFrames) { ++it; continue; }
        for (TextureHandle& t : it->second.plane) if (t.valid()) backend_->destroy_texture(t);
        it = planar_.erase(it);
    }
    // 1.1.4 (P2-19): o quadro do backend de cada quadro de SAÍDA. Contador que
    // voltou (GPU recriada) começa a conta de novo.
    if (collectCalls_ && frameNumber < collectFrames_[(collectCalls_ - 1) % collectFrames_.size()]) collectCalls_ = 0;
    collectFrames_[collectCalls_ % collectFrames_.size()] = frameNumber;
    ++collectCalls_;
    // Recursos persistentes de layers que sumiram. Checado a cada 2 s — não
    // há pressa, e varrer mapas a cada frame é custo sem ganho.
    // Omega exportação (bug 12): era `frameNumber % 120 != 0`. O contador é o do
    // BACKEND, que avança mais de 1 por quadro de saída quando o quadro abre
    // quadros extras (lotes de motion blur 3D, segmentos do grafo, cenas
    // encenadas). Com passo par e início ímpar (ou qualquer passo que nunca cai
    // num múltiplo de 120) a varredura NUNCA rodava no export inteiro: espectros
    // e mapas de profundidade (uma textura por quadro), TimeSlice, fluxo e as
    // cópias lineares cresciam até o sistema matar o app no meio do export. O
    // passo depende do teto de amostras do aparelho (8/16/32) — daí "só em alguns
    // aparelhos". Agora: a cada 120 quadros do backend desde a última varredura.
    // Mesmas regras de idade; só libera o que não é usado há 240+ quadros.
    collect_images(frameNumber);
    if (!resource_sweep_due(frameNumber, lastCollectFrame_)) return;
    lastCollectFrame_ = frameNumber;
    {
        // TimeSlice: faixas de instantes que não aparecem há 4 s.
        std::lock_guard<std::mutex> sl(sliceMutex_);
        for (auto it = sliceCache_.begin(); it != sliceCache_.end();) {
            if (frameNumber > it->lastFrame + 240) {
                if (it->tex.valid()) backend_->destroy_texture(it->tex);
                it = sliceCache_.erase(it);
            } else ++it;
        }
    }
    {
        // 1.1.4 (P2-19): modelos 3D sem uso há 240 quadros de SAÍDA. No export
        // cada quadro com motion blur 3D avança o backend por lote/segmento
        // (dezenas por quadro): os 240 quadros do backend eram 2–8 quadros do
        // vídeo, e um modelo que some por alguns quadros era solto e subia de
        // novo. Com o backend 1 por quadro (prévia) a conta é a mesma de antes.
        constexpr u64 kModelIdleOutputFrames = 240;
        u64 idle = kModelIdleOutputFrames;
        if (collectCalls_ > kModelIdleOutputFrames) {
            const u64 then = collectFrames_[(collectCalls_ - 1 - kModelIdleOutputFrames) % collectFrames_.size()];
            if (frameNumber > then) idle = std::max(idle, frameNumber - then);
        } else if (collectCalls_ && frameNumber > collectFrames_[0]) {
            // Menos de 240 quadros de saída nesta conta: nada ficou parado tanto.
            idle = std::max(idle, frameNumber - collectFrames_[0] + 1);
        }
        scene3d_.collect(frameNumber, idle);
    }
    // Dois relógios: `frameNumber` é o do BACKEND (gravado na composição) e
    // `frameNumber_` o do PREPARE (do motor). Eles se afastam: quadro preparado
    // que não é desenhado (vídeo a caminho, sem superfície) só anda o segundo,
    // lotes de motion blur e miniaturas só o primeiro, e a GPU recriada volta o
    // primeiro a zero. O que o prepare marca envelhece pelo relógio do prepare;
    // comparado com o outro, depois de recriar a GPU nada saía (uma textura por
    // quadro de som ou de curva animada) e no export com motion blur 3D a
    // suavização do mapa de profundidade recomeçava a cada varredura.
    // Aurea Particular: pontos/malhas de fontes e buffers de camadas que sumiram.
    particleStatics_.collect(frameNumber_);
    particleExtraBufs_.collect(*backend_, frameNumber);
    for (auto it = flowCache_.begin(); it != flowCache_.end();) {
        if (frameNumber > it->second.lastFrame + 240) {
            for (TextureHandle& t : it->second.tex) {
                if (!t.valid()) continue;
                backend_->destroy_texture(t);
                heavyStats_.flowCacheBytes -= std::min<u64>(heavyStats_.flowCacheBytes, static_cast<u64>(it->second.width) * it->second.height * 8);
            }
            it = flowCache_.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = maskCache_.begin(); it != maskCache_.end();) {
        if (frameNumber > it->second.lastFrame + 240) {
            for (TextureHandle& t : it->second.tex) if (t.valid()) backend_->destroy_texture(t);
            it = maskCache_.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = luts_.begin(); it != luts_.end();) {
        if (frameNumber_ > it->second.lastFrame + 240) {
            backend_->destroy_texture(it->second.texture);
            it = luts_.erase(it);
        } else {
            ++it;
        }
    }
    // Espectros: cada quadro de som é uma textura nova; 60 quadros de folga
    // cobrem o vai-e-vem do scrubbing sem acumular.
    for (auto it = spectra_.begin(); it != spectra_.end();) {
        if (frameNumber_ > it->second.lastFrame + 60) {
            backend_->destroy_texture(it->second.texture);
            it = spectra_.erase(it);
        } else {
            ++it;
        }
    }
    // Mapas de profundidade: como os espectros, uma textura por quadro-fonte.
    (void)collect_depth(frameNumber_, 60);
    // Versões lineares de imagens que saíram de cena (a RGBA8 original fica).
    for (auto& [k, img] : images_) {
        for (ImageTexture::Linear& L : img.linear) {
            if (L.tex.valid() && frameNumber > L.lastFrame + 240) {
                backend_->destroy_texture(L.tex);
                L = ImageTexture::Linear{};
            }
        }
    }
}

TextureHandle Renderer::scene_image_texture(u64 key, const ImagePixels* px, u64 frameNumber) noexcept {
    if (!backend_ || key == 0) return TextureHandle{};
    auto it = sceneImages_.find(key);
    if (it != sceneImages_.end() && px && (it->second.width != px->width || it->second.height != px->height)) {
        backend_->destroy_texture(it->second.texture);
        sceneImages_.erase(it);
        it = sceneImages_.end();
    }
    if (it != sceneImages_.end()) {
        it->second.lastFrame = frameNumber;
        note_image_use(it->second);
        return it->second.texture;
    }
    if (!px || !px->width || !px->height) return TextureHandle{};
    const ImageCache::Lookup found = image_pixels(px, planWaitImages_);
    if (found.result == ImageCache::Result::Pending) ++imagesPending_;   // volta quando a foto chegar
    if (!found.pixels || found.pixels->rgba.size() < static_cast<usize>(px->width) * px->height * 4) return TextureHandle{};
    // O mesmo formato das texturas de cor dos modelos (GpuModel::upload).
    TextureDesc d;
    d.width = px->width;
    d.height = px->height;
    u32 levels = 1;
    for (u32 side = std::max(px->width, px->height); side > 1; side >>= 1) ++levels;
    d.mipLevels = levels;
    d.format = SurfaceFormat::RGBA8_sRGB;
    d.sampled = true;
    d.transferDst = true;
    d.debugName = "3d-textura-trocada";
    auto tex = backend_->create_texture(d);
    if (!tex.ok()) return TextureHandle{};
    PendingUpload up;
    up.texture = *tex;
    up.bytesPerRow = px->width * 4;
    if (!hold_upload_pixels(up, *px, found.pixels)) { backend_->destroy_texture(*tex); return TextureHandle{}; }
    up.mips = true;
    uploads_.push_back(std::move(up));
    ImageTexture& img = sceneImages_[key] = ImageTexture{*tex, px->width, px->height, frameNumber};
    img.bytes = static_cast<u64>(px->width) * px->height * 4 * 4 / 3;   // com os mips
    note_image_use(img);
    return *tex;
}

bool Renderer::hold_upload_pixels(PendingUpload& up, const ImagePixels& source,
                                  const std::shared_ptr<const ImagePixels>& pixels) noexcept {
    if (source.backing) { up.image = pixels; return true; }   // do cache: segura, sem copiar
    // Pixels de quem chamou (valem só durante o preparo). 0.5.3: a cópia sem
    // lançar (este arquivo é -fno-exceptions no celular): sem memória, a textura
    // sai e a imagem tenta de novo no próximo quadro, em vez de std::terminate.
    return try_assign_bytes(up.data, pixels->rgba.data(), static_cast<usize>(source.width) * source.height * 4);
}

const u8* Renderer::image_rgba(const ImagePixels* px, std::shared_ptr<const ImagePixels>& hold) noexcept {
    const ImageCache::Lookup found = image_pixels(px, planWaitImages_);
    if (found.result == ImageCache::Result::Pending) ++imagesPending_;
    if (!found.pixels || found.pixels->rgba.size() < static_cast<usize>(px->width) * px->height * 4) return nullptr;
    hold = found.pixels;
    return hold->rgba.data();
}

void Renderer::note_image_use(ImageTexture& img) noexcept {
    if (img.used == imagePrepare_) return;
    img.used = imagePrepare_;
    imageFrameBytes_ += img.bytes;
}

namespace {
/// Chaves das texturas aposentadas em `images_` (um AssetId nunca usa este bit).
constexpr u64 kRetiredImage = 1ull << 63;
constexpr u64 kImageGracePrepares = 3;
} // namespace

Renderer::ImageUpload Renderer::ensure_image_texture(u64 key, const ImagePixels* px, u32 width, u32 height, f32 density,
                                                     u64 frameNumber, const char* debugName) noexcept {
    if (!px || !width || !height) return ImageUpload::Missing;
    const auto level_for = [&]() noexcept {
        u8 level = 0;
        const f32 w = static_cast<f32>(width), h = static_cast<f32>(height);
        while (level < 6 && (width >> (level + 1)) >= 16 && (height >> (level + 1)) >= 16
               && std::ldexp(w, -(level + 1)) >= w * density && std::ldexp(h, -(level + 1)) >= h * density) ++level;
        return level;
    };
    auto it = images_.find(key);
    // Mesmo id com outro tamanho = outro conteúdo (projeto trocado sem liberar,
    // asset reimportado): a textura velha não serve. E a que subiu reduzida não
    // serve para uma camada que agora a mostra maior.
    const bool crowded = imageFrameBytes_ + static_cast<u64>(width) * height * 4 > imageBudget_;
    ImageCache::Lookup found;
    if (it != images_.end()) {
        ImageTexture& have = it->second;
        const bool serves = have.width == width && have.height == height && (have.level == 0 || have.level <= level_for());
        // Subiu inteira num quadro com poucas fotos e agora é uma de muitas: troca
        // pela reduzida, uma vez, se os pixels estiverem à mão.
        const bool shrink = serves && crowded && have.used != imagePrepare_ && level_for() > have.level;
        // Reduzida que agora aparece maior: enquanto os pixels vêm do arquivo ela
        // segue na tela, e o quadro conta como incompleto para ser refeito.
        const bool grow = !serves && have.width == width && have.height == height;
        if (shrink || grow) found = image_pixels(px, planWaitImages_);
        const bool late = grow && found.result == ImageCache::Result::Pending;
        if (late) ++imagesPending_;
        if (late || (serves && !(shrink && found.pixels))) {
            have.lastFrame = frameNumber;
            note_image_use(have);
            return ImageUpload::Ready;
        }
        // A textura trocada pode estar num plano ainda não gravado (a mesma foto
        // pequena em outra camada deste quadro): fica aposentada por uns preparos
        // e o collect_images a destrói.
        u64 retired = kRetiredImage;
        while (images_.contains(retired)) ++retired;
        ImageTexture old = have;
        images_.erase(it);
        images_[retired] = old;
    }
    if (!found.pixels) found = image_pixels(px, planWaitImages_);
    if (found.result == ImageCache::Result::Pending) return ImageUpload::Pending;
    if (!found.pixels || found.pixels->rgba.size() < static_cast<usize>(width) * height * 4) return ImageUpload::Missing;
    // O quadro inteiro ainda cabe: a foto sobe como é. Acima do orçamento sobe no
    // menor tamanho que cobre o que a camada mostra (uma parede de 200 fotos).
    const u8 level = crowded ? level_for() : u8{0};
    TextureDesc d;
    d.width = width >> level;
    d.height = height >> level;
    d.format = SurfaceFormat::RGBA8;
    d.sampled = true;
    d.transferDst = true;
    d.debugName = debugName;
    auto tex = backend_->create_texture(d);
    if (!tex.ok()) return ImageUpload::Failed;
    PendingUpload up;
    up.texture = *tex;
    up.bytesPerRow = d.width * 4;
    const bool kept = level == 0 ? hold_upload_pixels(up, *px, found.pixels)
        : try_resize_bytes(up.data, static_cast<usize>(d.width) * d.height * 4)
          && image::resample_area(found.pixels->rgba.data(), width, height, up.data.data(), d.width, d.height);
    if (!kept) {
        backend_->destroy_texture(*tex);
        AUREA_LOG_WARN("imagem: sem memoria para a copia de envio (%ux%u)", d.width, d.height);
        return ImageUpload::Failed;
    }
    uploads_.push_back(std::move(up));
    ImageTexture& img = images_[key] = ImageTexture{*tex, width, height, frameNumber};
    img.level = level;
    img.bytes = static_cast<u64>(d.width) * d.height * 4;
    note_image_use(img);
    return ImageUpload::Ready;
}

namespace {
template <class Image> u64 image_gpu_bytes(const Image& img) noexcept {
    u64 bytes = img.texture.valid() ? img.bytes : 0;
    for (const auto& L : img.linear) if (L.tex.valid()) bytes += static_cast<u64>(L.w) * L.h * 8;   // RGBA16F
    return bytes;
}
} // namespace

Renderer::ImageTextureStats Renderer::image_texture_stats() const noexcept {
    ImageTextureStats s;
    s.budget = imageBudget_;
    s.evictions = imageEvictions_;
    for (const auto* map : {&images_, &sceneImages_})
        for (const auto& [k, img] : *map) {
            ++s.textures;
            s.reduced += img.level > 0;
            s.bytes += image_gpu_bytes(img);
        }
    return s;
}

void Renderer::collect_images(u64 frameNumber) noexcept {
    // O quadro da prévia em etapas ainda lê as texturas dele.
    if (preview_graph_pending()) return;
    for (auto it = images_.begin(); it != images_.end();) {
        if (!(it->first & kRetiredImage) || it->second.used + kImageGracePrepares >= imagePrepare_) { ++it; continue; }
        destroy_image_linear(it->second);
        if (it->second.texture.valid()) backend_->destroy_texture(it->second.texture);
        it = images_.erase(it);
    }
    u64 total = 0;
    for (const auto* map : {&images_, &sceneImages_})
        for (const auto& [k, img] : *map) total += image_gpu_bytes(img);
    constexpr u64 kGraceFrames = 8;
    // 1) Versões lineares que nenhuma camada pediu há pouco (refeitas num passe).
    for (auto& [k, img] : images_) {
        if (total <= imageBudget_) return;
        for (ImageTexture::Linear& L : img.linear) {
            if (!L.tex.valid() || frameNumber <= L.lastFrame + kGraceFrames) continue;
            total -= std::min<u64>(total, static_cast<u64>(L.w) * L.h * 8);
            backend_->destroy_texture(L.tex);
            L = ImageTexture::Linear{};
        }
    }
    // 2) As fotos que não aparecem há mais tempo. A destruição espera a GPU.
    while (total > imageBudget_) {
        std::unordered_map<u64, ImageTexture>* from = nullptr;
        u64 key = 0, oldest = ~0ull;
        for (auto* map : {&images_, &sceneImages_})
            for (const auto& [k, img] : *map)
                if (img.used + kImageGracePrepares < imagePrepare_ && img.used < oldest) { oldest = img.used; key = k; from = map; }
        if (!from) return;
        const auto it = from->find(key);
        total -= std::min(total, image_gpu_bytes(it->second));
        destroy_image_linear(it->second);
        if (it->second.texture.valid()) backend_->destroy_texture(it->second.texture);
        from->erase(it);
        ++imageEvictions_;
    }
}

void Renderer::find_covered_images(const Composition& comp, FrameIndex time, f64 compositionTime,
                                   const ImagePixels* (*imageLookup)(void*, AssetId), void* imageCtx,
                                   const std::vector<u64>& mattes, std::vector<u8>& covered) const noexcept {
    const OrderedIds<LayerId>& order = comp.order();
    const u32 n = order.size();
    u64 bytes = 0;
    u32 images = 0;
    for (u32 i = 0; i < n; ++i) {
        const Layer* l = comp.layer(order.at(i));
        if (!l || !contains_time_frac(*l, compositionTime)) continue;
        // Ajuste e máscara de recorte leem uma camada de baixo: fica tudo.
        if (l->visible && (l->adjustment || l->kind == LayerKind::Adjustment || l->clipToBelow)) return;
        if (l->kind != LayerKind::Image || !l->visible) continue;
        const ImagePixels* px = imageLookup(imageCtx, l->source);
        if (!px) continue;
        ++images;
        bytes += static_cast<u64>(px->width) * px->height * 4;
    }
    if (images < 2 || bytes <= imageBudget_) return;
    const f64 fps = comp.fps() > 0.0 ? comp.fps() : 30.0;
    const f32 cw = static_cast<f32>(comp.width()), ch = static_cast<f32>(comp.height());
    const auto covers = [&](const Layer& l) {
        if (!l.visible || l.guide || !l.effects.empty() || !l.masks.empty() || l.matteMode != MatteMode::None
            || l.blendMode != BlendMode::Normal || l.preserveTransparency || l.threeD || l.motionBlur || l.echoCount
            || l.rgbDelay != 0.0f || l.transitionIn || l.transitionOut || l.rig.active() || l.quality > 1
            || wants_3d(comp, l, time)) return false;
        const FrameIndex local = l.local_time(time);
        if (layer_opacity(l, local, fps) < 1.0f) return false;
        const ImagePixels* px = imageLookup(imageCtx, l.source);
        if (!px || !px->width || !px->height) return false;
        const Mat4 m = world_2d_frac(comp, l, compositionTime);
        const f32 a = m.col[0].x, b = m.col[0].y, c = m.col[1].x, d = m.col[1].y, det = a * d - b * c;
        if (!std::isfinite(det) || std::fabs(det) < 1e-9f) return false;
        const f32 w = static_cast<f32>(px->width), h = static_cast<f32>(px->height);
        for (const Vec2 corner : {Vec2{0, 0}, Vec2{cw, 0}, Vec2{cw, ch}, Vec2{0, ch}}) {
            const f32 x = corner.x - m.col[3].x, y = corner.y - m.col[3].y;
            const f32 u = (d * x - c * y) / det, v = (a * y - b * x) / det;
            // Folga de 1/20 de pixel da foto: a conta do encaixe arredonda.
            if (!(u >= -0.05f && v >= -0.05f && u <= w + 0.05f && v <= h + 0.05f)) return false;
        }
        // Ainda não lida: conta como opaca até chegar. Ela mesma segura o quadro
        // (Pending) e, se tiver transparência, o próximo preparo usa as de baixo.
        return image_coverage(px) != 0;
    };
    for (u32 i = n; i-- > 1;) {
        const LayerId id = order.at(i);
        const Layer* l = comp.layer(id);
        if (!l || l->kind != LayerKind::Image || !contains_time_frac(*l, compositionTime)
            || std::binary_search(mattes.begin(), mattes.end(), id.pack()) || !covers(*l)) continue;
        covered.assign(n, 0);
        covered[i] = 2;   // a que cobre: o preparo confere quando ela chegar
        for (u32 j = 0; j < i; ++j) {
            const Layer* below = comp.layer(order.at(j));
            // Transição de corte do catálogo vale para o quadro inteiro: fica.
            covered[j] = below && below->kind == LayerKind::Image
                && below->transitionIn < cut_transition::kFirstPreset && below->transitionOut < cut_transition::kFirstPreset
                && !std::binary_search(mattes.begin(), mattes.end(), order.at(j).pack());
        }
        return;
    }
}

void Renderer::drop_unrecorded_caches(u64 frameNumber) noexcept {
    if (!backend_) return;
    for (auto& [key, image] : images_)
        for (ImageTexture::Linear& L : image.linear) {
            if (!L.tex.valid() || L.builtFrame != frameNumber) continue;
            backend_->destroy_texture(L.tex);
            L = ImageTexture::Linear{};
        }
    for (auto it = maskCache_.begin(); it != maskCache_.end();) {
        if (it->second.lastFrame != frameNumber) { ++it; continue; }
        for (TextureHandle& t : it->second.tex) if (t.valid()) backend_->destroy_texture(t);
        it = maskCache_.erase(it);
    }
    for (auto it = flowCache_.begin(); it != flowCache_.end();) {
        if (it->second.lastFrame != frameNumber) { ++it; continue; }
        for (TextureHandle& t : it->second.tex) {
            if (!t.valid()) continue;
            backend_->destroy_texture(t);
            heavyStats_.flowCacheBytes -= std::min<u64>(heavyStats_.flowCacheBytes, static_cast<u64>(it->second.width) * it->second.height * 8);
        }
        it = flowCache_.erase(it);
    }
    for (NeuralTextures& t : neuralTex_) if (t.lastFrame == frameNumber) t.key = 0;
    std::lock_guard<std::mutex> sl(sliceMutex_);
    for (auto it = sliceCache_.begin(); it != sliceCache_.end();) {
        if (it->created != frameNumber) { ++it; continue; }
        if (it->tex.valid()) backend_->destroy_texture(it->tex);
        it = sliceCache_.erase(it);
    }
}

void Renderer::destroy_image_linear(ImageTexture& img) noexcept {
    for (ImageTexture::Linear& L : img.linear) {
        if (L.tex.valid() && backend_) backend_->destroy_texture(L.tex);
        L = ImageTexture::Linear{};
    }
}

u32 Renderer::trim_memory(u8 stage, u64 frameNumber) noexcept {
    // 0.5.4: quadro guardado de camada que não entrou no último preparo segura
    // um buffer do decoder (ou o de uma fonte já fechada): sai sob pressão. O
    // da tela fica — é o que impede a camada de sumir.
    if (stage >= 3) {
        for (auto it = heldVideo_.begin(); it != heldVideo_.end();) {
            if (it->second.lastFrame < frameNumber_) it = heldVideo_.erase(it);
            else ++it;
        }
    }
    if (stage >= 4) cancel_preview_graph();
    if (stage >= 4) { staticPoses_.clear(); staticPoseBytes_ = 0; poseWorkspace_ = {}; }
    if (stage >= 4) trim_layer_fx_cache(frameNumber, true);
    if (!backend_ || stage < 4) return 0;
    u32 n = static_cast<u32>(previewFrames_.size());
    clear_preview_cache();
    n += backend_->trim_external_images();
    auto unused = [frameNumber](u64 lastFrame) { return lastFrame < frameNumber; };
    // O que a composição marca usa o contador do backend (ver collect_resources).
    auto undrawn = [this](u64 lastFrame) { return lastFrame < renderFrameNumber_; };
    // Original image uploads and their linear copies are recreatable caches
    // too. Keeping every image visited on the timeline defeats OS memory trims.
    for (auto it = images_.begin(); it != images_.end();) {
        auto& img = it->second;
        const bool remove = unused(img.lastFrame);
        for (auto& linear : img.linear) {
            if (linear.tex.valid() && (remove || undrawn(linear.lastFrame))) {
                backend_->destroy_texture(linear.tex);
                linear = ImageTexture::Linear{};
                ++n;
            }
        }
        if (remove) {
            if (img.texture.valid()) { backend_->destroy_texture(img.texture); ++n; }
            it = images_.erase(it);
        } else ++it;
    }
    for (auto it = sceneImages_.begin(); it != sceneImages_.end();) {
        if (!unused(it->second.lastFrame)) { ++it; continue; }
        if (it->second.texture.valid()) { backend_->destroy_texture(it->second.texture); ++n; }
        it = sceneImages_.erase(it);
    }
    {
        // Pressão de memória: faixas do TimeSlice fora do quadro atual saem
        // (refeitas pelo decoder quando voltarem a ser pedidas).
        std::lock_guard<std::mutex> sl(sliceMutex_);
        for (auto it = sliceCache_.begin(); it != sliceCache_.end();) {
            if (!undrawn(it->lastFrame)) { ++it; continue; }
            if (it->tex.valid()) { backend_->destroy_texture(it->tex); ++n; }
            it = sliceCache_.erase(it);
        }
    }
    for (auto it = planar_.begin(); it != planar_.end();) {
        if (!undrawn(it->second.lastFrame)) { ++it; continue; }
        for (TextureHandle& t : it->second.plane) if (t.valid()) { backend_->destroy_texture(t); ++n; }
        it = planar_.erase(it);
    }
    for (auto it = flowCache_.begin(); it != flowCache_.end();) {
        if (!undrawn(it->second.lastFrame)) { ++it; continue; }
        for (TextureHandle& t : it->second.tex) if (t.valid()) { backend_->destroy_texture(t); ++n; }
        it = flowCache_.erase(it);
    }
    for (auto it = maskCache_.begin(); it != maskCache_.end();) {
        if (!undrawn(it->second.lastFrame)) { ++it; continue; }
        for (TextureHandle& t : it->second.tex) if (t.valid()) { backend_->destroy_texture(t); ++n; }
        it = maskCache_.erase(it);
    }
    for (auto it = luts_.begin(); it != luts_.end();) {
        if (!unused(it->second.lastFrame)) { ++it; continue; }
        backend_->destroy_texture(it->second.texture);
        ++n;
        it = luts_.erase(it);
    }
    for (auto it = spectra_.begin(); it != spectra_.end();) {
        if (!unused(it->second.lastFrame)) { ++it; continue; }
        backend_->destroy_texture(it->second.texture);
        ++n;
        it = spectra_.erase(it);
    }
    for (auto it = vectorCache_.begin(); it != vectorCache_.end();) {
        if (unused(it->second.lastFrame)) it = vectorCache_.erase(it);
        else ++it;
    }
    // Mapas de profundidade fora do quadro; a rede (~66 MB) e o decoder dela saem.
    n += collect_depth(frameNumber, 0);
    if (depth_) depth_->trim();
    if (foreground_) foreground_->trim();
    // Recortes do Roto Brush (até 48 MB de RLE na CPU): saem sob pressão
    // crítica (RUNNING_CRITICAL, MODERATE, COMPLETE). Refazem-se pelos traços.
    if (stage >= 6 && roto_) (void)roto_->trim_to(0);
    // Remover fundo: refinados (refazem-se do recorte) e, com o projeto salvo,
    // os recortes vão para o arquivo e saem da memória (relidos sob demanda).
    if (bg_) bg_->trim();
    if (stage >= 6 && bgStore_) (void)bgStore_->release_memory();
    particleStatics_.collect(frameNumber, 0);
    particleExtraBufs_.collect(*backend_, renderFrameNumber_, 1);
    // Entre quadros nada do pool está em uso: tudo volta a nascer sob demanda.
    n += pool_.stats().alive;
    pool_.clear();
    if (stage >= 6) {
        // Environment timestamps use the backend frame clock, not prepare's
        // counter (which also advances while waiting for decoders/local AI).
        n += scene3d_.trim_environment_cache(renderFrameNumber_);
        scene3d_.collect(renderFrameNumber_, 0);
        n += scene3d_.trim_upload_pools();
    }
    return n;
}

void Renderer::read_timings(RenderTimings& t) noexcept {
    if (t.gpuProfileFragmented) {
        lastGpuPasses_ = 0;
        t.gpuMeasured = false;
        t.gpuTotalMs = t.gpuColorConvMs = t.gpuEffectsMs = t.gpuBlurMs = t.gpuGlowMs = t.gpuCompositeMs = t.gpuOutputMs = 0.0f;
        return;
    }
    f32 total = 0.0f;
    const u32 n = backend_->read_gpu_timings(timingScratch_.data(),
                                             static_cast<u32>(timingScratch_.size()), &total);
    lastGpuPasses_ = n;
    // Sem os tempos por passe (painel fechado) o total do quadro continua valendo: é ele
    // que guia a resolução automática.
    t.gpuMeasured = n > 0 || total > 0.0f;
    if (!t.gpuMeasured) return;
    t.gpuTotalMs = total;
    t.gpuColorConvMs = t.gpuEffectsMs = t.gpuBlurMs = t.gpuGlowMs = t.gpuCompositeMs = t.gpuOutputMs = 0.0f;
    for (u32 i = 0; i < n; ++i) {
        const GpuTiming& g = timingScratch_[i];
        if (!g.label) continue;
        const char* s = g.label;
        auto starts = [s](const char* p) { return std::strncmp(s, p, std::strlen(p)) == 0; };
        if (starts("cor-do-video") || starts("imagem") || starts("solido")) t.gpuColorConvMs += g.ms;
        else if (starts("composicao")) t.gpuCompositeMs += g.ms;
        else if (starts("saida")) t.gpuOutputMs += g.ms;
        else {
            t.gpuEffectsMs += g.ms;
            if (starts("blur")) t.gpuBlurMs += g.ms;
            if (starts("glow")) t.gpuGlowMs += g.ms;
        }
    }
}

BoneAttachScope::BoneAttachScope(Lookup fn, void* ctx) noexcept {
    if (tBoneLookup || !fn) return;
    auto* lookup = new (std::nothrow) BoneLookup;
    if (!lookup) return;
    lookup->fn = fn;
    lookup->ctx = ctx;
    tBoneLookup = lookup;
    state_ = lookup;
}

BoneAttachScope::~BoneAttachScope() {
    if (!state_) return;
    tBoneLookup = nullptr;
    delete static_cast<BoneLookup*>(state_);
}

} // namespace aurea
