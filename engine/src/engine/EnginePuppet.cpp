// =============================================================================
//  Aurea / engine / EnginePuppet.cpp
//
//  API do FANTOCHE no palco (aurea/effects/Puppet.hpp). Como a Malha de
//  deformação, a UI fala em FRAÇÃO da camada (u, v em 0..1 da caixa dela) e
//  o motor guarda os pinos nos parâmetros ocultos do efeito: tocar = pino
//  novo (repouso = o ponto da imagem sob o dedo na malha já deformada),
//  arrastar = posição atual (keyframe no playhead se a trilha já anima ou com
//  autoKey; o gesto inteiro é um passo de desfazer), segurar = apagar.
// =============================================================================
#include "aurea/Engine.hpp"

#include "aurea/effects/EffectRegistry.hpp"
#include "aurea/effects/Puppet.hpp"
#include "aurea/ai/RotoService.hpp"
#include "aurea/render/Renderer.hpp"
#include "aurea/timeline/LayerWorld.hpp"
#include "AutoRigParts.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <string>

namespace aurea {
namespace {

EffectInstance* puppet_effect(Layer* l, u32 effectId) noexcept {
    if (!l) return nullptr;
    for (EffectInstance& e : l->effects)
        if (e.id == effectId && e.type == effect_type_id(puppet::kPuppetKey)) return &e;
    return nullptr;
}

/// Valor do parâmetro no instante local (constante ou trilha).
Vec2 pin_value(const Layer& l, const EffectInstance& e, u32 param, FrameIndex local) noexcept {
    if (param >= e.params.size()) return Vec2{0.5f, 0.5f};
    Vec2 v{e.params[param].constant.v[0], e.params[param].constant.v[1]};
    for (u32 c = 0; c < 2; ++c) {
        const Track* t = l.tracks.find(TrackProperty::EffectParam, e.id, param_track_key(param, c));
        if (t) (c == 0 ? v.x : v.y) = t->value_or(local, c == 0 ? v.x : v.y);
    }
    return v;
}

bool pin_on(const EffectInstance& e, u32 i) noexcept { return puppet::pin_enabled(e, i); }


/// Mundo 2D da camada (com os pais) para o balanço no palco: a mesma conta do
/// render (Renderer::host_world_2d).
struct StageWorld {
    const Composition* comp = nullptr;
    const Layer* layer = nullptr;
};
bool stage_world(void* user, f64 compTime, f32 m[6]) {
    const StageWorld& w = *static_cast<const StageWorld*>(user);
    if (!w.comp || !w.layer) return false;
    const Mat4 mat = world::world_2d_frac(*w.comp, *w.layer, compTime);
    m[0] = mat.col[0].x; m[1] = mat.col[0].y; m[2] = mat.col[1].x; m[3] = mat.col[1].y; m[4] = mat.col[3].x; m[5] = mat.col[3].y;
    return true;
}

puppet::RigInput rig_input(const Composition* comp, const Layer& l, const EffectInstance& e, f32 w, f32 h, StageWorld& world) {
    world.comp = comp;
    world.layer = &l;
    puppet::RigInput in;
    in.layer = &l;
    in.effect = &e;
    in.width = w;
    in.height = h;
    in.fps = comp && comp->fps() > 0.0 ? comp->fps() : 30.0;
    in.compOffset = static_cast<f64>(l.start.value - l.offset.value);
    in.world = comp ? &stage_world : nullptr;
    in.user = &world;
    return in;
}

/// Pinos ligados no instante (frações da camada), com o índice de cada um:
/// a posição animada mais os parâmetros do rig (sem o balanço — o pino fica
/// onde o dedo o pôs; a malha mostra o balanço).
std::vector<puppet::Pin> pins_at(const Layer& l, const EffectInstance& e, FrameIndex local, std::vector<u32>* index) {
    StageWorld world;
    const puppet::RigInput in = rig_input(nullptr, l, e, 1.0f, 1.0f, world);
    std::vector<puppet::Pin> pins;
    puppet::rig_pins(in, static_cast<f64>(local.value), false, pins, index);
    return pins;
}

/// Quanto os parâmetros do rig deslocam cada pino agora (fração).
void rig_delta(const Layer& l, const EffectInstance& e, FrameIndex local, Vec2 delta[puppet::kMaxPins],
               f32 angle[puppet::kMaxPins], i32 skipParam = -1) {
    f32 vals[puppet::kMaxRigParams];
    puppet::rig_values_at(l, e, static_cast<f64>(local.value), vals);
    if (skipParam >= 0 && skipParam < static_cast<i32>(puppet::kMaxRigParams)) vals[skipParam] = 0.0f;
    puppet::rig_offsets(e.puppetRig, vals, puppet::kMaxRigParams, delta, angle);
}

u32 pin_type_of(const EffectInstance& e, u32 i) noexcept {
    if (puppet::pin_shape(i) >= e.params.size()) return puppet::kPinPosition;
    const f32 t = e.params[puppet::pin_type(i)].constant.v[0];
    return std::isfinite(t) ? static_cast<u32>(std::clamp(std::lround(t), 0l, static_cast<long>(puppet::kPinTypeCount - 1))) : 0u;
}

/// Grava um parâmetro escalar no instante pela regra do arrasto: key se a
/// trilha já anima ou com `autoKey`; sempre também a constante.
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

/// Grava a posição do pino no instante: keyframe se a trilha já anima ou com
/// `autoKey`; sempre também a constante (o arrasto e o giro de pinos).
void write_pin_pos(Layer& l, EffectInstance& e, u32 pin, Vec2 uv, FrameIndex local, bool autoKey) {
    const u32 param = puppet::pin_pos(pin);
    const f32 value[2] = {uv.x, uv.y};
    for (u32 c = 0; c < 2; ++c) {
        Track* t = l.tracks.find(TrackProperty::EffectParam, e.id, param_track_key(param, c));
        if ((t && !t->keys.empty()) || autoKey) {
            Track& tr = t ? *t : l.tracks.get_or_create(TrackProperty::EffectParam, e.id, param_track_key(param, c));
            // A first drag after seeking must keep the pin's earlier pose.
            // One key at the destination alone samples that pose at every frame.
            if (tr.keys.empty()) {
                const f32 initial = e.params[param].constant.v[c];
                tr.staticValue = initial;
                const FrameIndex start = l.local_time(l.start);
                if (local.value > start.value) (void)tr.set(start, initial, Interpolation::Linear);
            }
            (void)tr.set(local, value[c]);
        }
        e.params[param].constant.v[c] = value[c];
    }
}

/// Linhas do contorno gravadas no efeito.
void outline_of(const EffectInstance& e, f32* rows) noexcept {
    for (u32 r = 0; r < puppet::kOutline; ++r) {
        const u32 p = puppet::kOutlineFirst + r;
        rows[r] = p < e.params.size() ? e.params[p].constant.v[0] : 0.0f;
    }
}

/// A malha do efeito (a mesma do render: contorno e densidade) e a deformada
/// no instante, em FRAÇÃO da camada (ARAP no tamanho real `w`×`h`), com o
/// rig inteiro — parâmetros e balanço — como no export.
void mesh_at(const Composition* comp, const Layer& l, const EffectInstance& e, FrameIndex local, f32 w, f32 h,
             puppet::Mesh& mesh, std::vector<Vec2>& def, std::vector<puppet::Pin>* pinsOut = nullptr) {
    f32 rows[puppet::kOutline];
    outline_of(e, rows);
    std::vector<u8> cells;
    const bool outlined = puppet::outline_cells(rows, cells);
    const i32 tris = e.params.size() > puppet::kTriangles ? static_cast<i32>(e.params[puppet::kTriangles].constant.v[0]) : 300;
    const f32 expansion = e.params.size() > puppet::kExpansion ? e.params[puppet::kExpansion].constant.v[0] : 3.0f;
    puppet::build_mesh(w, h, static_cast<u32>(std::max(20, tris)), expansion, mesh, outlined ? cells.data() : nullptr,
                       outlined ? puppet::kOutline : 0u, outlined ? puppet::kOutline : 0u);
    StageWorld world;
    const puppet::RigInput in = rig_input(comp, l, e, w, h, world);
    std::vector<puppet::Pin> pins;
    puppet::rig_pins(in, static_cast<f64>(local.value), true, pins);
    const f32 rigidity = e.params.size() > puppet::kRigidity
        ? puppet::param_at(l, e, puppet::kRigidity, 0, static_cast<f64>(local.value)) / 100.0f : 0.0f;
    puppet::deform(mesh, pins, rigidity, def);
    for (Vec2& v : mesh.rest) v = Vec2{v.x / w, v.y / h};
    for (Vec2& v : def) v = Vec2{v.x / w, v.y / h};
    if (pinsOut) {
        for (puppet::Pin& p : pins) { p.rest = Vec2{p.rest.x / w, p.rest.y / h}; p.pos = Vec2{p.pos.x / w, p.pos.y / h}; }
        *pinsOut = std::move(pins);
    }
}

/// Onde o ponto de repouso `rest` (fração) está na malha deformada.
Vec2 carry_point(const puppet::Mesh& mesh, const std::vector<Vec2>& def, Vec2 rest) noexcept {
    for (u32 t = 0; t * 3 + 2 < mesh.tris.size(); ++t) {
        const Vec2 a = mesh.rest[mesh.tris[t * 3]], b = mesh.rest[mesh.tris[t * 3 + 1]], c = mesh.rest[mesh.tris[t * 3 + 2]];
        const f32 d = (b.y - c.y) * (a.x - c.x) + (c.x - b.x) * (a.y - c.y);
        if (std::fabs(d) < 1e-12f) continue;
        const f32 u = ((b.y - c.y) * (rest.x - c.x) + (c.x - b.x) * (rest.y - c.y)) / d;
        const f32 v = ((c.y - a.y) * (rest.x - c.x) + (a.x - c.x) * (rest.y - c.y)) / d;
        const f32 k = 1.0f - u - v;
        if (u < -1e-4f || v < -1e-4f || k < -1e-4f) continue;
        const Vec2 A = def[mesh.tris[t * 3]], B = def[mesh.tris[t * 3 + 1]], C = def[mesh.tris[t * 3 + 2]];
        return Vec2{u * A.x + v * B.x + k * C.x, u * A.y + v * B.y + k * C.y};
    }
    return rest;
}

} // namespace

/// Tamanho natural da camada em px (o mesmo que o render dá ao efeito).
void Engine::puppet_layer_size(const Layer& l, f32& w, f32& h) const noexcept {
    w = h = 0.0f;
    const Asset* a = project_ ? project_->asset(l.source) : nullptr;
    if (l.kind == LayerKind::Image) {
        const auto it = images_.find(l.source.pack());
        if (it != images_.end() && it->second) { w = static_cast<f32>(it->second->width); h = static_cast<f32>(it->second->height); }
    } else if (l.kind == LayerKind::Video && a) {
        w = static_cast<f32>(a->video.width);
        h = static_cast<f32>(a->video.height);
    } else if (l.kind == LayerKind::Shape) {
        w = l.shape.bounds.w;
        h = l.shape.bounds.h;
    }
    if (!(w > 0.0f) || !(h > 0.0f)) {
        const Composition* comp = project_ ? current_composition() : nullptr;
        w = comp ? static_cast<f32>(comp->width()) : 1.0f;
        h = comp ? static_cast<f32>(comp->height()) : 1.0f;
    }
}

/// Contorno da camada AGORA ("auto masking"): o recorte do Rotobrush da
/// camada, se já calculado; senão o alfa da imagem. false = sem dado (vídeo
/// sem Rotobrush, texto...): a malha cobre a caixa inteira.
bool Engine::puppet_capture_outline(const Composition& comp, const Layer& l, FrameIndex local, f32* rows) noexcept {
    for (u32 r = 0; r < puppet::kOutline; ++r) rows[r] = 0.0f;
    const Asset* a = project_ ? project_->asset(l.source) : nullptr;
    for (const EffectInstance& inst : l.effects) {
        if (!inst.enabled || inst.type != effect_type_id(effect_keys::kRotobrush)) continue;
        i64 frame = 0;
        if (l.kind == LayerKind::Video && a) {
            const f64 fps = comp.fps() > 0.0 ? comp.fps() : 30.0;
            const f64 srcFps = a->video.fps > 0.0 ? a->video.fps : fps;
            const f64 src = l.source_frame(l.timeline_time(local));
            frame = std::isfinite(src) ? static_cast<i64>(std::max(0.0, std::floor(src / fps * srcFps + 1e-3))) : 0;
        }
        const auto matte = renderer_.roto_cached_matte(&comp, l, inst, frame, a);
        constexpr u32 k = ai::RotoService::kSize;
        if (matte && matte->size() >= static_cast<usize>(k) * k) {
            puppet::outline_rows(matte->data(), k, k, 0.5f, rows);
            return true;
        }
    }
    if (l.kind != LayerKind::Image) return false;
    const auto it = images_.find(l.source.pack());
    if (it == images_.end()) return false;
    const auto loaded = load_image_pixels(it->second);
    if (!loaded) return false;
    const ImagePixels& px = *loaded;
    if (!px.width || !px.height || px.rgba.size() < static_cast<usize>(px.width) * px.height * 4) return false;
    // Cobertura 96×96: o maior alfa de 4×4 amostras por célula.
    constexpr u32 n = 96, sub = 4;
    std::vector<f32> cov(n * n, 0.0f);
    for (u32 y = 0; y < n * sub; ++y) {
        const u32 sy = std::min(px.height - 1, static_cast<u32>((y + 0.5) * px.height / (n * sub)));
        for (u32 x = 0; x < n * sub; ++x) {
            const u32 sx = std::min(px.width - 1, static_cast<u32>((x + 0.5) * px.width / (n * sub)));
            const f32 al = px.rgba[(static_cast<usize>(sy) * px.width + sx) * 4 + 3] / 255.0f;
            f32& c = cov[(y / sub) * n + x / sub];
            c = std::max(c, al);
        }
    }
    puppet::outline_rows(cov.data(), n, n, 0.1f, rows);
    return true;
}

u32 Engine::query_puppet_mesh(u64 layerId, u32 effectId, f32* out, u32 capacity) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    const EffectInstance* e = puppet_effect(l, effectId);
    if (!e || e->params.size() < puppet::kParamCount) return 0;
    f32 w, h;
    puppet_layer_size(*l, w, h);
    puppet::Mesh mesh;
    std::vector<Vec2> def;
    mesh_at(comp, *l, *e, l->local_time(editing_frame_locked()), w, h, mesh, def);
    const u32 need = static_cast<u32>(mesh.tris.size()) * 2;
    if (!out || capacity < need) return need;
    for (usize i = 0; i < mesh.tris.size(); ++i) {
        out[i * 2] = def[mesh.tris[i]].x;
        out[i * 2 + 1] = def[mesh.tris[i]].y;
    }
    return need;
}

u32 Engine::query_puppet(u64 layerId, u32 effectId, f32* out, u32 capacity) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    const EffectInstance* e = puppet_effect(l, effectId);
    if (!e) return 0;
    u32 n = 0;
    for (u32 i = 0; i < puppet::kMaxPins; ++i) n += pin_on(*e, i) ? 1u : 0u;
    const u32 need = n * kPuppetPinFloats;
    if (!out || capacity < need) return need;
    const FrameIndex local = l->local_time(editing_frame_locked());
    std::vector<u32> index;
    const std::vector<puppet::Pin> pins = pins_at(*l, *e, local, &index);
    // Goma, dobra e sobreposição não prendem: aparecem onde a malha os leva.
    bool loose = false;
    for (const puppet::Pin& p : pins) loose |= p.type != puppet::kPinPosition;
    puppet::Mesh mesh;
    std::vector<Vec2> def;
    if (loose) {
        f32 w, h;
        puppet_layer_size(*l, w, h);
        mesh_at(comp, *l, *e, local, w, h, mesh, def);
    }
    u32 k = 0;
    for (usize j = 0; j < pins.size() && k < n; ++j) {
        const u32 i = index[j];
        const Vec2 p = pins[j].type == puppet::kPinPosition || !loose ? pins[j].pos : carry_point(mesh, def, pins[j].rest);
        const Track* tx = l->tracks.find(TrackProperty::EffectParam, e->id, param_track_key(puppet::pin_pos(i), 0));
        f32* o = out + k * kPuppetPinFloats;
        o[0] = static_cast<f32>(i);
        o[1] = p.x;
        o[2] = p.y;
        o[3] = tx && tx->find_exact(local) != kInvalidIndex ? 1.0f : 0.0f;
        ++k;
    }
    return need;
}

i32 Engine::puppet_add_pin(u64 layerId, u32 effectId, f32 u, f32 v) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    EffectInstance* e = puppet_effect(l, effectId);
    if (!e || !std::isfinite(u) || !std::isfinite(v) || e->params.size() < puppet::kParamCount) return -1;
    i32 slot = -1;
    for (u32 i = 0; i < puppet::kMaxPins && slot < 0; ++i) if (!pin_on(*e, i)) slot = static_cast<i32>(i);
    if (slot < 0) return -1;
    const FrameIndex local = l->local_time(editing_frame_locked());
    // O repouso é o ponto da IMAGEM sob o dedo: com a camada já deformada,
    // a malha atual leva o toque de volta (malha em fração — as baricêntricas
    // não dependem da escala de cada eixo).
    Vec2 rest{u, v};
    const bool first = pins_at(*l, *e, local, nullptr).empty();
    if (!first) {
        f32 w, h;
        puppet_layer_size(*l, w, h);
        puppet::Mesh mesh;
        std::vector<Vec2> def;
        mesh_at(comp, *l, *e, local, w, h, mesh, def);
        (void)puppet::rest_point(mesh, def, Vec2{u, v}, rest);
    }
    // Primeiro pino: o contorno da camada neste instante vira a malha (AE).
    f32 rows[puppet::kOutline];
    const bool outlined = first && puppet_capture_outline(*comp, *l, local, rows);
    history_.before_mutation(*comp, project_->timeline().current(), "pino do fantoche");
    bump_model_revision_locked();
    if (first) {
        for (u32 r = 0; r < puppet::kOutline; ++r) e->params[puppet::kOutlineFirst + r].constant.v[0] = outlined ? rows[r] : 0.0f;
    }
    const u32 i = static_cast<u32>(slot);
    e->params[puppet::pin_on(i)].constant.v[0] = 1.0f;
    ParamValue& r = e->params[puppet::pin_rest(i)].constant;
    r.v[0] = rest.x; r.v[1] = rest.y;
    ParamValue& p = e->params[puppet::pin_pos(i)].constant;
    p.v[0] = u; p.v[1] = v;
    // Os parâmetros do rig já deslocam este lugar? O pino nasce sob o dedo.
    {
        Vec2 delta[puppet::kMaxPins];
        f32 angle[puppet::kMaxPins];
        rig_delta(*l, *e, local, delta, angle);
        p.v[0] = u - delta[i].x;
        p.v[1] = v - delta[i].y;
    }
    if (puppet::pin_shape(i) < e->params.size()) {
        e->params[puppet::pin_type(i)].constant.v[0] = static_cast<f32>(puppet::kPinPosition);
        e->params[puppet::pin_angle(i)].constant.v[0] = 0.0f;
        ParamValue& shape = e->params[puppet::pin_shape(i)].constant;
        shape.v[0] = 50.0f;
        shape.v[1] = puppet::kDefaultPinRadius;
    }
    // Pino novo numa camada já animada: a trilha dele começa onde foi posto.
    l->tracks.remove_if([&](const Track& t) {
        return t.property == TrackProperty::EffectParam && t.effectIndex == e->id
            && (t.effectParamIndex == param_track_key(puppet::pin_pos(i), 0) || t.effectParamIndex == param_track_key(puppet::pin_pos(i), 1)
                || (puppet::pin_shape(i) < e->params.size() && t.effectParamIndex == param_track_key(puppet::pin_angle(i), 0)));
    });
    project_->mark_dirty();
    request_render();
    return slot;
}

i32 Engine::puppet_auto_rig_image(u64 layerId, u32 effectId, const f32* pose, u32 count) noexcept {
    if (!pose || count != 2 + 33 * 4) return -1;
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* layer = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    EffectInstance* effect = puppet_effect(layer, effectId);
    if (!effect || !layer || layer->locked || layer->kind != LayerKind::Image
        || layer->duration().value < 2 || effect->params.size() < puppet::kParamCount) return -1;
    for (u32 slot = 0; slot < puppet::kMaxPins; ++slot)
        if (pin_on(*effect, slot)) return -2;

    const auto source = images_.find(layer->source.pack());
    if (source == images_.end()) return -1;
    const auto loaded = load_image_pixels(source->second);
    if (!loaded) return -1;
    const auto& image = *loaded;
    if (image.width == 0 || image.height == 0
        || image.rgba.size() / 4 < static_cast<usize>(image.width) * image.height) return -1;
    const f32 w = static_cast<f32>(image.width), h = static_cast<f32>(image.height);
    enum Joint : u32 { Pelvis, Head, LeftShoulder, RightShoulder, LeftElbow, RightElbow,
        LeftWrist, RightWrist, LeftHip, RightHip, LeftKnee, RightKnee, LeftAnkle, RightAnkle, Chest, JointCount };
    static_assert(JointCount <= puppet::kMaxPins);
    constexpr std::array<u32, JointCount> detector = {0, 0, 11, 12, 13, 14, 15, 16, 23, 24, 25, 26, 27, 28, 0};
    std::array<Vec2, JointCount> rest{};
    std::array<bool, JointCount> detected{};
    for (u32 joint = Head; joint < Chest; ++joint) {
        const f32* point = pose + 2 + detector[joint] * 4;
        if (!std::isfinite(point[0]) || !std::isfinite(point[1]) || !std::isfinite(point[3])
            || point[3] < 0.45f || point[0] < 0 || point[0] >= 1 || point[1] < 0 || point[1] >= 1) continue;
        const u32 x = std::min(image.width - 1, static_cast<u32>(point[0] * w));
        const u32 y = std::min(image.height - 1, static_cast<u32>(point[1] * h));
        if (image.rgba[(static_cast<usize>(y) * image.width + x) * 4 + 3] < 26) continue;
        rest[joint] = {point[0] * w, point[1] * h};
        detected[joint] = true;
    }
    const bool shoulders = detected[LeftShoulder] && detected[RightShoulder];
    const bool hips = detected[LeftHip] && detected[RightHip];
    const bool wholeTorso = shoulders && hips;
    const bool leftArm = detected[LeftShoulder] && detected[LeftElbow];
    const bool rightArm = detected[RightShoulder] && detected[RightElbow];
    // Crops can omit the hips or hide a shoulder. Require a visible head plus
    // a shoulder and elbow, or the two shoulders and a visible head or arm.
    if (!wholeTorso && !(shoulders ? detected[Head] || leftArm || rightArm
                                 : detected[Head] && (leftArm || rightArm))) return -1;
    rest[Chest] = shoulders ? (rest[LeftShoulder] + rest[RightShoulder]) * .5f
                            : rest[leftArm ? LeftShoulder : RightShoulder];
    detected[Chest] = shoulders;
    if (wholeTorso) {
        rest[Pelvis] = (rest[LeftHip] + rest[RightHip]) * .5f;
        detected[Pelvis] = true;
    } else {
        // No lower-body chain without an observed pelvis to anchor it.
        for (Joint joint : {LeftHip, RightHip, LeftKnee, RightKnee, LeftAnkle, RightAnkle}) detected[joint] = false;
    }
    const Vec2 pivot = rest[wholeTorso ? Pelvis : Chest];
    const f32 torso = wholeTorso ? (rest[Chest] - pivot).length()
        : shoulders ? (rest[LeftShoulder] - rest[RightShoulder]).length()
                    : (rest[Head] - rest[Chest]).length();
    if (!std::isfinite(torso) || torso < 5.0f) return -1;
    detected[LeftElbow] = leftArm;
    detected[RightElbow] = rightArm;
    detected[LeftWrist] = detected[LeftWrist] && detected[LeftElbow];
    detected[RightWrist] = detected[RightWrist] && detected[RightElbow];
    detected[LeftAnkle] = detected[LeftAnkle] && detected[LeftKnee];
    detected[RightAnkle] = detected[RightAnkle] && detected[RightKnee];

    const FrameIndex start = layer->local_time(layer->start);
    const i64 length = layer->duration().value - 1;
    const f64 fps = std::isfinite(comp->fps()) ? std::clamp(comp->fps(), 1.0, 240.0) : 30.0;
    const i64 period = std::max<i64>(8, static_cast<i64>(std::llround(fps * 2.4)));
    const i64 step = std::max<i64>(1, period / 16);
    // Keep key density bounded on long stills. After the final key the idle holds.
    const i64 animationLength = std::min(length, period * 32);
    auto rotate = [](Vec2 delta, f32 angle) {
        const f32 c = std::cos(angle), s = std::sin(angle);
        return Vec2{c * delta.x - s * delta.y, s * delta.x + c * delta.y};
    };
    f32 outline[puppet::kOutline];
    if (!puppet_capture_outline(*comp, *layer, start, outline)) return -1;
    history_.before_mutation(*comp, project_->timeline().current(), "AutoRig 2D");
    for (u32 row = 0; row < puppet::kOutline; ++row)
        effect->params[puppet::kOutlineFirst + row].constant.v[0] = outline[row];

    auto normalized = [w, h](Vec2 p) { return Vec2{p.x / w, p.y / h}; };
    i32 pins = 0;
    for (u32 joint = 0; joint < JointCount; ++joint) {
        if (!detected[joint]) continue;
        const auto p = normalized(rest[joint]);
        effect->params[puppet::pin_on(joint)].constant.v[0] = 1.0f;
        auto& bind = effect->params[puppet::pin_rest(joint)].constant;
        bind.v[0] = p.x;
        bind.v[1] = p.y;
        write_pin_pos(*layer, *effect, joint, p, start, true);
        ++pins;
    }

    for (i64 frame = step; ; frame = std::min(animationLength, frame + step)) {
        frame = std::min(animationLength, frame);
        const f32 phase = static_cast<f32>((frame % period) * 2.0 * kPi / period);
        const f32 wave = std::sin(phase), breath = 0.5f - 0.5f * std::cos(phase);
        const Vec2 rootShift{.025f * torso * wave, .012f * torso * breath};
        const Vec2 upperShift{rootShift.x, rootShift.y - .018f * torso * breath};
        const f32 sway = .045f * wave;
        auto now = rest;
        auto upper = [&](Joint j) { return pivot + upperShift + rotate(rest[j] - pivot, sway); };
        now[Pelvis] = rest[Pelvis] + rootShift;
        for (Joint j : {Head, Chest, LeftShoulder, RightShoulder}) now[j] = upper(j);
        if (detected[Head]) {
            now[Head] = now[Chest] + rotate(rest[Head] - rest[Chest], sway * .35f);
        }
        auto arm = [&](Joint shoulder, Joint elbow, Joint wrist, f32 direction) {
            if (!detected[elbow]) return;
            const f32 swing = direction * .055f * wave;
            now[elbow] = now[shoulder] + rotate(rest[elbow] - rest[shoulder], sway + swing);
            if (detected[wrist]) now[wrist] = now[elbow] + rotate(rest[wrist] - rest[elbow], sway + swing * 1.4f);
        };
        arm(LeftShoulder, LeftElbow, LeftWrist, 1);
        arm(RightShoulder, RightElbow, RightWrist, -1);
        auto leg = [&](Joint hip, Joint knee, Joint ankle) {
            now[hip] = rest[hip] + rootShift;
            if (!detected[knee]) return;
            now[knee] = rest[knee] + rootShift * .45f;
            if (!detected[ankle]) return;
            const Vec2 toAnkle = rest[ankle] - now[hip];
            const f32 span = toAnkle.length();
            const f32 upperLength = (rest[knee] - rest[hip]).length();
            const f32 lowerLength = (rest[ankle] - rest[knee]).length();
            if (span < 1.0f || upperLength < 1.0f || lowerLength < 1.0f) return;
            const Vec2 along = toAnkle / span, across{-along.y, along.x};
            const f32 reach = std::clamp(span, std::abs(upperLength - lowerLength), upperLength + lowerLength);
            const f32 distance = (upperLength * upperLength - lowerLength * lowerLength + reach * reach) / (2.0f * reach);
            const f32 bend = std::sqrt(std::max(0.0f, upperLength * upperLength - distance * distance));
            const Vec2 original = rest[knee] - rest[hip];
            const f32 side = original.x * across.x + original.y * across.y >= 0 ? 1.0f : -1.0f;
            now[knee] = now[hip] + along * distance + across * (bend * side);
        };
        leg(LeftHip, LeftKnee, LeftAnkle);
        leg(RightHip, RightKnee, RightAnkle);
        for (u32 joint = 0; joint < JointCount; ++joint) {
            if (detected[joint]) write_pin_pos(*layer, *effect, joint, normalized(now[joint]), FrameIndex{start.value + frame}, true);
        }
        if (frame == animationLength) break;
    }
    bump_model_revision_locked();
    comp->touch();
    project_->mark_dirty();
    request_render();
    return pins;
}

i32 Engine::puppet_auto_rig_parts(u64 layerId, u32 effectId, const f32* pose, u32 count) noexcept {
    if (!pose || count != 2 + 33 * 4) return -1;
    const LayerId sourceId = LayerId::unpack(layerId);
    std::shared_ptr<const ImagePixels> image;
    CompositionId parent{};
    u64 session = 0;
    auto compatible = [&](const Layer* layer) {
        return layer && !layer->locked && layer->kind == LayerKind::Image && !layer->threeD &&
               layer->visible && layer->duration().value >= 2 && layer->effects.size() == 1 &&
               layer->effects.front().id == effectId && layer->effects.front().enabled &&
               layer->effects.front().type == effect_type_id(puppet::kPuppetKey) &&
               layer->effects.front().params.size() >= puppet::kParamCount && layer->masks.empty() &&
               !layer->matteSource.valid() && layer->blendMode == BlendMode::Normal &&
               !layer->adjustment;
    };
    {
        std::lock_guard<std::mutex> lock(modelMutex_);
        drain_commands_locked();
        InlineEditScope inlineScope(*this, layerId);
        const auto* comp = project_ ? current_composition() : nullptr;
        const auto* layer = comp ? comp->layer(sourceId) : nullptr;
        if (!compatible(layer)) return -3;
        for (u32 i = 0; i < puppet::kMaxPins; ++i) if (pin_on(layer->effects.front(), i)) return -2;
        const auto it = images_.find(layer->source.pack());
        if (it == images_.end() || !it->second) return -1;
        image = it->second;
        parent = project_->timeline().current();
        session = projectSession_;
    }
    const u32 w = image->width, h = image->height;
    const auto loaded = load_image_pixels(image);   // `image` segue o cabeçalho: identidade conferida abaixo
    if (!w || !h || !loaded || loaded->rgba.size() / 4 < static_cast<usize>(w) * h) return -1;
    const auto cuts = autorig::cut(loaded->rgba.data(), w, h, pose);
    if (cuts.empty()) return -1;
    usize masks = 0;
    for (const auto& cut : cuts) masks += cut.contours.size();
    if (masks > kMaxMaskCount || std::any_of(cuts.begin(), cuts.end(), [](const autorig::Cut& cut) {
        return std::any_of(cut.contours.begin(), cut.contours.end(), [](const autorig::Contour& c) {
            return c.points.size() > 4096;
        });
    })) return -3;

    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ && projectSession_ == session && project_->timeline().current() == parent
        ? current_composition() : nullptr;
    Layer* layer = comp ? comp->layer(sourceId) : nullptr;
    if (!compatible(layer) || comp->layers().count() + cuts.size() > kMaxLayerCount) return -3;
    const auto found = images_.find(layer->source.pack());
    if (found == images_.end() || found->second != image) return -1;
    for (u32 i = 0; i < puppet::kMaxPins; ++i) if (pin_on(layer->effects.front(), i)) return -2;
    // An image used as another layer's matte has to remain whole.
    bool usedAsMatte = false;
    comp->layers().for_each([&](LayerId, const Layer& sibling) { usedAsMatte |= sibling.matteSource == sourceId; });
    if (usedAsMatte) return -3;

    using autorig::Part;
    constexpr std::array names{"Tronco e base", "Rosto", "Cabelo", "Mão esquerda", "Mão direita",
                               "Braço esquerdo", "Braço direito", "Perna esquerda", "Perna direita",
                               "Pálpebra esquerda", "Pálpebra direita"};
    const std::string name = layer->name;
    const FrameIndex timelineStart = layer->start;
    const i64 length = layer->duration().value - 1;
    const f64 fps = std::clamp(comp->fps(), 1.0, 240.0);
    const i64 period = std::max<i64>(8, std::llround(fps * 2.6));
    const i64 step = std::max<i64>(1, period / 14);
    const i64 end = std::min(length, period * 32);
    const Vec2 imageSize{static_cast<f32>(w), static_cast<f32>(h)};
    const f32 unit = std::min(imageSize.x, imageSize.y);
    const auto normalize = [&](Vec2 p) { return Vec2{p.x / imageSize.x, p.y / imageSize.y}; };
    f32 outline[puppet::kOutline]{};
    const bool hasOutline = puppet_capture_outline(*comp, *layer, layer->local_time(layer->start), outline);
    auto addMask = [&](Layer& part, const autorig::Contour& contour, bool inverse) {
        Mask mask;
        mask.id = part.alloc_mask_id();
        mask.name = part.name;
        mask.operation = contour.hole != inverse ? MaskOperation::Subtract : MaskOperation::Add;
        // A narrow underlap keeps a moving cut from opening a transparent
        // seam across an otherwise connected illustration.
        if (inverse && !contour.hole) mask.expansion = -std::clamp(unit * .006f, 1.5f, 7.f);
        for (Vec2 p : contour.points) mask.points.push_back({p, {}, {}});
        part.masks.push_back(std::move(mask));
    };
    auto rig = [&](Layer& part, Part kind, Vec2 pivot, Vec2 tip) {
        EffectInstance& effect = part.effects.front();
        const FrameIndex first = part.local_time(part.start);
        // Keep enough of the source-coordinate mesh to carry all mask edges.
        // The image cutout is applied before the Puppet effect in the render graph.
        if (hasOutline) {
            for (u32 row = 0; row < puppet::kOutline; ++row)
                effect.params[puppet::kOutlineFirst + row].constant.v[0] = outline[row];
        }
        if ((tip - pivot).length() < 4) tip = pivot + Vec2{unit * .05f, 0};
        const Vec2 delta = tip - pivot;
        const std::array rest{pivot, tip, pivot + delta * .56f + Vec2{-delta.y, delta.x} * .27f};
        for (u32 pin = 0; pin < rest.size(); ++pin) {
            const Vec2 uv = normalize(rest[pin]);
            effect.params[puppet::pin_on(pin)].constant.v[0] = 1;
            auto& bind = effect.params[puppet::pin_rest(pin)].constant;
            bind.v[0] = uv.x;
            bind.v[1] = uv.y;
        }
        for (i64 frame = 0; ; frame = std::min(end, frame + step)) {
            const f32 phase = static_cast<f32>((frame % period) * 6.283185307 / period);
            const f32 sway = std::sin(phase), breath = .5f - .5f * std::cos(phase);
            const Vec2 root{unit * .004f * sway, -unit * .006f * breath};
            f32 angle = .012f * sway;
            if (kind == Part::Face || autorig::is_lid(kind)) angle += .024f * sway;
            if (kind == Part::Hair) angle += .045f * (.8f * sway - .24f * std::sin(phase * 2));
            if (kind == Part::LeftHand || kind == Part::RightHand)
                angle += .081f * sway * (kind == Part::LeftHand ? 1 : -1);
            if (kind == Part::LeftArm || kind == Part::RightArm)
                angle += .046f * sway * (kind == Part::LeftArm ? 1 : -1);
            if (kind == Part::LeftLeg || kind == Part::RightLeg)
                angle += .021f * sway * (kind == Part::LeftLeg ? -1 : 1);
            for (u32 pin = 0; pin < rest.size(); ++pin) {
                f32 bend = angle;
                if (kind == Part::Hair && pin > 0)
                    bend += .017f * (pin == 1 ? sway : std::sin(phase * 2));
                if ((kind == Part::LeftHand || kind == Part::RightHand) && pin == 1)
                    bend += .019f * std::sin(phase * 2);
                const f32 c = std::cos(bend), s = std::sin(bend);
                const Vec2 d = rest[pin] - pivot;
                const Vec2 position = pivot + root + Vec2{c * d.x - s * d.y, s * d.x + c * d.y};
                write_pin_pos(part, effect, pin, normalize(position), FrameIndex{first.value + frame}, true);
            }
            if (frame == end) break;
        }
    };
    auto blink = [&](Layer& part, const autorig::Cut& cut) {
        const Vec2 down = cut.down, across{down.y, -down.x};
        const f32 extent = 2 * std::max(imageSize.x, imageSize.y);
        f32 top = extent, bottom = -extent;
        for (const auto& contour : cut.contours) for (const Vec2 p : contour.points) {
            const f32 height = p.x * down.x + p.y * down.y;
            top = std::min(top, height);
            bottom = std::max(bottom, height);
        }
        top -= 1;
        bottom += 1;
        Mask clip;
        clip.id = part.alloc_mask_id();
        clip.name = part.name;
        clip.operation = MaskOperation::Intersect;
        const auto points = [&](f32 closure) {
            const f32 edge = top + (bottom - top) * closure;
            return std::vector<MaskPoint>{
                {across * -extent - down * extent, {}, {}}, {across * extent - down * extent, {}, {}},
                {across * extent + down * edge, {}, {}}, {across * -extent + down * edge, {}, {}},
            };
        };
        clip.points = points(0);
        const i64 first = part.local_time(part.start).value;
        const auto key = [&](i64 frame, f32 closure) {
            if (frame > end) return;
            MaskPathKey k;
            k.frame = first + frame;
            k.points = points(closure);
            clip.pathKeys.push_back(std::move(k));
        };
        key(0, 0);
        const i64 closing = std::max<i64>(1, std::llround(fps * .077));
        const i64 opening = std::max<i64>(1, std::llround(fps * .114));
        for (i64 start = std::llround(period * .43); start + closing + opening + 1 <= end; start += period) {
            key(start, 0);
            key(start + closing, 1);
            key(start + closing + 1, 1);
            key(start + closing + opening + 1, 0);
        }
        part.masks.push_back(std::move(clip));
    };

    // Reuse the original layer for the base so existing layer references and
    // transform keyframes keep the same ID. Copies share the image asset.
    history_.before_mutation(*comp, parent, "AutoRig 2D · camadas");
    std::vector<LayerId> made;
    made.reserve(cuts.size());
    const i32 z = comp->z_index_of(sourceId);
    for (const auto& cut : cuts) {
        const LayerId id = comp->duplicate_layer(sourceId, timelineStart);
        auto* part = comp->layer(id);
        if (!part) {
            for (const auto created : made) comp->remove_layer(created);
            return -3;
        }
        part->name = name + " · " + names[static_cast<usize>(cut.part)];
        part->magneticTrack = false;
        for (const auto& contour : cut.contours) addMask(*part, contour, false);
        if (autorig::is_lid(cut.part)) {
            part->kind = LayerKind::Shape;
            part->source = {};
            part->shape = {};
            part->shape.bounds = {0, 0, imageSize.x, imageSize.y};
            part->shape.fillColor = cut.fill;
            for (auto& mask : part->masks) if (mask.operation == MaskOperation::Add) mask.expansion = .5f;
            blink(*part, cut);
        }
        rig(*part, cut.part, cut.pivot, cut.tip);
        made.push_back(id);
    }
    for (usize i = 0; i < made.size(); ++i) comp->reorder_layer(made[i], static_cast<u32>(z + 1 + i));
    layer = comp->layer(sourceId);
    layer->name = name + " · " + names[0];
    for (const auto& cut : cuts)
        if (!autorig::is_lid(cut.part))
            for (const auto& contour : cut.contours) if (!contour.hole) addMask(*layer, contour, true);
    for (const auto& cut : cuts)
        if (!autorig::is_lid(cut.part))
            for (const auto& contour : cut.contours) if (contour.hole) addMask(*layer, contour, true);
    rig(*layer, Part::Body, {imageSize.x * .48f, imageSize.y * .74f},
        {imageSize.x * .45f, imageSize.y * .32f});
    bump_model_revision_locked();
    comp->touch();
    project_->mark_dirty();
    request_render();
    return static_cast<i32>(made.size() + 1);
}

bool Engine::puppet_move_pin(u64 layerId, u32 effectId, u32 pin, f32 u, f32 v, bool autoKey, bool continuing) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    EffectInstance* e = puppet_effect(l, effectId);
    if (!e || pin >= puppet::kMaxPins || !pin_on(*e, pin) || !std::isfinite(u) || !std::isfinite(v)) return false;
    const FrameIndex local = l->local_time(editing_frame_locked());
    if (!continuing) history_.before_mutation(*comp, project_->timeline().current(), "mover pino");
    bump_model_revision_locked();
    if (pin_type_of(*e, pin) != puppet::kPinPosition) {
        // Goma, dobra e sobreposição só marcam um lugar da imagem: arrastar
        // muda o lugar (o ponto de repouso sob o dedo), sem key.
        f32 w, h;
        puppet_layer_size(*l, w, h);
        puppet::Mesh mesh;
        std::vector<Vec2> def;
        mesh_at(comp, *l, *e, local, w, h, mesh, def);
        Vec2 rest{u, v};
        (void)puppet::rest_point(mesh, def, Vec2{u, v}, rest);
        ParamValue& r = e->params[puppet::pin_rest(pin)].constant;
        r.v[0] = rest.x; r.v[1] = rest.y;
        ParamValue& p = e->params[puppet::pin_pos(pin)].constant;
        p.v[0] = rest.x; p.v[1] = rest.y;
    } else {
        Vec2 delta[puppet::kMaxPins];
        f32 angle[puppet::kMaxPins];
        rig_delta(*l, *e, local, delta, angle);
        write_pin_pos(*l, *e, pin, Vec2{u - delta[pin].x, v - delta[pin].y}, local, autoKey);
    }
    project_->mark_dirty();
    request_render();
    return true;
}

bool Engine::puppet_rotate_pins(u64 layerId, u32 effectId, u32 pivot, u32 mask, f32 u0, f32 v0, f32 u1, f32 v1,
                                bool autoKey, bool continuing) noexcept {
    if (!std::isfinite(u0) || !std::isfinite(v0) || !std::isfinite(u1) || !std::isfinite(v1)) return false;
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    EffectInstance* e = puppet_effect(l, effectId);
    if (!e || l->locked || pivot >= puppet::kMaxPins || !pin_on(*e, pivot)) return false;
    mask &= ~(1u << pivot);
    u32 moving = 0;
    for (u32 i = 0; i < puppet::kMaxPins; ++i)
        if ((mask >> i) & 1u) moving |= pin_on(*e, i) ? (1u << i) : 0u;
    if (!moving) return false;
    // Ângulo varrido em volta do pivô em px da camada (fração achataria o giro).
    f32 w, h;
    puppet_layer_size(*l, w, h);
    const FrameIndex local = l->local_time(editing_frame_locked());
    Vec2 pivotDelta[puppet::kMaxPins];
    f32 pivotAngle[puppet::kMaxPins];
    rig_delta(*l, *e, local, pivotDelta, pivotAngle);
    const Vec2 pv = pin_value(*l, *e, puppet::pin_pos(pivot), local) + pivotDelta[pivot];
    const Vec2 c{pv.x * w, pv.y * h};
    const Vec2 a = Vec2{u0 * w, v0 * h} - c, b = Vec2{u1 * w, v1 * h} - c;
    if (a.length_sq() < 1e-6f || b.length_sq() < 1e-6f) return false;
    f32 ang = std::atan2(b.y, b.x) - std::atan2(a.y, a.x);
    constexpr f32 kPi = 3.14159265358979323846f;
    while (ang > kPi) ang -= 2.0f * kPi;
    while (ang < -kPi) ang += 2.0f * kPi;
    if (!std::isfinite(ang) || std::fabs(ang) < 1e-7f) return false;
    const f32 cs = std::cos(ang), sn = std::sin(ang);
    if (!continuing) history_.before_mutation(*comp, project_->timeline().current(), "girar pinos");
    bump_model_revision_locked();
    Vec2 delta[puppet::kMaxPins];
    f32 angles[puppet::kMaxPins];
    rig_delta(*l, *e, local, delta, angles);
    for (u32 i = 0; i < puppet::kMaxPins; ++i) {
        if (!((moving >> i) & 1u)) continue;
        const Vec2 p = pin_value(*l, *e, puppet::pin_pos(i), local) + delta[i];
        const Vec2 d = Vec2{p.x * w, p.y * h} - c;
        const Vec2 r{c.x + d.x * cs - d.y * sn, c.y + d.x * sn + d.y * cs};
        write_pin_pos(*l, *e, i, Vec2{r.x / w - delta[i].x, r.y / h - delta[i].y}, local, autoKey);
    }
    project_->mark_dirty();
    request_render();
    return true;
}

bool Engine::puppet_remove_pin(u64 layerId, u32 effectId, u32 pin) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    EffectInstance* e = puppet_effect(l, effectId);
    if (!e || pin >= puppet::kMaxPins || !pin_on(*e, pin)) return false;
    history_.before_mutation(*comp, project_->timeline().current(), "apagar pino");
    bump_model_revision_locked();
    e->params[puppet::pin_on(pin)].constant.v[0] = 0.0f;
    const u32 rest = puppet::pin_rest(pin), pos = puppet::pin_pos(pin);
    const bool rig = puppet::pin_shape(pin) < e->params.size();
    l->tracks.remove_if([&](const Track& t) {
        if (t.property != TrackProperty::EffectParam || t.effectIndex != e->id) return false;
        for (u32 c = 0; c < 2; ++c)
            if (t.effectParamIndex == param_track_key(rest, c) || t.effectParamIndex == param_track_key(pos, c)) return true;
        return rig && t.effectParamIndex == param_track_key(puppet::pin_angle(pin), 0);
    });
    // Sai das cadeias de balanço (a que ficar com menos de 2 pinos se desliga)
    // e das poses dos parâmetros.
    for (u32 c = 0; c < puppet::kMaxChains && puppet::chain_param(c, puppet::kChainFields - 1) < e->params.size(); ++c) {
        auto& on = e->params[puppet::chain_param(c, puppet::kChainOn)].constant.v[0];
        if (!(on > 0.5f)) continue;
        auto& cnt = e->params[puppet::chain_param(c, puppet::kChainCount)].constant.v[0];
        const u32 count = static_cast<u32>(std::clamp(std::lround(std::isfinite(cnt) ? cnt : 0.0f), 0l, static_cast<long>(puppet::kMaxChainPins)));
        u32 pins[puppet::kMaxChainPins]{}, kept[puppet::kMaxChainPins]{}, k = 0;
        puppet::unpack_chain_pins(e->params[puppet::chain_param(c, puppet::kChainPinsA)].constant.v[0],
                                  e->params[puppet::chain_param(c, puppet::kChainPinsB)].constant.v[0], count, pins);
        for (u32 j = 0; j < count; ++j) if (pins[j] != pin) kept[k++] = pins[j];
        if (k == count) continue;
        cnt = static_cast<f32>(k);
        e->params[puppet::chain_param(c, puppet::kChainPinsA)].constant.v[0] = puppet::pack_chain_pins(kept, k, 0);
        e->params[puppet::chain_param(c, puppet::kChainPinsB)].constant.v[0] = puppet::pack_chain_pins(kept, k, 1);
        if (k < 2) on = 0.0f;
    }
    for (PuppetRigParam& r : e->puppetRig)
        for (auto* keys : {&r.low, &r.high})
            keys->erase(std::remove_if(keys->begin(), keys->end(), [&](const PuppetPoseKey& k) { return k.pin == pin; }), keys->end());
    project_->mark_dirty();
    request_render();
    return true;
}

// =============================================================================
//  1.1.6 — rig do Fantoche no palco: tipo de pino, balanço e parâmetros.
// =============================================================================

namespace {

bool rig_ready(const EffectInstance* e) noexcept { return e && e->params.size() >= puppet::kParamCount; }

u32 chain_count_of(const EffectInstance& e, u32 c) noexcept {
    const f32 v = e.params[puppet::chain_param(c, puppet::kChainCount)].constant.v[0];
    return std::isfinite(v) ? static_cast<u32>(std::clamp(std::lround(v), 0l, static_cast<long>(puppet::kMaxChainPins))) : 0u;
}

void write_chain_physics(EffectInstance& e, u32 c, const puppet::SwayParams& p) noexcept {
    auto set = [&](u32 f, f32 v) { e.params[puppet::chain_param(c, f)].constant.v[0] = v; };
    set(puppet::kChainStiffness, p.stiffness);
    set(puppet::kChainDamping, p.damping);
    set(puppet::kChainGravity, p.gravity);
    set(puppet::kChainWind, p.wind);
    set(puppet::kChainSpeed, p.speed);
    set(puppet::kChainStrength, p.strength);
    set(puppet::kChainWave, p.wave);
    set(puppet::kChainTipWeight, p.tipWeight);
    set(puppet::kChainRandomness, p.randomness);
}

f32 rig_range_lo(const EffectInstance& e, u32 p) noexcept {
    return e.params[puppet::rig_range(p)].constant.v[0] > 0.5f ? -1.0f : 0.0f;
}

void remove_param_tracks(Layer& l, const EffectInstance& e, u32 param) {
    l.tracks.remove_if([&](const Track& t) {
        return t.property == TrackProperty::EffectParam && t.effectIndex == e.id && t.effectParamIndex / 4 == param;
    });
}

} // namespace

u32 Engine::query_puppet_rig(u64 layerId, u32 effectId, f32* out, u32 capacity) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    const EffectInstance* e = puppet_effect(l, effectId);
    if (!rig_ready(e)) return 0;
    u32 pins = 0;
    for (u32 i = 0; i < puppet::kMaxPins; ++i) pins += pin_on(*e, i) ? 1u : 0u;
    const u32 need = kPuppetRigHeader + pins * kPuppetRigPinFloats + puppet::kMaxChains * kPuppetRigChainFloats
                   + puppet::kMaxRigParams * kPuppetRigParamFloats;
    if (!out || capacity < need) return need;
    std::fill(out, out + need, 0.0f);
    const FrameIndex local = l->local_time(editing_frame_locked());
    const f64 t = static_cast<f64>(local.value);
    out[0] = 1.0f;
    out[1] = static_cast<f32>(pins);
    out[2] = static_cast<f32>(puppet::kMaxChains);
    out[3] = static_cast<f32>(puppet::kMaxRigParams);
    out[4] = e->params[puppet::kTriangles].constant.v[0];
    out[5] = e->params[puppet::kExpansion].constant.v[0];
    out[6] = puppet::param_at(*l, *e, puppet::kRigidity, 0, t);
    // Cadeia de cada pino (vaga e lugar), para o palco desenhar e numerar.
    i32 chainOf[puppet::kMaxPins], placeOf[puppet::kMaxPins];
    for (u32 i = 0; i < puppet::kMaxPins; ++i) { chainOf[i] = -1; placeOf[i] = -1; }
    f32* chainRow = out + kPuppetRigHeader + pins * kPuppetRigPinFloats;
    for (u32 c = 0; c < puppet::kMaxChains; ++c) {
        f32* o = chainRow + c * kPuppetRigChainFloats;
        auto k = [&](u32 f) { return e->params[puppet::chain_param(c, f)].constant.v[0]; };
        const bool on = k(puppet::kChainOn) > 0.5f;
        const u32 count = on ? chain_count_of(*e, c) : 0u;
        u32 list[puppet::kMaxChainPins]{};
        puppet::unpack_chain_pins(k(puppet::kChainPinsA), k(puppet::kChainPinsB), count, list);
        o[0] = on ? 1.0f : 0.0f;
        o[1] = static_cast<f32>(count);
        o[2] = k(puppet::kChainPreset);
        for (u32 j = 0; j < puppet::kMaxChainPins; ++j) {
            o[3 + j] = j < count ? static_cast<f32>(list[j]) : -1.0f;
            if (j < count && list[j] < puppet::kMaxPins && chainOf[list[j]] < 0) {
                chainOf[list[j]] = static_cast<i32>(c);
                placeOf[list[j]] = static_cast<i32>(j);
            }
        }
        const u32 fields[] = {puppet::kChainStiffness, puppet::kChainDamping, puppet::kChainGravity, puppet::kChainWind,
                              puppet::kChainSpeed, puppet::kChainStrength, puppet::kChainWave, puppet::kChainTipWeight,
                              puppet::kChainRandomness, puppet::kChainSeed, puppet::kChainAuto, puppet::kChainLockRoot};
        for (u32 j = 0; j < 12; ++j) o[11 + j] = k(fields[j]);
    }
    Vec2 delta[puppet::kMaxPins];
    f32 angle[puppet::kMaxPins];
    rig_delta(*l, *e, local, delta, angle);
    u32 row = 0;
    for (u32 i = 0; i < puppet::kMaxPins; ++i) {
        if (!pin_on(*e, i)) continue;
        f32* o = out + kPuppetRigHeader + row * kPuppetRigPinFloats;
        const ParamValue& shape = e->params[puppet::pin_shape(i)].constant;
        const Track* at = l->tracks.find(TrackProperty::EffectParam, e->id, param_track_key(puppet::pin_angle(i), 0));
        o[0] = static_cast<f32>(i);
        o[1] = static_cast<f32>(pin_type_of(*e, i));
        o[2] = puppet::param_at(*l, *e, puppet::pin_angle(i), 0, t) + angle[i];
        o[3] = shape.v[0];
        o[4] = shape.v[1];
        o[5] = static_cast<f32>(chainOf[i]);
        o[6] = static_cast<f32>(placeOf[i]) + (at && at->find_exact(local) != kInvalidIndex ? 100.0f : 0.0f);
        ++row;
    }
    f32* paramRow = chainRow + puppet::kMaxChains * kPuppetRigChainFloats;
    for (u32 p = 0; p < puppet::kMaxRigParams; ++p) {
        f32* o = paramRow + p * kPuppetRigParamFloats;
        const bool used = p < e->puppetRig.size() && !e->puppetRig[p].name.empty();
        const Track* tr = l->tracks.find(TrackProperty::EffectParam, e->id, param_track_key(puppet::rig_value(p), 0));
        o[0] = used ? 1.0f : 0.0f;
        o[1] = e->params[puppet::rig_range(p)].constant.v[0];
        o[2] = used ? std::clamp(puppet::param_at(*l, *e, puppet::rig_value(p), 0, t), -1.0f, 1.0f) : 0.0f;
        o[3] = tr && tr->find_exact(local) != kInvalidIndex ? 1.0f : 0.0f;
        o[4] = tr && !tr->keys.empty() ? 1.0f : 0.0f;
        o[5] = used ? static_cast<f32>(e->puppetRig[p].low.size() + e->puppetRig[p].high.size()) : 0.0f;
    }
    return need;
}

std::vector<std::string> Engine::puppet_rig_names(u64 layerId, u32 effectId) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    const EffectInstance* e = puppet_effect(l, effectId);
    std::vector<std::string> names;
    if (!e) return names;
    for (const PuppetRigParam& r : e->puppetRig) names.push_back(r.name);
    return names;
}

bool Engine::puppet_rig_rename(u64 layerId, u32 effectId, u32 param, const std::string& name) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    EffectInstance* e = puppet_effect(l, effectId);
    if (!rig_ready(e) || l->locked || param >= e->puppetRig.size() || e->puppetRig[param].name.empty()) return false;
    std::string clean = name.substr(0, 64);
    for (char& c : clean) if (c == '\n' || c == '\r' || c == '\t' || c == '|') c = ' ';
    while (!clean.empty() && clean.back() == ' ') clean.pop_back();
    while (!clean.empty() && clean.front() == ' ') clean.erase(clean.begin());
    if (clean.empty()) return false;
    if (clean == e->puppetRig[param].name) return true;
    history_.before_mutation(*comp, project_->timeline().current(), "nome do parâmetro");
    bump_model_revision_locked();
    e->puppetRig[param].name = std::move(clean);
    project_->mark_dirty();
    return true;
}

i32 Engine::puppet_rig_edit(u64 layerId, u32 effectId, u32 op, i32 a, i32 b, const f32* values, u32 count, bool autoKey,
                            bool continuing) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    EffectInstance* e = puppet_effect(l, effectId);
    if (!rig_ready(e) || l->locked) return -1;
    auto v = [&](u32 i) { return values && i < count && std::isfinite(values[i]) ? values[i] : std::numeric_limits<f32>::quiet_NaN(); };
    const FrameIndex local = l->local_time(editing_frame_locked());
    const bool pinOk = a >= 0 && a < static_cast<i32>(puppet::kMaxPins) && pin_on(*e, static_cast<u32>(a));
    const bool chainOk = a >= 0 && a < static_cast<i32>(puppet::kMaxChains);
    const bool paramOk = a >= 0 && a < static_cast<i32>(e->puppetRig.size()) && !e->puppetRig[static_cast<usize>(a)].name.empty();
    static const char* const kLabels[] = {"tipo do pino", "ângulo do pino", "região do pino", "novo balanço", "apagar balanço",
                                          "ajustar balanço", "predefinição do balanço", "novo parâmetro", "apagar parâmetro",
                                          "valor do parâmetro", "faixa do parâmetro", "limpar pose", "pose do parâmetro",
                                          "keyframe do parâmetro", "malha do fantoche"};
    if (op >= std::size(kLabels)) return -1;
    // Validação antes do passo de desfazer: pedido inválido não suja o histórico.
    switch (op) {
        case kPuppetRigSetPinType: if (!pinOk || !std::isfinite(v(0))) return -1; break;
        case kPuppetRigSetPinAngle: if (!pinOk || !std::isfinite(v(0))) return -1; break;
        case kPuppetRigSetPinShape: if (!pinOk) return -1; break;
        case kPuppetRigAddChain: if (count < 2 || count > puppet::kMaxChainPins || !values) return -1; break;
        case kPuppetRigDeleteChain: case kPuppetRigSetChainField: case kPuppetRigApplyPreset: if (!chainOk) return -1; break;
        case kPuppetRigAddParam: break;
        case kPuppetRigDeleteParam: case kPuppetRigSetParamValue: case kPuppetRigSetParamRange: case kPuppetRigClearPose:
        case kPuppetRigPoseMovePin: case kPuppetRigToggleParamKey:
            if (!paramOk) return -1;
            break;
        default: break;
    }
    if (op == kPuppetRigSetChainField) {
        f32 lo, hi;
        if (b < 0 || !puppet::chain_field_range(static_cast<u32>(b), lo, hi) || !std::isfinite(v(0))
            || b == static_cast<i32>(puppet::kChainOn) || b == static_cast<i32>(puppet::kChainCount)) return -1;
    }
    if (op == kPuppetRigApplyPreset && (b <= 0 || b >= static_cast<i32>(puppet::kPresetCount))) return -1;
    if (op == kPuppetRigAddChain) {
        // Pinos ligados, sem repetir; a vaga livre.
        for (u32 i = 0; i < count; ++i) {
            const f32 f = values[i];
            if (!std::isfinite(f) || f < 0.0f || f >= static_cast<f32>(puppet::kMaxPins) || !pin_on(*e, static_cast<u32>(f))) return -1;
            for (u32 j = 0; j < i; ++j) if (values[j] == f) return -1;
        }
    }
    i32 slot = -1;
    if (op == kPuppetRigAddChain) {
        for (u32 c = 0; c < puppet::kMaxChains && slot < 0; ++c)
            if (!(e->params[puppet::chain_param(c, puppet::kChainOn)].constant.v[0] > 0.5f)) slot = static_cast<i32>(c);
        if (slot < 0) return -2;
    }
    if (op == kPuppetRigAddParam) {
        for (u32 p = 0; p < e->puppetRig.size() && slot < 0; ++p) if (e->puppetRig[p].name.empty()) slot = static_cast<i32>(p);
        if (slot < 0 && e->puppetRig.size() < puppet::kMaxRigParams) slot = static_cast<i32>(e->puppetRig.size());
        if (slot < 0) return -2;
    }
    if (op == kPuppetRigPoseMovePin) {
        const f32 cur = puppet::param_at(*l, *e, puppet::rig_value(static_cast<u32>(a)), 0, static_cast<f64>(local.value));
        if (!(std::fabs(cur) >= 0.05f) || b < 0 || b >= static_cast<i32>(puppet::kMaxPins) || !pin_on(*e, static_cast<u32>(b))
            || !std::isfinite(v(0)) || !std::isfinite(v(1))) return -3;   // −3: leve o parâmetro a um extremo
    }
    if (op == kPuppetRigToggleParamKey && !std::isfinite(puppet::param_at(*l, *e, puppet::rig_value(static_cast<u32>(a)), 0, 0.0))) return -1;

    if (!continuing) history_.before_mutation(*comp, project_->timeline().current(), kLabels[op]);
    bump_model_revision_locked();
    i32 result = 0;
    switch (op) {
        case kPuppetRigSetPinType: {
            const u32 pin = static_cast<u32>(a);
            const u32 type = static_cast<u32>(std::clamp(std::lround(v(0)), 0l, static_cast<long>(puppet::kPinTypeCount - 1)));
            e->params[puppet::pin_type(pin)].constant.v[0] = static_cast<f32>(type);
            ParamValue& shape = e->params[puppet::pin_shape(pin)].constant;
            if (type == puppet::kPinOverlap && shape.v[0] == 0.0f) shape.v[0] = 50.0f;
            if (type == puppet::kPinStarch) shape.v[0] = std::clamp(shape.v[0], 0.0f, 100.0f);
            if (!(shape.v[1] > 0.0f)) shape.v[1] = puppet::kDefaultPinRadius;
            if (type != puppet::kPinPosition) {
                // Sai de posição: o pino marca o ponto da imagem onde está agora.
                ParamValue& p = e->params[puppet::pin_pos(pin)].constant;
                const ParamValue& r = e->params[puppet::pin_rest(pin)].constant;
                p.v[0] = r.v[0]; p.v[1] = r.v[1];
            }
            result = static_cast<i32>(type);
            break;
        }
        case kPuppetRigSetPinAngle: {
            const u32 pin = static_cast<u32>(a);
            const f32 deg = std::clamp(v(0), -720.0f, 720.0f);
            if (b >= 0 && b < static_cast<i32>(e->puppetRig.size()) && !e->puppetRig[static_cast<usize>(b)].name.empty()) {
                // Pose: o giro que o parâmetro dá a este pino no extremo.
                const f32 cur = puppet::param_at(*l, *e, puppet::rig_value(static_cast<u32>(b)), 0, static_cast<f64>(local.value));
                if (std::fabs(cur) < 0.05f) { result = -3; break; }
                Vec2 delta[puppet::kMaxPins];
                f32 angle[puppet::kMaxPins];
                rig_delta(*l, *e, local, delta, angle, b);
                const f32 base = puppet::param_at(*l, *e, puppet::pin_angle(pin), 0, static_cast<f64>(local.value)) + angle[pin];
                auto& keys = cur > 0.0f ? e->puppetRig[static_cast<usize>(b)].high : e->puppetRig[static_cast<usize>(b)].low;
                auto it = std::find_if(keys.begin(), keys.end(), [&](const PuppetPoseKey& k) { return k.pin == pin; });
                if (it == keys.end()) { keys.push_back(PuppetPoseKey{pin, {}, 0.0f}); it = keys.end() - 1; }
                it->angle = (deg - base) / std::fabs(cur);
            } else {
                write_scalar(*l, *e, puppet::pin_angle(pin), deg, local, autoKey);
            }
            break;
        }
        case kPuppetRigSetPinShape: {
            ParamValue& shape = e->params[puppet::pin_shape(static_cast<u32>(a))].constant;
            if (std::isfinite(v(0))) shape.v[0] = std::clamp(v(0), -100.0f, 100.0f);
            if (std::isfinite(v(1))) shape.v[1] = std::clamp(v(1), 0.01f, 1.0f);
            break;
        }
        case kPuppetRigAddChain: {
            const u32 c = static_cast<u32>(slot);
            u32 list[puppet::kMaxChainPins]{};
            for (u32 i = 0; i < count; ++i) list[i] = static_cast<u32>(values[i]);
            auto set = [&](u32 f, f32 x) { e->params[puppet::chain_param(c, f)].constant.v[0] = x; };
            set(puppet::kChainOn, 1.0f);
            set(puppet::kChainCount, static_cast<f32>(count));
            set(puppet::kChainPinsA, puppet::pack_chain_pins(list, count, 0));
            set(puppet::kChainPinsB, puppet::pack_chain_pins(list, count, 1));
            const puppet::SwayParams d = puppet::sway_preset(puppet::kPresetMedium);
            write_chain_physics(*e, c, d);
            set(puppet::kChainSeed, static_cast<f32>(c + 1));
            set(puppet::kChainAuto, d.autoSway ? 1.0f : 0.0f);
            set(puppet::kChainLockRoot, d.lockRoot ? 1.0f : 0.0f);
            set(puppet::kChainPreset, static_cast<f32>(puppet::kPresetMedium));
            result = slot;
            break;
        }
        case kPuppetRigDeleteChain:
            e->params[puppet::chain_param(static_cast<u32>(a), puppet::kChainOn)].constant.v[0] = 0.0f;
            e->params[puppet::chain_param(static_cast<u32>(a), puppet::kChainCount)].constant.v[0] = 0.0f;
            break;
        case kPuppetRigSetChainField: {
            f32 lo, hi;
            (void)puppet::chain_field_range(static_cast<u32>(b), lo, hi);
            f32 x = std::clamp(v(0), lo, hi);
            if (b == static_cast<i32>(puppet::kChainSeed) || b == static_cast<i32>(puppet::kChainAuto)
                || b == static_cast<i32>(puppet::kChainLockRoot) || b == static_cast<i32>(puppet::kChainPreset)) x = std::round(x);
            e->params[puppet::chain_param(static_cast<u32>(a), static_cast<u32>(b))].constant.v[0] = x;
            // Mexer numa régua da física sai da predefinição.
            if (b >= static_cast<i32>(puppet::kChainStiffness) && b <= static_cast<i32>(puppet::kChainRandomness))
                e->params[puppet::chain_param(static_cast<u32>(a), puppet::kChainPreset)].constant.v[0] = static_cast<f32>(puppet::kPresetCustom);
            break;
        }
        case kPuppetRigApplyPreset:
            write_chain_physics(*e, static_cast<u32>(a), puppet::sway_preset(static_cast<u32>(b)));
            e->params[puppet::chain_param(static_cast<u32>(a), puppet::kChainPreset)].constant.v[0] = static_cast<f32>(b);
            break;
        case kPuppetRigAddParam: {
            const u32 p = static_cast<u32>(slot);
            if (e->puppetRig.size() <= p) e->puppetRig.resize(p + 1);
            e->puppetRig[p] = PuppetRigParam{};
            e->puppetRig[p].name = "P" + std::to_string(p + 1);   // a UI troca pelo nome no idioma dela
            remove_param_tracks(*l, *e, puppet::rig_value(p));
            e->params[puppet::rig_value(p)].constant.v[0] = 0.0f;
            e->params[puppet::rig_range(p)].constant.v[0] = b > 0 ? 1.0f : 0.0f;
            result = slot;
            break;
        }
        case kPuppetRigDeleteParam: {
            const u32 p = static_cast<u32>(a);
            e->puppetRig[p] = PuppetRigParam{};
            remove_param_tracks(*l, *e, puppet::rig_value(p));
            e->params[puppet::rig_value(p)].constant.v[0] = 0.0f;
            e->params[puppet::rig_range(p)].constant.v[0] = 0.0f;
            while (!e->puppetRig.empty() && e->puppetRig.back().name.empty()) e->puppetRig.pop_back();
            break;
        }
        case kPuppetRigSetParamValue: {
            const u32 p = static_cast<u32>(a);
            write_scalar(*l, *e, puppet::rig_value(p), std::clamp(v(0), rig_range_lo(*e, p), 1.0f), local, autoKey);
            break;
        }
        case kPuppetRigSetParamRange: {
            const u32 p = static_cast<u32>(a);
            e->params[puppet::rig_range(p)].constant.v[0] = b > 0 ? 1.0f : 0.0f;
            if (b <= 0) {
                // 0..1: a pose do −1 não vale mais; valores negativos voltam a 0.
                e->puppetRig[p].low.clear();
                f32& c0 = e->params[puppet::rig_value(p)].constant.v[0];
                c0 = std::max(c0, 0.0f);
                if (Track* t = l->tracks.find(TrackProperty::EffectParam, e->id, param_track_key(puppet::rig_value(p), 0)))
                    for (Keyframe& k : t->keys) k.value = std::max(k.value, 0.0f);
            }
            break;
        }
        case kPuppetRigClearPose:
            e->puppetRig[static_cast<usize>(a)].low.clear();
            e->puppetRig[static_cast<usize>(a)].high.clear();
            break;
        case kPuppetRigPoseMovePin: {
            const u32 p = static_cast<u32>(a), pin = static_cast<u32>(b);
            const f32 cur = puppet::param_at(*l, *e, puppet::rig_value(p), 0, static_cast<f64>(local.value));
            Vec2 delta[puppet::kMaxPins];
            f32 angle[puppet::kMaxPins];
            rig_delta(*l, *e, local, delta, angle, static_cast<i32>(p));
            const Vec2 base = pin_value(*l, *e, puppet::pin_pos(pin), local) + delta[pin];
            const Vec2 d = (Vec2{v(0), v(1)} - base) / std::fabs(cur);
            auto& keys = cur > 0.0f ? e->puppetRig[p].high : e->puppetRig[p].low;
            auto it = std::find_if(keys.begin(), keys.end(), [&](const PuppetPoseKey& k) { return k.pin == pin; });
            if (it == keys.end()) { keys.push_back(PuppetPoseKey{pin, {}, 0.0f}); it = keys.end() - 1; }
            it->delta = d;
            if (std::fabs(d.x) < 1e-6f && std::fabs(d.y) < 1e-6f && std::fabs(it->angle) < 1e-6f) keys.erase(it);
            break;
        }
        case kPuppetRigToggleParamKey: {
            const u32 p = static_cast<u32>(a), param = puppet::rig_value(p);
            Track* t = l->tracks.find(TrackProperty::EffectParam, e->id, param_track_key(param, 0));
            if (t && t->find_exact(local) != kInvalidIndex) {
                (void)t->remove(local);
                if (t->keys.empty()) remove_param_tracks(*l, *e, param);
                result = 0;
            } else {
                const f32 now = puppet::param_at(*l, *e, param, 0, static_cast<f64>(local.value));
                Track& tr = t ? *t : l->tracks.get_or_create(TrackProperty::EffectParam, e->id, param_track_key(param, 0));
                if (tr.keys.empty()) tr.staticValue = e->params[param].constant.v[0];
                (void)tr.set(local, now);
                e->params[param].constant.v[0] = now;
                result = 1;
            }
            break;
        }
        case kPuppetRigSetMesh:
            if (std::isfinite(v(0))) e->params[puppet::kTriangles].constant.v[0] = std::round(std::clamp(v(0), 20.0f, 1500.0f));
            if (std::isfinite(v(1))) e->params[puppet::kExpansion].constant.v[0] = std::clamp(v(1), 0.0f, 100.0f);
            if (std::isfinite(v(2))) write_scalar(*l, *e, puppet::kRigidity, std::clamp(v(2), 0.0f, 100.0f), local, autoKey);
            break;
        default: break;
    }
    comp->touch();
    project_->mark_dirty();
    request_render();
    return result;
}

} // namespace aurea
