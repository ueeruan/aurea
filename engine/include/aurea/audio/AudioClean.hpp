// =============================================================================
//  Aurea / audio / AudioClean.hpp
//
//  Limpeza de som fora do tempo real: tirar ruído, melhorar a voz e separar a
//  voz da música. O som entra e sai em 48 kHz estéreo, em trechos de poucos
//  segundos com folga dos dois lados, então a memória não cresce com a duração.
//
//  Duas redes ajudam (audio/clean/CleanNet.hpp): uma tira o ruído da fala, outra
//  acha a voz numa música. Sem elas (app sem os pesos, pouca memória, ou som em que
//  elas não servem) vale a conta própria, que faz o mesmo serviço.
// =============================================================================
#pragma once

#include "aurea/core/Result.hpp"
#include "aurea/core/Types.hpp"

#include <atomic>

namespace aurea::audio {

/// Muda quando a conta muda: entra no nome do arquivo guardado.
inline constexpr u32 kAudioCleanVersion = 2;

struct CleanSettings {
    f32 denoise = 0.0f;   ///< 0..1: quanto do ruído sai (0 = não mexe)
    f32 voice = 0.0f;     ///< 0..1: voz de estúdio (0 = não mexe)
    [[nodiscard]] bool any() const noexcept { return denoise > 0.0f || voice > 0.0f; }
};

class CleanInput {
public:
    virtual ~CleanInput() = default;
    [[nodiscard]] virtual i64 frames() const noexcept = 0;
    /// `n` quadros estéreo a partir de `at` (dentro de [0, frames)).
    [[nodiscard]] virtual Status read(i64 at, u32 n, f32* stereo) noexcept = 0;
};
class CleanOutput {
public:
    virtual ~CleanOutput() = default;
    [[nodiscard]] virtual Status write(const f32* stereo, u32 n) noexcept = 0;
};

struct CleanControl {
    std::atomic<f32>* progress = nullptr;          ///< 0..1
    const std::atomic<bool>* cancel = nullptr;
    u32 workers = 1;                               ///< trechos ao mesmo tempo (memória × workers)
    bool networks = true;                          ///< falso = só a conta própria
};

/// O que foi medido no arquivo (para a tela e os testes).
struct CleanReport {
    f32 noiseDb = -120.0f;     ///< piso de ruído (dBFS)
    f32 speechDb = -120.0f;    ///< nível da fala ativa (dBFS)
    f32 reverbSeconds = 0.0f;  ///< tempo de eco estimado (T60)
    f32 gainDb = 0.0f;         ///< ganho final até o volume alvo
    u32 humLines = 0;          ///< zumbidos elétricos achados
    bool network = false;      ///< uma rede fez o serviço (falso = a conta própria)
};

[[nodiscard]] Status clean_sound(CleanInput& in, const CleanSettings& settings, CleanOutput& out,
                                 const CleanControl& control, CleanReport* report = nullptr) noexcept;
/// `voice` + `music` = o som de entrada, amostra por amostra.
[[nodiscard]] Status split_voice(CleanInput& in, CleanOutput& voice, CleanOutput& music, const CleanControl& control,
                                 CleanReport* report = nullptr) noexcept;

/// Volume integrado (ITU-R BS.1770-4) de um som estéreo intercalado a 48 kHz, em LUFS.
[[nodiscard]] f64 loudness_lufs(const f32* stereo, usize frames);

} // namespace aurea::audio
