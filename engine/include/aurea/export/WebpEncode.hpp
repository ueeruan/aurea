// =============================================================================
//  Aurea / export / WebpEncode.hpp
//
//  WebP SEM PERDA (1.2.5, pedido dos usuários: "o GIF estraga as bordas"),
//  escrito aqui no motor como o PNG e o GIF (nenhuma biblioteca de fora; o
//  mesmo arquivo sai no Android, no iOS e no PC):
//
//    VP8L   o formato sem perda do WebP (RFC 9649): ARGB de 8 bits com alfa
//           reto e INTEIRO (bordas suaves, sombras e cabelo sem o serrilhado
//           da transparência de 1 bit do GIF). Transformações "subtrair verde"
//           e "preditor" (um modo por bloco de 32×32, o de menor resíduo),
//           LZ77 só com repetição do pixel da esquerda e do de cima (fundo
//           chapado e quadro parado viram quase nada) e Huffman canônico
//           limitado a 15 bits.
//    RIFF   um quadro = "RIFF/WEBP/VP8L"; animado = VP8X + ANIM (laço infinito)
//           + um ANMF por quadro (tela inteira, sem mistura). Quadro igual ao
//           anterior soma o tempo no anterior (como o GIF).
//
//  Os leitores comuns (navegadores, Android, iOS 14+, apps de mensagem) abrem.
// =============================================================================
#pragma once

#include <cstdio>
#include <string>
#include <vector>

#include "aurea/core/Result.hpp"
#include "aurea/core/Types.hpp"

namespace aurea {

/// Lado máximo de um quadro VP8L (14 bits).
inline constexpr u32 kWebpMaxSide = 16384;

/// Um quadro RGBA8 (alfa reto) → o fluxo VP8L (sem o cabeçalho RIFF/chunk).
[[nodiscard]] Status encode_vp8l(const u8* rgba, u32 width, u32 height, bool withAlpha, std::vector<u8>& out) noexcept;

/// Um quadro só, arquivo `.webp` completo (RIFF + VP8L).
[[nodiscard]] Status encode_webp(const u8* rgba, u32 width, u32 height, bool withAlpha, std::vector<u8>& out) noexcept;

/// Duração (ms) do quadro `i` a `fps`, sem deriva acumulada (30 fps → 33,34,33…).
[[nodiscard]] u32 webp_frame_duration_ms(u32 i, f64 fps) noexcept;

/// WebP animado, quadro a quadro (mesmo uso do GifWriter). Um quadro só no
/// fim vira o WebP simples (sem VP8X/ANIM), que qualquer leitor de imagem abre.
class WebpWriter {
public:
    WebpWriter() = default;
    ~WebpWriter();
    WebpWriter(const WebpWriter&) = delete;
    WebpWriter& operator=(const WebpWriter&) = delete;

    [[nodiscard]] Status open(const char* path, u32 width, u32 height, bool alpha) noexcept;
    /// Para a memória (testes): o resultado fica em `bytes()`.
    [[nodiscard]] Status open_memory(u32 width, u32 height, bool alpha) noexcept;
    /// Um quadro RGBA8 (alfa reto) de `width*height`, exibido por `durationMs`.
    [[nodiscard]] Status add_frame(const u8* rgba, u32 durationMs) noexcept;
    /// Grava o último quadro e fecha o arquivo (o tamanho do RIFF é corrigido no fim).
    [[nodiscard]] Status finish() noexcept;
    /// Cancelamento: fecha e apaga o parcial.
    void abort() noexcept;

    [[nodiscard]] const std::vector<u8>& bytes() const noexcept { return mem_; }
    [[nodiscard]] u32 frames_written() const noexcept { return written_; }
    [[nodiscard]] u64 bytes_written() const noexcept { return total_; }

private:
    Status write(const void* p, usize n) noexcept;
    Status flush_pending() noexcept;

    std::FILE* f_ = nullptr;
    std::string path_;
    bool toMemory_ = false;
    std::vector<u8> mem_;
    u32 w_ = 0, h_ = 0;
    bool alpha_ = false;
    std::vector<u8> pending_;      ///< último quadro recebido, ainda não gravado
    u32 pendingMs_ = 0;
    bool hasPending_ = false;
    std::vector<u8> firstVp8l_;    ///< o 1º quadro fica aqui até se saber se há um 2º
    u32 firstMs_ = 0;
    bool headerWritten_ = false;
    u32 written_ = 0;
    u64 total_ = 0;
    std::vector<u8> scratch_;
};

} // namespace aurea
