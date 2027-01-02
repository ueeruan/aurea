#include "aurea/project/Project.hpp"
#include "aurea/project/Serialization.hpp"
#include "aurea/core/Log.hpp"
#include "aurea/core/Time.hpp"
#include "aurea/effects/EffectRegistry.hpp"
#include "aurea/media/SourceWindow.hpp"

#include <algorithm>
#include <cstdio>
#include <unordered_set>

namespace aurea {
namespace {

/// O arquivo existe E tem conteúdo?
///
/// As duas condições juntas, num teste só: um journal de zero byte é
/// indistinguível de um ausente pela leitura, e sem esta checagem o usuário
/// veria o aviso de "sessão anterior não foi salva" por causa de um arquivo
/// vazio deixado por uma gravação que falhou antes de escrever.
bool file_has_content(const std::string& path) noexcept {
    if (path.empty()) return false;
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    std::fseek(f, 0, SEEK_END);
    const long size = std::ftell(f);
    std::fclose(f);
    return size > 0;
}

} // namespace

Result<Project> Project::create_new(u32 width, u32 height, f64 fps,
                                    std::string title) {
    Project p;
    p.metadata_.title = std::move(title);
    p.metadata_.createdUnixMs = wall_clock_ms();
    p.metadata_.modifiedUnixMs = p.metadata_.createdUnixMs;
    p.metadata_.appVersionMajor = AUREA_VERSION_MAJOR;
    p.metadata_.appVersionMinor = AUREA_VERSION_MINOR;
    p.metadata_.appVersionPatch = AUREA_VERSION_PATCH;

    const CompositionId root = p.timeline_.create_composition("Composicao principal",
                                                              width, height, fps);
    if (!root.valid()) {
        return Status{Errc::OutOfMemory, "nao foi possivel criar a composicao inicial"};
    }
    p.timeline_.set_root(root);
    p.timeline_.set_current(root);
    p.export_.width = width;
    p.export_.height = height;
    // A taxa já normalizada pela composição (29,97 digitado → 30000/1001).
    const Composition* rootComp = p.timeline_.composition(root);
    p.export_.fps = rootComp ? rootComp->fps() : fps;

    return p;
}

AssetId Project::add_asset(Asset asset) {
    // Deduplicação por hash de conteúdo: importar o mesmo vídeo duas vezes não
    // deve ocupar duas vezes o cache de decoders nem duplicar o proxy em disco.
    if (asset.contentHash != 0) {
        if (const AssetId existing = find_asset_by_hash(asset.contentHash); existing.valid()) {
            return existing;
        }
    }
    // Trecho de um original (1.0.2): os decoders deste arquivo andam na régua
    // do original (SourceWindow.hpp). Colar de outro projeto e inserir projeto
    // como camada passam por aqui com o caminho já resolvido.
    if (asset.windowStartUs > 0) register_source_window(asset.sourcePath, asset.windowStartUs);
    const AssetId id = assets_.create(std::move(asset));
    mark_dirty();
    return id;
}

bool Project::remove_asset(AssetId id) noexcept {
    if (!assets_.contains(id)) return false;
    (void)assets_.destroy(id);
    mark_dirty();
    return true;
}

AssetId Project::find_asset_by_hash(u64 contentHash) const noexcept {
    if (contentHash == 0) return AssetId{};
    AssetId found{};
    assets_.for_each([&](AssetId id, const Asset& a) {
        if (!found.valid() && a.contentHash == contentHash) found = id;
    });
    return found;
}

namespace {
// Todos os AssetIds que uma camada usa diretamente. Uma regra só para o
// "não referenciado" (Ajustes, coleta ao salvar) e o "alcançável" do export.
void collect_layer_assets(const Layer& l, std::vector<AssetId>& used) {
    if (l.source.valid()) used.push_back(l.source);
    if (l.cleanSound.asset.valid() && l.cleanSound.of == l.source) used.push_back(l.cleanSound.asset);
    if (l.model.scene.valid()) used.push_back(l.model.scene);
    // These are packed AssetIds, independent of a source layer. A
    // particle texture still lives after its original image is deleted.
    if (l.particles.textureAsset != 0) used.push_back(AssetId::unpack(l.particles.textureAsset));
    if (l.environmentAsset != 0) used.push_back(AssetId::unpack(l.environmentAsset));
    // 0.3.6: a imagem que cobre um material do objeto 3D (textura do material).
    for (const MaterialOverride& material : l.model.materials)
        if (material.textureImage != 0) used.push_back(AssetId::unpack(material.textureImage));
    // 0.5.2: a imagem da galeria do preenchimento com textura do texto.
    if (l.kind == LayerKind::Text && l.text.texture.kind == kTextTextureImage && l.text.texture.image != 0)
        used.push_back(AssetId::unpack(l.text.texture.image));
    for (const auto& effect : l.effects) {
        if (effect_keys::is_color_grade(effect.type) && effect.params.size() > effect_keys::kColorGradeLutParam) {
            const auto id = AssetId::unpack(effect.params[effect_keys::kColorGradeLutParam].constant.ref);
            if (id.valid()) used.push_back(id);
        }
        if (effect.type == effect_type_id("aurea.color.cube_lut") && !effect.params.empty()) {
            const auto id = AssetId::unpack(effect.params[0].constant.ref);
            if (id.valid()) used.push_back(id);
        }
        // A imagem do "Trocar textura 3D" (parâmetro 1) e o arquivo de paleta
        // do Palettize (parâmetro 1): os outros dois TextureReference do motor.
        if ((effect.type == effect_type_id("aurea.3d.part_texture") || effect.type == effect_type_id("aurea.color.palettize")) &&
            effect.params.size() > 1) {
            const auto id = AssetId::unpack(effect.params[1].constant.ref);
            if (id.valid()) used.push_back(id);
        }
    }
    // TextData::font is a FontId in FontManager's separate handle table,
    // not an AssetId. Equal packed values must not retain unrelated media.
}
} // namespace
void collect_composition_assets(const Composition& comp, std::vector<AssetId>& used) {
    comp.layers().for_each([&](LayerId, const Layer& l) { collect_layer_assets(l, used); });
    if (comp.environment().hdri.valid()) used.push_back(comp.environment().hdri);
}

const Asset* Project::layer_sound(const Layer& layer, AssetId* id) const noexcept {
    if (layer.kind != LayerKind::Video && layer.kind != LayerKind::Audio) return nullptr;
    const Asset* source = asset(layer.source);
    if (!source || !source->has_audio()) return nullptr;
    if (id) *id = layer.source;
    const Layer::CleanSound& c = layer.cleanSound;
    if (!c.asset.valid() || c.of != layer.source) return source;
    const Asset* clean = asset(c.asset);
    if (!clean || !clean->has_audio() || clean->audio.sampleRate == 0) return source;
    // De um som longo só o trecho usado foi limpo: se a camada cresceu para fora
    // dele, toca o original até limpar de novo.
    const auto seconds = [](const Asset& a) { return static_cast<f64>(a.audio.sampleCount.value) / std::max<u32>(a.audio.sampleRate, 1u); };
    const f64 from = static_cast<f64>(clean->windowStartUs) / 1e6, to = seconds(*clean), all = seconds(*source);
    const f64 fps = clean->timebaseFps > 0.0 ? clean->timebaseFps : 30.0, slack = 1.5 / fps;
    if (clean->windowStartUs > source->windowStartUs || to < all - slack) {
        f64 lo = layer.source_frame_f(static_cast<f64>(layer.start.value)), hi = lo;
        const i64 n = std::max<i64>(1, layer.end.value - layer.start.value);
        const i64 step = layer.source_time_varies() ? std::max<i64>(1, n / 600) : n;
        for (i64 f = step; f - step < n; f += step) {
            const f64 at = layer.source_frame_f(static_cast<f64>(layer.start.value + std::min(f, n)));
            lo = std::min(lo, at); hi = std::max(hi, at);
        }
        if (std::max(lo / fps, static_cast<f64>(source->windowStartUs) / 1e6) < from - slack || std::min(hi / fps, all) > to + slack) return source;
    }
    if (id) *id = c.asset;
    return clean;
}

std::vector<AssetId> Project::unreferenced_assets() const {
    std::vector<AssetId> used;
    used.reserve(64);
    timeline_.for_each_composition([&](CompositionId, const Composition& comp) {
        collect_composition_assets(comp, used);
    });
    const auto byId = [](AssetId a, AssetId b) { return a.pack() < b.pack(); };
    std::sort(used.begin(), used.end(), byId);

    std::vector<AssetId> result;
    assets_.for_each([&](AssetId id, const Asset&) {
        if (!std::binary_search(used.begin(), used.end(), id, byId)) result.push_back(id);
    });
    return result;
}

std::vector<AssetId> Project::assets_reachable_from(CompositionId root) const {
    std::vector<AssetId> used;
    std::vector<CompositionId> visited, pending{root};
    while (!pending.empty()) {
        const CompositionId id = pending.back(); pending.pop_back();
        if (std::find(visited.begin(), visited.end(), id) != visited.end()) continue;
        visited.push_back(id);
        const Composition* comp = timeline_.composition(id);
        if (!comp) continue;
        collect_composition_assets(*comp, used);
        comp->layers().for_each([&](LayerId, const Layer& l) {
            if (l.kind == LayerKind::Composition && l.nested.composition.valid()) pending.push_back(l.nested.composition);
        });
    }
    std::vector<AssetId> result;
    std::unordered_set<u64> seen;
    seen.reserve(std::min<usize>(used.size(), assets_.count()));
    for (AssetId u : used)
        if (assets_.contains(u) && seen.insert(u.pack()).second) result.push_back(u);
    return result;
}

void Project::configure_autosave(std::string journalPath, std::string recoveryPath,
                                 u32 journalIntervalMs, u32 recoveryIntervalMs,
                                 u32 recoveryCommandInterval) noexcept {
    autosave_.journalPath = std::move(journalPath);
    autosave_.recoveryPath = std::move(recoveryPath);
    (void)journalIntervalMs;
    (void)recoveryIntervalMs;
    (void)recoveryCommandInterval;
    // As cadências ficam registradas aqui e são aplicadas pelo Engine, que é
    // quem tem o relógio e o JobSystem. O Project não tem thread própria — não
    // é papel dele decidir quando escrever.
}

bool Project::check_recovery() noexcept {
    autosave_.recoveryCommandCount = 0;

    if (!file_has_content(autosave_.journalPath)) {
        autosave_.recoveryAvailable = false;
        return false;
    }

    // Conta os comandos do journal para a UI poder dizer "recuperar 412 ações
    // da sessão anterior" em vez de um aviso vago.
    std::vector<Command> cmds;
    if (const Status s = ProjectSerializer::read_journal(autosave_.journalPath, cmds); !s.ok()) {
        AUREA_LOG_WARN("journal de recuperacao ilegivel: %s", s.message().data());
        autosave_.recoveryAvailable = false;
        return false;
    }

    autosave_.recoveryCommandCount = static_cast<u32>(cmds.size());
    autosave_.recoveryAvailable = !cmds.empty();
    return autosave_.recoveryAvailable;
}

Status Project::apply_recovery() noexcept {
    if (!autosave_.recoveryAvailable) return Errc::NotFound;

    std::vector<Command> cmds;
    const Status s = ProjectSerializer::read_journal(autosave_.journalPath, cmds);
    if (!s.ok()) return s;

    // O journal é reaplicado pelo Engine (que é quem sabe aplicar comandos).
    // Aqui só ficam guardados os comandos e o Project é marcado como sujo, para
    // que o usuário salve de verdade depois.
    recoveredCommands_ = std::move(cmds);
    autosave_.dirty = true;
    return OkStatus;
}

void Project::discard_recovery() noexcept {
    autosave_.recoveryAvailable = false;
    autosave_.recoveryCommandCount = 0;
    recoveredCommands_.clear();

    if (!autosave_.journalPath.empty()) {
        std::remove(autosave_.journalPath.c_str());
    }
}

Status Project::load(const std::string& path) {
    Project loaded;
    LoadReport report;
    std::string error;

    LoadOptions options;
    options.lazyAssets = true;

    const Status s = ProjectSerializer::load(loaded, path, options, &report, &error);
    if (!s.ok()) {
        AUREA_LOG_ERROR("falha ao abrir '%s': %s", path.c_str(), error.c_str());
        return Status{s.code(), "falha ao abrir o projeto"};
    }

    *this = std::move(loaded);
    path_ = path;

    if (!report.clean()) {
        // A abertura foi degradada. Reportar sem esconder: o usuário precisa
        // saber que algo não veio, senão ele descobre quando exportar.
        AUREA_LOG_WARN("projeto aberto com %llu secoes corrompidas e %llu migradas",
                       static_cast<unsigned long long>(report.sectionsCorrupt.size()),
                       static_cast<unsigned long long>(report.sectionsMigrated.size()));
        return Status{Errc::CorruptData, "projeto aberto parcialmente"};
    }
    return OkStatus;
}

Status Project::save(const std::string& path) {
    SaveOptions options;
    options.compress = true;
    options.incremental = false;
    options.writeThumbnail = true;
    options.fsyncOnComplete = true;

    std::string error;
    const Status s = ProjectSerializer::save(*this, path, options, &error);
    if (!s.ok()) {
        AUREA_LOG_ERROR("falha ao salvar '%s': %s", path.c_str(), error.c_str());
        return s;
    }

    path_ = path;
    metadata_.modifiedUnixMs = wall_clock_ms();
    mark_clean();
    return OkStatus;
}

} // namespace aurea
