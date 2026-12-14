// =============================================================================
//  Biblioteca de edits (1.2.0): o edit de LETRA "Tipografia" sobre uma música.
//  As palavras vêm da transcrição (Whisper, segundos da mídia); as regras
//  puras (frases, destaque, fundo) estão em autoedit/LyricEdit.hpp. Aqui elas
//  viram uma composição "<música> — <edit>" posta sobre a música, com:
//   - "Fundo" preto parado e "Fundo claro" com a opacidade sorteada a cada
//     quadro (o tremor do fundo claro da referência);
//   - uma camada de texto por estado da frase (cada palavra que entra), na
//     cor inversa do fundo, centrada;
//   - o destaque numa camada própria, embaixo da frase pequena, com o zoom de
//     entrada quando a cursiva completa.
//  Tudo editável na timeline; um passo de desfazer.
// =============================================================================
#include "aurea/Engine.hpp"
#include "aurea/autoedit/LyricEdit.hpp"
#include "aurea/text/FontManager.hpp"
#include "aurea/text/Text.hpp"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <set>

namespace aurea {

namespace {
namespace lyr = autoedit::lyric;

const json::Value* lfield(const json::Value& v, const char* key) { return v.is_object() ? v.get(key) : nullptr; }
f64 lnum(const json::Value* v, f64 def) { return v && v->is_number() && std::isfinite(v->number) ? v->number : def; }
std::string lstr(const json::Value* v) { return v && v->is_string() ? v->string : std::string{}; }

std::string lyric_error(const char* code, const std::string& message) {
    json::Writer w;
    w.begin_object().key("ok").value(false).key("error").value(code).key("message").value(message).end_object();
    return w.str();
}


/// O mesmo sorteio das regras (splitmix64), para o tremor do fundo claro.
f32 flicker(u64 x) {
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    x ^= x >> 31;
    return static_cast<f32>(static_cast<f64>(x >> 11) * (1.0 / 9007199254740992.0));
}

TextData lyric_text(const lyr::LookSpec& spec, const std::string& content, f32 shortSide, Vec4 color) {
    TextData t;
    t.content = content;
    t.fontFamily = spec.family;
    t.fontWeight = spec.weight;
    t.fontItalic = spec.italic;
    t.size = spec.size * shortSide;
    t.tracking = spec.tracking;
    t.color = color;
    t.alignment = 1;
    t.lineHeight = 1.15f;
    t.autoSize = true;
    t.boxMode = 0;
    return t;
}

} // namespace

std::string Engine::lyric_edit(u64 audioLayer, const std::string& requestJson) noexcept {
    json::Value req;
    if (requestJson.size() > 8u * 1024 * 1024 || !json::parse(requestJson, req) || !req.is_object())
        return lyric_error("request", "pedido invalido");
    const std::string editId = lyr::resolve_edit(lstr(lfield(req, "edit")));
    const std::string langCode = lstr(lfield(req, "language"));
    const auto lang = autoedit::language_of(langCode.empty() ? "pt" : langCode);
    const u32 seed = static_cast<u32>(lnum(lfield(req, "seed"), 1.0));
    std::string editLabel = lstr(lfield(req, "label"));
    if (editLabel.empty() || editLabel.size() > 128) editLabel = "Tipografia";
    std::vector<autoedit::Word> words;
    if (const auto* list = lfield(req, "words"); list && list->is_array()) {
        for (const auto& w : list->array) {
            const std::string t = lstr(lfield(w, "text"));
            const f64 a = lnum(lfield(w, "start"), -1), b = lnum(lfield(w, "end"), -1);
            if (t.empty() || a < 0 || b < a || t.size() > 256) continue;
            words.push_back({t, a, b});
        }
    }
    // Letra colada (a letra ou a tradução): as palavras dela no tempo das ouvidas.
    const std::string pasted = lstr(lfield(req, "lyrics"));
    if (!pasted.empty() && pasted.size() < 64 * 1024) words = lyr::retime_pasted_lyrics(words, pasted);
    const lyr::Plan plan = lyr::plan_tipografia(words, lang, seed);
    if (plan.states.empty()) return lyric_error("words", "nenhuma palavra cantada");

    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    Composition* comp = project_ ? current_composition() : nullptr;
    if (!comp) return lyric_error("project", "nenhum projeto aberto");
    const Layer* src = comp->layer(LayerId::unpack(audioLayer));
    if (!src || (src->kind != LayerKind::Audio && src->kind != LayerKind::Video)) return lyric_error("layer", "escolha uma musica");
    if (src->locked) return lyric_error("locked", "camada bloqueada");
    const f64 fps = comp->fps();
    const u32 W = comp->width(), H = comp->height();
    const f32 shortSide = static_cast<f32>(std::min(W, H));
    // Segundo da mídia → quadro da timeline (a mesma conta das legendas).
    const i64 s0 = src->start.value, s1 = std::max(src->start.value + 1, src->end.value);
    std::vector<f64> srcSec(static_cast<usize>(s1 - s0));
    for (i64 f = s0; f < s1; ++f) srcSec[static_cast<usize>(f - s0)] = src->source_frame(FrameIndex{f}) / fps;
    const bool monotonic = std::is_sorted(srcSec.begin(), srcSec.end());
    const f64 half = 0.5 / fps;
    auto frame_of = [&](f64 sec) -> i64 {
        if (monotonic) {
            const auto it = std::lower_bound(srcSec.begin(), srcSec.end(), sec, [half](f64 v, f64 target) { return v + half < target; });
            return it == srcSec.end() ? s1 : s0 + static_cast<i64>(it - srcSec.begin());
        }
        for (usize i = 0; i < srcSec.size(); ++i) if (srcSec[i] + half >= sec) return s0 + static_cast<i64>(i);
        return s1;
    };
    struct Span { usize state; i64 a, b; };
    std::vector<Span> spans;
    for (usize i = 0; i < plan.states.size(); ++i) {
        const i64 a = frame_of(plan.states[i].start) - s0, b = frame_of(plan.states[i].end) - s0;
        if (b > a && a < s1 - s0) spans.push_back({i, std::max<i64>(0, a), std::min(b, s1 - s0)});
    }
    if (spans.empty()) return lyric_error("words", "a letra fica fora do trecho da musica");
    const std::string baseName = src->name.empty() ? std::string("Musica") : src->name;

    Timeline& tl = project_->timeline();
    const CompositionId parentId = tl.current();
    history_.before_mutation(*comp, parentId, "edit de letra");
    bump_model_revision_locked();
    const std::string label = baseName + " \xE2\x80\x94 " + editLabel;
    const i64 frames = s1 - s0;
    const CompositionId cid = tl.create_composition(label, W, H, fps);
    Composition* child = cid.valid() ? tl.composition(cid) : nullptr;
    comp = tl.composition(parentId);
    if (!child || !comp) return lyric_error("memory", "composicao nao criada");
    child->set_duration(FrameIndex{frames});
    child->set_transparent_background(true);
    child->set_nesting_depth(comp->nesting_depth() + 1);
    child->environment() = comp->environment();
    child->environment().showBackground = false;
    const f32 Wf = static_cast<f32>(W), Hf = static_cast<f32>(H);
    auto full_shape = [&](const char* name, Vec4 color) -> Layer* {
        const LayerId id = child->add_layer(LayerKind::Shape, name);
        Layer* l = child->layer(id);
        if (!l) return nullptr;
        l->shape.shapeType = 0;
        l->shape.bounds = Rect{0.0f, 0.0f, Wf, Hf};
        l->shape.fillColor = color;
        l->shape.filled = true;
        l->transform.anchor = Vec3{Wf * 0.5f, Hf * 0.5f, 0.0f};
        l->transform.position = Vec3{Wf * 0.5f, Hf * 0.5f, 0.0f};
        l->start = FrameIndex{0};
        l->end = FrameIndex{frames};
        return l;
    };
    (void)full_shape("Fundo", Vec4{0.0f, 0.0f, 0.0f, 1.0f});
    // Fundo claro: branco com a opacidade sorteada a cada quadro (o cinza da
    // referência em sRGB, sobre o preto); 0 nos estados de fundo preto.
    u32 lightFrames = 0;
    if (Layer* light = full_shape("Fundo claro", Vec4{1.0f, 1.0f, 1.0f, 1.0f})) {
        Track& op = light->tracks.get_or_create(TrackProperty::Opacity);
        bool wasDark = false;
        i64 cursor = 0;
        op.set(FrameIndex{0}, 0.0f, Interpolation::Hold);
        for (const Span& sp : spans) {
            const auto& st = plan.states[sp.state];
            if (sp.a > cursor && !wasDark) { op.set(FrameIndex{cursor}, 0.0f, Interpolation::Hold); wasDark = true; }
            if (!st.light) {
                if (!wasDark || sp.a == 0) op.set(FrameIndex{sp.a}, 0.0f, Interpolation::Hold);
                wasDark = true;
            } else {
                for (i64 f = sp.a; f < sp.b; ++f) {
                    const f32 g = lyr::kLightMin + (lyr::kLightMax - lyr::kLightMin) * flicker(static_cast<u64>(seed) * 7919ull + static_cast<u64>(f));
                    op.set(FrameIndex{f}, g, Interpolation::Hold);   // a opacidade sobre o preto já é o cinza na tela
                    ++lightFrames;
                }
                wasDark = false;
            }
            cursor = sp.b;
        }
        if (cursor < frames) op.set(FrameIndex{cursor}, 0.0f, Interpolation::Hold);
    }
    // Texto: um estado por camada, centrado; o destaque embaixo da frase pequena.
    std::set<std::string> missing, families;
    for (const auto& e : text::FontManager::instance().list()) families.insert(e.family);
    auto font_ok = [&](const TextData& t) { if (!families.count(t.fontFamily)) missing.insert(t.fontFamily); };
    auto place_text = [&](const std::string& name, TextData t, f32 cy, i64 a, i64 b) -> Layer* {
        if (t.content.empty() || b <= a) return nullptr;
        // Linha larga demais encolhe para caber em 88 % da largura.
        if (const auto font = text::FontManager::instance().font_for(t)) {
            const text::TextExtent ext = text::measure(*font, t);
            if (ext.width > 0.88f * Wf && ext.width > 0.0f) t.size *= 0.88f * Wf / ext.width;
        }
        font_ok(t);
        const LayerId id = child->add_layer(LayerKind::Text, name);
        Layer* l = child->layer(id);
        if (!l) return nullptr;
        l->start = FrameIndex{a};
        l->end = FrameIndex{b};
        l->text = std::move(t);
        recenter_text(*l);
        l->transform.position = Vec3{Wf * 0.5f, Hf * cy, 0.0f};
        return l;
    };
    u32 textLayers = 0, heroes = 0, punches = 0;
    std::set<u32> phrases;
    for (const Span& sp : spans) {
        const auto& st = plan.states[sp.state];
        const f32 ink = st.light ? lyr::kInkOnLight : lyr::kInkOnDark;
        const Vec4 color{ink, ink, ink, 1.0f};   // a cor do texto é a da tela (medido: 0,8 → 204)
        phrases.insert(st.phrase_index);
        // Frase pequena por cima do destaque (medido: "era dezembro" encostada no
        // alto da cursiva); com mais de uma linha, a frase sobe e o destaque desce.
        const f32 lines = static_cast<f32>(1 + std::count(st.phrase.begin(), st.phrase.end(), '\n'));
        const f32 lineH = lyr::look_spec(st.look).size * shortSide * 1.15f / Hf;
        f32 phraseY = 0.5f, heroY = 0.5f;
        switch (st.heroKind) {
        case lyr::HeroKind::Script: phraseY = 0.44f; heroY = 0.55f; break;
        case lyr::HeroKind::Block: phraseY = 0.45f; heroY = 0.56f; break;
        case lyr::HeroKind::SerifCaps: phraseY = 0.45f; heroY = 0.56f; break;
        case lyr::HeroKind::None: break;
        }
        if (st.heroKind != lyr::HeroKind::None && lines > 1.0f) {
            phraseY -= 0.5f * (lines - 1.0f) * lineH;
            if (st.heroKind == lyr::HeroKind::Script) heroY += 0.25f * (lines - 1.0f) * lineH;
        }
        if (st.heroKind != lyr::HeroKind::None && !st.hero.empty()) {
            if (Layer* h = place_text(st.hero, lyric_text(lyr::hero_spec(st.heroKind), st.hero, shortSide, color), heroY, sp.a, sp.b)) {
                ++textLayers;
                if (st.punch) {
                    // A cursiva completa entra enorme e encolhe para o tamanho em 3 quadros.
                    const i64 d = std::min<i64>(lyr::kPunchFrames, std::max<i64>(1, sp.b - sp.a - 1));
                    for (TrackProperty p : {TrackProperty::ScaleX, TrackProperty::ScaleY}) {
                        Track& t = h->tracks.get_or_create(p);
                        t.set(FrameIndex{0}, lyr::kPunchFrom, Interpolation::Bezier);
                        t.set_interpolation(FrameIndex{0}, Interpolation::Bezier, 0.1f, 0.8f, 0.3f, 1.0f, 1);
                        t.set(FrameIndex{d}, 1.0f, Interpolation::Hold);
                    }
                    ++punches;
                }
                if (st.punch || st.heroKind != lyr::HeroKind::Script) ++heroes;
            }
        }
        if (!st.phrase.empty()) {
            std::string name = st.phrase;
            std::replace(name.begin(), name.end(), '\n', ' ');
            if (place_text(name, lyric_text(lyr::look_spec(st.look), st.phrase, shortSide, color), phraseY, sp.a, sp.b)) ++textLayers;
        }
    }
    child->rebuild_draw_order();
    // A camada do edit por cima de tudo, no tempo da música.
    const LayerId pl = comp->add_layer(LayerKind::Composition, label);
    Layer* p = comp->layer(pl);
    if (!p) return lyric_error("memory", "camada nao criada");
    p->nested.composition = cid;
    p->start = FrameIndex{s0};
    p->end = FrameIndex{s1};
    p->offset = FrameIndex{0};
    p->transform.anchor = Vec3{Wf * 0.5f, Hf * 0.5f, 0.0f};
    p->transform.position = Vec3{Wf * 0.5f, Hf * 0.5f, 0.0f};
    comp->rebuild_draw_order();
    selection_.assign(1, pl.pack());
    configure_playback_locked(comp);
    project_->mark_dirty();
    request_render();

    json::Writer w;
    w.begin_object().key("ok").value(true).key("layer").value(static_cast<i64>(pl.pack())).key("composition").value(label);
    w.key("edit").value(editId).key("words").value(static_cast<u32>(words.size()));
    w.key("states").value(static_cast<u32>(spans.size())).key("phrases").value(static_cast<u32>(phrases.size()));
    w.key("textLayers").value(textLayers).key("heroes").value(heroes).key("punches").value(punches);
    w.key("lightFrames").value(lightFrames).key("missingFonts").begin_array();
    for (const auto& f : missing) w.value(f);
    w.end_array().end_object();
    return w.str();
}

} // namespace aurea
