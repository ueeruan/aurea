#pragma once

#include "aurea/core/Types.hpp"

namespace aurea::ai {

/// Preenche buracos de uma imagem com o MI-GAN 512 (Picsart AI Research, MIT)
/// embutido no motor (assets/character/inpaint.*). O Aurea Live2D usa para o que
/// fica escondido atrás das partes: o cenário atrás do personagem, o tronco atrás
/// do braço e da cabeça, o cabelo de trás. Roda na CPU, nada sai do aparelho.
///
/// `rgb`: RGB8 sRGB, `width`×`height`, passo 3; só os pixels com `paint` = 1 mudam.
/// `known`: 1 = pixel que serve de contexto (o resto é tratado como buraco).
/// Cada grupo de buracos vira um recorte quadrado com contexto em volta.
/// false = modelo fora do binário ou sem memória: quem chama usa o preenchimento simples.
[[nodiscard]] bool inpaint_rgb(u8* rgb, u32 width, u32 height, const u8* known, const u8* paint) noexcept;

}  // namespace aurea::ai
