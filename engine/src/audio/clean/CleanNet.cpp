// =============================================================================
//  Aurea / audio / clean / CleanNet.cpp — leitor de pesos e FFT (CleanNet.hpp).
// =============================================================================
#include "CleanNet.hpp"

#include <bit>
#include <cmath>
#include <cstring>
#include <utility>

#if defined(AUREA_AUDIO_NETS)
bool aurea_audio_net_lookup(const char* id, const unsigned char** data, std::size_t* size);   // gerado (cmake/AureaAudioNets.cmake)
#endif

namespace aurea::audio::clean {
namespace {

u32 word(const u8* p) noexcept { return static_cast<u32>(p[0]) | static_cast<u32>(p[1]) << 8 | static_cast<u32>(p[2]) << 16 | static_cast<u32>(p[3]) << 24; }
f32 half(u32 h) noexcept {
    const u32 sign = (h & 0x8000u) << 16, e = (h >> 10) & 31u, m = h & 1023u;
    if (e == 0) { const f32 v = static_cast<f32>(m) * 5.9604644775390625e-8f; return sign ? -v : v; }
    return std::bit_cast<f32>(sign | (e == 31 ? 0x7F800000u : (e + 112u) << 23) | m << 13);
}

} // namespace

NetBytes net_bytes(const char* id) noexcept {
#if defined(AUREA_AUDIO_NETS)
    const unsigned char* data = nullptr;
    std::size_t size = 0;
    if (id && aurea_audio_net_lookup(id, &data, &size)) return {data, size};
#else
    (void)id;
#endif
    return {};
}

NetReader::NetReader(NetBytes bytes) noexcept : at_(bytes.data), end_(bytes.data ? bytes.data + bytes.size : nullptr) {
    if (!at_ || bytes.size < 12 || std::memcmp(at_, "AURANET1", 8) != 0) return;
    left_ = word(at_ + 8);
    at_ += 12;
    ok_ = true;
}

void NetReader::take(std::initializer_list<u32> shape, std::vector<f32>& out) {
    out.clear();
    if (!ok_) return;
    ok_ = false;
    if (left_ == 0 || end_ - at_ < 20) return;
    const u32 type = word(at_);
    usize count = 1;
    u32 i = 0;
    for (const u32 want : shape) { if (i >= 4 || word(at_ + 4 + 4 * i) != want) return; count *= want; ++i; }
    for (; i < 4; ++i) if (word(at_ + 4 + 4 * i) != 1u) return;
    const u32 rows = word(at_ + 4);
    at_ += 20;
    const usize bytes = type == 1 ? count * 2 : type == 2 ? count + static_cast<usize>(rows) * 4 : ~usize{0} - 3, padded = (bytes + 3) / 4 * 4;
    if (rows == 0 || static_cast<usize>(end_ - at_) < padded) return;
    out.resize(count);
    if (type == 1) for (usize k = 0; k < count; ++k) out[k] = half(static_cast<u32>(at_[2 * k]) | static_cast<u32>(at_[2 * k + 1]) << 8);
    else {
        const usize each = count / rows;
        const u8* q = at_ + static_cast<usize>(rows) * 4;
        for (u32 r = 0; r < rows; ++r) {
            const f32 scale = std::bit_cast<f32>(word(at_ + 4 * r));
            for (usize k = 0; k < each; ++k) out[r * each + k] = scale * static_cast<f32>(static_cast<i8>(q[r * each + k]));
        }
    }
    at_ += padded;
    --left_;
    ok_ = true;
}

// --- FFT de fatores pequenos (Stockham: sai na ordem certa) --------------------------
MixedFft::MixedFft(u32 n) : half_(n / 2), turn_(n / 2), split_(n / 2 + 1), a_(n / 2), b_(n / 2) {
    u32 left = half_;
    for (const u32 p : {7u, 5u, 3u, 4u, 2u}) while (left % p == 0) { factors_.push_back(p); left /= p; }
    constexpr f64 kTurn = 2.0 * 3.14159265358979323846;
    for (u32 i = 0; i < half_; ++i) turn_[i] = {static_cast<f32>(std::cos(kTurn * i / half_)), static_cast<f32>(-std::sin(kTurn * i / half_))};
    for (u32 i = 0; i <= half_; ++i) split_[i] = {static_cast<f32>(std::cos(kTurn * i / n)), static_cast<f32>(-std::sin(kTurn * i / n))};
}

namespace {
inline cf times(cf a, cf b) noexcept { return {a.real() * b.real() - a.imag() * b.imag(), a.real() * b.imag() + a.imag() * b.real()}; }
}

void MixedFft::transform() noexcept {
    u32 done = 1;                                  // comprimento já transformado
    for (const u32 p : factors_) {
        const u32 m = half_ / (done * p), stride = half_ / p;
        for (u32 j = 0; j < done; ++j) {
            cf turn[7], mix[7];
            for (u32 q = 0; q < p; ++q) { turn[q] = turn_[q * j * m]; mix[q] = turn_[q * stride]; }
            for (u32 k = 0; k < m; ++k) {
                cf v[7];
                for (u32 q = 0; q < p; ++q) v[q] = times(a_[(j * p + q) * m + k], turn[q]);
                const auto put = [&](u32 r, cf x) { b_[(j + r * done) * m + k] = x; };
                if (p == 2) { put(0, v[0] + v[1]); put(1, v[0] - v[1]); }
                else if (p == 4) {
                    const cf s = v[0] + v[2], d = v[0] - v[2], t = v[1] + v[3], e = v[1] - v[3], i{e.imag(), -e.real()};
                    put(0, s + t); put(1, d + i); put(2, s - t); put(3, d - i);
                } else for (u32 r = 0; r < p; ++r) {
                    cf x = v[0];
                    for (u32 q = 1; q < p; ++q) x += times(v[q], mix[q * r % p]);
                    put(r, x);
                }
            }
        }
        a_.swap(b_);
        done *= p;
    }
}

void MixedFft::forward(const f32* in, cf* out) noexcept {
    for (u32 i = 0; i < half_; ++i) a_[i] = {in[2 * i], in[2 * i + 1]};
    transform();
    for (u32 k = 0; k <= half_; ++k) {
        const cf a = a_[k % half_], b = std::conj(a_[(half_ - k) % half_]), even = 0.5f * (a + b), odd = 0.5f * (a - b);
        out[k] = even + times(split_[k], {odd.imag(), -odd.real()});
    }
}

void MixedFft::inverse(const cf* in, f32* out) noexcept {
    // A inversa é a direta do conjugado.
    for (u32 k = 0; k < half_; ++k) {
        const cf a = in[k], b = std::conj(in[half_ - k]), even = a + b, odd = times(a - b, std::conj(split_[k]));
        a_[k] = std::conj(even + cf{-odd.imag(), odd.real()});
    }
    transform();
    const f32 g = 0.5f / static_cast<f32>(half_);
    for (u32 i = 0; i < half_; ++i) { out[2 * i] = a_[i].real() * g; out[2 * i + 1] = -a_[i].imag() * g; }
}

} // namespace aurea::audio::clean
