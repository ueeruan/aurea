// =============================================================================
//  Aurea / platform / android / AAudioOutput.cpp
// =============================================================================
#include "AAudioOutput.hpp"

#include "aurea/audio/PresentationClock.hpp"
#include "aurea/core/Log.hpp"

#include <aaudio/AAudio.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <system_error>
#include <thread>
#include <time.h>

namespace aurea::android {
namespace {

aaudio_data_callback_result_t data_cb(AAudioStream* stream, void* user, void* audioData, int32_t numFrames) {
    static_cast<AAudioOutput*>(user)->on_data(reinterpret_cast<AAudioStreamStruct*>(stream), static_cast<f32*>(audioData), numFrames);
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
}

void error_cb(AAudioStream* stream, void* user, aaudio_result_t error) {
    AUREA_LOG_WARN("audio: stream desconectado (%s)", AAudio_convertResultToText(error));
    static_cast<AAudioOutput*>(user)->on_error(reinterpret_cast<AAudioStreamStruct*>(stream));
}

} // namespace

AAudioOutput::~AAudioOutput() { close(); }

Status AAudioOutput::open(audio::AudioRenderFn fn, void* ctx) noexcept {
    std::lock_guard<std::timed_mutex> lock(mutex_);
    fn_ = fn;
    ctx_ = ctx;
    closed_ = false;
    if (stream_) return OkStatus;
    return open_stream_locked();
}

Status AAudioOutput::open_stream_locked() noexcept {
    AAudioStreamBuilder* b = nullptr;
    if (AAudio_createStreamBuilder(&b) != AAUDIO_OK || !b) return Status{Errc::NotSupported, "AAudio indisponivel"};
    AAudioStreamBuilder_setDirection(b, AAUDIO_DIRECTION_OUTPUT);
    AAudioStreamBuilder_setSharingMode(b, AAUDIO_SHARING_MODE_SHARED);
    AAudioStreamBuilder_setPerformanceMode(b, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
    AAudioStreamBuilder_setFormat(b, AAUDIO_FORMAT_PCM_FLOAT);
    AAudioStreamBuilder_setChannelCount(b, static_cast<int32_t>(audio::kMixChannels));
    AAudioStreamBuilder_setSampleRate(b, static_cast<int32_t>(audio::kMixRate));
    AAudioStreamBuilder_setDataCallback(b, &data_cb, this);
    AAudioStreamBuilder_setErrorCallback(b, &error_cb, this);
    AAudioStream* s = nullptr;
    const aaudio_result_t r = AAudioStreamBuilder_openStream(b, &s);
    AAudioStreamBuilder_delete(b);
    if (r != AAUDIO_OK || !s) {
        return Status{Errc::NotSupported, AAudio_convertResultToText(r)};
    }
    sampleRate_ = static_cast<u32>(AAudioStream_getSampleRate(s));
    if (sampleRate_ != audio::kMixRate || AAudioStream_getChannelCount(s) != static_cast<int32_t>(audio::kMixChannels)
        || AAudioStream_getFormat(s) != AAUDIO_FORMAT_PCM_FLOAT) {
        // Sem a conversão do sistema o som sairia na velocidade errada: melhor
        // mudo (o relógio do sistema conduz) do que tocando errado.
        AUREA_LOG_WARN("audio: stream %d Hz / %d canais / formato %d — recusado", AAudioStream_getSampleRate(s),
                       AAudioStream_getChannelCount(s), AAudioStream_getFormat(s));
        AAudioStream_close(s);
        return Status{Errc::NotSupported, "saida de audio sem 48 kHz estereo float"};
    }
    // Quatro bursts. Dois é o mínimo de um instrumento ao vivo; aqui o relógio do vídeo
    // já desconta a latência da saída, então a folga a mais não atrasa nada na tela e
    // segura o som quando a CPU está ocupada com decode e render (dois estalava).
    const int32_t burst = AAudioStream_getFramesPerBurst(s);
    if (burst > 0) AAudioStream_setBufferSizeInFrames(s, burst * 4);
    burst_ = burst;
    seenXRuns_ = 0;
    streamBase_.store(delivered_.load());
    stream_ = reinterpret_cast<AAudioStreamStruct*>(s);
    bufferFrames_ = static_cast<u32>(std::max<int32_t>(0, AAudioStream_getBufferSizeInFrames(s)));
    deviceId_ = AAudioStream_getDeviceId(s);
    latency_.store(bufferFrames_.load(std::memory_order_relaxed), std::memory_order_relaxed);
    AUREA_LOG_INFO("audio: AAudio %u Hz, burst %d, buffer %d quadros", sampleRate_, burst,
                   AAudioStream_getBufferSizeInFrames(s));
    return OkStatus;
}

void AAudioOutput::close_stream_locked() noexcept {
    if (!stream_) return;
    auto* s = reinterpret_cast<AAudioStream*>(stream_);
    if (AAudioStream_requestStop(s) == AAUDIO_OK) {
        aaudio_stream_state_t next = AAUDIO_STREAM_STATE_UNINITIALIZED;
        AAudioStream_waitForStateChange(s, AAUDIO_STREAM_STATE_STOPPING, &next, 100'000'000);
    }
    // O stop não espera o callback (nem o aviso de volume/rota do sistema, que
    // chega por Binder) que já estava em andamento: fechar logo em seguida corre
    // com ele dentro da libaaudio. Mesma folga do Oboe antes do close.
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    AAudioStream_close(s);
    stream_ = nullptr;
    latency_.store(0);
}

i32 AAudioOutput::reopen_locked(bool start) noexcept {
    close_stream_locked();
    if (const Status st = open_stream_locked(); !st.ok()) {
        AUREA_LOG_WARN("audio: reabrir falhou: %s", st.message().data());
        return AAUDIO_ERROR_UNAVAILABLE;
    }
    return start ? AAudioStream_requestStart(reinterpret_cast<AAudioStream*>(stream_)) : AAUDIO_OK;
}

Status AAudioOutput::start() noexcept {
    wantPlaying_.store(true);
    std::lock_guard<std::timed_mutex> lock(mutex_);
    if (closed_) return Status{Errc::InvalidState, "saida de audio fechada"};
    if (!stream_) {
        if (const Status st = open_stream_locked(); !st.ok()) return st;
    }
    auto* s = reinterpret_cast<AAudioStream*>(stream_);
    aaudio_result_t r = AAUDIO_ERROR_DISCONNECTED;
    // Desconectado na pausa: o callback de erro não veio (só vem tocando).
    // Stream morto não volta — reabre já, em vez de devolver o erro para sempre.
    if (AAudioStream_getState(s) != AAUDIO_STREAM_STATE_DISCONNECTED) r = AAudioStream_requestStart(s);
    if (r != AAUDIO_OK) {
        AUREA_LOG_WARN("audio: start recusado (%s, estado %d); reabrindo o stream", AAudio_convertResultToText(r),
                       static_cast<int>(AAudioStream_getState(s)));
        r = reopen_locked(true);
    }
    return r == AAUDIO_OK ? OkStatus : Status{Errc::IoError, AAudio_convertResultToText(r)};
}

void AAudioOutput::stop() noexcept {
    wantPlaying_.store(false);
    std::lock_guard<std::timed_mutex> lock(mutex_);
    if (!stream_) return;
    auto* s = reinterpret_cast<AAudioStream*>(stream_);
    // Pausa + descarta o que estava no buffer: o próximo play não começa com
    // um resto do instante antigo.
    if (AAudioStream_requestPause(s) != AAUDIO_OK) {
        // Stream morto (desconectado) ou num estado que não pausa: fecha; o
        // próximo start abre um novo.
        AUREA_LOG_WARN("audio: pausa recusada (estado %d); stream descartado", static_cast<int>(AAudioStream_getState(s)));
        close_stream_locked();
        return;
    }
    aaudio_stream_state_t next = AAUDIO_STREAM_STATE_UNINITIALIZED;
    AAudioStream_waitForStateChange(s, AAUDIO_STREAM_STATE_PAUSING, &next, 100'000'000);
    // Flush só vale pausado; ainda em PAUSING ele falharia (sem estrago, mas
    // o resto do buffer tocaria no próximo play).
    if (AAudioStream_getState(s) == AAUDIO_STREAM_STATE_PAUSED) AAudioStream_requestFlush(s);
}

void AAudioOutput::close() noexcept {
    wantPlaying_.store(false);
    {
        std::lock_guard<std::timed_mutex> lock(mutex_);
        closed_ = true;
        close_stream_locked();
    }
    // A thread de reabertura (callback de erro) usa `this`: espera ela sair, sem
    // desistir (o destrutor vem depois). Com closed_ ela só pega o lock e termina.
    while (reopening_.load()) std::this_thread::sleep_for(std::chrono::milliseconds(5));
}

bool AAudioOutput::presented(u64 nowNs, i64& frames) noexcept {
    // Saída sendo aberta/fechada agora: sem carimbo desta vez. O AudioEngine segue
    // pela estimativa, em vez de prender o render e a interface até a rota trocar.
    std::unique_lock<std::timed_mutex> lock(mutex_, std::chrono::milliseconds(2));
    if (!lock.owns_lock() || !stream_) return false;
    auto* stream = reinterpret_cast<AAudioStream*>(stream_);
    const i32 device = AAudioStream_getDeviceId(stream);
    if (device != deviceId_) {
        deviceId_ = device;
        latency_.store(bufferFrames_.load(std::memory_order_relaxed), std::memory_order_relaxed);
    }
    int64_t pos = 0, t = 0;
    if (AAudioStream_getTimestamp(stream, CLOCK_MONOTONIC, &pos, &t) != AAUDIO_OK || pos < 0 || t <= 0)
        return false;
    const i64 base = streamBase_.load(std::memory_order_relaxed);
    const i64 delivered = delivered_.load(std::memory_order_acquire);
    if (pos > delivered - base || !audio::presented_at(nowNs, static_cast<u64>(t), base + pos, delivered, frames))
        return false;
    frames = std::max(frames, base);
    if (frames > base && delivered - frames <= 3 * audio::kMixRate) {
        // A2DP/LE can queue much more than the AAudio callback buffer. Keep
        // the measured device delay across temporary timestamp misses.
        latency_.store(static_cast<u32>(delivered - frames), std::memory_order_relaxed);
    }
    return true;
}

u32 AAudioOutput::latency_frames() const noexcept {
    // Sem tocar no stream: ele pode estar sendo fechado/reaberto agora.
    return latency_.load(std::memory_order_relaxed);
}

void AAudioOutput::on_data(AAudioStreamStruct* stream, f32* out, i32 frames) noexcept {
    // 1.2.7: o sistema avisou que o buffer secou (som picotado): um burst a mais por
    // engasgo, até a capacidade do stream. As duas chamadas são permitidas no callback.
    auto* s = reinterpret_cast<AAudioStream*>(stream);
    if (const int32_t xruns = AAudioStream_getXRunCount(s); xruns > seenXRuns_) {
        seenXRuns_ = xruns;
        const int32_t size = AAudioStream_getBufferSizeInFrames(s);
        if (burst_ > 0 && size > 0 && size + burst_ <= AAudioStream_getBufferCapacityInFrames(s)) {
            const int32_t grown = AAudioStream_setBufferSizeInFrames(s, size + burst_);
            if (grown > 0) bufferFrames_.store(static_cast<u32>(grown), std::memory_order_relaxed);
        }
    }
    if (fn_) fn_(ctx_, out, static_cast<u32>(frames));
    else std::memset(out, 0, static_cast<usize>(frames) * audio::kMixChannels * sizeof(f32));
    delivered_.fetch_add(frames, std::memory_order_release);
}

void AAudioOutput::on_error(AAudioStreamStruct* failed) noexcept {
    // Nada de fechar dentro do callback: uma thread à parte reabre.
    failed_.store(failed);
    if (reopening_.exchange(true)) return;
    try {
        std::thread([this] { reopen(); }).detach();
    } catch (const std::system_error&) {
        // Sem thread (limite do processo): o vigia do AudioEngine fecha e reabre.
        AUREA_LOG_WARN("audio: sem thread para reabrir a saida");
        reopening_.store(false);
    }
}

void AAudioOutput::reopen() noexcept {
    {
        std::lock_guard<std::timed_mutex> lock(mutex_);
        // Fechado enquanto a thread nascia: não ressuscita o stream. E o aviso
        // pode ser de um stream que start/stop já trocaram: o novo está são.
        if (!closed_ && stream_ && (stream_ == failed_.load()
            || AAudioStream_getState(reinterpret_cast<AAudioStream*>(stream_)) == AAUDIO_STREAM_STATE_DISCONNECTED)) {
            const aaudio_result_t r = reopen_locked(wantPlaying_.load());
            if (r != AAUDIO_OK) AUREA_LOG_WARN("audio: reabrir/start falhou: %s", AAudio_convertResultToText(r));
        }
    }
    reopening_.store(false);
}

} // namespace aurea::android
