#pragma once

// =============================================================================
//  Aurea / ai / DepthMapService.hpp
//
//  Os mapas de profundidade dos QUADROS-FONTE, calculados uma vez. O preview e
//  o export pedem pela mesma chave (asset + quadro da fonte): o mesmo quadro
//  nunca roda a rede duas vezes enquanto está no cache.
//
//   - Imagem: assíncrona no preview, síncrona no export. O mapa
//     fica no cache — a foto não muda.
//   - Vídeo no preview: nunca bloqueia. O worker mantém o pedido mais recente
//     por fonte numa fila limitada; as fontes se alternam sem fome. O render
//     é acordado quando o mapa fica pronto.
//   - Vídeo no export: bloqueia até o mapa DESTE quadro existir.
//
//  O vídeo é lido por um decoder PRÓPRIO em modo CPU (o do preview entrega
//  buffers de GPU, que a rede não lê), como as miniaturas.
// =============================================================================

#include "aurea/ai/DepthEstimator.hpp"
#include "aurea/ai/ForegroundEstimator.hpp"
#include "aurea/ai/RotoRefine.hpp"
#include "aurea/project/Asset.hpp"

#include <atomic>
#include <condition_variable>
#include <list>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

namespace aurea {
class VideoSourceFactory;
class VideoDecoderBackend;
class FrameRef;
}

namespace aurea::ai {

/// A disparidade de UM quadro-fonte, 256×256, crua (maior = mais perto).
struct DepthMap {
    std::vector<f32> disparity;
    std::vector<u8> foregroundRgb; ///< source guidance, only on raw foreground maps
    f32 p2 = 0.0f;       ///< percentil 2 do próprio quadro
    f32 p98 = 1.0f;      ///< percentil 98 do próprio quadro
    f32 inferenceMs = 0.0f;
};
using DepthMapPtr = std::shared_ptr<const DepthMap>;
using RotoImagePtr = std::shared_ptr<const RotoImage>;

class DepthMapService {
public:
    struct Stats {
        u64 inferences = 0;   ///< vezes que a rede rodou
        u64 hits = 0;         ///< pedidos atendidos pelo cache
        u64 failures = 0;
        f32 lastInferenceMs = 0.0f;
        DepthEstimator::Backend backend = DepthEstimator::Backend::Cpu;
        bool modelLoaded = false;
    };

    explicit DepthMapService(bool foreground = false, bool foregroundGpu = false);
    ~DepthMapService();
    DepthMapService(const DepthMapService&) = delete;
    DepthMapService& operator=(const DepthMapService&) = delete;

    /// Imagem RGB8/RGBA8: assíncrona no preview; export espera o mapa exato.
    [[nodiscard]] DepthMapPtr image(u64 key, const u8* pixels, u32 width, u32 height, u32 stride, u32 channels, bool wait = true);

    /// Quadro de vídeo no instante `targetUs` DA MÍDIA (já na grade da fonte;
    /// `frameUs` = duração de um quadro). `wait` (export) decodifica e infere
    /// aqui mesmo; sem ele, agenda no worker e devolve o que o cache tiver.
    [[nodiscard]] DepthMapPtr video(u64 key, VideoSourceFactory* factory, const Asset& asset, u64 sourceKey,
                                    i64 targetUs, i64 frameUs, bool wait);

    /// Roto Brush: o mapa CRU (probabilidade + RGB da rede) do quadro `index`
    /// da fonte, esperando — mesma chave/cache dos vizinhos da estabilização.
    /// Com `source`, também o quadro na resolução do Refinar borda (lado
    /// maior até `sourceMaxSide`), da MESMA decodificação quando a rede roda.
    [[nodiscard]] DepthMapPtr foreground_video_frame(VideoSourceFactory* factory, const Asset& asset, u64 sourceKey,
                                                     i64 index, f64 fps, RotoImagePtr* source = nullptr,
                                                     u32 sourceMaxSide = 0);
    /// Só o quadro na resolução do Refinar borda (sem rede). Guarda os dois
    /// últimos: a cadeia do Roto pede o atual e o anterior.
    [[nodiscard]] RotoImagePtr source_video_frame(VideoSourceFactory* factory, const Asset& asset, u64 sourceKey,
                                                  i64 index, f64 fps, u32 maxSide);

    /// O que já está no cache, sem pedir nada.
    [[nodiscard]] DepthMapPtr cached(u64 key);
    /// A captured still receives its permanent asset ID only after analysis.
    void store_image(u64 key, const DepthMapPtr& prepared) noexcept;

    /// O mapa de vídeo pronto mais recente desta fonte (chave e instante dele).
    /// No play a rede leva mais que um quadro: quando o mapa do quadro N fica
    /// pronto o preview já pede o N+5, e sem isto nunca havia mapa para mostrar.
    [[nodiscard]] DepthMapPtr latest_video(u64 sourceKey, u64& key, i64& targetUs, i64& frameUs);

    /// Chamado (na thread do worker) quando um mapa agendado fica pronto.
    void set_ready_callback(void (*fn)(void*), void* ctx) noexcept;

    /// Projeto fechado: cache, fila, decoder e rede fora.
    void clear() noexcept;
    /// Pressão de memória: a rede (~66 MB em fp32) e o decoder saem; o cache fica.
    void trim() noexcept;

    [[nodiscard]] Stats stats() const;
    /// 0 idle, 1 working/queued, 2 last requested job failed. Not model readiness.
    [[nodiscard]] u32 activity_state() noexcept;

    // Bugs 0.3.4 (Rotobrush que não inicia): o motivo da última falha e um
    // pedido explícito de nova tentativa. A rede que não carregou não tentava
    // de novo até trocar de projeto, e "propague de novo" nunca funcionava.
    enum Failure : u32 { kFailNone = 0, kFailGeneric = 1, kFailModel = 2, kFailDecode = 3, kFailMemory = 4 };
    [[nodiscard]] u32 last_failure() const noexcept { return lastFailure_.load(std::memory_order_relaxed); }
    /// Ação do usuário (traço, Propagar clipe): a próxima chamada volta a
    /// carregar a rede que falhou. Não espera o worker (só um sinal).
    void retry_failed() noexcept { retryModel_.store(true, std::memory_order_relaxed); }

    static constexpr usize kMaxCached = 48;          ///< ~12 MB de mapas
    static constexpr usize kMaxPending = 16;          ///< bounded fair queue, one latest job per source
    static constexpr u32 kIdleReleaseMs = 30'000;    ///< rede ociosa sai da memória

private:
    friend struct DepthMapCacheTestAccess;
    friend struct DepthMapGpuTestAccess;
    struct Job {
        u64 key = 0;
        Asset asset;          ///< cópia: o modelo pode mudar enquanto decodifica
        u64 sourceKey = 0;
        i64 targetUs = 0;
        i64 frameUs = 0;
        VideoSourceFactory* factory = nullptr;
        std::vector<u8> pixels;
        u32 imageSize = 0;
    };

    void thread_main() noexcept;
    void report_failure(const char* reason) noexcept;
    /// Com `work_` travado: decodifica, infere e guarda. Nulo em falha.
    DepthMapPtr run_video_locked(const Job& job);
    DepthMapPtr run_video_raw_locked(const Job& job, RotoImagePtr* source = nullptr, u32 sourceMaxSide = 0);
    /// Decodifica o quadro do pedido (decoder reaproveitado, sem rede).
    [[nodiscard]] bool decode_locked(const Job& job, FrameRef& frame);
    [[nodiscard]] RotoImagePtr source_locked(const Job& job, u32 maxSide);
    void keep_source_locked(u64 key, u32 maxSide, const RotoImagePtr& image);
    DepthMapPtr run_pixels_locked(u64 key, const u8* pixels, u32 width, u32 height, u32 stride, u32 channels);
    [[nodiscard]] bool ensure_model_locked();
    void enqueue(Job job);
    void insert(u64 key, DepthMapPtr map);
    void publish_latest(u64 sourceKey, u64 key, i64 targetUs, i64 frameUs);
    [[nodiscard]] DepthMapPtr find(u64 key);

    // Cache (mutex_): LRU por chave.
    mutable std::mutex mutex_;
    std::unordered_map<u64, std::list<std::pair<u64, DepthMapPtr>>::iterator> index_;
    std::list<std::pair<u64, DepthMapPtr>> lru_;
    struct Latest { u64 key = 0; i64 targetUs = 0; i64 frameUs = 1; DepthMapPtr map; };
    std::unordered_map<u64, Latest> latest_;   ///< por fonte (sourceKey)
    Stats stats_{};

    // Trabalho (work_): a rede e o decoder só são usados sob este lock.
    std::mutex work_;
    DepthEstimator estimator_;
    bool foregroundMode_ = false;
    bool foregroundGpu_ = false;
    ForegroundEstimator foreground_;
    bool modelFailed_ = false;
    std::unique_ptr<VideoDecoderBackend> decoder_;
    u64 decoderAsset_ = 0;
    VideoSourceFactory* decoderFactory_ = nullptr;
    i64 decoderPts_ = -1;       ///< último quadro que o decoder entregou/pulou
    /// Os dois últimos quadros do Refinar borda (chave do quadro + lado maior).
    struct SourceSlot { u64 key = 0; u32 maxSide = 0; RotoImagePtr image; };
    SourceSlot sourceSlots_[2];

    // Worker (queueMutex_): bounded FIFO, coalescing only the same source.
    std::mutex queueMutex_;
    std::condition_variable wake_;
    std::list<Job> pending_;
    u64 activeKey_ = 0;
    bool hasActive_ = false;
    bool running_ = false;
    std::thread thread_;
    std::atomic<bool> cancel_{false};
    std::atomic<bool> lastJobFailed_{false};
    std::atomic<u32> lastFailure_{0};        ///< Failure (bugs 0.3.4)
    std::atomic<bool> retryModel_{false};    ///< retry_failed (bugs 0.3.4)
    void (*readyFn_)(void*) = nullptr;
    void* readyCtx_ = nullptr;
};

} // namespace aurea::ai
