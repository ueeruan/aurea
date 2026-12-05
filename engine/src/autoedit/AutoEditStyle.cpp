// =============================================================================
//  Estilos da edição automática (1.1.4) — Estilo 1. Ver AutoEditStyle.hpp.
// =============================================================================
#include "aurea/autoedit/AutoEditStyle.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>

namespace aurea::autoedit::style {

const std::vector<std::string_view>& style_ids() noexcept {
    static const std::vector<std::string_view> ids{kStyle1};
    return ids;
}

std::string_view resolve_style(std::string_view id) noexcept {
    for (std::string_view s : style_ids()) if (s == id) return s;
    return kStyle1;
}

namespace {
f32 bezier(f32 a, f32 b, f32 u) noexcept {
    const f32 v = 1.0f - u;
    return 3.0f * v * v * u * a + 3.0f * v * u * u * b + u * u * u;
}
/// Parâmetro u da bézier em que x(u) = t (bisseção: x é monótona com 0 ≤ x1, x2 ≤ 1).
f32 solve_u(const Ease& e, f32 t) noexcept {
    f32 lo = 0.0f, hi = 1.0f, u = t;
    for (int i = 0; i < 40; ++i) {
        u = 0.5f * (lo + hi);
        if (bezier(e.x1, e.x2, u) < t) lo = u; else hi = u;
    }
    return u;
}
} // namespace

f32 ease_at(const Ease& e, f32 t) noexcept {
    t = std::clamp(t, 0.0f, 1.0f);
    if (t <= 0.0f || t >= 1.0f) return t;
    return bezier(e.y1, e.y2, solve_u(e, t));
}

Ease cut_ease(const Ease& e, f32 t, f32& progress) noexcept {
    if (t >= 1.0f) { progress = 1.0f; return e; }
    t = std::max(t, 1e-4f);
    const f32 u = solve_u(e, t);
    // de Casteljau: a metade [0, u] da curva P0=(0,0) P1 P2 P3=(1,1).
    auto lerp = [](f32 a, f32 b, f32 k) { return a + (b - a) * k; };
    const f32 q1x = lerp(0.0f, e.x1, u), q1y = lerp(0.0f, e.y1, u);
    const f32 m12x = lerp(e.x1, e.x2, u), m12y = lerp(e.y1, e.y2, u);
    const f32 q2x = lerp(q1x, m12x, u), q2y = lerp(q1y, m12y, u);
    const f32 px = bezier(e.x1, e.x2, u), py = bezier(e.y1, e.y2, u);
    progress = py;
    if (px <= 1e-6f || py <= 1e-6f) return Ease{};
    return Ease{q1x / px, q1y / py, q2x / px, q2y / py};
}

bool is_connector(std::string_view w) noexcept {
    static constexpr std::array<std::string_view, 96> kList{
        // pt
        "a", "as", "o", "os", "um", "uma", "uns", "umas", "de", "da", "do", "das", "dos", "e", "ou", "que", "me", "te",
        "se", "eu", "em", "na", "no", "nas", "nos", "com", "por", "pra", "para", "pro", "ao", "aos", "mas", "nem", "ja",
        "lhe", "seu", "sua", "meu", "minha", "isso", "esse", "essa", "este", "esta", "voce", "ele", "ela",
        // en
        "the", "an", "and", "or", "in", "on", "of", "to", "with", "for", "is", "are", "was", "were", "be", "it", "its",
        "i", "you", "he", "she", "we", "they", "my", "your", "our", "at", "by", "as", "but", "so", "if", "that", "this",
        // es
        "el", "la", "los", "las", "un", "una", "y", "del", "con", "lo", "al", "su",
    };
    return std::find(kList.begin(), kList.end(), w) != kList.end();
}

namespace {
/// Palavras compridas mas fracas (não viram destaque).
bool weak_word(std::string_view w) noexcept {
    static constexpr std::string_view kList[]{
        "everyone", "everything", "something", "anything", "nobody", "someone", "anyone", "ninguem", "alguem", "nadie", "because", "really", "about", "there", "their", "these",
        "those", "which", "would", "could", "should", "where", "while", "being", "after", "before",
        "porque", "entao", "quando", "muito", "sobre", "aquilo", "tambem", "estava", "estou", "tinha", "assim",
        "agora", "depois", "antes", "ainda", "algum", "alguma", "nossa", "nosso", "porque", "cuando", "donde",
        "entonces", "tambien",
    };
    return std::find(std::begin(kList), std::end(kList), w) != std::end(kList);
}
} // namespace

bool ends_sentence(std::string_view word) noexcept {
    while (!word.empty() && (word.back() == '"' || word.back() == '\'' || word.back() == ')')) word.remove_suffix(1);
    if (word.empty()) return false;
    const char c = word.back();
    if (c == '.' || c == '!' || c == '?') return true;
    return word.size() >= 3 && word.substr(word.size() - 3) == "\xE2\x80\xA6";   // …
}

i32 hero_score(std::string_view word, bool last, Language lang) {
    const std::string folded = fold_token(word);
    if (folded.size() < 4) return -1;
    if (lang != Language::Other && (is_connector(folded) || weak_word(folded))) return -1;
    return highlight_score(word, last);
}

std::vector<Word> merge_repeats(const std::vector<Word>& words) {
    std::vector<Word> out;
    out.reserve(words.size());
    for (const auto& w : words) {
        if (!out.empty()) {
            Word& prev = out.back();
            const std::string a = fold_token(prev.text), b = fold_token(w.text);
            if (!a.empty() && a == b && w.start - prev.end < kRepeatGap) { prev.end = std::max(prev.end, w.end); continue; }
        }
        out.push_back(w);
    }
    return out;
}

std::vector<Beat> plan_beats(const std::vector<Word>& words, const std::vector<Range>& clips, Language lang) {
    std::vector<Beat> beats;
    if (words.empty()) return beats;
    auto clip_of = [&](f64 t) {
        usize c = 0;
        while (c + 1 < clips.size() && t + 1e-6 >= clips[c + 1].start) ++c;
        return c;
    };
    // 1. Quebras.
    Beat cur;
    cur.first = 0;
    cur.count = 1;
    for (u32 i = 1; i < words.size(); ++i) {
        const Word& prev = words[i - 1];
        const Word& w = words[i];
        const bool brk = ends_sentence(prev.text) || w.start - prev.end >= kBeatGap
                      || (!clips.empty() && clip_of(w.start) != clip_of(prev.start))
                      || cur.count >= kBeatMaxWords || w.end - words[cur.first].start > kBeatMaxSeconds;
        if (brk) { beats.push_back(cur); cur.first = i; cur.count = 1; }
        else ++cur.count;
    }
    beats.push_back(cur);
    // 2. Destaque e tempo.
    f64 lastHeroEnd = -1e9;
    for (usize b = 0; b < beats.size(); ++b) {
        Beat& beat = beats[b];
        i32 best = -1, bestScore = kHeroMinScore - 1;
        for (u32 k = 0; k < beat.count; ++k) {
            const u32 i = beat.first + k;
            const i32 s = hero_score(words[i].text, k + 1 == beat.count, lang);
            if (s > bestScore) { bestScore = s; best = static_cast<i32>(i); }
        }
        if (best >= 0 && words[beat.first].start - lastHeroEnd < 0.5 && bestScore < 26) best = -1;
        beat.hero = best;
        beat.start = words[beat.first].start;
        beat.end = words[beat.first + beat.count - 1].end + kBeatHold;
        if (!clips.empty()) beat.end = std::min(beat.end, clips[clip_of(beat.start)].end);
        if (b > 0) beat.start = std::max(beat.start, beats[b - 1].end);
        if (beat.end < beat.start + 0.12) beat.end = beat.start + 0.12;
        if (best >= 0) lastHeroEnd = beat.end;
    }
    // A próxima começa onde a anterior acaba: corta o "segurar" da anterior.
    for (usize b = 0; b + 1 < beats.size(); ++b) {
        const f64 nextStart = words[beats[b + 1].first].start;
        if (beats[b].end > nextStart && nextStart > beats[b].start + 0.08) beats[b].end = nextStart;
        beats[b + 1].start = std::max(words[beats[b + 1].first].start, beats[b].end);
    }
    return beats;
}

Layout layout_beat(const Beat& beat, const std::vector<Word>& words, f32 shortSide, f32 width, const Measure& measure) {
    Layout out;
    if (beat.count == 0 || !measure) return out;
    struct Item { u32 word; WordMetrics m; f32 size; u16 weight; f32 tracking; Role role; };
    auto make = [&](u32 i, Role role, f32 size) {
        const bool hero = role == Role::Hero;
        const u16 weight = hero ? kHeroWeight : kSideWeight;
        const f32 tracking = hero ? kHeroTracking : kSideTracking;
        return Item{i, measure(words[i].text, size, weight, tracking), size, weight, tracking, role};
    };
    auto ink_w = [](const Item& it) { return it.m.inkRight - it.m.inkLeft; };
    auto line_width = [&](const std::vector<Item>& line) {
        f32 w = 0.0f;
        for (usize k = 0; k < line.size(); ++k) w += ink_w(line[k]) + (k ? kWordSpace * line[k].size : 0.0f);
        return w;
    };
    auto place_line = [&](const std::vector<Item>& line, f32 startX, f32 baselineY) {
        f32 x = startX;
        for (usize k = 0; k < line.size(); ++k) {
            const Item& it = line[k];
            if (k) x += kWordSpace * it.size;
            out.words.push_back({it.word, it.role, x - it.m.inkLeft, baselineY - it.m.baseline, it.size, it.weight, it.tracking});
            x += ink_w(it);
        }
    };
    const u32 first = beat.first, last = beat.first + beat.count;
    if (beat.hero < 0) {
        std::vector<Item> line;
        for (u32 i = first; i < last; ++i) line.push_back(make(i, Role::Solo, kSoloSize * shortSide));
        f32 w = line_width(line);
        // Linha larga demais: reduz o corpo (raro: 4 palavras compridas).
        if (w > kHeroMaxWidth * width && w > 0.0f) {
            const f32 k = kHeroMaxWidth * width / w;
            for (auto& it : line) it = make(it.word, Role::Solo, it.size * k);
            w = line_width(line);
        }
        const f32 capH = line.front().m.baseline - line.front().m.capTop;
        place_line(line, -0.5f * w, 0.5f * capH);
        out.left = -0.5f * w; out.right = 0.5f * w;
        out.top = -0.5f * capH - 0.06f * line.front().size;
        out.bottom = 0.5f * capH + 0.24f * line.front().size;
        return out;
    }
    const u32 h = static_cast<u32>(beat.hero);
    f32 heroSize = kHeroSize * shortSide;
    Item hero = make(h, Role::Hero, heroSize);
    if (const f32 w = ink_w(hero); w > kHeroMaxWidth * width && w > 0.0f) {
        heroSize *= kHeroMaxWidth * width / w;
        hero = make(h, Role::Hero, heroSize);
    }
    const f32 heroW = ink_w(hero);
    const f32 heroCap = hero.m.baseline - hero.m.capTop;
    // Destaque: tinta centrada em x, maiúsculas centradas em y.
    out.words.push_back({h, Role::Hero, -0.5f * heroW - hero.m.inkLeft, 0.5f * heroCap - hero.m.baseline,
                         heroSize, hero.weight, hero.tracking});
    const f32 heroLeft = -0.5f * heroW, heroRight = 0.5f * heroW;
    out.left = heroLeft; out.right = heroRight;
    out.top = -0.5f * heroCap - 0.06f * heroSize;
    out.bottom = 0.5f * heroCap + 0.22f * heroSize;
    const f32 side = kSideSize * shortSide;
    std::vector<Item> top, bottom;
    for (u32 i = first; i < h; ++i) top.push_back(make(i, Role::Top, side));
    for (u32 i = h + 1; i < last; ++i) bottom.push_back(make(i, Role::Bottom, side));
    if (!top.empty()) {
        // Espalhada sobre o destaque: espaço igual entre as palavras, até kTopSpreadMax corpos.
        f32 ink = 0.0f;
        for (const auto& it : top) ink += ink_w(it);
        f32 gap = kWordSpace * side;
        if (top.size() > 1 && ink + gap * static_cast<f32>(top.size() - 1) < heroW)
            gap = std::min(kTopSpreadMax * side, (heroW - ink) / static_cast<f32>(top.size() - 1));
        const f32 w = ink + gap * static_cast<f32>(top.size() - 1);
        const f32 start = w <= heroW ? heroLeft : -0.5f * w;
        // Topo da tinta do destaque (âncora do destaque + inkTop), ou as maiúsculas.
        const f32 heroY = 0.5f * heroCap - hero.m.baseline;
        const f32 heroTop = hero.m.inkTop < 0.0f ? std::min(heroY + hero.m.inkTop, -0.5f * heroCap) : -0.5f * heroCap;
        const f32 baseline = heroTop - kGapTop * heroSize;
        f32 x = start;
        for (usize k = 0; k < top.size(); ++k) {
            const Item& it = top[k];
            out.words.push_back({it.word, it.role, x - it.m.inkLeft, baseline - it.m.baseline, it.size, it.weight, it.tracking});
            x += ink_w(it) + gap;
        }
        const f32 cap = top.front().m.baseline - top.front().m.capTop;
        out.top = std::min(out.top, baseline - cap - 0.06f * side);
        out.left = std::min(out.left, start); out.right = std::max(out.right, start + w);
    }
    if (!bottom.empty()) {
        const f32 w = line_width(bottom);
        const f32 start = w <= heroW ? heroRight - w : -0.5f * w;
        const f32 cap = bottom.front().m.baseline - bottom.front().m.capTop;
        const f32 baseline = 0.5f * heroCap + kGapBottom * heroSize + cap;
        place_line(bottom, start, baseline);
        out.bottom = std::max(out.bottom, baseline + 0.24f * side);
        out.left = std::min(out.left, start); out.right = std::max(out.right, start + w);
    }
    return out;
}

} // namespace aurea::autoedit::style
