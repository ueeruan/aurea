// =============================================================================
//  Aurea / audio / clean / CleanStft.hpp (privado da limpeza de som)
//
//  FFT real com tabelas e o espectrograma de um trecho. Janela raiz de Hann de
//  2048 a cada 512 amostras (48 kHz): a soma das janelas ao quadrado é
//  constante, então ganho 1 devolve o som de entrada.
// =============================================================================
#pragma once

#include "aurea/core/Types.hpp"

#include <complex>
#include <vector>

namespace aurea::audio::clean {

using cf = std::complex<f32>;

inline constexpr u32 kFft = 2048;
inline constexpr u32 kHop = 512;
inline constexpr u32 kBins = kFft / 2 + 1;
inline constexpr f32 kRate = 48000.0f;
inline constexpr f32 kBinHz = kRate / kFft;
inline constexpr f32 kFrameRate = kRate / kHop;   ///< quadros do espectrograma por segundo

/// FFT de `n` amostras reais (potência de 2). Cada objeto tem o próprio rascunho:
/// um por thread.
class RealFft {
public:
    explicit RealFft(u32 n);
    void forward(const f32* in, cf* out) noexcept;    ///< n → n/2+1
    void inverse(const cf* in, f32* out) noexcept;    ///< n/2+1 → n (já dividido por n)
    [[nodiscard]] u32 size() const noexcept { return n_; }
private:
    void transform(bool inverse) noexcept;
    u32 n_, half_;
    std::vector<u32> order_;
    std::vector<f32> stageRe_, stageIm_;   ///< giros de cada etapa, em sequência
    std::vector<f32> splitRe_, splitIm_;   ///< giros da separação real
    std::vector<f32> re_, im_;
};

/// quadros × bins, linha = instante.
template <typename T>
struct Grid {
    u32 frames = 0, bins = 0;
    std::vector<T> v;
    void reset(u32 f, u32 b) { frames = f; bins = b; v.assign(static_cast<usize>(f) * b, T{}); }
    [[nodiscard]] T* row(u32 t) noexcept { return v.data() + static_cast<usize>(t) * bins; }
    [[nodiscard]] const T* row(u32 t) const noexcept { return v.data() + static_cast<usize>(t) * bins; }
};

class Stft {
public:
    Stft();
    /// Quadros que cobrem `n` amostras: o quadro t é centrado em t·kHop.
    [[nodiscard]] static u32 frames_for(usize n) noexcept { return static_cast<u32>((n + kHop - 1) / kHop) + 1; }
    void analyze(const f32* x, usize n, Grid<cf>& out);
    void synthesize(const Grid<cf>& in, f32* x, usize n);
private:
    RealFft fft_;
    std::vector<f32> window_, frame_, sum_;
};

} // namespace aurea::audio::clean
