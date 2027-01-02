// =============================================================================
//  Aurea / audio / MusicEnvelope.cpp — ver o cabeçalho.
// =============================================================================
#include "aurea/audio/MusicEnvelope.hpp"
#include "aurea/audio/Spectrum.hpp"
#include "aurea/core/Thread.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace aurea::audio {

f32 MusicEnvelope::at(f64 t, u32 channel) const noexcept {
    const u32 n = count();
    if (!n || channel >= kEnvelopeStride || !std::isfinite(t) || t < 0.0 || t > seconds) return 0.0f;
    const f64 x = std::min(t * kEnvelopeRate, static_cast<f64>(n - 1));
    const u32 i = static_cast<u32>(x), j = std::min(i + 1, n - 1);
    const f32 f = static_cast<f32>(x - i);
    const f32 a = rows[static_cast<usize>(i) * kEnvelopeStride + channel], b = rows[static_cast<usize>(j) * kEnvelopeStride + channel];
    return (a + (b - a) * f) / 255.0f;
}

f32 MusicEnvelope::overview(u32 i, u32 n) const noexcept {
    const u32 c = count();
    if (!c || !n || i >= n) return 0.0f;
    return between(static_cast<f64>(static_cast<u64>(i) * c / n) / kEnvelopeRate, static_cast<f64>(static_cast<u64>(i + 1) * c / n) / kEnvelopeRate);
}

f32 MusicEnvelope::between(f64 from, f64 to) const noexcept {
    const u32 c = count();
    if (!c) return 0.0f;
    if (from > to) std::swap(from, to);
    const usize a = std::min<usize>(c - 1, static_cast<usize>(std::max(0.0, from * kEnvelopeRate + 1e-6)));
    const usize b = std::max<usize>(a + 1, static_cast<usize>(std::max(0.0, to * kEnvelopeRate + 1e-6)));
    f64 sum = 0.0;
    u32 top = 0;
    for (usize k = a; k < b && k < c; ++k) {
        const u32 v = rows[k * kEnvelopeStride + kEnvelopeBands];
        sum += v;
        top = std::max(top, v);
    }
    return static_cast<f32>((0.6 * sum / static_cast<f64>(b - a) + 0.4 * top) / 255.0);
}

std::shared_ptr<const MusicEnvelope> compute_music_envelope(VideoSourceFactory* factory, const AudioAssetRef& ref,
                                                            const std::atomic<bool>* cancel) {
    constexpr i64 kHop = kMixRate / kEnvelopeRate;
    constexpr i64 kHalf = kSpectrumWindow / 2;
    // Teto de 3 horas: um arquivo com a duração errada não reserva memória sem fim.
    const i64 total = std::min<i64>(ref.durationSamples, static_cast<i64>(kMixRate) * 3600 * 3);
    if (!factory || total <= 0) return nullptr;
    AudioBlockCache blocks(factory, 4ull << 20, false);
    blocks.register_asset(1, ref);
    const i64 n = (total + kHop - 1) / kHop;
    std::vector<f32> raw(static_cast<usize>(n) * kEnvelopeStride, 0.0f);
    std::vector<f32> mono(kSpectrumWindow);
    std::shared_ptr<const AudioBlock> held[2];
    i64 heldAt[2] = {-1, -1};
    auto sample_block = [&](i64 b) -> const AudioBlock* {
        for (int k = 0; k < 2; ++k) if (heldAt[k] == b) return held[k].get();
        held[0] = std::move(held[1]); heldAt[0] = heldAt[1];
        held[1] = blocks.fetch(1, b, cancel); heldAt[1] = b;
        return held[1].get();
    };
    for (i64 i = 0; i < n; ++i) {
        if (cancel && cancel->load(std::memory_order_relaxed)) return nullptr;
        // A janela vem centrada no instante: a barra sobe junto com a batida.
        const i64 from = i * kHop - kHalf;
        for (i64 s = 0; s < static_cast<i64>(kSpectrumWindow);) {
            const i64 p = from + s;
            if (p < 0 || p >= total) { mono[static_cast<usize>(s++)] = 0.0f; continue; }
            const i64 b = p / kBlockFrames;
            const AudioBlock* blk = sample_block(b);
            if (!blk) {
                if (i == 0 && b == 0) return nullptr;
                mono[static_cast<usize>(s++)] = 0.0f;
                continue;
            }
            const i64 off = p % kBlockFrames;
            const i64 run = std::min<i64>({static_cast<i64>(kSpectrumWindow) - s, static_cast<i64>(kBlockFrames) - off, total - p});
            for (i64 k = 0; k < run; ++k) {
                const usize at = static_cast<usize>(off + k) * 2;
                mono[static_cast<usize>(s + k)] = at + 1 < blk->pcm.size() ? 0.5f * (blk->pcm[at] + blk->pcm[at + 1]) : 0.0f;
            }
            s += run;
        }
        f32* row = &raw[static_cast<usize>(i) * kEnvelopeStride];
        analyze_spectrum(mono.data(), kSpectrumWindow, kEnvelopeBands, 1.0f, row, row + kEnvelopeBands);
        // 30 a 144 Hz: o bumbo e o baixo.
        row[kEnvelopeBands + 1] = std::max({row[0], row[1], row[2], row[3]});
    }
    // Estica cada canal entre o trecho calmo e o forte DESTA música. Canal quase
    // parado não vira ruído: a faixa mínima é de 15 % da régua (9 dB).
    auto out = std::make_shared<MusicEnvelope>();
    out->seconds = static_cast<f64>(total) / kMixRate;
    out->rows.resize(raw.size());
    std::vector<f32> order;
    for (u32 c = 0; c < kEnvelopeStride; ++c) {
        order.clear();
        for (i64 i = 0; i < n; ++i) if (const f32 v = raw[static_cast<usize>(i) * kEnvelopeStride + c]; v > 0.05f) order.push_back(v);
        f32 lo = 0.0f, hi = 1.0f;
        if (!order.empty()) {
            auto pick = [&](f64 q) {
                auto it = order.begin() + static_cast<std::ptrdiff_t>(q * static_cast<f64>(order.size() - 1));
                std::nth_element(order.begin(), it, order.end());
                return *it;
            };
            hi = std::max(0.2f, pick(0.985));
            lo = std::min(pick(0.12), hi - 0.15f);
            lo = std::max(0.0f, lo - 0.04f);
        }
        // Sobe na hora e desce em ~0,35 s (o olho acompanha).
        const f32 fall = 1.0f / (0.35f * kEnvelopeRate);
        f32 held01 = 0.0f;
        for (i64 i = 0; i < n; ++i) {
            const f32 v = std::clamp((raw[static_cast<usize>(i) * kEnvelopeStride + c] - lo) / (hi - lo), 0.0f, 1.0f);
            held01 = std::max(v, held01 - fall);
            out->rows[static_cast<usize>(i) * kEnvelopeStride + c] = static_cast<u8>(std::lround(held01 * 255.0f));
        }
    }
    return out;
}

MusicEnvelopeCache::MusicEnvelopeCache(VideoSourceFactory* factory, std::function<void()> ready)
    : factory_(factory), ready_(std::move(ready)) {
    thread_ = std::thread([this] { thread_main(); });
}

MusicEnvelopeCache::~MusicEnvelopeCache() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        quit_ = true;
        cancel_.store(true, std::memory_order_relaxed);
    }
    wake_.notify_all();
    if (thread_.joinable()) thread_.join();
}

void MusicEnvelopeCache::request(u64 key, const AudioAssetRef& ref) {
    if (ref.path.empty() || ref.durationSamples <= 0) return;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (Entry& e : entries_) {
            if (e.key != key) continue;
            if (e.ref.path == ref.path && e.ref.durationSamples == ref.durationSamples) return;
            e = Entry{key, ref, nullptr, false};   // religado a outro arquivo
            wake_.notify_all();
            return;
        }
        if (entries_.size() >= 16) entries_.erase(entries_.begin());
        entries_.push_back(Entry{key, ref, nullptr, false});
    }
    wake_.notify_all();
}

std::shared_ptr<const MusicEnvelope> MusicEnvelopeCache::find(u64 key) const {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const Entry& e : entries_) if (e.key == key) return e.table;
    return nullptr;
}

bool MusicEnvelopeCache::pending(u64 key) const {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const Entry& e : entries_) if (e.key == key) return !e.done;
    return false;
}

std::shared_ptr<const MusicEnvelope> MusicEnvelopeCache::wait(u64 key, u32 milliseconds) const {
    std::unique_lock<std::mutex> lock(mutex_);
    std::shared_ptr<const MusicEnvelope> out;
    (void)wake_.wait_for(lock, std::chrono::milliseconds(milliseconds), [&] {
        if (quit_) return true;
        for (const Entry& e : entries_) if (e.key == key) { out = e.table; return e.done; }
        return true;
    });
    return out;
}

void MusicEnvelopeCache::clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    entries_.clear();
}

void MusicEnvelopeCache::thread_main() {
    set_current_thread_name("aurea-envelope");
    set_current_thread_priority(ThreadPriority::Background);
    for (;;) {
        u64 key = 0;
        AudioAssetRef ref;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            auto next = [&]() -> Entry* { for (Entry& e : entries_) if (!e.done) return &e; return nullptr; };
            wake_.wait(lock, [&] { return quit_ || next(); });
            if (quit_) return;
            key = next()->key;
            ref = next()->ref;
        }
        auto table = compute_music_envelope(factory_, ref, &cancel_);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (quit_) return;
            for (Entry& e : entries_)
                if (e.key == key && e.ref.path == ref.path && e.ref.durationSamples == ref.durationSamples) { e.table = std::move(table); e.done = true; }
        }
        wake_.notify_all();
        if (ready_) ready_();
    }
}

} // namespace aurea::audio
