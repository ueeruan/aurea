// =============================================================================
//  Aurea / render / ShaderLibrary.hpp
//
//  ShaderCache + PipelineCache + SamplerCache do motor.
//
//  O problema que isto resolve: criar um pipeline custa de 5 a 200 ms. Se isso
//  acontece na primeira vez que um efeito aparece DURANTE o playback, o vídeo
//  congela por um terço de segundo. Três defesas:
//
//   1. SPIR-V PRONTO. Os shaders chegam compilados do build (ShaderIds.hpp) e
//      os módulos são criados uma vez, na inicialização.
//
//   2. CHAVE ESTRUTURAL. O pipeline é identificado por (shaders, blend, formato,
//      sampler imutável) — duas layers com o mesmo efeito dividem o pipeline.
//
//   3. PRÉ-AQUECIMENTO EM DUAS ETAPAS (Fase 8I, §60–62). Na abertura, só os
//      pipelines que TODO projeto usa (composição, vídeo, forma, vetor, texto,
//      máscara, pilha de cor, saída). Os de efeito e de 3D ficam para quando
//      o projeto aberto os tem: o renderer varre a composição quando ela muda
//      e compila o que falta antes do quadro seguinte — fora do playback
//      contínuo, que é onde um pipeline novo congela a imagem. Todo efeito
//      declara os pipelines que usa (Effect::pipelines). O cache de pipeline
//      do driver é persistido em disco pelo backend (com versão, conferência
//      e descarte do arquivo corrompido), então da segunda execução em diante
//      cada compilação é quase só uma consulta.
//
//  `compiles_since_mark()` conta pipelines criados depois que o playback
//  começou. O número certo é ZERO, e há teste e telemetria para isso.
// =============================================================================
#pragma once

#include "aurea/core/Result.hpp"
#include "aurea/render/GPUBackend.hpp"
#include "aurea/shaders/ShaderIds.hpp"

#include <atomic>
#include <deque>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace aurea {

/// Layouts de vértice dos pipelines 3D. Poucos e fixos: cada malha cabe num
/// deles, e o número de variantes de pipeline fica previsível.
///
///   fluxo 0  posição   float3                         (12 B)
///   fluxo 1  shading   normal f3, tangente f4, uv0 f2, uv1 f2, cor u8×4 (48 B)
///   fluxo 2  skin      juntas u16×4, pesos unorm16×4  (16 B)
enum class MeshLayout : u8 {
    None = 0,        ///< o shader gera os vértices (quads 2D)
    PositionOnly,    ///< profundidade/sombra: só o fluxo 0
    Static,          ///< fluxos 0 + 1
    Skinned,         ///< fluxos 0 + 1 + 2
    SkinnedPosition, ///< sombra de malha com skin: fluxos 0 + 2
};

[[nodiscard]] VertexLayout vertex_layout_for(MeshLayout layout) noexcept;

inline constexpr u32 kMeshPositionStride = 12;
inline constexpr u32 kMeshShadingStride = 48;
inline constexpr u32 kMeshSkinStride = 16;

struct PipelineKey {
    ShaderId vertex   = ShaderId::Count;
    ShaderId fragment = ShaderId::Count;
    ShaderId compute  = ShaderId::Count;
    bool          blendEnabled = false;
    BlendMode     blend = BlendMode::Normal;
    SurfaceFormat format = SurfaceFormat::RGBA16F;
    Topology      topology = Topology::TriangleList;
    /// Sampler imutável (conversão YCbCr de um formato externo). 0 = nenhum.
    u64           immutableSampler = 0;

    // --- 3D ------------------------------------------------------------------
    MeshLayout    mesh = MeshLayout::None;
    bool          hasDepth = false;
    bool          depthOnly = false;
    bool          depthTest = false;
    bool          depthWrite = false;
    CompareOp     depthCompare = CompareOp::GreaterOrEqual;   ///< Z reverso
    SurfaceFormat depthFormat = SurfaceFormat::Depth32F;
    CullMode      cull = CullMode::None;
    bool          frontFaceCCW = true;
    f32           depthBiasConstant = 0.0f;
    f32           depthBiasSlope = 0.0f;
    /// MSAA do passe 3D (1 = sem). O pipeline só serve a passes com a mesma
    /// contagem — por isso entra na chave.
    u8            sampleCount = 1;
    /// Recorte glTF MASK por cobertura das amostras (só com MSAA).
    bool          alphaToCoverage = false;
    /// Segundo anexo de cor do passe 3D (MRT: HDR da cena + 2D de exibição).
    bool          hasColor1 = false;
    std::optional<SurfaceFormat> colorFormat1; ///< padrão: mesmo formato do primeiro anexo

    [[nodiscard]] bool is_compute() const noexcept { return compute != ShaderId::Count; }

    [[nodiscard]] static PipelineKey graphics(ShaderId vs, ShaderId fs, SurfaceFormat fmt,
                                              bool blendEnabled = false,
                                              BlendMode mode = BlendMode::Normal) noexcept {
        PipelineKey k;
        k.vertex = vs;
        k.fragment = fs;
        k.format = fmt;
        k.blendEnabled = blendEnabled;
        k.blend = mode;
        return k;
    }
    /// Passe de tela cheia (fullscreen.vert + fragment) — o caso de todo efeito.
    [[nodiscard]] static PipelineKey fullscreen(ShaderId fs, SurfaceFormat fmt) noexcept {
        return graphics(ShaderId::common_fullscreen_vert, fs, fmt);
    }
    [[nodiscard]] static PipelineKey compute_shader(ShaderId cs) noexcept {
        PipelineKey k;
        k.compute = cs;
        return k;
    }

    friend bool operator==(const PipelineKey&, const PipelineKey&) noexcept = default;
};

struct PipelineKeyHash {
    [[nodiscard]] usize operator()(const PipelineKey& k) const noexcept;
};

/// Samplers que todo passe usa. Criados uma vez.
enum class CommonSampler : u8 {
    LinearClamp = 0,   ///< o padrão: bilinear, borda repetida
    LinearBorder,      ///< bilinear, fora da imagem = transparente
    NearestClamp,
    LinearRepeat,
    LinearMirror,
    ShadowCompare,     ///< mapa de sombra: bilinear com comparação (sampler2DShadow)
    LinearAnisotropicClamp, ///< radiance footprint, transparent padded image
    Count,
};

class ShaderLibrary {
public:
    ShaderLibrary() = default;
    ShaderLibrary(const ShaderLibrary&) = delete;
    ShaderLibrary& operator=(const ShaderLibrary&) = delete;

    /// Cria os samplers e os módulos (GLES adia módulos até pipeline/prewarm).
    [[nodiscard]] Status initialize(GPUBackend& backend) noexcept;
    /// Destrói tudo (encerramento normal).
    void shutdown() noexcept;
    /// O dispositivo morreu e levou os objetos: esquece os handles sem
    /// destruí-los. `initialize` recria.
    void forget_device() noexcept;

    [[nodiscard]] bool ready() const noexcept { return backend_ != nullptr; }

    [[nodiscard]] ShaderHandle shader(ShaderId id) const noexcept;
    [[nodiscard]] SamplerHandle sampler(CommonSampler s) const noexcept;
    /// Actual backend limit, also bounded by the common sampler request.
    [[nodiscard]] f32 max_sampler_anisotropy() const noexcept;
    [[nodiscard]] bool supports_rgba16f_storage() const noexcept;
    /// Maior MSAA ≤ `wanted` que o aparelho tem para cor e profundidade (1 = sem).
    [[nodiscard]] u32 msaa_samples(u32 wanted) const noexcept;

    /// Devolve (ou cria) o pipeline. Falha é registrada e o chamador pula o
    /// passe — nunca se desenha com pipeline inválido.
    [[nodiscard]] Result<PipelineHandle> pipeline(const PipelineKey& key) noexcept;

    /// Compila antecipadamente. Devolve quantos foram criados agora.
    /// `processed` (opcional) recebe quantas chaves foram visitadas antes de
    /// parar (set_abort / set_yield): o resto pode ficar para o próximo quadro.
    u32 prewarm(const PipelineKey* keys, u32 count, u32* processed = nullptr) noexcept;
    /// 0.5.2 (E4): o pré-aquecimento para entre um pipeline e o próximo quando
    /// `*abort` fica verdadeiro (prévia: o export começou; export: cancelar).
    /// Numa GPU lenta para compilar (PowerVR GE8320) a lista inteira segurava
    /// o renderMutex_ por dezenas de segundos e a partida do export esperava
    /// sem cancelar. O que não foi compilado compila no primeiro uso.
    void set_abort(const std::atomic<bool>* abort) noexcept { abort_ = abort; }
    /// 1.0.6: o pré-aquecimento também para entre dois pipelines enquanto
    /// `*waiters > 0` — a thread da UI esperando o renderMutex_ (surfaceDestroyed
    /// → detach_surface). Numa PowerVR (PVRUniFlexCompileToHw) a lista inteira
    /// passava dos 5 s e o Android dava ANR (vivo V2134, OPPO CPH2035, SM-A032F).
    void set_yield(const std::atomic<u32>* waiters) noexcept { yield_ = waiters; }
    [[nodiscard]] bool yield_requested() const noexcept {
        return yield_ && yield_->load(std::memory_order_acquire) > 0;
    }

    /// A partir daqui, toda criação de pipeline conta como "durante o
    /// playback" — o painel DEV mostra, e o número certo é zero.
    void mark_steady_state() noexcept { compilesSinceMark_ = 0; steady_ = true; }
    [[nodiscard]] u32 compiles_since_mark() const noexcept { return compilesSinceMark_; }

    [[nodiscard]] u32 pipeline_count() const noexcept { return static_cast<u32>(pipelines_.size()); }
    [[nodiscard]] bool has_pipeline(const PipelineKey& key) const noexcept { return pipelines_.contains(key); }

    /// 1.2.0.1: prévias do navegador de efeitos. Entre `begin_transient` e
    /// `end_transient`, todo pipeline (e, no GLES, todo módulo adiado) criado
    /// aqui é da prévia: rolar o catálogo inteiro (~1000 efeitos) criava um
    /// pipeline por passe de cada efeito e nunca soltava — no Mali o driver
    /// guardava centenas de MB e o app morria sem memória (Scudo, 2245).
    /// `end_transient` destrói os mais antigos até sobrarem `keep`. Um pipeline
    /// que o render normal pedir depois (o efeito foi para a timeline) deixa de
    /// ser da prévia e nunca é destruído por aqui.
    void begin_transient() noexcept { transient_ = true; }
    void end_transient(u32 keep) noexcept;
    [[nodiscard]] u32 transient_pipeline_count() const noexcept {
        return static_cast<u32>(transientKeys_.size());
    }

    /// Optional test/diagnostic timing around the actual backend creation.
    /// Null in normal rendering; no clock reads or log output without a probe.
    using PipelineCreationProbe = void (*)(void*, const PipelineKey&, u64 elapsedNs, bool ok) noexcept;
    void set_pipeline_creation_probe(PipelineCreationProbe probe, void* context) noexcept {
        pipelineProbe_ = probe; pipelineProbeContext_ = context;
    }

    /// Impressão digital (FNV-1a 64) de todo o SPIR-V embutido. É a versão do
    /// cache de pipeline em disco: shader mudou (app atualizado) → o arquivo
    /// antigo é descartado em vez de acumular entradas mortas. Calculada uma
    /// vez por processo (~330 KB de SPIR-V, fração de milissegundo).
    [[nodiscard]] static u64 spirv_fingerprint() noexcept;
    [[nodiscard]] u32 compile_failures() const noexcept { return failures_; }
    [[nodiscard]] const std::string& last_error() const noexcept { return lastError_; }

    // --- Recarga de shader (desenvolvimento, desktop) -------------------------
    //
    // Com `AUREA_SHADER_DIR` apontando para a pasta de .spv do build, o motor
    // recarrega o shader alterado e descarta os pipelines que o usavam. Não é
    // usado no Android de produção: lá os shaders são os embutidos.
    u32 reload_changed(const char* spvDirectory) noexcept;

    /// Shaders que o backend recusou ao criar (ex.: driver GLES que
    /// não compila um shader novo). O resto do motor segue: só os passes que
    /// pedem esse shader ficam sem pipeline e são pulados.
    [[nodiscard]] u32 missing_shaders() const noexcept { return missingShaders_; }

    /// TESTE: todo pipeline que usa `id` falha como se o driver o recusasse
    /// (sem tocar no cache). `ShaderId::Count` desliga.
    void set_test_failing_shader(ShaderId id) noexcept { testFailing_ = id; }

    // --- Shaders de runtime (plugins, RuntimeShaders.hpp) ---------------------
    //
    // Um `ShaderId` acima de `kRuntimeShaderBase` não é do enum gerado: é um
    // shader de plugin registrado em `runtime_shaders`. A biblioteca cria o
    // módulo do backend na primeira vez que um pipeline o pede (como os
    // embutidos adiados) e, quando o registro some (plugin removido ou
    // reinstalado), solta o módulo e todo pipeline que o usava.

    /// Mensagem do backend (tradutor ou driver) do último fracasso ao criar o
    /// shader de runtime `id`; vazio = nenhum.
    [[nodiscard]] std::string runtime_shader_error(ShaderId id) const;
    /// Shaders de runtime com módulo vivo nesta biblioteca (testes).
    [[nodiscard]] u32 runtime_shader_count() const noexcept {
        u32 n = 0;
        for (const auto& [id, entry] : runtime_) n += entry.handle.valid() ? 1u : 0u;
        return n;
    }

private:
    [[nodiscard]] bool ensure_shader(ShaderId id) noexcept;
    [[nodiscard]] bool ensure_runtime_shader(ShaderId id) noexcept;
    /// Solta os módulos e pipelines de shaders de runtime que saíram do registro.
    void sweep_runtime_shaders() noexcept;
    [[nodiscard]] const char* shader_name(ShaderId id, std::string& storage) const;
    GPUBackend* backend_ = nullptr;
    bool deferredShaders_ = false;
    ShaderId testFailing_ = ShaderId::Count;
    u32 missingShaders_ = 0;
    ShaderHandle shaders_[kShaderCount]{};
    u32 shaderRetryRequests_[kShaderCount]{};
    bool rejectedShaders_[kShaderCount]{};
    SamplerHandle samplers_[static_cast<u32>(CommonSampler::Count)]{};
    std::unordered_map<PipelineKey, PipelineHandle, PipelineKeyHash> pipelines_;
    /// Pipelines que falharam → pedidos restantes até tentar de novo.
    static constexpr u32 kRetryAfter = 240;
    std::unordered_map<PipelineKey, u32, PipelineKeyHash> failedKeys_;

    /// SPIR-V recarregado do disco (substitui o embutido enquanto viver).
    std::vector<std::vector<u32>> overrides_;
    std::vector<i64> overrideStamp_;

    u32 failures_ = 0;
    u32 compilesSinceMark_ = 0;
    bool steady_ = false;
    const std::atomic<bool>* abort_ = nullptr;   ///< set_abort
    const std::atomic<u32>* yield_ = nullptr;    ///< set_yield
    PipelineCreationProbe pipelineProbe_ = nullptr;
    void* pipelineProbeContext_ = nullptr;
    std::string lastError_;

    struct RuntimeShader {
        ShaderHandle handle{};
        u32 retryRequests = 0;   ///< recusado: pedidos até tentar de novo
        std::string error;
    };
    std::unordered_map<u16, RuntimeShader> runtime_;
    u64 runtimeGeneration_ = 0;

    // begin_transient / end_transient
    bool transient_ = false;
    std::deque<PipelineKey> transientOrder_;   ///< ordem de criação (pode ter chaves já adotadas)
    std::unordered_set<PipelineKey, PipelineKeyHash> transientKeys_;
    std::vector<ShaderId> transientShaders_;   ///< módulos adiados criados pela prévia
};

} // namespace aurea
