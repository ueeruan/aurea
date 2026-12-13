// =============================================================================
//  Aurea / engine / EngineTerrain.cpp
//
//  API do TERRENO 3D (scene3d/Terrain.hpp, 1.1.5). O mesmo caminho da Imagem
//  3D: a receita fica no asset, a malha e as texturas são geradas FORA da
//  trava do modelo e a edição troca o asset (o antigo fica para o desfazer).
//
//  Gestos (arrasto de controle ou pincelada): a primeira chamada com
//  `continuing = false` tira o passo de desfazer e cria o asset do gesto; as
//  seguintes (`continuing = true`) reescrevem ESSE asset no lugar — um gesto
//  longo não enche o projeto de receitas nem a pilha de desfazer.
//
//  As pontes chamam isto fora da thread da interface (gerar 512² com erosão e
//  assar as texturas leva de dezenas a centenas de ms num celular).
// =============================================================================
#include "aurea/Engine.hpp"

#include "aurea/project/FileIO.hpp"
#include "aurea/scene3d/ModelBudget.hpp"
#include "aurea/scene3d/StudioEnvironment.hpp"
#include "aurea/scene3d/Terrain.hpp"

#include <algorithm>
#include <cmath>

namespace aurea {
namespace {

AssetId add_terrain_asset(Project& project, const scene3d::SceneAsset& scene, std::string name, std::string source) {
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

/// 1.2.0: o clipe "Ondas" da água (alvos de morph) toca sozinho; sem água animada, nenhum.
i32 terrain_clip(const scene3d::SceneAsset& scene) noexcept { return scene.animations.empty() ? -1 : 0; }

Status terrain_failure(const scene3d::ImportResult& r) noexcept {
    if (r.error == scene3d::ImportError::TooHeavy || r.error == scene3d::ImportError::OutOfMemory)
        return Status{Errc::BudgetExceeded, "terreno grande demais para este aparelho"};
    return Status{Errc::InvalidArgument, "terreno sem geometria"};
}

} // namespace

u32 Engine::terrain_max_resolution() const noexcept {
    return low_memory_device() ? scene3d::kTerrainLowMemoryResolution : scene3d::kTerrainMaxResolution;
}

Result<u64> Engine::add_terrain(u32 preset, const char* name) noexcept {
    if (preset >= scene3d::kTerrainPresetCount) return Status{Errc::InvalidArgument, "preset de terreno desconhecido"};
    std::lock_guard<std::recursive_mutex> importing(sourceImportMutex_);
    scene3d::TerrainSpec spec = scene3d::default_terrain(static_cast<scene3d::TerrainPreset>(preset));
    // Aparelho de pouca memória: malha 256² e texturas 1K (já são o padrão).
    spec.resolution = std::min(spec.resolution, terrain_max_resolution());
    scene3d::sanitize_terrain(spec, terrain_max_resolution());
    if (low_memory_device()) spec.textureSize = std::min(spec.textureSize, 1024u);
    u64 session = 0, room = 0; CompositionId composition;
    {
        std::lock_guard<std::mutex> lock(modelMutex_);
        drain_commands_locked();
        if (!project_) return Status{Errc::InvalidState};
        session = projectSession_; composition = project_->timeline().current();
        // 1.1.5 (bug: pôr, apagar e pôr o terreno de novo dava "memória"): a malha
        // e as texturas de um terreno apagado ficavam contando no espaço do 3D até
        // ele zerar. Malhas de receita sem camada saem ANTES de medir o espaço (o
        // desfazer gera de novo pela receita).
        release_unused_text3d_models_locked();
        room = text3d_room_locked();
        if (room < 4096) return Status{Errc::BudgetExceeded};
    }
    // 1.2.0: pouca memória gera a superfície em qualidade Baixa (a receita guarda a escolhida).
    scene3d::TerrainSpec buildSpec = spec;
    if (low_memory_device()) buildSpec.surfaceQuality = 0;
    scene3d::ImportResult r = scene3d::build_terrain(buildSpec, [this](const std::string& p) { return resolve_asset_path(p); },
                                                     model_texture_cap(), room);
    if (!r.ok()) return terrain_failure(r);
    std::shared_ptr<const scene3d::SceneAsset> scene(std::move(r.asset));
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    Composition* comp = project_ ? current_composition() : nullptr;
    if (!comp) return Status{Errc::InvalidState, "nenhum projeto aberto"};
    if (session != projectSession_ || composition != project_->timeline().current()) return Status{Errc::Cancelled};
    if (scene3d::scene_asset_memory_bytes(*scene) > text3d_room_locked()) return Status{Errc::BudgetExceeded};
    const std::string label = name && *name ? std::string(name) : std::string("Terreno 3D");
    history_.before_mutation(*comp, project_->timeline().current(), "terreno 3D");
    bump_model_revision_locked();
    const AssetId assetId = add_terrain_asset(*project_, *scene, label, scene3d::encode_terrain(spec));
    models_[assetId.pack()] = scene;
    const LayerId lid = comp->add_layer(LayerKind::Model3D, label);
    Layer* l = comp->layer(lid);
    if (!l) return Status{Errc::OutOfMemory, "camada nao criada"};
    l->threeD = true;
    l->model.scene = assetId;
    l->model.animationClip = terrain_clip(*scene);
    l->start = FrameIndex{std::max<i64>(0, playback_.current().value)};
    l->end = FrameIndex{new_layer_end_locked(comp, l, l->start.value)};
    if (l->end.value > comp->duration().value) {
        comp->set_duration(l->end); configure_playback_locked(comp);
    }
    const f32 w = static_cast<f32>(comp->width()), h = static_cast<f32>(comp->height());
    // O lado do terreno ocupa ~90 % da largura; o pivô é o centro da BASE (a
    // camada não pula quando as alturas mudam). Inclinado para mostrar o relevo.
    l->model.unitScale = 0.9f * std::min(w, h * 1.4f) / spec.size;
    l->model.pivot = Vec3{0.0f, 0.0f, 0.0f};
    l->transform.position = Vec3{w * 0.5f, h * 0.56f, 0.0f};
    l->transform.rotation = Vec3{kTerrainTiltDegrees, 0.0f, 0.0f};
    l->transform.scale = Vec3{1.0f, 1.0f, 1.0f};
    // Sem ambiente nenhum o relevo sai chapado: liga o estúdio (mesmo passo de desfazer).
    if (comp->environment().studioPreset == 0 && !comp->environment().hdri.valid())
        comp->environment().studioPreset = static_cast<u32>(scene3d::StudioPreset::ChromeStudio);
    terrainGestureAsset_ = assetId;
    terrainGestureLayer_ = 0;   // a criação é um passo próprio
    project_->mark_dirty();
    request_render();
    return lid.pack();
}

Status Engine::set_terrain(u64 layerId, const scene3d::TerrainSpec& in, bool continuing, bool fastPreview, bool draftTextures) noexcept {
    std::lock_guard<std::recursive_mutex> importing(sourceImportMutex_);
    scene3d::TerrainSpec spec = in;
    scene3d::sanitize_terrain(spec, terrain_max_resolution());
    // Pouca memória: texturas até 1K (a malha já para em 256²).
    if (low_memory_device()) spec.textureSize = std::min(spec.textureSize, 1024u);
    AssetId previous;
    std::shared_ptr<const scene3d::SceneAsset> current;
    u64 session = 0, room = 0; CompositionId composition;
    {
        std::lock_guard<std::mutex> lock(modelMutex_);
        drain_commands_locked();
        InlineEditScope inlineScope(*this, layerId, true);
        Composition* comp = project_ ? current_composition() : nullptr;
        const Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
        if (!l || l->kind != LayerKind::Model3D) return Status{Errc::InvalidArgument, "selecione um terreno 3D"};
        if (l->locked) return Status{Errc::InvalidState, "camada bloqueada"};
        const Asset* a = project_->asset(l->model.scene);
        if (!a || !scene3d::is_terrain_source(a->sourcePath)) return Status{Errc::InvalidArgument, "selecione um terreno 3D"};
        previous = l->model.scene;
        if (const auto it = models_.find(previous.pack()); it != models_.end()) current = it->second;
        session = projectSession_; composition = project_->timeline().current();
        const u64 replacedBefore = replaced_text3d_bytes_locked(previous);
        release_unused_text3d_models_locked();   // 1.1.5: antes de medir (ver add_terrain)
        room = text3d_room_locked() + replacedBefore;
        if (room < 4096) return Status{Errc::BudgetExceeded, "memoria de imagens e modelos do projeto esgotada"};
    }
    scene3d::TerrainSpec buildSpec = spec;
    if (low_memory_device()) buildSpec.surfaceQuality = 0;   // 1.2.0: fallback do aparelho fraco
    scene3d::ImportResult r = scene3d::build_terrain(buildSpec, [this](const std::string& p) { return resolve_asset_path(p); },
                                                     model_texture_cap(), room, fastPreview ? current.get() : nullptr,
                                                     draftTextures ? 512u : 0u);
    if (!r.ok()) return terrain_failure(r);
    std::shared_ptr<const scene3d::SceneAsset> scene(std::move(r.asset));
    std::lock_guard<std::mutex> lock(modelMutex_);
    if (!project_ || session != projectSession_ || composition != project_->timeline().current()) return Errc::Cancelled;
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = current_composition();
    Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    if (!l || l->kind != LayerKind::Model3D || l->model.scene != previous) return Errc::Cancelled;
    if (l->locked) return Status{Errc::InvalidState, "camada bloqueada"};
    Asset* old = project_->asset(l->model.scene);
    if (!old || !scene3d::is_terrain_source(old->sourcePath)) return Errc::InvalidArgument;
    const u64 meshBytes = scene3d::scene_asset_memory_bytes(*scene);
    const u64 replaced = replaced_text3d_bytes_locked(l->model.scene);
    if (meshBytes > text3d_room_locked() + replaced) release_unused_text3d_models_locked();
    if (meshBytes > text3d_room_locked() + replaced) return Status{Errc::BudgetExceeded, "memoria de imagens e modelos do projeto esgotada"};
    std::string source = scene3d::encode_terrain(spec);
    const bool inPlace = continuing && terrainGestureAsset_ == previous && terrainGestureLayer_ == layerId;
    bump_model_revision_locked();
    if (inPlace) {
        // Mesmo gesto: o asset nasceu depois do passo de desfazer; reescrever é seguro.
        old->sourcePath = std::move(source);
        old->model.triangleCount = scene->stats.triangles;
        old->model.materialCount = scene->stats.materials;
        old->model.meshCount = scene->stats.meshes;
        models_[previous.pack()] = scene;
        l->model.animationClip = terrain_clip(*scene);
    } else {
        history_.before_mutation(*comp, project_->timeline().current(), "editar terreno 3D");
        const bool dropReplaced = meshBytes > text3d_room_locked();
        const AssetId assetId = add_terrain_asset(*project_, *scene, old->name, std::move(source));
        models_[assetId.pack()] = scene;
        l->model.scene = assetId;
        l->model.animationClip = terrain_clip(*scene);
        terrainGestureAsset_ = assetId;
        terrainGestureLayer_ = layerId;
        if (dropReplaced) release_unused_text3d_models_locked();   // o desfazer refaz pela receita
    }
    project_->mark_dirty();
    request_render();
    return OkStatus;
}

bool Engine::query_terrain(u64 layerId, scene3d::TerrainSpec& out) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    InlineEditScope inlineScope(*this, layerId);
    Composition* comp = project_ ? current_composition() : nullptr;
    const Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    if (!l || l->kind != LayerKind::Model3D) return false;
    const Asset* a = project_->asset(l->model.scene);
    return a && scene3d::decode_terrain(a->sourcePath, out);
}

Status Engine::apply_terrain_preset(u64 layerId, u32 preset) noexcept {
    if (preset >= scene3d::kTerrainPresetCount) return Errc::InvalidArgument;
    scene3d::TerrainSpec spec;
    if (!query_terrain(layerId, spec)) return Status{Errc::InvalidArgument, "selecione um terreno 3D"};
    scene3d::apply_terrain_preset(spec, static_cast<scene3d::TerrainPreset>(preset));
    return set_terrain(layerId, spec);
}

Status Engine::terrain_sculpt(u64 layerId, u32 op, const f32* uv, u32 count, f32 radius, f32 strength, u32 phase) noexcept {
    if (op >= static_cast<u32>(scene3d::TerrainSculptOp::Count) || phase > 2 || (count && !uv)) return Errc::InvalidArgument;
    scene3d::TerrainSpec spec;
    if (!query_terrain(layerId, spec)) return Status{Errc::InvalidArgument, "selecione um terreno 3D"};
    const auto resolve = [this](const std::string& p) { return resolve_asset_path(p); };
    const auto sculptOp = static_cast<scene3d::TerrainSculptOp>(op);
    if (phase == 0 && count) terrainFlattenTarget_ = scene3d::terrain_height_at(spec, uv[0], uv[1], resolve);
    const bool changed = count && scene3d::terrain_sculpt(spec, sculptOp, uv, count, radius, strength, terrainFlattenTarget_, resolve);
    // O começo sem mudança ainda abre o gesto (o passo de desfazer é dele);
    // o fim sem mudança ainda assa as texturas que o arrasto adiou.
    if (!changed && phase == 1) return OkStatus;
    return set_terrain(layerId, spec, phase != 0, phase != 2);
}

Status Engine::terrain_paint(u64 layerId, u32 slot, bool erase, const f32* uv, u32 count, f32 radius, f32 strength,
                             f32 softness, u32 phase) noexcept {
    if (slot >= scene3d::kTerrainSlots || phase > 2 || (count && !uv)) return Errc::InvalidArgument;
    scene3d::TerrainSpec spec;
    if (!query_terrain(layerId, spec)) return Status{Errc::InvalidArgument, "selecione um terreno 3D"};
    const bool changed = count && scene3d::terrain_paint(spec, slot, erase, uv, count, radius, strength, softness);
    // Igual ao esculpir: o começo abre o gesto (desfazer), o arrasto mostra num
    // assado rápido (lado menor — a tinta aparece enquanto pinta) e o fim assa inteiro.
    if (!changed && phase == 1) return OkStatus;
    return set_terrain(layerId, spec, phase != 0, false, phase == 1);
}

Status Engine::set_terrain_heightmap(u64 layerId, const char* path) noexcept {
    scene3d::TerrainSpec spec;
    if (!query_terrain(layerId, spec)) return Status{Errc::InvalidArgument, "selecione um terreno 3D"};
    if (!path || !*path) {
        spec.heightmapPath.clear();
    } else {
        std::vector<f32> heights;
        u32 side = 0;
        if (!scene3d::load_terrain_heightmap(path, heights, side)) return Status{Errc::UnsupportedFormat, "mapa de altura ilegivel"};
        if (spec.heightmapPath.empty()) spec.heightmapMix = 1.0f;
        spec.heightmapPath = store_asset_path(path);
    }
    return set_terrain(layerId, spec);
}

Status Engine::export_terrain_heightmap(u64 layerId, const char* path, u32 format) noexcept {
    if (!path || !*path || format > 1) return Errc::InvalidArgument;
    scene3d::TerrainSpec spec;
    if (!query_terrain(layerId, spec)) return Status{Errc::InvalidArgument, "selecione um terreno 3D"};
    scene3d::sanitize_terrain(spec, terrain_max_resolution());
    const std::vector<f32> heights = scene3d::generate_terrain_heights(spec, [this](const std::string& p) { return resolve_asset_path(p); });
    std::vector<u8> bytes;
    if (!scene3d::encode_terrain_heightmap(heights, spec.resolution, static_cast<scene3d::TerrainHeightmapFormat>(format), bytes))
        return Errc::InvalidState;
    return fileio::write_atomic(path, bytes.data(), bytes.size());
}

Status Engine::set_terrain_material_map(u64 layerId, u32 slot, u32 map, const char* path) noexcept {
    if (slot >= scene3d::kTerrainSlots || map >= scene3d::kShapePbrMapsPerSet) return Errc::InvalidArgument;
    scene3d::TerrainSpec spec;
    if (!query_terrain(layerId, spec)) return Status{Errc::InvalidArgument, "selecione um terreno 3D"};
    spec.slots[slot].maps[map] = path && *path ? store_asset_path(path) : std::string{};
    return set_terrain(layerId, spec);
}

Status Engine::reset_terrain(u64 layerId, u32 what) noexcept {
    scene3d::TerrainSpec spec;
    if (!query_terrain(layerId, spec)) return Status{Errc::InvalidArgument, "selecione um terreno 3D"};
    switch (what) {
        case 0: spec.delta.clear(); break;
        case 1: spec.mask.clear(); break;
        case 2: spec.heightmapPath.clear(); break;
        case 3: for (auto& slot : spec.slots) for (auto& m : slot.maps) m.clear(); break;
        case 4: for (auto& layer : spec.paint) layer.clear(); break;   // 1.2.0 (F6)
        default: return Errc::InvalidArgument;
    }
    return set_terrain(layerId, spec);
}

std::vector<u8> Engine::terrain_preview(u64 layerId, u32 size) noexcept {
    scene3d::TerrainSpec spec;
    if (!query_terrain(layerId, spec)) return {};
    scene3d::sanitize_terrain(spec, terrain_max_resolution());
    return scene3d::terrain_preview(spec, size, [this](const std::string& p) { return resolve_asset_path(p); });
}

} // namespace aurea
