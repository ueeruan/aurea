// =============================================================================
//  Aurea / project / ProjectTrash.hpp
//
//  Lixeira de projetos (1.2.5, pedido dos usuários: "apaguei sem querer um dia
//  inteiro de edição"). Regra única para Android e iOS; as telas só pedem e
//  mostram:
//
//   - "Apagar" na Home MOVE o projeto para `<pasta de projetos>/lixeira/<id>/`:
//     o `.aurea`, as cópias de recuperação e o sidecar (tudo que começa com
//     `<nome>.aurea.`) e a miniatura `<miniaturas>/<nome>.jpg`. Nada é lido nem
//     regravado; a mídia fica onde está.
//   - A pasta `lixeira` NÃO é oculta de propósito: `find_project_files` desce
//     nela, então a mídia de um projeto na lixeira continua "usada" (não vira
//     órfã, não sai na limpeza) até ele ser apagado de vez.
//   - Cada entrada guarda `lixeira.info` (texto, uma chave por linha):
//     `apagado=<segundos unix>` e `origem=<caminho original>`.
//   - Fica `kKeepDays` dias; depois disso `expired` a devolve e a tela apaga de
//     vez (com a liberação da mídia pelo `media_release_plan`, como antes).
//   - Restaurar volta à pasta de projetos dona da lixeira (a mãe dela; no iOS o
//     contêiner muda de caminho numa atualização) com o nome original; se outro
//     projeto já usa o nome, ganha " (2)", " (3)"… (a miniatura acompanha).
//   - Apagar de vez só remove pastas que são entradas da lixeira (filhas
//     diretas com o `lixeira.info`), nunca outro caminho.
// =============================================================================
#pragma once

#include "aurea/core/Result.hpp"
#include "aurea/core/Types.hpp"

#include <string>
#include <vector>

namespace aurea::storage::trash {

/// Nome da pasta da lixeira dentro da pasta de projetos.
inline constexpr const char* kFolder = "lixeira";
/// Arquivo de informação de cada entrada.
inline constexpr const char* kInfo = "lixeira.info";
/// Quantos dias um projeto fica na lixeira.
inline constexpr i64 kKeepDays = 30;

struct Entry {
    std::string id;            ///< nome da pasta da entrada (estável, vai e volta pela ponte)
    std::string directory;     ///< caminho da pasta da entrada
    std::string projectFile;   ///< o `.aurea` dentro da lixeira
    std::string originalPath;  ///< onde ele estava
    std::string thumbnail;     ///< a miniatura dentro da lixeira (vazio = sem)
    std::string metaFile;      ///< o sidecar `.aurea.meta.json` dentro da lixeira (vazio = sem)
    i64 deletedAt = 0;         ///< segundos unix
    i64 expiresAt = 0;         ///< deletedAt + kKeepDays dias
    u64 bytes = 0;             ///< tudo o que a pasta da entrada ocupa
};

/// A pasta da lixeira para uma pasta de projetos.
[[nodiscard]] std::string folder_for(const std::string& projectsDirectory) noexcept;

/// Move o projeto (com as cópias, o sidecar e a miniatura) para a lixeira.
/// `thumbsDirectory` vazio = sem miniatura. Arquivo inexistente = NotFound.
[[nodiscard]] Status move_to_trash(const std::string& projectFile, const std::string& thumbsDirectory,
                                   const std::string& trashDirectory, i64 nowSeconds, Entry& out) noexcept;

/// As entradas, a mais recente primeiro. Pasta sem `lixeira.info` ou sem
/// `.aurea` é ignorada (não é entrada).
[[nodiscard]] Status list(const std::string& trashDirectory, std::vector<Entry>& out) noexcept;

/// Volta a entrada `id` para a pasta original (ou um nome livre ao lado).
/// `restoredPath` = o `.aurea` restaurado.
[[nodiscard]] Status restore(const std::string& trashDirectory, const std::string& id,
                             const std::string& thumbsDirectory, std::string& restoredPath) noexcept;

/// Apaga de vez a entrada `id` (a pasta inteira). Só entradas de verdade.
[[nodiscard]] Status remove(const std::string& trashDirectory, const std::string& id, u64* freedBytes = nullptr) noexcept;

/// As entradas que já passaram de `keepDays` dias em `nowSeconds`.
[[nodiscard]] std::vector<Entry> expired(const std::vector<Entry>& entries, i64 nowSeconds,
                                         i64 keepDays = kKeepDays) noexcept;

} // namespace aurea::storage::trash
