// =============================================================================
//  Aurea / autoedit / AutoEditStyle.hpp
//
//  1.1.4: estilos da edição automática. Os presets antigos (os modelos de
//  legenda animada da 1.0.8) saíram; o AutoEdit recomeça com o ESTILO 1:
//  tipografia cinética palavra a palavra, medida quadro a quadro na referência
//  (build/reference/autoedit-estilo1, 720×1280 @25):
//
//   - batidas de 1–4 palavras; numa batida com palavra forte ela vira o
//     DESTAQUE (Montserrat Bold, grande) e as outras ficam pequenas (SemiBold):
//     as de antes numa linha EM CIMA, alinhada à esquerda da tinta do
//     destaque; as de depois numa linha EMBAIXO, alinhada à direita;
//   - batida sem palavra forte: as palavras pequenas numa linha só, centrada;
//   - cada palavra entra no seu tempo de fala e SOBE ~6,5 % do lado curto
//     (47 px em 720×1280) numa rampa de saída longa (quint, 1,2 s): a subida
//     continua devagar até a batida acabar, mesmo cortada no meio (medido em
//     "hire", "rejection", "hear", "Nobody": 0,82–0,85 do resto por quadro);
//   - opacidade 0→100 % em 0,36 s (quart) e desfoque que some junto com a
//     subida; o destaque ainda encolhe de 108 % para 100 % na mesma curva;
//   - some no corte seco da batida seguinte.
//
//  Regras PURAS (testadas no host): a medição das palavras vem de fora
//  (callback), a montagem das camadas está em EngineAutoEdit.cpp.
// =============================================================================
#pragma once

#include "aurea/autoedit/AutoEdit.hpp"

#include <functional>
#include <string_view>
#include <vector>

namespace aurea::autoedit::style {

inline constexpr std::string_view kStyle1 = "estilo1";
/// Os estilos que existem (na ordem da tela). Id desconhecido → Estilo 1.
[[nodiscard]] const std::vector<std::string_view>& style_ids() noexcept;
[[nodiscard]] std::string_view resolve_style(std::string_view id) noexcept;

/// Fonte do estilo (embutida no app, licença OFL).
inline constexpr const char* kFontFamily = "Montserrat";
inline constexpr u16 kHeroWeight = 700;
inline constexpr u16 kSideWeight = 600;

/// Tamanhos em fração do lado CURTO da composição.
inline constexpr f32 kHeroSize = 0.24f;     ///< "hire" ~0,26, "hundreds" ~0,18
inline constexpr f32 kSideSize = 0.044f;    ///< "Nobody": maiúscula 33 px com "hire" de 259 px (1080)
inline constexpr f32 kSoloSize = 0.050f;
inline constexpr f32 kHeroMaxWidth = 0.72f;   ///< fração da largura
inline constexpr f32 kHeroTracking = -20.0f;  ///< milésimos de em
inline constexpr f32 kSideTracking = -10.0f;
/// Distâncias entre linhas, em fração do corpo do destaque.
/// Em cima: a linha de base da linha pequena fica 0,03 do corpo acima do topo
/// da TINTA do destaque (as hastes de "h", "d", "l"; sem elas, as maiúsculas).
inline constexpr f32 kGapTop = 0.03f;
inline constexpr f32 kGapBottom = 0.16f;
/// Espaço entre palavras, em fração do corpo da linha.
inline constexpr f32 kWordSpace = 0.26f;
/// Linha de cima espalhada sobre a largura do destaque ("Nobody   would",
/// "I  built  my  own"): o espaço cresce até kTopSpreadMax corpos.
inline constexpr f32 kTopSpreadMax = 1.65f;

/// Animação de entrada (segundos e frações), medida quadro a quadro.
inline constexpr f64 kMoveSeconds = 1.2;    ///< subida + escala (cauda longa)
inline constexpr f64 kFadeSeconds = 0.36;   ///< opacidade 0 → 100 %
inline constexpr f64 kBlurSeconds = 0.8;    ///< desfoque → 0
inline constexpr f32 kRise = 0.065f;        ///< × lado curto, de baixo para cima
inline constexpr f32 kBlurSide = 0.30f;     ///< "Desfoque" (3σ) × corpo
inline constexpr f32 kBlurHero = 0.36f;
inline constexpr f32 kHeroFrom = 1.08f;     ///< escala de entrada do destaque

/// Curva de tempo (cubic-bezier normalizada, como no CSS / AE).
struct Ease { f32 x1 = 0.0f, y1 = 0.0f, x2 = 1.0f, y2 = 1.0f; };
/// Subida, escala e desfoque: easeOutQuint (rápida no começo, cauda longa).
inline constexpr Ease kRamp{0.22f, 1.0f, 0.36f, 1.0f};
/// Opacidade: easeOutQuart.
inline constexpr Ease kFadeRamp{0.25f, 1.0f, 0.5f, 1.0f};
/// Valor da curva em t (0..1).
[[nodiscard]] f32 ease_at(const Ease& e, f32 t) noexcept;
[[nodiscard]] inline f32 ramp(f32 t) noexcept { return ease_at(kRamp, t); }
/// A curva cortada em t (0 < t < 1): a parte [0, t] renormalizada para 0..1
/// (mesma forma, só mais curta) e quanto do caminho ela anda (`progress`).
/// Serve para a batida que acaba antes da animação: o último key cai no fim
/// da camada com o valor do meio do caminho, sem deformar a rampa.
[[nodiscard]] Ease cut_ease(const Ease& e, f32 t, f32& progress) noexcept;

/// Pausa que separa batidas, máximo de palavras e de duração.
inline constexpr f64 kBeatGap = 0.30;
inline constexpr u32 kBeatMaxWords = 4;
/// Pontuação mínima do destaque: palavras de conteúdo de 4 letras ("hire",
/// "hear") já valem 18 e são destaque na referência.
inline constexpr i32 kHeroMinScore = 18;
inline constexpr f64 kRepeatGap = 0.35;
/// Colocação: subir custa kPlaceUpCost vezes mais que descer; no 9:16 a
/// batida desce até kPlaceMaxY ("me" de "hire" termina em 0,737 da altura).
inline constexpr f32 kPlaceUpCost = 4.0f;
inline constexpr f32 kPlaceMaxY = 0.76f;
inline constexpr f64 kBeatMaxSeconds = 2.4;
/// A batida fica na tela até o fim da última palavra + isto (sem invadir a próxima).
inline constexpr f64 kBeatHold = 0.35;

enum class Role : u8 { Solo = 0, Top, Hero, Bottom };

struct Beat {
    u32 first = 0, count = 0;   ///< palavras [first, first + count)
    i32 hero = -1;              ///< índice ABSOLUTO do destaque (−1 = sem destaque)
    f64 start = 0.0, end = 0.0; ///< segundos (do tempo das palavras)
};

/// Conectivos (pt/en/es) que nunca viram destaque.
[[nodiscard]] bool is_connector(std::string_view folded) noexcept;
/// Pontuação de fim de frase no fim da palavra (. ! ? …).
[[nodiscard]] bool ends_sentence(std::string_view word) noexcept;
/// Pontuação: a palavra pode ser destaque e quanto vale.
[[nodiscard]] i32 hero_score(std::string_view word, bool last, Language lang);

/// Batidas: quebra no fim de frase, na emenda (`clips`, tempo das palavras),
/// em pausa ≥ kBeatGap, em kBeatMaxWords e kBeatMaxSeconds. Uma palavra forte
/// (pontuação ≥ kHeroMinScore) por batida vira destaque; destaques a < 0,5 s um do outro
/// só se a palavra for muito forte (≥ 26). `start`/`end` já sem sobreposição.
/// Repetição do reconhecedor: a mesma palavra logo depois da anterior (menos
/// de kRepeatGap entre elas) vira uma só ("hire hire" na referência).
[[nodiscard]] std::vector<Word> merge_repeats(const std::vector<Word>& words);

[[nodiscard]] std::vector<Beat> plan_beats(const std::vector<Word>& words, const std::vector<Range>& clips,
                                           Language lang);

/// Medida de uma palavra numa camada de texto com a âncora no centro da
/// caixa: tinta (esquerda/direita) e altura das maiúsculas (topo e linha de
/// base), tudo em px relativos à âncora (y para baixo).
struct WordMetrics {
    f32 inkLeft = 0.0f, inkRight = 0.0f;
    f32 capTop = 0.0f, baseline = 0.0f;
    f32 inkTop = 0.0f;          ///< topo da tinta da própria palavra (hastes); 0 = usa capTop
};
using Measure = std::function<WordMetrics(std::string_view word, f32 size, u16 weight, f32 tracking)>;

struct Placed {
    u32 word = 0;               ///< índice absoluto da palavra
    Role role = Role::Solo;
    f32 x = 0.0f, y = 0.0f;     ///< âncora da camada relativa ao centro da batida (px)
    f32 size = 0.0f;
    u16 weight = kSideWeight;
    f32 tracking = 0.0f;
};
struct Layout {
    std::vector<Placed> words;
    f32 left = 0.0f, top = 0.0f, right = 0.0f, bottom = 0.0f;   ///< caixa da tinta (px, relativa ao centro)
};
/// Posições das palavras da batida (o centro da batida = 0,0). `shortSide` e
/// `width` em px da composição.
[[nodiscard]] Layout layout_beat(const Beat& beat, const std::vector<Word>& words, f32 shortSide, f32 width,
                                 const Measure& measure);

} // namespace aurea::autoedit::style
