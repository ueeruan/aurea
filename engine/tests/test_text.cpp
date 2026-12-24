// =============================================================================
//  Motor de texto (Fase 7A): shaping com HarfBuzz — kerning, ligaduras, árabe
//  contextual, RTL, texto misto e fontes de reserva.
// =============================================================================
#include "TestFramework.hpp"

#include "aurea/text/Text.hpp"
#include "aurea/text/TextAnimator.hpp"
#include "aurea/Engine.hpp"
#include "aurea/text/TextTransform.hpp"
#include "aurea/timeline/Layer.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <limits>

using namespace aurea;

namespace {
std::shared_ptr<const text::Font> font_at(const char* path) { return text::Font::load(path); }

std::vector<text::ShapedGlyph> shape(const text::Font& f, const std::string& s, f32 size = 100.0f, f32 tracking = 0.0f) {
    TextData t;
    t.content = s;
    t.size = size;
    t.tracking = tracking;
    std::vector<text::ShapedGlyph> g;
    text::shaped_glyphs(f, t, g);
    return g;
}
} // namespace

static void universal_content(const aurea::Layer& source, f64 time, f64 fps, aurea::TextData& out) {
    aurea::Layer l = source;
    aurea::text::migrate_text_effects(l);
    l.text.content = out.content;
    aurea::text::apply_text_content(l.text, l.tracks, time, fps, out);
}

AUREA_TEST(Text, ArabicIsShapedContextuallyAndRightToLeft) {
    auto f = font_at("C:/Windows/Fonts/arial.ttf");
    if (!f) return;
    // لا (lam + alef) vira UMA ligadura.
    const auto la = shape(*f, "\xD9\x84\xD8\xA7");
    // س sozinho x س no começo de سلام: formas diferentes (isolada x inicial).
    const auto seen = shape(*f, "\xD8\xB3");
    const auto salam = shape(*f, "\xD8\xB3\xD9\x84\xD8\xA7\xD9\x85");
    // RTL: o glifo mais à esquerda é o do ÚLTIMO caractere (م).
    u32 leftmostCluster = 99;
    f32 minX = 1e9f;
    for (const auto& g : salam) if (g.x < minX) { minX = g.x; leftmostCluster = g.cluster; }
    u32 seenGlyphInWord = 0;
    for (const auto& g : salam) if (g.cluster == 0) seenGlyphInWord = g.glyph;
    std::printf("    arabe: la = %zu glifo(s); seen isolado %u x inicial %u; mais a esquerda = caractere %u de 4\n", la.size(),
                seen.empty() ? 0u : seen[0].glyph, seenGlyphInWord, leftmostCluster);
    AUREA_CHECK(la.size() == 1);
    AUREA_CHECK(!seen.empty() && seen[0].glyph != seenGlyphInWord);
    AUREA_CHECK(leftmostCluster == 3);
}

AUREA_TEST(Text, LigaturesKerningAndMixedDirection) {
    auto calibri = font_at("C:/Windows/Fonts/calibri.ttf");
    auto arial = font_at("C:/Windows/Fonts/arial.ttf");
    if (!calibri || !arial) return;
    // "fi": ligadura (1 glifo) na Calibri.
    const auto fi = shape(*calibri, "fi");
    // "AV": kerning aproxima o V (o avanço do A diminui).
    const auto av = shape(*arial, "AV");
    const auto a = shape(*arial, "A");
    const auto aa = shape(*arial, "AA");
    const f32 kernedAdvance = av.size() == 2 ? av[1].x : 0.0f;
    const f32 plainAdvance = aa.size() == 2 ? aa[1].x : 0.0f;
    // Misto: "abc " + hebraico "שלום" + " 123": parágrafo LTR, hebraico invertido.
    const auto mix = shape(*arial, "abc \xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D 123");
    // UAX #9 (o mesmo do EditText/UITextView onde a pessoa digitou): o número
    // depois do hebraico se prende ao trecho RTL (W7 não vale: o forte anterior
    // é R; N1: o espaço entre R e número vira R). Na tela, da esquerda para a
    // direita: a b c ␠ 1 2 3 ␠ ם ו ל ש → clusters 0 1 2 3 9 10 11 8 7 6 5 4.
    std::vector<u32> order;
    for (const auto& g : mix) order.push_back(g.cluster);
    std::string ord;
    for (u32 c : order) ord += std::to_string(c) + " ";
    std::printf("    fi = %zu glifo(s); AV avanco %.1f x AA %.1f; misto: %s\n", fi.size(), kernedAdvance, plainAdvance, ord.c_str());
    AUREA_CHECK(fi.size() == 1);
    AUREA_CHECK(kernedAdvance > 0 && kernedAdvance < plainAdvance - 1.0f);
    const std::vector<u32> want{0, 1, 2, 3, 9, 10, 11, 8, 7, 6, 5, 4};
    AUREA_CHECK(order == want);
    (void)a;
}

AUREA_TEST(Text, MissingGlyphsFallBackToAnotherFont) {
    // Fonte só latina + texto árabe: o árabe vem de uma fonte de reserva do
    // sistema (nada de caixinhas .notdef = glifo 0).
    auto latin = font_at("C:/Windows/Fonts/consola.ttf");
    if (!latin) return;
    const auto g = shape(*latin, "ok \xD8\xB3\xD9\x84\xD8\xA7\xD9\x85");
    u32 fallback = 0, notdef = 0;
    for (const auto& x : g) { fallback += x.fallback ? 1u : 0u; notdef += x.glyph == 0 ? 1u : 0u; }
    std::printf("    reserva: %zu glifos, %u de outra fonte, %u vazios (.notdef)\n", g.size(), fallback, notdef);
    AUREA_CHECK(fallback >= 3);
    AUREA_CHECK(notdef == 0);
}

// -----------------------------------------------------------------------------
// Árabe com a fonte EMBARCADA (Noto Naskh Arabic, OFL — engine/assets/fonts):
// não depende das fontes do Windows, então roda igual em qualquer máquina.
// -----------------------------------------------------------------------------
namespace {
std::string repo_font(const char* name) {
#ifdef AUREA_TEST_FONTS_DIR
    return (std::filesystem::path(AUREA_TEST_FONTS_DIR) / name).string();
#else
    return (std::filesystem::path(__FILE__).parent_path().parent_path() / "assets/fonts" / name).string();
#endif
}
std::filesystem::path bundled_roboto() {
#ifdef AUREA_TEST_FONTS_DIR
    return std::filesystem::path(AUREA_TEST_FONTS_DIR) / "Roboto-Regular.ttf";
#else
    return std::filesystem::path(__FILE__).parent_path().parent_path() / "platform/ios/app/Fonts/Roboto-Regular.ttf";
#endif
}
std::vector<u32> clusters_left_to_right(const std::vector<text::ShapedGlyph>& g) {
    std::vector<text::ShapedGlyph> v = g;
    std::stable_sort(v.begin(), v.end(), [](const text::ShapedGlyph& a, const text::ShapedGlyph& b) { return a.x < b.x; });
    std::vector<u32> out;
    for (const auto& x : v) if (out.empty() || out.back() != x.cluster) out.push_back(x.cluster);
    return out;
}
std::string join(const std::vector<u32>& v) {
    std::string s;
    for (u32 c : v) s += std::to_string(c) + " ";
    return s;
}
} // namespace

// "مرحبا" na Noto Naskh embarcada: letras ligadas (glifo diferente do da letra
// isolada), da direita para a esquerda, sem .notdef nem reserva.
AUREA_TEST(Text, BundledArabicFontJoinsLettersRightToLeft) {
    auto naskh = font_at(repo_font("NotoNaskhArabic-Regular.ttf").c_str());
    AUREA_CHECK_MSG(naskh != nullptr, "engine/assets/fonts/NotoNaskhArabic-Regular.ttf nao abriu");
    if (!naskh) return;
    const std::string word = "\xD9\x85\xD8\xB1\xD8\xAD\xD8\xA8\xD8\xA7";   // مرحبا
    const char* letters[] = {"\xD9\x85", "\xD8\xB1", "\xD8\xAD", "\xD8\xA8", "\xD8\xA7"};
    const auto g = shape(*naskh, word);
    u32 differ = 0, notdef = 0, fallback = 0;
    for (u32 i = 0; i < 5; ++i) {
        const auto alone = shape(*naskh, letters[i]);
        u32 inWord = 0;
        for (const auto& x : g) if (x.cluster == i) inWord = x.glyph;
        differ += (!alone.empty() && inWord != 0 && alone[0].glyph != inWord) ? 1u : 0u;
    }
    for (const auto& x : g) { notdef += x.glyph == 0 ? 1u : 0u; fallback += x.fallback ? 1u : 0u; }
    const std::vector<u32> order = clusters_left_to_right(g);
    std::printf("    naskh: %zu glifos, %u de 5 em forma de juncao, esquerda->direita: %s\n", g.size(), differ, join(order).c_str());
    AUREA_CHECK_MSG(differ >= 4, "letras arabes sairam na forma isolada (sem shaping contextual)");
    AUREA_CHECK(notdef == 0);
    AUREA_CHECK(fallback == 0);
    AUREA_CHECK(order == (std::vector<u32>{4, 3, 2, 1, 0}));
}

// Linha mista com a ordem do UAX #9: parágrafo RTL (começa em árabe) com
// "Aurea 2026" — W7 cola o número no latim, o trecho LTR inteiro fica à
// esquerda do árabe; parágrafo LTR com árabe no meio; timecode intacto (W4).
// O latim vem do Roboto e o árabe da reserva embarcada (achada ao lado da
// fonte padrão, como no app).
AUREA_TEST(Text, MixedArabicAndLatinFollowBidiOrder) {
    const std::string robotoPath = repo_font("Roboto-Regular.ttf");
    auto roboto = font_at(robotoPath.c_str());
    AUREA_CHECK(roboto != nullptr);
    if (!roboto) return;
    text::set_default_font_path(robotoPath);
    const std::string marhaba = "\xD9\x85\xD8\xB1\xD8\xAD\xD8\xA8\xD8\xA7";
    // 0-4 árabe, 5 espaço, 6-10 Aurea, 11 espaço, 12-15 2026.
    const auto rtl = shape(*roboto, marhaba + " Aurea 2026");
    // 0-4 Aurea, 5 espaço, 6-10 árabe, 11 espaço, 12-15 2026.
    const auto ltr = shape(*roboto, "Aurea " + marhaba + " 2026");
    // 0-4 "الوقت" (ا ل و ق ت), 5 espaço, 6-13 "00:01:02".
    const auto tc = shape(*roboto, "\xD8\xA7\xD9\x84\xD9\x88\xD9\x82\xD8\xAA 00:01:02");
    u32 notdef = 0, fallback = 0;
    for (const auto& x : rtl) { notdef += x.glyph == 0 ? 1u : 0u; fallback += x.fallback ? 1u : 0u; }
    const auto o1 = clusters_left_to_right(rtl), o2 = clusters_left_to_right(ltr), o3 = clusters_left_to_right(tc);
    std::printf("    RTL: %s\n    LTR: %s\n    timecode: %s\n    .notdef %u, reserva %u\n", join(o1).c_str(), join(o2).c_str(),
                join(o3).c_str(), notdef, fallback);
    AUREA_CHECK(notdef == 0);
    AUREA_CHECK(fallback == 5);   // as 5 letras árabes vêm da Noto Naskh
    AUREA_CHECK(o1 == (std::vector<u32>{6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 5, 4, 3, 2, 1, 0}));
    AUREA_CHECK(o2 == (std::vector<u32>{0, 1, 2, 3, 4, 5, 12, 13, 14, 15, 11, 10, 9, 8, 7, 6}));
    AUREA_CHECK(o3 == (std::vector<u32>{6, 7, 8, 9, 10, 11, 12, 13, 5, 4, 3, 2, 1, 0}));
    text::set_default_font_path("");   // devolve a busca da fonte padrão aos outros testes
}

// Uma camada de texto em árabe rasteriza (pixels de verdade, não caixinhas
// vazias) e a tinta cobre a largura da frase.
AUREA_TEST(Text, ArabicTextLayerRendersPixels) {
    auto naskh = font_at(repo_font("NotoNaskhArabic-Regular.ttf").c_str());
    AUREA_CHECK(naskh != nullptr);
    if (!naskh) return;
    TextData t;
    t.content = "\xD9\x85\xD8\xB1\xD8\xAD\xD8\xA8\xD8\xA7 \xD8\xA8\xD8\xA7\xD9\x84\xD8\xB9\xD8\xA7\xD9\x84\xD9\x85";   // مرحبا بالعالم
    t.size = 64.0f;
    t.color = Vec4{1, 1, 1, 1};
    text::TextRaster r;
    const bool ok = text::rasterize(*naskh, t, 1.0f, r);
    u64 lit = 0;
    u32 minX = r.width, maxX = 0;
    for (u32 y = 0; y < r.height; ++y)
        for (u32 x = 0; x < r.width; ++x)
            if (r.rgba[(static_cast<usize>(y) * r.width + x) * 4 + 3] > 128) { ++lit; minX = std::min(minX, x); maxX = std::max(maxX, x); }
    std::printf("    raster arabe: ok=%d %ux%u, %llu px acesos, tinta de x=%u a %u\n", ok ? 1 : 0, r.width, r.height,
                static_cast<unsigned long long>(lit), minX, maxX);
    AUREA_CHECK(ok);
    AUREA_CHECK(r.width > 100 && r.height > 30);
    AUREA_CHECK(lit > 400);
    AUREA_CHECK(maxX > minX && maxX - minX > r.width / 2);
}

// -----------------------------------------------------------------------------
// Gerenciador de fontes
// -----------------------------------------------------------------------------
#include "aurea/text/FontManager.hpp"
#include "aurea/Engine.hpp"

#include <chrono>
#include <filesystem>

AUREA_TEST(Text, FontManagerReadsFamiliesWeightsAndResolvesTextFonts) {
    text::FontEntry reg, bold, ital;
    if (!text::read_font_info("C:/Windows/Fonts/arial.ttf", reg)) return;
    AUREA_CHECK(text::read_font_info("C:/Windows/Fonts/arialbd.ttf", bold));
    AUREA_CHECK(text::read_font_info("C:/Windows/Fonts/ariali.ttf", ital));
    const auto t0 = std::chrono::steady_clock::now();
    const std::vector<text::FontEntry> all = text::FontManager::instance().list();
    const f64 ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
    u32 arial = 0;
    for (const auto& e : all) arial += e.family == "Arial" ? 1u : 0u;
    // Camada pedindo Arial 700: resolve para o arquivo bold; família inexistente = padrão.
    TextData t;
    t.fontFamily = "Arial";
    t.fontWeight = 700;
    auto fb = text::FontManager::instance().font_for(t);
    t.fontWeight = 400;
    auto fr = text::FontManager::instance().font_for(t);
    t.fontFamily = "Familia Que Nao Existe";
    auto fd = text::FontManager::instance().font_for(t);
    TextData w;
    w.content = "Aurea";
    w.size = 100;
    const f32 wb = fb ? text::measure(*fb, w).width : 0, wr = fr ? text::measure(*fr, w).width : 0;
    std::printf("    fontes: %zu no sistema (varredura %.0f ms), Arial %u estilos; '%s' %u / '%s' %u / '%s' italico %d; "
                "Aurea regular %.0f px x bold %.0f px; inexistente = padrao %d\n",
                all.size(), ms, arial, reg.style.c_str(), reg.weight, bold.style.c_str(), bold.weight, ital.style.c_str(), ital.italic ? 1 : 0,
                wr, wb, fd == text::default_font() ? 1 : 0);
    AUREA_CHECK(reg.family == "Arial" && reg.weight == 400 && !reg.italic);
    AUREA_CHECK(bold.weight == 700 && ital.italic);
    AUREA_CHECK(arial >= 4);
    AUREA_CHECK(fb && fr && fb != fr && wb > wr);
    AUREA_CHECK(fd == text::default_font());
}

AUREA_TEST(Text, ImportedFontIsUsedSavedAndReopened) {
    const std::string src = "C:/Windows/Fonts/consola.ttf";
    if (!std::filesystem::exists(src)) return;
    const std::string dir = std::string(std::getenv("TEMP") ? std::getenv("TEMP") : ".") + "/aurea_fontes";
    std::filesystem::create_directories(dir);
    const std::string copy = dir + "/minha_fonte.ttf";
    std::filesystem::copy_file(src, copy, std::filesystem::copy_options::overwrite_existing);
    Engine e;
    EngineConfig ec;
    ec.workerCount = 2;
    ec.disableAutosave = true;
    ec.documentsDirectory = dir;
    AUREA_CHECK(e.initialize(ec).ok());
    AUREA_CHECK(e.new_project(640, 360, 30.0, "fontes").ok());
    auto imp = e.import_font(copy.c_str());
    AUREA_CHECK(imp.ok());
    auto layer = e.add_text("iiii");
    AUREA_CHECK(layer.ok());
    if (!imp.ok() || !layer.ok()) { e.shutdown(); return; }
    AUREA_CHECK(e.set_text_font(*layer, imp->family, imp->weight, imp->italic, copy));
    auto measureLayer = [&] {
        const Composition* c = e.project()->timeline().composition(e.project()->timeline().current());
        const Layer* l = c->layer(LayerId::unpack(*layer));
        auto f = text::FontManager::instance().font_for(l->text);
        return f ? text::measure(*f, l->text).width : 0.0f;
    };
    const f32 mono = measureLayer();   // monoespaçada: "iiii" larga
    const std::string path = dir + "/p.aurea";
    AUREA_CHECK(e.save_project(path.c_str()).ok());
    AUREA_CHECK(e.load_project(path.c_str()).ok());
    const Composition* c = e.project()->timeline().composition(e.project()->timeline().current());
    const Layer* l = c->layer(LayerId::unpack(*layer));
    const bool stored = l && l->text.fontPath.rfind("docs:", 0) == 0 && l->text.fontFamily == imp->family;
    const f32 reopened = measureLayer();
    bool listed = false;
    for (const auto& f : e.list_fonts()) listed |= f.imported && f.path == copy;
    TextData def;
    def.content = "iiii";
    def.size = l ? l->text.size : 72;
    const f32 proportional = text::measure(*text::default_font(), def).width;
    std::printf("    fonte importada '%s': iiii %.0f px (padrao %.0f); guardada %s; reaberta %.0f px; no seletor %d\n", imp->family.c_str(), mono,
                proportional, l ? l->text.fontPath.c_str() : "?", reopened, listed ? 1 : 0);
    AUREA_CHECK(mono > proportional * 1.5f);
    AUREA_CHECK(stored);
    AUREA_CHECK(std::fabs(reopened - mono) < 0.5f);
    AUREA_CHECK(listed);
    e.shutdown();
    std::error_code ec2;
    std::filesystem::remove_all(dir, ec2);
}

AUREA_TEST(Text, ParagraphBoxesWrapClipAndShrink) {
    auto f = text::default_font();
    if (!f) return;
    TextData t;
    t.content = "Um texto longo o bastante para quebrar em varias linhas dentro da caixa";
    t.size = 40;
    text::TextLayout point, para, fixed, shrink;
    AUREA_CHECK(text::layout_quads(*f, t, 2, point));
    t.boxMode = 1;
    t.box.w = 300;
    AUREA_CHECK(text::layout_quads(*f, t, 2, para));
    t.boxMode = 2;
    t.box.h = 100;
    AUREA_CHECK(text::layout_quads(*f, t, 2, fixed));
    t.boxMode = 3;
    AUREA_CHECK(text::layout_quads(*f, t, 2, shrink));
    f32 maxRight = 0, shrinkBottom = 0;
    for (const auto& q : para.quads) maxRight = std::max(maxRight, q.penX + q.advance);   // o quad tem a margem do SDF
    for (const auto& q : shrink.quads) shrinkBottom = std::max(shrinkBottom, q.baseline);
    std::printf("    caixas: ponto 1 linha %.0f px; paragrafo 300 px -> %u linhas, altura %.0f, direita max %.0f; fixa 100 px %zu de %zu glifos; "
                "encolher: %zu glifos, ultima linha de base %.0f (caixa 100)\n",
                point.contentWidth, para.lines, para.contentHeight, maxRight, fixed.quads.size(), para.quads.size(), shrink.quads.size(),
                shrinkBottom - 2);
    AUREA_CHECK(point.lines == 1 && point.contentWidth > 600);
    AUREA_CHECK(para.lines >= 4 && para.contentWidth == 300 && maxRight <= 2 + 300 + 0.5f);
    AUREA_CHECK(fixed.contentHeight == 100 && fixed.quads.size() < para.quads.size());
    AUREA_CHECK(shrink.quads.size() == para.quads.size() && shrinkBottom - 2 <= 100);
}

AUREA_TEST(Text, RichTextSpansColorBoldAndSize) {
    auto f = text::default_font();
    if (!f) return;
    TextData t;
    t.content = "EDITAR ficou FACIL";
    t.size = 60;
    text::TextLayout plain, rich;
    AUREA_CHECK(text::layout_quads(*f, t, 2, plain));
    TextSpan sp;
    sp.start = 13;
    sp.end = 18;
    sp.hasColor = true;
    sp.color = Vec4{0.2f, 1, 0.3f, 1};
    sp.weight = 700;
    sp.scale = 1.4f;
    t.spans.push_back(sp);
    AUREA_CHECK(text::layout_quads(*f, t, 2, rich));
    u32 green = 0, white = 0;
    f32 hPlain = 0, hRich = 0;
    for (const auto& q : rich.quads) {
        const bool g = q.color.y > 0.9f && q.color.x < 0.3f;
        green += g ? 1u : 0u;
        white += q.color.x > 0.9f ? 1u : 0u;
        if (q.charIndex == 13) hRich = q.y1 - q.y0;
    }
    for (const auto& q : plain.quads) if (q.charIndex == 13) hPlain = q.y1 - q.y0;
    std::printf("    rich text: %u glifos verdes (FACIL), %u brancos; F normal %.1f px x trecho %.1f px; largura %.0f -> %.0f\n", green, white, hPlain,
                hRich, plain.contentWidth, rich.contentWidth);
    AUREA_CHECK(green == 5 && white == 11);
    AUREA_CHECK(hRich > hPlain * 1.3f);
    AUREA_CHECK(rich.contentWidth > plain.contentWidth);
}

namespace aurea::text { u64 layout_cache_hits() noexcept; }   // só para o teste (Text.cpp)

AUREA_TEST(Text, RepeatedLayoutComesFromTheCacheAndIsIdentical) {
    // 0.5.3 (P1-4): o mesmo texto no quadro seguinte não refaz o shaping. O
    // resultado tem de ser o mesmo, campo por campo; mudar o texto refaz.
    auto f = text::default_font();
    if (!f) return;
    TextData t;
    t.content = "Legenda de exemplo com acentuação e várias palavras para o layout";
    t.size = 54;
    t.tracking = 3;
    t.alignment = 1;
    text::TextLayout first, again, other;
    AUREA_CHECK(text::layout_quads(*f, t, 4.0f, first));   // glifos no atlas
    // Refeito: textos diferentes a cada volta (só os dígitos mudam; glifos já no atlas).
    constexpr int kMisses = 50;
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < kMisses; ++i) {
        TextData v = t;
        v.content += " " + std::to_string(1000 + i);
        AUREA_CHECK(text::layout_quads(*f, v, 4.0f, other));
    }
    const f64 missMs = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count() / kMisses;
    const u64 hitsBefore = text::layout_cache_hits();
    const auto t1 = std::chrono::steady_clock::now();
    constexpr int kRepeats = 200;
    for (int i = 0; i < kRepeats; ++i) AUREA_CHECK(text::layout_quads(*f, t, 4.0f, again));
    const f64 hitMs = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t1).count() / kRepeats;
    AUREA_CHECK_EQ(text::layout_cache_hits() - hitsBefore, static_cast<u64>(kRepeats));
    AUREA_CHECK_EQ(again.quads.size(), first.quads.size());
    bool same = again.width == first.width && again.height == first.height && again.lines == first.lines
        && again.chars == first.chars && again.words == first.words && again.capHeight == first.capHeight;
    for (usize i = 0; same && i < first.quads.size(); ++i)
        same = std::memcmp(&again.quads[i], &first.quads[i], sizeof(text::GlyphQuad)) == 0;
    AUREA_CHECK(same);
    // Outro conteúdo, outra margem: nada vem do cache errado.
    TextData changed = t;
    changed.content += "!";
    AUREA_CHECK(text::layout_quads(*f, changed, 4.0f, other));
    AUREA_CHECK(other.quads.size() != first.quads.size() || other.contentWidth != first.contentWidth);
    AUREA_CHECK(text::layout_quads(*f, t, 6.0f, other));
    AUREA_CHECK(other.width != first.width);
    std::printf("    layout de %zu glifos: refeito %.3f ms, do cache %.4f ms\n", first.quads.size(), missMs, hitMs);
}

AUREA_TEST(Text, WeightSpanWithoutFamilyCostsALayoutNotEverySystemFont) {
    // 0.5.3 (P0-2): o trecho com peso próprio num texto SEM família passava por
    // default_family(), que abria todas as fontes do sistema (e devolvia "" mesmo
    // assim). Aqui: o layout de agora e, ao lado, o custo do laço que saiu (abrir
    // cada fonte da lista, como ele fazia), medido na mesma máquina.
    auto f = text::default_font();
    if (!f) return;
    TextData t;
    t.content = "trecho em NEGRITO sem familia";
    t.size = 48;
    TextSpan sp;
    sp.start = 10;
    sp.end = 17;
    sp.weight = 700;
    t.spans.push_back(sp);
    text::TextLayout plain, rich;
    TextData base = t;
    base.spans.clear();
    AUREA_CHECK(text::layout_quads(*f, base, 2, plain));
    const auto t0 = std::chrono::steady_clock::now();
    AUREA_CHECK(text::layout_quads(*f, t, 2, rich));
    const f64 layoutMs = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
    // Sem família o trecho continua na fonte padrão: mesmos glifos, mesma largura.
    AUREA_CHECK_EQ(rich.quads.size(), plain.quads.size());
    AUREA_CHECK_NEAR(rich.contentWidth, plain.contentWidth, 0.01f);

    const auto fonts = text::FontManager::instance().list();
    std::error_code ec;
    u64 bytes = 0;
    usize opened = 0;
    const auto t1 = std::chrono::steady_clock::now();
    for (const auto& e : fonts) {
        if (auto font = text::Font::load(e.path)) {
            ++opened;
            const auto size = std::filesystem::file_size(e.path, ec);
            if (!ec) bytes += size;
        }
    }
    const f64 loopMs = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t1).count();
    std::printf("    trecho com peso, sem familia: layout %.2f ms; o laco removido abria %zu fontes (%.1f MB) em %.1f ms\n",
                layoutMs, opened, static_cast<f64>(bytes) / (1024.0 * 1024.0), loopMs);
}

namespace {
struct TextEditRig {
    Engine e;
    u64 id = 0;
    TextEditRig() {
        EngineConfig cfg; cfg.workerCount = 1; cfg.disableAutosave = true;
        AUREA_CHECK(e.initialize(cfg).ok());
        AUREA_CHECK(e.new_project(320, 180, 30, "text editing").ok());
        auto added = e.add_text("AAAAAA"); AUREA_CHECK(added.ok());
        if (added.ok()) id = *added;
    }
    ~TextEditRig() { e.shutdown(); }
    Layer* layer() { return e.project()->timeline().composition(e.project()->timeline().current())->layer(LayerId::unpack(id)); }
    void seek(i64 frame) { Command c; c.type = CommandType::PlaybackSeek; c.seek.time = tick_at(FrameIndex{frame}, 30); AUREA_CHECK(e.apply_command(c).ok()); }
    void undo() { Command c; c.type = CommandType::Undo; AUREA_CHECK(e.apply_command(c).ok()); }
};
}

AUREA_TEST(TextAnimatorEditing, StackOperationsPreserveTracksCurvesUndoAndProject) {
    TextEditRig r;
    AUREA_CHECK_EQ(r.e.add_text_animator(r.id, kTextPropPosition), 0);
    AUREA_CHECK_EQ(r.e.add_text_animator(r.id, kTextPropScale), 1);
    AUREA_CHECK(r.e.set_text_anim_param(r.id, 0, text::kPosX, 20));
    AUREA_CHECK(r.e.toggle_text_anim_key(r.id, 0, text::kPosX));
    r.seek(30);
    AUREA_CHECK(r.e.set_text_anim_param(r.id, 0, text::kPosX, 80));
    auto* original = r.layer()->tracks.find(TrackProperty::TextAnimParam, 0, text::kPosX);
    original->keys[0].interp = Interpolation::Hold;
    AUREA_CHECK(r.e.set_text_anim_param(r.id, 1, text::kScaleX, 150));
    AUREA_CHECK(r.e.toggle_text_anim_key(r.id, 1, text::kScaleX));
    AUREA_CHECK_EQ(r.e.duplicate_text_animator(r.id, 0), 1);
    AUREA_CHECK_EQ(r.layer()->text.animators.size(), 3u);
    const auto* copied = r.layer()->tracks.find(TrackProperty::TextAnimParam, 1, text::kPosX);
    AUREA_CHECK(copied && copied->keys.size() == 2);
    if (copied) AUREA_CHECK(copied->keys[0].interp == Interpolation::Hold);
    AUREA_CHECK(r.layer()->tracks.find(TrackProperty::TextAnimParam, 2, text::kScaleX) != nullptr);
    AUREA_CHECK(r.e.set_text_anim_param(r.id, 1, text::kPosX, 200));
    AUREA_CHECK_NEAR(r.layer()->tracks.find(TrackProperty::TextAnimParam, 0, text::kPosX)->keys[1].value, 80, 0.001);
    AUREA_CHECK(r.e.move_text_animator(r.id, 2, 0));
    AUREA_CHECK(r.layer()->text.animators[0].props == kTextPropScale);
    AUREA_CHECK(r.layer()->tracks.find(TrackProperty::TextAnimParam, 0, text::kScaleX) != nullptr);
    AUREA_CHECK(r.layer()->tracks.find(TrackProperty::TextAnimParam, 1, text::kPosX) != nullptr);
    AUREA_CHECK(r.layer()->tracks.find(TrackProperty::TextAnimParam, 2, text::kPosX) != nullptr);
    r.undo();
    AUREA_CHECK(r.layer()->text.animators[2].props == kTextPropScale);
    AUREA_CHECK(r.e.move_text_animator(r.id, 0, 2));
    AUREA_CHECK(r.layer()->text.animators[1].props == kTextPropScale);
    const std::string path = std::string(std::getenv("TEMP") ? std::getenv("TEMP") : ".") + "/aurea_text_stack_edit.aurea";
    AUREA_CHECK(r.e.save_project(path.c_str()).ok());
    AUREA_CHECK(r.e.load_project(path.c_str()).ok());
    AUREA_CHECK(r.layer()->text.animators.size() == 3);
    AUREA_CHECK_NEAR(r.layer()->tracks.find(TrackProperty::TextAnimParam, 2, text::kPosX)->keys[1].value, 80, 0.001);
    AUREA_CHECK(r.e.remove_text_animator(r.id, 1));
    AUREA_CHECK(r.layer()->tracks.find(TrackProperty::TextAnimParam, 1, text::kPosX) != nullptr);
    std::remove(path.c_str());
}

AUREA_TEST(TextAnimatorEditing, FillAndStrokeKeysEvaluateAndSurviveReopen) {
    TextEditRig r;
    AUREA_CHECK_EQ(r.e.add_text_animator(r.id, kTextPropFill | kTextPropStroke), 0);
    const u32 params[] = {text::kFillR, text::kFillG, text::kFillB, text::kStrokeR, text::kStrokeG, text::kStrokeB};
    for (u32 p : params) { AUREA_CHECK(r.e.set_text_anim_param(r.id, 0, p, 0)); AUREA_CHECK(r.e.toggle_text_anim_key(r.id, 0, p)); }
    r.seek(30);
    for (u32 p : params) {
        AUREA_CHECK(r.e.set_text_anim_param(r.id, 0, p, 1));
        r.layer()->tracks.find(TrackProperty::TextAnimParam, 0, p)->keys[0].interp = Interpolation::Linear;
    }
    auto verify = [&] {
        std::vector<text::GlyphAnim> out;
        text::evaluate_text_animators(r.layer()->text, r.layer()->tracks, 15, 30, {{0, 0, 0}}, 1, 1, 1, out);
        AUREA_CHECK_NEAR(out[0].fill.x, .5, .001); AUREA_CHECK_NEAR(out[0].fill.y, .5, .001); AUREA_CHECK_NEAR(out[0].fill.z, .5, .001);
        AUREA_CHECK_NEAR(out[0].stroke.x, .5, .001); AUREA_CHECK_NEAR(out[0].stroke.y, .5, .001); AUREA_CHECK_NEAR(out[0].stroke.z, .5, .001);
        f32 values[40]{}; AUREA_CHECK_EQ(r.e.query_text_animators(r.id, values, 40), 1u);
        AUREA_CHECK((static_cast<u32>(values[36]) & (7u << 6)) == (7u << 6));
        AUREA_CHECK((static_cast<u32>(values[37]) & (7u << 19)) == (7u << 19));
    };
    verify();
    const std::string path = std::string(std::getenv("TEMP") ? std::getenv("TEMP") : ".") + "/aurea_text_colors_edit.aurea";
    AUREA_CHECK(r.e.save_project(path.c_str()).ok()); AUREA_CHECK(r.e.load_project(path.c_str()).ok()); verify();
    std::remove(path.c_str());
    AUREA_CHECK(!r.e.set_text_anim_param(r.id, 0, text::kFillR, std::numeric_limits<f32>::quiet_NaN()));
    AUREA_CHECK(!r.e.move_text_animator(r.id, 0, 1));
    AUREA_CHECK_EQ(r.e.duplicate_text_animator(r.id, 12), -1);
    r.layer()->locked = true;
    AUREA_CHECK_EQ(r.e.duplicate_text_animator(r.id, 0), -1);
    AUREA_CHECK(!r.e.move_text_animator(r.id, 0, 0));
}

AUREA_TEST(TextAnimatorEditing, RandomCharacterOffsetUsesTheSameSelectorAsTransforms) {
    TextData t; t.content = "AAAAAAAA";
    TextAnimator a; a.props = kTextPropCharOffset | kTextPropPosition;
    a.charOffset = 1; a.position.x = 1;
    a.selector.end = 50; a.selector.randomOrder = true; a.selector.seed = 17;
    t.animators.push_back(a);
    TrackSet tracks;
    std::vector<text::GlyphUnits> units;
    for (u32 i = 0; i < 8; ++i) units.push_back({i, 0, 0});
    std::vector<text::GlyphAnim> out;
    text::evaluate_text_animators(t, tracks, 0, 30, units, 8, 1, 1, out);
    const auto changed = text::apply_char_offset(t, tracks, 0, 30);
    for (u32 i = 0; i < 8; ++i) AUREA_CHECK(changed[i] == (out[i].translate.x > .5f ? 'B' : 'A'));
    AUREA_CHECK(changed != "BBBBAAAA");
    AUREA_CHECK(changed == text::apply_char_offset(t, tracks, 0, 30));
}

AUREA_TEST(TextAnimatorEditing, QueuedSeekIsAppliedBeforeEditingAnimationKeys) {
    TextEditRig r;
    AUREA_CHECK_EQ(r.e.add_text_animator(r.id, kTextPropFill), 0);
    AUREA_CHECK(r.e.toggle_text_anim_key(r.id, 0, text::kFillR));
    Command seek; seek.type = CommandType::PlaybackSeek; seek.seek.time = tick_at(FrameIndex{30}, 30);
    AUREA_CHECK_EQ(r.e.submit_commands(&seek, 1, nullptr, 0), 1u);
    AUREA_CHECK(r.e.set_text_anim_param(r.id, 0, text::kFillR, .25f));
    auto* textTrack = r.layer()->tracks.find(TrackProperty::TextAnimParam, 0, text::kFillR);
    AUREA_CHECK(textTrack && textTrack->keys.size() == 2);
    AUREA_CHECK(textTrack && textTrack->find_exact(FrameIndex{30}) != kInvalidIndex);
    AUREA_CHECK_EQ(r.e.add_layer_animator(r.id), 0);
    seek.seek.time = tick_at(FrameIndex{45}, 30);
    AUREA_CHECK_EQ(r.e.submit_commands(&seek, 1, nullptr, 0), 1u);
    AUREA_CHECK(r.e.toggle_layer_anim_key(r.id, 0, 1));
    auto* layerTrack = r.layer()->tracks.find(TrackProperty::LayerAnimParam, 0, 1);
    AUREA_CHECK(layerTrack && layerTrack->find_exact(FrameIndex{45}) != kInvalidIndex);
}

// O painel de efeitos (iOS e Android) escreve pela FILA de comandos e relê
// na hora: a leitura tem de ver a escrita. Antes, o Text Transform no iOS
// relia o valor antigo, o controle voltava e a cor de preenchimento escrita
// por componente se perdia ("Text Transform não funciona").
AUREA_TEST(TextTransform, QueuedPanelWritesAreVisibleToTheNextRead) {
    TextEditRig r;
    Command add; add.type = CommandType::EffectAdd;
    add.effect_add.layer = LayerId::unpack(r.id);
    add.effect_add.effectType = effect_type_id(text::kTransformEffect);
    add.effect_add.index = kInvalidIndex;
    AUREA_CHECK_EQ(r.e.submit_commands(&add, 1, nullptr, 0), 1u);
    AUREA_CHECK(r.e.set_text_anim_param(r.id, 0, text::kPosX, 40.0f));
    AUREA_CHECK(r.e.set_text_anim_param(r.id, 0, text::kPosY, -12.0f));
    AUREA_CHECK(r.e.set_text_anim_param(r.id, 0, text::kFillR, 1.0f));
    AUREA_CHECK(r.e.set_text_anim_param(r.id, 0, text::kFillG, 0.0f));
    AUREA_CHECK(r.e.set_text_anim_param(r.id, 0, text::kFillB, 0.0f));
    if (Layer* owner = r.layer()) owner->text.animators[0].props |= kTextPropFill;
    // E o motor aplica: cada letra anda 40 px e fica vermelha.
    Layer* l = r.layer();
    AUREA_CHECK(l != nullptr);
    if (!l) return;
    text::TextLayout layout;
    layout.chars = 3; layout.words = 1; layout.lines = 1; layout.contentWidth = 60; layout.contentHeight = 20;
    for (u32 i = 0; i < 3; ++i) {
        text::GlyphQuad q; q.x0 = i * 20.f; q.x1 = q.x0 + 20; q.y1 = 20; q.charIndex = i; layout.quads.push_back(q);
    }
    std::vector<text::GlyphAnim> styles(layout.quads.size());
    std::vector<Mat4> matrices;
    { Layer migrated = *l; text::migrate_text_effects(migrated); text::evaluate_text_rigs(migrated, 0.0, layout, styles, matrices); }
    AUREA_CHECK_EQ(matrices.size(), layout.quads.size());
    for (usize g = 0; g < matrices.size(); ++g) {
        AUREA_CHECK_NEAR(matrices[g].col[3].x, 40.0f, 1e-3);
        AUREA_CHECK_NEAR(styles[g].fill.x, 1.0f, 1e-3);
    }
}

AUREA_TEST(Text, AnimatorSelectorWeights) {
    TextAnimator a;
    a.props = kTextPropOpacity;
    a.selector.start = 0;
    a.selector.end = 50;
    TrackSet tr;
    // Quadrado, 4 letras, 0–50%: as duas primeiras dentro, as duas últimas fora.
    f32 w[4];
    for (u32 i = 0; i < 4; ++i) w[i] = text::selector_weight(a, 0, tr, 0, 0, i, 4);
    AUREA_CHECK(w[0] > 0.99f && w[1] > 0.99f && w[2] < 0.01f && w[3] < 0.01f);
    // Fração: 0–37.5% cobre metade da segunda letra.
    a.selector.end = 37.5f;
    AUREA_CHECK(std::fabs(text::selector_weight(a, 0, tr, 0, 0, 1, 4) - 0.5f) < 0.01f);
    // Deslocamento +50% leva a seleção para as duas últimas.
    a.selector.end = 50;
    a.selector.offset = 50;
    AUREA_CHECK(text::selector_weight(a, 0, tr, 0, 0, 0, 4) < 0.01f && text::selector_weight(a, 0, tr, 0, 0, 3, 4) > 0.99f);
    // Keyframe no deslocamento vence o valor parado (e interpola no sub-quadro).
    Track& k = tr.get_or_create(TrackProperty::TextAnimParam, 0, text::kSelOffset);
    k.set(FrameIndex{0}, 0.0f, Interpolation::Linear);
    k.set(FrameIndex{10}, 50.0f, Interpolation::Linear);
    AUREA_CHECK(text::selector_weight(a, 0, tr, 0, 0, 0, 4) > 0.99f);
    AUREA_CHECK(std::fabs(text::anim_param(tr, 0, text::kSelOffset, 2.5, 0) - 12.5f) < 0.01f);
    // Ordem aleatória: mesma quantidade selecionada, outra ordem.
    TrackSet none;
    a.selector.offset = 0;
    a.selector.randomOrder = true;
    a.selector.seed = 7;
    {
        TextData t;
        t.animators.push_back(a);
        t.animators[0].opacity = 0;
        std::vector<text::GlyphUnits> units(8);
        for (u32 i = 0; i < 8; ++i) units[i].charIndex = i;
        std::vector<text::GlyphAnim> out;
        text::evaluate_text_animators(t, none, 0, 30.0, units, 8, 1, 1, out);
        u32 hidden = 0;
        bool moved = false;
        for (u32 i = 0; i < 8; ++i) {
            hidden += out[i].opacity < 0.5f;
            if ((out[i].opacity < 0.5f) != (i < 4)) moved = true;
        }
        AUREA_CHECK_EQ(hidden, 4u);
        AUREA_CHECK(moved);
    }
    // Wiggly: dentro de −1..1 e muda com o tempo.
    a.selector.type = 1;
    f32 lo = 1, hi = -1;
    for (u32 f = 0; f < 60; ++f) {
        const f32 x = text::selector_weight(a, 0, none, f, f / 30.0, 2, 8);
        lo = std::min(lo, x);
        hi = std::max(hi, x);
    }
    AUREA_CHECK(lo >= -1.0f && hi <= 1.0f && hi - lo > 0.5f);
}

AUREA_TEST(Text, PresetsAreDataAndCharOffsetRolls) {
    for (u32 p = 0; p < text::kTextPresetCount; ++p) {
        TextData t;
        t.content = "Ola mundo";
        TrackSet tr;
        AUREA_CHECK(text::apply_text_preset(p, t, tr, 0, 30, 30.0));
        AUREA_CHECK(!t.animators.empty());
        AUREA_CHECK(text::text_preset_name(p) != nullptr);
    }
    TextData t;
    t.content = "Az9 !";
    TextAnimator a;
    a.props = kTextPropCharOffset;
    a.charOffset = 1;
    t.animators.push_back(a);
    TrackSet tr;
    // A→B, z→a (volta), 9→0, espaço e pontuação ficam.
    AUREA_CHECK_EQ(text::apply_char_offset(t, tr, 0, 30.0), std::string("Ba0 !"));
}

AUREA_TEST(Text, TypewriterUsesUnicodeCharactersAndKeepsInitialFrameHidden) {
    auto check = [](const std::string& content, u32 count, i64 duration) {
        TextData t; t.content = content;
        TrackSet tracks;
        AUREA_CHECK(text::apply_text_preset(8, t, tracks, 10, duration, 30.0));
        std::vector<text::GlyphUnits> units(count);
        for (u32 c = 0; c < count; ++c) units[c].charIndex = c;
        std::vector<text::GlyphAnim> output;
        const i64 frames[] = {duration, 0, duration / 2, 0, duration};
        for (i64 frame : frames) {
            text::evaluate_text_animators(t, tracks, 10 + frame, 30.0, units, count, 1, 1, output);
            u32 visible = 0;
            for (const auto& glyph : output) {
                AUREA_CHECK(glyph.opacity < 0.0001f || glyph.opacity > 0.9999f);
                visible += glyph.opacity > 0.5f;
            }
            AUREA_CHECK_EQ(visible, static_cast<u32>(frame * count / duration));
        }
    };
    check("A\xC3\xA9\xE4\xB8\xAD\xF0\x9F\x98\x80", 4, 12);
    check("abcdefghij", 10, 2);
}

AUREA_TEST(Text, ScriptFontMissingLatinUsesConfiguredDefaultAndKeepsClusters) {
    const char* scriptPath = "C:/Windows/Fonts/segmdl2.ttf";
    const char* defaultPath = "C:/Windows/Fonts/calibri.ttf";
    auto script = font_at(scriptPath), normal = font_at(defaultPath);
    #if defined(_WIN32)
    AUREA_CHECK(script && normal);
    #endif
    if (!script || !normal) return;
    text::set_default_font_path(defaultPath);
    const auto expected = shape(*normal, "a\xC3\xA7\xC3\xA3o");
    const auto actual = shape(*script, "a\xC3\xA7\xC3\xA3o");
    AUREA_CHECK_EQ(actual.size(), expected.size());
    for (usize i = 0; i < actual.size() && i < expected.size(); ++i) {
        AUREA_CHECK(actual[i].fallback);
        AUREA_CHECK(actual[i].glyph != 0);
        AUREA_CHECK_EQ(actual[i].glyph, expected[i].glyph);
        AUREA_CHECK_NEAR(actual[i].x, expected[i].x, .001f);
    }
    const auto composed = shape(*script, "\xC3\xA9");
    const auto decomposed = shape(*script, "e\xCC\x81");
    AUREA_CHECK_EQ(composed.size(), 1u); AUREA_CHECK_EQ(decomposed.size(), 1u);
    if (!composed.empty() && !decomposed.empty()) AUREA_CHECK_EQ(composed[0].glyph, decomposed[0].glyph);
    const auto authored = shape(*script, "\xEE\x9C\x80"); // MDL2's actual U+E700 glyph remains authored.
    AUREA_CHECK(!authored.empty());
    if (!authored.empty()) { AUREA_CHECK(!authored[0].fallback); AUREA_CHECK(authored[0].glyph != 0); }
    // A joiner is shaped together with its neighboring letters, never on a
    // different fallback face. Compare HarfBuzz's real result, not a mock glyph.
    const auto joined = shape(*script, "f\xE2\x80\x8Di"), joinedExpected = shape(*normal, "f\xE2\x80\x8Di");
    AUREA_CHECK_EQ(joined.size(), joinedExpected.size());
    for (usize i = 0; i < joined.size() && i < joinedExpected.size(); ++i) {
        AUREA_CHECK_EQ(joined[i].glyph, joinedExpected[i].glyph);
        AUREA_CHECK_EQ(joined[i].cluster, joinedExpected[i].cluster);
    }
    if (const auto display = font_at("C:/Windows/Fonts/impact.ttf")) {
        const auto base = shape(*display, "a");
        AUREA_CHECK(!base.empty() && !base[0].fallback);
        const auto marked = shape(*display, "a\xD6\xB0"); // Base present, Hebrew combining mark missing.
        const auto markedExpected = shape(*normal, "a\xD6\xB0");
        AUREA_CHECK_EQ(marked.size(), markedExpected.size());
        for (usize i = 0; i < marked.size() && i < markedExpected.size(); ++i) {
            AUREA_CHECK(marked[i].glyph != 0);
            AUREA_CHECK_EQ(marked[i].glyph, markedExpected[i].glyph);
        }
    }
    text::set_default_font_path("");
}

// Contornos sobrepostos (fontes variáveis e muitas fontes baixadas) deixavam
// a aresta interna no SDF do stb: risco dentro da letra e o stroke contornando
// o meio dela. O SDF usado agora nunca contradiz a cobertura real do glifo.
AUREA_TEST(Text, OverlappingContoursDoNotLeaveSeamsInGlyphSdf) {
#ifdef AUREA_TEST_FONTS_DIR
    const std::string robotoFile = repo_font("Roboto-Regular.ttf");
    const char* fonts[] = {robotoFile.c_str()};
#else
    const char* fonts[] = {"C:/Windows/Fonts/bahnschrift.ttf", "C:/Windows/Fonts/SegUIVar.ttf",
                           "C:/Windows/Fonts/arial.ttf", "C:/Windows/Fonts/impact.ttf"};
#endif
    const char* chars = "ABDGKMOQRSWXabdegkmoqsw&@%#48";
    u32 checked = 0;
    for (const char* path : fonts) {
        const auto font = text::Font::load(path);
        if (!font) continue;
        u32 rawBad = 0, fixedBad = 0;
        for (const char* c = chars; *c; ++c) {
            text::GlyphSdfProbe raw, fixed;
            if (!text::probe_glyph_sdf(*font, static_cast<u8>(*c), true, raw)) continue;
            AUREA_CHECK(text::probe_glyph_sdf(*font, static_cast<u8>(*c), false, fixed));
            AUREA_CHECK_EQ(fixed.w, raw.w);
            AUREA_CHECK_EQ(fixed.h, raw.h);
            rawBad += raw.contradictions;
            fixedBad += fixed.contradictions;
            // Onde o analítico já concordava, o SDF é o mesmo (qualidade intacta).
            if (raw.contradictions == 0) AUREA_CHECK(raw.sdf == fixed.sdf);
            ++checked;
        }
        std::printf("  %s: pixels contraditorios %u (stb cru) -> %u\n", path, rawBad, fixedBad);
        AUREA_CHECK_EQ(fixedBad, 0u);
    }
    AUREA_CHECK(checked > 0);
}

// 1.2.2 (ANR da 1.2.0.1): o SDF do glifo custava pixels x vértices; numa fonte
// cheia de detalhe, uma palavra nova prendia o projeto por mais de 5 s. O novo
// mede só perto do traço e tem de dar a MESMA imagem que o stb.
AUREA_TEST(Text, FastGlyphFieldMatchesTheReference122) {
#if defined(__ANDROID__)
    const char* fonts[] = {"/system/fonts/Roboto-Regular.ttf", "/system/fonts/NotoSansCJK-Regular.ttc"};
#else
    const char* fonts[] = {"C:/Windows/Fonts/arial.ttf", "C:/Windows/Fonts/impact.ttf", "C:/Windows/Fonts/Inkfree.ttf",
                           "C:/Windows/Fonts/segoescb.ttf", "C:/Windows/Fonts/bahnschrift.ttf", "C:/Windows/Fonts/msgothic.ttc"};
#endif
    const char* chars = "ABDGKMOQRSWXabdegkmoqsw&@%#48.,il";
    u32 checked = 0;
    for (const char* path : fonts) {
        const auto font = text::Font::load(path);
        if (!font) continue;
        u64 pixels = 0, different = 0;
        f64 reference = 0.0, fast = 0.0;
        for (const char* c = chars; *c; ++c) for (const f32 px : {24.0f, 64.0f, 160.0f}) {
            text::GlyphSdfCompare r;
            if (!text::compare_glyph_sdf(*font, static_cast<u8>(*c), px, r)) continue;
            pixels += r.pixels;
            different += r.different;
            reference += r.referenceMs;
            fast += r.fastMs;
            ++checked;
        }
        std::printf("  %s: %llu px, %llu diferentes, stb %.1f ms -> %.1f ms\n", path, static_cast<unsigned long long>(pixels),
                    static_cast<unsigned long long>(different), reference, fast);
        // Cruzamentos exatamente em cima de um vértice podem cair para lados diferentes.
        AUREA_CHECK(different * 20000 <= pixels);
    }
    AUREA_CHECK(checked > 0);
}

// "Fonte importada não salva no app": o arquivo ficava em docs/fontes (Android)
// ou docs/Media (iOS), mas o registro era só em memória — depois de reabrir o
// app ela sumia do seletor. Um motor novo agora a encontra nas duas pastas.
AUREA_TEST(Text, ImportedFontsReturnToTheListAfterReopeningTheApp) {
    const std::string src = "C:/Windows/Fonts/consola.ttf";
    if (!std::filesystem::exists(src)) return;
    const std::string docs = std::string(std::getenv("TEMP") ? std::getenv("TEMP") : ".") + "/aurea_reabrir_fontes";
    std::filesystem::remove_all(docs);
    std::filesystem::create_directories(docs + "/fontes");
    std::filesystem::create_directories(docs + "/Media");
    const std::string android = docs + "/fontes/0123abcd.ttf";
    const std::string ios = docs + "/Media/Minha Fonte.ttf";
    std::filesystem::copy_file(src, android);
    std::filesystem::copy_file(src, ios);
    std::filesystem::copy_file(src, docs + "/fontes/importando.ttf");   // cópia interrompida: fica fora
    {
        std::FILE* junk = std::fopen((docs + "/Media/clip.mp4").c_str(), "wb");
        if (junk) { std::fputs("nao e fonte", junk); std::fclose(junk); }
    }
    Engine e;   // processo novo: nada foi importado nesta sessão
    EngineConfig ec;
    ec.workerCount = 2;
    ec.disableAutosave = true;
    ec.documentsDirectory = docs;
    AUREA_CHECK(e.initialize(ec).ok());
    bool androidListed = false, iosListed = false, partial = false;
    for (const auto& f : e.list_fonts()) {
        const std::string p = std::filesystem::path(f.path).generic_string();
        androidListed |= f.imported && p == std::filesystem::path(android).generic_string();
        iosListed |= f.imported && p == std::filesystem::path(ios).generic_string();
        partial |= p.find("importando.") != std::string::npos;
    }
    AUREA_CHECK(androidListed);
    AUREA_CHECK(iosListed);
    AUREA_CHECK(!partial);
    e.shutdown();
    std::error_code ignored;
    std::filesystem::remove_all(docs, ignored);
}

AUREA_TEST(Text, PackPresetsKeepContentAndLocalStart) {
    for (u32 id = 19; id < 25; ++id) {
        TextData data; data.content = "Minha legenda"; TrackSet tracks;
        AUREA_CHECK(text::apply_text_preset(id, data, tracks, 17, 30, 30));
        AUREA_CHECK(data.content == "Minha legenda");
        AUREA_CHECK(!data.animators.empty());
        if (id != 22) {
            auto* track = tracks.find(TrackProperty::TextAnimParam, 0, id == 19 || id >= 23 ? text::kSelOffset : text::kSelStart);
            AUREA_CHECK(track && !track->keys.empty());
            if (track && !track->keys.empty()) AUREA_CHECK_EQ(track->keys.front().time.value, 17);
        }
    }
}

AUREA_TEST(Text, TextExplosionScattersEachLetterDifferentlyAndAssembles) {
    TextData data; data.content = "BOOM"; TrackSet tracks;
    AUREA_CHECK(text::apply_text_preset(25, data, tracks, 10, 30, 30));
    AUREA_CHECK_EQ(data.animators.size(), usize{4});
    const std::vector<text::GlyphUnits> units{{0, 0, 0}, {1, 0, 0}, {2, 0, 0}, {3, 0, 0}};
    std::vector<text::GlyphAnim> start, end;
    text::evaluate_text_animators(data, tracks, 10, 30, units, 4, 1, 1, start);
    text::evaluate_text_animators(data, tracks, 60, 30, units, 4, 1, 1, end);
    AUREA_CHECK_EQ(start.size(), usize{4});
    if (start.size() != 4 || end.size() != 4) return;
    // No início cada letra está num lugar diferente; no fim todas em casa.
    AUREA_CHECK(std::abs(start[0].translate.x - start[1].translate.x) > 1.0f);
    AUREA_CHECK(std::abs(start[0].translate.z) + std::abs(start[1].translate.z) > 1.0f);
    for (const auto& g : end) {
        AUREA_CHECK_NEAR(g.translate.x, 0.f, .01f);
        AUREA_CHECK_NEAR(g.opacity, 1.f, .01f);
    }
}

using namespace aurea::text;
namespace {
struct TransformRig {
    EffectRegistry registry;
    Layer layer;
    TextLayout layout;
    std::vector<GlyphAnim> styles;
    std::vector<Mat4> matrices;
    TransformRig() {
        register_builtin_effects(registry);
        layer.kind = LayerKind::Text;
        EffectInstance effect; effect.id = 17; effect.type = effect_type_id(kTransformEffect);
        initialize_instance(effect, *registry.params(effect.type)); layer.effects.push_back(effect);
        layout.chars = 4; layout.words = 2; layout.lines = 1;
        layout.contentWidth = 80; layout.contentHeight = 20;
        layer.transform.anchor = {42,12,0}; // natural raster includes its 2 px margin
        for (u32 i = 0; i < 4; ++i) {
            GlyphQuad q; q.x0 = i * 20.f; q.x1 = q.x0 + 20; q.y1 = 20;
            q.charIndex = i; q.wordIndex = i / 2; layout.quads.push_back(q);
        }
    }
    ParamValue& at(u32 p) { return layer.effects[0].params[p].constant; }
    void evaluate(f64 frame = 0) { styles.assign(4, {}); Layer migrated = layer; migrate_text_effects(migrated); evaluate_text_rigs(migrated, frame, layout, styles, matrices); }
};
}

AUREA_TEST(TextTransform, RangePhaseAndWordsFollowTheReferenceWindows) {
    // 4 letras sem sobreposição: 5 janelas de 0,2; as letras em 0,2 0,4 0,6 0,8.
    TransformRig r;
    r.at(kOffset) = ParamValue::vec2(40, 0);
    r.at(kRangeEnd) = ParamValue::scalar(50);
    r.evaluate();
    const f32 expected[4] = {40, 20, 0, 0};   // a segunda está a meio caminho da saída
    for (usize i = 0; i < 4; ++i) AUREA_CHECK_NEAR(r.matrices[i].col[3].x, expected[i], .001);
    // Faixa inteira: todas com peso 1.
    r.at(kRangeEnd) = ParamValue::scalar(100); r.evaluate();
    for (usize i = 0; i < 4; ++i) AUREA_CHECK_NEAR(r.matrices[i].col[3].x, 40, .001);
    // A fase empurra as UNIDADES: +50 % as leva a 0,7 0,9 1,1 1,3; a saída é (1−t)/0,2.
    r.at(kPhase) = ParamValue::scalar(50); r.evaluate();
    const f32 phased[4] = {40, 20, 0, 0};
    for (usize i = 0; i < 4; ++i) AUREA_CHECK_NEAR(r.matrices[i].col[3].x, phased[i], .001);
    // Por palavra: 2 unidades, cada uma com as duas letras juntas.
    r.at(kPhase) = ParamValue::scalar(0); r.at(kRangeEnd) = ParamValue::scalar(100); r.at(kComponent) = ParamValue::scalar(1); r.evaluate();
    AUREA_CHECK_NEAR(r.matrices[0].col[3].x, r.matrices[1].col[3].x, .001);
    AUREA_CHECK_NEAR(r.matrices[2].col[3].x, r.matrices[3].col[3].x, .001);
}

AUREA_TEST(TextTransform, InfluenceShapesOverlapEaseAndInvertedRange) {
    // Conta do Alight: janela O/(N+2O−1), unidade em (ordem+O)/(N+2O−1)+fase.
    constexpr f32 kEps = 1e-4f;
    AUREA_CHECK_NEAR(transform_influence(0, 1, 0, 0, 0, 0, 0, 0, 4), 1.f, kEps);
    AUREA_CHECK_NEAR(transform_influence(.3f, 1, 0, 0, 0, 0, 0, 0, 4), 0.f, kEps);       // (0,2−0,3)/0,2 < 0
    AUREA_CHECK_NEAR(transform_influence(.1f, 1, 0, 0, 0, 0, 0, 0, 4), .5f, kEps);       // (0,2−0,1)/0,2
    // Sobreposição 100 %: O = 2, 7 janelas, largura 2/7; letra 0 em 2/7.
    AUREA_CHECK_NEAR(transform_influence(1.f / 7.f, 1, 0, 1, 0, 0, 0, 0, 4), .5f, kEps);
    // Faixa invertida: vale fora dela.
    AUREA_CHECK_NEAR(transform_influence(.9f, .1f, 0, 0, 0, 0, 0, 1, 4), 1.f, kEps);
    // Suave = gaussiana; triângulo. Rank 1 de 4: 0,4 + meia janela 0,1 = 0,5, o meio da faixa.
    AUREA_CHECK_NEAR(transform_influence(0, 1, 0, 0, 1, 0, 0, 1, 4), 1.f, kEps);
    AUREA_CHECK_NEAR(transform_influence(0, 1, 0, 0, 2, 0, 0, 1, 4), 1.f, kEps);
    // Rank 0: meio em 0,3 → gaussiana e(−(−0,2·2π)²/2); triângulo 0,6.
    const f32 x = -.2f * 6.28318530718f;
    AUREA_CHECK_NEAR(transform_influence(0, 1, 0, 0, 1, 0, 0, 0, 4), std::exp(-x * x * .5f), kEps);
    AUREA_CHECK_NEAR(transform_influence(0, 1, 0, 0, 2, 0, 0, 0, 4), .6f, kEps);
    // Fora da faixa, suave e triângulo dão 0.
    AUREA_CHECK_NEAR(transform_influence(.6f, 1, 0, 0, 2, 0, 0, 0, 4), 0.f, kEps);
    // Ease: mesma Bézier do motor sobre o peso.
    AUREA_CHECK_NEAR(transform_influence(.1f, 1, 0, 0, 0, 1, 0, 0, 4), cubic_bezier(.5f, 0, 1, 1, .5f), kEps);
    AUREA_CHECK_NEAR(transform_influence(.1f, 1, 0, 0, 0, 0, -1, 0, 4), cubic_bezier(0, 0, 1, .5f, .5f), kEps);
    AUREA_CHECK_NEAR(transform_influence(0, 1, 0, 0, 0, 0, 0, 0, 0), 0.f, 0.f);
}

AUREA_TEST(TextTransform, OpacitySignStretchAndSpacesFollowTheReference) {
    TransformRig r;
    r.at(kRangeEnd) = ParamValue::scalar(50);      // pesos 1, 0,5, 0, 0
    r.at(kAlpha) = ParamValue::scalar(-50); r.evaluate();
    const f32 dim[4] = {.5f, .75f, 1, 1};
    for (usize i = 0; i < 4; ++i) AUREA_CHECK_NEAR(r.styles[i].opacity, dim[i], .001);
    // Positiva apaga quem está FORA: 1 − (1 − p)·0,5.
    r.at(kAlpha) = ParamValue::scalar(50); r.evaluate();
    const f32 lit[4] = {1, .75f, .5f, .5f};
    for (usize i = 0; i < 4; ++i) AUREA_CHECK_NEAR(r.styles[i].opacity, lit[i], .001);
    // Esticar soma na escala Y: 1 + 1·p + 2·p, em volta da letra.
    r.at(kAlpha) = ParamValue::scalar(0); r.at(kRangeEnd) = ParamValue::scalar(100);
    r.at(kAnchor) = ParamValue::scalar(1); r.at(kScale) = ParamValue::scalar(100); r.at(kStretch) = ParamValue::scalar(200); r.evaluate();
    AUREA_CHECK_NEAR(r.matrices[0].col[0].x, 2, .001);
    AUREA_CHECK_NEAR(r.matrices[0].col[1].y, 4, .001);
    // Espaço não ocupa janela: índices 0, 2, 3, 5 valem como 4 unidades seguidas.
    r.at(kScale) = ParamValue::scalar(0); r.at(kStretch) = ParamValue::scalar(0); r.at(kAnchor) = ParamValue::scalar(0);
    r.at(kOffset) = ParamValue::vec2(40, 0); r.at(kRangeEnd) = ParamValue::scalar(50);
    const u32 sparse[4] = {0, 2, 3, 5};
    for (usize i = 0; i < 4; ++i) r.layout.quads[i].charIndex = sparse[i];
    r.evaluate();
    const f32 expected[4] = {40, 20, 0, 0};
    for (usize i = 0; i < 4; ++i) AUREA_CHECK_NEAR(r.matrices[i].col[3].x, expected[i], .001);
}

AUREA_TEST(TextContent, ProgressRandomizerAndSpacing) {
    // Progresso: corte por caractere e cursor.
    AUREA_CHECK(progress_text("Hello!", 0, .5f, 0, true) == "Hel");
    AUREA_CHECK(progress_text("Hello!", 0, .5f, 1, true) == "Hel_");
    AUREA_CHECK(progress_text("Hello!", 0, .5f, 1, false) == "Hel");
    AUREA_CHECK(progress_text("Hello!", .5f, 1, 0, true) == "lo!");
    AUREA_CHECK(progress_text("A\xC3\xA7\xC3\xA3o!", 0, .5f, 0, true) == "A\xC3\xA7\xC3\xA3");   // "Ação!": 5 caracteres, 2,5 arredonda para 3
    // Aleatório: amount 0 mantém; 100 % troca tudo; o espaço fica; a faixa limita.
    AUREA_CHECK(randomize_text("Hello there", 0, 0, 0, 0, 1, 6, true) == "Hello there");
    AUREA_CHECK(randomize_text("Hello there", 1.01f, 0, 0, 0, 1, 6, true) == "***** *****");
    AUREA_CHECK(randomize_text("Hello there", 1.01f, 0, 0, 0, 1, 6, false) == "***********");
    AUREA_CHECK(randomize_text("abcd", 1.01f, 0, 0, .5f, 1, 6, false) == "ab**");
    AUREA_CHECK(randomize_text("ab\ncd", 1.01f, 0, 0, 0, 1, 6, false) == "**\n**");
    // Determinístico, e a evolução troca o sorteio.
    const std::string a = randomize_text("abcdefgh", 1.01f, 1.25f, 0, 0, 1, 3, true);
    AUREA_CHECK(a == randomize_text("abcdefgh", 1.01f, 1.25f, 0, 0, 1, 3, true));
    AUREA_CHECK(a != randomize_text("abcdefgh", 1.01f, 7.75f, 0, 0, 1, 3, true));
    for (char c : a) AUREA_CHECK(c >= '0' && c <= '9');

    // Pilha na camada: Espaçamento e Progresso na ordem dos efeitos, com keyframe.
    EffectRegistry registry; register_builtin_effects(registry);
    Layer layer; layer.kind = LayerKind::Text;
    EffectInstance spacing; spacing.id = 1; spacing.type = effect_type_id(kSpacingEffect);
    initialize_instance(spacing, *registry.params(spacing.type));
    spacing.params[kSpaceLetter].constant = ParamValue::scalar(50);
    spacing.params[kSpaceLine].constant = ParamValue::scalar(200);
    layer.effects.push_back(spacing);
    EffectInstance progress; progress.id = 2; progress.type = effect_type_id(kProgressEffect);
    initialize_instance(progress, *registry.params(progress.type));
    layer.effects.push_back(progress);
    auto& end = layer.tracks.get_or_create(TrackProperty::EffectParam, 2, param_track_key(kProgEnd, 0));
    (void)end.set(FrameIndex{0}, 0.f, Interpolation::Linear); (void)end.set(FrameIndex{10}, 100.f, Interpolation::Linear);
    TextData out; out.content = "abcd"; out.tracking = 5; out.lineHeight = 1.5f;
    universal_content(layer, 5, 30, out);
    AUREA_CHECK(out.content == "ab");
    AUREA_CHECK_NEAR(out.tracking, 505.f, .001);
    AUREA_CHECK_NEAR(out.lineHeight, 3.f, .001);
}

AUREA_TEST(TextContent, BlinkOnlyWhileTheTextIsStill) {
    EffectRegistry registry; register_builtin_effects(registry);
    Layer layer; layer.kind = LayerKind::Text;
    EffectInstance progress; progress.id = 2; progress.type = effect_type_id(kProgressEffect);
    initialize_instance(progress, *registry.params(progress.type));
    progress.params[kProgCursor].constant = ParamValue::scalar(1);
    progress.params[kProgBlink].constant = ParamValue::boolean(true);
    layer.effects.push_back(progress);
    const auto at = [&](f64 frame) { TextData t; t.content = "abcd"; universal_content(layer, frame, 30, t); return t.content; };
    AUREA_CHECK(at(10) == "abcd_");    // meio ciclo aceso: 0,33 s · 2 = 0,67
    AUREA_CHECK(at(20) == "abcd");     // 0,67 s · 2 = 1,33: apagado
    // Digitando (o corte muda de um quadro para o outro): o cursor não pisca.
    auto& end = layer.tracks.get_or_create(TrackProperty::EffectParam, 2, param_track_key(kProgEnd, 0));
    (void)end.set(FrameIndex{0}, 0.f, Interpolation::Linear); (void)end.set(FrameIndex{40}, 100.f, Interpolation::Linear);
    AUREA_CHECK(at(25) == "abc_");     // no quadro 25 o corte muda (2 → 3) e 0,83 s · 2 estaria apagado
}

AUREA_TEST(TextContent, MotionPresetsReplaceTheAnimationInOneUndo) {
    Engine e; EngineConfig config; config.disableAutosave = true; config.workerCount = 1;
    AUREA_CHECK(e.initialize(config).ok()); AUREA_CHECK(e.new_project(320, 180, 30, nullptr).ok());
    const auto id = e.add_text("Ola mundo"); AUREA_CHECK(id.ok()); if (!id.ok()) return;
    AUREA_CHECK_EQ(e.add_text_animator(*id, 1), 0);
    const auto layer_of = [&]() -> Layer* { auto& t = e.project()->timeline(); return t.composition(t.current())->layer(LayerId::unpack(*id)); };
    for (u32 preset = 0; preset < Engine::kMotionTextPresetCount; ++preset) {
        AUREA_CHECK(e.apply_motion_text_preset(*id, preset));
        // O Salto suave (10) soma um animador ao que já existe; os outros substituem.
        AUREA_CHECK_EQ(layer_of()->text.animators.size(), usize{preset == 10 ? 2u : 1u});
        AUREA_CHECK(layer_of()->effects.empty());
        AUREA_CHECK(layer_of()->tracks.size() >= 1u);
    }
    AUREA_CHECK(!e.apply_motion_text_preset(*id, Engine::kMotionTextPresetCount));
    // Um desfazer volta exatamente ao preset anterior (Letras para fora → Crescer por palavra).
    Command undo; undo.type = CommandType::Undo;
    AUREA_CHECK(e.apply_command(undo).ok());   // tira o Salto suave
    AUREA_CHECK(e.apply_command(undo).ok());
    AUREA_CHECK_EQ(layer_of()->text.animators.size(), usize{1});
    AUREA_CHECK_EQ(static_cast<u32>(layer_of()->text.animators[0].rig), 1u);
    AUREA_CHECK(layer_of()->tracks.find(TrackProperty::TextAnimParam, 0, kScaleX) != nullptr);
    // As grades de preset chegam pelo mesmo número do preset antigo, com a base.
    AUREA_CHECK(e.apply_text_preset(*id, Engine::kMotionTextPresetBase + 8));
    AUREA_CHECK(!e.apply_text_preset(*id, Engine::kMotionTextPresetBase + Engine::kMotionTextPresetCount));
    // Só texto 2D.
    const auto shape = e.add_shape(10); AUREA_CHECK(shape.ok());
    if (shape.ok()) AUREA_CHECK(!e.apply_motion_text_preset(*shape, 0));
    e.shutdown();
}

AUREA_TEST(TextTransform, ShutterSubframePreservesHoldAndEvaluatesAnimatedAnchor) {
    TransformRig r;
    auto& offset = r.layer.tracks.get_or_create(TrackProperty::EffectParam, 17, param_track_key(kOffset, 0));
    offset.set(FrameIndex{0}, 0, Interpolation::Hold);
    offset.set(FrameIndex{1}, 60);
    r.evaluate(.999);
    AUREA_CHECK_NEAR(r.matrices[0].col[3].x, 0, 1e-5);
    r.evaluate(1.);
    AUREA_CHECK_NEAR(r.matrices[0].col[3].x, 60, 1e-5);
    offset.clear();
    auto& anchor = r.layer.tracks.get_or_create(TrackProperty::AnchorX);
    anchor.set(FrameIndex{0}, 2);
    anchor.set(FrameIndex{1}, 42);
    r.at(kScale) = ParamValue::scalar(100);
    r.evaluate(.5);
    AUREA_CHECK_NEAR((r.matrices[0] * Vec4{10, 10, 0, 1}).x, 0, .001);
    TrackSet tracks;
    auto& position = tracks.get_or_create(TrackProperty::TextAnimParam, 0, text::kPosX);
    position.set(FrameIndex{0}, 3, Interpolation::Hold);
    position.set(FrameIndex{1}, 99);
    AUREA_CHECK_EQ(text::anim_param(tracks, 0, text::kPosX, .999, 0), 3.f);
    AUREA_CHECK_EQ(text::anim_param(tracks, 0, text::kPosX, 1., 0), 99.f);
}

AUREA_TEST(TextTransform, LayerAndComponentAnchorsHaveDifferentCenters) {
    TransformRig r; r.at(kScale) = ParamValue::scalar(100);
    r.evaluate();
    AUREA_CHECK_NEAR((r.matrices[0] * Vec4{10, 10, 0, 1}).x, -20, .001);
    r.layer.transform.anchor.x = 2; r.evaluate();
    AUREA_CHECK_NEAR((r.matrices[0] * Vec4{10,10,0,1}).x,20,.001);
    r.at(kAnchor) = ParamValue::scalar(1); r.evaluate();
    for (usize i = 0; i < 4; ++i) AUREA_CHECK_NEAR((r.matrices[i] * Vec4{10 + 20.f * i, 10, 0, 1}).x, 10 + 20.f * i, .001);
}

AUREA_TEST(TextTransform, EffectKeysColorsAndStackOrderUseStableEffectIds) {
    TransformRig r;
    r.at(kOverrideFill) = ParamValue::boolean(true); r.at(kFillColor) = ParamValue::color(1, 0, 0, 1);
    Track t; t.property = TrackProperty::EffectParam; t.effectIndex = 17; t.effectParamIndex = param_track_key(kOffset, 0);
    Keyframe a; a.time = FrameIndex{0}; a.value = 0; a.interp = Interpolation::Linear;
    Keyframe b = a; b.time = FrameIndex{30}; b.value = 60;
    t.keys = {a, b}; r.layer.tracks.add(t);
    r.evaluate(15.5);
    AUREA_CHECK_NEAR(r.matrices[0].col[3].x, 31, .001);
    AUREA_CHECK_NEAR(r.styles[0].fill.x, 1, .001);
    auto scale = r.layer.effects[0]; scale.id = 42; scale.params[kScale].constant = ParamValue::scalar(100);
    scale.params[kOverrideFill].constant = ParamValue::boolean(false); r.layer.effects.push_back(scale);
    r.evaluate(15); const f32 first = r.matrices[0].col[3].x;
    std::swap(r.layer.effects[0], r.layer.effects[1]); r.evaluate(15);
    AUREA_CHECK_NEAR(first - r.matrices[0].col[3].x, 30, .001);
    r.layer.effects[0].enabled = false; r.layer.effects[1].enabled = false; r.evaluate(15);
    AUREA_CHECK_NEAR(r.matrices[0].col[3].x, 0, .001);
}

AUREA_TEST(TextTransform, RandomOrderIsStableAcrossSeeksAndOverlapRemainsFinite) {
    TransformRig r; r.at(kOffset) = ParamValue::vec2(30, 0); r.at(kRangeEnd) = ParamValue::scalar(50);
    r.at(kRandomOrder) = ParamValue::boolean(true); r.at(kSeed) = ParamValue::scalar(1.25f);
    r.evaluate(30); const auto before = r.matrices;
    r.evaluate(0); r.evaluate(30);
    for (usize i = 0; i < 4; ++i) AUREA_CHECK_NEAR(before[i].col[3].x, r.matrices[i].col[3].x, .001);
    for (u32 shape = 0; shape < 3; ++shape) for (f32 ease : {-100.f, 0.f, 100.f}) {
        r.at(kShape) = ParamValue::scalar(static_cast<f32>(shape)); r.at(kEaseIn) = ParamValue::scalar(ease);
        r.at(kEaseOut) = ParamValue::scalar(ease); r.at(kOverlap) = ParamValue::scalar(1000); r.evaluate();
        for (const auto& m : r.matrices) AUREA_CHECK(std::isfinite(m.col[3].x) && m.col[3].x >= 0 && m.col[3].x <= 30);
    }
}

AUREA_TEST(TextTransform, FillAlphaFollowsRangeKeysAndEffectStackWithoutChangingStrokeOpacity) {
    TransformRig r;
    r.at(kOverrideFill) = ParamValue::boolean(true);
    r.at(kFillColor) = ParamValue::color(1, 0, 0, 0);
    r.at(kRangeEnd) = ParamValue::scalar(50);
    r.evaluate();
    const f32 fillOpacity[4] = {0, .5f, 1, 1};     // pesos 1, 0,5, 0, 0
    for (usize i = 0; i < 4; ++i) {
        AUREA_CHECK_NEAR(r.styles[i].fillOpacity, fillOpacity[i], .001);
        AUREA_CHECK_NEAR(r.styles[i].opacity, 1, .001);
    }
    auto& alpha = r.layer.tracks.get_or_create(TrackProperty::EffectParam, 17, param_track_key(kFillColor, 3));
    alpha.set(FrameIndex{0}, 0.f); alpha.set(FrameIndex{30}, 1.f);
    for (auto& k : alpha.keys) k.interp = Interpolation::Linear;
    r.evaluate(15);
    AUREA_CHECK_NEAR(r.styles[0].fillOpacity, .5, .001);
    AUREA_CHECK_NEAR(r.styles[2].fillOpacity, 1, .001);
    auto opaque = r.layer.effects[0]; opaque.id = 42;
    opaque.params[kFillColor].constant = ParamValue::color(0, 1, 0, 1);
    r.layer.effects.push_back(opaque);
    r.evaluate(0);
    AUREA_CHECK_NEAR(r.styles[0].fillOpacity, 1, .001);
    r.layer.effects[1].enabled = false; r.evaluate(0);
    AUREA_CHECK_NEAR(r.styles[0].fillOpacity, 0, .001);
}

// -----------------------------------------------------------------------------
// Fonte de reserva por glifo (beta 08/10: japonês saía em caixinhas) e a
// GUARDA de não-regressão: o texto latino tem de sair IDÊNTICO ao de antes da
// ativação da fonte de reserva — pixels, glifos/posições e contornos 3D.
// Compara duas execuções reais, sem constantes de baseline não preenchidas.
// -----------------------------------------------------------------------------
namespace {
u64 fnv_bytes(u64 h, const void* p, usize n) {
    const u8* b = static_cast<const u8*>(p);
    for (usize i = 0; i < n; ++i) { h ^= b[i]; h *= 1099511628211ull; }
    return h;
}
u64 fnv_i32(u64 h, i32 v) { return fnv_bytes(h, &v, sizeof v); }
i32 q64(f32 v) { return static_cast<i32>(std::lround(static_cast<f64>(v) * 64.0)); }
} // namespace

AUREA_TEST(Text, LatinTextIsPixelIdenticalWithBundledFallbackEnabled) {
    const std::string robotoPath = repo_font("Roboto-Regular.ttf");
    auto roboto = font_at(robotoPath.c_str());
    AUREA_CHECK(roboto != nullptr);
    if (!roboto) return;
    TextData t;
    t.content = "Aurea Editor 2026 fi AV Wq\n\xC3\x81\xC3\xA7\xC3\xA3o \xC3\xB1 \xC3\xBC \xE2\x80\x94 \xC2\xABok\xC2\xBB";
    t.size = 48.0f;
    t.tracking = 20.0f;
    t.color = Vec4{1, 1, 1, 1};
    text::set_default_font_path("");
    text::TextRaster reference;
    AUREA_CHECK(text::rasterize(*roboto, t, 1.0f, reference));
    std::vector<text::ShapedGlyph> referenceGlyphs;
    text::shaped_glyphs(*roboto, t, referenceGlyphs);
    std::vector<std::vector<Vec2>> referenceContours;
    AUREA_CHECK(text::outline(*roboto, t, referenceContours));
    const auto bundled = bundled_roboto();
    text::set_default_font_path(bundled.string());
    text::TextRaster r;
    const bool ok = text::rasterize(*roboto, t, 1.0f, r);
    u64 hr = fnv_i32(fnv_i32(1469598103934665603ull, static_cast<i32>(r.width)), static_cast<i32>(r.height));
    hr = fnv_bytes(hr, r.rgba.data(), r.rgba.size());
    std::vector<text::ShapedGlyph> g;
    text::shaped_glyphs(*roboto, t, g);
    u64 hs = 1469598103934665603ull;
    u32 fallback = 0;
    for (const auto& x : g) {
        hs = fnv_i32(fnv_i32(fnv_i32(fnv_i32(hs, static_cast<i32>(x.glyph)), static_cast<i32>(x.cluster)), q64(x.x)), q64(x.y));
        fallback += x.fallback ? 1u : 0u;
    }
    std::vector<std::vector<Vec2>> contours;
    const bool okOutline = text::outline(*roboto, t, contours);
    u64 ho = 1469598103934665603ull;
    for (const auto& c : contours) {
        ho = fnv_i32(ho, static_cast<i32>(c.size()));
        for (const Vec2& p : c) ho = fnv_i32(fnv_i32(ho, q64(p.x)), q64(p.y));
    }
    std::printf("    latino: raster %ux%u hash %016llx; shaping %zu glifos hash %016llx; contornos %zu hash %016llx\n", r.width,
                r.height, static_cast<unsigned long long>(hr), g.size(), static_cast<unsigned long long>(hs), contours.size(),
                static_cast<unsigned long long>(ho));
    AUREA_CHECK(ok && okOutline);
    AUREA_CHECK_EQ(fallback, 0u);
    AUREA_CHECK_EQ(r.width, reference.width);
    AUREA_CHECK_EQ(r.height, reference.height);
    AUREA_CHECK(r.rgba == reference.rgba);
    AUREA_CHECK_EQ(g.size(), referenceGlyphs.size());
    for (usize i = 0; i < std::min(g.size(), referenceGlyphs.size()); ++i) {
        AUREA_CHECK_EQ(g[i].glyph, referenceGlyphs[i].glyph);
        AUREA_CHECK_EQ(g[i].cluster, referenceGlyphs[i].cluster);
        AUREA_CHECK_EQ(g[i].x, referenceGlyphs[i].x);
        AUREA_CHECK_EQ(g[i].y, referenceGlyphs[i].y);
    }
    AUREA_CHECK_EQ(contours.size(), referenceContours.size());
    for (usize i = 0; i < std::min(contours.size(), referenceContours.size()); ++i) {
        AUREA_CHECK_EQ(contours[i].size(), referenceContours[i].size());
        for (usize j = 0; j < std::min(contours[i].size(), referenceContours[i].size()); ++j) {
            AUREA_CHECK_EQ(contours[i][j].x, referenceContours[i][j].x);
            AUREA_CHECK_EQ(contours[i][j].y, referenceContours[i][j].y);
        }
    }
    text::set_default_font_path("");
}

// Japonês com fonte só latina (Roboto, a padrão do app): cada caractere vem
// de uma fonte de reserva que TEM o glifo — nada de .notdef (as caixinhas do
// relato da beta) —, o raster tem tinta em toda a frase e o texto 3D tem
// contorno para cada ideograma/kana. Latim no meio continua na Roboto.
AUREA_TEST(Text, KoreanUsesTheBundledFontInsteadOfTofu) {
    const std::string robotoPath = repo_font("Roboto-Regular.ttf");
    auto roboto = font_at(robotoPath.c_str());
    AUREA_CHECK(roboto != nullptr);
    if (!roboto) return;
    const auto bundled = bundled_roboto();
    text::set_default_font_path(bundled.string());
    const std::string ko = "안녕하세요";
    const auto g = shape(*roboto, ko, 64.0f);
    u32 notdef = 0, fromFallback = 0;
    for (const auto& x : g) { notdef += x.glyph == 0 ? 1u : 0u; fromFallback += x.fallback ? 1u : 0u; }
    AUREA_CHECK_EQ(g.size(), static_cast<usize>(5));
    AUREA_CHECK_EQ(notdef, 0u);
    AUREA_CHECK_EQ(fromFallback, 5u);
}

AUREA_TEST(Text, LargeTextKeepsGeometryAndFollowsTheOutlineBetter) {
    auto font = font_at(repo_font("Roboto-Regular.ttf").c_str());
    AUREA_CHECK(font != nullptr);
    if (!font) return;
    TextData t;
    t.content = "B";   // uma letra: o quadrado do atlas de duas se sobrepõe
    t.size = 700.0f;
    text::TextRaster truth;
    AUREA_CHECK(text::rasterize(*font, t, 1.0f, truth));
    const f32 pad = truth.padding;
    text::TextLayout normal, large;
    AUREA_CHECK(text::layout_quads(*font, t, pad, normal, 0.0f));
    AUREA_CHECK(text::layout_quads(*font, t, pad, large, t.size));
    AUREA_CHECK_EQ(normal.quads.size(), large.quads.size());
    if (normal.quads.empty() || normal.quads.size() != large.quads.size()) return;
    std::vector<u8> atlas;
    (void)text::copy_glyph_atlas(atlas);
    const u32 size = text::kGlyphAtlasSize;
    const auto wrong = [&](const text::TextLayout& L) {
        u32 errors = 0;
        for (const text::GlyphQuad& q : L.quads) {
            for (u32 y = static_cast<u32>(std::max(q.y0 + 1.0f, 0.0f)); static_cast<f32>(y) + 1.0f < q.y1 && y < truth.height; ++y) {
                for (u32 x = static_cast<u32>(std::max(q.x0 + 1.0f, 0.0f)); static_cast<f32>(x) + 1.0f < q.x1 && x < truth.width; ++x) {
                    const f32 u = (q.u0 + (q.u1 - q.u0) * (x + 0.5f - q.x0) / (q.x1 - q.x0)) * size - 0.5f;
                    const f32 v = (q.v0 + (q.v1 - q.v0) * (y + 0.5f - q.y0) / (q.y1 - q.y0)) * size - 0.5f;
                    const u32 iu = static_cast<u32>(u), iv = static_cast<u32>(v);
                    const f32 fu = u - iu, fv = v - iv;
                    const auto at = [&](u32 a, u32 b) { return static_cast<f32>(atlas[static_cast<usize>(b) * size + a]); };
                    const f32 d = (at(iu, iv) * (1 - fu) + at(iu + 1, iv) * fu) * (1 - fv) + (at(iu, iv + 1) * (1 - fu) + at(iu + 1, iv + 1) * fu) * fv;
                    const bool inked = truth.rgba[(static_cast<usize>(y) * truth.width + x) * 4 + 3] > 127;
                    errors += (d > 128.0f) != inked ? 1u : 0u;
                }
            }
        }
        return errors;
    };
    const u32 before = wrong(normal), after = wrong(large);
    std::printf("(contorno errado: %u -> %u px) ", before, after);
    AUREA_CHECK(after < before);
    for (usize i = 0; i < normal.quads.size(); ++i) {
        const text::GlyphQuad& a = normal.quads[i];
        const text::GlyphQuad& b = large.quads[i];
        AUREA_CHECK_NEAR(a.penX, b.penX, 1e-3f);
        AUREA_CHECK_NEAR(a.k, b.k, 1e-5f);
        AUREA_CHECK_NEAR(a.x0, b.x0, a.k);
        AUREA_CHECK_NEAR(a.x1, b.x1, a.k);
    }
}

// Relato da beta (05/12, "as bordas do texto parecem carcomidas"): o atlas
// guardava a distância linear (8 níveis por px da base, 2,7 por texel no nível
// 3×) e a letra ampliada ondulava em degraus do tamanho do texel. A
// codificação em trechos dá ≥ 3× mais níveis perto da borda, continua
// simétrica em 128 e ainda cobre o alcance inteiro do contorno.
AUREA_TEST(Text, GlyphAtlasDistanceEncodingIsFineAtTheEdgeAndCoversTheSpread) {
    AUREA_CHECK_NEAR(text::encode_glyph_distance(0.0f), 128.0f, 1e-6f);
    AUREA_CHECK_NEAR(text::encode_glyph_distance(text::kGlyphSpread), 255.0f, 1e-3f);
    AUREA_CHECK_NEAR(text::encode_glyph_distance(-text::kGlyphSpread), 1.0f, 1e-3f);
    AUREA_CHECK(text::kGlyphOuterSlope > 3.0f);
    f32 worst = 0.0f, prev = -1.0f;
    bool monotonic = true;
    for (int i = -1600; i <= 1600; ++i) {
        const f32 d = static_cast<f32>(i) * 0.01f;
        const f32 v = text::encode_glyph_distance(d);
        monotonic = monotonic && v > prev;
        prev = v;
        worst = std::max(worst, std::fabs(text::decode_glyph_distance(v) - d));
    }
    AUREA_CHECK(monotonic);
    AUREA_CHECK(worst < 1e-3f);
    // Um nível de 8 bits perto da borda vale ≤ 1/3 do que valia (1/8 px da base).
    const f32 step = text::decode_glyph_distance(129.0f) - text::decode_glyph_distance(128.0f);
    AUREA_CHECK(step <= (1.0f / text::kGlyphDistScale) / 3.0f + 1e-6f);
    // O atlas de verdade (nível 3×): a célula do "O" grande decodifica em
    // miolo, vazio e uma faixa de borda.
    auto font = font_at(repo_font("Roboto-Regular.ttf").c_str());
    AUREA_CHECK(font != nullptr);
    if (!font) return;
    TextData t;
    t.content = "O";
    t.size = 400.0f;
    text::TextLayout L;
    AUREA_CHECK(text::layout_quads(*font, t, 4.0f, L, t.size));
    AUREA_CHECK(!L.quads.empty());
    if (L.quads.empty()) return;
    std::vector<u8> atlas;
    (void)text::copy_glyph_atlas(atlas);
    const text::GlyphQuad& q = L.quads.front();
    const u32 size = text::kGlyphAtlasSize;
    const u32 x0 = static_cast<u32>(q.u0 * size + 0.5f), x1 = static_cast<u32>(q.u1 * size + 0.5f);
    const u32 y0 = static_cast<u32>(q.v0 * size + 0.5f), y1 = static_cast<u32>(q.v1 * size + 0.5f);
    u32 inside = 0, outside = 0, edge = 0;
    for (u32 y = y0; y < y1; ++y)
        for (u32 x = x0; x < x1; ++x) {
            const f32 d = text::decode_glyph_distance(static_cast<f32>(atlas[static_cast<usize>(y) * size + x]));
            if (d > 0.5f) ++inside; else if (d < -0.5f) ++outside; else ++edge;
        }
    std::printf("(atlas do O: %u dentro, %u fora, %u na borda) ", inside, outside, edge);
    AUREA_CHECK(inside > 0 && outside > 0 && edge > 0);
}

AUREA_TEST(Text, JapaneseFallsBackPerGlyphInsteadOfTofu) {
    const std::string robotoPath = repo_font("Roboto-Regular.ttf");
    auto roboto = font_at(robotoPath.c_str());
    AUREA_CHECK(roboto != nullptr);
    if (!roboto) return;
    const auto bundled = bundled_roboto();
    const auto jpFont = text::Font::load((bundled.parent_path() / "NotoSansJP-Regular.otf").string().c_str());
    AUREA_CHECK(jpFont != nullptr);
    if (!jpFont) return;
    text::set_default_font_path(bundled.string());
    // "Aurea こんにちは世界 2026": 0-4 latim, 5 espaço, 6-12 japonês, 13 espaço, 14-17 dígitos.
    const std::string jp = "Aurea \xE3\x81\x93\xE3\x82\x93\xE3\x81\xAB\xE3\x81\xA1\xE3\x81\xAF\xE4\xB8\x96\xE7\x95\x8C 2026";
    const auto g = shape(*roboto, jp, 64.0f);
    u32 notdef = 0, fromFallback = 0, latinFallback = 0;
    for (const auto& x : g) {
        notdef += x.glyph == 0 ? 1u : 0u;
        if (x.cluster >= 6 && x.cluster <= 12) fromFallback += x.fallback ? 1u : 0u;
        if (x.cluster <= 4) latinFallback += x.fallback ? 1u : 0u;
    }
    TextData t;
    t.content = jp;
    t.size = 64.0f;
    t.color = Vec4{1, 1, 1, 1};
    text::TextRaster r;
    const bool ok = text::rasterize(*roboto, t, 1.0f, r);
    // Tinta por coluna: cada um dos 7 caracteres japoneses ocupa ~64 px; a
    // faixa deles tem de ter tinta (um .notdef da Roboto é um retângulo vazio).
    u64 lit = 0;
    for (usize i = 3; i < r.rgba.size(); i += 4) lit += r.rgba[i] > 128 ? 1u : 0u;
    std::vector<std::vector<Vec2>> contours;
    const bool okOutline = text::outline(*roboto, t, contours);
    std::printf("    japones: %zu glifos, %u .notdef, %u de 7 da reserva, latim na reserva %u; raster %ux%u %llu px; %zu contornos\n",
                g.size(), notdef, fromFallback, latinFallback, r.width, r.height, static_cast<unsigned long long>(lit), contours.size());
    AUREA_CHECK_EQ(notdef, 0u);
    AUREA_CHECK_EQ(fromFallback, 7u);
    AUREA_CHECK_EQ(latinFallback, 0u);
    AUREA_CHECK(ok && lit > 3000);
    AUREA_CHECK(okOutline && contours.size() > 30);
    text::set_default_font_path("");
}

// #7 (0.4.4): "letras do texto somem depois de exportar; trocar a fonte e voltar
// resolve". O atlas de glifos é um só no processo, mas o renderer da prévia e o
// do export têm cada um a sua textura. O `dirty` era um flag global apagado por
// quem subia primeiro: glifos rasterizados durante o export iam só para a
// textura do export e a prévia nunca os recebia. Agora cada consumidor compara
// a revisão do atlas com a que já subiu.
AUREA_TEST(Text, GlyphAtlasRevisionIsPerConsumerAndFontKeysAreNotReused) {
    const std::string robotoPath = repo_font("Roboto-Regular.ttf");
    auto roboto = font_at(robotoPath.c_str());
    AUREA_CHECK(roboto != nullptr);
    if (!roboto) return;
    constexpr u32 S = text::kGlyphAtlasSize;
    std::vector<u8> preview, exported;
    const u64 previewRev = text::copy_glyph_atlas(preview);   // a prévia subiu tudo até aqui
    // Fonte recém-carregada: os glifos dela ainda não estão no atlas — só o
    // "export" os desenha.
    auto fresh = font_at(robotoPath.c_str());
    AUREA_CHECK(fresh != nullptr);
    if (!fresh) return;
    TextData t;
    t.content = "Aurea";
    t.size = 64.0f;
    text::TextLayout L;
    AUREA_CHECK(text::layout_quads(*fresh, t, 2, L));
    // O export sobe primeiro (o caminho antigo ainda chamava glyph_atlas_clean).
    const u64 exportRev = text::copy_glyph_atlas(exported);
    text::glyph_atlas_clean();
    AUREA_CHECK(exportRev > previewRev);
    // A prévia continua atrás e tem de subir de novo, com a tinta dos glifos novos.
    AUREA_CHECK(text::glyph_atlas_revision() != previewRev);
    const u64 previewRev2 = text::copy_glyph_atlas(preview);
    AUREA_CHECK_EQ(previewRev2, exportRev);
    auto ink = [&](const std::vector<u8>& px, const text::GlyphQuad& q) {
        const u32 x0 = static_cast<u32>(q.u0 * S + 0.5f), x1 = static_cast<u32>(q.u1 * S + 0.5f);
        const u32 y0 = static_cast<u32>(q.v0 * S + 0.5f), y1 = static_cast<u32>(q.v1 * S + 0.5f);
        u32 n = 0;
        for (u32 y = y0; y < y1 && y < S; ++y)
            for (u32 x = x0; x < x1 && x < S; ++x) n += px[static_cast<usize>(y) * S + x] > 128 ? 1u : 0u;
        return n;
    };
    u32 glyphsWithInk = 0;
    for (const auto& q : L.quads) glyphsWithInk += ink(preview, q) > 0 ? 1u : 0u;
    // Sem glifo novo a revisão não muda: em regime nenhum renderer sobe o atlas.
    text::TextLayout again;
    AUREA_CHECK(text::layout_quads(*fresh, t, 2, again));
    const u64 steadyRev = text::glyph_atlas_revision();
    std::printf("    atlas: revisao previa %llu -> export %llu, previa recopiou %llu; %u de %zu glifos com tinta; regime %llu\n",
                static_cast<unsigned long long>(previewRev), static_cast<unsigned long long>(exportRev),
                static_cast<unsigned long long>(previewRev2), glyphsWithInk, L.quads.size(),
                static_cast<unsigned long long>(steadyRev));
    AUREA_CHECK(!L.quads.empty() && glyphsWithInk == L.quads.size());
    AUREA_CHECK_EQ(steadyRev, exportRev);

    // A chave do atlas era o endereço da fonte: uma fonte solta e outra no mesmo
    // endereço herdavam os glifos (e as entradas vazias) da anterior.
    auto arialRef = font_at("C:/Windows/Fonts/arial.ttf");
    if (!arialRef) return;
    TextData w;
    w.content = "Wg";
    w.size = 64.0f;
    auto extents = [&](const text::Font& f) {
        std::vector<std::pair<long, long>> e;
        text::TextLayout X;
        if (text::layout_quads(f, w, 2, X))
            for (const auto& q : X.quads) e.emplace_back(std::lround((q.u1 - q.u0) * S), std::lround((q.v1 - q.v0) * S));
        return e;
    };
    const auto refRoboto = extents(*roboto), refArial = extents(*arialRef);
    AUREA_CHECK(!refRoboto.empty() && !refArial.empty());
    for (int i = 0; i < 8; ++i) {
        const bool useArial = (i & 1) != 0;
        auto tmp = font_at(useArial ? "C:/Windows/Fonts/arial.ttf" : robotoPath.c_str());
        AUREA_CHECK(tmp != nullptr);
        if (!tmp) continue;
        AUREA_CHECK(extents(*tmp) == (useArial ? refArial : refRoboto));
    }
}

// Fonte importada é arquivo de fora: truncada, com bytes trocados ou com glifo
// composto que aponta para si mesmo. O pior aceitável é desenhar errado.
AUREA_TEST(Text, CorruptFontsNeverReadOutsideTheFile) {
    namespace fs = std::filesystem;
    const fs::path fonts = fs::path(__FILE__).parent_path().parent_path() / "platform/ios/app/Fonts";
    const fs::path dir = fs::temp_directory_path() / "aurea_fontes_corrompidas";
    std::error_code ec;
    fs::create_directories(dir, ec);
    u32 seed = 12345, tried = 0, opened = 0;
    auto rnd = [&seed] { seed = seed * 1664525u + 1013904223u; return seed >> 8; };
    auto exercise = [&](const std::vector<u8>& bytes) {
        const fs::path file = dir / ("f" + std::to_string(tried++) + ".ttf");
        if (std::FILE* f = std::fopen(file.string().c_str(), "wb")) {
            (void)std::fwrite(bytes.data(), 1, bytes.size(), f);
            std::fclose(f);
        }
        if (auto font = text::Font::load(file.string())) {
            ++opened;
            TextData t;
            t.content = "Ag\xC3\xA9\xC3\xA3 fi 12\n\xE6\x97\xA5\xF0\x9F\x98\x80";
            t.size = 40;
            text::TextLayout out;
            (void)text::layout_quads(*font, t, 2, out);
            text::TextRaster raster;
            (void)text::rasterize(*font, t, 1.0f, raster);
            std::vector<text::ShapedGlyph> glyphs;
            (void)text::shaped_glyphs(*font, t, glyphs);
        }
        fs::remove(file, ec);
    };
    for (const char* name : {"Roboto-Regular.ttf", "GreatVibes-Regular.ttf", "NotoSansKR-Hangul.otf"}) {
        std::vector<u8> good;
        if (std::FILE* f = std::fopen((fonts / name).string().c_str(), "rb")) {
            u8 buffer[65536];
            for (usize n; (n = std::fread(buffer, 1, sizeof(buffer), f)) > 0;) good.insert(good.end(), buffer, buffer + n);
            std::fclose(f);
        }
        if (good.size() < 1024) continue;
        for (const usize size : {usize{0}, usize{3}, usize{12}, usize{300}, good.size() / 4, good.size() / 2, good.size() - 7})
            exercise(std::vector<u8>(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(size)));
        const u32 tables = good[4] * 256u + good[5];
        for (u32 round = 0; round < 60; ++round) {
            std::vector<u8> bad = good;
            if (round % 3 == 0) {
                bad[12 + rnd() % (tables * 16)] = static_cast<u8>(rnd());   // diretório de tabelas
            } else {
                // Alguns bytes dentro de UMA tabela (cmap, glyf, loca, CFF, hmtx, head…).
                const u8* row = &good[12 + (rnd() % tables) * 16];
                const usize at = (usize{row[8]} << 24) | (usize{row[9]} << 16) | (usize{row[10]} << 8) | row[11];
                const usize len = (usize{row[12]} << 24) | (usize{row[13]} << 16) | (usize{row[14]} << 8) | row[15];
                if (!len || at + len > bad.size()) continue;
                const usize span = round % 3 == 1 ? std::min<usize>(len, 64) : len;
                for (u32 k = 0; k < 12; ++k) bad[at + rnd() % span] = round & 1 ? 0xFF : static_cast<u8>(rnd());
            }
            exercise(bad);
        }
    }
    // Composto recursivo: o glifo do 'A' vira um composto de uma parte só, ele mesmo.
    {
        std::vector<u8> bytes;
        if (std::FILE* f = std::fopen((fonts / "Roboto-Regular.ttf").string().c_str(), "rb")) {
            u8 buffer[65536];
            for (usize n; (n = std::fread(buffer, 1, sizeof(buffer), f)) > 0;) bytes.insert(bytes.end(), buffer, buffer + n);
            std::fclose(f);
        }
        auto be = [&bytes](usize at, u32 n) { usize v = 0; for (u32 k = 0; k < n; ++k) v = v << 8 | bytes[at + k]; return v; };
        usize head = 0, loca = 0, glyf = 0;
        for (usize i = 0; bytes.size() > 1024 && i < be(4, 2); ++i) {
            const usize row = 12 + i * 16;
            if (!std::memcmp(&bytes[row], "head", 4)) head = be(row + 8, 4);
            if (!std::memcmp(&bytes[row], "loca", 4)) loca = be(row + 8, 4);
            if (!std::memcmp(&bytes[row], "glyf", 4)) glyf = be(row + 8, 4);
        }
        auto font = text::Font::load((fonts / "Roboto-Regular.ttf").string());
        const auto a = font ? shape(*font, "A") : std::vector<text::ShapedGlyph>{};
        AUREA_CHECK(head && loca && glyf && a.size() == 1);
        if (head && loca && glyf && a.size() == 1) {
            const usize id = a[0].glyph;
            const usize at = glyf + (be(head + 50, 2) ? be(loca + id * 4, 4) : be(loca + id * 2, 2) * 2);
            const u8 self[] = {0xFF, 0xFF, 0, 0, 0, 0, 2, 0, 2, 0, 0, 2, static_cast<u8>(id >> 8), static_cast<u8>(id), 0, 0};
            std::memcpy(&bytes[at], self, sizeof(self));
            exercise(bytes);
        }
    }
    std::printf("(%u arquivos, %u abriram) ", tried, opened);
    AUREA_CHECK(tried > 100 && opened > 0);
    fs::remove_all(dir, ec);
}

AUREA_TEST(Text, LongParagraphInABoxBreaksFastAndInsideTheBox) {
    // Um parágrafo sem quebras (roteiro colado) numa caixa: a quebra somava a linha do começo a
    // cada letra de cada palavra e a tela parava por segundos.
    auto f = text::Font::load(bundled_roboto().string());
    if (!f) return;
    TextData t;
    for (u32 i = 0; i < 700; ++i) t.content += i % 7 ? "palavra " : "ab ";
    t.size = 20;
    t.boxMode = 1;
    t.box.w = 4000;
    text::TextLayout out;
    const auto t0 = std::chrono::steady_clock::now();
    AUREA_CHECK(text::layout_quads(*f, t, 0, out));
    const f64 ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
    f32 right = 0;
    for (const auto& q : out.quads) right = std::max(right, q.penX + q.advance);
    std::printf("(%zu glifos, %u linhas, %.1f ms) ", out.quads.size(), out.lines, ms);
    AUREA_CHECK(out.lines >= 10 && right <= 4000.5f);
    AUREA_CHECK(ms < 2000.0);
}
