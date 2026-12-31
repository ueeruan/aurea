// =============================================================================
//  Aurea / engine / EngineShape3D.cpp
//
//  API das FORMAS 3D (scene3d/Shape3D.hpp): criar a camada, trocar cor e
//  imagem das partes (a receita vira um asset novo — o antigo fica para o
//  desfazer, como no texto 3D) e mover/girar/escalar cada parte no cabeçote
//  (trilhas TrackProperty::ShapePart; canal com keyframe grava keyframe).
//  Padrão de mutação do motor: modelMutex_, history_.before_mutation,
//  modelRevision_, mark_dirty, request_render. `continuing` (arrasto) pula o
//  passo novo de desfazer.
// =============================================================================
#include "aurea/Engine.hpp"

#include "aurea/render/Renderer.hpp"
#include "aurea/scene3d/MaterialPreview.hpp"
#include "aurea/scene3d/Shape3D.hpp"
#include "aurea/scene3d/Cloud3D.hpp"
#include "aurea/scene3d/StudioEnvironment.hpp"
#include "aurea/scene3d/Text3D.hpp"
#include "aurea/scene3d/ModelBudget.hpp"

#include <algorithm>
#include <cmath>

namespace aurea {
namespace {

Layer* shape_layer(Composition* comp, u64 id) noexcept {
    Layer* l = comp ? comp->layer(LayerId::unpack(id)) : nullptr;
    return l && l->kind == LayerKind::Model3D ? l : nullptr;
}

/// Camada ← modelo (o mesmo `layer_from_model` do renderer: Y e Z do glTF
/// viram os da composição, metros → px, pivô no centro).
Mat4 layer_from_shape(const Model3DData& m) noexcept {
    Mat4 flip;
    flip.col[1] = Vec4{0, -1, 0, 0};
    flip.col[2] = Vec4{0, 0, -1, 0};
    return flip * Mat4::scale(Vec3{m.unitScale, m.unitScale, m.unitScale}) * Mat4::translation(-m.pivot);
}

Vec3 linear_apply(const Mat4& m, Vec3 v) noexcept {
    const Vec4 r = m * Vec4{v.x, v.y, v.z, 0};
    return Vec3{r.x, r.y, r.z};
}

/// Resolve `m · x = v` só na parte linear 3×3 (Cramer). Falso = singular.
bool linear_solve(const Mat4& m, Vec3 v, Vec3& x) noexcept {
    const Vec3 a{m.col[0].x, m.col[0].y, m.col[0].z}, b{m.col[1].x, m.col[1].y, m.col[1].z}, c{m.col[2].x, m.col[2].y, m.col[2].z};
    const f32 det = a.dot(b.cross(c));
    if (!(std::fabs(det) > 1e-20f)) return false;
    x = Vec3{v.dot(b.cross(c)) / det, a.dot(v.cross(c)) / det, a.dot(b.cross(v)) / det};
    return std::isfinite(x.x) && std::isfinite(x.y) && std::isfinite(x.z);
}

AssetId add_shape_asset(Project& project, const scene3d::SceneAsset& scene, std::string name, std::string source) {
    Asset asset;
    asset.kind = AssetKind::Model3D;
    asset.name = std::move(name);
    asset.sourcePath = std::move(source);
    asset.originalFilename = scene.sourceName;
    asset.model.meshCount = scene.stats.meshes;
    asset.model.materialCount = scene.stats.materials;
    asset.model.triangleCount = scene.stats.triangles;
    asset.model.lodCount = 1;
    return project.add_asset(std::move(asset));
}

/// Os 9 canais da parte no instante local inteiro (o do cabeçote).
void part_channels(const Layer& l, u32 part, FrameIndex local, f32* out9) noexcept {
    for (u32 c = 0; c < scene3d::kShape3DChannels; ++c)
        out9[c] = scene3d::shape3d_part_value(l, part, c, static_cast<f64>(local.value));
}

/// Onde o Shape 3D Layout pôs cada parte no instante (espaço do modelo,
/// antes das trilhas dela) — as alças do palco seguem a parte que se vê.
std::vector<Mat4> laid_out(const scene3d::SceneAsset& asset, const Layer& l, FrameIndex local) {
    std::vector<Mat4> m = asset.rest_world_matrices();
    scene3d::apply_shape3d_layout(asset, l, static_cast<f64>(local.value), m);
    return m;
}

} // namespace

Result<u64> Engine::add_shape3d(u32 kind, const char* name) noexcept {
    std::lock_guard<std::recursive_mutex> importing(sourceImportMutex_);
    u64 session = 0, room = 0; CompositionId composition;
    {
        std::lock_guard<std::mutex> lock(modelMutex_);
        if (!project_) return Status{Errc::InvalidState};
        session = projectSession_; composition = project_->timeline().current(); room = source_asset_room_locked();
    }
    if (room < 4096) return Status{Errc::BudgetExceeded};
    if (kind >= scene3d::kShape3DKindCount) return Status{Errc::InvalidArgument, "forma 3D desconhecida"};
    const scene3d::Shape3DSpec spec = scene3d::default_shape3d(static_cast<scene3d::Shape3DKind>(kind));
    scene3d::ImportResult r = scene3d::build_shape3d(spec, [this](const std::string& s) { return resolve_asset_path(s); },
                                                     model_texture_cap(), room);
    if (!r.ok()) return Status{Errc::InvalidArgument, "forma 3D sem geometria"};
    std::shared_ptr<const scene3d::SceneAsset> scene(std::move(r.asset));
    const std::string label = name && *name ? std::string(name) : std::string("Forma 3D");
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    if (!project_ || session != projectSession_ || composition != project_->timeline().current()) return Status{Errc::Cancelled};
    Composition* comp = project_ ? current_composition() : nullptr;
    if (!comp) return Status{Errc::InvalidState, "nenhum projeto aberto"};
    if (scene3d::scene_asset_memory_bytes(*scene) > source_asset_room_locked()) return Status{Errc::BudgetExceeded};
    history_.before_mutation(*comp, project_->timeline().current(), "forma 3D");
    bump_model_revision_locked();
    const AssetId assetId = add_shape_asset(*project_, *scene, label, scene3d::encode_shape3d(spec));
    models_[assetId.pack()] = scene;
    const LayerId lid = comp->add_layer(LayerKind::Model3D, label);
    Layer* l = comp->layer(lid);
    if (!l) return Status{Errc::OutOfMemory, "camada nao criada"};
    l->threeD = true;
    l->model.scene = assetId;
    l->model.animationClip = -1;
    // A forma (~1 unidade) ocupa ~45 % do lado menor da composição, no centro.
    const f32 w = static_cast<f32>(comp->width()), h = static_cast<f32>(comp->height());
    const Vec3 ext = scene->bounds.extent();
    l->model.unitScale = 0.45f * std::min(w, h) / std::max({ext.x, ext.y, 1e-3f});
    l->model.pivot = scene->bounds.center();
    l->transform.position = Vec3{w * 0.5f, h * 0.5f, 0.0f};
    l->transform.scale = Vec3{1.0f, 1.0f, 1.0f};
    // NUVEM: já nasce com o kit de céu ("Nuvem 3D", Cloud3D.hpp) e uma
    // semente própria — duas nuvens novas nunca saem iguais. Mesmo passo do
    // Desfazer que a camada.
    if (spec.kind == scene3d::Shape3DKind::Cloud) {
        EffectInstance e;
        e.id = l->alloc_effect_id();
        e.type = effect_type_id(scene3d::cloud3d::kEffectKey);
        initialize_instance(e, scene3d::cloud3d::parameters());
        if (e.params.size() > scene3d::cloud3d::kSeed)
            e.params[scene3d::cloud3d::kSeed].constant = ParamValue::scalar(static_cast<f32>(scene3d::cloud3d::fresh_seed()));
        l->effects.push_back(std::move(e));
        l->modelEffects = true;
    }
    project_->mark_dirty();
    request_render();
    return lid.pack();
}

/// 0.4.7: imagem ou vídeo vira um objeto da cena. Um plano 3D só desenha a imagem: não
/// projeta sombra, e efeitos de cena não o enxergam. Aqui nasce uma placa (cubo fino) com
/// a própria camada como textura de todas as faces: sombra, reflexo, profundidade, luz e
/// efeitos vêm do caminho dos modelos. A camada original fica oculta, servindo de textura.
Result<u64> Engine::layer_to_3d_object(u64 layerId, const char* name) noexcept {
    Vec3 position{}, rotation{}, scale{1, 1, 1};
    f32 w = 0, h = 0;
    FrameIndex start{0}, end{0};
    {
        std::lock_guard<std::mutex> lock(modelMutex_);
        drain_commands_locked();
        InlineEditScope inlineScope(*this, layerId, true);
        Composition* comp = project_ ? current_composition() : nullptr;
        const Layer* src = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
        if (!src) return Status{Errc::NotFound, "camada nao existe"};
        if (src->locked || src->adjustment || (src->kind != LayerKind::Image && src->kind != LayerKind::Video))
            return Status{Errc::InvalidArgument, "so imagem ou video viram objeto 3D"};
        bridge::LayerDetailPOD pod{};
        if (!fill_layer_detail_locked(layerId, pod) || !pod.sourceWidth || !pod.sourceHeight)
            return Status{Errc::InvalidState, "camada sem tamanho"};
        w = static_cast<f32>(pod.sourceWidth);
        h = static_cast<f32>(pod.sourceHeight);
        position = src->transform.position;
        rotation = src->transform.rotation;
        scale = src->transform.scale;
        // O centro do objeto é o centro da imagem, que nem sempre é a âncora.
        position.x += (w * 0.5f - src->transform.anchor.x) * scale.x;
        position.y += (h * 0.5f - src->transform.anchor.y) * scale.y;
        start = src->start;
        end = src->end;
        history_.begin_group("transformar em objeto 3D");
    }
    Result<u64> made = add_shape3d(static_cast<u32>(scene3d::Shape3DKind::Cube), name);
    u32 materials = 0;
    if (made.ok()) {
        std::lock_guard<std::mutex> lock(modelMutex_);
        Composition* comp = project_ ? current_composition() : nullptr;
        Layer* object = comp ? comp->layer(LayerId::unpack(*made)) : nullptr;
        Layer* src = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
        const auto model = object ? models_.find(object->model.scene.pack()) : models_.end();
        if (object && src && model != models_.end() && model->second) {
            materials = static_cast<u32>(model->second->materials.size());
            const Vec3 ext = model->second->bounds.extent();
            object->model.unitScale = 1.0f / std::max({ext.x, ext.y, ext.z, 1e-3f});
            object->transform.position = position;
            object->transform.rotation = rotation;
            // A escala Z multiplica a X (layer_matrix_3d_frac): a espessura vai dividida por ela.
            const f32 wide = std::max(w * scale.x, 1.0f);
            object->transform.scale = Vec3{wide, h * scale.y, std::max(2.0f, std::min(w, h) * 0.02f) / wide};
            object->start = start;
            object->end = end;
            // A textura de camada é a composição inteira: a imagem preenche o quadro
            // para cobrir a face toda. Ela não aparece mais, só alimenta o objeto.
            src->threeD = false;
            src->visible = false;
            src->transform.anchor = Vec3{w * 0.5f, h * 0.5f, 0.0f};
            src->transform.position = Vec3{static_cast<f32>(comp->width()) * 0.5f, static_cast<f32>(comp->height()) * 0.5f, 0.0f};
            src->transform.rotation = Vec3{0, 0, 0};
            src->transform.scale = Vec3{static_cast<f32>(comp->width()) / w, static_cast<f32>(comp->height()) / h, 1.0f};
            bump_model_revision_locked();
            project_->mark_dirty();
        }
    }
    for (u32 m = 0; m < materials; ++m) (void)set_material_texture_layer(*made, m, layerId);
    {
        std::lock_guard<std::mutex> lock(modelMutex_);
        history_.end_group();
    }
    if (made.ok() && !materials) return Status{Errc::InvalidState, "objeto sem material"};
    request_render();
    return made;
}

Result<u64> Engine::layer_to_image3d(u64 layerId, const std::string& imagePath, const std::string& name) noexcept {
    Vec3 position{}, rotation{}, scale{1, 1, 1};
    f32 h = 0;
    FrameIndex start{0}, end{0};
    {
        std::lock_guard<std::mutex> lock(modelMutex_);
        drain_commands_locked();
        InlineEditScope inlineScope(*this, layerId, true);
        Composition* comp = project_ ? current_composition() : nullptr;
        const Layer* src = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
        if (!src) return Status{Errc::NotFound, "camada nao existe"};
        if (src->locked || src->adjustment || src->kind != LayerKind::Image) return Status{Errc::InvalidArgument, "so imagem vira imagem 3D"};
        bridge::LayerDetailPOD pod{};
        if (!fill_layer_detail_locked(layerId, pod) || !pod.sourceWidth || !pod.sourceHeight)
            return Status{Errc::InvalidState, "camada sem tamanho"};
        h = static_cast<f32>(pod.sourceHeight);
        position = src->transform.position;
        rotation = src->transform.rotation;
        scale = src->transform.scale;
        position.x += (static_cast<f32>(pod.sourceWidth) * 0.5f - src->transform.anchor.x) * scale.x;
        position.y += (h * 0.5f - src->transform.anchor.y) * scale.y;
        start = src->start;
        end = src->end;
        history_.begin_group("transformar em objeto 3D");
    }
    scene3d::Image3DSpec spec;
    spec.imagePath = imagePath;
    Result<u64> made = add_image3d(spec, name);
    std::lock_guard<std::mutex> lock(modelMutex_);
    if (made.ok()) {
        Composition* comp = project_ ? current_composition() : nullptr;
        Layer* object = comp ? comp->layer(LayerId::unpack(*made)) : nullptr;
        const auto model = object ? models_.find(object->model.scene.pack()) : models_.end();
        if (object && model != models_.end() && model->second) {
            // A malha tem altura 1 e o centro da IMAGEM na origem: a silhueta fica onde estava.
            object->model.unitScale = h;
            object->model.pivot = Vec3{0.0f, 0.0f, model->second->bounds.center().z};
            object->transform.position = position;
            object->transform.rotation = rotation;
            object->transform.scale = Vec3{scale.x, scale.y, 1.0f};
            object->start = start;
            object->end = end;
        }
        // A camada vira o objeto: diferente da placa, a imagem não é mais fonte de nada.
        const LayerId old = LayerId::unpack(layerId);
        if (comp && comp->layer(old)) {
            media_.close_layer(old);
            comp->remove_layer(old);
            selection_.erase(std::remove(selection_.begin(), selection_.end(), layerId), selection_.end());
        }
        bump_model_revision_locked();
        project_->mark_dirty();
        request_render();
    }
    history_.end_group();
    return made;
}

Status Engine::set_shape3d(u64 layerId, const scene3d::Shape3DSpec& in, bool requirePbrMaps) noexcept {
    std::lock_guard<std::recursive_mutex> importing(sourceImportMutex_);
    u64 session = 0, room = 0; CompositionId composition; AssetId previous;
    {
        std::lock_guard<std::mutex> lock(modelMutex_);
        InlineEditScope inlineScope(*this, layerId, true);
        const Layer* layer = project_ ? shape_layer(current_composition(), layerId) : nullptr;
        if (!layer) return Errc::InvalidArgument;
        session = projectSession_; composition = project_->timeline().current(); previous = layer->model.scene;
        room = source_asset_room_locked();
    }
    if (room < 4096) return Errc::BudgetExceeded;
    scene3d::Shape3DSpec spec = in;
    scene3d::normalize_shape3d(spec);
    // Malha e imagens FORA do lock (decodificar uma foto grande leva tempo).
    scene3d::ImportResult r = scene3d::build_shape3d(spec, [this](const std::string& s) { return resolve_asset_path(s); },
                                                     model_texture_cap(), room, requirePbrMaps);
    if (!r.ok()) {
        if (r.error == scene3d::ImportError::TextureDecodeFailed) return Errc::DecodeFailed;
        if (r.error == scene3d::ImportError::TooHeavy || r.error == scene3d::ImportError::OutOfMemory)
            return Errc::BudgetExceeded;
        return Status{Errc::InvalidArgument, "forma 3D sem geometria"};
    }
    std::shared_ptr<const scene3d::SceneAsset> scene(std::move(r.asset));
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    if (!project_ || session != projectSession_ || composition != project_->timeline().current()) return Errc::Cancelled;
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = shape_layer(comp, layerId);
    if (!l) return Errc::InvalidArgument;
    if (l->model.scene != previous) return Errc::Cancelled;
    if (l->locked) return Status{Errc::InvalidState, "camada bloqueada"};
    const Asset* old = project_->asset(l->model.scene);
    scene3d::Shape3DSpec prev;
    if (!old || !scene3d::decode_shape3d(old->sourcePath, prev)) return Status{Errc::InvalidArgument, "selecione uma forma 3D"};
    {
        scene3d::SharedPixelLedger pixels;
        for (const auto& [key, model] : models_) if (model) pixels.add(*model);
        if (pixels.new_bytes(*scene) > source_asset_room_locked()) return Errc::BudgetExceeded;
    }
    history_.before_mutation(*comp, project_->timeline().current(), "editar forma 3D");
    bump_model_revision_locked();
    const FrameIndex local = l->local_time(editing_frame_locked());
    for (MaterialOverride& over : l->model.materials) {
        const u32 i = over.materialIndex;
        if (over.finishProfile == 0 || i >= prev.parts.size() || i >= spec.parts.size() || i >= scene->materials.size()) continue;
        const Vec4 a = prev.parts[i].color, b = spec.parts[i].color;
        const scene3d::Material& updated = scene->materials[i];
        const bool changed[6] = {a.x != b.x, a.y != b.y, a.z != b.z, a.w != b.w,
                                 prev.metallic != spec.metallic, prev.roughness != spec.roughness};
        const f32 value[6] = {updated.baseColor.x, updated.baseColor.y, updated.baseColor.z, updated.baseColor.w,
                              updated.metallic, updated.roughness};
        for (u32 p = 0; p < 6; ++p) {
            if (!changed[p]) continue;
            over.mask &= ~(1u << p);
            if (Track* track = l->tracks.find(TrackProperty::MaterialParam, i, p);
                track && !track->has_expression() && !track->keys.empty())
                (void)track->set(local, value[p]);
        }
    }
    const AssetId assetId = add_shape_asset(*project_, *scene, old->name, scene3d::encode_shape3d(spec));
    models_[assetId.pack()] = scene;
    l->model.scene = assetId;
    l->model.animationClip = -1;
    l->model.pivot = scene->bounds.center();
    project_->mark_dirty();
    request_render();
    return OkStatus;
}

bool Engine::query_shape3d(u64 layerId, scene3d::Shape3DSpec& out) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    InlineEditScope inlineScope(*this, layerId);
    Composition* comp = project_ ? current_composition() : nullptr;
    const Layer* l = shape_layer(comp, layerId);
    const Asset* a = l ? project_->asset(l->model.scene) : nullptr;
    return a && scene3d::decode_shape3d(a->sourcePath, out);
}

Status Engine::set_shape3d_pbr(u64 layerId, const char* const* maps, u32 mapCount,
                               const f32* values, u32 optionCount) noexcept {
    if (!maps || mapCount != scene3d::kShapePbrMapCount || !values ||
        optionCount != scene3d::ShapePbrSpec::optionCount) return Errc::InvalidArgument;
    for (u32 i = 0; i < optionCount; ++i) if (!std::isfinite(values[i])) return Errc::InvalidArgument;
    std::lock_guard<std::recursive_mutex> importing(sourceImportMutex_);
    scene3d::Shape3DSpec spec;
    if (!query_shape3d(layerId, spec) || spec.kind == scene3d::Shape3DKind::Cloud) return Errc::InvalidArgument;
    auto& pbr = spec.pbr;
    for (u32 i = 0; i < mapCount; ++i) {
        if (!maps[i]) continue;
        pbr.maps[i] = *maps[i] ? store_asset_path(maps[i]) : std::string{};
    }
    pbr.resolution = values[0] >= 2048.f ? 2048 : 1024;
    pbr.mode = static_cast<u32>(std::clamp(values[1], 0.f, 4.f));
    pbr.strength = values[2];
    pbr.repeat = values[3];
    pbr.threshold = values[4];
    pbr.softness = values[5];
    pbr.noiseScale = values[6];
    pbr.invertNormalY = values[7] > .5f;
    return set_shape3d(layerId, spec, true);
}

Status Engine::set_shape3d_part_style(u64 layerId, i32 part, const f32* rgba, const char* image) noexcept {
    scene3d::Shape3DSpec spec;
    if (!query_shape3d(layerId, spec)) return Status{Errc::InvalidArgument, "selecione uma forma 3D"};
    if (part >= static_cast<i32>(spec.parts.size())) return Errc::InvalidArgument;
    std::string stored;
    if (image && *image) {
        // Imagem que não abre falha aqui, com aviso na tela, em vez de entrar no
        // projeto como "textura ausente".
        scene3d::Image probe;
        if (!scene3d::load_shape3d_texture(resolve_asset_path(image), model_texture_cap(), probe, 64ull << 20))
            return Status{Errc::UnsupportedFormat, "textura ilegivel ou muito grande"};
        stored = store_asset_path(image);
    }
    for (u32 i = 0; i < spec.parts.size(); ++i) {
        if (part >= 0 && static_cast<u32>(part) != i) continue;
        if (rgba) {
            for (u32 c = 0; c < 4; ++c) if (!std::isfinite(rgba[c])) return Errc::InvalidArgument;
            spec.parts[i].color = Vec4{rgba[0], rgba[1], rgba[2], rgba[3]};
        }
        if (image) spec.parts[i].image = stored;
    }
    return set_shape3d(layerId, spec);
}

u32 Engine::query_shape3d_parts(u64 layerId, f32* out, u32 capacity) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    InlineEditScope inlineScope(*this, layerId);
    Composition* comp = project_ ? current_composition() : nullptr;
    const Layer* l = shape_layer(comp, layerId);
    if (!l) return 0;
    const auto it = models_.find(l->model.scene.pack());
    if (it == models_.end() || !it->second || !it->second->shapeParts) return 0;
    const scene3d::SceneAsset& asset = *it->second;
    const u32 parts = static_cast<u32>(std::min<usize>(asset.nodes.size(), scene3d::kShape3DMaxParts));
    const u32 need = parts * kShapePartFloats;
    if (!out || capacity < need) return need;
    const FrameIndex now = editing_frame_locked();
    const FrameIndex local = l->local_time(now);
    const Mat4 world = layer_world_3d(*comp, *l, now) * layer_from_shape(l->model);
    const Mat4 vp = sceneEditor_.enabled ? scene_editor_projection(comp->width(), comp->height(), sceneEditor_)
                                         : comp_view_projection(*comp, now);
    const std::vector<Mat4> laid = laid_out(asset, *l, local);
    for (u32 p = 0; p < parts; ++p) {
        f32* o = out + p * kShapePartFloats;
        part_channels(*l, p, local, o);
        u32 animated = 0, here = 0;
        for (u32 c = 0; c < scene3d::kShape3DChannels; ++c) {
            const Track* t = l->tracks.find(TrackProperty::ShapePart, p, c);
            if (!t || t->keys.empty()) continue;
            animated |= 1u << c;
            if (t->find_exact(local) != kInvalidIndex) here |= 1u << c;
        }
        o[9] = static_cast<f32>(animated);
        o[10] = static_cast<f32>(here);
        const i32 mesh = asset.nodes[p].mesh;
        const Vec3 center = mesh >= 0 && static_cast<usize>(mesh) < asset.meshes.size() ? asset.meshes[static_cast<usize>(mesh)].bounds.center() : Vec3{};
        const Vec3 at = p < laid.size() ? laid[p].transform_point(center) : center;
        const Vec3 wp = world.transform_point(at + Vec3{o[0], o[1], o[2]});
        const Vec4 clip = vp * Vec4{wp.x, wp.y, wp.z, 1};
        const bool front = clip.w > 1e-6f;
        o[11] = front ? clip.x / clip.w : 0.0f;
        o[12] = front ? clip.y / clip.w : 0.0f;
        o[13] = front ? 1.0f : 0.0f;
    }
    return need;
}

bool Engine::set_shape3d_part(u64 layerId, u32 part, const f32* values, u32 mask, bool continuing) noexcept {
    if (!values || part >= scene3d::kShape3DMaxParts) return false;
    mask &= (1u << scene3d::kShape3DChannels) - 1u;
    if (!mask) return false;
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = shape_layer(comp, layerId);
    if (!l || l->locked) return false;
    const auto it = models_.find(l->model.scene.pack());
    if (it == models_.end() || !it->second || !it->second->shapeParts || part >= it->second->nodes.size()) return false;
    const FrameIndex now = editing_frame_locked();
    const FrameIndex local = l->local_time(now);
    const bool inside = l->contains_time(now);
    for (u32 c = 0; c < scene3d::kShape3DChannels; ++c) {
        if (!(mask & (1u << c)) || !std::isfinite(values[c])) continue;
        const Track* t = l->tracks.find(TrackProperty::ShapePart, part, c);
        // Canal animado fora da camada: não há onde gravar a key.
        if (t && !t->keys.empty() && !inside) return false;
    }
    if (!continuing) history_.before_mutation(*comp, project_->timeline().current(), "mover parte");
    bump_model_revision_locked();
    for (u32 c = 0; c < scene3d::kShape3DChannels; ++c) {
        if (!(mask & (1u << c)) || !std::isfinite(values[c])) continue;
        const f32 v = c >= 6 ? std::clamp(values[c], -100.0f, 100.0f) : std::clamp(values[c], -1.0e5f, 1.0e5f);
        Track& t = l->tracks.get_or_create(TrackProperty::ShapePart, part, c);
        if (t.keys.empty()) t.staticValue = v;
        else t.set(local, v);
    }
    project_->mark_dirty();
    request_render();
    return true;
}

i32 Engine::toggle_shape3d_part_key(u64 layerId, u32 part) noexcept {
    if (part >= scene3d::kShape3DMaxParts) return -1;
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = shape_layer(comp, layerId);
    if (!l || l->locked) return -1;
    const auto it = models_.find(l->model.scene.pack());
    if (it == models_.end() || !it->second || !it->second->shapeParts || part >= it->second->nodes.size()) return -1;
    const FrameIndex now = editing_frame_locked();
    if (!l->contains_time(now)) return -1;
    const FrameIndex local = l->local_time(now);
    bool any = false;
    for (u32 c = 0; c < scene3d::kShape3DChannels; ++c) {
        const Track* t = l->tracks.find(TrackProperty::ShapePart, part, c);
        any = any || (t && t->find_exact(local) != kInvalidIndex);
    }
    f32 cur[scene3d::kShape3DChannels];
    part_channels(*l, part, local, cur);
    history_.before_mutation(*comp, project_->timeline().current(), any ? "tirar keyframe da parte" : "keyframe da parte");
    bump_model_revision_locked();
    for (u32 c = 0; c < scene3d::kShape3DChannels; ++c) {
        if (any) {
            Track* t = l->tracks.find(TrackProperty::ShapePart, part, c);
            if (!t || t->find_exact(local) == kInvalidIndex) continue;
            t->remove(local);
            // Sem key nenhuma, a parte fica onde estava (o valor parado = o de agora).
            if (t->keys.empty()) t->staticValue = cur[c];
        } else {
            Track& t = l->tracks.get_or_create(TrackProperty::ShapePart, part, c);
            if (t.keys.empty()) t.staticValue = cur[c];
            t.set(local, cur[c]);
        }
    }
    project_->mark_dirty();
    request_render();
    return any ? 0 : 1;
}

bool Engine::reset_shape3d_part(u64 layerId, i32 part) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = shape_layer(comp, layerId);
    if (!l || l->locked) return false;
    bool has = false;
    for (u32 i = 0; i < l->tracks.size(); ++i) {
        const Track& t = l->tracks.at(i);
        has = has || (t.property == TrackProperty::ShapePart && (part < 0 || t.effectIndex == static_cast<u32>(part)));
    }
    if (!has) return false;
    history_.before_mutation(*comp, project_->timeline().current(), "resetar parte");
    bump_model_revision_locked();
    l->tracks.remove_if([&](const Track& t) {
        return t.property == TrackProperty::ShapePart && (part < 0 || t.effectIndex == static_cast<u32>(part));
    });
    project_->mark_dirty();
    request_render();
    return true;
}

bool Engine::query_shape3d_part_gizmo(u64 layerId, u32 part, f32 length, f32* out, bool localSpace) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    InlineEditScope inlineScope(*this, layerId);
    Composition* comp = project_ ? current_composition() : nullptr;
    const Layer* l = shape_layer(comp, layerId);
    if (!l || !out || !std::isfinite(length)) return false;
    const auto it = models_.find(l->model.scene.pack());
    if (it == models_.end() || !it->second || !it->second->shapeParts || part >= it->second->nodes.size()) return false;
    const scene3d::SceneAsset& asset = *it->second;
    const FrameIndex now = editing_frame_locked();
    const FrameIndex local = l->local_time(now);
    f32 c[scene3d::kShape3DChannels];
    part_channels(*l, part, local, c);
    const i32 mesh = asset.nodes[part].mesh;
    const Vec3 center = mesh >= 0 && static_cast<usize>(mesh) < asset.meshes.size() ? asset.meshes[static_cast<usize>(mesh)].bounds.center() : Vec3{};
    const Mat4 world = layer_world_3d(*comp, *l, now) * layer_from_shape(l->model);
    const std::vector<Mat4> laid = laid_out(asset, *l, local);
    const Mat4 layout = part < laid.size() ? laid[part] : Mat4{};
    const Vec3 at = layout.transform_point(center);
    const Mat4 partWorld = world * scene3d::shape3d_part_matrix(c, at) * layout;
    const Vec3 o = world.transform_point(at + Vec3{c[0], c[1], c[2]});
    const Mat4 vp = sceneEditor_.enabled ? scene_editor_projection(comp->width(), comp->height(), sceneEditor_)
                                         : comp_view_projection(*comp, now);
    auto proj = [&](Vec3 p, f32* xy) {
        const Vec4 q = vp * Vec4{p.x, p.y, p.z, 1};
        if (!(q.w > 1e-6f)) return false;
        xy[0] = q.x / q.w;
        xy[1] = q.y / q.w;
        return true;
    };
    // Os eixos da composição (X direita, Y para baixo, Z para dentro), ou os
    // da própria parte já girada (espaço local).
    auto axis = [&](u32 i) {
        if (localSpace) return linear_apply(partWorld, Vec3{i == 0 ? 1.0f : 0.0f, i == 1 ? -1.0f : 0.0f, i == 2 ? -1.0f : 0.0f}).normalized() * length;
        return Vec3{i == 0 ? length : 0, i == 1 ? length : 0, i == 2 ? length : 0};
    };
    return proj(o, out) && proj(o + axis(0), out + 2) && proj(o + axis(1), out + 4) && proj(o + axis(2), out + 6);
}

bool Engine::shape3d_part_move(u64 layerId, u32 part, u32 axis, f32 amount, f32* out) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    const Layer* l = shape_layer(comp, layerId);
    if (!l || !out || axis > 5 || !std::isfinite(amount) || part >= scene3d::kShape3DMaxParts) return false;
    const FrameIndex now = editing_frame_locked();
    const FrameIndex local = l->local_time(now);
    f32 c[scene3d::kShape3DChannels];
    part_channels(*l, part, local, c);
    const Mat4 world = layer_world_3d(*comp, *l, now) * layer_from_shape(l->model);
    Vec3 d{axis == 0 ? amount : 0.0f, axis == 1 ? amount : 0.0f, axis == 2 ? amount : 0.0f};
    if (axis >= 3) {
        const Mat4 partWorld = world * scene3d::shape3d_part_matrix(c, Vec3{});
        const u32 i = axis - 3;
        d = linear_apply(partWorld, Vec3{i == 0 ? 1.0f : 0.0f, i == 1 ? -1.0f : 0.0f, i == 2 ? -1.0f : 0.0f}).normalized() * amount;
    }
    // Passo no mundo → passo no espaço do modelo (onde mora a posição da parte).
    Vec3 dm;
    if (!linear_solve(world, d, dm)) return false;
    out[0] = c[0] + dm.x;
    out[1] = c[1] + dm.y;
    out[2] = c[2] + dm.z;
    return true;
}

namespace {

/// Trilhas do TRANSFORM da camada (ficam no nulo do grupo ao dividir).
/// Opacidade não: o nulo não desenha, então ela vai para as fatias.
bool group_transform_track(TrackProperty p) noexcept {
    switch (p) {
        case TrackProperty::PositionX: case TrackProperty::PositionY: case TrackProperty::PositionZ:
        case TrackProperty::ScaleX: case TrackProperty::ScaleY: case TrackProperty::ScaleZ:
        case TrackProperty::RotationX: case TrackProperty::RotationY: case TrackProperty::RotationZ:
        case TrackProperty::AnchorX: case TrackProperty::AnchorY: case TrackProperty::AnchorZ:
        case TrackProperty::SkewX: case TrackProperty::SkewY:
            return true;
        default:
            return false;
    }
}

} // namespace

Result<u64> Engine::split_shape3d(u64 layerId, u32 axis, u32 count, std::vector<u64>* slices) noexcept {
    std::lock_guard<std::recursive_mutex> importing(sourceImportMutex_);
    u64 session = 0, room = 0; CompositionId composition;
    {
        std::lock_guard<std::mutex> lock(modelMutex_);
        if (!project_) return Status{Errc::InvalidState};
        session = projectSession_; composition = project_->timeline().current(); room = source_asset_room_locked();
    }
    if (slices) slices->clear();
    if (axis > 2 || count < scene3d::kShape3DSplitMin || count > scene3d::kShape3DSplitMax)
        return Status{Errc::InvalidArgument, "eixo ou numero de partes invalido"};
    scene3d::Shape3DSpec spec;
    if (!query_shape3d(layerId, spec)) return Status{Errc::InvalidArgument, "selecione uma forma 3D"};
    if (spec.kind != scene3d::Shape3DKind::Cube) return Status{Errc::InvalidArgument, "so o cubo divide em partes"};
    const std::vector<scene3d::Shape3DSpec> parts = scene3d::split_shape3d_spec(spec, axis, count);
    if (parts.size() != count) return Status{Errc::InvalidArgument, "fatia fina demais"};
    // Malhas e imagens FORA do lock (como em set_shape3d).
    std::vector<std::shared_ptr<const scene3d::SceneAsset>> scenes;
    scenes.reserve(count);
    u64 held = 0;
    for (const scene3d::Shape3DSpec& s : parts) {
        if (room <= held + 4096) return Status{Errc::BudgetExceeded};
        scene3d::ImportResult r = scene3d::build_shape3d(s, [this](const std::string& p) { return resolve_asset_path(p); },
                                                         model_texture_cap(), room - held);
        if (!r.ok()) return Status{Errc::InvalidArgument, "forma 3D sem geometria"};
        held += scene3d::scene_asset_memory_bytes(*r.asset);
        if (held > room) return Status{Errc::BudgetExceeded};
        scenes.emplace_back(std::move(r.asset));
    }

    std::lock_guard<std::mutex> lock(modelMutex_);
    if (!project_ || session != projectSession_ || composition != project_->timeline().current()) return Status{Errc::Cancelled};
    if (!project_) return Status{Errc::InvalidState, "nenhum projeto aberto"};
    // A fila vem ANTES (como em add_null): um desfazer ainda na fila rodaria
    // depois deste passo e desmancharia o grupo pela metade.
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = current_composition();
    const LayerId groupId = LayerId::unpack(layerId);
    Layer* orig = shape_layer(comp, layerId);
    if (!orig) return Status{Errc::InvalidArgument, "selecione uma forma 3D"};
    if (orig->locked) return Status{Errc::InvalidState, "camada bloqueada"};
    const Asset* oldAsset = project_->asset(orig->model.scene);
    scene3d::Shape3DSpec now;
    if (!oldAsset || !scene3d::decode_shape3d(oldAsset->sourcePath, now) || scene3d::encode_shape3d(now) != scene3d::encode_shape3d(spec))
        return Status{Errc::InvalidState, "a forma mudou; tente de novo"};
    if (comp->layers().count() + count > kMaxLayerCount) return Status{Errc::OutOfMemory, "limite de camadas"};
    if (held > source_asset_room_locked()) return Status{Errc::BudgetExceeded};

    history_.before_mutation(*comp, project_->timeline().current(), "dividir forma 3D");
    bump_model_revision_locked();
    ClipChainEdit clipChains(comp);   // o original vira nulo: não é mais base de recorte

    // Cópia do original ANTES de criar camadas (a tabela pode realocar).
    const Layer source = *orig;
    const std::string assetName = oldAsset->name;
    // Nulo com caixa de 100 px centrada no pivô (as alças do palco ficam em
    // cima do cubo). Sem keyframe de âncora, a âncora anda (50, 50) e as
    // fatias andam o mesmo: T(−a′)·T(a′ − a) = T(−a), o quadro não muda.
    const bool anchorKeyed = source.tracks.find(TrackProperty::AnchorX) || source.tracks.find(TrackProperty::AnchorY)
                          || source.tracks.find(TrackProperty::AnchorZ);
    const Vec3 anchorShift = anchorKeyed ? Vec3{0.0f, 0.0f, 0.0f} : Vec3{50.0f, 50.0f, 0.0f};

    // Fatias de trás para a frente: cada cópia entra logo acima do original,
    // então a ordem final fica nulo, fatia 1, fatia 2, ...
    std::vector<u64> ids(count, 0);
    for (u32 k = count; k-- > 0;) {
        const LayerId sid = comp->duplicate_layer(groupId, source.start);
        Layer* s = comp->layer(sid);
        if (!s) return Status{Errc::OutOfMemory, "camada nao criada"};
        const scene3d::SceneAsset& scene = *scenes[k];
        const AssetId assetId = add_shape_asset(*project_, scene, assetName, scene3d::encode_shape3d(parts[k]));
        models_[assetId.pack()] = scenes[k];
        s->name = source.name + " " + std::to_string(k + 1);
        s->start = source.start;
        s->end = source.end;
        s->parent = groupId;
        s->parentBasis = Mat4::identity();
        s->hasParentBasis = false;
        s->threeD = true;
        s->locked = false;
        s->model.scene = assetId;
        s->model.animationClip = -1;
        s->model.pivot = scene.bounds.center();
        // Transform próprio da fatia: só o lugar dela dentro do grupo, no
        // espaço da camada original (px, Y e Z da composição — o mesmo
        // layer_from_model do renderer). Girar/escalar parte do zero.
        const Vec3 d = (s->model.pivot - source.model.pivot) * source.model.unitScale;
        s->transform.position = Vec3{d.x, -d.y, -d.z} + anchorShift;
        s->transform.rotation = Vec3{0.0f, 0.0f, 0.0f};
        s->transform.scale = Vec3{1.0f, 1.0f, 1.0f};
        s->transform.anchor = Vec3{0.0f, 0.0f, 0.0f};
        s->transform.skewX = s->transform.skewY = 0.0f;
        s->tracks.remove_if([](const Track& t) { return group_transform_track(t.property); });
        ids[k] = sid.pack();
    }

    // O original vira o nulo do grupo: mesmo id (quem era filho/alvo dele
    // continua ligado), com o transform e as trilhas de transform.
    Layer* g = comp->layer(groupId);
    if (!g) return Status{Errc::InvalidState, "grupo sumiu"};
    g->kind = LayerKind::Null;
    g->threeD = true;
    g->model = Model3DData{};
    g->effects.clear();
    g->masks.clear();
    g->layerAnimators.clear();
    g->matteSource = LayerId{};
    g->matteMode = MatteMode::None;
    g->transform.opacity = 1.0f;
    g->transform.anchor = g->transform.anchor + anchorShift;
    g->tracks.remove_if([](const Track& t) { return !group_transform_track(t.property); });
    comp->rebuild_draw_order();
    project_->mark_dirty();
    request_render();
    if (slices) *slices = ids;
    return groupId.pack();
}

// =============================================================================
// Mostrar interior (dupla face) e miniatura de material — valem para todo
// objeto 3D (modelo importado, texto 3D e forma 3D), não só para as formas.
// =============================================================================
bool Engine::set_model_interior(u64 layerId, bool on) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = shape_layer(comp, layerId);
    if (!l) return false;
    const ModelInterior mode = on ? ModelInterior::On : ModelInterior::Off;
    if (l->model.interior == mode) return true;
    history_.before_mutation(*comp, project_->timeline().current(), "interior do objeto 3D");
    bump_model_revision_locked();
    l->model.interior = mode;
    project_->mark_dirty();
    request_render();
    return true;
}

i32 Engine::query_model_interior(u64 layerId) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    InlineEditScope inlineScope(*this, layerId);
    const Layer* l = project_ ? shape_layer(current_composition(), layerId) : nullptr;
    if (!l) return -1;
    const auto found = models_.find(l->model.scene.pack());
    const bool shape = found != models_.end() && found->second && found->second->shapeParts;
    return model_interior_visible(l->model.interior, shape) ? 1 : 0;
}

bool Engine::material_preview(u64 layerId, u32 material, u32 size, std::vector<u8>& out) noexcept {
    out.clear();
    if (size < scene3d::kMaterialPreviewMinSize || size > scene3d::kMaterialPreviewMaxSize) return false;
    // O asset fica seguro pelo shared_ptr depois de soltar a trava: a bola lê
    // os pixels do mapa de cor fora dela.
    std::shared_ptr<const scene3d::SceneAsset> asset;
    std::shared_ptr<const ImagePixels> ownImage;   // 0.3.6: textura própria do material (imagem)
    scene3d::MaterialBall ball;
    {
        std::lock_guard<std::mutex> lock(modelMutex_);
        InlineEditScope inlineScope(*this, layerId);
        const Layer* layer = project_ ? shape_layer(current_composition(), layerId) : nullptr;
        if (!layer) return false;
        const auto found = models_.find(layer->model.scene.pack());
        if (found == models_.end() || !found->second || material >= found->second->materials.size()) return false;
        asset = found->second;
        ball = scene3d::material_ball_of(*asset, asset->materials[material]);
        // Os mesmos valores que query_materials mostra e o renderer desenha:
        // ajuste da camada (máscara por canal) e keyframes no instante.
        f32 fields[6]{ball.baseColor.x, ball.baseColor.y, ball.baseColor.z, ball.baseColor.w, ball.metallic, ball.roughness};
        u32 mask = 0;
        for (const MaterialOverride& over : layer->model.materials) {
            if (over.materialIndex != material) continue;
            ball.finishProfile = over.finishProfile;
            const f32 overrides[6]{over.baseColor.x, over.baseColor.y, over.baseColor.z, over.baseColor.w, over.metallic, over.roughness};
            for (u32 p = 0; p < 6; ++p) if (over.mask & (1u << p)) fields[p] = overrides[p];
            mask |= over.mask;
            // Textura do material (imagem): a bola mostra a imagem nova, com a
            // cor branca como no render (salvo cor ajustada à mão).
            if (over.textureImage) {
                if (const auto px = images_.find(over.textureImage); px != images_.end() && px->second
                    && px->second->width) {
                    ownImage = px->second;   // os pixels entram depois da trava
                    ball.imageWidth = ownImage->width;
                    ball.imageHeight = ownImage->height;
                    ball.authoredBaseColorTexture = true;
                    for (u32 p = 0; p < 3; ++p) if (!(over.mask & (1u << p))) fields[p] = 1.0f;
                }
            }
            break;
        }
        const auto local = layer->local_time(editing_frame_locked());
        for (u32 p = 0; p < 6; ++p) {
            if (const Track* track = layer->tracks.find(TrackProperty::MaterialParam, material, p)) {
                fields[p] = track->value_or(local, fields[p]);
                mask |= 1u << p;
            }
        }
        ball.baseColor = Vec4{fields[0], fields[1], fields[2], std::clamp(fields[3], 0.0f, 1.0f)};
        ball.metallic = fields[4];
        ball.roughness = fields[5];
        // Como no renderer: opacidade editada num material opaco mistura, e
        // metal/rugosidade editados ligam a luz de um material unlit.
        if ((mask & 8u) && ball.alphaMode == scene3d::AlphaMode::Opaque && ball.baseColor.w < 1.0f)
            ball.alphaMode = scene3d::AlphaMode::Blend;
        if (mask & 48u) ball.unlit = false;
        // v76: a EMISSÃO ajustada (cor e força) também acende a bola.
        const scene3d::Material& src = asset->materials[material];
        f32 glow[4]{src.emissive.x, src.emissive.y, src.emissive.z, src.emissiveStrength};
        bool glowEdited = false;
        for (const MaterialOverride& over : layer->model.materials) {
            if (over.materialIndex != material) continue;
            for (u32 p = 6; p < kMaterialBaseParamCount; ++p)
                if (over.mask & (1u << p)) { glow[p - 6] = material_override_field(over, p); glowEdited = true; }
            break;
        }
        for (u32 p = 6; p < kMaterialBaseParamCount; ++p)
            if (const Track* track = layer->tracks.find(TrackProperty::MaterialParam, material, p)) {
                glow[p - 6] = track->value_or(local, glow[p - 6]);
                glowEdited = true;
            }
        if (glowEdited)
            ball.emissive = Vec3{glow[0], glow[1], glow[2]} * std::clamp(glow[3], 0.0f, kMaterialEmissionMax);
        ball.surface = scene3d::library_surface(ball.finishProfile);
        ball.lobes = scene3d::neutral_lobes();
        if (layer->model.fileLobes && !ball.finishProfile) ball.surface.filmIor = src.fileFilmIor;
        if (layer->model.fileLobes && !ball.finishProfile)
            for (u32 i = 0; i < scene3d::kMaterialLobeCount; ++i) if (src.fileLobeMask & (1u << i)) ball.lobes[i] = src.fileLobes[i];
        for (const MaterialOverride& over : layer->model.materials) {
            if (over.materialIndex != material) continue;
            for (u32 p = kMaterialBaseParamCount; p < kMaterialParamCount; ++p)
                if (over.mask & (1u << p)) ball.lobes[p - kMaterialBaseParamCount] = material_override_field(over, p);
        }
        for (u32 p = kMaterialBaseParamCount; p < kMaterialParamCount; ++p)
            if (const Track* track = layer->tracks.find(TrackProperty::MaterialParam, material, p))
                ball.lobes[p - kMaterialBaseParamCount] = track->value_or(local, ball.lobes[p - kMaterialBaseParamCount]);
    }
    if (ownImage) {   // pode vir do arquivo: fora da trava do modelo
        ownImage = load_image_pixels(ownImage);
        ball.image = ownImage && !ownImage->rgba.empty() ? ownImage->rgba.data() : nullptr;
    }
    out = scene3d::material_ball_cached(ball, size);
    return !out.empty();
}

bool Engine::apply_text3d_preset(u64 layerId, u32 preset) noexcept {
    scene3d::Text3DSpec spec;
    if (!query_text3d(layerId, spec) || !scene3d::apply_text3d_material_preset(spec, preset)) return false;
    light_metal_preset(layerId, preset);
    return set_text3d(layerId, spec, true).ok();
}

// -----------------------------------------------------------------------------
// 0.5.4 Cartoon: o contorno com keyframe (TrackProperty::Text3DOutline).
// Parado = a receita (Text3DSpec::outlineWidth/outlineColor); com keyframe na
// trilha, o valor no cabeçote é o keyframe (a regra das outras propriedades).
// -----------------------------------------------------------------------------
namespace {
f32 text3d_outline_static(const scene3d::Text3DSpec& s, u32 p) noexcept {
    return p == 0 ? s.outlineWidth : p == 1 ? s.outlineColor.x : p == 2 ? s.outlineColor.y : s.outlineColor.z;
}
f32 text3d_outline_max(u32 p) noexcept { return p == 0 ? scene3d::kText3DOutlineMaxWidth : 1.0f; }
} // namespace

bool Engine::query_text3d_outline(u64 layerId, f32* out) noexcept {
    if (!out) return false;
    scene3d::Text3DSpec spec;
    if (!query_text3d(layerId, spec) || spec.style != scene3d::kText3DStyleCartoon) return false;
    std::lock_guard<std::mutex> lock(modelMutex_);
    InlineEditScope inlineScope(*this, layerId);
    const Composition* comp = project_ ? current_composition() : nullptr;
    const Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    if (!l) return false;
    const FrameIndex local = l->local_time(editing_frame_locked());
    f32 keyed[2]{0.0f, 0.0f};
    for (u32 p = 0; p < 4; ++p) {
        f32 v = text3d_outline_static(spec, p);
        if (const Track* t = l->tracks.find(TrackProperty::Text3DOutline, kInvalidIndex, p); t && !t->keys.empty()) {
            v = t->value_or(local, v);
            f32& k = keyed[p == 0 ? 0 : 1];
            k = std::max(k, t->find_exact(local) != kInvalidIndex ? 2.0f : 1.0f);
        }
        out[p] = std::clamp(v, 0.0f, text3d_outline_max(p));
    }
    out[4] = keyed[0];
    out[5] = keyed[1];
    return true;
}

bool Engine::set_text3d_outline(u64 layerId, u32 param, f32 value) noexcept {
    if (param > 3 || !std::isfinite(value)) return false;
    const f32 v = std::clamp(value, 0.0f, text3d_outline_max(param));
    scene3d::Text3DSpec spec;
    if (!query_text3d(layerId, spec) || spec.style != scene3d::kText3DStyleCartoon) return false;
    {
        std::lock_guard<std::mutex> lock(modelMutex_);
        drain_commands_locked();
        InlineEditScope inlineScope(*this, layerId, true);
        Composition* comp = project_ ? current_composition() : nullptr;
        Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
        if (!l || l->locked) return false;
        Track* t = l->tracks.find(TrackProperty::Text3DOutline, kInvalidIndex, param);
        if (t && t->has_expression()) return false;
        if (t && !t->keys.empty()) {
            // Com keyframe: o valor vira (ou troca) o keyframe no cabeçote.
            const FrameIndex local = l->local_time(editing_frame_locked());
            history_.before_mutation(*comp, project_->timeline().current(), "contorno do texto 3D");
            if (const u32 at = t->find_exact(local); at != kInvalidIndex) t->keys[at].value = v;
            else (void)t->set(local, v, Interpolation::Linear);
            bump_model_revision_locked();
            comp->touch();
            project_->mark_dirty();
            request_render();
            return true;
        }
    }
    // Sem keyframe: a receita (malha em cache; só o material muda).
    if (param == 0) spec.outlineWidth = v;
    else if (param == 1) spec.outlineColor.x = v;
    else if (param == 2) spec.outlineColor.y = v;
    else spec.outlineColor.z = v;
    return set_text3d(layerId, spec).ok();
}

bool Engine::toggle_text3d_outline_key(u64 layerId, u32 group) noexcept {
    if (group > 1) return false;
    scene3d::Text3DSpec spec;
    if (!query_text3d(layerId, spec) || spec.style != scene3d::kText3DStyleCartoon) return false;
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    if (!l || l->locked) return false;
    const u32 first = group == 0 ? 0u : 1u, last = group == 0 ? 0u : 3u;
    const FrameIndex local = l->local_time(editing_frame_locked());
    bool keyHere = false;
    for (u32 p = first; p <= last; ++p) {
        const Track* t = l->tracks.find(TrackProperty::Text3DOutline, kInvalidIndex, p);
        if (t && t->has_expression()) return false;
        keyHere = keyHere || (t && t->find_exact(local) != kInvalidIndex);
    }
    history_.before_mutation(*comp, project_->timeline().current(),
                             keyHere ? "tirar keyframe do contorno" : "keyframe do contorno");
    for (u32 p = first; p <= last; ++p) {
        Track* t = l->tracks.find(TrackProperty::Text3DOutline, kInvalidIndex, p);
        if (keyHere) {
            if (t) (void)t->remove(local);
        } else {
            // O valor do keyframe novo = o que a prévia mostra ali.
            const f32 v = t && !t->keys.empty() ? t->value_or(local, text3d_outline_static(spec, p)) : text3d_outline_static(spec, p);
            Track& nt = l->tracks.get_or_create(TrackProperty::Text3DOutline, kInvalidIndex, p);
            nt.staticValue = text3d_outline_static(spec, p);
            (void)nt.set(local, std::clamp(v, 0.0f, text3d_outline_max(p)), Interpolation::Linear);
        }
    }
    // Trilha sem keyframe some (o valor parado volta a ser o da receita).
    l->tracks.remove_if([](const Track& t) { return t.property == TrackProperty::Text3DOutline && t.keys.empty() && !t.has_expression(); });
    bump_model_revision_locked();
    comp->touch();
    project_->mark_dirty();
    request_render();
    return true;
}

bool Engine::apply_image3d_preset(u64 layerId, u32 preset) noexcept {
    scene3d::Image3DSpec spec;
    if (!query_image3d(layerId, spec) || !scene3d::apply_image3d_material_preset(spec, preset)) return false;
    light_metal_preset(layerId, preset);
    return set_image3d(layerId, spec).ok();
}

void Engine::light_metal_preset(u64 layerId, u32 preset) noexcept {
    const bool metal = preset == 0 || preset == 1 || preset == 2 || preset == 6;
    bool bare = false;
    {
        std::lock_guard<std::mutex> lock(modelMutex_);
        InlineEditScope inlineScope(*this, layerId, true);
        const Composition* comp = project_ ? current_composition() : nullptr;
        const Layer* layer = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
        // Sem estúdio, sem HDRI da cena e sem ambiente próprio do objeto.
        bare = comp && layer && comp->environment().studioPreset == 0 && !comp->environment().hdri.valid()
            && layer->environmentSource == 0;
    }
    if (metal && bare)
        (void)set_studio_environment(static_cast<u32>(scene3d::StudioPreset::ChromeStudio));
}

bool Engine::text3d_preset_preview(u32 preset, u32 size, std::vector<u8>& out) noexcept {
    out.clear();
    scene3d::MaterialBall ball;
    if (!scene3d::text3d_preset_ball(preset, ball)) return false;
    out = scene3d::material_ball_cached(ball, size);
    return !out.empty();
}

} // namespace aurea
