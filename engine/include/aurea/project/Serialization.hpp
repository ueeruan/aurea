// =============================================================================
//  Aurea / project / Serialization.hpp
//
//  O formato .aurea.
//
//  Um arquivo .aurea é um CONTÊINER de seções, não um blob monolítico:
//
//     manifest      — versão, checksum, índice de seções
//     project       — metadados, export settings, editor settings
//     timeline      — composições e layers (a seção grande)
//     animations    — keyframes e curvas, separados das layers
//     assets        — metadados de mídia (não a mídia em si)
//     effects       — cadeias de efeitos por layer
//     scene3d       — cenas, materiais, luzes, câmeras
//     particles     — sistemas de partícula
//     fonts         — referências e métricas de fonte
//     thumbnails    — miniatura do projeto, para a Home
//
//  Por que separar: gravar incrementalmente exige saber o que mudou. Com seções
//  independentes, mexer numa animação reescreve só a seção `animations` e
//  atualiza o índice — o resto do arquivo não é tocado. Num projeto de dezenas
//  de MB, isso é a diferença entre 5 ms e 400 ms por autosave.
//
//  Versionamento: a versão vai no manifest E no cabeçalho de CADA seção. Assim,
//  uma seção de formato antigo é migrada individualmente em vez de o arquivo
//  inteiro ser recusado. Um projeto antigo abre, e o que foi migrado é
//  registrado — nunca se abre "quase tudo" silenciosamente.
//
//  Integridade: cada seção carrega um checksum. Uma seção corrompida é
//  detectada e reportada; o resto do projeto abre. É o que permite ao usuário
//  salvar o trabalho depois de um crash no meio de uma escrita.
// =============================================================================
#pragma once

#include "aurea/project/Project.hpp"
#include "aurea/core/Result.hpp"

#include <functional>
#include <string>
#include <vector>

namespace aurea {

/// Seções do arquivo. O valor é contrato de arquivo: nunca reordene.
enum class SectionKind : u16 {
    Manifest    = 0,
    Project     = 1,
    Timeline    = 2,
    Animations  = 3,
    Assets      = 4,
    Effects     = 5,
    Scene3D     = 6,
    Particles   = 7,
    Fonts       = 8,
    Thumbnails  = 9,
    Rig3D       = 10,   ///< 0.3.6: receita do AutoRig/mapa humanoide por asset
    Plugins     = 11,   ///< Plugin V3: id e versão dos plugins que o projeto usa
    Expressions = 12,   ///< AE expressions: itens do Menu suspenso e expressão do caminho da máscara
    MaskRig     = 13,   ///< lote M: chaves/feather variável/RotoBezier das máscaras e as ligações de caminho (nulos)
    VectorTree  = 15,   ///< lote X: árvore de formas do AE (ordem livre, itens a mais, grupos de dentro, inclinação) de cada camada vetorial
    SourceWindow = 16,  ///< 1.0.2: mídia importada só no trecho cortado (início da janela e origem de cada asset)
    PrecompControls = 17,
    MotionSculpt = 18,  ///< 1.1.1: o gesto e os ajustes do Motion Sculpt de cada camada (reabrir e ajustar)
    CameraTargets = 19, ///< Vínculos da câmera a objetos da mesma composição.
    FreeEase = 20,      ///< dez/2026: pontos das curvas livres (Interpolation::FreeCurve) de cada trecho
    TextMotion = 21,    ///< 1.1.5: animações prontas do texto (Edição) de cada animador
    CounterCurve = 22,  ///< 1.1.5: alças da curva do contador (texto dinâmico)
    PuppetRig = 23,     ///< 1.1.6: nomes e poses dos parâmetros do rig do Fantoche
    Deformers = 24,     ///< 1.2.0 (F9): árvore, keyforms, parâmetros e pêndulos dos Deformadores
    Bones2D = 25,       ///< 20/12/2026: nomes, giro parado e raio de influência dos ossos 2D (criador de Ossos)
    AudioClean = 26,    ///< 01/2027: som limpo (ruído, voz) de cada camada
    Mockups = 27,       ///< 01/2027: modelos do editor (qual modelo, campos, música ligada) de cada composição
    _Count,
};

/// Cabeçalho de uma seção no arquivo.
struct SectionHeader {
    SectionKind kind = SectionKind::Manifest;
    u32 version = 0;
    u64 offset  = 0;
    u64 size    = 0;          ///< bytes comprimidos
    u64 rawSize = 0;          ///< bytes descomprimidos
    u32 crc32   = 0;
    u32 flags   = 0;          ///< bit 0 = comprimido (deflate)
};

/// Versão base da seção Timeline. Projetos com extensões novas podem gravar
/// uma versão maior em `LoadReport::timelineVersion`.
/// v51 (Omega aparência): papel das decorações dos efeitos e o preenchimento em
/// degradê da forma (bloco no fim da camada; antes dele: efeitos comuns e cor
/// sólida — abre igual).
/// v52 (0.3.6): textura própria de cada material do objeto 3D (imagem do
/// projeto ou camada da timeline). Antes dela: o mapa de cor do arquivo.
/// v53 (0.4.6): texto dinâmico, câmera paralela, repetir mídia, tangentes.
/// v54 (0.4.6): opções completas da faixa de legendas (aparência própria).
/// v55 (0.4.6): estilo próprio de cada bloco da faixa de legendas.
/// v57 (0.5.0): onda dos animadores de camada (Alight Motion + unidades do AE).
/// v58 (0.5.0): keyframe por ponto das máscaras. v59: animador de texto universal.
/// v60 (0.5.0): modelo de cada animador de texto (matemática medida no After Effects).
/// v61 (0.5.1): mesmos bytes; ao abrir um v60 ou anterior, o grupo herda a chave
/// de motion blur do pai (o grupo nascia desligado e o blur das camadas sumia).
/// v62 (0.5.1): oclusão ambiente do grupo 3D (chave, força e raio).
/// v63 (0.5.1): faixas da Edição, entrada e saída, e o áudio ligado de cada camada.
/// v64 (0.5.2): o osso do pai de cada camada ("Prender a um osso").
/// v65: composição do AE — "ocultar tímidas" da composição; tímida e preservar
/// transparência de cada camada; queda do feather de cada máscara.
/// v67: timeline do AE — duração e comentário das marcas da composição, marcas
/// de cada camada e a área de trabalho da composição.
/// v68: AE animation — auto-orientar de cada camada, câmera de dois nós com o
/// Ponto de Interesse e os keys do texto-fonte (Source Text).
/// v69 (0.5.2): preenchimento com textura do texto (TextData::texture).
/// v70: o restante do animador de texto do AE (HSB/opacidade do traço, valor e
/// intervalo de caractere, tipo de tracking, âncora da linha) e a ordem
/// preenchimento/traço do texto.
/// v71: a expressão do texto-fonte de cada texto (no fim do bloco da v70).
/// v72: mistura entre caracteres do texto e o alinhamento de caractere de cada
/// animador (no fim do bloco da v70, depois da expressão).
/// v73: lote K — bits de cada keyframe (bézier automática/contínua, vagante),
/// um byte depois da força da bézier.
/// v74: AE layers — qualidade (Melhor/Rascunho/Arame) e amostragem bicúbica de
/// cada camada (no fim da seção, só as que fogem do padrão).
/// v75: painel 3D › Animação — Evolução parada (Model3DData::animProgress) e
/// Repetir (animLoop) do clipe de cada modelo 3D (no fim da seção, depois da
/// v74, só os que fogem do padrão). A trilha TrackProperty::ModelAnimProgress
/// vai com as outras trilhas.
/// v76: painel 3D (opções extras) — Começar em, De trás para frente e Ida e
/// volta do clipe (Model3DData::animStart/animReverse/animPingPong) e a
/// EMISSÃO de cada material (MaterialOverride bits 6..9), no fim da seção,
/// depois da v75, só os modelos que fogem do padrão. A trilha
/// TrackProperty::ModelAnimSpeed e os keyframes da emissão vão com as outras.
/// v77: legendas no jeito do Premiere — no fim do registro de cada faixa de
/// legendas: duração mínima, intervalo entre legendas, quebrar no fim da frase,
/// alinhamento, entrelinha, margem/raio do fundo, cor/desfoque da sombra, e as
/// mesmas partes de aparência no estilo próprio de cada bloco.
/// v78: cor sem iluminação por camada de modelo 3D.
/// v79: camada forçada em 2D e máscara fixada à composição.
constexpr u32 kTimelineSectionVersion = 79;

/// Cabeçalho do arquivo.
struct FileHeader {
    /// 'AURE' — recusa qualquer coisa que não seja um projeto do Aurea.
    static constexpr u32 kMagic = 0x41455255;
    /// Versão do FORMATO, não do app. Muda quando o layout dos bytes muda.
    static constexpr u16 kCurrentFormatVersion = 1;
    /// Versão mínima que consegue ler este arquivo. Se o leitor for mais antigo,
    /// recusa com mensagem clara em vez de abrir errado.
    static constexpr u16 kMinReaderVersion = 1;

    u32 magic = kMagic;
    u16 formatVersion = kCurrentFormatVersion;
    u16 minReaderVersion = kMinReaderVersion;
    u32 sectionCount = 0;
    u64 indexOffset = 0;
    u64 totalSize = 0;
    /// Versão do app que gravou, em texto curto ("2.0.0-beta1").
    char appVersion[32]{};
};

/// Migração de uma seção de formato antigo. Devolve ok se migrou (ou se já
/// estava na versão corrente). Devolve `UnsupportedVersion` se não há caminho —
/// e nesse caso o arquivo é recusado, não aberto parcialmente.
using SectionMigrationFn = Status (*)(SectionKind kind, u32 fromVersion,
                                      const u8* data, usize size,
                                      std::vector<u8>& out);

/// Opções de gravação.
struct SaveOptions {
    bool compress = true;             ///< deflate nas seções grandes
    bool incremental = false;         ///< aproveita seções inalteradas do arquivo existente
    bool writeThumbnail = true;
    bool fsyncOnComplete = true;      ///< garante que os bytes chegaram ao disco
    /// A versão anterior do arquivo vira `<path>.bak` (o "último estado
    /// válido" que a abertura usa se o principal estiver corrompido).
    bool keepBackup = true;

    /// Seções que mudaram desde a última gravação. Vazio + incremental = grava
    /// tudo. O chamador marca o que mudou (ex.: só mexeu em animação).
    u64 changedSections = 0;
};

/// Opções de leitura.
struct LoadOptions {
    /// Só lê metadados e miniatura. É o que a Home usa para desenhar a lista de
    /// projetos sem carregar 40 MB por cartão.
    bool metadataOnly = false;
    /// Tolerar seções corrompidas: abre o resto e reporta. Usado na recuperação
    /// pós-crash, onde algo é melhor que nada.
    bool tolerateCorruptSections = false;
    /// Não carrega assets pesados (metadados só). A mídia é resolvida sob
    /// demanda, quando uma layer a referencia.
    bool lazyAssets = true;
};

/// Resultado de uma leitura, com o que foi feito.
struct LoadReport {
    std::vector<SectionKind> sectionsRead;
    std::vector<SectionKind> sectionsMigrated;
    std::vector<SectionKind> sectionsCorrupt;
    std::vector<SectionKind> sectionsSkipped;
    std::string warning;    ///< texto para a UI quando algo foi degradado
    bool partial = false;   ///< true = abriu com seções faltando
    u32  timelineVersion = 0;   ///< versão da seção Timeline lida (0 = não lida)
    /// Alguma seção veio de formato ANTERIOR ao corrente (lida por migração
    /// ou pelo caminho de versão antiga). Quem abre guarda uma cópia antes de
    /// regravar (§123–124).
    bool olderFormat = false;

    [[nodiscard]] bool clean() const noexcept {
        return sectionsCorrupt.empty() && sectionsMigrated.empty() && !partial;
    }
};

/// Serializador do projeto.
///
/// Sem estado entre chamadas de propósito: gravar o arquivo A e ler o arquivo B
/// não compartilham nada, então o autosave pode rodar numa worker thread
/// enquanto a UI continua mexendo no projeto em memória.
/// Migração de projetos até o v60: o grupo herda a chave de motion blur do pai
/// quando tem camada com a flag ligada. Público para o teste exercitar sem um
/// arquivo antigo de verdade.
void inherit_group_motion_blur(Project& project);

class ProjectSerializer {
public:
    // --- Escrita --------------------------------------------------------------

    /// Grava o projeto. Escrita ATÔMICA: escreve num temporário, fsync, e
    /// renomeia por cima. Uma queda no meio deixa o arquivo antigo intacto —
    /// nunca um .aurea pela metade.
    [[nodiscard]] static Status save(const Project& project, const std::string& path,
                                     const SaveOptions& options,
                                     std::string* outError = nullptr);

    /// `save` em duas metades. `encode` só lê o modelo (é o que precisa do lock
    /// do motor, e custa pouco); `write_encoded` é a E/S com fsync (dezenas de
    /// ms no flash de um celular) e roda SEM o lock — a UI não congela
    /// esperando o disco.
    [[nodiscard]] static Status encode(const Project& project, const SaveOptions& options,
                                       std::vector<u8>& outBytes);
    [[nodiscard]] static Status write_encoded(const std::vector<u8>& bytes, const std::string& path,
                                              const SaveOptions& options,
                                              std::string* outError = nullptr);

    /// Grava só o journal de comandos. É o autosave incremental: barato o
    /// bastante para rodar a cada poucos segundos.
    [[nodiscard]] static Status append_journal(const std::string& journalPath,
                                               const Command* commands, u32 count,
                                               const char* stringBlob, u32 stringBlobSize);

    /// Lê o journal e devolve os comandos para reaplicar.
    [[nodiscard]] static Status read_journal(const std::string& journalPath,
                                             std::vector<Command>& outCommands);

    // --- Leitura --------------------------------------------------------------

    [[nodiscard]] static Status load(Project& out, const std::string& path,
                                     const LoadOptions& options,
                                     LoadReport* outReport = nullptr,
                                     std::string* outError = nullptr);

    /// `load` de um buffer já lido. É o mesmo leitor — o fuzz do parser usa
    /// isto para rodar milhares de iterações sem tocar o disco.
    [[nodiscard]] static Status load_bytes(Project& out, const u8* data, usize size,
                                           const LoadOptions& options,
                                           LoadReport* outReport = nullptr,
                                           std::string* outError = nullptr);

    /// Lê só o cabeçalho e o índice de seções, sem descomprimir nada. A Home
    /// usa isto para validar um arquivo antes de oferecê-lo como "abrir".
    [[nodiscard]] static Status peek(const std::string& path,
                                     FileHeader& outHeader,
                                     std::vector<SectionHeader>& outSections,
                                     std::string* outError = nullptr);

    // --- Migração -------------------------------------------------------------

    /// Registra uma migração para uma seção. Chamado uma vez na inicialização,
    /// com as funções que sabem converter versões antigas.
    static void register_migration(SectionKind kind, u32 fromVersion,
                                   SectionMigrationFn fn) noexcept;

    // --- Não implementado, declarado explicitamente ---------------------------
    //
    //  O formato da versão 1 concentra tudo numa seção por vez. A gravação
    //  incremental de verdade (aproveitar bytes de seções inalteradas do
    //  arquivo existente sem reescrevê-las) exige um gerenciador de blocos
    //  livres e um log de transações — está planejado para a versão 2 do
    //  formato e NÃO está implementado. Quando `SaveOptions::incremental` é
    //  pedido hoje, a gravação é completa e o fato é registrado no relatório.
    [[nodiscard]] static bool incremental_save_implemented() noexcept { return false; }
};

} // namespace aurea
