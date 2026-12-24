// =============================================================================
//  Aurea / plugins / PluginManager.hpp
//
//  Os plugins instalados: a pasta, a instalação (conferir, extrair, compilar,
//  testar, registrar), a lista e a remoção.
//
//  Pasta: `<dir>/<id>/` com o plugin.json e os arquivos do pacote (Android:
//  files/plugins; iOS: Documents/Plugins). Na abertura do motor todo plugin da
//  pasta é lido e compilado de novo (só CPU: glslang → SPIR-V); o módulo de GPU
//  sai sob demanda, quando um projeto usa o efeito.
//
//  Instalar é TRANSACIONAL: o pacote é extraído numa pasta temporária, lido,
//  compilado, compilado de novo pelo backend ativo e desenhado uma vez em
//  256×256 com os padrões; só então ele toma o lugar da versão anterior (mesmo
//  id, versão igual ou mais nova) e entra no registro de efeitos. Qualquer
//  recusa deixa a pasta e o catálogo exatamente como estavam.
//
//  Thread-safe: instalar/remover/listar entre si sob um mutex próprio; o
//  registro de efeitos e o de shaders aceitam leitores em qualquer thread.
// =============================================================================
#pragma once

#include "aurea/core/Result.hpp"
#include "aurea/effects/EffectRegistry.hpp"
#include "aurea/plugins/Plugin.hpp"
#include "aurea/render/RuntimeShaders.hpp"

#include <functional>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace aurea::plugins {

/// O que a instalação pede ao motor (a GPU é dele). Ganchos nulos = sem GPU:
/// o plugin instala só com a compilação do glslang (projeto sem preview).
struct InstallHooks {
    /// Há memória para compilar o plugin e criar os pipelines dele? Chamado antes
    /// do glslang e antes do quadro de teste. Falso = recusa (`error` preenchido).
    std::function<bool(std::string& error)> memoryReady;
    std::function<bool(const ComputeDecl&)> supportsCompute;
    /// Compila o SPIR-V no backend ativo (GPUBackend::create_runtime_shader) e
    /// solta o módulo. Devolve vazio quando o backend aceitou; senão a mensagem.
    std::function<std::string(const runtime_shaders::Source& shader)> compileOnBackend;
    /// Desenha `typeId` sozinho (com os padrões) a partir de `registry` em
    /// kTestRenderSize², mede o quadro já com os pipelines prontos e devolve o
    /// tempo em `ms`. Falha = `error` preenchido.
    std::function<bool(const EffectRegistry& registry, EffectTypeId typeId, f32& ms, std::string& error)> testRender;
};

/// Folga medida do processo. O compilador (glslang e o do driver) não devolve
/// erro sem memória: o alocador do Android fecha o app. No Linux/Android o que
/// acaba primeiro costuma ser o número de mapeamentos (vm.max_map_count), com
/// RAM sobrando: o driver Mali abre vários por pipeline.
struct MemoryRoom {
    u64 availableBytes = ~0ull;   ///< ~0 = não medido
    u64 freeMappings = ~0ull;     ///< ~0 = não medido (só Linux/Android)
    [[nodiscard]] bool enough() const noexcept {
        return availableBytes >= kInstallMinAvailableBytes && freeMappings >= kInstallMinFreeMappings;
    }
    static constexpr u64 kInstallMinAvailableBytes = 128ull << 20;
    static constexpr u64 kInstallMinFreeMappings = 4096;
};
[[nodiscard]] MemoryRoom measure_memory_room() noexcept;

class PluginManager {
public:
    explicit PluginManager(EffectRegistry& registry) noexcept : registry_(registry) {}
    ~PluginManager();
    PluginManager(const PluginManager&) = delete;
    PluginManager& operator=(const PluginManager&) = delete;

    /// A pasta dos plugins. Vazio = sem plugins (instalar recusa).
    void set_directory(std::string directory);
    [[nodiscard]] std::string directory() const;

    /// Lê e registra todo plugin instalado na pasta (abertura do motor). Os que
    /// falham ficam na lista com `ok = false` e o motivo. Devolve os registrados.
    u32 load_all() noexcept;

    /// Instala um `.aureaplugin` (ZIP) ou um `.fs` (ISF). Devolve o id; na
    /// recusa, o `Status` traz o código e uma mensagem para a pessoa em
    /// `detail()` (válida enquanto o gerenciador viver).
    [[nodiscard]] Result<std::string> install(const std::string& path, const InstallHooks& hooks) noexcept;

    /// "Criar plugin" (PluginCreator.hpp): confere um RASCUNHO (pasta com
    /// plugin.json) como a instalação confere — manifesto, glslang, backend e o
    /// quadro de teste de `hooks.testRender` — sem tocar na pasta de plugins
    /// nem no catálogo: o efeito vive num registro de prova e os shaders saem
    /// do registro ao fim. Devolve o tempo do quadro de teste (-1 sem GPU); na
    /// recusa, `detail()` traz a mesma mensagem da instalação (arquivo:linha).
    [[nodiscard]] Result<f32> check_draft(const std::string& folder, const InstallHooks& hooks) noexcept;

    /// Desinstala: o efeito sai do catálogo (projetos guardam a instância e os
    /// valores, como efeito desconhecido), os shaders saem do registro e a
    /// pasta é apagada. Falso = não havia plugin com esse id.
    bool remove(std::string_view id) noexcept;

    [[nodiscard]] std::vector<PluginInfo> list() const;
    [[nodiscard]] std::string list_json() const { return to_json(list()); }

    /// Tira tudo dos registros (encerramento do motor). A pasta fica.
    void shutdown() noexcept;

    // --- 0.3.4 plugins: interface, script e permissões -----------------------
    /// Lê o pacote SEM instalar (a folha de consentimento mostra o que ele
    /// pede). JSON: {ok, error, id, version, name, description, author, kind,
    /// permissions{network[], clipboard, files}, panels, actions, hasScript,
    /// installedVersion}. Nada muda na pasta.
    [[nodiscard]] std::string inspect_json(const std::string& path) noexcept;
    /// Liga/desliga a interface e o script do plugin (gravado em `.estado.json`).
    bool set_enabled(std::string_view id, bool on) noexcept;
    /// Permissões concedidas pela pessoa (kPerm*; só as que o plugin pede valem).
    bool set_granted(std::string_view id, u32 mask) noexcept;
    /// O plugin instalado `id` (cópia). Falso = não há.
    [[nodiscard]] bool find(std::string_view id, PluginInfo& out) const;
    /// `<pasta>/.dados`: dados dos plugins (storage, quadros) fora das pastas
    /// deles — reinstalar mantém; remover apaga.
    [[nodiscard]] std::string data_directory() const;

    // --- Modo seguro -------------------------------------------------------------
    /// O app abriu: conta a sessão. Duas seguidas sem `mark_healthy` (o app caiu
    /// abrindo) e a próxima abre em modo seguro, com os plugins fora do catálogo.
    void begin_session() noexcept;
    /// A sessão chegou inteira até aqui: zera a contagem.
    void mark_healthy() noexcept;
    /// Vale no próximo `load_all`. Desligar também zera a contagem.
    void set_safe_mode(bool on) noexcept;
    [[nodiscard]] bool safe_mode() const noexcept;
    /// O modo seguro veio das quedas, não da pessoa.
    [[nodiscard]] bool safe_mode_automatic() const noexcept;

private:
    struct Installed {
        PluginInfo info;
        std::vector<ShaderId> shaders;
        bool registered = false;
    };
    struct SavedState { bool enabled = true; u32 granted = 0; };
    void load_state_locked();
    void save_state_locked() noexcept;
    void apply_state_locked(PluginInfo& info);
    std::vector<std::pair<std::string, SavedState>> state_;
    u64 generation_ = 0;
    [[nodiscard]] const char* intern(std::string message);
    void unregister_locked(Installed& p) noexcept;

    EffectRegistry& registry_;
    mutable std::mutex mutex_;
    std::string directory_;
    std::vector<Installed> plugins_;
    std::set<std::string> messages_;   ///< textos que `Status::detail` aponta
    u32 stagingCounter_ = 0;
    bool safeMode_ = false;
    bool safeModeAutomatic_ = false;
    [[nodiscard]] u32 read_counter(const char* name) const noexcept;
    void write_counter(const char* name, u32 value) const noexcept;
};

} // namespace aurea::plugins
