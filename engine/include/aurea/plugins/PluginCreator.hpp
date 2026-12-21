// =============================================================================
//  Aurea / plugins / PluginCreator.hpp
//
//  CRIAR PLUGIN DENTRO DO APP (20/12/2026, pedido dos usuários aprovado pelo
//  dono). O app edita um RASCUNHO, que é uma pasta comum de plugin:
//
//      <rascunho>/plugin.json
//      <rascunho>/main.frag        (só "shader")
//
//  As regras ficam aqui e no instalador de sempre (PluginManager): o app só
//  monta o plugin.json a partir dos campos da tela. Nada de código nativo:
//  o rascunho só pode ser dos formatos que o motor já valida ("shader" com
//  GLSL compilado pelo glslang e "stack" com embutidos), e o pacote sai com
//  os mesmos arquivos que o instalador aceita.
//
//    · modelos prontos por tipo (templates_json);
//    · a lista de embutidos que podem entrar numa pilha, com os ids dos
//      parâmetros (o plugin.json da pilha pede o id, a tela mostra o rótulo);
//    · as mensagens do instalador em linhas {arquivo, linha, texto} para o
//      editor de código marcar a linha (messages_json);
//    · o empacotador do rascunho (ZIP "stored" com os arquivos da pasta).
//
//  A prévia ao vivo e a conferência (manifesto + glslang + backend + quadro de
//  teste) são `Engine::preview_plugin_draft` / `PluginManager::check_draft`.
// =============================================================================
#pragma once

#include "aurea/core/Result.hpp"
#include "aurea/core/Types.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace aurea {
class EffectRegistry;
}

namespace aurea::plugins::creator {

/// Arquivo do shader do rascunho (um passe).
inline constexpr const char* kDraftShaderFile = "main.frag";
/// Quantos arquivos um rascunho leva no pacote (plugin.json + shader + folga).
inline constexpr u32 kMaxDraftFiles = 16;

/// Uma linha de erro para a interface: arquivo, linha (1..; 0 = sem linha) e o texto.
struct Message {
    std::string file;
    u32 line = 0;
    std::string text;
};

/// Quebra a mensagem do instalador ("main.frag: main.frag:3: 'y' : undeclared
/// identifier\nmain.frag:5: ...", "plugin.json: stack[0] ...") em linhas.
[[nodiscard]] std::vector<Message> parse_messages(std::string_view message);

/// `parse_messages` em JSON: [{"file","line","text"}].
[[nodiscard]] std::string messages_json(std::string_view message);

/// Embutido que pode entrar numa pilha de plugin (a mesma regra do instalador).
[[nodiscard]] bool stackable_effect(std::string_view key) noexcept;

/// Os modelos e o que a tela de criação precisa saber do motor, em JSON:
///   {"templates":[{"id","kind","name":{loc},"manifest":{...},"shader":"..."}],
///    "icons":["wand",...],
///    "stackable":[{"key","type","name","category",
///                  "params":[{"i","id","type","min","max","def":[..],"options"}]}]}
/// `type` do parâmetro: float, int, bool, enum, color (RGBA linear), angle, point.
/// Parâmetros sem valor fixo possível (curva, degradê, referências) ficam fora.
[[nodiscard]] std::string templates_json(const EffectRegistry& registry);

/// O que o instalador não confere e o rascunho precisa: o "icon" (da lista
/// dos painéis) e que o tipo é um dos que a tela cria. Falso = `error`.
[[nodiscard]] bool check_draft_extras(const std::string& folder, std::string& error);

/// Empacota o rascunho em `outPath` (ZIP stored): plugin.json e os arquivos
/// da pasta (sem subpastas, sem arquivos ocultos, só extensões de plugin).
[[nodiscard]] Status pack_folder(const std::string& folder, const std::string& outPath, std::string& error);

/// O relatório que as pontes devolvem: {"ok","code","message","errors":[...],
/// "ms","width","height"}.
[[nodiscard]] std::string report_json(bool ok, std::string_view code, std::string_view message, f32 ms,
                                      u32 width, u32 height);

} // namespace aurea::plugins::creator
