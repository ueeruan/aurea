// =============================================================================
//  Aurea / Engine.hpp
//
//  A fachada. É o ÚNICO cabeçalho que a bridge JNI e a ObjC++ incluem.
//
//  Contrato da fronteira:
//
//   1. NADA de ponteiro do motor cruza para a UI. Só handles (u64) e POD.
//   2. A UI NÃO processa frame e NÃO dita o ritmo do preview. O preview tem a
//      SUA thread de render, pacificada pelo vsync do swapchain; a UI só manda
//      comandos e lê estado. Recomposição do Compose não toca no preview, e um
//      preview pesado não trava a interface.
//   3. Um frame da UI são poucas travessias: `submit_commands` (lock-free),
//      `fill_status` e, no painel DEV, `fill_perf`.
//
//  Threads:
//
//      UI ─ submit_commands ──► fila lock-free ─┐
//      UI ─ fill_status/query_* ─(lock do modelo, curto)
//                                                ▼
//      render ─ [lock do modelo] drena, avança o playback, prepara o snapshot
//             ─ [sem lock] FrameGraph → GPU → swapchain
//      decode (uma por fonte) ─ MediaCodec → cache de frames → acorda o render
// =============================================================================
#pragma once

#include "aurea/text/Captions.hpp"
#include "aurea/effects/CubeLut.hpp"
#include "aurea/project/AeImport.hpp"

namespace aurea::ae { struct ProjectImportMedia; }
#include "aurea/project/AlightMotion.hpp"
#include "aurea/project/Presets.hpp"
#include "aurea/project/ProjectPackage.hpp"
#include "aurea/export/ExportSink.hpp"
#include "aurea/export/ImageEncode.hpp"
#include "aurea/rig/AutoRig.hpp"
#include "aurea/scene3d/Importer.hpp"
#include "aurea/scene3d/ModelBudget.hpp"
#include "aurea/scene3d/Text3D.hpp"
#include "aurea/scene3d/Image3D.hpp"
#include "aurea/scene3d/Shape3D.hpp"
#include "aurea/scene3d/Terrain.hpp"
#include "aurea/text/FontManager.hpp"

#include "aurea/bridge/BridgePods.hpp"
#include "aurea/command/CommandQueue.hpp"
#include "aurea/command/History.hpp"
#include "aurea/core/Result.hpp"
#include "aurea/core/Time.hpp"
#include "aurea/core/Types.hpp"
#include "aurea/effects/EffectRegistry.hpp"
#include "aurea/expr/Expression.hpp"
#include "aurea/jobs/JobSystem.hpp"
#include "aurea/media/ImageCache.hpp"
#include "aurea/media/ImageSequence.hpp"
#include "aurea/media/MediaManager.hpp"
#include "aurea/media/ThumbnailService.hpp"
#include "aurea/memory/MemoryManager.hpp"
#include "aurea/platform/DeviceCapabilities.hpp"
#include "aurea/playback/Playback.hpp"
#include "aurea/plugins/PluginManager.hpp"
// 0.3.4 plugins: runtime de script dos plugins (painéis, API de objetos).
#include "aurea/plugins/PluginRuntime.hpp"
#include "aurea/tracking/RealCameraCapture.hpp"
#include "aurea/project/Project.hpp"
#include "aurea/project/MediaStorage.hpp"
#include "aurea/render/GPUBackend.hpp"
#include "aurea/render/RenderScheduler.hpp"
#include "aurea/render/Renderer.hpp"
#include "aurea/render/PreviewRefill.hpp"
#include "aurea/render/PreviewCachePolicy.hpp"
#include "aurea/render/PreRender.hpp"
#include "aurea/render/PreRenderCache.hpp"
#include "aurea/render/PreRenderPlan.hpp"
#include "aurea/hyper/Hyper.hpp"

#include <array>
#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

namespace aurea::character { struct MotionOptions; }
namespace aurea { class OfflineFrameRenderer; }
namespace aurea::psd { struct FrameStack; }
namespace aurea::ai { class BgMatteStore; }
namespace aurea::export_checkpoint { struct SourceIdentity; }
namespace aurea {
class PreRenderCache;
/// Job Hyper: o projeto temporário e o grafo de um export (src/hyper/HyperExport.hpp).
struct HyperExportOverride;

/// Stable bridge values. Timing arrangements move whole layers without trimming.
enum class LayerTimeArrangement : u32 {
    AlignStarts = 0, Sequence = 1, AlignEnds = 2,
    DistributeStarts = 3, DistributeGaps = 4,
    StartsAtPlayhead = 5, EndsAtPlayhead = 6,
};

enum class EngineState : u8 {
    Uninitialized = 0,
    Ready,
    Rendering,
    Exporting,
    Suspended,     ///< app em segundo plano
    ShuttingDown,
    Failed,
};

/// O que a UI recebe depois de um frame.
struct EngineStatus {
    EngineState state = EngineState::Uninitialized;
    Errc lastError = Errc::Ok;
    /// 0.4.6: 384 (era 128) para caber o começo do log do driver quando os
    /// shaders básicos não compilam (Engine::initialize).
    char lastErrorDetail[384]{};

    f32  currentFps = 0.0f;
    f32  averageFrameMs = 0.0f;
    u32  previewWidth = 0;
    u32  previewHeight = 0;
    u32  previewNumerator = 1;
    u32  previewDenominator = 1;
    bool previewAuto = true;

    FrameIndex playhead{0};
    FrameIndex duration{0};
    bool playing = false;
    f64  compFps = 0.0;
    u32  compWidth = 0;
    u32  compHeight = 0;

    u32  layerCount = 0;
    u32  selectedCount = 0;
    u32  thumbnailGeneration = 0;
    u32  modelRevision = 0;

    bool canUndo = false;
    bool canRedo = false;
    u32  undoDepth = 0;

    u32  assetCount = 0;

    bool dirty = false;
    bool recoveryAvailable = false;

    u32  droppedFrames = 0;
    f32  gpuMs = 0.0f;
    f32  cpuMs = 0.0f;
    f32  decodeMs = 0.0f;
    u32  passesExecuted = 0;
    u32  passesCulled = 0;
    f32  cacheHitRate = 0.0f;
    u64  gpuMemoryBytes = 0;
    u64  cpuMemoryBytes = 0;
    f32  memoryPressure = 0.0f;
};

struct EngineTelemetry {
    FrameStats frame{};
    u32  workerCount = 0;
    u64  jobsCompleted = 0;
    u32  queueDepth[static_cast<u8>(JobPriority::Count)]{};
    u32  shaderCount = 0;
    u32  pipelineCount = 0;
    f32  pipelineHitRate = 0.0f;
    u32  shaderFailures = 0;
    u32  physicalResources = 0;
    u32  logicalResources = 0;
    u32  frameCacheEntries = 0;
    f32  frameCacheHitRate = 0.0f;
    u32  adaptiveScaleChanges = 0;
    // Preview AUTO 2.0 (Fase 8C §164): a escala e as reduções em vigor, e o gargalo medido.
    u32  previewDenominator = 1;
    u32  previewHeavyLevel = 0;
    PreviewBottleneck previewBottleneck = PreviewBottleneck::None;
    u32  previewUpBackoff = 1;
    u32  culledLayers = 0;          ///< camadas fora da tela no último quadro (sem decode/passe)
    u32  effectsInPreviewMode = 0;
    u64  undoBlobBytes = 0;
    u64  commandsDropped = 0;
    ThermalState::Level thermal = ThermalState::Level::Unknown;
    bool throttling = false;
};

/// Decodifica a imagem de um asset (caminho ou URI da plataforma) em RGBA8
/// sRGB com alfa reto. É a plataforma que sabe abrir `content://` e decodificar
/// JPEG/PNG/HEIC; o motor só guarda a origem no projeto e pede de volta ao abrir.
using ImageLoaderFn = bool (*)(const char* sourcePath, ImagePixels& out, void* ctx);

struct EngineConfig {
    /// Backend gráfico, criado pela plataforma (Vulkan no Android e no host de
    /// testes, Metal no iOS). O motor assume a posse. Nulo = sem GPU (a
    /// timeline, a animação e a serialização funcionam sem preview).
    GPUBackend* backend = nullptr;
    BackendConfig backendConfig{};

    /// Decoders de mídia da plataforma. NÃO é assumida a posse.
    VideoSourceFactory* mediaFactory = nullptr;
    /// Decodificador de imagem da plataforma (reabrir projeto com imagens).
    ImageLoaderFn imageLoader = nullptr;
    void* imageLoaderContext = nullptr;

    /// Encoder/contêiner da plataforma para o export. Nulo = export
    /// indisponível (recusado com NotSupported, nunca fingido).
    ExportSinkFactory exportSinkFactory = nullptr;
    void* exportSinkContext = nullptr;
    /// Persist platform locators (e.g. Android gallery URI) for a frozen export.
    /// iOS/local files already resolve to persistent paths and need no adapter.
    /// 0.3.2 (CheckpointManager): identidade LIMITADA (tamanho, data, blocos
    /// amostrados — export_checkpoint::fd_identity) de uma fonte que a
    /// plataforma abre por URI (Android content://), pelo mesmo caminho que o
    /// export usa para abri-la. Sem isto, ou com erro, um projeto com essa fonte
    /// nunca retoma (recomeça do zero): não se continua com fonte não verificável.
    Status (*exportSourceIdentity)(const std::string& uri, export_checkpoint::SourceIdentity& out,
        const std::atomic<bool>* cancel) noexcept = nullptr;
    Result<std::string> (*exportAssetPathResolver)(const std::string&, const std::string&,
        const std::atomic<bool>*) noexcept = nullptr;
    /// Quadros de export em voo (GPU renderizando um enquanto o encoder recebe
    /// o anterior). 0 = automático (3; 1 sob calor). 1 = serial — o teste de
    /// equivalência compara os dois bytes a bytes.
    u32 exportPipelineDepth = 0;
    /// Hard limit for offline readback leases. Zero derives 8..64 MiB from
    /// the device budget; a single frame exceeding it fails before allocation.
    u64 exportFrameQueueBudgetBytes = 0;
    ExportExecutionProfile exportExecutionProfile = ExportExecutionProfile::Balanced;
    /// Mobile composition video uses a single NV12 handoff, with a bounded
    /// software fallback and exact source frames.
    bool usePortableCompositionExport = false;
    /// Staged bounded 3D exposure path, retaining the original route.
    bool enableBoundedSceneExposure = true;
    /// Admit transient targets against tracked GPU residency and known cache
    /// backing within the existing device budget, instead of a fixed half share.
    /// Other platforms retain the legacy policy until device validation.
    bool enableTrackedGpuAdmission = false;
    /// Rasterize only occupied glyph texels; retain the virtual canvas for effects.
    /// The switch exists for native pixel comparison and controlled rollback.
    bool enableBoundedTextSurface = true;
    /// Watchdog do worker do encoder (export/ExportWatchdog.hpp): sem batida
    /// da plataforma por isto, o motor desiste do worker travado e conclui o
    /// export com falha (EncoderStalled) em vez de esperar o join para sempre.
    /// 0 = adaptativo por fase (export_worker_hang_limit_ns: preparação 20 s,
    /// regime max(12 s, 8 × média por quadro), teto 45 s). Os testes usam menos.
    u32 exportWorkerHangMs = 0;
    /// Render do export sem batida por este tempo = preso no driver (0 = 150 s).
    u32 exportProducerHangMs = 0;
    /// Testes: o render para neste quadro enquanto o valor for verdadeiro, sem olhar o cancelar.
    const std::atomic<bool>* testHoldExportProducer = nullptr;
    u32 testHoldExportProducerFrame = 0;
    /// Testes: a folga do processo que o export enxerga (iOS: os_proc_available_memory).
    const std::atomic<u64>* testExportHeadroom = nullptr;
    /// 0.2.4 (C2): teto de sanidade da duração do export, em segundos.
    /// Acima disso o motor recusa (NotSupported, "duracao acima de 3 h").
    /// 0 = sem teto (testes de linha do tempo longa).
    f64 maxExportSeconds = 3.0 * 3600.0;
    /// Verificação pós-export ESTRITA (ExportOutputValidation::strict): toda
    /// divergência de PTS/duração/contagem/dimensão/áudio reprova o arquivo.
    /// Os apps ficam no tolerante (padrão): divergência vira aviso no
    /// diagnóstico e o arquivo é publicado; só reprova o que não abre, vazio,
    /// sem vídeo ou sem nenhum quadro decodificável. Os testes de host que
    /// guardam o export (retomável, registro de pacotes, PTS) ligam o estrito.
    bool strictExportVerification = false;
    /// Opt-in integrity recovery. A checked, frozen export snapshot is
    /// persisted before codec open; version 1 restarts from frame zero.
    bool enableExportRecovery = false;
    /// Export retomável (CheckpointManager, export/ExportCheckpoint.hpp): os
    /// pacotes de vídeo vão para um registro com checksum (ExportPacketLog) e o
    /// MP4 é montado, validado e publicado atomicamente no fim. Um start_export
    /// com o MESMO projeto, as mesmas configurações, as mesmas fontes e o mesmo
    /// encoder continua do último GOP íntegro (o app fechou, o processo morreu,
    /// o encoder falhou no meio, o iOS suspendeu); qualquer diferença recomeça
    /// do zero. Sem espaço para o registro, o export sai pelo MP4 direto (sem
    /// retomada; o diagnóstico diz). Upscale de IA (estado entre quadros) não
    /// usa registro. Desligado = MP4 direto sempre.
    bool enableResumableExport = false;
    /// NV12 do export com 4 bytes por fragmento (yuv_encode_packed.frag), 1/4
    /// dos fragmentos. Sem dither, os mesmos bytes; com dither, raros pixels
    /// diferem em 1 nível. DESLIGADO até ser medido no aparelho.
    bool enablePackedYuvExport = false;
    /// Export direto na Surface do encoder (Android, degrau surface-direct da
    /// escada): a composição sai em R'G'B' num AHardwareBuffer que a Surface
    /// recebe sem readback nem a dupla conversão de cor
    /// (docs/architecture/EXPORT_SURFACE_DIRETO_2026-10-15.md). LIGADO: o
    /// degrau tem período de teste (1o quadro conferido) e cai para a Surface
    /// NV12 sem perder quadro; o aparelho lembra o degrau que falhou (memória
    /// da escada). `adb shell setprop debug.aurea.enc.direct 0` desliga.
    bool enableDirectSurfaceExport = true;
    /// Deadline for a submitted export/startup GPU fence. Zero = 120 seconds.
    u32 exportGpuTimeoutMs = 0;
    /// 0.5.2 (E4): a partida do export espera o renderMutex_ (a prévia
    /// terminando o quadro), o fence do último quadro da prévia e cada fonte
    /// abrir pela plataforma no máximo isto. Zero = os padrões (20 s, 30 s, 30 s).
    /// Antes não havia prazo nem cancelar nesses pontos: o "Preparando" do LG
    /// K61 (PowerVR GE8320) ficou parado sem fim e o Cancelar não fazia nada.
    u32 exportStartLockWaitMs = 0;
    u32 exportStartDrainWaitMs = 0;
    u32 exportSourceOpenWaitMs = 0;
    /// Quanto o export espera, sem avanço do decoder, o quadro EXATO da fonte
    /// antes de usar o mais próximo do mesmo trecho (OfflineFrameRenderer::
    /// ExactFrameDeadlines; a fonte é reaberta na metade). Zero = 16 s.
    u32 exportApproximateFrameMs = 0;

    /// Saída de som da plataforma (AAudio no Android). NÃO é assumida a posse.
    /// Nula = preview mudo; o relógio do sistema conduz o playback e o export
    /// continua mixando o áudio normalmente.
    audio::AudioOutput* audioOutput = nullptr;

    f32   displayRefreshRate = 60.0f;

    /// O que a camada de plataforma mediu do aparelho: núcleos grandes e
    /// pequenos, memória e a tabela de codecs do MediaCodecList.
    ///
    /// A plataforma mede UMA vez (a enumeração de codecs custa dezenas de ms) e
    /// guarda; depois passa aqui toda vez. Com `hasPlatformInfo` falso o motor
    /// detecta o que conseguir sozinho e fica no conservador no resto — nunca
    /// num valor otimista inventado.
    PlatformInfo platformInfo{};
    bool hasPlatformInfo = false;
    /// AureaHyper: a plataforma tem acelerador neural utilizável (Android:
    /// NNAPI com dispositivo acelerador; iOS: Core ML com Neural Engine). Só
    /// informa o medidor (hyper::DeviceProfile::npu); o motor não o usa sozinho.
    bool hyperNpuAvailable = false;
    /// Fonte padrão do texto (arquivo TTF/OTF); vazio = procurar a do sistema.
    std::string defaultFontPath;
    std::string cacheDirectory;
    // App-owned intermediate exports only. Empty when output files are final
    // user documents (iOS); never infer a cleanup directory from outputPath.
    std::string exportTemporaryDirectory;
    std::string documentsDirectory;
    /// Pasta dos plugins de efeito instalados (plugins/PluginManager.hpp):
    /// Android `files/plugins`, iOS `Documents/Plugins`. Vazio = sem plugins.
    /// Todo plugin da pasta é lido e registrado na inicialização.
    std::string pluginDirectory;
    u32   workerCount = 0;
    u64   memoryBudgetBytes = 0;
    /// Teto do orçamento medido (0 = sem teto). Android: HyperOS/MIUI mata o
    /// processo que passa de ~600 MB de memória de GPU ("GpuMemory OOM",
    /// relatório de 12/10/2026 no meio de um export); o orçamento de ¼ da RAM
    /// livre chegava a 1 GB num aparelho de 8 GB.
    u64   memoryBudgetCapBytes = 0;
    bool  enableTelemetry = true;
    bool  disableAutosave = false;
    u32   autosaveJournalIntervalMs  = 3000;
    u32   autosaveRecoveryIntervalMs = 60000;
    PreviewScale initialPreviewScale = PreviewScale::Auto;
};

/// Pedido de importação de modelo 3D (glTF/GLB). `path` é um arquivo no
/// sandbox do app (a plataforma copia para lá o que vem de `content://`):
/// dentro de `documentsDirectory`, o projeto guarda o caminho RELATIVO — o
/// mesmo .aurea abre no Android e no iOS.
struct ModelImport {
    std::string path;
    std::string displayName;
    /// "Otimizar modelo" (ModelBudget.hpp): a qualidade escolhida fica no asset
    /// e vale de novo ao reabrir o projeto.
    scene3d::ModelQuality quality = scene3d::ModelQuality::Original;
    /// Memória medida pela plataforma na hora do import (zeros = a do início).
    scene3d::DeviceMemoryHint memory{};
};

/// O que o último import de modelo fez (a UI mostra "otimizado: A → B").
struct ModelImportReport {
    u32 sourceTriangles = 0;
    u32 triangles = 0;
    u32 texturesReduced = 0;
    u32 texturesSkipped = 0;
    scene3d::ModelQuality quality = scene3d::ModelQuality::Original;
};

struct DuckSpan { i64 begin = 0; i64 end = 0; };   ///< uma fala, em quadros [begin, end)
/// As falas de uma curva de nível (um RMS por quadro). `bridge`: pausa, em
/// quadros, que ainda conta como a mesma fala.
[[nodiscard]] std::vector<DuckSpan> duck_spans(const std::vector<f32>& levels, f64 fps, f32 sensitivity, i64 bridge) noexcept;
/// Ganho da música no quadro: `low` dentro de uma fala, rampas de `down` quadros antes e `up` depois.
[[nodiscard]] f32 duck_gain(const std::vector<DuckSpan>& spans, i64 frame, f32 low, i64 down, i64 up) noexcept;

/// Pedido de importação de vídeo.
struct VideoImport {
    std::string sourcePath;    ///< caminho, ou "fd:<n>" no Android
    std::string displayName;
    /// 1.0.2: `sourcePath` é um TRECHO do original (import_trimmed_media) que
    /// começa neste instante da régua do original (µs). 0 = arquivo inteiro.
    i64 windowStartUs = 0;
    /// De onde o trecho veio (URI da galeria, id do PHAsset). Vazio = sem origem.
    std::string originRef;
};

/// Pedido de importação de SEQUÊNCIA DE IMAGENS (ImageSequence.hpp). Os
/// caminhos são arquivos locais (o Android copia o que vem de `content://`
/// para o armazenamento do app antes de chamar).
struct ImageSequenceImport {
    /// Os quadros (qualquer ordem); OU um quadro só (o motor acha os irmãos na
    /// pasta); OU uma pasta; OU um .zip de imagens (extraído em
    /// Documentos/Media/sequences/<hash>/ — inclusive o .zip da sequência PNG
    /// que o próprio app exporta).
    std::vector<std::string> paths;
    f64 fps = 0.0;                                         ///< 0 = o sugerido pela sondagem
    SequenceAlphaMode alpha = SequenceAlphaMode::Auto;     ///< Auto: PNG/TGA reto, EXR pré-multiplicado, sem canal = opaco
    SequenceColorMode color = SequenceColorMode::Auto;     ///< Auto: EXR linear, o resto sRGB
    std::string displayName;                               ///< vazio = o padrão ("render_####.png")
};

/// AureaEnchance Image 1.0: o andamento da foto (image_enhance_status).
struct ImageEnhanceStatus {
    enum State : i32 { Idle = 0, Running = 1, Ready = 2, Failed = 3, Cancelled = 4 };
    i32 state = Idle;
    Errc error = Errc::Ok;
    f32 progress = 0.0f;                 ///< 0..1
    u64 layer = 0;
    u32 scale = 0;                       ///< o pedido: 2 ou 4
    u32 sourceWidth = 0, sourceHeight = 0;
    u32 width = 0, height = 0;           ///< o resultado (limitado a 12 MP)
    bool gpu = false;
    f32 milliseconds = 0.0f;
};

class Engine {
public:
    Engine();
    ~Engine();

    Engine(const Engine&)            = delete;
    Engine& operator=(const Engine&) = delete;

    // =========================================================================
    // Ciclo de vida
    // =========================================================================
    [[nodiscard]] Status initialize(const EngineConfig& config) noexcept;
    void shutdown() noexcept;
    [[nodiscard]] EngineState state() const noexcept;

    /// App em segundo plano: pausa, devolve os decoders de hardware ao sistema,
    /// grava o cache de pipeline. O PROJETO fica intacto.
    [[nodiscard]] Status suspend() noexcept;
    [[nodiscard]] Status resume() noexcept;

    /// Pressão de memória do SISTEMA (Fase 8 §13): o nível do Android
    /// (ComponentCallbacks2.TRIM_MEMORY_*: 5, 10, 15, 20, 40, 60, 80) vira um
    /// estágio da ordem de despejo — miniaturas fora da tela, waveform antiga,
    /// quadros sem uso, cache de render antigo, mips altos, assets 3D sem uso,
    /// temporários. Projeto, alterações não salvas, histórico e timeline nunca
    /// entram. Qualquer thread. Devolve o relatório (bytes por estágio; os de
    /// GPU medidos no backend).
    MemoryManager::TrimReport trim_memory(i32 osLevel) noexcept;
    /// Platform samples are supplied at most once per second. Any thread.
    void report_memory_headroom(u64 availableBytes, u64 criticalBytes, bool lowMemory) noexcept;
    /// 1.1.5: a folga medida pela plataforma (~0 = sem medida), para o pool de texturas.
    static u64 live_headroom_bytes(void* context) noexcept;
    /// 1.2.6: a folga do processo medida AGORA (iOS: até o sistema matar o app).
    /// 0 = sem medida que valha para isso (Android e PC: a falta aparece como erro).
    static u64 export_headroom_now(void* context) noexcept;
    /// Classe de memória LOW (RAM total até ~4 GB): prévia guardada até 32 MiB,
    /// sombra do preview até 2048, cache do Roto Brush pela metade.
    [[nodiscard]] bool low_memory_device() const noexcept;
    /// Um aviso RUNNING_LOW (ou acima) chegou há menos de
    /// kPreviewPressureHoldNs: prévia guardada desligada e preparo ocioso parado.
    [[nodiscard]] bool preview_memory_hold() const noexcept;

    // --- Superfície (Android: SurfaceView → ANativeWindow) -------------------
    /// Chamadas da thread da UI. `detach_surface` só volta depois que a GPU
    /// parou de usar a janela — o Android destrói a superfície logo depois.
    /// Durante o export, se a GPU estiver presa no start (driver compilando),
    /// anexar/soltar NÃO espera: a operação fica pendente e a thread de render
    /// a aplica quando o export larga a GPU (vivo 1938, ANR no 2185). O
    /// VkSurfaceKHR/EGLSurface segura a própria referência da janela, então o
    /// chamador pode soltar a dele já.
    [[nodiscard]] Status attach_surface(void* nativeWindow, u32 width, u32 height) noexcept;
    void detach_surface() noexcept;
    /// true = ainda há troca de janela adiada para a thread de render: quem
    /// segura a janela nativa não a solta agora.
    [[nodiscard]] bool surface_handoff_pending() const noexcept {
        return surfaceOpPending_.load(std::memory_order_acquire) || surfaceDetachPending_.load(std::memory_order_acquire);
    }
    [[nodiscard]] Status resize_surface(u32 width, u32 height) noexcept;

    // --- Thread de render -----------------------------------------------------
    /// Sobe a thread de render própria do preview. Ela dorme quando não há o
    /// que desenhar (pausado, sem mudança) e acorda com comando, frame novo de
    /// vídeo ou mudança de superfície.
    void start_render_thread() noexcept;
    void stop_render_thread() noexcept;
    /// Acorda a thread de render (há algo novo para mostrar).
    void request_render() noexcept;
    /// Só acorda: a thread redesenha se algo mudou (playhead, modelo, frame de
    /// vídeo que faltava) e dorme de novo se não. É o pulso do vsync no iOS —
    /// `request_render` ali forçava um quadro inteiro a cada vsync, mesmo parado.
    void wake_render() noexcept;
    /// Quantas vezes a thread de render acordou desde que subiu (§38: parado,
    /// sem superfície, tem de ficar parado; com superfície, no máximo a rede
    /// de 500 ms).
    [[nodiscard]] u64 render_wakeups() const noexcept { return renderWakeups_.load(std::memory_order_relaxed); }
    /// Acordadas dos workers do pool (ver JobSystem::idle_wakeups).
    [[nodiscard]] u64 job_idle_wakeups() const noexcept { return jobs_.idle_wakeups(); }
    /// Redesenha e reapresenta mesmo sem mudança no modelo: a janela voltou a
    /// aparecer (seletor do sistema fechou) e o último quadro apresentado com
    /// ela escondida pode ter sido descartado pelo compositor.
    void invalidate() noexcept;

    // =========================================================================
    // Projeto
    // =========================================================================
    /// `backgroundRgba` (opcional, 4 floats sRGB alfa reto): a cor de fundo
    /// com que a composição principal nasce — fora do histórico (não é uma
    /// edição a desfazer). Nulo = preto, como sempre.
    [[nodiscard]] Status new_project(u32 width = 1920, u32 height = 1080,
                                     f64 fps = 30.0, const char* title = nullptr,
                                     const f32* backgroundRgba = nullptr) noexcept;
    /// Abre o projeto. Principal ilegível (truncado, CRC, lixo) → tenta o
    /// `.tmp` (gravação interrompida antes do rename) e o `.bak` (versão
    /// anterior) e guarda o principal ruim em `.corrompido`; nada válido →
    /// ProjectCorrupted, e o projeto aberto antes continua aberto. Versão
    /// futura → UnsupportedVersion, sem tentar cópias (abrir uma mais velha e
    /// salvar por cima perderia o trabalho). O que foi preciso fazer fica em
    /// `last_load_notice()`.
    /// `light`: "Recuperar" (Renderer::set_light_open) — abre sem desenhar camadas
    /// 3D nem com efeito; dura até abrir ou criar outro projeto.
    [[nodiscard]] Status load_project(const char* path, bool light = false) noexcept;
    /// Grava: copia o modelo sob o lock (encode) e faz a E/S com fsync FORA
    /// dele. Uma gravação por vez; o "sujo" só é limpo se nada mudou durante
    /// a escrita. Disco cheio → StorageFull, com o arquivo anterior intacto.
    [[nodiscard]] Status save_project(const char* path) noexcept;
    [[nodiscard]] Status save_project() noexcept;
    [[nodiscard]] Status autosave_project() noexcept;
    /// Sair do app / ir para segundo plano: drena a fila e grava se houver
    /// QUALQUER mudança — sem as condições do autosave (tocando, gesto aberto),
    /// porque depois disso o processo pode morrer. Limpo = OkStatus sem tocar
    /// no disco (o `.bak` continua sendo a gravação anterior de verdade).
    /// `saved` diz se escreveu (a plataforma refaz a capa só nesse caso).
    [[nodiscard]] Status save_project_if_dirty(bool* saved = nullptr) noexcept;

    /// Bits do que a última abertura precisou fazer (0 = abriu limpo). A UI
    /// avisa em vez de esconder (§55, §120, §124).
    enum LoadNotice : u32 {
        kLoadRecoveredCopy = 1u << 0,   ///< principal ilegível: abriu o .tmp ou o .bak
        kLoadPartial       = 1u << 1,   ///< abriu com seções faltando (a timeline veio)
        kLoadOlderFormat   = 1u << 2,   ///< formato antigo: cópia guardada antes de regravar
        kLoadMissingMedia  = 1u << 3,   ///< imagem/fonte/modelo 3D ausente: fica o espaço, religar
        kLoadLight         = 1u << 4,   ///< abriu no modo leve: 3D e efeitos fora da prévia
    };
    [[nodiscard]] u32 last_load_notice() const noexcept { return lastLoadNotice_.load(std::memory_order_relaxed); }
    /// Assets que a última abertura não conseguiu ler (imagens + modelos + fontes).
    [[nodiscard]] u32 last_load_missing_assets() const noexcept { return lastLoadMissing_.load(std::memory_order_relaxed); }

    /// Medidas das gravações (diagnóstico §2/§57): o tempo com o lock do modelo
    /// preso é o que a UI pode sentir; o da escrita não trava ninguém.
    struct SaveStats {
        u64  lastLockNs = 0;     ///< encode sob o lock do modelo
        u64  lastWriteNs = 0;    ///< escrita + fsync + rename, sem lock
        u64  maxLockNs = 0;
        u64  lastBytes = 0;
        u32  saves = 0;
        u32  failures = 0;
        Errc lastError = Errc::Ok;
    };
    [[nodiscard]] SaveStats save_stats() const noexcept;
    [[nodiscard]] const AutosaveState& autosave_state() const noexcept;
    [[nodiscard]] Status recover_session() noexcept;
    void discard_recovery() noexcept;

    [[nodiscard]] Project* project() noexcept { return project_.get(); }
    [[nodiscard]] const Project* project() const noexcept { return project_.get(); }

    // --- Importação -----------------------------------------------------------
    /// Sonda o arquivo (fora do lock), cria o asset e uma layer de vídeo no
    /// TOPO da composição. Sendo o primeiro clipe, a composição adota tamanho,
    /// fps e duração do vídeo. Devolve o id da layer.
    [[nodiscard]] Result<u64> import_video(const VideoImport& request) noexcept;
    /// Arquivo de áudio (m4a, mp3, wav, aac, ogg, flac…): camada de áudio no
    /// topo, a partir do início. Sendo o primeiro conteúdo, a composição adota
    /// a duração do som.
    [[nodiscard]] Result<u64> import_audio(const VideoImport& request) noexcept;
    /// 1.0.2 "importar só o trecho cortado": remuxa [inUs − folga, outUs + folga]
    /// de `source` para `destination` (cópia de pacotes; media/MediaCut.hpp).
    /// `marginUs` < 0 = a política (max(2 s, 5% do trecho)). Não mexe no projeto;
    /// roda em qualquer thread. Devolve o início da janela (µs, régua do original).
    [[nodiscard]] static Result<i64> cut_media(const std::string& source, const std::string& destination,
                                               i64 inUs, i64 outUs, i64 marginUs = -1) noexcept;
    /// Sequência de imagens (EngineImageSequence.cpp): acha o padrão
    /// (prefixo, dígitos, sufixo), a numeração, os quadros ausentes, tamanho,
    /// alfa, profundidade e o fps sugerido. Não muda o projeto. Um .zip é
    /// extraído aqui (a importação seguinte reaproveita a pasta).
    [[nodiscard]] Result<ImageSequenceProbe> probe_image_sequence(const std::vector<std::string>& paths) noexcept;
    /// Cria o asset (AssetKind::Video com a receita "aurea-seq:") e a camada,
    /// do mesmo jeito que `import_video` (no topo, no cabeçote; no modo Edição,
    /// no fim da linha magnética). Duração = quadros / fps. Devolve o id da camada.
    [[nodiscard]] Result<u64> import_image_sequence(const ImageSequenceImport& request) noexcept;
    /// Quadros SOLTOS (a plataforma copia de URI/seletor para o app), em
    /// `Documentos/Media/sequences` (storage::plan_frame_folder): com a chave de
    /// cada quadro, a pasta pronta da mesma seleção (`reuse`, nada a copiar) ou
    /// a `.parcial` vazia onde copiar. Sem pasta de documentos = NotSupported.
    [[nodiscard]] Status plan_sequence_frames(const std::vector<storage::FrameKey>& frames,
                                              storage::FrameFolderPlan& out) noexcept;
    /// Depois da cópia: confere, marca e dá o nome final (ou devolve a pronta
    /// com o mesmo conteúdo e apaga a cópia). Erro = a cópia já saiu.
    [[nodiscard]] Status commit_sequence_frames(const std::string& staging, std::string& directory, bool& reused) noexcept;
    /// Cancelou ou falhou no meio da cópia: a `.parcial` sai agora.
    bool discard_sequence_frames(const std::string& staging) noexcept;
    /// "Substituir mídia" (EngineMedia.cpp): troca a fonte da camada de vídeo
    /// ou imagem por outro vídeo/foto, mantendo transform, keyframes, efeitos,
    /// máscaras e tempo. A mídia nova ocupa a MESMA caixa na tela (cabe dentro
    /// da antiga; âncora e máscaras acompanham na proporção). Vídeo novo mais
    /// curto que o trecho encurta o fim. Um passo de desfazer. Devolve o id.
    [[nodiscard]] Result<u64> replace_layer_video(u64 layerId, const VideoImport& request,
                                                   bool verifyUpgrade = false) noexcept;
    [[nodiscard]] Result<u64> replace_layer_image(u64 layerId, const u8* rgba, u32 width, u32 height,
                                                  const char* name, const char* sourcePath, u8 orientation = 1,
                                                  usize rowBytes = 0) noexcept;
    [[nodiscard]] Result<u64> replace_layer_image_pixels(u64 layerId, ImagePixels&& rgba,
                                                         const char* name, const char* sourcePath) noexcept;
    /// AureaEnchance Image 1.0 (EngineImageEnhance.cpp): a foto da camada
    /// restaurada e ampliada (2 ou 4 vezes) em segundo plano. Um por vez.
    [[nodiscard]] static bool image_enhance_available() noexcept;
    [[nodiscard]] Status image_enhance_start(u64 layerId, u32 scale) noexcept;
    void image_enhance_cancel() noexcept;
    [[nodiscard]] ImageEnhanceStatus image_enhance_status() const noexcept;
    /// O original ampliado ou o resultado, do mesmo tamanho (até `maxSide`).
    [[nodiscard]] bool image_enhance_preview(bool enhanced, u32 maxSide, ImagePixels& out) const noexcept;
    /// Grava e troca a imagem da camada: um passo de desfazer. `amount` 0..1
    /// mistura com o original. Lento (codifica o PNG): fora da thread da tela.
    [[nodiscard]] Status image_enhance_apply(f32 amount) noexcept;
    void image_enhance_discard() noexcept;
    /// Arquivo de origem da camada de vídeo, áudio ou imagem (caminho legível
    /// neste aparelho ou URI). Vazio = sem arquivo. É o "Informações da mídia".
    [[nodiscard]] std::string layer_source_path(u64 layerId) noexcept;
    /// Mídias de um `.aurea` fechado, já com o caminho legível (`resolved`).
    /// É o "Exportar arquivo do projeto" (ProjectPackage.hpp).
    [[nodiscard]] Status project_file_media(const char* path, std::vector<package::MediaRef>& out) noexcept;
    /// Plugins instalados que um `.aurea` fechado usa (o que vai no arquivo do projeto).
    [[nodiscard]] Status project_file_plugins(const char* path, std::vector<package::PluginFile>& out) noexcept;

    // --- Armazenamento (0.5.2) — src/engine/EngineStorage.cpp ---------------------
    // A regra de o que pode sair mora em project/MediaStorage.hpp; aqui entram o
    // resolvedor de caminhos deste aparelho, o projeto aberto e o export em curso.
    struct MediaStorageRequest {
        std::string projectsDirectory;            ///< varrida inteira atrás de .aurea e cópias
        std::vector<std::string> deleted;         ///< .aurea principais que a pessoa mandou apagar
        std::vector<std::string> extraProjects;   ///< arquivos de projeto fora da pasta
        std::vector<std::string> managedRoots;    ///< pastas de mídia do app (as únicas apagáveis)
        std::vector<std::string> keepRoots;       ///< bibliotecas dentro delas (modelos, LUTs)
        /// Projetos que NÃO podem ser lidos agora (a quarentena do Android: já
        /// derrubaram o app ao abrir). Um que fica = nada sai; um apagado só
        /// não libera a mídia dele.
        std::vector<std::string> skipProjects;
        /// O editor está mostrando o projeto carregado (ele conta como usado
        /// mesmo se for um dos apagados). Na Home, o carregado só conta se não
        /// for apagado: ele já foi gravado ao sair do editor.
        bool editorOpen = false;
        u64 minAgeSeconds = 24ull * 3600;          ///< scan: mais novo que isto nunca é órfão
        bool anyFile = false;                      ///< scan: qualquer arquivo (temporários)
    };
    /// Apagar projetos: a mídia que SÓ eles usam (vídeo, imagem, pastas
    /// derivadas inteiras). Chame ANTES de apagar os arquivos de projeto.
    /// Export/PreRender em andamento ou projeto ilegível = `blocked` (nada sai).
    [[nodiscard]] Status media_release_plan(const MediaStorageRequest& request, storage::ReleasePlan& out) noexcept;
    /// Tela de armazenamento: quanto a mídia ocupa e o que nenhum projeto usa.
    [[nodiscard]] Status media_storage_scan(const MediaStorageRequest& request, storage::ScanResult& out) noexcept;
    /// Apaga o que a plataforma recebeu do plano ou do scan, conferindo de novo
    /// que cada caminho continua dentro das pastas de mídia do app.
    [[nodiscard]] storage::RemoveResult remove_managed_media(const std::vector<std::string>& paths,
                                                             const std::vector<std::string>& managedRoots,
                                                             const std::vector<std::string>& keepRoots) noexcept;
    /// "Limpar PreRender": descarta o cache pronto e apaga as pastas sem dono.
    /// false = há um PreRender sendo gravado (nada é mexido).
    bool clear_prerender_cache() noexcept;

    // --- Omega adicionar (área 08) — src/engine/EngineOmegaAdd.cpp -----------------
    /// Como o lote do navegador de mídia arruma as camadas (número estável das pontes).
    enum class MediaBatchPlacement : u32 {
        SameStart = 0,   ///< todas no cabeçote; a 1ª escolhida embaixo, as seguintes acima
        Sequence = 1,    ///< uma depois da outra, na ordem de escolha, a partir do cabeçote
    };
    /// Abre um LOTE de importação: tudo o que entrar até `end_import_batch`
    /// (vídeos, imagens, cortes e durações) vira UM passo de desfazer. A cópia e
    /// a decodificação continuam na plataforma (uma mídia por vez, memória
    /// limitada); o motor só guarda o passo aberto. Abrir de novo não empilha.
    void begin_import_batch() noexcept;
    /// Fecha o lote: arruma `ids` (na ordem de escolha) pelo `placement` a partir
    /// do cabeçote de quando o lote abriu, escolhe as camadas e fecha o passo.
    /// Devolve quantas camadas andaram no tempo. Sem lote aberto, só arruma.
    [[nodiscard]] Result<u32> end_import_batch(const u64* ids, u32 count, MediaBatchPlacement placement) noexcept;
    /// Duração e corte pedidos no navegador, aplicados à camada RECÉM-importada
    /// no MESMO passo de desfazer da importação (dentro ou fora do lote):
    /// imagem: `durationFrames` > 0 = a camada dura isso (quadros da composição);
    /// vídeo: `sourceOutUs` > `sourceInUs` ≥ 0 = a camada mostra só esse trecho
    /// da fonte (começa no cabeçote; comprimento = out − in; a origem desloca).
    /// Zeros = a regra de sempre. A composição cresce quando a camada passa do fim.
    [[nodiscard]] Status apply_import_timing(u64 layerId, i64 durationFrames, i64 sourceInUs, i64 sourceOutUs) noexcept;
    /// Um item do lote já pronto para o motor (vídeo por caminho; imagem já
    /// decodificada em RGBA8, como `import_image`).
    struct MediaBatchItem {
        bool video = false;
        VideoImport source;          ///< vídeo: caminho e nome
        i64 sourceInUs = 0;          ///< vídeo: corte (0, 0 = inteiro)
        i64 sourceOutUs = 0;
        const u8* rgba = nullptr;    ///< imagem: pixels (não é copiado depois da chamada)
        u32 width = 0;
        u32 height = 0;
        std::string name;
        std::string sourcePath;
        u8 orientation = 1;
        i64 durationFrames = 0;      ///< imagem: duração (0 = a regra de sempre)
    };
    /// O lote inteiro numa chamada (testes e quem já tem tudo em memória): abre,
    /// importa na ordem, aplica corte e duração, arruma e fecha — UM desfazer.
    /// Devolve os ids que entraram (na ordem); `firstError` = a 1ª recusa.
    [[nodiscard]] std::vector<u64> import_media_batch(const std::vector<MediaBatchItem>& items,
                                                      MediaBatchPlacement placement, Status* firstError = nullptr) noexcept;
    /// "Grupo vazio" (P1-5): uma composição nova e vazia (tamanho, fps e
    /// duração da atual; fundo transparente) e UMA camada que a mostra, no
    /// cabeçote, já escolhida. Um passo de desfazer. `name` nulo = "Grupo vazio".
    [[nodiscard]] Result<u64> add_empty_group(const char* name = nullptr) noexcept;
    /// "Elemento/Projeto" (P1-6): outro projeto `.aurea` vira UMA camada de
    /// grupo no cabeçote — a composição principal dele e as aninhadas entram
    /// com handles novos e a mídia é importada (o mesmo caminho do colar entre
    /// projetos). Recusa o próprio projeto (ciclo). Um passo de desfazer.
    [[nodiscard]] Result<u64> insert_project_as_layer(const char* projectPath, const char* name = nullptr) noexcept;
private:
    bool omegaImportBatch_ = false;   ///< Omega adicionar: lote aberto (begin/end_import_batch)
    i64 omegaImportBatchFrame_ = 0;   ///< o cabeçote quando o lote abriu
public:
    /// "Extrair o áudio": o som de um vídeo vira uma camada própria (mesmo
    /// tempo, mesmo corte) e o vídeo fica mudo. Uma ação de desfazer.
    [[nodiscard]] Result<u64> extract_audio(u64 videoLayerId) noexcept;
    /// "Congelar quadro": divide o clipe no `frame`, insere ali `holdFrames`
    /// do quadro parado e empurra o resto do clipe para depois. Uma ação de
    /// desfazer. Devolve o id do clipe congelado.
    [[nodiscard]] Result<u64> freeze_frame(u64 layerId, i64 frame, i64 holdFrames) noexcept;
    /// Nova forma no centro da composição, do cabeçote até o fim. `preset` é
    /// o ladrilho da aba Forma (0..32; a tabela em Engine::add_shape). Devolve
    /// o id da camada.
    [[nodiscard]] Result<u64> add_shape(u32 preset) noexcept;

    // --- Camada vetorial (Fase 7D; EngineVector.cpp) --------------------------------
    // Coordenadas: a camada nasce do tamanho da composição, com a âncora no
    // centro e a posição no centro — espaço da camada = espaço da composição
    // até alguém mover/girar a camada. Os caminhos ficam no espaço do GRUPO.
    // `continuing` = continuação de um arrasto: não abre passo de desfazer
    // novo (o primeiro envio do gesto, com false, capturou o "antes").
    /// Nova camada vetorial: 0 vazia (um caminho livre sem pontos, contorno
    /// branco — pronta para o modo de pontos), 1 retângulo, 2 elipse,
    /// 3 polígono, 4 estrela. Do cabeçote até o fim.
    [[nodiscard]] Result<u64> add_vector_layer(u32 preset) noexcept;
    // --- Lote X: árvore de formas do After Effects (EngineVectorTree.cpp) --------
    /// As linhas da árvore do conteúdo da camada vetorial (o painel do Aurea PC):
    /// [versão do fluxo (1), nº de linhas] e, por linha, [profundidade, tipo
    /// (VectorItemKind), n-ésimo do tipo no grupo dono, posição na ordem do grupo
    /// dono, ligado, nº de valores, valores…] (campos por tipo em
    /// vector/VectorTree.hpp). `names` = o nome de cada linha de GRUPO, um por linha.
    bool vector_tree(u64 layerId, std::vector<f32>& out, std::string& names) noexcept;
    /// Operações de `vector_tree_edit`. `path`/`depth` = o grupo dono: índices do
    /// primeiro nível até ele ([2] = o 3º grupo; [2, 0] = o 1º grupo de dentro dele).
    static constexpr u32 kVectorTreeAdd = 0;          ///< a = tipo, b = posição na ordem, c = variante (tipo do caminho/operador), name = nome do grupo
    static constexpr u32 kVectorTreeRemove = 1;       ///< a = posição
    static constexpr u32 kVectorTreeMove = 2;         ///< a = de, b = para (posições na ordem)
    static constexpr u32 kVectorTreeEnable = 3;       ///< a = posição, b = 0/1
    static constexpr u32 kVectorTreeValues = 4;       ///< a = posição, values = campos do item
    static constexpr u32 kVectorTreeRename = 5;       ///< name = nome novo do grupo do caminho
    static constexpr u32 kVectorTreeGroupValues = 6;  ///< values = transform do grupo do caminho (10 campos, com inclinação e eixo)
    static constexpr u32 kVectorTreeFreeOrder = 7;    ///< a = 1 passa o grupo para a ordem livre (o desenho não muda); 0 volta, se puder
    static constexpr u32 kVectorTreeAddGroup = 8;     ///< grupo novo (vazio) no primeiro nível; name = nome
    /// Edita o conteúdo de um grupo na ordem do After Effects (um operador vale
    /// para o que está ACIMA dele; quem está em cima é desenhado por cima). Um
    /// passo de desfazer (`continuing` junta um arrasto). As trilhas dos caminhos
    /// e operadores do primeiro nível acompanham os itens. Falso = recusado.
    bool vector_tree_edit(u64 layerId, const u32* path, u32 depth, u32 op, u32 a, u32 b, u32 c,
                          const f32* values, u32 count, const char* name, bool continuing) noexcept;
    /// Documento inteiro (vector::encode_document) e nomes dos grupos.
    bool vector_document(u64 layerId, std::vector<f32>& out, std::string& names) noexcept;
    /// Substitui o documento. Mesmo nº de grupos (a estrutura muda pelas
    /// funções abaixo, que remapeiam as trilhas animadas).
    bool set_vector_document(u64 layerId, const f32* data, usize count, const std::string& names, bool continuing) noexcept;
    /// Caminho avaliado no cabeçote (morph e paramétrico resolvidos), no espaço
    /// do grupo, precedido da afim grupo → composição (a b c d tx ty) e de
    /// flags (bit0 livre, bit1 tem keyframes de forma, bit2 keyframe no cabeçote,
    /// bit3 camada 3D). Com o bit3, a conta é PROJETIVA (a câmera que o palco
    /// mostra): a afim vem escalada para w = 1 no centro do caminho e os 3
    /// últimos floats são a linha de perspectiva (w = w0·x + w1·y + w2; dividir
    /// por ela; w ≤ 0 = atrás da câmera).
    bool vector_path_at(u64 layerId, u32 group, u32 path, std::vector<f32>& out) noexcept;
    /// Pontos 3D no palco (EngineVector3D.cpp): cada vértice e as duas alças do
    /// caminho projetados pela câmera do palco (a ativa, ou a de navegação da
    /// Cena 3D). Cabeçalho [nº de pontos, 3D (0/1), fechado (0/1)] e, por ponto,
    /// kVectorStageFloats: x, y, visível, xEntrada, yEntrada, visível, xSaída,
    /// ySaída, visível (px da composição; visível 0 = atrás da câmera).
    static constexpr u32 kVectorStageFloats = 9;
    bool vector_path_stage_points(u64 layerId, u32 group, u32 path, std::vector<f32>& out) noexcept;
    /// Composição → grupo pelo PLANO da camada: raio da câmera do palco × plano
    /// (2D: a inversa da afim). Falso = plano de lado para a câmera ou atrás dela.
    bool vector_path_unproject(u64 layerId, u32 group, f32 compX, f32 compY, Vec2& out) noexcept;
    /// Arrasto no palco de pontos (`handle` 0; `indices` = os pontos) ou de uma
    /// alça (1 entrada, 2 saída; `indices[0]` = o ponto) do dedo em `from` para
    /// `to` (px da composição). O motor leva os dois ao plano da camada e aplica
    /// MovePoints/MoveHandle (keyframes de forma e Auto-Key como em
    /// edit_vector_path). `locks`: bit0 trava o ângulo, bit1 o comprimento.
    /// `continuing` = mesmo arrasto (um passo de desfazer). −1 = recusado.
    i32 drag_vector_path_on_stage(u64 layerId, u32 group, u32 path, u32 handle, const u32* indices, u32 count,
                                  f32 fromX, f32 fromY, f32 toX, f32 toY, u32 locks, bool continuing) noexcept;
    /// Grava a forma do caminho livre (bezier codificado). Com keyframes de
    /// forma, grava no cabeçote (cria o keyframe se não houver).
    bool set_vector_path(u64 layerId, u32 group, u32 path, const f32* bez, usize count, bool continuing) noexcept;
    /// Liga/desliga o keyframe de forma no cabeçote (morph).
    bool toggle_vector_path_key(u64 layerId, u32 group, u32 path) noexcept;
    /// 0.5.0: liga/desliga o keyframe só dos pontos `indices` no cabeçote. Os
    /// outros pontos seguem interpolando entre os keys deles.
    bool toggle_vector_path_points_key(u64 layerId, u32 group, u32 path, const u32* indices, u32 count) noexcept;
    /// Marca o keyframe do caminho aqui — com keyframe no cabeçote, REGRAVA o
    /// valor avaliado em vez de apagá-lo (ver `ensure_shape_param_key`).
    bool ensure_vector_path_key(u64 layerId, u32 group, u32 path) noexcept;
    /// Grupo novo com um caminho (VectorPathKind; Free = sem pontos). Índice ou −1.
    i32 add_vector_group(u64 layerId, u32 pathKind) noexcept;
    bool remove_vector_group(u64 layerId, u32 group) noexcept;
    /// Caminho novo no grupo (bezier opcional para Free). Índice ou −1.
    i32 add_vector_path(u64 layerId, u32 group, u32 pathKind, const f32* bez, usize count) noexcept;
    bool remove_vector_path(u64 layerId, u32 group, u32 path) noexcept;
    /// Paramétrico → caminho livre editável (mesma forma).
    bool make_vector_path_editable(u64 layerId, u32 group, u32 path) noexcept;
    /// Valores animáveis do grupo no cabeçote (kVecParamCount floats) + bits
    /// animados + bits com keyframe no cabeçote (ids 0..23) + bits animados +
    /// bits com keyframe dos ids 24.. (bit 0 = id 24). Devolve quantos floats.
    static constexpr u32 kVectorParamFloats = kVecParamCount + 4;
    u32 query_vector_params(u64 layerId, u32 group, f32* out, u32 capacity) noexcept;
    /// Valor (VectorParam): com keyframes, grava no cabeçote.
    bool set_vector_param(u64 layerId, u32 group, u32 param, f32 value, bool continuing) noexcept;
    bool toggle_vector_param_key(u64 layerId, u32 group, u32 param) noexcept;
    /// Marca o keyframe do parâmetro aqui — com keyframe no cabeçote, REGRAVA o
    /// valor avaliado em vez de apagá-lo (ver `ensure_shape_param_key`).
    bool ensure_vector_param_key(u64 layerId, u32 group, u32 param) noexcept;
    /// Operadores de caminho do grupo (VectorGroup::modifiers, After Effects
    /// ADBE Vector Filter *). Os valores deles são VectorParam com o id
    /// `vector_modifier_param(operador, parâmetro)`: `set_vector_param`,
    /// `toggle_vector_param_key` e `ensure_vector_param_key` valem para eles.
    /// Consulta: kVectorModifierFloats por operador — tipo, ligado, bits
    /// animados, bits com keyframe no cabeçote, os kVecModParams valores no
    /// cabeçote. Devolve quantos operadores.
    static constexpr u32 kVectorModifierFloats = 4 + kVecModParams;
    u32 query_vector_modifiers(u64 layerId, u32 group, f32* out, u32 capacity) noexcept;
    /// Operador novo (VectorModifierType, valores padrão) no FIM da lista. Índice ou −1.
    i32 add_vector_modifier(u64 layerId, u32 group, u32 type) noexcept;
    /// Remove o operador (as trilhas dele saem; as dos seguintes sobem).
    bool remove_vector_modifier(u64 layerId, u32 group, u32 index) noexcept;
    /// Leva o operador `from` para a posição `to` (as trilhas acompanham).
    bool move_vector_modifier(u64 layerId, u32 group, u32 from, u32 to) noexcept;
    bool set_vector_modifier_enabled(u64 layerId, u32 group, u32 index, bool enabled) noexcept;

    /// Forma (SDF): os mesmos parâmetros de `ShapeSetParam` (1 raio, 2 lados,
    /// 3 raio interno, 4 contorno, 5 largura, 6 altura, 7 profundidade,
    /// 8 ponta, 9 espessura, 10 abertura, 11 ponta da seta, 12 haste,
    /// 13 amplitude, 14 variante — shape::Param em timeline/ShapeGeometry.hpp),
    /// todos ANIMÁVEIS. `out` recebe os kShapeParamCount valores no playhead
    /// (o 0 é o tipo; 7..14 já com o padrão da forma resolvido) + bits de
    /// animado + bits de keyframe aqui (kShapeParamFloats no total).
    static constexpr u32 kShapeParamCount = 15;
    static constexpr u32 kShapeParamFloats = kShapeParamCount + 2;
    u32 query_shape_params(u64 layerId, f32* out, u32 capacity) noexcept;
    bool set_shape_param(u64 layerId, u32 param, f32 value, bool continuing) noexcept;
    /// 0.5.0: alças da forma que mexem nos parâmetros da silhueta, no playhead.
    /// `out` recebe kShapeHandleFloats por alça: x, y (px da forma, origem no
    /// centro, Y para baixo), parâmetro, estilo (0 disco, 1 ângulo), empurrão X/Y
    /// (ver shape::ParamHandle). Devolve quantas alças; 0 em camada vetorial.
    static constexpr u32 kShapeHandleFloats = 6;
    u32 query_shape_param_handles(u64 layerId, f32* out, u32 capacity) noexcept;
    /// Leva a alça do parâmetro `param` ao ponto (x, y) em px da forma. Grava
    /// pelo mesmo caminho de set_shape_param (respeita keyframes; `continuing`
    /// junta o arrasto em um desfazer).
    bool drag_shape_param_handle(u64 layerId, u32 param, f32 x, f32 y, bool continuing) noexcept;
    bool toggle_shape_param_key(u64 layerId, u32 param) noexcept;
    /// Marca o keyframe do parâmetro aqui — e, se já houver um, REGRAVA com o
    /// valor avaliado no cabeçote em vez de apagá-lo.
    ///
    /// É o que o losango do painel usa: depois de editar um valor num quadro que
    /// já tinha keyframe, "criar keyframe" apagava justamente o valor recém
    /// editado e a forma voltava para o estado anterior. Quem quer tirar o
    /// keyframe usa o menu do keyframe na timeline (que apaga de verdade).
    bool ensure_shape_param_key(u64 layerId, u32 param) noexcept;
    /// Desenho à mão livre: pontos do dedo (x,y em px da composição) viram um
    /// caminho suave (ajuste de Schneider, `error` px). `layerId` = 0 cria uma
    /// camada vetorial nova; senão entra como grupo novo nela. Devolve a camada.
    [[nodiscard]] Result<u64> add_freehand_path(u64 layerId, const f32* xy, usize count, f32 error) noexcept;

    // --- Bugs 0.3.4 (bug 11; EngineOmegaOutline.cpp) -----------------------------
    /// "Converter em contorno": a forma VIVA (SDF) vira camada vetorial com a
    /// mesma silhueta (no cabeçote), preenchimento e contorno, editável ponto a
    /// ponto. Mantém id, transform, tempo, efeitos e máscaras; tira as trilhas
    /// da forma. Falso: não é forma viva, está travada ou não há silhueta.
    /// Um passo de desfazer.
    bool convert_shape_to_outline(u64 layerId) noexcept;

    // --- Omega conteúdo (área 06; EngineOmegaContent.cpp) -------------------------
    /// Camada de DESENHO vazia (vetorial com `VectorData::drawing`), do cabeçote
    /// até o fim, no centro. Um passo de desfazer. Devolve o id.
    [[nodiscard]] Result<u64> add_drawing_layer() noexcept;
    /// Ferramentas do desenho (add_drawing_stroke).
    static constexpr u32 kDrawPen = 0, kDrawBrush = 1, kDrawFill = 2, kDrawEraser = 3;
    /// Um traço do editor de desenho vira um grupo novo na camada (`layerId` 0
    /// cria a camada de desenho). `xyp` = x, y (px da COMPOSIÇÃO, como a mão
    /// livre) e pressão 0..1, intercalados (`count` floats, múltiplo de 3).
    /// `rgba` = cor sRGB com alfa reto; `width` = espessura em px da composição.
    ///  - caneta: curva suave (Schneider) com contorno redondo de largura fixa;
    ///  - pincel: o mesmo, com a largura pela pressão (VectorStroke::widthProfile);
    ///  - preencher: caminho fechado pelos pontos, só preenchimento;
    ///  - borracha: contorno redondo com composite = apagar (tira dos de baixo).
    /// Um passo de desfazer por traço. Devolve a camada.
    [[nodiscard]] Result<u64> add_drawing_stroke(u64 layerId, u32 tool, const f32* rgba, f32 width, const f32* xyp, usize count) noexcept;
    /// Bits da camada vetorial: 1 é vetorial, 2 é desenho. 0 = não é vetorial.
    [[nodiscard]] u32 vector_layer_flags(u64 layerId) noexcept;
    /// Operações de ponto (vector/PathEdit.hpp) no caminho livre `path` do
    /// grupo, no espaço do GRUPO. Com keyframes de forma, grava o keyframe do
    /// cabeçote (como `set_vector_path`). `continuing` = mesmo arrasto.
    /// Devolve o índice do ponto que fica escolhido (ou 0), −1 = falhou.
    enum class PathOp : u32 {
        MovePoints = 0,   ///< dx, dy, i0, i1, …          (laço: vários pontos)
        MoveHandle = 1,   ///< i, lado (0 in, 1 out), dx, dy, travaÂngulo, travaComprimento
        Insert = 2,       ///< trecho, t                   → índice do ponto novo
        Remove = 3,       ///< i                           → o vizinho que fica escolhido (−1 vazio)
        SetType = 4,      ///< i, curva (0 canto, 1 curva)
        Append = 5,       ///< x, y, noComeço (0/1)        → índice do ponto novo
        SetClosed = 6,    ///< fechado (0/1)
        SetExclude = 7,   ///< furo (0/1) — o contorno recorta o preenchimento do grupo
        OpenAt = 8,       ///< trecho: abre o caminho nele; o corte vira as pontas (todos os keys)
        SetFirst = 9,     ///< i: o ponto i vira o primeiro neste key (After Effects: controla o morph)
    };
    i32 edit_vector_path(u64 layerId, u32 group, u32 path, PathOp op, const f32* args, u32 argc, bool continuing) noexcept;
    /// As mesmas operações no caminho da máscara, no espaço da camada. Caminho
    /// animado: grava o key do cabeçote. Sem SetExclude.
    i32 edit_mask_path(u64 layerId, u32 maskId, PathOp op, const f32* args, u32 argc, bool continuing) noexcept;
    /// Arrastar a alça de LARGURA da caixa de texto no palco (modo de texto).
    /// `dx, dy` em px da composição; o motor projeta no eixo X da camada. Pela
    /// direção do texto: esquerda + dx, centro + 2·dx, direita − dx; mínimo 50 px,
    /// arredondado. Texto de ponto (boxMode 0) vira parágrafo (1) com a largura
    /// atual. A borda oposta fica parada (a posição compensa, sem posição animada).
    bool drag_text_box_width(u64 layerId, f32 dx, f32 dy, bool continuing) noexcept;
    /// Alça de tamanho da forma (Editar forma): 0 TL, 1 TR, 2 BR, 3 BL, 4 cima,
    /// 5 direita, 6 baixo, 7 esquerda. `du, dv` = quanto o dedo andou DESDE o
    /// último envio, em px da forma (eixos da camada). `keepRatio` mantém a
    /// proporção; `fromCenter` muda em volta do centro (senão a borda oposta
    /// fica parada e a posição da camada anda junto). Respeita os keyframes.
    bool resize_shape_handle(u64 layerId, u32 handle, f32 du, f32 dv, bool keepRatio, bool fromCenter, bool continuing) noexcept;
    /// Apaga uma fonte IMPORTADA (tira da lista e apaga o arquivo da pasta das
    /// importadas). Os textos que a usavam voltam para a fonte padrão.
    bool remove_imported_font(const std::string& path) noexcept;

    /// SVG → camada vetorial nova (um grupo por forma), centrada na composição.
    [[nodiscard]] Result<u64> import_svg(const std::string& text, const char* name) noexcept;
    [[nodiscard]] Result<u64> import_psd(const std::string& path, const char* name, bool* approximated = nullptr) noexcept;
    /// GIF animado (0.2.7): uma pré-composição com um quadro por camada de
    /// imagem, cada um com a sua duração, tocando em loop até o fim da
    /// composição. GIF de um quadro só vira imagem do mesmo jeito.
    [[nodiscard]] Result<u64> import_gif(const std::string& path, const char* name) noexcept;
    /// 1.2.5 WebP animado (e outro formato que só a plataforma decodifica):
    /// `frames` quadros RGBA8 de alfa reto, contíguos, e o tempo de cada um em
    /// ms viram a MESMA pré-composição em loop do GIF. `sourcePath` é o arquivo
    /// de origem (a chave da pasta dos quadros é o conteúdo dele).
    [[nodiscard]] Result<u64> import_animated_frames(const std::string& sourcePath, const char* name, u32 width, u32 height,
                                                     u32 frames, const u8* rgba, const i32* durationsMs) noexcept;
    [[nodiscard]] Result<u64> create_grid(const u64* ids, u32 count) noexcept;
    // Omega grid (0.3.5): a grade "controlada por" um nulo. A camada
    // controladora da grade vira filha do nulo (com a compensação do vincular:
    // nada pula na tela) e dali em diante a grade inteira segue a posição, a
    // rotação X/Y/Z, a escala e a âncora do nulo — e de toda a cadeia de pais
    // dele, sem teto de profundidade — no preview e no export.
    /// A camada é a controladora de uma grade?
    [[nodiscard]] bool is_grid_controller(u64 layerId) noexcept;
    /// O nulo que controla a grade (0 = nenhum).
    [[nodiscard]] u64 grid_control_null(u64 gridId) noexcept;
    /// Vincula a grade ao nulo (`nullId` 0 = desvincular). Um passo de
    /// desfazer. Devolve `grid::kLink*` (0 = ok; 3 = fecharia um ciclo).
    i32 set_grid_control_null(u64 gridId, u64 nullId) noexcept;
    /// "Criar nulo de controle": um nulo 3D no centro da grade (o centro dos
    /// elementos no mundo), já vinculado. Um passo de desfazer. `name` = o
    /// nome da camada nova (a UI manda o texto no idioma dela).
    [[nodiscard]] Result<u64> create_grid_control_null(u64 gridId, const char* name) noexcept;
    [[nodiscard]] std::string foreground_model_directory() const { return config_.documentsDirectory + "/ai/rotobrush"; }
    /// Texto no caminho: camada-guia vetorial (0 = desliga), margem inicial,
    /// perpendicular, invertido.
    bool set_text_path(u64 layerId, u64 pathLayer, f32 offset, bool perpendicular, bool reverse) noexcept;
    bool query_text_path(u64 layerId, u64& pathLayer, f32& offset, bool& perpendicular, bool& reverse) noexcept;
    /// Texto no caminho completo (as Path Options do After Effects, 0.2.7).
    /// `mask` = id de uma máscara da PRÓPRIA camada como caminho (vale mais
    /// que `pathLayer`; kInvalidIndex = nenhuma). As margens são animáveis
    /// (TrackProperty::TextPathFirstMargin/LastMargin): com keyframes na
    /// trilha, mudar a margem grava o keyframe do instante; a consulta devolve
    /// o valor no cabeçote.
    struct TextPathOptions {
        u64  pathLayer = 0;
        u32  mask = kInvalidIndex;
        f32  firstMargin = 0.0f;
        f32  lastMargin = 0.0f;
        bool perpendicular = true;
        bool reverse = false;
        bool forceAlign = false;
    };
    bool set_text_path_options(u64 layerId, const TextPathOptions& options) noexcept;
    bool query_text_path_options(u64 layerId, TextPathOptions& options) noexcept;
    // --- Fontes ---------------------------------------------------------------------
    /// Fontes disponíveis (aparelho + importadas), por família e peso.
    [[nodiscard]] std::vector<text::FontEntry> list_fonts() noexcept;
    /// Registra um TTF/OTF já copiado para a pasta do app. Nulo se não for fonte.
    [[nodiscard]] Result<text::FontEntry> import_font(const char* path) noexcept;
    [[nodiscard]] Status import_color_lut(u64 layer, u32 effect, const char* path) noexcept;
    [[nodiscard]] std::string color_lut_name(u64 layer, u32 effect) const noexcept;
    /// "Trocar textura 3D": a imagem `path` (já copiada para a pasta do app;
    /// decodificada pelo `imageLoader` da plataforma) vira o parâmetro Imagem
    /// do efeito `effect` da camada. Um passo de desfazer; o projeto guarda o
    /// caminho e a imagem volta ao reabrir, como as camadas de imagem.
    [[nodiscard]] Status set_effect_image(u64 layer, u32 effect, const char* path) noexcept;
    /// Nome do arquivo da imagem do efeito (vazio = nenhuma).
    [[nodiscard]] std::string effect_image_name(u64 layer, u32 effect) const noexcept;
    /// As PARTES da camada 3D na ordem dos efeitos de parte (Parte 1, 2...):
    /// o nome de cada uma (vazio = o arquivo não deu nome). Vazio = não é 3D.
    [[nodiscard]] std::vector<std::string> model_part_names(u64 layer, bool includeJoints = false) noexcept;
    /// Câmeras do arquivo do modelo (glTF/FBX) — 0.1.8. A importação já as põe
    /// na timeline (camadas de câmera filhas do modelo, com a animação do
    /// arquivo em keyframes); `add_model_cameras` põe de novo (um passo de
    /// desfazer) e devolve quantas entraram.
    [[nodiscard]] u32 model_camera_count(u64 layer) noexcept;
    // --- Pose do rig 3D (0.1.8) — scene3d/RigPose.hpp ----------------------
    /// Ossos posáveis do modelo no cabeçote, kBoneFloats por osso: [0] nó,
    /// [1] posição (na lista) do osso pai ou −1, [2..4] rotação da pose X/Y/Z °,
    /// [5] canais com keyframe (bits), [6] key no cabeçote (0/1), [7..8] posição
    /// na tela (px da composição, a vista da cena 3D quando ligada), [9] na
    /// frente da câmera. Devolve os floats necessários (capacity 0 = medir).
    static constexpr u32 kBoneFloats = 10;
    u32 query_model_bones(u64 layerId, f32* out, u32 capacity) noexcept;
    /// Dedo na cena: gira o osso como uma trackball (dx, dy em px da
    /// composição; twist em graus em volta do olhar). Osso com keyframe grava
    /// keyframe no cabeçote; sem, muda a pose parada. `continuing` = mesmo gesto.
    bool drag_bone(u64 layerId, u32 node, f32 dxPx, f32 dyPx, f32 twistDeg, bool continuing) noexcept;
    /// Marca/tira keyframe do osso no cabeçote (node < 0 = todos os ossos, como
    /// o "inserir keyframe" do Blender). 1 marcou, 0 tirou, −1 fora da camada.
    i32 toggle_bone_key(u64 layerId, i32 node) noexcept;
    /// Volta o osso (node < 0 = todos) à pose do arquivo: apaga as trilhas.
    bool reset_bone_pose(u64 layerId, i32 node) noexcept;
    // --- Esqueleto 3D (0.4.5) — EngineRigSkeleton.cpp, scene3d/RigSkeleton.hpp ---
    /// Anéis de rotação do osso no cabeçote: [0..1] junta na tela (px da
    /// composição), [2] na frente da câmera; por eixo LOCAL a (X, Y, Z do
    /// osso) 6 floats: U(x, y, z) e V(x, y, z) — o anel é U·cosθ + V·sinθ em
    /// px relativos à junta (raio `radiusPx` de frente; z = quanto aponta para
    /// a câmera, −1..1: a metade de trás do anel fica apagada). 0 = sem osso.
    static constexpr u32 kBoneGizmoFloats = 21;
    u32 query_bone_gizmo(u64 layerId, i32 node, f32 radiusPx, f32* out, u32 capacity) noexcept;
    /// Gira o osso `deg` graus em volta do eixo LOCAL dele (0 X, 1 Y, 2 Z), na
    /// articulação. Regra de key do drag_bone; `continuing` = mesmo gesto.
    bool rotate_bone_axis(u64 layerId, u32 node, u32 axis, f32 deg, bool continuing) noexcept;
    /// Dedo no anel `axis` (0..2 eixo local; 3 = anel de fora, em volta do
    /// olhar) de (x0, y0) a (x1, y1), px da composição. Um desfazer por gesto.
    bool drag_bone_ring(u64 layerId, u32 node, u32 axis, f32 x0, f32 y0, f32 x1, f32 y1, f32 radiusPx,
                        bool continuing) noexcept;
    /// Rotações em lote, 4 floats por osso {nó, X, Y, Z °}: campos numéricos,
    /// colar pose, zerar. Regra de key do drag_bone; um passo de desfazer.
    bool set_bone_rotations(u64 layerId, const f32* nodeXyz, u32 count, bool continuing) noexcept;
    /// Osso do outro lado pelo nome (Left/Right, esquerdo/direito, L/R
    /// isolado); −1 = sem par (osso do meio).
    [[nodiscard]] i32 bone_mirror_partner(u64 layerId, i32 node) noexcept;
    /// Espelhar: node ≥ 0 leva a pose do osso, espelhada, para o par dele;
    /// node < 0 troca os lados da pose inteira (o meio espelha nele mesmo).
    bool mirror_bone_pose(u64 layerId, i32 node) noexcept;
    /// IK simples: a ponta (o osso) anda (dx, dy) px na tela e os dois ossos
    /// acima seguem (grava FK neles). Regra de key do drag_bone.
    bool drag_bone_ik(u64 layerId, u32 node, f32 dxPx, f32 dyPx, bool continuing) noexcept;
    // --- AutoRig 3D / esqueleto humanoide (0.3.6 BETA) — rig/Humanoid.hpp ---
    /// 0 sem esqueleto · 1 esqueleto do arquivo não humanoide · 2 rig
    /// compatível (importado, mapeado por nome) · 3 AutoRig do Aurea.
    [[nodiscard]] i32 humanoid_status(u64 layerId) noexcept;
    /// Mapa + repouso do rig humanoide da camada (false = nenhum usável).
    bool query_humanoid(u64 layerId, rig::HumanoidRig& out) noexcept;
    /// AutoRig assíncrono (JobSystem): detecta o corpo em T-pose, cria os 17
    /// ossos, a skin e os pesos. Ao terminar, a camada passa a usar o modelo
    /// com rig (um passo de desfazer). Falha com motivo em autorig_progress.
    bool autorig_start(u64 layerId) noexcept;
    struct AutoRigProgress {
        i32 state = 0;          ///< 0 parado, 1 processando, 2 pronto, 3 falhou, 4 cancelado
        f32 progress = 0.0f;    ///< 0..1
        i32 error = 0;          ///< rig::AutoRigError
        u64 layer = 0;
    };
    [[nodiscard]] AutoRigProgress autorig_progress() noexcept;
    void autorig_cancel() noexcept;
    /// Juntas canônicas na tela (Corrigir esqueleto), kRigJointFloats por osso
    /// canônico (17): [0] nó (−1 ausente), [1..2] tela (px da composição),
    /// [3] na frente da câmera, [4..6] posição de repouso no modelo, [7] pai canônico.
    static constexpr u32 kHumanoidJointFloats = 8;
    u32 query_humanoid_joints(u64 layerId, f32* out, u32 capacity) noexcept;
    /// AutoRig: move a junta para o ponto da tela (plano da vista pela junta) e
    /// recalcula os pesos (assíncrono, autorig_progress). Um passo de desfazer.
    bool humanoid_move_joint(u64 layerId, u32 bone, f32 compX, f32 compY) noexcept;
    /// Rig importado: reatribui o osso canônico ao nó (−1 = sem). Desfazer.
    bool humanoid_assign_bone(u64 layerId, u32 bone, i32 node) noexcept;
    /// Nome do nó do modelo (para a lista de ossos do rig importado).
    [[nodiscard]] std::string model_node_name(u64 layerId, i32 node) noexcept;
    // --- Prender a um osso (0.5.2) -------------------------------------------
    /// Os ossos do modelo onde uma camada pode ser presa (os mesmos posáveis
    /// de `query_model_bones`), na ordem da hierarquia. Vazio = modelo sem rig.
    [[nodiscard]] std::vector<i32> model_attach_bones(u64 modelLayerId) noexcept;
    /// Prende a camada à junta `node` do modelo 3D `modelLayerId` (que vira o
    /// pai, se ainda não for): ela passa a seguir a posição e o giro do osso
    /// no instante, na prévia e no export. A camada vai para o osso — a
    /// posição parada vira zero (no osso); posição com keyframes fica como
    /// deslocamento a partir dele. `node` −1 solta do osso (continua filha do
    /// modelo). Um passo de desfazer. Camada bloqueada, o próprio modelo,
    /// ciclo ou osso que não é do rig: recusa.
    [[nodiscard]] Status set_layer_parent_bone(u64 layerId, u64 modelLayerId, i32 node) noexcept;
    /// O osso do pai da camada (−1 = nenhum).
    [[nodiscard]] i32 layer_parent_bone(u64 layerId) noexcept;
    /// Grava keys de osso em lote (mocap): UMA ação de desfazer. Com
    /// clearFrom ≤ clearTo, apaga antes as keys dos mesmos nós no intervalo
    /// (quadros locais). Rotações nos params 0..2; translação (3..5) opcional.
    Status set_bone_keys(u64 layerId, const rig::BoneKey* keys, usize count, const char* undoLabel,
                         i64 clearFrom = 0, i64 clearTo = -1) noexcept;
    /// Dedo na cena com o quadril em "mover": desloca o osso no plano da vista
    /// (params 3..5). Mesma regra de key do drag_bone.
    bool drag_bone_translate(u64 layerId, u32 node, f32 dxPx, f32 dyPx, bool continuing) noexcept;
    /// IK de dois ossos (limb 0 braço esq., 1 braço dir., 2 perna esq., 3 perna
    /// dir.). Ligar põe o alvo na mão/pé de agora e o polo à frente do
    /// cotovelo / joelho; desligar apaga as trilhas do controlador.
    bool humanoid_set_ik(u64 layerId, u32 limb, bool on) noexcept;
    /// Controladores IK na tela, kHumanoidIkFloats por membro (4): [0] ligado,
    /// [1..2] alvo na tela, [3..4] polo na tela, [5] key no cabeçote, [6] peso.
    static constexpr u32 kHumanoidIkFloats = 7;
    u32 query_humanoid_ik(u64 layerId, f32* out, u32 capacity) noexcept;
    /// Arrasta o alvo (pole=false) ou o polo do IK no plano da vista.
    bool drag_humanoid_ik(u64 layerId, u32 limb, bool pole, f32 dxPx, f32 dyPx, bool continuing) noexcept;
    /// Marca/tira key do controlador no cabeçote (1 marcou, 0 tirou, −1 erro).
    i32 toggle_humanoid_ik_key(u64 layerId, u32 limb) noexcept;
    // --- Motion Capture (0.3.6 BETA) — rig/Mocap.hpp (EngineMocap.cpp) ---
    /// Uma sessão por motor. As plataformas detectam a pose no aparelho e
    /// mandam os quadros; o motor resolve, mostra a prévia e grava as keys.
    /// Abrir: devolve humanoid_status (2/3 = pronto; 0/1 = sem rig compatível,
    /// a UI oferece o AutoRig 3D) ou −1 (camada inválida). Troca a sessão anterior.
    i32 mocap_begin(u64 layerId) noexcept;
    /// Quadros detectados em lote: rig::kMocapFrameFloats por quadro;
    /// aspect = largura/altura dos quadros analisados.
    bool mocap_push_frames(const f32* data, u32 frames, f32 aspect) noexcept;
    /// Parâmetros (kMocapParams floats): intensidade, suavização, velocidade,
    /// giro °, altura do chão, foot lock, IK das mãos, mover o quadril.
    static constexpr u32 kMocapParams = 8;
    /// Resolve tudo com os parâmetros (bloqueia: chame fora da main; cancelável
    /// com mocap_cancel, progresso em mocap_progress). Atualiza a prévia ligada.
    bool mocap_analyze(const f32* params, u32 count) noexcept;
    void mocap_cancel() noexcept;
    [[nodiscard]] f32 mocap_progress() noexcept;
    /// Relatório (kMocapReportFloats): quadros, duração s, tem 3D, aviso de
    /// baixa confiança, fração incerta por membro ×6 (tronco, cabeça, braço
    /// esq., braço dir., perna esq., perna dir.), pé preso, interpolado.
    static constexpr u32 kMocapReportFloats = 12;
    u32 mocap_report(f32* out, u32 capacity) noexcept;
    /// Prévia: o personagem toca a captura no preview sem gravar keys.
    bool mocap_preview(bool on) noexcept;
    /// Grava as keys (BonePose, com redução) numa ação de desfazer. Devolve
    /// quantas keys entraram (−1 = falhou).
    i32 mocap_apply() noexcept;
    /// Fecha a sessão (tira a prévia).
    void mocap_end() noexcept;
    u32 add_model_cameras(u64 layer) noexcept;
    /// Põe um efeito de PARTE (Animar parte 3D, Esconder partes 3D, Trocar
    /// textura 3D) na camada 3D já apontando para a parte `part` (0 = a 1ª;
    /// no Esconder, primeira = última = ela). Um passo de desfazer. Devolve
    /// o id do efeito.
    [[nodiscard]] Result<u32> add_part_effect(u64 layer, u32 effectType, u32 part) noexcept;
    /// Fonte da camada de texto: família/peso/itálico e, se importada, o arquivo.
    bool set_text_font(u64 layerId, const std::string& family, u32 weight, bool italic, const std::string& path) noexcept;
    /// Estilo de parágrafo (18 floats): modo da caixa, largura, altura, fundo
    /// (liga, rgba, margem, raio), sombra (liga, rgba, dx, dy, desfoque); com 20,
    /// entrelinha e tracking; com 21, a ordem preenchimento/traço (v70: 0
    /// preenchimentos por cima, 1 por caractere, 2 traços por cima); com 22, a
    /// mistura entre caracteres (v72: valor do BlendMode; os de recorte viram Normal).
    bool set_text_style(u64 layerId, const f32* values, u32 count = 18) noexcept;
    bool query_text_style(u64 layerId, f32* values, u32 capacity = 18) noexcept;
    /// 0.4.6: texto dinâmico (TextData::dynamic). v = {ligado, de, até, casas
    /// 0..6, separador de milhar, curva (Interpolation), x1, y1, x2, y2}: são
    /// kTextDynamicValues valores. Um passo de desfazer.
    bool set_text_dynamic(u64 layerId, const f64* values) noexcept;
    /// 0.4.6: o vídeo repete além do fim da fonte (bit 9 do timeFlags do detalhe).
    bool set_layer_media_loop(u64 layerId, bool on) noexcept;
    /// 0.4.6: tangentes espaciais do keyframe de posição no quadro LOCAL `time`
    /// (v6 = entrada xyz, saída xyz, px do espaço do pai; tudo zero = canto).
    bool set_position_tangents(u64 layerId, i64 time, const f32* v6) noexcept;
    /// O caminho de movimento como é avaliado (com a curva): [amostras n,
    /// keyframes k, n × (x, y), k × (tempo, x, y, entrada x, y, saída x, y)],
    /// no espaço do pai. Devolve quantos floats escreveu (0 = sem caminho).
    u32 query_position_path(u64 layerId, f32* out, u32 capacity) noexcept;
    bool query_text_dynamic(u64 layerId, f64* out) noexcept;
    /// 0.5.2: PREENCHIMENTO COM TEXTURA do texto (TextData::texture,
    /// text/TextTexture.hpp; EngineMedia.cpp). v = {tipo (0 cor lisa, 1..18
    /// procedural, 19 imagem), mapeamento (0 bloco, 1 letra), contorno também,
    /// escala, rotação (graus), deslocamento x, y, contraste, brilho (−1..1),
    /// tinta r, g, b, a, velocidade, relevo (0..1), ângulo da luz (graus),
    /// semente} — kTextTextureValues. Um passo de desfazer.
    bool set_text_texture(u64 layerId, const f32* v, u32 count) noexcept;
    /// Os mesmos valores; com capacidade maior, mais 1 = há imagem guardada.
    bool query_text_texture(u64 layerId, f32* out, u32 capacity) noexcept;
    /// A imagem do aparelho vira a textura do texto (tipo 19, asset do projeto).
    Status set_text_texture_image(u64 layerId, const char* path) noexcept;

    // --- AE animation (EngineAeAnimation.cpp; gap_system itens 5, 6, 7) --------
    /// TEXTO-FONTE (Source Text do AE): key congelado no quadro do cabeçote com
    /// o texto que aparece agora (conteúdo, trechos e estilo). Já existindo um
    /// key ali, ele é refeito. Um passo de desfazer. Devolve o quadro LOCAL do
    /// key; −1 = recusado (camada não é texto, travada).
    i64 add_text_source_key(u64 layerId) noexcept;
    /// Troca o conteúdo do key do quadro LOCAL `frame` (os trechos que passam
    /// do fim são cortados). Um passo de desfazer.
    bool set_text_source_key(u64 layerId, i64 frame, const std::string& content) noexcept;
    /// Apaga o key do quadro LOCAL `frame`. Tirar o último deixa parado o texto
    /// que aparecia no cabeçote. Um passo de desfazer.
    bool delete_text_source_key(u64 layerId, i64 frame) noexcept;
    /// Quadros LOCAIS dos keys (até `capacity`). Devolve o total.
    u32 query_text_source_keys(u64 layerId, i64* frames, u32 capacity) noexcept;
    /// Conteúdo do key do quadro LOCAL `frame` (false = não existe).
    bool text_source_key_content(u64 layerId, i64 frame, std::string& out) noexcept;
    /// AUTO-ORIENTAR: 0 desligado, 1 ao longo do caminho, 2 para a câmera
    /// (câmera e luz recusam o 2). Um passo de desfazer.
    bool set_layer_auto_orient(u64 layerId, u32 mode) noexcept;
    [[nodiscard]] i32 query_layer_auto_orient(u64 layerId) noexcept;
    /// Câmera de DOIS NÓS. Ligar põe o Ponto de Interesse à frente da câmera
    /// (posição + Z × distância de foco, no espaço do pai): a imagem não pula.
    /// Um passo de desfazer.
    bool set_camera_two_node(u64 layerId, bool on) noexcept;
    /// Ponto de Interesse (px do espaço do pai). Com keys no POI, grava/troca o
    /// key no cabeçote (como a posição). `undo` falso = arrasto contínuo (o
    /// primeiro passo do gesto já abriu o desfazer).
    bool set_camera_poi(u64 layerId, f32 x, f32 y, f32 z, bool undo = true) noexcept;
    /// out4 = {dois nós (0/1), x, y, z} no cabeçote (com a animação).
    bool query_camera_poi(u64 layerId, f32* out4) noexcept;
    /// Estilo de um trecho [start, end) em caracteres: cor (opcional), peso
    /// (0 = o do texto), escala. Substitui o que havia no trecho.
    bool set_text_span(u64 layerId, u32 start, u32 end, bool hasColor, Vec4 color, u32 weight, f32 scale) noexcept;
    /// Tira o estilo próprio de [start, end).
    bool clear_text_spans(u64 layerId, u32 start, u32 end) noexcept;

    /// Text Animator. Cada animador = 40 floats (kTextAnimFloats):
    ///  0 ativo, 1 props (TextAnimProp), 2 base (0 letra/1 palavra/2 linha),
    ///  3 tipo (0 intervalo/1 wiggly), 4 forma, 5 ordem aleatória, 6 semente,
    ///  7 início %, 8 fim %, 9 deslocamento %, 10 quantidade %, 11 ease alto,
    ///  12 ease baixo, 13 variações/s, 14-16 posição, 17-18 escala %,
    ///  19-21 rotação°, 22 opacidade %, 23 tracking, 24 desfoque, 25 inclinar,
    ///  26 contorno, 27 deslocar caractere, 28-31 cor, 32-35 cor do contorno,
    ///  36/37 bits animados (seletor: param; props: param-10),
    ///  38/39 bits com keyframe no playhead. Valores = avaliados no playhead.
    static constexpr u32 kTextAnimFloats = 40;
    u32 query_text_animators(u64 layerId, f32* out, u32 capacity) noexcept;
    /// Novo animador com `props`; devolve o índice (−1 = falhou).
    i32 add_text_animator(u64 layerId, u32 props) noexcept;
    /// 0.5.0, animador universal: campos que não animam (`text::kTextAnimatorFieldCount` floats).
    u32 query_text_animator_fields(u64 layerId, u32 index, f32* out, u32 capacity) noexcept;
    bool set_text_animator_field(u64 layerId, u32 index, u32 field, f32 value) noexcept;
    /// Valor no cabeçote e estado (1 animado, 2 keyframe aqui, 4 expressão): 2 floats por chave.
    u32 query_text_anim_values(u64 layerId, u32 index, const u32* keys, u32 count, f32* out) noexcept;
    /// Mais um seletor (tipo `TextSelectorType`: faixa, oscilação ou expressão). Devolve o índice.
    i32 add_text_selector(u64 layerId, u32 index, u32 type) noexcept;
    bool remove_text_selector(u64 layerId, u32 index, u32 selector) noexcept;
    /// 1.1.5, animações prontas do texto (text/TextMotion.hpp). `replace` < 0
    /// acrescenta o animador; senão troca a animação do animador `replace` no
    /// MESMO desfazer (a galeria: cada toque experimenta outra). Progresso 0 → 100
    /// do começo ao fim da camada. Devolve o índice (−1 = falhou).
    i32 apply_text_motion(u64 layerId, u32 motion, i32 replace) noexcept;
    /// Volta o progresso, os ajustes, a base e a ordem aos padrões da animação.
    bool reset_text_motion(u64 layerId, u32 index) noexcept;
    /// Copia as animações prontas da camada (`index` < 0 = todas); devolve quantas.
    u32 copy_text_motions(u64 layerId, i32 index) noexcept;
    /// Acrescenta as copiadas na camada, com os keyframes; devolve quantas.
    u32 paste_text_motions(u64 layerId) noexcept;
    [[nodiscard]] bool has_text_motion_clipboard() noexcept;
    bool remove_text_animator(u64 layerId, u32 index) noexcept;
    i32 duplicate_text_animator(u64 layerId, u32 index) noexcept;
    bool move_text_animator(u64 layerId, u32 from, u32 to) noexcept;
    /// Ajustes não animáveis (0..6 e as cores 28..35) de uma vez.
    bool set_text_animator(u64 layerId, u32 index, const f32* v40) noexcept;
    /// Valor de um parâmetro (TextAnimParam): com keyframes, grava no playhead.
    bool set_text_anim_param(u64 layerId, u32 index, u32 param, f32 value) noexcept;
    /// Liga/desliga o keyframe do parâmetro no playhead (losango).
    bool toggle_text_anim_key(u64 layerId, u32 index, u32 param) noexcept;
    /// Preset nativo (substitui os animadores), a partir do início da camada.
    bool apply_text_preset(u64 layerId, u32 preset) noexcept;
    /// 0.5.0: presets de texto no modelo do Alight Motion: efeitos Transformar
    /// texto, Progresso, Aleatório e Espaçamento com keyframes a partir do
    /// começo da camada. Substituem as animações de texto anteriores da camada
    /// (animadores e esses mesmos efeitos), em um desfazer. Devolve false se
    /// a camada não for texto 2D ou o id não existir.
    static constexpr u32 kMotionTextPresetCount = 11;
    /// `apply_text_preset` com id a partir daqui aplica o preset do modelo Motion
    /// (id − base): as grades de preset usam o mesmo número para os dois.
    static constexpr u32 kMotionTextPresetBase = 1000;
    bool apply_motion_text_preset(u64 layerId, u32 preset) noexcept;
    /// 0.4.4 Explodir texto: uma camada de texto por letra (0), palavra (1) ou
    /// linha (2), cada uma só com o próprio texto e no mesmo lugar. Sem
    /// `keepOriginal` a original sai. Um desfazer. Devolve quantas criou.
    Result<u32> explode_text(u64 layerId, u32 mode, bool keepOriginal) noexcept;
    /// Lote X (AE: Create Shapes from Text / Create Masks from Text). Os contornos
    /// dos glifos do texto, no lugar em que aparecem no quadro atual (layout,
    /// animadores e a transformação da camada), viram uma camada nova logo acima:
    /// `asMasks` false = camada vetorial com um grupo por glifo (preenchimento e
    /// traço copiados do estilo do texto); true = um sólido da cor do texto com
    /// uma máscara por contorno. O texto fica escondido, não sai (como no AE). Um
    /// passo de desfazer. Devolve o id da camada criada.
    [[nodiscard]] Result<u64> text_to_vector(u64 layerId, bool asMasks) noexcept;

    // --- Animadores de CAMADA (qualquer tipo; timeline/LayerAnimator.hpp) -------
    /// Cada animador = 32 floats (kLayerAnimFloats): 0 ativo, 1 unidade (0
    /// camada inteira, 1 letra, 2 palavra, 3 linha), 2 saída, 3 curva (0
    /// linear, 1 suave, 2 entra e sai, 3 passa do ponto), 4 escala Y própria,
    /// 5 semente do wiggle, 6..23 = os LayerAnimParam 0..17 avaliados no
    /// playhead, 24 bits animados (1 << param), 25 bits com keyframe no
    /// playhead, 26 = 1 se a camada é texto ou texto 3D (unidades valem),
    /// 27 loop (vai e volta; também lido pelo set_layer_animator), 28
    /// sobreposição %, 29 duração do progresso (ms), 30 = 2146 (marca da
    /// extensão), 31 forma da onda (0 seno, 1 triângulo; lida pelo set com a
    /// marca), 32..43 = os LayerAnimParam 18..29 da ONDA, 44 bits animados
    /// da onda (1 << (param − 18)), 45 bits da onda com keyframe no playhead.
    static constexpr u32 kLayerAnimFloats = 48;
    /// Posição na consulta do LayerAnimParam `param`.
    [[nodiscard]] static constexpr u32 layer_anim_slot(u32 param) noexcept { return param < 18 ? 6 + param : 32 + (param - 18); }
    u32 query_layer_animators(u64 layerId, f32* out, u32 capacity) noexcept;
    /// Novo animador (entra desbotando em 1 s a partir do começo da camada);
    /// devolve o índice (−1 = falhou).
    i32 add_layer_animator(u64 layerId) noexcept;
    bool remove_layer_animator(u64 layerId, u32 index) noexcept;
    /// Ajustes não animáveis (0..5). Ligar/desligar a saída espelha os
    /// keyframes do progresso para o fim (ou volta para o começo).
    bool set_layer_animator(u64 layerId, u32 index, const f32* v32) noexcept;
    /// Valor de um parâmetro (LayerAnimParam): com keyframes, grava no playhead.
    bool set_layer_anim_param(u64 layerId, u32 index, u32 param, f32 value) noexcept;
    /// Liga/desliga o keyframe do parâmetro no playhead (losango).
    bool toggle_layer_anim_key(u64 layerId, u32 index, u32 param) noexcept;
    /// Copia os animadores (com keyframes) da camada; devolve quantos.
    u32 copy_layer_animators(u64 layerId) noexcept;
    /// Cola ACRESCENTANDO nas camadas; devolve em quantas colou.
    u32 paste_layer_animators(const u64* ids, u32 count) noexcept;
    /// Quantos animadores estão na área de transferência.
    [[nodiscard]] u32 layer_animator_clipboard() noexcept;

    // --- Animação de TEXTO 3D (presets = animadores de camada por letra) --------
    /// Por modo (entrada, saída, loop) kText3DAnimFloats floats: 0 preset (−1
    /// nenhum), 1 unidade (1 letra, 2 palavra, 3 linha), 2 duração de cada
    /// unidade (s), 3 atraso entre unidades (ms), 4 unidades do texto.
    static constexpr u32 kText3DAnimFloats = 5;
    /// Preenche 3 × kText3DAnimFloats; falso se a camada não é texto 3D.
    bool query_text3d_anim(u64 layerId, f32* out) noexcept;
    /// Um toque aplica: separa as letras (se preciso) e troca o preset do modo
    /// (scene3d::apply_text3d_anim_preset). `preset` < 0 remove. Um desfazer.
    bool apply_text3d_anim(u64 layerId, i32 preset, u32 mode, u32 unit, f32 durationSec, f32 staggerMs) noexcept;

    /// Comprimento do rastro do desfoque de movimento desta camada (× o
    /// obturador da composição; 1 = o do projeto, 0..4).
    bool set_layer_motion_blur_length(u64 layerId, f32 factor) noexcept;
    [[nodiscard]] f32 query_layer_motion_blur_length(u64 layerId) noexcept;

    /// Camadas que um ajuste afeta: 0 = todas abaixo, 1 = só a logo abaixo,
    /// 2 = só as camadas escolhidas (a lista do app antigo, abaixo do ajuste).
    bool set_adjustment_scope(u64 layerId, u32 scope) noexcept;
    [[nodiscard]] u32 query_adjustment_scope(u64 layerId) noexcept;
    /// Escopo 2: põe/tira `targetId` da lista do ajuste (passa o escopo a 2).
    bool set_adjustment_target(u64 layerId, u64 targetId, bool on) noexcept;
    /// A lista do escopo 2 (ids das camadas); devolve quantas.
    u32 query_adjustment_targets(u64 layerId, u64* out, u32 capacity) noexcept;

    // --- Presets de efeito (Effect::presets) --------------------------------------
    /// Os presets do tipo: (id estável, nome do motor). Vazio = sem presets.
    [[nodiscard]] std::vector<std::pair<std::string, std::string>> effect_presets(u32 typeId) noexcept;
    /// Aplica o preset `preset` ao efeito `effectId` da camada: escreve os
    /// valores parados dos parâmetros dele num passo de desfazer.
    bool apply_effect_preset(u64 layerId, u32 effectId, u32 preset) noexcept;
    // --- Roto Brush do Rotobrush IA (EngineRoto.cpp) ---------------------------
    /// Um traço no quadro atual: `xy` em px da COMPOSIÇÃO (x,y intercalados),
    /// raio em px da composição. O motor leva à camada e guarda no efeito
    /// (um passo de desfazer). `background` = traço de fundo (vermelho).
    bool roto_add_stroke(u64 layerId, u32 effectId, bool background, f32 radius, const f32* xy, u32 count, bool click = false, bool refine = false) noexcept;
    /// Desfaz o último traço do quadro atual (sem traço aqui: o último de todos).
    bool roto_undo_stroke(u64 layerId, u32 effectId) noexcept;
    /// out3: [0] traços no quadro atual, [1] traços no total, [2] quadros-base.
    bool roto_stroke_info(u64 layerId, u32 effectId, u32* out3) noexcept;
    /// "Propagar clipe": recortes de todos os quadros do clipe no worker.
    bool roto_propagate(u64 layerId, u32 effectId, bool freeze = false) noexcept;
    /// out4: feitos, total, rodando (0/1), falhou (0/1). Falso = nada propagado.
    bool roto_progress(i64* out4) noexcept;
    /// Estado do Roto desta camada+efeito (Renderer::roto_status): out8 =
    /// [propagados, total, propagando, falhou, quadro atual pronto, quadros do
    /// clipe prontos, quadros do clipe, há traços]. Falso = sem traços.
    bool roto_status(u64 layerId, u32 effectId, i64* out8, u32* strokeCounts = nullptr) noexcept;
    void roto_cancel() noexcept;
    /// Modo de vista (0 final, 1 máscara, 2 sobreposição) sem passo de desfazer:
    /// o modo de pintura liga a sobreposição e devolve o anterior ao sair.
    bool roto_set_view(u64 layerId, u32 effectId, u32 mode) noexcept;

    // --- Remover fundo (EngineBgRemove.cpp, 0.4.5) -----------------------------
    /// A ação "Remover fundo" da camada de vídeo/imagem: o efeito
    /// aurea.key.background_remove (o existente ou um novo, com desfazer) e,
    /// no vídeo, "Analisar clipe" já começa. Devolve o id do efeito; −1 falhou.
    i32 bg_remove_apply(u64 layerId) noexcept;
    /// "Analisar clipe": todos os quadros que a camada usa, no worker, com progresso.
    bool bg_remove_analyze(u64 layerId, u32 effectId) noexcept;
    void bg_remove_cancel() noexcept;
    /// Renderer::bg_status para a camada + efeito no quadro atual.
    bool bg_remove_status(u64 layerId, u32 effectId, i64* out8) noexcept;
    /// Há segmentador nativo de pessoa nesta plataforma (Vision no iOS).
    [[nodiscard]] static bool bg_remove_native_available() noexcept;
    // --- Headbop (EngineHeadbop.cpp, 0.5.2) ------------------------------------
    /// Começa a análise do efeito Headbop `effectId` da camada (zera os pontos).
    bool headbop_begin(u64 layerId, u32 effectId) noexcept;
    /// Pontos de corpo detectados pela plataforma: headbop::kFrameFloats por
    /// quadro ([tempo s da fonte, pessoa, 33 × (x, y, z, confiança)]).
    bool headbop_push_frames(const f32* data, u32 frames, f32 aspect) noexcept;
    /// Rig por quadro + batidas do áudio; grava num passo de desfazer. Bloqueia
    /// (chamar fora da main); cancela por headbop_cancel; progresso em headbop_status.
    bool headbop_analyze() noexcept;
    void headbop_cancel() noexcept;
    /// [estado (0 parado, 1 rodando, 2 pronto, 3 falhou, 4 cancelado),
    ///  progresso ×1000, pessoas, BPM ×100 (análise), quadros recebidos,
    ///  rig (0 sem análise, 1 sem pessoa, 2.. pessoas + 1), BPM em uso ×100,
    ///  fonte da pose (0 batida, 1 keyframes)].
    bool headbop_status(u64 layerId, u32 effectId, i64* out8) noexcept;
    /// Tap tempo: toques em segundos da composição → BPM/fase; Fonte = Tap.
    bool headbop_set_taps(u64 layerId, u32 effectId, const f64* times, u32 count) noexcept;
    /// "Converter em keyframes": os canais da pose por quadro viram keys e a
    /// Fonte da pose passa a Keyframes (um passo de desfazer). Quadros; −1 falhou.
    i32 headbop_bake(u64 layerId, u32 effectId) noexcept;
    /// Grupo (pré-composição): a câmera de fora alcança as camadas 3D de dentro.
    bool set_group_camera_pass_through(u64 layerId, bool on) noexcept;
    /// −1 = não é grupo; 0/1.
    [[nodiscard]] i32 query_group_camera_pass_through(u64 layerId) noexcept;
    /// "Aceita luzes": a camada 2D no espaço 3D recebe as luzes da composição
    /// (Layer::acceptsLights; desligado por padrão, como os projetos antigos).
    bool set_layer_accepts_lights(u64 layerId, bool on) noexcept;
    /// Persistently opt a flat layer into the scene camera without altering
    /// its transform or keyframes. Undoable; retained when saving the project.
    bool enable_layer_3d(u64 layerId) noexcept;
    /// Toggle a flat layer's 3D participation without changing its animation.
    bool set_layer_3d(u64 layerId, bool on) noexcept;
    /// Opt-in editing policy: all navigation stops at the last layer's end.
    void set_content_bounded_playback(bool on) noexcept;
    [[nodiscard]] i64 query_navigation_end() noexcept;
    /// −1 = camada sem essa opção (câmera, luz, modelo 3D, áudio, nulo); 0/1.
    [[nodiscard]] i32 query_layer_accepts_lights(u64 layerId) noexcept;
    /// Põe as camadas dentro do grupo `groupLayerId` (mesma composição), com
    /// os mesmos tempos na tela. Recusa (motivo em `why`) grupo com o tempo
    /// alterado. Desfazível num passo. Devolve quantas entraram.
    [[nodiscard]] Result<u32> add_layers_to_group(const u64* ids, u32 count, u64 groupLayerId, std::string* why = nullptr) noexcept;
    /// Dentro de um grupo aberto: tira a camada dele — ela volta para a
    /// composição de fora, logo acima do grupo, com os mesmos tempos (e presa
    /// ao grupo como pai se ele tem transform). A timeline volta para fora.
    /// Devolve a camada nova.
    [[nodiscard]] Result<u64> remove_layer_from_group(u64 layerId, std::string* why = nullptr) noexcept;

    // =========================================================================
    // Expressões (expr/Expression.hpp). A trilha é (property, effectIndex,
    // paramIndex) — a mesma chave dos keyframes: transform com effectIndex =
    // kInvalidIndex e paramIndex 0; efeito com o id do efeito e
    // param_track_key(parâmetro, componente); animador de texto com o índice
    // do animador e o TextAnimParam; TrackProperty::TimeRemap = o remap.
    // =========================================================================
    /// Liga (ou troca) a expressão da trilha; fonte vazia remove. Com erro de
    /// sintaxe a expressão fica gravada (a propriedade usa os keyframes até a
    /// pessoa corrigir) e `diag` diz onde. Desfazível.
    Status set_expression(u64 layerId, u32 property, u32 effectIndex, u32 paramIndex, const char* source,
                          expr::Diagnostic* diag = nullptr) noexcept;
    /// Liga/desliga sem apagar o texto. Desfazível.
    bool set_expression_enabled(u64 layerId, u32 property, u32 effectIndex, u32 paramIndex, bool enabled) noexcept;
    /// Várias trilhas com o MESMO texto num passo de desfazer (Posição = X e Y;
    /// a expressão é vetorial e cada trilha pega o seu componente). `keys3` =
    /// `count` trincas (property, effectIndex, paramIndex), no máximo 16.
    Status set_expressions(u64 layerId, const u32* keys3, u32 count, const char* source,
                           expr::Diagnostic* diag = nullptr) noexcept;
    bool set_expressions_enabled(u64 layerId, const u32* keys3, u32 count, bool enabled) noexcept;
    struct ExpressionInfo {
        bool             exists = false;
        bool             enabled = true;
        std::string      source;
        expr::Diagnostic error;       ///< sintaxe ou execução (avaliada no playhead agora)
        f32              value = 0;   ///< valor resultante no playhead (unidade guardada)
        std::string      text;        ///< v70: texto-fonte (TrackProperty::TextSource) — o texto no playhead
    };
    bool query_expression(u64 layerId, u32 property, u32 effectIndex, u32 paramIndex, ExpressionInfo& out) noexcept;
    /// Trilhas com expressão na camada: 4 u32 por linha (property, effectIndex,
    /// paramIndex, flags: 1 ligada, 2 com erro). Devolve o número de linhas.
    u32 query_expressions(u64 layerId, u32* out, u32 capacityRows) noexcept;
    /// AE expressions (lote E): os itens do Menu suspenso (`aurea.control.dropdown`,
    /// o Dropdown Menu Control do AE) do efeito `effectId` da camada. O valor do
    /// menu continua sendo o índice; a expressão lê 1..N. Vazio em `items` volta
    /// ao padrão ("Item 1".."Item 3"). Um passo de desfazer.
    bool set_effect_menu_items(u64 layerId, u32 effectId, const std::vector<std::string>& items) noexcept;
    [[nodiscard]] std::vector<std::string> effect_menu_items(u64 layerId, u32 effectId) noexcept;

    /// Arquivo de mídia da camada de vídeo/áudio (caminho ou content://), para
    /// o provedor de transcrição ler o áudio. Vazio = não tem mídia.
    [[nodiscard]] std::string layer_media_path(u64 layerId) noexcept;
    /// `lyrics` (1.2.0, biblioteca de edits): letra cantada (text::transcribe_local).
    [[nodiscard]] Result<std::vector<text::CaptionWord>> transcribe_local(u64 layerId, const std::string& model, const std::string& language,
                                                                          bool translateEnglish = false, bool lyrics = false,
                                                                          const std::string& lyricsHint = {}) noexcept;
    /// 0.4.1 (legendas na nuvem): o áudio da camada em trechos WAV 16 kHz mono
    /// cortados nas pausas, em `dir`. Uma linha por trecho: "início<TAB>fim<TAB>caminho"
    /// (segundos da mídia). Usa o mesmo progresso/cancelar da transcrição local.
    [[nodiscard]] Result<std::string> export_speech_chunks(u64 layerId, const std::string& dir) noexcept;
    std::atomic<int> captionProgress{0};
    std::atomic<bool> captionCancelled{false};
    [[nodiscard]] std::string caption_tracks() noexcept;
    /// Nearest timeline frame for a source-media word, including speed/remap.
    [[nodiscard]] i64 caption_word_frame(u64 sourceLayer, f64 seconds) noexcept;
    [[nodiscard]] bool edit_caption_track(u64 layerId, const std::string& command) noexcept;
    [[nodiscard]] std::string save_caption_bundle(u64 layerId, const std::string& name) noexcept;
    [[nodiscard]] bool apply_caption_bundle(u64 layerId, const std::string& data) noexcept;
    /// 0.4.6: opções da faixa de legendas (`layerId` = a faixa ou a camada da
    /// fala) em JSON (presets::caption_options_json). Vazio = não tem faixa.
    [[nodiscard]] std::string caption_options(u64 layerId) noexcept;
    /// 0.5.3: as legendas da faixa (da camada ou feita da fala dela) como SRT ou
    /// WebVTT, nos tempos da timeline. Vazio = não tem faixa.
    [[nodiscard]] std::string caption_export(u64 layerId, bool vtt) noexcept;
    /// 0.4.6: troca as opções de uma faixa pronta, num passo de desfazer:
    /// estilo, aparência, tamanho e altura aparecem na hora; agrupamento só
    /// vale ao refazer (os blocos e os tempos ficam).
    [[nodiscard]] bool set_caption_options(u64 layerId, const text::CaptionOptions& options) noexcept;
    /// Blocos de TODAS as faixas de legendas numa travessia, na ordem das
    /// camadas e por tempo dentro de cada faixa — é o que a timeline desenha.
    /// Devolve `count << 32 | total`: `count` blocos escritos (até `capacity`) e
    /// `total` que existem. Se qualquer um passar do buffer, o chamador cresce e
    /// pergunta de novo (mesma regra de `query_all_keyframes`).
    [[nodiscard]] u64 query_captions(bridge::CaptionRow* rows, u32 capacity, char* text, u32 textCapacity) noexcept;
    /// Legendas da fala da camada `sourceLayer` (palavras em segundos da
    /// mídia): camadas de texto no tempo da fala, num passo de desfazer.
    /// Substitui as legendas anteriores dessa camada. Devolve quantas criou.
    [[nodiscard]] Result<u32> create_captions(u64 sourceLayer, const std::vector<text::CaptionWord>& words,
                                              const text::CaptionOptions& options) noexcept;
    /// Tira as legendas geradas da camada. Devolve quantas tirou.
    u32 remove_captions(u64 sourceLayer) noexcept;
    [[nodiscard]] u32 caption_count(u64 sourceLayer) noexcept;
    /// "família\tpeso\titálico\tcaminho real" da camada de texto (vazio = não é texto).
    [[nodiscard]] std::string text_font(u64 layerId) noexcept;

    // --- Edição automática (1.0.8; EngineAutoEdit.cpp, regras em autoedit/AutoEdit.hpp) ---
    /// Edita o clipe de vídeo `sourceLayer` sozinho (cortes, zoom, flash, sons,
    /// música, voz, cor e legendas) numa composição NOVA "<nome> — edição
    /// automática", mostrada por uma camada no lugar do clipe original — que
    /// fica intacto, só desligado e mudo embaixo dela. Um passo de desfazer.
    /// `requestJson`: {"options":{intensity 0..2, recording 0 retomadas/1
    /// contínua, language, cuts, zoom, sounds, music, voice, color, captions},
    /// "words":[{text,start,end}] (segundos da mídia), "library":[{path,name,
    /// category,duration,bpm}], "captionOptions", "lightLeak", "name"}.
    /// Devolve o relatório em JSON ({"ok":true,"layer":…} ou {"ok":false,
    /// "error":…}). Demora (decodifica o áudio): chamar fora da thread da UI.
    [[nodiscard]] std::string auto_edit(u64 sourceLayer, const std::string& requestJson) noexcept;
    /// 1.2.0 Biblioteca de edits: o edit de LETRA sobre a música `audioLayer`
    /// (camada de áudio ou vídeo). `requestJson`: {"edit":"tipografia",
    /// "words":[{text,start,end}] (segundos da mídia, da transcrição),
    /// "language","seed","label","lyrics"} ("lyrics": a letra ou a tradução colada,
    /// mostrada no lugar das palavras ouvidas, no tempo delas). Cria a composição "<música> — <edit>"
    /// por cima de tudo, no tempo da música (autoedit/LyricEdit.hpp). Um passo
    /// de desfazer. Devolve {"ok":true,"layer","states","phrases",...} ou
    /// {"ok":false,"error","message"}.
    [[nodiscard]] std::string lyric_edit(u64 audioLayer, const std::string& requestJson) noexcept;
    /// 01/2027 MODELOS do editor (project/Mockups.hpp): um pedido em JSON, a
    /// resposta em JSON. "op": "list" (categorias e modelos), "insert" (no
    /// cabeçote, um desfazer), "fields" (a ficha do modelo), "set" (um campo),
    /// "music" (liga a camada de som), "begin" (marca do desfazer), "media"/"media_clear"
    /// (imagem ou vídeo no lugar), "duration", "candidates" (camadas com som).
    /// Erro: {"ok":false,"error","message"}. Ver engine/EngineMockups.cpp.
    [[nodiscard]] std::string mockup_command(const std::string& requestJson) noexcept;
    /// Split a media layer, or the visible scene at the playhead when sourceLayer is zero.
    [[nodiscard]] std::string area_deep_light(u64 sourceLayer, const std::string& requestJson) noexcept;
    /// 1.1.6 "Cena 3D (IA)": a imagem/PNG/vídeo vira relevo 3D pelo mapa de
    /// profundidade, com o sujeito separado (fundo removido), câmera com
    /// movimento e luz volumétrica (feixes, névoa e poeira). Pedido JSON:
    /// {"separate":bool,"light":bool,"dust":bool,"fog":bool,"move":"none|dolly|
    /// truck|orbit|crane","strength":0..100,"depth":0..100,"seconds":n,
    /// "lightAt":[x,y]}. Resposta: {"ok":true,"layer","relief","light",
    /// "subject","subjectMatte","camera","cameraKept","move"} ou {"ok":false,
    /// "error","message"}. Um único Desfazer volta tudo. Vídeo com sujeito
    /// separado analisa o recorte aqui: chamar fora da thread principal.
    enum class DepthSceneMove : u8 { None = 0, Dolly, Truck, Orbit, Crane };
    [[nodiscard]] std::string depth_scene(u64 sourceLayer, const std::string& requestJson) noexcept;
    [[nodiscard]] static const char* depth_scene_move_name(DepthSceneMove move) noexcept;
    [[nodiscard]] int area_deep_light_progress(bool cancel) noexcept;
    /// Etapa × 100 + porcentagem (0 preparar, 1 áudio, 2 cortes, 3 rostos,
    /// 4 zoom, 5 sons, 6 música, 7 voz, 8 cor, 9 montar, 10 fim); 1000 = pronto.
    std::atomic<int> autoEditProgress{0};
    std::atomic<bool> autoEditCancelled{false};

    /// Nova camada de texto ("Texto", centralizada), do cabeçote até o fim.
    [[nodiscard]] Result<u64> add_text(const char* content = nullptr) noexcept;
    /// Nulo (não desenha; serve de pai/controle). `threeD` = nulo 3D (vive na
    /// cena: posição/rotação/escala em X, Y e Z).
    [[nodiscard]] Result<u64> add_null(bool threeD) noexcept;
    /// "Vincular a novo nulo": cria um nulo no centro (mundo) das camadas e
    /// faz dele o pai de todas, com a compensação de LayerSetParent — nada
    /// sai do lugar na tela e as animações próprias ficam. Nulo 3D se alguma
    /// camada é 3D. Tudo num passo de desfazer. Devolve o id do nulo.
    [[nodiscard]] Result<u64> parent_to_new_null(const u64* layerIds, u32 count) noexcept;
    /// "Vincular selecionadas" (bug #9c): liga as camadas ao MESMO pai já
    /// existente (um nulo, por exemplo) — `parentId` = 0 solta todas. Cada
    /// filho passa pela compensação de LayerSetParent (nada sai do lugar na
    /// tela). Pula bloqueadas, repetidas, o próprio pai, as que já têm esse pai
    /// e as que fechariam ciclo (o pai descende delas). Tudo num passo de
    /// desfazer; nenhuma válida = recusa sem entrar no histórico. Devolve
    /// quantas camadas mudaram de pai.
    [[nodiscard]] Result<u32> set_parent_many(const u64* layerIds, u32 count, u64 parentId) noexcept;
    /// "Escalonar": em cascata, na ordem de `layerIds`, a i-ésima camada
    /// desbloqueada anda i × `stepFrames` quadros (a primeira fica). Com
    /// `keysOnly`, só a ANIMAÇÃO anda — keyframes de todas as trilhas, das
    /// máscaras e das formas vetoriais; a barra e o conteúdo ficam. Sem ele, a
    /// camada inteira anda (conteúdo e keyframes junto). Um passo de desfazer.
    /// Devolve quantas camadas andaram.
    [[nodiscard]] Result<u32> stagger_layers(const u64* layerIds, u32 count, i64 stepFrames, bool keysOnly) noexcept;
    /// Atomic timing arrangement; skips locked/missing/duplicate IDs. Sequence
    /// follows the supplied display order; distributions sort by start time.
    /// Keeps duration, source offset, local animation, and unselected layers.
    /// No ripple; invalid bounds/gaps reject the entire plan, without history.
    [[nodiscard]] Result<u32> arrange_layer_times(const u64* layerIds, u32 count,
        LayerTimeArrangement mode, i64 playhead = 0) noexcept;
    [[nodiscard]] Result<u64> add_camera() noexcept;
    // Both native interfaces send a display-oriented OpenGL pose. Capture
    // state, timeline time, key creation and undo belong to the shared engine.
    struct RealCameraStatus {
        bool active = false;
        bool recording = false;
        i64 lastFrame = -1;
        bool positional = false;
    };
    [[nodiscard]] Status real_camera_start(u64 packedLayer) noexcept;
    [[nodiscard]] Status real_camera_record(bool recording) noexcept;
    [[nodiscard]] Status real_camera_sample(const f32* pose16, u64 timestampNs,
                                          bool positional, f32 sensitivity, bool inverted) noexcept;
    [[nodiscard]] Status real_camera_recenter() noexcept;
    /// Andar (m/s, + frente) e profundidade (× do deslocamento frente/trás do AR).
    [[nodiscard]] Status real_camera_walk(f32 metersPerSecond, f32 depthScale) noexcept;
    /// Tracking is lost: record the last valid virtual pose as a constant.
    [[nodiscard]] Status real_camera_hold() noexcept;
    void real_camera_stop() noexcept;
    [[nodiscard]] RealCameraStatus real_camera_status() noexcept;
    /// 0 directional, 1 point, 2 spot, 3 ambient (LightKind), kAddLightFlare =
    /// point light with a camera-projected flare (was 3 before the ambient fix).
    static constexpr u32 kAddLightFlare = 4;
    [[nodiscard]] Result<u64> add_light(u32 kind) noexcept;
    [[nodiscard]] u32 query_materials(u64 layer, f32* values, u32 capacity) noexcept;
    [[nodiscard]] Status set_material_param(u64 layer, u32 material, u32 param, f32 value) noexcept;
    [[nodiscard]] bool query_light(u64 layer, f32* values, u32 capacity = 10) noexcept;
    /// Lente da câmera 3D no cabeçote (9 valores): [0] distância focal (mm,
    /// a que a projeção usa), [1] FOV vertical (°) calculado dela (sensor full
    /// frame 36×24, altura 24 mm), [2] DOF ligado, [3] distância de foco (px do
    /// mundo), [4] abertura (f/), [5] força do desfoque (×), [6] px por metro
    /// da cena, [7] máscara de trilhas com keyframe (bit 0 mm, 1 foco,
    /// 2 abertura, 3 desfoque), [8] câmera ativa. Capacity >= 10 also returns
    /// [9] whether the camera projects visual layers below it (Timeline v47).
    /// The default capacity preserves existing nine-value callers.
    [[nodiscard]] bool query_camera_lens(u64 layer, f32* values, u32 capacity = 9) noexcept;
    /// Pick Focus: distância AO LONGO DO EIXO ÓTICO da câmera `layer` até a
    /// superfície 3D sob o ponto (px da composição), com o raio da câmera
    /// ativa (a que o palco mostra). Só mede; a UI grava com
    /// LayerSetCameraParam (um passo de desfazer). < 0 = nada 3D ali.
    [[nodiscard]] f32 pick_focus_distance(u64 layer, f32 compX, f32 compY) noexcept;
    // Diagnostic source playback: transient, never changes the project or export.
    bool set_raw_playback(bool enabled) noexcept;
    std::string playback_report() noexcept;
    void set_scene_editor(bool enabled, f32 yaw, f32 pitch, f32 distance) noexcept;
    /// Mãozinha da Cena 3D: arrasta a vista em pixels da composição; a cena segue o dedo.
    void pan_scene_view(f32 dx, f32 dy) noexcept;
    void reset_scene_pan() noexcept;
    /// Aurea PC (Cena 3D no jeito do Blender): órbita ortográfica (Numpad 5) e o
    /// limite do pitch (80° por padrão; até 89,5° para as vistas Topo/Base). Só a
    /// vista de navegação: nada do projeto nem do export muda.
    void set_scene_view_options(bool orthographic, f32 pitchLimit) noexcept;
    /// Leva o alvo da órbita ao centro das camadas dadas (Numpad . = enquadrar a
    /// seleção; a órbita passa a girar em volta delas). Falso = nenhuma vive no 3D.
    bool focus_scene_view(const u64* layers, u32 count) noexcept;
    /// {yaw, pitch, distância, ortográfica 0/1, alvoX, alvoY, alvoZ, limite do pitch}.
    void query_scene_view(f32 out[8]) noexcept;
    // --- Aurea PC, Cena 3D fase 1 (caixas, pivôs, cursor 3D, câmera). Consultas e vista: nada
    // do projeto muda, fora `align_camera_to_scene_view` (um passo de desfazer). -------------
    static constexpr u32 kLayerBoundsFloats = 26;
    /// Caixa da camada 3D no instante: [0..2] mínimo e [3..5] máximo no mundo (AABB),
    /// [6..8] dimensões nos eixos locais (px do mundo), [9..24] os 8 cantos da caixa
    /// ORIENTADA projetados (x, y em px da composição, pela vista de navegação ou pela
    /// câmera ativa), [25] 1 se todos os cantos estão na frente da câmera. Modelo: a caixa
    /// do arquivo em repouso; plano: o retângulo da fonte; câmera, luz e nulo: um ponto.
    bool query_layer_bounds(u64 layerId, f32* out, u32 capacity) noexcept;
    /// AABB no mundo ([0..2] mín, [3..5] máx) das camadas dadas (`count` 0 = todas as 3D visíveis).
    bool query_scene_bounds(const u64* layers, u32 count, f32 out[6]) noexcept;
    /// Home / Numpad . : alvo no centro da caixa e distância para ela caber (`margin` ≥ 1).
    bool frame_scene_view(const u64* layers, u32 count, f32 margin) noexcept;
    /// Origem da camada no mundo (a mesma do gizmo).
    bool query_layer_world_origin(u64 layerId, f32 out[3]) noexcept;
    /// Um deslocamento do MUNDO no espaço do pai da camada (o que a Posição dela soma).
    bool scene_world_delta_to_parent(u64 layerId, const f32 worldDelta[3], f32 out[3]) noexcept;
    /// Gira a camada `degrees` em volta do eixo (0..2 X/Y/Z do mundo, 3..5 X/Y/Z dela, 6 = o
    /// olhar da vista) que passa por `pivotWorld` (nulo = a própria origem), partindo de
    /// `basePos`/`baseRot` (espaço do pai, valores do começo do gesto). Composição de rotações
    /// de verdade (quaternions), não soma de Euler. `followPointer`: o sentido acompanha o
    /// ponteiro (eixo apontando para quem olha inverte). Só conta: devolve Posição e Rotação.
    bool scene_rotate_about(u64 layerId, u32 axis, f32 degrees, bool followPointer, const f32* pivotWorld,
                            const f32 basePos[3], const f32 baseRot[3], f32 outPos[3], f32 outRot[3]) noexcept;
    /// Ponto do mundo sob o ponteiro (px da composição): a superfície de um modelo, se
    /// `surfaces` e houver; senão o plano de frente para a vista que passa por `planePoint`
    /// (nulo = o alvo da órbita). É o Shift+botão direito do cursor 3D.
    bool scene_point_at(f32 compX, f32 compY, const f32* planePoint, bool surfaces, f32 out[3]) noexcept;
    /// Pontos do mundo → px da composição pela vista atual (NaN = atrás da câmera). Devolve quantos projetou.
    u32 project_scene_points(const f32* xyz, u32 count, f32* outXY) noexcept;
    /// Ctrl+Alt+Numpad 0: a câmera vai para o olho da vista de navegação, olhando o alvo
    /// (dois nós, rotação zerada). UM passo de desfazer; trilhas com keyframe ganham key no cabeçote.
    bool align_camera_to_scene_view(u64 cameraLayer) noexcept;
    /// 0.4.6: vista do palco como no After Effects (só a prévia; a exportação
    /// usa sempre a câmera ativa). Modos (kViewMode*): 0 Câmera ativa,
    /// 1 Câmera padrão, 2 Frente, 3 Trás, 4 Esquerda, 5 Direita, 6 Topo,
    /// 7 Base (sem perspectiva), 8..10 Vista personalizada 1..3 (perspectiva livre).
    /// Cada modo guarda a própria órbita/zoom enquanto o motor vive.
    static constexpr u32 kViewModeCount = 11;
    bool set_view_mode(u32 mode) noexcept;
    /// 0.4.6: executa uma ferramenta do assistente de IA (assistant/Assistant.hpp):
    /// `name` e `argsJson` como o modelo mandou; devolve JSON ({"ok":…}). Nunca
    /// lança; argumento ruim vira {"ok":false,"error":…} para o modelo corrigir.
    [[nodiscard]] std::string assistant_call(const std::string& name, const std::string& argsJson) noexcept;
    [[nodiscard]] u32 view_mode() noexcept;
    /// Órbita da vista atual: personalizada usa yaw/pitch/distância; Frente..Base
    /// só o zoom (`distance` = altura visível × a da composição). Câmera ativa
    /// e padrão não mudam. Falso = o modo atual não orbita.
    bool set_view_orbit(f32 yaw, f32 pitch, f32 distance) noexcept;
    /// {modo, yaw, pitch, distância, ortográfica 0/1} da vista atual.
    void query_view(f32 out[5]) noexcept;
    [[nodiscard]] u32 query_scene_guides(f32* lines, u32 capacity) noexcept;
    /// Cena 3D: a camada 3D visível sob o ponto (px da composição), pelo raio da
    /// câmera de navegação contra o corpo real (plano da caixa ou triângulos do
    /// modelo), a mais perto ganha; sem corpo ali, a origem mais perto na tela
    /// até `radius` px. 0 = nada.
    [[nodiscard]] u64 scene_pick(f32 compX, f32 compY, f32 radius) noexcept;

    /// Remapeamento de tempo: ligar cria a curva equivalente ao tempo atual
    /// (nada muda até editar); desligar volta à velocidade (a curva fica guardada).
    bool set_time_remap(u64 layerId, bool on) noexcept;
    bool set_time_remap_value(u64 layerId, i64 localFrame, f32 sourceFrame) noexcept;
    /// Rampa de velocidade pronta sobre o trecho da fonte atual: 0 linear,
    /// 1 suave (entrada e saída), 2 herói (rápido-lento-rápido), 3 acelerar,
    /// 4 desacelerar, 5 congelar o clipe inteiro no cabeçote, 6 de trás para
    /// frente, 7 congelar aqui (1 s parado no cabeçote e segue normal; as
    /// chaves antes do cabeçote ficam). Liga o remapeamento.
    bool apply_speed_ramp(u64 layerId, u32 preset) noexcept;
    /// Curva de tempo para o editor de gráfico. `out` = {nº de pontos, início
    /// e fim locais da camada, último quadro da fonte (quadros da composição),
    /// velocidade no cabeçote} e depois 7 floats por ponto: tempo local, quadro
    /// da fonte, interpolação, bx1, by1, bx2, by2. Devolve os floats escritos.
    u32 query_time_remap(u64 layerId, f32* out, u32 maxFloats) noexcept;
    /// Momento atual da fonte, em quadros da composição, avaliado pelo motor
    /// (inclui remap/easing/expressão). NaN quando projeto/camada não existem.
    [[nodiscard]] f64 query_time_remap_current_source(u64 layerId) noexcept;
    /// Ponto da curva: `index` < 0 insere em `localFrame` com o valor que a
    /// curva JÁ tem ali (nada muda até mover); senão move o ponto (tempo
    /// preso entre os vizinhos, valor dentro da fonte). `interp` < 0 mantém.
    /// Devolve o índice do ponto, ou −1.
    i32 edit_time_remap_key(u64 layerId, i32 index, i64 localFrame, f32 sourceFrame, i32 interp) noexcept;
    /// Apaga um ponto (ficam pelo menos dois).
    bool remove_time_remap_key(u64 layerId, u32 index) noexcept;
    /// "Ao contrário" do Remapear tempo: espelha a curva no tempo do clipe
    /// (o primeiro quadro mostra o que o último mostrava e vice-versa), com o
    /// easing de cada trecho espelhado — duas vezes volta exatamente ao que era.
    /// Com o remapeamento desligado, liga antes (curva = o tempo de agora).
    bool reverse_time_remap(u64 layerId) noexcept;
    /// Gráfico de velocidade (painel de velocidade, 0.1.8). `out` = {nº de
    /// amostras S, nº de chaves K, início e fim locais da camada, cabeçote
    /// local, modo (0 constante, 1 curva de velocidade, 2 remapeamento),
    /// velocidade no cabeçote (×), quadro da fonte no cabeçote (quadros da
    /// composição)}; depois S velocidades (×) igualmente espaçadas do início
    /// ao fim (no remapeamento, a inclinação da curva de tempo) e K×3 (tempo
    /// local, velocidade, interpolação) das chaves de VELOCIDADE.
    u32 query_speed_curve(u64 layerId, u32 samples, f32* out, u32 maxFloats) noexcept;
    /// Curva de velocidade pronta (desliga o remapeamento): chaves de
    /// VELOCIDADE suaves com a MESMA quantidade de fonte que o clipe mostra
    /// agora (a barra não muda). 0 plana, 1 montagem, 2 herói, 3 bala,
    /// 4 entrada rápida, 5 saída rápida, 6 pulo, 7 suavizar as chaves que
    /// existem, 8 tirar a curva (volta à velocidade constante média).
    bool apply_speed_curve(u64 layerId, u32 preset) noexcept;
    /// Chave de velocidade pelo gráfico: `index` < 0 insere em `localFrame`
    /// com a velocidade que a curva já tem ali (nada muda até mover); senão
    /// move (tempo preso entre as vizinhas) e muda a velocidade (×, 0,05…16).
    /// `interp` < 0 mantém. Devolve o índice da chave, ou −1.
    i32 edit_speed_key(u64 layerId, i32 index, i64 localFrame, f32 speed, i32 interp) noexcept;
    /// Apaga uma chave de velocidade (a última que sobra vira velocidade constante).
    bool remove_speed_key(u64 layerId, u32 index) noexcept;
    /// Manter o tom do áudio quando a fonte não anda a 1× (Layer::keepPitch).
    bool set_keep_pitch(u64 layerId, bool on) noexcept;

    /// Transição de entrada (`out` = false) ou saída: tipo (0 nenhuma, 1
    /// dissolver, 2 deslizar p/ cima, 3 deslizar da esquerda, 4 zoom, 5 girar)
    /// e duração em quadros (limitada a metade da camada).
    bool set_transition(u64 layerId, bool out, u32 type, u32 frames) noexcept;

    /// Rastreia o ponto (px da camada de vídeo, no quadro do CABEÇOTE) dali
    /// até o fim do clipe. `stabilize` = false cria um Nulo "Rastreio" que segue o
    /// ponto; true move a própria camada para o ponto ficar parado na tela.
    /// Síncrono (decodifica o vídeo): fora da thread de UI. Devolve o id da
    /// camada que recebeu os keyframes; `tracked` = quadros rastreados.
    [[nodiscard]] Result<u64> track_point(u64 layerId, f32 x, f32 y, bool stabilize, u32* tracked = nullptr) noexcept;

    // --- Máscaras (roto) e track matte ----------------------------------------------
    /// Pontos de caminho = 6 floats cada: x, y, tangente de entrada x/y, de
    /// saída x/y (px da camada, tangentes relativas ao ponto).
    /// Máscara nova com o caminho dado. Devolve o id (−1 = falhou).
    i32 add_mask(u64 layerId, const f32* pts6, u32 count, bool closed) noexcept;
    /// Center an editable mask in layer coordinates. 0 rectangle, 1 ellipse,
    /// 3 triangle, 4 pentagon, 5 hexagon, 6 octagon, 7 star, 8 diamond.
    i32 add_mask_preset(u64 layerId, u32 preset, f32 width, f32 height) noexcept;
    bool remove_mask(u64 layerId, u32 maskId) noexcept;
    /// Troca o caminho inteiro. Com o caminho animado, grava/atualiza o key no
    /// CABEÇOTE. `undo` = abre um passo de desfazer (false nos eventos
    /// seguintes de um arrasto, que entram no mesmo passo).
    bool set_mask_path(u64 layerId, u32 maskId, const f32* pts6, u32 count, bool closed, bool undo) noexcept;
    /// Modo (MaskOperation: 0 somar, 1 subtrair, 2 intersectar, 3 diferença,
    /// 4 nenhum, 5 clarear, 6 escurecer), invertida, feather e expansão (px da
    /// camada), opacidade 0..1.
    bool set_mask_props(u64 layerId, u32 maskId, u32 op, bool inverted, f32 feather, f32 expansion, f32 opacity) noexcept;
    /// Queda do feather (Mask::featherFalloff): 0 suave (gaussiana), 1 linear.
    /// Um passo de desfazer. O valor atual vem em `query_masks` (float 11).
    bool set_mask_falloff(u64 layerId, u32 maskId, u32 falloff) noexcept;
    // --- Lote M: máscaras e rig do AE (EngineAeMasks.cpp) ---------------------------
    /// Chaves da máscara: 1 travada (os comandos de edição do caminho recusam),
    /// 2 oculta (o contorno some do palco; o recorte continua), 4 RotoBezier
    /// (tangentes automáticas pelos vizinhos). `change` = quais bits trocar.
    static constexpr u32 kMaskLocked = 1, kMaskHidden = 2, kMaskRotoBezier = 4;
    bool set_mask_flags(u64 layerId, u32 maskId, u32 flags, u32 change) noexcept;
    /// Tensão do RotoBezier (0 canto .. 1 curva cheia) do vértice `point`;
    /// kInvalidIndex = todos os vértices.
    bool set_mask_roto_tension(u64 layerId, u32 maskId, u32 point, f32 tension, bool continuing) noexcept;
    /// Feather X e Y separados (px da camada). `y` < 0 = o Y acompanha o X.
    bool set_mask_feather_xy(u64 layerId, u32 maskId, f32 x, f32 y, bool continuing) noexcept;
    /// Pontos de feather de largura variável: 5 floats por ponto (trecho, t
    /// 0..1, raio em px com sinal, tensão 0..1, segurar 0/1). `count` 0 tira todos.
    static constexpr u32 kFeatherPointFloats = 5;
    bool set_mask_feather_points(u64 layerId, u32 maskId, const f32* pts5, u32 count, bool continuing) noexcept;
    /// O que `query_masks` não traz: [0] chaves (kMask*), [1] feather Y (−1 =
    /// igual ao X), [2] nº de pontos de feather, [3] nº de vértices ligados a
    /// nulos, [4] nº de tensões; depois 5 floats por ponto de feather e as
    /// tensões. Devolve os floats necessários; só escreve se couber.
    static constexpr u32 kMaskExtraHeaderFloats = 5;
    u32 query_mask_extras(u64 layerId, u32 maskId, f32* out, u32 capacity) noexcept;
    /// Free Transform Points: aplica o afim `m6` (a b c d tx ty, px da camada)
    /// aos pontos `indices` (0 índices = todos) da máscara; as tangentes levam a
    /// parte linear. Caminho animado: grava o key do cabeçote.
    bool transform_mask_points(u64 layerId, u32 maskId, const u32* indices, u32 count, const f32* m6,
                               bool continuing) noexcept;
    /// Create Nulls from Paths (o painel de script do AE). `pathKind` 0 =
    /// máscara (`a` = id), 1 = caminho vetorial (`a` grupo, `b` caminho).
    ///  - PointsFollowNulls: um nulo por vértice; o vértice segue o nulo;
    ///  - NullsFollowPoints: um nulo por vértice; o nulo segue o vértice;
    ///  - TracePath: um nulo que anda pelo caminho, com o Progresso 0..100 % num
    ///    "Controle deslizante" dele (keys 0 → 100 em 1 s) e `loop` opcional.
    /// Um passo de desfazer. Devolve quantos nulos criou (`created` = os ids).
    enum class NullsFromPath : u32 { PointsFollowNulls = 0, NullsFollowPoints = 1, TracePath = 2 };
    [[nodiscard]] Result<u32> create_nulls_from_path(u64 layerId, u32 pathKind, u32 a, u32 b, NullsFromPath mode,
                                                     bool loop, std::vector<u64>* created = nullptr) noexcept;
    /// Solta as ligações: os vértices do caminho deixam de seguir nulos
    /// (`pathKind`/`a`/`b` como acima) ou, com `follower`, a camada deixa de
    /// seguir um caminho (fica onde está no cabeçote).
    bool clear_path_drivers(u64 layerId, u32 pathKind, u32 a, u32 b) noexcept;
    bool clear_path_follow(u64 layerId) noexcept;
    /// Ligação da camada: [0] modo (0 nenhum, 1 vértice, 2 traçar), [1] tipo
    /// do caminho, [2] a, [3] b, [4] vértice, [5] progresso %, [6] laço,
    /// [7] id do efeito do progresso (−1 = nenhum), [8] nº de vértices
    /// vetoriais desta camada ligados a nulos. Devolve 9.
    u32 query_path_rig(u64 layerId, f32* out, u32 capacity) noexcept;
    /// Auto-trace (Layer > Auto-trace): máscaras a partir de um canal da
    /// camada. Imagem: os pixels da fonte. Vídeo: o quadro decodificado (sem
    /// alfa). `workArea` = um key de caminho por quadro da área de trabalho
    /// (ou da camada inteira sem área); senão só o quadro do cabeçote.
    /// `newLayer` = as máscaras vão para um sólido branco novo, filho da
    /// camada. Síncrono (decodifica): fora da thread de UI. Devolve o nº de
    /// máscaras criadas; `outLayer` = a camada que as recebeu.
    struct AutoTraceOptions {
        u32  channel = 0;              ///< 0 alfa, 1 luminância, 2 R, 3 G, 4 B
        f32  threshold = 0.5f;         ///< 0..1
        f32  tolerance = 1.0f;         ///< px da camada
        f32  minArea = 10.0f;          ///< px² da camada
        f32  cornerRoundness = 50.0f;  ///< 0..100 %
        bool workArea = false;
        bool newLayer = false;
        bool invert = false;
    };
    [[nodiscard]] Result<u32> auto_trace(u64 layerId, const AutoTraceOptions& options, u64* outLayer = nullptr) noexcept;
    bool set_mask_param(u64 layerId, u32 maskId, u32 param, f32 value) noexcept;
    bool toggle_mask_param_key(u64 layerId, u32 maskId, u32 param) noexcept;
    /// Liga/desliga o key do caminho no cabeçote (`keyed` = ficou com key).
    bool toggle_mask_path_key(u64 layerId, u32 maskId, bool* keyed = nullptr) noexcept;
    /// 0.5.0: keyframe só dos pontos `indices` do caminho da máscara, no cabeçote.
    bool toggle_mask_path_points_key(u64 layerId, u32 maskId, const u32* indices, u32 count) noexcept;
    /// Canto ↔ curva do ponto da máscara. 1 virou curva, 0 virou canto, −1 nada mudou.
    i32 toggle_mask_point_curve(u64 layerId, u32 maskId, u32 point) noexcept;
    /// Marca o keyframe do caminho da máscara aqui — com keyframe no cabeçote,
    /// REGRAVA a forma avaliada em vez de apagá-la (ver `ensure_shape_param_key`).
    bool ensure_mask_path_key(u64 layerId, u32 maskId, bool* keyed = nullptr) noexcept;
    /// Máscaras no cabeçote: [0..5] composição ← camada (a b c d tx ty), [6] nº
    /// de máscaras; por máscara kMaskHeaderFloats floats (id, modo, invertida,
    /// feather, expansão, opacidade, fechada, nº de pontos, nº de keys, key no
    /// cabeçote, ativa, 0) e 6 por ponto (a forma no cabeçote). Devolve os
    /// floats necessários; só escreve se `capacity` couber.
    static constexpr u32 kMaskHeaderFloats = 12;
    u32 query_masks(u64 layerId, f32* out, u32 capacity) noexcept;
    bool pin_layer_masks(u64 layerId, bool pinned) noexcept;

    // --- Rig 2D (personagem desenhado; camada de imagem) — timeline/Rig.hpp ----
    /// Juntas no playhead: por junta kRigJointFloats floats (id, id do pai ou
    /// −1, x, y na COMPOSIÇÃO, 1 se o osso tem keyframe no playhead). `bind` =
    /// posições de montagem (senão, a pose). Devolve o nº de floats precisos
    /// (0 = não é imagem); com `capacity` menor não escreve nada.
    static constexpr u32 kRigJointFloats = 5;
    u32 query_rig(u64 layerId, bool bind, f32* out, u32 capacity) noexcept;
    /// Nova junta em (x, y) da composição ligada a `parentId` (−1 = raiz
    /// solta). Devolve o id da junta (−1 = falhou). Um passo de desfazer.
    i32 rig_add_joint(u64 layerId, i32 parentId, f32 compX, f32 compY) noexcept;
    /// 20/12/2026 (Ossos): o mesmo, sem passo novo com `continuing` (arrastar
    /// no vazio cria raiz e osso no MESMO desfazer).
    i32 rig_add_joint(u64 layerId, i32 parentId, f32 compX, f32 compY, bool continuing) noexcept;
    /// Move a junta na MONTAGEM. `continuing` = o mesmo arrasto (um desfazer).
    bool rig_move_joint(u64 layerId, u32 jointId, f32 compX, f32 compY, bool continuing) noexcept;
    /// 20/12/2026 (Ossos): mover a ponta na montagem GIRA e estica o osso em
    /// volta da junta pai; as descendentes vão junto (giram em volta do pai e
    /// andam com a ponta). Raiz = o esqueleto inteiro anda.
    bool rig_move_joint_tree(u64 layerId, u32 jointId, f32 compX, f32 compY, bool continuing) noexcept;
    /// Apaga a junta (e os keyframes do osso dela); os filhos passam ao pai dela.
    bool rig_remove_joint(u64 layerId, u32 jointId) noexcept;
    /// Tira o rig inteiro da camada (juntas e keyframes dos ossos).
    bool rig_clear(u64 layerId) noexcept;
    /// Esqueleto automático de personagem sobre a parte visível da imagem
    /// (quadril, coluna, pescoço, cabeça, braços; pernas quando o desenho é
    /// de corpo inteiro). Troca o rig que houver. Devolve quantas juntas.
    u32 rig_auto_humanoid(u64 layerId) noexcept;
    /// ANIMAR: leva a junta até (x, y) da composição e grava keyframe no
    /// playhead. A ponta usa IK de dois ou mais ossos conforme a cadeia;
    /// juntas com filhos ou um só osso acima giram por FK.
    bool rig_pose_joint(u64 layerId, u32 jointId, f32 compX, f32 compY, bool continuing) noexcept;
    // --- 20/12/2026: criador de OSSOS (camadas de imagem, forma, texto, grupo e nulo) ---
    /// Painel dos ossos. Cabeçalho kRigBonesHeader: [0] 1 = pronto, [1] nº de
    /// juntas, [2] raio de influência em uso (px da camada), [3] 1 = raio
    /// automático, [4] 1 = a camada deforma (imagem), [5] largura e [6] altura
    /// da camada (px). Por junta kRigBoneFloats: id, pai (−1 raiz), nível na
    /// árvore, ângulo no playhead (°), 1 = key de ângulo no playhead, 1 =
    /// ângulo animado, deslocamento x, y da raiz (px), 1 = key da raiz no
    /// playhead, 1 = raiz animada, nº de camadas presas a esta junta.
    static constexpr u32 kRigBonesHeader = 8;
    static constexpr u32 kRigBoneFloats = 11;
    u32 query_rig_bones(u64 layerId, f32* out, u32 capacity) noexcept;
    /// Nomes das juntas, na ordem de `query_rig_bones` (vazio = sem nome).
    std::vector<std::string> rig_joint_names(u64 layerId) noexcept;
    bool rig_rename_joint(u64 layerId, u32 jointId, const std::string& name) noexcept;
    /// Ângulo do osso (°). Trilha com chave = key no playhead; sem chave = o
    /// valor parado. `continuing` = a mesma régua (um desfazer).
    bool rig_set_joint_angle(u64 layerId, u32 jointId, f32 degrees, bool continuing) noexcept;
    /// Deslocamento da raiz (px da camada), mesma regra de key do ângulo.
    bool rig_set_root_move(u64 layerId, u32 jointId, f32 dx, f32 dy, bool continuing) noexcept;
    /// ◆: liga/desliga a key no playhead (ângulo; na raiz, x e y juntos). Tirar
    /// a última key guarda o valor como parado (nada pula). Um desfazer.
    bool rig_toggle_joint_key(u64 layerId, u32 jointId) noexcept;
    /// Raio de influência (px da camada; 0 = automático). `continuing` = régua.
    bool rig_set_influence(u64 layerId, f32 radius, bool continuing) noexcept;
    /// Camadas presas (Prender a um osso) à junta `jointId` da camada; -1 = a
    /// qualquer junta dela.
    std::vector<u64> rig_attached_layers(u64 layerId, i32 jointId) noexcept;
    /// Montagem aberta nesta camada: o preview a mostra sem deformação (0 = nenhuma).
    void set_rig_setup_layer(u64 layerId) noexcept;
    /// MALHA DE DEFORMAÇÃO no palco (EngineMeshWarp.cpp). Cabeçalho de
    /// `kMeshWarpHeaderFloats` {linhas, colunas, key no cabeçote, animada} e
    /// 10 floats por vértice NORMALIZADOS à caixa da camada (0..1): posição e
    /// as alças esquerda, direita, cima, baixo RELATIVAS — a UI leva à tela
    /// pelos cantos da camada. Devolve o nº de floats (0 = não é o efeito).
    static constexpr u32 kMeshWarpHeaderFloats = 4;
    u32 query_mesh_warp(u64 layerId, u32 effectId, f32* out, u32 capacity) noexcept;
    /// Leva o vértice (`handle` 0; as alças vão junto) ou uma alça (1 esq, 2 dir,
    /// 3 cima, 4 baixo) até (u, v) normalizado. Malha animada ou `autoKey` =
    /// key no cabeçote; senão a malha parada. `continuing` = o mesmo arrasto
    /// (um passo de desfazer por gesto).
    bool mesh_warp_drag(u64 layerId, u32 effectId, u32 vertex, u32 handle, f32 u, f32 v, bool autoKey,
                        bool continuing) noexcept;
    /// "Redefinir malha": a de fábrica, sem keys. Um passo de desfazer.
    bool mesh_warp_reset(u64 layerId, u32 effectId) noexcept;
    bool mesh_warp_toggle_key(u64 layerId, u32 effectId) noexcept;
    // --- Fantoche (aurea.distort.puppet; effects/Puppet.hpp) — EnginePuppet.cpp.
    // u, v = fração da caixa da camada (como a malha de deformação).
    /// Por pino ligado kPuppetPinFloats floats: índice, u, v (posição no
    /// playhead), 1 = keyframe neste instante. Devolve o necessário.
    static constexpr u32 kPuppetPinFloats = 4;
    u32 query_puppet(u64 layerId, u32 effectId, f32* out, u32 capacity) noexcept;
    /// Pino novo sob o toque (−1 = cheio/sem efeito). Um passo de desfazer.
    i32 puppet_add_pin(u64 layerId, u32 effectId, f32 u, f32 v) noexcept;
    /// Bind confident body landmarks to a fresh image Puppet effect and key a planted idle animation.
    /// Returns the number of pins, -1 for unavailable input, -2 if the effect already has pins.
    i32 puppet_auto_rig_image(u64 layerId, u32 effectId, const f32* pose, u32 count) noexcept;
    /// Build editable masked image layers and animate their independent meshes.
    i32 puppet_auto_rig_parts(u64 layerId, u32 effectId, const f32* pose, u32 count) noexcept;
    /// Arrasto do pino; `continuing` = mesmo gesto (sem passo novo).
    bool puppet_move_pin(u64 layerId, u32 effectId, u32 pin, f32 u, f32 v, bool autoKey, bool continuing) noexcept;
    bool puppet_remove_pin(u64 layerId, u32 effectId, u32 pin) noexcept;
    /// 0.4.5: gira os pinos de `mask` (bit i = pino i; o pivô fica) em volta
    /// do pino `pivot` pelo ângulo que o dedo varreu de (u0, v0) a (u1, v1)
    /// — em px da camada, sem achatar. Regra de key do arrasto; um passo de
    /// desfazer por gesto (`continuing`).
    bool puppet_rotate_pins(u64 layerId, u32 effectId, u32 pivot, u32 mask, f32 u0, f32 v0, f32 u1, f32 v1, bool autoKey,
                            bool continuing) noexcept;
    /// Malha deformada no playhead (o mesmo contorno e densidade do render):
    /// 6 floats por triângulo (u, v dos 3 vértices). Devolve o necessário.
    u32 query_puppet_mesh(u64 layerId, u32 effectId, f32* out, u32 capacity) noexcept;
    /// 1.1.6 — rig do Fantoche (tipos de pino, balanço, parâmetros).
    /// Cabeçalho: [0] 1 = rig disponível, [1] pinos ligados, [2] vagas de
    /// balanço, [3] vagas de parâmetro, [4] triângulos, [5] expansão, [6]
    /// rigidez. Depois, por pino ligado kPuppetRigPinFloats: índice, tipo,
    /// ângulo (°, com os parâmetros), quantidade, raio (fração da diagonal),
    /// cadeia (−1 = nenhuma), lugar na cadeia (+100 = key de ângulo aqui).
    /// Por vaga de balanço kPuppetRigChainFloats: ligada, nº de pinos,
    /// predefinição, 8 pinos (−1 vazio), rigidez, amortecimento, gravidade,
    /// vento, velocidade, força, onda, peso da ponta, aleatoriedade, semente,
    /// automático, travar raiz. Por vaga de parâmetro kPuppetRigParamFloats:
    /// usado, faixa (1 = −1..1), valor, key aqui, animado, nº de chaves de pose.
    static constexpr u32 kPuppetRigHeader = 8;
    static constexpr u32 kPuppetRigPinFloats = 7;
    static constexpr u32 kPuppetRigChainFloats = 23;
    static constexpr u32 kPuppetRigParamFloats = 6;
    u32 query_puppet_rig(u64 layerId, u32 effectId, f32* out, u32 capacity) noexcept;
    /// Operações de `puppet_rig_edit` (a = pino/cadeia/parâmetro; b e
    /// `values` conforme a operação). Devolve ≥ 0 (vaga criada, tipo, key
    /// ligada) ou −1 inválido, −2 sem vaga, −3 parâmetro no zero (a pose se
    /// grava num extremo).
    enum PuppetRigOp : u32 {
        kPuppetRigSetPinType = 0,     ///< a pino, values[0] tipo
        kPuppetRigSetPinAngle,        ///< a pino, values[0] graus; b ≥ 0 = pose do parâmetro b
        kPuppetRigSetPinShape,        ///< a pino, values[0] quantidade, values[1] raio (NaN = mantém)
        kPuppetRigAddChain,           ///< values = pinos da raiz à ponta (2..8)
        kPuppetRigDeleteChain,        ///< a cadeia
        kPuppetRigSetChainField,      ///< a cadeia, b campo (Puppet.hpp ChainField), values[0]
        kPuppetRigApplyPreset,        ///< a cadeia, b predefinição (1 leve, 2 médio, 3 pesado)
        kPuppetRigAddParam,           ///< b 1 = −1..1, 0 = 0..1
        kPuppetRigDeleteParam,        ///< a parâmetro
        kPuppetRigSetParamValue,      ///< a parâmetro, values[0] (regra de key do arrasto)
        kPuppetRigSetParamRange,      ///< a parâmetro, b 1 = −1..1
        kPuppetRigClearPose,          ///< a parâmetro
        kPuppetRigPoseMovePin,        ///< a parâmetro, b pino, values = u, v (posição que o pino terá no valor atual)
        kPuppetRigToggleParamKey,     ///< a parâmetro: liga/desliga a key no playhead
        kPuppetRigSetMesh,            ///< values = triângulos, expansão, rigidez (NaN = mantém)
    };
    i32 puppet_rig_edit(u64 layerId, u32 effectId, u32 op, i32 a, i32 b, const f32* values, u32 count, bool autoKey,
                        bool continuing) noexcept;
    std::vector<std::string> puppet_rig_names(u64 layerId, u32 effectId) noexcept;
    bool puppet_rig_rename(u64 layerId, u32 effectId, u32 param, const std::string& name) noexcept;
    /// Tamanho natural da camada (px) e contorno opaco dela agora — imagem
    /// (alfa) ou recorte do Rotobrush já calculado. Sob modelMutex_.
    void puppet_layer_size(const Layer& l, f32& w, f32& h) const noexcept;
    bool puppet_capture_outline(const Composition& comp, const Layer& l, FrameIndex local, f32* rows) noexcept;
    // --- Deformadores (aurea.rig.deformers; effects/Deformers.hpp) — EngineDeformers.cpp.
    // 1.2.0 (F9). u, v = fração da caixa da camada (como a Malha e o Fantoche).
    /// Layout de `query_deformers`: cabeçalho kDeformerHeader floats ([0] 1 =
    /// pronto, [1] nº de deformadores D, [2] vagas de parâmetro, [3] nº de
    /// pêndulos N). Depois, por vaga de parâmetro, kDeformerParamFloats: usada,
    /// mín, máx, padrão, valor guardado, valor efetivo (com o pêndulo), key no
    /// cabeçote, animado. Depois, por pêndulo, kDeformerPendulumFloats: ligado,
    /// entrada, saída, duração, reação, amortecimento. Depois, por deformador,
    /// kDeformerNodeFloats: pai, colunas, linhas, x0, y0, x1, y1, parâmetro A,
    /// parâmetro B, nº de keyforms K, visível, keyform no valor atual (−1 =
    /// nenhuma), profundidade, sai do repouso, 0, 0; em seguida os
    /// (colunas+1)(linhas+1) pontos (u, v) como aparecem (com os ancestrais) e
    /// os K pares (a, b) das keyforms.
    static constexpr u32 kDeformerHeader = 8;
    static constexpr u32 kDeformerParamFloats = 8;
    static constexpr u32 kDeformerPendulumFloats = 6;
    static constexpr u32 kDeformerNodeFloats = 16;
    u32 query_deformers(u64 layerId, u32 effectId, f32* out, u32 capacity) noexcept;
    /// Operações de `deformer_edit` (a = deformador/parâmetro/pêndulo; b e
    /// `values` como em cada uma). Devolve ≥ 0 (o índice criado, quando cria)
    /// ou −1 (pedido inválido), −2 (sem vaga).
    enum DeformerOp : u32 {
        kDeformerAdd = 0,          ///< b = pai (−1 raiz); values = colunas, linhas, x0, y0, x1, y1 (NaN = padrão)
        kDeformerDelete,           ///< a (os filhos sobem para o pai dele)
        kDeformerSetParent,        ///< a, b = pai (−1 raiz; ciclo recusado)
        kDeformerSetGrid,          ///< a, values = colunas, linhas (3..10; formas reamostradas)
        kDeformerSetBox,           ///< a, values = x0, y0, x1, y1 (caixa de repouso)
        kDeformerMovePoint,        ///< a, b ponto, values = u, v (onde o ponto aparece); keyform do valor atual (cria) ou base
        kDeformerMoveAll,          ///< a, values = du, dv (a grade inteira, na mesma keyform)
        kDeformerResetShape,       ///< a: a forma do valor atual volta ao repouso
        kDeformerLink,             ///< a, b parâmetro (−1 desliga), values[0] 0 = A, 1 = B (grade 2D)
        kDeformerAddKey,           ///< a: keyform no valor atual (2D completa a grade) → índice
        kDeformerDeleteKey,        ///< a, b keyform
        kDeformerSetVisible,       ///< a, values[0] (grade à mostra)
        kDeformerAddParam,         ///< values = mín, máx, padrão → vaga
        kDeformerDeleteParam,      ///< a
        kDeformerSetParamValue,    ///< a, values[0] (regra de key do arrasto)
        kDeformerSetParamRange,    ///< a, values = mín, máx, padrão
        kDeformerToggleParamKey,   ///< a: liga/desliga o keyframe no cabeçote
        kDeformerAddPendulum,      ///< values = entrada, saída (NaN = os dois primeiros parâmetros) → índice
        kDeformerDeletePendulum,   ///< a
        kDeformerSetPendulum,      ///< a, b campo (0 ligado, 1 entrada, 2 saída, 3 duração, 4 reação, 5 amortecimento), values[0]
        kDeformerTemplate,         ///< rig vazio → personagem de exemplo (Body → Head → Hair, Angle X, Hair Sway, Breath, pêndulo)
    };
    i32 deformer_edit(u64 layerId, u32 effectId, u32 op, i32 a, i32 b, const f32* values, u32 count, bool autoKey,
                      bool continuing) noexcept;
    /// Nomes: kind 0 = deformadores, 1 = parâmetros (vaga livre = "").
    std::vector<std::string> deformer_names(u64 layerId, u32 effectId, u32 kind) noexcept;
    bool deformer_rename(u64 layerId, u32 effectId, u32 kind, u32 index, const std::string& name) noexcept;
    // --- Rig 2D de rosto (aurea.rig.face; effects/FaceRig.hpp) — EngineFaceRig.cpp.
    // u, v = fração da caixa da camada (como o Fantoche).
    /// Alças na ordem de face_rig::Handle, (u, v) cada, e no fim o estado dos
    /// pontos (0 padrão, 1 só olhos, 2 olhos e boca, 3 ajustado à mão,
    /// kFaceRigSearching = ainda medindo o rosto num worker logo após pôr o efeito).
    static constexpr u32 kFaceRigHandles = 10;
    static constexpr f32 kFaceRigSearching = 9.0f;
    static constexpr u32 kFaceRigQueryFloats = kFaceRigHandles * 2 + 1;
    u32 query_face_rig(u64 layerId, u32 effectId, f32* out, u32 capacity) noexcept;
    /// Acha os pontos nos pixels da camada (sem IA): 2 olhos e boca, 1 só
    /// olhos, 0 proporções do rosto; −1 sem efeito/camada. Um passo de desfazer.
    i32 face_rig_auto_place(u64 layerId, u32 effectId) noexcept;
    /// Arrasto de uma alça; `continuing` = o mesmo gesto (um passo de desfazer).
    bool face_rig_move_handle(u64 layerId, u32 effectId, u32 handle, f32 u, f32 v, bool continuing) noexcept;
    /// Todas as alças de uma vez (kFaceRigHandles × (u, v)). Um passo de desfazer.
    bool face_rig_set_handles(u64 layerId, u32 effectId, const f32* uv, u32 count) noexcept;
    /// Pontos iniciais do efeito recém-posto. 18/12/2026 (vitals da 1.2.2): a rede
    /// de rosto leva segundos no celular fraco e rodava aqui, com o modelo travado —
    /// a UI esperava a trava e o Android dava ANR. Agora a medição vai para um
    /// worker (face_rig_seed_job) e grava os pontos sem passo novo de desfazer,
    /// só se ninguém mexeu neles nesse meio tempo.
    void face_rig_seed_locked(const Layer& l, EffectInstance& e, CompositionId comp, u64 layerId) noexcept;
    struct FaceRigSeedTask;
    static void face_rig_seed_job(void* task, JobContext& ctx);
    std::atomic<u32> faceRigSeedsPending_{0};
    /// Medições de rosto ainda rodando no worker (testes e diagnóstico).
    [[nodiscard]] u32 face_rig_seeds_pending() const noexcept { return faceRigSeedsPending_.load(std::memory_order_acquire); }
    /// Rig 2D v2 — "Separar em partes" (effects/FaceRigParts.hpp; EngineFaceRigParts.cpp):
    /// a imagem da camada vira a pré-composição "Rig — <camada>" com uma camada
    /// por parte (PNG em Documents/Media: salva e reabre com o projeto), ligadas
    /// ao nulo "Controle do rig" que leva os parâmetros (cópia do aurea.rig.face).
    /// A original fica oculta. Pesado (CPU): fora da thread de UI. Um passo de
    /// desfazer. Devolve a camada da pré-composição; `controllerOut` = o nulo.
    [[nodiscard]] Result<u64> face_rig_split_parts(u64 layerId, u32 effectId, u64* controllerOut = nullptr) noexcept;
    /// Andamento do "Separar em partes" em curso (0..1; 1 = parado).
    [[nodiscard]] f32 face_rig_split_progress() const noexcept;
    // --- Aurea Live2D (EngineCharacter.cpp) ---------------------------------------
    // `layerId` = a camada que a pessoa tocou: a imagem com o rig ou a
    // pré-composição "Rig — …"; o motor acha o Controle lá dentro.
    static constexpr u32 kCharacterHeader = 4, kCharacterParams = 63;
    static constexpr u32 kCharacterFloats = kCharacterHeader + 2 * kCharacterParams;
    /// [0] 0 sem rig, 1 imagem inteira, 2 em partes; [1] estado dos pontos;
    /// [2] quadros do vídeo copiado (0 = nenhum); [3] travado. Depois o valor de
    /// cada face_rig::Param no cabeçote (com kLimbsFound: os membros que a imagem
    /// tem) e, na mesma ordem, 0 sem keyframes,
    /// 1 com keyframes, 2 keyframe neste quadro.
    u32 query_character(u64 layerId, f32* out, u32 capacity) noexcept;
    /// Um toque: acha o rosto, separa em partes e deixa vivo (pisca, respira,
    /// balança). Pesado, fora da thread de UI; andamento em
    /// face_rig_split_progress. Um passo de desfazer. Devolve a camada "Rig — …".
    /// `alive` falso = nasce parado, sem piscar, respirar nem balançar: a pessoa anima.
    [[nodiscard]] Result<u64> character_create(u64 layerId, bool alive = true) noexcept;
    // "Corrigir partes" (effects/FaceRigPartEdit.hpp): uma sessão por vez. Pontos em
    // fração da imagem do personagem; `radius` em fração do lado maior; `role` =
    // face_rig::PartRole, 255 = tirar do personagem.
    static constexpr u32 kPartsInfo = 5;
    /// Lê as partes do personagem. Pesado, fora da thread de UI.
    [[nodiscard]] Status character_parts_open(u64 layerId) noexcept;
    /// [0] largura, [1] altura, [2] passos que dá para desfazer, [3] 1 = há mudança
    /// por aplicar, [4] máscara de bits das partes que existem. Falso = nada aberto.
    bool character_parts_info(u32* out) noexcept;
    /// `phase` 0 = encostou, 1 = continua, 2 = soltou. `snap` = respeita o traço.
    bool character_parts_stroke(f32 x0, f32 y0, f32 x1, f32 y1, f32 radius, u32 role, bool snap, u32 phase) noexcept;
    /// Um toque: a área da mesma cor passa para a parte.
    bool character_parts_fill(f32 x, f32 y, u32 role) noexcept;
    bool character_parts_undo() noexcept;
    /// Que parte está ali (255 = nenhuma).
    [[nodiscard]] u32 character_parts_role_at(f32 x, f32 y) noexcept;
    /// A imagem com a parte acesa e o resto apagado (RGBA8 de alfa reto).
    bool character_parts_view(u32 role, u32 width, u32 height, u8* rgba) noexcept;
    /// Refaz as partes tocadas no projeto. Pesado; um passo de desfazer. Devolve quantas.
    [[nodiscard]] Result<u32> character_parts_apply() noexcept;
    void character_parts_close() noexcept;
    /// Grava parâmetros (face_rig::Param). Com keyframes (ou `key`), no cabeçote.
    bool character_set(u64 layerId, const u32* params, const f32* values, u32 count, bool continuing, bool key) noexcept;
    // Quadradinhos do palco: cada um mexe numa parte e fica ligado a ela por uma
    // linha. O motor diz quais existem, onde cada parte está e o que o dedo faz.
    enum CharacterPad : u32 { kPadHead = 0, kPadEyes, kPadMouth, kPadHair, kPadBody, kPadArmLeft, kPadArmRight, kPadLegLeft, kPadLegRight, kPadCount };
    static constexpr u32 kPadHeader = 2, kPadStride = 8;
    static constexpr u32 kPadFloats = kPadHeader + kPadCount * kPadStride;
    /// [0] quantos; [1] 1 = algo ainda se mexe sozinho (releia no próximo quadro).
    /// Cada um: CharacterPad, u e v da parte como está na tela (fração da caixa da
    /// camada), lado (0 esquerda, 1 direita; a ordem é de cima para baixo), x e y
    /// do ponto (−1..1), keyframe (0, 1, 2) e 1 = só anda para os lados.
    u32 query_character_pads(u64 layerId, f32* out, u32 capacity) noexcept;
    /// `phase` 0 = primeiro movimento do gesto, 1 = continua, 2 = soltou. O cabelo
    /// sem keyframes volta sozinho quando solta, com a física, e não grava nada;
    /// o resto fica onde a pessoa deixou.
    bool character_pad_move(u64 layerId, u32 pad, f32 x, f32 y, u32 phase) noexcept;
    /// Expressão pronta 0..9: neutro, feliz, rindo, triste, bravo, surpreso,
    /// tímido, piscadinha, sono, convencido.
    bool character_expression(u64 layerId, u32 expression) noexcept;
    /// Movimento pronto 0..10 a partir do cabeçote: sim, não, falar, dançar,
    /// olhar em volta, rir, balançar, tremer, acenar, comemorar, andar.
    bool character_motion(u64 layerId, u32 motion, f32 seconds) noexcept;
    /// Pose pronta 0..5 dos braços e das pernas que a imagem tem: do desenho,
    /// braços abertos, para cima, acenando, na cintura, passo. Medida a partir
    /// dos ossos: a mesma pose em qualquer desenho.
    bool character_body_pose(u64 layerId, u32 pose) noexcept;
    /// AutoRig: copia o rosto de um vídeo (camada `videoLayerId`, ou o arquivo
    /// `videoPath` a partir do cabeçote) para keyframes. `options` = intensidade,
    /// suavidade, espelhar, cabeça, olhos, boca, sobrancelhas, corpo. Pesado.
    /// Devolve os quadros em que o rosto apareceu.
    [[nodiscard]] Result<u32> character_copy_video(u64 layerId, u64 videoLayerId, const std::string& videoPath,
                                                   const f32* options, u32 count) noexcept;
    /// Refaz os keyframes do último vídeo com outras opções (na hora).
    bool character_retune(u64 layerId, const f32* options, u32 count, bool continuing) noexcept;
    /// "Gravar pose": um keyframe de cada controle do rosto e do corpo no
    /// cabeçote; com a pose já gravada neste quadro, tira. 1 gravou, 2 tirou, 0 nada.
    u32 character_pose_key(u64 layerId) noexcept;
    bool character_clear_keys(u64 layerId) noexcept;
    [[nodiscard]] f32 character_progress() const noexcept;
    void character_cancel() noexcept;
    /// Rastreia a máscara no vídeo da camada do cabeçote em diante (NCC no
    /// centro e em 4 pontos por dentro dela) e grava um key de caminho por
    /// quadro. `mode` 0 = só posição; 1 = posição + escala + giro. Síncrono
    /// (decodifica): fora da thread de UI. Devolve os quadros rastreados.
    [[nodiscard]] Result<u32> track_mask(u64 layerId, u32 maskId, u32 mode) noexcept;
    /// Track matte: a camada aparece através da `matteLayerId` (MatteMode: 1
    /// alfa, 2 alfa invertido, 3 luma, 4 luma invertido; 0 ou matte 0 = tira).
    bool set_track_matte(u64 layerId, u64 matteLayerId, u32 mode) noexcept;
    bool query_track_matte(u64 layerId, u64& matte, u32& mode) noexcept;

    /// Eco (0 = desligado; atraso em quadros; queda 0..1) e RGB no tempo
    /// (atraso em quadros, 0 = desligado).
    bool set_echo(u64 layerId, u32 count, f32 delay, f32 decay) noexcept;
    bool set_rgb_time(u64 layerId, f32 delay) noexcept;
    /// {cópias, atraso, queda, atraso RGB}.
    bool query_echo(u64 layerId, f32* out4) noexcept;

    /// Partículas (GPU, analíticas). Presets: 0 faíscas, 1 neve, 2 poeira de luz.
    [[nodiscard]] Result<u64> add_particles(u32 preset) noexcept;
    /// 0.4.1 (mockup "interface 03", Elementos): camada de ajuste 3D "Aurora" com o efeito
    /// Aurora (Gerar) já aplicado, cobrindo o quadro todo. Um passo de desfazer.
    [[nodiscard]] Result<u64> add_aurora() noexcept;
    /// 0.4.1 (+ › 3D › Reflective Floor): camada de ajuste "Reflective Floor" no topo
    /// com o efeito do mesmo nome — o chão reflete tudo o que está abaixo dela.
    [[nodiscard]] Result<u64> add_reflective_floor() noexcept;
    /// Camada de ajuste [name] com UM efeito [effectKey] nos padrões; [threeD] liga o 3D.
    /// Um passo de desfazer.
    [[nodiscard]] Result<u64> add_effect_adjustment_layer(const char* name, const char* effectKey, bool threeD) noexcept;
    bool apply_particle_preset(u64 layerId, u32 preset) noexcept;
    /// 0 taxa, 1 vida, 2 velocidade, 3 espalhamento, 4 gravidade, 5 tamanho
    /// inicial, 6 tamanho final, 7 direção.
    bool set_particle_param(u64 layerId, u32 param, f32 value) noexcept;
    /// Os 8 parâmetros acima em `out`.
    /// Um valor por ParticleParam, na ordem do enum (`ParticleParam::Count` no total).
    bool query_particles(u64 layerId, f32* out) noexcept;
    /// 8.2 — o que vem de OUTRA camada/asset (cada troca = um passo de desfazer).
    /// Camada que emite (emissores Camada/Texto/Caminho/Malha); 0 = nenhuma.
    bool set_particle_source(u64 layerId, u64 sourceLayerId) noexcept;
    /// Imagem da partícula de textura: uma CAMADA de imagem (usa a imagem
    /// dela) ou um AssetId de imagem carregado; 0 = nenhuma.
    bool set_particle_texture(u64 layerId, u64 assetOrImageLayer) noexcept;
    /// Modelo da partícula de malha: camada de modelo 3D; 0 = nenhuma.
    bool set_particle_mesh(u64 layerId, u64 modelLayerId) noexcept;
    /// Curvas ao longo da vida, até 8 pontos (`count`; 0 = volta às pontas
    /// início/fim). kind 0 = cor (posição, r, g, b sRGB — 4 floats por ponto),
    /// 1 = tamanho (posição, multiplicador), 2 = opacidade (posição, 0..1).
    bool set_particle_life_curves(u64 layerId, u32 kind, const f32* values, u32 count) noexcept;
    /// {fonte, 1ª camada de imagem com a textura (ou 0), malha, asset da textura}.
    bool query_particle_links(u64 layerId, u64* out4) noexcept;
    /// Pontos da curva `kind` em `out` (4 ou 2 floats por ponto); devolve quantos.
    u32 query_particle_curve(u64 layerId, u32 kind, f32* out, u32 capacity) noexcept;

    /// Desfoque de movimento da camada (liga também o da composição).
    bool set_motion_blur(u64 layerId, bool on) noexcept;
    /// Camada de ajuste: os efeitos dela valem para tudo o que está abaixo.
    bool set_layer_adjustment(u64 layerId, bool on) noexcept;
    /// Guia: aparece no preview e nunca sai no export.
    bool set_layer_guide(u64 layerId, bool on) noexcept;
    /// Etiqueta de cor (0 = nenhuma, até kLayerLabelCount − 1).
    bool set_layer_label(u64 layerId, u32 label) noexcept;
    /// Máscara de recorte ("Criar/Liberar máscara de recorte"): a camada só
    /// aparece onde a camada de baixo (ordem de desenho) tem alfa. Criar exige
    /// camada visual com base visual abaixo (`can_create_clip`); liberar solta
    /// também a cadeia recortada logo acima. Um passo de desfazer.
    bool set_layer_clip_to_below(u64 layerId, bool on) noexcept;
    /// AE compositing (EngineAeCompositing.cpp). Preservar transparência (o T
    /// do AE): a camada só pinta onde a pilha abaixo tem alfa e mantém o alfa
    /// dela (Layer::preserveTransparency; bit kLayerRowFlagPreserveTransparency).
    bool set_layer_preserve_transparency(u64 layerId, bool on) noexcept;
    /// Tímida (Layer::shy; bit kLayerRowFlagShy) e "Ocultar camadas tímidas" da
    /// composição atual: a timeline filtra, o quadro não muda.
    bool set_layer_shy(u64 layerId, bool on) noexcept;
    bool set_hide_shy(bool on) noexcept;
    [[nodiscard]] bool hide_shy() noexcept;
    /// AE layers (EngineAeLayers.cpp). QUALIDADE da camada (o Quality switch do
    /// AE): 0 Melhor, 1 Rascunho, 2 Arame — só a prévia muda, o export sai em
    /// Melhor. `sampling`: 0 bilinear, 1 bicúbica (vale em Melhor). Os bits
    /// voltam em LayerRow/LayerInfo (`kLayerRowQualityShift`, `kLayerRowFlagBicubic`).
    bool set_layer_quality(u64 layerId, u32 quality, u32 sampling) noexcept;
    /// Clipe de animação do modelo 3D (Model3DData::animationClip): −1 = pose
    /// parada; senão o índice em `model_animation_clips`. Um passo de desfazer.
    bool set_model_animation_clip(u64 layerId, i32 clip) noexcept;
    [[nodiscard]] i32 model_animation_clip(u64 layerId) noexcept;
    /// Nomes dos clipes do arquivo do modelo (vazio = sem animação ou modelo
    /// ainda não carregado). Nome vazio no arquivo volta vazio (a UI numera).
    [[nodiscard]] std::vector<std::string> model_animation_clips(u64 layerId) noexcept;
    /// PAINEL 3D › ANIMAÇÃO do modelo importado (v75; EngineModelPanel.cpp).
    /// `param`: 0 EVOLUÇÃO (0..1 do clipe; negativo = volta a tocar sozinho e
    /// apaga os keyframes dela) — com keyframe na trilha
    /// TrackProperty::ModelAnimProgress, o valor vira (ou troca) o keyframe no
    /// cabeçote; sem, é o valor parado (a pose fica naquele ponto do clipe);
    /// 1 REPETIR (0/1); 2 VELOCIDADE (Model3DData::timeScale, 0,05..16; com
    /// keyframe na trilha TrackProperty::ModelAnimSpeed, vira o keyframe no
    /// cabeçote); v76: 3 COMEÇAR EM (0..1 do clipe), 4 DE TRÁS PARA FRENTE
    /// (0/1), 5 IDA E VOLTA (0/1) — os três só valem tocando sozinho.
    /// Um passo de desfazer (dentro de um gesto aberto, o do gesto).
    bool set_model_animation_param(u64 layerId, u32 param, f32 value) noexcept;
    /// ◆ de um parâmetro da Animação no cabeçote (v76): 0 Evolução (o mesmo
    /// de toggle_model_animation_key), 2 Velocidade (o keyframe novo leva a
    /// velocidade do instante; tirar o último deixa a velocidade parada nele).
    /// Um passo de desfazer; os outros parâmetros não têm keyframe.
    bool toggle_model_animation_param_key(u64 layerId, u32 param) noexcept;
    /// Liga/desliga o keyframe da Evolução no cabeçote (o valor do keyframe
    /// novo = a evolução que a prévia mostra ali). Um passo de desfazer.
    bool toggle_model_animation_key(u64 layerId) noexcept;
    /// Estado da Animação no cabeçote (kModelAnimationValues valores): [0] clipe
    /// (−1 parado), [1] duração do clipe (s), [2] evolução parada (−1 =
    /// sozinho), [3] evolução no cabeçote (0..1, a que a prévia mostra), [4]
    /// repetir, [5] velocidade, [6] trilha com keyframe, [7] keyframe no
    /// cabeçote. Falso = não é modelo 3D. Com capacidade ≥
    /// kModelAnimationValuesV76 vêm também: [8] começar em (0..1), [9] de trás
    /// para frente, [10] ida e volta, [11] velocidade com keyframe, [12]
    /// keyframe de velocidade no cabeçote, [13] velocidade no cabeçote.
    static constexpr u32 kModelAnimationValues = 8;
    static constexpr u32 kModelAnimationValuesV76 = 14;
    bool query_model_animation(u64 layerId, f32* out, u32 capacity) noexcept;
    /// POSIÇÃO DO MODELO (v76; painel 3D): 0 ASSENTAR NO CHÃO (a base da caixa
    /// do modelo no chão dos outros modelos 3D da composição; sem outro, a 90 %
    /// da altura da composição), 1 CENTRALIZAR (o centro da caixa no centro da
    /// composição, profundidade 0), 2 AJUSTAR À TELA (a escala do arquivo faz
    /// a caixa ocupar 80 % do quadro, e centraliza). Posição com keyframe anda
    /// inteira (todos os keyframes juntos). Um passo de desfazer.
    bool place_model_layer(u64 layerId, u32 mode) noexcept;
    /// Clears position animation and places the layer's anchor at the composition center.
    bool reset_layer_position(u64 layerId) noexcept;

    /// PAINEL 3D › MATERIAL do objeto 3D (EngineModelPanel.cpp): um
    /// visual para o modelo INTEIRO sobre o caminho de ajuste de material
    /// (MaterialOverride: cor, opacidade, metal, rugosidade). 0 Original (os
    /// materiais do arquivo: tira os ajustes), 1 Plástico, 2 Fosco, 3 Metal,
    /// 4 Cromo, 5 Ouro, 6 Vidro, 7 Neon. 8..17: metais físicos da biblioteca.
    /// Valor com keyframe vira o keyframe no cabeçote (a regra dos
    /// deslizantes); as texturas trocadas ficam. Um passo de desfazer.
    /// 18..37: a biblioteca de materiais prontos (scene3d::kMaterialLibrary).
    static constexpr u32 kModelMaterialPresets = 38;
    /// `material` = só aquela parte do modelo (kAllMaterials = o modelo inteiro).
    bool apply_model_material_preset(u64 layerId, u32 preset, u32 material = 0xFFFFFFFFu) noexcept;
    /// O visual que o modelo mostra agora (todos os materiais batem com ele),
    /// ou −1 (ajustado à mão / não é objeto 3D).
    [[nodiscard]] i32 model_material_preset(u64 layerId, u32 material = 0xFFFFFFFFu) noexcept;
    /// A bola do visual `preset` NESTE modelo (o 1º material, com a textura
    /// dele). Como material_preview: pode ser chamada fora da thread principal.
    bool model_material_preset_preview(u64 layerId, u32 preset, u32 size, std::vector<u8>& outRgba) noexcept;
    /// Material "todos" de set_material_param e toggle_material_keys.
    static constexpr u32 kAllMaterials = 0xFFFFFFFFu;
    /// Liga/desliga, num passo de desfazer, os keyframes no cabeçote dos
    /// parâmetros `paramMask` (bits 0..5 = R, G, B, opacidade, metal,
    /// rugosidade; v76: 6..8 cor da emissão, 9 força da emissão) do material
    /// `material` (ou kAllMaterials). Algum keyframe ali → tira todos;
    /// nenhum → põe com os valores do instante.
    bool toggle_material_keys(u64 layerId, u32 material, u32 paramMask) noexcept;
    /// EMISSÃO do material no cabeçote (v76): {R, G, B lineares, força}
    /// (arquivo → ajuste → keyframe). kAllMaterials = o 1º material.
    bool query_material_emission(u64 layerId, u32 material, f32* out, u32 capacity) noexcept;
    /// MATERIAL AVANÇADO no cabeçote: os 20 canais de scene3d::MaterialLobe
    /// (parâmetros 10..29 de set_material_param) e, em seguida, o estado do ◆ de
    /// cada um (0 sem keyframe, 1 animado, 2 keyframe aqui); por fim o desenho
    /// procedural em uso (scene3d::SurfacePattern; 0 = nenhum).
    static constexpr u32 kMaterialLobeValues = 41;
    bool query_material_lobes(u64 layerId, u32 material, f32* out, u32 capacity) noexcept;

    /// Guias da prévia (o Grid/Safe/Rulers do visor do AE), só na tela: bit 0
    /// grade, bit 1 margens de ação/título, bit 2 réguas, bits 3-4 a área livre
    /// das redes (1 TikTok, 2 Reels, 3 Shorts). `gridSpacing` em px
    /// da composição (≤ 0 = 100). Não é gravado no projeto.
    void set_preview_guides(u32 flags, f32 gridSpacing, u32 gridRgb = 0xFFFFFF, u32 gridBlend = 0) noexcept;
    [[nodiscard]] u32 preview_guides() noexcept;
    /// Solo: com alguma camada em solo, o preview (e o áudio) só tocam as em solo.
    bool set_layer_solo(u64 layerId, bool on) noexcept;
    /// Faixas de som em solo (Aurea PC): só estas camadas soam; a imagem não muda e nada vai para o arquivo.
    /// Passo único de desfazer para o que termina depois (importar e pôr na faixa):
    /// `mark` < 0 devolve a marca de agora; a marca junta tudo desde ela.
    i64 merge_undo(i64 mark) noexcept;
    bool set_sound_solo(const u64* layers, u32 count) noexcept;
    /// Camadas da composição atual cujo nome ou texto contém `query` (sem
    /// diferença de maiúsculas nem de acento: "titulo" acha "TÍTULO"). Da
    /// frente para o fundo, como a timeline mostra. Consulta vazia = nenhuma.
    [[nodiscard]] std::vector<u64> search_layers(const std::string& query) noexcept;
    /// Vídeo em câmera lenta/velocidade quebrada: 0 repete o quadro, 1 mistura
    /// os dois quadros vizinhos da fonte, 2 movimento de pixels (optical flow).
    bool set_frame_blend(u64 layerId, u32 mode) noexcept;
    /// Desfoque pelo movimento do vídeo (optical flow): 0 desliga; 1 = o
    /// obturador da composição (até 2).
    bool set_vector_blur(u64 layerId, f32 amount) noexcept;
    /// Acertos/erros do cache do optical flow do renderer.
    void flow_cache_stats(u32& hits, u32& misses) const noexcept { renderer_.flow_cache_stats(hits, misses); }
    void set_flow_cache_enabled(bool on) noexcept { renderer_.set_flow_cache_enabled(on); }
    /// Coberturas de máscara reaproveitadas/rasterizadas pelo renderer.
    void mask_cache_stats(u32& hits, u32& misses) const noexcept { renderer_.mask_cache_stats(hits, misses); }
    /// Obturador da composição em graus (0–720; 180 = padrão de cinema).
    bool set_shutter_angle(f32 degrees) noexcept;
    /// Chave geral da composição (as camadas com desfoque só borram com ela).
    bool set_composition_motion_blur(bool on) noexcept;
    /// {ligado, obturador em graus} da composição atual.
    bool query_motion_blur(bool& on, f32& shutter) noexcept;
    bool query_motion_blur_settings(MotionBlurSettings& out) noexcept;
    /// One undoable composition edit. Rejects nonfinite values and invalid sample counts.
    bool set_motion_blur_settings(bool enabled, f32 angle, f32 phase,
                                  u32 samples, u32 adaptiveLimit) noexcept;
    /// 0.3.2: motion blur 3D da composição — true = rápido (vetores de
    /// movimento, uma cena por quadro), false = alta qualidade (amostras).
    /// Grupo que os vetores não representam fica nas amostras. Desfazível.
    bool set_motion_blur_vector(bool on) noexcept;

    // --- Rastreio de câmera 3D -----------------------------------------------------
    /// Estado da análise: 0 parado, 1 analisando, 2 pronto, 3 falhou, 4 cancelado.
    struct CameraTrackStatus {
        u32 state = 0;
        f32 progress = 0.0f;
        u32 frames = 0, framesSolved = 0, tracks = 0, inliers = 0;
        f32 rmsError = 0.0f, confidence = 0.0f, fovDeg = 0.0f;
        bool rotationOnly = false;
        bool cached = false;              ///< resultado veio do cache (vídeo e ajustes iguais)
        std::string message;
        // Tipo de tomada, método e lente que o solve USOU (tracking::CameraSolution).
        u32 shotType = 0;                 ///< 0 FOV fixa, 1 zoom variável, 2 FOV informada
        u32 method = 1;                   ///< 1 típico, 2 tripé, 3 cena quase plana
        f32 fovStartDeg = 0.0f, fovEndDeg = 0.0f;   ///< zoom variável: FOV do 1º e do último quadro
        f32 fovMinDeg = 0.0f, fovMaxDeg = 0.0f;     ///< e a faixa no trecho
        f32 k1 = 0.0f, k2 = 0.0f;         ///< distorção radial (meia altura = 1)
        bool lensSolved = false, k2Solved = false;
        f32 averageErrorPx = 0.0f;        ///< "Average Error" do AE: px da FONTE
    };
    /// Analisa o vídeo da camada em segundo plano (0 rápido, 1 equilibrado,
    /// 2 alta qualidade). Uma análise por vez; a UI continua navegando.
    /// Camada acima de tracking::kMaxCameraTrackFrames: devolve true com o
    /// estado 3 e a mensagem do porquê (dividir o clipe).
    /// `motion` = método (0 automático, 1 típico, 2 tripé, 3 cena quase plana);
    /// `shotType` = 0 FOV fixa, 1 zoom variável, 2 FOV informada (exige
    /// `knownFov` > 0); `lens` = 1 estima a distorção radial (k1; k2 se estável).
    bool start_camera_track(u64 layerId, u32 mode, u32 motion = 0, f32 knownFov = 0, u32 shotType = 0,
                            u32 lens = 0) noexcept;
    /// Remove selected feature tracks and re-solve the saved observations.
    /// No decode, no UI blocking; previous camera/objects stay until applied.
    bool refine_camera_track(bool removeSelected = true, u32 motion = 0, f32 knownFov = 0, u32 shotType = 0,
                             u32 lens = 0) noexcept;
    /// Por quadro analisado: {FOV vertical em graus, erro médio em px da fonte
    /// (−1 = sem pose)}. Devolve quantos quadros escreveu (até `capacity`).
    u32 camera_track_frame_info(f32* out2, u32 capacity) noexcept;
    /// Põe o efeito "Distorção da lente" (aurea.distort.lens_distortion_match)
    /// com o k1/k2 resolvidos na camada `layerId`: `redistort` = false remove a
    /// distorção (no vídeo), true aplica (na CG). Um passo de desfazer; devolve
    /// o id do efeito. Falha sem solve com lente.
    [[nodiscard]] Result<u32> add_camera_track_lens_effect(u64 layerId, bool redistort) noexcept;
    /// 0 selected origin, 1 selected ground/origin, 2 distance between two
    /// selected points in scene units. Rebase camera and anchors together.
    bool calibrate_camera_scene(u32 operation, f32 distance = 100) noexcept;
    /// 32-point target ring on the selected 3D surface, composition pixels.
    u32 camera_track_target(i64 frame, f32* xy, u32 capacity) noexcept;
    /// Place an already-imported GLB/3D object at the selected tracked surface.
    bool place_model_on_track(u64 layer) noexcept;
    /// Point / 2 Point / Planar / Corner Pin / Stabilizer. Seeds are source
    /// pixels (zero seeds auto-detects for Point / 2 Point). Analysis starts
    /// at the playhead (stabilizer uses the full clip),
    /// up to tracking::kMaxMotionTrackFrames. A cancelled job still exiting
    /// does not block a new start. Frames without a measurement stay invalid
    /// (counted in `lost`) and never block applying.
    bool start_motion_track(u64 layerId, u32 tool, u32 model, bool backward,
                            const f32* pointsXY, u32 count, f32 featureRadius = 12, f32 searchRadius = 48,
                            f32 minimumConfidence = .65f, bool validateBack = false,
                            i64 repairFirst = -1, i64 repairLast = -1) noexcept;
    bool finish_motion_repair(bool accept) noexcept;
    bool restore_motion_track(u64 layerId) noexcept;
    void cancel_motion_track() noexcept;
    bool pause_motion_track(bool paused) noexcept;
    struct MotionTrackStatus {
        u32 state = 0, tool = 0, frames = 0, validFrames = 0, lost = 0, reacquired = 0;
        f32 progress = 0, confidence = 0, errorPx = 0, cropPercent = 0;
        u64 memoryBytes = 0;
        bool paused = false;
        std::string message;
    };
    [[nodiscard]] MotionTrackStatus motion_track_status() noexcept;
    /// Identity of the active/cached analysis in this project/composition.
    // Source LayerId, rather than the media asset ID; zero outside its context.
    [[nodiscard]] u64 motion_track_source() noexcept;
    /// x,y,confidence in composition pixels. Global stabilization returns one camera reference.
    u32 motion_track_features(i64 frame, f32* out3, u32 capacity) noexcept;
    /// Recent track measurements {point id, x, y, confidence}; confidence
    /// zero is a gap. Coordinates are evaluated in composition space.
    [[nodiscard]] std::vector<f32> motion_track_trail(u64 source, i64 frame) noexcept;
    /// {first timeline frame, last timeline frame, confidence buckets}.
    /// An invalid observation marks its bucket as -1 even if others succeeded.
    [[nodiscard]] std::vector<f32> motion_track_review(u64 source, u32 buckets) noexcept;
    /// Measurements in chronological timeline order. Lost sample coordinates
    /// are blank. Times are composition frames and source microseconds.
    [[nodiscard]] std::string motion_track_csv(u64 source) noexcept;
    /// Pose detector rows {source seconds, reserved, 33*(u,v,z,confidence)}.
    /// Creates editable 2D null tracks, accounting for trim and speed.
    [[nodiscard]] u32 apply_landmark_tracks(u64 source, const f32* rows, u32 frames, bool face) noexcept;
    /// Apply: 0 new Null, 1 target transform, 2 target Corner Pin,
    /// 3 stabilize source (Stabilizer = global motion; Point / 2 Point = the
    /// tracked detail stays still), 4 new Shape, 5 new Text, 6 tracked mask
    /// on the source video. One undo
    /// operation. Lost frames get no keyframe (interpolated by the curve).
    [[nodiscard]] Result<u64> apply_motion_track(u64 target, u32 apply, bool lock = false,
        f32 smoothSeconds = .5f, f32 maxScale = 1.15f, u32 crop = 1) noexcept;
    /// Load an existing analysis without starting decoding/analysis.
    bool restore_camera_track(u64 layerId) noexcept;
    /// Interrompe a análise (libera os quadros; o projeto não muda).
    void cancel_camera_track() noexcept;
    [[nodiscard]] CameraTrackStatus camera_track_status() noexcept;
    /// Cria a câmera rastreada (keyframes por quadro, FOV resolvida) e um Nulo
    /// 3D no chão da cena (plano dominante) ou no centro dos pontos. Devolve a
    /// câmera. A câmera antiga ativa é desativada (desfazível).
    // object: 0 camera only, 1 null, 2 shape, 3 text, 4 solid.
    [[nodiscard]] Result<u64> apply_camera_track(i64 selectionFrame = -1, Vec4 selectionRect = {}, u32 object = 1) noexcept;
    /// Stable feature ids (independent of playhead and missing observations).
    u32 select_camera_track_points(const u32* ids, u32 count, u32 operation = 0) noexcept;
    /// Select visible solved tracks enclosed by an implicitly closed freehand path in composition pixels.
    u32 select_camera_track_polygon(i64 frame, const f32* pointsXY, u32 vertexCount,
                                  u32 operation, bool onlyGood) noexcept;
    /// x,y,confidence,trackId,selected,reprojectionError; solved points use the
    /// actual 3D projection, rejected tracks remain at their 2D observations.
    u32 camera_track_features_detail(i64 frame, f32* out6, u32 maxPoints) noexcept;
    /// Pontos 3D reconstruídos, no mundo da composição (depois de aplicar).
    [[nodiscard]] std::vector<Vec3> camera_track_points() noexcept;
    /// Preview-only rows {kind, id, x, y, z, value}. Kind 0 = solved point
    /// (id is track id, value selected), 1 = path (id is frame, value error),
    /// 2 = current camera frustum, 3 = estimated ground grid, 4 = XYZ axes.
    [[nodiscard]] std::vector<f32> camera_track_reconstruction(u64 source, i64 frame) noexcept;
    /// Pontos seguidos no quadro `frame` da composição, em px da composição
    /// sobre o vídeo analisado: (x, y, estado) — estado 1 = entrou no solve,
    /// 0 = rejeitado. Como os pontos coloridos do AE. Devolve quantos.
    u32 camera_track_features(i64 frame, f32* out3, u32 maxPoints) noexcept;

    // --- Gizmo 3D ----------------------------------------------------------------
    /// Setas do gizmo da camada (só camadas que vivem no espaço 3D): origem e
    /// pontas dos eixos X, Y, Z do MUNDO (comprimento `length` no mundo),
    /// projetadas em px da composição: {ox, oy, xx, xy, yx, yy, zx, zy}.
    bool query_gizmo(u64 layerId, f32 length, f32* out8, bool localSpace = false) noexcept;
    /// Position, screen-to-parent pan basis, rotation and rotation gain (13 floats).
    bool query_preview_gesture_basis(u64 layerId, f32* out13) noexcept;
    /// Projected 3D pivot XY, then position and anchor XYZ deltas per screen X/Y pixel.
    static constexpr u32 kPivotDragFloats = 14;
    bool query_pivot_drag_basis(u64 layerId, f32 out[kPivotDragFloats]) noexcept;
    /// Posição LOCAL (espaço do pai) que leva a camada `amount` unidades do
    /// mundo ao longo do eixo `axis` (0 X, 1 Y, 2 Z) a partir de onde está.
    /// axis 0..2 uses world XYZ; 3..5 uses evaluated local XYZ. Output is parent-local position.
    bool gizmo_move_local(u64 layerId, u32 axis, f32 amount, f32* outXYZ) noexcept;
    /// Trackball do gizmo de girar (core/Trackball.hpp): origem em px da
    /// composição (2), eixos locais na vista A (9), frame pai→vista F (9) e a
    /// Rotação XYZ avaliada no cabeçote (3) — trackball::kQueryFloats floats.
    bool query_trackball(u64 layerId, f32* out23) noexcept;

    // --- Ambiente 3D (HDRI) ------------------------------------------------------
    /// HDRI Radiance (.hdr) do arquivo local: ilumina e reflete nos modelos 3D
    /// da composição atual. Devolve o asset.
    [[nodiscard]] Result<u64> import_hdri(const char* path, u64 objectLayer = 0, bool showAsBackground = false) noexcept;
    /// Volta ao estúdio neutro.
    bool clear_hdri() noexcept;
    /// Intensidade (≥ 0) e giro (graus) do ambiente.
    bool set_environment_background(bool visible) noexcept;
    bool environment_background() noexcept;
    bool set_environment_background_range(i64 start, i64 end) noexcept;
    i64 environment_background_start() noexcept;
    i64 environment_background_end() noexcept;
    bool set_environment_params(f32 intensity, f32 rotationDeg) noexcept;
    /// {tem HDRI (0/1), intensidade, giro}.
    bool query_environment(f32* out3) noexcept;
    /// v32: ambiente de estúdio PROCEDURAL (StudioEnvironment.hpp): 1 estúdio
    /// escuro (faixas de softbox, chão preto), 2 estúdio de produto (ciclorama
    /// cinza), 3 céu com sol. Vale para a composição inteira (`objectLayer` 0,
    /// quando ela não tem HDRI importado — o HDRI importado sai) ou para UM
    /// objeto 3D. 0 = volta ao estúdio neutro / ao ambiente do projeto.
    /// Entra no desfazer e no arquivo. Devolve a chave do ambiente.
    [[nodiscard]] Result<u64> set_studio_environment(u32 preset, u64 objectLayer = 0) noexcept;
    /// Preset de estúdio da composição atual (0 = nenhum).
    [[nodiscard]] u32 studio_environment() noexcept;
    /// v32: chão do grupo 3D. `mode` 0 sem chão, 1 chão visível, 2 só sombra e
    /// reflexo (shadow catcher, compõe sobre o 2D). Cor linear; rugosidade e
    /// refletividade 0..1 (0 = sem reflexo planar); força da sombra de contato
    /// 0..1; `fade` = raio do desbotamento em raios dos modelos (1..100).
    bool set_scene_floor(u32 mode, f32 r, f32 g, f32 b, f32 roughness, f32 reflectivity,
                         f32 contactShadow = 0.8f, f32 fade = 6.0f) noexcept;
    /// {modo, r, g, b, rugosidade, refletividade, sombra de contato, fade}.
    bool query_scene_floor(f32* out8) noexcept;
    /// 0.5.2 chão molhado: `wetness` 0..1 (quanto vira poça; 0 = seco) e o
    /// tamanho típico das poças em px do mundo (20..4000). Na poça o chão fica
    /// espelhado e escuro (as luzes aparecem refletidas); fora, só úmido. Um desfazer.
    bool set_scene_floor_wetness(f32 wetness, f32 puddleSize) noexcept;
    /// {molhado 0..1, tamanho das poças}.
    bool query_scene_floor_wetness(f32* out2) noexcept;
    /// 0.4.1 "Reflective Floor": o chão visível pronto para espelhar a cena — quase
    /// preto, polido (rugosidade 0,06), refletividade 0,9 e desbotamento longo.
    /// O reflexo mostra modelos, transparentes e camadas 2D no espaço 3D. Um desfazer.
    bool apply_reflective_floor() noexcept { return set_scene_floor(1u, 0.012f, 0.012f, 0.014f, 0.06f, 0.9f, 0.8f, 24.0f); }
    /// O chão atual é o do "Reflective Floor" (visível e refletividade ≥ 0,85).
    [[nodiscard]] static bool is_reflective_floor(const f32* floor8) noexcept {
        return floor8 && floor8[0] > 0.5f && floor8[0] < 1.5f && floor8[5] >= 0.85f;
    }
    /// Os chips do chão (0 sem chão, 1 visível, 2 só sombra): troca só o modo e
    /// mantém a aparência — exceto saindo do "Reflective Floor" (quase preto e
    /// espelhado, em qualquer modo): aí volta ao chão padrão (FloorSettings), onde
    /// a sombra das luzes aparece. Antes (0.4.2) "Visível" mantinha o chão preto
    /// de refletividade 0,9: o chip nunca acendia e a sombra não se via. Um desfazer.
    bool set_scene_floor_mode(u32 mode) noexcept {
        f32 f[8]{};
        if (!query_scene_floor(f)) return false;
        mode = mode > 2u ? 2u : mode;
        const bool reflectiveLook = f[5] >= 0.85f && f[1] < 0.05f && f[2] < 0.05f && f[3] < 0.05f;
        if (reflectiveLook) {
            const FloorSettings d;
            return set_scene_floor(mode, d.color.r, d.color.g, d.color.b, d.roughness, d.reflectivity, d.contactShadow, d.fade);
        }
        return set_scene_floor(mode, f[1], f[2], f[3], f[4], f[5] > 0 ? f[5] : .5f, f[6], f[7]);
    }

    // --- Painel Ambiente 3D (EngineSceneMood.cpp, scene3d/SceneMood.hpp) ------------
    /// Ambiente pronto (0..kSceneMoodCount-1): luz, chão, névoa, brilho e cor num
    /// toque só. Tira o HDRI da cena; não mexe no "mostrar no fundo". Um desfazer.
    bool apply_scene3d_mood(u32 index) noexcept;
    /// O pronto que a cena ainda segue (ajustar réguas não o apaga); -1 = nenhum.
    i32  scene3d_mood() noexcept;
    /// Tipo de chão: 0 sem chão, 1 só sombra, 2 fosco, 3 espelho, 4 molhado. A cor
    /// escolhida fica (menos no espelho, que é quase preto). Um desfazer.
    bool set_scene_floor_look(u32 look) noexcept;
    u32  scene_floor_look() noexcept;
    /// O cartão de uma opção do painel (kind: 0 pronto, 1 luz, 2 chão), RGBA8.
    /// Calculado na CPU em dezenas de ms: chamar fora da thread da tela.
    bool scene_card_preview(u32 kind, u32 index, u32 width, u32 height, std::vector<u8>& outRgba) noexcept;

    // --- Qualidade e pós do 3D (composição atual) ---------------------------------
    /// Nível de qualidade do 3D: 0 AUTO (segue o preview adaptativo), 1 BAIXO
    /// (1 amostra + FXAA), 2 MÉDIO (MSAA 2×), 3 ALTO (MSAA 4×), 4 ULTRA (4×,
    /// 8× no export, bloom na resolução inteira). O export nunca fica abaixo
    /// do ALTO. Entra no desfazer e no arquivo do projeto.
    bool set_scene3d_quality(u32 tier) noexcept;
    [[nodiscard]] u32 scene3d_quality() noexcept;
    /// Tone map do grupo 3D (0 PBR Neutral, 1 AgX fílmico) e exposição do
    /// grupo (multiplicador linear, 0,01..64; 1 = neutro).
    bool set_scene3d_tonemap(u32 op, f32 exposure) noexcept;
    /// Bloom HDR do 3D: liga, força (0..4; 0,6 = sutil) e limiar (0 = sem
    /// limiar, espalhamento conservador).
    bool set_scene3d_bloom(bool on, f32 intensity, f32 threshold) noexcept;
    /// {qualidade, operador, exposição, bloom (0/1), força, limiar}.
    bool query_scene3d_post(f32* out6) noexcept;
    /// 0.4.6: neblina volumétrica com raios de luz do grupo 3D. Densidade por
    /// px do mundo (0..0,05), força dos raios do sol (0..8), cor linear (a luz
    /// ambiente que a neblina espalha). Um passo de desfazer.
    bool set_scene3d_fog(bool on, f32 density, f32 rays, f32 r, f32 g, f32 b) noexcept;
    /// Oclusão ambiente do grupo 3D: chave, força (0..3) e raio (fração da altura, 0,02..0,2).
    bool set_scene3d_ao(bool on, f32 strength, f32 radius) noexcept;
    bool query_scene3d_ao(f32* out3) noexcept;
    /// {ligada (0/1), densidade, raios, r, g, b}.
    bool query_scene3d_fog(f32* out6) noexcept;
    /// 1.2.0 (relatório #22): um componente do ambiente por vez, sem passar por preset.
    /// 0..2 cor do chão (RGB linear 0..1), 3 rugosidade do chão, 4 refletividade,
    /// 5 sombra de contato (0..1), 6 desbotamento (1..100 raios), 7..9 cor da neblina
    /// (RGB linear 0..4). Mantém o resto do chão e da neblina; um passo de desfazer
    /// (o gesto da interface junta os três canais de uma cor).
    bool set_scene_environment_component(u32 parameter, f32 value) noexcept;
    /// VFX 3D: 0 sombra de contato, 1 modo neblina baixa, 2 altura de queda
    /// da neblina (m), 3 altura da base acima do centro da composição (m).
    bool set_scene3d_vfx_setting(u32 parameter, f32 value) noexcept;
    bool query_scene3d_vfx(f32* out4) noexcept;
    /// 1.2.0 F2: traçado de raios (beta) do grupo 3D — modo 0 desligado (padrão:
    /// o renderizador de sempre), 1 Médio, 2 Alto — e a força da luz que rebate
    /// (0..2). Regra no motor: valores fora da faixa são presos; mudar = um passo
    /// de desfazer; igual ao atual não muta nada.
    bool set_scene3d_raytracing(u32 mode, f32 giStrength) noexcept;
    /// {modo, força do GI}.
    bool query_scene3d_raytracing(f32* out2) noexcept;

    /// Ambiente POR OBJETO (v22): um modelo 3D escolhe entre o ambiente do
    /// projeto (0) e o dele (1), com HDRI, intensidade, giro e exposição
    /// próprios. O estado é deste objeto — mexer aqui não toca nos outros.
    /// `hdriAsset` = 0 volta ao estúdio neutro daquele objeto.
    bool set_object_environment(u64 layerId, u32 source, u64 hdriAsset, f32 intensity, f32 rotationDeg,
                                f32 exposure) noexcept;
    /// {fonte, asset, intensidade, giro, exposição}.
    bool query_object_environment(u64 layerId, f32* out5, u64* outAsset = nullptr) noexcept;

    /// Sombras de um objeto 3D (modelo importado ou texto 3D): se ele projeta
    /// (`cast`) e se recebe (`receive`) a sombra dos outros.
    bool set_model_shadows(u64 layerId, bool cast, bool receive) noexcept;
    bool set_model_unlit_colors(u64 layerId, bool enabled) noexcept;
    bool model_unlit_colors(u64 layerId) noexcept;
    /// {projeta, recebe}.
    bool query_model_shadows(u64 layerId, f32* out2) noexcept;

    /// MOSTRAR INTERIOR (dupla face) de um objeto 3D (modelo, texto ou forma
    /// 3D): as faces de trás são desenhadas com a normal invertida e a mesma
    /// textura — a câmera dentro do cubo vê o lado de dentro. Grava ligado ou
    /// desligado explícito (o padrão "automático" liga só nas formas 3D
    /// prontas). Um passo de desfazer. API em EngineShape3D.cpp.
    bool set_model_interior(u64 layerId, bool on) noexcept;
    /// 1 = mostra o interior agora, 0 = não, −1 = não é objeto 3D.
    [[nodiscard]] i32 query_model_interior(u64 layerId) noexcept;

    /// MINIATURA DE MATERIAL (scene3d/MaterialPreview.hpp): a bola de estúdio
    /// do material `material` da camada 3D — modelo importado (material i),
    /// forma 3D (parte i) ou texto 3D (região i) — com os valores do instante
    /// (ajuste da camada + keyframes) e a imagem do mapa de cor. `size` ×
    /// `size` (16..256) em RGBA8 sRGB, alfa reto. Pode ser chamada fora da
    /// thread principal: a trava do modelo só cobre a cópia dos fatores; a
    /// bola é calculada na CPU, fora dela, e guardada num cache por receita.
    bool material_preview(u64 layerId, u32 material, u32 size, std::vector<u8>& outRgba) noexcept;

    /// TEXTURA DO MATERIAL (0.3.6, v52): a imagem de cor do material
    /// `material` do objeto 3D (modelo importado ou forma 3D) trocada por uma
    /// IMAGEM (arquivo) ou por uma CAMADA da mesma composição, renderizada a
    /// cada quadro (MaterialOverride::textureImage/textureLayer). Cada troca é
    /// um passo de desfazer. A camada passa por material_texture_source_ok
    /// (nunca o próprio objeto nem o que mora na cena 3D). API em EngineMedia.cpp.
    Status set_material_texture_image(u64 layerId, u32 material, const char* path) noexcept;
    Status set_material_texture_layer(u64 layerId, u32 material, u64 sourceLayer) noexcept;
    Status clear_material_texture(u64 layerId, u32 material) noexcept;
    /// 0 = o mapa do arquivo, 1 = imagem, 2 = camada. `outRef` = asset/camada
    /// empacotados; `outName` = nome do arquivo ou da camada.
    u32 query_material_texture(u64 layerId, u32 material, u64* outRef = nullptr,
                               std::string* outName = nullptr) noexcept;
    /// As camadas da composição que podem cobrir um material deste objeto, na
    /// ordem da pilha (de cima para baixo).
    std::vector<u64> material_texture_layers(u64 layerId) noexcept;
    /// A bola de um material pronto do texto 3D (0..6, a mesma ordem de
    /// apply_text3d_material_preset). Não depende do projeto.
    bool text3d_preset_preview(u32 preset, u32 size, std::vector<u8>& outRgba) noexcept;
    /// Aplica o material pronto do Texto 3D. Metal (Cromo, Ouro, Escovado, Metal
    /// cinemático) numa cena sem estúdio nem HDRI liga o "Estúdio cromado": sem
    /// ele o metal só refletia o degradê analítico e ficava chapado.
    bool apply_text3d_preset(u64 layerId, u32 preset) noexcept;
    /// 0.5.4 CARTOON do texto 3D: o contorno no cabeçote (TrackProperty::Text3DOutline
    /// sobre a receita). out[kText3DOutlineFloats]: 0 largura (px da composição),
    /// 1..3 cor R/G/B (sRGB 0..1), 4 largura com keyframe e 5 cor com keyframe
    /// (0 não, 1 animada, 2 keyframe no cabeçote). Falso se não é texto Cartoon.
    static constexpr u32 kText3DOutlineFloats = 6;
    bool query_text3d_outline(u64 layerId, f32* out) noexcept;
    /// `param` 0 largura, 1..3 cor (sRGB). Com keyframe na trilha: o keyframe no
    /// cabeçote; senão a receita. Um desfazer.
    bool set_text3d_outline(u64 layerId, u32 param, f32 value) noexcept;
    /// ◆ da largura (`group` 0) ou da cor (1: R, G e B juntos): sem keyframe no
    /// cabeçote cria um com o valor da prévia; com keyframe, apaga. Um desfazer.
    bool toggle_text3d_outline_key(u64 layerId, u32 group) noexcept;
    /// MATERIAL do texto 3D com keyframe (trilhas TrackProperty::MaterialParam
    /// dos materiais da malha: 0 frente, 1 lateral, 2 chanfro). Linhas do painel:
    /// kText3DKeyColor (cor RGB), kText3DKeyMetallic, kText3DKeyRoughness — no
    /// texto todo, ou só na frente com "materiais por região" — e, por região,
    /// kText3DKeySideRoughness, kText3DKeyBevelColor e kText3DKeyBevelMetallic.
    /// out[kText3DMaterialKeyFloats]: 0..5 estado de cada linha (0 sem keyframe,
    /// 1 animada, 2 keyframe no cabeçote); 6..8 cor (sRGB), 9 metal, 10
    /// rugosidade, 11 rugosidade da lateral, 12..14 cor do chanfro (sRGB), 15
    /// metal do chanfro — o valor que a prévia mostra no cabeçote. Falso se não
    /// é texto 3D ou é Cartoon (o Cartoon anima o contorno).
    static constexpr u32 kText3DKeyColor = 0, kText3DKeyMetallic = 1, kText3DKeyRoughness = 2,
                         kText3DKeySideRoughness = 3, kText3DKeyBevelColor = 4, kText3DKeyBevelMetallic = 5;
    static constexpr u32 kText3DMaterialKeyRows = 6;
    static constexpr u32 kText3DMaterialKeyFloats = 16;
    bool query_text3d_material_keys(u64 layerId, f32* out) noexcept;
    /// ◆ de uma linha: sem keyframe no cabeçote cria um (com o valor da prévia)
    /// em cada canal da linha; com keyframe, apaga. Mexer na régua depois grava
    /// no keyframe (set_text3d segue as trilhas). Um desfazer.
    bool toggle_text3d_material_key(u64 layerId, u32 row) noexcept;

    /// LUZ DO OBJETO com keyframe (TrackProperty::ObjectLight; vale para modelo,
    /// texto 3D e qualquer objeto com luz própria). out[kObjectLightFloats]:
    /// 0 luz e reflexo (linear), 1 giro (°), 2 exposição (linear), 3 altura da luz
    /// (°) — o valor no cabeçote — e 4..7 o estado de cada um (0 sem keyframe,
    /// 1 animado, 2 keyframe no cabeçote).
    static constexpr u32 kObjectLightFloats = 8;
    bool query_object_light(u64 layerId, f32* out) noexcept;
    /// `param` 0..3 (a ordem acima). Com keyframe na trilha: o keyframe no
    /// cabeçote; senão o valor parado da camada. Um desfazer.
    bool set_object_light_param(u64 layerId, u32 param, f32 value) noexcept;
    /// ◆ de um canal da luz do objeto: cria (valor da prévia) ou apaga o
    /// keyframe no cabeçote. O último keyframe apagado vira o valor parado.
    bool toggle_object_light_key(u64 layerId, u32 param) noexcept;

    // --- Pré-composição ----------------------------------------------------------
    /// Move as camadas para uma composição nova (mesmo tamanho, taxa e
    /// duração; fundo transparente) e põe no lugar UMA camada que a mostra, na
    /// posição da mais alta. Os tempos não mudam. Devolve a camada nova.
    [[nodiscard]] Result<u64> precompose(const u64* ids, u32 count, const char* name = nullptr) noexcept;
    /// Group and mask the composed content with the highest selected visual
    /// layer. Exclude cuts a hole; otherwise only the source alpha is retained.
    /// Preserves stack order/local timing and records one undo action. Missing,
    /// locked or nonvisual layers reject the whole selection before mutation.
    [[nodiscard]] Result<u64> group_and_mask(const u64* ids, u32 count, bool exclude,
                                           const char* name = nullptr) noexcept;
    /// A MESMA regra de `group_and_mask`, sem mudar nada: as telas habilitam
    /// "Agrupar e mascarar/excluir" por ela (≥ 2 camadas visuais destravadas).
    [[nodiscard]] bool can_group_and_mask(const u64* ids, u32 count) noexcept;
private:
    [[nodiscard]] Status group_and_mask_admission_locked(const u64* ids, u32 count) const noexcept;
    [[nodiscard]] Result<u64> precompose_locked(const u64* ids, u32 count, const char* name,
                                               bool mask, bool exclude) noexcept;
public:
    /// Desagrupa ("Desfazer pré-composição"): as camadas da pré-composição
    /// voltam para a composição atual, no lugar da camada, com os mesmos tempos
    /// na tela (aparadas ao trecho que a camada mostrava). Transform da camada
    /// ≠ identidade vira um Nulo pai (a tela não muda). A composição que ficou
    /// sem uso sai do projeto no MESMO passo de desfazer (desfazer a devolve).
    /// Recusa, com o motivo em `why`, o que mudaria o resultado: efeitos,
    /// máscaras, mistura, opacidade, 3D, tempo alterado, transições/eco na
    /// camada; câmera/luz ou fundo opaco dentro. Com `effectsToAdjustment`, os
    /// efeitos do grupo (e os keyframes deles) vão para uma camada de ajuste
    /// logo acima, limitada às camadas que saíram (a tela pode mudar um pouco:
    /// a UI pergunta antes). Devolve quantas camadas voltaram.
    [[nodiscard]] Result<u32> ungroup_precomp(u64 layerId, std::string* why = nullptr,
                                              bool effectsToAdjustment = false) noexcept;
    /// Desagrupa vários grupos da composição atual num ÚNICO passo de desfazer
    /// (a seleção com dois ou mais grupos). Os que não são grupo são ignorados;
    /// a 1ª recusa vai em `why` e os outros grupos continuam. Seleção final = as
    /// camadas que voltaram. Devolve quantos grupos foram desfeitos (0 = erro).
    [[nodiscard]] Result<u32> ungroup_precomps(const u64* ids, u32 count, std::string* why = nullptr,
                                               bool effectsToAdjustment = false) noexcept;
    /// O motivo de recusa que `effectsToAdjustment` resolve (a UI compara).
    static constexpr const char* kUngroupEffectsReason = "a camada do grupo tem efeitos";
private:
    [[nodiscard]] Result<u32> ungroup_precomp_locked(u64 layerId, std::string* why,
                                                     std::vector<u64>* added,
                                                     bool effectsToAdjustment = false) noexcept;
public:
    /// Entra na pré-composição da camada (a timeline passa a mostrar ela).
    bool open_precomp(u64 layerId) noexcept;
    /// Volta para a composição principal. false = já estava nela.
    bool close_precomp() noexcept;
    /// Profundidade atual (0 = principal).
    [[nodiscard]] u32 precomp_depth() noexcept;
    /// Passos do Desfazer AGORA (aplica a fila antes). O `undoDepth` do status pode
    /// ser o do quadro anterior quando o desenho está com o modelo.
    [[nodiscard]] u32 undo_steps() noexcept;
    /// Nome da composição aberta.
    [[nodiscard]] std::string current_composition_name() noexcept;
    struct ExportSourceIssue { u64 composition, layer; std::string name; bool missing; };
    [[nodiscard]] std::vector<ExportSourceIssue> export_source_issues() noexcept;
    [[nodiscard]] std::vector<u64> route_to_layer(u64 composition, u64 layer) noexcept;

    // --- Grupo aberto NA timeline (0.5.3: "expandir o grupo sem desagrupar") -----
    // O grupo continua grupo e a composição aberta não muda: a timeline mostra as
    // camadas de dentro em linhas recuadas e edita no lugar. `groupLayerId` é uma
    // camada de composição (grupo/pré-composição) da composição ABERTA; os ids de
    // dentro só valem junto com ele (cada composição tem os seus). Os quadros
    // destas chamadas estão no tempo da composição aberta: de dentro para fora,
    // `fora = dentro + início do grupo − offset do grupo`.
    /// Bit de `LayerRow::reserved0` em query_group_layers: o grupo anda 1:1 com o
    /// tempo de dentro (sem curva de tempo/velocidade com keyframes, velocidade 1,
    /// sem reverso, mesmo fps) e a linha pode ser movida/aparada no lugar.
    static constexpr u32 kGroupRowEditable = 1u;
    /// Camadas de dentro do grupo, da frente para trás (como query_layers), com
    /// início/fim/offset já no tempo de fora. 0 = não é grupo / vazio.
    u32 query_group_layers(u64 groupLayerId, bridge::LayerRow* out, u32 capacity,
                           char* outNameBlob, u32 nameBlobCapacity) noexcept;
    /// Move/estica camadas de dentro (início/fim no tempo de fora), num passo de
    /// desfazer da composição de dentro. Só grupo editável no lugar.
    Status set_group_layer_ranges(u64 groupLayerId, const u64* layerIds, const i64* starts,
                                  const i64* ends, u32 count) noexcept;
    /// `edit_clip_time` (0 aparar início, 1 aparar fim, 6 mover) numa camada de
    /// dentro; `frame` no tempo de fora. A regra (ímã, fonte, travadas) é a mesma.
    bool edit_group_clip_time(u64 groupLayerId, u64 layerId, u32 operation, i64 frame) noexcept;
    /// Miniatura de uma camada de dentro (`timelineFrame` no tempo de fora).
    u32 query_group_thumbnail(u64 groupLayerId, u64 layerId, i32 timelineFrame, u32 height,
                              u8* out, u32 capacity, u32* outWidth) noexcept;
    /// Onda de uma camada de dentro (`startFrame` no tempo de fora).
    u32 query_group_waveform(u64 groupLayerId, u64 layerId, f64 startFrame, f64 framesPerBucket,
                             u32 count, u8* out) noexcept;
private:
    /// A composição de dentro do grupo da composição aberta (nullptr se não for
    /// grupo), o deslocamento `fora − dentro` e se o grupo anda 1:1.
    Composition* group_inner_locked(u64 groupLayerId, i64* delta, bool* linear) noexcept;
public:
    [[nodiscard]] bool set_inline_edit_target(u64 groupLayerId, u64 childLayerId) noexcept;
    struct PrecompControlRow {
        PrecompControlValue value;
        std::string name;
        bool exposed = false, overridden = false, available = false;
    };
    [[nodiscard]] std::vector<PrecompControlRow> precomp_controls(u64 group) noexcept;
    /// 0 publish, 1 hide, 2 set instance override, 3 reset instance override.
    bool edit_precomp_control(u64 group, u64 target, u32 kind, u32 operation, const std::string& text, Vec4 rgba) noexcept;
private:
    class InlineEditScope {
    public:
        InlineEditScope(Engine& engine, u64 layerId, bool mutation = false) noexcept;
        InlineEditScope(Engine& engine, u64 outerId, u64 groupId, bool mutation, u64 expectedInner = 0) noexcept;
        ~InlineEditScope();
        bool active() const noexcept { return active_; }
        [[nodiscard]] i64 map_frame(i64 outerFrame) const noexcept;
    private:
        void enter(u64 outerId, u64 groupId, u64 expectedInner) noexcept;
        Engine& engine_;
        CompositionId outer_{};
        FrameIndex previousTime_{};
        FrameIndex outerTime_{};
        const Layer* timeLayer_ = nullptr;
        f64 timeRatio_ = 1.0;
        std::vector<u64> previousSelection_;
        bool previousActive_ = false, previousRejected_ = false, active_ = false, mutation_ = false, restore_ = false;
    };
    /// AUREACUT: guarda quem está por cima de cada corte e, no fim da edição, leva
    /// junto e arruma transições e duração. Fora do modo, não faz nada.
    class CutFollowScope {
    public:
        CutFollowScope(Engine& engine, Composition* comp, bool stretch = false) noexcept;
        ~CutFollowScope();
        CutFollowScope(const CutFollowScope&) = delete;
        CutFollowScope& operator=(const CutFollowScope&) = delete;
    private:
        struct Anchor { LayerId id; i64 start, end, offset; };
        struct Follower { LayerId id; u32 anchor; bool backdrop; };
        Engine& engine_;
        Composition* comp_ = nullptr;
        bool stretch_ = false;
        std::vector<Anchor> anchors_;
        std::vector<Follower> followers_;
    };
    void cut_tidy_locked(Composition& comp, bool dropBroken) noexcept;
    void cut_enter_locked(Composition& comp, bool promote) noexcept;
    [[nodiscard]] FrameIndex editing_frame_locked() const noexcept;
    std::atomic<u64> inlineEditOuter_{0}, inlineEditGroup_{0}, inlineEditLayer_{0}, inlineEditInner_{0};
    FrameIndex inlineSampleTime_{};
    bool inlineSampleActive_ = false;
    bool inlineAccessRejected_ = false;
    bool edit_clip_time_locked(u64 layerId, u32 operation, i64 amount, u64 previous, u64 next,
                               bool atPlayhead, bool extendOnly, bool edgeToFrame) noexcept;
    u32 query_thumbnail_scoped(u64 groupLayerId, u64 layerId, i32 timelineFrame, u32 height,
                               u8* out, u32 capacity, u32* outWidth) noexcept;
    u32 query_waveform_scoped(u64 groupLayerId, u64 layerId, f64 startFrame, f64 framesPerBucket,
                              u32 count, u8* out) noexcept;
public:

    // --- Copiar e colar -----------------------------------------------------------
    /// Session clipboard; pasting into another project imports its media and
    /// nested compositions with fresh handles.
    u32 copy_layers(const u64* ids, u32 count) noexcept;
    /// Cola no frame (o começo da mais cedo cai nele; as outras mantêm a
    /// distância). As coladas ficam escolhidas. Devolve quantas entraram.
    u32 paste_layers(i64 frame) noexcept;
    /// Estilo = mesclagem, opacidade, efeitos (trocados) e a aparência do tipo
    /// (texto: fonte/tamanho/cor/contorno; forma: preenchimento/contorno).
    bool copy_style(u64 layerId) noexcept;
    u32 paste_style(const u64* ids, u32 count) noexcept;
    /// Transform controls and their keyframes/expressions; paste preserves the
    /// destination's parent, media, effects and time range. Clipboard bit 16.
    bool copy_transform(u64 layerId) noexcept;
    u32 paste_transform(const u64* ids, u32 count) noexcept;
    /// Efeitos (com os keyframes deles): colar ACRESCENTA ao fim da pilha.
    /// Os keyframes mantêm a distância do INÍCIO da camada (tempo local; a
    /// velocidade do clipe não muda isso) e o espaçamento em segundos — numa
    /// pré-comp com outro fps os quadros são reescalados.
    u32 copy_effects(u64 layerId, u32 effectId = kInvalidIndex) noexcept;
    u32 paste_effects(const u64* ids, u32 count) noexcept;
    // --- Omega efeitos (área 07, P0-1): menu ⋮ do efeito — EngineOmegaEffects.cpp ---
    /// Duplica o efeito `effectId` da camada: parâmetros, keyframes, expressões
    /// e malha vão para uma cópia no FIM da pilha, num passo de desfazer.
    /// Devolve o id novo; kInvalidIndex = camada travada, efeito inexistente ou
    /// tipo que não se repete (remapear tempo, layout de texto/forma 3D).
    u32 duplicate_effect(u64 layerId, u32 effectId) noexcept;
    /// Cola as CONFIGURAÇÕES do efeito da área de transferência no efeito
    /// `effectId`: só quando a área de transferência tem UM efeito e do mesmo
    /// tipo. Troca parâmetros, trilhas (keyframes e expressões) e malha;
    /// mantém id, posição, ligado/desligado e o estado do painel. Um passo de
    /// desfazer. false = nada mudou.
    bool paste_effect_settings(u64 layerId, u32 effectId) noexcept;
    /// Tipo do efeito na área de transferência quando ela guarda exatamente UM
    /// efeito (o que "Colar configurações" aceita); 0 = vazia ou vários.
    [[nodiscard]] u32 clipboard_effect_type() noexcept;
    /// Keyframes no instante do frame (todas as propriedades com marca ali).
    u32 copy_keyframes(u64 layerId, i64 frame) noexcept;
    /// Packed references: property, effect ID, parameter component, local frame.
    /// Selection operations are atomic; moving cannot overwrite an unselected key.
    u32 copy_keyframe_selection(u64 layerId, const i64* references, u32 count) noexcept;
    u32 edit_keyframe_selection(u64 layerId, const i64* references, u32 count,
                               i64 delta, bool remove) noexcept;
    u32 paste_keyframes(const u64* ids, u32 count, i64 frame) noexcept;
    /// Copiar animação (app antigo): TODOS os keyframes de todas as
    /// propriedades, com o tempo relativo ao primeiro deles. `paste_keyframes`
    /// cola no cabeçote de outras camadas. Devolve quantos keyframes.
    u32 copy_animation(u64 layerId) noexcept;
    /// Otimizar keyframes: tira os redundantes sem mudar o movimento
    /// (animation/KeyframeOptimize.hpp). `property` < 0 = todas as tracks;
    /// senão só as dessa TrackProperty. `tolerance` = fração da amplitude de
    /// cada track (0.01 = 1 %). Um passo de desfazer; devolve quantos saíram.
    u32 optimize_keyframes(u64 layerId, i32 property, f32 tolerance) noexcept;
    /// Bits: 1 camadas, 2 estilo, 4 efeitos, 8 keyframes.
    [[nodiscard]] u32 clipboard_state() noexcept;

    // --- Presets (formato em project/Presets.hpp) -------------------------------
    /// Preset `kind` (Effects, Text, Animation) da camada, em JSON. Vazio = a
    /// camada não tem o que salvar desse tipo. `parts` = TextPresetParts.
    [[nodiscard]] std::string save_preset(u64 layerId, presets::PresetKind kind, const std::string& name,
                                          u32 parts = presets::kTextAll) noexcept;
    /// Preset de efeitos com SÓ o efeito `effectId` (id estável da instância
    /// na camada) e os keyframes dele. Vazio = camada ou efeito não existe.
    [[nodiscard]] std::string save_effect_preset(u64 layerId, u32 effectId, const std::string& name) noexcept;
    /// Converte um XML de projeto da referência (projeto, elemento ou preset
    /// compartilhado; também o pacote .zip/.amproj) num preset de EFEITOS do
    /// Aurea (formato de project/Presets.hpp, pronto para `apply_preset`).
    /// Vazio = nada aproveitável (`report.error` diz o porquê); o que ficou de
    /// fora vai em `report.skipped`/`report.warnings`. Não mexe no projeto.
    [[nodiscard]] std::string import_alight_motion(const std::string& data, presets::AlightImportReport& report) noexcept;
    /// Aplica o preset (um passo de desfazer). Efeitos ACRESCENTAM; texto troca
    /// estilo/animadores; animação começa no cabeçote (ou no início da camada
    /// se o cabeçote estiver fora dela) e, com `durationFrames` > 0, estica até
    /// essa duração. JSON inválido ou tipo que não serve à camada → false, sem
    /// mudar nada. `error` (opcional) diz o porquê.
    bool apply_preset(u64 layerId, const std::string& json, i64 durationFrames = 0, std::string* error = nullptr) noexcept;

    // --- After Effects (project/AeImport.hpp; EngineAeImport.cpp) -------------------
    /// Preset de animação (.ffx) ou script (.jsx) do After Effects. O tipo vem
    /// do conteúdo (RIFX/FaFX) e da extensão. O .ffx vai para `targetLayer`
    /// (os keyframes começam no cabeçote, como no AE); o .jsx roda no sandbox
    /// (sem arquivo, rede ou sistema) com `targetLayer` como camada
    /// selecionada (0 = nenhuma) e pode criar camadas. TUDO num passo de
    /// desfazer — nada mudou, nenhum passo. O relatório diz o que entrou e o
    /// que ficou de fora (`ae::report_json` é o JSON das pontes).
    /// `textAnimatorPro` (0.4.6): os animadores de texto do .ffx viram efeitos
    /// Text Animator Pro (editáveis) em vez do animador simples.
    [[nodiscard]] ae::ImportReport import_ae_file(const char* path, u64 targetLayer, bool textAnimatorPro = false) noexcept;
    /// O mesmo com o conteúdo já lido (`fileName` só serve para a extensão).
    [[nodiscard]] ae::ImportReport import_ae_data(const std::string& data, const std::string& fileName,
                                                  u64 targetLayer, bool textAnimatorPro = false) noexcept;
    /// Importa um .aep como projeto novo, fora da sessão do editor. O destino
    /// precisa ser um caminho livre na biblioteca do app.
    [[nodiscard]] static ae::ImportReport import_ae_project_file(const char* inputPath, const char* outputPath,
                                                                 const char* title) noexcept;

    // --- Modo Edição (timeline magnética) ------------------------------------------
    /// Ligar/desligar o modo Edição da COMPOSIÇÃO. Ele é o PADRÃO das camadas
    /// novas: cada camada nasce com a Linha Magnética no estado do modo. Quem
    /// já existe não muda — a opção de cada uma manda.
    void set_edit_mode(bool on) noexcept;
    [[nodiscard]] bool edit_mode() noexcept;
    /// INTERFACE DO PROJETO: `kUiModeComposition` (padrão), `kUiModeCut` ou
    /// `kUiModeEdit`. Fica no projeto (cada projeto reabre na interface em que foi
    /// deixado) e não entra no desfazer: é um modo de tela, nenhuma camada muda de
    /// tempo nem de imagem. Entrar no AUREACUT arruma as faixas e marca a principal.
    /// false = sem projeto ou modo inválido.
    bool set_project_ui_mode(u32 mode) noexcept;
    [[nodiscard]] u32 project_ui_mode() noexcept;
    /// "Para camada": o corte sai da trilha principal para uma linha
    /// só dele logo ACIMA dela, solto no tempo; o buraco que ficou na trilha
    /// principal fecha. `atFrame` >= 0 também leva o corte para esse quadro (a
    /// mídia importada como camada entra no cabeçote). Um passo de desfazer.
    bool move_clip_to_overlay(u64 layerId, i64 atFrame = -1) noexcept;
    /// "Para trilha principal": o corte entra no FIM da trilha principal,
    /// magnético, logo abaixo do trecho mais alto dela. Um passo de desfazer.
    bool move_clip_to_main_track(u64 layerId) noexcept;
    // --- AUREACUT (kUiModeCut) — src/engine/EngineCut.cpp ---------------------------
    /// "Vincular": o que está por cima acompanha o corte de baixo quando ele anda
    /// (aparar, apagar, reordenar, inserir, velocidade). Ligado por padrão; som não
    /// acompanha. Só vale com o projeto no AUREACUT.
    void set_cut_follow(bool on) noexcept;
    [[nodiscard]] bool cut_follow() const noexcept;
    /// Depois de abrir, desfazer ou importar: garante a trilha principal e a duração
    /// no fim do conteúdo. Não cria passo de desfazer. true = algo mudou.
    bool cut_prepare() noexcept;
    /// Mídias entram na trilha principal, em ordem, na emenda mais perto de `frame`
    /// (negativo = no fim), e o resto abre espaço. Um passo de desfazer.
    bool cut_insert_main(const u64* ids, u32 count, i64 frame) noexcept;
    /// O corte sai da trilha principal para uma faixa por cima, em `atFrame`
    /// (negativo = no mesmo tempo), e a trilha fecha o buraco.
    bool cut_to_overlay(u64 layerId, i64 atFrame) noexcept;
    /// Põe uma camada fora da trilha principal em `start` (negativo = onde está) com
    /// `length` quadros (0 = a de agora). `laneOf` = entra na faixa dessa camada se
    /// couber; 0 = a dela ou a primeira em que couber; `kTrackAbove` = faixa nova.
    /// `restack` (camada recém-criada): imagem < efeito < figurinha e texto; o som entra até
    /// o fim da trilha principal (`length` negativo = inteiro: narração, som extraído).
    bool cut_place(u64 layerId, i64 start, i64 length, u64 laneOf, bool restack) noexcept;
    /// Cópia encostada no fim do original (na trilha principal, o resto abre espaço).
    [[nodiscard]] u64 cut_duplicate(u64 layerId) noexcept;
    /// Uma cópia muda do clipe da trilha principal, no mesmo trecho e embaixo de tudo,
    /// que apara, anda e sai junto com ele. Devolve a cópia (0 = não deu).
    [[nodiscard]] u64 cut_backdrop(u64 layerId) noexcept;

    /// TRANSIÇÃO NUM CORTE da trilha (o quadradinho entre dois trechos): a saída
    /// de `outgoing` e a entrada de `incoming` com o mesmo tipo (0 nenhuma, 1
    /// dissolver, 2 deslizar p/ cima, 3 deslizar da esquerda, 4 zoom, 5 girar) e
    /// a mesma duração em quadros (cada lado limitado à metade do trecho). Um
    /// passo de desfazer. O tipo do corte é o da entrada de `incoming`.
    bool set_cut_transition(u64 outgoing, u64 incoming, u32 type, u32 frames,
                            const char* layerName = nullptr) noexcept;
    u64 cut_transition_layer(u64 incoming) noexcept;
    bool cut_transition_layer_info(u64 layer, u64& outgoing, u64& incoming,
                                   u32& preset, u32& frames) noexcept;
    [[nodiscard]] u32 cut_transition(u64 incoming) noexcept;

    /// LINHA MAGNÉTICA da camada (um passo de desfazer). Ligada, os cortes
    /// dela se comportam como uma faixa de montagem: aparar e apagar mexem só
    /// nos vizinhos DA MESMA LINHA (mesmo zOrder) — texto, overlay e 3D em
    /// outras linhas não andam. Desligada, a camada fica solta no tempo.
    bool set_layer_magnetic_track(u64 layerId, bool on) noexcept;
    [[nodiscard]] bool layer_magnetic_track(u64 layerId) noexcept;

    /// Arrasta um trecho para outro ponto DA MESMA LINHA, com os vizinhos
    /// abrindo espaço e a fita fechando em seguida — reordenar os cortes
    /// arrastando. Só vale em linha magnética, em trecho com fonte e destravado.
    bool reorder_clip(u64 layerId, i64 targetFrame) noexcept;
    /// Arrasto VERTICAL de UM trecho (como na referência: cada fileira é
    /// uma camada) — só ele anda, nunca a linha inteira. Um passo de desfazer.
    /// `mode` 0 = fileira própria logo ACIMA da fileira de `anchorId` (acima do
    /// trecho mais alto da linha dele); `anchorId` 0 = no fundo da pilha.
    /// `mode` 1 = ENTRAR na linha de `anchorId` (logo abaixo do trecho mais
    /// alto dela) se couber no tempo sem sobrepor ninguém; não cabendo, vira
    /// uma fileira própria nesse mesmo lugar. Sair de uma linha compartilhada
    /// dá à camada uma linha só dela; numa linha MAGNÉTICA, o buraco que ela
    /// deixou fecha (como no ripple). false = recusado ou nada mudou.
    bool move_layer_to_row(u64 layerId, u64 anchorId, i32 mode) noexcept;
    /// Faixas como as de um editor de vídeo (Aurea PC): quem não se cruza no
    /// tempo divide a faixa (Composition::arrange_rows), sem mudar a imagem. As
    /// faixas arrumadas têm número a partir de `kArrangedTrack`. Não cria passo
    /// de desfazer. false = já estava assim, ou há recorte ou linha magnética.
    static constexpr u32 kArrangedTrack = 1u << 20;
    bool arrange_tracks() noexcept;
    /// Solta clipes `delta` quadros adiante. Um clipe só pode entrar na faixa de
    /// `anchorId` (0 = cada um na sua; `kTrackAbove`/`kTrackBelow` = numa faixa nova,
    /// por cima ou por baixo de todas). Por cima de outros, SOBRESCREVE o trecho
    /// coberto; `insert` empurra tudo o que vem depois; `copy` deixa os originais
    /// onde estão e move cópias. Devolve o primeiro clipe movido, 0 = recusado.
    static constexpr u64 kTrackAbove = ~0ull, kTrackBelow = ~0ull - 1;
    u64 drop_clips(const u64* ids, u32 count, i64 delta, u64 anchorId, bool insert, bool copy) noexcept;
    /// Exclui as camadas e fecha só os buracos que a exclusão criou (um passo
    /// de desfazer). Vale em qualquer modo.
    bool ripple_delete(const u64* ids, u32 count) noexcept;
    /// Fecha todos os intervalos vazios da composição. Devolve os frames removidos.
    i64 remove_gaps() noexcept;
    /// Corta a composição no frame (duração = frame; camadas além são aparadas).
    bool trim_composition(i64 frame) noexcept;
    /// Shared NLE edits: 0 trim-in, 1 trim-out (absolute timeline frame),
    /// 2 slip, 3 roll-in, 4 roll-out, 5 slide (signed frame delta).
    /// 6 moves any layer to an absolute frame, preserving duration/source/keys.
    /// 7 extends the out-point to the remaining source handle (amount ignored).
    /// 8/9 extend in/out to an outside playhead, keeping the opposite edge
    /// and neighbouring layers fixed even when magnetic editing is enabled.
    /// 10 trims the in-point AT THE PLAYHEAD (panel/batch/search buttons): the
    /// edge lands on `amount` even on a magnetic line. Op 0 ripples there (the
    /// handle drag keeps the edge and eats the content), which made the button
    /// look like it only deleted the keys before the playhead.
    /// Neighbours are explicit IDs; invalid/locked edits leave history untouched.
    /// Slip changes source time only. Roll/slide never ripple unrelated layers.
    bool edit_clip_time(u64 layerId, u32 operation, i64 amount, u64 previous = 0, u64 next = 0) noexcept;

    // --- Omega timeline (área 03, P1-8): alças de velocidade -----------------------
    /// Estica (ou encolhe) a camada para [newStart, newEnd) mantendo o MESMO
    /// trecho da fonte: a velocidade vira `velocidade × antiga / nova` (faixa
    /// 0,05…16×; fora dela a duração para no limite). Chaves de velocidade e de
    /// remapeamento e os keyframes da camada são reescalados no tempo local (a
    /// partir do ponto de entrada), como na referência. Linha magnética: o
    /// começo fica e os vizinhos da linha andam junto com o fim. Um passo de
    /// desfazer; camada travada ou vizinho travado no caminho = false.
    bool stretch_layer_span(u64 layerId, i64 newStart, i64 newEnd) noexcept;
    // Omega painel: (área 04) painel da camada — src/engine/EngineOmegaLayer.cpp ----
    /// Bits de `query_layer_panel` (os 5 primeiros são os de `query_clip_time_actions`).
    static constexpr u32 kLayerPanelTrimStart = 1;            ///< cabeçote dentro (s ≤ t ≤ e): trio
    static constexpr u32 kLayerPanelSplit = 2;
    static constexpr u32 kLayerPanelTrimEnd = 4;
    static constexpr u32 kLayerPanelExtendStart = 8;          ///< cabeçote antes: esticar o início (op 8)
    static constexpr u32 kLayerPanelExtendEnd = 16;           ///< cabeçote depois: esticar o fim (op 9)
    static constexpr u32 kLayerPanelMoveStart = 32;           ///< cabeçote antes: mover para começar nele
    static constexpr u32 kLayerPanelMoveEnd = 64;             ///< cabeçote depois: mover para terminar nele
    static constexpr u32 kLayerPanelRetimeExtendStart = 128;  ///< retempo (muda a velocidade), t < s
    static constexpr u32 kLayerPanelRetimeShortenStart = 256; ///< s < t < e
    static constexpr u32 kLayerPanelRetimeShortenEnd = 512;   ///< s < t < e
    static constexpr u32 kLayerPanelRetimeExtendEnd = 1024;   ///< t > e
    static constexpr u32 kLayerPanelLocked = 2048;
    static constexpr u32 kLayerPanelHasAudio = 4096;          ///< `hasAnyAudio`: vídeo, áudio, grupo com som
    static constexpr u32 kLayerPanelGainKeys = 8192;          ///< volume com mais de 1 keyframe
    static constexpr u32 kLayerPanelMissingMedia = 16384;     ///< o arquivo da fonte sumiu
    static constexpr u32 kLayerPanelSpeedBakeable = 32768;    ///< sem curva de tempo nem velocidade animada
    /// O estado do painel da camada com o cabeçote em `frame` (bits acima).
    /// Camada travada: some o mover e o retempo; o bit `Locked` avisa a UI.
    [[nodiscard]] u32 query_layer_panel(u64 layerId, i64 frame) noexcept;
    /// Move a camada inteira para COMEÇAR em `frame` ou, com `alignEnd`, para
    /// TERMINAR nele (fim exclusivo no cabeçote, como o aparar fim). Duração,
    /// fonte e keyframes andam juntos; um passo de desfazer (op 6).
    bool move_layer_to_playhead(u64 layerId, i64 frame, bool alignEnd) noexcept;
    /// Retempo: leva uma ponta até `frame` MUDANDO a velocidade e mantendo o
    /// trecho da fonte (`stretch_layer_span`). `edge`: 0 esticar o início (t < s),
    /// 1 encurtar o início (s < t < e), 2 encurtar o fim (s < t < e), 3 esticar o
    /// fim (t > e). Fora da regra ou travada = false.
    bool retime_layer_to_playhead(u64 layerId, u32 edge, i64 frame) noexcept;
    /// Velocidade constante em QUALQUER tipo (0,05…16×): a duração acompanha e
    /// a animação da própria camada (keyframes, máscaras, caminhos, malhas) é
    /// reescalada no tempo local, então forma, texto, nulo, câmera… tocam mais
    /// rápido ou mais devagar; com fonte, o trecho da fonte fica. Os passos
    /// seguidos sem outra edição no meio partem da MESMA camada de partida (um
    /// arrasto não acumula arredondamento). Recusa curva de tempo e velocidade
    /// animada (essas usam o painel de velocidade completo) e camada travada.
    bool set_layer_speed_baked(u64 layerId, f32 speed) noexcept;
    /// Contextual dock actions: trim-in=1, split=2, trim-out=4,
    /// extend-in to playhead=8, extend-out to playhead=16. At either edge
    /// the three cuts remain visible; edits still require a nonempty interval.
    [[nodiscard]] u32 query_clip_time_actions(u64 layerId, i64 frame) noexcept;

    // --- Omega aparência (área 05) — src/engine/EngineOmegaAppearance.cpp ----------
    // Borda e sombra (P0-4): DECORAÇÕES = efeitos existentes com papel fixo
    // (EffectInstance::role), escondidos da lista de Efeitos e sempre no fim da
    // pilha (traço → bordas → sombra). Remover/ligar/parâmetros usam os
    // comandos de efeito de sempre (EffectRemove, EffectSetEnabled, …).
    /// Põe uma decoração (`role` = kEffectRoleBorder ou kEffectRoleShadow):
    /// borda nova = Contorno da silhueta DENTRO, branco, 6 px, no fim das
    /// bordas; sombra = Sombra projetada preta, deslocamento (5, 5) px (uma por
    /// camada: já existindo, devolve a dela e a liga). Um passo de desfazer.
    /// Devolve o id do efeito; kInvalidIndex = camada travada/sem lugar.
    u32 decoration_add(u64 layerId, u32 role) noexcept;
    /// Reordena uma decoração DENTRO do grupo do papel dela (`slot` 0 = a
    /// primeira borda). Um passo de desfazer. false = nada mudou.
    bool decoration_move(u64 layerId, u32 effectId, u32 slot) noexcept;
    /// Deslocamento X/Y (px) da sombra → direção (graus) e distância do efeito
    /// (sem parâmetro novo de shader). Animados: keyframe no cabeçote. Um passo.
    bool decoration_set_shadow_offset(u64 layerId, u32 effectId, f32 dx, f32 dy) noexcept;
    /// O deslocamento X/Y (px) da sombra no cabeçote (a conta inversa). false =
    /// não é uma sombra desta camada.
    bool decoration_shadow_offset(u64 layerId, u32 effectId, f32& dx, f32& dy) noexcept;

    // Cor e preenchimento (P0-3 / P1-4): forma SDF (não vetorial).
    static constexpr u32 kShapeFillFloats = 24;
    /// O preenchimento no cabeçote: [0] tipo (0 cor, 1 degradê), [1] degradê
    /// (0 linear, 1 radial, 2 angular), [2] preenchido (0/1), [3..6] cor RGBA,
    /// [7..10] cor do início, [11..14] cor do fim, [15..16] ponta inicial,
    /// [17..18] ponta final (relativas à caixa), [19] grupos com keyframe,
    /// [20] grupos com keyframe no cabeçote (bits: timeline/ShapeFill.hpp),
    /// [21] 1 = forma que aceita preenchimento, [22..23] tamanho da caixa (px).
    /// Cores em sRGB reto 0..1. Devolve kShapeFillFloats ou 0.
    u32 query_shape_fill(u64 layerId, f32* out, u32 capacity) noexcept;
    /// Tipo do preenchimento: 0 nenhum (filled = false), 1 cor sólida, 2 degradê
    /// (a primeira vez parte da cor atual). Um passo de desfazer.
    bool set_shape_fill_mode(u64 layerId, u32 mode) noexcept;
    /// 0 linear, 1 radial, 2 angular. Um passo de desfazer.
    bool set_shape_gradient_type(u64 layerId, u32 type) noexcept;
    /// Valor de um grupo (shape_fill::kGroup*: 0 cor, 1 cor do início, 2 cor do
    /// fim, 3/4 pontas): `count` = 4 (cor) ou 2 (ponta). Com keyframe no grupo,
    /// grava/edita o keyframe do cabeçote; senão o valor parado. Cada chamada
    /// abre um passo de desfazer — um arrasto vai dentro de um grupo da UI.
    bool set_shape_fill_value(u64 layerId, u32 group, const f32* values, u32 count) noexcept;
    /// ◆ do grupo: keyframe no cabeçote em todos os componentes ↔ tira. Um passo.
    bool toggle_shape_fill_key(u64 layerId, u32 group) noexcept;

    // Ímã do trackpad e das réguas (P1-2; contas em core/SnapMath.hpp).
    /// Alvos no cabeçote. `axis` 0/1: valores da POSIÇÃO X/Y (espaço do pai) em
    /// que uma borda ou o centro da caixa da camada encosta numa borda/centro
    /// de outra camada visível ou da composição; `guides` (opcional) recebe a
    /// linha-guia de cada alvo em px da composição. `axis` 2/3: larguras/
    /// alturas (px da composição) das outras camadas e da composição (marcas
    /// das réguas de Escala). Ordenados e sem repetidos. Camada em perspectiva
    /// ou pai girado: 0 alvos.
    u32 query_snap_targets(u64 layerId, u32 axis, f32* values, f32* guides, u32 capacity) noexcept;

    // --- Omega chrome (área 02): moldura do editor — EngineOmegaChrome.cpp ---------
    /// Trilha de grupos: os nomes das composições do caminho aberto, da
    /// principal até a atual, separados por U+001F (o item 0 é a principal).
    [[nodiscard]] std::string composition_trail() noexcept;
    /// Setas do transporte (referência): além dos marcadores e dos keyframes
    /// visíveis da camada (`query_timeline_navigation`), o começo (0), o último
    /// quadro e, com camada, o início e o fim dela. Estrito na direção; false =
    /// nada naquela direção (a UI fica parada).
    bool query_transport_navigation(u64 layerId, i64 compositionFrame, i32 direction,
                                    i64& targetFrame) noexcept;
    /// Barra inferior da seleção múltipla com o cabeçote em `frame`: 0 = cortes
    /// (aparar início · dividir · aparar fim), 1 = todas começam no cabeçote ou
    /// depois (estender/levar o início), 2 = todas acabam no cabeçote ou antes
    /// (estender/levar o fim).
    [[nodiscard]] u32 query_multi_time_actions(const u64* ids, u32 count, i64 frame) noexcept;
    /// Partes do "Colar estilo" (bits estáveis, os mesmos nas duas plataformas).
    static constexpr u32 StyleColorFill = 1;      ///< cor e preenchimento (forma, texto)
    static constexpr u32 StyleBorderShadow = 2;   ///< contorno/sombra e os efeitos de borda e sombra
    static constexpr u32 StyleBlendOpacity = 4;   ///< mesclagem e opacidade
    static constexpr u32 StyleTransform = 8;      ///< mover e transformar (sem a opacidade)
    static constexpr u32 StyleText = 16;          ///< fonte, tamanho, alinhamento, espaçamento
    static constexpr u32 StyleVolume = 32;        ///< volume, pan e fades (vídeo, áudio)
    static constexpr u32 StyleEffects = 64;       ///< os outros efeitos
    static constexpr u32 StyleSpeed = 128;        ///< velocidade (vídeo, áudio, grupo)
    /// O que o estilo copiado (`copy_style`) tem para colar, pelo tipo da camada
    /// copiada. 0 = nada copiado.
    [[nodiscard]] u32 copied_style_parts() noexcept;
    /// Cola só as `parts` pedidas nas camadas destravadas, num passo de desfazer.
    /// Parte que não serve ao tipo de destino é pulada. Devolve quantas mudaram.
    u32 paste_style_parts(const u64* ids, u32 count, u32 parts) noexcept;
    /// Modos de visão da prévia (coluna à direita do preview). NUNCA entram no
    /// export. `selectionView`: 0 normal, 1 só as escolhidas (as outras não são
    /// desenhadas; sem ids = normal), 2 as escolhidas com opacidade 0,5 fixa (as
    /// outras normais). `pixelPreview`: a composição na resolução dela e a saída
    /// por vizinho mais próximo. Mudar redesenha (o quadro guardado é descartado).
    void set_preview_view(u32 selectionView, const u64* ids, u32 count, bool pixelPreview) noexcept;
    /// A cor em volta da composição na prévia (0xRRGGBB, a do fundo do editor no tema); negativo = a
    /// de fábrica. Só na tela, nunca no export.
    void set_preview_surround(i32 rgb) noexcept;
    [[nodiscard]] i32 preview_surround() noexcept;
    /// O que vale agora: modo (bits 0..7), pixels (bit 8) e quantos ids (bits 16+).
    [[nodiscard]] u32 preview_view_mode() noexcept;
    static constexpr u32 kOmegaViewMaxIds = 64;

    // --- Marcas e batidas -------------------------------------------------------
    /// Liga/desliga a marca da pessoa no frame (toggle). true = ficou marcada.
    /// Tocando, vira `mark_beat_live` (o quadro do relógio mestre, sem alternar):
    /// marcar NUNCA pausa, faz seek nem recomeça o som/vídeo — mesmo quando a
    /// UI ainda acha que está parado (o status chega atrasado).
    bool toggle_marker(i64 frame) noexcept;
    /// Tap de batida ao ouvir a música: marca o instante que está SOANDO
    /// (relógio mestre do áudio quando tocando; o cabeçote quando parado).
    /// Nunca pausa, nunca alterna: um 2º toque no mesmo quadro não apaga.
    /// Devolve o quadro marcado, ou -1 se já havia marca ali / sem composição.
    i64 mark_beat_live() noexcept;
    bool move_marker(i64 from, i64 to) noexcept;
    /// from < 0 inserts; otherwise updates the existing marker atomically.
    /// Rejects occupied destinations and invalid frames without changing history.
    bool edit_marker(i64 from, i64 to, u32 color, const std::string& label) noexcept;
    bool delete_marker(i64 frame) noexcept;
    std::string marker_label(i64 frame) noexcept;
    /// Marcas da composição atual: frame, cor e tipo intercalados em `out`
    /// (3 por marca). Devolve o total (pode passar de `capacity`).
    u32 query_markers(i64* out, u32 capacity) noexcept;

    // --- Timeline do AE (EngineAeTimeline.cpp; gap_system itens 3, 4 e 8) -------
    /// Marca da composição com tudo: `from` < 0 insere; senão troca a de
    /// `from` (que vai para `to`). Destino ocupado por outra = recusa, sem
    /// histórico. `duration` em quadros (0 = instante). Um passo de desfazer.
    /// O `edit_marker` antigo mantém a duração e o comentário que já havia.
    bool edit_marker_ex(i64 from, i64 to, u32 color, const std::string& label,
                        i64 duration, const std::string& comment) noexcept;
    /// Duração e comentário da marca da composição no quadro; false = não há.
    bool marker_details(i64 frame, i64& duration, std::string& comment) noexcept;
    /// Marcas da CAMADA. A interface fala em quadros da COMPOSIÇÃO; o motor
    /// guarda em tempo local (a marca anda com a camada). `fromFrame` < 0
    /// insere. Camada travada, destino ocupado ou texto grande = recusa.
    bool edit_layer_marker(u64 layerId, i64 fromFrame, i64 toFrame, u32 color, const std::string& label,
                           i64 duration, const std::string& comment) noexcept;
    /// Arrasto da marca da camada (mantém o resto). Um passo de desfazer.
    bool move_layer_marker(u64 layerId, i64 fromFrame, i64 toFrame) noexcept;
    bool delete_layer_marker(u64 layerId, i64 frame) noexcept;
    /// Marcas da camada: quadro (composição), duração, cor e tipo — 4 por
    /// marca. Devolve o total (pode passar de `capacity`).
    u32 query_layer_markers(u64 layerId, i64* out, u32 capacity) noexcept;
    /// Todas as marcas de camada da composição atual numa consulta (a
    /// timeline desenha nos clipes): id da camada, quadro (composição),
    /// duração e cor — 4 por marca. Devolve o total.
    u32 query_all_layer_markers(i64* out, u32 capacity) noexcept;
    /// Nome e comentário da marca da camada no quadro (composição).
    bool layer_marker_text(u64 layerId, i64 frame, std::string& label, std::string& comment) noexcept;

    /// Estica (factor > 1) ou encolhe no tempo os keyframes escolhidos em
    /// volta de `anchorFrame` (quadro LOCAL): t' = âncora + round((t − âncora)
    /// · factor). As mesmas referências de `edit_keyframe_selection`; dois
    /// keys no mesmo quadro (ou em cima de um não escolhido) = recusa inteira.
    /// Um passo de desfazer; devolve quantos andaram.
    u32 scale_keyframe_selection(u64 layerId, const i64* references, u32 count,
                                 i64 anchorFrame, f64 factor) noexcept;
    /// "Easy Ease" (F9) nos escolhidos: 0 = os dois lados, 1 = só a entrada
    /// (Easy Ease In, Shift+F9), 2 = só a saída (Ctrl+Shift+F9). Velocidade
    /// zero no key com influência de 1/3, como no AE. Um passo de desfazer.
    u32 ease_keyframe_selection(u64 layerId, const i64* references, u32 count, u32 mode) noexcept;
    static constexpr u32 kEasyEaseBoth = 0, kEasyEaseIn = 1, kEasyEaseOut = 2;

    // --- Lote K (AE): assistentes de keyframe (EngineAeKeys.cpp) ----------------
    // As mesmas referências de `edit_keyframe_selection` (4 i64 por key:
    // propriedade, efeito, parâmetro, quadro LOCAL). Caminhos (máscara, forma,
    // malha) ficam de fora. Cada comando é UM passo de desfazer e devolve
    // quantas trilhas (ou keys) mudaram; 0 = nada a fazer.
    /// "Time-Reverse Keyframes": inverte no tempo os escolhidos (2+ por trilha)
    /// dentro do próprio intervalo; as alças de entrada e saída trocam de lado.
    u32 time_reverse_keyframe_selection(u64 layerId, const i64* references, u32 count) noexcept;
    /// "Exponential Scale": entre o 1º e o último key escolhido de cada trilha
    /// de ESCALA, um key por quadro na curva exponencial (zoom com velocidade
    /// visual constante). As pontas precisam ter o mesmo sinal.
    u32 exponential_scale_keyframe_selection(u64 layerId, const i64* references, u32 count) noexcept;
    /// "Smoother": reajuste por mínimos quadrados entre o 1º e o último key
    /// escolhido (3+ por trilha); `tolerance` = fração da amplitude de cada
    /// trilha (0.01 = 1 %, como em optimize_keyframes).
    u32 smooth_keyframe_selection(u64 layerId, const i64* references, u32 count, f32 tolerance) noexcept;
    /// "Convert Expression to Keyframes": um key por quadro do trecho visível da
    /// camada (entrada/saída) com o valor da expressão; a expressão fica
    /// desligada. `references` escolhe as trilhas (o quadro é ignorado); nulo
    /// ou count 0 = todas as trilhas com expressão ligada. Devolve quantas trilhas.
    u32 bake_expression_keyframes(u64 layerId, const i64* references, u32 count) noexcept;
    /// Bits temporais dos escolhidos: 0 = tira automática/contínua (as alças
    /// ficam), 1 = bézier automática, 2 = bézier contínua, 3 = vagante (só
    /// posição; os do meio; re-tempo pelo comprimento do caminho), 4 = tira o
    /// vagante. Devolve quantos keys mudaram.
    u32 set_keyframe_temporal_mode(u64 layerId, const i64* references, u32 count, u32 mode) noexcept;
    static constexpr u32 kKeyModeBezier = 0, kKeyModeAuto = 1, kKeyModeContinuous = 2,
                         kKeyModeRoveOn = 3, kKeyModeRoveOff = 4;
    /// Bits dos escolhidos: E (todos têm) nos 8 de baixo, OU (algum tem) nos 8
    /// seguintes (kKeyAutoBezier, kKeyContinuous, kKeyRoving de Curve.hpp).
    u32 query_keyframe_flags(u64 layerId, const i64* references, u32 count) noexcept;
    /// Motion Sketch: grava keys de POSIÇÃO (X e Y, espaço do pai) a partir de
    /// amostras (quadro da composição, x, y) — 3 f64 cada, gravadas enquanto a
    /// prévia toca. `captureSpeed` 1 = tempo real (2 = toca na metade da
    /// velocidade gravada, como o "Capture speed at 200%" do AE); `smoothing`
    /// em px (0 = um key por quadro; acima disso o Suavizador tira keys).
    /// Troca os keys de posição do trecho. Um passo; devolve quantos quadros.
    u32 set_position_keys(u64 layerId, const f64* samples, u32 count, f64 captureSpeed, f32 smoothing) noexcept;
    /// 1.1.1 MOTION SCULPT: the finger drawn over the stage while the interval
    /// plays becomes a few POSITION keys with curved-path handles
    /// (animation/MotionSculpt.hpp). `samples` = (seconds since the recording
    /// began, x, y in the layer's PARENT space), 3 f64 each. `options`
    /// (kMotionSculptOptions f64) = {first composition frame, frames,
    /// smoothing 0..1, intensity 0..1, speed (0 as recorded, 1 constant,
    /// 2 eased), detail 0..1, follow the path (auto-orient), apply (0 = only
    /// preview), meet the animation after the interval (partial re-record),
    /// duration by the gesture (kept for the panel), keep the re-recorded parts
    /// (a whole take re-applied from a saved recording: the parts recorded over
    /// it are re-applied after it, with their own settings), duration in
    /// seconds (kept for the panel), Scene 3D camera samples are orbit angles}.
    /// Legacy callers can omit the last option. The path starts at the layer's position
    /// on the first frame. An applied take is kept on the layer
    /// (Layer::sculptTakes, saved with the project): a whole take replaces the
    /// list, a part is appended.
    /// `out` = [path samples m, keys k, m × (x, y), k × (frame from the first,
    /// x, y)] in the parent space. With apply, the keys replace the position
    /// keys of the interval (one undo step, or the caller's open group).
    /// For cameras the gesture data contains orbit angles with option 12 enabled,
    /// or legacy composition coordinates. Option 6 controls the orbit amplitude.
    /// Returns the floats written (or, without `out`, the keys written).
    static constexpr u32 kMotionSculptLegacyOptions = 12;
    static constexpr u32 kMotionSculptOptions = MotionSculptTake::kOptions;
    u32 motion_sculpt(u64 layerId, const f64* samples, u32 count, const f64* options, u32 optionCount, f32* out,
                      u32 capacity) noexcept;
    /// The layer's saved Motion Sculpt recording (the whole take): fills
    /// `options` (kMotionSculptOptions, first frame in COMPOSITION frames) and
    /// up to `capacity` f64 of samples. Returns the sample f64 count (3 per
    /// sample; 0 = none, or the layer lost its position keys). `parts` = how
    /// many re-recorded parts sit over it.
    u32 motion_sculpt_take(u64 layerId, f64* options, u32 optionCount, f64* samples, u32 capacity,
                           u32* parts = nullptr) noexcept;
    /// Convert a point in the Scene 3D view to angles on the camera's orbit.
    bool camera_sculpt_sample(u64 layerId, i64 first, f32 x, f32 y, f64* out) noexcept;
    /// Reproject the live orbit or keyed camera path into the current Scene 3D view.
    /// Packet: count, camera x/y, aim x/y, then count x/y pairs. NaN marks a break.
    u32 camera_sculpt_overlay(u64 layerId, i64 first, i64 frames, const f64* samples, u32 count,
                              f32 orbitRange, f32 intensity, bool showKeyedPath, f32* out, u32 capacity) noexcept;
    bool set_camera_target(u64 cameraLayer, u64 targetLayer) noexcept;
    u64 camera_target(u64 cameraLayer) noexcept;

    /// Área de trabalho [in, out) em quadros da composição. in < 0 ou
    /// out <= in apaga (volta a composição inteira). Um passo de desfazer.
    bool set_work_area(i64 in, i64 out) noexcept;
    /// A área efetiva; true = há uma área menor que a composição.
    bool query_work_area(i64& in, i64& out) noexcept;
    /// "Aparar composição à área de trabalho": o começo dela vira o quadro 0
    /// e a duração vira o tamanho dela (camadas fora somem, as que cruzam são
    /// aparadas, marcas acompanham). Um passo de desfazer.
    bool trim_composition_to_work_area() noexcept;
    /// Lote K: "Lift Work Area" (extract = false) tira o trecho da área de
    /// trabalho de todas as camadas desbloqueadas e deixa o buraco; "Extract
    /// Work Area" (extract = true) tira e fecha o buraco (o que vem depois anda
    /// para trás). Camadas que cruzam a borda são divididas nela; a duração da
    /// composição e as marcas da régua ficam. Um passo de desfazer; devolve
    /// quantas camadas mudaram.
    u32 lift_work_area(bool extract) noexcept;
    /// Opção da sessão (não vai para o projeto): a próxima exportação sai só
    /// com a área de trabalho da composição (se houver uma).
    void set_export_work_area_only(bool on) noexcept;
    [[nodiscard]] bool export_work_area_only() const noexcept;

    /// Alinhar/distribuir no ESPAÇO, pela caixa que o palco mostra (B6 do
    /// gap_system: a conta era das telas). 0 esquerda, 1 centro horizontal,
    /// 2 direita, 3 topo, 4 centro vertical, 5 base (à composição); 6
    /// distribuir na horizontal, 7 na vertical (vãos iguais, 3 ou mais). A
    /// posição segue a regra do gesto (keyframe no cabeçote se animada). Um
    /// passo de desfazer; devolve quantas camadas andaram.
    u32 align_layers(const u64* layerIds, u32 count, u32 mode) noexcept;
    /// Detecta as batidas do som da camada e troca as marcas de batida dentro
    /// do trecho dela. Síncrono (decodifica o áudio): chamar fora da thread de
    /// UI. Devolve o número de batidas; `bpm` recebe o tempo.
    [[nodiscard]] Result<u32> detect_beats(u64 layerId, f64* bpm = nullptr) noexcept;
    /// O som do projeto inteiro num WAV estéreo de 48 kHz e 16 bits: a mesma
    /// mixagem do vídeo exportado. NotFound = projeto sem som. Síncrono e longo:
    /// fora da thread de UI. Falhou = nenhum arquivo (EngineAudioTools.cpp).
    [[nodiscard]] Status export_audio_file(const std::string& path, std::atomic<f32>* progress = nullptr) noexcept;
    /// Abaixa a música enquanto a voz fala: acha as falas na camada `voiceId` e
    /// grava keyframes de Volume em `musicId`, num desfazer só. Aplicar de novo
    /// parte do volume de antes. Devolve o número de falas (0 = nada mudou).
    /// Síncrono (decodifica a voz): fora da thread de UI.
    [[nodiscard]] Result<u32> duck_audio(u64 musicId, u64 voiceId, f32 amountDb, f32 sensitivity, f32 downSeconds, f32 upSeconds) noexcept;
    // Limpeza de som (EngineAudioClean.cpp; contas em audio/AudioClean.hpp).
    struct AudioCleanState {
        f32 denoise = 0.0f, voice = 0.0f;   ///< o que está aplicado (0..1)
        bool stale = false;                 ///< a camada saiu do trecho limpo: toca o original
    };
    /// Tira o ruído e melhora a voz do som da camada (0..1 cada; 0 e 0 = volta ao
    /// original, na hora). O resultado é um WAV em `folder`, na régua da fonte:
    /// corte, velocidade, volume e efeitos ficam como estão. Um desfazer. Síncrono
    /// e longo: fora da thread de UI. Um de cada vez (InvalidState = já há um).
    [[nodiscard]] Status clean_layer_audio(u64 layerId, f32 denoise, f32 voice, const std::string& folder) noexcept;
    /// Separa a voz da música em duas camadas de áudio no lugar do som da camada,
    /// que fica muda. As duas juntas soam como o original. Um desfazer. `created`:
    /// voz e instrumental. Mesmas regras de thread.
    [[nodiscard]] Status split_layer_voice(u64 layerId, const std::string& folder, const std::string& voiceName,
                                           const std::string& musicName, u64 created[2]) noexcept;
    /// false = camada sem som (nem vídeo nem áudio).
    bool audio_clean_state(u64 layerId, AudioCleanState& out) noexcept;
    /// 0..1 do trabalho em andamento; −1 = nenhum.
    [[nodiscard]] f32 audio_clean_progress() const noexcept {
        return audioCleanBusy_.load(std::memory_order_acquire) ? audioCleanProgress_.load(std::memory_order_relaxed) : -1.0f;
    }
    void cancel_audio_clean() noexcept { audioCleanCancel_.store(true, std::memory_order_relaxed); }
    /// Lote X (AE: Convert Audio to Keyframes). Cria o nulo "Amplitude de áudio"
    /// (ou `name`) com três Controles deslizantes, nesta ordem: canal esquerdo,
    /// canal direito e os dois; um keyframe por quadro da área de trabalho (ou da
    /// composição inteira), valor = RMS do quadro × 100. `layerId` 0 = o som da
    /// composição como ela toca (mudo, solo, volume, pré-composições); senão só
    /// o som dessa camada. Síncrono (decodifica e mixa o áudio): chamar fora da
    /// thread de UI. Um passo de desfazer. Devolve o id do nulo.
    [[nodiscard]] Result<u64> audio_to_keyframes(u64 layerId, const char* name = nullptr) noexcept;
    /// Dados de texto da camada (para a UI editar). false = não é texto.
    bool query_text(u64 layerId, TextData& out) noexcept;
    /// Imagem já decodificada pela plataforma (RGBA8 sRGB, alfa reto).
    /// `sourcePath` (URI/caminho) fica no projeto: ao reabrir, o motor pede a
    /// imagem de novo ao `imageLoader`. Sem origem, a imagem só vive na sessão.
    /// `orientation` = EXIF 1..8 dos pixels CRUS: o motor gira, limita a foto a
    /// 4× a área da composição e, se ainda não couber no espaço de imagens do
    /// projeto, reduz (mesma proporção, nunca abaixo de image::kShrinkFloorSide)
    /// em vez de recusar (ImageResample.hpp).
    [[nodiscard]] Result<u64> import_image(const u8* rgba, u32 width, u32 height,
                                           const char* name, const char* sourcePath = nullptr,
                                           u8 orientation = 1) noexcept;
    /// 1.1.6 (AureaMCP): PNG com muita borda transparente entra RECORTADA (a
    /// parte desenhada + 2 px), gravada em Documentos/Media/trimmed, com a
    /// camada no mesmo lugar e tamanho na tela. Peças de rig do tamanho da tela
    /// inteira ocupavam 16 MB cada e a 34ª já não cabia no espaço de imagens.
    /// Só quem liga (o AureaMCP em volta do import): âncoras em px do PNG
    /// (rig, AE, pin-down) continuam valendo no import normal.
    void set_import_trim_transparent(bool on) noexcept { importTrimTransparent_.store(on, std::memory_order_release); }
    /// Quantas imagens entraram recortadas desde o início do motor (o MCP conta a diferença).
    [[nodiscard]] u32 imports_trimmed() const noexcept { return importsTrimmed_.load(std::memory_order_acquire); }
    /// Importa um modelo 3D e cria a layer no topo, enquadrada. O parse roda
    /// na thread de quem chama (a plataforma chama fora da UI); o modelo só
    /// trava no fim, para criar asset e layer. Falha = erro específico
    /// (`detail` preenchido), nunca "importado" com a tela preta.
    [[nodiscard]] Result<u64> import_model(const ModelImport& request, scene3d::ImportProgress* progress = nullptr,
                                           std::string* detail = nullptr) noexcept;
    /// Antes do import: custo do arquivo (só cabeçalhos/contagens) e o que
    /// cabe neste aparelho por qualidade. A UI oferece "Otimizar modelo"
    /// quando `heavy`, e recusa sem tentar quando `tooHeavy`.
    [[nodiscard]] scene3d::ModelPlan inspect_model(const std::string& path,
                                                   const scene3d::DeviceMemoryHint& memory = {}) const noexcept;
    /// O último `import_model` bem-sucedido (triângulos antes/depois).
    [[nodiscard]] ModelImportReport last_model_import() const noexcept;
    /// Asset 3D carregado (nulo = ausente/ilegível). Compartilhado: a layer
    /// apagada não invalida quem ainda desenha.
    [[nodiscard]] std::shared_ptr<const scene3d::SceneAsset> model_asset(u64 assetId) const noexcept;
    /// Texturas (e o .mtl do OBJ) que o modelo 3D da layer referencia e que
    /// não estão na pasta dele — só o nome do arquivo. Vazio = nada faltando
    /// (ou a layer não é um modelo importado).
    [[nodiscard]] std::vector<std::string> model_missing_textures(u64 layerId) noexcept;
    /// Pasta (absoluta, com a barra no fim) do arquivo do modelo 3D da layer:
    /// é para lá que a plataforma copia as texturas escolhidas depois. Vazio =
    /// a layer não é um modelo importado (texto 3D, outra camada).
    [[nodiscard]] std::string model_folder(u64 layerId) noexcept;
    /// Relê o modelo da layer do MESMO arquivo, depois que a plataforma copiou
    /// texturas para a pasta dele. O modelo relido entra como asset novo (a
    /// GPU sobe as texturas de novo) e toda layer que usava o antigo passa a
    /// usar o novo; desfazer volta ao anterior. Devolve quantos arquivos
    /// ainda faltam.
    [[nodiscard]] Result<u32> reload_model_textures(u64 layerId, std::string* detail = nullptr) noexcept;

    /// Texto 3D: malha extrudada dos contornos da fonte, numa camada de
    /// modelo 3D centrada. Devolve a layer.
    [[nodiscard]] Result<u64> add_text3d(const scene3d::Text3DSpec& spec) noexcept;
    /// Troca texto/profundidade/cor/alinhamento (a malha é gerada de novo; desfazível).
    Status set_text3d(u64 layerId, const scene3d::Text3DSpec& spec, bool resetMetalFinish = false) noexcept;
    Status set_text3d_texture(u64 layerId, const std::string& path) noexcept;
    /// Receita do texto 3D da camada (falso = não é texto 3D).
    bool query_text3d(u64 layerId, scene3d::Text3DSpec& out) noexcept;
    /// Errc da última edição de texto 3D (set_text3d e quem passa por ela;
    /// 0 = aplicada). As pontes devolvem só sim/não: a UI lê o motivo daqui
    /// para dizer por que as configurações não mudaram (bug 0.3.6).
    [[nodiscard]] i32 last_text3d_status() const noexcept { return lastText3dStatus_.load(std::memory_order_relaxed); }

    /// PNG para 3D (scene3d/Image3D.hpp): a imagem vira objeto extrudado, com a
    /// silhueta do alfa. Decodifica e traça aqui: chame fora da thread da UI.
    [[nodiscard]] Result<u64> add_image3d(const scene3d::Image3DSpec& spec, const std::string& name) noexcept;
    /// A malha é refeita da receita (desfazível); o motivo de uma recusa fica em last_text3d_status.
    Status set_image3d(u64 layerId, const scene3d::Image3DSpec& spec) noexcept;
    /// Receita da camada (falso = não é Imagem 3D).
    bool query_image3d(u64 layerId, scene3d::Image3DSpec& out) noexcept;
    bool apply_image3d_preset(u64 layerId, u32 preset) noexcept;

    // --- Terreno 3D (scene3d/Terrain.hpp; API em EngineTerrain.cpp, 1.1.5) -------
    /// Inclinação X (graus) com que o terreno nasce: mostra o relevo de cima.
    static constexpr f32 kTerrainTiltDegrees = 28.0f;
    /// Teto da resolução da malha neste aparelho (256 com pouca memória, 512 nos outros).
    [[nodiscard]] u32 terrain_max_resolution() const noexcept;
    /// Nova camada de terreno com o preset `preset` (TerrainPreset). Gera e assa
    /// aqui: chame fora da thread da UI. `name` = nome da camada (traduzido).
    [[nodiscard]] Result<u64> add_terrain(u32 preset, const char* name = nullptr) noexcept;
    /// Troca a receita e gera de novo. `continuing` = parte do gesto em curso
    /// (arrasto: um passo de desfazer só, o asset do gesto é reescrito);
    /// `fastPreview` = reaproveita as texturas assadas (o fim do gesto assa);
    /// 1.2.0 `draftTextures` = assa num lado menor (arrasto da pintura de material).
    /// Aparelho de pouca memória gera a superfície em qualidade Baixa (a receita fica).
    Status set_terrain(u64 layerId, const scene3d::TerrainSpec& spec, bool continuing = false, bool fastPreview = false,
                       bool draftTextures = false) noexcept;
    /// Receita da camada (falso = não é terreno).
    bool query_terrain(u64 layerId, scene3d::TerrainSpec& out) noexcept;
    /// Um toque: troca a geração pelo preset (mantém tamanho, escultura, mapas).
    Status apply_terrain_preset(u64 layerId, u32 preset) noexcept;
    /// Pincel (TerrainSculptOp) com pontos UV (x,y)×count. `phase`: 0 começo
    /// (passo de desfazer), 1 arrasto (prévia rápida), 2 fim (assa as texturas).
    Status terrain_sculpt(u64 layerId, u32 op, const f32* uv, u32 count, f32 radius, f32 strength, u32 phase) noexcept;
    /// 1.2.0 (F6): pincel de PINTURA de material na camada `slot` (0..3), com
    /// tamanho (`radius` UV), força e suavidade (0 dura, 1 suave); `erase` apaga.
    /// `phase` como no terrain_sculpt: uma pincelada = um passo de desfazer.
    Status terrain_paint(u64 layerId, u32 slot, bool erase, const f32* uv, u32 count, f32 radius, f32 strength,
                         f32 softness, u32 phase) noexcept;
    /// Importa PNG (8/16 bits)/JPEG/RAW 16 bits como mapa de altura; vazio tira.
    Status set_terrain_heightmap(u64 layerId, const char* path) noexcept;
    /// Grava o mapa de altura final: 0 = PNG 16 bits, 1 = RAW 16 bits LE.
    Status export_terrain_heightmap(u64 layerId, const char* path, u32 format) noexcept;
    /// Mapa PBR do usuário na posição `slot` (0 chão, 1 encosta, 2 pico, 3 praia),
    /// `map` na ordem da forma 3D (0 cor base … 5 altura). Vazio tira.
    Status set_terrain_material_map(u64 layerId, u32 slot, u32 map, const char* path) noexcept;
    /// Limpa: 0 escultura, 1 máscara pintada, 2 mapa importado, 3 mapas PBR do usuário,
    /// 4 (1.2.0) a pintura de todas as camadas de material.
    Status reset_terrain(u64 layerId, u32 what) noexcept;
    /// Prévia de cima (size² RGBA8 sRGB) para o painel de esculpir.
    [[nodiscard]] std::vector<u8> terrain_preview(u64 layerId, u32 size) noexcept;

    // --- Formas 3D (scene3d/Shape3D.hpp; API em EngineShape3D.cpp) --------------
    /// Nova camada com a forma `kind` (Shape3DKind), centrada, uma cor por
    /// parte. `name` = nome da camada (a UI manda traduzido). Devolve a layer.
    [[nodiscard]] Result<u64> add_shape3d(u32 kind, const char* name = nullptr) noexcept;
    /// Imagem ou vídeo vira uma placa 3D com a camada de textura (sombra, reflexo, profundidade).
    [[nodiscard]] Result<u64> layer_to_3d_object(u64 layerId, const char* name = nullptr) noexcept;
    /// PNG com transparência: troca a camada por uma Imagem 3D no mesmo lugar, com a
    /// silhueta do alfa (a placa de `layer_to_3d_object` deixaria o transparente preto).
    /// `imagePath`: a imagem num arquivo que o motor lê. Um passo de desfazer.
    [[nodiscard]] Result<u64> layer_to_image3d(u64 layerId, const std::string& imagePath, const std::string& name) noexcept;
    /// Troca a receita (cor/imagem por parte). A malha é gerada de novo; desfazível.
    Status set_shape3d(u64 layerId, const scene3d::Shape3DSpec& spec, bool requirePbrMaps = false) noexcept;
    /// Map patches: nullptr keeps an existing slot, empty string clears it.
    Status set_shape3d_pbr(u64 layerId, const char* const* maps, u32 mapCount,
                          const f32* options, u32 optionCount) noexcept;
    /// Receita da forma 3D da camada (falso = não é forma 3D).
    bool query_shape3d(u64 layerId, scene3d::Shape3DSpec& out) noexcept;
    /// Cor (`rgba` sRGB; nulo = mantém) e/ou imagem (`image` = arquivo; "" tira;
    /// nulo = mantém) da parte `part` (−1 = todas). Um passo de desfazer.
    Status set_shape3d_part_style(u64 layerId, i32 part, const f32* rgba, const char* image) noexcept;
    /// Partes no cabeçote, kShapePartFloats por parte: [0..8] canais (posição
    /// XYZ em unidades da forma, Y para cima; rotação XYZ em graus; escala
    /// XYZ), [9] bits dos canais com keyframe, [10] bits dos canais com key
    /// no cabeçote, [11..12] centro da parte em px da composição (como o palco
    /// mostra), [13] 1 = centro na frente da câmera. Devolve os floats
    /// precisos (0 = não é forma 3D); com `capacity` menor não escreve nada.
    static constexpr u32 kShapePartFloats = 14;
    u32 query_shape3d_parts(u64 layerId, f32* out, u32 capacity) noexcept;
    /// Grava os canais `mask` (bit c = canal c de `values9`) da parte. Canal
    /// com keyframes grava a key no cabeçote; sem keyframe, o valor parado.
    /// `continuing` = o mesmo arrasto (um passo de desfazer).
    bool set_shape3d_part(u64 layerId, u32 part, const f32* values9, u32 mask, bool continuing) noexcept;
    /// Losango da parte: com key no cabeçote tira as 9; senão marca as 9 com
    /// os valores atuais. 1 = marcou, 0 = tirou, −1 = não deu.
    i32 toggle_shape3d_part_key(u64 layerId, u32 part) noexcept;
    /// Volta a parte (−1 = todas) ao lugar: apaga as trilhas dela. Desfazível.
    bool reset_shape3d_part(u64 layerId, i32 part) noexcept;
    /// Gizmo da PARTE, no formato do `query_gizmo` (origem no centro da parte).
    bool query_shape3d_part_gizmo(u64 layerId, u32 part, f32 length, f32* out8, bool localSpace = false) noexcept;
    /// Posição da parte (unidades da forma) que a leva `amount` unidades do
    /// mundo no eixo (0..2 mundo, 3..5 os da parte). Só calcula; grava-se com
    /// `set_shape3d_part`.
    bool shape3d_part_move(u64 layerId, u32 part, u32 axis, f32 amount, f32* outXYZ) noexcept;
    /// DIVIDIR o cubo (ou uma fatia dele) em `count` fatias iguais
    /// (kShape3DSplitMin..Max) ao longo do eixo `axis` (0 X, 1 Y, 2 Z da
    /// forma). A camada vira um NULO 3D (mesmo id, nome, tempo, pai e todo o
    /// transform/keyframes dela: mover o grupo continua igual) e cada fatia é
    /// uma camada de forma 3D filha dele, com a fatia da imagem de cada face,
    /// o pivô no próprio centro (girar uma fatia gira em volta dela) e a
    /// opacidade/efeitos/animadores/trilhas das faces da camada original.
    /// O quadro fica idêntico até alguém mexer numa fatia. Um passo de
    /// desfazer. Devolve o id do nulo; `slices` (opcional) recebe as fatias na
    /// ordem do eixo.
    [[nodiscard]] Result<u64> split_shape3d(u64 layerId, u32 axis, u32 count, std::vector<u64>* slices = nullptr) noexcept;

    // =========================================================================
    // A fronteira
    // =========================================================================
    [[nodiscard]] u32 submit_commands(const Command* commands, u32 count,
                                      const char* stringBlob = nullptr,
                                      u32 stringBlobSize = 0) noexcept;

    /// Um frame completo: drena, avança o playback, prepara, renderiza e
    /// apresenta. Chamado pela thread de render (ou pelos testes).
    ///
    /// `onlyIfChanged` (thread de render): não redesenha quando nada mudou —
    /// mesmo frame do playhead, sem comando novo, sem frame de vídeo que
    /// faltava. Um vídeo de 30 fps num painel de 120 Hz redesenha 30 vezes
    /// por segundo, não 120.
    [[nodiscard]] Status render_frame(bool onlyIfChanged = false) noexcept;

    /// Renderiza o instante atual numa textura (export, testes visuais), em
    /// resolução cheia, sem superfície. Espera a GPU terminar.
    [[nodiscard]] Status render_offscreen(TextureHandle target, u32 width, u32 height, bool asPreview = false,
                                          u64 expectedGpuGeneration = 0) noexcept;

    /// Medição do último `render_offscreen` (suíte de benchmark da Fase 8A).
    /// Tudo cronometrado de verdade; a GPU só com os timers ligados
    /// (`set_offscreen_timers`) — sem eles `gpuMeasured` fica falso e `gpuMs` 0,
    /// nunca "instantâneo". O quadro é o que acabou de ser desenhado (o
    /// `render_offscreen` espera a GPU, então os timestamps já são dele).
    struct OffscreenMeasure {
        f32  prepareMs = 0.0f;     ///< CPU: prepare sob o lock (a tentativa que valeu)
        f32  mediaWaitMs = 0.0f;   ///< CPU parada esperando os quadros exatos do decoder
        u32  mediaAttempts = 0;    ///< prepares até ter todos os quadros (1 = já estavam)
        f32  recordMs = 0.0f;      ///< CPU: gravação do FrameGraph
        f32  submitMs = 0.0f;      ///< CPU: end_frame (submissão)
        f32  gpuWaitMs = 0.0f;     ///< CPU parada no wait_idle
        f32  gpuMs = 0.0f;         ///< timestamp início → fim do quadro
        bool gpuMeasured = false;
        u32  gpuPasses = 0;        ///< passes com timestamp (last_offscreen_gpu_passes)
        u32  passesExecuted = 0;
        u32  passesCulled = 0;
        u32  drawCalls = 0;        ///< contagem do renderer 2D (camadas + passes)
        u32  layersRendered = 0;
        u32  draws3D = 0;          ///< SceneStats do quadro
        u32  triangles3D = 0;
        u32  culled3D = 0;
        u32  particles = 0;        ///< slots de partícula desenhados
        u32  activeEffects = 0;    ///< efeitos vivos no plano (neutros saem)
        u64  transientBytes = 0;   ///< físicas do FrameGraph neste quadro
        u64  gpuUsedBytes = 0;     ///< alocador do backend depois do quadro
    };
    /// Liga as timestamp queries no render_offscreen (o export e as capturas
    /// continuam sem elas; é só para medir).
    void set_offscreen_timers(bool on) noexcept { offscreenTimers_ = on; }
    [[nodiscard]] OffscreenMeasure last_offscreen_measure() const noexcept { return offscreenMeasure_; }
    /// Tempos por passe do último render_offscreen medido (rótulo estático).
    u32 last_offscreen_gpu_passes(GpuTiming* out, u32 capacity) const noexcept;
    /// Estado térmico do aparelho (PowerManager no Android): o preview reduz
    /// as operações caras sob calor; o export não muda.
    void set_thermal(u32 level, bool throttling) noexcept;
    /// 0.5.3 (P0-7): degrau de memória do export, 0..kExportMemoryStepMax
    /// (export/ExportMemory.hpp). As telas sobem um degrau a cada export que
    /// o sistema matou e voltam a 0 no primeiro que termina. Vale na próxima partida.
    void set_export_memory_step(u32 step) noexcept;
    /// Fração de custo do preview (1 = completo): o menor entre o piso
    /// térmico do instante e o degrau de reduções do AUTO 2.0.
    [[nodiscard]] f32 preview_heavy_scale() const noexcept;
    /// Degrau de reduções que o estado térmico impõe (0 normal, 1 quente, 2 crítico).
    [[nodiscard]] u32 thermal_heavy_level() const noexcept;
    /// UI v2 (teste): com a prévia parada, o refino (resolução e efeitos cheios) sai
    /// 100 ms depois do último quadro em vez de 250 ms — a qualidade cheia chega em
    /// ≤ 150 ms + o tempo do quadro depois de soltar o scrub ou o slider. Desligado = v1.
    void set_quick_refine(bool on) noexcept { quickRefine_.store(on, std::memory_order_relaxed); }
    [[nodiscard]] bool quick_refine() const noexcept { return quickRefine_.load(std::memory_order_relaxed); }
    /// UI v2 — fluxo medido no Alight Motion 5.0.273 (19/12/2026,
    /// docs/rea/AM_fluxo_edicao_5.0.273.md): a camada nova (texto, forma, nulo, luz,
    /// partículas, imagem, modelo) entra com este tanto de segundos a partir do início,
    /// sem passar da duração da composição. 0 (padrão) = a regra de antes: até o fim do
    /// conteúdo ou da composição. Vídeo e áudio continuam com a duração da mídia.
    void set_new_layer_seconds(f32 seconds) noexcept {
        newLayerSeconds_.store(seconds > 0.f ? seconds : 0.f, std::memory_order_relaxed);
    }
    [[nodiscard]] f32 new_layer_seconds() const noexcept { return newLayerSeconds_.load(std::memory_order_relaxed); }
    /// UI v2 — dividir como no Alight Motion 5.0.273 (medido em 19/12/2026): na Composição
    /// a metade da DIREITA vai para o topo da pilha com o mesmo nome. Desligado (padrão) =
    /// logo acima da original, com " copia". Na Edição os dois pedaços dividem a faixa.
    /// Camada de um recorte fica onde está: os grupos de recorte não se desfazem.
    void set_split_to_top(bool on) noexcept { splitToTop_.store(on, std::memory_order_relaxed); }
    [[nodiscard]] bool split_to_top() const noexcept { return splitToTop_.load(std::memory_order_relaxed); }
    /// Intervalo de assentamento antes do refino (ns).
    [[nodiscard]] static constexpr u64 still_refine_delay_ns(bool quick) noexcept {
        return quick ? 100'000'000ull : 250'000'000ull;
    }
    /// 0.4.0 "Toque leve": um gesto está aberto e o preview desenha rascunho.
    [[nodiscard]] bool interaction_draft_active() const noexcept {
        return interactionDepth_.load(std::memory_order_acquire) > 0
            && interaction_draft(caps_.tier()).heavyLevel > 0;
    }

    // --- Proxy de edição ("Otimizar vídeos pesados", 0.2.5; EngineProxy.cpp) --
    /// ProxyMode: 0 Automático, 1 Sempre, 2 Desligado. O app grava a escolha e
    /// manda na abertura; trocar põe na fila do projeto o que passou a valer.
    void set_proxy_mode(u32 mode) noexcept;
    [[nodiscard]] u32 proxy_mode() const noexcept;
    /// Proxy do vídeo da camada (estado e progresso). Sem vídeo: None.
    [[nodiscard]] ProxyStatus proxy_status(u64 layerId) noexcept;
    /// Pedidos desta sessão de projeto: o selo "Otimizando 42%".
    [[nodiscard]] ProxySummary proxy_summary() noexcept;
    /// Gera de novo (descarta o arquivo) / para de otimizar o vídeo da camada.
    bool regenerate_proxy(u64 layerId) noexcept;
    bool cancel_proxy(u64 layerId) noexcept;
    /// Mídia otimizada em disco (bytes) / apaga tudo e devolve os liberados.
    /// O export continua no original de qualquer jeito.
    [[nodiscard]] u64 proxy_cache_bytes() noexcept;
    u64 clear_proxy_cache() noexcept;

    /// O frame do playhead em RGBA8 sRGB (alfa reto), com o lado maior em
    /// `maxDim`. Captura exata, com qualidade final. Síncrono (espera a GPU).
    [[nodiscard]] Status capture_frame_rgba(u32 maxDim, std::vector<u8>& out, u32& width, u32& height) noexcept;
    /// Capa da Home: políticas da prévia e intermediários na escala da capa.
    /// A captura exata e a exportação mantêm a qualidade final.
    [[nodiscard]] Status capture_preview_frame_rgba(u32 maxDim, std::vector<u8>& out, u32& width, u32& height) noexcept;
    /// CONTA-GOTAS (0.4.5): o quadro do cabeçote como a prévia mostra (o mesmo
    /// contrato de `capture_preview_frame_rgba`), com o efeito `skipEffectId` da
    /// camada `skipLayerId` desligado SÓ nesta captura — a cor que entra nele
    /// (o verde original antes do Chroma Key tirar o fundo). Não mexe no modelo:
    /// sem passo de desfazer, sem revisão nova, sem projeto sujo. `skipLayerId`
    /// 0 (ou efeito que não existe/já desligado) = o quadro da prévia comum.
    [[nodiscard]] Status capture_eyedropper_frame_rgba(u32 maxDim, u64 skipLayerId, u32 skipEffectId,
                                                       std::vector<u8>& out, u32& width, u32& height) noexcept;
    /// A cor (sRGB 0..1, alfa reto) do pixel em (`x`, `y`) px da COMPOSIÇÃO
    /// atual no cabeçote, pelo mesmo quadro do conta-gotas (com `skipLayerId`/
    /// `skipEffectId` como acima). Ponto fora do quadro é preso à borda.
    [[nodiscard]] Status sample_composition_color(f32 x, f32 y, u64 skipLayerId, u32 skipEffectId,
                                                  f32 outRgba[4]) noexcept;

    // --- Correção de cor no modo de edição (0.3.0, EngineColor.cpp) ---------
    /// A "Correção de cor" da camada com o papel `role` (1 Filtro, 2 Ajustar):
    /// a que existe ou uma nova (o Filtro antes do Ajustar). Devolve o id do
    /// efeito; kInvalidIndex = falhou (camada travada, cheia, papel inválido).
    /// Role 3 appends a distinct serial correction node in the existing stack.
    u32 ensure_color_grade(u64 layerId, u32 role) noexcept;
    /// O look `look` (índice dos presets da Correção de cor; −1 = nenhum) na
    /// instância `effectId`: parâmetros e chaves voltam ao padrão (menos papel
    /// e intensidade), o look é escrito e anotado. Um passo de desfazer.
    bool apply_color_look(u64 layerId, u32 effectId, i32 look) noexcept;
    /// Todos os parâmetros da Correção de cor ao padrão (menos papel e intensidade).
    bool reset_color_grade(u64 layerId, u32 effectId) noexcept;
    /// Miniaturas dos looks sobre o quadro do cabeçote: `count` = 1 + nº de
    /// looks (a 0 é o quadro sem look), `width`×`height` RGBA8 sRGB cada, em sequência.
    [[nodiscard]] Status render_color_looks(u32 maxDim, std::vector<u8>& out, u32& width, u32& height,
                                            u32& count) noexcept;
    /// Scopes do quadro do cabeçote (a prévia reduzida a `maxDim`), em valores
    /// de tela: histograma 4×256 (R, G, B, luz), forma de onda colunas×128,
    /// parade 3×colunas×128 e vetorscópio 128×128 (Cb na horizontal, Cr na vertical).
    struct Scopes {
        u32 width = 0, height = 0, columns = 0;
        std::vector<u32> histogram;
        std::vector<u16> waveform;
        std::vector<u16> parade;
        std::vector<u16> vectorscope;
    };
    [[nodiscard]] Status compute_scopes(u32 maxDim, Scopes& out) noexcept;

    // =========================================================================
    // Plugins de efeito (docs/plugins/README.md)
    //
    // Um plugin acrescenta UM efeito ao catálogo, na categoria "Plugins", com a
    // chave `plugin.<id>`: o projeto o salva como um embutido. Sem o plugin, a
    // instância e os valores ficam no projeto (efeito desconhecido, não
    // desenha); instalar de novo o faz voltar.
    // =========================================================================
    /// Instala um `.aureaplugin` (ZIP com plugin.json) ou um `.fs` (ISF 2.0).
    /// Confere, compila (glslang + o backend ativo), desenha um quadro de teste
    /// em 256×256 (teto de 250 ms) e registra. Mesmo id com versão igual ou
    /// mais nova substitui. Devolve o id; na recusa, `status().detail()` traz a
    /// mensagem para a pessoa (com arquivo:linha nos erros de shader).
    [[nodiscard]] Result<std::string> install_plugin(const char* path) noexcept;
    /// Os plugins da pasta, com nomes/descrições por idioma, a chave do efeito
    /// e, nos que não carregaram, o motivo.
    [[nodiscard]] std::vector<plugins::PluginInfo> list_plugins() const;
    /// `list_plugins` em JSON (o formato das pontes; docs/plugins/README.md).
    [[nodiscard]] std::string plugins_json() const;
    /// Desinstala (efeito sai do catálogo, a pasta é apagada). Falso = não havia.
    bool remove_plugin(const char* id) noexcept;
    /// Troca a pasta de plugins e carrega o que houver nela (a ponte do iOS
    /// chama depois de subir o motor). Vazio = sem plugins.
    void set_plugin_directory(const char* path) noexcept;
    [[nodiscard]] std::string plugin_directory() const;
    /// Modo seguro: os plugins ficam fora do catálogo e nada deles roda. Liga
    /// sozinho depois de duas aberturas seguidas que caíram (`mark_plugins_healthy`).
    [[nodiscard]] bool plugins_safe_mode() const noexcept;
    [[nodiscard]] bool plugins_safe_mode_automatic() const noexcept;
    void set_plugins_safe_mode(bool on) noexcept;
    /// O app abriu e ficou de pé: esta sessão não conta como queda.
    void mark_plugins_healthy() noexcept;

    // Criar plugin no app (plugins/PluginCreator.hpp, src/engine/EnginePluginCreator.cpp).
    // O rascunho é uma pasta comum de plugin (plugin.json + main.frag); a tela
    // só monta o plugin.json. Respostas em JSON (PluginCreator::report_json).
    /// Modelos por tipo, ícones e os embutidos que entram numa pilha.
    [[nodiscard]] std::string plugin_creator_info() const;
    /// Confere o rascunho como a instalação confere (manifesto, glslang, backend,
    /// quadro de teste) e desenha a prévia com os padrões sobre a foto/cartela
    /// das prévias de efeito: RGBA8 sRGB de alfa reto, até `width`×`height`.
    /// Nada muda na pasta de plugins nem no catálogo. Sem GPU: só a conferência.
    [[nodiscard]] std::string preview_plugin_draft(const char* folder, u32 width, u32 height, std::vector<u8>& out,
                                                   u32& outWidth, u32& outHeight) noexcept;
    /// Confere o rascunho (sem GPU) e grava o pacote `.aureaplugin` em `outPath`.
    [[nodiscard]] std::string pack_plugin_draft(const char* folder, const char* outPath) noexcept;

    // 0.3.4 plugins: interface, scripts e APIs (src/engine/EnginePluginsV2.cpp) --
    // Plugins do formato 2 trazem painéis/ações declarados e um script
    // (AureaScript) com a API de objetos do AUREA no estilo do After Effects.
    // As chamadas BLOQUEIAM (o script roda na thread de quem chama): a
    // interface chama de uma thread de trabalho com pilha grande. Toda
    // resposta é JSON (docs/plugins/README.md, "API do motor").
    /// Lê um pacote sem instalar (a folha de consentimento mostra o que ele pede).
    [[nodiscard]] std::string inspect_plugin(const char* path) noexcept;
    /// Liga/desliga a interface e o script do plugin (o efeito, se houver, fica).
    bool set_plugin_enabled(const char* id, bool on) noexcept;
    /// Permissões concedidas pela pessoa (plugins::kPerm*).
    bool set_plugin_permissions(const char* id, u32 granted) noexcept;
    /// Chama a função `function` do script com `argsJson` (lista JSON). Uma ação
    /// de desfazer por chamada. `locale` = idioma do app ("pt-BR", "en"...).
    [[nodiscard]] std::string plugin_call(const char* id, const char* function, const char* argsJson, const char* locale) noexcept;
    /// A pessoa mexeu num controle (`kind` = "click" | "change" | "select").
    [[nodiscard]] std::string plugin_event(const char* id, const char* control, const char* kind, const char* valueJson,
                                           const char* locale) noexcept;
    /// O painel abriu (chama o onOpen dele).
    [[nodiscard]] std::string plugin_open_panel(const char* id, const char* panel, const char* locale) noexcept;
    /// Estado dos controles (vale durante uma chamada: progresso).
    [[nodiscard]] std::string plugin_state(const char* id) noexcept;
    [[nodiscard]] std::string plugin_console(const char* id) noexcept;
    void plugin_clear_console(const char* id) noexcept;
    /// Para a chamada em andamento do plugin (qualquer thread).
    void plugin_cancel(const char* id) noexcept;
    /// Recarrega o script (depois de um erro na carga).
    void plugin_reload(const char* id) noexcept;
    /// Rede, área de transferência e seletor de arquivos da plataforma. O motor
    /// confere a permissão e o domínio antes de chamar.
    void set_plugin_host_io(plugins::HostIO io) noexcept;

    /// A PRÉVIA DE UM EFEITO (Fase 7.3): o efeito, com os valores padrão, sobre
    /// a cartela de demonstração. RGBA8 sRGB de alfa reto. Não depende de
    /// projeto nem de composição aberta — o navegador de efeitos existe antes
    /// de qualquer camada. `NotImplemented` = efeito sem prévia de um quadro.
    /// Foto de base das prévias de efeito (RGBA8 sRGB). O app manda uma vez.
    bool set_effect_preview_source(const u8* rgba, u32 width, u32 height) noexcept;
    [[nodiscard]] Status render_effect_preview(u32 typeId, u32 width, u32 height, std::vector<u8>& out,
                                               u32& outWidth, u32& outHeight) noexcept;
    /// PRÉVIA ANIMADA de um efeito: `frames` (12..16) quadros antes/depois,
    /// concatenados em `out` (RGBA8 sRGB de alfa reto, `outWidth`×`outHeight`
    /// cada), sobre a cena `scene` (EffectPreviewScene: 0 foto, 1 cartela,
    /// 2 formas, 3 baixa luz). Mesmo teto de lado da prévia estática. `Busy` =
    /// o preview do editor está com a GPU (a UI tenta de novo com recuo); o
    /// mutex de render é solto entre os quadros.
    [[nodiscard]] Status render_effect_preview_sequence(u32 typeId, u32 width, u32 height, u32 frames, u32 scene,
                                                        std::vector<u8>& out, u32& outWidth, u32& outHeight,
                                                        u32& outFrames) noexcept;

    /// Nunca espera o render: com o modelo preso devolve o que o último quadro publicou.
    [[nodiscard]] EngineStatus read_status() noexcept;
    /// Tempos por passe na GPU: cada um espera o anterior terminar, então só valem
    /// com o painel de desempenho aberto. O total do quadro continua medido.
    void set_detail_gpu_timers(bool enabled) noexcept { detailGpuTimers_.store(enabled, std::memory_order_relaxed); }
    /// O cabeçote em quadros FRACIONÁRIOS, estimado para agora a partir do último quadro
    /// preparado. A timeline anda a cada vsync em vez de pular quadro a quadro. Sem lock.
    [[nodiscard]] f64 playhead_precise() const noexcept;
    [[nodiscard]] EngineTelemetry read_telemetry() noexcept;
    /// Complete preview-cache intervals for the current composition. Absolute
    /// [start, end) frame pairs; returns pairs copied (at most 30), without a GPU wait.
    [[nodiscard]] u32 copy_preview_buffer_ranges(i64* outPairs, u32 capacityRanges) noexcept;
    /// Bits: depth working=1, foreground working=2, depth failed=4, foreground failed=8.
    [[nodiscard]] u32 local_ai_status() noexcept;

    void fill_status(bridge::EngineStatusPOD& out) noexcept;
    void fill_telemetry(bridge::TelemetryPOD& out) noexcept;
    void fill_perf(bridge::PerfPOD& out) noexcept;
    void fill_export_progress(bridge::ExportProgressPOD& out) const noexcept;

    // =========================================================================
    // Consultas (somente leitura, para a UI)
    // =========================================================================
    u32 query_layers(bridge::LayerRow* out, u32 capacity,
                     char* outNameBlob, u32 nameBlobCapacity) noexcept;
    u32 query_keyframes(u64 layerId, bridge::KeyframeRow* out, u32 capacity) noexcept;
    struct KeyframeNavigation {
        u32 visibleCount = 0;
        u32 flags = 0;           // 1 key here, 2 previous, 4 next, 8 easing segment, 16/32 key hidden before/after the clip
        i64 localFrame = 0;
        i64 previousFrame = 0;   // composition frame; valid only with flag 2
        i64 nextFrame = 0;       // composition frame; valid only with flag 4
        i64 segmentStart = 0;    // local frame; valid only with flag 8
        i64 segmentEnd = 0;      // local frame; valid only with flag 8
    };
    /// Visible keys on one track, with the same inclusive clip-end anchor rule
    /// as query_keyframes. Previous/next are strict. A segment uses every key of
    /// the property and exists when at least one endpoint is inside the clip
    /// (relatório #31: one key hidden by a trim still has an editable curve).
    bool query_keyframe_navigation(u64 layerId, u32 property, u32 effectIndex, u32 paramIndex,
                                   i64 compositionFrame, KeyframeNavigation& out) noexcept;
    /// Transport arrows choose the strict nearest event in composition time.
    /// With layerId=0 (or a stale id), only composition markers participate.
    /// A valid layer adds all its visible keys, including the clip-end anchor.
    /// False means there is no event in that direction; the UI stays put.
    bool query_timeline_navigation(u64 layerId, i64 compositionFrame, i32 direction,
                                   i64& targetFrame) noexcept;
    /// Seek a transport event within the composition, even after the last clip.
    /// Regular scrubbing/seek and content-bounded playback retain their limits.
    bool seek_timeline_event(i64 compositionFrame) noexcept;
    /// Keyframes de TODAS as camadas da composição atual numa consulta só (a
    /// timeline relê a cada `modelRevision`: um travamento do modelo e uma
    /// travessia de JNI em vez de uma por camada). Ordem de query_layers
    /// (frente → fundo); `outIndex[i]` diz de que camada e quantos, e as
    /// linhas vêm concatenadas em `out`. Devolve o TOTAL de keyframes e põe em
    /// `outLayers` o total de camadas; se não couber (total > capacity ou
    /// camadas > layerCapacity) nada é escrito e a UI cresce os buffers.
    u32 query_all_keyframes(bridge::KeyframeIndexRow* outIndex, u32 layerCapacity,
                            bridge::KeyframeRow* out, u32 capacity, u32* outLayers) noexcept;
    /// Miniatura da layer no instante `timelineFrame` (RGBA8 sRGB, `height`
    /// linhas). Devolve os bytes escritos, ou 0 se ainda não está pronta (o
    /// pedido fica na fila; `thumbnailGeneration` no status avisa quando
    /// chegar). `outWidth` recebe a largura.
    u32 query_thumbnail(u64 layerId, i32 timelineFrame, u32 height, u8* out, u32 capacity,
                        u32* outWidth) noexcept;

    /// Composição atual: id empacotado e ajustes (tamanho, fps, duração em
    /// frames, fundo RGBA linear). false = sem projeto.
    [[nodiscard]] i64 query_export_duration(bool trimToContent = true) noexcept;
    /// O projeto usa motion blur (composição ligada e alguma camada com ele,
    /// em qualquer composição): a tela só fala de "menos amostras" se usa.
    [[nodiscard]] bool query_export_uses_motion_blur() noexcept;
    bool query_composition(u64& id, u32& width, u32& height, f64& fps, i64& durationFrames,
                           f32 background[4]) noexcept;
    /// Teto de tamanho de composição do aparelho, como lado maior × lado
    /// menor (a mesma regra com que CompositionSetSize recusa).
    void composition_size_cap(u32& longSide, u32& shortSide) const noexcept;

    /// Detalhe de uma camada no playhead. false = camada não existe.
    bool query_layer_detail(u64 layerId, bridge::LayerDetailPOD& out) noexcept;

    // --- 18/12/2026 (otimização geral): consultas da UI num lock só ---------------
    /// Bits de `hit_test_layers`.
    static constexpr u32 kHitIncludeLocked = 1u;   ///< travada também é alvo
    static constexpr u32 kHitIgnoreOpacity = 2u;   ///< não pula opacidade ≤ 1 %
    /// A camada de CIMA no ponto (px da composição), com a regra do toque no
    /// palco das duas telas: visível, não é áudio, `startFrame <= frame <
    /// endFrame`, travada só com kHitIncludeLocked, opacidade > 1 % (salvo
    /// kHitIgnoreOpacity) e o ponto dentro dos cantos de `query_layer_detail`
    /// (ou do retângulo do transform 2D quando o motor não deu cantos), com
    /// `slack` px de folga. Sem acerto e `fallbackSlack >= 0`, repete com essa
    /// folga (mesma ordem). `only`/`onlyCount`: só essas camadas (nullptr =
    /// todas). Devolve o id ou 0. Uma travessia, um lock.
    u64 hit_test_layers(f32 x, f32 y, f32 slack, f32 fallbackSlack, i32 frame, u32 flags,
                        const u64* only, u32 onlyCount) noexcept;
    /// `query_layer_detail` de várias camadas num lock só. `out[i]` zerado
    /// (id 0) quando a camada não existe. Devolve quantas existiam.
    u32 query_layer_details(const u64* ids, u32 count, bridge::LayerDetailPOD* out) noexcept;
    /// Revisão dos keyframes da composição aberta: só sobe quando as linhas de
    /// `query_all_keyframes` de alguma camada mudam (ou camadas entram, saem ou
    /// trocam de ordem). Arrastar o que não tem keyframe não a muda.
    u64 keyframes_revision() noexcept;
    /// Como `query_all_keyframes`, mas só escreve as linhas das camadas que
    /// mudaram depois de `sinceRevision` (0 = todas). O índice vem completo, na
    /// ordem de query_layers; `outIndex[i].reserved` = 1 quando as linhas
    /// daquela camada vieram (concatenadas em `out`). `outRevision` recebe a
    /// revisão atual: igual a `sinceRevision` = nada mudou e nada foi escrito.
    /// Devolve o total de linhas que vêm; se não couber (ou camadas >
    /// layerCapacity) nada é escrito e a UI cresce os buffers.
    u32 query_keyframes_since(u64 sinceRevision, bridge::KeyframeIndexRow* outIndex, u32 layerCapacity,
                              bridge::KeyframeRow* out, u32 capacity, u32* outLayers, u64* outRevision) noexcept;
    /// Sobe a cada mudança do modelo, MENOS as que só mexem no transform de uma
    /// camada (mover/escalar/girar/âncora/opacidade/inclinar no palco, também
    /// pelo Auto-Key). A UI relê painéis de conteúdo (material, partes,
    /// efeitos) por ela; o keyframe que o transform cria sobe a dos keyframes.
    u64 content_revision() const noexcept { return contentRevision_.load(std::memory_order_acquire); }
private:
    /// Corpo de `query_layer_detail` (modelMutex_ já preso).
    bool query_layer_detail_locked(u64 layerId, bridge::LayerDetailPOD& out) noexcept;
    /// Recalcula as assinaturas de keyframe das camadas sujas (modelMutex_).
    void refresh_keyframe_revisions_locked() noexcept;
    struct KeySignature { u64 hash = 0; u32 count = 0; u64 revision = 0; };
    std::unordered_map<u64, KeySignature> keySigs_;   ///< camada → assinatura das linhas
    std::vector<u64> keyOrder_;                       ///< ordem da última travessia completa
    std::vector<u64> keyDirtyLayers_;                 ///< sujas desde a última leitura
    std::vector<bridge::KeyframeRow> keyScratch_;
    std::vector<bridge::LayerDetailPOD> hitScratch_;
    const void* keyComp_ = nullptr;
    const void* keyProject_ = nullptr;
    u64 keyRevision_ = 0;
    bool keyDirtyAll_ = true;
    /// Camada que o comando em aplicação muda SOZINHA (0 = qualquer uma pode mudar).
    u64 keyScopeLayer_ = 0;
    /// O comando em aplicação só mexe no transform (não sobe contentRevision_).
    bool contentNeutralScope_ = false;
    std::atomic<u64> contentRevision_{1};
private:
    /// Caller holds modelMutex_. Sources retained for undo share this CPU quota.
    bool apply_motion_blur_settings_locked(Composition& comp, const MotionBlurSettings& settings) noexcept;
    [[nodiscard]] u64 source_asset_room_locked() const noexcept;
    /// Acquire BEFORE modelMutex_; slow imports must not overlap their peaks.
    std::recursive_mutex sourceImportMutex_;
    /// GIF/WebP animado já decodificado → pré-composição em loop (sourceImportMutex_ tomado).
    Result<u64> import_frame_stack(u64 room, u64 session, CompositionId composition, const std::string& expansion,
                                   const char* name, const char* fallbackTitle, int w, int h,
                                   psd::FrameStack&& stack) noexcept;
    Status ensure_text3d_layout(Layer& layer) noexcept; // modelMutex_ held; caller owns undo.
    Status set_text3d_impl(u64 layerId, const scene3d::Text3DSpec& spec, bool resetMetalFinish) noexcept;
    Result<u64> replace_layer_image_impl(u64 layerId, const u8* rgba, u32 width, u32 height, const char* name,
                                         const char* sourcePath, u8 orientation, usize rowBytes, ImagePixels* owned) noexcept;
    void refresh_plugin_refs_locked(const std::vector<plugins::PluginInfo>& installed);
    Status set_image3d_impl(u64 layerId, const scene3d::Image3DSpec& spec) noexcept;
    /// Material metálico sem ambiente na cena sai preto: liga o estúdio de cromo.
    void light_metal_preset(u64 layerId, u32 preset) noexcept;
    std::atomic<i32> lastText3dStatus_{0};
    /// Terreno 3D: asset criado pelo gesto em curso (reescrito no lugar pelas
    /// chamadas `continuing`) e a altura que o pincel Achatar busca.
    AssetId terrainGestureAsset_{};
    u64 terrainGestureLayer_ = 0;
    f32 terrainFlattenTarget_ = 0.5f;
    /// Cada edição de texto 3D guarda uma malha nova e a anterior fica para o
    /// desfazer. Sem espaço: solta as malhas de texto 3D que nenhuma camada (nem
    /// a área de transferência) usa — a receita continua no asset e
    /// restore_text3d_models_locked as refaz se o desfazer/refazer religar.
    /// modelMutex_ held. Devolve quantas soltou.
    u32 release_unused_text3d_models_locked() noexcept;
    /// Espaço para malhas de texto 3D: o normal mais uma folga só delas.
    [[nodiscard]] u64 text3d_room_locked() const noexcept;
    /// Bytes da malha que a edição troca, se nada mais usa essa malha (0 se não).
    [[nodiscard]] u64 replaced_text3d_bytes_locked(AssetId scene) const noexcept;
    /// Refaz da receita a malha de texto 3D que uma camada usa e que não está
    /// em memória (solta acima). modelMutex_ held.
    void restore_text3d_models_locked() noexcept;
    [[nodiscard]] bool supports_text_animation(const Layer& layer) const noexcept;
    /// Camada de forma 3D (receita aurea-shape3d:). As partes já são nós
    /// próprios: não há preparo como o ensure_text3d_layout. modelMutex_ held.
    [[nodiscard]] bool is_shape3d_layer(const Layer& layer) const noexcept;
    /// Forma 3D Nuvem: a única camada que aceita o efeito "Nuvem 3D" (Cloud3D.hpp).
    [[nodiscard]] bool is_cloud_layer(const Layer& layer) const noexcept;
    bool fill_layer_detail_locked(u64 layerId, bridge::LayerDetailPOD& out) noexcept;
public:
    u32 query_curve(u64 layerId, u32 property, i32 startFrame, i32 endFrame,
                    f32* outValues, u32 sampleCount) noexcept;
    u32 query_track_curve(u64 layerId, u32 property, u32 effectIndex, u32 paramIndex,
                          i32 startFrame, i32 endFrame, f32* outValues, u32 sampleCount) noexcept;
    bool query_keyframe_easing(u64 layerId, u32 property, u32 effectIndex, u32 paramIndex,
                               i32 frame, f32* out4, u8* outPower = nullptr) noexcept;
    /// Curva LIVRE do trecho que sai do keyframe em `frame` (animation/FreeEase.hpp):
    /// `points6` = [x, y, inX, inY, outX, outY] × `count`. O motor higieniza
    /// (pontas em (0,0)/(1,1), x crescente, alças dentro do trecho), põe o
    /// keyframe em Interpolation::FreeCurve e, com `linkAxes`, leva a mesma
    /// curva aos eixos irmãos com keyframe no mesmo instante. Um passo de
    /// desfazer (junta-se ao gesto aberto, como as outras edições de curva).
    /// Falso = trilha/keyframe inexistente, camada travada ou trilha sem Track
    /// (forma, malha, caminho da máscara, texto-fonte).
    bool set_keyframe_free_ease(u64 layerId, u32 property, u32 effectIndex, u32 paramIndex,
                                i32 frame, const f32* points6, u32 count, bool linkAxes) noexcept;
    /// Os pontos da curva livre do trecho (no formato acima); devolve quantos
    /// pontos escreveu (0 = o trecho não é livre). `capacity` em pontos.
    u32 query_keyframe_free_ease(u64 layerId, u32 property, u32 effectIndex, u32 paramIndex,
                                 i32 frame, f32* out6, u32 capacity) noexcept;
    /// Waveform da camada: `count` baldes a partir do frame `startFrame` da
    /// timeline (fracionário), `framesPerBucket` frames cada; valor u8 com
    /// energia + batida (ver audio::WaveformCache). Devolve os baldes escritos,
    /// 0 = a camada não tem som. Baldes ainda em cálculo saem 0 e o status
    /// (`thumbnailGeneration`) muda quando chegam.
    u32 query_waveform(u64 layerId, f64 startFrame, f64 framesPerBucket, u32 count, u8* out) noexcept;

    /// Tipos de efeito disponíveis.
    u32 query_effect_catalog(bridge::EffectCatalogRow* out, u32 capacity,
                             char* blob, u32 blobCapacity) noexcept;
    /// 1.1.5: quantas linhas e quantos bytes de texto `query_effect_catalog`
    /// escreve agora. As interfaces alocam com isto: com buffer fixo (512/1024
    /// linhas, 64 KiB) os ÚLTIMOS do registro — os plugins — sumiam do catálogo.
    void effect_catalog_size(u32& rows, u32& blobBytes) noexcept;
    /// Efeitos aplicados numa layer, na ordem. Efeito AUSENTE (known = 0):
    /// o nome é o id dele (plugin: o id do plugin; efeito do Aurea: a chave;
    /// sem registro: "#<número do tipo>").
    u32 query_layer_effects(u64 layerId, bridge::LayerEffectRow* out, u32 capacity,
                            char* blob, u32 blobCapacity) noexcept;
    /// 1.2.2: de onde vem o efeito AUSENTE `effectId` da pilha (um preset ou
    /// projeto o trouxe e este aparelho não o tem). As interfaces mostram
    /// "Plugin ausente: <id>" / "Efeito ausente: <id>" com Remover e, só no
    /// plugin, Instalar (abre a aba Plugins do navegador de efeitos; instalado,
    /// o efeito volta com os valores guardados).
    static constexpr u32 kMissingEffectNone = 0;      ///< não está ausente (ou não existe)
    static constexpr u32 kMissingEffectBuiltin = 1;   ///< efeito do Aurea fora deste catálogo: só Remover
    static constexpr u32 kMissingEffectPlugin = 2;    ///< plugin não instalado: Remover ou Instalar
    [[nodiscard]] u32 missing_effect_source(u64 layerId, u32 effectId) noexcept;
    /// Parâmetros de um efeito aplicado, com o valor no playhead.
    u32 query_effect_params(u64 layerId, u32 effectId, bridge::EffectParamRow* out, u32 capacity,
                            char* blob, u32 blobCapacity) noexcept;

    /// Curves: canal 0 = RGB, 1..3 = R/G/B. Pontos xy ou amostras da spline.
    u32 query_effect_curve(u64 layerId, u32 effectId, u32 param, u32 channel,
                           bool samples, f32* out, u32 capacity) noexcept;
    /// 0 mover, 1 inserir, 2 excluir, 3 identidade. Retorna índice ou -1.
    /// Ordem, limites e extremos são regras compartilhadas pelo Android/iOS.
    i32 edit_effect_curve(u64 layerId, u32 effectId, u32 param, u32 channel,
                          u32 action, u32 point, f32 x, f32 y) noexcept;
    /// Degradê de um parâmetro de efeito: `out` recebe [posição, r, g, b, a] por
    /// parada (RGBA linear). Retorna quantos floats escreveu.
    u32 query_effect_gradient(u64 layerId, u32 effectId, u32 param, f32* out, u32 capacity) noexcept;
    /// Troca as paradas (5 floats cada, de 2 a 16): ordena, limita a [0, 1] e
    /// entra no desfazer. Regra única para Android e iOS.
    bool set_effect_gradient(u64 layerId, u32 effectId, u32 param, const f32* values, u32 count) noexcept;

    /// Declaração dos parâmetros de um TIPO de efeito, sem precisar de layer:
    /// a ficha do catálogo (nome, tipo, faixa, unidade). `value` sai com o
    /// padrão da declaração e `animated` sai 0 — não há instância por trás.
    u32 query_effect_specs(u32 typeId, bridge::EffectParamRow* out, u32 capacity,
                           char* blob, u32 blobCapacity) noexcept;

    /// Abre/recolhe a SEÇÃO `section` (ordinal 1..N, ParamSection) do efeito no
    /// painel. Estado de apresentação da instância: gravado no projeto (byte
    /// `expanded`), sem passo de desfazer. Devolve false se a seção não existe.
    bool set_effect_section_open(u64 layerId, u32 effectId, u32 section, bool open) noexcept;

    // =========================================================================
    // Seleção
    // =========================================================================
    void set_selection(const u64* layerIds, u32 count) noexcept;
    void clear_selection() noexcept;
    [[nodiscard]] u32 selection_count() const noexcept;
    u32 get_selection(u64* out, u32 capacity) const noexcept;
    [[nodiscard]] bool is_selected(u64 layerId) const noexcept;

    // =========================================================================
    // Export — o MESMO renderer do preview, quadro a quadro, no tempo de saída.
    //
    // `settings.height` é o LADO MENOR pedido (720/1080/1440/2160); a largura
    // sai da proporção da composição (nunca estica). `fps` 0 = o da composição.
    // Roda numa thread própria; o preview fica congelado até terminar.
    // =========================================================================
    [[nodiscard]] Status start_export(const ExportSettings& settings, const char* outputPath) noexcept;
    /// Explicitly restores the checked export document and restarts the normal
    /// exporter at zero, rebuilding decoder/audio/temporal state. No partial
    /// video is reused. The caller supplies a fresh output destination.
    [[nodiscard]] Status restart_export(const char* recoveryPath, const char* outputPath) noexcept;
    [[nodiscard]] Status cancel_export() noexcept;
    /// Testes (0.5.2, E4): segura o renderMutex_ até `release`, como uma prévia
    /// presa no driver, para conferir que a partida do export espera com prazo
    /// e cancelar. `held` fica verdadeiro com o lock na mão.
    void hold_render_lock_for_tests(const std::atomic<bool>& release, std::atomic<bool>* held = nullptr) noexcept;
    /// Testes: o mesmo com a trava do modelo (o render a segura no preparo do quadro).
    void hold_model_lock_for_tests(const std::atomic<bool>& release, std::atomic<bool>* held = nullptr) noexcept;
    /// 0.3.2 (CheckpointManager): PAUSA — interrompe o export (ou a partida dele)
    /// como a suspensão do app faz: o checkpoint fica para o mesmo start_export
    /// continuar. O iOS chama ao ir para segundo plano ainda no "Preparando"
    /// (a GPU não pode ser usada lá). O cancelamento do usuário é cancel_export.
    [[nodiscard]] Status pause_export() noexcept;

    /// Export retomável: um checkpoint do projeto aberto com estas configurações
    /// PEDIDAS (o degrau `safeMode` não conta) que vale a pena continuar — o app
    /// pergunta depois de o processo morrer no meio de um export, e continua no
    /// degrau que o gravou em vez de começar num mais leve. `valid` falso =
    /// nada a continuar (ou já sem progresso entre continuações).
    struct ExportResumeCandidate {
        bool valid = false;
        u32 resumeFrame = 0;
        u32 totalFrames = 0;
        u32 safeMode = 0;
    };
    [[nodiscard]] ExportResumeCandidate export_resume_candidate(const ExportSettings& requested) noexcept;

    struct ExportProgress {
        bool  running = false;
        bool  finished = false;
        Errc  result = Errc::Ok;
        u32   framesTotal = 0;
        u32   framesDone = 0;
        f32   fps = 0.0f;
        u32   etaSeconds = 0;
        char  message[128]{};
        /// Diagnóstico da sessão: média em ms por quadro de cada estágio, medida
        /// na thread que o executa. Com o pipeline sobreposto os estágios correm
        /// juntos — a soma passa do tempo de parede por quadro, e é o esperado.
        f32   decodeWaitMs = 0.0f;   ///< esperando o quadro exato do decoder
        f32   renderMs = 0.0f;       ///< CPU: preparar + gravar + submeter
        f32   readbackMs = 0.0f;     ///< esperando a GPU entregar os planos NV12
        f32   encodeMs = 0.0f;       ///< dentro do sink (write_video)
        f32   audioMs = 0.0f;        ///< mixar + write_audio
        u32   flags = 0;             ///< ExportFlag
        u32   pipelineDepth = 0;     ///< quadros em voo (1 = serial)
        /// Motivo da falha (aurea::ExportFailure, export/ExportRules.hpp): o
        /// código que as telas traduzem; `message` fica para o log. Na bridge
        /// vai nos bits 24..31 de `flags` (kExportFailureShift).
        u32   failure = 0;
    };
    /// Bits de `ExportProgress::flags` (o mesmo valor vai para a UI).
    enum ExportFlag : u32 {
        kExportHardwareEncoder = 1u << 0,   ///< o sink confirmou encoder de hardware
        kExportSoftwareEncoder = 1u << 1,   ///< caiu para encoder de software (mais lento)
        kExportThermalReduced  = 1u << 2,   ///< calor: menos quadros em voo (qualidade igual)
        kExportFrameFallback   = 1u << 3,   ///< algum quadro de vídeo saiu com o decodificado mais próximo
        kExportSafeMode        = 1u << 4,   ///< export no modo de segurança (refeito depois de o encoder travar)
        /// 0.3.2 (CheckpointManager): esta sessão continuou um export interrompido
        /// do último GOP íntegro; `framesDone` começa no quadro de onde continuou.
        kExportResumed         = 1u << 5,
        /// Terminou sem arquivo, mas o MESMO start_export (mesmas configurações e
        /// degrau) continua de um checkpoint — ou, se o encoder recusou o
        /// checkpoint, refaz esta tentativa do zero uma vez — em vez de descer a
        /// escada. Nunca depois de o usuário cancelar.
        kExportResumable       = 1u << 6,
        // Bits 7 e 12: reservados (o Android ainda lê flags antigas neles).
        // Bits 8..11: fase (kExportPhaseShift, export/OfflineFrameQueue.hpp).
        // 0.3.2: reduções que antes só iam para o log (docs/diagnostico/export-engine-2.0.md, 1.3).
        kExportBlurReduced     = 1u << 13,  ///< algum quadro saiu com menos amostras de motion blur que o pedido
        kExportResolutionCapped = 1u << 14, ///< o aparelho não comporta a resolução pedida: saiu no teto dele
        kExportEnvironmentFallback = 1u << 15, ///< a imagem HDR do ambiente 3D não coube: ambiente neutro
        // Bits 16..17: modo de segurança sugerido (kExportRetryShift).
        kExportModelFallback   = 1u << 18,  ///< modelo 3D "Original" não coube: saiu o modelo da prévia
        /// 0.5.2 (E1): algum quadro saiu sem um elemento que não pôde ser
        /// desenhado nesta sessão (modelo 3D que falhou ao subir, recurso que
        /// nunca chegou), como a prévia mostra; antes o export parava nele.
        kExportElementsOmitted = 1u << 19,
        kExportWaitingForDecode = 1u << 20,
        /// 1.1.6: o áudio de uma fonte que nenhum decoder leu saiu mudo, como a
        /// prévia toca (AudioBlockCache::set_silence_unreadable); antes o
        /// export parava com "a mídia não pôde ser lida" em todos os degraus.
        kExportAudioOmitted    = 1u << 21,
        // Bits 16..17: o próximo modo de segurança sugerido quando o export
        // falhou pelo encoder (kExportRetryShift, export/ExportWatchdog.hpp).
    };
    [[nodiscard]] ExportProgress export_progress() const noexcept;
    /// Path-free session evidence, also readable while a codec/provider call stalls.
    [[nodiscard]] std::string export_diagnostics() const noexcept;

    /// Export como IMAGEM (export/ImageEncode.hpp): o quadro do playhead em PNG,
    /// a sequência de PNGs do trecho num .zip ou o GIF animado. O MESMO
    /// renderer e os mesmos quadros exatos do vídeo; progresso e cancelamento
    /// são os do vídeo (`export_progress`, `cancel_export`). Não precisa de
    /// encoder da plataforma.
    [[nodiscard]] Status start_image_export(const ImageExportSettings& settings, const char* outputPath) noexcept;
    /// O plano do export como imagem (dimensões, fps, quadros, alfa) com a
    /// regra do motor — o que a tela Exportar mostra é o que sai.
    [[nodiscard]] ImageExportPlan query_image_export_plan(const ImageExportSettings& settings) noexcept;

    /// Whole current composition at540p in either timeline direction. The
    /// private cache preserves alpha and expires on any content revision.
    [[nodiscard]] Status start_prerender(i32 direction, u64 groupLayer = 0) noexcept;
    void cancel_prerender() noexcept;
    [[nodiscard]] PreRenderProgress query_prerender_progress() noexcept;

    // =========================================================================
    // Pre Render & Pre Export (1.0.2) — src/engine/EnginePreRenderRange.cpp e
    // render/PreRenderPlan.hpp. O painel das duas interfaces só lê e pede.
    //
    // O trecho é da SESSÃO (não vai para o projeto nem para o desfazer) e vale
    // para a composição atual. Qualidade = divisor do tamanho da composição
    // (1 Inteira, 2, 4, 8). Edições que o motor sabe localizar (uma camada
    // sem ninguém olhando para ela em outro instante) só desatualizam os
    // trechos de 8 quadros que tocam: o resto do PreRender continua tocando do
    // cache e o pré-export continua valendo fora delas.
    // =========================================================================
    /// Ações dos botões: 0 Início no cabeçote, 1 Fim no cabeçote, 2 Inteiro
    /// (do começo ao fim do conteúdo), 3 Limpar. false = sem projeto.
    enum PreRenderRangeAction : u32 { kRangeStart = 0, kRangeEnd = 1, kRangeFull = 2, kRangeClear = 3 };
    bool prerender_range_action(u32 action) noexcept;
    /// [in, out) direto (in < 0 ou out <= in limpa).
    bool set_prerender_range(i64 in, i64 out) noexcept;
    [[nodiscard]] PreRenderRangeInfo query_prerender_range() noexcept;
    /// Loop do trecho: a reprodução fica presa nele (a repetição em si é o
    /// loop da reprodução, que a tela liga junto).
    void set_prerender_loop(bool on) noexcept;
    /// A qualidade lembrada da sessão (o painel abre nela).
    void set_prerender_quality(u32 divisor) noexcept;
    /// "Cabe ~Xs" na qualidade e no modo (0 PreRender, 1 pré-export) pedidos,
    /// com o trecho efetivo de agora.
    [[nodiscard]] PreRenderFitInfo query_prerender_fit(u32 divisor, u32 mode) noexcept;
    /// PreRender do trecho efetivo na qualidade pedida (progresso e cancelar:
    /// query_prerender_progress / cancel_prerender).
    [[nodiscard]] Status start_prerender_range(u32 divisor) noexcept;
    /// Pré-export: um MP4 H.264 do trecho efetivo na qualidade pedida, no
    /// cache privado (`<cache>/pre-export`). Usa o export do motor (o encoder
    /// da plataforma); a reprodução depois toca o vídeo.
    [[nodiscard]] Status start_preexport(u32 divisor) noexcept;
    void cancel_preexport() noexcept;
    [[nodiscard]] PreExportStatus query_preexport() noexcept;
    /// Trechos desatualizados ([de, até) em pares) do PreRender (mode 0) ou do
    /// pré-export (mode 1), para a régua. Devolve quantos pares existem.
    u32 query_prerender_dirty(u32 mode, i64* pairs, u32 maxPairs) noexcept;
    /// Bytes do pré-export guardado (a tela de armazenamento soma ao PreRender).
    [[nodiscard]] u64 preexport_disk_bytes() const noexcept;

    // =========================================================================
    // AureaHyper (0.3.2) — aurea/hyper/Hyper.hpp e aurea/hyper/HyperStage.hpp.
    //
    // Unidades: tempo em segundos (f64), tamanhos em pixels, fps em quadros
    // por segundo. Imagens RGBA8 sRGB com alfa reto, linha a linha, sem folga
    // (stride = 4·largura). Nenhuma destas funções pode ser chamada da thread
    // de render do motor; todas aceitam qualquer outra thread (UI incluída nas
    // que dizem "não bloqueia").
    // =========================================================================

    /// O MEDIDOR do aparelho. Sem medição guardada (ou com `remeasure`, ou com
    /// o build do motor / a GPU / o driver diferentes do que está no arquivo)
    /// MEDE: um quadro de FSR 1 480p→1080p na GPU, um tile da rede Lite no
    /// Vulkan (fp16) e na CPU com a conferência do tile contra a referência
    /// (driver que erra cai para o próximo caminho), RAM livre, ABI, GLES3,
    /// NPU (`EngineConfig::hyperNpuAvailable`) e o térmico depois do teste.
    /// O resultado vai para `cacheDirectory/hyper/device-profile.json` e fica
    /// em memória. BLOQUEIA: ~1–10 s quando mede; microssegundos depois.
    /// Thread-safe (serializada por dentro). Durante um export ou um job Hyper
    /// não mede: devolve o guardado, ou um perfil conservador com
    /// `measured == false` (Turbo) se nunca mediu. Nunca falha.
    [[nodiscard]] hyper::DeviceProfile hyper_device_profile(bool remeasure = false) noexcept;

    /// Estimativa do vídeo `sourcePath` (caminho ou "fd:<n>") com `recipe`:
    /// segundos por caminho (índice = hyper::Path; Auto = o escolhido; < 0 =
    /// indisponível neste aparelho), tamanho e fps de saída JÁ limitados pelo
    /// encoder do aparelho (a mesma regra do export) e a memória máxima do
    /// caminho escolhido. Usa o perfil guardado (não mede; sem perfil, conta
    /// com o conservador). Bloqueia só o tempo de abrir o arquivo (sonda do
    /// container, alguns ms). Fonte ilegível = Estimate com seconds todos < 0
    /// e outputWidth 0.
    [[nodiscard]] hyper::Estimate hyper_estimate(const hyper::Recipe& recipe, const char* sourcePath) noexcept;

    /// UM quadro para o deslizador antes/depois: o quadro do vídeo no instante
    /// `seconds` da FONTE (antes = a fonte ampliada por bilinear para o tamanho
    /// de saída; depois = a receita no caminho `path`; Auto = o do perfil).
    /// Motion não muda um quadro parado (o "depois" mostra as outras etapas).
    /// Saída: RGBA8 sRGB `width`×`height` (o tamanho de saída limitado a 1920
    /// no lado maior para caber na tela). BLOQUEIA: decodifica e renderiza
    /// (Turbo ~50–300 ms; Lite/Max até alguns segundos). Recusa (Busy) durante
    /// um export ou job Hyper. Cancelar: não há; é um quadro.
    [[nodiscard]] Status hyper_preview_frame(const hyper::Recipe& recipe, const char* sourcePath, f64 seconds,
                                             hyper::Path path, std::vector<u8>& beforeRgba,
                                             std::vector<u8>& afterRgba, u32& width, u32& height) noexcept;

    /// O JOB DA HOME: um projeto temporário (fora do projeto aberto, que não
    /// muda) com o vídeo `sourcePath` e os efeitos Hyper da receita, passado
    /// pelo export do motor — herda checkpoint/retomada, export em segundo
    /// plano, validação, publicação atômica e progresso honesto. Com etapas
    /// Lite/Max, o grafo Hyper (HyperStage.hpp) roda entre o readback e o
    /// encoder; se uma etapa Turbo vier depois de uma rede (o Motion, por
    /// exemplo, interpola DEPOIS do upscale), o job faz uma segunda passagem
    /// pelo export a partir de um intermediário (apagado no fim).
    ///
    /// Tempo exato: 60 fps (targetFps) mantém a duração e o som; câmera lenta
    /// ×N multiplica a duração por N exatamente e sai SEM som (não esticamos o
    /// áudio; `JobSteps::audioMuted`). Saída limitada pelo encoder do aparelho.
    ///
    /// Não bloqueia: valida, sonda a fonte e devolve; o trabalho corre numa
    /// thread própria. Progresso: `export_progress()` (quadros, ETA, fase; não
    /// cai para "terminado" entre passagens) + `hyper_job_steps()`. Cancelar:
    /// `cancel_export()` (para na hora). Chamar de novo com a MESMA fonte,
    /// receita e saída depois de o app morrer continua do que já estava pronto
    /// (passagens validadas e o checkpoint do export). InvalidState se já há
    /// um export/job rodando.
    [[nodiscard]] Status start_hyper_job(const char* sourcePath, const hyper::Recipe& recipe,
                                         const char* outputPath) noexcept;

    /// Os passos do job (quais existem, quais terminaram, o atual). Não
    /// bloqueia (cópia sob uma trava curta). Sem job: `active == false`.
    [[nodiscard]] hyper::JobSteps hyper_job_steps() const noexcept;

    // =========================================================================
    // Acesso de baixo nível (testes e painel de debug)
    // =========================================================================
    [[nodiscard]] const DeviceCapabilities& caps() const noexcept { return caps_; }
    [[nodiscard]] JobSystem& jobs() noexcept { return jobs_; }
    [[nodiscard]] MemoryManager& memory() noexcept { return memory_; }
    [[nodiscard]] History& history() noexcept { return history_; }
    [[nodiscard]] EffectRegistry& effects() noexcept { return effectRegistry_; }
    [[nodiscard]] GPUBackend* gpu() noexcept { return gpu_.get(); }
    [[nodiscard]] Renderer& renderer() noexcept { return renderer_; }
    /// Fotos na RAM agora, o teto delas e as releituras (testes e diagnóstico).
    [[nodiscard]] ImageCache::Stats image_cache_stats() const noexcept {
        return imageCache_ ? imageCache_->stats() : ImageCache::Stats{};
    }
    [[nodiscard]] MediaManager& media() noexcept { return media_; }
    [[nodiscard]] PlaybackController& playback() noexcept { return playback_; }
    [[nodiscard]] audio::AudioEngine& audio() noexcept { return audio_; }
    [[nodiscard]] CommandQueue& commands() noexcept { return *commandQueue_; }

    /// Executa um comando direto, sem fila. Testes e recuperação de projeto.
    [[nodiscard]] Status apply_command(const Command& cmd, const char* stringData = nullptr) noexcept;

    void debug_feed_frame_stats(const FrameStats& stats) noexcept;

    /// Quanto cada etapa de `initialize` custou nesta execução (§59: abertura
    /// medida, não estimada). Sai uma linha no log e o teste de abertura lê.
    struct StartupTimings {
        f32 jobsMs = 0.0f;       ///< detecção do aparelho + workers
        f32 gpuMs = 0.0f;        ///< backend: instância, dispositivo, cache de pipeline
        f32 rendererMs = 0.0f;   ///< shaders + pipelines pré-aquecidos
        f32 restMs = 0.0f;       ///< fontes, mídia, áudio, miniaturas
        f32 totalMs = 0.0f;
        u32 pipelinesPrewarmed = 0;
    };
    [[nodiscard]] const StartupTimings& startup_timings() const noexcept { return startup_; }

    [[nodiscard]] const std::string& cache_directory() const noexcept { return config_.cacheDirectory; }
    [[nodiscard]] const std::string& documents_directory() const noexcept { return config_.documentsDirectory; }

private:
    explicit Engine(bool registerExpressionInputs);
    [[nodiscard]] ae::ImportReport import_ae_data_impl(const std::string& data, const std::string& fileName,
                                                       u64 targetLayer, bool textAnimatorPro,
                                                       const char* standaloneTitle,
                                                       ae::ProjectImportMedia* sourceMedia = nullptr) noexcept;
    [[nodiscard]] Status apply_command_internal(const Command& cmd, const char* stringData,
                                                bool recordUndo) noexcept;
    /// Divide o orçamento de memória pelas categorias. Chamado na subida e de
    /// novo quando a GPU real chega e muda o orçamento.
    void apply_memory_budgets() noexcept;
    /// Orçamento do processo: o configurado, senão o medido, preso pelo teto
    /// do aparelho (`memoryBudgetCapBytes`) e pelo espaço de endereços.
    [[nodiscard]] u64 process_budget_bytes() const noexcept;
    /// 0.5.3 (P0-7): orçamento do EXPORT — o do processo, no teto do aparelho
    /// (memória total, 32 bits) e no degrau de memória (export/ExportMemory.hpp).
    [[nodiscard]] u64 export_budget_bytes() const noexcept;
    /// Maior lado de textura aceito ao importar modelo 3D — e o MESMO ao
    /// reabrir, senão o quadro muda entre importar e reabrir o projeto.
    [[nodiscard]] u32 model_texture_cap() const noexcept;
    /// A memória da plataforma completada com a medida no início (DeviceCapabilities).
    [[nodiscard]] scene3d::DeviceMemoryHint model_memory_hint(const scene3d::DeviceMemoryHint& fromPlatform) const noexcept;
    /// Opções de import de um modelo com o orçamento do aparelho. `quality` é
    /// a pedida; com `escalate`, sobe para a mais leve que couber (reabrir um
    /// projeto feito num aparelho maior). Devolve a usada em `used`.
    /// `triangleCeiling` (os triângulos guardados no asset): reabrir nunca sai
    /// mais pesado do que o import otimizado saiu, mesmo num aparelho maior.
    [[nodiscard]] scene3d::ImportOptions model_import_options(const std::string& path, scene3d::ModelQuality quality,
                                                              const scene3d::DeviceMemoryHint& memory, bool escalate,
                                                              scene3d::ModelQuality* used = nullptr,
                                                              u32 triangleCeiling = 0) const noexcept;
    /// Snapshot "antes" no histórico, se o comando altera a composição.
    void record_history_locked(CommandType type) noexcept;
    void record_history_locked(const Command& cmd) noexcept;
    [[nodiscard]] static bool mutates_model(CommandType type) noexcept;
    /// Depois de desfazer/refazer: seleção sem layers mortas, fontes de mídia
    /// órfãs fechadas, playback no tamanho novo.
    void after_history_restore_locked() noexcept;
    /// Bug #6 (grupos): desfazer/refazer na composição de FORA pode sumir com o
    /// grupo aberto (desfazer o "agrupar") ou apontá-lo para outra composição
    /// (desfazer o "pôr no grupo"). Sobe até o último nível ainda ligado, para a
    /// timeline nunca ficar numa composição órfã. true = mudou de composição.
    bool repair_comp_stack_locked() noexcept;
    void drain_commands_locked() noexcept;
    [[nodiscard]] Composition* current_composition() noexcept;
    [[nodiscard]] const Composition* current_composition() const noexcept;
    [[nodiscard]] Status recover_device_locked() noexcept;
    [[nodiscard]] Status ensure_gpu_healthy_locked() noexcept;
    // renderMutex_: a failed export may leave a real submission in flight.
    [[nodiscard]] Status poll_export_gpu_locked(u64 timeoutNs = 0) noexcept;
    void drain_capture_target_locked() noexcept;
    void retain_failed_export_gpu_locked() noexcept;
    void render_thread_main() noexcept;
    /// Põe na fila do proxy os vídeos usados pelo projeto (import, abertura,
    /// troca de modo/escala). Só consulta o disco ou gera em segundo plano.
    void queue_project_proxies_locked() noexcept;
    void update_perf(const FrameStats& stats, const RenderTimings& timings,
                     const FrameSnapshot& snap, u64 frameStartNs) noexcept;
    [[nodiscard]] RenderSettings current_render_settings() noexcept;
    struct OffscreenRequest;
    [[nodiscard]] Status render_offscreen_impl(TextureHandle target, u32 width, u32 height, bool asPreview,
                                               u64 expectedGpuGeneration, bool targetPreviewScale,
                                               OffscreenRequest& request) noexcept;
    [[nodiscard]] Status capture_frame_rgba_impl(u32 maxDim, std::vector<u8>& out, u32& width, u32& height,
                                                bool asPreview, u64 skipLayer = 0,
                                                u32 skipEffect = kInvalidIndex) noexcept;
    static const ImagePixels* image_lookup(void* self, AssetId id);
    static void on_frame_ready(void* self);

    [[nodiscard]] AdaptiveResolutionController& adapt() noexcept { return *adaptive_; }

    EngineConfig       config_{};
    StartupTimings     startup_{};
    std::atomic<EngineState> state_{EngineState::Uninitialized};
    Errc               lastError_ = Errc::Ok;
    char               lastErrorDetail_[384]{};
    /// Guarda o último erro (código padronizado + texto sem dado do usuário) e
    /// loga com o nome §115.
    void set_last_error(Status s, const char* context) noexcept;

    // --- Gravação / abertura (Fase 8G) ---------------------------------------
    std::mutex         saveMutex_;              ///< uma gravação por vez
    bool               deferTextMigration_ = false;   ///< o importador do AE liga as trilhas antes de migrar
    u64                projectSession_ = 0;     ///< under modelMutex_; changes on replacement
    /// 1.1.4: o JSON de caption_tracks() da última (sessão, revisão, composição).
    /// A UI pede a lista a cada releitura do modelo; montar todas as palavras
    /// sob o modelMutex_ toda vez segurava a thread de render. modelMutex_.
    struct { u64 session = 0, composition = 0; u32 revision = 0; std::string json; } captionTracksCache_;
    struct ExportRestartGuard {
        u64 session = 0, generation = 0;
        u32 revision = 0;
        CompositionId composition{};
    };
    [[nodiscard]] bool export_restart_matches_locked(const ExportRestartGuard& guard) const noexcept;
    [[nodiscard]] Status load_project_checked(const char* path, ExportRestartGuard* guard, bool light = false) noexcept;
    /// `hyper` (job Hyper, src/hyper/HyperExport.hpp): exporta o projeto que
    /// vem nele em vez do aberto, com o grafo Hyper entre readback e encoder.
    [[nodiscard]] Status start_export_checked(const ExportSettings& settings, const char* outputPath,
                                              const ExportRestartGuard* guard,
                                              const HyperExportOverride* hyper = nullptr,
                                              const PreExportRequest* preExport = nullptr) noexcept;
    [[nodiscard]] Status save_project_impl(const char* path, bool idleOnly = false, bool dirtyOnly = false,
                                           bool* saved = nullptr) noexcept;
    mutable std::mutex saveStatsMutex_;
    SaveStats          saveStats_{};
    /// Remover fundo: os recortes por quadro (prévia + export), salvos ao
    /// lado do projeto como `<projeto>.bgmask` (EngineBgRemove.cpp).
    std::shared_ptr<ai::BgMatteStore> bgStore_;
    void bg_remove_project_opened_locked() noexcept;
    void bg_remove_project_saved(const std::string& path) noexcept;
    /// O arquivo principal do projeto aberto estava ruim (abriu da cópia ou
    /// parcial): a próxima gravação NÃO o gira para `.bak` — senão o lixo
    /// tomaria o lugar do último estado válido. Sob modelMutex_.
    bool               mainFileSuspect_ = false;
    std::atomic<u32>   lastLoadNotice_{0};
    std::atomic<u32>   lastLoadMissing_{0};

    DeviceCapabilities caps_{};
    JobSystem          jobs_{};
    MemoryManager      memory_{};
    History            history_{};
    tracking::RealCameraCapture realCameraPose_;
    RealCameraStatus realCameraState_;
    CompositionId realCameraComp_{};
    LayerId realCameraLayer_{};
    bool realCameraPlaybackStarted_ = false;
    void real_camera_end_locked(bool pause) noexcept;
    [[nodiscard]] Status real_camera_commit_locked() noexcept;
    [[nodiscard]] Layer* real_camera_preview_layer_locked() noexcept;
    EffectRegistry     effectRegistry_{};
    /// Depois do registro: morre antes dele (tira os efeitos que pôs lá).
    std::unique_ptr<plugins::PluginManager> plugins_;
    /// O quadro de teste da instalação: `typeId` sozinho em 256×256, já com os
    /// pipelines prontos. Toma o renderMutex_ (espera o preview soltar a GPU).
    [[nodiscard]] bool plugin_test_render(const EffectRegistry& registry, EffectTypeId typeId, f32& ms,
                                          std::string& error) noexcept;
    /// Memória para compilar um plugin; faltando, solta caches e prévias e mede de novo.
    [[nodiscard]] bool plugin_memory_ready(std::string& error) noexcept;
    // 0.3.4 plugins: runtimes de script (EnginePluginsV2.cpp). shared_ptr: o
    // tipo só é completo lá (o destrutor do Engine não precisa conhecê-lo).
    struct PluginScriptState;
    std::shared_ptr<PluginScriptState> pluginScripts_;
    [[nodiscard]] std::shared_ptr<plugins::PluginRuntime> plugin_runtime_for(const char* id, std::string& error) noexcept;
    [[nodiscard]] std::string plugin_run(const char* id, const std::function<std::string(plugins::PluginRuntime&,
                                         const plugins::PluginRuntime::ApiInstaller&, const plugins::CallHooks&)>& body) noexcept;
    void install_plugin_api(plugins::script::Context& ctx, plugins::PluginRuntime& runtime);
    AdaptiveResolutionController* adaptive_ = nullptr;

    std::unique_ptr<GPUBackend> gpu_;
    u64                pendingExportGpuFrame_ = 0, pendingExportGpuGeneration_ = 0; ///< renderMutex_
    std::atomic<u64>   exportOriginalModelBytes_{0}; ///< extra CPU sources, outside the preview/shared model map
    u64                gpuGeneration_ = 0; ///< under renderMutex_; survives backend/device recreation
    std::atomic<bool>  gpuRecoveryPending_{false}; ///< escrita sob renderMutex_; a thread de render le para tentar de novo
    Renderer           renderer_;
    /// Embrulha a fábrica da plataforma (sequência de imagens no motor). Antes
    /// de media_/thumbs_/audio_: eles usam a fábrica até serem destruídos.
    ImageSequenceFactory sequenceFactory_;
    MediaManager       media_;
    ThumbnailService   thumbs_;
    PlaybackController playback_;
    audio::AudioEngine audio_;
    std::unique_ptr<audio::WaveformCache> waveforms_;
    u32  audioRevision_ = 0;          ///< modelRevision_ do último snapshot de áudio
    const Composition* audioComp_ = nullptr;
    u64  audioGeneration_ = 0;        ///< geração do playback com que o som começou
    /// Liga/desliga o som conforme o playback (play, pausa, seek tocando,
    /// loop, velocidade ≠ 1). Sob o lock do modelo.
    void sync_audio_locked(const Composition& comp) noexcept;
    /// Sobe `modelRevision_` numa edição que não muda o SOM (marcas). O
    /// snapshot de áudio continua valendo: reconstruí-lo tocando descartava o
    /// anel e re-ancorava o relógio mestre (tranco no som e no vídeo). Sob o
    /// lock do modelo.
    void bump_revision_without_audio_locked() noexcept;
    /// Timeline do AE: mover (delta) ou escalar (âncora, fator) a seleção de
    /// keyframes — o corpo de edit_keyframe_selection e scale_keyframe_selection.
    u32 retime_keyframe_selection(u64 layerId, const i64* refs, u32 count, i64 delta, bool remove,
                                  i64 anchor, f64 factor) noexcept;
    /// Apara a composição à área de trabalho (sob o lock do modelo, sem
    /// histórico). `closeMedia` fecha a mídia das camadas que somem.
    bool trim_to_work_area_locked(Composition& comp, bool closeMedia) noexcept;
    static std::string audio_path_resolver(void* self, const std::string& stored);
    FrameScheduler     frameScheduler_;
    FrameSnapshot      snapshot_;

    std::unique_ptr<CommandQueue> commandQueue_;
    std::unique_ptr<Project>      project_;
    std::vector<CompositionId>    compStack_;   ///< caminho da principal até a aberta
    // Cópias para a UI ler SEM a trava do modelo (o render a segura durante o preparo do quadro
    // e a thread da tela esperava por ela: ANR em nativeProjectUiMode). Quem troca o projeto, o
    // modo ou a `compStack_` publica aqui, ainda sob `modelMutex_`.
    std::atomic<u32> pubUiMode_{0};
    std::atomic<u32> pubPrecompDepth_{0};
    void publish_ui_mode_locked() noexcept {
        pubUiMode_.store(project_ ? project_->editor_settings().uiMode : 0u, std::memory_order_release);
    }
    void publish_precomp_depth_locked() noexcept {
        pubPrecompDepth_.store(static_cast<u32>(compStack_.size()), std::memory_order_release);
    }
    // Omega chrome (área 02): modos de visão da prévia (EngineOmegaChrome.cpp; sob modelMutex_).
    u32 omegaViewMode_ = 0;              ///< 0 normal, 1 só as escolhidas, 2 escolhidas a 50 %
    bool omegaPixelPreview_ = false;
    i32 previewSurround_ = -1;   ///< cor em volta da composição (Engine::set_preview_surround)
    /// O último "abaixar com a voz": o volume de antes e o que foi gravado.
    struct DuckMemory { u64 layer = 0; u64 session = 0; Track base; std::vector<Keyframe> result; } duckMemory_;
    std::atomic<bool> audioCleanBusy_{false}, audioCleanCancel_{false};
    std::atomic<f32> audioCleanProgress_{0.0f};
    struct CleanSource;
    Status clean_source_locked(u64 layerId, bool original, CleanSource& out) noexcept;
    AssetId add_clean_asset_locked(const CleanSource& source, const std::string& path, const std::string& name);
    void drop_missing_clean_sound_locked() noexcept;
    u32 previewGuides_ = 0;              ///< set_preview_guides (EngineAeLayers.cpp)
    f32 previewGridSpacing_ = 100.0f;
    u32 previewGridRgb_ = 0xFFFFFF;
    PreviewGridBlend previewGridBlend_ = PreviewGridBlend::Normal;
    std::vector<u64> omegaViewIds_;      ///< ids empacotados, ordenados
    void apply_omega_view_locked(RenderSettings& rs) const noexcept;
    std::unordered_map<u64, std::shared_ptr<const scene3d::HdriPixels>> hdris_;
    bool hdriOpening_ = false;   ///< abrir projeto ainda está lendo os HDRIs (fora de modelMutex_)
    std::unordered_map<u64, std::shared_ptr<const CubeLut>> cubeLuts_;
    struct CameraTrackJob;
    std::unique_ptr<CameraTrackJob> cameraTrack_;
    void join_camera_track() noexcept;
    struct MotionTrackJob;
    std::shared_ptr<MotionTrackJob> motionTrack_;
    void join_motion_track() noexcept;
    /// 1.1.6: tirar a linha do Camera Tracker / do Motion Tracker (EffectRemove)
    /// leva junto a análise guardada na camada e o trabalho dela (cancela o em
    /// curso; esquece o pronto). Com modelMutex_ travado; o passo de desfazer é o
    /// do comando (a camada copiada guarda a análise).
    void forget_camera_track_locked(Layer& layer, u64 layerId) noexcept;
    void forget_motion_track_locked(Layer& layer, u64 layerId) noexcept;
    // 0.3.6 AutoRig 3D (EngineAutoRig.cpp): um trabalho por vez, thread própria.
    struct AutoRigJob;
    std::shared_ptr<AutoRigJob> autoRig_;
    void join_autorig() noexcept;
    bool start_autorig_job(u64 layerId, const rig::AutoRigJoints* edit) noexcept;
    // 0.3.6 Motion Capture (EngineMocap.cpp): a sessão tem trava e atômicos próprios.
    struct MocapSession;
    struct CharacterMotion;
    struct CharacterControl;
    std::shared_ptr<CharacterMotion> character_;   ///< sob modelMutex_
    struct CharacterLive;
    struct CharacterKick;
    CharacterLive* character_live_for(u64 layerId) noexcept;
    std::shared_ptr<CharacterLive> characterLive_;   ///< cabelo ao vivo, sob modelMutex_
    /// Anda a física ao vivo até agora e diz o que a prévia soma. Verdadeiro = ainda se mexe.
    bool character_live_locked(u64 now, LiveHair& out) noexcept;
    bool character_control_locked(u64 layerId, CharacterControl& out) noexcept;
    void write_curve_locked(CharacterControl& c, u32 param, const std::vector<f32>& curve, i64 from, f32 tolerance);
    bool write_motion_locked(CharacterControl& c, const CharacterMotion& m, const character::MotionOptions& options);
    /// `effectId` = kInvalidIndex: usa o rig da camada ou cria um vivo (Aurea Live2D).
    [[nodiscard]] Result<u64> split_character(u64 layerId, u32 effectId, u64* controllerOut, bool alive = true) noexcept;
    /// Onde está o Controle do personagem da camada (character_control_locked).
    bool character_rig_locked(u64 layerId, CompositionId& comp, LayerId& control) noexcept;
    struct CharacterParts;
    std::mutex characterPartsMutex_;                    ///< antes de modelMutex_, nunca depois
    std::shared_ptr<CharacterParts> characterParts_;
    std::mutex mocapMutex_;                       ///< só o ponteiro (nunca segurado no solver)
    std::shared_ptr<MocapSession> mocap_;
    [[nodiscard]] std::shared_ptr<MocapSession> mocap_session() noexcept;
    void set_mocap_preview(u64 layerId, std::shared_ptr<const rig::MocapPreview> preview) noexcept;
    static std::shared_ptr<const scene3d::HdriPixels> hdri_lookup(void* self, AssetId id);
    static std::shared_ptr<const CubeLut> cube_lookup(void* self, AssetId id);
    struct ClipboardMedia {
        u64 session = 0;
        std::unordered_map<u64, Asset> assets;
        std::unordered_map<u64, std::shared_ptr<const Composition>> compositions;
        std::unordered_map<u64, std::shared_ptr<const ImagePixels>> images;
        std::unordered_map<u64, std::shared_ptr<const scene3d::SceneAsset>> models;
        std::unordered_map<u64, std::shared_ptr<const scene3d::HdriPixels>> hdris;
        std::unordered_map<u64, std::shared_ptr<const CubeLut>> luts;
    };
    void capture_clipboard_media_locked(ClipboardMedia& bundle, const std::vector<Layer>& layers);
    void restore_clipboard_media_locked(const ClipboardMedia& bundle, std::vector<Layer>& layers);
    struct Clipboard {
        ClipboardMedia layerMedia, effectMedia;
        f64 layersFps = 0;
        std::vector<std::pair<u64, Layer>> layers;   ///< id original → cópia
        i64 layersAnchor = 0;
        bool hasStyle = false;
        Layer style;
        bool hasTransform = false;
        Layer transform;
        std::vector<EffectInstance> effects;
        std::vector<Track> effectTracks;            ///< EffectParam dos efeitos copiados
        std::vector<TextAnimator> textAnimators;    ///< animadores de texto copiados com os efeitos
        std::vector<Track> textAnimatorTracks;      ///< TextAnimParam deles (effectIndex = posição na cópia)
        i64 effectsBase = 0;                        ///< offset da camada de origem (início dela em tempo local)
        f64 effectsFps = 0.0;                       ///< fps da composição de origem (colar numa pré-comp com outro fps reescala)
        struct Key { TrackProperty property; u32 effectIndex; u32 effectParamIndex; EffectTypeId effectType; Keyframe key; u32 effectOrdinal = 0; };
        struct MeshKey { u32 effectOrdinal; u32 rows; u32 cols; MeshWarpKey key; };
        std::vector<MeshKey> meshKeys;
        std::vector<Key> keys;                       ///< tempo relativo ao instante copiado (0)
        /// Copiar animação: os keyframes de FORMA (morph) da camada vetorial,
        /// por (grupo, caminho), com o tempo relativo como `keys`.
        struct PathKeys { u32 group; u32 path; std::vector<PathKey> keys; };
        std::vector<PathKeys> pathKeys;
        std::vector<LayerAnimator> layerAnimators;   ///< animadores de camada copiados
        std::vector<Track> layerAnimTracks;          ///< trilhas deles (effectIndex = posição na cópia)
    } clipboard_;
    /// Animações prontas do texto copiadas (Edição), com as trilhas.
    struct TextMotionCopy { TextAnimator animator; std::vector<Track> tracks; i64 first = 0, last = 0; };
    std::vector<TextMotionCopy> textMotionClipboard_;
    /// Por AssetId empacotado. Pixels IMUTÁVEIS e compartilhados: trocar uma
    /// imagem cria outro objeto. O export (snapshot offline), o colar e a
    /// recuperação seguram ponteiros, não cópias — copiar todas as fotos do
    /// projeto na largada do export estourava o orçamento ("erro 9") em
    /// projetos com muitas imagens.
    /// 18/12/2026 (200 fotos de uma vez): a foto que pode voltar do arquivo
    /// entra aqui como CABEÇALHO (tamanho, `rgba` vazio, `backing`) e os pixels
    /// moram no `imageCache_`, com despejo LRU. Quem lê `rgba` passa por
    /// `load_image_pixels` (media/ImageCache.hpp), fora da trava do modelo.
    std::unordered_map<u64, std::shared_ptr<const ImagePixels>> images_;
    std::shared_ptr<ImageCache> imageCache_;
    std::atomic<bool> imageThumbWaiting_{false};   ///< uma miniatura espera a foto do cache
    static bool decode_stored_image(const std::string& path, ImagePixels& out, void* self);
    static void on_image_ready(void* self);
    [[nodiscard]] u64 image_texture_budget_bytes() const noexcept;
    /// Guarda os pixels de um asset recém-criado. `stored` = o caminho gravado.
    [[nodiscard]] std::shared_ptr<const ImagePixels> hold_image_locked(ImagePixels&& px, const std::string& stored, bool oriented);
    /// Uma foto do projeto salvo: lida agora enquanto cabe na RAM; depois disso
    /// só o cabeçalho (vem quando aparecer). Fora das travas. nullptr = não abre.
    [[nodiscard]] std::shared_ptr<const ImagePixels> open_saved_image(const std::string& resolved, u32 width, u32 height,
                                                                      bool oriented) noexcept;
    /// O espaço das fotos no cache = o que sobra do terço do orçamento.
    void refresh_image_limit_locked() noexcept;
    // 1.2.0 (relatório #14): ligado em toda importação, não só pelo AureaMCP — um rig de
    // PNGs do tamanho da tela parava na ~34ª peça também importado à mão.
    std::atomic<bool> importTrimTransparent_{true};
    std::atomic<u32> importsTrimmed_{0};
    /// Modelos 3D carregados, por AssetId. Um por asset, qualquer número de
    /// layers (ModelInstance) apontando para ele.
    std::unordered_map<u64, std::shared_ptr<const scene3d::SceneAsset>> models_;
    static std::shared_ptr<const scene3d::SceneAsset> model_lookup(void* self, AssetId id);
    [[nodiscard]] std::string resolve_asset_path(const std::string& stored) const;
    /// resolve_asset_path + o contêiner anterior do iOS (o mesmo religamento da
    /// abertura): a limpeza de armazenamento compara com o arquivo de AGORA.
    [[nodiscard]] std::string resolve_media_for_storage(const std::string& stored) const;
    /// 1.0.2: registra a janela (SourceWindow.hpp) de cada trecho do projeto,
    /// com o caminho gravado e os resolvidos (os decoders abrem por qualquer um).
    void register_source_windows_locked();
    void register_source_window_paths(const std::string& stored, i64 startUs) const;
    [[nodiscard]] u32 caption_count_locked(const Composition& comp, u64 sourceLayer) const noexcept;
    void migrate_echo_to_effect() noexcept;
    [[nodiscard]] std::string store_asset_path(const std::string& absolute) const;
    /// Arquivos de entrada da sequência: pastas listadas, um quadro vira os
    /// irmãos da pasta, um .zip é extraído (EngineImageSequence.cpp).
    [[nodiscard]] Status collect_sequence_inputs(const std::vector<std::string>& paths, std::vector<std::string>& files,
                                                 std::string& preferred, bool& fromArchive) noexcept;
    [[nodiscard]] Result<ImageSequenceProbe> probe_sequence_files(const std::vector<std::string>& paths,
                                                                  ImageSequenceSpec& spec) noexcept;

    /// Modelos do editor: a tabela do som das músicas ligadas.
    struct MockupState;
    std::shared_ptr<MockupState> mockups_;
    void start_mockups() noexcept;
    /// Antes de congelar o projeto para exportar: as músicas ligadas ficam
    /// conhecidas (e calculadas) para quem desenha a cópia congelada.
    void prepare_mockup_music_locked() noexcept;
    LayerId rawPlaybackLayer_{};
    SceneEditorView sceneEditor_{}; ///< modelMutex protected, never serialized (a vista EFETIVA)
    /// 0.4.6: a vista pedida pela cena 3D (set_scene_editor) vence a do palco;
    /// sem ela, vale o modo de vista do AE (`viewMode_`, com a órbita de cada um).
    SceneEditorView workspaceView_{};
    f32 scenePitchLimit_ = 80.0f;   ///< set_scene_view_options (Aurea PC); 80 = o de sempre
    /// Caixa local da camada e a matriz que a leva ao mundo (query_layer_bounds). Com o modelo travado.
    bool scene_layer_box_locked(u64 layerId, Mat4& toWorld, Vec3& lo, Vec3& hi) noexcept;
    bool scene_bounds_locked(const u64* layers, u32 count, Vec3& lo, Vec3& hi) noexcept;
    u32 viewMode_ = 0;
    struct ViewOrbit { f32 yaw, pitch, distance; };
    ViewOrbit viewOrbits_[11]{};
    bool viewOrbitsReady_ = false;
    void apply_scene_view_locked() noexcept;
    std::vector<u64> selection_;
    std::atomic<u32> modelRevision_{1};   ///< a UI relê listas quando muda
    /// Subidas de `modelRevision_` que mudam só um TRECHO da composição atual
    /// (cortar/aparar/mover uma camada sem ninguém olhando para ela em outro
    /// instante). A chave da prévia guardada é `modelRevision_ - isto`: essas
    /// edições não descartam o cache inteiro; o trecho vai em
    /// `pendingPreviewRanges_` (modelMutex) e sai no próximo quadro.
    std::atomic<u32> previewRangeEdits_{0};
    std::vector<std::pair<i64, i64>> pendingPreviewRanges_;
    /// 1.1.4: só as edições que não mudam pixel nenhum (travar, ímã, renomear).
    /// As edições POR TRECHO mudam o quadro em que o cabeçote pode estar: o
    /// quadro ocioso/preparado e a "última prévia completa" usam
    /// `preview_pixel_revision()`, que anda com elas.
    std::atomic<u32> previewNeutralEdits_{0};
    [[nodiscard]] u64 preview_cache_revision() const noexcept {
        return static_cast<u64>(modelRevision_.load(std::memory_order_acquire)
                                - previewRangeEdits_.load(std::memory_order_acquire)) + 1;
    }
    [[nodiscard]] u64 preview_pixel_revision() const noexcept {
        return static_cast<u64>(modelRevision_.load(std::memory_order_acquire)
                                - previewNeutralEdits_.load(std::memory_order_acquire)) + 1;
    }

    // --- Sincronização --------------------------------------------------------
    /// Protege projeto, timeline, playback, seleção e imagens.
    mutable std::mutex modelMutex_;
    std::mutex areaDeepLightMutex_;
    std::atomic<int> areaDeepLightProgress_{-1};
    std::atomic<bool> areaDeepLightCancelled_{false};
    std::mutex statusCacheMutex_;   ///< só o instante de copiar statusCache_
    EngineStatus statusCache_{};    ///< a parte do modelo, do último quadro preparado
    std::atomic<bool> detailGpuTimers_{true};
    std::atomic<i64> pubContentNs_{0};     ///< tempo de conteúdo do último quadro preparado
    std::atomic<u64> pubWallNs_{0};        ///< relógio do aparelho nesse instante
    std::atomic<f32> pubSpeed_{0.0f};      ///< 0 = parado
    std::atomic<f64> pubFps_{30.0};
    void fill_status_model_locked(EngineStatus& st) noexcept;
    ModelImportReport lastModelImport_{};   ///< sob modelMutex_
    std::mutex commandSubmitMutex_; ///< publication vs session replacement; never waits for rendering
    /// Protege backend e renderer (GPU). Nunca adquirido com o do modelo já
    /// preso por outra thread que espere o de render — a ordem é sempre
    /// modelo → render, ou render sozinho.
    std::mutex renderMutex_;
    std::atomic<u32> localAiStatusSnapshot_{0};

    std::thread renderThread_;
    std::mutex wakeMutex_;
    std::condition_variable wakeCv_;
    bool wakeFlag_ = false;
    // Ritmo do preview pelo conteúdo (render_frame(onlyIfChanged)).
    std::atomic<bool> forceRender_{true};     ///< a UI mudou algo / superfície nova
    std::atomic<u64> previewRetryDueNs_{0};   ///< retry de recurso/GPU; uma edição cancela a espera
    std::atomic<u64>  mediaReadyGen_{0};      ///< frames novos do decoder
    i64  lastRenderedFrame_ = -1;
    PreviewIdleKey lastCompletePreview_{};
    /// Medição do transporte (log "perf:"): pedido → primeiro quadro apresentado e o
    /// desvio entre o relógio de áudio e o quadro na tela.
    u64  perfPlayAskNs_ = 0;
    u64  perfSeekAskNs_ = 0;
    i64  perfSeekFrame_ = -1;
    i64  perfDriftSumUs_ = 0;
    i64  perfDriftMaxUs_ = 0;
    u32  perfDriftCount_ = 0;
    PreviewRefill previewRefill_;
    /// renderMutex_: tocando, segura a agulha quando a prévia para de entregar
    /// quadros (Playback.hpp). Sem ele, timeline e imagem se separavam.
    PresentationWatchdog presentWatchdog_;
    PreviewIdleBuffer previewIdle_;          ///< render thread / renderMutex_
    std::atomic<bool> livePreviewGraphActive_{false}; ///< secondary effect-preview early Busy without renderMutex_
    PreviewIdleKey livePreviewGraphKey_{};
    u64 livePreviewGraphPlaybackGeneration_ = 0, livePreviewGraphGpuGeneration_ = 0;
    bool livePreviewGraphPlaying_ = false, livePreviewGraphRefine_ = false;
    void cancel_preview_graph_locked() noexcept;
    [[nodiscard]] bool continue_preview_graph_locked(u64 frameStart, Status& result) noexcept;
    /// 1.0.6: threads da UI esperando o renderMutex_ (lock_render_for_ui);
    /// o pré-aquecimento de pipelines cede o mutex enquanto houver alguma.
    std::atomic<u32> uiRenderWaiters_{0};
    /// Espera o renderMutex_ no máximo `budgetMs`; falso = adiar a operação.
    [[nodiscard]] bool lock_render_for_ui(std::unique_lock<std::mutex>& rl, u32 budgetMs) noexcept;
    static constexpr u32 kUiSurfaceWaitMs = 300;
    void defer_surface_detach() noexcept;
    std::atomic<u64> previewPressureUntilNs_{0}; ///< trim_memory(>= RUNNING_LOW): prévia guardada pausada até aqui
    std::atomic<f32> platformMemoryPressure_{0.0f};
    std::atomic<u64> platformAvailableMemory_{~0ull};
    /// 1.1.6: quando a plataforma mediu `platformAvailableMemory_` (monotonic_ns).
    std::atomic<u64> platformAvailableAtNs_{0};
    /// 0.4.6: só o aviso do SISTEMA (trim_memory). O preparo do export também pausa a
    /// prévia (previewPressureUntilNs_), mas isso não é falta de memória: o
    /// scheduler do export lia aquela pausa como aviso e rodava os primeiros 20 s
    /// de TODO export com um quadro em voo só.
    std::atomic<u64> osMemoryWarningUntilNs_{0};
    std::mutex offscreenRequestMutex_;       ///< one synchronous capture owns prepare through readback
    std::atomic<u32> offscreenReaders_{0};    ///< display/idle work must not steal capture graph or decode targets
    std::atomic<bool> offscreenCancelled_{false}; ///< lifecycle interrupts capture segments before joining ownership
    std::mutex captureRetirementMutex_;      ///< timeout queues cleanup without waiting for render ownership
    TextureHandle pendingCaptureTarget_{};
    GPUBackend* pendingCaptureGpu_ = nullptr;
    u64 pendingCaptureGeneration_ = 0;
    // Protected by modelMutex_. The published packed status is lock-free for UI.
    bool previewBuffering_ = false;
    i64 previewBufferStart_ = 0;
    u64 previewBufferSince_ = 0;
    u32 previewBufferReady_ = 0, previewBufferTarget_ = 0;
    /// Quadros perdidos até o último Play e se a reprodução anterior engasgou
    /// (a pré-render do próximo Play prepara mais quadros).
    u32 previewDroppedAtPlay_ = 0;
    bool previewStuttered_ = false;
    std::atomic<u32> previewBufferStatus_{0};
    u32  lastRenderedRevision_ = 0;           ///< modelRevision_ do último frame desenhado
    u32  incompleteRetries_ = 0;              ///< quadros seguidos com camada pendente
    u64  lastMediaGen_ = 0;
    bool lastIncomplete_ = true;              ///< último frame tinha vídeo faltando/aproximado
    bool lastSkipped_ = false;
    // Refino do preview parado: o AUTO baixa a resolução para manter o ritmo;
    // parado, um quadro na melhor resolução permitida substitui o reduzido.
    bool refinePending_ = false;              ///< último quadro saiu reduzido
    bool refineNow_ = false;                  ///< este quadro é o refino
    u64 refineDueNs_ = 0;                     ///< prazo absoluto; vsync sem mudança não o adia
    /// 0.4.0 "Toque leve" (interaction_draft): grupos de desfazer abertos =
    /// dedo arrastando; o quadro desenhado em rascunho não entra na média do AUTO.
    std::atomic<u32> interactionDepth_{0};
    std::atomic<bool> lastFrameDrafted_{false};
    std::atomic<bool> quickRefine_{false};    ///< UI v2 (teste): set_quick_refine
    std::atomic<bool> splitToTop_{false};     ///< UI v2: set_split_to_top
    std::atomic<f32> newLayerSeconds_{0.f};   ///< UI v2: set_new_layer_seconds (0 = regra de antes)
    bool contentBoundedPlayback_ = false;
    std::atomic<bool> exportWorkAreaOnly_{false};   ///< timeline do AE: exportar só a área de trabalho
    // A paused transport jump may target a project marker after the last clip.
    // Keep that cursor across preview reconfiguration while the marker exists.
    i64 pausedTimelineEventFrame_ = -1;
    u64 pausedTimelineEventSession_ = 0;
    CompositionId pausedTimelineEventComposition_{};
    void configure_playback_locked(const Composition* comp, i64 rawDuration = -1) noexcept;
    i64 new_layer_end_locked(const Composition* comp, const Layer* self, i64 start) const noexcept;
    /// Mídia importada que o modo Edição pôs numa LINHA MAGNÉTICA entra encostada
    /// no fim dela (nunca no cabeçote, que sobreporia os cortes); `length` em
    /// quadros. Devolve se reposicionou. Chamar com `modelMutex_` travado.
    bool place_on_magnetic_line_locked(Composition& comp, LayerId id, i64 length) noexcept;
    [[nodiscard]] i64 navigation_end_locked(const Composition* comp) const noexcept;
    u64  nextFrameDueNs_ = 0;                 ///< quando o playhead muda de frame (tocando)
    std::atomic<bool> renderRunning_{false};
    std::atomic<bool> playingHint_{false};
    std::atomic<bool> surfaceAttached_{false};
    std::atomic<u32>  lastCulledLayers_{0};       ///< telemetria (Fase 8C)
    std::atomic<u64>  renderWakeups_{0};

    SurfaceDesc surface_{};
    std::atomic<u64> pendingSurfaceSize_{0}; ///< UI publishes; render applies between frames
    /// attach/detach adiados porque o export segurava renderMutex_ (ver attach_surface).
    struct PendingSurfaceAttach { void* window = nullptr; u32 width = 0, height = 0; bool valid = false; };
    std::mutex surfacePendingMutex_;
    PendingSurfaceAttach pendingAttach_{};           ///< surfacePendingMutex_
    std::atomic<bool> surfaceDetachPending_{false};
    std::atomic<bool> surfaceOpPending_{false};
    void apply_pending_surface_locked(bool allowAttach = true) noexcept;    ///< renderMutex_

    // --- Métricas ---------------------------------------------------------------
    mutable std::mutex perfMutex_;
    bridge::PerfPOD perf_{};
    struct PlaybackMeasurement {
        u64 lastNs = 0, activeNs = 0, presented = 0, repeated = 0, dropped = 0, epoch = 0;
        u64 rateFrames = 0, lastDecoded = 0, decoded = 0;
        i64 lastPts = -1, lastDuration = 0;
        bool playing = false;
        std::string report;
    } playbackMeasurement_;

    FrameStats lastFrame_{};
    u64 frameCounter_ = 0;
    u64 fpsWindowStartNs_ = 0;
    u32 fpsWindowFrames_ = 0;
    f32 measuredFps_ = 0.0f;
    // Ritmo dos quadros (§145): intervalo entre quadros APRESENTADOS tocando,
    // num anel fixo (sem alocação); percentis recalculados uma vez por janela.
    static constexpr u32 kPacingRing = 128;
    f32 pacingMs_[kPacingRing]{};
    u32 pacingCount_ = 0;
    u32 pacingHead_ = 0;
    u64 lastPresentNs_ = 0;
    f32 pacingP50_ = 0.0f, pacingP95_ = 0.0f, pacingP99_ = 0.0f, pacingStd_ = 0.0f;
    u32 pacingSamples_ = 0;
    void roll_pacing() noexcept;
    // Benchmark offscreen (Fase 8A).
    bool offscreenTimers_ = false;
    OffscreenMeasure offscreenMeasure_{};
    GpuTiming offscreenPasses_[64]{};

    struct ExportContext;
    // Lifecycle operations may arrive from different native/UI worker queues.
    // Workers never acquire this mutex, so joining them while holding it is safe.
    mutable std::mutex exportLifecycleMutex_;
    // Short-lived pointer lock: progress/cancel never wait for encoder startup
    // or for the lifecycle join, only for publication of a new context.
    mutable std::mutex exportContextMutex_;
    mutable std::mutex exportDiagnosticsMutex_;
    std::shared_ptr<ExportDiagnostics> exportDiagnostics_;
    std::unique_ptr<ExportContext> exportCtx_;
    // Native calls may return after watchdog abandonment. Keep at most two
    // sessions until their own workers close the sink and publish their exit.
    std::array<std::unique_ptr<ExportContext>, 2> retiredExports_; ///< lifecycle + renderMutex_
    /// Startup resources held until their submitted GPU fence is terminal.
    std::unique_ptr<ExportContext> pendingExportStartup_; ///< renderMutex_
    // Bound from startup context creation through publication when gated. The pointer lock prevents a
    // public cancellation from racing its scoped removal/context destruction.
    std::atomic<bool>* exportStartupCancel_ = nullptr;
    std::atomic<bool>* preRenderStartupCancel_ = nullptr; // same short context lock
    /// O cancelamento em curso vem da suspensão do app (ou do shutdown), não
    /// do usuário: o checkpoint do export fica para continuar. Limpo no resume.
    std::atomic<bool> exportSuspendCancel_{false};
    /// "Preparando" (hash das fontes do checkpoint): bytes lidos/total, para
    /// export_progress mostrar a preparação andando antes de haver contexto.
    std::atomic<bool> exportPreparing_{false};
    /// 0.5.2 (E4): uma partida de vídeo está entre o lifecycle e a publicação
    /// do contexto. Cancelar nesse trecho marca exportStartCancel_, que a
    /// partida lê nas esperas de antes de o portão de cancelamento existir
    /// (PreRender, primeiro renderMutex_) e copia para o contexto quando ele
    /// nasce. Antes, um Cancelar nesse trecho voltava InvalidState e se perdia.
    std::atomic<bool> exportStarting_{false}, exportStartCancel_{false};
    std::atomic<u64> exportPrepareDone_{0}, exportPrepareTotal_{0}, exportPrepareBeatNs_{0};
    /// Export em andamento: o render do preview não toca na GPU nem nos
    /// decoders (que o export usa em sequência).
    std::atomic<bool> exportActive_{false};
    /// Aviso de memória do sistema durante o export (0.3.0): o estágio pedido
    /// (TrimStage). O renderizador do export é outro objeto e trim_memory não
    /// pode mexer nele no meio de um quadro; a thread do export o atende entre
    /// dois quadros (export_thread_main). 0 = nada pendente.
    std::atomic<u8> exportTrimRequest_{0};
    /// O decoder entregou quadro: acorda o export que espera o quadro exato
    /// (sem dormir 5 ms às cegas por tentativa).
    std::mutex exportWakeMutex_;
    std::condition_variable exportWakeCv_;
    /// Calor (set_thermal): o export reduz quadros em voo, nunca a qualidade.
    std::atomic<bool> thermalDegrade_{false};
    /// Export: um quadro em voo SÓ no calor crítico (Critical/Emergency). Antes
    /// valia a partir de Serious/throttling (thermalDegrade_), e o export de um
    /// aparelho só morno ficava serial o tempo todo.
    std::atomic<bool> exportThermalSerial_{false};
    std::atomic<u32> exportMemoryStep_{0};   ///< 0.5.3: set_export_memory_step
    void export_thread_main() noexcept;
    void export_encoder_main() noexcept;
    /// Reclaims returned workers and bounds retained native sessions before
    /// another export starts. Called after producer join with renderMutex_.
    [[nodiscard]] Status retire_abandoned_export_locked(bool admitNewSession = true) noexcept;
    void image_export_thread_main() noexcept;
    [[nodiscard]] Status start_image_export_internal(const ImageExportSettings& settings, const char* outputPath,
                                                     i32 preRenderDirection, u64 preRenderGroupLayer = 0,
                                                     const PreRenderRangeRequest* preRenderRange = nullptr,
                                                     u64 preRenderGeneration = 0) noexcept;
    /// `error` is published as the progress error (Cancelled for edits/cancel;
    /// the real cause when the producer itself failed).
    void invalidate_prerender(i32 error = static_cast<i32>(Errc::Cancelled), u64 expectedToken = 0,
                              u64 expectedGeneration = 0) noexcept;
    /// exportLifecycleMutex_: a PreRender cancelled by an edit/Cancel keeps its
    /// worker until the current frame returns. A new PreRender waits for it
    /// (bounded, cancellable) instead of failing with "export em andamento".
    [[nodiscard]] Status await_cancelled_prerender_worker(u64 deadlineNs, bool forExport = false) noexcept;
    /// Startup waits that depend on the phone (slow GPU finishing a cancelled
    /// frame, slow flash removing the previous cache). Cancel ends them at once.
    static constexpr u64 kPreRenderStartupWaitNs = 30'000'000'000ull;
    /// Cancela um PreRender em andamento para o export usar o contexto.
    /// true = havia worker de PreRender (o chamador espera ele sair).
    bool cancel_prerender_for_export() noexcept;
    static Status export_too_long_status() noexcept;
    u32 bump_model_revision_locked() noexcept;
    void note_render_epoch_locked() noexcept;
    std::atomic<u64> renderEpochCounter_{1};
    std::atomic<u64> globalRenderEpoch_{1};   ///< RenderSettings::layerFxCacheEpoch
    [[nodiscard]] bool prerender_valid_locked() noexcept; // modelMutex_
    void clear_prerender_gpu_locked() noexcept; // renderMutex_, backend owns deferred destruction
    std::unique_ptr<PreRenderCache> preRenderCache_;
    mutable std::mutex preRenderStateMutex_;
    PreRenderProgress preRenderProgress_{};
    PreRenderCache::Key preRenderKey_{};
    bool preRenderGroup_ = false; // preRenderStateMutex_
    [[nodiscard]] Result<i32> prerender_texture_locked(u64 token, i64 frame, const u16*& pixels) noexcept;
    /// Lote K: quadro da composição do 1º quadro do PreRender (o começo da área
    /// de trabalho, ou 0). O cache guarda quadros a partir dele.
    std::atomic<i64> preRenderFirstFrame_{0};
    std::atomic<u64> preRenderToken_{0};
    std::atomic<bool> preRenderCancel_{false}, preRenderActive_{false};
    struct PreRenderGpuSlot {
        TextureHandle texture{};
        u64 generation = 0, gpuFrame = 0, token = 0;
        i64 time = -1;
    };
    std::array<PreRenderGpuSlot, 2> preRenderTextures_{};
    std::vector<u16> preRenderUpload_;
    /// renderMutex_: início da sequência de quadros que o leitor do PreRender
    /// não entregou TOCANDO (0 = entregando). Passado kPreRenderStallNs, a
    /// prévia volta ao render ao vivo em vez de congelar a imagem.
    u64 preRenderStallSinceNs_ = 0;
    static constexpr u64 kPreRenderStallNs = 250'000'000ull;

    // --- Pre Render & Pre Export (1.0.2, EnginePreRenderRange.cpp) -------------
    /// Livro de edições por trecho (modelMutex_). Uma edição localizada
    /// (`pendingEditScoped_`, posta por apply_command_internal antes de subir a
    /// revisão) mexe só nos trechos dela; o resto mexe em todos.
    prerender::EditLedger editLedger_;
    bool pendingEditScoped_ = false;   ///< modelMutex_
    i64 pendingEditFrom_ = 0, pendingEditTo_ = 0;
    /// Depois de subir a revisão: o PreRender/pré-export com algum quadro
    /// ainda limpo fica (a chave anda junto); sem nenhum, sai.
    void note_model_edit_locked() noexcept;
    /// O quadro do PreRender ainda é o do retrato? (modelMutex_)
    [[nodiscard]] bool prerender_frame_clean_locked(i64 frame) const noexcept;
    /// O trecho efetivo da composição atual (modelMutex_).
    [[nodiscard]] prerender::RangeChoice prerender_range_locked(const Composition& comp) noexcept;
    /// 1.1.6: bytes que o cache do PreRender pode usar agora (o mesmo teto do
    /// painel e do PreRenderCache::begin) e os quadros de w×h que cabem neles.
    [[nodiscard]] u64 prerender_frames_that_fit(u32 width, u32 height) noexcept;
    /// Trecho escolhido da sessão (modelMutex_); vale para a sessão/composição gravadas.
    i64 preRangeIn_ = -1, preRangeOut_ = -1;
    bool preRangeLoop_ = false;
    u32 preRangeDivisor_ = prerender::kDefaultDivisor;
    u64 preRangeSession_ = 0, preRangeComposition_ = 0;
    /// Retrato do PreRender (modelMutex_), válido só para a partida `preRenderSnapshotGeneration_`.
    prerender::EditLedger::Snapshot preRenderSnapshot_;
    u64 preRenderSnapshotSession_ = 0, preRenderSnapshotGeneration_ = 0;
    std::atomic<u64> preRenderGeneration_{0};
    std::atomic<u32> preRenderDivisor_{0};   ///< 0 = o 540p do gesto
    std::atomic<u32> preRenderDirty_{0};     ///< último total de trechos desatualizados lido sob modelMutex_
    /// Bytes por pixel que o cache gravou na última sessão completa (0 = sem medida).
    std::atomic<f64> preRenderMeasuredBpp_{0.0};
    /// Pré-export (preRenderStateMutex_ salvo onde dito).
    struct PreExportState {
        u64 id = 0;
        bool running = false, complete = false;
        i32 error = 0;
        u64 framesDone = 0, framesTotal = 0, bytes = 0;
        i64 in = 0, out = 0;
        u32 width = 0, height = 0, divisor = prerender::kDefaultDivisor;
        f64 fps = 30.0;
        u64 session = 0, composition = 0;
        std::string path;
    };
    PreExportState preExport_;                  ///< preRenderStateMutex_
    prerender::EditLedger::Snapshot preExportSnapshot_;   ///< modelMutex_
    std::atomic<bool> preExportStarting_{false};
    std::atomic<u64> preExportSerial_{0};
    /// Lê o progresso do export do pré-export e fecha a sessão quando terminou.
    void poll_preexport() noexcept;
    void discard_preexport_file(const std::string& path) noexcept;
    [[nodiscard]] Status initialize_offline_export(ExportContext& ctx) noexcept;
    [[nodiscard]] Status prepare_export_resources(ExportContext& ctx) noexcept;
    /// `sourceGraceNs`: quanto esperar as fontes da sessão saírem (1 = só consulta).
    void release_offline_export(ExportContext& ctx, bool retainReadbacks = false, u64 sourceGraceNs = 1) noexcept;
    [[nodiscard]] Status render_export_frame(FrameIndex t, const OffscreenTarget& target, u64& gpuFrame,
                                             bool earlierFrameInFlight = false) noexcept;
    [[nodiscard]] Status wait_export_gpu(u64 gpuFrame) noexcept; // renderMutex_ held by caller
    [[nodiscard]] Status wait_export_gpu_work(ExportContext& ctx, bool replayPendingFrames = false) noexcept; // renderMutex_ held
    [[nodiscard]] Status trim_export_resources(ExportContext& ctx, u8 stage, u32 frame,
                                               bool replayPendingFrames = false) noexcept;
    /// O contexto vem explícito: um worker abandonado (ExportWatchdog.hpp) que
    /// volte depois nunca pode tocar no export SEGUINTE por `exportCtx_`.
    [[nodiscard]] Status write_export_audio(ExportContext& ctx, i64 untilSample) noexcept;
    /// Uma linha no log com o custo do export (telemetria): CPU do 1º quadro e
    /// dos demais, GPU por quadro e os passes mais caros.
    void log_export_profile(ExportContext& ctx) noexcept;
    /// Âncora da camada de texto no centro da caixa atual (depois de editar).
    void recenter_text(Layer& l) noexcept;

    // Omega painel: (área 04) a camada de partida do arrasto de velocidade
    // (src/engine/EngineOmegaLayer.cpp; sob modelMutex_).
    struct OmegaLayerState;
    struct OmegaLayerStateDeleter { void operator()(OmegaLayerState* s) const noexcept; };
    std::unique_ptr<OmegaLayerState, OmegaLayerStateDeleter> omegaLayer_;
    [[nodiscard]] OmegaLayerState& omega_layer_state() noexcept;

    // --- AureaEnchance Image 1.0 (src/engine/EngineImageEnhance.cpp) ---------
    struct ImageEnhanceState;
    struct ImageEnhanceStateDeleter { void operator()(ImageEnhanceState* s) const noexcept; };
    mutable std::once_flag imageEnhanceOnce_;
    mutable std::unique_ptr<ImageEnhanceState, ImageEnhanceStateDeleter> imageEnhance_;
    [[nodiscard]] ImageEnhanceState* image_enhance_state() const noexcept;
    void image_enhance_shutdown() noexcept;

    // --- AureaHyper (src/engine/EngineHyper.cpp) -----------------------------
    struct HyperState;
    struct HyperStateDeleter { void operator()(HyperState* s) const noexcept; };
    std::unique_ptr<HyperState, HyperStateDeleter> hyper_;
    [[nodiscard]] HyperState& hyper_state() noexcept;
    /// cancel_export: o job para na hora (a passagem atual e as próximas).
    bool hyper_cancel_job() noexcept;   ///< true = havia job
    /// shutdown: cancela e espera a thread do job.
    void hyper_shutdown() noexcept;
    /// export_progress durante um job: não "termina" entre passagens.
    void hyper_overlay_progress(ExportProgress& p) const noexcept;
    /// Um export comum começou: o progresso dele não é mais o do último job.
    void hyper_forget_job() noexcept;
    void hyper_job_main() noexcept;
    /// O perfil guardado (memória/disco), sem medir. Nunca bloqueia na GPU.
    [[nodiscard]] hyper::DeviceProfile hyper_cached_profile() noexcept;
    /// Worker do encoder com o grafo Hyper (Engine.cpp): o quadro lido vai
    /// para o grafo e o slot é solto; o que sai do grafo, em ordem, vai para o
    /// sink com o áudio até o fim dele.
    void export_encoder_hyper_loop(ExportContext& ctx) noexcept;
};

} // namespace aurea
