// =============================================================================
//  Aurea / project / Mockups.hpp
//
//  A biblioteca de MODELOS do editor: peças prontas (player de música, aviso,
//  conversa, moldura de celular, gráfico…) que entram no projeto aberto como UM
//  grupo de camadas de verdade (formas vetoriais, textos, lugar de imagem).
//
//  Os modelos vêm de um arquivo só, `assets/mockups/modelos.txt`, embutido no
//  motor (cmake/EmbedMockups.cmake) e lido aqui; quem monta é
//  engine/EngineMockups.cpp. As duas interfaces só pedem a lista, inserem e
//  mudam os campos (Engine::mockup_command).
//
//  A composição de dentro guarda `MockupData`: qual modelo é, o valor dos
//  campos, que camada nasceu de cada linha e a MÚSICA ligada. As expressões
//  music(...) e field(...) leem isso a cada quadro: nada vira keyframe, então a
//  música pode mudar de lugar, de corte ou de velocidade.
// =============================================================================
#pragma once

#include "aurea/core/Handle.hpp"
#include "aurea/core/Math.hpp"
#include "aurea/core/Types.hpp"

#include <array>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace aurea {

/// Mora na composição de dentro do grupo. Imutável (troca-se o ponteiro): o
/// histórico e as cópias dividem o mesmo objeto.
struct MockupData {
    std::string model;                  ///< id do modelo ("player_cartao")
    std::string lang = "pt";            ///< idioma dos textos de fábrica
    f32 scale = 1.0f;                   ///< px do desenho → px da composição
    /// Valores dos campos que não moram numa camada (cor, tema, número, falas).
    std::vector<std::pair<std::string, std::string>> values;
    /// Camada criada por linha do modelo (a mesma ordem da receita).
    std::vector<LayerId> layers;
    /// Imagem ou vídeo posto num lugar de mídia: (campo, camada).
    std::vector<std::pair<std::string, LayerId>> media;
    /// A música ligada: a composição e a camada dela e, por garantia, o arquivo
    /// (a camada dividida, colada de novo ou posta num grupo é achada por ele).
    CompositionId musicComp{};
    LayerId musicLayer{};
    AssetId musicAsset{};

    [[nodiscard]] const std::string* value(std::string_view key) const noexcept {
        for (const auto& [k, v] : values) if (k == key) return &v;
        return nullptr;
    }
    void set(std::string_view key, std::string v) {
        for (auto& [k, old] : values) if (k == key) { old = std::move(v); return; }
        values.emplace_back(std::string(key), std::move(v));
    }
};

namespace mockup {

/// Idiomas da biblioteca, na ordem das tabelas do arquivo.
inline constexpr std::array<const char*, 8> kLangs{"pt", "en", "es", "ru", "hi", "ar", "id", "zh"};
[[nodiscard]] u32 lang_index(std::string_view code) noexcept;
using Names = std::array<std::string, 8>;

enum class LineKind : u8 { Shape = 0, Text, Media };

/// Keyframe ou expressão de uma propriedade. `group` < 0 = a camada.
struct Anim {
    i32 group = -1;
    std::string prop;
    std::vector<std::pair<f32, f32>> keys;   ///< (segundos, valor)
    std::string ease;
    std::string expr;
};

/// Uma forma do desenho (um grupo vetorial da camada).
struct Prim {
    std::string kind;                        ///< rect oval line poly star path
    bool join = false;                       ///< entra como mais um caminho do grupo anterior
    std::string args[6];                     ///< números (aceitam conta com W e H)
    std::string data;                        ///< path: desenho no formato do atributo "d"
    std::vector<std::pair<std::string, std::string>> attrs;
    [[nodiscard]] const std::string* attr(std::string_view k) const noexcept {
        for (const auto& [n, v] : attrs) if (n == k) return &v;
        return nullptr;
    }
};

struct Line {
    LineKind kind = LineKind::Shape;
    std::string name;                        ///< nome da camada ("@chave" ou texto)
    std::string args[4];                     ///< texto/mídia: cx cy w h; forma: pivô x y
    std::vector<std::pair<std::string, std::string>> attrs;
    std::string content;                     ///< texto de fábrica ("@chave" ou texto)
    std::string expr;                        ///< expressão do texto-fonte
    std::vector<Prim> prims;
    std::vector<Anim> anims;
    [[nodiscard]] const std::string* attr(std::string_view k) const noexcept {
        for (const auto& [n, v] : attrs) if (n == k) return &v;
        return nullptr;
    }
};

/// Campo fácil. `text` e `media` nascem das linhas; os outros são declarados.
struct Field {
    std::string id, type;                    ///< text media number lines
    std::string label;                       ///< chave do nome
    std::string def;
    f32 lo = 0.0f, hi = 100.0f;
};

struct Model {
    std::string id, category;
    Names name;
    std::string tags;
    f32 w = 1000.0f, h = 600.0f;
    bool full = false;                       ///< ocupa o quadro inteiro (W e H do projeto)
    f32 seconds = 6.0f;
    f32 fit = 0.84f;                         ///< fração do quadro que o desenho ocupa
    f32 y = 0.5f;                            ///< altura do centro no quadro
    bool music = false;
    bool hasTheme = true, light = false;
    std::string in = "pop", out = "fade";
    std::string accent = "#FF6B4A";
    std::vector<Field> fields;
    std::vector<Line> lines;
};

struct Library {
    std::vector<std::pair<std::string, Names>> categories;
    std::vector<std::pair<std::string, Names>> strings;
    std::vector<Model> models;
    std::string error;                       ///< vazio = o arquivo foi lido inteiro
    [[nodiscard]] const Model* find(std::string_view id) const noexcept;
    /// "@chave" → o texto no idioma; sem "@", o próprio texto.
    [[nodiscard]] std::string text(const std::string& ref, u32 lang) const;
};

/// A biblioteca embutida (lida uma vez).
[[nodiscard]] const Library& library();
/// Só para as bancadas: troca a biblioteca antes de qualquer motor abrir.
void replace_library_for_tests(std::string_view source);
/// Lê um arquivo de modelos (os testes usam o do disco).
[[nodiscard]] Library parse_library(std::string_view source);

/// As cores de um modelo: "$accent", "$bg"… → RGBA sRGB. `light` = tema claro.
[[nodiscard]] Vec4 resolve_color(const std::string& token, Vec4 accent, bool light);
[[nodiscard]] bool parse_hex(std::string_view s, Vec4& out) noexcept;
[[nodiscard]] std::string to_hex(Vec4 c);
/// Conta curta com W e H ("W-60", "H/2", "-12.5").
[[nodiscard]] f32 number(const std::string& s, f32 W, f32 H) noexcept;

/// count(texto, t0, t1): o número escrito no texto sobe de 0 até ele, com a
/// mesma escrita (separador, casas, unidade). `p` = 0..1, já com a curva.
[[nodiscard]] std::string count_text(const std::string& text, f64 p);
/// Falas (uma por linha; "[mm:ss.cc] fala" vale pelo tempo da música). Devolve o
/// índice da fala no instante (−1 = antes da primeira) e, em `phase`, quanto da
/// entrada dela já passou (0..1).
[[nodiscard]] i32 line_at(const std::string& lines, f64 seconds, f64 perLine, f64* phase, std::vector<std::string>* out = nullptr);
/// 83.4 → "1:23".
[[nodiscard]] std::string clock_text(f64 seconds);

/// O que music(...) responde num quadro.
struct MusicPoint {
    bool linked = false;      ///< há música ligada e achada
    bool playing = false;
    f64 time = 0.0;           ///< segundo da música que toca agora
    f64 duration = 0.0;       ///< duração do arquivo
    f64 heard = 0.0;          ///< quanto do trecho usado no vídeo já tocou (s do projeto)
    f64 heardTotal = 0.0;     ///< duração do trecho usado no vídeo, com cortes e velocidade
    /// Pedaços do trecho: quando começa nele, quanto dura, e de onde a onde vai no arquivo.
    struct Piece { f64 at = 0.0, length = 0.0, from = 0.0, to = 0.0; };
    std::vector<Piece> pieces;
    f32 gain = 1.0f;          ///< volume da camada no instante (com fades)
    u64 asset = 0;
};
/// Sem música: um som de mentira, sempre igual (prévias e antes de escolher).
[[nodiscard]] f32 demo_level(f64 seconds, i32 band, i32 bands) noexcept;

/// Título e artista gravados no arquivo (ID3v1/v2, MP4, FLAC, Ogg). Falso = nada.
struct AudioTags { std::string title, artist; };
[[nodiscard]] bool read_audio_tags(const std::string& path, AudioTags& out);

} // namespace mockup
} // namespace aurea
