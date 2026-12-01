// =============================================================================
//  Aurea / export / ExportRules.hpp
//
//  Duas regras do export de vídeo que as DUAS interfaces precisam repetir
//  igual ao motor:
//
//  1) O TAMANHO do quadro. "480p" de uma composição 16:9 dava 854×480 — par,
//     mas não múltiplo de 16 (nem de 4: a croma ficava com 427 de largura). O
//     encoder MediaTek do Vivo Y30 (Helio P35) declara passo alinhado em 16
//     (864) e entrega um buffer calculado com a largura crua: o quadro não
//     cabia e o export morria em "buffer do encoder menor que o quadro". O
//     lado MAIOR sai em múltiplo de 16 e o MENOR só par, como antes (1080
//     continua 1080, 1080×1920 continua 1080×1920; altura e largura de
//     retrato são as que todo encoder testa). A proporção muda no
//     máximo meio bloco de 16 — 854→848 é 0,6%, invisível. Composição
//     quadrada fica quadrada (os dois lados pares). O que um encoder ainda
//     recusar o sink do Android resolve trocando para o de software.
//
//  2) O MOTIVO de uma falha, num código estável. A mensagem do motor/sink é
//     diagnóstico em português para o log; a tela mostra o texto do catálogo
//     de cada idioma pelo código (vai nos bits altos de `flags` do progresso,
//     sem mudar o tamanho do POD).
//
//  Header-only: sem .cpp novo para os três sistemas de build.
// =============================================================================
#pragma once

#include <algorithm>
#include <cmath>

#include "aurea/core/Result.hpp"
#include "aurea/core/Types.hpp"

namespace aurea {

/// Alinhamento do lado maior / menor do quadro exportado.
inline constexpr u32 kExportLongSideAlign = 16;
inline constexpr u32 kExportShortSideAlign = 2;

struct ExportFrameSize {
    u32 width = 0;
    u32 height = 0;
};

/// `v` no múltiplo de `a` mais próximo (empate sobe), nunca abaixo de `a`.
[[nodiscard]] inline u32 export_align_nearest(f64 v, u32 a) noexcept {
    if (a == 0) a = 2;
    if (!(v > 0.0) || !std::isfinite(v)) return a;
    const f64 blocks = std::floor(v / static_cast<f64>(a) + 0.5);
    const u32 maxBlocks = std::numeric_limits<u32>::max() / a;
    return std::max<u32>(a, static_cast<u32>(std::min(blocks, static_cast<f64>(maxBlocks))) * a);
}

/// Tamanho do vídeo exportado: o lado menor pedido (`wantShort`, 0 = o da
/// composição) e o maior pela proporção da composição, com os alinhamentos
/// acima. É a regra do motor (Engine::start_export) e o que as telas mostram.
[[nodiscard]] inline ExportFrameSize export_frame_size(u32 compW, u32 compH, u32 wantShort) noexcept {
    ExportFrameSize out;
    if (compW == 0 || compH == 0) return out;
    const u32 compShort = std::min(compW, compH);
    const u32 shortSide = wantShort > 0 ? wantShort : compShort;
    const f64 k = static_cast<f64>(shortSide) / static_cast<f64>(compShort);
    const f64 w = static_cast<f64>(compW) * k;
    const f64 h = static_cast<f64>(compH) * k;
    if (compW == compH) {
        out.width = out.height = export_align_nearest(w, kExportShortSideAlign);
    } else if (compW > compH) {
        out.width = export_align_nearest(w, kExportLongSideAlign);
        out.height = export_align_nearest(h, kExportShortSideAlign);
    } else {
        out.width = export_align_nearest(w, kExportShortSideAlign);
        out.height = export_align_nearest(h, kExportLongSideAlign);
    }
    return out;
}

/// V2 preserves native even dimensions. Codec storage alignment belongs to
/// YuvLayout, not the displayed picture. Scaling rounds only to a chroma pair.
[[nodiscard]] inline ExportFrameSize export_frame_size_v2(u32 compW, u32 compH, u32 wantShort) noexcept {
    if (!compW || !compH) return {};
    const u32 nativeShort = std::min(compW, compH);
    if (!wantShort || wantShort == nativeShort) {
        if ((compW | compH) & 1u) return {}; // Explicit unsupported raster, no silent resize.
        return {compW, compH};
    }
    if (wantShort & 1u) return {};
    const f64 scale = static_cast<f64>(wantShort) / nativeShort;
    return {export_align_nearest(compW * scale, 2), export_align_nearest(compH * scale, 2)};
}

/// Bytes de um quadro NV12/I420 contíguo de `width`×`height` (passo = largura).
[[nodiscard]] inline usize export_yuv420_bytes(u32 width, u32 height) noexcept {
    return static_cast<usize>(width) * height + 2u * static_cast<usize>((width + 1) / 2) * ((height + 1) / 2);
}

/// 0.4.5 (bug "exportação ainda falha"): o maior lado que um pedido de export
/// pode ter. É o teto do sink (FFmpegExportSink::open recusa acima disso); um
/// lado menor PEDIDO acima dele é valor absurdo vindo da ponte (u32 máximo,
/// lixo de memória) e é recusado antes de abrir o encoder. Abaixo dele, o
/// pedido é normalizado (par, alinhado) e o teto do aparelho reduz o resto.
inline constexpr u32 kExportMaxFrameSide = 16'384;

/// 0.4.5: a taxa que vai para um encoder de hardware que anuncia um teto
/// (VideoCapabilities.getBitrateRange no Android). Alguns encoders de
/// fabricante recusam o configure acima do teto (e o export caía no software,
/// lento) em vez de limitar sozinhos. `encoderMaxBps` 0 = teto desconhecido:
/// fica o pedido. Nunca abaixo de 100 kbps (um teto anunciado absurdo não
/// zera a taxa).
[[nodiscard]] inline u32 export_encoder_bitrate_bps(u32 requestedBps, u32 encoderMaxBps) noexcept {
    if (requestedBps == 0 || encoderMaxBps == 0 || requestedBps <= encoderMaxBps) return requestedBps;
    return std::max<u32>(encoderMaxBps, 100'000u);
}

// -----------------------------------------------------------------------------
// Motivo da falha (código estável; o MESMO número nas duas interfaces).
// -----------------------------------------------------------------------------
enum class ExportFailure : u32 {
    None = 0,
    Encoder = 1,          ///< o encoder do aparelho recusou/quebrou (formato, buffer, erro do codec)
    EncoderStalled = 2,   ///< o encoder parou de aceitar quadros (tempo esgotado)
    Render = 3,           ///< a GPU não renderizou o quadro
    GpuMemory = 4,        ///< sem memória (GPU ou RAM) para o export
    Media = 5,            ///< uma mídia do projeto não pôde ser lida
    File = 6,             ///< o arquivo de saída não pôde ser gravado
    Storage = 7,          ///< armazenamento cheio
    RenderHung = 9,       ///< o render travou dentro do driver: só reabrir o app solta a GPU
    Unsupported = 8,      ///< resolução/codec acima do que o aparelho exporta
    Other = 15,
};

/// Onde a falha aconteceu (o motor sabe; a mensagem do sink não é contrato).
enum class ExportStage : u32 { Open = 0, Render = 1, Encode = 2, Finish = 3 };

/// Bits de `flags` do progresso que levam o motivo (24..31).
inline constexpr u32 kExportFailureShift = 24;

[[nodiscard]] inline ExportFailure export_failure_reason(ExportStage stage, Errc code) noexcept {
    switch (code) {
        case Errc::Ok:
        case Errc::Cancelled: return ExportFailure::None;
        case Errc::OutOfRange: return ExportFailure::Other;
        case Errc::StorageFull: return ExportFailure::Storage;
        case Errc::OutOfMemory:
        case Errc::BudgetExceeded:
        case Errc::OutOfDeviceMemory: return ExportFailure::GpuMemory;
        case Errc::DecodeFailed:
        case Errc::MediaSourceMissing:
        case Errc::AssetCorrupted: return ExportFailure::Media;
        case Errc::DeviceLost:
        case Errc::PipelineCompileFailed:
        case Errc::ShaderCompileFailed:
        case Errc::SurfaceLost: return ExportFailure::Render;
        default: break;
    }
    switch (stage) {
        case ExportStage::Open:
            return code == Errc::Timeout ? ExportFailure::EncoderStalled
                 : code == Errc::NotSupported || code == Errc::UnsupportedCodec || code == Errc::UnsupportedFormat
                       ? ExportFailure::Unsupported
                   : code == Errc::IoError ? ExportFailure::File : ExportFailure::Encoder;
        case ExportStage::Render:
            return ExportFailure::Render;
        case ExportStage::Encode:
            return code == Errc::Timeout ? ExportFailure::EncoderStalled : ExportFailure::Encoder;
        case ExportStage::Finish:
            return code == Errc::Timeout ? ExportFailure::EncoderStalled
                   : code == Errc::IoError ? ExportFailure::File : ExportFailure::Encoder;
    }
    return ExportFailure::Other;
}

// -----------------------------------------------------------------------------
// Omega adicionar (área 08, P1-8): taxa de quadros da exportação em três
// escolhas, Baixo | Reduzido | Cheio, sobre a taxa do projeto. A regra vem da
// referência (evidência REA ev_245a51ab…, `iV.oC.Rw`): trabalha em CENTÉSIMOS
// de fps, divide em ponto flutuante de 32 bits e TRUNCA (sem arredondar para
// fps inteiro e sem mínimo):
//   projeto ≤ 15 fps → Baixo = 1/3, Reduzido = 2/3, Cheio = o do projeto;
//   projeto  > 15 fps → Baixo = 1/4, Reduzido = 1/2, Cheio = o do projeto.
// Exemplos: 30 fps → 7,5 e 15; 25 fps → 6,25 e 12,5; 12 fps → 4 e 8.
// As duas telas mostram o rótulo "N fps" com até duas casas por esta conta.
// -----------------------------------------------------------------------------
enum class ExportFpsOption : u32 { Low = 0, Reduced = 1, Full = 2 };

/// Centésimos de fps de uma taxa em quadros por segundo (29,97 → 2997).
[[nodiscard]] inline u32 export_fps100(f64 fps) noexcept {
    if (!(fps > 0.0) || !std::isfinite(fps)) return 0;
    return static_cast<u32>(std::min(std::llround(fps * 100.0), static_cast<long long>(1'000'000)));
}

/// A taxa da escolha, em centésimos de fps (a do projeto também em centésimos).
[[nodiscard]] inline u32 export_fps_option(u32 fps100, ExportFpsOption option) noexcept {
    const f32 v = static_cast<f32>(fps100);
    const bool slow = fps100 <= 1500;
    switch (option) {
        case ExportFpsOption::Full: return fps100;
        case ExportFpsOption::Reduced:
            return slow ? static_cast<u32>((v / 3.0f) * 2.0f) : static_cast<u32>(v / 2.0f);
        case ExportFpsOption::Low:
        default:
            return slow ? static_cast<u32>(v / 3.0f) : static_cast<u32>(v / 4.0f);
    }
}

/// O mesmo, com a escolha pelo número estável das pontes (0 Baixo, 1 Reduzido, 2 Cheio).
[[nodiscard]] inline u32 export_fps_option(u32 fps100, u32 option) noexcept {
    return export_fps_option(fps100, option <= 2 ? static_cast<ExportFpsOption>(option) : ExportFpsOption::Full);
}

} // namespace aurea
