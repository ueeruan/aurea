// =============================================================================
//  Aurea / text / Captions.cpp — ver Captions.hpp
// =============================================================================
#include "CaptionReflow.hpp"

#include "aurea/animation/Curve.hpp"
#include "aurea/text/TextAnimator.hpp"
#include "aurea/timeline/Layer.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string_view>

namespace aurea::text {

const CaptionSegment* active_caption(const std::vector<CaptionSegment>& segments, i64 frame) noexcept {
    auto it = std::upper_bound(segments.begin(), segments.end(), frame,
        [](i64 value, const CaptionSegment& s) { return value < s.start; });
    if (it == segments.begin()) return nullptr;
    --it;
    return frame < it->end ? &*it : nullptr;
}

bool valid_caption_track(const std::vector<CaptionSegment>& segments) noexcept {
    if (segments.size() > 100000) return false;
    i64 previous = 0;
    std::vector<u64> ids;
    for (const auto& s : segments) {
        if (!s.id || s.start < previous || s.end <= s.start || s.end > 100000000 || s.text.size() > 16384 || s.words.size() > 1024) return false;
        previous = s.end; ids.push_back(s.id);
        i64 last = s.start;
        for (const auto& w : s.words) {
            if (w.text.empty() || w.text.size() > 4096 || w.start < last || w.end <= w.start || w.end > s.end) return false;
            last = w.start;
        }
    }
    std::sort(ids.begin(), ids.end());
    return std::adjacent_find(ids.begin(), ids.end()) == ids.end();
}

void repair_caption_track(std::vector<CaptionSegment>& segments) {
    std::stable_sort(segments.begin(), segments.end(), [](const auto& a, const auto& b) { return a.start < b.start; });
    if (segments.size() > 100000) segments.resize(100000);
    std::vector<CaptionSegment> kept;
    kept.reserve(segments.size());
    std::vector<u64> ids;
    u64 highest = 0;
    for (const auto& s : segments) highest = std::max(highest, s.id);
    i64 previous = 0;
    for (auto& s : segments) {
        s.start = std::max(s.start, previous);
        s.end = std::min<i64>(s.end, 100000000);
        if (s.end <= s.start) continue;
        if (s.text.size() > 16384) s.text.resize(16384);
        if (s.words.size() > 1024) s.words.resize(1024);
        std::decay_t<decltype(s.words)> words;
        words.reserve(s.words.size());
        i64 last = s.start;
        for (auto& w : s.words) {
            w.start = std::max(w.start, last);
            w.end = std::min(w.end, s.end);
            if (w.text.empty() || w.text.size() > 4096 || w.end <= w.start) continue;
            last = w.start;
            words.push_back(std::move(w));
        }
        s.words = std::move(words);
        if (!s.id || std::find(ids.begin(), ids.end(), s.id) != ids.end()) s.id = ++highest;
        ids.push_back(s.id);
        previous = s.end;
        kept.push_back(std::move(s));
    }
    segments = std::move(kept);
}

void edit_caption_text(CaptionSegment& s, const std::string& text) {
    std::vector<std::string> words;
    for (usize p = 0; p < text.size();) {
        p = text.find_first_not_of(" \t\r\n", p); if (p == std::string::npos) break;
        const auto end = text.find_first_of(" \t\r\n", p);
        words.push_back(text.substr(p, end == std::string::npos ? end : end - p));
        if (end == std::string::npos) break; p = end;
    }
    if (words.size() > 1024 || text.size() > 16384) return;
    // LCS preserves timings through insertions/deletions, including repeated words.
    const usize n = words.size(), m = s.words.size();
    std::vector<u16> lcs((n + 1) * (m + 1));
    auto at = [&](usize i, usize j) -> u16& { return lcs[i * (m + 1) + j]; };
    for (usize i = n; i-- > 0;) for (usize j = m; j-- > 0;)
        at(i,j) = words[i] == s.words[j].text ? static_cast<u16>(1 + at(i+1,j+1)) : std::max(at(i+1,j),at(i,j+1));
    std::vector<CaptionToken> next(n); std::vector<bool> matched(n, false);
    for (usize i = 0, j = 0; i < n && j < m;) {
        if (words[i] == s.words[j].text) { next[i] = s.words[j]; matched[i] = true; ++i; ++j; }
        else if (at(i+1,j) >= at(i,j+1)) ++i; else ++j;
    }
    for (usize i = 0; i < n;) {
        if (matched[i]) { ++i; continue; }
        usize end = i; while (end < n && !matched[end]) ++end;
        const i64 a = i ? next[i-1].end : s.start;
        const i64 b = end < n ? next[end].start : s.end;
        // A zero gap cannot hold a new spoken word. Keep it visually attached
        // to the neighbour instead of changing the neighbour's original timing.
        for (usize j = i; j < end; ++j) {
            i64 from = a + std::max<i64>(0,b-a) * static_cast<i64>(j-i) / static_cast<i64>(end-i);
            i64 to = a + std::max<i64>(0,b-a) * static_cast<i64>(j-i+1) / static_cast<i64>(end-i);
            from = std::clamp(from, s.start, s.end-1); to = std::clamp(to, from+1, s.end);
            next[j] = {words[j], from, to};
        }
        i = end;
    }
    s.text = text; s.words = std::move(next);
}

namespace {

/// Caracteres visíveis (UTF-8: conta code points, não bytes).
u32 cp_len(std::string_view s) {
    u32 n = 0;
    for (unsigned char c : s) n += (c & 0xC0u) != 0x80u;
    return n;
}

/// Minúsculas ASCII + Latin-1 (acentos do português), sem pontuação nas pontas.
std::string fold(const std::string& w) {
    std::string o;
    for (usize i = 0; i < w.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(w[i]);
        if (c < 0x80) {
            if (std::isalnum(c)) o += static_cast<char>(std::tolower(c));
        } else if (c == 0xC3 && i + 1 < w.size()) {
            unsigned char d = static_cast<unsigned char>(w[i + 1]);
            if (d >= 0x80 && d <= 0x9E && d != 0x97) d += 0x20;   // À..Þ → à..þ
            o += static_cast<char>(c);
            o += static_cast<char>(d);
            ++i;
        } else {
            o += static_cast<char>(c);
        }
    }
    return o;
}

/// MAIÚSCULAS (ASCII + Latin-1).
std::string upper(const std::string& s) {
    std::string o = s;
    for (usize i = 0; i < o.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(o[i]);
        if (c < 0x80) o[i] = static_cast<char>(std::toupper(c));
        else if (c == 0xC3 && i + 1 < o.size()) {
            unsigned char d = static_cast<unsigned char>(o[i + 1]);
            if (d >= 0xA0 && d <= 0xBE && d != 0xB7) o[i + 1] = static_cast<char>(d - 0x20);
            ++i;
        }
    }
    return o;
}

void key(TrackSet& tr, u32 param, i64 f, f32 v, Interpolation in) {
    Track& t = tr.get_or_create(TrackProperty::TextAnimParam, 0, param);
    (void)t.set(FrameIndex{f}, v, in);
}

Vec4 rgb(u32 hex, f32 a = 1.0f) {
    return Vec4{static_cast<f32>((hex >> 16) & 0xFF) / 255.0f, static_cast<f32>((hex >> 8) & 0xFF) / 255.0f,
                static_cast<f32>(hex & 0xFF) / 255.0f, a};
}

// --- UTF-8 da legenda (0.2.5) ------------------------------------------------

/// Próximo code point; sequência inválida ou cortada = U+FFFD e anda um byte.
u32 next_cp(const std::string& s, usize& i) noexcept {
    const auto c = static_cast<unsigned char>(s[i]);
    const usize n = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : 4;
    if (n == 0) { ++i; return c; }
    if (n == 4 || i + n >= s.size()) { ++i; return 0xFFFD; }
    u32 cp = c & (0x3Fu >> n);
    for (usize k = 1; k <= n; ++k) {
        const auto b = static_cast<unsigned char>(s[i + k]);
        if ((b & 0xC0) != 0x80) { ++i; return 0xFFFD; }
        cp = (cp << 6) | (b & 0x3Fu);
    }
    i += n + 1;
    return cp;
}

u32 first_cp(const std::string& s) noexcept {
    if (s.empty()) return 0;
    usize i = 0;
    return next_cp(s, i);
}

/// Último code point completo (um token do Whisper pode acabar no meio de um).
u32 last_cp(const std::string& s) noexcept {
    if (s.empty()) return 0;
    usize j = s.size() - 1;
    while (j > 0 && s.size() - j < 4 && (static_cast<unsigned char>(s[j]) & 0xC0) == 0x80) --j;
    usize i = j;
    const u32 cp = next_cp(s, i);
    return i == s.size() ? cp : 0xFFFD;
}

void put_cp(std::string& o, u32 cp) {
    if (cp < 0x80) o += static_cast<char>(cp);
    else if (cp < 0x800) { o += static_cast<char>(0xC0 | (cp >> 6)); o += static_cast<char>(0x80 | (cp & 0x3F)); }
    else if (cp < 0x10000) {
        o += static_cast<char>(0xE0 | (cp >> 12)); o += static_cast<char>(0x80 | ((cp >> 6) & 0x3F)); o += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        o += static_cast<char>(0xF0 | (cp >> 18)); o += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        o += static_cast<char>(0x80 | ((cp >> 6) & 0x3F)); o += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

/// Ideograma ou kana: escritas que não põem espaço entre as palavras.
bool ideographic(u32 c) noexcept {
    return (c >= 0x3040 && c <= 0x30FF) || (c >= 0x31F0 && c <= 0x31FF) || (c >= 0x3400 && c <= 0x4DBF) ||
           (c >= 0x4E00 && c <= 0x9FFF) || (c >= 0xF900 && c <= 0xFAFF) || (c >= 0xFF66 && c <= 0xFF9F) ||
           (c >= 0x20000 && c <= 0x3FFFF);
}
bool cjk_punct(u32 c) noexcept {
    return (c >= 0x3000 && c <= 0x303F) || (c >= 0xFF01 && c <= 0xFF0F) || (c >= 0xFF1A && c <= 0xFF20) ||
           (c >= 0xFF3B && c <= 0xFF40) || (c >= 0xFF5B && c <= 0xFF65);
}
bool wide(u32 c) noexcept {
    return ideographic(c) || cjk_punct(c) || (c >= 0x1100 && c <= 0x115F) || (c >= 0x2E80 && c <= 0x2FFF) ||
           (c >= 0xAC00 && c <= 0xD7A3) || (c >= 0xFE30 && c <= 0xFE4F) || (c >= 0xFF00 && c <= 0xFF60) ||
           (c >= 0xFFE0 && c <= 0xFFE6) || (c >= 0x1F300 && c <= 0x1F64F) || (c >= 0x1F900 && c <= 0x1F9FF);
}
/// Acentos combinantes, sinais não espaçados (devanágari, árabe) e larguras zero.
bool zero_width(u32 c) noexcept {
    return (c >= 0x0300 && c <= 0x036F) || (c >= 0x0483 && c <= 0x0489) || (c >= 0x0591 && c <= 0x05BD) ||
           (c >= 0x0610 && c <= 0x061A) || (c >= 0x064B && c <= 0x065F) || c == 0x0670 || (c >= 0x06D6 && c <= 0x06ED) ||
           (c >= 0x0900 && c <= 0x0902) || c == 0x093A || c == 0x093C || (c >= 0x0941 && c <= 0x0948) || c == 0x094D ||
           (c >= 0x0951 && c <= 0x0957) || (c >= 0x0962 && c <= 0x0963) || (c >= 0x200B && c <= 0x200F) ||
           (c >= 0xFE00 && c <= 0xFE0F);
}
/// Fecha algo: vai grudado na palavra anterior.
bool closing(u32 c) noexcept {
    switch (c) {
        case '.': case ',': case ';': case ':': case '!': case '?': case ')': case ']': case '}': case '"': case '\'':
        case '%': case '-': case 0x00BB: case 0x2013: case 0x2014: case 0x2019: case 0x201D: case 0x2026: case 0x203A:
        case 0x3001: case 0x3002: case 0x300D: case 0x300F: case 0x3011: case 0xFF01: case 0xFF09: case 0xFF0C:
        case 0xFF0E: case 0xFF1A: case 0xFF1B: case 0xFF1F: case 0x060C: case 0x061B: case 0x061F: case 0x06D4:
        case 0x0964: case 0x0965: return true;
        default: return false;
    }
}
/// Abre algo ("¿", "«", "("): vai grudado na palavra seguinte.
bool opening(u32 c) noexcept {
    switch (c) {
        case '(': case '[': case '{': case 0x00A1: case 0x00AB: case 0x00BF: case 0x2018: case 0x201C: case 0x2039:
        case 0x300C: case 0x300E: case 0x3010: case 0xFF08: return true;
        default: return false;
    }
}
/// Aspas/parênteses que podem vir depois do ponto final ("fim.»").
bool trailing_closer(u32 c) noexcept {
    return c == ')' || c == ']' || c == '}' || c == '"' || c == '\'' || c == 0x00BB || c == 0x2019 || c == 0x201D ||
           c == 0x203A || c == 0x300D || c == 0x300F || c == 0x3011 || c == 0xFF09;
}

template <class F> bool every_cp(const std::string& s, F&& f) {
    if (s.empty()) return false;
    for (usize i = 0; i < s.size();) if (!f(next_cp(s, i))) return false;
    return true;
}

/// Espaços nas pontas fora e qualquer sequência de espaço vira um só.
std::string collapse_spaces(const std::string& s) {
    std::string o;
    bool space = false;
    for (const char ch : s) {
        if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') { space = !o.empty(); continue; }
        if (space) { o += ' '; space = false; }
        o += ch;
    }
    return o;
}

/// A palavra sem as aspas/parênteses do fim: o que sobra decide o fim de frase.
std::string strip_closers(const std::string& w) {
    std::string s = w;
    while (!s.empty() && trailing_closer(last_cp(s))) {
        usize j = s.size() - 1;
        while (j > 0 && (static_cast<unsigned char>(s[j]) & 0xC0) == 0x80) --j;
        s.erase(j);
    }
    return s;
}

bool ellipsis(const std::string& s) {
    return last_cp(s) == 0x2026 || (s.size() >= 2 && s[s.size() - 1] == '.' && s[s.size() - 2] == '.');
}

bool ends_sentence(const std::string& w) {
    const std::string s = strip_closers(w);
    const u32 c = last_cp(s);
    if (c == '!' || c == '?' || c == 0x3002 || c == 0xFF01 || c == 0xFF1F || c == 0xFF0E || c == 0x061F || c == 0x06D4 ||
        c == 0x0964 || c == 0x0965) return true;
    if (c != '.' || ellipsis(s)) return false;
    // Abreviação não fecha frase ("o Sr. Silva", "e.g.").
    static const char* const abbreviations[] = {"sr", "sra", "srta", "dr", "dra", "prof", "profa", "eng", "av", "mr", "mrs",
                                                "ms", "st", "vs", "etc", "eg", "ie", "cf", "pag", "p\xC3\xA1g", "n\xC2\xBA"};
    const std::string f = fold(s);
    for (const char* a : abbreviations) if (f == a) return false;
    return true;
}

bool clause_end(const std::string& w) {
    const std::string s = strip_closers(w);
    const u32 c = last_cp(s);
    return c == ',' || c == ';' || c == ':' || c == 0xFF0C || c == 0x3001 || c == 0xFF1B || c == 0xFF1A || c == 0x060C ||
           c == 0x061B || c == 0x2013 || c == 0x2014 || c == '-' || ellipsis(s);
}

/// Artigo, preposição ou conjunção: o bloco que termina nela deixa a frase no ar.
bool weak_word(const std::string& w) {
    const u32 c = last_cp(w);
    if (c < 0x80 && !std::isalpha(static_cast<int>(c))) return false;
    if (closing(c)) return false;
    static const char* const weak[] = {
        // pt
        "a", "o", "as", "os", "um", "uma", "uns", "umas", "de", "da", "do", "das", "dos", "em", "no", "na", "nos", "nas", "e",
        "ou", "que", "por", "pra", "para", "com", "sem", "se", "mas", "ao", "aos", "\xC3\xA0", "\xC3\xA0s", "pelo", "pela",
        "num", "numa", "meu", "minha", "seu", "sua", "nosso", "nossa", "esse", "essa", "este", "esta", "como", "quando", "porque",
        // en
        "the", "an", "of", "to", "and", "or", "but", "in", "on", "at", "for", "with", "from", "by", "my", "your", "his", "her",
        "our", "their", "if", "as", "into", "than", "because",
        // es / it / fr / de / id / tr
        "el", "la", "los", "las", "unos", "unas", "del", "al", "y", "en", "con", "sin", "pero", "mi", "tu", "su", "le", "les",
        "une", "des", "du", "aux", "et", "qui", "dans", "pour", "avec", "sur", "mon", "ma", "mes", "ce", "cette", "mais", "il",
        "lo", "gli", "di", "della", "dei", "che", "ma", "alla", "der", "die", "das", "den", "dem", "ein", "eine", "einen",
        "einem", "und", "oder", "zu", "im", "mit", "von", "f\xC3\xBCr", "auf", "aber", "dass", "ke", "dari", "yang", "dan",
        "atau", "untuk", "dengan", "ve", "ile", "bir", "i\xC3\xA7in",
        // ru
        "\xD0\xB8", "\xD0\xB2", "\xD0\xBD\xD0\xB0", "\xD1\x81", "\xD0\xBA", "\xD0\xBF\xD0\xBE", "\xD0\xB0", "\xD0\xBD\xD0\xBE",
        "\xD1\x87\xD1\x82\xD0\xBE", "\xD0\xB4\xD0\xBB\xD1\x8F",
    };
    const std::string f = fold(w);
    if (f.empty()) return false;
    for (const char* x : weak) if (f == x) return true;
    return false;
}

/// Maiúscula na primeira letra (latim, cirílico, grego). O "i" ASCII fica: em
/// turco a maiúscula dele é "İ", e o idioma não chega até aqui.
std::string capitalize_first(const std::string& w) {
    for (usize i = 0; i < w.size();) {
        const usize at = i;
        const u32 c = next_cp(w, i);
        if (opening(c) || c == '"' || c == '\'') continue;
        u32 up = c;
        if (c >= 'a' && c <= 'z' && c != 'i') up = c - 0x20;
        else if (c >= 0xE0 && c <= 0xFE && c != 0xF7) up = c - 0x20;
        else if (((c >= 0x0100 && c <= 0x0137) || (c >= 0x014A && c <= 0x0177)) && (c & 1)) up = c - 1;
        else if (((c >= 0x0139 && c <= 0x0148) || (c >= 0x0179 && c <= 0x017E)) && !(c & 1)) up = c - 1;
        else if (c >= 0x0430 && c <= 0x044F) up = c - 0x20;
        else if (c >= 0x0450 && c <= 0x045F) up = c - 0x50;
        else if (c >= 0x03B1 && c <= 0x03C9 && c != 0x03C2) up = c - 0x20;
        if (up == c) return w;
        std::string o = w.substr(0, at);
        put_cp(o, up);
        o += w.substr(i);
        return o;
    }
    return w;
}

bool glue(const std::string& left, const std::string& right) noexcept {
    if (caption_closing_punctuation(right)) return true;
    const u32 l = last_cp(left), r = first_cp(right);
    return (ideographic(l) || cjk_punct(l)) && (ideographic(r) || cjk_punct(r));
}

} // namespace

u32 caption_width(const std::string& s) noexcept {
    u32 n = 0;
    for (usize i = 0; i < s.size();) {
        const u32 c = next_cp(s, i);
        n += zero_width(c) ? 0u : wide(c) ? 2u : 1u;
    }
    return n;
}

std::string caption_join(const std::string& left, const std::string& right) {
    if (left.empty()) return right;
    if (right.empty()) return left;
    return glue(left, right) ? left + right : left + " " + right;
}

bool caption_script_boundary(const std::string& left, const std::string& right) noexcept {
    if (left.empty() || right.empty()) return false;
    const u32 l = last_cp(left);
    return ideographic(first_cp(right)) && (ideographic(l) || cjk_punct(l));
}

bool caption_closing_punctuation(const std::string& s) noexcept {
    return every_cp(s, [](u32 c) { return closing(c) || c == 0x00B7; });
}

std::vector<CaptionWord> normalize_caption_words(const std::vector<CaptionWord>& words) {
    std::vector<CaptionWord> out;
    out.reserve(words.size());
    std::string open;
    f64 openStart = 0.0;
    for (const CaptionWord& w : words) {
        std::string t = collapse_spaces(w.text);
        if (t.empty()) continue;
        f64 a = w.start, b = w.end;
        if (!std::isfinite(a)) a = out.empty() ? 0.0 : out.back().end;
        if (!std::isfinite(b) || b < a) b = a;
        // Vírgula ou "?" soltos (o Whisper às vezes manda " ?") vão para a
        // palavra de antes: nunca começam uma linha sozinhos.
        if (open.empty() && !out.empty() && caption_closing_punctuation(t)) {
            out.back().text += t;
            out.back().end = std::max(out.back().end, b);
            continue;
        }
        if (every_cp(t, [](u32 c) { return opening(c); })) {
            if (open.empty()) openStart = a;
            open += t;
            continue;
        }
        if (!open.empty()) { t = open + t; a = std::min(openStart, a); open.clear(); }
        out.push_back(CaptionWord{std::move(t), a, b});
    }
    if (!open.empty()) out.push_back(CaptionWord{open, openStart, openStart});
    for (usize i = 1; i < out.size(); ++i)
        if (ends_sentence(out[i - 1].text)) out[i].text = capitalize_first(out[i].text);
    return out;
}

const char* caption_style_name(u32 id) noexcept {
    static const char* const names[kCaptionStyleCount] = {"Clássico", "Caixa", "Destaque", "Neon", "Karaokê", "Pop", "Legenda suave", "Legenda luminosa"};
    return id < kCaptionStyleCount ? names[id] : nullptr;
}

bool is_filler_word(const std::string& word) {
    static const char* const fillers[] = {
        "hum", "hmm", "hm", "ahn", "ah", "eh", "\xC3\xA9h", "er", "uh", "um", "uhm", "erm", "tipo", "n\xC3\xA9", "tipo assim",
        "mm", "mhm", "aham", "ahm", "eee", "ééé", "este", "eeh",
    };
    const std::string f = fold(word);
    if (f.empty()) return false;
    for (const char* x : fillers) if (f == x) return true;
    return false;
}

std::vector<CaptionWord> remove_filler_words(const std::vector<CaptionWord>& words) {
    std::vector<CaptionWord> out;
    out.reserve(words.size());
    for (const CaptionWord& w : words) if (!is_filler_word(w.text)) out.push_back(w);
    return out;
}

std::vector<CaptionGroup> group_captions(const std::vector<CaptionWord>& words, const CaptionOptions& opt) {
    struct Item {
        std::string text;
        f64 start = 0, end = 0;
        u32 index = 0, width = 0;
        f32 units = 1;              ///< ideograma/kana = meia palavra (o token do Whisper é curto)
        bool sentence = false, clause = false, weak = false;
    };
    std::vector<Item> items;
    items.reserve(words.size());
    for (u32 i = 0; i < words.size(); ++i) {
        // Espaços das pontas (o Whisper devolve " palavra") e duplicados no meio.
        std::string w = collapse_spaces(words[i].text);
        if (w.empty()) continue;
        if (opt.uppercase) w = upper(w);
        Item it;
        it.start = std::isfinite(words[i].start) ? words[i].start : (items.empty() ? 0.0 : items.back().end);
        it.end = std::isfinite(words[i].end) ? std::max(words[i].end, it.start) : it.start;
        it.index = i;
        it.width = caption_width(w);
        it.units = every_cp(w, [](u32 c) { return ideographic(c) || cjk_punct(c); }) ? 0.5f : 1.0f;
        it.sentence = ends_sentence(w);
        it.clause = clause_end(w);
        it.weak = weak_word(w);
        it.text = std::move(w);
        items.push_back(std::move(it));
    }
    std::vector<CaptionGroup> out;
    if (items.empty()) return out;
    const usize n = items.size();
    const u32 maxWords = opt.mode == 1 ? 1u : std::clamp<u32>(opt.maxWords, 1, 20);
    const u32 maxChars = std::clamp<u32>(opt.maxChars, 4, 80);
    const u32 maxLines = std::clamp<u32>(opt.maxLines, 1, 4);
    const f64 pause = static_cast<f64>(std::max(0.05f, opt.pauseSec));
    auto gap = [&](usize k) { return k + 1 < n ? std::max(0.0, items[k + 1].start - items[k].end) : 0.0; };
    // 0.5.3: "quebrar no fim da frase" fecha a legenda em todo ponto final.
    auto forced = [&](usize k) { return k + 1 < n && ((opt.breakOnPause && gap(k) > pause) || (opt.breakOnSentence && items[k].sentence)); };
    // Em milésimos: o 0,8f guardado vale exatamente o 0,8 de antes (o mesmo agrupamento).
    const f64 minShown = std::isfinite(opt.minDurationSec) ? std::clamp(std::round(static_cast<f64>(opt.minDurationSec) * 1000.0) / 1000.0, 0.1, 10.0)
                                                           : kCaptionMinDisplaySec;
    auto sep = [&](usize k) { return glue(items[k].text, items[k + 1].text) ? 0u : 1u; };

    // Blocos [a, b] de palavras. Programação dinâmica sobre a fala inteira: o
    // corte guloso de antes fechava o bloco onde ele enchia ("Olá pessoal,
    // hoje" | "vamos editar."), não onde a frase respira.
    std::vector<std::pair<usize, usize>> blocks;
    if (maxWords == 1) {
        for (usize k = 0; k < n; ++k) blocks.emplace_back(k, k);
    } else {
        constexpr f64 kNone = std::numeric_limits<f64>::infinity();
        std::vector<f64> best(n + 1, kNone);
        std::vector<usize> from(n + 1, 0);
        best[0] = 0.0;
        for (usize i = 0; i < n; ++i) {
            if (best[i] == kNone) continue;
            f32 units = 0;
            u32 lines = 1, line = 0;
            f64 inside = 0.0;
            for (usize j = i; j < n; ++j) {
                if (j > i) {
                    // Atravessar uma pausa longa nunca; fim de frase, vírgula e
                    // pausa curta podem, mas custam (duas frases curtas cabem).
                    if (forced(j - 1)) break;
                    inside += items[j - 1].sentence ? 3.0 : items[j - 1].clause ? 0.25 : 0.0;
                    inside += 0.8 * std::min(1.0, gap(j - 1) / pause);
                }
                units += items[j].units;
                if (j == i) {
                    line = items[j].width;
                } else {
                    if (units > static_cast<f32>(maxWords) + 1e-3f) break;
                    const u32 s = sep(j - 1);
                    if (line + s + items[j].width <= maxChars) line += s + items[j].width;
                    else { ++lines; line = items[j].width; }
                    if (lines > maxLines || items[j].end - items[i].start > kCaptionMaxBlockSec) break;
                }
                // Base por bloco (menos blocos, mais cheios) e um termo convexo:
                // no empate, blocos do mesmo tamanho ("3 + 3", não "2 + 4").
                f64 cost = 1.0 + inside + 0.02 * static_cast<f64>(units) * static_cast<f64>(units);
                if (j + 1 < n && !forced(j)) {
                    const Item& last = items[j];
                    if (!last.sentence) cost += last.clause ? 0.3 : 1.2 * (1.0 - std::min(1.0, gap(j) / pause));
                    if (last.weak) cost += 2.5;   // "eu gosto muito de" | "café": pior que um bloco a mais
                }
                if (j == i) cost += 1.5;   // palavra órfã pisca sozinha na tela
                const f64 shown = items[j].end - items[i].start + std::min(gap(j), kCaptionGapCloseSec);
                if (shown < minShown) cost += 2.0 * (minShown - shown) / minShown;
                if (best[i] + cost < best[j + 1] - 1e-9) { best[j + 1] = best[i] + cost; from[j + 1] = i; }
            }
        }
        for (usize k = n; k > 0; k = from[k]) blocks.emplace_back(from[k], k - 1);
        std::reverse(blocks.begin(), blocks.end());
    }

    // Linhas de um bloco: o mínimo de linhas e, nelas, o corte mais
    // equilibrado (soma dos quadrados), de preferência depois de pontuação e
    // nunca deixando artigo/preposição no fim da linha de cima.
    auto layout = [&](usize a, usize b) {
        const usize c = b - a + 1;
        std::vector<u32> lineOf(c, 0);
        u32 lines = 1, line = items[a].width;
        for (usize k = a + 1; k <= b; ++k) {
            const u32 s = sep(k - 1);
            if (line + s + items[k].width <= maxChars) line += s + items[k].width;
            else { ++lines; line = items[k].width; }
            lineOf[k - a] = lines - 1;
        }
        if (lines > 1 && c <= 64) {
            auto span = [&](usize p, usize q) {   // largura das palavras [p, q) do bloco
                u32 w = 0;
                for (usize k = p; k < q; ++k) w += items[a + k].width + (k > p ? sep(a + k - 1) : 0u);
                return w;
            };
            const f64 big = static_cast<f64>(maxChars) * maxChars;
            constexpr f64 kNone = std::numeric_limits<f64>::infinity();
            std::vector<f64> dp((lines + 1) * (c + 1), kNone);
            std::vector<usize> cut((lines + 1) * (c + 1), 0);
            auto at = [&](usize l, usize k) -> usize { return l * (c + 1) + k; };
            dp[at(0, 0)] = 0;
            for (usize l = 1; l <= lines; ++l) {
                for (usize k = l; k <= c; ++k) {
                    for (usize p = l - 1; p < k; ++p) {
                        if (dp[at(l - 1, p)] == kNone) continue;
                        const u32 w = span(p, k);
                        if (w > maxChars && k - p > 1) continue;
                        f64 cost = static_cast<f64>(w) * w;
                        if (l < lines) {
                            const Item& end = items[a + k - 1];
                            if (end.weak) cost += 0.25 * big;
                            if (end.sentence || end.clause) cost -= 0.15 * big;
                        }
                        if (dp[at(l - 1, p)] + cost < dp[at(l, k)]) { dp[at(l, k)] = dp[at(l - 1, p)] + cost; cut[at(l, k)] = p; }
                    }
                }
            }
            if (dp[at(lines, c)] != kNone) {
                usize k = c;
                for (usize l = lines; l > 0; --l) {
                    const usize p = cut[at(l, k)];
                    for (usize q = p; q < k; ++q) lineOf[q] = static_cast<u32>(l - 1);
                    k = p;
                }
            }
        }
        std::string text = items[a].text;
        for (usize k = a + 1; k <= b; ++k) {
            if (lineOf[k - a] != lineOf[k - a - 1]) text += "\n";
            else if (sep(k - 1)) text += " ";
            text += items[k].text;
        }
        return text;
    };

    out.reserve(blocks.size());
    for (const auto& [a, b] : blocks) {
        CaptionGroup g;
        g.text = layout(a, b);
        g.first = items[a].index;
        g.count = items[b].index - items[a].index + 1;
        g.start = items[a].start;
        g.end = g.start;
        for (usize k = a; k <= b; ++k) g.end = std::max(g.end, items[k].end);
        out.push_back(std::move(g));
    }
    // Vão pequeno entre blocos pisca a tela vazia: o bloco fica até o próximo.
    // Bloco curto ganha o mínimo legível, sem nunca invadir o seguinte.
    for (usize k = 0; k < out.size(); ++k) {
        CaptionGroup& g = out[k];
        const f64 next = k + 1 < out.size() ? out[k + 1].start : std::numeric_limits<f64>::infinity();
        if (next < g.end) g.end = std::max(g.start, next);
        else if (next - g.end < kCaptionGapCloseSec) g.end = next;
        if (g.end - g.start < minShown) g.end = std::max(g.end, std::min(g.start + minShown, next));
    }
    return out;
}

std::vector<CaptionWord> parse_srt(const std::string& srt) {
    std::vector<CaptionWord> out;
    auto parse_time = [](const std::string& s, usize p, f64& t) {
        int h = 0, m = 0, sec = 0, ms = 0;
        if (std::sscanf(s.c_str() + p, "%d:%d:%d%*[,.]%d", &h, &m, &sec, &ms) < 3) {
            // 0.5.3: WebVTT aceita "mm:ss.mmm" (sem as horas).
            h = 0; m = 0; sec = 0; ms = 0;
            if (std::sscanf(s.c_str() + p, "%d:%d%*[,.]%d", &m, &sec, &ms) < 3) return false;
        }
        t = h * 3600.0 + m * 60.0 + sec + ms / 1000.0;
        return true;
    };
    usize i = 0;
    while (i < srt.size()) {
        const usize eol = srt.find('\n', i);
        std::string line = srt.substr(i, eol == std::string::npos ? std::string::npos : eol - i);
        i = eol == std::string::npos ? srt.size() : eol + 1;
        const usize arrow = line.find("-->");
        if (arrow == std::string::npos) continue;
        f64 a = 0, b = 0;
        if (!parse_time(line, 0, a) || !parse_time(line, arrow + 3 + (line.size() > arrow + 3 && line[arrow + 3] == ' '), b)) continue;
        // Texto do bloco: até a linha vazia.
        std::string text;
        while (i < srt.size()) {
            const usize e2 = srt.find('\n', i);
            std::string l2 = srt.substr(i, e2 == std::string::npos ? std::string::npos : e2 - i);
            i = e2 == std::string::npos ? srt.size() : e2 + 1;
            while (!l2.empty() && (l2.back() == '\r' || l2.back() == ' ')) l2.pop_back();
            if (l2.empty()) break;
            // Sem marcação (<i>, {\an8}).
            std::string clean;
            int depth = 0;
            for (char c : l2) {
                if (c == '<' || c == '{') { ++depth; continue; }
                if (c == '>' || c == '}') { depth = std::max(0, depth - 1); continue; }
                if (!depth) clean += c;
            }
            text += (text.empty() ? "" : " ") + clean;
        }
        std::vector<std::string> ws;
        usize p = 0;
        while (p < text.size()) {
            while (p < text.size() && std::isspace(static_cast<unsigned char>(text[p]))) ++p;
            usize q = p;
            while (q < text.size() && !std::isspace(static_cast<unsigned char>(text[q]))) ++q;
            if (q > p) ws.push_back(text.substr(p, q - p));
            p = q;
        }
        if (ws.empty() || b <= a) continue;
        u32 total = 0;
        for (const std::string& w : ws) total += cp_len(w) + 1;
        f64 t = a;
        for (const std::string& w : ws) {
            const f64 d = (b - a) * static_cast<f64>(cp_len(w) + 1) / static_cast<f64>(total);
            out.push_back(CaptionWord{w, t, t + d});
            t += d;
        }
    }
    return out;
}

std::string upper_text(const std::string& s) { return upper(s); }

namespace { void apply_caption_look(const CaptionOptions& opt, f32 size, TextData& t, u32 parts); }

void apply_caption_style(const CaptionOptions& opt, u32 shortSide, TextData& t, TrackSet& tr, const std::vector<i64>& wf, i64 endFrame) {
    const f32 size = std::round(std::clamp(opt.sizeFrac, 0.02f, 0.25f) * static_cast<f32>(std::max(1u, shortSide)));
    t.size = size;
    t.alignment = 1;
    t.lineHeight = 1.15f;
    t.animators.clear();
    tr.remove_if([](const Track& x) { return x.property == TrackProperty::TextAnimParam; });
    // Zera o que o estilo define. Sem isto, trocar de estilo (ou aplicar um
    // preset) HERDA a sombra/caixa/cor do estilo anterior: o preset mostraria
    // uma aparência que não é a dele, e preview e exportação divergiriam.
    t.fontWeight = 400;
    t.color = Vec4{1.0f, 1.0f, 1.0f, 1.0f};
    t.strokeWidth = 0.0f;
    t.strokeColor = Vec4{0.0f, 0.0f, 0.0f, 1.0f};
    t.tracking = 0.0f;
    t.background = false;
    t.backgroundColor = Vec4{0.0f, 0.0f, 0.0f, 0.6f};
    t.backgroundPadding = 14.0f;
    t.backgroundRadius = 10.0f;
    t.shadow = false;
    t.shadowColor = Vec4{0.0f, 0.0f, 0.0f, 0.6f};
    t.shadowOffset = Vec2{4.0f, 6.0f};
    t.shadowBlur = 6.0f;
    const u32 style = std::min(opt.style, kCaptionStyleCount - 1);
    switch (style) {
        case 6:
        case 7:
            t.fontWeight = 700;
            t.color = style == 7 ? rgb(0xFFC600) : rgb(0xFFFFFF);
            t.strokeColor = style == 7 ? rgb(0xFFFFFF) : rgb(0x000000);
            t.strokeWidth = std::max(1.0f, size * 0.03f);
            t.shadow = true; t.shadowOffset = Vec2{0, 1}; t.shadowBlur = size * 0.3f;
            break;
        case 0:   // Clássico: branco com contorno
            t.fontWeight = 700;
            t.color = rgb(0xFFFFFF);
            t.strokeColor = rgb(0x000000);
            t.strokeWidth = std::max(2.0f, size * 0.08f);
            break;
        case 1:   // Caixa: fundo escuro arredondado
            t.fontWeight = 600;
            t.color = rgb(0xFFFFFF);
            t.background = true;
            t.backgroundColor = rgb(0x000000, 0.7f);
            t.backgroundPadding = size * 0.3f;
            t.backgroundRadius = size * 0.25f;
            break;
        case 2:   // Destaque (viral): pesado, contorno grosso
            t.fontWeight = 900;
            t.color = rgb(0xFFFFFF);
            t.strokeColor = rgb(0x000000);
            t.strokeWidth = std::max(2.0f, size * 0.11f);
            t.shadow = true;
            t.shadowColor = rgb(0x000000, 0.5f);
            t.shadowOffset = Vec2{0, size * 0.06f};
            t.shadowBlur = size * 0.08f;
            break;
        case 3:   // Neon: cor brilhante com brilho da mesma cor
            t.fontWeight = 700;
            t.color = rgb(0x6FF7FF);
            t.shadow = true;
            t.shadowColor = rgb(0x00D5FF, 0.9f);
            t.shadowOffset = Vec2{0, 0};
            t.shadowBlur = size * 0.35f;
            break;
        case 4:   // Karaokê: cinza; o que já foi falado fica branco
            t.fontWeight = 800;
            t.color = rgb(0x9A9A9A);
            t.strokeColor = rgb(0x000000);
            t.strokeWidth = std::max(2.0f, size * 0.07f);
            break;
        default:  // Pop: cada palavra salta quando é falada
            t.fontWeight = 800;
            t.color = rgb(0xFFFFFF);
            t.strokeColor = rgb(0x000000);
            t.strokeWidth = std::max(2.0f, size * 0.08f);
            break;
    }
    apply_caption_look(opt, size, t, kCaptionLookAll);
    apply_caption_animation(opt, t, tr, wf, endFrame);
}

namespace {
/// Partes de `look` (só as de `parts` com o bit ligado) por cima do estilo.
void apply_caption_look(const CaptionOptions& opt, f32 size, TextData& t, u32 parts) {
    const u32 on = opt.look & parts;
    if (on & kCaptionLookFont) {
        t.fontFamily = opt.fontFamily;
        t.fontWeight = static_cast<u16>(std::clamp<u32>(opt.fontWeight, 100, 1000));
        t.fontItalic = opt.fontItalic;
        t.fontPath = opt.fontPath;
    }
    if (on & kCaptionLookFill) t.color = opt.fill;
    if (on & kCaptionLookStroke) {
        t.strokeColor = opt.stroke;
        const f32 frac = std::clamp(opt.strokeFrac, 0.0f, 0.3f);
        t.strokeWidth = frac > 0.0f ? std::max(1.0f, size * frac) : 0.0f;
    }
    // 0.5.3: margem, raio, cor e desfoque vêm das opções; os padrões (0,3 ·
    // 0,25 · preto 60 % · 0,12) são os números fixos de antes.
    auto frac = [](f32 v, f32 hi, f32 fallback) { return std::isfinite(v) ? std::clamp(v, 0.0f, hi) : fallback; };
    if (on & kCaptionLookBox) {
        t.background = opt.box;
        t.backgroundColor = opt.boxColor;
        t.backgroundPadding = size * frac(opt.boxPadding, 2.0f, 0.3f);
        t.backgroundRadius = size * frac(opt.boxRadius, 2.0f, 0.25f);
    }
    if (on & kCaptionLookShadow) {
        t.shadow = opt.shadow;
        t.shadowColor = opt.shadowColor;
        t.shadowOffset = Vec2{0.0f, size * 0.06f};
        t.shadowBlur = size * frac(opt.shadowBlur, 1.0f, 0.12f);
    }
    if (on & kCaptionLookLayout) {
        t.alignment = std::min(opt.align, 2u);
        t.lineHeight = std::isfinite(opt.lineSpacing) ? std::clamp(opt.lineSpacing, 0.6f, 3.0f) : 1.15f;
    }
}

bool same(const Vec4& a, const Vec4& b) noexcept { return a.x == b.x && a.y == b.y && a.z == b.z && a.w == b.w; }

/// Que partes de `look` mudaram entre as duas opções (bit ou valor).
u32 changed_look(const CaptionOptions& a, const CaptionOptions& b) noexcept {
    u32 out = (a.look ^ b.look) & kCaptionLookAll;
    const u32 both = a.look & b.look;
    if ((both & kCaptionLookFont) && (a.fontFamily != b.fontFamily || a.fontWeight != b.fontWeight ||
                                      a.fontItalic != b.fontItalic || a.fontPath != b.fontPath)) out |= kCaptionLookFont;
    if ((both & kCaptionLookFill) && !same(a.fill, b.fill)) out |= kCaptionLookFill;
    if ((both & kCaptionLookStroke) && (!same(a.stroke, b.stroke) || a.strokeFrac != b.strokeFrac)) out |= kCaptionLookStroke;
    if ((both & kCaptionLookBox) && (a.box != b.box || !same(a.boxColor, b.boxColor) || a.boxPadding != b.boxPadding ||
                                     a.boxRadius != b.boxRadius)) out |= kCaptionLookBox;
    if ((both & kCaptionLookShadow) && (a.shadow != b.shadow || !same(a.shadowColor, b.shadowColor) || a.shadowBlur != b.shadowBlur))
        out |= kCaptionLookShadow;
    if ((both & kCaptionLookLayout) && (a.align != b.align || a.lineSpacing != b.lineSpacing)) out |= kCaptionLookLayout;
    return out;
}
} // namespace

void update_caption_look(const CaptionOptions& before, const CaptionOptions& after, u32 shortSide, TextData& t, TrackSet& tr) {
    if (before.style != after.style) { apply_caption_style(after, shortSide, t, tr, {}, 0); return; }
    const f32 size = std::round(std::clamp(after.sizeFrac, 0.02f, 0.25f) * static_cast<f32>(std::max(1u, shortSide)));
    if (before.sizeFrac != after.sizeFrac && t.size > 0.0f) {
        // Tudo o que é medido em px acompanha o tamanho novo.
        const f32 k = size / t.size;
        t.size = size;
        t.strokeWidth *= k;
        t.backgroundPadding *= k;
        t.backgroundRadius *= k;
        t.shadowBlur *= k;
        t.shadowOffset = Vec2{t.shadowOffset.x * k, t.shadowOffset.y * k};
    }
    const u32 changed = changed_look(before, after);
    if (!changed) return;
    // O que o estilo + aparência dá agora; só as partes mexidas são copiadas.
    TextData base = t;
    TrackSet scratch;
    apply_caption_style(after, shortSide, base, scratch, {}, 0);
    if (changed & kCaptionLookFont) {
        if (after.look & kCaptionLookFont) {
            t.fontFamily = base.fontFamily; t.fontItalic = base.fontItalic; t.fontPath = base.fontPath;
        } else {
            t.fontFamily.clear(); t.fontItalic = false; t.fontPath.clear();   // de volta à fonte do aparelho
        }
        t.fontWeight = base.fontWeight;
    }
    if (changed & kCaptionLookFill) t.color = base.color;
    if (changed & kCaptionLookStroke) { t.strokeColor = base.strokeColor; t.strokeWidth = base.strokeWidth; }
    if (changed & kCaptionLookBox) {
        t.background = base.background; t.backgroundColor = base.backgroundColor;
        t.backgroundPadding = base.backgroundPadding; t.backgroundRadius = base.backgroundRadius;
    }
    if (changed & kCaptionLookShadow) {
        t.shadow = base.shadow; t.shadowColor = base.shadowColor;
        t.shadowOffset = base.shadowOffset; t.shadowBlur = base.shadowBlur;
    }
    if (changed & kCaptionLookLayout) { t.alignment = base.alignment; t.lineHeight = base.lineHeight; }
}

void copy_caption_appearance(const CaptionOptions& from, CaptionOptions& to) {
    to.style = std::min(from.style, kCaptionStyleCount - 1);
    to.motion = from.motion;
    to.highlight = from.highlight;
    to.uppercase = from.uppercase;
    to.highlightColor = from.highlightColor;
    to.look = from.look & kCaptionLookAll;
    to.fontFamily = from.fontFamily;
    to.fontWeight = from.fontWeight;
    to.fontItalic = from.fontItalic;
    to.fontPath = from.fontPath;
    to.fill = from.fill;
    to.stroke = from.stroke;
    to.strokeFrac = from.strokeFrac;
    to.box = from.box;
    to.boxColor = from.boxColor;
    to.shadow = from.shadow;
    to.align = std::min(from.align, 2u);
    to.lineSpacing = from.lineSpacing;
    to.boxPadding = from.boxPadding;
    to.boxRadius = from.boxRadius;
    to.shadowColor = from.shadowColor;
    to.shadowBlur = from.shadowBlur;
}

CaptionOptions caption_block_options(const CaptionOptions& track, const CaptionSegment& segment) {
    CaptionOptions out = track;
    if (segment.look) copy_caption_appearance(*segment.look, out);
    return out;
}

void apply_caption_block_look(const CaptionOptions& track, const CaptionOptions& block, u32 shortSide, TextData& t) {
    // O estilo refaz o texto inteiro e apagaria os animadores do usuário: as
    // trilhas deles (TextAnimParam da camada) apontariam para os da legenda.
    auto animators = std::move(t.animators);
    TrackSet scratch;
    update_caption_look(track, block, shortSide, t, scratch);
    // Estilo trocado com a fonte da faixa e sem fonte no bloco: a do aparelho
    // (o mesmo que tirar a fonte sem trocar o estilo).
    if (track.style != block.style && (track.look & kCaptionLookFont) && !(block.look & kCaptionLookFont)) {
        t.fontFamily.clear(); t.fontItalic = false; t.fontPath.clear();
    }
    t.animators = std::move(animators);
}

const std::vector<CaptionTemplate>& caption_templates() {
    static const std::vector<CaptionTemplate> list = [] {
        auto make = [](const char* id, u32 style, auto&& tweak) {
            CaptionTemplate tpl{id, {}};
            tpl.options.style = style;
            tweak(tpl.options);
            return tpl;
        };
        auto none = [](CaptionOptions&) {};
        std::vector<CaptionTemplate> v;
        v.push_back(make("highlight", 2, none));
        v.push_back(make("classic", 0, none));
        v.push_back(make("box", 1, none));
        v.push_back(make("neon", 3, none));
        v.push_back(make("karaoke", 4, none));
        v.push_back(make("pop", 5, none));
        v.push_back(make("soft", 6, none));
        v.push_back(make("glow", 7, none));
        // Modelos do Aurea: estilos da casa com aparência própria.
        v.push_back(make("gold", 2, [](CaptionOptions& o) {
            o.uppercase = true; o.highlightColor = rgb(0xFFC23D);
            o.look = kCaptionLookFill | kCaptionLookShadow; o.fill = rgb(0xFFFFFF); o.shadow = true;
        }));
        v.push_back(make("bubble", 1, [](CaptionOptions& o) {
            o.highlightColor = rgb(0xFF3D7F);
            o.look = kCaptionLookFill | kCaptionLookBox; o.fill = rgb(0x111111); o.box = true; o.boxColor = rgb(0xFFFFFF, 0.95f);
        }));
        v.push_back(make("mint", 2, [](CaptionOptions& o) {
            o.highlightColor = rgb(0x7CFFB2);
            o.look = kCaptionLookStroke; o.stroke = rgb(0x0B2A1E); o.strokeFrac = 0.1f;
        }));
        v.push_back(make("comic", 5, [](CaptionOptions& o) {
            o.uppercase = true;
            o.look = kCaptionLookFill | kCaptionLookStroke; o.fill = rgb(0xFFE34D); o.stroke = rgb(0x000000); o.strokeFrac = 0.12f;
        }));
        v.push_back(make("tag", 1, [](CaptionOptions& o) {
            o.uppercase = true; o.highlightColor = rgb(0xFFE34D);
            o.look = kCaptionLookFill | kCaptionLookBox; o.fill = rgb(0xFFFFFF); o.box = true; o.boxColor = rgb(0xE5252A);
        }));
        v.push_back(make("minimal", 0, [](CaptionOptions& o) {
            o.highlight = false;
            o.look = kCaptionLookStroke | kCaptionLookShadow; o.strokeFrac = 0.0f; o.shadow = true;
        }));
        // 0.5.3: modelos que usam o alinhamento, a margem do fundo e a sombra novos.
        v.push_back(make("news", 1, [](CaptionOptions& o) {
            o.highlight = false;
            o.look = kCaptionLookFill | kCaptionLookBox | kCaptionLookLayout;
            o.fill = rgb(0xFFFFFF); o.box = true; o.boxColor = rgb(0x0B1E3A, 0.9f); o.boxPadding = 0.45f; o.boxRadius = 0.08f;
            o.align = 0; o.lineSpacing = 1.25f;
        }));
        v.push_back(make("cinema", 0, [](CaptionOptions& o) {
            o.highlight = false;
            o.look = kCaptionLookStroke | kCaptionLookShadow | kCaptionLookLayout;
            o.strokeFrac = 0.0f; o.shadow = true; o.shadowColor = rgb(0x000000, 0.85f); o.shadowBlur = 0.25f;
            o.lineSpacing = 1.3f;
        }));
        const auto animated = [&](const char* id, const char* name, CaptionMotion motion, u32 words,
                                  f32 size, auto&& tweak, u32 style = 0, const char* layout = nullptr) {
            auto tpl = make(id, style, [&](CaptionOptions& o) {
                o.motion = motion;
                o.mode = words == 1 ? 1u : 0u;
                o.maxWords = words;
                o.sizeFrac = size;
                o.minDurationSec = words == 1 ? 0.35f : 0.7f;
                tweak(o);
            });
            tpl.name = name;
            tpl.layout = layout;
            v.push_back(std::move(tpl));
        };
        const auto font = [](CaptionOptions& o, u16 weight, const char* family = "sans-serif", bool italic = false) {
            o.look |= kCaptionLookFont;
            o.fontFamily = family;
            o.fontWeight = weight;
            o.fontItalic = italic;
        };
        const auto ink = [](CaptionOptions& o, u32 fill, f32 outline = 0.0f, u32 stroke = 0x101014) {
            o.look |= kCaptionLookFill | kCaptionLookStroke;
            o.fill = rgb(fill);
            o.stroke = rgb(stroke);
            o.strokeFrac = outline;
        };
        const auto box = [](CaptionOptions& o, Vec4 color, f32 padding, f32 radius) {
            o.look |= kCaptionLookBox;
            o.box = true;
            o.boxColor = color;
            o.boxPadding = padding;
            o.boxRadius = radius;
        };
        const auto lines = [](CaptionOptions& o, u32 align, f32 spacing) {
            o.look |= kCaptionLookLayout;
            o.align = align;
            o.lineSpacing = spacing;
        };
        const auto shadow = [](CaptionOptions& o, Vec4 color, f32 blur) {
            o.look |= kCaptionLookShadow;
            o.shadow = true;
            o.shadowColor = color;
            o.shadowBlur = blur;
        };

        animated("signal", "Sinal", CaptionMotion::Pop, 4, 0.085f, [](CaptionOptions& o) {
            o.uppercase = true;
            o.highlightColor = rgb(0xCBFF54);
            o.look = kCaptionLookStroke;
            o.stroke = rgb(0x101710); o.strokeFrac = 0.10f;
        }, 2);
        animated("paper", "Papel", CaptionMotion::Rise, 4, 0.068f, [](CaptionOptions& o) {
            o.highlightColor = rgb(0x9A3625);
            o.look = kCaptionLookFill | kCaptionLookStroke | kCaptionLookBox;
            o.fill = rgb(0x202322); o.strokeFrac = 0.0f;
            o.box = true; o.boxColor = rgb(0xFFF2D4); o.boxPadding = 0.38f; o.boxRadius = 0.14f;
        });
        animated("midnight", "Meia-noite", CaptionMotion::Drift, 4, 0.068f, [](CaptionOptions& o) {
            o.highlightColor = rgb(0x6BF4FF);
            o.look = kCaptionLookFill | kCaptionLookStroke | kCaptionLookBox | kCaptionLookShadow;
            o.fill = rgb(0xE6F5FF); o.strokeFrac = 0.0f; o.shadow = false;
            o.box = true; o.boxColor = rgb(0x172644, 0.93f); o.boxPadding = 0.36f; o.boxRadius = 0.48f;
        }, 2);
        animated("impact", "Impacto", CaptionMotion::Stamp, 2, 0.112f, [](CaptionOptions& o) {
            o.uppercase = true;
            o.highlight = false;
            o.look = kCaptionLookFill | kCaptionLookStroke | kCaptionLookShadow;
            o.fill = rgb(0xFFD475); o.stroke = rgb(0x24110D); o.strokeFrac = 0.13f;
            o.shadow = true; o.shadowColor = rgb(0x2F140A, 0.76f); o.shadowBlur = 0.09f;
        }, 5);
        animated("rose_karaoke", "Karaokê rosé", CaptionMotion::Karaoke, 4, 0.069f, [](CaptionOptions& o) {
            o.look = kCaptionLookFill | kCaptionLookStroke | kCaptionLookBox;
            o.fill = rgb(0xFC99C5); o.strokeFrac = 0.0f;
            o.box = true; o.boxColor = rgb(0x322039, 0.92f); o.boxPadding = 0.34f; o.boxRadius = 0.42f;
        }, 4);
        animated("editorial", "Editorial", CaptionMotion::Type, 4, 0.079f, [](CaptionOptions& o) {
            o.highlightColor = rgb(0xFFD69A);
            o.look = kCaptionLookFont | kCaptionLookFill | kCaptionLookStroke | kCaptionLookShadow;
            o.fontFamily = "serif"; o.fontWeight = 600; o.fontItalic = true;
            o.fill = rgb(0xFFFCF3); o.stroke = rgb(0x211914); o.strokeFrac = 0.035f;
            o.shadow = true; o.shadowColor = rgb(0x180E08, 0.88f); o.shadowBlur = 0.17f;
        });

        animated("clarity", "Foco", CaptionMotion::Focus, 2, 0.12f, [&](CaptionOptions& o) {
            font(o, 800);
            ink(o, 0xFFFFFF);
            shadow(o, rgb(0x08080C, 0.72f), 0.16f);
            o.highlight = false;
        });
        animated("pulse", "Pulso", CaptionMotion::Pop, 1, 0.141f, [&](CaptionOptions& o) {
            font(o, 900);
            ink(o, 0xFFFFFF, 0.075f);
            o.highlight = false;
        });
        animated("duet", "Dueto", CaptionMotion::Reveal, 2, 0.088f, [&](CaptionOptions& o) {
            font(o, 650, "serif", true);
            ink(o, 0xFFFAEE, 0.035f);
            lines(o, 1, 0.95f);
            o.highlightColor = rgb(0xFFFFFF);
            o.posY = 0.68f;
        }, 0, "stack");
        animated("cascade", "Cascata", CaptionMotion::Drop, 3, 0.085f, [&](CaptionOptions& o) {
            font(o, 760);
            ink(o, 0xFFFFFF, 0.03f);
            lines(o, 0, 0.92f);
            o.highlight = false;
            o.maxLines = 3;
            o.posY = 0.67f;
        }, 0, "cascade");
        animated("headline", "Manchete", CaptionMotion::Stamp, 4, 0.082f, [&](CaptionOptions& o) {
            font(o, 850);
            ink(o, 0xFFFEF5, 0.045f);
            lines(o, 1, 0.96f);
            o.highlightColor = rgb(0xFFD240);
            o.posY = 0.67f;
        }, 0, "stack");
        animated("ink", "Tinta", CaptionMotion::Type, 1, 0.119f, [&](CaptionOptions& o) {
            font(o, 620, "serif", true);
            ink(o, 0xFFFFFF);
            shadow(o, rgb(0x160F1C, 0.84f), 0.20f);
            o.highlight = false;
        });
        animated("spark", "Faísca", CaptionMotion::Flick, 3, 0.093f, [&](CaptionOptions& o) {
            font(o, 750);
            ink(o, 0xEEF6FF, 0.07f, 0x14251F);
            o.highlightColor = rgb(0x9FFFCE);
            o.uppercase = true;
        });
        animated("spectrum", "Espectro", CaptionMotion::Sweep, 2, 0.098f, [&](CaptionOptions& o) {
            font(o, 830);
            ink(o, 0xFFE7FC, 0.04f, 0x32123C);
            o.highlightColor = rgb(0xFF8CF3);
        });
        animated("velvet", "Veludo", CaptionMotion::Drift, 3, 0.085f, [&](CaptionOptions& o) {
            font(o, 500, "serif", true);
            ink(o, 0xFFF1C6);
            shadow(o, rgb(0x230E3D, 0.80f), 0.27f);
            o.highlight = false;
        });
        animated("cadence", "Cadência", CaptionMotion::Karaoke, 5, 0.068f, [&](CaptionOptions& o) {
            font(o, 700);
            ink(o, 0x95A9C5, 0.055f, 0x101525);
            o.maxChars = 24;
        }, 4);
        animated("spring", "Salto", CaptionMotion::Elastic, 1, 0.132f, [&](CaptionOptions& o) {
            font(o, 900, "sans-serif", true);
            ink(o, 0xEAFF77, 0.09f, 0x2E1C6A);
            shadow(o, rgb(0x432A88, 0.85f), 0.17f);
            o.highlight = false;
        });
        animated("step_up", "Degrau", CaptionMotion::Rise, 2, 0.111f, [&](CaptionOptions& o) {
            font(o, 790);
            ink(o, 0xFFFFFF, 0.05f);
            o.highlight = false;
            o.uppercase = true;
        });
        animated("terminal", "Terminal", CaptionMotion::Type, 3, 0.070f, [&](CaptionOptions& o) {
            font(o, 650, "monospace");
            ink(o, 0xD8FFAE);
            box(o, rgb(0x122625, 0.96f), 0.38f, 0.10f);
            lines(o, 0, 1.12f);
            o.highlight = false;
        });
        animated("slate", "Lousa", CaptionMotion::Drop, 5, 0.063f, [&](CaptionOptions& o) {
            font(o, 640);
            ink(o, 0xEAF3FA);
            box(o, rgb(0x222B32, 0.9f), 0.36f, 0.07f);
            lines(o, 0, 1.15f);
            o.highlightColor = rgb(0xFBE4BD);
            o.maxChars = 24;
        });
        animated("flashcard", "Cartaz", CaptionMotion::Stamp, 1, 0.122f, [&](CaptionOptions& o) {
            font(o, 900);
            ink(o, 0xFFF2CA);
            box(o, rgb(0xBD2D2F), 0.35f, 0.035f);
            o.highlight = false;
            o.uppercase = true;
        });
        animated("ice", "Gelo", CaptionMotion::Focus, 2, 0.102f, [&](CaptionOptions& o) {
            font(o, 550);
            ink(o, 0xE3FCFF);
            box(o, rgb(0x183B53, 0.85f), 0.40f, 0.28f);
            o.highlightColor = rgb(0xA6E7FF);
        });
        animated("counterpoint", "Contraponto", CaptionMotion::Reveal, 4, 0.078f, [&](CaptionOptions& o) {
            font(o, 700);
            ink(o, 0xFFF0E1, 0.04f);
            o.highlightColor = rgb(0xFF9277);
            o.maxChars = 22;
        });
        animated("beam", "Feixe", CaptionMotion::Sweep, 3, 0.087f, [&](CaptionOptions& o) {
            font(o, 760);
            ink(o, 0xFFFAE9, 0.06f, 0x27213F);
            o.highlightColor = rgb(0xC8B6FF);
            o.uppercase = true;
        });
        return v;
    }();
    return list;
}

void apply_caption_template(const CaptionTemplate& tpl, CaptionOptions& opt) {
    const CaptionOptions& s = tpl.options;
    opt.style = s.style;
    opt.motion = s.motion;
    opt.highlight = s.highlight;
    opt.uppercase = s.uppercase;
    opt.highlightColor = s.highlightColor;
    // A fonte escolhida pelo usuário fica; o resto da aparência é a do modelo.
    const bool keepFont = (opt.look & kCaptionLookFont) != 0;
    const bool ownFont = (s.look & kCaptionLookFont) != 0;
    // Alinhamento e entrelinha do usuário também ficam, salvo se o modelo traz os dele.
    const bool ownLayout = (s.look & kCaptionLookLayout) != 0;
    const u32 layout = ownLayout ? kCaptionLookLayout : (opt.look & kCaptionLookLayout);
    opt.look = (s.look & ~(kCaptionLookFont | kCaptionLookLayout)) | ((keepFont || ownFont) ? kCaptionLookFont : 0u) | layout;
    if (ownFont && !keepFont) {
        opt.fontFamily = s.fontFamily;
        opt.fontWeight = s.fontWeight;
        opt.fontItalic = s.fontItalic;
        opt.fontPath = s.fontPath;
    }
    opt.fill = s.fill;
    opt.stroke = s.stroke;
    opt.strokeFrac = s.strokeFrac;
    opt.box = s.box;
    opt.boxColor = s.boxColor;
    opt.shadow = s.shadow;
    opt.boxPadding = s.boxPadding;
    opt.boxRadius = s.boxRadius;
    opt.shadowColor = s.shadowColor;
    opt.shadowBlur = s.shadowBlur;
    if (ownLayout) { opt.align = s.align; opt.lineSpacing = s.lineSpacing; }
}

void apply_caption_animation(const CaptionOptions& opt, TextData& t, TrackSet& tr, const std::vector<i64>& wf, i64 endFrame) {
    t.animators.clear();
    tr.remove_if([](const Track& x) { return x.property == TrackProperty::TextAnimParam; });
    const u32 style = std::min(opt.style, kCaptionStyleCount - 1);
    const u32 n = static_cast<u32>(wf.size());
    if (n == 0) return;
    if (style >= 6) {
        const i64 begin = std::max<i64>(0, wf.front());
        const double ratio = style == 6 ? 88.0 / 184.0 : 120.121094 / 236.121094;
        const i64 duration = std::max<i64>(2, static_cast<i64>((endFrame - begin) * ratio));
        (void)apply_text_preset(style == 6 ? 23 : 24, t, tr, begin, duration, 30.0);
        return;
    }
    const f32 step = 100.0f / static_cast<f32>(n);
    if (style == 4) {
        // Seletor 0..fim; o fim anda palavra por palavra na fala.
        TextAnimator a;
        a.name = "Karaokê";
        a.props = kTextPropFill;
        a.fill = rgb(0xFFFFFF);
        a.selector.basedOn = 1;
        t.animators.push_back(a);
        key(tr, kSelEnd, 0, 0.0f, Interpolation::Hold);
        for (u32 i = 0; i < n; ++i) key(tr, kSelEnd, std::max<i64>(wf[i], 0), step * static_cast<f32>(i + 1), Interpolation::Hold);
        return;
    }
    if (style == 5) {
        // Entrada: a palavra i aparece (de 40% e transparente) no instante dela.
        TextAnimator a;
        a.name = "Pop";
        a.props = kTextPropScale | kTextPropOpacity;
        a.scale = Vec2{40, 40};
        a.opacity = 0;
        a.selector.basedOn = 1;
        t.animators.push_back(a);
        for (u32 i = 0; i < n; ++i) {
            const i64 f0 = std::max<i64>(wf[i], 0);
            const i64 next = i + 1 < n ? wf[i + 1] : endFrame;
            const i64 d = std::clamp<i64>(next - f0, 1, 4);
            key(tr, kSelStart, f0, step * static_cast<f32>(i), Interpolation::Linear);
            key(tr, kSelStart, f0 + d, step * static_cast<f32>(i + 1), Interpolation::Linear);
        }
        return;
    }
    if (!opt.highlight || n < 2) return;
    // Destaque: seletor [i, i+1] da palavra falada, troca na hora (Hold).
    TextAnimator a;
    a.name = "Destaque";
    a.props = kTextPropFill | (style == 2 ? kTextPropScale : 0u);
    a.fill = opt.highlightColor;
    a.scale = Vec2{112, 112};
    a.selector.basedOn = 1;
    t.animators.push_back(a);
    for (u32 i = 0; i < n; ++i) {
        const i64 f0 = std::max<i64>(wf[i], 0);
        key(tr, kSelStart, f0, step * static_cast<f32>(i), Interpolation::Hold);
        key(tr, kSelEnd, f0, step * static_cast<f32>(i + 1), Interpolation::Hold);
    }
}


void apply_caption_motion_layout(CaptionMotion motion, TextData& t) {
    if (motion != CaptionMotion::Reveal && motion != CaptionMotion::Drop && motion != CaptionMotion::Stamp) return;
    const usize line = t.content.rfind('\n');
    if (line == std::string::npos || line + 1 == t.content.size() || !t.spans.empty()) return;
    const u32 tail = cp_len(t.content.substr(0, line + 1));
    TextSpan setup;
    setup.end = tail;
    setup.scale = motion == CaptionMotion::Stamp ? 0.73f : 0.82f;
    TextSpan title;
    title.start = tail;
    title.end = cp_len(t.content);
    title.scale = motion == CaptionMotion::Stamp ? 1.23f : 1.14f;
    t.spans = {setup, title};
}

namespace {
void animated_caption_words(const CaptionOptions& options, const CaptionSegment& block, f32 size, f64 fps,
                            TextData& t, TrackSet& tracks) {
    if (block.words.empty()) return;
    const CaptionMotion motion = options.motion;
    const i64 duration = block.end - block.start;
    const bool type = motion == CaptionMotion::Type;
    const bool progressive = motion == CaptionMotion::Reveal || motion == CaptionMotion::Drop || type;
    const bool pulse = motion == CaptionMotion::Pop || motion == CaptionMotion::Elastic || motion == CaptionMotion::Flick || motion == CaptionMotion::Stamp;
    const bool travel = motion == CaptionMotion::Reveal || motion == CaptionMotion::Drop || motion == CaptionMotion::Flick;
    const bool karaoke = motion == CaptionMotion::Karaoke;
    const f32 step = 100.0f / static_cast<f32>(block.words.size());
    const std::string_view content = block.text;
    const u32 chars = std::max(1u, cp_len(content));
    std::vector<Vec2> ranges;
    ranges.reserve(block.words.size());
    usize cursor = 0;
    bool unseparated = false;
    for (const auto& word : block.words) {
        const usize match = content.find(word.text, cursor);
        if (match == std::string_view::npos || word.text.empty()) break;
        unseparated |= cursor > 0 && cursor == match;
        const u32 begin = cp_len(content.substr(0, match));
        cursor = match + word.text.size();
        ranges.push_back(Vec2{100.0f * begin / chars, 100.0f * (begin + cp_len(word.text)) / chars});
    }
    const bool exactCharacters = ranges.size() == block.words.size();
    const auto range = [&](usize i) {
        return exactCharacters ? ranges[i] : Vec2{step * static_cast<f32>(i), step * static_cast<f32>(i + 1)};
    };
    if (progressive) {
        TextAnimator unseen;
        unseen.name = type ? "Escrita" : "Revelação";
        unseen.props = kTextPropOpacity;
        unseen.opacity = 0.0f;
        unseen.selector.basedOn = type || exactCharacters ? 0 : 1;
        t.animators.push_back(unseen);
        if (type && duration >= 4) {
            const i64 typing = std::clamp<i64>(std::llround(fps * .18), 1, duration - 2);
            key(tracks, kSelStart, block.start, 100.0f / chars, Interpolation::Linear);
            key(tracks, kSelStart, block.start + typing, 100.0f, Interpolation::Hold);
        } else {
            key(tracks, kSelStart, block.start, 0.0f, Interpolation::Hold);
            for (usize i = 0; i < block.words.size(); ++i) {
                const f32 shown = type || i + 1 == block.words.size() ? 100.0f : range(i).y;
                key(tracks, kSelStart, block.words[i].start, shown, Interpolation::Hold);
            }
        }
    }
    if (motion == CaptionMotion::Focus && duration >= 4) {
        TextAnimator focus;
        focus.name = "Foco";
        focus.props = kTextPropBlur;
        const u32 index = static_cast<u32>(t.animators.size());
        t.animators.push_back(focus);
        auto& curve = tracks.get_or_create(TrackProperty::TextAnimParam, index, kBlur);
        const i64 entry = std::clamp<i64>(std::llround(fps * .21), 1, duration * 2 / 5);
        const i64 exit = std::clamp<i64>(std::llround(fps * .14), 1, duration / 4);
        curve.set(FrameIndex{block.start}, size * .15f, Interpolation::Linear);
        curve.set(FrameIndex{block.start + entry}, 0.0f, Interpolation::Hold);
        if (block.end - 1 - exit > block.start + entry)
            curve.set(FrameIndex{block.end - 1 - exit}, 0.0f, Interpolation::Linear);
        curve.set(FrameIndex{block.end - 1}, size * .12f, Interpolation::Hold);
    }
    if (!options.highlight && !travel && !pulse && !karaoke) return;
    TextAnimator accent;
    accent.name = karaoke ? "Karaokê" : "Palavra falada";
    accent.props = (options.highlight || karaoke ? kTextPropFill : 0u) |
                   (travel ? kTextPropPosition | kTextPropOpacity : 0u) |
                   (pulse || travel ? kTextPropScale : 0u);
    accent.fill = options.highlightColor;
    accent.selector.basedOn = exactCharacters ? 0 : 1;
    accent.anchorGrouping = exactCharacters && unseparated ? 0 : 1;
    const u32 index = static_cast<u32>(t.animators.size());
    t.animators.push_back(accent);
    auto put = [&](u32 param, i64 at, f32 value, Interpolation mode) {
        tracks.get_or_create(TrackProperty::TextAnimParam, index, param).set(FrameIndex{at}, value, mode);
    };
    put(kSelEnd, block.start, 0.0f, Interpolation::Hold);
    for (usize i = 0; i < block.words.size(); ++i) {
        const i64 at = block.words[i].start;
        const i64 next = i + 1 < block.words.size() ? block.words[i + 1].start : block.end;
        if (!karaoke) put(kSelStart, at, range(i).x, Interpolation::Hold);
        put(kSelEnd, at, range(i).y, Interpolation::Hold);
        const i64 available = std::min(next - at - 1, block.words[i].end - at - 1);
        if (available < 1) {
            if (pulse || travel) {
                put(kScaleX, at, 100, Interpolation::Hold);
                put(kScaleY, at, 100, Interpolation::Hold);
            }
            if (travel) {
                put(kPosX, at, 0, Interpolation::Hold);
                put(kPosY, at, 0, Interpolation::Hold);
                put(kOpacity, at, 100, Interpolation::Hold);
            }
            continue;
        }
        const i64 settle = at + std::min(available, std::max<i64>(1, std::llround(fps * (motion == CaptionMotion::Drop ? .14 : .10))));
        const auto settle_to = [&](u32 param, f32 begin, f32 end) {
            put(param, at, begin, Interpolation::Linear);
            put(param, settle, end, Interpolation::Hold);
        };
        if (pulse || travel) {
            const f32 scale = motion == CaptionMotion::Drop ? 88.0f : pulse ? 110.0f : 95.0f;
            settle_to(kScaleX, scale, 100.0f);
            settle_to(kScaleY, scale, 100.0f);
        }
        if (travel) {
            const f32 direction = i % 2 == 0 ? -1.0f : 1.0f;
            settle_to(kPosX, size * direction * (motion == CaptionMotion::Reveal ? .48f : .17f), 0.0f);
            settle_to(kPosY, size * (motion == CaptionMotion::Drop ? -.40f : .08f), 0.0f);
            settle_to(kOpacity, 62.0f, 100.0f);
        }
    }
}
} // namespace

void resolve_caption_block(const CaptionOptions& track, const CaptionSegment& segment, u32 shortSide,
                           TextData& t, TrackSet& tracks, f64 fps) {
    const CaptionOptions options = caption_block_options(track, segment);
    if (segment.look) apply_caption_block_look(track, options, shortSide, t);
    t.content = options.uppercase ? upper_text(segment.text) : segment.text;
    TextData timedText;
    TrackSet timedTracks;
    if (options.motion == CaptionMotion::None) {
        std::vector<i64> starts;
        starts.reserve(segment.words.size());
        for (const auto& word : segment.words) starts.push_back(word.start);
        apply_caption_animation(options, timedText, timedTracks, starts, segment.end);
    } else {
        apply_caption_motion_layout(options.motion, t);
        animated_caption_words(options, segment, t.size, fps, timedText, timedTracks);
    }
    const u32 animatorBase = static_cast<u32>(t.animators.size());
    for (auto& animator : timedText.animators) t.animators.push_back(std::move(animator));
    for (u32 i = 0; i < timedTracks.size(); ++i) {
        Track& keyframes = timedTracks.at(i);
        keyframes.effectIndex += animatorBase;
        tracks.add(std::move(keyframes));
    }
}

// -----------------------------------------------------------------------------
// 0.5.3: edição no jeito do Premiere (lista de legendas, transcrição, arquivos)
// -----------------------------------------------------------------------------

namespace {
/// Minúsculas que não mudam o tamanho em bytes (ASCII + Latin-1): as posições
/// achadas na cópia valem no texto original.
std::string lower_same_size(const std::string& s) {
    std::string o = s;
    for (usize i = 0; i < o.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(o[i]);
        if (c < 0x80) o[i] = static_cast<char>(std::tolower(c));
        else if (c == 0xC3 && i + 1 < o.size()) {
            const unsigned char d = static_cast<unsigned char>(o[i + 1]);
            if (d >= 0x80 && d <= 0x9E && d != 0x97) o[i + 1] = static_cast<char>(d + 0x20);
            ++i;
        }
    }
    return o;
}

std::string timestamp(i64 frame, f64 fps, bool vtt) {
    const f64 sec = std::max<f64>(0.0, static_cast<f64>(frame) / (fps > 0.0 ? fps : 30.0));
    const i64 ms = static_cast<i64>(std::llround(sec * 1000.0));
    char buf[40];
    std::snprintf(buf, sizeof buf, "%02lld:%02lld:%02lld%c%03lld", static_cast<long long>(ms / 3600000),
                  static_cast<long long>(ms / 60000 % 60), static_cast<long long>(ms / 1000 % 60), vtt ? '.' : ',',
                  static_cast<long long>(ms % 1000));
    return buf;
}

/// Palavras do texto (separadas por espaço ou quebra de linha).
std::vector<std::string> tokens_of(const std::string& text) {
    std::vector<std::string> out;
    usize p = 0;
    while (p < text.size()) {
        while (p < text.size() && std::isspace(static_cast<unsigned char>(text[p]))) ++p;
        usize q = p;
        while (q < text.size() && !std::isspace(static_cast<unsigned char>(text[q]))) ++q;
        if (q > p) out.push_back(text.substr(p, q - p));
        p = q;
    }
    return out;
}

/// As linhas não vazias do texto (uma linha vazia fecharia o bloco do SRT antes da hora).
std::vector<std::string> lines_of(const std::string& text) {
    std::vector<std::string> v;
    usize p = 0;
    while (p <= text.size()) {
        usize e = text.find('\n', p);
        if (e == std::string::npos) e = text.size();
        std::string l = text.substr(p, e - p);
        while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
        if (!l.empty()) v.push_back(std::move(l));
        p = e + 1;
    }
    return v;
}
} // namespace

bool reflow_caption_track(std::vector<CaptionSegment>& segments, const CaptionOptions& options, f64 fps) {
    if (!std::isfinite(fps) || fps <= 0.0) return false;
    CaptionOptions layout = options;
    layout.uppercase = false; // Case is a display option. Keep the authored words.
    u64 nextId = 1;
    for (const auto& segment : segments) nextId = std::max(nextId, segment.id + 1);
    std::vector<CaptionSegment> result;
    for (usize first = 0; first < segments.size();) {
        const auto& start = segments[first];
        if (start.words.empty()) { result.push_back(start); ++first; continue; }
        usize last = first + 1;
        while (last < segments.size() && !start.look && !segments[last].look &&
               !segments[last].words.empty() && segments[last - 1].end == segments[last].start) ++last;
        const i64 limit = segments[last - 1].end;
        std::vector<CaptionWord> words;
        for (usize i = first; i < last; ++i) {
            for (const auto& token : segments[i].words)
                words.push_back({token.text, static_cast<f64>(token.start) / fps, static_cast<f64>(token.end) / fps});
        }
        const auto groups = group_captions(words, layout);
        if (groups.empty()) return false;
        i64 previousEnd = start.start;
        for (usize i = 0; i < groups.size(); ++i) {
            const auto& group = groups[i];
            const i64 begin = i == 0 ? start.start : std::llround(group.start * fps);
            const i64 nextStart = i + 1 < groups.size() ? std::llround(groups[i + 1].start * fps) : limit;
            if (begin < previousEnd || begin >= nextStart) return false;
            CaptionSegment segment;
            segment.id = i == 0 ? start.id : nextId++;
            segment.start = begin;
            segment.end = std::clamp<i64>(std::llround(group.end * fps), begin + 1, nextStart);
            segment.text = group.text;
            segment.look = start.look;
            for (u32 j = 0; j < group.count; ++j) {
                const auto& word = words[group.first + j];
                const i64 wordStart = std::clamp<i64>(std::llround(word.start * fps), begin, segment.end - 1);
                const i64 wordEnd = std::clamp<i64>(std::llround(word.end * fps), wordStart + 1, segment.end);
                segment.words.push_back({word.text, wordStart, wordEnd});
            }
            previousEnd = segment.end;
            result.push_back(std::move(segment));
            if (result.size() > 100000) return false;
        }
        first = last;
    }
    apply_caption_gap(result, layout.gapFrames);
    if (!valid_caption_track(result)) return false;
    segments = std::move(result);
    return true;
}

void apply_caption_gap(std::vector<CaptionSegment>& segments, u32 gapFrames) {
    if (gapFrames == 0) return;
    const i64 gap = std::min<i64>(gapFrames, 600);
    for (usize i = 0; i + 1 < segments.size(); ++i) {
        CaptionSegment& s = segments[i];
        const i64 limit = segments[i + 1].start - gap;
        if (s.end <= limit) continue;
        // Nunca menos de 1 quadro na tela: o bloco curto encosta no seguinte.
        s.end = std::max(s.start + 1, std::min(s.end, limit));
        for (auto& w : s.words) {
            w.start = std::min(w.start, s.end - 1);
            w.end = std::clamp(w.end, w.start + 1, s.end);
        }
    }
}

bool split_caption_at_word(CaptionSegment& left, CaptionSegment& right, usize leftWords) {
    if (leftWords == 0 || leftWords >= left.words.size()) return false;
    const i64 frame = left.words[leftWords].start;
    if (frame <= left.start || frame >= left.end) return false;
    right = left;
    right.start = frame;
    right.words.erase(right.words.begin(), right.words.begin() + static_cast<std::ptrdiff_t>(leftWords));
    left.words.resize(leftWords);
    left.end = frame;
    for (auto& w : left.words) { w.start = std::min(w.start, frame - 1); w.end = std::clamp(w.end, w.start + 1, frame); }
    auto join = [](CaptionSegment& s) { s.text.clear(); for (const auto& w : s.words) s.text = caption_join(s.text, w.text); };
    join(left); join(right);
    return true;
}

void nudge_caption(std::vector<CaptionSegment>& segments, usize index, i64 deltaIn, i64 deltaOut) {
    if (index >= segments.size()) return;
    CaptionSegment& s = segments[index];
    const i64 floor = index > 0 ? segments[index - 1].end : 0;
    const i64 ceiling = index + 1 < segments.size() ? segments[index + 1].start : 100000000;
    s.start = std::clamp(s.start + deltaIn, floor, std::max(floor, s.end - 1));
    s.end = std::clamp(s.end + deltaOut, s.start + 1, std::max(s.start + 1, ceiling));
    // Palavras presas na janela nova, em ordem crescente.
    i64 last = s.start;
    for (auto& w : s.words) {
        w.start = std::clamp(std::max(w.start, last), s.start, s.end - 1);
        w.end = std::clamp(w.end, w.start + 1, s.end);
        last = w.start;
    }
}

u32 replace_caption_text(std::string& text, const std::string& find, const std::string& replacement, bool matchCase) {
    if (find.empty() || find.size() > 4096) return 0;
    const std::string hay = matchCase ? text : lower_same_size(text);
    const std::string needle = matchCase ? find : lower_same_size(find);
    std::string out;
    u32 count = 0;
    usize p = 0;
    for (usize hit = hay.find(needle); hit != std::string::npos; hit = hay.find(needle, p)) {
        out.append(text, p, hit - p);
        out += replacement;
        p = hit + needle.size();
        ++count;
    }
    if (!count) return 0;
    out.append(text, p, std::string::npos);
    text = std::move(out);
    return count;
}

CaptionSegment make_caption_segment(u64 id, i64 start, i64 end, const std::string& text) {
    CaptionSegment s;
    s.id = id; s.start = start; s.end = std::max(end, start + 1);
    const auto words = tokens_of(text);
    s.text = text;
    const i64 span = s.end - s.start;
    const i64 n = static_cast<i64>(words.size());
    for (i64 k = 0; k < n; ++k) {
        // Repartido por igual; com mais palavras que quadros, as últimas dividem o último quadro.
        const i64 a = s.start + std::min(span - 1, span * k / n);
        const i64 b = std::max(a + 1, std::min(s.end, s.start + span * (k + 1) / n));
        s.words.push_back({words[static_cast<usize>(k)], a, b});
    }
    return s;
}

std::string export_captions(const std::vector<CaptionSegment>& segments, f64 fps, i64 shift, bool vtt, bool uppercase) {
    std::string out = vtt ? "WEBVTT\n\n" : "";
    u32 n = 0;
    for (const auto& s : segments) {
        const i64 a = s.start + shift, b = s.end + shift;
        if (b <= 0) continue;
        out += std::to_string(++n) + "\n";
        out += timestamp(std::max<i64>(a, 0), fps, vtt) + " --> " + timestamp(b, fps, vtt) + "\n";
        const auto lines = lines_of(uppercase ? upper(s.text) : s.text);
        if (lines.empty()) out += " \n";
        for (const auto& line : lines) out += line + "\n";
        out += "\n";
    }
    return out;
}

} // namespace aurea::text
