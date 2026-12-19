// =============================================================================
//  Aurea / media / ImageCache.hpp
//
//  Os pixels das fotos do projeto num cache residente com despejo LRU.
//
//  Antes cada foto importada ficava inteira na RAM enquanto o projeto estivesse
//  aberto, dentro de um terço do orçamento do processo: ~15 fotos 1080×1920, as
//  seguintes cada vez mais reduzidas e a 33ª recusada. Agora o projeto guarda
//  um CABEÇALHO por foto (ImagePixels com tamanho e `rgba` vazio, ligado a uma
//  ImageBacking) e os pixels moram aqui: a foto que não está em uso sai e volta
//  do arquivo quando for desenhada, sempre no tamanho gravado.
//
//  Só sai da RAM a foto que pode voltar: veio de um arquivo que existe e há um
//  decodificador da plataforma. As outras (sem caminho, `content://`) ficam
//  residentes como sempre, e o motor as conta no espaço do projeto.
//
//  Threads: tudo é seguro de qualquer thread. A trava do cache é folha: nenhum
//  callback é chamado e nenhum arquivo é decodificado com ela presa.
// =============================================================================
#pragma once

#include "aurea/core/Types.hpp"

#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace aurea {

struct ImagePixels;
class ImageCache;

/// De onde uma foto volta, e os pixels dela quando estão na RAM. Vive enquanto
/// algum cabeçalho (projeto, área de transferência, export) a usar.
struct ImageBacking : std::enable_shared_from_this<ImageBacking> {
    ~ImageBacking();

    std::weak_ptr<ImageCache> cache;
    std::string path;          ///< caminho já resolvido
    u32 width = 0, height = 0; ///< o tamanho GRAVADO: a foto sempre volta nele
    bool oriented = false;     ///< asset kDisplayOriented: gira pelo EXIF e reduz
    /// -1 = ainda não se sabe; 0 = tem transparência; 1 = toda opaca.
    std::atomic<i32> opaque{-1};

private:
    friend class ImageCache;
    enum class State : u8 { Idle, Queued, Loading };
    std::shared_ptr<const ImagePixels> pixels;
    u64 bytes = 0;
    u64 lastUse = 0;         ///< relógio do cache (ordem do LRU)
    u64 wantedNs = 0;        ///< último pedido
    u64 retryNs = 0;         ///< falhou: não antes disto
    u32 failures = 0;
    State state = State::Idle;
    bool consumed = true;    ///< já entregue desde que foi lida (senão não sai)
    bool visible = false;    ///< pedida pelo quadro (false = adiantada)
    bool notify = false;     ///< alguém espera o aviso de que chegou
    bool fixed = false;      ///< o arquivo sumiu com os pixels aqui: não sai mais
};

class ImageCache final : public std::enable_shared_from_this<ImageCache> {
public:
    /// Decodifica o arquivo (pixels crus + orientação EXIF). Qualquer thread.
    using DecodeFn = bool (*)(const std::string& path, ImagePixels& out, void* ctx);
    using ReadyFn = void (*)(void* ctx);

    enum class Result : u8 {
        Ready,     ///< `pixels` preenchido
        Pending,   ///< a caminho: o ready callback avisa
        Missing,   ///< sem pixels (arquivo sumiu ou não decodifica)
    };
    struct Lookup {
        Result result = Result::Missing;
        std::shared_ptr<const ImagePixels> pixels;
    };
    struct Stats {
        u64 residentBytes = 0;   ///< pixels na RAM agora
        u64 peakBytes = 0;       ///< o maior valor até aqui
        u64 limitBytes = 0;
        u32 images = 0;          ///< fotos com cabeçalho vivo
        u32 resident = 0;
        u64 loads = 0;           ///< leituras do arquivo
        u64 evictions = 0;
        u64 failures = 0;
    };

    ImageCache(DecodeFn decode, void* ctx) noexcept : decode_(decode), ctx_(ctx) {}
    ~ImageCache();
    ImageCache(const ImageCache&) = delete;
    ImageCache& operator=(const ImageCache&) = delete;

    /// Uma foto leu do disco: acorda o render. Chamado sem a trava do cache.
    void set_ready_callback(ReadyFn fn, void* ctx) noexcept;
    /// Quanto os pixels podem ocupar. Uma foto em uso nunca sai por isto.
    void set_limit(u64 bytes) noexcept;
    [[nodiscard]] u64 limit() const noexcept;

    /// A foto pode sair e voltar? Arquivo comum que existe (não `content://`).
    [[nodiscard]] static bool reloadable(const std::string& path) noexcept;

    /// Guarda `px` (já no tamanho final) e devolve o cabeçalho. Sem como voltar
    /// do arquivo, devolve os próprios pixels, residentes. Pode lançar bad_alloc.
    [[nodiscard]] std::shared_ptr<const ImagePixels> adopt(ImagePixels&& px, const std::string& path, bool oriented);
    /// Cabeçalho sem ler o arquivo (projeto reaberto): os pixels vêm quando a
    /// foto for usada. Pode lançar bad_alloc.
    [[nodiscard]] std::shared_ptr<const ImagePixels> defer(const std::string& path, u32 width, u32 height, bool oriented);

    /// Os pixels da foto. `wait` = decodifica nesta thread se preciso (export e
    /// ações da tela); senão pede à thread de leitura e devolve Pending.
    /// `urgent` = falta no quadro da tela; falso (miniatura) deixa passar na
    /// frente o que a tela pede, e também avisa quando chega.
    [[nodiscard]] Lookup acquire(const ImagePixels& header, bool wait, bool urgent = true) noexcept;
    /// Adianta a leitura de uma foto que vai aparecer logo.
    void prefetch(const ImagePixels& header) noexcept;
    /// O arquivo falhou várias vezes seguidas?
    [[nodiscard]] bool missing(const ImagePixels& header) const noexcept;

    /// Solta fotos fora de uso até sobrar `keepBytes`. Devolve os bytes soltos.
    u64 trim(u64 keepBytes) noexcept;
    /// Bytes das fotos que não podem mais sair (o arquivo sumiu).
    [[nodiscard]] u64 fixed_bytes() const noexcept;
    [[nodiscard]] Stats stats() const noexcept;

    /// Para a thread de leitura (volta no próximo pedido). Quem é dono do cache
    /// chama antes de soltá-lo.
    void stop() noexcept;

    /// Lê `path` e entrega no tamanho gravado (girando e reduzindo quando o
    /// asset é `oriented`). width/height 0 = o tamanho do arquivo.
    [[nodiscard]] static bool load(DecodeFn decode, void* ctx, const std::string& path, u32 width, u32 height,
                                   bool oriented, ImagePixels& out) noexcept;

private:
    friend struct ImageBacking;
    void forget(ImageBacking& b) noexcept;
    std::shared_ptr<const ImagePixels> make_header(const std::string& path, u32 width, u32 height, bool oriented);
    void insert_locked(ImageBacking& b, std::shared_ptr<const ImagePixels> px, bool consumed) noexcept;
    void dequeue_locked(ImageBacking& b) noexcept;
    u64 evict_locked(u64 keepBytes, const ImageBacking* keep, std::vector<std::shared_ptr<const ImagePixels>>& freed) noexcept;
    void request_locked(ImageBacking& b, bool visible, bool notify, u64 now) noexcept;
    bool decode_into(ImageBacking& b, std::shared_ptr<const ImagePixels>& out) noexcept;
    void finish_locked(ImageBacking& b, const std::shared_ptr<const ImagePixels>& px, bool consumed) noexcept;
    [[nodiscard]] ImageBacking* next_locked(u64 now, u64& wakeNs) noexcept;
    void worker() noexcept;

    DecodeFn decode_ = nullptr;
    void* ctx_ = nullptr;
    mutable std::mutex mutex_;
    std::condition_variable work_;     ///< a thread de leitura
    std::condition_variable done_;     ///< quem espera uma leitura em andamento
    std::vector<ImageBacking*> all_;
    std::vector<ImageBacking*> queue_;   ///< `forget` tira a que morreu
    std::thread thread_;
    ReadyFn ready_ = nullptr;
    void* readyCtx_ = nullptr;
    u64 limit_ = ~0ull;
    u64 resident_ = 0;
    u64 clock_ = 0;
    bool stopping_ = false;
    Stats stats_{};
};

/// Os pixels de um cabeçalho do projeto OU de um ImagePixels comum (testes, AE,
/// ferramentas). Para o comum o ponteiro não é dono: vale o que o objeto durar.
[[nodiscard]] ImageCache::Lookup image_pixels(const ImagePixels* header, bool wait) noexcept;
/// Só os pixels, esperando a leitura. nullptr = sem foto.
[[nodiscard]] std::shared_ptr<const ImagePixels> load_image_pixels(const std::shared_ptr<const ImagePixels>& header) noexcept;

/// Começa a ler uma foto que vai aparecer logo (nada a fazer para a comum).
void prefetch_image_pixels(const ImagePixels* header) noexcept;
/// 1 = toda opaca, 0 = tem transparência (ou não há foto), -1 = ainda não lida.
[[nodiscard]] i32 image_coverage(const ImagePixels* header) noexcept;

} // namespace aurea
