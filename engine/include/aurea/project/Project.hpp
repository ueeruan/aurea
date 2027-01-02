// =============================================================================
//  Aurea / project / Project.hpp
//
//  O documento aberto.
//
//  Um Project reúne: a timeline, os assets importados, as cenas 3D, os
//  ambientes, os ajustes de export e o estado de autosave. É o que é salvo em
//  .aurea e o que é restaurado num crash.
//
//  Sobre autosave: o projeto NUNCA é perdido porque o app fechou. Duas defesas
//  independentes:
//
//    - AUTOSAVE INCREMENTAL. O log de comandos é appendado a um arquivo de
//      journal a cada N segundos, não o projeto inteiro. Gravar 40 MB a cada
//      30 s trava o editor; gravar 20 KB de comandos não.
//
//    - PONTO DE RECUPERAÇÃO. A cada M minutos (ou N comandos) o projeto
//      completo é gravado num arquivo separado. Se o journal estiver corrompido
//      (queda no meio da escrita), o ponto de recuperação vale.
//
//  Na abertura, o motor carrega o último ponto de recuperação e reaplica o
//  journal. O usuário vê o projeto como estava, não como estava há 5 minutos.
// =============================================================================
#pragma once

#include "aurea/timeline/Timeline.hpp"
#include "aurea/project/Asset.hpp"
#include "aurea/command/Command.hpp"
#include "aurea/core/Result.hpp"

#include <string>
#include <vector>

namespace aurea {

/// Configurações de export do projeto. Persistidas com o projeto para que
/// reexportar depois use os mesmos ajustes.
struct ExportSettings {
    u32  width  = 1920;
    u32  height = 1080;
    f64  fps    = 0.0;    ///< 0 = o da composição

    ExportCodec videoCodec = ExportCodec::H264;
    u32  videoBitrateMbps  = 0;   ///< automático pela resolução, fps e qualidade
    /// Modo de taxa: 0 = CBR, 1 = VBR, 2 = qualidade constante (quando o
    /// encoder de hardware suporta).
    u32  rateMode = 1;
    u32  keyframeIntervalFrames = 0;   ///< 0 = automático (2 s)

    AudioCodec audioCodec = AudioCodec::AAC;
    u32  audioBitrateKbps = 192;
    u32  audioSampleRate  = 48000;
    u32  audioChannels    = 2;

    /// 0 = MP4, 1 = MOV.
    u32  container = 0;

    ColorSpace outputColorSpace = ColorSpace::SRGB;
    bool toneMapToSdr = true;

    /// Paralelismo do export. 1 = sequencial. O export planeja os segmentos
    /// independentes e os distribui; a decisão de quantos vem daqui.
    u32  parallelSegments = 1;

    /// Qualidade do motion blur / optical flow no export. O preview tem os seus
    /// próprios números e não os altera.
    u32  motionBlurSamples = 32;
    u32  opticalFlowQuality = 1;   ///< 0 rápido, 1 equilibrado, 2 alta

    /// Escala de saída relativa à composição (1.0 = mesma resolução).
    f32  scale = 1.0f;

    /// Dither de 1/2 LSB na conversão para 8 bits. Só os testes desligam
    /// (querem códigos exatos). Não persiste.
    bool dither = true;
    /// Upscale na GPU (textureNicest, 0.1.7): 0 = normal; 2/4 = a composição é
    /// renderizada em saída/escala e ampliada num passe antes do NV12. Opção da
    /// sessão: as dimensões de saída continuam as pedidas.
    u32 aiUpscale = 0;
    /// Refinamento temporal do upscale (TAA modo 4). Não persiste.
    bool upscaleTemporal = true; // Reserved for compatibility with older export descriptors.
    /// Session export range. Does not shorten the project or its compositions.
    bool trimToContent = false;
    /// Qualidade da sessão (0 Baixa, 1 Normal, 2 Alta) para a taxa automática
    /// (export/BitratePolicy.hpp). Só vale com videoBitrateMbps == 0. Não persiste.
    u32 quality = 1;
    /// Modo de segurança da sessão (export/ExportWatchdog.hpp): 0 = o pedido,
    /// 1 = H.264 Baseline em múltiplos de 16 com taxa menor, 2 = o mesmo no
    /// encoder de software. A tela só passa o nível que o motor sugeriu depois
    /// de o encoder travar. Não persiste.
    u32 safeMode = 0;
    /// Decodificação compatível da mídia de origem (export/ExportWatchdog.hpp,
    /// export_retry_advice): o decoder do aparelho travou na tentativa
    /// anterior. Android = decoder de SOFTWARE do sistema; iOS = planos na CPU.
    /// Só a sessão de export; não persiste.
    bool softwareDecode = false;
};

/// Ajustes de interface persistidos com o projeto — zoom da timeline, escala
/// do preview, painéis abertos. Ficam aqui e não no projeto porque o usuário
/// espera reabrir e encontrar a tela como deixou.
/// Plugin que o projeto usa. O efeito grava só um número derivado da chave:
/// sem este registro não dá para dizer qual plugin falta nem de qual versão.
struct PluginRef {
    std::string id;
    std::string version;
    u32 typeId = 0;
};

/// Interfaces do projeto (`EditorSettings::uiMode`).
inline constexpr u8 kUiModeComposition = 0;
/// A Edição de trilha magnética (0.2.5 a 1.1.4). Só existe no arquivo: ao abrir, vira [kUiModeEdit].
inline constexpr u8 kUiModeLegacyEdit = 1;
inline constexpr u8 kUiModeEdit = 2;
/// AUREACUT: corte rápido com trilha principal que se fecha sozinha (EngineCut.cpp).
inline constexpr u8 kUiModeCut = 3;

struct EditorSettings {
    PreviewScale previewScale = PreviewScale::Auto;
    f32  timelineZoom = 1.0f;
    f32  timelineScroll = 0.0f;
    f32  viewportZoom  = 1.0f;
    Vec2 viewportPan{0.0f, 0.0f};
    bool loop = false;
    bool snapEnabled = true;
    bool showSafeArea = false;
    bool showGrid = false;
    u32  selectedLayerCount = 0;
    std::vector<u64> selectedLayers;   ///< handles empacotados
    /// INTERFACE do projeto: 0 = Composição (camadas empilhadas, a principal e o
    /// padrão), 2 = Edição (1.1.5: as mesmas camadas em faixas, com as ferramentas
    /// embaixo), 3 = AUREACUT (corte rápido). Gravada no fim da seção do projeto: arquivo antigo, sem o byte,
    /// abre em Composição; app antigo lê o 2 e o 3 como 0.
    u8   uiMode = kUiModeComposition;
    /// Só da leitura: o ímã ANTES da Edição antiga ([EditMagnetBefore]), para a conversão.
    u8   magnetBeforeEdit = 0;
    /// 1.2.6: o arquivo sai com `Reviewed`. Só os testes desligam, para gravar como a 1.2.5.
    bool magnetReviewed = true;
};

/// Bits de `EditorSettings::magnetBeforeEdit`.
namespace EditMagnetBefore {
inline constexpr u8 Recorded = 1;      ///< o estado abaixo foi registrado na troca para a Edição
inline constexpr u8 CompMagnet = 2;    ///< o modo Edição (ímã) da composição já estava ligado
inline constexpr u8 AnyLine = 4;       ///< alguma linha já era magnética (escolha da pessoa)
/// 1.2.6: gravado por uma versão em que o ímã da Composição só existe se a pessoa ligou.
/// Sem o bit, o ímã veio herdado (Edição antiga, trilha principal) e é solto ao abrir.
inline constexpr u8 Reviewed = 8;
}

struct ProjectMetadata {
    std::string title = "Projeto sem título";
    std::string author;
    std::string description;
    u64 createdUnixMs = 0;
    u64 modifiedUnixMs = 0;
    /// Versão do app que gravou. Usado no aviso de "projeto gravado por uma
    /// versão mais nova" — o arquivo é recusado em vez de aberto pela metade.
    u32 appVersionMajor = 0;
    u32 appVersionMinor = 0;
    u32 appVersionPatch = 0;
    std::string appVersionLabel;
};

/// Estado do autosave. Exposto para a UI poder dizer "salvando..." e para o
/// app saber se há algo a recuperar na próxima abertura.
struct AutosaveState {
    std::string journalPath;
    std::string recoveryPath;
    u64  lastJournalWriteMs  = 0;
    u64  lastRecoveryWriteMs = 0;
    u32  commandsSinceRecovery = 0;
    bool dirty = false;              ///< há alteração não gravada
    bool recoveryAvailable = false;  ///< há journal/recovery de sessão anterior
    u32  recoveryCommandCount = 0;
    /// Sobe a cada `mark_dirty`. A gravação fora do lock só limpa o "sujo" se
    /// ninguém mexeu entre a cópia e o fim da escrita (`mark_clean_if`) — sem
    /// isso, uma edição feita durante o fsync ficaria marcada como salva.
    u64  editGeneration = 0;
};

/// Acrescenta a `used` todo AssetId que as camadas de `comp` usam (fonte,
/// modelo, textura de partícula, HDRI, LUT, textura 3D, paleta). Não desce
/// nas aninhadas: quem precisa disso usa Project::assets_reachable_from.
void collect_composition_assets(const Composition& comp, std::vector<AssetId>& used);

class Project {
public:
    Project() = default;

    // --- Ciclo de vida --------------------------------------------------------

    /// Cria um projeto novo com uma composição 1080p já pronta. É o caminho do
    /// "Novo Projeto" da Home: o usuário nunca cai numa tela vazia sem saber o
    /// que fazer.
    [[nodiscard]] static Result<Project> create_new(u32 width = 1920, u32 height = 1080,
                                                     f64 fps = 60.0,
                                                     std::string title = "Projeto sem título");

    [[nodiscard]] Status load(const std::string& path);
    [[nodiscard]] Status save(const std::string& path);

    /// Caminho do arquivo aberto. Vazio = projeto nunca salvo.
    [[nodiscard]] const std::string& path() const noexcept { return path_; }
    [[nodiscard]] bool has_path() const noexcept { return !path_.empty(); }
    void set_path(std::string p) { path_ = std::move(p); }

    // --- Conteúdo -------------------------------------------------------------

    [[nodiscard]] Timeline& timeline() noexcept { return timeline_; }
    [[nodiscard]] const Timeline& timeline() const noexcept { return timeline_; }

    [[nodiscard]] ProjectMetadata& metadata() noexcept { return metadata_; }
    [[nodiscard]] const ProjectMetadata& metadata() const noexcept { return metadata_; }

    [[nodiscard]] ExportSettings& export_settings() noexcept { return export_; }
    [[nodiscard]] const ExportSettings& export_settings() const noexcept { return export_; }

    [[nodiscard]] EditorSettings& editor_settings() noexcept { return editor_; }
    [[nodiscard]] const EditorSettings& editor_settings() const noexcept { return editor_; }
    [[nodiscard]] const std::vector<PluginRef>& plugin_refs() const noexcept { return pluginRefs_; }
    void set_plugin_refs(std::vector<PluginRef> refs) noexcept { pluginRefs_ = std::move(refs); }

    // --- Assets ---------------------------------------------------------------

    [[nodiscard]] AssetId add_asset(Asset asset);
    [[nodiscard]] Asset* asset(AssetId id) noexcept { return assets_.get(id); }
    [[nodiscard]] const Asset* asset(AssetId id) const noexcept { return assets_.get(id); }
    bool remove_asset(AssetId id) noexcept;

    /// Assets que nenhuma layer referencia. A UI oferece removê-los; o motor
    /// não os apaga sozinho porque um asset pode estar só num estado de undo.
    [[nodiscard]] std::vector<AssetId> unreferenced_assets() const;
    /// Assets que a composição `root` usa, incluindo as aninhadas (recursivo).
    /// O export resolve só estes: um asset morto fora do alcance não o derruba.
    [[nodiscard]] std::vector<AssetId> assets_reachable_from(CompositionId root) const;

    /// O som que a camada de vídeo ou de áudio toca: o limpo (Layer::cleanSound)
    /// quando vale, senão o da própria fonte. Nulo = sem som. `id` recebe qual é.
    [[nodiscard]] const Asset* layer_sound(const Layer& layer, AssetId* id = nullptr) const noexcept;

    template <typename Fn>
    void for_each_asset(Fn&& fn) { assets_.for_each(std::forward<Fn>(fn)); }
    template <typename Fn>
    void for_each_asset(Fn&& fn) const { assets_.for_each(std::forward<Fn>(fn)); }

    [[nodiscard]] u32 asset_count() const noexcept { return assets_.count(); }

    /// Hash de conteúdo já importado — evita duplicar o mesmo vídeo quando o
    /// usuário importa duas vezes.
    [[nodiscard]] AssetId find_asset_by_hash(u64 contentHash) const noexcept;

    // --- Autosave -------------------------------------------------------------

    /// Configura os caminhos e as cadências de autosave.
    void configure_autosave(std::string journalPath, std::string recoveryPath,
                            u32 journalIntervalMs, u32 recoveryIntervalMs,
                            u32 recoveryCommandInterval) noexcept;

    [[nodiscard]] AutosaveState& autosave() noexcept { return autosave_; }
    [[nodiscard]] const AutosaveState& autosave() const noexcept { return autosave_; }

    /// Verifica se há recuperação pendente de uma sessão anterior.
    [[nodiscard]] bool check_recovery() noexcept;

    /// Aplica o journal de recuperação por cima do projeto carregado.
    ///
    /// Os comandos ficam guardados aqui; quem os aplica é o Engine, que é quem
    /// sabe aplicar comandos e registrar undo. Um Project que aplicasse os
    /// próprios comandos precisaria conhecer o avaliador de animação e o
    /// registrador de efeitos — duas dependências que ele não deve ter.
    [[nodiscard]] Status apply_recovery() noexcept;

    /// Comandos recuperados do journal, na ordem em que foram escritos.
    /// Vazio quando não há recuperação pendente.
    [[nodiscard]] const std::vector<Command>& recovered_commands() const noexcept {
        return recoveredCommands_;
    }
    void clear_recovered_commands() noexcept { recoveredCommands_.clear(); }

    /// Descarta a recuperação (o usuário escolheu começar do zero).
    void discard_recovery() noexcept;

    // --- Estado ---------------------------------------------------------------

    [[nodiscard]] bool dirty() const noexcept { return autosave_.dirty; }
    void mark_dirty() noexcept {
        autosave_.dirty = true;
        ++autosave_.commandsSinceRecovery;
        ++autosave_.editGeneration;
    }
    void mark_clean() noexcept { autosave_.dirty = false; }
    [[nodiscard]] u64 edit_generation() const noexcept { return autosave_.editGeneration; }
    /// Limpa só se nada mudou desde `generation` (ver AutosaveState).
    void mark_clean_if(u64 generation) noexcept {
        if (autosave_.editGeneration == generation) autosave_.dirty = false;
    }

    [[nodiscard]] u64 revision() const noexcept { return revision_; }
    void touch() noexcept { ++revision_; }

private:
    std::string path_;

    Timeline        timeline_;
    ProjectMetadata metadata_;
    ExportSettings  export_;
    EditorSettings  editor_;
    AutosaveState   autosave_;

    SlotTable<Asset, AssetTag> assets_;

    /// Comandos lidos do journal de recuperação, aguardando o Engine aplicá-los.
    std::vector<Command> recoveredCommands_;
    std::vector<PluginRef> pluginRefs_;

    u64 revision_ = 1;
};

} // namespace aurea
