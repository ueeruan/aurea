#pragma once
// =============================================================================
//  Aurea / ai / PhotoEnhancer.hpp
//
//  AureaEnchance Image 1.0: restaura e amplia uma FOTO (2x ou 4x). Rede
//  Real-ESRGAN x4plus (BSD-3, embutida), por blocos, com progresso e
//  cancelamento; roda numa thread do chamador, nunca na do render.
//
//  A rede só acrescenta detalhe: a luz e a cor de baixa frequência voltam a ser
//  as da foto, o que a foto já tinha de mais fino que a entrada da rede volta
//  por cima, e o alfa é ampliado à parte.
// =============================================================================
#include "aurea/core/Result.hpp"

#include <atomic>
#include <vector>

namespace aurea::ai {

/// Lado e área máximos do resultado. Acima de 4096 px os decodificadores das
/// plataformas reduzem o arquivo ao reabrir o projeto.
inline constexpr u32 kPhotoMaxSide = 4096;
inline constexpr u64 kPhotoMaxPixels = 12'000'000;

struct PhotoPlan {
    u32 outWidth = 0, outHeight = 0;   ///< tamanho final
    u32 netWidth = 0, netHeight = 0;   ///< entrada da rede (a foto, ou ela reduzida)
    u32 divide = 1;                    ///< média da saída x4 da rede: 1, 2 ou 4
    [[nodiscard]] bool valid() const noexcept { return outWidth && netWidth; }
};
/// `scale` 2 ou 4, limitado pelo teto. Foto que já está no teto sai do mesmo
/// tamanho (restauração). Sem GPU a entrada da rede tem teto menor.
/// Vazio = tamanho inválido.
[[nodiscard]] PhotoPlan plan_photo(u32 width, u32 height, u32 scale, bool gpu = true) noexcept;

class PhotoEnhancer {
public:
    using Progress = void (*)(void* context, f32 fraction);
    struct Report {
        bool gpu = false;
        u32 tiles = 0;
        u64 peakBytes = 0;      ///< ativações da rede na CPU
        f32 milliseconds = 0.0f;
    };
    /// A rede está neste build?
    [[nodiscard]] static bool available() noexcept;
    /// RGBA8 reto, sem folga entre as linhas. `out` = plano.out RGBA8 reto.
    /// Errc::Cancelled quando `cancel` vira verdadeiro (conferido a cada bloco).
    [[nodiscard]] static Status run(const u8* rgba, u32 width, u32 height, u32 scale, const std::atomic<bool>& cancel,
                                    Progress progress, void* context, std::vector<u8>& out, PhotoPlan& plan,
                                    Report* report = nullptr, bool cpuOnly = false) noexcept;
    /// Mistura `enhanced` (w x h) com a foto ampliada: 0 = a foto, 1 = a rede.
    [[nodiscard]] static bool blend(const u8* rgba, u32 width, u32 height, f32 amount, std::vector<u8>& enhanced,
                                    u32 outWidth, u32 outHeight) noexcept;
};

} // namespace aurea::ai
