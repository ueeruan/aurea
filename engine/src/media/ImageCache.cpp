// =============================================================================
//  Aurea / media / ImageCache.cpp
// =============================================================================
#include "aurea/media/ImageCache.hpp"

#include "aurea/core/Log.hpp"
#include "aurea/core/Thread.hpp"
#include "aurea/core/Time.hpp"
#include "aurea/media/ImageResample.hpp"
#include "aurea/render/Renderer.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <new>

namespace aurea {

namespace {
/// Uma foto lida e ainda não desenhada fica protegida do despejo por este tempo:
/// senão, com mais fotos no quadro do que cabem, uma expulsaria a outra para
/// sempre antes de chegar à GPU.
constexpr u64 kFreshNs = 3'000'000'000ull;
/// Falhas seguidas até a foto contar como ausente (o arquivo continua sendo
/// tentado de tempos em tempos: no iPhone a recusa pode ser falta de folga).
constexpr u32 kMissingAfter = 3;
/// Pedida por um quadro tão mais antigo que o atual: não interessa mais.
constexpr u64 kPassedNs = 1'000'000'000ull;
/// Cache cheio de fotos ainda não desenhadas: a da tela espera no máximo isto.
constexpr u64 kBlockedNs = 250'000'000ull;

u64 pixel_bytes(const ImagePixels& px) noexcept { return px.rgba.capacity() + sizeof(ImagePixels); }

bool file_exists(const std::string& path) noexcept {
    try {
        std::error_code ec;
        return std::filesystem::is_regular_file(std::filesystem::u8path(path), ec) && !ec;
    } catch (...) { return false; }
}

i32 opaque_pixels(const ImagePixels& px) noexcept {
    for (usize i = 3; i < px.rgba.size(); i += 4) if (px.rgba[i] != 255) return 0;
    return 1;
}
} // namespace

ImageBacking::~ImageBacking() {
    if (const auto owner = cache.lock()) owner->forget(*this);
}

ImageCache::~ImageCache() { stop(); }

void ImageCache::stop() noexcept {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
        for (ImageBacking* b : queue_) b->state = ImageBacking::State::Idle;
        queue_.clear();
    }
    work_.notify_all();
    if (thread_.joinable()) thread_.join();
    std::lock_guard<std::mutex> lock(mutex_);
    thread_ = std::thread();
    stopping_ = false;   // o motor pode ser iniciado de novo com o mesmo cache
}

void ImageCache::set_ready_callback(ReadyFn fn, void* ctx) noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    ready_ = fn;
    readyCtx_ = ctx;
}

void ImageCache::set_limit(u64 bytes) noexcept {
    std::vector<std::shared_ptr<const ImagePixels>> freed;   // solta fora da trava
    std::lock_guard<std::mutex> lock(mutex_);
    if (limit_ == bytes) return;
    limit_ = bytes;
    (void)evict_locked(limit_, nullptr, freed);
    work_.notify_one();
}

u64 ImageCache::limit() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return limit_;
}

bool ImageCache::reloadable(const std::string& path) noexcept {
    return !path.empty() && path.find("://") == std::string::npos && path.rfind("content:", 0) != 0 && file_exists(path);
}

bool ImageCache::load(DecodeFn decode, void* ctx, const std::string& path, u32 width, u32 height, bool oriented,
                      ImagePixels& out) noexcept {
    out = ImagePixels{};
    if (!decode || path.empty()) return false;
    try {
        ImagePixels px;
        if (!decode(path, px, ctx) || !px.width || !px.height || px.width > 65536 || px.height > 65536
            || px.rgba.size() != static_cast<u64>(px.width) * px.height * 4) return false;
        // Asset importado com a correção do EXIF: a plataforma devolve a foto
        // crua no tamanho canônico; gira e reduz até o tamanho GRAVADO.
        if (oriented && width && height && !(px.orientation <= 1 && px.width == width && px.height == height)) {
            std::vector<u8> shown;
            if (!image::reopen_pixels(px.rgba.data(), px.width, px.height, px.orientation, width, height, shown)) return false;
            px.rgba = std::move(shown);
            px.width = width;
            px.height = height;
        }
        px.orientation = 1;
        // Camadas, máscaras e rigs estão no espaço de pixels gravado: um
        // arquivo trocado por outro de tamanho diferente não serve.
        if ((width && px.width != width) || (height && px.height != height)) return false;
        out = std::move(px);
        return true;
    } catch (const std::bad_alloc&) { return false; }
}

std::shared_ptr<const ImagePixels> ImageCache::make_header(const std::string& path, u32 width, u32 height, bool oriented) {
    auto backing = std::make_shared<ImageBacking>();
    backing->path = path;
    backing->width = width;
    backing->height = height;
    backing->oriented = oriented;
    auto header = std::make_shared<ImagePixels>();
    header->width = width;
    header->height = height;
    header->backing = backing;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        all_.push_back(backing.get());
    }
    backing->cache = weak_from_this();   // daqui em diante o destrutor tira da lista
    return header;
}

std::shared_ptr<const ImagePixels> ImageCache::adopt(ImagePixels&& px, const std::string& path, bool oriented) {
    if (!decode_ || !reloadable(path)) return std::make_shared<const ImagePixels>(std::move(px));
    auto header = make_header(path, px.width, px.height, oriented);
    auto pixels = std::make_shared<const ImagePixels>(std::move(px));
    ImageBacking& b = *header->backing;
    b.opaque.store(opaque_pixels(*pixels), std::memory_order_relaxed);
    std::vector<std::shared_ptr<const ImagePixels>> freed;
    std::lock_guard<std::mutex> lock(mutex_);
    insert_locked(b, std::move(pixels), true);
    (void)evict_locked(limit_, &b, freed);
    return header;
}

std::shared_ptr<const ImagePixels> ImageCache::defer(const std::string& path, u32 width, u32 height, bool oriented) {
    return make_header(path, width, height, oriented);
}

void ImageCache::forget(ImageBacking& b) noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    if (const auto it = std::find(all_.begin(), all_.end(), &b); it != all_.end()) {
        *it = all_.back();
        all_.pop_back();
    }
    dequeue_locked(b);
    resident_ -= std::min(resident_, b.bytes);
    b.bytes = 0;
    work_.notify_one();
}

void ImageCache::insert_locked(ImageBacking& b, std::shared_ptr<const ImagePixels> px, bool consumed) noexcept {
    resident_ -= std::min(resident_, b.bytes);
    b.bytes = pixel_bytes(*px);
    b.pixels = std::move(px);
    b.lastUse = ++clock_;
    b.consumed = consumed;
    b.failures = 0;
    b.retryNs = 0;
    resident_ += b.bytes;
    stats_.peakBytes = std::max(stats_.peakBytes, resident_);
}

u64 ImageCache::evict_locked(u64 keepBytes, const ImageBacking* keep,
                             std::vector<std::shared_ptr<const ImagePixels>>& freed) noexcept {
    u64 released = 0;
    const u64 now = monotonic_ns();
    while (resident_ > keepBytes) {
        ImageBacking* oldest = nullptr;
        for (ImageBacking* b : all_) {
            if (b == keep || !b->pixels || b->fixed || b->pixels.use_count() != 1) continue;
            if (!b->consumed && now - b->wantedNs < kFreshNs) continue;
            if (!oldest || b->lastUse < oldest->lastUse) oldest = b;
        }
        if (!oldest) break;
        // A última chance de perceber que o arquivo sumiu (galeria limpa, cartão
        // removido): estes pixels são os únicos que restam, então eles ficam.
        if (!file_exists(oldest->path)) { oldest->fixed = true; continue; }
        released += oldest->bytes;
        resident_ -= std::min(resident_, oldest->bytes);
        oldest->bytes = 0;
        // A memória sai depois da trava (free de 8 MB); sem lugar na lista, aqui.
        try { freed.push_back(std::move(oldest->pixels)); } catch (...) {}
        oldest->pixels.reset();
        ++stats_.evictions;
    }
    return released;
}

bool ImageCache::decode_into(ImageBacking& b, std::shared_ptr<const ImagePixels>& out) noexcept {
    ImagePixels px;
    if (!load(decode_, ctx_, b.path, b.width, b.height, b.oriented, px)) return false;
    try {
        if (b.opaque.load(std::memory_order_relaxed) < 0) b.opaque.store(opaque_pixels(px), std::memory_order_relaxed);
        out = std::make_shared<const ImagePixels>(std::move(px));
    } catch (const std::bad_alloc&) { return false; }
    return true;
}

void ImageCache::finish_locked(ImageBacking& b, const std::shared_ptr<const ImagePixels>& px, bool consumed) noexcept {
    b.state = ImageBacking::State::Idle;
    ++stats_.loads;
    if (px) insert_locked(b, px, consumed);
    else {
        ++b.failures;
        ++stats_.failures;
        b.retryNs = monotonic_ns() + std::min<u64>(4'000'000'000ull, 150'000'000ull << std::min(b.failures, 6u));
        if (b.failures == kMissingAfter) AUREA_LOG_WARN("imagem: o arquivo nao abriu de novo (%ux%u)", b.width, b.height);
    }
    done_.notify_all();
}

void ImageCache::dequeue_locked(ImageBacking& b) noexcept {
    queue_.erase(std::remove(queue_.begin(), queue_.end(), &b), queue_.end());
}

void ImageCache::request_locked(ImageBacking& b, bool visible, bool notify, u64 now) noexcept {
    b.wantedNs = now;
    if (b.state != ImageBacking::State::Idle) { b.visible = b.visible || visible; b.notify = b.notify || notify; return; }
    if (stopping_) return;
    try {
        if (!thread_.joinable()) thread_ = std::thread([this] { worker(); });
        queue_.push_back(&b);
    } catch (...) { return; }   // sem memória ou sem thread: o próximo quadro pede de novo
    b.visible = visible;
    b.notify = notify;
    b.state = ImageBacking::State::Queued;
    work_.notify_one();
}

ImageCache::Lookup ImageCache::acquire(const ImagePixels& header, bool wait, bool urgent) noexcept {
    const std::shared_ptr<ImageBacking> b = header.backing;
    if (!b) return {};
    std::vector<std::shared_ptr<const ImagePixels>> freed;
    std::unique_lock<std::mutex> lock(mutex_);
    for (;;) {
        if (b->pixels) {
            b->lastUse = ++clock_;
            if (!b->consumed) { b->consumed = true; work_.notify_one(); }
            return {Result::Ready, b->pixels};
        }
        const u64 now = monotonic_ns();
        if (!wait) {
            const bool missing = b->failures >= kMissingAfter;
            request_locked(*b, urgent, true, now);
            return {missing ? Result::Missing : Result::Pending, nullptr};
        }
        if (b->state == ImageBacking::State::Loading) { done_.wait(lock); continue; }
        if (b->state == ImageBacking::State::Queued) {
            dequeue_locked(*b);
            b->state = ImageBacking::State::Idle;
        }
        // Arquivo que não abriu agora há pouco: quem espera não fica repetindo
        // a mesma leitura a cada chamada.
        if (b->failures && now < b->retryNs) return {Result::Missing, nullptr};
        b->state = ImageBacking::State::Loading;
        const u64 need = static_cast<u64>(b->width) * b->height * 4 + sizeof(ImagePixels);
        (void)evict_locked(limit_ > need ? limit_ - need : 0, b.get(), freed);   // abre lugar ANTES de ler
        lock.unlock();
        freed.clear();
        std::shared_ptr<const ImagePixels> px;
        const bool ok = decode_into(*b, px);
        lock.lock();
        finish_locked(*b, ok ? px : nullptr, true);
        if (!ok) return {Result::Missing, nullptr};
        (void)evict_locked(limit_, b.get(), freed);
        lock.unlock();   // `freed` solta os pixels depois da trava
        return {Result::Ready, std::move(px)};
    }
}

void ImageCache::prefetch(const ImagePixels& header) noexcept {
    if (!header.backing) return;
    std::lock_guard<std::mutex> lock(mutex_);
    ImageBacking& b = *header.backing;
    if (b.pixels) { b.lastUse = ++clock_; return; }
    if (b.failures && monotonic_ns() < b.retryNs) return;
    request_locked(b, false, false, monotonic_ns());
}

bool ImageCache::missing(const ImagePixels& header) const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return header.backing && !header.backing->pixels && header.backing->failures >= kMissingAfter;
}

u64 ImageCache::trim(u64 keepBytes) noexcept {
    std::vector<std::shared_ptr<const ImagePixels>> freed;
    std::lock_guard<std::mutex> lock(mutex_);
    return evict_locked(keepBytes, nullptr, freed);
}

u64 ImageCache::fixed_bytes() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    u64 n = 0;
    for (const ImageBacking* b : all_) if (b->fixed) n += b->bytes;
    return n;
}

ImageCache::Stats ImageCache::stats() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    Stats s = stats_;
    s.residentBytes = resident_;
    s.limitBytes = limit_;
    s.images = static_cast<u32>(all_.size());
    for (const ImageBacking* b : all_) if (b->pixels) ++s.resident;
    return s;
}

ImageBacking* ImageCache::next_locked(u64 now, u64& wakeNs) noexcept {
    wakeNs = ~0ull;
    u64 newest = 0;
    for (const ImageBacking* b : queue_) if (b->visible) newest = std::max(newest, b->wantedNs);
    // O que ninguém pede mais sai da fila: a foto do quadro que já passou (a
    // pessoa rolou a timeline) e a adiantada que ficou velha.
    queue_.erase(std::remove_if(queue_.begin(), queue_.end(), [&](ImageBacking* b) {
        const bool stale = b->visible ? newest - b->wantedNs > kPassedNs : now - std::min(now, b->wantedNs) > kFreshNs;
        if (stale) b->state = ImageBacking::State::Idle;
        return stale;
    }), queue_.end());
    // Primeiro as do quadro, depois as adiantadas; a fila já está na ordem dos pedidos.
    ImageBacking* next = nullptr;
    for (ImageBacking* b : queue_) {
        if (b->retryNs > now) { wakeNs = std::min(wakeNs, b->retryNs); continue; }
        if (!next || (b->visible && !next->visible)) next = b;
    }
    return next;
}

void ImageCache::worker() noexcept {
    set_current_thread_name("aurea-fotos");
    set_current_thread_priority(ThreadPriority::Decode);
    std::unique_lock<std::mutex> lock(mutex_);
    u64 blockedSince = 0;
    while (!stopping_) {
        const u64 now = monotonic_ns();
        u64 wakeNs = ~0ull;
        ImageBacking* const chosen = next_locked(now, wakeNs);
        if (!chosen) {
            blockedSince = 0;
            if (wakeNs == ~0ull) work_.wait(lock);
            else work_.wait_for(lock, std::chrono::nanoseconds(wakeNs - now));
            continue;
        }
        // Abre lugar antes de ler. Se tudo que está aqui ainda vai ser desenhado,
        // espera o render pegar, em vez de expulsar o que ele vai pedir; mas a
        // foto que a tela quer agora não espera para sempre.
        const u64 need = static_cast<u64>(chosen->width) * chosen->height * 4 + sizeof(ImagePixels);
        {
            std::vector<std::shared_ptr<const ImagePixels>> freed;
            (void)evict_locked(limit_ > need ? limit_ - need : 0, chosen, freed);
            if (!freed.empty()) {
                lock.unlock();
                freed.clear();
                lock.lock();
                continue;   // a fila pode ter mudado sem a trava
            }
        }
        // Presa só por quem já a recebeu (o envio para a GPU) não adianta esperar.
        const bool waiting = std::any_of(all_.begin(), all_.end(),
            [](const ImageBacking* b) { return b->pixels && !b->consumed && !b->fixed; });
        if (waiting && resident_ + need > limit_) {
            if (!blockedSince) blockedSince = now;
            if (!chosen->visible || now - blockedSince < kBlockedNs) {
                work_.wait_for(lock, std::chrono::milliseconds(50));
                continue;
            }
        }
        blockedSince = 0;
        dequeue_locked(*chosen);
        std::shared_ptr<ImageBacking> held = chosen->weak_from_this().lock();
        if (!held) continue;   // o projeto acabou de soltar esta foto
        held->state = ImageBacking::State::Loading;
        lock.unlock();
        std::shared_ptr<const ImagePixels> px;
        const bool ok = decode_into(*held, px);
        lock.lock();
        finish_locked(*held, ok ? px : nullptr, false);
        const bool visible = held->visible, notify = held->notify;
        held->visible = held->notify = false;
        const bool give_up = held->failures == kMissingAfter;
        if (!ok && notify && held->failures < kMissingAfter) request_locked(*held, visible, true, held->wantedNs);
        const ReadyFn ready = ready_;
        void* const readyCtx = readyCtx_;
        lock.unlock();
        px.reset();
        held.reset();   // pode ser o último dono: o destrutor usa a trava
        if (ready && notify && (ok || give_up)) ready(readyCtx);
        lock.lock();
    }
}

ImageCache::Lookup image_pixels(const ImagePixels* header, bool wait) noexcept {
    if (!header) return {};
    if (!header->rgba.empty() || !header->backing)
        return {header->rgba.empty() ? ImageCache::Result::Missing : ImageCache::Result::Ready,
                std::shared_ptr<const ImagePixels>(std::shared_ptr<const void>{}, header)};
    if (const auto cache = header->backing->cache.lock()) return cache->acquire(*header, wait);
    return {};
}

void prefetch_image_pixels(const ImagePixels* header) noexcept {
    if (!header || !header->backing) return;
    if (const auto cache = header->backing->cache.lock()) cache->prefetch(*header);
}

i32 image_coverage(const ImagePixels* header) noexcept {
    if (!header || !header->backing) return 0;   // comum: não vale varrer os pixels por quadro
    const i32 known = header->backing->opaque.load(std::memory_order_relaxed);
    if (known >= 0) return known;
    const auto cache = header->backing->cache.lock();
    return cache && !cache->missing(*header) ? -1 : 0;
}

std::shared_ptr<const ImagePixels> load_image_pixels(const std::shared_ptr<const ImagePixels>& header) noexcept {
    if (!header || !header->backing) return header;
    return image_pixels(header.get(), true).pixels;
}

} // namespace aurea
