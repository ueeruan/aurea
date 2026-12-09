// =============================================================================
//  Aurea / media / MediaManager.hpp
//
//  As fontes de mídia abertas do projeto.
//
//  Uma fonte de vídeo POR LAYER (não por asset): duas layers do mesmo arquivo
//  em instantes diferentes com um decoder só fariam o decoder saltar de um
//  instante para o outro a cada frame — um seek por frame. Decoders de hardware
//  são escassos (o sistema dá de 4 a 16), então fontes paradas são fechadas.
//
//  A plataforma entra pela fábrica: MediaCodec no Android, VideoToolbox no iOS,
//  sintética nos testes. O núcleo não sabe qual.
// =============================================================================
#pragma once

#include "aurea/audio/Audio.hpp"
#include "aurea/core/Handle.hpp"
#include "aurea/media/VideoSource.hpp"
#include "aurea/media/PreviewProxy.hpp"
#include "aurea/platform/AddressSpace.hpp"
#include "aurea/project/Asset.hpp"

#include <memory>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

namespace aurea {

/// Informação obtida ao importar (sondagem do arquivo).
struct MediaProbe {
    VideoStreamInfo video{};
    bool hasVideo = false;
    bool hasAudio = false;
    u32 audioSampleRate = 0;
    u32 audioChannels = 0;
    i64 audioDurationUs = 0;
    /// Tamanho do arquivo (0 = a plataforma não soube): com a duração dá o
    /// bitrate que a política do proxy de edição lê (PreviewProxy.hpp).
    u64 fileBytes = 0;
};

class VideoSourceFactory {
public:
    virtual ~VideoSourceFactory() = default;
    /// Lê os metadados do arquivo (sem decodificar). Chamado na importação,
    /// fora do lock do modelo — pode levar alguns ms.
    [[nodiscard]] virtual bool probe(const char* sourcePath, MediaProbe& out) = 0;
    /// Stable source version for disk caches, queried only on a background
    /// worker. Empty means session-only caching (e.g. a cloud-provider stream).
    [[nodiscard]] virtual std::string cache_identity(const char* sourcePath);
    /// Abre um decoder para o asset. `nullptr` quando o arquivo não abre.
    [[nodiscard]] virtual std::unique_ptr<VideoDecoderBackend> open_video(const Asset& asset,
                                                                          MediaPriority priority) = 0;
    /// Abre a trilha de áudio de um arquivo (caminho já resolvido). `nullptr`
    /// = sem áudio ou plataforma sem decoder de áudio.
    [[nodiscard]] virtual std::unique_ptr<audio::AudioDecoderBackend> open_audio(const char* sourcePath) {
        (void)sourcePath;
        return nullptr;
    }
    /// O mesmo, com o decoder de SOFTWARE da plataforma (export refeito depois
    /// de o decoder do aparelho travar). Sem um, o decoder de sempre.
    [[nodiscard]] virtual std::unique_ptr<audio::AudioDecoderBackend> open_audio_software(const char* sourcePath) {
        return open_audio(sourcePath);
    }
};

class MediaManager {
public:
    MediaManager() = default;
    ~MediaManager();

    void set_factory(VideoSourceFactory* factory) noexcept;
    /// Orçamento de quadros decodificados (Fase 8 §12): cada fonte nova liga o
    /// cache dela à categoria DecodedFrames, compartilhada entre as fontes.
    void set_memory(MemoryManager* memory) noexcept;
    [[nodiscard]] VideoSourceFactory* factory() const noexcept { return factory_; }
    PreviewProxyService& proxies() noexcept { return proxies_; }
    const PreviewProxyService& proxies() const noexcept { return proxies_; }

    /// Keeps preview requests on originals while exact captures wait outside
    /// the render lock. Counted because several captures may overlap/cancel.
    class OriginalSourceLease {
    public:
        OriginalSourceLease() = default;
        ~OriginalSourceLease();
        OriginalSourceLease(const OriginalSourceLease&) = delete;
        OriginalSourceLease& operator=(const OriginalSourceLease&) = delete;
        OriginalSourceLease(OriginalSourceLease&& other) noexcept;
        OriginalSourceLease& operator=(OriginalSourceLease&& other) noexcept;
    private:
        friend class MediaManager;
        explicit OriginalSourceLease(MediaManager* owner) noexcept : owner_(owner) {}
        MediaManager* owner_ = nullptr;
    };
    [[nodiscard]] OriginalSourceLease retain_original_sources() noexcept;

    enum class SourceUse : u8 { Required, CutPreroll };
    /// Fonte da layer. Abre fora da thread de render; nula enquanto abre.
    [[nodiscard]] VideoSource* source_for(LayerId layer, AssetId assetId, const Asset& asset,
                                          u64 frameNumber, bool finalQuality = false,
                                          SourceUse use = SourceUse::Required);

    /// Retira fontes ociosas; a fila de encerramento fecha codecs fora do render.
    /// Em 32 bits o prazo da prévia encolhe (address_space::source_idle_frames).
    void collect(u64 frameNumber, u32 idleFrames = 180);

    /// Tocando do cache da prévia ninguém pede quadro às fontes. Sem isto elas pareciam
    /// ociosas, fechavam no meio do trecho e o fim do cache travava reabrindo o codec.
    void keep_sources(u64 frameNumber) noexcept;

    /// Drop cache-exclusive optional CPU prefetch after binding a render's
    /// exact snapshots. Preserves required samples and all external FrameRefs.
    [[nodiscard]] usize reclaim_unused_frames() noexcept;

    /// Preview pressure recovery; avoids restarting settled prefetch requests.
    /// Active decoders and all snapshot/native/borrowed leases are preserved.
    [[nodiscard]] usize reclaim_idle_prefetch_frames() noexcept;

    /// Largura de ponteiro da política de endereçamento (AddressSpace.hpp):
    /// em 32 bits, teto de decoders vivos e prazo de ocioso menor. O build
    /// decide; o teste do host passa 32 para exercitar o ramo do aparelho.
    void set_pointer_bits(u32 bits) noexcept;
    /// 0.5.3: teto de decoders vivos também em 64 bits (0 = sem teto, o padrão).
    /// Mesma regra do teto de 32 bits: acima dele, a fonte OCIOSA há mais tempo
    /// cede o lugar; layers visíveis juntas nunca. Só a prévia do motor define:
    /// o export (OfflineFrameRenderer) tem o próprio MediaManager, sem teto.
    void set_source_cap(u32 cap) noexcept;
    /// 0.5.4 ("coloquei 3 vídeos e alguns não apareciam", iPhone): a prévia
    /// nunca desiste de uma camada visível. Com isto ligado (só o motor liga):
    ///  - open recusado (aparelho sem sessão de decoder livre: proxy, miniatura
    ///    e as outras camadas abrindo juntas) tenta de novo pelo RELÓGIO, não só
    ///    por quadros — parado não há quadro novo —, com espera crescente até
    ///    2 s e sem limite de tentativas; e na hora em que outro decoder fecha;
    ///  - a fonte cujo decoder só falha (VideoSource::Stats::consecutiveFailures)
    ///    é trocada por uma nova (no iOS: AVAsset novo depois de "media services
    ///    reset"/decoder ocupado; no Android: codec novo, que cai no de software
    ///    quando o de hardware é recusado);
    ///  - depois de algumas falhas a fonte original pede o proxy de edição
    ///    (decode menor e, no Android, pelo decoder de software).
    /// O export mantém as regras antigas (o prazo dele decide).
    void set_persistent_retry(bool on) noexcept;
    /// Quando a próxima nova tentativa de uma camada sem decoder vence (relógio
    /// monotônico, ns); 0 = nenhuma pendente. O motor parado agenda um quadro
    /// para essa hora (Engine::render_frame), senão ninguém chamaria source_for.
    [[nodiscard]] u64 next_retry_ns() const;
    /// Fontes (abertas ou abrindo, sem as que falharam) ainda na lista.
    [[nodiscard]] u32 live_sources() const;

    /// Marca a fonte (se já existe) da layer como usada agora, sem abrir nada:
    /// uma camada ainda no seu trecho da timeline mas invisível neste quadro
    /// (opacidade 0, fora da tela) não pode perder o decoder no `collect`.
    void touch(LayerId layer, u64 frameNumber);

    /// Retira a fonte de uma layer sem esperar pelo decoder na thread da UI.
    void close_layer(LayerId layer);
    /// Switch this export decoder instance to a compatible route. An opening
    /// platform decoder can retire in the background while the new one opens.
    [[nodiscard]] bool use_compatible_export_decoder(LayerId layer);
    /// Fecha e espera todas as fontes, inclusive as já retiradas, antes de
    /// substituir/destruir o projeto, a fábrica ou o contexto dos callbacks.
    void close_all();
    /// Release recreatable preview decoders before export opens its own sessions.
    /// Vendor shutdown runs on the retirement worker, with bounded caller wait.
    [[nodiscard]] Status release_preview_for_export(const std::atomic<bool>* cancel, u64 timeoutNs) noexcept;
    /// Fecha tudo esperando no máximo `timeoutNs` pelos decoders (0 = só
    /// confere). false = algum decoder ficou preso dentro da plataforma (driver
    /// que não devolve a chamada): este MediaManager precisa continuar vivo até
    /// ele voltar — chame de novo depois. Nunca espera para sempre.
    [[nodiscard]] bool close_all_for(u64 timeoutNs);

    void suspend_all();
    void resume_all();

    /// Callback de frame pronto, repassado a toda fonte.
    void set_ready_callback(void (*fn)(void*), void* ctx) noexcept;
    /// Prioridade com que os decoders NOVOS são abertos (o export compatível
    /// abre com MediaPriority::ExportSoftwareDecode). Padrão: Preview.
    void set_open_priority(MediaPriority priority) noexcept { openPriority_.store(priority, std::memory_order_relaxed); }
    void prefer_portable_export_sources(bool enabled) noexcept { portableExportSources_ = enabled; }
    /// O mesmo callback, para outro trabalho de fundo que o quadro espera (o
    /// mapa de profundidade de um vídeo) acordar o render do mesmo jeito.
    void ready_callback(void (*&fn)(void*), void*& ctx) const noexcept;

    /// Quadros decodificados por TODAS as fontes desde a criação (entregues e
    /// descartados a caminho do alvo): o sinal de vida do decoder que o export
    /// usa para não dar como perdida a mídia de um decoder lento.
    [[nodiscard]] u64 decode_work() const noexcept { return decodeWork_.load(std::memory_order_acquire); }
    enum class SourceStartup : u8 { Ready, Opening, Failed, Unavailable };
    /// Includes pending promotion/admission; a failed open is distinct from
    /// a ready decoder that has not delivered its frame yet.
    [[nodiscard]] SourceStartup source_startup(LayerId layer, AssetId asset) noexcept;

    struct Stats {
        u32 sources = 0;
        u32 cachedFrames = 0;
        u64 cachedBytes = 0;
        f32 decodeMsAvg = 0.0f;
        f32 lastSeekMs = 0.0f;
        u64 seeks = 0;
        u64 coalesced = 0;
        u64 discarded = 0;
        bool hardwareDecoder = false;
        char decoderName[64] = {};
    };
    [[nodiscard]] Stats stats() const;
    /// Algum abridor da plataforma ainda dentro da chamada de abrir (o que
    /// fechar/destruir teria de esperar)? Não bloqueia.
    [[nodiscard]] bool opening_in_flight() noexcept;

private:
    struct Opening {
        std::unique_ptr<VideoDecoderBackend> decoder;
        std::atomic<bool> ready{false};
        std::thread worker;
        ~Opening() { if (worker.joinable()) worker.join(); }
    };
    struct Entry {
        LayerId layer{};
        AssetId asset{};
        std::string path;
        std::unique_ptr<VideoSource> source;
        std::unique_ptr<Opening> opening;
        u64 lastUsedFrame = 0;
        bool cutPreroll = false;
        bool failed = false;
        u64 failedFrame = 0;   ///< quando o open falhou (nova tentativa depois de um intervalo)
        u32 failures = 0;      ///< tentativas de open que falharam nesta camada
        u64 retryAtNs = 0;     ///< 0.5.4: nova tentativa pelo relógio (set_persistent_retry)
        u64 freeGen = 0;       ///< capacityGen_ quando o open começou: outro decoder fechou desde então?
        /// 1.1.6: peso da fonte no teto de decoders (1 = 1080p30; 4K30 = 4; até 8).
        /// O teto contava fontes: um 4K pesava como um 1080p e o aparelho
        /// estourava o orçamento de macroblocos do codec (Honor: start() preso).
        u32 units = 1;
        /// 0.3.6: a fonte original acompanha o tempo real? (PreviewProxy.hpp)
        DecodeSpeedMonitor speed;
    };

    VideoSourceFactory* factory_ = nullptr;
    MemoryManager* memory_ = nullptr;
    mutable std::mutex mutex_;
    std::vector<Entry> entries_;
    std::vector<LayerId> compatibleExportLayers_;  // guarded by mutex_
    void (*readyFn_)(void*) = nullptr;
    void* readyCtx_ = nullptr;
    std::atomic<MediaPriority> openPriority_{MediaPriority::Preview};
    std::atomic<bool> portableExportSources_{false};
    std::atomic<u64> decodeWork_{0};   ///< decode_work(); as fontes incrementam
    bool suspended_ = false;
    u32 pointerBits_ = kPointerBits;   ///< guarded by mutex_; AddressSpace.hpp
    u32 sourceCap_ = 0;                ///< guarded by mutex_; set_source_cap (0 = sem teto)
    bool persistentRetry_ = false;     ///< guarded by mutex_; set_persistent_retry
    /// +1 a cada fonte retirada que terminou de fechar: uma sessão de decoder
    /// voltou ao sistema e o open recusado pode tentar já.
    std::atomic<u64> capacityGen_{0};
    PreviewProxyService proxies_;
    u32 originalSourceLeases_ = 0; // guarded by mutex_; never cleared by project teardown
    void release_original_sources() noexcept;

    // One retirement worker: a slow platform codec shutdown must not join on
    // the render/UI thread. close_all drains it before factories/callbacks die.
    void retire_locked(Entry&& entry);
    void retire_main();
    void drain_retired();
    mutable std::mutex retireMutex_;   // mutable: next_retry_ns (const) lê o fechamento em curso
    std::condition_variable retireWake_;
    std::deque<Entry> retired_;
    std::thread retireThread_;
    bool retiring_ = false;
    bool retireNotifying_ = false;
    bool retireStop_ = false;
    /// 1.1.6: quando o fechamento atual começou (retireMutex_). Um fechamento
    /// preso no driver (ANR do Honor: MediaCodec preso em onResourceError)
    /// segurava TODO open novo para sempre: prévia preta em todos os projetos.
    /// Passado kRetireStuckNs, os opens voltam (retire_blocks_opens_locked).
    u64 retireSinceNs_ = 0;
    bool retireStuckLogged_ = false;
    [[nodiscard]] bool retire_blocks_opens_locked() noexcept;
};

} // namespace aurea
