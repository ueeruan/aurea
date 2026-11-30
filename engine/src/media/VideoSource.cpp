#include "aurea/media/VideoSource.hpp"
#include "aurea/media/PreviewBuffer.hpp"
#include "aurea/core/Log.hpp"
#include "aurea/core/Thread.hpp"
#include "aurea/core/Time.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>

namespace aurea {

VideoSource::VideoSource(std::unique_ptr<VideoDecoderBackend> backend, MediaPriority priority)
    : backend_(std::move(backend)), priority_(priority) {
    publish_info();
    const f64 fps = backend_->info().fps > 0.0 ? backend_->info().fps : 30.0;
    frameUs_ = static_cast<i64>(std::llround(1'000'000.0 / fps));

    // O cache nunca segura todos os buffers do decoder: sobram os frames em voo
    // na GPU (até 3) e um de folga para o decoder escrever. Sem essa folga o
    // MediaCodec trava esperando buffer, e o preview congela.
    DecodedFrameCache::Config cfg;
    const u32 live = backend_->max_live_frames();
    cfg.maxFrames = live > 5 ? live - 5 : 1;
    // A 4K decoder can expose only six RGBA buffers: the ordinary cache then
    // holds one frame. Flow needs A and B together (temporal RGB needs three).
    // Borrow reserved slots ONLY for required samples, leaving three leases
    // for presentation and decoder progress. Export drains completed GPU work
    // before waiting for decode; clearing required times restores the small cap.
    cfg.requiredFrameLimit = live > 3 ? live - 3 : 1;
    cache_.configure(cfg);
    // Janela para trás: cabe no cache com o atual e um de folga (o que acabou
    // de ser mostrado), no máximo 6 — o decoder de hardware tem 12 buffers.
    backFrames_ = std::clamp<i64>(static_cast<i64>(cfg.maxFrames) - 2, 0, 6);
}

VideoSource::~VideoSource() { stop(); }

void VideoSource::publish_info() noexcept {
    std::lock_guard<std::mutex> lock(infoMutex_);
    publishedInfo_ = backend_->info();
}

void VideoSource::start() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (running_) return;
    running_ = true;
    retryAfterNs_ = 0;
    retryAttempts_ = 0;
    // stop() clears the cache. Restart must service the last target again,
    // even if the render loop sends the identical request.
    if (requestGen_ != 0) ++requestGen_;
    thread_ = std::thread([this] { thread_main(); });
}

void VideoSource::stop() noexcept {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!running_) return;
        running_ = false;
        reverseDisplay_ = {};
    }
    wake_.notify_all();
    delivered_.notify_all();
    if (thread_.joinable()) thread_.join();
    cache_.clear();
    decoderValid_ = false;
    eos_ = false;
    backfillAttemptUs_ = -1;
}

void VideoSource::set_epoch(u64 epoch) noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    if (epoch_ == epoch) return;
    epoch_ = epoch;
    reverseDisplay_ = {};
    reverseDisplayTargetUs_ = -1;
    // A época nova só aborta o decode em curso (e o que ele ainda entregaria).
    // Os quadros JÁ decodificados continuam valendo — são da mesma fonte, pelo
    // pts — e são eles que ficam na tela (o mais próximo) enquanto o alvo novo
    // decodifica. Limpar aqui deixava a camada sem quadro nenhum depois de
    // cada seek/loop/marca: o preview piscava preto.
    // The following request wakes the worker with the NEW target atomically.
}

void VideoSource::request(const DecodeRequest& r) noexcept {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (r.mode != DecodeMode::Playback || r.direction >= 0) {
            reverseDisplay_ = {};
            reverseDisplayTargetUs_ = -1;
        }
        // Coalesce vsync repeats, but never reuse completion after invalidation.
        // A new epoch aborted the in-flight decode (its output is dropped), so the
        // same target after set_epoch() must wake the worker again.
        const u32 cacheVersion = cache_.stats().version;
        if (requestGen_ != 0 && r.targetUs == request_.targetUs && r.mode == request_.mode
            && r.direction == request_.direction && r.speed == request_.speed
            && r.retainPreroll == request_.retainPreroll
            && requestCacheVersion_ == cacheVersion && requestEpoch_ == epoch_) {
            return;
        }
        if (requestGen_ != handledGen_) {
            std::lock_guard<std::mutex> s(statsMutex_);
            ++stats_.coalesced;
        }
        request_ = r;
        retryAfterNs_ = 0;
        retryAttempts_ = 0;
        requestCacheVersion_ = cacheVersion;
        requestEpoch_ = epoch_;
        ++requestGen_;
        requestTimeNs_ = monotonic_ns();
        std::lock_guard<std::mutex> s(statsMutex_);
        ++stats_.requests;
    }
    wake_.notify_one();
}

usize VideoSource::reclaim_idle_prefetch() noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    // Never race an output already being decoded or cancel/restart a codec.
    // If work is pending, the engine's existing later render can try again.
    if (!running_ || suspended_ || workerActive_ || requestGen_ == 0
        || requestGen_ != handledGen_ || retryAfterNs_) return 0;
    const auto result = cache_.reclaim_unused_for(request_.targetUs, frameUs_ / 2);
    if (result.freed && result.retainedTarget && requestEpoch_ == epoch_
        && requestCacheVersion_ == result.versionBefore) {
        // Only this exact transition is acknowledged. A clear/trim before or
        // after it must still invalidate coalescing and request fresh pixels.
        requestCacheVersion_ = result.versionAfter;
    }
    return result.freed;
}

FrameRef VideoSource::frame_for(i64 targetUs, bool* exact, i32 playbackDirection) noexcept {
    if (playbackDirection >= 0) return cache_.find(targetUs, frameUs_ / 2, exact);
    std::lock_guard<std::mutex> lock(mutex_);
    bool found = false;
    FrameRef frame = cache_.find(targetUs, frameUs_ / 2, &found, true);
    if (exact) *exact = found;
    // The decoder fills a backward window in ascending PTS order. Presenting
    // those partial results made every reverse window appear to play forward.
    // Hold one display buffer even if a tight cache evicts it during refill.
    if (!found && reverseDisplay_ && targetUs <= reverseDisplayTargetUs_
        && (!frame || frame->ptsUs > reverseDisplay_->ptsUs)) {
        frame = reverseDisplay_;
    }
    reverseDisplay_ = frame;
    reverseDisplayTargetUs_ = targetUs;
    return frame;
}

void VideoSource::set_ready_callback(void (*fn)(void*), void* ctx) noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    readyFn_ = fn;
    readyCtx_ = ctx;
}

bool VideoSource::wait_for(i64 targetUs, u32 timeoutMs) noexcept {
    std::unique_lock<std::mutex> lock(mutex_);
    delivered_.wait_for(lock, std::chrono::milliseconds(timeoutMs), [&] {
        return cache_.contains(targetUs, frameUs_ / 2) || !running_;
    });
    return running_ && cache_.contains(targetUs, frameUs_ / 2);
}

void VideoSource::suspend() noexcept {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        suspended_ = true;
        reverseDisplay_ = {};
        reverseDisplayTargetUs_ = -1;
    }
    wake_.notify_all();
}

void VideoSource::resume() noexcept {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        suspended_ = false;
        retryAfterNs_ = 0;
        retryAttempts_ = 0;
        ++requestGen_;   // refaz o último pedido depois de recriar o codec
    }
    wake_.notify_all();
}

VideoSource::Stats VideoSource::stats() const noexcept {
    std::lock_guard<std::mutex> lock(statsMutex_);
    Stats s = stats_;
    s.cache = cache_.stats();
    return s;
}

bool VideoSource::reachable_forward(i64 needUs) const noexcept {
    if (!decoderValid_ || eos_) return false;
    // Buffer pressure can occur before the first output after a seek. Keep
    // that seek alive even when the requested timestamp is far from zero.
    if (decoderPosUs_ < 0)
        return needUs >= decoderSeekUs_ && needUs - decoderSeekUs_ <= backend_->keyframe_interval_us();
    const i64 half = backend_->info().preciseFrameTiming ? 0 : frameUs_ / 2;
    // The decoder cannot reproduce its last output without seeking. This also
    // covers requests within that frame's tolerance after cache invalidation.
    if (needUs <= decoderPosUs_ + half) return false;
    return needUs - decoderPosUs_ <= backend_->keyframe_interval_us();   // andar custa menos que seek
}

void VideoSource::deliver(FrameRef frame, u64 epoch) noexcept {
    void (*fn)(void*) = nullptr;
    void* ctx = nullptr;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (epoch != epoch_ || !running_ || suspended_) return;
        (void)cache_.insert(std::move(frame));
        fn = readyFn_;
        ctx = readyCtx_;
    }
    delivered_.notify_all();
    if (fn) fn(ctx);
}

void VideoSource::schedule_retry(u64 generation, bool backpressure) noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    // Two delayed retries recover transient decoder/seek failures even when
    // playback is paused and no further UI request arrives. Corrupt media
    // cannot spin forever. A different request gets its own attempt budget.
    if (!running_ || requestGen_ != generation) return;
    if (backpressure || retryAttempts_ < 2) {
        retryBackpressure_ = backpressure;
        retryAfterNs_ = monotonic_ns() + (backpressure ? 16'000'000ull : 100'000'000ull * (retryAttempts_ + 1));
    } else if (persistentRetry_.load(std::memory_order_relaxed)) {
        // 0.5.4: a prévia não desiste. O decoder recusado (aparelho com as
        // sessões tomadas pelo proxy, pela miniatura ou por outras camadas;
        // "decoder ocupado" do AVFoundation) volta quando outro fecha: 400 ms,
        // 800 ms, 1,6 s e depois a cada 2 s — um arquivo que nunca decodifica
        // custa uma tentativa a cada 2 s, não uma thread girando.
        const u32 step = std::min<u32>(retryAttempts_ - 2, 3);
        retryBackpressure_ = false;
        retryAfterNs_ = monotonic_ns() + std::min<u64>(2'000'000'000ull, 400'000'000ull << step);
    }
}

void VideoSource::note_failure() noexcept {
    {
        std::lock_guard<std::mutex> s(statsMutex_);
        ++stats_.consecutiveFailures;
        ++stats_.failures;
    }
    if (!persistentRetry_.load(std::memory_order_relaxed)) return;
    // Acorda o render mesmo parado: é ele quem chama o MediaManager, que troca
    // um decoder que só falha (MediaManager::source_for) — e a camada que já
    // mostrou um quadro continua com ele na tela enquanto isso (Renderer).
    void (*fn)(void*) = nullptr;
    void* ctx = nullptr;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!running_ || suspended_) return;
        fn = readyFn_;
        ctx = readyCtx_;
    }
    if (fn) fn(ctx);
}

void VideoSource::thread_main() noexcept {
    set_current_thread_name(priority_ == MediaPriority::Thumbnail ? "aurea-thumb" : "aurea-decode");
    set_current_thread_priority(priority_ == MediaPriority::Thumbnail ? ThreadPriority::Background
                                                                       : ThreadPriority::Decode);
    const i64 half = frameUs_ / 2;
    const i64 durationUs = backend_->info().durationUs;
    i64 decoderOutputEndUs = 0;
    u64 prefetchAttemptGen = 0, appliedEpoch = 0;

    for (;;) {
        DecodeRequest req;
        u64 gen = 0, epoch = 0;
        u64 requestNs = 0;
        bool applySuspend = false, applyResume = false;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            auto prefetch_pending = [&] {
                // A janela pode não caber no orçamento ou ter lacunas (VFR).
                // Uma tentativa por pedido: nunca repetir seek/decode sem o
                // playhead avançar só porque o cache despejou o prefetch.
                if (request_.mode != DecodeMode::Playback || suspended_
                    || requestGen_ == prefetchAttemptGen) return false;
                if (request_.direction < 0) {
                    // Reverso: reabastece quando sobra menos de um frame atrás
                    // do playhead (uma tentativa por alvo).
                    if (backFrames_ == 0 || request_.targetUs == backfillAttemptUs_) return false;
                    const i64 low = std::max<i64>(0, request_.targetUs - frameUs_);
                    const i64 begin = cache_.contiguous_begin(request_.targetUs, frameUs_);
                    return begin <= request_.targetUs && begin > low + half;
                }
                if (request_.direction == 0 || eos_) return false;   // congelado: só o alvo
                const i64 ahead = frameUs_ * preview_buffer_frames(frameUs_, request_.speed, cache_.prefetch_capacity());
                return cache_.contiguous_end(request_.targetUs, frameUs_) < request_.targetUs + ahead - half;
            };
            auto work_pending = [&] {
                return !running_ || requestGen_ != handledGen_ || suspended_ != suspendApplied_
                    || (retryAfterNs_ && monotonic_ns() >= retryAfterNs_) || prefetch_pending();
            };
            while (!work_pending()) {
                if (retryAfterNs_) {
                    const u64 now = monotonic_ns();
                    if (now < retryAfterNs_)
                        wake_.wait_for(lock, std::chrono::nanoseconds(retryAfterNs_ - now));
                } else {
                    wake_.wait(lock);
                }
            }
            if (!running_) break;
            if (retryAfterNs_ && monotonic_ns() >= retryAfterNs_) {
                retryAfterNs_ = 0;
                if (!retryBackpressure_) ++retryAttempts_;
                backfillAttemptUs_ = -1;
            }
            if (suspended_ != suspendApplied_) {
                applySuspend = suspended_;
                applyResume = !suspended_;
                suspendApplied_ = suspended_;
            }
            epoch = epoch_;
            if (appliedEpoch != epoch) {
                decoderValid_ = false;
                eos_ = false;
                backfillAttemptUs_ = -1;
                appliedEpoch = epoch;
            }
            req = request_;
            gen = requestGen_;
            handledGen_ = gen;
            prefetchAttemptGen = gen;
            requestNs = requestTimeNs_;
            workerActive_ = true;
        }
        struct ActiveWorkGuard {
            std::mutex& mutex;
            bool& active;
            ~ActiveWorkGuard() {
                std::lock_guard<std::mutex> lock(mutex);
                active = false;
            }
        } activeWork{mutex_, workerActive_};

        if (applySuspend) {
            // Segundo plano: o codec de hardware é devolvido ao sistema e os
            // buffers do ImageReader são soltos (o cache os segurava).
            backend_->suspend();
            cache_.clear();
            decoderValid_ = false;
            continue;
        }
        if (applyResume) {
            if (const Status s = backend_->resume(); !s.ok()) {
                AUREA_LOG_ERROR("decoder nao voltou do segundo plano: %s", s.message().data());
            }
            decoderValid_ = false;
            eos_ = false;
            publish_info();
        }
        if (suspendApplied_ || req.mode == DecodeMode::Idle) continue;

        cache_.set_focus(req.targetUs, req.direction);

        // Qual frame falta, e até onde ir.
        i64 need = req.targetUs;
        i64 limit = req.targetUs;
        // Primeiro pts entregue ao cache (os anteriores são decodificados e
        // soltos sem render). Para a frente: o próprio alvo.
        i64 deliverStart = -1;
        const bool backward = req.direction < 0 && req.mode != DecodeMode::Still && backFrames_ > 0;
        if (req.mode == DecodeMode::Playback && backward) {
            // REVERSO tocando: janela [alvo − N, alvo]. Com o alvo no cache,
            // completa o que falta abaixo do começo contíguo.
            const i64 begin = cache_.contiguous_begin(req.targetUs, frameUs_);
            const bool haveTarget = begin <= req.targetUs;
            const i64 low = std::max<i64>(0, req.targetUs - frameUs_);
            if (haveTarget && begin <= low + half) continue;
            if (haveTarget && req.targetUs == backfillAttemptUs_) continue;
            backfillAttemptUs_ = req.targetUs;
            need = std::max<i64>(0, req.targetUs - backFrames_ * frameUs_);
            limit = haveTarget ? begin - frameUs_ : req.targetUs;
            if (limit < need - half) continue;
            deliverStart = need;
        } else if (req.mode == DecodeMode::Playback && req.direction == 0) {
            // Congelado / time remap parado: só o alvo, exato.
            if (cache_.contains(req.targetUs, half)) continue;
        } else if (req.mode == DecodeMode::Playback) {
            const i64 ahead = frameUs_ * preview_buffer_frames(frameUs_, req.speed, cache_.prefetch_capacity());
            const i64 end = cache_.contiguous_end(req.targetUs, frameUs_);
            if (backend_->info().preciseFrameTiming) {
                const bool haveTarget = cache_.contains(req.targetUs, half);
                if (haveTarget && end + frameUs_ >= req.targetUs + ahead) continue;
                need = haveTarget ? end + frameUs_ : req.targetUs;
            } else {
                if (end >= req.targetUs + ahead - half) continue;   // já está adiantado
                need = end >= req.targetUs - half ? end + frameUs_ : req.targetUs;
            }
            limit = req.targetUs + ahead;
        } else {
            if (cache_.contains(req.targetUs, half)) continue;
            // Arrastando para a frente, o decoder já está andando: deixa dois
            // frames prontos adiante. Para trás, não há embalo a aproveitar —
            // mas o caminho do keyframe até o alvo passa pelos anteriores, e
            // os últimos deles vão para o cache (a latência do alvo não muda:
            // o seek é o mesmo).
            if (req.mode == DecodeMode::Scrub && req.direction > 0) limit = need + 2 * frameUs_;
            if (backward) deliverStart = std::max<i64>(0, need - backFrames_ * frameUs_);
            if (req.retainPreroll && req.mode == DecodeMode::Still)
                deliverStart = std::max<i64>(0, need - backFrames_ * frameUs_);
        }
        if (durationUs > 0 && need > durationUs - half) need = std::max<i64>(0, durationUs - frameUs_);
        if (eos_ && need > decoderPosUs_) {
            // The last picture can span many timestamps. If it was evicted,
            // seek again for a request inside its presentation interval.
            const i64 endUs = decoderOutputEndUs > decoderPosUs_ ? decoderOutputEndUs : durationUs;
            if (!backend_->info().preciseFrameTiming || need >= endUs) continue;
        }

        // SCRUB com seek: o 1º quadro que sai (o keyframe) já vai para o cache
        // e para a tela enquanto o decoder anda até o alvo exato. Com GOP
        // longo, o dedo vê a imagem mudar na hora em vez de esperar o alvo.
        bool showKeyframe = false;
        if (!reachable_forward(need)) {
            showKeyframe = req.mode == DecodeMode::Scrub;
            if (const Status s = backend_->seek_to_keyframe(need); !s.ok()) {
                AUREA_LOG_ERROR("seek falhou em %lld us: %s", static_cast<long long>(need), s.message().data());
                decoderValid_ = false;
                schedule_retry(gen);
                note_failure();
                continue;
            }
            decoderValid_ = true;
            decoderPosUs_ = -1;   // desconhecido até o primeiro frame sair
            decoderOutputEndUs = 0;
            decoderSeekUs_ = need;
            eos_ = false;
            std::lock_guard<std::mutex> s(statsMutex_);
            ++stats_.seeks;
        }
        const i64 seekTarget = need;

        for (;;) {
            // COALESCÊNCIA: chegou pedido novo enquanto decodificava?
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (!running_ || suspended_ || epoch_ != epoch) break;
                if (requestGen_ != gen && deliverStart >= 0) {
                    // Janela para trás em curso: um alvo novo DENTRO dela só
                    // troca o pedido (o frame dele sai nesta mesma passada).
                    const DecodeRequest nr = request_;
                    const bool inWindow = nr.direction < 0 && nr.mode == req.mode
                                       && nr.targetUs >= deliverStart - half && nr.targetUs <= limit + half;
                    if (!inWindow) break;
                    req = nr;
                    gen = requestGen_;
                    handledGen_ = gen;
                    prefetchAttemptGen = gen;
                    requestNs = requestTimeNs_;
                    if (nr.mode == DecodeMode::Scrub) { need = nr.targetUs; limit = std::min(limit, need); }
                } else if (requestGen_ != gen) {
                    const DecodeRequest nr = request_;
                    if (nr.direction < 0 && nr.mode != DecodeMode::Still) break;   // para trás: o laço externo monta a janela
                    const bool sameKind = (nr.mode == DecodeMode::Playback) == (req.mode == DecodeMode::Playback);
                    const i64 pos = decoderPosUs_ >= 0 ? decoderPosUs_ : seekTarget - half;
                    const bool ahead = decoderPosUs_ < 0 ? nr.targetUs >= seekTarget
                                     : nr.targetUs > pos + half
                                       && nr.targetUs - pos <= backend_->keyframe_interval_us();
                    if (!sameKind || !ahead) break;   // o laço externo decide (talvez um seek)
                    // O alvo novo está à frente e ao alcance: segue andando.
                    req = nr;
                    gen = requestGen_;
                    handledGen_ = gen;
                    prefetchAttemptGen = gen;
                    requestNs = requestTimeNs_;
                    need = nr.targetUs;
                    limit = (nr.mode == DecodeMode::Playback)
                          ? nr.targetUs + frameUs_ * preview_buffer_frames(frameUs_, nr.speed, cache_.prefetch_capacity())
                          : (nr.mode == DecodeMode::Scrub && nr.direction > 0 ? need + 2 * frameUs_ : need);
                    std::lock_guard<std::mutex> s(statsMutex_);
                    ++stats_.forwardRetargets;
                }
            }

            const i64 deliverFrom = showKeyframe                    ? std::numeric_limits<i64>::min() / 4
                                 : deliverStart >= 0                ? deliverStart - half
                                 : (req.mode == DecodeMode::Playback) ? req.targetUs - half
                                                                      : need - half;
            showKeyframe = false;
            FrameRef frame;
            i64 pts = 0;
            bool eos = false;
            const u64 t0 = monotonic_ns();
            const Status s = backend_->next_frame(deliverFrom, frame, pts, eos);
            // Codec fallback may change decoder name/acceleration. Only this
            // worker reads backend metadata; UI/render readers get a snapshot.
            publish_info();
            const f32 ms = static_cast<f32>(static_cast<f64>(monotonic_ns() - t0) * 1e-6);
            if (!s.ok()) {
                if (s.code() == Errc::BudgetExceeded) {
                    // The backend retains its pending output. GPU buffers in
                    // flight are temporary pressure, not a corrupt decoder.
                    // Seeking here discards that output and can repeat forever.
                    schedule_retry(gen, true);
                    break;
                }
                AUREA_LOG_ERROR("decode falhou (%s, alvo %lld us): %s — %.*s",
                    priority_ == MediaPriority::Thumbnail ? "thumbnail" : "video",
                    static_cast<long long>(need), s.message().data(),
                    static_cast<int>(s.detail().size()), s.detail().empty() ? "" : s.detail().data());
                decoderValid_ = false;
                // Sem esta pausa, um arquivo corrompido faria a thread girar
                // em seek+erro sem parar, queimando CPU que o render precisa.
                schedule_retry(gen);
                note_failure();
                break;
            }
            decoderPosUs_ = pts;
            // Batida de trabalho: entregue OU descartado a caminho do alvo.
            if (workCounter_) workCounter_->fetch_add(1, std::memory_order_acq_rel);
            {
                std::lock_guard<std::mutex> st(statsMutex_);
                stats_.decodeMsAvg = stats_.decodeMsAvg == 0.0f ? ms : stats_.decodeMsAvg * 0.9f + ms * 0.1f;
                stats_.consecutiveFailures = 0;   // o decoder voltou a andar
                if (frame) ++stats_.framesDelivered;
                else ++stats_.framesDiscarded;
                if (frame && std::llabs(pts - need) <= half && requestNs) {
                    stats_.lastSeekMs = static_cast<f32>(static_cast<f64>(monotonic_ns() - requestNs) * 1e-6);
                }
                stats_.endOfStream = eos;
            }
            const i64 deliveredEnd = frame && frame->durationUs > 0 ? frame->ptsUs + frame->durationUs : pts;
            if (frame) {
                decoderOutputEndUs = deliveredEnd;
                deliver(std::move(frame), epoch);
            }
            // The first decoded frame reveals actual byte cost. Re-evaluate
            // before decoding ahead so a one-frame budget never throws away
            // future frames only to seek backwards for them on the next tick.
            if (req.mode == DecodeMode::Playback && req.direction > 0) {
                limit = req.targetUs + frameUs_ * preview_buffer_frames(frameUs_, req.speed, cache_.prefetch_capacity());
            }
            const bool coversLimit = deliveredEnd > limit;
            if (eos) { eos_ = true; break; }
            // 0.4.6: adiantando (o alvo já saiu) sem lugar para o próximo no
            // cache: para aqui. Decodificar e perder obrigava um seek ao
            // keyframe quando o quadro fosse pedido.
            if (req.mode == DecodeMode::Playback && req.direction > 0 && pts > req.targetUs + half
                && !cache_.room_ahead(pts)) break;
            if (backend_->info().preciseFrameTiming ? (coversLimit || pts > limit) : pts >= limit - half) break;
        }
    }
}

} // namespace aurea
