// =============================================================================
//  Aurea / engine / EngineMedia.cpp
//
//  "Substituir mídia", o caminho do arquivo de origem para "Informações da
//  mídia" e a lista de mídias de um projeto fechado (arquivo do projeto).
//
//  Substituir troca SÓ a fonte: a camada continua a mesma (id, transform,
//  keyframes, efeitos, máscaras, tempo, pai, linha). A mídia nova cabe na
//  caixa da antiga — a pessoa troca o clipe e o enquadramento continua —, e
//  o que mora no espaço da camada (âncora, máscaras) anda na proporção.
// =============================================================================
#include "aurea/Engine.hpp"
#include "aurea/core/Log.hpp"
#include "aurea/effects/Palette.hpp"
#include "aurea/media/ImageResample.hpp"
#include "aurea/media/SourceWindow.hpp"
#include "aurea/scene3d/PartEffects.hpp"
#include "aurea/scene3d/SceneAsset.hpp"
#include "stb_image.h"   // a implementação mora no GltfImporter.cpp
#include "tracking/AnalysisDecode.hpp"

#include <algorithm>
#include <cstdio>
#include <cmath>
#include <numeric>

namespace aurea {
namespace {
// 0.5.3: o cache de LUTs do motor (as tabelas já lidas do .cube) era apagado INTEIRO
// ao chegar a 8 entradas. Com mais de 8 LUTs no projeto, cada uma voltava a ser lida
// e interpretada do disco (até 32 MB de texto) pelo render, no preparo do quadro, com
// o modelo travado. Agora só sai o necessário para caber num teto em bytes; primeiro
// as tabelas que mais ninguém segura (use_count 1), depois as outras. O pior caso de
// memória é o de antes (8 tabelas de 65^3 = 35 MB); o caso comum (33^3, 575 KB cada)
// deixa de despejar.
constexpr usize kCubeLutCacheBytes = 32u << 20;
constexpr usize kCubeLutCacheEntries = 256;
void make_cube_lut_room(std::unordered_map<u64, std::shared_ptr<const CubeLut>>& cache, const std::shared_ptr<const CubeLut>& incoming) {
    const auto bytes_of = [](const std::shared_ptr<const CubeLut>& c) {
        return c ? c->values.size() * sizeof(Vec4) : usize{0};
    };
    usize total = bytes_of(incoming);
    for (const auto& entry : cache) total += bytes_of(entry.second);
    for (int pass = 0; pass < 2; ++pass) {
        for (auto it = cache.begin(); it != cache.end() && (total > kCubeLutCacheBytes || cache.size() >= kCubeLutCacheEntries);) {
            if (pass == 0 && it->second && it->second.use_count() > 1) { ++it; continue; }
            total -= std::min(total, bytes_of(it->second));
            it = cache.erase(it);
        }
    }
}
} // namespace

std::shared_ptr<const CubeLut> Engine::cube_lookup(void* context, AssetId id) {
    auto& engine = *static_cast<Engine*>(context);
    if (auto it = engine.cubeLuts_.find(id.pack()); it != engine.cubeLuts_.end()) return it->second;
    const Asset* asset = engine.project_ ? engine.project_->asset(id) : nullptr;
    if (!asset || asset->kind != AssetKind::Lut) return {};
    auto parsed = read_color_table(engine.resolve_asset_path(asset->sourcePath));
    auto data = parsed.ok() ? std::make_shared<const CubeLut>(std::move(*parsed)) : nullptr;
    make_cube_lut_room(engine.cubeLuts_, data);
    engine.cubeLuts_[id.pack()] = data;
    return data;
}

Status Engine::import_color_lut(u64 layerId, u32 effectId, const char* path) noexcept {
    if (!path || !*path) return Errc::InvalidArgument;
    // .cube = LUT do efeito LUT; PNG/JPG/.gpl/.hex = paleta do Palettize.
    const bool palette = is_palette_path(path);
    auto parsed = read_color_table(path);
    if (!parsed.ok()) return parsed.status();
    const u32 type = effect_type_id(palette ? "aurea.color.palettize" : effect_keys::kCubeLut);
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* layer = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    if (!layer || layer->locked) return Errc::InvalidState;
    auto effect = std::find_if(layer->effects.begin(), layer->effects.end(), [&](const EffectInstance& e) {
        return e.id == effectId && (e.type == type || (!palette && effect_keys::is_color_grade(e.type)));
    });
    // Correção de cor (0.3.0): a LUT criativa e os campos escondidos dela
    // (tamanho, dimensões, domínio) moram no fim dos parâmetros.
    const bool grade = effect != layer->effects.end() && effect_keys::is_color_grade(effect->type);
    const u32 base = grade ? effect_keys::kColorGradeLutParam : 0u;
    if (effect == layer->effects.end() || effect->params.size() < (palette ? 2u : base + 6u)) return Errc::NotFound;
    history_.before_mutation(*comp, project_->timeline().current(), palette ? "importar paleta" : "importar LUT");
    Asset asset; asset.kind = AssetKind::Lut;
    asset.sourcePath = store_asset_path(path);
    asset.name = path;
    if (const usize slash = asset.name.find_last_of("/\\"); slash != std::string::npos) asset.name.erase(0, slash + 1);
    const AssetId id = project_->add_asset(std::move(asset));
    if (palette) {
        // Palettize: [0] paleta (5 = importada), [1] o arquivo.
        effect->params[1].constant.ref = id.pack();
        effect->params[0].constant = ParamValue::scalar(5.0f);
        {
            auto table = std::make_shared<const CubeLut>(std::move(*parsed));
            make_cube_lut_room(cubeLuts_, table);
            cubeLuts_[id.pack()] = std::move(table);
        }
        bump_model_revision_locked();
        project_->mark_dirty(); request_render(); return OkStatus;
    }
    effect->params[base + 0].constant.ref = id.pack();
    effect->params[base + 2].constant = ParamValue::scalar(static_cast<f32>(parsed->size));
    effect->params[base + 3].constant = ParamValue::scalar(static_cast<f32>(parsed->dimensions));
    const Vec3 lo = parsed->domainMin, hi = parsed->domainMax;
    effect->params[base + 4].constant = ParamValue::vec3(lo.x, lo.y, lo.z);
    effect->params[base + 5].constant = ParamValue::vec3(hi.x, hi.y, hi.z);
    {
        auto table = std::make_shared<const CubeLut>(std::move(*parsed));
        make_cube_lut_room(cubeLuts_, table);
        cubeLuts_[id.pack()] = std::move(table);
    }
    bump_model_revision_locked();
    project_->mark_dirty(); request_render(); return OkStatus;
}

namespace {
/// A imagem do arquivo em RGBA8: o decodificador da plataforma ou, sem ele
/// (testes no PC), PNG/JPEG pelo stb. Falso = ilegível ou fora dos limites.
/// `fromLoader` = saiu do decodificador da plataforma: o cache pode reler igual.
bool decode_image_file(ImageLoaderFn loader, void* context, const std::string& resolved, ImagePixels& px, bool& fromLoader) {
    bool decoded = loader && loader(resolved.c_str(), px, context);
    fromLoader = decoded;
    if (!decoded) {
        std::vector<u8> file;
        if (std::FILE* f = std::fopen(resolved.c_str(), "rb")) {
            std::fseek(f, 0, SEEK_END);
            const long bytes = std::ftell(f);
            std::fseek(f, 0, SEEK_SET);
            if (bytes > 0 && bytes < (256l << 20)) {
                file.resize(static_cast<usize>(bytes));
                if (std::fread(file.data(), 1, file.size(), f) != file.size()) file.clear();
            }
            std::fclose(f);
        }
        int w = 0, h = 0, n = 0;
        if (stbi_uc* data = file.empty() ? nullptr
                          : stbi_load_from_memory(file.data(), static_cast<int>(file.size()), &w, &h, &n, 4)) {
            if (w > 0 && h > 0) {
                px.width = static_cast<u32>(w);
                px.height = static_cast<u32>(h);
                try { px.rgba.assign(data, data + static_cast<usize>(w) * static_cast<usize>(h) * 4u); }
                catch (const std::bad_alloc&) { px.rgba.clear(); }
                decoded = !px.rgba.empty();
            }
            stbi_image_free(data);
        }
    }
    return decoded && px.width > 0 && px.height > 0 && px.width <= 16384 && px.height <= 16384
        && px.rgba.size() == static_cast<usize>(px.width) * px.height * 4u;
}

/// O objeto 3D e o material `material` dele (o asset tem esse material).
Layer* textured_model(Composition* comp, u64 layerId, u32 material,
                      const std::unordered_map<u64, std::shared_ptr<const scene3d::SceneAsset>>& models) noexcept {
    Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    if (!l || l->kind != LayerKind::Model3D) return nullptr;
    const auto it = models.find(l->model.scene.pack());
    if (it == models.end() || !it->second || material >= it->second->materials.size() || material >= 4096) return nullptr;
    return l;
}

/// O ajuste do material (criado sem nenhum fator: só a textura muda).
MaterialOverride& material_override(Layer& l, u32 material) {
    for (MaterialOverride& over : l.model.materials) if (over.materialIndex == material) return over;
    MaterialOverride over;
    over.materialIndex = material;
    l.model.materials.push_back(over);
    return l.model.materials.back();
}
} // namespace

Status Engine::set_effect_image(u64 layerId, u32 effectId, const char* path) noexcept {
    if (!path || !*path) return Errc::InvalidArgument;
    // Decodifica fora do lock do modelo (um JPEG grande custa dezenas de ms).
    ImagePixels px;
    const std::string resolved = resolve_asset_path(path);
    bool decoded = config_.imageLoader && config_.imageLoader(resolved.c_str(), px, config_.imageLoaderContext);
    const bool fromLoader = decoded;
    if (!decoded) {
        // Sem decodificador da plataforma (testes no PC): PNG/JPEG pelo stb.
        std::vector<u8> file;
        if (std::FILE* f = std::fopen(resolved.c_str(), "rb")) {
            std::fseek(f, 0, SEEK_END);
            const long bytes = std::ftell(f);
            std::fseek(f, 0, SEEK_SET);
            if (bytes > 0 && bytes < (256l << 20)) {
                file.resize(static_cast<usize>(bytes));
                if (std::fread(file.data(), 1, file.size(), f) != file.size()) file.clear();
            }
            std::fclose(f);
        }
        int w = 0, h = 0, n = 0;
        if (stbi_uc* data = file.empty() ? nullptr
                          : stbi_load_from_memory(file.data(), static_cast<int>(file.size()), &w, &h, &n, 4)) {
            if (w > 0 && h > 0) {
                px.width = static_cast<u32>(w);
                px.height = static_cast<u32>(h);
                try { px.rgba.assign(data, data + static_cast<usize>(w) * static_cast<usize>(h) * 4u); }
                catch (const std::bad_alloc&) { px.rgba.clear(); }
                decoded = !px.rgba.empty();
            }
            stbi_image_free(data);
        }
    }
    if (!decoded || px.width == 0 || px.height == 0 || px.width > 16384 || px.height > 16384
        || px.rgba.size() != static_cast<usize>(px.width) * px.height * 4u)
        return Status{Errc::InvalidArgument, "imagem ilegivel"};
    std::lock_guard<std::recursive_mutex> importing(sourceImportMutex_);
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* layer = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    if (!layer || layer->locked) return Errc::InvalidState;
    auto effect = std::find_if(layer->effects.begin(), layer->effects.end(), [&](const EffectInstance& e) {
        return e.id == effectId && e.type == effect_type_id(effect_keys::kPart3DTexture);
    });
    if (effect == layer->effects.end() || effect->params.size() < 2) return Errc::NotFound;
    if (px.rgba.capacity() + sizeof(px) > source_asset_room_locked())
        return Status{Errc::BudgetExceeded, "memoria de imagens e modelos do projeto esgotada"};
    history_.before_mutation(*comp, project_->timeline().current(), "imagem da textura 3D");
    Asset asset;
    asset.kind = AssetKind::Image;
    asset.sourcePath = store_asset_path(path);
    asset.name = path;
    if (const usize slash = asset.name.find_last_of("/\\"); slash != std::string::npos) asset.name.erase(0, slash + 1);
    asset.originalFilename = asset.name;
    asset.video.width = px.width;
    asset.video.height = px.height;
    const AssetId id = project_->add_asset(std::move(asset));
    images_[id.pack()] = fromLoader ? hold_image_locked(std::move(px), store_asset_path(path), false)
                                    : std::make_shared<const ImagePixels>(std::move(px));
    effect->params[1].constant.ref = id.pack();
    bump_model_revision_locked();
    project_->mark_dirty();
    request_render();
    return OkStatus;
}

std::string Engine::effect_image_name(u64 layerId, u32 effectId) const noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    const Composition* comp = project_ ? project_->timeline().composition(project_->timeline().current()) : nullptr;
    if (comp && inlineEditLayer_.load() == layerId) {
        const Layer* group = comp->layer(LayerId::unpack(inlineEditGroup_.load()));
        comp = group && group->kind == LayerKind::Composition
            && group->nested.composition.pack() == inlineEditInner_.load()
            ? project_->timeline().composition(group->nested.composition) : nullptr;
    }
    const Layer* layer = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    if (!layer) return {};
    for (const auto& e : layer->effects) {
        if (e.id != effectId || e.type != effect_type_id(effect_keys::kPart3DTexture) || e.params.size() < 2) continue;
        const Asset* asset = project_->asset(AssetId::unpack(e.params[1].constant.ref));
        return asset ? asset->name : std::string{};
    }
    return {};
}

std::vector<std::string> Engine::model_part_names(u64 layerId, bool includeJoints) noexcept {
    std::vector<std::string> names;
    std::lock_guard<std::mutex> lock(modelMutex_);
    InlineEditScope inlineScope(*this, layerId);
    const Composition* comp = project_ ? current_composition() : nullptr;
    const Layer* layer = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    if (!layer || layer->kind != LayerKind::Model3D) return names;
    const auto it = models_.find(layer->model.scene.pack());
    if (it == models_.end() || !it->second) return names;
    scene3d::part_names(*it->second, names, includeJoints);
    return names;
}

// =============================================================================
// TEXTURA DO MATERIAL (0.3.6, v52): a imagem de cor de um material do objeto
// 3D vira uma imagem (arquivo) ou uma camada da composição (a cada quadro).
// =============================================================================
Status Engine::set_material_texture_image(u64 layerId, u32 material, const char* path) noexcept {
    if (!path || !*path) return Errc::InvalidArgument;
    ImagePixels px;
    bool fromLoader = false;
    if (!decode_image_file(config_.imageLoader, config_.imageLoaderContext, resolve_asset_path(path), px, fromLoader))
        return Status{Errc::InvalidArgument, "imagem ilegivel"};
    std::lock_guard<std::recursive_mutex> importing(sourceImportMutex_);
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* layer = textured_model(comp, layerId, material, models_);
    if (!layer) return Errc::NotFound;
    if (layer->locked) return Errc::InvalidState;
    if (px.rgba.capacity() + sizeof(px) > source_asset_room_locked())
        return Status{Errc::BudgetExceeded, "memoria de imagens e modelos do projeto esgotada"};
    history_.before_mutation(*comp, project_->timeline().current(), "textura do material");
    Asset asset;
    asset.kind = AssetKind::Image;
    asset.sourcePath = store_asset_path(path);
    asset.name = path;
    if (const usize slash = asset.name.find_last_of("/\\"); slash != std::string::npos) asset.name.erase(0, slash + 1);
    asset.originalFilename = asset.name;
    asset.video.width = px.width;
    asset.video.height = px.height;
    const AssetId id = project_->add_asset(std::move(asset));
    images_[id.pack()] = fromLoader ? hold_image_locked(std::move(px), store_asset_path(path), false)
                                    : std::make_shared<const ImagePixels>(std::move(px));
    MaterialOverride& over = material_override(*layer, material);
    over.textureImage = id.pack();
    over.textureLayer = 0;
    bump_model_revision_locked();
    project_->mark_dirty();
    request_render();
    return OkStatus;
}

Status Engine::set_material_texture_layer(u64 layerId, u32 material, u64 sourceLayer) noexcept {
    if (!sourceLayer) return Errc::InvalidArgument;
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* layer = textured_model(comp, layerId, material, models_);
    if (!layer) return Errc::NotFound;
    if (layer->locked) return Errc::InvalidState;
    const LayerId source = LayerId::unpack(sourceLayer);
    const Layer* src = comp->layer(source);
    // Ciclo camada → ela mesma (e tudo o que mora na cena 3D): recusa.
    if (!src || !material_texture_source_ok(LayerId::unpack(layerId), source, *src))
        return Status{Errc::InvalidArgument, "essa camada nao pode virar textura deste objeto"};
    for (const MaterialOverride& over : layer->model.materials)
        if (over.materialIndex == material && over.textureLayer == sourceLayer && !over.textureImage) return OkStatus;
    history_.before_mutation(*comp, project_->timeline().current(), "textura do material");
    MaterialOverride& over = material_override(*layer, material);
    over.textureLayer = sourceLayer;
    over.textureImage = 0;
    bump_model_revision_locked();
    project_->mark_dirty();
    request_render();
    return OkStatus;
}

Status Engine::clear_material_texture(u64 layerId, u32 material) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* layer = textured_model(comp, layerId, material, models_);
    if (!layer) return Errc::NotFound;
    if (layer->locked) return Errc::InvalidState;
    auto it = std::find_if(layer->model.materials.begin(), layer->model.materials.end(),
                           [&](const MaterialOverride& over) { return over.materialIndex == material; });
    if (it == layer->model.materials.end() || !it->has_texture()) return OkStatus;   // nada a desfazer
    history_.before_mutation(*comp, project_->timeline().current(), "textura do material");
    it->textureImage = it->textureLayer = 0;
    if (it->mask == 0 && it->finishProfile == 0) layer->model.materials.erase(it);
    bump_model_revision_locked();
    project_->mark_dirty();
    request_render();
    return OkStatus;
}

u32 Engine::query_material_texture(u64 layerId, u32 material, u64* outRef, std::string* outName) noexcept {
    if (outRef) *outRef = 0;
    if (outName) outName->clear();
    std::lock_guard<std::mutex> lock(modelMutex_);
    InlineEditScope inlineScope(*this, layerId);
    const Composition* comp = project_ ? current_composition() : nullptr;
    const Layer* layer = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    if (!layer || layer->kind != LayerKind::Model3D) return 0;
    for (const MaterialOverride& over : layer->model.materials) {
        if (over.materialIndex != material || !over.has_texture()) continue;
        if (over.textureLayer) {
            if (outRef) *outRef = over.textureLayer;
            const Layer* src = comp->layer(LayerId::unpack(over.textureLayer));
            if (outName && src) *outName = src->name;
            return 2;
        }
        if (outRef) *outRef = over.textureImage;
        const Asset* asset = project_->asset(AssetId::unpack(over.textureImage));
        if (outName && asset) *outName = asset->name;
        return 1;
    }
    return 0;
}

std::vector<u64> Engine::material_texture_layers(u64 layerId) noexcept {
    std::vector<u64> out;
    std::lock_guard<std::mutex> lock(modelMutex_);
    InlineEditScope inlineScope(*this, layerId);
    const Composition* comp = project_ ? current_composition() : nullptr;
    const Layer* layer = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    if (!layer || layer->kind != LayerKind::Model3D) return out;
    const auto order = comp->order();
    for (u32 i = static_cast<u32>(order.size()); i-- > 0;) {
        const LayerId id = order.at(i);
        const Layer* src = comp->layer(id);
        if (src && material_texture_source_ok(LayerId::unpack(layerId), id, *src)) out.push_back(id.pack());
    }
    return out;
}

/// Engine.cpp: câmeras do arquivo viram camadas (o passo de desfazer é de quem chama).
u32 add_model_camera_layers(Composition& comp, LayerId modelId, const scene3d::SceneAsset& scene) noexcept;

u32 Engine::model_camera_count(u64 layerId) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    InlineEditScope inlineScope(*this, layerId);
    const Composition* comp = project_ ? current_composition() : nullptr;
    const Layer* layer = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    if (!layer || layer->kind != LayerKind::Model3D) return 0;
    const auto it = models_.find(layer->model.scene.pack());
    if (it == models_.end() || !it->second) return 0;
    u32 n = 0;
    for (const auto& node : it->second->nodes)
        n += node.inScene && node.camera >= 0 && static_cast<usize>(node.camera) < it->second->cameras.size() ? 1u : 0u;
    return std::min(n, 4u);
}

u32 Engine::add_model_cameras(u64 layerId) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    const Layer* layer = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    if (!layer || layer->kind != LayerKind::Model3D) return 0;
    const auto it = models_.find(layer->model.scene.pack());
    if (it == models_.end() || !it->second) return 0;
    const std::shared_ptr<const scene3d::SceneAsset> scene = it->second;
    history_.before_mutation(*comp, project_->timeline().current(), "cameras do modelo");
    bump_model_revision_locked();
    const u32 made = add_model_camera_layers(*comp, LayerId::unpack(layerId), *scene);
    project_->mark_dirty();
    request_render();
    return made;
}

Result<u32> Engine::add_part_effect(u64 layerId, u32 effectType, u32 part) noexcept {
    if (!scene3d::is_part3d_effect(effectType) || part >= scene3d::kPartEffectMaxParts) return Status{Errc::InvalidArgument, "efeito de parte invalido"};
    Command add;
    add.type = CommandType::EffectAdd;
    add.effect_add.layer = LayerId::unpack(layerId);
    add.effect_add.effectType = effectType;
    add.effect_add.index = kInvalidIndex;
    if (const Status s = apply_command(add); !s.ok()) return s;
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* layer = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    if (!layer || layer->effects.empty() || layer->effects.back().type != effectType) return Status{Errc::InvalidState, "efeito nao entrou"};
    // Ainda o mesmo passo de desfazer do "pôr o efeito": desfazer tira tudo.
    EffectInstance& fx = layer->effects.back();
    const f32 oneBased = static_cast<f32>(part + 1);
    if (!fx.params.empty()) fx.params[0].constant = ParamValue::scalar(oneBased);
    if (effectType == effect_type_id(effect_keys::kPart3DHide) && fx.params.size() > 1) fx.params[1].constant = ParamValue::scalar(oneBased);
    bump_model_revision_locked();
    project_->mark_dirty();
    request_render();
    return fx.id;
}

std::string Engine::color_lut_name(u64 layerId, u32 effectId) const noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    const Composition* comp = project_ ? current_composition() : nullptr;
    const Layer* layer = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    if (!layer) return {};
    const u32 palettize = effect_type_id("aurea.color.palettize");
    for (const auto& e : layer->effects) {
        if (e.id != effectId) continue;
        usize file = 0;
        if (e.type == palettize) file = 1;
        else if (effect_keys::is_color_grade(e.type)) file = effect_keys::kColorGradeLutParam;
        else if (e.type != effect_type_id(effect_keys::kCubeLut)) return {};
        if (e.params.size() <= file) return {};
        const Asset* asset = project_->asset(AssetId::unpack(e.params[file].constant.ref));
        return asset ? asset->name : std::string{};
    }
    return {};
}

namespace {

using ResidentImages = std::unordered_map<u64, std::shared_ptr<const ImagePixels>>;

struct ReplacementAsset {
    Project& project;
    ResidentImages& images;
    bool dirty = project.autosave().dirty;
    u32 commands = project.autosave().commandsSinceRecovery;
    u64 generation = project.autosave().editGeneration;
    AssetId id{};
    bool committed = false;

    ~ReplacementAsset() noexcept {
        if (committed) return;
        if (id.valid()) {
            images.erase(id.pack());
            project.remove_asset(id);
        }
        project.autosave().dirty = dirty;
        project.autosave().commandsSinceRecovery = commands;
        project.autosave().editGeneration = generation;
    }
};

void scale_track(TrackSet& tracks, TrackProperty p, f32 k) {
    Track* t = tracks.find(p);
    if (!t) return;
    t->staticValue *= k;
    for (Keyframe& key : t->keys) {
        key.value *= k;
        key.tangentIn *= k;
        key.tangentOut *= k;
    }
}

void scale_points(std::vector<MaskPoint>& pts, f32 rx, f32 ry) {
    for (MaskPoint& p : pts) {
        p.position.x *= rx; p.position.y *= ry;
        p.inTangent.x *= rx; p.inTangent.y *= ry;
        p.outTangent.x *= rx; p.outTangent.y *= ry;
    }
}

/// Espaço da camada de `oldW×oldH` para `newW×newH`: o que é posição na mídia
/// (âncora, máscaras) anda na proporção; a escala compensa para a mídia nova
/// caber na caixa da antiga (nem maior, nem esticada).
void remap_layer_space(Layer& l, f32 oldW, f32 oldH, f32 newW, f32 newH, bool sameFraming = false) {
    if (oldW <= 0.0f || oldH <= 0.0f || newW <= 0.0f || newH <= 0.0f) return;
    const f32 rx = newW / oldW, ry = newH / oldH;
    const f32 k = std::min(oldW / newW, oldH / newH);
    l.transform.anchor.x *= rx;
    l.transform.anchor.y *= ry;
    const f32 sx = sameFraming ? 1.0f / rx : k;
    const f32 sy = sameFraming ? 1.0f / ry : k;
    l.transform.scale.x *= sx;
    l.transform.scale.y *= sy;
    scale_track(l.tracks, TrackProperty::AnchorX, rx);
    scale_track(l.tracks, TrackProperty::AnchorY, ry);
    scale_track(l.tracks, TrackProperty::ScaleX, sx);
    scale_track(l.tracks, TrackProperty::ScaleY, sy);
    for (Mask& m : l.masks) {
        scale_points(m.points, rx, ry);
        for (MaskPathKey& key : m.pathKeys) scale_points(key.points, rx, ry);
        m.cacheKey = 0;
    }
}

/// Vídeo mais curto que o trecho: o fim encolhe até onde a fonte chega. A
/// entrada (`offset`) fica, a menos que já passe do fim da fonte nova.
void clamp_to_source(Layer& l, i64 sourceFrames) {
    if (sourceFrames <= 0 || l.timeRemapEnabled) return;
    if (l.offset.value >= sourceFrames) l.offset = FrameIndex{0};
    const f64 speed = std::abs(static_cast<f64>(l.speed));
    if (speed < 1e-6) return;   // quadro congelado: qualquer duração serve
    const i64 fits = static_cast<i64>(std::floor(static_cast<f64>(sourceFrames - l.offset.value) / speed + 1e-6));
    const i64 span = l.end.value - l.start.value;
    if (fits >= span) return;
    l.end = FrameIndex{l.start.value + std::max<i64>(1, fits)};
    l.fadeIn = FrameIndex{std::min(l.fadeIn.value, l.end.value - l.start.value)};
    l.fadeOut = FrameIndex{std::min(l.fadeOut.value, l.end.value - l.start.value)};
}

/// Tamanho da mídia que a camada mostra agora (vídeo: o asset; imagem: pixels).
bool current_media_size(const Project& project, const std::unordered_map<u64, std::shared_ptr<const ImagePixels>>& images,
                        const Layer& l, f32& w, f32& h) {
    if (const Asset* a = project.asset(l.source); a && a->video.width > 0 && a->video.height > 0) {
        w = static_cast<f32>(a->video.width);
        h = static_cast<f32>(a->video.height);
        return true;
    }
    if (const auto it = images.find(l.source.pack()); it != images.end() && it->second && it->second->width > 0) {
        w = static_cast<f32>(it->second->width);
        h = static_cast<f32>(it->second->height);
        return true;
    }
    return false;
}

constexpr usize kUpgradeSamples = 8;
constexpr u32 kSignatureSide = 20;
using FrameSignature = std::array<f32, kSignatureSide * kSignatureSide>;
using UpgradeTimes = std::array<i64, kUpgradeSamples>;
using UpgradeFrames = std::array<FrameSignature, kUpgradeSamples>;

Status read_upgrade_frames(VideoSourceFactory& factory, const Asset& asset, const VideoStreamInfo& info,
                           const UpgradeTimes& times, u64 deadline, UpgradeFrames& out) {
    auto decoder = factory.open_video(asset, MediaPriority::Thumbnail);
    if (!decoder) return Errc::DecodeFailed;
    static const std::atomic<bool> neverCancel{false};
    tracking::AnalysisFramePicker picker(*decoder, info.fps, neverCancel, deadline);
    tracking::Gray gray;
    const i64 tolerance = static_cast<i64>(1.5e6 / info.fps);
    for (usize i = 0; i < times.size(); ++i) {
        FrameRef frame;
        const auto picked = picker.pick(times[i], frame);
        if (picked == tracking::AnalysisFramePicker::Result::Cancelled) return Errc::Timeout;
        if (picked != tracking::AnalysisFramePicker::Result::Ok || !frame ||
            (!frame->covers(times[i]) && std::abs(frame->ptsUs - times[i]) > tolerance) ||
            !frame->prepare_cpu_planes() || !tracking::frame_to_gray(*frame.get(), 40, gray)) return Errc::DecodeFailed;
        const bool limited = frame->format != PixelFormat::RGBA8 && !frame->color.fullRange;
        for (u32 y = 0; y < kSignatureSide; ++y) {
            for (u32 x = 0; x < kSignatureSide; ++x) {
                const f32 gx = (x + 0.5f) * gray.width / kSignatureSide - 0.5f;
                const f32 gy = (y + 0.5f) * gray.height / kSignatureSide - 0.5f;
                const i32 ix = static_cast<i32>(std::floor(gx)), iy = static_cast<i32>(std::floor(gy));
                const f32 fx = gx - ix, fy = gy - iy;
                const f32 value = std::lerp(std::lerp(gray.at(ix, iy), gray.at(ix + 1, iy), fx),
                                            std::lerp(gray.at(ix, iy + 1), gray.at(ix + 1, iy + 1), fx), fy);
                out[i][y * kSignatureSide + x] = limited ? std::clamp((value * 255.f - 16.f) / 219.f, 0.f, 1.f) : value;
            }
        }
    }
    return OkStatus;
}

Status verify_video_upgrade(VideoSourceFactory& factory, const Asset& original, const Asset& candidate,
                            const MediaProbe& newer) {
    const auto& v = newer.video;
    MediaProbe older;
    if (!factory.probe(original.sourcePath.c_str(), older) || !older.hasVideo) return Errc::MediaSourceMissing;
    const auto& old = older.video;
    const u32 oldW = old.display_width(), oldH = old.display_height();
    const u32 newW = v.display_width(), newH = v.display_height();
    if (!oldW || !oldH || !std::isfinite(old.fps) || old.fps < 1.0 || !std::isfinite(v.fps) || v.fps < 1.0)
        return Errc::UnsupportedFormat;
    if (newW <= oldW || newH <= oldH) return Errc::OutOfRange;
    const i64 frameUs = static_cast<i64>(std::ceil(1e6 / std::min(old.fps, v.fps)));
    const i64 begin = original.windowStartUs;
    const i64 end = old.durationUs;
    const i64 span = end - begin;
    // Rounded dimensions/timestamps can differ slightly between encodes.
    // A cut exported from Aurea uses the original file's timeline, so the
    // full recording can also cover the part after the stored source window.
    const f64 aspect = (static_cast<f64>(newW) * oldH) / (static_cast<f64>(newH) * oldW);
    if (std::abs(aspect - 1.0) > 0.015 || span < frameUs * 3 || v.durationUs < end - frameUs ||
        (!begin && v.durationUs - end > frameUs) || old.color.hdr() != v.color.hdr() ||
        (original.has_audio() && (!older.hasAudio || !newer.hasAudio ||
            newer.audioDurationUs < older.audioDurationUs - frameUs))) return Errc::ChecksumMismatch;

    constexpr std::array<i64, kUpgradeSamples> positions{3, 13, 26, 39, 55, 70, 84, 96};
    UpgradeTimes times;
    for (usize i = 0; i < times.size(); ++i) times[i] = begin + (span / 100) * positions[i];
    UpgradeFrames low, high;
    const u64 deadline = monotonic_ns() + 12'000'000'000ull;
    if (const Status s = read_upgrade_frames(factory, original, old, times, deadline, low); !s.ok()) return s;
    if (const Status s = read_upgrade_frames(factory, candidate, v, times, deadline, high); !s.ok()) return s;
    f64 meanError = 0.0;
    usize detailed = 0;
    for (usize i = 0; i < times.size(); ++i) {
        f64 error = 0.0, contrast = 0.0;
        const f64 mean = std::accumulate(low[i].begin(), low[i].end(), 0.0) / low[i].size();
        for (usize p = 0; p < low[i].size(); ++p) {
            error += std::abs(low[i][p] - high[i][p]);
            contrast += std::abs(low[i][p] - mean);
        }
        error /= low[i].size();
        if (error > 0.065) return Errc::ChecksumMismatch;
        meanError += error;
        if (contrast / low[i].size() > 0.033) ++detailed;
    }
    if (meanError / times.size() > 0.028 || detailed < 3) return Errc::ChecksumMismatch;

    if (original.has_audio()) {
        audio::AudioBlockCache audio(&factory, 1u << 20, false);
        const auto sample = [](i64 us) { return static_cast<i64>(us * (audio::kMixRate / 1e6)); };
        audio.register_asset(1, {original.sourcePath, sample(older.audioDurationUs)});
        audio.register_asset(2, {candidate.sourcePath, sample(newer.audioDurationUs)});
        // Compare aligned PCM spans rather than treating the presence of an
        // audio track as proof that the soundtrack is the same.
        const i64 audioEnd = sample(std::min(older.audioDurationUs, newer.audioDurationUs));
        const i64 audioStart = sample(begin);
        if (audioEnd <= audioStart) return Errc::ChecksumMismatch;
        for (const i64 percent : {10, 40, 65, 90}) {
            if (monotonic_ns() >= deadline) return Errc::Timeout;
            const i64 start = audioStart + ((audioEnd - audioStart) / 100) * percent;
            const i64 block = start / audio::kBlockFrames;
            const auto a = audio.fetch(1, block), b = audio.fetch(2, block);
            const usize first = static_cast<usize>(start % audio::kBlockFrames) * audio::kMixChannels;
            if (!a || !b) return Errc::DecodeFailed;
            const usize last = std::min({first + 4800, a->pcm.size(), b->pcm.size()});
            if (last <= first) return Errc::DecodeFailed;
            f64 error = 0.0, energy = 0.0;
            for (usize i = first; i < last; ++i) {
                const f64 delta = a->pcm[i] - b->pcm[i];
                error += delta * delta;
                energy += static_cast<f64>(a->pcm[i]) * a->pcm[i];
            }
            if (!std::isfinite(error) || error > 0.16 * energy + 0.000064 * (last - first))
                return Errc::ChecksumMismatch;
        }
    }
    return OkStatus;
}

} // namespace

Result<u64> Engine::replace_layer_video(u64 layerId, const VideoImport& request, bool verifyUpgrade) noexcept try {
    VideoSourceFactory* factory = config_.mediaFactory;
    if (!factory) return Status{Errc::NotSupported, "sem decodificador de video nesta plataforma"};
    const LayerId id = LayerId::unpack(layerId);
    Asset original;
    AssetId originalId;
    CompositionId compositionId;
    u64 session = 0;
    u32 revision = 0;
    bool audioLayer = false;   // 1.1.5: camada de áudio troca só o som (mesmo caminho nas duas plataformas)
    {
        std::lock_guard<std::mutex> lock(modelMutex_);
        InlineEditScope inlineScope(*this, layerId);
        const Composition* comp = project_ ? current_composition() : nullptr;
        const Layer* layer = comp ? comp->layer(id) : nullptr;
        audioLayer = layer && layer->kind == LayerKind::Audio && !verifyUpgrade;
        if (!layer || (!audioLayer && layer->kind != LayerKind::Video && layer->kind != LayerKind::Image))
            return Status{Errc::NotFound, "camada de video ou imagem nao encontrada"};
        if (layer->locked) return Status{Errc::InvalidState};
        if (verifyUpgrade) {
            if (layer->kind != LayerKind::Video) return Status{Errc::InvalidState};
            const Asset* source = project_->asset(layer->source);
            if (!source || source->sourcePath.empty()) return Status{Errc::MediaSourceMissing};
            if (is_image_sequence(source->sourcePath)) return Status{Errc::UnsupportedFormat};
            original.kind = AssetKind::Video;
            original.sourcePath = resolve_asset_path(source->sourcePath);
            original.video.width = source->video.width;
            original.video.height = source->video.height;
            original.windowStartUs = source->windowStartUs;
            original.audio = source->audio;
        }
        originalId = layer->source;
        compositionId = comp->id();
        session = projectSession_;
        revision = modelRevision_.load(std::memory_order_relaxed);
    }
    MediaProbe probe;
    const bool readable = factory->probe(request.sourcePath.c_str(), probe);
    if (audioLayer) {
        if (!readable || !probe.hasAudio || probe.audioSampleRate == 0 || probe.audioDurationUs <= 0)
            return Status{Errc::UnsupportedFormat, "arquivo sem trilha de audio decodificavel"};
        std::lock_guard<std::mutex> lock(modelMutex_);
        drain_commands_locked();
        InlineEditScope inlineScope(*this, layerId, true);
        Composition* comp = project_ ? current_composition() : nullptr;
        Layer* l = comp ? comp->layer(id) : nullptr;
        if (!l || l->locked || l->kind != LayerKind::Audio || l->source != originalId || comp->id() != compositionId ||
            projectSession_ != session) return Status{Errc::Cancelled};
        const f64 fps = comp->fps() > 0.0 ? comp->fps() : 30.0;
        const i64 sourceFrames = std::max<i64>(1, static_cast<i64>(std::ceil(static_cast<f64>(probe.audioDurationUs) * fps / 1e6 - 1e-6)));
        Asset asset;
        asset.kind = AssetKind::Audio;
        asset.name = request.displayName.empty() ? std::string("Audio") : request.displayName;
        asset.sourcePath = request.sourcePath;
        asset.originalFilename = request.displayName;
        asset.audio.sampleRate = probe.audioSampleRate;
        asset.audio.channels = probe.audioChannels;
        asset.audio.sampleCount = FrameIndex{probe.audioDurationUs * static_cast<i64>(probe.audioSampleRate) / 1'000'000};
        asset.timebaseFps = fps;
        asset.duration = FrameIndex{sourceFrames};
        // O nome que veio do arquivo antigo acompanha o novo; nome dado pela pessoa fica.
        const Asset* previous = project_->asset(originalId);
        const bool fileName = previous && previous->name == l->name && !request.displayName.empty();
        ReplacementAsset replacement{*project_, images_};
        replacement.id = project_->add_asset(std::move(asset));
        if (!replacement.id.valid()) return Status{Errc::OutOfMemory};
        history_.before_mutation(*comp, project_->timeline().current(), "substituir midia");
        l->source = replacement.id;
        if (fileName) l->name = request.displayName;
        clamp_to_source(*l, sourceFrames);
        l->cacheKey = 0;
        replacement.committed = true;
        bump_model_revision_locked();
        configure_playback_locked(comp);
        project_->mark_dirty();
        request_render();
        return id.pack();
    }
    if (!readable || !probe.hasVideo) {
        return Status{Errc::UnsupportedFormat, "arquivo sem trilha de video decodificavel"};
    }
    const VideoStreamInfo& v = probe.video;
    const u32 dispW = v.display_width();
    const u32 dispH = v.display_height();
    if (dispW == 0 || dispH == 0) return Status{Errc::AssetCorrupted, "video sem dimensoes"};

    Asset asset;
    asset.kind = AssetKind::Video;
    asset.name = request.displayName.empty() ? std::string("Video") : request.displayName;
    asset.sourcePath = request.sourcePath;
    asset.originalFilename = request.displayName;
    asset.video.width = dispW;
    asset.video.height = dispH;
    asset.video.fps = v.fps > 0.0 ? v.fps : 30.0;
    asset.timebaseFps = asset.video.fps;
    asset.video.frameCount = FrameIndex{static_cast<i64>(std::llround(static_cast<f64>(v.durationUs) * asset.video.fps / 1e6))};
    asset.duration = asset.video.frameCount;
    asset.profile.bitDepth = v.color.bitDepth;
    asset.profile.hdr = v.color.hdr();
    // Codec e tamanho: a política do proxy de edição pesa HEVC/AV1 e bitrate.
    asset.profile.codecTag = proxy_codec_tag(v.codec);
    asset.fileSizeBytes = probe.fileBytes;
    asset.profile.transfer = v.color.transfer == TransferFunction::PQ ? ColorSpace::HDR10
                           : v.color.transfer == TransferFunction::HLG ? ColorSpace::HLG : ColorSpace::Rec709;
    asset.profile.primaries = v.color.primaries == ColorPrimaries::BT2020 ? ColorSpace::Rec2020
                            : v.color.primaries == ColorPrimaries::P3 ? ColorSpace::DisplayP3 : ColorSpace::Rec709;
    if (probe.hasAudio && (!verifyUpgrade || original.has_audio())) {
        asset.audio.sampleRate = probe.audioSampleRate;
        asset.audio.channels = probe.audioChannels;
        asset.audio.sampleCount = FrameIndex{probe.audioDurationUs * static_cast<i64>(probe.audioSampleRate) / 1'000'000};
    } else {
        asset.audio.sampleRate = 0;
        asset.audio.channels = 0;
    }

    if (verifyUpgrade) {
        if (source_window_us(request.sourcePath) > 0) return Status{Errc::ChecksumMismatch};
        if (const Status verified = verify_video_upgrade(*factory, original, asset, probe); !verified.ok())
            return verified;
    }

    std::lock_guard<std::mutex> lock(modelMutex_);
    InlineEditScope inlineScope(*this, layerId, true);
    if (!project_) return Status{Errc::InvalidState, "nenhum projeto aberto"};
    Composition* comp = current_composition();
    if (!comp) return Status{Errc::InvalidState, "projeto sem composicao"};
    Layer* l = comp->layer(id);
    if (!l || l->locked || (l->kind != LayerKind::Video && l->kind != LayerKind::Image) ||
        l->source != originalId || comp->id() != compositionId || projectSession_ != session ||
        (verifyUpgrade && (l->kind != LayerKind::Video || modelRevision_.load(std::memory_order_relaxed) != revision)))
        return Status{Errc::Cancelled};
    f32 oldW = 0.0f, oldH = 0.0f;
    const bool hadSize = current_media_size(*project_, images_, *l, oldW, oldH);
    ReplacementAsset replacement{*project_, images_};
    replacement.id = project_->add_asset(std::move(asset));
    if (!replacement.id.valid()) return Status{Errc::OutOfMemory};
    history_.before_mutation(*comp, project_->timeline().current(), verifyUpgrade ? "melhorar fonte" : "substituir midia");
    l->kind = LayerKind::Video;
    l->source = replacement.id;
    if (hadSize) remap_layer_space(*l, oldW, oldH, static_cast<f32>(dispW), static_cast<f32>(dispH), verifyUpgrade);
    if (!verifyUpgrade) {
        const i64 sourceFrames = static_cast<i64>(std::ceil(static_cast<f64>(v.durationUs) * comp->fps() / 1e6 - 1e-6));
        clamp_to_source(*l, sourceFrames);
    }
    l->cacheKey = 0;
    replacement.committed = true;
    bump_model_revision_locked();
    // Vídeo pesado: o proxy começa já, em segundo plano.
    try {
        if (const Asset* added = project_->asset(replacement.id)) (void)media_.proxies().request(*added);
    } catch (const std::bad_alloc&) { AUREA_LOG_WARN("proxy adiado: sem memoria para iniciar"); }

    project_->mark_dirty();
    request_render();
    AUREA_LOG_INFO("midia substituida: video %ux%u %.3f fps", dispW, dispH, v.fps);
    return id.pack();
} catch (const std::bad_alloc&) {
    return Status{Errc::OutOfMemory};
}

Result<u64> Engine::replace_layer_image(u64 layerId, const u8* rgba, u32 width, u32 height,
                                        const char* name, const char* sourcePath, u8 orientation, usize rowBytes) noexcept {
    return replace_layer_image_impl(layerId, rgba, width, height, name, sourcePath, orientation, rowBytes, nullptr);
}

Result<u64> Engine::replace_layer_image_pixels(u64 layerId, ImagePixels&& pixels, const char* name,
                                               const char* sourcePath) noexcept {
    if (pixels.rgba.size() != static_cast<u64>(pixels.width) * pixels.height * 4)
        return Status{Errc::InvalidArgument, "imagem incompleta"};
    return replace_layer_image_impl(layerId, pixels.rgba.data(), pixels.width, pixels.height,
                                    name, sourcePath, pixels.orientation, 0, &pixels);
}

Result<u64> Engine::replace_layer_image_impl(u64 layerId, const u8* rgba, u32 width, u32 height, const char* name,
                                             const char* sourcePath, u8 orientation, usize rowBytes, ImagePixels* owned) noexcept try {
    if (!rgba || width == 0 || height == 0) return Status{Errc::InvalidArgument, "imagem vazia"};
    if (width > 65536 || height > 65536) return Status{Errc::BudgetExceeded, "imagem grande demais"};
    if (rowBytes && rowBytes < static_cast<usize>(width) * 4) return Status{Errc::InvalidArgument, "linha de imagem incompleta"};
    std::lock_guard<std::recursive_mutex> importing(sourceImportMutex_);
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    if (!project_) return Status{Errc::InvalidState, "nenhum projeto aberto"};
    Composition* comp = current_composition();
    if (!comp) return Status{Errc::InvalidState, "projeto sem composicao"};
    const LayerId id = LayerId::unpack(layerId);
    Layer* l = comp->layer(id);
    if (!l || (l->kind != LayerKind::Video && l->kind != LayerKind::Image)) {
        return Status{Errc::NotFound, "camada de video ou imagem nao encontrada"};
    }
    if (l->locked) return Status{Errc::InvalidState};
    const auto shown = image::oriented_size(width, height, orientation);
    const u64 room = source_asset_room_locked();
    auto target = image::target_size(shown, comp->width(), comp->height(), room, sizeof(ImagePixels));
    // A swap may use the remaining resident budget when reserving half of it
    // would reject an otherwise safe replacement. Ordinary imports still reserve it.
    if (!target.width)
        target = image::target_size(shown, comp->width(), comp->height(), room, sizeof(ImagePixels), false);
    if (!target.width) return Status{Errc::BudgetExceeded, "memoria de imagens e modelos do projeto esgotada"};
    ImagePixels px;
    px.width = target.width;
    px.height = target.height;
    if (owned && orientation <= 1 && target.width == width && target.height == height &&
        owned->rgba.capacity() + sizeof(ImagePixels) <= room) {
        px.rgba = std::move(owned->rgba);
    } else if (!image::make_display_pixels(rgba, width, height, orientation, target, px.rgba, rowBytes)) {
        return Status{Errc::InvalidArgument, "imagem vazia"};
    }
    if (px.rgba.capacity() + sizeof(ImagePixels) > room) return Status{Errc::BudgetExceeded};

    f32 oldW = 0.0f, oldH = 0.0f;
    const bool hadSize = current_media_size(*project_, images_, *l, oldW, oldH);
    Asset asset;
    asset.kind = AssetKind::Image;
    asset.name = name && *name ? name : "Imagem";
    asset.sourcePath = sourcePath ? store_asset_path(sourcePath) : "";
    asset.originalFilename = asset.name;
    asset.video.width = target.width;
    asset.video.height = target.height;
    asset.profile.profile = image::kDisplayOriented;   // reabrir gira/reduz igual
    auto resident = hold_image_locked(std::move(px), asset.sourcePath, true);
    ReplacementAsset replacement{*project_, images_};
    replacement.id = project_->add_asset(std::move(asset));
    if (!replacement.id.valid()) return Status{Errc::OutOfMemory};
    images_.emplace(replacement.id.pack(), std::move(resident));
    history_.before_mutation(*comp, project_->timeline().current(), "substituir midia");
    l->kind = LayerKind::Image;
    l->source = replacement.id;
    if (hadSize) remap_layer_space(*l, oldW, oldH, static_cast<f32>(target.width), static_cast<f32>(target.height));
    l->cacheKey = 0;
    replacement.committed = true;
    bump_model_revision_locked();
    project_->mark_dirty();
    request_render();
    return id.pack();
} catch (const std::bad_alloc&) {
    return Status{Errc::OutOfMemory};
}

std::string Engine::layer_source_path(u64 layerId) noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    InlineEditScope inlineScope(*this, layerId);
    Composition* comp = project_ ? current_composition() : nullptr;
    const Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    if (!l || (l->kind != LayerKind::Video && l->kind != LayerKind::Audio && l->kind != LayerKind::Image)) return {};
    const Asset* a = project_->asset(l->source);
    if (ImageSequenceSpec sequence; a && decode_image_sequence(a->sourcePath, sequence)) {
        // Sequência de imagens: a receita não é um arquivo; o primeiro quadro é.
        const std::string dir = resolve_asset_path(sequence.directory);
        return dir.empty() ? std::string{} : dir + "/" + sequence.file_name(sequence.first);
    }
    return a && !a->sourcePath.empty() ? resolve_asset_path(a->sourcePath) : std::string{};
}

Status Engine::project_file_plugins(const char* path, std::vector<package::PluginFile>& out) noexcept {
    out.clear();
    if (!path || !*path) return Errc::InvalidArgument;
    std::vector<PluginRef> refs;
    const Status s = package::list_plugins(path, refs);
    if (!s.ok() || !plugins_) return s;
    for (const PluginRef& ref : refs) {
        plugins::PluginInfo info;
        // Faltando aqui, o plugin só não vai junto: o projeto segue exportável.
        if (plugins_->find(ref.id, info) && !info.directory.empty()) out.push_back({info.id, info.version, info.directory});
    }
    return OkStatus;
}

Status Engine::project_file_media(const char* path, std::vector<package::MediaRef>& out) noexcept {
    if (!path || !*path) return Errc::InvalidArgument;
    const Status s = package::list_media(path, out);
    if (!s.ok()) return s;
    for (package::MediaRef& m : out) {
        const std::string r = resolve_media_for_storage(m.stored);
        m.resolved = r.empty() ? m.stored : r;
    }
    return OkStatus;
}

// =============================================================================
// 0.5.2 PREENCHIMENTO COM TEXTURA do texto (TextData::texture, timeline v69).
// v = {tipo, mapeamento, contorno, escala, rotação, deslocamento x, y,
// contraste, brilho, tinta r, g, b, a, velocidade, relevo, ângulo da luz,
// semente}. A imagem da galeria entra por set_text_texture_image.
// =============================================================================
bool Engine::set_text_texture(u64 layerId, const f32* v, u32 count) noexcept {
    if (!v || count < kTextTextureValues) return false;
    for (u32 i = 0; i < kTextTextureValues; ++i) if (!std::isfinite(v[i])) return false;
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    if (!l || l->locked || l->kind != LayerKind::Text) return false;
    TextTexture t = l->text.texture;
    t.kind = static_cast<u8>(std::lround(std::clamp(v[0], 0.0f, static_cast<f32>(kTextTextureImage))));
    t.mapping = v[1] > 0.5f ? u8{1} : u8{0};
    t.stroke = v[2] > 0.5f;
    t.scale = v[3];
    t.rotation = v[4];
    t.offset = Vec2{v[5], v[6]};
    t.contrast = v[7];
    t.brightness = v[8];
    t.tint = Vec4{v[9], v[10], v[11], v[12]};
    t.speed = v[13];
    t.relief = v[14];
    t.lightAngle = v[15];
    t.seed = static_cast<u32>(std::lround(std::clamp(v[16], 0.0f, 9999.0f)));
    t = sanitized(t);
    if (t == l->text.texture) return true;
    history_.before_mutation(*comp, project_->timeline().current(), "textura do texto");
    bump_model_revision_locked();
    l->text.texture = t;
    project_->mark_dirty();
    request_render();
    return true;
}

bool Engine::query_text_texture(u64 layerId, f32* out, u32 capacity) noexcept {
    if (!out || capacity < kTextTextureValues) return false;
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId);
    const Composition* comp = project_ ? current_composition() : nullptr;
    const Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    if (!l || l->kind != LayerKind::Text) return false;
    const TextTexture& t = l->text.texture;
    const f32 v[kTextTextureValues] = {static_cast<f32>(t.kind), static_cast<f32>(t.mapping), t.stroke ? 1.0f : 0.0f, t.scale,
                                       t.rotation, t.offset.x, t.offset.y, t.contrast, t.brightness, t.tint.x, t.tint.y,
                                       t.tint.z, t.tint.w, t.speed, t.relief, t.lightAngle, static_cast<f32>(t.seed)};
    std::copy(v, v + kTextTextureValues, out);
    // Há imagem da galeria guardada (o painel mostra "Imagem escolhida").
    if (capacity > kTextTextureValues) out[kTextTextureValues] = t.image != 0 ? 1.0f : 0.0f;
    return true;
}

Status Engine::set_text_texture_image(u64 layerId, const char* path) noexcept {
    if (!path || !*path) return Errc::InvalidArgument;
    ImagePixels px;
    bool fromLoader = false;
    if (!decode_image_file(config_.imageLoader, config_.imageLoaderContext, resolve_asset_path(path), px, fromLoader))
        return Status{Errc::InvalidArgument, "imagem ilegivel"};
    std::lock_guard<std::recursive_mutex> importing(sourceImportMutex_);
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* layer = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    if (!layer || layer->kind != LayerKind::Text) return Errc::NotFound;
    if (layer->locked) return Errc::InvalidState;
    if (px.rgba.capacity() + sizeof(px) > source_asset_room_locked())
        return Status{Errc::BudgetExceeded, "memoria de imagens e modelos do projeto esgotada"};
    history_.before_mutation(*comp, project_->timeline().current(), "textura do texto");
    Asset asset;
    asset.kind = AssetKind::Image;
    asset.sourcePath = store_asset_path(path);
    asset.name = path;
    if (const usize slash = asset.name.find_last_of("/\\"); slash != std::string::npos) asset.name.erase(0, slash + 1);
    asset.originalFilename = asset.name;
    asset.video.width = px.width;
    asset.video.height = px.height;
    const AssetId id = project_->add_asset(std::move(asset));
    images_[id.pack()] = fromLoader ? hold_image_locked(std::move(px), store_asset_path(path), false)
                                    : std::make_shared<const ImagePixels>(std::move(px));
    layer->text.texture.kind = kTextTextureImage;
    layer->text.texture.image = id.pack();
    bump_model_revision_locked();
    project_->mark_dirty();
    request_render();
    return OkStatus;
}

} // namespace aurea
