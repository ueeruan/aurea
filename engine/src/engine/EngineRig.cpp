// =============================================================================
//  Aurea / engine / EngineRig.cpp
//
//  API do RIG 2D (timeline/Rig.hpp): montar o esqueleto sobre a imagem
//  (juntas em px da imagem; a UI fala em px da composição) e posar no
//  playhead (FK / IK, keyframe nas trilhas RigBone). Padrão de
//  mutação do motor: modelMutex_, history_.before_mutation, modelRevision_,
//  mark_dirty, request_render. `continuing` (arrasto) pula o passo novo.
// =============================================================================
#include "aurea/Engine.hpp"

#include "aurea/render/Renderer.hpp"
#include "aurea/timeline/Rig.hpp"

#include <algorithm>
#include <iterator>
#include <cmath>
#include <string>

namespace aurea {
namespace {

/// 20/12/2026 (Ossos): o esqueleto vale em imagem (deforma a pele), forma,
/// texto, grupo e nulo (só para prender camadas aos ossos).
bool rig_kind(LayerKind k) noexcept {
    return k == LayerKind::Image || k == LayerKind::Shape || k == LayerKind::Text || k == LayerKind::Composition
        || k == LayerKind::Null;
}

Layer* rig_layer(Composition* comp, u64 id) noexcept {
    Layer* l = comp ? comp->layer(LayerId::unpack(id)) : nullptr;
    return l && rig_kind(l->kind) ? l : nullptr;
}

/// Pose da camada no instante (ângulos, raízes e as afins de cada osso).
struct PoseNow {
    std::vector<f32> deg;
    std::vector<Vec2> move;
    std::vector<rig::Affine> bones;
};
PoseNow pose_now(const Layer& l, FrameIndex local) {
    PoseNow p;
    rig::sample_pose(l, static_cast<f64>(local.value), p.deg, p.move);
    rig::pose(l.rig, p.deg, p.move, p.bones);
    return p;
}

/// Trilha RigBone com chave (nulo sem chave nenhuma).
Track* keyed(Layer& l, u32 channel, u32 id) noexcept {
    Track* t = l.tracks.find(TrackProperty::RigBone, channel, id);
    return t && !t->keys.empty() ? t : nullptr;
}
const Track* keyed(const Layer& l, u32 channel, u32 id) noexcept {
    const Track* t = l.tracks.find(TrackProperty::RigBone, channel, id);
    return t && !t->keys.empty() ? t : nullptr;
}

bool is_root(const RigData& rig, const RigJoint& j) noexcept {
    return j.parent == kInvalidIndex || j.parent == j.id || rig::index_of(rig, j.parent) < 0;
}

/// Camadas da composição presas (Prender a um osso) a esta camada.
template <class F>
void for_each_attached(Composition& comp, LayerId owner, F&& f) {
    for (u32 k = 0; k < comp.order().size(); ++k) {
        const LayerId id = comp.order().at(k);
        Layer* c = comp.layer(id);
        if (c && c->parent == owner && c->parentBone >= 0) f(*c);
    }
}

/// Composição ← camada no plano (a afim 2D da matriz; camada 3D = aproximação).
struct Plane {
    f32 a = 1, b = 0, c = 0, d = 1, tx = 0, ty = 0;
    [[nodiscard]] Vec2 to_comp(Vec2 p) const noexcept { return Vec2{a * p.x + c * p.y + tx, b * p.x + d * p.y + ty}; }
    [[nodiscard]] bool to_layer(Vec2 q, Vec2& p) const noexcept {
        const f32 det = a * d - b * c;
        if (std::fabs(det) < 1e-12f) return false;
        const f32 x = q.x - tx, y = q.y - ty;
        p = Vec2{(d * x - c * y) / det, (-b * x + a * y) / det};
        return std::isfinite(p.x) && std::isfinite(p.y);
    }
};

Plane plane_of(const Composition& comp, const Layer& l, FrameIndex t) noexcept {
    const Mat4 m = layer_comp_matrix(comp, l, t);
    return Plane{m.col[0].x, m.col[0].y, m.col[1].x, m.col[1].y, m.col[3].x, m.col[3].y};
}

} // namespace

u32 Engine::query_rig(u64 layerId, bool bind, f32* out, u32 capacity) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    InlineEditScope inlineScope(*this, layerId);
    Composition* comp = project_ ? current_composition() : nullptr;
    const Layer* l = rig_layer(comp, layerId);
    if (!l) return 0;
    const u32 need = static_cast<u32>(l->rig.joints.size()) * kRigJointFloats;
    if (!out || capacity < need) return need;
    const FrameIndex t = editing_frame_locked();
    const FrameIndex local = l->local_time(t);
    const PoseNow now = pose_now(*l, local);
    std::vector<Vec2> pos;
    rig::posed_joints(l->rig, now.bones, pos);
    const Plane pl = plane_of(*comp, *l, t);
    for (u32 i = 0; i < l->rig.joints.size(); ++i) {
        const RigJoint& j = l->rig.joints[i];
        const Vec2 q = pl.to_comp(bind ? j.pos : pos[i]);
        // Raiz: a key do deslocamento; osso: a do ângulo.
        const Track* tr = is_root(l->rig, j) ? keyed(*l, rig::kRootX, j.id) : l->tracks.find(TrackProperty::RigBone, kInvalidIndex, j.id);
        f32* o = out + i * kRigJointFloats;
        o[0] = static_cast<f32>(j.id);
        o[1] = j.parent == kInvalidIndex || rig::index_of(l->rig, j.parent) < 0 ? -1.0f : static_cast<f32>(j.parent);
        o[2] = q.x;
        o[3] = q.y;
        o[4] = tr && tr->find_exact(local) != kInvalidIndex ? 1.0f : 0.0f;
    }
    return need;
}

i32 Engine::rig_add_joint(u64 layerId, i32 parentId, f32 compX, f32 compY) noexcept {
    return rig_add_joint(layerId, parentId, compX, compY, false);
}

i32 Engine::rig_add_joint(u64 layerId, i32 parentId, f32 compX, f32 compY, bool continuing) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = rig_layer(comp, layerId);
    if (!l || l->rig.joints.size() >= rig::kMaxJoints) return -1;
    const bool hasParent = parentId >= 0 && rig::index_of(l->rig, static_cast<u32>(parentId)) >= 0;
    if (parentId >= 0 && !hasParent) return -1;
    Vec2 p;
    if (!plane_of(*comp, *l, editing_frame_locked()).to_layer(Vec2{compX, compY}, p)) return -1;
    if (!continuing) history_.before_mutation(*comp, project_->timeline().current(), "junta do rig");
    bump_model_revision_locked();
    RigJoint j;
    j.id = l->rig.nextJointId++;
    j.parent = hasParent ? static_cast<u32>(parentId) : kInvalidIndex;
    j.pos = p;
    l->rig.joints.push_back(j);
    project_->mark_dirty();
    request_render();
    return static_cast<i32>(j.id);
}

bool Engine::rig_move_joint(u64 layerId, u32 jointId, f32 compX, f32 compY, bool continuing) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = rig_layer(comp, layerId);
    const i32 i = l ? rig::index_of(l->rig, jointId) : -1;
    if (i < 0) return false;
    Vec2 p;
    if (!plane_of(*comp, *l, editing_frame_locked()).to_layer(Vec2{compX, compY}, p)) return false;
    if (!continuing) history_.before_mutation(*comp, project_->timeline().current(), "mover junta");
    bump_model_revision_locked();
    l->rig.joints[static_cast<u32>(i)].pos = p;
    project_->mark_dirty();
    request_render();
    return true;
}

bool Engine::rig_remove_joint(u64 layerId, u32 jointId) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = rig_layer(comp, layerId);
    const i32 i = l ? rig::index_of(l->rig, jointId) : -1;
    if (i < 0) return false;
    history_.before_mutation(*comp, project_->timeline().current(), "apagar junta");
    bump_model_revision_locked();
    const u32 up = l->rig.joints[static_cast<u32>(i)].parent;
    const bool hadParent = !is_root(l->rig, l->rig.joints[static_cast<u32>(i)]);
    l->rig.joints.erase(l->rig.joints.begin() + i);
    for (RigJoint& j : l->rig.joints)
        if (j.parent == jointId) j.parent = up;
    l->tracks.remove_if([&](const Track& t) { return t.property == TrackProperty::RigBone && t.effectParamIndex == jointId; });
    // Camadas presas à junta apagada: passam ao osso de cima (ou à camada).
    for_each_attached(*comp, LayerId::unpack(layerId), [&](Layer& c) {
        if (c.parentBone == static_cast<i32>(jointId)) c.parentBone = hadParent ? static_cast<i32>(up) : -1;
    });
    project_->mark_dirty();
    request_render();
    return true;
}

bool Engine::rig_clear(u64 layerId) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = rig_layer(comp, layerId);
    if (!l || l->rig.joints.empty()) return false;
    history_.before_mutation(*comp, project_->timeline().current(), "tirar rig");
    bump_model_revision_locked();
    l->rig = RigData{};
    l->tracks.remove_if([](const Track& t) { return t.property == TrackProperty::RigBone; });
    for_each_attached(*comp, LayerId::unpack(layerId), [](Layer& c) { c.parentBone = -1; });
    project_->mark_dirty();
    request_render();
    return true;
}

u32 Engine::rig_auto_humanoid(u64 layerId) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = rig_layer(comp, layerId);
    if (!l) return 0;
    const auto it = images_.find(l->source.pack());
    if (it == images_.end() || !it->second || !it->second->width || !it->second->height) return 0;
    const auto loaded = load_image_pixels(it->second);
    if (!loaded) return 0;
    const ImagePixels& px = *loaded;
    // A caixa do que aparece (alfa > 16), amostrada em no máximo ~256×256;
    // foto sem transparência = a imagem inteira.
    const u32 w = px.width, h = px.height;
    f32 x0 = 0, y0 = 0, x1 = static_cast<f32>(w), y1 = static_cast<f32>(h);
    if (px.rgba.size() >= static_cast<usize>(w) * h * 4) {
        const u32 step = std::max(1u, std::max(w, h) / 256u);
        u32 minX = w, minY = h, maxX = 0, maxY = 0;
        for (u32 y = 0; y < h; y += step)
            for (u32 x = 0; x < w; x += step)
                if (px.rgba[(static_cast<usize>(y) * w + x) * 4 + 3] > 16) {
                    minX = std::min(minX, x); maxX = std::max(maxX, x);
                    minY = std::min(minY, y); maxY = std::max(maxY, y);
                }
        if (maxX > minX && maxY > minY) {
            x0 = static_cast<f32>(minX); y0 = static_cast<f32>(minY);
            x1 = static_cast<f32>(std::min(w, maxX + step)); y1 = static_cast<f32>(std::min(h, maxY + step));
        }
    }
    const f32 bw = x1 - x0, bh = y1 - y0;
    if (bw < 4.0f || bh < 4.0f) return 0;
    // Corpo inteiro (alto e estreito) ganha pernas; busto/meio corpo, não.
    const bool fullBody = bh / bw > 1.6f;
    struct T { f32 u, v; i32 parent; };
    // Índices: 0 quadril (raiz), 1 peito, 2 pescoço, 3 cabeça, 4-6 braço esq.,
    // 7-9 braço dir., 10-11 perna esq., 12-13 perna dir. (u, v em 0..1 da caixa).
    const T full[] = {
        {0.50f, 0.52f, -1}, {0.50f, 0.32f, 0}, {0.50f, 0.20f, 1}, {0.50f, 0.06f, 2},
        {0.36f, 0.23f, 1}, {0.28f, 0.37f, 4}, {0.24f, 0.51f, 5},
        {0.64f, 0.23f, 1}, {0.72f, 0.37f, 7}, {0.76f, 0.51f, 8},
        {0.43f, 0.74f, 0}, {0.42f, 0.95f, 10},
        {0.57f, 0.74f, 0}, {0.58f, 0.95f, 12},
    };
    const T bust[] = {
        {0.50f, 0.92f, -1}, {0.50f, 0.62f, 0}, {0.50f, 0.42f, 1}, {0.50f, 0.12f, 2},
        {0.30f, 0.55f, 1}, {0.20f, 0.75f, 4}, {0.18f, 0.95f, 5},
        {0.70f, 0.55f, 1}, {0.80f, 0.75f, 7}, {0.82f, 0.95f, 8},
    };
    const T* tpl = fullBody ? full : bust;
    const u32 n = fullBody ? static_cast<u32>(std::size(full)) : static_cast<u32>(std::size(bust));
    history_.before_mutation(*comp, project_->timeline().current(), "esqueleto automatico");
    bump_model_revision_locked();
    const f32 influence = l->rig.influence;
    l->rig = RigData{};
    l->rig.influence = influence;
    l->tracks.remove_if([](const Track& t) { return t.property == TrackProperty::RigBone; });
    for_each_attached(*comp, LayerId::unpack(layerId), [](Layer& c) { c.parentBone = -1; });
    for (u32 i = 0; i < n; ++i) {
        RigJoint j;
        j.id = l->rig.nextJointId++;
        j.parent = tpl[i].parent < 0 ? kInvalidIndex : static_cast<u32>(tpl[i].parent);
        j.pos = Vec2{x0 + tpl[i].u * bw, y0 + tpl[i].v * bh};
        l->rig.joints.push_back(j);
    }
    project_->mark_dirty();
    request_render();
    return n;
}

bool Engine::rig_pose_joint(u64 layerId, u32 jointId, f32 compX, f32 compY, bool continuing) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = rig_layer(comp, layerId);
    const i32 idx = l ? rig::index_of(l->rig, jointId) : -1;
    if (idx < 0) return false;
    const u32 i = static_cast<u32>(idx);
    const FrameIndex t = editing_frame_locked();
    if (!l->contains_time(t)) return false;
    Vec2 target;
    if (!plane_of(*comp, *l, t).to_layer(Vec2{compX, compY}, target)) return false;
    const FrameIndex local = l->local_time(t);
    const PoseNow now = pose_now(*l, local);
    // 20/12/2026: a RAIZ anda (o esqueleto inteiro vai junto), com key.
    if (is_root(l->rig, l->rig.joints[i])) {
        const RigJoint& j = l->rig.joints[i];
        const Vec2 m = target - j.pos;
        if (!std::isfinite(m.x) || !std::isfinite(m.y)) return false;
        if (!continuing) history_.before_mutation(*comp, project_->timeline().current(), "mover raiz");
        bump_model_revision_locked();
        l->tracks.get_or_create(TrackProperty::RigBone, rig::kRootX, j.id).set(local, m.x);
        l->tracks.get_or_create(TrackProperty::RigBone, rig::kRootY, j.id).set(local, m.y);
        project_->mark_dirty();
        request_render();
        return true;
    }
    std::array<rig::JointDelta, rig::kMaxJoints> changes{};
    const u32 count = rig::drag_deltas(l->rig, now.bones, i, target, changes);
    if (count == 0) return false;
    if (!continuing) history_.before_mutation(*comp, project_->timeline().current(), "posar rig");
    bump_model_revision_locked();
    for (u32 k = 0; k < count; ++k) {
        const rig::JointDelta& c = changes[k];
        Track& tr = l->tracks.get_or_create(TrackProperty::RigBone, kInvalidIndex, l->rig.joints[c.index].id);
        tr.set(local, now.deg[c.index] + c.degrees);
    }
    project_->mark_dirty();
    request_render();
    return true;
}

// --- 20/12/2026: criador de OSSOS ------------------------------------------

bool Engine::rig_move_joint_tree(u64 layerId, u32 jointId, f32 compX, f32 compY, bool continuing) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = rig_layer(comp, layerId);
    const i32 i = l ? rig::index_of(l->rig, jointId) : -1;
    if (i < 0) return false;
    Vec2 p;
    if (!plane_of(*comp, *l, editing_frame_locked()).to_layer(Vec2{compX, compY}, p)) return false;
    const RigJoint self = l->rig.joints[static_cast<u32>(i)];
    const Vec2 old = self.pos;
    std::vector<u32> tree;
    rig::subtree(l->rig, jointId, tree);
    // Junta com pai: giro (e esticão) do osso em volta do pai; as de baixo
    // giram junto e andam com a ponta. Raiz: tudo só anda.
    f32 c = 1.0f, s = 0.0f;
    Vec2 pivot = old;
    if (!is_root(l->rig, self)) {
        pivot = l->rig.joints[static_cast<u32>(rig::index_of(l->rig, self.parent))].pos;
        const Vec2 a = old - pivot, b = p - pivot;
        if (a.length() > 1e-4f && b.length() > 1e-4f) {
            const f32 ang = std::atan2(b.y, b.x) - std::atan2(a.y, a.x);
            c = std::cos(ang);
            s = std::sin(ang);
        }
    }
    if (!continuing) history_.before_mutation(*comp, project_->timeline().current(), "mover junta");
    bump_model_revision_locked();
    const Vec2 turnedTip{pivot.x + c * (old.x - pivot.x) - s * (old.y - pivot.y), pivot.y + s * (old.x - pivot.x) + c * (old.y - pivot.y)};
    const Vec2 stretch = p - turnedTip;
    for (u32 id : tree) {
        const i32 k = rig::index_of(l->rig, id);
        if (k < 0) continue;
        Vec2& q = l->rig.joints[static_cast<u32>(k)].pos;
        const Vec2 d = q - pivot;
        q = Vec2{pivot.x + c * d.x - s * d.y, pivot.y + s * d.x + c * d.y} + stretch;
    }
    project_->mark_dirty();
    request_render();
    return true;
}

u32 Engine::query_rig_bones(u64 layerId, f32* out, u32 capacity) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    InlineEditScope inlineScope(*this, layerId);
    Composition* comp = project_ ? current_composition() : nullptr;
    const Layer* l = rig_layer(comp, layerId);
    if (!l) return 0;
    const u32 n = static_cast<u32>(l->rig.joints.size());
    const u32 need = kRigBonesHeader + n * kRigBoneFloats;
    if (!out || capacity < need) return need;
    const FrameIndex local = l->local_time(editing_frame_locked());
    const PoseNow now = pose_now(*l, local);
    f32 w = 0.0f, h = 0.0f;
    puppet_layer_size(*l, w, h);
    for (u32 k = 0; k < kRigBonesHeader; ++k) out[k] = 0.0f;
    out[0] = 1.0f;
    out[1] = static_cast<f32>(n);
    out[2] = rig::influence_radius(l->rig, w, h);
    out[3] = l->rig.influence > 0.0f ? 0.0f : 1.0f;
    out[4] = l->kind == LayerKind::Image ? 1.0f : 0.0f;
    out[5] = w;
    out[6] = h;
    const LayerId owner = LayerId::unpack(layerId);
    for (u32 i = 0; i < n; ++i) {
        const RigJoint& j = l->rig.joints[i];
        f32* o = out + kRigBonesHeader + i * kRigBoneFloats;
        const bool root = is_root(l->rig, j);
        u32 depth = 0;
        for (u32 cur = i; depth <= rig::kMaxJoints; ++depth) {
            const RigJoint& q = l->rig.joints[cur];
            if (is_root(l->rig, q)) break;
            cur = static_cast<u32>(rig::index_of(l->rig, q.parent));
        }
        const Track* a = keyed(*l, kInvalidIndex, j.id);
        const Track* rx = keyed(*l, rig::kRootX, j.id);
        const Track* ry = keyed(*l, rig::kRootY, j.id);
        u32 attached = 0;
        for (u32 k = 0; k < comp->order().size(); ++k)
            if (const Layer* c = comp->layer(comp->order().at(k)); c && c->parent == owner && c->parentBone == static_cast<i32>(j.id)) ++attached;
        o[0] = static_cast<f32>(j.id);
        o[1] = root ? -1.0f : static_cast<f32>(j.parent);
        o[2] = static_cast<f32>(depth);
        o[3] = now.deg[i];
        o[4] = a && a->find_exact(local) != kInvalidIndex ? 1.0f : 0.0f;
        o[5] = a ? 1.0f : 0.0f;
        o[6] = now.move[i].x;
        o[7] = now.move[i].y;
        o[8] = (rx && rx->find_exact(local) != kInvalidIndex) || (ry && ry->find_exact(local) != kInvalidIndex) ? 1.0f : 0.0f;
        o[9] = rx || ry ? 1.0f : 0.0f;
        o[10] = static_cast<f32>(attached);
    }
    return need;
}

std::vector<std::string> Engine::rig_joint_names(u64 layerId) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    InlineEditScope inlineScope(*this, layerId);
    Composition* comp = project_ ? current_composition() : nullptr;
    const Layer* l = rig_layer(comp, layerId);
    std::vector<std::string> names;
    if (!l) return names;
    for (const RigJoint& j : l->rig.joints) names.push_back(j.name);
    return names;
}

bool Engine::rig_rename_joint(u64 layerId, u32 jointId, const std::string& name) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = rig_layer(comp, layerId);
    const i32 i = l ? rig::index_of(l->rig, jointId) : -1;
    if (i < 0 || l->locked) return false;
    std::string clean = name;
    // Sem quebra de linha nem espaço sobrando; 64 bytes no máximo, sem partir UTF-8.
    for (char& ch : clean) if (ch == '\n' || ch == '\r' || ch == '\t') ch = ' ';
    while (!clean.empty() && clean.back() == ' ') clean.pop_back();
    while (!clean.empty() && clean.front() == ' ') clean.erase(clean.begin());
    if (clean.size() > 64) {
        usize cut = 64;
        while (cut > 0 && (static_cast<unsigned char>(clean[cut]) & 0xC0u) == 0x80u) --cut;
        clean.resize(cut);
    }
    RigJoint& j = l->rig.joints[static_cast<u32>(i)];
    if (j.name == clean) return true;
    history_.before_mutation(*comp, project_->timeline().current(), "renomear osso");
    bump_model_revision_locked();
    j.name = std::move(clean);
    project_->mark_dirty();
    return true;
}

bool Engine::rig_set_joint_angle(u64 layerId, u32 jointId, f32 degrees, bool continuing) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = rig_layer(comp, layerId);
    const i32 i = l ? rig::index_of(l->rig, jointId) : -1;
    if (i < 0 || l->locked || !std::isfinite(degrees)) return false;
    RigJoint& j = l->rig.joints[static_cast<u32>(i)];
    if (is_root(l->rig, j)) return false;   // a raiz não tem osso: anda, não gira
    degrees = std::clamp(degrees, -3600.0f, 3600.0f);
    const FrameIndex t = editing_frame_locked();
    Track* tr = keyed(*l, kInvalidIndex, jointId);
    if (tr && !l->contains_time(t)) return false;
    if (!continuing) history_.before_mutation(*comp, project_->timeline().current(), "girar osso");
    bump_model_revision_locked();
    if (tr) tr->set(l->local_time(t), degrees);
    else j.angle = degrees;
    project_->mark_dirty();
    request_render();
    return true;
}

bool Engine::rig_set_root_move(u64 layerId, u32 jointId, f32 dx, f32 dy, bool continuing) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = rig_layer(comp, layerId);
    const i32 i = l ? rig::index_of(l->rig, jointId) : -1;
    if (i < 0 || l->locked || !std::isfinite(dx) || !std::isfinite(dy)) return false;
    RigJoint& j = l->rig.joints[static_cast<u32>(i)];
    if (!is_root(l->rig, j)) return false;
    dx = std::clamp(dx, -100000.0f, 100000.0f);
    dy = std::clamp(dy, -100000.0f, 100000.0f);
    const FrameIndex t = editing_frame_locked();
    const bool animated = keyed(*l, rig::kRootX, jointId) || keyed(*l, rig::kRootY, jointId);
    if (animated && !l->contains_time(t)) return false;
    if (!continuing) history_.before_mutation(*comp, project_->timeline().current(), "mover raiz");
    bump_model_revision_locked();
    if (animated) {
        const FrameIndex local = l->local_time(t);
        l->tracks.get_or_create(TrackProperty::RigBone, rig::kRootX, jointId).set(local, dx);
        l->tracks.get_or_create(TrackProperty::RigBone, rig::kRootY, jointId).set(local, dy);
    } else {
        j.move = Vec2{dx, dy};
    }
    project_->mark_dirty();
    request_render();
    return true;
}

bool Engine::rig_toggle_joint_key(u64 layerId, u32 jointId) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = rig_layer(comp, layerId);
    const i32 i = l ? rig::index_of(l->rig, jointId) : -1;
    const FrameIndex t = editing_frame_locked();
    if (i < 0 || l->locked || !l->contains_time(t)) return false;
    const FrameIndex local = l->local_time(t);
    const PoseNow now = pose_now(*l, local);
    const u32 ui = static_cast<u32>(i);
    RigJoint& j = l->rig.joints[ui];
    const bool root = is_root(l->rig, j);
    // Canais do ◆: o ângulo; na raiz, x e y juntos.
    const u32 channels[2] = {root ? rig::kRootX : kInvalidIndex, rig::kRootY};
    const u32 nch = root ? 2u : 1u;
    const f32 values[2] = {root ? now.move[ui].x : now.deg[ui], now.move[ui].y};
    bool here = false;
    for (u32 c = 0; c < nch; ++c) {
        const Track* tr = keyed(*l, channels[c], jointId);
        here = here || (tr && tr->find_exact(local) != kInvalidIndex);
    }
    history_.before_mutation(*comp, project_->timeline().current(), here ? "tirar key do osso" : "key do osso");
    bump_model_revision_locked();
    for (u32 c = 0; c < nch; ++c) {
        if (!here) {
            l->tracks.get_or_create(TrackProperty::RigBone, channels[c], jointId).set(local, values[c]);
            continue;
        }
        Track* tr = keyed(*l, channels[c], jointId);
        if (!tr) continue;
        (void)tr->remove(local);
        if (!tr->keys.empty()) continue;
        // A última key saiu: o valor de agora fica parado (nada pula).
        if (!root) j.angle = values[c];
        else (c == 0 ? j.move.x : j.move.y) = values[c];
        const u32 ch = channels[c];
        l->tracks.remove_if([&](const Track& x) {
            return x.property == TrackProperty::RigBone && x.effectIndex == ch && x.effectParamIndex == jointId;
        });
    }
    project_->mark_dirty();
    request_render();
    return true;
}

bool Engine::rig_set_influence(u64 layerId, f32 radius, bool continuing) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = rig_layer(comp, layerId);
    if (!l || l->locked || !std::isfinite(radius)) return false;
    radius = radius <= 0.0f ? 0.0f : std::clamp(radius, 1.0f, 16384.0f);
    if (l->rig.influence == radius) return true;
    if (!continuing) history_.before_mutation(*comp, project_->timeline().current(), "raio dos ossos");
    bump_model_revision_locked();
    l->rig.influence = radius;
    project_->mark_dirty();
    request_render();
    return true;
}

std::vector<u64> Engine::rig_attached_layers(u64 layerId, i32 jointId) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    InlineEditScope inlineScope(*this, layerId);
    Composition* comp = project_ ? current_composition() : nullptr;
    std::vector<u64> out;
    if (!comp) return out;
    const LayerId owner = LayerId::unpack(layerId);
    for (u32 k = 0; k < comp->order().size(); ++k) {
        const LayerId id = comp->order().at(k);
        const Layer* c = comp->layer(id);
        if (c && c->parent == owner && c->parentBone >= 0 && (jointId < 0 || c->parentBone == jointId)) out.push_back(id.pack());
    }
    return out;
}

void Engine::set_rig_setup_layer(u64 layerId) noexcept {
    renderer_.set_rig_setup_layer(layerId);
    request_render();
}

} // namespace aurea
