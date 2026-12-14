// =============================================================================
//  Aurea / autoedit / LyricEdit.hpp
//
//  Biblioteca de edits (1.2.0): edit de LETRA aplicado a qualquer música. O
//  primeiro edit, "Tipografia", foi medido quadro a quadro numa referência
//  (build/reference/edits-tipografia1, 1024×576 @30):
//
//   - a letra entra palavra a palavra no tempo cantado, centrada; a frase
//     cresce na tela até a próxima frase começar;
//   - o fundo alterna PRETO e CLARO a cada palavra (às vezes segura); o claro
//     TREMULA quadro a quadro (cinza 150–235 em sRGB) e o preto fica parado;
//   - o texto tem sempre a cor inversa do fundo (preto no claro, cinza claro
//     no preto);
//   - a fonte muda por frase (condensada fina na maioria, arredondada larga,
//     negrito, serifada itálica, cursiva) e a última palavra forte de algumas
//     frases vira DESTAQUE: cursiva enorme digitada letra a letra que entra
//     com um zoom (encolhe de ~6× para 1× em 3 quadros), caixa alta condensada
//     ou caixa alta serifada, com a frase pequena por cima.
//
//  Regras PURAS (testadas no host). A montagem das camadas está em
//  EngineLyricEdit.cpp; a letra vem da transcrição (Whisper) da música.
// =============================================================================
#pragma once

#include "aurea/autoedit/AutoEdit.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace aurea::autoedit::lyric {

/// Ids dos edits da biblioteca (o id desconhecido cai no primeiro).
inline constexpr const char* kTipografia = "tipografia";
[[nodiscard]] const std::vector<std::string>& edit_ids();
[[nodiscard]] std::string resolve_edit(std::string_view id);

/// Fonte da frase.
enum class Look : u8 { Condensed = 0, Rounded, Bold, SerifItalic, Script };
/// Fonte do destaque.
enum class HeroKind : u8 { None = 0, Script, Block, SerifCaps };

inline constexpr f64 kPhraseGap = 0.8;        ///< pausa que fecha a frase (s)
inline constexpr u32 kPhraseMaxWords = 8;
inline constexpr f64 kPhraseMaxSeconds = 4.5;
inline constexpr f64 kHoldAfterPhrase = 1.0;  ///< a última frase antes de uma pausa longa fica mais isto
inline constexpr f64 kLongPause = 2.5;
inline constexpr f64 kTypeMaxSeconds = 0.6;   ///< a cursiva digita no máximo nisto
inline constexpr i32 kHeroMinScore = 18;
inline constexpr f64 kToggleChance = 0.78;    ///< chance de o fundo trocar a cada palavra (medido: 71 trocas em ~95 palavras)
inline constexpr f32 kPunchFrom = 6.0f;       ///< zoom da cursiva ao completar
inline constexpr u32 kPunchFrames = 3;
/// Fundo claro: cinza sRGB sorteado por quadro (medido 140–242, a maioria 150–235).
inline constexpr f32 kLightMin = 150.0f / 255.0f, kLightMax = 235.0f / 255.0f;
/// Texto no preto: cinza claro (sRGB, medido ~0,74–0,86); no claro, quase preto.
inline constexpr f32 kInkOnDark = 0.80f, kInkOnLight = 0.04f;

/// Tamanho (fração do lado curto) e largura de linha (caracteres) por fonte.
struct LookSpec {
    const char* family;
    u16 weight;
    bool italic;
    f32 size;        ///< × lado curto
    f32 tracking;    ///< milésimos de em
    u32 lineChars;
};
[[nodiscard]] const LookSpec& look_spec(Look look) noexcept;
[[nodiscard]] const LookSpec& hero_spec(HeroKind kind) noexcept;

struct State {
    f64 start = 0.0, end = 0.0;   ///< segundos (o tempo das palavras)
    std::string phrase;           ///< a frase pequena (com '\n'), pode ser vazia
    std::string hero;             ///< o destaque mostrado (o prefixo, na cursiva)
    Look look = Look::Condensed;
    HeroKind heroKind = HeroKind::None;
    bool light = false;           ///< fundo claro (que tremula)
    bool punch = false;           ///< o destaque acabou de completar: zoom de entrada
    u32 phrase_index = 0;
};

struct Plan {
    std::vector<State> states;
    f64 start = 0.0, end = 0.0;
};

/// Quebra em linhas de até `maxChars` caracteres (palavras inteiras).
[[nodiscard]] std::string wrap(std::string_view text, u32 maxChars);
/// Os `n` primeiros caracteres (pontos de código UTF-8) e quantos há.
[[nodiscard]] std::string utf8_prefix(std::string_view text, usize n);
[[nodiscard]] usize utf8_length(std::string_view text) noexcept;
/// Maiúsculas (ASCII e Latin-1 acentuado, o que a letra em pt/es/en usa).
[[nodiscard]] std::string upper(std::string_view text);
/// A palavra como aparece na tela: sem vírgula/ponto/dois-pontos no fim (? e ! ficam).
[[nodiscard]] std::string display_word(std::string_view word);

/// Letra colada pelo usuário (a letra ou a TRADUÇÃO, como na referência, que
/// mostra em português uma música cantada em inglês): as palavras dela no lugar
/// das ouvidas, no tempo das ouvidas. A i-ésima palavra colada cai na posição
/// proporcional da sequência ouvida (i·M/N), interpolada dentro da palavra
/// ouvida; quebra de linha vira fim de frase. Sem nada ouvido, vazio.
[[nodiscard]] std::vector<Word> retime_pasted_lyrics(const std::vector<Word>& heard, std::string_view pasted);

/// Frases, destaques, estados e fundo do edit "Tipografia". `seed` sorteia o
/// fundo (o mesmo pedido dá o mesmo edit).
[[nodiscard]] Plan plan_tipografia(const std::vector<Word>& words, Language lang, u32 seed);

} // namespace aurea::autoedit::lyric
