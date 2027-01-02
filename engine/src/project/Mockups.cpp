// =============================================================================
//  Aurea / project / Mockups.cpp — leitura do arquivo dos modelos, cores,
//  contador, falas no tempo e o título gravado no arquivo de música. Só contas:
//  nada aqui toca no projeto (isso é engine/EngineMockups.cpp).
// =============================================================================
#include "aurea/project/Mockups.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>

namespace aurea::mockup {

std::string_view embedded_source() noexcept;   // gerado por cmake/EmbedMockups.cmake

u32 lang_index(std::string_view code) noexcept {
    const std::string_view two = code.substr(0, 2);
    for (u32 i = 0; i < kLangs.size(); ++i) if (two == kLangs[i]) return i;
    if (two == "in") return 6;   // código antigo do indonésio no Android
    return 1;                    // idioma sem tabela: inglês
}

const Model* Library::find(std::string_view id) const noexcept {
    for (const Model& m : models) if (m.id == id) return &m;
    return nullptr;
}

std::string Library::text(const std::string& ref, u32 lang) const {
    if (ref.size() < 2 || ref[0] != '@') return ref;
    const std::string_view key = std::string_view(ref).substr(1);
    for (const auto& [k, n] : strings) if (k == key) return n[std::min<u32>(lang, 7)];
    return std::string(key);
}

namespace {

/// Uma linha em pedaços: palavras soltas, "texto entre aspas" (\n, \" e \\) e
/// chave=valor (o valor também pode vir entre aspas).
struct Word { std::string key, text; bool quoted = false; };

std::vector<Word> split(std::string_view s) {
    std::vector<Word> out;
    usize i = 0;
    while (i < s.size()) {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
        if (i >= s.size()) break;
        Word w;
        auto quoted = [&] {
            ++i;
            while (i < s.size() && s[i] != '"') {
                if (s[i] == '\\' && i + 1 < s.size()) {
                    ++i;
                    w.text += s[i] == 'n' ? '\n' : s[i];
                } else w.text += s[i];
                ++i;
            }
            if (i < s.size()) ++i;
            w.quoted = true;
        };
        if (s[i] == '"') { quoted(); out.push_back(std::move(w)); continue; }
        std::string bare;
        while (i < s.size() && s[i] != ' ' && s[i] != '\t') {
            if (s[i] == '=' && w.key.empty() && !bare.empty()) {
                w.key = std::move(bare);
                bare.clear();
                ++i;
                if (i < s.size() && s[i] == '"') { quoted(); break; }
                continue;
            }
            bare += s[i++];
        }
        if (!w.quoted) w.text = std::move(bare);
        out.push_back(std::move(w));
    }
    return out;
}

bool names_of(const std::string& s, Names& out) {
    usize at = 0, n = 0;
    while (n < 8) {
        const usize bar = s.find('|', at);
        out[n++] = s.substr(at, bar == std::string::npos ? std::string::npos : bar - at);
        if (bar == std::string::npos) break;
        at = bar + 1;
    }
    if (n == 1) { for (usize i = 1; i < 8; ++i) out[i] = out[0]; return true; }
    return n == 8;
}

f32 to_f(const std::string& s) { return std::strtof(s.c_str(), nullptr); }

f32 channel(f32 v) { return std::clamp(v, 0.0f, 1.0f); }

/// Gira a matiz (graus) e soma à luz (−1..1).
Vec4 shifted(Vec4 c, f32 hue, f32 light) {
    const f32 mx = std::max({c.x, c.y, c.z}), mn = std::min({c.x, c.y, c.z}), d = mx - mn;
    f32 h = 0.0f, l = (mx + mn) * 0.5f;
    const f32 s = d <= 0.0f ? 0.0f : d / (1.0f - std::fabs(2.0f * l - 1.0f) + 1e-6f);
    if (d > 0.0f) {
        if (mx == c.x) h = std::fmod((c.y - c.z) / d + 6.0f, 6.0f);
        else if (mx == c.y) h = (c.z - c.x) / d + 2.0f;
        else h = (c.x - c.y) / d + 4.0f;
    }
    h = std::fmod(h + hue / 60.0f + 12.0f, 6.0f);
    l = std::clamp(l + light, 0.0f, 1.0f);
    const f32 C = (1.0f - std::fabs(2.0f * l - 1.0f)) * std::min(s, 1.0f);
    const f32 X = C * (1.0f - std::fabs(std::fmod(h, 2.0f) - 1.0f)), m = l - C * 0.5f;
    f32 r = 0, g = 0, b = 0;
    switch (static_cast<int>(h)) {
        case 0: r = C; g = X; break;
        case 1: r = X; g = C; break;
        case 2: g = C; b = X; break;
        case 3: g = X; b = C; break;
        case 4: r = X; b = C; break;
        default: r = C; b = X; break;
    }
    return {channel(r + m), channel(g + m), channel(b + m), c.w};
}

} // namespace

bool parse_hex(std::string_view s, Vec4& out) noexcept {
    if (!s.empty() && s[0] == '#') s.remove_prefix(1);
    if (s.size() != 6 && s.size() != 8) return false;
    u32 v = 0;
    for (char c : s) {
        const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (d < 0) return false;
        v = v << 4 | static_cast<u32>(d);
    }
    if (s.size() == 6) v = v << 8 | 0xFFu;
    out = {static_cast<f32>(v >> 24 & 255) / 255.0f, static_cast<f32>(v >> 16 & 255) / 255.0f,
           static_cast<f32>(v >> 8 & 255) / 255.0f, static_cast<f32>(v & 255) / 255.0f};
    return true;
}

std::string to_hex(Vec4 c) {
    char b[16];
    auto q = [](f32 v) { return static_cast<unsigned>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
    std::snprintf(b, sizeof b, "#%02X%02X%02X", q(c.x), q(c.y), q(c.z));
    return b;
}

Vec4 resolve_color(const std::string& token, Vec4 accent, bool light) {
    std::string name = token;
    f32 alpha = 1.0f;
    if (const usize colon = name.find(':'); colon != std::string::npos) {
        alpha = std::clamp(to_f(name.substr(colon + 1)) / 100.0f, 0.0f, 1.0f);
        name.resize(colon);
    }
    Vec4 c{1, 1, 1, 1};
    if (!name.empty() && name[0] == '$') {
        struct Pair { const char* n; const char* dark; const char* lightHex; };
        static constexpr Pair kTheme[] = {
            {"$bg", "#17181C", "#FCFBF8"},  {"$bg2", "#24262C", "#F0EEE9"}, {"$bg3", "#353840", "#DFDCD5"},
            {"$ink", "#F7F6F3", "#17181B"}, {"$ink2", "#A2A6B0", "#6E7077"}, {"$line", "#3A3D46", "#DBD8D0"},
        };
        bool found = false;
        for (const Pair& p : kTheme) if (name == p.n) { (void)parse_hex(light ? p.lightHex : p.dark, c); found = true; }
        if (!found) {
            c = accent;
            if (name == "$accent2") c = shifted(accent, 38.0f, 0.06f);
            else if (name == "$accent3") c = shifted(accent, -34.0f, -0.10f);
            else if (name == "$deep") c = shifted(accent, -14.0f, -0.28f);
            else if (name == "$on") {
                const f32 y = 0.299f * accent.x + 0.587f * accent.y + 0.114f * accent.z;
                c = y > 0.66f ? Vec4{0.08f, 0.08f, 0.10f, 1.0f} : Vec4{1, 1, 1, 1};
            }
        }
    } else (void)parse_hex(name, c);
    c.w *= alpha;
    return c;
}

f32 number(const std::string& s, f32 W, f32 H) noexcept {
    // termo (+|−) termo …; termo = fator (*|/) fator …; fator = número, W ou H.
    f64 sum = 0.0, term = 0.0, sign = 1.0;
    bool have = false;
    char op = 0;
    usize i = 0;
    while (i < s.size()) {
        const char c = s[i];
        if ((c == '+' || c == '-') && have) {
            sum += sign * term;
            sign = c == '-' ? -1.0 : 1.0;
            have = false;
            op = 0;
            ++i;
            continue;
        }
        if ((c == '*' || c == '/') && have) { op = c; ++i; continue; }
        f64 v = 0.0;
        if (c == 'W' || c == 'H') { v = c == 'W' ? W : H; ++i; }
        else {
            char* end = nullptr;
            v = std::strtod(s.c_str() + i, &end);
            const usize used = static_cast<usize>(end - (s.c_str() + i));
            if (!used) return static_cast<f32>(sum);
            i += used;
        }
        if (op == '*') term *= v;
        else if (op == '/') term = v != 0.0 ? term / v : 0.0;
        else term = v;
        op = 0;
        have = true;
    }
    return static_cast<f32>(sum + (have ? sign * term : 0.0));
}

namespace {

/// `for i a b` … `end`: repete as linhas com {conta em i} resolvida.
std::string unroll(std::string_view src) {
    std::string out;
    std::vector<std::string> body;
    int from = 0, to = -1;
    bool inside = false;
    usize at = 0;
    while (at < src.size()) {
        usize nl = src.find('\n', at);
        if (nl == std::string_view::npos) nl = src.size();
        std::string line(src.substr(at, nl - at));
        at = nl + 1;
        const usize a = line.find_first_not_of(' ');
        const std::string_view bare = a == std::string::npos ? std::string_view() : std::string_view(line).substr(a);
        if (!inside && bare.starts_with("for i ")) {
            inside = std::sscanf(std::string(bare).c_str(), "for i %d %d", &from, &to) == 2 && to - from < 400;
            body.clear();
            continue;
        }
        if (!inside) { out += line; out += '\n'; continue; }
        if (!bare.starts_with("end")) { body.push_back(std::move(line)); continue; }
        inside = false;
        for (int i = from; i <= to; ++i)
            for (const std::string& l : body) {
                for (usize p = 0; p < l.size(); ++p) {
                    const usize close = l[p] == '{' ? l.find('}', p) : std::string::npos;
                    if (close == std::string::npos) { out += l[p]; continue; }
                    // W faz o papel de i na conta.
                    std::string e = l.substr(p + 1, close - p - 1);
                    std::replace(e.begin(), e.end(), 'i', 'W');
                    char b[32];
                    std::snprintf(b, sizeof b, "%g", static_cast<double>(number(e, static_cast<f32>(i), 0.0f)));
                    out += b;
                    p = close;
                }
                out += '\n';
            }
    }
    return out;
}

} // namespace

Library parse_library(std::string_view original) {
    const std::string source = unroll(original);
    const std::string_view src = source;
    Library lib;
    u32 lineNo = 0;
    Model* m = nullptr;
    usize at = 0;
    auto bad = [&](const char* why) {
        if (lib.error.empty()) lib.error = "linha " + std::to_string(lineNo) + ": " + why;
    };
    while (at <= src.size() && lib.error.empty()) {
        const usize nl = src.find('\n', at);
        std::string_view raw = src.substr(at, nl == std::string_view::npos ? std::string_view::npos : nl - at);
        at = nl == std::string_view::npos ? src.size() + 1 : nl + 1;
        ++lineNo;
        while (!raw.empty() && (raw.back() == '\r' || raw.back() == ' ')) raw.remove_suffix(1);
        usize lead = 0;
        while (lead < raw.size() && raw[lead] == ' ') ++lead;
        raw.remove_prefix(lead);
        if (raw.empty() || raw[0] == '#') continue;
        std::vector<Word> w = split(raw);
        const std::string cmd = w[0].text;
        auto arg = [&](usize i) -> std::string { return i < w.size() ? w[i].text : std::string(); };
        auto attrs_from = [&](usize i, auto& out) { for (; i < w.size(); ++i) if (!w[i].key.empty()) out.emplace_back(w[i].key, w[i].text); };

        if (cmd == "cat" || cmd == "str") {
            Names n;
            if (w.size() != 3 || !names_of(w[2].text, n)) { bad("faltam os 8 idiomas"); continue; }
            (cmd == "cat" ? lib.categories : lib.strings).emplace_back(w[1].text, std::move(n));
            continue;
        }
        if (cmd == "model") {
            // model id categoria W H segundos "nome em 8 idiomas" [music] [full] chave=valor…
            if (w.size() < 7) { bad("model incompleto"); continue; }
            Model nm;
            nm.id = arg(1); nm.category = arg(2);
            nm.w = to_f(arg(3)); nm.h = to_f(arg(4)); nm.seconds = to_f(arg(5));
            if (!names_of(arg(6), nm.name)) { bad("nome do modelo sem os 8 idiomas"); continue; }
            for (usize i = 7; i < w.size(); ++i) {
                const Word& x = w[i];
                if (x.key.empty()) {
                    if (x.text == "music") nm.music = true;
                    else if (x.text == "full") nm.full = true;
                    else if (x.text == "notheme") nm.hasTheme = false;
                    else if (x.text == "light") nm.light = true;
                    else bad("palavra desconhecida no model");
                } else if (x.key == "fit") nm.fit = to_f(x.text);
                else if (x.key == "y") nm.y = to_f(x.text);
                else if (x.key == "in") nm.in = x.text;
                else if (x.key == "out") nm.out = x.text;
                else if (x.key == "accent") nm.accent = x.text;
                else if (x.key == "tags") nm.tags = x.text;
                else bad("chave desconhecida no model");
            }
            if (lib.find(nm.id)) { bad("modelo repetido"); continue; }
            lib.models.push_back(std::move(nm));
            m = &lib.models.back();
            continue;
        }
        if (!m) { bad("fora de um model"); continue; }
        if (cmd == "number" || cmd == "lines") {
            // number id "@nome" padrão mín máx · lines id "@nome" "@falas"
            Field f;
            f.type = cmd; f.id = arg(1); f.label = arg(2); f.def = arg(3);
            if (cmd == "number") { f.lo = to_f(arg(4)); f.hi = to_f(arg(5)); }
            m->fields.push_back(std::move(f));
            continue;
        }
        if (cmd == "layer" || cmd == "text" || cmd == "media") {
            Line l;
            l.kind = cmd == "layer" ? LineKind::Shape : cmd == "text" ? LineKind::Text : LineKind::Media;
            l.name = arg(1);
            usize i = 2;
            const usize need = l.kind == LineKind::Shape ? 0 : 4;
            if (w.size() < 2 + need) { bad("faltam as medidas"); continue; }
            for (usize k = 0; k < need; ++k) l.args[k] = arg(i++);
            for (usize k = i; k < w.size(); ++k) {
                if (!w[k].key.empty()) l.attrs.emplace_back(w[k].key, w[k].text);
                else if (w[k].quoted) l.content = w[k].text;
                else bad("palavra solta na linha");
            }
            if (const std::string* f = l.attr("f")) {
                Field x;
                x.id = *f; x.type = l.kind == LineKind::Media ? "media" : "text";
                const std::string* lab = l.attr("label");
                x.label = lab ? *lab : l.name;
                m->fields.push_back(std::move(x));
            }
            m->lines.push_back(std::move(l));
            continue;
        }
        if (m->lines.empty()) { bad("desenho sem camada"); continue; }
        Line& L = m->lines.back();
        if (cmd == "T") {
            // O texto da expressão vai até o fim da linha, sem aspas.
            const usize sp = raw.find(' ');
            if (L.kind != LineKind::Text || sp == std::string_view::npos) { bad("T sem texto"); continue; }
            L.expr = std::string(raw.substr(sp + 1));
            continue;
        }
        if (cmd == "k" || cmd == "K" || cmd == "x" || cmd == "X") {
            const bool layer = cmd == "K" || cmd == "X";
            Anim a;
            a.group = layer ? -1 : static_cast<i32>(L.prims.size()) - 1;
            a.prop = arg(1);
            if (!layer) {
                for (const Prim& p : L.prims) if (p.join) --a.group;
                if (a.group < 0) { bad("animação sem forma"); continue; }
            }
            if (cmd == "x" || cmd == "X") {
                usize sp = raw.find(' ');
                sp = sp == std::string_view::npos ? sp : raw.find(' ', sp + 1);
                if (sp == std::string_view::npos) { bad("expressão vazia"); continue; }
                a.expr = std::string(raw.substr(sp + 1));
            } else {
                for (usize i = 2; i < w.size(); ++i) {
                    if (w[i].key == "e") { a.ease = w[i].text; continue; }
                    const usize c = w[i].text.find(':');
                    if (c == std::string::npos) { bad("keyframe sem tempo"); break; }
                    a.keys.emplace_back(to_f(w[i].text.substr(0, c)), to_f(w[i].text.substr(c + 1)));
                }
                if (a.keys.empty()) { bad("keyframes vazios"); continue; }
            }
            L.anims.push_back(std::move(a));
            continue;
        }
        if (cmd == "A" || cmd == "P" || cmd == "a" || cmd == "p") {
            // A t [dx dy] = aparece no instante, vindo de (dx, dy). P t = cresce
            // com um leve passar do ponto. Minúsculas = a última forma.
            const bool layer = cmd == "A" || cmd == "P";
            i32 g = -1;
            if (!layer) {
                g = static_cast<i32>(L.prims.size()) - 1;
                for (const Prim& p : L.prims) if (p.join) --g;
                if (g < 0) { bad("entrada sem forma"); continue; }
            }
            const f32 t = to_f(arg(1));
            auto add = [&](const char* prop, f32 from, f32 to, f32 d, const char* e) {
                Anim a;
                a.group = g; a.prop = prop; a.ease = e;
                if (t > 0.0f) a.keys.emplace_back(0.0f, from);
                a.keys.emplace_back(t, from);
                a.keys.emplace_back(t + d, to);
                L.anims.push_back(std::move(a));
            };
            if (cmd == "A" || cmd == "a") {
                add("op", 0.0f, 100.0f, 0.35f, "out");
                const f32 dx = to_f(arg(2)), dy = to_f(arg(3));
                if (dx != 0.0f) add("px", dx, 0.0f, 0.6f, "out");
                if (dy != 0.0f) add("py", dy, 0.0f, 0.6f, "out");
            } else {
                add("op", 0.0f, 100.0f, 0.14f, "out");
                add("sc", 40.0f, 100.0f, 0.5f, "back");
            }
            continue;
        }
        Prim p;
        p.join = cmd[0] == '+';
        p.kind = p.join ? cmd.substr(1) : cmd;
        usize need = 0;
        if (p.kind == "rect") need = 5;
        else if (p.kind == "oval" || p.kind == "line") need = 4;
        else if (p.kind == "poly") need = 4;
        else if (p.kind == "star") need = 5;
        else if (p.kind == "path") need = 3;
        else { bad("comando desconhecido"); continue; }
        if (w.size() < 1 + need || (p.join && L.prims.empty())) { bad("forma incompleta"); continue; }
        for (usize i = 0; i < need; ++i) p.args[i] = arg(1 + i);
        for (usize i = 1 + need; i < w.size(); ++i) if (w[i].quoted && w[i].key.empty()) p.data = w[i].text;
        attrs_from(1 + need, p.attrs);
        if (p.kind == "path" && p.data.empty()) { bad("path sem desenho"); continue; }
        L.prims.push_back(std::move(p));
    }
    return lib;
}

namespace {
Library& shared_library() {
    static Library lib = parse_library(embedded_source());
    return lib;
}
}

const Library& library() { return shared_library(); }

void replace_library_for_tests(std::string_view source) { shared_library() = parse_library(source); }

std::string count_text(const std::string& text, f64 p) {
    // O primeiro número do texto: dígitos com separadores de milhar e decimal.
    usize a = 0;
    while (a < text.size() && !(text[a] >= '0' && text[a] <= '9')) ++a;
    if (a == text.size()) return text;
    usize b = a;
    auto digit = [&](usize i) { return i < text.size() && text[i] >= '0' && text[i] <= '9'; };
    while (digit(b) || ((b < text.size() && (text[b] == '.' || text[b] == ',')) && digit(b + 1))) ++b;
    const std::string num = text.substr(a, b - a);
    // Decimal = o último separador, quando sobra um número de casas que não é 3
    // ou quando ele é diferente dos outros.
    const usize last = num.find_last_of(".,");
    usize decimals = 0;
    char dec = 0;
    if (last != std::string::npos) {
        const usize tail = num.size() - last - 1;
        bool other = false;
        for (usize i = 0; i < last; ++i) other |= (num[i] == '.' || num[i] == ',') && num[i] != num[last];
        if (tail != 3 || other) { decimals = tail; dec = num[last]; }
    }
    char group = 0;
    for (usize i = 0; i < num.size(); ++i) if ((num[i] == '.' || num[i] == ',') && !(dec && i == last)) group = num[i];
    f64 target = 0.0;
    for (char c : num) if (c >= '0' && c <= '9') target = target * 10.0 + (c - '0');
    const f64 now = std::floor(target * std::clamp(p, 0.0, 1.0) + 0.5);
    char digits[40];
    std::snprintf(digits, sizeof digits, "%0*.0f", static_cast<int>(decimals + 1), now);
    std::string whole(digits), frac;
    if (decimals) { frac = whole.substr(whole.size() - decimals); whole.resize(whole.size() - decimals); }
    if (group) for (i64 i = static_cast<i64>(whole.size()) - 3; i > 0; i -= 3) whole.insert(static_cast<usize>(i), 1, group);
    return text.substr(0, a) + whole + (decimals ? std::string(1, dec) + frac : std::string()) + text.substr(b);
}

i32 line_at(const std::string& lines, f64 seconds, f64 perLine, f64* phase, std::vector<std::string>* out) {
    std::vector<std::pair<f64, std::string>> v;
    bool timed = true;
    usize at = 0;
    while (at <= lines.size()) {
        usize nl = lines.find('\n', at);
        if (nl == std::string::npos) nl = lines.size();
        std::string s = lines.substr(at, nl - at);
        at = nl + 1;
        while (!s.empty() && (s.back() == '\r' || s.back() == ' ')) s.pop_back();
        if (s.empty()) continue;
        f64 t = -1.0;
        int mm = 0;
        f64 ss = 0.0;
        int used = 0;
        if (s[0] == '[' && std::sscanf(s.c_str(), "[%d:%lf]%n", &mm, &ss, &used) == 2 && used > 0) {
            t = mm * 60.0 + ss;
            usize b = static_cast<usize>(used);
            while (b < s.size() && s[b] == ' ') ++b;
            s.erase(0, b);
        } else timed = false;
        v.emplace_back(t, std::move(s));
    }
    if (out) { out->clear(); for (auto& x : v) out->push_back(x.second); }
    if (phase) *phase = 1.0;
    if (v.empty()) return -1;
    const f64 step = std::max(0.2, perLine);
    if (!timed) for (usize i = 0; i < v.size(); ++i) v[i].first = static_cast<f64>(i) * step;
    i32 now = -1;
    for (usize i = 0; i < v.size(); ++i) if (v[i].first <= seconds + 1e-6) now = static_cast<i32>(i);
    if (now >= 0 && phase) *phase = std::clamp((seconds - v[static_cast<usize>(now)].first) / 0.45, 0.0, 1.0);
    return now;
}

std::string clock_text(f64 seconds) {
    const i64 s = std::isfinite(seconds) && seconds > 0.0 ? static_cast<i64>(std::floor(seconds + 1e-6)) : 0;
    char b[32];
    if (s >= 3600) std::snprintf(b, sizeof b, "%lld:%02lld:%02lld", static_cast<long long>(s / 3600), static_cast<long long>(s / 60 % 60), static_cast<long long>(s % 60));
    else std::snprintf(b, sizeof b, "%lld:%02lld", static_cast<long long>(s / 60), static_cast<long long>(s % 60));
    return b;
}

f32 demo_level(f64 t, i32 band, i32 bands) noexcept {
    // Um compasso de 112 bpm: bumbo no tempo, caixa no contratempo, prato em colcheias.
    const f64 beat = t * 112.0 / 60.0;
    auto hit = [](f64 x, f64 decay) { const f64 f = x - std::floor(x); return std::exp(-f * decay); };
    const f64 kick = hit(beat, 4.2), snare = hit((beat - 1.0) * 0.5, 7.0), hat = hit(beat * 2.0, 5.0);
    if (band < 0) return static_cast<f32>(std::clamp(0.28 + 0.5 * kick + 0.22 * snare, 0.0, 1.0));
    const f64 k = bands > 1 ? static_cast<f64>(band) / (bands - 1) : 0.0;
    const f64 wob = 0.5 + 0.5 * std::sin(beat * 1.9 + band * 1.7) * std::cos(beat * 0.63 + band * 2.9);
    const f64 v = 0.16 + (1.0 - k) * 0.66 * kick + 0.5 * std::exp(-16.0 * (k - 0.45) * (k - 0.45)) * snare + k * 0.34 * hat + 0.3 * wob * (1.0 - 0.45 * k);
    return static_cast<f32>(std::clamp(v, 0.05, 1.0));
}

// -----------------------------------------------------------------------------
// Título e artista do arquivo
// -----------------------------------------------------------------------------
namespace {

void put_utf8(std::string& o, u32 c) {
    if (c < 0x80) o += static_cast<char>(c);
    else if (c < 0x800) { o += static_cast<char>(0xC0 | c >> 6); o += static_cast<char>(0x80 | (c & 63)); }
    else if (c < 0x10000) { o += static_cast<char>(0xE0 | c >> 12); o += static_cast<char>(0x80 | (c >> 6 & 63)); o += static_cast<char>(0x80 | (c & 63)); }
    else { o += static_cast<char>(0xF0 | c >> 18); o += static_cast<char>(0x80 | (c >> 12 & 63)); o += static_cast<char>(0x80 | (c >> 6 & 63)); o += static_cast<char>(0x80 | (c & 63)); }
}

std::string clean(std::string s) {
    if (const usize z = s.find('\0'); z != std::string::npos) s.resize(z);
    while (!s.empty() && static_cast<unsigned char>(s.back()) <= ' ') s.pop_back();
    usize a = 0;
    while (a < s.size() && static_cast<unsigned char>(s[a]) <= ' ') ++a;
    s.erase(0, a);
    return s.size() > 300 ? std::string() : s;
}

std::string latin(const u8* p, usize n) {
    std::string o;
    for (usize i = 0; i < n && p[i]; ++i) put_utf8(o, p[i]);
    return clean(o);
}

/// Texto de um quadro ID3v2: 1 byte de codificação e o conteúdo.
std::string id3_text(const u8* p, usize n) {
    if (n < 2) return {};
    const u8 enc = p[0];
    ++p; --n;
    if (enc == 0) return latin(p, n);
    if (enc == 3) return clean(std::string(reinterpret_cast<const char*>(p), n));
    bool big = enc == 2;
    if (n >= 2 && p[0] == 0xFF && p[1] == 0xFE) { big = false; p += 2; n -= 2; }
    else if (n >= 2 && p[0] == 0xFE && p[1] == 0xFF) { big = true; p += 2; n -= 2; }
    std::string o;
    for (usize i = 0; i + 1 < n; i += 2) {
        u32 c = big ? static_cast<u32>(p[i]) << 8 | p[i + 1] : static_cast<u32>(p[i + 1]) << 8 | p[i];
        if (!c) break;
        if (c >= 0xD800 && c < 0xDC00 && i + 3 < n) {
            const u32 d = big ? static_cast<u32>(p[i + 2]) << 8 | p[i + 3] : static_cast<u32>(p[i + 3]) << 8 | p[i + 2];
            if (d >= 0xDC00 && d < 0xE000) { c = 0x10000 + ((c - 0xD800) << 10) + (d - 0xDC00); i += 2; }
        }
        put_utf8(o, c);
    }
    return clean(o);
}

u32 be32(const u8* p) { return static_cast<u32>(p[0]) << 24 | static_cast<u32>(p[1]) << 16 | static_cast<u32>(p[2]) << 8 | p[3]; }
u32 le32(const u8* p) { return static_cast<u32>(p[3]) << 24 | static_cast<u32>(p[2]) << 16 | static_cast<u32>(p[1]) << 8 | p[0]; }

void read_id3v2(const std::vector<u8>& d, AudioTags& out) {
    const u8 ver = d[3];
    const usize size = (static_cast<usize>(d[6] & 127) << 21 | static_cast<usize>(d[7] & 127) << 14 | static_cast<usize>(d[8] & 127) << 7 | (d[9] & 127)) + 10;
    const usize end = std::min(size, d.size());
    usize at = 10;
    if (ver >= 3 && (d[5] & 0x40) && end >= 14) at += ver == 4 ? be32(&d[10]) : be32(&d[10]) + 4;
    const usize head = ver == 2 ? 6 : 10;
    while (at + head <= end && d[at]) {
        usize n = 0;
        if (ver == 2) n = static_cast<usize>(d[at + 3]) << 16 | static_cast<usize>(d[at + 4]) << 8 | d[at + 5];
        else if (ver == 4) n = static_cast<usize>(d[at + 4] & 127) << 21 | static_cast<usize>(d[at + 5] & 127) << 14 | static_cast<usize>(d[at + 6] & 127) << 7 | (d[at + 7] & 127);
        else n = be32(&d[at + 4]);
        const std::string_view id(reinterpret_cast<const char*>(&d[at]), ver == 2 ? 3 : 4);
        at += head;
        if (n > end - std::min(end, at)) break;
        if (id == "TIT2" || id == "TT2") out.title = id3_text(&d[at], n);
        else if (id == "TPE1" || id == "TP1") out.artist = id3_text(&d[at], n);
        at += n;
    }
}

/// Comentários Vorbis (FLAC e Ogg): "TITLE=…" com tamanhos em little-endian.
void read_vorbis(const u8* p, usize n, AudioTags& out) {
    if (n < 8) return;
    usize at = 4 + static_cast<usize>(le32(p));
    if (at + 4 > n) return;
    const u32 count = le32(p + at);
    at += 4;
    for (u32 i = 0; i < count && at + 4 <= n; ++i) {
        const usize len = le32(p + at);
        at += 4;
        if (len > n - at) return;
        std::string s(reinterpret_cast<const char*>(p + at), len);
        at += len;
        const usize eq = s.find('=');
        if (eq == std::string::npos) continue;
        std::string key = s.substr(0, eq);
        for (char& c : key) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        if (key == "TITLE") out.title = clean(s.substr(eq + 1));
        else if (key == "ARTIST") out.artist = clean(s.substr(eq + 1));
    }
}

bool read_at(std::FILE* f, i64 at, void* out, usize n) {
#if defined(_WIN32)
    return _fseeki64(f, at, SEEK_SET) == 0 && std::fread(out, 1, n, f) == n;
#else
    return fseeko(f, at, SEEK_SET) == 0 && std::fread(out, 1, n, f) == n;
#endif
}

/// Caixa MP4 `want` dentro de [from, to): posição do conteúdo e fim.
bool mp4_box(std::FILE* f, i64 from, i64 to, const char* want, i64& body, i64& end) {
    u8 h[16];
    for (u32 guard = 0; from + 8 <= to && guard < 4096; ++guard) {
        if (!read_at(f, from, h, 8)) return false;
        i64 size = be32(h), head = 8;
        if (size == 1) {
            if (!read_at(f, from + 8, h + 8, 8)) return false;
            size = static_cast<i64>(static_cast<u64>(be32(h + 8)) << 32 | be32(h + 12));
            head = 16;
        } else if (size == 0) size = to - from;
        if (size < head || from + size > to) return false;
        if (std::equal(want, want + 4, reinterpret_cast<const char*>(h) + 4)) { body = from + head; end = from + size; return true; }
        from += size;
    }
    return false;
}

} // namespace

bool read_audio_tags(const std::string& path, AudioTags& out) {
    out = {};
    std::error_code ec;
    const auto p = std::filesystem::u8path(path);
    const auto bytes = std::filesystem::file_size(p, ec);
    if (ec || bytes < 16) return false;
#if defined(_WIN32)
    std::FILE* f = _wfopen(p.c_str(), L"rb");
#else
    std::FILE* f = std::fopen(path.c_str(), "rb");
#endif
    if (!f) return false;
    const i64 size = static_cast<i64>(bytes);
    std::vector<u8> head(static_cast<usize>(std::min<i64>(size, 256 * 1024)));
    if (read_at(f, 0, head.data(), head.size())) {
        if (head[0] == 'I' && head[1] == 'D' && head[2] == '3') read_id3v2(head, out);
        else if (std::equal(head.begin(), head.begin() + 4, "fLaC")) {
            for (usize at = 4; at + 4 <= head.size();) {
                const u8 type = head[at] & 127;
                const usize n = static_cast<usize>(head[at + 1]) << 16 | static_cast<usize>(head[at + 2]) << 8 | head[at + 3];
                const bool last = head[at] & 128;
                at += 4;
                if (type == 4) { read_vorbis(&head[at], std::min(n, head.size() - at), out); break; }
                if (last || n > head.size() - at) break;
                at += n;
            }
        } else if (std::equal(head.begin(), head.begin() + 4, "OggS")) {
            static constexpr char kTag[] = "\x03vorbis", kOpus[] = "OpusTags";
            auto it = std::search(head.begin(), head.end(), kTag, kTag + 7);
            usize skip = 7;
            if (it == head.end()) { it = std::search(head.begin(), head.end(), kOpus, kOpus + 8); skip = 8; }
            if (it != head.end()) {
                const usize at = static_cast<usize>(it - head.begin()) + skip;
                if (at < head.size()) read_vorbis(&head[at], head.size() - at, out);
            }
        } else if (std::equal(head.begin() + 4, head.begin() + 8, "ftyp")) {
            i64 b = 0, e = 0;
            if (mp4_box(f, 0, size, "moov", b, e) && mp4_box(f, b, e, "udta", b, e) && mp4_box(f, b, e, "meta", b, e)
                && mp4_box(f, b + 4, e, "ilst", b, e)) {
                for (const auto& [name, field] : {std::pair{"\xA9nam", &out.title}, std::pair{"\xA9" "ART", &out.artist}}) {
                    i64 ib = 0, ie = 0, db = 0, de = 0;
                    if (!mp4_box(f, b, e, name, ib, ie) || !mp4_box(f, ib, ie, "data", db, de) || de - db <= 8 || de - db > 4096) continue;
                    std::string s(static_cast<usize>(de - db - 8), '\0');
                    if (read_at(f, db + 8, s.data(), s.size())) *field = clean(s);
                }
            }
        }
        if (out.title.empty() && size > 128) {
            u8 v1[128];
            if (read_at(f, size - 128, v1, 128) && v1[0] == 'T' && v1[1] == 'A' && v1[2] == 'G') {
                out.title = latin(v1 + 3, 30);
                if (out.artist.empty()) out.artist = latin(v1 + 33, 30);
            }
        }
    }
    std::fclose(f);
    return !out.title.empty() || !out.artist.empty();
}

} // namespace aurea::mockup
