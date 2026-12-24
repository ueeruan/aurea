#include "aurea/media/MediaManager.hpp"
#include "aurea/media/ImageSequence.hpp"
#include "aurea/media/SourceWindow.hpp"
#include "aurea/export/PortableVideoSource.hpp"
#include "aurea/core/Log.hpp"
#include "aurea/core/Time.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <system_error>
#include <chrono>

namespace aurea {

namespace {
constexpr u32 kOpenAttempts = 5;       ///< opens por camada antes de desistir
constexpr u64 kOpenRetryFrames = 8;    ///< preparos entre uma tentativa e a próxima
// 0.5.4 (set_persistent_retry): falhas seguidas do decoder de uma fonte pronta
// antes de trocá-la por outra, e falhas da camada antes de pedir o proxy.
constexpr u32 kRecycleAfterDecodeFailures = 3;
constexpr u32 kProxyAfterFailures = 3;
/// Espera até a próxima tentativa de uma camada sem decoder: 250 ms, 500 ms,
/// 1 s e depois a cada 2 s, para sempre (a camada continua visível).
u64 open_retry_delay_ns(u32 failures) noexcept {
    const u32 step = std::min<u32>(failures ? failures - 1 : 0, 3);
    return std::min<u64>(2'000'000'000ull, 250'000'000ull << step);
}

/// 1.1.6: fechamento de decoder que passa disto está preso no driver; os opens
/// novos deixam de esperá-lo (a fila continua fechando atrás dele).
constexpr u64 kRetireStuckNs = 3'000'000'000ull;

/// 1.1.6: peso de uma fonte no teto de decoders, pela carga de decodificação
/// (pixels × quadros/s) em unidades de 1080p30: 1080p30 = 1, 1080p60 = 2,
/// 4K30 = 4, 4K60 = 8 (o máximo). O codec do aparelho tem um orçamento de
/// macroblocos por segundo (MediaCodecInfo.VideoCapabilities / "performance
/// points"), não um número fixo de sessões.
u32 decode_units(const Asset& asset, const PreviewProxy* proxy) noexcept {
    const f64 w = proxy && proxy->width ? proxy->width : asset.video.width;
    const f64 h = proxy && proxy->height ? proxy->height : asset.video.height;
    if (w <= 0.0 || h <= 0.0) return 1;
    const f64 rate = proxy && proxy->fps > 0.0 ? proxy->fps : asset.video.fps;
    const f64 fps = rate > 30.0 ? std::min(rate, 240.0) : 30.0;
    const f64 load = w * h * fps / (1920.0 * 1088.0 * 30.0);
    return static_cast<u32>(std::clamp(std::ceil(load - 0.05), 1.0, 8.0));
}
} // namespace

bool MediaManager::retire_blocks_opens_locked() noexcept {
    if (!retiring_ && retired_.empty()) return false;
    if (!retiring_ || monotonic_ns() - retireSinceNs_ < kRetireStuckNs) return true;
    if (!retireStuckLogged_) {
        retireStuckLogged_ = true;
        AUREA_LOG_WARN("fechamento de decoder preso ha mais de %llu ms (%zu na fila): abrindo os novos sem esperar",
                       static_cast<unsigned long long>(kRetireStuckNs / 1'000'000ull), retired_.size());
    }
    return false;
}

std::string VideoSourceFactory::cache_identity(const char* sourcePath) {
    if (!sourcePath || !*sourcePath) return {};
    if (std::strncmp(sourcePath, "file://", 7) == 0) sourcePath += 7;
    std::error_code error;
    const auto path = std::filesystem::u8path(sourcePath);
    const auto size = std::filesystem::file_size(path, error);
    if (error) return {};
    const auto time = std::filesystem::last_write_time(path, error);
    if (error) return {};
    const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(time.time_since_epoch()).count();
    return std::to_string(size) + ':' + std::to_string(static_cast<i64>(ns));
}

MediaManager::~MediaManager() {
    proxies_.stop();
    close_all();
    {
        std::lock_guard<std::mutex> lock(retireMutex_);
        retireStop_ = true;
    }
    retireWake_.notify_all();
    if (retireThread_.joinable()) retireThread_.join();
}

void MediaManager::retire_locked(Entry&& entry) {
    if (entry.source) {
        entry.source->set_ready_callback(nullptr, nullptr);
        entry.source->suspend();
    }
    {
        std::lock_guard<std::mutex> lock(retireMutex_);
        // A thread nasce antes da primeira fonte (source_for): sem ela aqui não há
        // o que aposentar.
        retired_.push_back(std::move(entry));
    }
    retireWake_.notify_all();
}

void MediaManager::retire_main() {
    for (;;) {
        Entry closing;
        {
            std::unique_lock<std::mutex> lock(retireMutex_);
            retireWake_.wait(lock, [this] { return retireStop_ || !retired_.empty(); });
            if (retired_.empty() && retireStop_) return;
            closing = std::move(retired_.front());
            retired_.pop_front();
            retiring_ = true;
            retireSinceNs_ = monotonic_ns();
            retireStuckLogged_ = false;
        }
        // Joins decode/open and releases platform buffers outside both locks.
        closing = Entry{};
        // Uma sessão de decoder voltou ao sistema: o open recusado de outra
        // camada pode tentar no próximo quadro (o callback abaixo o acorda).
        capacityGen_.fetch_add(1, std::memory_order_acq_rel);
        void (*ready)(void*) = nullptr;
        void* context = nullptr;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            ready = readyFn_; context = readyCtx_;
        }
        {
            std::lock_guard<std::mutex> lock(retireMutex_);
            retiring_ = false;
            retireNotifying_ = true;
        }
        if (ready) ready(context);
        {
            std::lock_guard<std::mutex> lock(retireMutex_);
            retireNotifying_ = false;
        }
        retireWake_.notify_all();
    }
}

void MediaManager::drain_retired() {
    std::unique_lock<std::mutex> lock(retireMutex_);
    retireWake_.wait(lock, [this] { return retired_.empty() && !retiring_ && !retireNotifying_; });
}

void MediaManager::set_factory(VideoSourceFactory* factory) noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    factory_ = factory;
}

void MediaManager::set_memory(MemoryManager* memory) noexcept {
    drain_retired();
    std::lock_guard<std::mutex> lock(mutex_);
    memory_ = memory;
    for (Entry& e : entries_) if (e.source) e.source->cache().attach(memory);
}

MediaManager::OriginalSourceLease::~OriginalSourceLease() {
    if (owner_) owner_->release_original_sources();
}

MediaManager::OriginalSourceLease::OriginalSourceLease(OriginalSourceLease&& other) noexcept : owner_(other.owner_) {
    other.owner_ = nullptr;
}

MediaManager::OriginalSourceLease& MediaManager::OriginalSourceLease::operator=(OriginalSourceLease&& other) noexcept {
    if (this != &other) {
        if (owner_) owner_->release_original_sources();
        owner_ = other.owner_;
        other.owner_ = nullptr;
    }
    return *this;
}

MediaManager::OriginalSourceLease MediaManager::retain_original_sources() noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    // The service only signals cancellation here; it does not join its worker.
    // Preserve background/thermal/export pauses when the last capture ends.
    if (++originalSourceLeases_ == 1) proxies_.set_pause_reason(PreviewProxyService::Capture, true);
    return OriginalSourceLease{this};
}

void MediaManager::release_original_sources() noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    if (originalSourceLeases_ && --originalSourceLeases_ == 0)
        proxies_.set_pause_reason(PreviewProxyService::Capture, false);
}

VideoSource* MediaManager::source_for(LayerId layer, AssetId assetId, const Asset& asset,
                                      u64 frameNumber, bool finalQuality, SourceUse use) {
    std::lock_guard<std::mutex> lock(mutex_);
    const u32 narrowCap = address_space::max_video_sources(pointerBits_);
    const u32 sourceCap = narrowCap && sourceCap_ ? std::min(narrowCap, sourceCap_) : (narrowCap ? narrowCap : sourceCap_);
    const bool preroll = use == SourceUse::CutPreroll;
    if (preroll) {
        if (finalQuality || originalSourceLeases_ || suspended_ || !factory_) return nullptr;
        const bool alreadyOpen = std::any_of(entries_.begin(), entries_.end(), [&](const Entry& entry) {
            return entry.layer == layer && entry.asset == assetId && !entry.failed;
        });
        if (!alreadyOpen) {
            const u32 cap = sourceCap ? sourceCap : 4u;
            // Keep room for a newly visible layer when possible. Optional
            // lookahead must never make the visible layers compete for a codec.
            const u32 limit = cap > 2 ? cap - 1 : cap;
            // 1.1.6: em unidades de carga (decode_units), não em fontes. A fonte
            // mais pesada que o limite conta como o limite (sozinha ainda pré-abre).
            u32 liveUnits = 0;
            for (const Entry& entry : entries_) if (!entry.failed) liveUnits += entry.units;
            if (liveUnits + std::min(decode_units(asset, nullptr), limit) > limit) return nullptr;
        }
    }
    // Pausing generation alone is insufficient: request() still returns ready
    // proxies. Source selection and lease transitions must be serialized.
    auto proxy = finalQuality || originalSourceLeases_ ? std::shared_ptr<const PreviewProxy>{} : proxies_.request(asset);
    const std::string& sourcePath = proxy ? proxy->path : asset.sourcePath;
    for (usize i = 0; i < entries_.size();) {
        if (entries_[i].layer == layer && (entries_[i].asset != assetId || entries_[i].path != sourcePath)) {
            retire_locked(std::move(entries_[i]));
            entries_[i] = std::move(entries_.back()); entries_.pop_back();
        } else ++i;
    }
    // Sequência de imagens (ImageSequence.hpp): decoder de CPU, sem sessão de
    // codec do aparelho. Não conta no teto de decoders nem espera um codec
    // antigo fechar.
    const bool softwareOnly = is_image_sequence(sourcePath);
    const bool useCompatible = finalQuality && portableExportSources_.load(std::memory_order_relaxed)
        && std::find(compatibleExportLayers_.begin(), compatibleExportLayers_.end(), layer) != compatibleExportLayers_.end();
    const MediaPriority openPriority = useCompatible
        ? MediaPriority::ExportSoftwareDecode : openPriority_.load(std::memory_order_relaxed);
    const bool cpuDecode = softwareOnly || openPriority == MediaPriority::ExportSoftwareDecode;
    u32 priorFailures = 0;
    for (usize i = 0; i < entries_.size(); ++i) {
        Entry& e = entries_[i];
        if (e.layer == layer && e.asset == assetId) {
            e.lastUsedFrame = frameNumber;
            e.cutPreroll &= preroll;
            // Open que falhou não é para sempre: o motivo comum é o aparelho
            // sem instância livre de decoder (outros clipes ainda fechando).
            // Nova tentativa depois de um intervalo, poucas vezes — um arquivo
            // que o aparelho não decodifica não pode reabrir o codec a cada quadro.
            // 0.5.4 (set_persistent_retry, a prévia): também pelo relógio — parado
            // o contador de quadros não anda e a camada ficava vazia para sempre —
            // sem limite de tentativas (espera de até 2 s), e logo que outro
            // decoder termina de fechar (a sessão que faltava voltou).
            const bool retryDue = e.failed && factory_
                && ((e.failures < kOpenAttempts && frameNumber > e.failedFrame + kOpenRetryFrames)
                    || (persistentRetry_ && (monotonic_ns() >= e.retryAtNs
                        || capacityGen_.load(std::memory_order_acquire) != e.freeGen)));
            if (retryDue) {
                if (!cpuDecode) {
                    // Mesma regra do open novo (abaixo): nada de codec novo
                    // enquanto outro fecha. A entrada fica — e a contagem com ela.
                    std::lock_guard<std::mutex> closing(retireMutex_);
                    if (retire_blocks_opens_locked()) return nullptr;
                }
                priorFailures = e.failures;
                if (i + 1 != entries_.size()) entries_[i] = std::move(entries_.back());
                entries_.pop_back();
                break;
            }
            if (e.opening && e.opening->ready.load(std::memory_order_acquire)) {
                auto backend = std::move(e.opening->decoder);
                e.opening.reset();
                if (!backend) {
                    e.failed = true;
                    e.failedFrame = frameNumber;
                    ++e.failures;
                    e.retryAtNs = monotonic_ns() + open_retry_delay_ns(e.failures);
                    if (!persistentRetry_ || e.failures <= kOpenAttempts || e.failures % 10 == 0)
                        AUREA_LOG_WARN("decoder da camada nao abriu (tentativa %u%s)", e.failures,
                                       persistentRetry_ ? ", tenta de novo" : " de 5");
                } else {
                    e.source = std::make_unique<VideoSource>(std::move(backend), MediaPriority::Preview);
                    e.source->cache().attach(memory_);
                    e.source->set_ready_callback(readyFn_, readyCtx_);
                    e.source->set_work_counter(&decodeWork_);
                    e.source->set_persistent_retry(persistentRetry_);
                    if (!e.source->start()) {
                        // Sem thread agora (limite do processo): é um open recusado.
                        AUREA_LOG_WARN("decoder da camada sem thread de decode; tenta de novo");
                        e.source.reset();
                        e.failed = true;
                        e.failedFrame = frameNumber;
                        ++e.failures;
                        e.retryAtNs = monotonic_ns() + open_retry_delay_ns(e.failures);
                        return nullptr;
                    }
                    if (suspended_) e.source->suspend();
                }
            }
            // 0.5.4: fonte pronta cujo decoder só falha (seek/decode recusados
            // seguidos, sem um quadro entre eles): o decoder sai e a camada abre
            // outro, com a mesma espera do open recusado. No iOS o AVAsset e o
            // reader de uma sessão que o sistema derrubou (media services reset,
            // decoder ocupado) não voltam sozinhos; no Android o codec novo cai
            // no de software se o de hardware continuar recusado.
            if (persistentRetry_ && e.source && !suspended_
                && e.source->stats().consecutiveFailures >= kRecycleAfterDecodeFailures) {
                ++e.failures;
                AUREA_LOG_WARN("decoder da camada falhando (%u seguidas); abrindo outro (vez %u)",
                               kRecycleAfterDecodeFailures, e.failures);
                Entry dead;
                dead.layer = e.layer; dead.asset = e.asset; dead.path = e.path;
                dead.source = std::move(e.source);
                // O fechamento deste decoder também sobe a geração: ele não conta
                // como "outro decoder fechou" para a nova tentativa desta camada.
                e.freeGen = capacityGen_.load(std::memory_order_acquire) + 1;
                retire_locked(std::move(dead));
                e.failed = true;
                e.failedFrame = frameNumber;
                e.retryAtNs = monotonic_ns() + open_retry_delay_ns(e.failures);
            }
            // 0.5.4: a fonte original que não abre ou não decodifica neste
            // aparelho pede o proxy de edição (menor; no Android decodificado
            // pelo software): quando ficar pronto, o caminho troca sozinho.
            if (persistentRetry_ && e.failed && e.failures >= kProxyAfterFailures && !proxy && !finalQuality
                && !originalSourceLeases_ && !softwareOnly && !proxies_.slow_decode(asset)) {
                AUREA_LOG_WARN("fonte original sem decoder apos %u tentativas: pedindo o proxy de edicao", e.failures);
                proxies_.mark_slow_decode(asset);
            }
            // 0.3.6: a fonte ORIGINAL da prévia não acompanha o tempo real
            // neste aparelho (decoder lento, sem hardware para o codec): a
            // política passa a pedir o proxy dela. Proxy, export e capturas
            // exatas não contam.
            if (e.source && !proxy && !finalQuality && !originalSourceLeases_ && !softwareOnly && !suspended_
                && !e.speed.reported()) {
                const VideoSource::Stats s = e.source->stats();
                if (e.speed.observe(s.framesDelivered + s.framesDiscarded, s.decodeMsAvg, asset.video.fps)) {
                    AUREA_LOG_WARN("decoder da camada lento: %.1f ms por quadro a %.2f fps", static_cast<f64>(s.decodeMsAvg),
                                   asset.video.fps);
                    proxies_.mark_slow_decode(asset);
                }
            }
            return e.failed ? nullptr : e.source.get();
        }
    }
    if (!factory_) return nullptr;

    // 32 bits (APK armeabi-v7a): cada corte cria uma layer e um decoder novo
    // (MediaCodec + AImageReader + extractor + cache). Acima do teto, a fonte
    // há mais tempo sem uso — e ociosa há kSourceEvictIdleFrames, para layers
    // que aparecem juntas não trocarem de decoder a cada quadro — cede o
    // lugar; o open novo espera o fechamento dela (logo abaixo), como sempre.
    // Ponteiro devolvido neste quadro tem lastUsedFrame == frameNumber: nunca
    // é a vítima. Capturas exatas em curso seguram tudo. 64 bits: sem teto.
    // 0.5.3: o teto de 64 bits (set_source_cap) entra na mesma regra; vale o menor.
    // 1.1.6: o teto conta UNIDADES de carga (decode_units): o 4K ocioso cede o
    // lugar antes, e quantas fontes ociosas for preciso para o open novo caber.
    // Com todas as fontes em uso neste quadro nada sai (como antes).
    const u32 newUnits = softwareOnly ? 1u : decode_units(asset, proxy.get());
    if (const u32 cap = sourceCap; cap && originalSourceLeases_ == 0 && !softwareOnly && !preroll) {
        for (;;) {
            u32 liveUnits = 0;
            usize victim = entries_.size();
            for (usize i = 0; i < entries_.size(); ++i) {
                const Entry& c = entries_[i];
                if (c.failed || is_image_sequence(c.path)) continue;
                liveUnits += c.units;
                if (frameNumber <= c.lastUsedFrame) continue;
                if (!c.cutPreroll && frameNumber - c.lastUsedFrame <= address_space::kSourceEvictIdleFrames) continue;
                if (victim == entries_.size() || (c.cutPreroll && !entries_[victim].cutPreroll)
                    || (c.cutPreroll == entries_[victim].cutPreroll && c.lastUsedFrame < entries_[victim].lastUsedFrame))
                    victim = i;
            }
            if (liveUnits + newUnits <= cap || victim == entries_.size()) break;
            retire_locked(std::move(entries_[victim]));
            if (victim + 1 != entries_.size()) entries_[victim] = std::move(entries_.back());
            entries_.pop_back();
        }
    }

    // 0.4.6: o export que trocou para decodificação em SOFTWARE (degrau da
    // escada) não pega sessão do codec da plataforma — não precisa esperar o
    // decoder de hardware antigo terminar de fechar. Antes, um fechamento
    // preso no driver deixava a camada sem fonte até o quadro estourar 120 s.
    if (!cpuDecode) {
        std::lock_guard<std::mutex> closing(retireMutex_);
        // Do not accumulate replacement codecs while an old platform session
        // is closing. Completion wakes the renderer to retry admission.
        // 1.1.6: só por kRetireStuckNs — preso no driver, não segura a prévia.
        if (retire_blocks_opens_locked()) return nullptr;
    }

    Entry e;
    e.layer = layer;
    e.asset = assetId;
    e.failures = priorFailures;
    e.path = sourcePath;
    e.lastUsedFrame = frameNumber;
    e.cutPreroll = preroll;
    e.units = newUnits;
    e.freeGen = capacityGen_.load(std::memory_order_acquire);
    e.opening = std::make_unique<Opening>();
    auto* pending = e.opening.get();
    auto* factory = factory_;
    auto ready = readyFn_;
    auto* context = readyCtx_;
    const bool portable = portableExportSources_ && cpuDecode && !proxy && asset.kind == AssetKind::Video;
    // Capture the model asset only for a new opener. Reusing an existing
    // source must not copy its full VFR timestamp table every render.
    try {
    {
        std::lock_guard<std::mutex> closing(retireMutex_);
        if (!retireThread_.joinable()) retireThread_ = std::thread([this] { retire_main(); });
    }
    pending->worker = std::thread([pending, factory, asset, proxy, ready, context, openPriority, portable] {
        if (proxy) {
            Asset decodeAsset = asset;
            decodeAsset.sourcePath = proxy->path;
            decodeAsset.video.width = proxy->width;
            decodeAsset.video.height = proxy->height;
            decodeAsset.profile.bitDepth = 8;
            pending->decoder = proxy_decoder(factory->open_video(decodeAsset, openPriority), proxy);
        } else if (portable) {
            pending->decoder = window_video_decoder(open_portable_video_source(asset.sourcePath.c_str()),
                source_window_us(asset.sourcePath));
            if (pending->decoder) AUREA_LOG_INFO("export: source decoder %s", pending->decoder->info().decoderName);
        }
        if (!pending->decoder) pending->decoder = factory->open_video(asset, openPriority);
        pending->ready.store(true, std::memory_order_release);
        if (ready) ready(context);
    });
    } catch (const std::system_error&) {
        // pthread_create recusado (muitos clipes, processo no limite): antes a
        // exceção fechava o app. Vira open que falhou, com a mesma nova tentativa.
        AUREA_LOG_WARN("decoder da camada sem thread para abrir; tenta de novo");
        e.opening.reset();
        e.failed = true;
        e.failedFrame = frameNumber;
        ++e.failures;
        e.retryAtNs = monotonic_ns() + open_retry_delay_ns(e.failures);
    }
    entries_.push_back(std::move(e));
    return nullptr;
}

MediaManager::SourceStartup MediaManager::source_startup(LayerId layer, AssetId asset) noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const Entry& entry : entries_) {
        if (entry.layer != layer || entry.asset != asset) continue;
        if (entry.failed) return SourceStartup::Failed;
        if (entry.source) return SourceStartup::Ready;
        if (entry.opening) {
            if (entry.opening->ready.load(std::memory_order_acquire) && !entry.opening->decoder)
                return SourceStartup::Failed;
            return SourceStartup::Opening;
        }
        return SourceStartup::Unavailable;
    }
    if (!factory_) return SourceStartup::Unavailable;
    // The old codec must retire before the new one can open. This is startup,
    // not a ready decoder failing to deliver its first frame.
    std::lock_guard<std::mutex> closing(retireMutex_);
    return retire_blocks_opens_locked() ? SourceStartup::Opening : SourceStartup::Unavailable;
}

void MediaManager::set_pointer_bits(u32 bits) noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    pointerBits_ = bits ? bits : kPointerBits;
}

void MediaManager::set_source_cap(u32 cap) noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    sourceCap_ = cap;
}

void MediaManager::set_persistent_retry(bool on) noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    persistentRetry_ = on;
    for (Entry& e : entries_) if (e.source) e.source->set_persistent_retry(on);
}

u64 MediaManager::next_retry_ns() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!persistentRetry_ || !factory_) return 0;
    u64 due = 0;
    for (const Entry& e : entries_)
        if (e.failed && e.retryAtNs && (!due || e.retryAtNs < due)) due = e.retryAtNs;
    // 1.1.6: um fechamento em curso segura os opens só até kRetireStuckNs; a
    // prévia parada precisa de um quadro nessa hora para abrir as camadas.
    std::lock_guard<std::mutex> closing(retireMutex_);
    if (retiring_) {
        const u64 stuckAt = retireSinceNs_ + kRetireStuckNs;
        if (monotonic_ns() < stuckAt && (!due || stuckAt < due)) due = stuckAt;
    }
    return due;
}

u32 MediaManager::live_sources() const {
    std::lock_guard<std::mutex> lock(mutex_);
    u32 n = 0;
    for (const Entry& e : entries_) n += e.failed ? 0u : 1u;
    return n;
}

void MediaManager::collect(u64 frameNumber, u32 idleFrames) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        // 32 bits: o prazo da prévia (180) cai para 60; o do export (2) fica.
        idleFrames = address_space::source_idle_frames(idleFrames, pointerBits_);
        for (usize i = 0; i < entries_.size();) {
            const Entry& entry = entries_[i];
            const u32 grace = entry.cutPreroll ? std::min(idleFrames, 2u) : idleFrames;
            if (frameNumber > entry.lastUsedFrame && frameNumber - entry.lastUsedFrame > grace) {
                retire_locked(std::move(entries_[i]));
                entries_[i] = std::move(entries_.back());
                entries_.pop_back();
                continue;
            }
            ++i;
        }
    }
}

void MediaManager::keep_sources(u64 frameNumber) noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& entry : entries_) entry.lastUsedFrame = std::max(entry.lastUsedFrame, frameNumber);
}

usize MediaManager::reclaim_unused_frames() noexcept {
    // Lock order matches source selection/statistics: manager, then cache.
    // Cache accounting uses atomic MemoryManager counters, not its registry
    // lock. No codec reset, source retirement or request changes occur here.
    std::lock_guard<std::mutex> lock(mutex_);
    usize freed = 0;
    for (Entry& entry : entries_) if (entry.source) freed += entry.source->cache().reclaim_unused();
    return freed;
}

usize MediaManager::reclaim_idle_prefetch_frames() noexcept {
    // Keep sources alive while locking source -> cache, as selection does.
    // Decode delivery releases both locks before its manager callback.
    std::lock_guard<std::mutex> lock(mutex_);
    usize freed = 0;
    for (Entry& entry : entries_) if (entry.source) freed += entry.source->reclaim_idle_prefetch();
    return freed;
}

void MediaManager::touch(LayerId layer, u64 frameNumber) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (Entry& e : entries_) {
        if (e.layer == layer && e.lastUsedFrame < frameNumber) e.lastUsedFrame = frameNumber;
    }
}

void MediaManager::close_layer(LayerId layer) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (usize i = 0; i < entries_.size();) {
            if (entries_[i].layer == layer) {
                retire_locked(std::move(entries_[i]));
                entries_[i] = std::move(entries_.back());
                entries_.pop_back();
                continue;
            }
            ++i;
        }
    }
}

bool MediaManager::use_compatible_export_decoder(LayerId layer) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!portableExportSources_.load(std::memory_order_relaxed) || !layer.valid()
        || std::find(compatibleExportLayers_.begin(), compatibleExportLayers_.end(), layer) != compatibleExportLayers_.end())
        return false;
    const auto it = std::find_if(entries_.begin(), entries_.end(),
        [layer](const Entry& entry) { return entry.layer == layer; });
    if (it != entries_.end() && is_image_sequence(it->path)) return false;
    compatibleExportLayers_.push_back(layer);
    if (it != entries_.end()) {
        retire_locked(std::move(*it));
        if (it + 1 != entries_.end()) *it = std::move(entries_.back());
        entries_.pop_back();
    }
    return true;
}

bool MediaManager::opening_in_flight() noexcept {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const Entry& entry : entries_)
            if (entry.opening && !entry.opening->ready.load(std::memory_order_acquire)) return true;
    }
    std::lock_guard<std::mutex> lock(retireMutex_);
    if (retiring_) return true;   // pode ser exatamente o join de um abridor preso
    for (const Entry& entry : retired_)
        if (entry.opening && !entry.opening->ready.load(std::memory_order_acquire)) return true;
    return false;
}

void MediaManager::close_all() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (Entry& entry : entries_) retire_locked(std::move(entry));
        entries_.clear();
    }
    drain_retired();
}

bool MediaManager::close_all_for(u64 timeoutNs) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (Entry& entry : entries_) retire_locked(std::move(entry));
        entries_.clear();
    }
    std::unique_lock<std::mutex> lock(retireMutex_);
    return retireWake_.wait_for(lock, std::chrono::nanoseconds(timeoutNs), [this] {
        return retired_.empty() && !retiring_ && !retireNotifying_;
    });
}

void MediaManager::suspend_all() {
    std::lock_guard<std::mutex> lock(mutex_);
    suspended_ = true;
    for (Entry& e : entries_) if (e.source) e.source->suspend();
}

Status MediaManager::release_preview_for_export(const std::atomic<bool>* cancel, u64 timeoutNs) noexcept {
    if (!timeoutNs) return Errc::InvalidArgument;
    if (cancel && cancel->load(std::memory_order_acquire)) return Errc::Cancelled;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (Entry& entry : entries_) retire_locked(std::move(entry));
        entries_.clear();
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::nanoseconds(timeoutNs);
    std::unique_lock<std::mutex> lock(retireMutex_);
    while (!retired_.empty() || retiring_ || retireNotifying_) {
        if (cancel && cancel->load(std::memory_order_acquire)) return Errc::Cancelled;
        if (std::chrono::steady_clock::now() >= deadline)
            return Status{Errc::Timeout, "decoder de previa sem resposta ao preparar exportacao"};
        retireWake_.wait_for(lock, std::chrono::milliseconds(10));
    }
    return OkStatus;
}

void MediaManager::resume_all() {
    std::lock_guard<std::mutex> lock(mutex_);
    suspended_ = false;
    for (Entry& e : entries_) if (e.source) e.source->resume();
}

void MediaManager::set_ready_callback(void (*fn)(void*), void* ctx) noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    readyFn_ = fn;
    readyCtx_ = ctx;
    for (Entry& e : entries_) if (e.source) e.source->set_ready_callback(fn, ctx);
}

void MediaManager::ready_callback(void (*&fn)(void*), void*& ctx) const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    fn = readyFn_;
    ctx = readyCtx_;
}

MediaManager::Stats MediaManager::stats() const {
    std::lock_guard<std::mutex> lock(mutex_);
    Stats s;
    f32 decodeSum = 0.0f;
    u32 decodeN = 0;
    for (const Entry& e : entries_) {
        if (!e.source) continue;
        const VideoSource::Stats vs = e.source->stats();
        ++s.sources;
        s.cachedFrames += vs.cache.frames;
        s.cachedBytes += vs.cache.bytes;
        s.seeks += vs.seeks;
        s.coalesced += vs.coalesced;
        s.discarded += vs.framesDiscarded;
        if (vs.decodeMsAvg > 0.0f) { decodeSum += vs.decodeMsAvg; ++decodeN; }
        if (vs.lastSeekMs > s.lastSeekMs) s.lastSeekMs = vs.lastSeekMs;
        const VideoStreamInfo& info = e.source->info();
        s.hardwareDecoder = s.hardwareDecoder || info.hardwareDecoder;
        if (!s.decoderName[0]) std::memcpy(s.decoderName, info.decoderName, sizeof(s.decoderName));
    }
    s.decodeMsAvg = decodeN ? decodeSum / static_cast<f32>(decodeN) : 0.0f;
    return s;
}

} // namespace aurea
