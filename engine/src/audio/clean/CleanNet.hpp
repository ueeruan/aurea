// =============================================================================
//  Aurea / audio / clean / CleanNet.hpp (privado da limpeza de som)
//
//  As duas redes do "Limpar som". As duas são opcionais: sem os pesos (ou sem
//  memória) a conta própria de CleanNoise.cpp e CleanSplit.cpp faz o serviço.
//
//   ruído    DeepFilterNet3 (MIT/Apache-2.0), fala em 48 kHz. Escrita à mão aqui
//            (CleanVoiceNet.cpp): roda quadro a quadro, com memória fixa.
//   divisão  a rede da voz do Spleeter 2stems, no ncnn (CleanSplitNet.cpp).
//            Fica sozinha no arquivo dela e na opção AUREA_AUDIO_SPLIT_NET do
//            CMake: desligada, o recurso segue com a conta própria.
//
//  Pesos: engine/assets/audio (README.md tem procedência, licença e receita).
// =============================================================================
#pragma once

#include "aurea/core/Result.hpp"
#include "aurea/core/Types.hpp"

#include <atomic>
#include <complex>
#include <initializer_list>
#include <memory>
#include <vector>

namespace aurea::audio::clean {

using cf = std::complex<f32>;

/// Bytes de um .anet embutido (`ruido-voz`, `divisao-voz`); nulo = não veio no app.
struct NetBytes { const u8* data = nullptr; usize size = 0; };
[[nodiscard]] NetBytes net_bytes(const char* id) noexcept;

/// Leitor em ordem de um .anet. Forma diferente da esperada ou arquivo cortado
/// deixa `ok()` falso; nada é lido fora dos limites.
class NetReader {
public:
    explicit NetReader(NetBytes bytes) noexcept;
    [[nodiscard]] bool ok() const noexcept { return ok_; }
    [[nodiscard]] bool done() const noexcept { return ok_ && left_ == 0; }
    /// O próximo tensor, em f32.
    void take(std::initializer_list<u32> shape, std::vector<f32>& out);
private:
    const u8* at_;
    const u8* end_;
    u32 left_ = 0;
    bool ok_ = false;
};

/// FFT real de tamanho par com fatores 2, 3, 5 e 7 (960 e 4480 não são potência de 2).
class MixedFft {
public:
    explicit MixedFft(u32 n);
    void forward(const f32* in, cf* out) noexcept;   ///< n → n/2+1
    void inverse(const cf* in, f32* out) noexcept;   ///< n/2+1 → n (já dividido por n)
private:
    void transform() noexcept;                       ///< a_ (direta, tamanho n/2)
    u32 half_;
    std::vector<u32> factors_;
    std::vector<cf> turn_, split_, a_, b_;
};

/// Voz limpa de ruído. Os pesos são só de leitura: vários trechos ao mesmo tempo
/// usam o mesmo objeto.
class VoiceNet {
public:
    struct Weights;
    /// Nulo = sem pesos ou arquivo inválido.
    [[nodiscard]] static std::shared_ptr<const VoiceNet> load();
    /// `in` (48 kHz, mono) → `out`, do mesmo tamanho e no mesmo instante. `speech`
    /// (opcional): quanto de fala a rede vê, em dB sobre o ruído, a cada 10 ms.
    /// falso = cancelado.
    [[nodiscard]] bool run(const f32* in, usize n, f32* out, std::vector<f32>* speech, const std::atomic<bool>* cancel) const;
private:
    std::shared_ptr<const Weights> w_;
};

/// Voz de uma música (canto ou fala).
class SplitNet {
public:
    virtual ~SplitNet() = default;
    /// Nulo = sem a rede neste app, ou sem memória para ela.
    [[nodiscard]] static std::shared_ptr<SplitNet> load() noexcept;
    /// `left`/`right` → a voz de cada lado. Cada chamada usa uma thread.
    [[nodiscard]] virtual Status run(const f32* left, const f32* right, usize n, f32* voiceLeft, f32* voiceRight,
                                     const std::atomic<bool>* cancel) noexcept = 0;
};

} // namespace aurea::audio::clean
