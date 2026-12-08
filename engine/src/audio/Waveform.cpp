// =============================================================================
//  Aurea / audio / Waveform.cpp — picos multirresolução, calculados uma vez.
//
//  Fase 8D: e guardados em disco. Um áudio de 30 min leva segundos de decode
//  no celular (a thread de fundo esquentando a cada abertura do projeto); os
//  picos do nível 0 são 200 bytes por segundo (360 KB para 30 min). A próxima
//  abertura lê o arquivo e monta os níveis em milissegundos.
// =============================================================================
#include "aurea/audio/Audio.hpp"

#include "aurea/core/Log.hpp"
#include "aurea/core/Thread.hpp"
#include "aurea/core/Time.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <system_error>

namespace aurea::audio {

namespace {
constexpr char kDiskMagic[4] = {'A', 'W', 'V', '2'};

/// Níveis mais grossos a partir do 0: máximo de pares até sobrar um balde.
void build_levels(std::vector<std::vector<u8>>& levels) {
    levels.resize(1);
    while (levels.back().size() > 1) {
        const std::vector<u8>& prev = levels.back();
        std::vector<u8> next((prev.size() + 1) / 2);
        for (usize i = 0; i < next.size(); ++i) {
            next[i] = std::max(prev[2 * i], 2 * i + 1 < prev.size() ? prev[2 * i + 1] : u8{0});
        }
        levels.push_back(std::move(next));
    }
}

/// 1.1.6: onda que mostra as BATIDAS. O pico de cada balde (como era antes) é
/// quase igual do começo ao fim numa música moderna: virava um bloco cheio. A
/// altura agora soma a energia (RMS) com o quanto ela subiu acima da média dos
/// últimos 250 ms, com o grave (bumbo) pesando mais, e é medida contra o trecho
/// mais forte da mídia e da vizinhança (uma introdução baixa continua visível).
class BeatShape {
public:
    explicit BeatShape(i64 total) { level_.reserve(static_cast<usize>(total)); onset_.reserve(static_cast<usize>(total)); }

    /// Um balde de kBaseSamples quadros estéreo.
    void push(const f32* stereo) noexcept {
        constexpr u32 n = WaveformCache::kBaseSamples;
        f64 all = 0.0, low = 0.0;
        for (u32 i = 0; i < n; ++i) {
            const f32 l = std::isfinite(stereo[2 * i]) ? stereo[2 * i] : 0.0f;
            const f32 r = std::isfinite(stereo[2 * i + 1]) ? stereo[2 * i + 1] : 0.0f;
            all += 0.5 * (static_cast<f64>(l) * l + static_cast<f64>(r) * r);   // som fora de fase também conta
            lowA_ += kLow * (0.5f * (l + r) - lowA_);
            lowB_ += kLow * (lowA_ - lowB_);
            low += static_cast<f64>(lowB_) * lowB_;
        }
        const f32 e = follow(envAll_, static_cast<f32>(std::sqrt(all / n)));
        const f32 b = follow(envLow_, static_cast<f32>(std::sqrt(low / n)));
        if (level_.empty()) { meanAll_ = e; meanLow_ = b; }
        meanAll_ += kMean * (e - meanAll_);
        meanLow_ += kMean * (b - meanLow_);
        level_.push_back(pack(e));
        onset_.push_back(pack(std::max(0.0f, e - meanAll_) + 1.5f * std::max(0.0f, b - meanLow_)));
        topLevel_ = std::max(topLevel_, level_.back());
        topOnset_ = std::max(topOnset_, onset_.back());
    }

    /// Enquanto calcula: contra o mais forte até aqui.
    void provisional(usize from, usize to, u8* out) const noexcept {
        for (usize i = from; i < to; ++i) out[i - from] = height(i, std::max<f32>(topLevel_, kFloorLevel), std::max<f32>(topOnset_, kFloorOnset));
    }

    /// Com tudo lido: referência da mídia (percentil 99) e da vizinhança (±6 s).
    void finish(std::vector<u8>& out) const {
        const usize n = std::min(out.size(), level_.size());
        if (!n) return;
        const std::vector<f32> refL = references(level_, n, kFloorLevel);
        const std::vector<f32> refO = references(onset_, n, kFloorOnset);
        for (usize i = 0; i < n; ++i) {
            const f32 at = std::max(0.0f, (static_cast<f32>(i) + 0.5f) / kSecond - 0.5f);
            const usize a = std::min(static_cast<usize>(at), refL.size() - 1), z = std::min(a + 1, refL.size() - 1);
            const f32 t = std::min(1.0f, at - static_cast<f32>(a));
            out[i] = height(i, refL[a] + (refL[z] - refL[a]) * t, refO[a] + (refO[z] - refO[a]) * t);
        }
    }

private:
    static constexpr usize kSecond = kMixRate / WaveformCache::kBaseSamples;
    static constexpr f32 kLow = 0.01944f;      // passa-baixa de 150 Hz (dois polos) a 48 kHz
    static constexpr f32 kRelease = 0.92004f;  // sobe na hora, cai em 60 ms
    static constexpr f32 kMean = 0.0198f;      // média de 250 ms
    static constexpr f32 kScale = 16000.0f;    // u16 com folga (o onset passa de 1)
    static constexpr f32 kFloorLevel = 0.004f * kScale;   // -48 dB: chiado não vira onda cheia
    static constexpr f32 kFloorOnset = 0.004f * kScale;

    static u16 pack(f32 v) noexcept { return static_cast<u16>(std::lround(std::clamp(v * kScale, 0.0f, 65535.0f))); }
    static f32 follow(f32& env, f32 v) noexcept { return env = v > env ? v : v + (env - v) * kRelease; }
    u8 height(usize i, f32 refL, f32 refO) const noexcept {
        refO = std::max(refO, 0.25f * refL);   // som constante não tem batida para realçar
        const f32 h = 0.45f * std::min(1.0f, static_cast<f32>(level_[i]) / refL) + 0.55f * std::min(1.0f, static_cast<f32>(onset_[i]) / refO);
        return static_cast<u8>(std::lround(255.0f * h));
    }
    static std::vector<f32> references(const std::vector<u16>& v, usize n, f32 floor) {
        std::vector<u16> sorted(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(n));
        const usize at = (n - 1) * 99 / 100;
        std::nth_element(sorted.begin(), sorted.begin() + static_cast<std::ptrdiff_t>(at), sorted.end());
        const f32 media = std::max(floor, static_cast<f32>(sorted[at]));
        std::vector<f32> peaks((n + kSecond - 1) / kSecond, 0.0f);
        for (usize i = 0; i < n; ++i) peaks[i / kSecond] = std::max(peaks[i / kSecond], static_cast<f32>(v[i]));
        std::vector<f32> out(peaks.size());
        for (usize i = 0; i < peaks.size(); ++i) {
            f32 near = 0.0f;
            for (usize k = i > 6 ? i - 6 : 0; k < std::min(peaks.size(), i + 7); ++k) near = std::max(near, peaks[k]);
            out[i] = std::max(floor, media * std::pow(std::clamp(near / media, 0.04f, 1.0f), 0.75f));
        }
        return out;
    }

    std::vector<u16> level_, onset_;
    u16 topLevel_ = 0, topOnset_ = 0;
    f32 lowA_ = 0.0f, lowB_ = 0.0f, envAll_ = 0.0f, envLow_ = 0.0f, meanAll_ = 0.0f, meanLow_ = 0.0f;
};

u64 fnv1a(const void* data, usize n, u64 h = 1469598103934665603ull) {
    const auto* p = static_cast<const u8*>(data);
    for (usize i = 0; i < n; ++i) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}
} // namespace

WaveformCache::WaveformCache(VideoSourceFactory* factory) : factory_(factory) {
    thread_ = std::thread([this] { thread_main(); });
}

WaveformCache::~WaveformCache() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        quit_ = true;
    }
    wake_.notify_all();
    if (thread_.joinable()) thread_.join();
    attach(nullptr);
}

void WaveformCache::attach(MemoryManager* memory) noexcept {
    MemoryManager* old = nullptr;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (memory_ == memory) return;
        old = memory_;
        if (old) old->free(MemoryClass::Waveforms, static_cast<usize>(bytes_));
        memory_ = memory;
        if (memory_) memory_->commit(MemoryClass::Waveforms, static_cast<usize>(bytes_));
    }
    // Fora do lock do cache: um trim segura o registro e entra em reclaim().
    if (old) old->unregister_reclaimable(this);
    if (memory) (void)memory->register_reclaimable(this);
}

u64 WaveformCache::budget_locked() const noexcept {
    const u64 b = memory_ ? memory_->budget(MemoryClass::Waveforms) : 0;
    return b ? b : kDefaultBudget;
}

void WaveformCache::account_locked(Entry& e) noexcept {
    u64 now = 0;
    for (const std::vector<u8>& lv : e.levels) now += lv.capacity();
    if (now > e.bytes) {
        bytes_ += now - e.bytes;
        if (memory_) memory_->commit(MemoryClass::Waveforms, static_cast<usize>(now - e.bytes));
    } else if (now < e.bytes) {
        bytes_ -= std::min<u64>(bytes_, e.bytes - now);
        if (memory_) memory_->free(MemoryClass::Waveforms, static_cast<usize>(e.bytes - now));
    }
    e.bytes = now;
}

void WaveformCache::erase_locked(std::unordered_map<u64, Entry>::iterator it) noexcept {
    const u64 b = std::min<u64>(bytes_, it->second.bytes);
    bytes_ -= b;
    if (memory_) memory_->free(MemoryClass::Waveforms, static_cast<usize>(b));
    queue_.erase(std::remove(queue_.begin(), queue_.end(), it->first), queue_.end());
    entries_.erase(it);
    ++evictions_;
}

void WaveformCache::enforce_budget_locked() noexcept {
    const u64 budget = budget_locked();
    const u64 now = monotonic_ns();
    while (bytes_ > budget) {
        auto victim = entries_.end();
        for (auto it = entries_.begin(); it != entries_.end(); ++it) {
            if (activeValid_ && it->first == activeKey_) continue;
            if (it->second.lastQueryNs && now - it->second.lastQueryNs < kRecentNs) continue;
            if (victim == entries_.end() || it->second.lastQueryNs < victim->second.lastQueryNs) victim = it;
        }
        if (victim == entries_.end()) break;   // tudo na tela: não despeja o que se vê
        erase_locked(victim);
    }
}

void WaveformCache::set_disk_directory(std::string dir) {
    if (!dir.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(std::filesystem::u8path(dir), ec);
        if (ec) dir.clear();   // sem pasta: calcula como antes, sem guardar
    }
    std::lock_guard<std::mutex> lock(mutex_);
    diskDir_ = std::move(dir);
}

std::string WaveformCache::disk_path(const AudioAssetRef& ref) const {
    if (diskDir_.empty() || ref.path.empty()) return {};
    // Caminho + duração + tamanho do arquivo (content:// não tem tamanho aqui:
    // fica caminho + duração, que já muda quando a mídia troca de verdade).
    std::error_code ec;
    const u64 size = static_cast<u64>(std::filesystem::file_size(std::filesystem::u8path(ref.path), ec));
    u64 h = fnv1a(ref.path.data(), ref.path.size());
    h = fnv1a(&ref.durationSamples, sizeof(ref.durationSamples), h);
    if (!ec) h = fnv1a(&size, sizeof(size), h);
    char name[40];
    std::snprintf(name, sizeof(name), "%016llx.awv", static_cast<unsigned long long>(h));
    return diskDir_ + "/" + name;
}

bool WaveformCache::load_disk(const std::string& file, i64 total, std::vector<u8>& out) {
    std::FILE* f = std::fopen(file.c_str(), "rb");
    if (!f) return false;
    char magic[4] = {};
    i64 n = -1;
    bool ok = std::fread(magic, 1, 4, f) == 4 && std::memcmp(magic, kDiskMagic, 4) == 0
           && std::fread(&n, sizeof(n), 1, f) == 1 && n == total && n > 0;
    if (ok) {
        out.assign(static_cast<usize>(n), u8{0});
        ok = std::fread(out.data(), 1, out.size(), f) == out.size();
    }
    std::fclose(f);
    if (!ok) {
        // Arquivo truncado/de outra versão: apaga e recalcula (cache corrompido é refeito).
        std::error_code ec;
        std::filesystem::remove(std::filesystem::u8path(file), ec);
    }
    return ok;
}

void WaveformCache::save_disk(const std::string& file, const std::vector<u8>& level0) {
    // Escrita atômica: temporário + rename (um cache pela metade nunca é lido).
    const std::string tmp = file + ".tmp";
    std::FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) return;
    const i64 n = static_cast<i64>(level0.size());
    bool ok = std::fwrite(kDiskMagic, 1, 4, f) == 4 && std::fwrite(&n, sizeof(n), 1, f) == 1
           && std::fwrite(level0.data(), 1, level0.size(), f) == level0.size();
    ok = std::fclose(f) == 0 && ok;
    std::error_code ec;
    if (ok) std::filesystem::rename(std::filesystem::u8path(tmp), std::filesystem::u8path(file), ec);
    if (!ok || ec) {
        AUREA_LOG_WARN("waveform: cache em disco nao gravado");
        std::filesystem::remove(std::filesystem::u8path(tmp), ec);
    }
}

void WaveformCache::request(u64 key, const AudioAssetRef& ref) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = entries_.find(key);
        if (it != entries_.end() && it->second.ref.path == ref.path && it->second.ref.durationSamples == ref.durationSamples) return;
        if (it != entries_.end()) erase_locked(it);   // relink: o antigo não vale mais
        // Bound the base level and its mip pyramid before allocation. Invalid
        // metadata must not turn a timeline request into an unbounded resize.
        const i64 total = ref.durationSamples / kBaseSamples + (ref.durationSamples % kBaseSamples > 0);
        if (ref.durationSamples <= 0 || static_cast<u64>(total) > budget_locked() / 2) return;
        Entry e;
        e.revision = ++nextRevision_;
        e.ref = ref;
        e.total = total;
        e.levels.emplace_back(static_cast<usize>(e.total), u8{0});
        e.lastQueryNs = monotonic_ns();   // pedida agora = está na tela
        auto [ins, ok] = entries_.emplace(key, std::move(e));
        (void)ok;
        account_locked(ins->second);
        queue_.push_back(key);
        enforce_budget_locked();
    }
    wake_.notify_one();
}

bool WaveformCache::query(u64 key, f64 srcStart, f64 samplesPerBucket, u32 count, u8* out) const {
    if (!out || !count) return false;
    std::fill(out, out + count, u8{0});
    if (!std::isfinite(srcStart) || !std::isfinite(samplesPerBucket) || samplesPerBucket <= 0) return false;
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = entries_.find(key);
    if (it == entries_.end() || it->second.failed) { ++misses_; return false; }
    ++hits_;
    const Entry& e = it->second;
    e.lastQueryNs = monotonic_ns();
    // Nível: o mais grosso cujo balde ainda cabe no balde pedido.
    u32 level = 0;
    if (e.done) {
        while (level + 1 < e.levels.size()
               && static_cast<f64>(kBaseSamples << (level + 1)) <= samplesPerBucket) {
            ++level;
        }
    }
    const std::vector<u8>& lv = e.levels[level];
    const f64 unit = static_cast<f64>(kBaseSamples << level);
    const i64 n = static_cast<i64>(lv.size());
    const i64 readyAt = e.done ? n : (e.ready >> level);
    for (u32 b = 0; b < count; ++b) {
        const f64 a = (srcStart + b * samplesPerBucket) / unit;
        const f64 z = (srcStart + (b + 1) * samplesPerBucket) / unit;
        // Clamp in floating point before converting external timeline values.
        const i64 i0 = static_cast<i64>(std::clamp(std::floor(a), 0.0, static_cast<f64>(readyAt)));
        const i64 i1 = std::min(readyAt, std::max(i0 + 1,
            static_cast<i64>(std::clamp(std::ceil(z), 0.0, static_cast<f64>(readyAt)))));
        u8 m = 0;
        for (i64 i = i0; i < i1; ++i) m = std::max(m, lv[static_cast<usize>(i)]);
        out[b] = m;
    }
    return true;
}

f32 WaveformCache::progress(u64 key) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = entries_.find(key);
    if (it == entries_.end() || it->second.failed) return -1.0f;
    return it->second.done ? 1.0f : static_cast<f32>(it->second.ready) / static_cast<f32>(it->second.total);
}

void WaveformCache::clear() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        while (!entries_.empty()) erase_locked(entries_.begin());
        queue_.clear();
        ++version_;
    }
    generation_.fetch_add(1, std::memory_order_acq_rel);
}

u64 WaveformCache::bytes() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return bytes_;
}

u32 WaveformCache::entry_count() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return static_cast<u32>(entries_.size());
}

usize WaveformCache::reclaim(usize targetBytes) noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    const u64 before = bytes_;
    const u64 now = monotonic_ns();
    // Só a "antiga": pronta (ou com falha) e sem consulta recente. A que está
    // sendo calculada ou na tela fica — tirar a da tela só a faria voltar.
    for (;;) {
        if (targetBytes != MemoryManager::kReclaimAll && before - bytes_ >= targetBytes) break;
        auto victim = entries_.end();
        for (auto it = entries_.begin(); it != entries_.end(); ++it) {
            if (activeValid_ && it->first == activeKey_) continue;
            if (!it->second.done && !it->second.failed) continue;
            if (it->second.lastQueryNs && now - it->second.lastQueryNs < kRecentNs) continue;
            if (victim == entries_.end() || it->second.lastQueryNs < victim->second.lastQueryNs) victim = it;
        }
        if (victim == entries_.end()) break;
        erase_locked(victim);
    }
    if (before != bytes_) generation_.fetch_add(1, std::memory_order_acq_rel);
    return static_cast<usize>(before - bytes_);
}

bool WaveformCache::metrics(CacheMetrics& out) const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    out.name = "waveform";
    out.cls = MemoryClass::Waveforms;
    out.stage = TrimStage::OldWaveforms;
    out.bytes = bytes_;
    out.budgetBytes = budget_locked();
    out.entries = static_cast<u32>(entries_.size());
    out.hits = hits_;
    out.misses = misses_;
    out.evictions = evictions_;
    out.version = version_;
    return true;
}

void WaveformCache::thread_main() {
    set_current_thread_name("aurea-waveform");
    set_current_thread_priority(ThreadPriority::Background);
    std::unique_lock<std::mutex> lock(mutex_);
    while (!quit_) {
        wake_.wait(lock, [this] { return quit_ || !queue_.empty(); });
        if (quit_) break;
        const u64 key = queue_.front();
        queue_.erase(queue_.begin());
        auto it = entries_.find(key);
        if (it == entries_.end() || it->second.done) continue;
        const AudioAssetRef ref = it->second.ref;
        const i64 total = it->second.total;
        const std::string disk = disk_path(ref);
        activeKey_ = key;
        activeValid_ = true;
        const u32 version = version_;
        const u64 revision = it->second.revision;
        lock.unlock();

        const u64 t0 = monotonic_ns();
        // Já calculada numa sessão anterior: lê do disco em vez de decodificar.
        std::vector<u8> stored;
        if (!disk.empty() && load_disk(disk, total, stored)) {
            lock.lock();
            activeValid_ = false;
            auto e = entries_.find(key);
            if (e != entries_.end() && version == version_ && revision == e->second.revision) {
                e->second.levels.assign(1, std::move(stored));
                build_levels(e->second.levels);
                e->second.ready = e->second.total;
                e->second.done = true;
                account_locked(e->second);
                enforce_budget_locked();
                AUREA_LOG_INFO("waveform: %.1f s de audio lidos do cache em %.1f ms",
                               static_cast<f64>(total * kBaseSamples) / kMixRate,
                               static_cast<f64>(monotonic_ns() - t0) / 1e6);
            }
            generation_.fetch_add(1, std::memory_order_acq_rel);
            continue;
        }

        // Decoder próprio (cache sem thread, pequeno): não disputa com o som
        // do preview nem com o export.
        AudioBlockCache blocks(factory_, 2ull << 20, false);
        blocks.register_asset(key, ref);
        constexpr i64 kPerBlock = kBlockFrames / kBaseSamples;
        std::vector<u8> chunk(static_cast<usize>(kPerBlock));
        BeatShape shape(total);
        bool failed = false;
        i64 done = 0;
        u32 sinceBump = 0;
        for (i64 b = 0; done < total; ++b) {
            auto blk = blocks.fetch(key, b);
            if (!blk) {
                failed = b == 0;
                break;
            }
            const i64 n = std::min<i64>(kPerBlock, total - done);
            for (i64 i = 0; i < n; ++i) shape.push(blk->pcm.data() + static_cast<usize>(i * kBaseSamples) * 2);
            shape.provisional(static_cast<usize>(done), static_cast<usize>(done + n), chunk.data());
            {
                std::lock_guard<std::mutex> g(mutex_);
                auto e = entries_.find(key);
                // Projeto trocado (clear) ou asset relinkado no meio: para.
                if (e == entries_.end() || quit_ || version != version_ || revision != e->second.revision) break;
                std::copy(chunk.begin(), chunk.begin() + n, e->second.levels[0].begin() + done);
                done += n;
                e->second.ready = done;
            }
            // A UI redesenha a cada ~2 s de áudio pronto, não a cada bloco.
            if (++sinceBump >= 4) {
                sinceBump = 0;
                generation_.fetch_add(1, std::memory_order_acq_rel);
            }
        }
        std::vector<u8> finished(failed ? usize{0} : static_cast<usize>(total), u8{0});
        shape.finish(finished);
        lock.lock();
        activeValid_ = false;
        auto e = entries_.find(key);
        if (e != entries_.end() && version == version_ && revision == e->second.revision) {
            if (failed) {
                e->second.failed = true;
                AUREA_LOG_WARN("waveform: audio ilegivel");
            } else {
                e->second.levels.assign(1, std::move(finished));
                build_levels(e->second.levels);
                e->second.done = true;
                e->second.ready = e->second.total;
                account_locked(e->second);
                AUREA_LOG_INFO("waveform: %.1f s de audio em %.0f ms", static_cast<f64>(total * kBaseSamples) / kMixRate,
                               static_cast<f64>(monotonic_ns() - t0) / 1e6);
                // Só o cálculo COMPLETO vai para o disco (parado no meio = recalcula).
                if (!disk.empty() && done >= total && !quit_) {
                    std::vector<u8> level0 = e->second.levels[0];
                    lock.unlock();
                    save_disk(disk, level0);
                    lock.lock();
                }
                // The entry may be evicted here; do not dereference e after it.
                enforce_budget_locked();
            }
        }
        generation_.fetch_add(1, std::memory_order_acq_rel);
    }
}

} // namespace aurea::audio
