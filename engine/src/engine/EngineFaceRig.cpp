// =============================================================================
//  Aurea / engine / EngineFaceRig.cpp
//
//  API do RIG 2D DE ROSTO no palco (aurea/effects/FaceRig.hpp). Como o
//  Fantoche, a UI fala em FRAÇÃO da camada (u, v na caixa dela) e o motor
//  guarda as âncoras nos parâmetros ocultos do efeito. Pôr o efeito numa
//  imagem já acha os pontos (no mesmo passo de desfazer); "Detectar de novo"
//  refaz; "Ajustar pontos" arrasta cada alça (o gesto inteiro = um passo).
// =============================================================================
#include "aurea/Engine.hpp"

#include "aurea/character/CharacterScan.hpp"
#include "aurea/effects/EffectRegistry.hpp"
#include "aurea/effects/FaceRig.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <new>

namespace aurea {
namespace {

using namespace face_rig;

EffectInstance* face_rig_effect(Layer* l, u32 effectId) noexcept {
    if (!l) return nullptr;
    for (EffectInstance& e : l->effects)
        if (e.id == effectId && e.type == effect_type_id(kFaceRigKey) && e.params.size() >= kParamCount) return &e;
    return nullptr;
}

Vec2 get(const EffectInstance& e, u32 p) noexcept { return Vec2{e.params[p].constant.v[0], e.params[p].constant.v[1]}; }
void put(EffectInstance& e, u32 p, Vec2 v) noexcept {
    e.params[p].constant.v[0] = v.x;
    e.params[p].constant.v[1] = v.y;
}

Anchors read_anchors(const EffectInstance& e) noexcept {
    Anchors a;
    a.face = get(e, kFaceCenter);
    a.faceR = get(e, kFaceSize);
    a.eye[0] = get(e, kEyeLeft);
    a.eyeR[0] = get(e, kEyeLeftSize);
    a.eye[1] = get(e, kEyeRight);
    a.eyeR[1] = get(e, kEyeRightSize);
    a.mouth = get(e, kMouth);
    a.mouthR = get(e, kMouthSize);
    a.neck = get(e, kNeck);
    a.hairTop = get(e, kHairTop);
    limbs_from([&](u32 p) { return get(e, p); }, a.limb);
    return a;
}

void write_anchors(EffectInstance& e, const Anchors& a, f32 placed) noexcept {
    put(e, kFaceCenter, a.face);
    put(e, kFaceSize, a.faceR);
    put(e, kEyeLeft, a.eye[0]);
    put(e, kEyeLeftSize, a.eyeR[0]);
    put(e, kEyeRight, a.eye[1]);
    put(e, kEyeRightSize, a.eyeR[1]);
    put(e, kMouth, a.mouth);
    put(e, kMouthSize, a.mouthR);
    put(e, kNeck, a.neck);
    put(e, kHairTop, a.hairTop);
    limbs_to([&](u32 p, Vec2 v) { put(e, p, v); }, a.limb);
    e.params[kPlaced].constant.v[0] = placed;
}

/// Os pontos saem da rede de rosto (foto ou desenho); sem rosto, da busca por
/// contraste de sempre. 2 = olhos e boca, 1 = só olhos, 0 = proporções.
/// `careful` mede também o olho desenhado pixel a pixel (leva mais tempo).
u32 place_anchors(const ImagePixels& px, Anchors& a, bool careful) noexcept {
    // Olho de desenho simples (uma mancha sem branco): a busca por contraste acha
    // a borda exata; a rede diz se as duas manchas são mesmo os olhos.
    const auto refine = [&px](Anchors& net) {
        Anchors spot;
        if (auto_place(px.rgba.data(), px.width, px.height, spot) != 2) return;
        for (u32 e = 0; e < 2; ++e) {
            const Vec2 d = net.eye[e] - spot.eye[e];
            if (std::fabs(d.x) > 0.6f * spot.eyeR[e].x || std::fabs(d.y) > 0.6f * spot.eyeR[e].y) return;
        }
        for (u32 e = 0; e < 2; ++e) { net.eye[e] = spot.eye[e]; net.eyeR[e] = spot.eyeR[e]; }
    };
    try {
        character::Face face;
        PartLabels labels;
        if (careful && character::scan_character(px.rgba.data(), px.width, px.height, nullptr, labels, a, nullptr, nullptr)) {
            refine(a);
            return 2;
        }
        if (character::find_face(px.rgba.data(), px.width, px.height, nullptr, face)) {
            a = character::anchors_from_face(face, px.width, px.height);
            refine(a);
            return 2;
        }
    } catch (const std::bad_alloc&) {
    }
    return auto_place(px.rgba.data(), px.width, px.height, a);
}

/// Alças (fração): centros e cantos (centro + tamanho).
void handles_of(const Anchors& a, Vec2* h) noexcept {
    h[kHandleFace] = a.face;
    h[kHandleFaceEdge] = a.face + a.faceR;
    h[kHandleEyeLeft] = a.eye[0];
    h[kHandleEyeLeftEdge] = a.eye[0] + a.eyeR[0];
    h[kHandleEyeRight] = a.eye[1];
    h[kHandleEyeRightEdge] = a.eye[1] + a.eyeR[1];
    h[kHandleMouth] = a.mouth;
    h[kHandleMouthEdge] = a.mouth + a.mouthR;
    h[kHandleNeck] = a.neck;
    h[kHandleHairTop] = a.hairTop;
}

/// Uma alça arrastada para `p`: o centro leva o canto junto; o canto muda o tamanho.
void move_handle(Anchors& a, u32 handle, Vec2 p) noexcept {
    auto size = [](Vec2 c, Vec2 q, f32 minimum) {
        return Vec2{std::max(std::fabs(q.x - c.x), minimum), std::max(std::fabs(q.y - c.y), minimum)};
    };
    switch (handle) {
        case kHandleFace: a.face = p; break;
        case kHandleFaceEdge: a.faceR = size(a.face, p, 0.02f); break;
        case kHandleEyeLeft: a.eye[0] = p; break;
        case kHandleEyeLeftEdge: a.eyeR[0] = size(a.eye[0], p, 0.002f); break;
        case kHandleEyeRight: a.eye[1] = p; break;
        case kHandleEyeRightEdge: a.eyeR[1] = size(a.eye[1], p, 0.002f); break;
        case kHandleMouth: a.mouth = p; break;
        case kHandleMouthEdge: a.mouthR = size(a.mouth, p, 0.002f); break;
        case kHandleNeck: a.neck = p; break;
        case kHandleHairTop: a.hairTop = p; break;
        default: break;
    }
}

} // namespace

struct Engine::FaceRigSeedTask {
    Engine* engine = nullptr;
    u64 session = 0;
    CompositionId comp{};
    u64 layer = 0;
    u32 effect = 0;
    std::shared_ptr<const ImagePixels> pixels;
    Anchors initial;
    f32 initialPlaced = 0.0f;
};

namespace {
bool same_anchors(const Anchors& a, const Anchors& b) noexcept {
    // Só Vec2 e os ossos dos membros (POD): igual byte a byte = ninguém mexeu.
    return std::memcmp(&a, &b, sizeof(Anchors)) == 0;
}
} // namespace

void Engine::face_rig_seed_locked(const Layer& l, EffectInstance& e, CompositionId comp, u64 layerId) noexcept {
    if (e.type != effect_type_id(kFaceRigKey) || e.params.size() < kParamCount || l.kind != LayerKind::Image) return;
    const auto it = images_.find(l.source.pack());
    if (it == images_.end() || !it->second) return;
    const ImagePixels& px = *it->second;
    if (!px.width || !px.height) return;
    // A imagem vai junto (shared_ptr): o worker não toca no modelo até gravar.
    auto* task = new (std::nothrow) FaceRigSeedTask{this, projectSession_, comp, layerId, e.id, it->second,
                                                    read_anchors(e), e.params[kPlaced].constant.v[0]};
    if (!task) return;
    faceRigSeedsPending_.fetch_add(1, std::memory_order_acq_rel);
    if (!jobs_.submit(JobPriority::Background, &Engine::face_rig_seed_job, task)) {
        // Sem worker (motor parando): os pontos ficam nas proporções; "Detectar de novo" mede.
        faceRigSeedsPending_.fetch_sub(1, std::memory_order_acq_rel);
        delete task;
    }
}

void Engine::face_rig_seed_job(void* raw, JobContext&) {
    std::unique_ptr<FaceRigSeedTask> task(static_cast<FaceRigSeedTask*>(raw));
    Engine& self = *task->engine;
    struct Done {
        Engine& e;
        ~Done() { e.faceRigSeedsPending_.fetch_sub(1, std::memory_order_acq_rel); }
    } done{self};
    Anchors a;
    u32 quality = 0;
    try {
        const auto pixels = load_image_pixels(task->pixels);   // a foto pode voltar do arquivo
        if (!pixels || pixels->rgba.size() < static_cast<usize>(pixels->width) * pixels->height * 4) return;
        quality = place_anchors(*pixels, a, false);
    } catch (...) {
        return;
    }
    task->pixels.reset();   // a imagem pode sair do projeto antes da gravação
    std::lock_guard<std::mutex> lock(self.modelMutex_);
    if (!self.project_ || task->session != self.projectSession_) return;
    self.drain_commands_locked();
    Composition* comp = self.project_->timeline().composition(task->comp);
    Layer* l = comp ? comp->layer(LayerId::unpack(task->layer)) : nullptr;
    EffectInstance* e = face_rig_effect(l, task->effect);
    if (!e || l->locked) return;
    // Ajustado à mão ou "Detectar de novo" nesse meio tempo: vale o do usuário.
    if (e->params[kPlaced].constant.v[0] != task->initialPlaced || !same_anchors(read_anchors(*e), task->initial)) return;
    self.bump_model_revision_locked();
    write_anchors(*e, a, static_cast<f32>(quality));
    self.project_->mark_dirty();
    self.request_render();
}

u32 Engine::query_face_rig(u64 layerId, u32 effectId, f32* out, u32 capacity) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    const EffectInstance* e = face_rig_effect(l, effectId);
    if (!e) return 0;
    if (!out || capacity < kFaceRigQueryFloats) return kFaceRigQueryFloats;
    Vec2 h[kHandleCount];
    handles_of(read_anchors(*e), h);
    for (u32 i = 0; i < kHandleCount; ++i) { out[i * 2] = h[i].x; out[i * 2 + 1] = h[i].y; }
    f32 placed = e->params[kPlaced].constant.v[0];
    // Pontos ainda no padrão enquanto o worker mede: a UI diz "procurando", não "não achado".
    if (placed == 0.0f && faceRigSeedsPending_.load(std::memory_order_acquire) > 0) placed = kFaceRigSearching;
    out[kFaceRigHandles * 2] = placed;
    return kFaceRigQueryFloats;
}

i32 Engine::face_rig_auto_place(u64 layerId, u32 effectId) noexcept {
    // 18/12/2026 (vitals da 1.2.2): a medição (rede de rosto + olho pixel a pixel)
    // roda FORA da trava do modelo. Com ela dentro, a UI esperava segundos e o
    // Android dava ANR. 1) acha a imagem; 2) mede; 3) grava num passo de desfazer.
    std::shared_ptr<const ImagePixels> pixels;
    u64 session = 0;
    {
        std::lock_guard<std::mutex> lock(modelMutex_);
        drain_commands_locked();
        InlineEditScope inlineScope(*this, layerId);
        Composition* comp = project_ ? current_composition() : nullptr;
        Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
        const EffectInstance* e = face_rig_effect(l, effectId);
        if (!e || l->locked) return -1;
        if (l->kind == LayerKind::Image) {
            const auto it = images_.find(l->source.pack());
            if (it != images_.end() && it->second && it->second->width && it->second->height) pixels = it->second;
        }
        session = projectSession_;
    }
    Anchors a = proportional_anchors(0.2f, 0.12f, 0.8f, 0.78f);
    u32 quality = 0;
    pixels = load_image_pixels(pixels);   // pode vir do arquivo: fora da trava do modelo
    if (pixels && pixels->rgba.size() >= static_cast<usize>(pixels->width) * pixels->height * 4) {
        try {
            quality = place_anchors(*pixels, a, true);
        } catch (...) {
            a = proportional_anchors(0.2f, 0.12f, 0.8f, 0.78f);
            quality = 0;
        }
        pixels.reset();
    }
    std::lock_guard<std::mutex> lock(modelMutex_);
    if (!project_ || session != projectSession_) return -1;
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = current_composition();
    Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    EffectInstance* e = face_rig_effect(l, effectId);
    if (!e || l->locked) return -1;
    history_.before_mutation(*comp, project_->timeline().current(), "pontos do rosto");
    bump_model_revision_locked();
    write_anchors(*e, a, static_cast<f32>(quality));
    project_->mark_dirty();
    request_render();
    return static_cast<i32>(quality);
}

bool Engine::face_rig_move_handle(u64 layerId, u32 effectId, u32 handle, f32 u, f32 v, bool continuing) noexcept {
    if (handle >= kHandleCount || !std::isfinite(u) || !std::isfinite(v)) return false;
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    EffectInstance* e = face_rig_effect(l, effectId);
    if (!e || l->locked) return false;
    Anchors a = read_anchors(*e);
    move_handle(a, handle, Vec2{clampf(u, -1.0f, 2.0f), clampf(v, -1.0f, 2.0f)});
    if (!continuing) history_.before_mutation(*comp, project_->timeline().current(), "mover ponto do rosto");
    bump_model_revision_locked();
    write_anchors(*e, a, 3.0f);
    project_->mark_dirty();
    request_render();
    return true;
}

bool Engine::face_rig_set_handles(u64 layerId, u32 effectId, const f32* uv, u32 count) noexcept {
    if (!uv || count < kFaceRigHandles * 2) return false;
    for (u32 i = 0; i < kFaceRigHandles * 2; ++i)
        if (!std::isfinite(uv[i])) return false;
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    EffectInstance* e = face_rig_effect(l, effectId);
    if (!e || l->locked) return false;
    Anchors a = read_anchors(*e);
    // Centros primeiro: os cantos medem a partir deles.
    for (u32 pass = 0; pass < 2; ++pass)
        for (u32 i = 0; i < kHandleCount; ++i) {
            const bool edge = i == kHandleFaceEdge || i == kHandleEyeLeftEdge || i == kHandleEyeRightEdge || i == kHandleMouthEdge;
            if (edge == (pass == 0)) continue;
            move_handle(a, i, Vec2{clampf(uv[i * 2], -1.0f, 2.0f), clampf(uv[i * 2 + 1], -1.0f, 2.0f)});
        }
    history_.before_mutation(*comp, project_->timeline().current(), "pontos do rosto");
    bump_model_revision_locked();
    write_anchors(*e, a, 3.0f);
    project_->mark_dirty();
    request_render();
    return true;
}

} // namespace aurea
