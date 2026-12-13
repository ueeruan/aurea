// =============================================================================
//  Aurea / project / ProjectPackage.hpp
//
//  "Exportar arquivo do projeto" / "Importar arquivo do projeto": o projeto
//  inteiro num ARQUIVO SÓ (`.aureaproj`) para mandar a outra pessoa, a outro
//  aparelho ou guardar fora do app.
//
//  O pacote é um ZIP sem compressão (vídeo e foto já vêm comprimidos; o
//  `.aurea` também): qualquer descompactador abre, e o app lê sem biblioteca.
//
//      manifest.txt        "aurea-project <versão>" + título, app, mídias
//      project.aurea       o projeto, byte a byte
//      media/NNN-nome.ext  a mídia (opção "Incluir mídia")
//      plugins/ID-VER.aureaplugin  os plugins que o projeto usa (idem)
//
//  Importar NUNCA sobrescreve: quem chama escolhe um caminho livre para o
//  `.aurea` e uma pasta nova para a mídia. A mídia que veio no pacote é
//  religada no projeto (caminho novo, deste aparelho); a que não veio fica
//  contada em `missing` — a pessoa usa "Substituir mídia" nessas camadas.
//
//  Um `.aurea` solto também é aceito (sem mídia): é o mesmo projeto.
// =============================================================================
#pragma once

#include "aurea/core/Result.hpp"
#include "aurea/core/Types.hpp"
#include "aurea/project/Asset.hpp"
#include "aurea/project/Project.hpp"

#include <string>
#include <vector>

namespace aurea::package {

/// Versão do pacote que este app escreve. Maior no arquivo = feito por uma
/// versão mais nova do app → `UnsupportedVersion`.
inline constexpr u32 kPackageVersion = 1;
inline constexpr const char* kManifestEntry = "manifest.txt";
inline constexpr const char* kProjectEntry = "project.aurea";

/// Uma mídia que o projeto referencia (um asset com arquivo de origem).
struct MediaRef {
    AssetKind kind = AssetKind::Unknown;
    std::string stored;    ///< como está gravado no projeto
    std::string resolved;  ///< caminho legível neste aparelho (preenchido pelo Engine)
    std::string name;      ///< nome original, para a entrada do pacote
};

/// Mídias do `.aurea` (sem abrir no editor). Só o que cabe num arquivo: vídeo,
/// áudio, imagem, fonte, ambiente (HDRI), vetor e o arquivo do modelo 3D.
[[nodiscard]] Status list_media(const std::string& aureaPath, std::vector<MediaRef>& out) noexcept;
/// O mesmo de `list_media` sobre um projeto já lido (a limpeza de armazenamento
/// lê também as cópias .bak/.tmp e o projeto aberto em memória). Acrescenta a `out`.
void collect_media(const Project& project, std::vector<MediaRef>& out);

/// Uma mídia a incluir: `stored` é a chave (igual à do projeto), `readable`
/// é de onde ler agora (no Android pode ser `/proc/self/fd/N`).
struct MediaFile {
    std::string stored;
    std::string readable;
    std::string name;
};

/// Um plugin instalado que vai no pacote: `directory` é a pasta dele.
struct PluginFile {
    std::string id;
    std::string version;
    std::string directory;
};

/// Plugins que o `.aurea` usa (sem abrir no editor).
[[nodiscard]] Status list_plugins(const std::string& aureaPath, std::vector<PluginRef>& out) noexcept;

struct ExportResult {
    u32 included = 0;
    u32 skipped = 0;       ///< pedida mas ilegível agora (fica de fora, sem falhar)
    u64 bytes = 0;
};

/// 1.2.0 (F12): a organização do projeto na biblioteca (fixado, favorito, tags).
/// Viaja no manifesto do pacote (linhas `pinned`, `favorite`, `tag`); pacote antigo
/// ou app antigo ignoram (linha desconhecida), então não muda a versão do pacote.
struct LibraryInfo {
    bool pinned = false;
    bool favorite = false;
    std::vector<std::string> tags;
};

/// Escreve o pacote em `outPath` (temporário + rename: nunca um pacote pela
/// metade). `media` vazio = só o projeto.
[[nodiscard]] Status write_package(const std::string& aureaPath, const std::string& outPath,
                                   const std::string& title, const std::string& appVersion,
                                   const std::vector<MediaFile>& media, ExportResult* result = nullptr,
                                   const std::vector<PluginFile>& plugins = {},
                                   const LibraryInfo* library = nullptr) noexcept;

struct ImportResult {
    std::string title;       ///< título gravado no pacote (vazio num `.aurea` solto)
    std::string appVersion;  ///< versão do app que exportou
    u32 relinked = 0;        ///< mídias religadas aos arquivos extraídos
    u32 missing = 0;         ///< mídias do projeto que não vieram no pacote
    /// Plugins que vieram no pacote: `directory` aqui é o `.aureaplugin` extraído.
    /// O motor não instala: quem instala é a pessoa, na folha de consentimento.
    std::vector<PluginFile> plugins;
    /// 1.2.0 (F12): fixado, favorito e tags gravados no pacote (vazio no pacote antigo).
    LibraryInfo library;
};

/// Lê o pacote (ou um `.aurea` solto): grava o projeto em `projectOut` (que
/// NÃO pode existir) e a mídia em `mediaDir` (criada; nomes únicos). Erros:
///   UnsupportedFormat   não é um projeto do Aurea
///   UnsupportedVersion  feito por uma versão mais nova do app
///   CorruptData         o projeto dentro não abre (ou o pacote está cortado)
///   IoError / StorageFull  arquivo ilegível / sem espaço
/// Em qualquer erro nada fica para trás (projeto e mídia extraída saem).
/// Também aceita (bugs 0.3.4) o pacote recompactado por outro programa:
/// entradas "deflate", tudo dentro de uma pasta por cima, ou um zip com um
/// `.aurea` só (sem manifesto). O nome do arquivo não importa: o conteúdo diz.
[[nodiscard]] Status read_package(const std::string& packagePath, const std::string& projectOut,
                                  const std::string& mediaDir, ImportResult& out) noexcept;

/// Append one complete .aureaproj to a private, disposable backup file. Call in
/// order starting at zero. A reader rejects a truncated or unfinished backup.
[[nodiscard]] Status append_backup_project(const std::string& backupPath, const std::string& packagePath,
                                           u32 index, u32 count) noexcept;

struct BackupRestoreResult {
    u32 projects = 0;
    std::vector<PluginFile> plugins;
};

/// Validate and unpack every project before publishing copies to the library.
/// `batchId` uniquely identifies folders owned by this invocation.
[[nodiscard]] Status restore_backup(const std::string& backupPath, const std::string& projectsDir,
                                    const std::string& mediaRoot, const std::string& batchId,
                                    BackupRestoreResult& out) noexcept;

/// Extract model ZIPs (stored/deflate) into a NEW directory. Relative paths are
/// preserved; unsafe names, CRC errors and excessive memory/disk costs fail
/// without leaving partial files. Native pickers call the same implementation.
/// `diskLimit`: soma dos arquivos extraídos (modelo 3D: 512 MB; sequência de
/// imagens: maior, ver EngineImageSequence.cpp).
[[nodiscard]] Status extract_model_archive(const std::string& archivePath, const std::string& directory,
                                          std::vector<std::string>& files, u64 diskLimit = 512ull << 20) noexcept;

/// Troca o caminho das mídias do `.aurea` (chave = caminho gravado). Devolve
/// quantos assets mudaram. Usado pelo `read_package`; exposto para teste.
[[nodiscard]] Status relink_media(const std::string& aureaPath,
                                  const std::vector<std::pair<std::string, std::string>>& storedToNew,
                                  u32* relinked = nullptr) noexcept;

} // namespace aurea::package
