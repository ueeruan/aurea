// =============================================================================
//  1.2.0 — projeto antigo com Flow Retime / Flow Motion Blur abre convertido.
//
//  Os dois saíram do catálogo (pedido do dono, 14/12/2026) e deram lugar ao
//  Retime óptico e ao Motion Blur por vetores (FlowTimeEffects.cpp). Ao ler a
//  camada (Serialization.cpp), colar ou importar, o efeito antigo troca de
//  tipo NO LUGAR (mesmo id, mesma posição na pilha, ligado/desligado igual) e
//  os parâmetros vão para os equivalentes, com as trilhas (keyframes e
//  expressões) junto. O que não tem equivalente exato fica o mais perto do
//  que se via antes:
//
//  Flow Retime                         → Retime óptico
//    Velocidade (0)                    → Velocidade (2), mesma unidade
//    Quadros: Mais próximo / Mistura   → Sem vetores + Mais próximo / Mistura
//    Quadros: Movimento + Qualidade    → Rápida→Médio, Boa→Alto, Melhor→Melhor,
//                                        Neural→Neural; interpolação Mistura
//    Desfoque de movimento (3, %)      → Compensar desfoque (11) = % ÷ 200
//    Substituir duplicados (4, 5)      → os mesmos (14, 15)
//    Fantasma ↔ Deformação (6)         → ≥ 75 % vira Deformação Direto
//  Flow Motion Blur                    → Motion Blur por vetores
//    Quantidade (%) × Obturador (°)    → Quantidade = % ÷ 100 × ° ÷ 360
//                                        (100 % e 180° = 0,5, o padrão)
//    Qualidade dos vetores             → a mesma (Rápida/Boa/Melhor)
//    (o antigo media com o quadro SEGUINTE) → Rastrear: Próximo quadro
// =============================================================================
#include "aurea/effects/FlowTimeMigrate.hpp"

#include "BuiltinEffects.hpp"

#include "aurea/animation/Curve.hpp"
#include "aurea/timeline/Layer.hpp"

#include <algorithm>
#include <cmath>

namespace aurea::builtin {
namespace {

constexpr u32 kRetimeParams = 16;
constexpr u32 kBlurParams = 7;

ParamSlot slot(f32 v) {
    ParamSlot s;
    s.constant = ParamValue::scalar(v);
    return s;
}

/// Os padrões dos efeitos novos, na ordem de FlowTimeEffects.cpp (o teste
/// FlowTimeMigrate.DefaultsMatchRegistry confere com o registro).
std::vector<ParamSlot> retime_defaults() {
    static constexpr f32 kDef[kRetimeParams] = {0, 0, 50, 0, 4, 1, 0, 0, 70, 0, 0, 0, 0, 0, 0, 10};
    std::vector<ParamSlot> v;
    for (f32 d : kDef) v.push_back(slot(d));
    return v;
}
std::vector<ParamSlot> blur_defaults() {
    static constexpr f32 kDef[kBlurParams] = {0, 0, 0, 0, 0.5f, 70, 1};
    std::vector<ParamSlot> v;
    for (f32 d : kDef) v.push_back(slot(d));
    return v;
}

f32 old_value(const Layer& l, const EffectInstance& e, u32 i, f32 fallback) {
    f32 v = i < e.params.size() ? e.params[i].constant.as_float() : fallback;
    if (const Track* t = l.tracks.find(TrackProperty::EffectParam, e.id, param_track_key(i, 0))) {
        // Uma escolha animada vira a do primeiro keyframe (as listas novas
        // não têm o mesmo sentido em cada opção).
        v = t->keys.empty() ? t->staticValue : t->keys.front().value;
    }
    return std::isfinite(v) ? v : fallback;
}

/// Move a trilha do parâmetro `from` (componente 0) para `to`, com os
/// valores multiplicados por `scale`. As trilhas de `to` que já existiam saem.
void move_track(Layer& l, u32 effectId, u32 from, u32 to, f32 scale, std::vector<Track>& moved) {
    Track* t = l.tracks.find(TrackProperty::EffectParam, effectId, param_track_key(from, 0));
    if (!t) return;
    Track copy = *t;
    copy.effectParamIndex = param_track_key(to, 0);
    if (scale != 1.0f) {
        copy.staticValue *= scale;
        for (Keyframe& k : copy.keys) {
            k.value *= scale;
            k.tangentIn *= scale;
            k.tangentOut *= scale;
        }
    }
    moved.push_back(std::move(copy));
}

void replace_tracks(Layer& l, u32 effectId, std::vector<Track>& moved) {
    l.tracks.remove_if([effectId](const Track& t) {
        return t.property == TrackProperty::EffectParam && t.effectIndex == effectId;
    });
    for (Track& t : moved) l.tracks.add(std::move(t));
}

void migrate_retime(Layer& l, EffectInstance& e) {
    const f32 speed = old_value(l, e, 0, 50.0f);
    const i32 frames = static_cast<i32>(std::lround(old_value(l, e, 1, 2.0f)));
    const i32 vectors = std::clamp(static_cast<i32>(std::lround(old_value(l, e, 2, 1.0f))), 0, 3);
    const f32 blur = std::max(0.0f, e.params.size() > 3 ? e.params[3].constant.as_float() : 0.0f);
    const bool dup = old_value(l, e, 4, 0.0f) >= 0.5f;
    const f32 dupSens = e.params.size() > 5 ? e.params[5].constant.as_float() : 10.0f;
    const f32 ghost = old_value(l, e, 6, 50.0f);
    static constexpr f32 kTracking[4] = {2, 3, 4, 5};   // Rápida, Boa, Melhor, Neural
    std::vector<ParamSlot> p = retime_defaults();
    p[2] = e.params.size() > 0 ? e.params[0] : slot(speed);
    p[4] = slot(frames == 2 ? kTracking[vectors] : 0.0f);
    p[5] = slot(frames == 0 ? 0.0f : 1.0f);
    p[6] = slot(frames == 2 && ghost >= 75.0f ? 1.0f : 0.0f);
    p[11] = slot(std::isfinite(blur) ? blur / 200.0f : 0.0f);
    p[14] = slot(dup ? 1.0f : 0.0f);
    p[15] = slot(std::isfinite(dupSens) ? std::clamp(dupSens, 0.0f, 100.0f) : 10.0f);
    std::vector<Track> moved;
    move_track(l, e.id, 0, 2, 1.0f, moved);
    move_track(l, e.id, 3, 11, 1.0f / 200.0f, moved);
    move_track(l, e.id, 4, 14, 1.0f, moved);
    move_track(l, e.id, 5, 15, 1.0f, moved);
    replace_tracks(l, e.id, moved);
    e.type = effect_type_id(effect_keys::kOpticalRetime);
    e.params = std::move(p);
}

void migrate_blur(Layer& l, EffectInstance& e) {
    // O valor fixo vem da constante; a trilha (se houver) leva a animação.
    auto constant = [&](u32 i, f32 fallback) {
        const f32 v = i < e.params.size() ? e.params[i].constant.as_float() : fallback;
        return std::isfinite(v) ? v : fallback;
    };
    const f32 amount = constant(0, 100.0f);
    const f32 shutter = constant(1, 180.0f);
    const i32 vectors = std::clamp(static_cast<i32>(std::lround(old_value(l, e, 2, 1.0f))), 0, 2);
    std::vector<ParamSlot> p = blur_defaults();
    p[1] = slot(1.0f);   // o antigo media com o quadro seguinte
    p[4] = slot(std::clamp(amount / 100.0f * shutter / 360.0f, -1.0f, 4.0f));
    p[6] = slot(static_cast<f32>(vectors));
    std::vector<Track> moved;
    // Quantidade animada: a trilha vira a nova com o obturador fixo; só o
    // obturador animado: a trilha dele com a quantidade fixa.
    if (l.tracks.find(TrackProperty::EffectParam, e.id, param_track_key(0, 0)))
        move_track(l, e.id, 0, 4, shutter / 36000.0f, moved);
    else if (l.tracks.find(TrackProperty::EffectParam, e.id, param_track_key(1, 0)))
        move_track(l, e.id, 1, 4, amount / 36000.0f, moved);
    replace_tracks(l, e.id, moved);
    e.type = effect_type_id(effect_keys::kVectorMotionBlur);
    e.params = std::move(p);
}

} // namespace
} // namespace aurea::builtin

namespace aurea {

bool migrate_flow_time_effects(Layer& layer) {
    using namespace builtin;
    const EffectTypeId oldRetime = effect_type_id(effect_keys::kFlowRetimeLegacy);
    const EffectTypeId oldBlur = effect_type_id(effect_keys::kFlowMotionBlurLegacy);
    bool changed = false;
    for (EffectInstance& e : layer.effects) {
        if (e.type == oldRetime) {
            migrate_retime(layer, e);
            changed = true;
        } else if (e.type == oldBlur) {
            migrate_blur(layer, e);
            changed = true;
        }
    }
    return changed;
}

} // namespace aurea
