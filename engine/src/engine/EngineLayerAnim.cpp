// =============================================================================
//  Aurea / engine / EngineLayerAnim.cpp
//
//  API dos animadores de CAMADA (entrada/saída/wiggle em qualquer camada), do
//  comprimento do desfoque de movimento por camada e do escopo de grupo:
//  pôr/tirar camadas de um grupo, câmera que atravessa o grupo e as camadas
//  que um ajuste afeta. O padrão de toda mutação é o do motor: modelMutex_,
//  history_.before_mutation, modelRevision_, mark_dirty, request_render.
// =============================================================================
#include "aurea/text/TextAnimator.hpp"
#include "aurea/Engine.hpp"
#include "aurea/DefaultNames.hpp"

#include "aurea/text/TextTransform.hpp"
#include "aurea/timeline/LayerAnimator.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>

namespace aurea {
namespace {

constexpr u32 kMaxLayerAnimators = 32;

f32 progress_duration_ms(const Layer& layer, u32 index, f64 fps) noexcept {
    const Track* track = layer.tracks.find(TrackProperty::LayerAnimParam, index, layeranim::kProgress);
    if (!track || track->keys.size() < 2) return 1000;
    return static_cast<f32>(std::max<i64>(1, track->keys.back().time.value - track->keys.front().time.value)
        * 1000. / std::max(1., fps));
}

/// Progresso padrão: 0 → 100 % em 1 s a partir do começo da camada (ou até o
/// fim dela, se for mais curta).
void seed_progress(Layer& l, u32 index, f64 fps) {
    Track& tr = l.tracks.get_or_create(TrackProperty::LayerAnimParam, index, layeranim::kProgress);
    tr.clear();
    const i64 span = std::max<i64>(1, l.end.value - l.start.value - 1);
    const i64 dur = std::min<i64>(span, std::max<i64>(1, static_cast<i64>(std::lround(fps > 0.0 ? fps : 30.0))));
    const FrameIndex a = l.local_time(l.start);
    (void)tr.set(a, 0.0f, Interpolation::Linear);
    (void)tr.set(FrameIndex{a.value + dur}, 100.0f, Interpolation::Linear);
}

/// Entrada ↔ saída: os keyframes do progresso espelhados no trecho da camada
/// (o quadro local t vai para começo + fim − t). A curva do animador (`ease`)
/// continua valendo: na saída o progresso desce de 100 a 0.
void mirror_progress(Layer& l, u32 index) {
    Track* tr = l.tracks.find(TrackProperty::LayerAnimParam, index, layeranim::kProgress);
    if (!tr || tr->keys.empty()) return;
    const i64 a = l.local_time(l.start).value;
    const i64 b = l.local_time(FrameIndex{std::max(l.start.value, l.end.value - 1)}).value;
    std::vector<std::pair<i64, f32>> ks;
    ks.reserve(tr->keys.size());
    for (const Keyframe& k : tr->keys) ks.emplace_back(a + b - k.time.value, k.value);
    tr->clear();
    for (const auto& [t, v] : ks) (void)tr->set(FrameIndex{t}, v, Interpolation::Linear);
}

bool time_altered(const Layer& g) noexcept {
    return g.timeRemapEnabled || g.speed != 1.0f || g.reversed || g.speed_track() != nullptr;
}

/// Camada de texto 3D (Model3D cuja receita é aurea-text3d:): tem letras,
/// palavras e linhas como o texto 2D.
bool is_text3d(const Project& p, const Layer& l) noexcept {
    if (l.kind != LayerKind::Model3D) return false;
    const Asset* a = p.asset(l.model.scene);
    return a && a->sourcePath.rfind(scene3d::kText3DScheme, 0) == 0;
}

/// Forma 3D (receita aurea-shape3d:): cada PARTE é uma unidade, como as
/// letras do texto 3D (a malha já traz textUnits = parte, parte, 0).
bool is_shape3d(const Project& p, const Layer& l) noexcept {
    if (l.kind != LayerKind::Model3D) return false;
    const Asset* a = p.asset(l.model.scene);
    return a && scene3d::is_shape3d_source(a->sourcePath);
}

/// Camada com layout por nó (texto 3D ou forma 3D): aceita a animação por unidade.
bool has_node_units(const Project& p, const Layer& l) noexcept { return is_text3d(p, l) || is_shape3d(p, l); }

bool has_units(const Project& p, const Layer& l) noexcept {
    return l.kind == LayerKind::Text || has_node_units(p, l);
}

} // namespace

// =============================================================================
// Animadores de camada
// =============================================================================

u32 Engine::query_layer_animators(u64 layerId, f32* out, u32 capacity) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    InlineEditScope inlineScope(*this, layerId);
    Composition* comp = project_ ? current_composition() : nullptr;
    const Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    if (!l) return 0;
    const FrameIndex local = l->local_time(editing_frame_locked());
    const u32 n = static_cast<u32>(l->layerAnimators.size());
    for (u32 i = 0; i < n && out && (i + 1) * kLayerAnimFloats <= capacity; ++i) {
        const LayerAnimator& a = l->layerAnimators[i];
        f32* v = out + i * kLayerAnimFloats;
        std::fill(v, v + kLayerAnimFloats, 0.0f);
        v[0] = a.enabled ? 1.0f : 0.0f;
        v[1] = static_cast<f32>(a.unit);
        v[2] = a.exit ? 1.0f : 0.0f;
        v[3] = static_cast<f32>(a.ease);
        v[4] = a.scaleSeparated ? 1.0f : 0.0f;
        v[5] = static_cast<f32>(a.wiggleSeed);
        // Bits em dois floats (até 18 bits cada: inteiro exato em f32).
        u32 animated = 0, keyed = 0, waveAnimated = 0, waveKeyed = 0;
        for (u32 p = 0; p < layeranim::kParamCount; ++p) {
            f32 value = layeranim::param_static(a, p);
            const bool wave = p >= layeranim::kFirstWaveParam;
            const u32 bit = 1u << (wave ? p - layeranim::kFirstWaveParam : p);
            if (const Track* tr = l->tracks.find(TrackProperty::LayerAnimParam, i, p); tr && tr->driven()) {
                value = tr->value_or(local, value);
                if (!tr->keys.empty()) {
                    (wave ? waveAnimated : animated) |= bit;
                    if (tr->find_exact(local) != kInvalidIndex) (wave ? waveKeyed : keyed) |= bit;
                }
            }
            v[layer_anim_slot(p)] = value;
        }
        v[24] = static_cast<f32>(animated);
        v[25] = static_cast<f32>(keyed);
        v[31] = static_cast<f32>(a.waveShape);
        v[44] = static_cast<f32>(waveAnimated);
        v[45] = static_cast<f32>(waveKeyed);
        v[26] = has_units(*project_, *l) ? 1.0f : 0.0f;
        v[27] = a.loop ? 1.0f : 0.0f;
        v[29] = progress_duration_ms(*l, i, comp->fps());
        v[28] = std::clamp(100.f * (1.f - v[8] / v[29]), 0.f, 100.f);
        v[30] = 2146; // extension marker: legacy 32-float callers leave this zero
    }
    return n;
}

i32 Engine::add_layer_animator(u64 layerId) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    if (!l || l->locked || l->layerAnimators.size() >= kMaxLayerAnimators || l->kind == LayerKind::Camera || l->kind == LayerKind::Light)
        return -1;
    history_.before_mutation(*comp, project_->timeline().current(), "novo animador");
    bump_model_revision_locked();
    const u32 index = static_cast<u32>(l->layerAnimators.size());
    // Trilhas órfãs com este índice (não deveriam existir) saem antes.
    l->tracks.remove_if([&](const Track& t) { return t.property == TrackProperty::LayerAnimParam && t.effectIndex >= index; });
    LayerAnimator a;
    a.name = default_name(DefaultName::Animator) + " " + std::to_string(index + 1);
    // Texto (2D ou 3D): letra a letra, como no app antigo. Forma 3D continua
    // começando pela camada inteira (por parte = escolher a unidade ou usar
    // a seção Animação das partes).
    a.unit = (l->kind == LayerKind::Text || is_text3d(*project_, *l)) ? 1 : 0;
    // Texto 3D: as letras precisam ser nós próprios para andar cada uma.
    if (is_text3d(*project_, *l)) (void)ensure_text3d_layout(*l);
    l->layerAnimators.push_back(a);
    seed_progress(*l, index, comp->fps());
    project_->mark_dirty();
    request_render();
    return static_cast<i32>(index);
}

bool Engine::remove_layer_animator(u64 layerId, u32 index) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    if (!l || l->locked || index >= l->layerAnimators.size()) return false;
    history_.before_mutation(*comp, project_->timeline().current(), "remover animador");
    bump_model_revision_locked();
    l->layerAnimators.erase(l->layerAnimators.begin() + index);
    l->tracks.remove_if([&](const Track& t) { return t.property == TrackProperty::LayerAnimParam && t.effectIndex == index; });
    for (u32 i = 0; i < l->tracks.size(); ++i) {
        Track& t = l->tracks.at(i);
        if (t.property == TrackProperty::LayerAnimParam && t.effectIndex > index && t.effectIndex != kInvalidIndex) --t.effectIndex;
    }
    project_->mark_dirty();
    request_render();
    return true;
}

bool Engine::set_layer_animator(u64 layerId, u32 index, const f32* v) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    if (!l || l->locked || !v || index >= l->layerAnimators.size()) return false;
    for (u32 i = 0; i < 6; ++i) if (!std::isfinite(v[i])) return false;
    history_.before_mutation(*comp, project_->timeline().current(), "animador");
    bump_model_revision_locked();
    LayerAnimator& a = l->layerAnimators[index];
    const f32 duration = progress_duration_ms(*l, index, comp->fps());
    const FrameIndex local = l->local_time(editing_frame_locked());
    const f32 delay = layeranim::param_at(l->tracks, index, layeranim::kDelay, local.value, a.delayMs);
    const f32 overlap = std::clamp(100.f * (1.f - delay / duration), 0.f, 100.f);
    if (v[30] == 2146 && std::isfinite(v[28]) && std::fabs(v[28] - overlap) > .001f) {
        const f32 desired = duration * (1.f - std::clamp(v[28], 0.f, 100.f) / 100.f);
        Track* delayTrack = l->tracks.find(TrackProperty::LayerAnimParam, index, layeranim::kDelay);
        if (delayTrack && !delayTrack->keys.empty()) (void)delayTrack->set(local, desired, Interpolation::Bezier);
        else a.delayMs = desired;
    }
    a.enabled = v[0] > 0.5f;
    a.unit = static_cast<u8>(std::clamp(v[1], 0.0f, 3.0f));
    const bool exit = v[2] > 0.5f;
    if (exit != a.exit) mirror_progress(*l, index);
    a.exit = exit;
    a.ease = static_cast<u8>(std::clamp(v[3], 0.0f, 3.0f));
    a.scaleSeparated = v[4] > 0.5f;
    a.loop = std::isfinite(v[27]) && v[27] > 0.5f;
    if (v[30] == 2146 && std::isfinite(v[31])) a.waveShape = static_cast<u8>(std::clamp(v[31], 0.0f, 1.0f) + 0.5f);
    a.wiggleSeed = static_cast<u32>(std::clamp(v[5], 0.0f, 1.0e6f));
    project_->mark_dirty();
    request_render();
    return true;
}

bool Engine::set_layer_anim_param(u64 layerId, u32 index, u32 param, f32 value) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    if (!l || l->locked || index >= l->layerAnimators.size() || !std::isfinite(value)) return false;
    f32* r = layeranim::param_ref(l->layerAnimators[index], param);
    if (!r) return false;
    history_.before_mutation(*comp, project_->timeline().current(), "valor do animador");
    bump_model_revision_locked();
    value = layeranim::clamp_param(param, value);
    Track* tr = l->tracks.find(TrackProperty::LayerAnimParam, index, param);
    if (tr && !tr->keys.empty()) {
        // Animado: o valor vira keyframe no playhead (como nas outras propriedades).
        const FrameIndex local = l->local_time(editing_frame_locked());
        const u32 k = tr->find_exact(local);
        if (k != kInvalidIndex) tr->keys[k].value = value;
        else (void)tr->set(local, value, param == layeranim::kProgress ? Interpolation::Linear : Interpolation::Bezier);
    } else {
        *r = value;
    }
    project_->mark_dirty();
    request_render();
    return true;
}

bool Engine::toggle_layer_anim_key(u64 layerId, u32 index, u32 param) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    if (!l || l->locked || index >= l->layerAnimators.size()) return false;
    f32* r = layeranim::param_ref(l->layerAnimators[index], param);
    if (!r) return false;
    history_.before_mutation(*comp, project_->timeline().current(), "keyframe do animador");
    bump_model_revision_locked();
    const FrameIndex local = l->local_time(editing_frame_locked());
    Track& tr = l->tracks.get_or_create(TrackProperty::LayerAnimParam, index, param);
    const u32 k = tr.find_exact(local);
    if (k != kInvalidIndex) {
        // Tirar o último keyframe devolve o valor parado (o do instante).
        if (tr.keys.size() == 1) *r = tr.keys[0].value;
        (void)tr.remove(local);
    } else {
        (void)tr.set(local, tr.keys.empty() ? *r : tr.sample_keys(local),
                     param == layeranim::kProgress ? Interpolation::Linear : Interpolation::Bezier);
    }
    project_->mark_dirty();
    request_render();
    return true;
}

u32 Engine::copy_layer_animators(u64 layerId) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    InlineEditScope inlineScope(*this, layerId);
    Composition* comp = project_ ? current_composition() : nullptr;
    const Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    if (!l || l->layerAnimators.empty()) return 0;
    clipboard_.layerAnimators = l->layerAnimators;
    clipboard_.layerAnimTracks.clear();
    // Tempos relativos ao começo da camada: colar noutra camada começa no começo dela.
    const i64 local0 = l->local_time(l->start).value;
    for (u32 i = 0; i < l->tracks.size(); ++i) {
        const Track& t = l->tracks.at(i);
        if (t.property != TrackProperty::LayerAnimParam || t.effectIndex >= l->layerAnimators.size()) continue;
        Track c = t;
        for (Keyframe& k : c.keys) k.time = FrameIndex{k.time.value - local0};
        c.lastIndex = 0;
        clipboard_.layerAnimTracks.push_back(std::move(c));
    }
    return static_cast<u32>(clipboard_.layerAnimators.size());
}

u32 Engine::layer_animator_clipboard() noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    return static_cast<u32>(clipboard_.layerAnimators.size());
}

u32 Engine::paste_layer_animators(const u64* ids, u32 count) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, (count == 1 && ids ? ids[0] : 0), true);
    Composition* comp = project_ ? current_composition() : nullptr;
    if (!comp || !ids || count == 0 || clipboard_.layerAnimators.empty()) return 0;
    bool captured = false;
    u32 pasted = 0;
    for (u32 n = 0; n < count; ++n) {
        Layer* l = comp->layer(LayerId::unpack(ids[n]));
        if (!l || l->locked || l->kind == LayerKind::Camera || l->kind == LayerKind::Light) continue;
        const u32 base = static_cast<u32>(l->layerAnimators.size());
        if (base + clipboard_.layerAnimators.size() > kMaxLayerAnimators) continue;
        if (!captured) {
            history_.before_mutation(*comp, project_->timeline().current(), "colar animadores");
            bump_model_revision_locked();
            captured = true;
        }
        const i64 local0 = l->local_time(l->start).value;
        for (LayerAnimator a : clipboard_.layerAnimators) {
            // Letra/palavra/linha só existem no texto; noutra camada vira a camada inteira.
            if (!has_units(*project_, *l)) a.unit = 0;
            l->layerAnimators.push_back(std::move(a));
        }
        l->tracks.remove_if([&](const Track& t) { return t.property == TrackProperty::LayerAnimParam && t.effectIndex >= base; });
        for (const Track& src : clipboard_.layerAnimTracks) {
            Track t = src;
            t.effectIndex += base;
            for (Keyframe& k : t.keys) k.time = FrameIndex{k.time.value + local0};
            l->tracks.add(std::move(t));
        }
        ++pasted;
    }
    if (pasted) {
        project_->mark_dirty();
        request_render();
    }
    return pasted;
}

// =============================================================================
// Presets de texto no modelo do Alight Motion (0.5.0)
// =============================================================================

namespace {

/// Monta um efeito de texto com valores e keyframes lineares (quadros locais).
struct MotionTextRecipe {
    Layer& l;
    const EffectRegistry& registry;
    i64 first, span;
    f64 fps;
    EffectInstance* effect = nullptr;

    bool add(const char* key) {
        const EffectTypeId type = effect_type_id(key);
        const ParameterRegistry* specs = registry.params(type);
        if (!specs) return false;
        EffectInstance e;
        e.type = type;
        initialize_instance(e, *specs);
        u32 next = l.nextEffectId;
        for (const EffectInstance& x : l.effects) if (x.id != kInvalidIndex) next = std::max(next, x.id + 1);
        e.id = next;
        l.nextEffectId = next + 1;
        l.effects.push_back(std::move(e));
        effect = &l.effects.back();
        return true;
    }
    void value(u32 p, f32 v) { effect->params[p].constant = ParamValue::scalar(v); }
    void flag(u32 p, bool v) { effect->params[p].constant = ParamValue::boolean(v); }
    void point(u32 p, f32 x, f32 y) { effect->params[p].constant = ParamValue::vec2(x, y); }
    [[nodiscard]] i64 frame_at(f64 seconds) const noexcept { return first + std::min(span, static_cast<i64>(std::lround(seconds * fps))); }
    /// Do segundo `a` ao `b`, a partir do começo da camada.
    Track& keys(u32 p, f64 a, f32 va, f64 b, f32 vb) {
        return keys_at(p, frame_at(a), va, frame_at(b), vb);
    }
    /// Esticado: da fração `a` à `b` da duração da camada.
    Track& stretched(u32 p, f64 a, f32 va, f64 b, f32 vb) {
        return keys_at(p, first + static_cast<i64>(std::lround(a * static_cast<f64>(span))), va,
                       first + static_cast<i64>(std::lround(b * static_cast<f64>(span))), vb);
    }
private:
    Track& keys_at(u32 p, i64 fa, f32 va, i64 fb, f32 vb) {
        Track& t = l.tracks.get_or_create(TrackProperty::EffectParam, effect->id, param_track_key(p, 0));
        t.clear();
        (void)t.set(FrameIndex{fa}, va, Interpolation::Linear);
        (void)t.set(FrameIndex{std::max(fb, fa + 1)}, vb, Interpolation::Linear);
        return t;
    }
};

bool build_motion_text_preset(MotionTextRecipe& r, u32 preset) {
    using namespace text;
    switch (preset) {
        case 0:   // Digitar: as letras aparecem com um cursor.
            if (!r.add(kProgressEffect)) return false;
            r.value(kProgCursor, 1);
            r.keys(kProgEnd, 0.0, 0, 0.52, 100);
            return true;
        case 1:   // Decodificar: letras sorteadas viram o texto, da esquerda para a direita.
            if (!r.add(kRandomizerEffect)) return false;
            r.value(kRandCharset, 4);
            r.keys(kRandEvolution, 0.02, 0.54f, 0.52, 3.32f);
            r.keys(kRandStart, 0.03, 0, 0.52, 100);
            return true;
        case 2:   // Tirar censura: asteriscos somem aos poucos.
            if (!r.add(kRandomizerEffect)) return false;
            r.value(kRandCharset, 6);
            r.flag(kRandPreserveSpace, false);
            r.keys(kRandAmount, 0.04, 100, 0.53, 0);
            return true;
        case 3:   // Revelar senha: asteriscos abrem da esquerda para a direita.
            if (!r.add(kRandomizerEffect)) return false;
            r.value(kRandCharset, 6);
            r.flag(kRandPreserveSpace, false);
            r.keys(kRandStart, 0.04, 0, 0.49, 100);
            return true;
        case 4: { // Abrir título: as letras se afastam, esticado na camada.
            if (!r.add(kSpacingEffect)) return false;
            Track& t = r.stretched(kSpaceLetter, 0.0, 0, 1.0, 200);
            if (!t.keys.empty()) {
                Keyframe& k = t.keys.front();
                k.interp = Interpolation::Bezier;
                k.bx1 = 0.0785f; k.by1 = 0.659f; k.bx2 = 0.431f; k.by2 = 0.948f;
            }
            return true;
        }
        case 5:   // Subir por letra.
            if (!r.add(kTransformEffect)) return false;
            r.value(kAlpha, 100); r.value(kAnchor, 1); r.value(kEaseOut, 100);
            r.point(kOffset, 0, -100); r.value(kOverlap, 64);
            r.keys(kRangeEnd, 0.0, 6.2f, 0.69, 100);
            return true;
        case 6:   // Onda: uma crista corre pelas letras.
            if (!r.add(kTransformEffect)) return false;
            r.value(kAlpha, -0.1f); r.value(kAnchor, 1); r.value(kEaseOut, 100);
            r.point(kOffset, 0, -10); r.value(kOverlap, 64); r.value(kScale, 20); r.value(kShape, 1);
            r.keys(kAngle, 0.0, -5.73f, 0.52, 5.73f);
            r.keys(kRangeEnd, 0.0, 6.2f, 0.52, 100);
            r.keys(kPhase, 0.0, 0, 0.52, -80.3f);
            return true;
        case 7:   // Giro em cascata.
            if (!r.add(kTransformEffect)) return false;
            r.value(kAnchor, 1); r.value(kAngle, 361); r.value(kOverlap, 600);
            r.keys(kRangeEnd, 0.0, 6.2f, 0.86, 100);
            return true;
        case 8:   // Crescer por palavra, esticado na camada.
            if (!r.add(kTransformEffect)) return false;
            r.value(kAlpha, 40); r.value(kComponent, 1);
            r.stretched(kRangeEnd, 0.0, 0, 0.76, 100);
            r.stretched(kScale, 0.0, 200, 0.98, 300);
            return true;
        case 9:   // Letras para fora, em ordem sorteada.
            if (!r.add(kTransformEffect)) return false;
            r.value(kAlpha, -100); r.value(kAnchor, 1); r.value(kEaseIn, 100); r.value(kOverlap, 500);
            r.flag(kRandomOrder, true); r.value(kScale, 1000);
            r.keys(kRangeStart, 0.0, 0, 0.69, 100);
            return true;
        default:
            return false;
    }
}

} // namespace

bool Engine::apply_motion_text_preset(u64 layerId, u32 preset) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    if (!l || l->locked || l->kind != LayerKind::Text || preset >= kMotionTextPresetCount) return false;
    if (preset == 10) {
        if (l->text.animators.size() >= 64) return false;
        history_.before_mutation(*comp, project_->timeline().current(), "salto suave");
        const u32 index = static_cast<u32>(l->text.animators.size());
        TextAnimator animator;
        animator.name = "Salto suave";
        animator.props = kTextPropPosition | kTextPropOpacity | kTextPropBlur;
        animator.position.y = 46.f;
        animator.opacity = 0.f;
        animator.blur = 7.f;
        animator.selector.type = kTextSelectorSweep;
        animator.selector.shape = 3;
        animator.selector.basedOn = 3;
        animator.selector.overlap = 450.f;
        animator.selector.easeHigh = 83.f;
        animator.selector.easeLow = 52.f;
        l->text.animators.push_back(std::move(animator));
        const i64 first = l->local_time(l->start).value;
        const i64 span = std::max<i64>(1, l->end.value - l->start.value - 1);
        const i64 duration = std::clamp<i64>(std::lround(comp->fps() * 1.1), 1, span);
        Track& progress = l->tracks.get_or_create(TrackProperty::TextAnimParam, index, text::kSelStart);
        (void)progress.set(FrameIndex{first}, 0.f, Interpolation::Linear);
        (void)progress.set(FrameIndex{first + duration}, 100.f, Interpolation::Linear);
        bump_model_revision_locked();
        project_->mark_dirty();
        request_render();
        return true;
    }
    history_.before_mutation(*comp, project_->timeline().current(), "preset de texto");
    bump_model_revision_locked();
    // O preset substitui a animação de texto que a camada tinha.
    const auto replaced = [](u32 type) { return type == effect_type_id(text::kTransformEffect) || text::is_content_effect(type); };
    for (const EffectInstance& e : l->effects) {
        if (!replaced(e.type)) continue;
        const u32 id = e.id;
        l->tracks.remove_if([id](const Track& t) { return t.property == TrackProperty::EffectParam && t.effectIndex == id; });
    }
    l->effects.erase(std::remove_if(l->effects.begin(), l->effects.end(), [&](const EffectInstance& e) { return replaced(e.type); }), l->effects.end());
    l->text.animators.clear();
    l->tracks.remove_if([](const Track& t) { return t.property == TrackProperty::TextAnimParam; });

    const f64 fps = comp->fps() > 0.0 ? comp->fps() : 30.0;
    MotionTextRecipe recipe{*l, effectRegistry_, l->local_time(l->start).value, std::max<i64>(1, l->end.value - l->start.value - 1), fps};
    const bool ok = build_motion_text_preset(recipe, preset);
    text::migrate_text_effects(*l);
    project_->mark_dirty();
    request_render();
    return ok;
}

// =============================================================================
// Desfoque de movimento por camada
// =============================================================================

// =============================================================================
// Animação de texto 3D (presets de animador de camada por letra/palavra/linha)
// =============================================================================

bool Engine::query_text3d_anim(u64 layerId, f32* out) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    InlineEditScope inlineScope(*this, layerId);
    Composition* comp = project_ ? current_composition() : nullptr;
    const Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    if (!l || !out || !has_node_units(*project_, *l)) return false;
    const f64 fps = comp->fps() > 0.0 ? comp->fps() : 30.0;
    const auto it = models_.find(l->model.scene.pack());
    const scene3d::SceneAsset* asset = it != models_.end() ? it->second.get() : nullptr;
    auto units_of = [&](u32 unit) -> f32 {
        if (!asset || (!asset->textGlyphLayout && !asset->shapeParts)) return 0.0f;
        return static_cast<f32>(unit == 2 ? asset->textWords : unit == 3 ? asset->textLines : static_cast<u32>(asset->nodes.size()));
    };
    for (u32 m = 0; m < scene3d::kText3DAnimModeCount; ++m) {
        f32* v = out + m * kText3DAnimFloats;
        v[0] = -1.0f; v[1] = 1.0f; v[2] = 0.6f; v[3] = 60.0f; v[4] = units_of(1);
    }
    for (u32 i = 0; i < l->layerAnimators.size(); ++i) {
        const LayerAnimator& a = l->layerAnimators[i];
        u32 mode = 0;
        const i32 preset = scene3d::text3d_anim_preset_of(a, &mode);
        if (preset < 0) continue;
        f32* v = out + mode * kText3DAnimFloats;
        v[0] = static_cast<f32>(preset);
        v[1] = static_cast<f32>(std::max<u8>(a.unit, 1));
        if (const Track* tr = l->tracks.find(TrackProperty::LayerAnimParam, i, layeranim::kProgress); tr && tr->keys.size() >= 2)
            v[2] = static_cast<f32>(static_cast<f64>(tr->keys.back().time.value - tr->keys.front().time.value) / fps);
        v[3] = a.delayMs;
        v[4] = units_of(a.unit);
    }
    return true;
}

bool Engine::apply_text3d_anim(u64 layerId, i32 preset, u32 mode, u32 unit, f32 durationSec, f32 staggerMs) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    if (!l || l->locked || !has_node_units(*project_, *l) || mode >= scene3d::kText3DAnimModeCount
        || preset >= static_cast<i32>(scene3d::kText3DAnimPresetCount))
        return false;
    const bool shape = is_shape3d(*project_, *l);
    // Forma 3D: a unidade é sempre a parte (palavra e linha não existem nela).
    if (shape) unit = 1;
    history_.before_mutation(*comp, project_->timeline().current(), shape ? "animação das partes" : "animação de texto 3D");
    bump_model_revision_locked();
    // As letras viram nós próprios (uma vez); o layout por letra continua
    // valendo. As partes da forma já são nós: nada a preparar.
    if (preset >= 0 && !shape && !ensure_text3d_layout(*l).ok()) return false;
    const auto it = models_.find(l->model.scene.pack());
    u32 count = 1;
    if (it != models_.end() && it->second) {
        const scene3d::SceneAsset& a = *it->second;
        count = unit == 2 ? a.textWords : unit == 3 ? a.textLines : static_cast<u32>(a.nodes.size());
    }
    const bool ok = scene3d::apply_text3d_anim_preset(*l, preset, mode, unit, count, durationSec, staggerMs, comp->fps());
    project_->mark_dirty();
    request_render();
    return ok;
}

bool Engine::set_layer_motion_blur_length(u64 layerId, f32 factor) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    if (!l || !std::isfinite(factor)) return false;
    factor = std::clamp(factor, 0.0f, 4.0f);
    if (l->transform.motionBlurAmount == factor) return true;
    history_.before_mutation(*comp, project_->timeline().current(), "comprimento do desfoque");
    bump_model_revision_locked();
    l->transform.motionBlurAmount = factor;
    project_->mark_dirty();
    request_render();
    return true;
}

f32 Engine::query_layer_motion_blur_length(u64 layerId) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    InlineEditScope inlineScope(*this, layerId);
    Composition* comp = project_ ? current_composition() : nullptr;
    const Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    return l ? l->transform.motionBlurAmount : 1.0f;
}

// =============================================================================
// Escopo: ajuste e grupo
// =============================================================================

bool Engine::set_adjustment_scope(u64 layerId, u32 scope) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    if (!l || scope > 2) return false;
    if (l->adjustmentScope == scope) return true;
    history_.before_mutation(*comp, project_->timeline().current(), "camadas afetadas");
    bump_model_revision_locked();
    l->adjustmentScope = static_cast<u8>(scope);
    project_->mark_dirty();
    request_render();
    return true;
}

u32 Engine::query_adjustment_scope(u64 layerId) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    InlineEditScope inlineScope(*this, layerId);
    Composition* comp = project_ ? current_composition() : nullptr;
    const Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    return l ? l->adjustmentScope : 0u;
}

bool Engine::set_adjustment_target(u64 layerId, u64 targetId, bool on) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    const LayerId id = LayerId::unpack(layerId), target = LayerId::unpack(targetId);
    Layer* l = comp ? comp->layer(id) : nullptr;
    if (!l || id == target || !comp->layer(target)) return false;
    auto& list = l->adjustmentTargets;
    const auto it = std::find(list.begin(), list.end(), target);
    if ((it != list.end()) == on && l->adjustmentScope == 2) return true;
    if (on && it == list.end() && list.size() >= 256) return false;
    history_.before_mutation(*comp, project_->timeline().current(), "camadas afetadas");
    bump_model_revision_locked();
    if (on && it == list.end()) list.push_back(target);
    if (!on && it != list.end()) list.erase(it);
    l->adjustmentScope = 2;
    project_->mark_dirty();
    request_render();
    return true;
}

u32 Engine::query_adjustment_targets(u64 layerId, u64* out, u32 capacity) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    InlineEditScope inlineScope(*this, layerId);
    Composition* comp = project_ ? current_composition() : nullptr;
    const Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    if (!l) return 0;
    u32 n = 0;
    for (LayerId t : l->adjustmentTargets) {
        if (!comp->layer(t)) continue;   // apagada: some da lista mostrada
        if (out && n < capacity) out[n] = t.pack();
        ++n;
    }
    return out ? std::min(n, capacity) : n;
}

// =============================================================================
// Presets de efeito (Effect::presets)
// =============================================================================

std::vector<std::pair<std::string, std::string>> Engine::effect_presets(u32 typeId) noexcept {
    std::vector<std::pair<std::string, std::string>> out;
    const Effect* fx = effectRegistry_.find(EffectTypeId{typeId});
    if (!fx) return out;
    for (const EffectPreset& p : fx->presets()) out.emplace_back(p.id ? p.id : "", p.name ? p.name : "");
    return out;
}

bool Engine::apply_effect_preset(u64 layerId, u32 effectId, u32 preset) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    EffectInstance* e = l ? l->find_effect(EffectId{effectId, 0}) : nullptr;
    const Effect* fx = e ? effectRegistry_.find(e->type) : nullptr;
    const ParameterRegistry* specs = e ? effectRegistry_.params(e->type) : nullptr;
    if (!fx || !specs) return false;
    const std::span<const EffectPreset> all = fx->presets();
    if (preset >= all.size()) return false;
    history_.before_mutation(*comp, project_->timeline().current(), "preset do efeito");
    bump_model_revision_locked();
    for (const EffectPresetValue& v : all[preset].values) {
        if (v.param >= e->params.size() || v.param >= specs->count() || !std::isfinite(v.value)) continue;
        const ParamSpec& spec = specs->at(v.param);
        ParamValue& dst = e->params[v.param].constant;
        switch (spec.type) {
            case ParamType::Bool: dst = ParamValue::boolean(v.value >= 0.5f); break;
            case ParamType::Int: case ParamType::Enum: dst.v[0] = std::round(v.value); break;
            default: dst.v[std::min<u32>(v.component, component_count(spec.type) > 0 ? component_count(spec.type) - 1 : 0)] = v.value; break;
        }
    }
    project_->mark_dirty();
    request_render();
    return true;
}

bool Engine::set_group_camera_pass_through(u64 layerId, bool on) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    if (!l || l->locked || l->kind != LayerKind::Composition) return false;
    if (l->nested.cameraPassThrough == on) return true;
    history_.before_mutation(*comp, project_->timeline().current(), "preservar 3D");
    bump_model_revision_locked();
    l->nested.cameraPassThrough = on;
    comp->touch();
    project_->mark_dirty();
    request_render();
    return true;
}

i32 Engine::query_group_camera_pass_through(u64 layerId) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    InlineEditScope inlineScope(*this, layerId);
    Composition* comp = project_ ? current_composition() : nullptr;
    const Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    if (!l || l->kind != LayerKind::Composition) return -1;
    return l->nested.cameraPassThrough ? 1 : 0;
}

namespace {
/// Camadas que viram plano na cena 3D (as luzes da composição podem tocá-las).
bool accepts_lights_applies(const Layer& l) noexcept {
    switch (l.kind) {
        case LayerKind::Camera: case LayerKind::Light: case LayerKind::Model3D:
        case LayerKind::Audio: case LayerKind::Null:
            return false;
        default:
            return true;
    }
}
} // namespace

bool Engine::set_layer_accepts_lights(u64 layerId, bool on) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    if (!l || !accepts_lights_applies(*l)) return false;
    if (l->acceptsLights == on) return true;
    history_.before_mutation(*comp, project_->timeline().current(), "aceita luzes");
    bump_model_revision_locked();
    l->acceptsLights = on;
    project_->mark_dirty();
    request_render();
    return true;
}

bool Engine::enable_layer_3d(u64 layerId) noexcept {
    return set_layer_3d(layerId, true);
}

bool Engine::set_layer_3d(u64 layerId, bool on) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    if (!project_) return false;
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = current_composition();
    Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    if (!l || l->locked || l->kind == LayerKind::Audio) return false;
    // Intrinsic 3D objects cannot be flattened with the layer switch.
    if (!on && (l->kind == LayerKind::Camera || l->kind == LayerKind::Light || l->kind == LayerKind::Model3D)) return false;
    if (l->threeD == on && l->force2D == !on) return true;
    history_.before_mutation(*comp, project_->timeline().current(), on ? "ativar camada 3D" : "desativar camada 3D");
    l->threeD = on;
    l->force2D = !on;
    bump_model_revision_locked();
    project_->mark_dirty();
    request_render();
    return true;
}

i32 Engine::query_layer_accepts_lights(u64 layerId) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    InlineEditScope inlineScope(*this, layerId);
    Composition* comp = project_ ? current_composition() : nullptr;
    const Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    if (!l || !accepts_lights_applies(*l)) return -1;
    return l->acceptsLights ? 1 : 0;
}

Result<u32> Engine::add_layers_to_group(const u64* ids, u32 count, u64 groupLayerId, std::string* why) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    auto refuse = [&](Errc code, const char* reason) {
        if (why) *why = reason;
        return Status{code, reason};
    };
    // Bug #6: comandos na fila entram antes (ordem do desfazer, ids certos).
    if (project_) drain_commands_locked();
    InlineEditScope inlineScope(*this, (count == 1 && ids ? ids[0] : 0), true);
    Composition* comp = project_ ? current_composition() : nullptr;
    if (!comp || !ids || count == 0) return refuse(Errc::InvalidArgument, "nada para agrupar");
    Timeline& tl = project_->timeline();
    const CompositionId parentId = tl.current();
    const LayerId gid = LayerId::unpack(groupLayerId);
    const Layer* G = comp->layer(gid);
    if (!G || G->kind != LayerKind::Composition) return refuse(Errc::InvalidArgument, "nao e um grupo");
    const CompositionId childId = G->nested.composition;
    const Composition* C = tl.composition(childId);
    if (!C) return refuse(Errc::NotFound, "composicao do grupo ausente");
    if (time_altered(*G)) return refuse(Errc::NotSupported, "o tempo do grupo foi alterado");
    if (C->fps() != comp->fps()) return refuse(Errc::NotSupported, "o grupo tem outra taxa de quadros");
    // Na ordem vertical (de baixo para cima), sem o próprio grupo.
    std::vector<LayerId> moving;
    for (u32 i = 0; i < comp->order().size(); ++i) {
        const LayerId id = comp->order().at(i);
        if (id == gid) continue;
        for (u32 k = 0; k < count; ++k) {
            if (ids[k] != id.pack()) continue;
            moving.push_back(id);
            break;
        }
    }
    if (moving.empty()) return refuse(Errc::NotFound, "camadas nao encontradas");
    auto moves = [&](LayerId id) { return std::find(moving.begin(), moving.end(), id) != moving.end(); };
    for (LayerId id : moving) {
        const Layer* src = comp->layer(id);
        if (!src) continue;
        if (src->kind == LayerKind::Composition && src->nested.composition == childId)
            return refuse(Errc::NotSupported, "um grupo nao entra nele mesmo");
        if (src->parent.valid() && src->parent != gid && !moves(src->parent))
            return refuse(Errc::NotSupported, "a camada tem pai fora do grupo");
    }
    for (u32 i = 0; i < comp->order().size(); ++i) {
        const Layer* x = comp->layer(comp->order().at(i));
        if (x && !moves(comp->order().at(i)) && x->parent.valid() && moves(x->parent))
            return refuse(Errc::NotSupported, "outra camada tem esta como pai");
    }

    history_.before_mutation(*comp, parentId, "adicionar ao grupo");
    bump_model_revision_locked();
    // Quadro c de dentro aparece no quadro c + shift de fora.
    const i64 shift = G->start.value - G->offset.value;
    // O grupo passa a mostrar uma CÓPIA da composição com as camadas novas: o
    // desfazer (que guarda só a composição de fora) volta a apontar para a
    // original, intacta.
    const std::string childName = C->name();
    const CompositionId nid = tl.create_composition(childName, C->width(), C->height(), C->fps());
    Composition* NC = tl.composition(nid);
    comp = tl.composition(parentId);   // a criação pode ter realocado
    C = tl.composition(childId);
    if (!NC || !comp || !C) return refuse(Errc::OutOfMemory, "composicao nao criada");
    NC->restore_from(*C);
    NC->set_name(childName);
    // Máscara de recorte: fora, quem perdeu a base continua pela de baixo;
    // dentro, uma recortada que entrou sem a base perde o recorte.
    ClipChainEdit clipOutside(comp), clipInside(NC);
    std::vector<std::pair<LayerId, LayerId>> map;
    // Linhas de FORA não valem dentro do grupo (lá os números são outros): as
    // que entram ganham linhas novas, e as que dividiam linha seguem juntas.
    std::vector<std::pair<u32, u32>> tracks;
    const auto innerTrack = [&](u32 from) -> u32 {
        if (from == 0) return 0;
        for (const auto& [was, now] : tracks) if (was == from) return now;
        tracks.emplace_back(from, NC->new_track_id());
        return tracks.back().second;
    };
    i64 lo = std::numeric_limits<i64>::max(), hi = std::numeric_limits<i64>::min();
    for (LayerId id : moving) {
        const Layer* src = comp->layer(id);
        if (!src) continue;
        const LayerId inner = NC->add_layer(src->kind, src->name);
        Layer* dst = NC->layer(inner);
        if (!dst) continue;
        *dst = *src;
        // A flag da camada só age com a chave da composição: o grupo liga junto.
        if (src->motionBlur && comp->motion_blur().enabled && !NC->motion_blur().enabled)
            NC->motion_blur() = comp->motion_blur();
        dst->trackId = innerTrack(src->trackId);
        dst->start = FrameIndex{src->start.value - shift};
        dst->end = FrameIndex{src->end.value - shift};
        if (dst->matteSource.valid() && !moves(dst->matteSource)) { dst->matteSource = LayerId{}; dst->matteMode = MatteMode::None; }
        lo = std::min(lo, src->start.value);
        hi = std::max(hi, src->end.value);
        map.emplace_back(id, inner);
    }
    for (auto& [oldId, inner] : map) {
        Layer* dst = NC->layer(inner);
        if (!dst) continue;
        LayerId np{};
        for (auto& [o, nn] : map) if (o == dst->parent) np = nn;
        dst->parent = np;   // pai = o grupo (ou nenhum): já é o espaço de dentro
        if (dst->matteSource.valid()) {
            LayerId nm{};
            for (auto& [o, nn] : map) if (o == dst->matteSource) nm = nn;
            dst->matteSource = nm;
            if (!nm.valid()) dst->matteMode = MatteMode::None;
        }
    }
    if (hi > shift && hi - shift > NC->duration().value) NC->set_duration(FrameIndex{hi - shift});
    NC->rebuild_draw_order();
    for (LayerId id : moving) {
        media_.close_layer(id);
        comp->remove_layer(id);
    }
    if (Layer* g = comp->layer(gid)) {
        g->nested.composition = nid;
        // O grupo cobre o trecho das que entraram (o tempo de dentro não muda).
        if (hi > g->end.value) g->end = FrameIndex{hi};
        if (lo < g->start.value && lo - shift >= 0) {
            g->offset = FrameIndex{g->offset.value - (g->start.value - lo)};
            g->start = FrameIndex{lo};
        }
    }
    comp->rebuild_draw_order();
    selection_.assign(1, gid.pack());
    project_->mark_dirty();
    request_render();
    return static_cast<u32>(map.size());
}

Result<u64> Engine::remove_layer_from_group(u64 layerId, std::string* why) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    auto refuse = [&](Errc code, const char* reason) {
        if (why) *why = reason;
        return Status{code, reason};
    };
    if (!project_ || compStack_.empty()) return refuse(Errc::InvalidArgument, "nao esta dentro de um grupo");
    // Bug #6: o que está na fila é de dentro do grupo: aplica antes de sair dele.
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    if (compStack_.empty()) return refuse(Errc::InvalidArgument, "nao esta dentro de um grupo");
    Timeline& tl = project_->timeline();
    const CompositionId childId = tl.current();
    const CompositionId parentId = compStack_.back();
    const Composition* C = tl.composition(childId);
    Composition* P = tl.composition(parentId);
    const LayerId lid = LayerId::unpack(layerId);
    const Layer* L = C ? C->layer(lid) : nullptr;
    if (!L || !P) return refuse(Errc::NotFound, "camada nao encontrada");
    LayerId gid{};
    for (u32 i = 0; i < P->order().size() && !gid.valid(); ++i) {
        const Layer* x = P->layer(P->order().at(i));
        if (x && x->kind == LayerKind::Composition && x->nested.composition == childId) gid = P->order().at(i);
    }
    const Layer* G = gid.valid() ? P->layer(gid) : nullptr;
    if (!G) return refuse(Errc::NotFound, "grupo nao encontrado");
    if (time_altered(*G)) return refuse(Errc::NotSupported, "o tempo do grupo foi alterado");
    if (C->fps() != P->fps()) return refuse(Errc::NotSupported, "o grupo tem outra taxa de quadros");
    if (L->parent.valid()) return refuse(Errc::NotSupported, "a camada tem pai dentro do grupo");
    if (L->matteSource.valid()) return refuse(Errc::NotSupported, "a camada usa uma matte do grupo");
    for (u32 i = 0; i < C->order().size(); ++i) {
        const Layer* x = C->layer(C->order().at(i));
        if (x && C->order().at(i) != lid && (x->parent == lid || x->matteSource == lid))
            return refuse(Errc::NotSupported, "outra camada do grupo depende desta");
    }

    history_.before_mutation(*P, parentId, "tirar do grupo");
    bump_model_revision_locked();
    const i64 shift = G->start.value - G->offset.value;
    // O grupo transformado leva a camada junto como pai (a tela não muda).
    bool identity = !G->tracks.has_animation() && !G->parent.valid();
    if (identity) {
        const Mat4 m = layer_world_matrix(*P, *G, G->start);
        const Mat4 I = Mat4::identity();
        for (int c = 0; c < 4 && identity; ++c)
            identity = std::fabs(m.col[c].x - I.col[c].x) < 1e-4f && std::fabs(m.col[c].y - I.col[c].y) < 1e-4f
                    && std::fabs(m.col[c].z - I.col[c].z) < 1e-4f && std::fabs(m.col[c].w - I.col[c].w) < 1e-4f;
    }
    const std::string childName = C->name();
    const CompositionId nid = tl.create_composition(childName, C->width(), C->height(), C->fps());
    Composition* NC = tl.composition(nid);
    P = tl.composition(parentId);
    C = tl.composition(childId);
    if (!NC || !P || !C) return refuse(Errc::OutOfMemory, "composicao nao criada");
    NC->restore_from(*C);
    NC->set_name(childName);
    ClipChainEdit clipOutside(P), clipInside(NC);   // máscara de recorte dos dois lados
    const Layer moved = *C->layer(lid);
    NC->remove_layer(lid);
    NC->rebuild_draw_order();
    const LayerId out = P->add_layer(moved.kind, moved.name);
    Layer* dst = P->layer(out);
    if (!dst) return refuse(Errc::OutOfMemory, "camada nao criada");
    *dst = moved;
    // A linha de dentro do grupo é um número de outra composição: fora, a
    // camada ganha uma linha só dela (não cai na linha de um vizinho).
    if (moved.trackId != 0) dst->trackId = P->new_track_id();
    dst->start = FrameIndex{moved.start.value + shift};
    dst->end = FrameIndex{moved.end.value + shift};
    dst->parent = identity ? LayerId{} : gid;
    u32 at = 0;
    for (u32 i = 0; i < P->order().size(); ++i) if (P->order().at(i) == gid) at = i + 1;
    if (Layer* g = P->layer(gid)) g->nested.composition = nid;
    (void)P->reorder_layer(out, at);
    P->rebuild_draw_order();
    // A timeline volta para fora, com a camada escolhida no lugar novo.
    const i64 outer = editing_frame_locked().value + shift;
    compStack_.pop_back();
    publish_precomp_depth_locked();
    tl.set_current(parentId);
    playback_.configure(P->fps(), P->duration());
    playback_.seek(FrameIndex{std::clamp<i64>(outer, 0, std::max<i64>(0, P->duration().value - 1))}, monotonic_ns());
    selection_.assign(1, out.pack());
    project_->mark_dirty();
    request_render();
    return out.pack();
}

} // namespace aurea
