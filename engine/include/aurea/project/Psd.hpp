#pragma once
#include "aurea/core/Result.hpp"
#include <span>
#include <string>
#include <vector>

namespace aurea::psd {
// Layer pixels are straight RGBA8. Photoshop-only paint/text/style data is
// rasterized by Photoshop in these channels; editing happens on Aurea layers.
struct Layer {
    std::string name;
    i32 left = 0, top = 0;
    u32 width = 0, height = 0;
    i32 parent = -1;
    bool group = false, visible = true;
    f32 opacity = 1;
    BlendMode blend = BlendMode::Normal;
    std::vector<u8> rgba;
};
struct Document {
    u32 width = 0, height = 0;
    std::vector<Layer> layers; // Photoshop order: front to back.
    bool approximated = false;
};
inline constexpr usize kMaxFileBytes = 128u * 1024u * 1024u;
inline constexpr usize kMaxDecodedBytes = 128u * 1024u * 1024u;
// Bounds decoded layers plus peak channel/mask scratch, before allocation.
[[nodiscard]] Status read(std::span<const u8> bytes, Document& out,
                          usize decodedBudget = kMaxDecodedBytes);

/// Quadros de um GIF/WebP animado, um por imagem DIFERENTE: o quadro igual ao
/// anterior (a "pausa") só aponta para a mesma imagem.
struct FrameStack {
    std::vector<Layer> images;
    std::vector<u32> imageOf;    ///< por quadro: índice em `images`
    std::vector<int> delaysMs;   ///< por quadro
    u64 bytes = 0;               ///< pixels guardados em `images`
    /// Guarda mais um quadro RGBA8 w×h. BudgetExceeded se `images` passaria de `maxBytes`.
    [[nodiscard]] Status add(const u8* rgba, u32 w, u32 h, int delayMs, u64 maxBytes);
};
}

namespace aurea::gif {
/// Recebe cada quadro já composto (RGBA8, válido só durante a chamada). Não
/// pode lançar; `false` para a leitura.
using FrameSink = bool (*)(void* context, const u8* rgba, u32 width, u32 height, int delayMs);
/// Lê os quadros um a um: só a tela atual fica na memória, não a pilha inteira.
/// Arquivo cortado ou com quadro danificado: valem os quadros lidos até ali (Ok
/// com pelo menos um). Vive com a implementação do stb (scene3d/GltfImporter.cpp).
[[nodiscard]] Status decode_frames(const u8* data, usize size, FrameSink sink, void* context) noexcept;
}
