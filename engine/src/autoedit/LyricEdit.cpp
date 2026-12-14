// Biblioteca de edits (1.2.0): regras puras do edit de letra "Tipografia".
// Ver include/aurea/autoedit/LyricEdit.hpp e build/reference/edits-tipografia1.
#include "aurea/autoedit/LyricEdit.hpp"

#include "aurea/autoedit/AutoEditStyle.hpp"

#include <algorithm>
#include <cmath>

namespace aurea::autoedit::lyric {

const std::vector<std::string>& edit_ids() {
    static const std::vector<std::string> ids{kTipografia};
    return ids;
}

std::string resolve_edit(std::string_view id) {
    for (const auto& known : edit_ids()) if (known == id) return known;
    return kTipografia;
}

const LookSpec& look_spec(Look look) noexcept {
    // Medido na referência (altura da tinta ÷ altura do quadro 576): frase
    // condensada ~6 %, arredondada larga com tracking alto, negrito menor.
    static const LookSpec specs[] = {
        {"Barlow Semi Condensed", 400, false, 0.110f, 0.0f, 22},
        {"Nunito SemiBold", 600, false, 0.085f, 140.0f, 12},
        {"Montserrat", 600, false, 0.085f, -10.0f, 20},
        {"Afx Libre Caslon Text", 400, true, 0.105f, 0.0f, 16},
        {"Great Vibes", 400, false, 0.170f, 0.0f, 14},
    };
    return specs[std::min<usize>(static_cast<usize>(look), std::size(specs) - 1)];
}

const LookSpec& hero_spec(HeroKind kind) noexcept {
    static const LookSpec specs[] = {
        {"Barlow Semi Condensed", 400, false, 0.075f, 0.0f, 22},   // None (não usado)
        {"Great Vibes", 400, false, 0.560f, 0.0f, 999},            // "Passado", "Forças"
        {"Anton", 400, false, 0.130f, 0.0f, 999},                  // "DE RESPIRAR"
        {"Cinzel", 400, false, 0.140f, 20.0f, 999},                // "CONTOU"
    };
    return specs[std::min<usize>(static_cast<usize>(kind), std::size(specs) - 1)];
}

usize utf8_length(std::string_view text) noexcept {
    usize n = 0;
    for (const char c : text) if ((static_cast<unsigned char>(c) & 0xC0) != 0x80) ++n;
    return n;
}

std::string utf8_prefix(std::string_view text, usize n) {
    usize count = 0, i = 0;
    for (; i < text.size(); ++i) {
        if ((static_cast<unsigned char>(text[i]) & 0xC0) != 0x80) {
            if (count == n) break;
            ++count;
        }
    }
    return std::string(text.substr(0, i));
}

std::string upper(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (usize i = 0; i < text.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        if (c >= 'a' && c <= 'z') { out.push_back(static_cast<char>(c - 32)); continue; }
        // Latin-1 em UTF-8: C3 A0..BE (à..þ, menos ÷ C3 B7) → C3 80..9E.
        if (c == 0xC3 && i + 1 < text.size()) {
            const unsigned char d = static_cast<unsigned char>(text[i + 1]);
            out.push_back(static_cast<char>(c));
            out.push_back(static_cast<char>(d >= 0xA0 && d <= 0xBE && d != 0xB7 ? d - 0x20 : d));
            ++i;
            continue;
        }
        out.push_back(static_cast<char>(c));
    }
    return out;
}

std::string display_word(std::string_view word) {
    std::string w(word);
    while (!w.empty() && (w.back() == ',' || w.back() == '.' || w.back() == ';' || w.back() == ':' || w.back() == ' '))
        w.pop_back();
    while (!w.empty() && w.front() == ' ') w.erase(w.begin());
    return w;
}

std::string wrap(std::string_view text, u32 maxChars) {
    std::string out, line;
    usize start = 0;
    while (start < text.size()) {
        usize end = text.find(' ', start);
        if (end == std::string_view::npos) end = text.size();
        const std::string_view word = text.substr(start, end - start);
        start = end + 1;
        if (word.empty()) continue;
        if (!line.empty() && utf8_length(line) + 1 + utf8_length(word) > maxChars) {
            if (!out.empty()) out.push_back('\n');
            out += line;
            line.clear();
        }
        if (!line.empty()) line.push_back(' ');
        line += word;
    }
    if (!line.empty()) { if (!out.empty()) out.push_back('\n'); out += line; }
    return out;
}

namespace {

/// Sorteio determinístico (splitmix64) para o fundo.
f64 unit(u64 x) noexcept {
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    x ^= x >> 31;
    return static_cast<f64>(x >> 11) * (1.0 / 9007199254740992.0);
}

struct Phrase { usize first = 0, count = 0; };

} // namespace

std::vector<Word> retime_pasted_lyrics(const std::vector<Word>& heardIn, std::string_view pasted) {
    std::vector<Word> heard;
    for (const Word& w : heardIn) if (std::isfinite(w.start) && std::isfinite(w.end) && w.end >= w.start) heard.push_back(w);
    std::sort(heard.begin(), heard.end(), [](const Word& a, const Word& b) { return a.start < b.start; });
    std::vector<Word> out;
    if (heard.empty()) return out;
    // Palavras coladas; a quebra de linha fecha a frase (ganha um ponto se não tiver pontuação).
    std::vector<std::string> pastedWords;
    usize i = 0;
    while (i < pasted.size()) {
        while (i < pasted.size() && (pasted[i] == ' ' || pasted[i] == '\t' || pasted[i] == '\r')) ++i;
        if (i < pasted.size() && pasted[i] == '\n') {
            if (!pastedWords.empty()) {
                std::string& last = pastedWords.back();
                const char c = last.back();
                if (c != '.' && c != '!' && c != '?' && c != ',' && c != ';' && c != ':') last.push_back('.');
            }
            ++i;
            continue;
        }
        usize j = i;
        while (j < pasted.size() && pasted[j] != ' ' && pasted[j] != '\t' && pasted[j] != '\r' && pasted[j] != '\n') ++j;
        if (j > i && pastedWords.size() < 20000) pastedWords.emplace_back(pasted.substr(i, j - i));
        i = j;
    }
    const usize N = pastedWords.size(), M = heard.size();
    if (N == 0) return out;
    out.reserve(N);
    for (usize k = 0; k < N; ++k) {
        const f64 x = static_cast<f64>(k) * static_cast<f64>(M) / static_cast<f64>(N);
        const usize idx = std::min<usize>(M - 1, static_cast<usize>(x));
        const f64 frac = x - static_cast<f64>(idx);
        const Word& h = heard[idx];
        out.push_back({pastedWords[k], h.start + frac * (h.end - h.start), h.end});
    }
    for (usize k = 0; k + 1 < out.size(); ++k) out[k].end = std::max(out[k].start, std::min(out[k].end, out[k + 1].start));
    return out;
}

Plan plan_tipografia(const std::vector<Word>& input, Language lang, u32 seed) {
    Plan plan;
    std::vector<Word> sorted = style::merge_repeats(input);
    std::sort(sorted.begin(), sorted.end(), [](const Word& a, const Word& b) { return a.start < b.start; });
    std::vector<Word> words;
    std::vector<bool> sentenceEnd, commaEnd;   // a pontuação some da tela, mas fecha a frase (a vírgula, depois de 3 palavras)
    for (const Word& w : sorted) {
        Word c = w;
        c.text = display_word(w.text);
        if (c.text.empty() || !std::isfinite(c.start) || !std::isfinite(c.end) || c.end < c.start) continue;
        sentenceEnd.push_back(style::ends_sentence(w.text));
        commaEnd.push_back(!w.text.empty() && (w.text.back() == ',' || w.text.back() == ';' || w.text.back() == ':'));
        words.push_back(std::move(c));
    }
    if (words.empty()) return plan;
    // Frases: fim de frase, pausa, palavras demais ou tempo demais.
    std::vector<Phrase> phrases;
    Phrase cur{0, 0};
    for (usize i = 0; i < words.size(); ++i) {
        if (cur.count > 0) {
            const Word& prev = words[i - 1];
            const bool brk = sentenceEnd[i - 1] || (commaEnd[i - 1] && cur.count >= 3) || words[i].start - prev.end >= kPhraseGap || cur.count >= kPhraseMaxWords
                || words[i].start - words[cur.first].start >= kPhraseMaxSeconds;
            if (brk) { phrases.push_back(cur); cur = Phrase{i, 0}; }
        }
        ++cur.count;
    }
    phrases.push_back(cur);

    // Ordem das fontes das frases (a condensada domina, como na referência).
    static const Look cycle[] = {Look::Condensed, Look::Rounded, Look::Condensed, Look::Condensed, Look::SerifItalic,
                                 Look::Condensed, Look::Bold, Look::Script, Look::Condensed, Look::Condensed};
    static const HeroKind heroCycle[] = {HeroKind::Script, HeroKind::Block, HeroKind::Script, HeroKind::SerifCaps};
    u32 heroCount = 0;
    bool light = false;
    u64 draws = 0;
    plan.start = words.front().start;
    for (usize p = 0; p < phrases.size(); ++p) {
        const Phrase& ph = phrases[p];
        Look look = cycle[p % std::size(cycle)];
        // Destaque: a ÚLTIMA palavra forte da frase, em uma de cada ~3 frases
        // (ou sempre, se for muito forte). "de respirar": o conectivo antes vai junto no bloco.
        const usize lastIdx = ph.first + ph.count - 1;
        const i32 score = style::hero_score(words[lastIdx].text, true, lang);
        const bool wantHero = ph.count >= 2 && score >= kHeroMinScore && (p % 3 == 0 || score >= 26);
        HeroKind kind = HeroKind::None;
        usize heroFirst = lastIdx + 1;
        if (wantHero) {
            kind = heroCycle[heroCount % std::size(heroCycle)];
            ++heroCount;
            heroFirst = lastIdx;
            // A cursiva gigante só embaixo de frase de UMA linha (como "era dezembro
            // / Passado"); com frase longa ela embola no texto: vira caixa alta.
            if (kind == HeroKind::Script) {
                usize chars = 0;
                for (usize i = ph.first; i < lastIdx; ++i) chars += utf8_length(words[i].text) + 1;
                if (chars > look_spec(Look::Condensed).lineChars + 1) kind = HeroKind::Block;
            }
            if (kind == HeroKind::Block && ph.count >= 3 && style::is_connector(fold_token(words[lastIdx - 1].text)))
                heroFirst = lastIdx - 1;
            look = Look::Condensed;   // a frase pequena por cima do destaque
        }
        const LookSpec& ls = look_spec(look);
        const f64 phraseEnd = p + 1 < phrases.size() ? words[phrases[p + 1].first].start : words[lastIdx].end + kHoldAfterPhrase;
        const f64 holdEnd = (phraseEnd - words[lastIdx].end > kLongPause) ? words[lastIdx].end + kHoldAfterPhrase : phraseEnd;
        std::string small, heroText;
        auto push = [&](f64 at, std::string heroShown, bool punch) {
            // O fundo troca a cada palavra (às vezes segura); a 1ª palavra sempre troca.
            const bool first = plan.states.empty() || plan.states.back().phrase_index != p;
            if (first || unit(static_cast<u64>(seed) * 1000003ull + draws) < kToggleChance) light = !light;
            ++draws;
            State s;
            s.start = at;
            s.phrase = wrap(small, ls.lineChars);
            s.hero = std::move(heroShown);
            s.look = look;
            s.heroKind = s.hero.empty() ? HeroKind::None : kind;
            s.light = light;
            s.punch = punch;
            s.phrase_index = static_cast<u32>(p);
            if (!plan.states.empty() && plan.states.back().end > at) plan.states.back().end = at;
            if (!plan.states.empty() && plan.states.back().start >= at - 1e-6) plan.states.pop_back();   // o mesmo instante: vale o último
            plan.states.push_back(std::move(s));
        };
        for (usize i = ph.first; i <= lastIdx; ++i) {
            const Word& w = words[i];
            if (i < heroFirst) {
                if (!small.empty()) small.push_back(' ');
                small += w.text;
                push(w.start, heroText, false);
                continue;
            }
            if (kind == HeroKind::Script) {
                // Digitada letra a letra no tempo da palavra; completa com o zoom.
                // A cursiva começa com maiúscula ("Passado", "Forças").
                const std::string initial = utf8_prefix(w.text, 1);
                const std::string word = upper(initial) + w.text.substr(initial.size());
                const usize n = std::max<usize>(1, utf8_length(word));
                const f64 span = std::clamp(w.end - w.start, 0.05, kTypeMaxSeconds);
                for (usize k = 1; k <= n; ++k)
                    push(w.start + span * static_cast<f64>(k - 1) / static_cast<f64>(n), utf8_prefix(word, k), k == n);
                heroText = word;
            } else {
                if (!heroText.empty()) heroText.push_back(' ');
                heroText += upper(w.text);
                push(w.start, heroText, false);
            }
        }
        if (!plan.states.empty()) plan.states.back().end = holdEnd;
        // Fim de cada estado = começo do seguinte (dentro da frase); o último segura.
        for (usize s = 1; s < plan.states.size(); ++s)
            if (plan.states[s - 1].phrase_index == p && plan.states[s].phrase_index == p) plan.states[s - 1].end = plan.states[s].start;
    }
    // Estados sem duração (palavras coladas) saem.
    plan.states.erase(std::remove_if(plan.states.begin(), plan.states.end(), [](const State& s) { return s.end <= s.start; }),
                      plan.states.end());
    plan.end = plan.states.empty() ? plan.start : plan.states.back().end;
    return plan;
}

} // namespace aurea::autoedit::lyric
