// =============================================================================
//  Aurea / render / FrameGraph.hpp
//
//  AureaFrameGraph — o plano de GPU de um frame.
//
//  Quem monta o frame (compositor, efeitos) DECLARA: "este passe lê A e B e
//  escreve C". O grafo então decide, sozinho:
//
//    - a ORDEM (por dependência, com a ordem de declaração como desempate);
//    - o que PODAR (passe cujo resultado ninguém lê não roda);
//    - o TEMPO DE VIDA de cada textura (primeiro e último uso);
//    - o REAPROVEITAMENTO: duas texturas transitórias cujas vidas não se
//      cruzam usam a MESMA textura física. A textura A morre no passe 2 e a
//      mesma memória vira a textura B no passe 4. Numa cadeia de efeitos em
//      4K isso é a diferença entre caber e ser morto pelo sistema;
//    - as BARREIRAS: cada passe declara como usa cada recurso, e o grafo emite
//      a transição de estado antes dele. Nenhum passe gerencia layout;
//    - os RENDER PASSES: o passe de raster só desenha; begin/end, load op e
//      clear são do grafo.
//
//  Custo por frame: o grafo é remontado do zero a cada frame (é barato: dezenas
//  de passes), mas NÃO aloca em regime — os vetores mantêm a capacidade, os
//  callbacks são `InplaceFunction` e as texturas físicas vêm de um pool que
//  sobrevive entre frames. Em playback estacionário, texturas criadas por frame
//  = 0 (há teste para isso).
// =============================================================================
#pragma once

#include <atomic>

#include "aurea/core/InplaceFunction.hpp"
#include "aurea/core/Result.hpp"
#include "aurea/core/Types.hpp"
#include "aurea/render/GPUBackend.hpp"

#include <string>
#include <vector>

namespace aurea {

/// Etapas do pipeline de composição — agrupam o tempo no painel DEV.
enum class PassStage : u8 {
    Upload = 0,
    Decode,        ///< conversão de cor do frame do decoder
    Transform,
    Mask,
    Effects,
    Scene3D,
    Particles,
    Text,
    Composite,
    PostProcess,
    Output,        ///< codificação para o display / encoder
    _Count,
};

[[nodiscard]] constexpr const char* to_string(PassStage s) noexcept {
    switch (s) {
        case PassStage::Upload:      return "upload";
        case PassStage::Decode:      return "cor-do-video";
        case PassStage::Transform:   return "transform";
        case PassStage::Mask:        return "mascara";
        case PassStage::Effects:     return "efeitos";
        case PassStage::Scene3D:     return "3d";
        case PassStage::Particles:   return "particulas";
        case PassStage::Text:        return "texto";
        case PassStage::Composite:   return "composicao";
        case PassStage::PostProcess: return "pos-processo";
        case PassStage::Output:      return "saida";
        case PassStage::_Count:      break;
    }
    return "?";
}

enum class PassKind : u8 { Raster = 0, Compute, Transfer };

/// Referência a um recurso lógico do grafo deste frame.
struct FGTexture {
    u32 index = kInvalidIndex;
    [[nodiscard]] bool valid() const noexcept { return index != kInvalidIndex; }
    friend constexpr bool operator==(FGTexture, FGTexture) noexcept = default;
};

class FrameGraph;

/// O que um passe recebe ao executar.
struct PassContext {
    CommandList& cmds;
    const FrameGraph& graph;
    [[nodiscard]] TextureHandle texture(FGTexture t) const noexcept;
    [[nodiscard]] const TextureDesc& desc(FGTexture t) const noexcept;
};

/// Capacidade 512: o bloco de parâmetros do Aurea Particular são 20 vec4
/// (320 B) mais a matriz e os identificadores do passe, e isso não cabe nos
/// 256 anteriores. O `static_assert` do InplaceFunction é quem avisa quando
/// um passe cresce demais — foi ele que pegou este caso.
using PassFn = InplaceFunction<void(PassContext&), 512>;

// -----------------------------------------------------------------------------
// Pool de texturas transitórias. Sobrevive entre frames.
//
// É daqui que o grafo tira as texturas físicas. Uma textura devolvida no fim do
// frame N pode ser pega no frame N+1 sem espera: numa única fila de GPU, a
// barreira do primeiro uso no frame novo já ordena depois das leituras do
// frame velho. O que NÃO pode acontecer é destruir a textura com a GPU ainda
// lendo — e a destruição passa pelo backend, que adia até o fence.
// -----------------------------------------------------------------------------
class TransientTexturePool {
public:
    /// Uma textura parada por mais que isto é destruída. 120 frames = 2 s a
    /// 60 Hz: sobrevive a uma pausa curta, mas não acumula as resoluções de
    /// cada modo de preview que o usuário já testou.
    explicit TransientTexturePool(u32 idleFramesBeforeDestroy = 120) noexcept
        : idleFrames_(idleFramesBeforeDestroy) {}

    void begin_frame(GPUBackend& backend, u64 frameNumber) noexcept;
    [[nodiscard]] TextureHandle acquire(const TextureDesc& desc) noexcept;
    [[nodiscard]] Result<TextureHandle> acquire_checked(const TextureDesc& desc) noexcept;
    void release(TextureHandle texture) noexcept;
    /// Quarantine an aborted submission's persistent target. The handle never
    /// returns to the free pool; native destruction waits for GPU completion.
    void retire(TextureHandle texture, u64 lastSubmittedFrame) noexcept;
    void end_frame() noexcept;
    /// Between submissions, after a successful fence: discard only free
    /// entries whose last use is complete. Backend counters remain authoritative.
    u32 trim_unreferenced(u64 completedFrame) noexcept;

    /// Soft retention budget: required live textures are never evicted.
    /// Applied on the render thread; safe to update from device policy callbacks.
    void set_budget(u64 bytes) noexcept { budget_.store(bytes, std::memory_order_relaxed); }
    /// Admission limit for a live frame. Refuse new targets before the driver
    /// allocates an unbounded effect chain; callers receive OutOfDeviceMemory.
    void set_allocation_limit(u64 bytes) noexcept { allocationLimit_.store(bytes, std::memory_order_relaxed); }
    using KnownResourceUse = u64 (*)(void*) noexcept;
    /// Optional shared admission envelope. Configure between frames; the
    /// callback/context must remain valid until the pool is destroyed. A zero
    /// budget preserves the legacy admission policy. Counters cover tracked
    /// resources, not the complete process working set.
    void set_tracked_resource_budget(u64 bytes, KnownResourceUse knownUse = nullptr, void* context = nullptr) noexcept {
        knownResourceUse_ = knownUse;
        knownResourceContext_ = context;
        trackedResourceBudget_.store(bytes, std::memory_order_relaxed);
    }

    /// 1.1.5 (E4-20 no iOS): folga REAL do processo medida agora pela
    /// plataforma (iOS: os_proc_available_memory, até o jetsam). ~0 = sem
    /// medida. Quando a conta rastreada (orçamento fixo no início do app,
    /// `reservedBytes` = toda a GPU do processo, inclusive UI e redes neurais)
    /// recusa, a textura ainda entra se a folga real comporta ela + a reserva.
    using LiveHeadroom = u64 (*)(void*) noexcept;
    static constexpr u64 kLiveHeadroomReserve = 256ull << 20;
    void set_live_headroom(LiveHeadroom headroom, void* context) noexcept {
        liveHeadroom_ = headroom;
        liveHeadroomContext_ = context;
    }
    [[nodiscard]] bool live_headroom_admits(u64 incomingBytes) const noexcept;
    /// 1.2.6 (P0-2, "o app fecha ao exportar" no iPhone): no iOS o sistema MATA o
    /// processo no limite, sem nenhuma alocação falhar, e a recuperação do export
    /// (soltar caches, cena em etapas) nunca rodava. Com um piso, textura NOVA que
    /// deixaria a folga medida agora abaixo dele é recusada como falta de memória.
    /// `measure` não pode guardar valor velho. 0 = sem guarda (padrão).
    static constexpr u64 kExportHeadroomFloor = 224ull << 20;
    /// Depois de tudo solto e o quadro em etapas: o último degrau antes de falhar.
    static constexpr u64 kExportHeadroomLastFloor = 96ull << 20;
    void set_headroom_floor(LiveHeadroom measure, void* context, u64 floorBytes) noexcept {
        floorHeadroom_ = measure; floorContext_ = context; headroomFloor_ = floorBytes;
    }
    [[nodiscard]] bool headroom_floor_refuses(u64 incomingBytes) const noexcept;
    /// Destrói tudo. Fechar projeto, perder o dispositivo, encerrar.
    void clear() noexcept;
    /// Esquece tudo SEM destruir: o dispositivo morreu e levou as texturas.
    void forget() noexcept;

    struct Stats {
        u32 alive = 0;
        u32 inUse = 0;
        u64 bytes = 0;
        u32 createdThisFrame = 0;
        u32 destroyedThisFrame = 0;
        u64 createdTotal = 0;
    };
    [[nodiscard]] const Stats& stats() const noexcept { return stats_; }

private:
    struct Entry {
        TextureDesc   desc{};
        TextureHandle texture{};
        u64           lastUsedFrame = 0;
        bool          inUse = false;
        u32           epoch = 0;   // GPUBackend::transient_attachment_epoch na criação
    };
    GPUBackend* backend_ = nullptr;
    std::vector<Entry> entries_;
    u64 frame_ = 0;
    LiveHeadroom floorHeadroom_ = nullptr;
    void* floorContext_ = nullptr;
    u64 headroomFloor_ = 0;
    u64 frameHeadroom_ = ~0ull;    ///< folga no começo do quadro (guarda ligada)
    u64 frameStartBytes_ = 0;      ///< bytes do pool no começo do quadro
    u32 idleFrames_ = 120;
    Stats stats_{};
    std::atomic<u64> budget_{128ull << 20};
    std::atomic<u64> allocationLimit_{~u64{0}};
    std::atomic<u64> trackedResourceBudget_{0};
    KnownResourceUse knownResourceUse_ = nullptr;
    void* knownResourceContext_ = nullptr;
    LiveHeadroom liveHeadroom_ = nullptr;
    void* liveHeadroomContext_ = nullptr;
    [[nodiscard]] bool tracked_admission(const TextureDesc& desc, u64 incomingBytes, u64 poolBytes,
        bool reuse = false, const char* phase = "pre-create") const noexcept;
    void trim_for(u64 incomingBytes) noexcept;
};

// -----------------------------------------------------------------------------
// O grafo
// -----------------------------------------------------------------------------
class FrameGraph {
public:
    FrameGraph();
    FrameGraph(const FrameGraph&) = delete;
    FrameGraph& operator=(const FrameGraph&) = delete;

    // --- Declaração -----------------------------------------------------------

    /// Zera a declaração do frame. Mantém a capacidade dos vetores.
    void reset() noexcept;

    /// Textura transitória: existe só neste frame, o grafo escolhe a física.
    [[nodiscard]] FGTexture create_texture(const char* name, const TextureDesc& desc) noexcept;

    /// Textura que vem de fora (backbuffer, frame importado do decoder, alvo
    /// do export). Nunca é reaproveitada nem criada pelo grafo.
    [[nodiscard]] FGTexture import_texture(const char* name, TextureHandle texture,
                                           const TextureDesc& desc) noexcept;

    /// Passe de raster: desenha em `colorTarget`. O grafo abre e fecha o
    /// render pass com o `load` pedido.
    u32 add_raster_pass(const char* name, PassStage stage, FGTexture colorTarget,
                        LoadOp load, Vec4 clear, PassFn fn) noexcept;
    /// Passe 3D: cor (opcional — inválida = só profundidade, sombra) e
    /// profundidade. `storeDepth` quando outro passe lê a profundidade depois.
    u32 add_raster_pass_depth(const char* name, PassStage stage, FGTexture colorTarget, LoadOp load, Vec4 clear,
                              FGTexture depthTarget, LoadOp depthLoad, bool storeDepth, f32 clearDepth,
                              PassFn fn) noexcept;
    /// Segundo alvo de cor (MRT) de um passe de raster já declarado. Mesmo
    /// `load`/`clear` da cor 0.
    void set_color1(u32 pass, FGTexture colorTarget1) noexcept;
    /// MSAA: alvos de 1 amostra que recebem o resolve no fim do passe (cor 0,
    /// cor 1 e profundidade — a amostra 0). Os multiamostrados do passe
    /// devem ser transitórios: o que sai do passe é o resolve.
    void set_resolve(u32 pass, FGTexture color, FGTexture color1 = {}, FGTexture depth = {}) noexcept;
    u32 add_compute_pass(const char* name, PassStage stage, PassFn fn) noexcept;
    u32 add_transfer_pass(const char* name, PassStage stage, PassFn fn) noexcept;

    /// Leitura em shader (amostragem).
    void read(u32 pass, FGTexture texture) noexcept;
    /// Escrita de compute em image2D.
    void write_storage(u32 pass, FGTexture texture) noexcept;
    void copy_source(u32 pass, FGTexture texture) noexcept;
    void copy_destination(u32 pass, FGTexture texture) noexcept;

    /// Passe com efeito fora do grafo (leitura de volta, marcação). Nunca é
    /// podado.
    void mark_side_effect(u32 pass) noexcept;

    /// Saída do frame e o estado em que ela deve terminar (`Present` para o
    /// swapchain, `ShaderRead` para uma textura de cache, `TransferSrc` para
    /// leitura de volta). Sem saída, todo passe é podado.
    void set_output(FGTexture texture, ResourceState finalState) noexcept;

    // --- Compilação -----------------------------------------------------------

    /// Ordena, poda, calcula vidas, escolhe texturas físicas e planeja as
    /// barreiras. Falha em ciclo e em leitura de textura nunca escrita.
    [[nodiscard]] Status compile(TransientTexturePool& pool) noexcept;

    /// Validate and retain the same sorted/cull/lifetime plan without admitting
    /// every physical texture at once. Existing physical assignments must first
    /// have been returned by release(); callbacks and imported outputs survive.
    [[nodiscard]] Status prepare_segments() noexcept;
    /// Admit the next consecutive range of the prepared plan. Textures whose
    /// last reader is in a later range remain held across GPU submissions.
    [[nodiscard]] Status compile_segment(TransientTexturePool& pool, u32 first, u32 count) noexcept;
    /// Caller has completed the current segment's real GPU fence. Return only
    /// its dead physical slots; outputs and later readers remain held. This does
    /// not credit backend reservation: trim/begin-frame still collect backing.
    void release_completed_segment(TransientTexturePool& pool) noexcept;

    // --- Execução -------------------------------------------------------------

    /// Grava os passes na ordem compilada. Com `timers`, cada passe vira uma
    /// medição de GPU com o nome dele.
    void execute(CommandList& cmds, bool timers) noexcept;

    /// After recording a whole graph, transfer one of its pooled outputs to
    /// the caller. The caller keeps the texture alive through GPU completion
    /// and is responsible for releasing or retiring it through the same pool.
    [[nodiscard]] TextureHandle take_output(FGTexture texture) noexcept;

    /// Devolve as físicas ao pool. Chamado depois de `execute`.
    void release(TransientTexturePool& pool) noexcept;

    // --- Consultas ------------------------------------------------------------

    [[nodiscard]] TextureHandle physical(FGTexture t) const noexcept;
    [[nodiscard]] const TextureDesc& desc(FGTexture t) const noexcept;

    struct Stats {
        u32 passesDeclared = 0;
        u32 passesExecuted = 0;
        u32 passesCulled = 0;
        u32 transientTextures = 0;   ///< lógicas
        u32 physicalTextures = 0;    ///< distintas usadas neste frame
        u32 aliasedTextures = 0;     ///< lógicas que reusaram física do mesmo frame
        u32 barriers = 0;
        u64 transientBytes = 0;      ///< soma das físicas distintas
        u64 segmentEstimatedPeakBytes = 0; ///< logical live peak, not driver residency
        u64 segmentBaselinePeakBytes = 0;
        u64 segmentGreedyPeakBytes = 0;
        u32 segmentReorderedPasses = 0;
    };
    [[nodiscard]] const Stats& stats() const noexcept { return stats_; }

    /// Ordem de execução (índices de passe), sem os podados.
    [[nodiscard]] const std::vector<u32>& order() const noexcept { return order_; }
    [[nodiscard]] u32 pass_count() const noexcept { return static_cast<u32>(passes_.size()); }
    [[nodiscard]] const char* pass_name(u32 p) const noexcept { return passes_[p].name; }
    [[nodiscard]] PassStage pass_stage(u32 p) const noexcept { return passes_[p].stage; }
    [[nodiscard]] bool pass_culled(u32 p) const noexcept { return passes_[p].culled; }
    [[nodiscard]] u32 resource_count() const noexcept { return static_cast<u32>(resources_.size()); }

    struct PassMetrics {
        u64 cpuRecordNs = 0;
        u64 estimatedReadBytes = 0;
        u64 estimatedWriteBytes = 0;
        u64 workingSetBytes = 0;
        bool cpuMeasured = false;
    };
    /// Recording CPU time is sampled only when execute(timers=true).
    /// Traffic estimates count each declared resource once per direction,
    /// excluding discarded attachments. They describe full-resource traffic,
    /// without shader tap counts, compression or hardware cache measurements.
    [[nodiscard]] PassMetrics pass_metrics(u32 pass) const noexcept;

    /// Índice da física usada por uma textura lógica (para testes de
    /// aliasing). kInvalidIndex se importada ou podada.
    [[nodiscard]] u32 physical_slot(FGTexture t) const noexcept;

    /// Barreira planejada — exposta para teste.
    struct PlannedBarrier {
        u32 resource = kInvalidIndex;
        ResourceState state = ResourceState::Undefined;
        bool discard = false;
    };
    /// Barreiras emitidas antes do passe `p` (vazio se podado).
    void barriers_before(u32 p, std::vector<PlannedBarrier>& out) const;

    /// Texto do plano, para o painel DEV. Aloca — só sob demanda.
    [[nodiscard]] std::string dump() const;

private:
    enum class Access : u8 { Read = 0, ColorWrite, StorageWrite, CopySrc, CopyDst, DepthWrite, ResolveWrite,
                             DepthResolveWrite };

    struct AccessRecord {
        u32 pass = 0;
        u32 resource = 0;
        Access access = Access::Read;
    };

    struct Resource {
        const char*   name = "";
        TextureDesc   desc{};
        TextureHandle physical{};
        bool          imported = false;
        bool          isOutput = false;
        bool          alive = false;
        ResourceState finalState = ResourceState::ShaderRead;
        u32           firstUse = kInvalidIndex;   ///< posição em order_
        u32           lastUse  = kInvalidIndex;
        u32           slot = kInvalidIndex;       ///< índice em slots_
    };

    struct Pass {
        const char* name = "";
        PassStage   stage = PassStage::Composite;
        PassKind    kind = PassKind::Raster;
        FGTexture   colorTarget{};
        LoadOp      load = LoadOp::Clear;
        FGTexture   depthTarget{};
        LoadOp      depthLoad = LoadOp::Clear;
        bool        storeDepth = false;
        f32         clearDepth = 1.0f;
        f32         clear[4] = {0, 0, 0, 0};
        FGTexture   colorTarget1{};
        FGTexture   resolve{};
        FGTexture   resolve1{};
        FGTexture   depthResolve{};
        PassFn      fn;
        bool        sideEffect = false;
        bool        culled = false;
        u32         accessBegin = 0;   ///< faixa em sortedAccess_
        u32         accessCount = 0;
        u32         barrierBegin = 0;  ///< faixa em barriers_
        u32         barrierCount = 0;
        u64         cpuRecordNs = 0;
        bool        cpuMeasured = false;
    };

    /// Uma textura física deste frame. Várias lógicas podem apontar para ela.
    struct Slot {
        TextureHandle texture{};
        TextureDesc   desc{};
        bool          free = false;   ///< disponível para reuso neste frame
    };

    void add_access(u32 pass, FGTexture t, Access a) noexcept;
    [[nodiscard]] bool sort_passes() noexcept;
    [[nodiscard]] bool order_segments_by_memory() noexcept;
    [[nodiscard]] u64 estimate_order_peak() noexcept;
    void cull() noexcept;
    [[nodiscard]] Status prepare_plan(bool memoryAware = false) noexcept;
    void plan_lifetime_events() noexcept;
    [[nodiscard]] Status assign_physical(TransientTexturePool& pool, u32 first, u32 end) noexcept;
    void plan_barriers(u32 first, u32 end) noexcept;

    std::vector<Pass>          passes_;
    std::vector<Resource>      resources_;
    std::vector<AccessRecord>  accesses_;
    std::vector<AccessRecord>  sortedAccess_;
    std::vector<u32>           order_;
    std::vector<u32>           outputs_;
    std::vector<Slot>          slots_;
    std::vector<PlannedBarrier> barriers_;
    std::vector<PlannedBarrier> finalBarriers_;

    // Temporários da compilação, mantidos para não alocar por frame.
    std::vector<u32> indegree_;
    std::vector<u32> edges_;       ///< pares (pred, succ) achatados
    std::vector<u32> edgeBegin_;   ///< CSR: início dos sucessores de cada passe
    std::vector<u32> succ_;
    std::vector<u32> fill_;
    std::vector<u32> queue_;       ///< heap mínimo (desempate pelo menor índice)
    std::vector<ResourceState> tracked_;
    // Fase 8C: compilação LINEAR no número de acessos. Antes, a busca do
    // produtor varria todos os acessos por acesso (quadrático): 200 camadas
    // com efeitos custavam 7,9 ms de CPU só para ordenar o grafo no host.
    std::vector<u32> passBucket_;  ///< contagem por passe (ordenação estável sem alocar)
    std::vector<u32> resBegin_;    ///< CSR: acessos de cada recurso, na ordem dos passes
    std::vector<u32> resAccess_;
    std::vector<u32> writers_;     ///< escritores (passes distintos) do recurso em curso
    std::vector<u32> bornBegin_;   ///< CSR: recursos que nascem / morrem em cada posição
    std::vector<u32> born_;
    std::vector<u32> diesBegin_;
    std::vector<u32> dies_;
    std::vector<u32> memoryRemaining_;
    std::vector<u32> memorySeen_;
    std::vector<u8> memoryResident_;
    std::vector<u32> memoryBaselineOrder_;
    std::vector<u64> memoryBornBytes_, memoryFreedBytes_;

    Stats stats_{};
    bool segmentPlan_ = false;
    u32 segmentFirst_ = 0, segmentEnd_ = 0;
    bool  compiled_ = false;
    bool  recorded_ = false;
};

} // namespace aurea
