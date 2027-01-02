// =============================================================================
//  Aurea / audio / clean / CleanSplitNet.cpp
//
//  A rede da voz do Spleeter 2stems (Deezer; código MIT, pesos com a ressalva
//  escrita em engine/assets/audio/README.md) no ncnn, em CPU.
//
//  Tudo que é dela está aqui e em engine/assets/audio/divisao-voz.anet. Para tirar
//  do app: AUREA_AUDIO_SPLIT_NET=OFF. `load` passa a devolver nulo e "Separar voz
//  e música" usa a conta própria.
//
//  O original olha 4096 amostras a 44,1 kHz a cada 1024. Aqui a janela tem 4480 a
//  cada 1120 a 48 kHz: a mesma duração (±0,5%), sem reamostrar o som.
// =============================================================================
#include "CleanNet.hpp"

#if defined(AUREA_AUDIO_SPLIT_NET)

#include <datareader.h>
#include <net.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <new>

namespace aurea::audio::clean {
namespace {

constexpr u32 kSize = 4480, kStep = 1120, kLines = kSize / 2 + 1, kSeen = 1024, kBlock = 64;
constexpr u32 kDown[6] = {16, 32, 64, 128, 256, 512}, kUp[6] = {256, 128, 64, 32, 16, 1};

/// Os tensores do .anet na ordem do grafo, com a marca de f32 que o ncnn espera
/// antes dos pesos de convolução. Um tensor por vez na memória.
class Weights final : public ncnn::DataReader {
public:
    struct Piece { std::initializer_list<u32> shape; bool marked; };
    Weights() : in_(net_bytes("divisao-voz")) {
        u32 from = 2;
        for (u32 i = 0; i < 6; ++i) {
            push({kDown[i], from, 5, 5}, true); push({kDown[i]}, false);
            if (i < 5) { push({kDown[i]}, false); push({kDown[i]}, false); }
            from = kDown[i];
        }
        for (u32 i = 0; i < 6; ++i) {
            push({kUp[i], from, 5, 5}, true); push({kUp[i]}, false); push({kUp[i]}, false); push({kUp[i]}, false);
            from = 2 * kUp[i];
        }
        push({2, 1, 4, 4}, true); push({2}, false);
    }
    [[nodiscard]] bool ok() const noexcept { return in_.ok(); }
    [[nodiscard]] bool done() const noexcept { return in_.done() && at_ == now_.size(); }
    int scan(const char*, void*) const override { return 0; }
    size_t read(void* out, size_t size) const override {
        u8* to = static_cast<u8*>(out);
        for (size_t left = size; left;) {
            if (at_ == now_.size() && !next()) return size - left;
            const size_t n = std::min(left, now_.size() - at_);
            std::memcpy(to, now_.data() + at_, n);
            to += n; at_ += n; left -= n;
        }
        return size;
    }
private:
    struct Entry { u32 dims[4]; u32 rank; bool marked; };
    void push(std::initializer_list<u32> shape, bool marked) {
        Entry e{{}, static_cast<u32>(shape.size()), marked};
        std::copy(shape.begin(), shape.end(), e.dims);
        list_.push_back(e);
    }
    bool next() const {
        if (index_ == list_.size()) return false;
        const Entry& e = list_[index_++];
        std::vector<f32> v;
        if (e.rank == 1) in_.take({e.dims[0]}, v); else in_.take({e.dims[0], e.dims[1], e.dims[2], e.dims[3]}, v);
        if (!in_.ok()) return false;
        now_.assign(e.marked ? 4 : 0, 0);
        const size_t head = now_.size();
        now_.resize(head + v.size() * sizeof(f32));
        std::memcpy(now_.data() + head, v.data(), v.size() * sizeof(f32));
        at_ = 0;
        return true;
    }
    std::vector<Entry> list_;
    mutable NetReader in_;
    mutable std::vector<u8> now_;
    mutable size_t at_ = 0, index_ = 0;
};

std::string graph() {
    std::string s;
    u32 layers = 0, blobs = 0;
    const auto line = [&](const std::string& text, u32 made) { s += text + "\n"; ++layers; blobs += made; };
    const auto N = [](u32 v) { return std::to_string(v); };
    line("Input x 0 1 x", 1);
    std::string top = "x";
    u32 from = 2;
    for (u32 i = 0; i < 6; ++i) {
        const std::string n = N(i);
        line("Convolution c" + n + " 1 1 " + top + " c" + n + " 0=" + N(kDown[i]) + " 1=5 3=2 4=1 15=2 14=1 16=2 5=1 6=" + N(kDown[i] * from * 25), 1);
        from = kDown[i];
        if (i == 5) { top = "c5"; break; }
        line("Split s" + n + " 1 2 c" + n + " k" + n + " d" + n, 2);
        line("Scale n" + n + " 1 1 d" + n + " n" + n + " 0=" + N(kDown[i]) + " 1=1", 1);
        line("ReLU r" + n + " 1 1 n" + n + " r" + n + " 0=0.2", 1);
        top = "r" + n;
    }
    for (u32 i = 0; i < 6; ++i) {
        const std::string n = N(i);
        line("Deconvolution u" + n + " 1 1 " + top + " u" + n + " 0=" + N(kUp[i]) + " 1=5 3=2 4=1 15=2 14=1 16=2 5=1 6=" + N(kUp[i] * from * 25) + " 9=1", 1);
        line("Scale m" + n + " 1 1 u" + n + " m" + n + " 0=" + N(kUp[i]) + " 1=1", 1);
        top = "m" + n;
        if (i < 5) { line("Concat j" + n + " 2 1 k" + N(4 - i) + " m" + n + " j" + n + " 0=0", 1); top = "j" + n; }
        from = 2 * kUp[i];
    }
    line("Convolution y 1 1 m5 y 0=2 1=4 2=2 4=3 5=1 6=32 9=4", 1);
    return "7767517\n" + N(layers) + " " + N(blobs) + "\n" + s;
}

class Net final : public SplitNet {
public:
    bool start() {
        net_.opt.num_threads = 1;               // um trecho por thread, com os mesmos pesos
        net_.opt.lightmode = true;
        net_.opt.use_vulkan_compute = false;
        net_.opt.use_local_pool_allocator = false;   // o reservatório segura os blocos: 424 MB em vez de 257
        // A mesma conta em todo aparelho: sem meia precisão onde a CPU tiver.
        net_.opt.use_fp16_packed = net_.opt.use_fp16_storage = net_.opt.use_fp16_arithmetic = net_.opt.use_bf16_storage = false;
        const Weights weights;
        return weights.ok() && net_.load_param_mem(graph().c_str()) == 0 && net_.load_model(weights) == 0 && weights.done();
    }
    Status run(const f32* left, const f32* right, usize n, f32* voiceLeft, f32* voiceRight, const std::atomic<bool>* cancel) noexcept override try {
        const auto stop = [&] { return cancel && cancel->load(std::memory_order_relaxed); };
        MixedFft fft(kSize);
        std::vector<f32> window(kSize), frame(kSize);
        for (u32 i = 0; i < kSize; ++i) window[i] = static_cast<f32>(0.5 - 0.5 * std::cos(2.0 * 3.14159265358979323846 * i / kSize));
        constexpr u32 kLead = kSize - kStep;
        const u32 frames = static_cast<u32>((n + kLead + kStep - 1) / kStep);
        const f32* in[2] = {left, right};
        f32* out[2] = {voiceLeft, voiceRight};
        std::vector<cf> spec[2];
        ncnn::Mat x(static_cast<int>(kSeen), static_cast<int>((frames + kBlock - 1) / kBlock * kBlock), 2, sizeof(f32));
        if (x.empty()) return Errc::OutOfMemory;
        x.fill(0.0f);
        for (u32 c = 0; c < 2; ++c) {
            spec[c].resize(static_cast<usize>(frames) * kLines);
            ncnn::Mat plane = x.channel(static_cast<int>(c));
            for (u32 t = 0; t < frames; ++t) {
                for (u32 i = 0; i < kSize; ++i) { const i64 at = static_cast<i64>(t) * kStep + i - kLead; frame[i] = at >= 0 && at < static_cast<i64>(n) ? in[c][at] * window[i] : 0.0f; }
                cf* s = spec[c].data() + static_cast<usize>(t) * kLines;
                fft.forward(frame.data(), s);
                f32* r = plane.row(static_cast<int>(t));
                for (u32 k = 0; k < kSeen; ++k) r[k] = std::sqrt(s[k].real() * s[k].real() + s[k].imag() * s[k].imag()) * (4096.0f / kSize);
            }
        }
        if (stop()) return Errc::Cancelled;
        ncnn::Mat mask;
        {
            ncnn::Extractor run = net_.create_extractor();
            if (run.input("x", x) != 0) return Errc::OutOfMemory;
            x.release();
            // Em partes: entre elas dá para cancelar.
            ncnn::Mat part;
            for (const char* stage : {"c3", "c5", "u1", "u3", "u4"}) { if (run.extract(stage, part) != 0) return Errc::OutOfMemory; if (stop()) return Errc::Cancelled; }
            part.release();
            if (run.extract("y", mask) != 0) return Errc::OutOfMemory;
        }
        if (stop()) return Errc::Cancelled;
        if (mask.w != static_cast<int>(kSeen) || mask.h < static_cast<int>(frames) || mask.c != 2 || mask.elempack != 1) return Errc::InvalidState;
        for (u32 c = 0; c < 2; ++c) {
            std::fill_n(out[c], n, 0.0f);
            const ncnn::Mat plane = mask.channel(static_cast<int>(c));
            for (u32 t = 0; t < frames; ++t) {
                cf* s = spec[c].data() + static_cast<usize>(t) * kLines;
                const f32* g = plane.row(static_cast<int>(t));
                // A rede só vê até 11 kHz; dali para cima vale a média do fim do que ela vê.
                f32 top = 0.0f;
                for (u32 k = 700; k < kSeen; ++k) top += g[k];
                top /= static_cast<f32>(kSeen - 700);
                for (u32 k = 0; k < kLines; ++k) s[k] *= k < kSeen ? g[k] : top;
                fft.inverse(s, frame.data());
                for (u32 i = 0; i < kSize; ++i) { const i64 at = static_cast<i64>(t) * kStep + i - kLead; if (at >= 0 && at < static_cast<i64>(n)) out[c][at] += frame[i] * window[i] * (1.0f / 1.5f); }
            }
        }
        for (u32 c = 0; c < 2; ++c) for (usize i = 0; i < n; ++i) if (!std::isfinite(out[c][i])) return Errc::InvalidState;
        return OkStatus;
    } catch (const std::bad_alloc&) { return Errc::OutOfMemory; }
private:
    ncnn::Net net_;
};

} // namespace

std::shared_ptr<SplitNet> SplitNet::load() noexcept try {
    auto net = std::make_shared<Net>();
    return net->start() ? net : nullptr;
} catch (const std::bad_alloc&) { return nullptr; }

} // namespace aurea::audio::clean

#else

namespace aurea::audio::clean {
std::shared_ptr<SplitNet> SplitNet::load() noexcept { return nullptr; }
} // namespace aurea::audio::clean

#endif
