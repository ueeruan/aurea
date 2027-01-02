// =============================================================================
//  Aurea / audio / MusicEnvelope.hpp
//
//  A "altura do som" de uma música inteira, para os modelos que se mexem com
//  ela: 60 medidas por segundo, cada uma com 16 faixas (graves → agudos), o
//  nível e o grave, já esticadas para o volume DESTA música (o trecho calmo
//  desce e o forte enche). Calculada uma vez numa thread de fundo; depois ler um
//  instante é consultar uma tabela: tocar, arrastar e exportar dão o mesmo valor.
// =============================================================================
#pragma once

#include "aurea/audio/Audio.hpp"

#include <array>
#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace aurea::audio {

inline constexpr u32 kEnvelopeRate = 60;
inline constexpr u32 kEnvelopeBands = 16;
/// Por medida: as faixas, o nível e o grave.
inline constexpr u32 kEnvelopeStride = kEnvelopeBands + 2;

struct MusicEnvelope {
    std::vector<u8> rows;           ///< kEnvelopeStride por medida
    f64 seconds = 0.0;
    [[nodiscard]] u32 count() const noexcept { return static_cast<u32>(rows.size() / kEnvelopeStride); }
    /// Canal (0..15 faixa, 16 nível, 17 grave) no segundo `t`, 0..1.
    [[nodiscard]] f32 at(f64 t, u32 channel) const noexcept;
    /// Barra `i` de `n` da música inteira (a forma de onda do player), 0..1.
    [[nodiscard]] f32 overview(u32 i, u32 n) const noexcept;
    /// O mesmo resumo num pedaço do arquivo, em segundos.
    [[nodiscard]] f32 between(f64 from, f64 to) const noexcept;
};

/// Calcula a tabela de um arquivo. Nulo = sem som legível ou cancelado.
[[nodiscard]] std::shared_ptr<const MusicEnvelope> compute_music_envelope(VideoSourceFactory* factory, const AudioAssetRef& ref,
                                                                          const std::atomic<bool>* cancel = nullptr);

class MusicEnvelopeCache {
public:
    MusicEnvelopeCache(VideoSourceFactory* factory, std::function<void()> ready);
    ~MusicEnvelopeCache();
    MusicEnvelopeCache(const MusicEnvelopeCache&) = delete;
    MusicEnvelopeCache& operator=(const MusicEnvelopeCache&) = delete;

    /// Enfileira (nada acontece se já está pronto ou na fila).
    void request(u64 key, const AudioAssetRef& ref);
    /// A tabela pronta, ou nula.
    [[nodiscard]] std::shared_ptr<const MusicEnvelope> find(u64 key) const;
    /// Espera ficar pronta (export). Nula = falhou ou passou do prazo.
    [[nodiscard]] std::shared_ptr<const MusicEnvelope> wait(u64 key, u32 milliseconds) const;
    [[nodiscard]] bool pending(u64 key) const;
    void clear();

private:
    struct Entry {
        u64 key = 0;
        AudioAssetRef ref;
        std::shared_ptr<const MusicEnvelope> table;
        bool done = false;
    };
    void thread_main();
    VideoSourceFactory* factory_;
    std::function<void()> ready_;
    mutable std::mutex mutex_;
    mutable std::condition_variable wake_;
    std::vector<Entry> entries_;
    bool quit_ = false;
    std::atomic<bool> cancel_{false};
    std::thread thread_;
};

} // namespace aurea::audio
