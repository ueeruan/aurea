// =============================================================================
//  Aurea / engine / EngineDeformers.cpp
//
//  1.2.0 (F9) — API dos DEFORMADORES no palco e no painel
//  (aurea/effects/Deformers.hpp). A UI fala em FRAÇÃO da camada (u, v em 0..1
//  da caixa dela); o motor guarda a árvore, as keyforms, os parâmetros e os
//  pêndulos em EffectInstance::deformerRig, e o valor (animável) de cada
//  parâmetro nos parâmetros ocultos do efeito. Cada gesto = um passo de
//  desfazer (`continuing` junta os passos do mesmo arrasto).
//
//  Editar a forma grava na keyform do valor ATUAL dos parâmetros ligados (cria
//  uma quando não há) — nunca um keyframe de tempo: o único keyframe do rig é
//  o do parâmetro.
// =============================================================================
#include "aurea/Engine.hpp"

#include "aurea/effects/Deformers.hpp"
#include "aurea/timeline/Layer.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <string>

namespace aurea {
namespace {

EffectInstance* deformers_effect(Layer* l, u32 effectId) noexcept {
    if (!l) return nullptr;
    for (EffectInstance& e : l->effects)
        if (e.id == effectId && e.type == effect_type_id(deformer::kDeformersKey)) return &e;
    return nullptr;
}

bool ready(const EffectInstance* e) noexcept { return e && e->params.size() >= deformer::kParamCount; }

/// Grava um parâmetro escalar no instante pela regra do arrasto (a mesma do
/// Fantoche): key se a trilha já anima ou com `autoKey`; sempre a constante.
void write_scalar(Layer& l, EffectInstance& e, u32 param, f32 value, FrameIndex local, bool autoKey) {
    if (param >= e.params.size()) return;
    Track* t = l.tracks.find(TrackProperty::EffectParam, e.id, param_track_key(param, 0));
    if ((t && !t->keys.empty()) || autoKey) {
        Track& tr = t ? *t : l.tracks.get_or_create(TrackProperty::EffectParam, e.id, param_track_key(param, 0));
        if (tr.keys.empty()) {
            const f32 initial = e.params[param].constant.v[0];
            tr.staticValue = initial;
            const FrameIndex start = l.local_time(l.start);
            if (local.value > start.value) (void)tr.set(start, initial, Interpolation::Linear);
        }
        (void)tr.set(local, value);
    }
    e.params[param].constant.v[0] = value;
}

void remove_param_tracks(Layer& l, const EffectInstance& e, u32 param) {
    l.tracks.remove_if([&](const Track& t) {
        return t.property == TrackProperty::EffectParam && t.effectIndex == e.id && t.effectParamIndex / 4 == param;
    });
}

std::string clean_name(const std::string& name) {
    std::string clean = name.substr(0, 64);
    for (char& c : clean) if (c == '\n' || c == '\r' || c == '\t' || c == '|') c = ' ';
    while (!clean.empty() && clean.back() == ' ') clean.pop_back();
    while (!clean.empty() && clean.front() == ' ') clean.erase(clean.begin());
    return clean;
}

/// Os valores guardados (os do slider) — a chave da keyform que se edita.
void keyed_values(const Layer& l, const EffectInstance& e, FrameIndex local, f32 out[deformer::kMaxParams]) {
    for (u32 p = 0; p < deformer::kMaxParams; ++p) out[p] = deformer::keyed_value(l, e, p, static_cast<f64>(local.value));
}

/// Keyform nova nos valores `v` (forma atual interpolada). Na grade 2D, a
/// linha/coluna nova é completada com as formas que já valiam ali (como o
/// Live2D): mexer num canto não muda os outros. Devolve o índice ou −1.
i32 add_keyform(const DeformerRig& rig, DeformerNode& d, const f32* v) {
    if (!deformer::param_used(rig, d.paramA)) return -1;
    if (const i32 at = deformer::keyform_at(rig, d, v); at >= 0) return at;
    const bool lb = deformer::param_used(rig, d.paramB) && d.paramB != d.paramA;
    const f32 a = v[d.paramA], b = lb ? v[d.paramB] : 0.0f;
    std::vector<DeformerKeyform> add;
    auto shape = [&](f32 av, f32 bv) {
        f32 tmp[deformer::kMaxParams];
        std::copy(v, v + deformer::kMaxParams, tmp);
        tmp[d.paramA] = av;
        if (lb) tmp[d.paramB] = bv;
        DeformerKeyform k;
        k.a = av;
        k.b = lb ? bv : 0.0f;
        deformer::shape_at(rig, d, tmp, k.offsets);
        return k;
    };
    auto same = [](f32 x, f32 y) { return std::fabs(x - y) < 1e-4f; };
    if (lb && !d.keyforms.empty()) {
        std::vector<f32> as, bs;
        for (const DeformerKeyform& k : d.keyforms) {
            if (std::none_of(as.begin(), as.end(), [&](f32 x) { return same(x, k.a); })) as.push_back(k.a);
            if (std::none_of(bs.begin(), bs.end(), [&](f32 x) { return same(x, k.b); })) bs.push_back(k.b);
        }
        const bool newA = std::none_of(as.begin(), as.end(), [&](f32 x) { return same(x, a); });
        const bool newB = std::none_of(bs.begin(), bs.end(), [&](f32 x) { return same(x, b); });
        if (newA) for (f32 bv : bs) if (!same(bv, b)) add.push_back(shape(a, bv));
        if (newB) for (f32 av : as) if (!same(av, a)) add.push_back(shape(av, b));
    }
    add.push_back(shape(a, b));
    if (d.keyforms.size() + add.size() > deformer::kMaxKeyforms) return -1;
    for (DeformerKeyform& k : add) d.keyforms.push_back(std::move(k));
    return deformer::keyform_at(rig, d, v);
}

/// A forma que um gesto edita agora: a keyform dos valores atuais (criada se
/// faltar) ou, sem parâmetro ligado, a base. Nulo = sem vaga.
std::vector<Vec2>* edit_shape(const DeformerRig& rig, DeformerNode& d, const f32* v) {
    const usize n = deformer::point_count(d);
    if (!deformer::param_used(rig, d.paramA)) {
        if (d.base.size() != n) d.base.assign(n, Vec2{});
        return &d.base;
    }
    const i32 k = add_keyform(rig, d, v);
    if (k < 0) return nullptr;
    auto& off = d.keyforms[static_cast<usize>(k)].offsets;
    if (off.size() != n) off.assign(n, Vec2{});
    return &off;
}

/// Desliga o parâmetro B guardando a linha mais perto do valor atual.
void unlink_b(DeformerNode& d, const f32* v) {
    if (d.paramB < 0) return;
    const f32 b = v[d.paramB];
    f32 best = std::numeric_limits<f32>::max(), row = 0.0f;
    for (const DeformerKeyform& k : d.keyforms)
        if (std::fabs(k.b - b) < best) { best = std::fabs(k.b - b); row = k.b; }
    d.keyforms.erase(std::remove_if(d.keyforms.begin(), d.keyforms.end(),
                                    [&](const DeformerKeyform& k) { return std::fabs(k.b - row) >= 1e-4f; }),
                     d.keyforms.end());
    for (DeformerKeyform& k : d.keyforms) k.b = 0.0f;
    d.paramB = -1;
}

/// Desliga tudo: a forma atual vira a base.
void unlink_all(const DeformerRig& rig, DeformerNode& d, const f32* v) {
    std::vector<Vec2> cur;
    deformer::shape_at(rig, d, v, cur);
    d.base = std::move(cur);
    d.keyforms.clear();
    d.paramA = d.paramB = -1;
}

/// Personagem de exemplo (Body → Head → Hair), o aceite da F9 num toque.
void build_template(DeformerRig& rig) {
    rig = DeformerRig{};
    rig.params.push_back(DeformerParam{"Angle X", -30.0f, 30.0f, 0.0f});
    rig.params.push_back(DeformerParam{"Hair Sway", -1.0f, 1.0f, 0.0f});
    rig.params.push_back(DeformerParam{"Breath", 0.0f, 1.0f, 0.0f});
    auto node = [](const char* name, i32 parent, u32 div, f32 x0, f32 y0, f32 x1, f32 y1, i32 param) {
        DeformerNode d;
        d.name = name;
        d.parent = parent;
        d.cols = d.rows = div;
        d.x0 = x0; d.y0 = y0; d.x1 = x1; d.y1 = y1;
        d.paramA = param;
        return d;
    };
    // Body: a respiração sobe o peito (as linhas de cima sobem mais).
    DeformerNode body = node("Body", -1, 4, 0.05f, 0.30f, 0.95f, 0.98f, 2);
    {
        const usize n = deformer::point_count(body);
        DeformerKeyform k0, k1;
        k0.a = 0.0f; k0.offsets.assign(n, Vec2{});
        k1.a = 1.0f; k1.offsets.assign(n, Vec2{});
        for (u32 r = 0; r <= body.rows; ++r)
            for (u32 c = 0; c <= body.cols; ++c) {
                const f32 up = 1.0f - static_cast<f32>(r) / static_cast<f32>(body.rows);
                const f32 mid = std::sin(kPi * static_cast<f32>(c) / static_cast<f32>(body.cols));
                k1.offsets[r * (body.cols + 1) + c] = Vec2{0.0f, -0.025f * up * (0.4f + 0.6f * mid)};
            }
        body.keyforms = {k0, k1};
    }
    // Head: virar (Angle X) empurra o miolo do rosto para o lado.
    DeformerNode head = node("Head", 0, 5, 0.25f, 0.05f, 0.75f, 0.50f, 0);
    {
        const usize n = deformer::point_count(head);
        DeformerKeyform kl, k0, kr;
        kl.a = -30.0f; k0.a = 0.0f; kr.a = 30.0f;
        kl.offsets.assign(n, Vec2{}); k0.offsets.assign(n, Vec2{}); kr.offsets.assign(n, Vec2{});
        for (u32 r = 0; r <= head.rows; ++r)
            for (u32 c = 0; c <= head.cols; ++c) {
                const f32 sc = std::sin(kPi * static_cast<f32>(c) / static_cast<f32>(head.cols));
                const f32 sr = std::sin(kPi * static_cast<f32>(r) / static_cast<f32>(head.rows));
                const f32 dx = 0.06f * sc * (0.5f + 0.5f * sr);
                kr.offsets[r * (head.cols + 1) + c] = Vec2{dx, 0.0f};
                kl.offsets[r * (head.cols + 1) + c] = Vec2{-dx, 0.0f};
            }
        head.keyforms = {kl, k0, kr};
    }
    // Hair: o balanço dobra as pontas (a raiz, em cima, fica).
    DeformerNode hair = node("Hair", 1, 4, 0.18f, 0.20f, 0.82f, 0.70f, 1);
    {
        const usize n = deformer::point_count(hair);
        DeformerKeyform kl, k0, kr;
        kl.a = -1.0f; k0.a = 0.0f; kr.a = 1.0f;
        kl.offsets.assign(n, Vec2{}); k0.offsets.assign(n, Vec2{}); kr.offsets.assign(n, Vec2{});
        for (u32 r = 0; r <= hair.rows; ++r)
            for (u32 c = 0; c <= hair.cols; ++c) {
                const f32 down = static_cast<f32>(r) / static_cast<f32>(hair.rows);
                const f32 dx = 0.07f * down * down;
                kr.offsets[r * (hair.cols + 1) + c] = Vec2{dx, -0.01f * down};
                kl.offsets[r * (hair.cols + 1) + c] = Vec2{-dx, -0.01f * down};
            }
        hair.keyforms = {kl, k0, kr};
    }
    rig.deformers = {body, head, hair};
    rig.pendulums.push_back(DeformerPendulum{0, 1, 0.5f, 0.5f, 0.3f, true});
}

} // namespace

u32 Engine::query_deformers(u64 layerId, u32 effectId, f32* out, u32 capacity) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    const EffectInstance* e = deformers_effect(l, effectId);
    if (!ready(e)) return 0;
    const DeformerRig& rig = e->deformerRig;
    u32 need = kDeformerHeader + deformer::kMaxParams * kDeformerParamFloats
             + static_cast<u32>(rig.pendulums.size()) * kDeformerPendulumFloats;
    for (const DeformerNode& d : rig.deformers)
        need += kDeformerNodeFloats + deformer::point_count(d) * 2 + static_cast<u32>(d.keyforms.size()) * 2;
    if (!out || capacity < need) return need;
    std::fill(out, out + need, 0.0f);
    const FrameIndex local = l->local_time(editing_frame_locked());
    const f64 t = static_cast<f64>(local.value);
    const f64 fps = comp->fps() > 0.0 ? comp->fps() : 30.0;
    f32 eff[deformer::kMaxParams], keyed[deformer::kMaxParams];
    deformer::values_at(*l, *e, t, fps, eff, keyed);
    out[0] = 1.0f;
    out[1] = static_cast<f32>(rig.deformers.size());
    out[2] = static_cast<f32>(deformer::kMaxParams);
    out[3] = static_cast<f32>(rig.pendulums.size());
    f32* o = out + kDeformerHeader;
    for (u32 p = 0; p < deformer::kMaxParams; ++p, o += kDeformerParamFloats) {
        if (!deformer::param_used(rig, static_cast<i32>(p))) continue;
        const DeformerParam& dp = rig.params[p];
        const Track* tr = l->tracks.find(TrackProperty::EffectParam, e->id, param_track_key(deformer::value_param(p), 0));
        o[0] = 1.0f;
        o[1] = dp.min; o[2] = dp.max; o[3] = dp.def;
        o[4] = keyed[p];
        o[5] = eff[p];
        o[6] = tr && tr->find_exact(local) != kInvalidIndex ? 1.0f : 0.0f;
        o[7] = tr && !tr->keys.empty() ? 1.0f : 0.0f;
    }
    for (const DeformerPendulum& p : rig.pendulums) {
        o[0] = p.on ? 1.0f : 0.0f;
        o[1] = static_cast<f32>(p.input);
        o[2] = static_cast<f32>(p.output);
        o[3] = p.duration; o[4] = p.reaction; o[5] = p.damping;
        o += kDeformerPendulumFloats;
    }
    deformer::Solved s;
    deformer::solve(rig, eff, s);
    for (u32 i = 0; i < rig.deformers.size(); ++i) {
        const DeformerNode& d = rig.deformers[i];
        o[0] = static_cast<f32>(deformer::valid_parent(rig, i, d.parent) ? d.parent : -1);
        o[1] = static_cast<f32>(d.cols); o[2] = static_cast<f32>(d.rows);
        o[3] = d.x0; o[4] = d.y0; o[5] = d.x1; o[6] = d.y1;
        o[7] = static_cast<f32>(deformer::param_used(rig, d.paramA) ? d.paramA : -1);
        o[8] = static_cast<f32>(deformer::param_used(rig, d.paramB) ? d.paramB : -1);
        o[9] = static_cast<f32>(d.keyforms.size());
        o[10] = d.visible ? 1.0f : 0.0f;
        o[11] = static_cast<f32>(deformer::keyform_at(rig, d, keyed));
        o[12] = static_cast<f32>(deformer::depth(rig, i));
        o[13] = s.moved[i] ? 1.0f : 0.0f;
        o += kDeformerNodeFloats;
        for (const Vec2& p : s.points[i]) {
            const Vec2 q = deformer::map_ancestors(rig, s, i, p);
            *o++ = q.x;
            *o++ = q.y;
        }
        for (const DeformerKeyform& k : d.keyforms) { *o++ = k.a; *o++ = k.b; }
    }
    return need;
}

std::vector<std::string> Engine::deformer_names(u64 layerId, u32 effectId, u32 kind) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    const EffectInstance* e = deformers_effect(l, effectId);
    std::vector<std::string> names;
    if (!e) return names;
    if (kind == 0) for (const DeformerNode& d : e->deformerRig.deformers) names.push_back(d.name);
    else for (const DeformerParam& p : e->deformerRig.params) names.push_back(p.name);
    return names;
}

bool Engine::deformer_rename(u64 layerId, u32 effectId, u32 kind, u32 index, const std::string& name) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    EffectInstance* e = deformers_effect(l, effectId);
    if (!ready(e) || l->locked) return false;
    DeformerRig& rig = e->deformerRig;
    std::string* target = nullptr;
    if (kind == 0 && index < rig.deformers.size()) target = &rig.deformers[index].name;
    if (kind == 1 && deformer::param_used(rig, static_cast<i32>(index))) target = &rig.params[index].name;
    if (!target) return false;
    std::string clean = clean_name(name);
    if (clean.empty()) return false;
    if (clean == *target) return true;
    history_.before_mutation(*comp, project_->timeline().current(), kind == 0 ? "nome do deformador" : "nome do parâmetro");
    bump_model_revision_locked();
    *target = std::move(clean);
    comp->touch();
    project_->mark_dirty();
    return true;
}

i32 Engine::deformer_edit(u64 layerId, u32 effectId, u32 op, i32 a, i32 b, const f32* values, u32 count, bool autoKey,
                          bool continuing) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    EffectInstance* e = deformers_effect(l, effectId);
    if (!ready(e) || l->locked) return -1;
    DeformerRig& rig = e->deformerRig;
    auto v = [&](u32 i) { return values && i < count && std::isfinite(values[i]) ? values[i] : std::numeric_limits<f32>::quiet_NaN(); };
    const FrameIndex local = l->local_time(editing_frame_locked());
    const f64 fps = comp->fps() > 0.0 ? comp->fps() : 30.0;
    const usize nd = rig.deformers.size();
    const bool defOk = a >= 0 && static_cast<usize>(a) < nd;
    const bool paramOk = deformer::param_used(rig, a);
    const bool pendOk = a >= 0 && static_cast<usize>(a) < rig.pendulums.size();
    static const char* const kLabels[] = {
        "novo deformador", "apagar deformador", "pai do deformador", "grade do deformador", "caixa do deformador",
        "forma do deformador", "forma do deformador", "redefinir forma", "ligar parâmetro", "nova keyform",
        "apagar keyform", "mostrar grade", "novo parâmetro", "apagar parâmetro", "valor do parâmetro",
        "faixa do parâmetro", "keyframe do parâmetro", "novo pêndulo", "apagar pêndulo", "ajustar pêndulo",
        "personagem de exemplo"};
    if (op >= std::size(kLabels)) return -1;
    // Validação antes do passo de desfazer: pedido inválido não suja o histórico.
    switch (op) {
        case kDeformerAdd:
            if (nd >= deformer::kMaxDeformers) return -2;
            if (b >= 0 && static_cast<usize>(b) >= nd) return -1;
            break;
        case kDeformerDelete: case kDeformerResetShape: case kDeformerAddKey:
            if (!defOk) return -1;
            break;
        case kDeformerSetParent:
            if (!defOk || !deformer::valid_parent(rig, static_cast<u32>(a), b)) return -1;
            break;
        case kDeformerSetGrid:
            if (!defOk || !std::isfinite(v(0)) || !std::isfinite(v(1))) return -1;
            break;
        case kDeformerSetBox:
            if (!defOk || !std::isfinite(v(0)) || !std::isfinite(v(1)) || !std::isfinite(v(2)) || !std::isfinite(v(3))) return -1;
            break;
        case kDeformerMovePoint:
            if (!defOk || b < 0 || static_cast<u32>(b) >= deformer::point_count(rig.deformers[static_cast<usize>(a)])
                || !std::isfinite(v(0)) || !std::isfinite(v(1))) return -1;
            break;
        case kDeformerMoveAll:
            if (!defOk || !std::isfinite(v(0)) || !std::isfinite(v(1))) return -1;
            break;
        case kDeformerLink:
            if (!defOk || (b >= 0 && !deformer::param_used(rig, b))) return -1;
            if (v(0) > 0.5f) {   // B: precisa de A ligado e diferente
                const DeformerNode& d = rig.deformers[static_cast<usize>(a)];
                if (b >= 0 && (!deformer::param_used(rig, d.paramA) || b == d.paramA)) return -1;
            }
            break;
        case kDeformerDeleteKey:
            if (!defOk || b < 0 || static_cast<usize>(b) >= rig.deformers[static_cast<usize>(a)].keyforms.size()) return -1;
            break;
        case kDeformerSetVisible:
            if (!defOk) return -1;
            break;
        case kDeformerAddParam: {
            bool hasFree = rig.params.size() < deformer::kMaxParams;
            for (const DeformerParam& p : rig.params) hasFree |= p.name.empty();
            if (!hasFree) return -2;
            break;
        }
        case kDeformerDeleteParam: case kDeformerToggleParamKey:
            if (!paramOk) return -1;
            break;
        case kDeformerSetParamValue:
            if (!paramOk || !std::isfinite(v(0))) return -1;
            break;
        case kDeformerSetParamRange:
            if (!paramOk || !std::isfinite(v(0)) || !std::isfinite(v(1)) || !(v(1) > v(0))) return -1;
            break;
        case kDeformerAddPendulum:
            if (rig.pendulums.size() >= deformer::kMaxPendulums) return -2;
            break;
        case kDeformerDeletePendulum:
            if (!pendOk) return -1;
            break;
        case kDeformerSetPendulum:
            if (!pendOk || b < 0 || b > 5 || !std::isfinite(v(0))) return -1;
            if ((b == 1 || b == 2) && v(0) >= 0.0f && !deformer::param_used(rig, static_cast<i32>(std::lround(v(0))))) return -1;
            break;
        case kDeformerTemplate:
            if (!rig.deformers.empty()) return -2;
            break;
        default: break;
    }

    f32 keyed[deformer::kMaxParams];
    keyed_values(*l, *e, local, keyed);
    if (!continuing) history_.before_mutation(*comp, project_->timeline().current(), kLabels[op]);
    bump_model_revision_locked();
    i32 result = 0;
    switch (op) {
        case kDeformerAdd: {
            DeformerNode d;
            d.name = "Warp " + std::to_string(nd + 1);   // a UI troca pelo nome no idioma dela
            d.parent = b;
            if (b >= 0) {
                // Filho: a caixa do pai encolhida 20 % (no meio dele).
                const DeformerNode& p = rig.deformers[static_cast<usize>(b)];
                const f32 w = p.x1 - p.x0, h = p.y1 - p.y0;
                d.x0 = p.x0 + 0.2f * w; d.x1 = p.x1 - 0.2f * w;
                d.y0 = p.y0 + 0.2f * h; d.y1 = p.y1 - 0.2f * h;
            }
            d.cols = d.rows = deformer::kDefaultDivisions;
            if (std::isfinite(v(0))) d.cols = static_cast<u32>(std::clamp(std::lround(v(0)), 3l, 10l));
            if (std::isfinite(v(1))) d.rows = static_cast<u32>(std::clamp(std::lround(v(1)), 3l, 10l));
            if (std::isfinite(v(2)) && std::isfinite(v(3)) && std::isfinite(v(4)) && std::isfinite(v(5))) {
                d.x0 = v(2); d.y0 = v(3); d.x1 = v(4); d.y1 = v(5);
            }
            deformer::sanitize(d);
            rig.deformers.push_back(std::move(d));
            result = static_cast<i32>(nd);
            break;
        }
        case kDeformerDelete: {
            const i32 gone = a, up = rig.deformers[static_cast<usize>(a)].parent;
            for (DeformerNode& d : rig.deformers) if (d.parent == gone) d.parent = up;
            rig.deformers.erase(rig.deformers.begin() + a);
            for (DeformerNode& d : rig.deformers) if (d.parent > gone) --d.parent;
            break;
        }
        case kDeformerSetParent:
            rig.deformers[static_cast<usize>(a)].parent = b < 0 ? -1 : b;
            break;
        case kDeformerSetGrid: {
            DeformerNode& d = rig.deformers[static_cast<usize>(a)];
            const u32 cols = static_cast<u32>(std::clamp(std::lround(v(0)), 3l, 10l));
            const u32 rows = static_cast<u32>(std::clamp(std::lround(v(1)), 3l, 10l));
            if (cols != d.cols || rows != d.rows) {
                std::vector<Vec2> tmp;
                if (!d.base.empty()) { deformer::resample(d.base, d.cols, d.rows, cols, rows, tmp); d.base = tmp; }
                for (DeformerKeyform& k : d.keyforms) { deformer::resample(k.offsets, d.cols, d.rows, cols, rows, tmp); k.offsets = tmp; }
                d.cols = cols;
                d.rows = rows;
            }
            break;
        }
        case kDeformerSetBox: {
            DeformerNode& d = rig.deformers[static_cast<usize>(a)];
            d.x0 = v(0); d.y0 = v(1); d.x1 = v(2); d.y1 = v(3);
            deformer::sanitize(d);
            break;
        }
        case kDeformerMovePoint: case kDeformerMoveAll: {
            // A árvore como aparece AGORA (com os pêndulos): o ponto vai para
            // onde o dedo está, desfeito pelos ancestrais.
            f32 eff[deformer::kMaxParams];
            deformer::values_at(*l, *e, static_cast<f64>(local.value), fps, eff);
            deformer::Solved s;
            deformer::solve(rig, eff, s);
            const u32 di = static_cast<u32>(a);
            DeformerNode& d = rig.deformers[di];
            std::vector<Vec2>* shape = edit_shape(rig, d, keyed);
            if (!shape) { result = -2; break; }
            auto place = [&](u32 k, Vec2 target) {
                const Vec2 q = deformer::unmap_ancestors(rig, s, di, target);
                Vec2 off = q - deformer::rest_point(d, k);
                off.x = std::clamp(off.x, -3.0f, 3.0f);
                off.y = std::clamp(off.y, -3.0f, 3.0f);
                if (std::isfinite(off.x) && std::isfinite(off.y)) (*shape)[k] = off;
            };
            if (op == kDeformerMovePoint) {
                place(static_cast<u32>(b), Vec2{v(0), v(1)});
            } else {
                const Vec2 delta{v(0), v(1)};
                for (u32 k = 0; k < s.points[di].size() && k < shape->size(); ++k)
                    place(k, deformer::map_ancestors(rig, s, di, s.points[di][k]) + delta);
            }
            break;
        }
        case kDeformerResetShape: {
            DeformerNode& d = rig.deformers[static_cast<usize>(a)];
            if (std::vector<Vec2>* shape = edit_shape(rig, d, keyed)) std::fill(shape->begin(), shape->end(), Vec2{});
            break;
        }
        case kDeformerLink: {
            DeformerNode& d = rig.deformers[static_cast<usize>(a)];
            if (v(0) > 0.5f) {
                if (b < 0) unlink_b(d, keyed);
                else if (b != d.paramB) {
                    if (d.paramB >= 0) unlink_b(d, keyed);
                    d.paramB = b;
                    for (DeformerKeyform& k : d.keyforms) k.b = keyed[b];
                }
            } else if (b < 0) {
                unlink_all(rig, d, keyed);
            } else if (b != d.paramA) {
                // Liga A: a forma de agora vira a primeira keyform, no valor atual.
                std::vector<Vec2> cur;
                deformer::shape_at(rig, d, keyed, cur);
                d.keyforms.clear();
                d.paramA = b;
                d.paramB = -1;
                d.base.clear();
                DeformerKeyform k;
                k.a = keyed[b];
                k.offsets = std::move(cur);
                d.keyforms.push_back(std::move(k));
            }
            break;
        }
        case kDeformerAddKey: {
            DeformerNode& d = rig.deformers[static_cast<usize>(a)];
            result = add_keyform(rig, d, keyed);
            if (result < 0) result = deformer::param_used(rig, d.paramA) ? -2 : -1;
            break;
        }
        case kDeformerDeleteKey:
            rig.deformers[static_cast<usize>(a)].keyforms.erase(rig.deformers[static_cast<usize>(a)].keyforms.begin() + b);
            break;
        case kDeformerSetVisible:
            rig.deformers[static_cast<usize>(a)].visible = !(v(0) <= 0.5f);
            break;
        case kDeformerAddParam: {
            i32 slot = -1;
            for (usize p = 0; p < rig.params.size() && slot < 0; ++p) if (rig.params[p].name.empty()) slot = static_cast<i32>(p);
            if (slot < 0) { slot = static_cast<i32>(rig.params.size()); rig.params.emplace_back(); }
            DeformerParam& p = rig.params[static_cast<usize>(slot)];
            p = DeformerParam{};
            if (std::isfinite(v(0)) && std::isfinite(v(1)) && v(1) > v(0)) { p.min = v(0); p.max = v(1); }
            p.def = std::isfinite(v(2)) ? std::clamp(v(2), p.min, p.max) : std::clamp(0.0f, p.min, p.max);
            p.name = "P" + std::to_string(slot + 1);   // a UI troca pelo nome no idioma dela
            const u32 vp = deformer::value_param(static_cast<u32>(slot));
            remove_param_tracks(*l, *e, vp);
            e->params[vp].constant.v[0] = p.def;
            result = slot;
            break;
        }
        case kDeformerDeleteParam: {
            const u32 p = static_cast<u32>(a);
            for (DeformerNode& d : rig.deformers) {
                if (d.paramB == a) unlink_b(d, keyed);
                if (d.paramA == a) unlink_all(rig, d, keyed);
            }
            rig.pendulums.erase(std::remove_if(rig.pendulums.begin(), rig.pendulums.end(),
                                               [&](const DeformerPendulum& q) { return q.input == a || q.output == a; }),
                                rig.pendulums.end());
            rig.params[p] = DeformerParam{};
            rig.params[p].name.clear();
            remove_param_tracks(*l, *e, deformer::value_param(p));
            e->params[deformer::value_param(p)].constant.v[0] = 0.0f;
            while (!rig.params.empty() && rig.params.back().name.empty()) rig.params.pop_back();
            break;
        }
        case kDeformerSetParamValue: {
            const DeformerParam& p = rig.params[static_cast<usize>(a)];
            write_scalar(*l, *e, deformer::value_param(static_cast<u32>(a)),
                         std::clamp(v(0), std::min(p.min, p.max), std::max(p.min, p.max)), local, autoKey);
            break;
        }
        case kDeformerSetParamRange: {
            DeformerParam& p = rig.params[static_cast<usize>(a)];
            p.min = v(0);
            p.max = v(1);
            p.def = std::isfinite(v(2)) ? std::clamp(v(2), p.min, p.max) : std::clamp(p.def, p.min, p.max);
            f32& c0 = e->params[deformer::value_param(static_cast<u32>(a))].constant.v[0];
            c0 = std::clamp(c0, p.min, p.max);
            break;
        }
        case kDeformerToggleParamKey: {
            const u32 param = deformer::value_param(static_cast<u32>(a));
            Track* t = l->tracks.find(TrackProperty::EffectParam, e->id, param_track_key(param, 0));
            if (t && t->find_exact(local) != kInvalidIndex) {
                (void)t->remove(local);
                if (t->keys.empty()) remove_param_tracks(*l, *e, param);
                result = 0;
            } else {
                const f32 now = keyed[a];
                Track& tr = t ? *t : l->tracks.get_or_create(TrackProperty::EffectParam, e->id, param_track_key(param, 0));
                if (tr.keys.empty()) tr.staticValue = e->params[param].constant.v[0];
                (void)tr.set(local, now);
                e->params[param].constant.v[0] = now;
                result = 1;
            }
            break;
        }
        case kDeformerAddPendulum: {
            DeformerPendulum p;
            std::vector<i32> used;
            for (u32 q = 0; q < rig.params.size(); ++q) if (deformer::param_used(rig, static_cast<i32>(q))) used.push_back(static_cast<i32>(q));
            const i32 in = std::isfinite(v(0)) ? static_cast<i32>(std::lround(v(0))) : (used.size() > 0 ? used[0] : -1);
            const i32 out = std::isfinite(v(1)) ? static_cast<i32>(std::lround(v(1))) : (used.size() > 1 ? used[1] : -1);
            p.input = deformer::param_used(rig, in) ? in : -1;
            p.output = deformer::param_used(rig, out) && out != p.input ? out : -1;
            rig.pendulums.push_back(p);
            result = static_cast<i32>(rig.pendulums.size() - 1);
            break;
        }
        case kDeformerDeletePendulum:
            rig.pendulums.erase(rig.pendulums.begin() + a);
            break;
        case kDeformerSetPendulum: {
            DeformerPendulum& p = rig.pendulums[static_cast<usize>(a)];
            const f32 x = v(0);
            switch (b) {
                case 0: p.on = x > 0.5f; break;
                case 1: p.input = x < 0.0f ? -1 : static_cast<i32>(std::lround(x)); break;
                case 2: p.output = x < 0.0f ? -1 : static_cast<i32>(std::lround(x)); break;
                case 3: p.duration = std::clamp(x, 0.05f, 10.0f); break;
                case 4: p.reaction = std::clamp(x, 0.0f, 2.0f); break;
                case 5: p.damping = std::clamp(x, 0.0f, 1.0f); break;
                default: break;
            }
            break;
        }
        case kDeformerTemplate: {
            build_template(rig);
            for (u32 p = 0; p < rig.params.size(); ++p) {
                remove_param_tracks(*l, *e, deformer::value_param(p));
                e->params[deformer::value_param(p)].constant.v[0] = rig.params[p].def;
            }
            break;
        }
        default: break;
    }
    comp->touch();
    project_->mark_dirty();
    request_render();
    return result;
}

} // namespace aurea
