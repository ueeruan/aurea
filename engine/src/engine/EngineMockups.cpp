// =============================================================================
//  Modelos do editor (01/2027): monta, no projeto aberto, o grupo de camadas de
//  um modelo de `assets/mockups/modelos.txt` e cuida da ficha dele.
//
//  O que fica vivo:
//   - a ENTRADA e a SAÍDA são animadores da camada do grupo com expressão no
//     tempo dela (inPoint/outPoint): aparar ou mover o grupo leva as duas junto;
//   - a MÚSICA é uma ligação (MockupData): music(...) procura, a cada quadro, o
//     trecho de som que toca por cima do grupo e faz a conta do vídeo e do
//     mixer (Layer::source_frame_f). Corte, velocidade, reverso e curva de tempo
//     valem sem keyframe nenhum;
//   - o som vem de uma tabela pronta por instante da FONTE (MusicEnvelope):
//     tocar, arrastar e exportar leem o mesmo número.
// =============================================================================
#include "aurea/Engine.hpp"
#include "aurea/audio/MusicEnvelope.hpp"
#include "aurea/expr/Expression.hpp"
#include "aurea/project/Mockups.hpp"
#include "aurea/text/FontManager.hpp"
#include "aurea/text/Text.hpp"
#include "aurea/timeline/LayerAnimator.hpp"
#include "aurea/vector/Vector.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <mutex>

namespace aurea {

// =============================================================================
// O som das músicas ligadas
// =============================================================================

struct Engine::MockupState {
    struct Info { audio::AudioAssetRef ref; f64 seconds = 0.0; };
    std::mutex mutex;
    std::vector<std::pair<u64, Info>> assets;
    u64 prepared = 0;                        ///< ordem do último congelamento
    std::unique_ptr<audio::MusicEnvelopeCache> envelopes;

    void remember(u64 asset, const Info& info) {
        std::lock_guard<std::mutex> lock(mutex);
        for (auto& [k, v] : assets) if (k == asset) { v = info; return; }
        assets.emplace_back(asset, info);
    }
    bool find(u64 asset, Info& out) {
        std::lock_guard<std::mutex> lock(mutex);
        for (const auto& [k, v] : assets) if (k == asset) { out = v; return true; }
        return false;
    }
};

namespace {
using mockup::MusicPoint;

std::mutex g_stateMutex;
std::vector<std::weak_ptr<void>> g_states;   // MockupState (o tipo é privado do Engine)
std::atomic<u64> g_epoch{1};

const json::Value* field(const json::Value& v, const char* k) { return v.is_object() ? v.get(k) : nullptr; }
f64 num(const json::Value* v, f64 def) { return v && v->is_number() && std::isfinite(v->number) ? v->number : def; }
std::string str(const json::Value* v) { return v && v->is_string() ? v->string : std::string{}; }
u64 id_of(const json::Value* v) { const f64 n = num(v, 0.0); return n > 0.0 && n < 9.0e15 ? static_cast<u64>(n) : 0; }

std::string fail(const char* code, const std::string& message) {
    json::Writer w;
    w.begin_object().key("ok").value(false).key("error").value(code).key("message").value(message).end_object();
    return w.str();
}

f64 fps_of(const Composition& c) { return c.fps() > 0.0 ? c.fps() : 30.0; }

/// Quadro de fora em que a camada do grupo mostra o quadro `inner` de dentro
/// (a volta de source_frame_f, já na taxa de fora).
f64 outer_time(const Layer& g, f64 inner) {
    if (!g.source_time_varies()) {
        const f64 speed = std::fabs(g.speed) > 1e-6f ? static_cast<f64>(g.speed) : 1.0;
        const f64 elapsed = (inner - static_cast<f64>(g.offset.value)) / speed;
        return g.reversed ? static_cast<f64>(g.end.value - 1) - elapsed : static_cast<f64>(g.start.value) + elapsed;
    }
    f64 best = static_cast<f64>(g.start.value), error = 1e18;
    const i64 last = std::min<i64>(g.end.value, g.start.value + 200000);
    for (i64 t = g.start.value; t < last; ++t) {
        const f64 e = std::fabs(g.source_frame_f(static_cast<f64>(t)) - inner);
        if (e < error - 1e-9) { error = e; best = static_cast<f64>(t); }
    }
    return best;
}

bool sounds(const Layer& l) { return l.kind == LayerKind::Audio || l.kind == LayerKind::Video; }

/// O trecho de música que vale no quadro `frame` da composição `child`.
MusicPoint resolve_music(const Timeline& tl, const Composition& child, f64 frame) {
    MusicPoint out;
    const MockupData* data = child.mockup().get();
    if (!data || !data->musicAsset.valid()) return out;
    const Composition* at = &child;
    f64 t = frame;
    AssetId asset = data->musicAsset;
    if (const Composition* home = tl.composition(data->musicComp))
        if (const Layer* l = home->layer(data->musicLayer); l && sounds(*l) && l->source.valid()) asset = l->source;   // mídia trocada na camada
    out.asset = asset.pack();
    for (u32 level = 0; level < 16; ++level) {
        const Layer* inside = nullptr;
        const Layer* before = nullptr;
        const Layer* after = nullptr;
        bool chosen = false;
        for (u32 i = 0; i < at->order().size(); ++i) {
            const LayerId id = at->order().at(i);
            const Layer* l = at->layer(id);
            if (!l || !sounds(*l) || l->source != asset || l->end <= l->start) continue;
            const f64 s = static_cast<f64>(l->start.value), e = static_cast<f64>(l->end.value);
            if (t >= s && t < e) {
                const bool own = id == data->musicLayer;
                if (!inside || (own && !chosen)) { inside = l; chosen = own; }
            } else if (t >= e) { if (!before || l->end > before->end) before = l; }
            else if (!after || l->start < after->start) after = l;
        }
        if (const Layer* l = inside ? inside : before ? before : after) {
            const f64 fps = fps_of(*at);
            const f64 when = inside ? t : before ? static_cast<f64>(l->end.value - 1) : static_cast<f64>(l->start.value);
            out.linked = true;
            out.playing = inside != nullptr;
            out.time = std::max(0.0, l->source_frame_f(when) / fps);
            const f64 local = when - static_cast<f64>(l->start.value) + static_cast<f64>(l->offset.value);
            f64 gain = l->muted ? 0.0 : static_cast<f64>(l->gain);
            gain *= static_cast<f64>(l->tracks.sample_or_f(TrackProperty::AudioVolume, local, 1.0f));
            if (l->fadeIn.value > 0) gain *= std::clamp((when - static_cast<f64>(l->start.value)) / static_cast<f64>(l->fadeIn.value), 0.0, 1.0);
            if (l->fadeOut.value > 0) gain *= std::clamp((static_cast<f64>(l->end.value) - when) / static_cast<f64>(l->fadeOut.value), 0.0, 1.0);
            out.gain = static_cast<f32>(std::max(0.0, gain));
            // O trecho usado no vídeo: todos os pedaços desta música, na ordem.
            std::vector<const Layer*> parts;
            for (u32 i = 0; i < at->order().size(); ++i)
                if (const Layer* x = at->layer(at->order().at(i)); x && sounds(*x) && x->source == asset && x->end > x->start) parts.push_back(x);
            std::sort(parts.begin(), parts.end(), [](const Layer* a, const Layer* b) { return a->start < b->start; });
            i64 covered = std::numeric_limits<i64>::min();
            for (const Layer* x : parts) {
                const i64 s = std::max(x->start.value, covered), e = x->end.value;
                if (e <= s) continue;
                covered = e;
                MusicPoint::Piece q;
                q.at = out.heardTotal;
                q.length = static_cast<f64>(e - s) / fps;
                q.from = std::max(0.0, x->source_frame_f(static_cast<f64>(s)) / fps);
                q.to = std::max(0.0, x->source_frame_f(static_cast<f64>(e)) / fps);
                out.pieces.push_back(q);
                out.heardTotal += q.length;
                out.heard += std::clamp((t - static_cast<f64>(s)) / fps, 0.0, q.length);
            }
            return out;
        }
        // Sobe um andar: a camada que mostra esta composição.
        const Composition* parent = nullptr;
        const Layer* shown = nullptr;
        tl.for_each_composition([&](CompositionId, const Composition& c) {
            if (parent) return;
            for (u32 i = 0; i < c.order().size(); ++i) {
                const Layer* l = c.layer(c.order().at(i));
                if (l && l->kind == LayerKind::Composition && tl.composition(l->nested.composition) == at) { parent = &c; shown = l; return; }
            }
        });
        if (!parent) return out;
        t = outer_time(*shown, t * fps_of(*parent) / fps_of(*at));
        at = parent;
    }
    return out;
}

/// Volume da camada sobre a altura da barra (a régua tem ~40 dB).
f32 with_gain(f32 v, f32 gain) {
    if (gain <= 1e-4f || v <= 0.0f) return 0.0f;
    return std::clamp(v + 20.0f * std::log10(gain) / 40.0f, 0.0f, 1.0f);
}

// =============================================================================
// Da receita às camadas
// =============================================================================

struct Look {
    f32 W = 0, H = 0, k = 1;
    Vec4 accent;
    bool light = false;
    [[nodiscard]] Vec4 color(const std::string& token) const { return mockup::resolve_color(token, accent, light); }
    [[nodiscard]] f32 n(const std::string& s) const { return mockup::number(s, W, H); }
};

/// "$a", "$a>$b@90" (degradê na direção, em graus) ou "$a>$b@r" (do centro).
VectorPaint paint_of(const Look& look, const std::string& spec, Vec2 half) {
    VectorPaint p;
    const usize gt = spec.find('>');
    if (gt == std::string::npos) { p.color = look.color(spec); return p; }
    const usize at = spec.find('@', gt);
    const std::string a = spec.substr(0, gt), b = spec.substr(gt + 1, at == std::string::npos ? std::string::npos : at - gt - 1);
    const std::string dir = at == std::string::npos ? "90" : spec.substr(at + 1);
    p.stops = {{0.0f, look.color(a)}, {1.0f, look.color(b)}};
    p.color = p.stops[0].color;
    if (dir == "r") { p.type = 2; p.start = {0, 0}; p.end = {std::max(half.x, half.y), 0}; return p; }
    p.type = 1;
    const f32 r = std::strtof(dir.c_str(), nullptr) * kDeg2Rad;
    const Vec2 d{std::cos(r), std::sin(r)};
    const f32 len = std::fabs(d.x) * half.x + std::fabs(d.y) * half.y;
    p.start = d * -len;
    p.end = d * len;
    return p;
}

VectorPath rect_path(Vec2 c, Vec2 size, f32 radius) {
    VectorPath p;
    p.kind = VectorPathKind::Rect;
    p.center = c; p.size = size;
    p.roundness = std::clamp(radius, 0.0f, 0.5f * std::min(size.x, size.y));
    return p;
}
VectorPath oval_path(Vec2 c, Vec2 size) {
    VectorPath p;
    p.kind = VectorPathKind::Ellipse;
    p.center = c; p.size = size;
    return p;
}
VectorPath free_path(std::initializer_list<Vec2> pts, bool closed) {
    VectorPath p;
    for (const Vec2 v : pts) p.path.v.push_back(BezierVertex{v, {}, {}});
    p.path.closed = closed;
    return p;
}

/// As formas de uma linha do modelo, em px da composição de dentro.
std::vector<VectorGroup> shape_groups(const mockup::Line& line, const Look& look) {
    std::vector<VectorGroup> out;
    const f32 k = look.k;
    for (const mockup::Prim& p : line.prims) {
        auto v = [&](int i) { return look.n(p.args[i]) * k; };
        Vec2 at{v(0), v(1)}, half{0, 0};
        std::vector<VectorPath> paths;
        if (p.kind == "rect") { half = {v(2) * 0.5f, v(3) * 0.5f}; paths.push_back(rect_path({}, {v(2), v(3)}, v(4))); }
        else if (p.kind == "oval") { half = {v(2) * 0.5f, v(3) * 0.5f}; paths.push_back(oval_path({}, {v(2), v(3)})); }
        else if (p.kind == "line") {
            const Vec2 d{v(2) - v(0), v(3) - v(1)};
            half = {std::fabs(d.x), std::fabs(d.y)};
            paths.push_back(free_path({{0, 0}, d}, false));
        } else if (p.kind == "poly" || p.kind == "star") {
            VectorPath s;
            const bool star = p.kind == "star";
            s.kind = star ? VectorPathKind::Star : VectorPathKind::Polygon;
            s.outerRadius = v(2);
            if (star) { s.innerRadius = v(3); s.points = look.n(p.args[4]); s.outerRoundness = 12.0f; s.innerRoundness = 6.0f; }
            else s.points = look.n(p.args[3]);
            half = {s.outerRadius, s.outerRadius};
            paths.push_back(std::move(s));
        } else if (p.kind == "path") {
            // O desenho vem no formato do atributo "d" do SVG, com a origem no meio.
            vector::SvgResult svg;
            const f32 sc = look.n(p.args[2]) * k;
            if (vector::parse_svg("<svg width=\"100\" height=\"100\" viewBox=\"0 0 100 100\"><path d=\"" + p.data + "\"/></svg>", svg))
                for (const VectorGroup& g : svg.data.groups)
                    for (VectorPath path : g.paths) {
                        for (BezierVertex& b : path.path.v) {
                            b.p = (b.p + g.position - g.anchor) * sc; b.in = b.in * sc; b.out = b.out * sc;
                            half = {std::max(half.x, std::fabs(b.p.x)), std::max(half.y, std::fabs(b.p.y))};
                        }
                        paths.push_back(std::move(path));
                    }
        }
        if (p.join && !out.empty()) {
            VectorGroup& g = out.back();
            const bool hole = p.attr("hole") != nullptr;
            for (VectorPath& path : paths) {
                path.exclude = hole;
                path.center = at - g.position;
                if (path.kind == VectorPathKind::Free) for (BezierVertex& b : path.path.v) b.p = b.p + path.center;
                if (path.kind == VectorPathKind::Free) path.center = {0, 0};
                g.paths.push_back(std::move(path));
            }
            continue;
        }
        VectorGroup g;
        g.name = p.kind;
        g.position = at;
        g.paths = std::move(paths);
        g.fill.enabled = false;
        if (const auto* f = p.attr("f")) { g.fill.enabled = true; g.fill.paint = paint_of(look, *f, half); }
        if (const auto* s = p.attr("s")) {
            g.stroke.enabled = true;
            g.stroke.paint = paint_of(look, *s, half);
            g.stroke.cap = 1;
            g.stroke.join = 1;
            if (const auto* sw = p.attr("sw")) g.stroke.width = look.n(*sw) * k;
            if (const auto* cap = p.attr("cap"); cap && *cap == "b") g.stroke.cap = 0;
            if (const auto* d = p.attr("dash")) {
                const usize c = d->find(',');
                const f32 a = std::strtof(d->c_str(), nullptr) * k;
                g.stroke.dashes = {a, c == std::string::npos ? a : std::strtof(d->c_str() + c + 1, nullptr) * k};
            }
        }
        if (const auto* t = p.attr("trim")) {
            const usize c = t->find(',');
            g.trim.enabled = true;
            g.trim.start = std::strtof(t->c_str(), nullptr);
            g.trim.end = c == std::string::npos ? 100.0f : std::strtof(t->c_str() + c + 1, nullptr);
        }
        if (const auto* r = p.attr("rep")) {
            f32 a[4]{1, 0, 0, 0};
            const char* s = r->c_str();
            for (int i = 0; i < 4 && *s; ++i) { char* e = nullptr; a[i] = std::strtof(s, &e); s = *e == ',' ? e + 1 : e; }
            g.repeater.enabled = true;
            g.repeater.copies = a[0];
            g.repeater.position = {a[1] * k, a[2] * k};
            g.repeater.rotation = a[3];
            g.repeater.anchor = {0, 0};
        }
        if (const auto* g2 = p.attr("grow")) {
            // Sombra macia: cópias cada vez maiores e quase transparentes.
            const f32 grow = look.n(*g2) * k;
            g.repeater.enabled = true;
            g.repeater.copies = 9.0f;
            g.repeater.position = {0, 0};
            g.repeater.scaleLinked = 0;
            g.repeater.scale = half.x > 0.0f ? 100.0f * (1.0f + grow / (9.0f * half.x)) : 100.0f;
            g.repeater.scaleY = half.y > 0.0f ? 100.0f * (1.0f + grow / (9.0f * half.y)) : 100.0f;
        }
        if (const auto* r = p.attr("rot")) g.rotation = look.n(*r);
        if (const auto* o = p.attr("op")) g.opacity = look.n(*o);
        if (const auto* a = p.attr("pivot")) {
            // Gira e cresce em volta deste ponto (relativo ao centro da forma).
            const usize c = a->find(',');
            g.anchor = {std::strtof(a->c_str(), nullptr) * k, c == std::string::npos ? 0.0f : std::strtof(a->c_str() + c + 1, nullptr) * k};
            g.position = g.position + g.anchor;
        }
        out.push_back(std::move(g));
    }
    return out;
}

/// O desenho de fábrica de um lugar de imagem: cores do modelo e formas
/// recortadas pela própria moldura (a imagem da pessoa entra por cima).
std::vector<VectorGroup> media_groups(const mockup::Line& line, const Look& look) {
    const f32 k = look.k;
    const Vec2 c{look.n(line.args[0]) * k, look.n(line.args[1]) * k}, size{look.n(line.args[2]) * k, look.n(line.args[3]) * k};
    const auto* r = line.attr("r");
    const f32 radius = r ? look.n(*r) * k : 0.0f;
    const auto* artName = line.attr("art");
    const int art = artName ? std::atoi(artName->c_str()) : 1;
    const Vec2 half = size * 0.5f;
    const bool round = r && *r == "round";
    const VectorPath base = round ? oval_path({}, size) : rect_path({}, size, radius);
    std::vector<VectorGroup> out;
    const bool mono = line.attr("mono") != nullptr;   // a imagem "sem graça" do antes e depois
    auto add = [&](std::string paint, const VectorPath* inside, const char* name) {
        if (mono) for (const auto& [from, to] : {std::pair{"$accent3", "#8D929C"}, {"$accent2", "#C6C9CF"}, {"$accent", "#A6AAB3"}, {"$deep", "#5D626D"}})
            for (usize at; (at = paint.find(from)) != std::string::npos;) paint.replace(at, std::strlen(from), to);
        VectorGroup g;
        g.name = name;
        g.position = c;
        g.paths.push_back(base);
        if (inside) { g.paths.push_back(*inside); g.merge = 3; }   // só o que cai dentro da moldura
        g.fill.paint = paint_of(look, paint, half);
        out.push_back(std::move(g));
    };
    const f32 m = std::min(size.x, size.y);
    switch (art) {
        case 2: {   // círculos que se cruzam
            add("$accent3>$accent2@35", nullptr, "base");
            const VectorPath a = oval_path({-half.x * 0.35f, -half.y * 0.1f}, {m * 0.9f, m * 0.9f});
            const VectorPath b = oval_path({half.x * 0.42f, half.y * 0.38f}, {m * 0.7f, m * 0.7f});
            const VectorPath d = oval_path({half.x * 0.36f, -half.y * 0.5f}, {m * 0.2f, m * 0.2f});
            add("$accent:62", &a, "circulo"); add("$deep:70", &b, "circulo"); add("#FFFFFF:82", &d, "circulo");
            break;
        }
        case 3: {   // dunas
            add("$accent2>$accent@90", nullptr, "base");
            const VectorPath sun = oval_path({half.x * 0.2f, -half.y * 0.28f}, {m * 0.34f, m * 0.34f});
            add("#FFFFFF:88", &sun, "sol");
            auto dune = [&](f32 y, f32 lift, f32 phase) {
                VectorPath p;
                const f32 w = size.x * 0.5f;
                p.path.v = {{{-w * 1.1f, y}, {}, {w * 0.5f, -lift * phase}}, {{0, y + lift * 0.2f * phase}, {-w * 0.45f, lift * phase}, {w * 0.45f, -lift * phase}},
                            {{w * 1.1f, y - lift * 0.1f}, {-w * 0.5f, lift * phase}, {}}, {{w * 1.1f, half.y * 1.2f}, {}, {}}, {{-w * 1.1f, half.y * 1.2f}, {}, {}}};
                return p;
            };
            const VectorPath d1 = dune(half.y * 0.12f, m * 0.2f, 1.0f), d2 = dune(half.y * 0.5f, m * 0.18f, -1.0f);
            add("$accent3", &d1, "duna"); add("$deep", &d2, "duna");
            break;
        }
        case 4: {   // retrato de ninguém: cabeça e ombros
            add("$accent2>$accent@60", nullptr, "base");
            const VectorPath head = oval_path({0, -half.y * 0.16f}, {m * 0.38f, m * 0.4f});
            const VectorPath body = rect_path({0, half.y * 0.82f}, {m * 0.78f, m * 0.72f}, m * 0.34f);
            add("$deep:85", &body, "ombros"); add("#FFFFFF:90", &head, "cabeca");
            break;
        }
        case 5: {   // faixas em diagonal
            add("$deep>$accent3@45", nullptr, "base");
            const f32 d = std::max(size.x, size.y);
            for (int i = 0; i < 4; ++i) {
                const f32 x = (-0.62f + 0.36f * static_cast<f32>(i)) * d, t = d * 0.11f;
                const VectorPath s = free_path({{x, d * 0.6f}, {x + t, d * 0.6f}, {x + t + d * 0.5f, -d * 0.6f}, {x + d * 0.5f, -d * 0.6f}}, true);
                add(i % 2 ? "$accent2:80" : "$accent:90", &s, "faixa");
            }
            break;
        }
        case 6: {   // tela neutra com o sinal de tocar
            add("$bg3>$bg2@90", nullptr, "base");
            const f32 s = m * 0.11f;
            const VectorPath disc = oval_path({}, {m * 0.34f, m * 0.34f});
            const VectorPath tri = free_path({{-s * 0.7f, -s}, {s * 1.1f, 0}, {-s * 0.7f, s}}, true);
            add("$ink:14", &disc, "disco"); add("$ink:80", &tri, "tocar");
            break;
        }
        default: {  // horizonte: disco cortado por riscos
            add("$accent>$deep@90", nullptr, "base");
            const VectorPath sun = oval_path({0, half.y * 0.05f}, {m * 0.62f, m * 0.62f});
            add("$accent2", &sun, "disco");
            for (int i = 0; i < 4; ++i) {
                const VectorPath bar = rect_path({0, half.y * 0.05f + m * (0.07f + 0.075f * static_cast<f32>(i))}, {size.x, m * (0.012f + 0.007f * static_cast<f32>(i))}, 0);
                add("$deep:92", &bar, "risco");
            }
            break;
        }
    }
    if (const auto* s = line.attr("s")) {
        out[0].stroke.enabled = true;
        out[0].stroke.paint = paint_of(look, *s, half);
        if (const auto* sw = line.attr("sw")) out[0].stroke.width = look.n(*sw) * k;
    }
    return out;
}

std::vector<VectorGroup> line_groups(const mockup::Line& l, const Look& look) {
    return l.kind == mockup::LineKind::Media ? media_groups(l, look) : shape_groups(l, look);
}

void set_ease(Track& t, FrameIndex at, const std::string& e) {
    if (e == "hold") t.set_interpolation(at, Interpolation::Hold, 0, 0, 1, 1);
    else if (e == "lin") t.set_interpolation(at, Interpolation::Linear, 0, 0, 1, 1);
    else if (e == "in") t.set_interpolation(at, Interpolation::Bezier, 0.6f, 0.0f, 0.84f, 0.2f, 1);
    else if (e == "io") t.set_interpolation(at, Interpolation::Bezier, 0.65f, 0.0f, 0.35f, 1.0f, 1);
    else if (e == "back") t.set_interpolation(at, Interpolation::Bezier, 0.34f, 1.5f, 0.64f, 1.0f, 1);
    else t.set_interpolation(at, Interpolation::Bezier, 0.16f, 1.0f, 0.3f, 1.0f, 1);
}

std::string with_scale(std::string s, f32 k) {
    for (usize at = 0; (at = s.find("$k", at)) != std::string::npos;) { const std::string v = std::to_string(k); s.replace(at, 2, v); at += v.size(); }
    return s;
}

/// Keyframes e expressões de uma linha, nas trilhas da camada.
void apply_anims(Layer& l, const mockup::Line& line, const Look& look, f64 fps) {
    for (const mockup::Anim& a : line.anims) {
        struct Target { TrackProperty p; u32 group, param; f32 base, mul; };
        std::vector<Target> targets;
        if (a.group < 0) {
            if (a.prop == "px") targets.push_back({TrackProperty::PositionX, kInvalidIndex, 0, l.transform.position.x, look.k});
            else if (a.prop == "py") targets.push_back({TrackProperty::PositionY, kInvalidIndex, 0, l.transform.position.y, look.k});
            else if (a.prop == "rot") targets.push_back({TrackProperty::RotationZ, kInvalidIndex, 0, l.transform.rotation.z, 1.0f});
            else if (a.prop == "op") targets.push_back({TrackProperty::Opacity, kInvalidIndex, 0, 0.0f, 0.01f});
            else if (a.prop == "sc") { targets.push_back({TrackProperty::ScaleX, kInvalidIndex, 0, 0.0f, 0.01f}); targets.push_back({TrackProperty::ScaleY, kInvalidIndex, 0, 0.0f, 0.01f}); }
        } else {
            const auto& groups = l.shape.vector.groups;
            const u32 g = static_cast<u32>(a.group);
            if (g >= groups.size()) continue;
            static constexpr std::pair<const char*, u32> kParams[] = {
                {"ts", kVecTrimStart}, {"te", kVecTrimEnd}, {"to", kVecTrimOffset}, {"sw", kVecStrokeWidth}, {"px", kVecPosX}, {"py", kVecPosY},
                {"rot", kVecRotation}, {"sc", kVecScale}, {"op", kVecOpacity}, {"fo", kVecFillOpacity}, {"so", kVecStrokeOpacity},
                {"copies", kVecRepCopies}, {"dash", kVecDashOffset}};
            for (const auto& [name, id] : kParams) {
                if (a.prop != name) continue;
                const bool x = id == kVecPosX, y = id == kVecPosY, px = id == kVecStrokeWidth || id == kVecDashOffset;
                targets.push_back({TrackProperty::VectorParam, g, id, x ? groups[g].position.x : y ? groups[g].position.y : 0.0f, x || y || px ? look.k : 1.0f});
                if (id <= kVecTrimOffset) l.shape.vector.groups[g].trim.enabled = true;
            }
        }
        for (const Target& t : targets) {
            Track& tr = l.tracks.get_or_create(t.p, t.group, t.param);
            if (!a.expr.empty()) {
                if (tr.keys.empty()) {
                    f32 rest = t.base;
                    if (t.p == TrackProperty::Opacity || t.p == TrackProperty::ScaleX || t.p == TrackProperty::ScaleY) rest = 1.0f;
                    else if (t.p == TrackProperty::RotationZ) rest = l.transform.rotation.z;
                    else if (t.p == TrackProperty::VectorParam && t.base == 0.0f && a.prop != "px" && a.prop != "py") {
                        const VectorGroup& g = l.shape.vector.groups[t.group];
                        rest = a.prop == "sw" ? g.stroke.width : a.prop == "rot" ? g.rotation : a.prop == "ts" ? g.trim.start : a.prop == "te" ? g.trim.end
                             : a.prop == "to" ? g.trim.offset : a.prop == "copies" ? g.repeater.copies : 100.0f;
                    }
                    (void)tr.set(FrameIndex{0}, rest, Interpolation::Hold);
                }
                std::string source = with_scale(a.expr, look.k);
                // Numa forma, `value` vale a posição desenhada dela.
                if (t.p == TrackProperty::VectorParam && (a.prop == "px" || a.prop == "py"))
                    for (usize at = 0; (at = source.find("value", at)) != std::string::npos;) { const std::string v = std::to_string(t.base); source.replace(at, 5, v); at += v.size(); }
                tr.expression = expr::compile(source);
                tr.expressionEnabled = true;
                continue;
            }
            for (const auto& [sec, v] : a.keys) {
                const FrameIndex f{std::llround(static_cast<f64>(sec) * fps)};
                (void)tr.set(f, t.base + v * t.mul, Interpolation::Bezier);
                set_ease(tr, f, a.ease);
            }
        }
    }
}

struct FontPick { const char* code; const char* family; u16 weight; bool italic; };
constexpr FontPick kFonts[] = {
    {"b", "Montserrat", 700, false}, {"s", "Montserrat", 600, false}, {"n", "Nunito SemiBold", 600, false}, {"r", "Roboto", 400, false},
    {"a", "Anton", 400, false}, {"c", "Barlow Semi Condensed", 400, false}, {"q", "Afx Libre Caslon Text", 400, true}, {"v", "Great Vibes", 400, false},
};

TextData text_of(const mockup::Line& l, const Look& look, const std::string& content) {
    TextData t;
    t.content = content;
    const auto* f = l.attr("font");
    const std::string code = f ? *f : "s";
    for (const FontPick& p : kFonts) if (code == p.code) { t.fontFamily = p.family; t.fontWeight = p.weight; t.fontItalic = p.italic; }
    const auto* size = l.attr("size");
    t.size = (size ? look.n(*size) : 40.0f) * look.k;
    const auto* c = l.attr("c");
    t.color = look.color(c ? *c : "$ink");
    const auto* al = l.attr("al");
    t.alignment = !al || *al == "l" ? 0 : *al == "c" ? 1 : 2;
    const auto* lh = l.attr("lh");
    t.lineHeight = lh ? look.n(*lh) : 1.18f;
    if (const auto* tr = l.attr("tr")) t.tracking = look.n(*tr);
    t.autoSize = false;
    t.boxMode = 3;   // texto comprido encolhe para caber: nunca sai do desenho
    t.box = Rect{0, 0, look.n(l.args[2]) * look.k, look.n(l.args[3]) * look.k};
    return t;
}

/// Põe o texto na caixa da linha, no meio da altura (va=t: no alto).
void place_text(const mockup::Line& line, const Look& look, Layer& l) {
    const Vec2 c{look.n(line.args[0]) * look.k, look.n(line.args[1]) * look.k};
    f32 shift = 0.0f;
    const auto* va = line.attr("va");
    if (const auto font = text::FontManager::instance().font_for(l.text); font && !(va && *va == "t")) {
        // Encolhido pela caixa: a altura de verdade é a do tamanho que coube.
        TextData probe = l.text;
        probe.boxMode = 1;
        f32 h = text::measure(*font, probe).height;
        for (int i = 0; i < 40 && h > probe.box.h + 0.5f; ++i) { probe.size *= 0.95f; h = text::measure(*font, probe).height; }
        shift = std::max(0.0f, (l.text.box.h - h) * 0.5f);
    }
    l.transform.position = Vec3{c.x, c.y + shift, 0.0f};
}

bool same(const Vec4& a, const Vec4& b) {
    return std::fabs(a.x - b.x) < 2e-3f && std::fabs(a.y - b.y) < 2e-3f && std::fabs(a.z - b.z) < 2e-3f && std::fabs(a.w - b.w) < 2e-3f;
}
bool same_paint(const VectorPaint& a, const VectorPaint& b) {
    if (a.type != b.type || a.stops.size() != b.stops.size() || !same(a.color, b.color)) return false;
    for (usize i = 0; i < a.stops.size(); ++i) if (!same(a.stops[i].color, b.stops[i].color)) return false;
    return true;
}

Look look_of(const mockup::Model& m, const MockupData& d, const Composition& child) {
    Look look;
    look.k = d.scale > 0.0f ? d.scale : 1.0f;
    look.W = m.full ? static_cast<f32>(child.width()) / look.k : m.w;
    look.H = m.full ? static_cast<f32>(child.height()) / look.k : m.h;
    const std::string* a = d.value("accent");
    if (!a || !mockup::parse_hex(*a, look.accent)) (void)mockup::parse_hex(m.accent, look.accent);
    const std::string* t = d.value("theme");
    look.light = t ? *t == "light" : m.light;
    return look;
}

/// Entrada e saída do grupo inteiro: animadores presos ao tempo da camada.
void add_entrance(Layer& p, const mockup::Model& m, f32 W, f32 H) {
    auto add = [&](const std::string& kind, bool exit) {
        if (kind == "none") return;
        LayerAnimator a;
        a.name = exit ? "Sa\xC3\xAD" "da" : "Entrada";
        a.exit = exit;
        a.ease = exit ? 2 : 1;
        a.fromOpacity = 0.0f;
        const f32 s = std::min(W, H);
        if (kind == "pop") { a.fromScale = 78.0f; a.ease = exit ? 2 : 3; }
        else if (kind == "rise") a.fromPosY = 0.13f * s;
        else if (kind == "drop") a.fromPosY = -0.16f * s;
        else if (kind == "left") a.fromPosX = -0.22f * s;
        else if (kind == "right") a.fromPosX = 0.22f * s;
        else if (kind == "tilt") { a.fromPosY = 0.1f * s; a.fromRotation = -9.0f; a.ease = exit ? 2 : 3; }
        a.fromScaleY = a.fromScale;
        const u32 index = static_cast<u32>(p.layerAnimators.size());
        p.layerAnimators.push_back(std::move(a));
        Track& t = p.tracks.get_or_create(TrackProperty::LayerAnimParam, index, layeranim::kProgress);
        t.expression = expr::compile(exit ? "linear(time, outPoint - 0.45, outPoint - 1 / fps, 100, 0)" : "linear(time, inPoint, inPoint + 0.6, 0, 100)");
        t.expressionEnabled = true;
    };
    add(m.in, false);
    add(m.out, true);
}

constexpr f64 kInnerSeconds = 60.0;   ///< o conteúdo sobra: esticar o grupo na timeline não o esvazia

} // namespace

// =============================================================================
// Expressões music(...)
// =============================================================================

void Engine::start_mockups() noexcept {
    auto state = std::make_shared<MockupState>();
    state->envelopes = std::make_unique<audio::MusicEnvelopeCache>(config_.mediaFactory, [this] {
        // Chegou a tabela do som: os quadros desenhados sem ela não valem mais.
        {
            std::lock_guard<std::mutex> lock(modelMutex_);
            bump_model_revision_locked();
        }
        request_render();
    });
    mockups_ = state;
    {
        std::lock_guard<std::mutex> lock(g_stateMutex);
        std::erase_if(g_states, [](const std::weak_ptr<void>& w) { return w.expired(); });
        g_states.push_back(state);
    }
    expr::register_music_provider([](void* self, const Timeline* tl, const Composition& comp, f64 frame,
                                     std::string_view what, f64 a, f64 b, expr::MusicAnswer& out) -> bool {
        Engine* e = static_cast<Engine*>(self);
        const MockupData* data = comp.mockup().get();
        // A timeline aberta é deste motor; a congelada do export usa o que foi
        // preparado antes de congelar (e espera a tabela do som ficar pronta).
        const bool live = e->project_ && tl == &e->project_->timeline();
        struct Memo {
            const Timeline* tl = nullptr; const Composition* comp = nullptr;
            f64 frame = -1.0; u64 stamp = 0; MusicPoint point;
            std::shared_ptr<const audio::MusicEnvelope> table;
        };
        thread_local Memo memo[4];
        thread_local u32 next = 0;
        const u64 stamp = g_epoch.load(std::memory_order_acquire) << 32
                        ^ static_cast<u64>(live ? e->modelRevision_.load(std::memory_order_acquire) : 0xFFFFFFFFu);
        Memo* hit = nullptr;
        for (Memo& m : memo) if (m.tl == tl && m.comp == &comp && m.frame == frame && m.stamp == stamp) hit = &m;
        if (!hit) {
            hit = &memo[next++ % 4];
            *hit = Memo{tl, &comp, frame, stamp, resolve_music(*tl, comp, frame), nullptr};
            MusicPoint& p = hit->point;
            if (p.asset) {
                MockupState::Info info;
                std::shared_ptr<MockupState> from;
                if (live) {
                    from = e->mockups_;
                    if (const Asset* as = e->project_->asset(AssetId::unpack(p.asset))) {
                        const f64 fps = as->timebaseFps > 0.0 ? as->timebaseFps : 30.0;
                        const i64 samples = as->audio.sampleCount.value > 0 && as->audio.sampleRate > 0
                            ? as->audio.sampleCount.value * static_cast<i64>(audio::kMixRate) / as->audio.sampleRate
                            : audio::frame_to_sample(as->duration.value, fps);
                        info.seconds = samples > 0 ? static_cast<f64>(samples) / audio::kMixRate : static_cast<f64>(as->duration.value) / fps;
                        if (from && !from->find(p.asset, info)) {
                            info.ref = audio::AudioAssetRef{e->resolve_asset_path(as->sourcePath), samples};
                            from->remember(p.asset, info);
                        }
                        if (from && from->envelopes) { from->envelopes->request(p.asset, info.ref); hit->table = from->envelopes->find(p.asset); }
                    }
                } else {
                    std::vector<std::shared_ptr<void>> all;
                    {
                        std::lock_guard<std::mutex> lock(g_stateMutex);
                        for (const auto& w : g_states) if (auto s = w.lock()) all.push_back(std::move(s));
                    }
                    for (const auto& s : all) {
                        auto st = std::static_pointer_cast<MockupState>(s);
                        MockupState::Info i;
                        if (st->find(p.asset, i) && (!from || st->prepared > from->prepared)) { from = st; info = i; }
                    }
                    if (from && from->envelopes) { from->envelopes->request(p.asset, info.ref); hit->table = from->envelopes->wait(p.asset, 120'000); }
                }
                p.duration = info.seconds;
                if (p.duration > 0.0) p.time = std::min(p.time, p.duration);
            }
        }
        const MusicPoint& p = hit->point;
        const f64 own = frame / fps_of(comp);
        // Sem música escolhida: uma de mentira, sempre a mesma.
        const bool demo = !p.asset;
        const f64 time = demo ? 47.0 + own : p.time;
        // O relógio e a barra contam o trecho usado no vídeo ou a música inteira.
        const std::string* span = data ? data->value("span") : nullptr;
        const bool whole = demo || (span && *span == "full");
        const f64 now = whole ? time : p.heard, total = demo ? 204.0 : whole ? p.duration : p.heardTotal;
        const bool playing = demo || p.playing;
        auto band = [&](u32 channel) -> f64 {
            if (!playing || !hit->table) return 0.0;
            return with_gain(hit->table->at(time, channel), p.gain);
        };
        auto text = [&](std::string s) { out.isText = true; out.text = std::move(s); return true; };
        if (what == "time") out.number = time;
        else if (what == "duration") out.number = total;
        else if (what == "progress") out.number = total > 0.0 ? std::clamp(now / total, 0.0, 1.0) : 0.0;
        else if (what == "playing") out.number = playing ? 1.0 : 0.0;
        else if (what == "linked") out.number = p.linked ? 1.0 : 0.0;
        else if (what == "level") out.number = demo ? mockup::demo_level(own, -1, 1) : band(audio::kEnvelopeBands);
        else if (what == "bass") out.number = demo ? mockup::demo_level(own, 0, 16) : band(audio::kEnvelopeBands + 1);
        else if (what == "band") {
            // Faixa `a` de `b` (graves → agudos), entre as vizinhas da tabela.
            const f64 n = std::clamp(b, 1.0, 64.0);
            const f64 x = n > 1.0 ? std::clamp(a, 0.0, n - 1.0) / (n - 1.0) * (audio::kEnvelopeBands - 1) : 0.0;
            if (demo) out.number = mockup::demo_level(own, static_cast<i32>(a), static_cast<i32>(n));
            else {
                const u32 i = static_cast<u32>(x), j = std::min(i + 1, audio::kEnvelopeBands - 1);
                out.number = band(i) + (band(j) - band(i)) * (x - i);
            }
        } else if (what == "wave") {
            const u32 n = static_cast<u32>(std::clamp(b, 1.0, 400.0)), i = static_cast<u32>(std::clamp(a, 0.0, b - 1.0));
            if (demo) { const f64 q = static_cast<f64>(i); out.number = std::clamp(0.34 + 0.3 * std::sin(q * 0.55) * std::cos(q * 0.23 + 1.0) + 0.28 * std::fabs(std::sin(q * 1.37)), 0.1, 1.0); }
            else if (!hit->table) out.number = 0.0;
            else if (whole) out.number = hit->table->overview(i, n);
            else {
                const f64 from = p.heardTotal * i / n, to = p.heardTotal * (i + 1) / n;
                f64 sum = 0.0, used = 0.0;
                for (const MusicPoint::Piece& q : p.pieces) {
                    const f64 s = std::max(from, q.at), e = std::min(to, q.at + q.length);
                    if (e - s <= 1e-9) continue;
                    const f64 k = (q.to - q.from) / q.length;
                    sum += (e - s) * hit->table->between(q.from + (s - q.at) * k, q.from + (e - q.at) * k);
                    used += e - s;
                }
                out.number = used > 0.0 ? sum / used : 0.0;
            }
        }
        else if (what == "clock") return text(mockup::clock_text(now));
        else if (what == "clockTotal") return text(mockup::clock_text(total));
        else if (what == "clockLeft") return text("-" + mockup::clock_text(std::ceil(std::max(0.0, total - now) - 1e-6)));
        else if (what == "line" || what == "linePhase" || what == "lineIndex") {
            const std::string* lines = data ? data->value("lines") : nullptr;
            const std::string* per = data ? data->value("perline") : nullptr;
            const f64 step = per ? std::strtod(per->c_str(), nullptr) : 2.0;
            const bool stamped = lines && !lines->empty() && lines->find('[') == 0;
            f64 phase = 1.0;
            std::vector<std::string> all;
            const i32 i = lines ? mockup::line_at(*lines, stamped && !demo ? time : own, step, &phase, &all) : -1;
            if (what == "linePhase") out.number = phase;
            else if (what == "lineIndex") out.number = i;
            else {
                const i64 at = static_cast<i64>(i) + static_cast<i64>(a);
                return text(at >= 0 && at < static_cast<i64>(all.size()) ? all[static_cast<usize>(at)] : std::string());
            }
        } else return false;
        return true;
    }, this);
}

void Engine::prepare_mockup_music_locked() noexcept {
    if (!project_ || !mockups_) return;
    bool any = false;
    project_->timeline().for_each_composition([&](CompositionId, const Composition& c) {
        if (!c.mockup() || !c.mockup()->musicAsset.valid()) return;
        const MusicPoint p = resolve_music(project_->timeline(), c, 0.0);
        const Asset* a = project_->asset(AssetId::unpack(p.asset));
        if (!a) return;
        const f64 fps = a->timebaseFps > 0.0 ? a->timebaseFps : 30.0;
        MockupState::Info info;
        const i64 samples = a->audio.sampleCount.value > 0 && a->audio.sampleRate > 0
            ? a->audio.sampleCount.value * static_cast<i64>(audio::kMixRate) / a->audio.sampleRate
            : audio::frame_to_sample(a->duration.value, fps);
        info.ref = audio::AudioAssetRef{resolve_asset_path(a->sourcePath), samples};
        info.seconds = static_cast<f64>(samples) / audio::kMixRate;
        mockups_->remember(p.asset, info);
        mockups_->envelopes->request(p.asset, info.ref);
        any = true;
    });
    // Quadros guardados por expressão de uma exportação anterior não valem mais.
    const u64 epoch = g_epoch.fetch_add(1, std::memory_order_acq_rel) + 1;
    if (any) mockups_->prepared = epoch;
}

// =============================================================================
// O pedido
// =============================================================================

std::string Engine::mockup_command(const std::string& requestJson) noexcept {
    json::Value req;
    if (requestJson.size() > 1024 * 1024 || !json::parse(requestJson, req) || !req.is_object()) return fail("request", "pedido invalido");
    const std::string op = str(field(req, "op"));
    const mockup::Library& lib = mockup::library();
    if (!lib.error.empty()) return fail("library", lib.error);
    const std::string langCode = str(field(req, "lang"));
    const u32 lang = mockup::lang_index(langCode.empty() ? "pt" : langCode);

    if (op == "list") {
        json::Writer w;
        w.begin_object().key("ok").value(true).key("categories").begin_array();
        for (const auto& [id, n] : lib.categories) w.begin_object().key("id").value(id).key("name").value(n[lang]).end_object();
        w.end_array().key("models").begin_array();
        for (const mockup::Model& m : lib.models) {
            w.begin_object().key("id").value(m.id).key("name").value(m.name[lang]).key("category").value(m.category);
            // A busca acha também pelo nome em português e inglês e pelas palavras do modelo.
            w.key("tags").value(m.name[0] + " " + m.name[1] + " " + m.tags).key("music").value(m.music);
            w.key("seconds").value(m.seconds).end_object();
        }
        w.end_array().end_object();
        return w.str();
    }
    if (op == "wait") {   // espera a tabela do som (testes e exportação)
        u64 asset = 0;
        {
            std::lock_guard<std::mutex> lock(modelMutex_);
            prepare_mockup_music_locked();
            const Composition* c = project_ ? current_composition() : nullptr;
            const Layer* g = c ? c->layer(LayerId::unpack(id_of(field(req, "layer")))) : nullptr;
            const Composition* child = g && g->kind == LayerKind::Composition ? project_->timeline().composition(g->nested.composition) : nullptr;
            if (child) asset = resolve_music(project_->timeline(), *child, 0.0).asset;
        }
        const bool ready = asset && mockups_ && mockups_->envelopes->wait(asset, static_cast<u32>(std::clamp(num(field(req, "ms"), 30000.0), 0.0, 120000.0))) != nullptr;
        json::Writer w;
        w.begin_object().key("ok").value(true).key("ready").value(ready).end_object();
        return w.str();
    }

    // Título e artista gravados no arquivo: lidos fora do lock (disco).
    mockup::AudioTags tags{str(field(req, "title")), str(field(req, "artist"))};
    const u64 musicId = id_of(field(req, "music"));
    if ((op == "insert" || op == "music") && musicId && tags.title.empty()) {
        std::string path, name;
        {
            std::lock_guard<std::mutex> lock(modelMutex_);
            const Composition* c = project_ ? current_composition() : nullptr;
            const Layer* l = c ? c->layer(LayerId::unpack(musicId)) : nullptr;
            const Asset* a = l ? project_->asset(l->source) : nullptr;
            if (a) { path = resolve_asset_path(a->sourcePath); name = a->originalFilename.empty() ? l->name : a->originalFilename; }
        }
        if (!path.empty() && !mockup::read_audio_tags(path, tags)) {
            // "Artista - Nome.mp3" é como quase todo arquivo solto vem.
            if (const usize slash = name.find_last_of("/\\"); slash != std::string::npos) name.erase(0, slash + 1);
            if (const usize dot = name.find_last_of('.'); dot != std::string::npos && name.size() - dot <= 5) name.resize(dot);
            std::replace(name.begin(), name.end(), '_', ' ');
            if (const usize dash = name.find(" - "); dash != std::string::npos) { tags.artist = name.substr(0, dash); tags.title = name.substr(dash + 3); }
            else tags.title = name;
        }
    }

    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    Composition* comp = project_ ? current_composition() : nullptr;
    if (!comp) return fail("project", "nenhum projeto aberto");
    Timeline& tl = project_->timeline();
    const CompositionId parentId = tl.current();
    const f64 fps = fps_of(*comp);

    if (op == "candidates") {
        // As camadas com som da composição aberta, a do cabeçote primeiro.
        const i64 now = playback_.current().value;
        json::Writer w;
        w.begin_object().key("ok").value(true).key("layers").begin_array();
        for (int pass = 0; pass < 2; ++pass)
            for (u32 i = comp->order().size(); i-- > 0;) {
                const LayerId id = comp->order().at(i);
                const Layer* l = comp->layer(id);
                if (!l || !sounds(*l)) continue;
                const Asset* a = project_->asset(l->source);
                if (!a || !a->has_audio()) continue;
                const bool here = l->contains_time(FrameIndex{now});
                if (here != (pass == 0)) continue;
                w.begin_object().key("layer").value(static_cast<i64>(id.pack())).key("name").value(l->name);
                w.key("video").value(l->kind == LayerKind::Video).key("here").value(here);
                w.key("seconds").value(static_cast<f64>(l->end.value - l->start.value) / fps).end_object();
            }
        w.end_array().end_object();
        return w.str();
    }

    // Liga a música e escreve o nome dela (só por cima do que é de fábrica ou
    // do que a própria ligação escreveu).
    auto link_music = [&](Composition& child, MockupData& d, const mockup::Model& m, const Look& look, const Layer* music, LayerId id) {
        if (!music) { d.musicAsset = {}; d.musicComp = {}; d.musicLayer = {}; return; }
        d.musicAsset = music->source;
        d.musicComp = parentId;
        d.musicLayer = id;
        const u32 dl = mockup::lang_index(d.lang);
        for (const auto& [fieldId, value] : {std::pair<std::string, std::string>{"title", tags.title}, {"artist", tags.artist}}) {
            if (value.empty()) continue;
            for (usize i = 0; i < m.lines.size() && i < d.layers.size(); ++i) {
                const auto* f = m.lines[i].attr("f");
                Layer* l = f && *f == fieldId ? child.layer(d.layers[i]) : nullptr;
                if (!l || l->kind != LayerKind::Text) continue;
                const std::string* wrote = d.value("auto_" + fieldId);
                if (l->text.content != lib.text(m.lines[i].content, dl) && !(wrote && *wrote == l->text.content)) continue;
                l->text.content = value;
                l->text.spans.clear();
                place_text(m.lines[i], look, *l);
                d.set("auto_" + fieldId, value);
            }
        }
    };

    if (op == "insert") {
        const mockup::Model* m = lib.find(str(field(req, "id")));
        if (!m) return fail("model", "modelo desconhecido");
        const LayerId musicLayer = LayerId::unpack(musicId);
        std::optional<Layer> music;
        if (musicId) {
            const Layer* l = comp->layer(musicLayer);
            if (!l || !sounds(*l) || !l->source.valid()) return fail("music", "escolha uma camada com som");
            music.emplace(*l);
        }
        const f32 W = static_cast<f32>(comp->width()), H = static_cast<f32>(comp->height());
        auto data = std::make_shared<MockupData>();
        data->model = m->id;
        data->lang = mockup::kLangs[lang];
        // O desenho nasce no tamanho em que aparece: nítido sem ampliar nada.
        Look look;
        if (m->full) { look.k = std::min(W, H) / 1080.0f; look.W = W / look.k; look.H = H / look.k; }
        else {
            look.W = m->w; look.H = m->h;
            look.k = std::min(m->fit * W / m->w, std::min(0.86f, m->fit) * H / m->h);
        }
        data->scale = look.k;
        data->set("accent", m->accent);
        data->set("theme", m->light ? "light" : "dark");
        for (const mockup::Field& f : m->fields)
            if (f.type == "number" || f.type == "lines") data->set(f.id, lib.text(f.def, lang));
        if (const auto* values = field(req, "values"); values && values->is_object())
            for (const auto& [key, v] : values->object) if (data->value(key) && v.is_string() && v.string.size() < 20000) data->set(key, v.string);
        {
            MockupData& d = *data;
            if (const std::string* a = d.value("accent"); !a || !mockup::parse_hex(*a, look.accent)) { d.set("accent", m->accent); (void)mockup::parse_hex(m->accent, look.accent); }
            look.light = *d.value("theme") == "light";
        }

        const i64 t = std::max<i64>(0, playback_.current().value);
        f64 seconds = m->seconds;
        // Player: acompanha a música até o fim do trecho dela.
        if (music && t >= music->start.value && t < music->end.value)
            seconds = std::max(3.0, static_cast<f64>(music->end.value - t) / fps);
        seconds = std::clamp(num(field(req, "seconds"), seconds), 0.5, 3600.0);
        const i64 frames = std::max<i64>(1, std::llround(seconds * fps));
        const i64 inner = std::max<i64>(frames, std::llround(kInnerSeconds * fps));
        const std::string label = m->name[lang];

        history_.before_mutation(*comp, parentId, "adicionar modelo");
        bump_model_revision_locked();
        const u32 cw = static_cast<u32>(std::max(2.0f, std::ceil(look.W * look.k))), ch = static_cast<u32>(std::max(2.0f, std::ceil(look.H * look.k)));
        const CompositionId cid = tl.create_composition(label, cw, ch, fps);
        Composition* child = cid.valid() ? tl.composition(cid) : nullptr;
        comp = tl.composition(parentId);
        if (!child || !comp) return fail("memory", "composicao nao criada");
        child->set_duration(FrameIndex{inner});
        child->set_transparent_background(true);
        child->set_nesting_depth(comp->nesting_depth() + 1);
        child->environment() = comp->environment();
        child->environment().showBackground = false;
        for (const mockup::Line& line : m->lines) {
            const std::string name = lib.text(line.name, lang);
            const LayerId id = child->add_layer(line.kind == mockup::LineKind::Text ? LayerKind::Text : LayerKind::Shape, name);
            Layer* l = child->layer(id);
            if (!l) return fail("memory", "camada nao criada");
            l->start = FrameIndex{0};
            l->end = FrameIndex{inner};
            if (line.kind == mockup::LineKind::Text) {
                l->text = text_of(line, look, lib.text(line.content, lang));
                recenter_text(*l);
                place_text(line, look, *l);
                if (!line.expr.empty()) l->text.sourceExpression = expr::compile(line.expr);
            } else {
                l->shape.shapeType = kShapeVector;
                l->shape.bounds = Rect{0, 0, static_cast<f32>(cw), static_cast<f32>(ch)};
                l->shape.vector.groups = line_groups(line, look);
                // O ponto em volta do qual a camada gira e cresce.
                Vec2 pivot{look.W * 0.5f, look.H * 0.5f};
                if (line.kind == mockup::LineKind::Media) pivot = {look.n(line.args[0]), look.n(line.args[1])};
                if (const auto* at = line.attr("at")) {
                    const usize c = at->find(',');
                    pivot = {look.n(at->substr(0, c)), c == std::string::npos ? 0.0f : look.n(at->substr(c + 1))};
                }
                l->transform.anchor = l->transform.position = Vec3{pivot.x * look.k, pivot.y * look.k, 0.0f};
            }
            if (const auto* r = line.attr("rot")) l->transform.rotation.z = look.n(*r);
            if (const auto* o = line.attr("op")) l->transform.opacity = look.n(*o) * 0.01f;
            if (const auto* in = line.attr("parent"))
                for (usize i = 0; i < data->layers.size(); ++i)
                    if (const auto* tag = m->lines[i].attr("id"); tag && *tag == *in) l->parent = data->layers[i];
            // Recorte pela camada de baixo, que deixa de aparecer.
            if (line.attr("clip") && !data->layers.empty()) { l->matteSource = data->layers.back(); l->matteMode = MatteMode::Alpha; }
            apply_anims(*l, line, look, fps);
            data->layers.push_back(id);
        }
        child->rebuild_draw_order();
        link_music(*child, *data, *m, look, music ? &*music : nullptr, musicLayer);
        child->set_mockup(data);

        const LayerId pl = comp->add_layer(LayerKind::Composition, label);
        Layer* p = comp->layer(pl);
        if (!p) return fail("memory", "camada nao criada");
        p->nested.composition = cid;
        p->start = FrameIndex{t};
        p->end = FrameIndex{t + frames};
        p->offset = FrameIndex{0};
        p->transform.anchor = Vec3{static_cast<f32>(cw) * 0.5f, static_cast<f32>(ch) * 0.5f, 0.0f};
        // `y` é onde o desenho cabe melhor; nunca passa da borda do quadro.
        const f32 halfH = static_cast<f32>(ch) * 0.5f;
        const f32 y = m->full ? H * 0.5f : std::clamp(m->y * H, std::min(H * 0.5f, halfH + 0.03f * H), std::max(H * 0.5f, H - halfH - 0.03f * H));
        p->transform.position = Vec3{W * 0.5f, y, 0.0f};
        add_entrance(*p, *m, W, H);
        if (p->end.value > comp->duration().value) comp->set_duration(p->end);
        comp->rebuild_draw_order();
        selection_.assign(1, pl.pack());
        configure_playback_locked(comp);
        // A música importada para ele sai no mesmo desfazer.
        if (const auto* mark = field(req, "mark"); mark && mark->is_number() && mark->number >= 0.0) (void)history_.merge_since(static_cast<usize>(mark->number));
        project_->mark_dirty();
        request_render();
        json::Writer w;
        w.begin_object().key("ok").value(true).key("layer").value(static_cast<i64>(pl.pack())).key("name").value(label);
        w.key("layers").value(static_cast<u32>(data->layers.size())).end_object();
        return w.str();
    }

    if (op == "begin") {   // começo de um gesto: tudo até o "mark" vira um desfazer só
        json::Writer w;
        w.begin_object().key("ok").value(true).key("mark").value(static_cast<i64>(history_.cursor()));
        w.key("frames").value(comp->duration().value).end_object();
        return w.str();
    }

    // Daqui em diante: um modelo que já está no projeto.
    const LayerId outerId = LayerId::unpack(id_of(field(req, "layer")));
    Layer* outer = comp->layer(outerId);
    if (!outer || outer->kind != LayerKind::Composition) return fail("layer", "a camada nao e um modelo");
    CompositionId childId = outer->nested.composition;
    Composition* child = tl.composition(childId);
    const std::shared_ptr<const MockupData> held = child ? child->mockup() : nullptr;
    const mockup::Model* m = held ? lib.find(held->model) : nullptr;
    if (!m) return fail("layer", "a camada nao e um modelo");
    const Look look = look_of(*m, *held, *child);
    auto line_of = [&](const std::string& id) -> i32 {
        for (usize i = 0; i < m->lines.size() && i < held->layers.size(); ++i) if (const auto* f = m->lines[i].attr("f"); f && *f == id) return static_cast<i32>(i);
        return -1;
    };
    const auto* markValue = field(req, "mark");
    const bool marked = markValue && markValue->is_number() && markValue->number >= 0.0;
    auto finish = [&]() -> std::string {
        // Digitar um texto ou arrastar uma régua é um passo só.
        if (marked) (void)history_.merge_since(static_cast<usize>(markValue->number));
        child->touch();
        project_->mark_dirty();
        request_render();
        json::Writer w;
        w.begin_object().key("ok").value(true).end_object();
        return w.str();
    };

    if (op == "fields") {
        json::Writer w;
        w.begin_object().key("ok").value(true).key("model").value(m->id).key("name").value(m->name[lang]).key("fields").begin_array();
        for (const mockup::Field& f : m->fields) {
            std::string value;
            const i32 li = line_of(f.id);
            const Layer* l = li >= 0 ? child->layer(held->layers[static_cast<usize>(li)]) : nullptr;
            if (f.type == "text") { if (!l) continue; value = l->text.content; }   // apagada dentro do grupo: sem campo
            else if (f.type == "media") {
                if (!l) continue;
                for (const auto& [id, layer] : held->media) if (id == f.id) if (const Layer* x = child->layer(layer)) value = x->name;
            } else if (const std::string* v = held->value(f.id)) value = *v;
            w.begin_object().key("id").value(f.id).key("type").value(f.type).key("label").value(lib.text(f.label, lang)).key("value").value(value);
            if (f.type == "number") w.key("min").value(f.lo).key("max").value(f.hi);
            w.end_object();
        }
        w.end_array();
        w.key("accent").value(mockup::to_hex(look.accent)).key("themed").value(m->hasTheme).key("light").value(look.light);
        w.key("seconds").value(static_cast<f64>(outer->end.value - outer->start.value) / fps);
        w.key("music").value(m->music);
        if (m->music) {
            const MusicPoint p = resolve_music(tl, *child, 0.0);
            const Composition* home = tl.composition(held->musicComp);
            const Layer* l = home ? home->layer(held->musicLayer) : nullptr;
            const Asset* a = p.asset ? project_->asset(AssetId::unpack(p.asset)) : nullptr;
            w.key("musicName").value(!p.linked ? std::string() : l ? l->name : a ? a->name : std::string());
            const std::string* span = held->value("span");
            auto timed = [](const std::string& e) { return e.find("music(\"progress") != std::string::npos || e.find("music(\"clock") != std::string::npos || e.find("music(\"wave") != std::string::npos; };
            bool clock = false;
            for (const mockup::Line& line : m->lines) { clock |= timed(line.expr); for (const auto& a2 : line.anims) clock |= timed(a2.expr); }
            w.key("musicTimed").value(p.linked && clock);
            w.key("musicWhole").value(span && *span == "full");
            w.key("musicReady").value(p.linked && mockups_ && !mockups_->envelopes->pending(p.asset));
        }
        w.end_object();
        return w.str();
    }

    if (op == "set") {
        const std::string id = str(field(req, "field")), value = str(field(req, "value"));
        if (value.size() > 20000) return fail("value", "texto longo demais");
        const i32 li = line_of(id);
        if (li >= 0 && m->lines[static_cast<usize>(li)].kind == mockup::LineKind::Text) {
            const LayerId lid = held->layers[static_cast<usize>(li)];
            if (!child->layer(lid)) return fail("field", "a camada deste campo foi apagada");
            history_.before_mutation(*child, childId, "texto do modelo");
            bump_model_revision_locked();
            Layer* l = child->layer(lid);
            l->text.content = value;
            l->text.spans.clear();
            place_text(m->lines[static_cast<usize>(li)], look, *l);
            return finish();
        }
        if (!held->value(id) && !(id == "span" && m->music)) return fail("field", "campo desconhecido");
        auto next = std::make_shared<MockupData>(*held);
        if (id == "accent") {
            Vec4 c;
            if (!mockup::parse_hex(value, c)) return fail("value", "cor invalida");
            next->set(id, mockup::to_hex(c));
        } else if (id == "theme") {
            if (value != "light" && value != "dark") return fail("value", "tema invalido");
            next->set(id, value);
        } else if (id == "span") {
            if (value != "part" && value != "full") return fail("value", "trecho invalido");
            next->set(id, value);
        } else {
            for (const mockup::Field& f : m->fields) {
                if (f.id != id) continue;
                if (f.type != "number") { next->set(id, value); continue; }
                char* end = nullptr;
                const f64 v = std::strtod(value.c_str(), &end);
                if (!end || end == value.c_str() || !std::isfinite(v)) return fail("value", "numero invalido");
                char b[32];
                std::snprintf(b, sizeof b, "%g", std::clamp(v, static_cast<f64>(f.lo), static_cast<f64>(f.hi)));
                next->set(id, b);
            }
        }
        history_.before_mutation(*child, childId, "campo do modelo");
        bump_model_revision_locked();
        if (id == "accent" || id == "theme") {
            // Só muda a cor que ainda é a do modelo: o que a pessoa pintou fica.
            const Look now = look_of(*m, *next, *child);
            for (usize i = 0; i < m->lines.size() && i < held->layers.size(); ++i) {
                Layer* l = child->layer(held->layers[i]);
                if (!l) continue;
                if (m->lines[i].kind == mockup::LineKind::Text) {
                    const auto* c = m->lines[i].attr("c");
                    const std::string token = c ? *c : "$ink";
                    if (same(l->text.color, look.color(token))) l->text.color = now.color(token);
                    continue;
                }
                const auto was = line_groups(m->lines[i], look), will = line_groups(m->lines[i], now);
                auto& groups = l->shape.vector.groups;
                for (usize g = 0; g < groups.size() && g < was.size(); ++g) {
                    auto paint = [](VectorPaint& p, const VectorPaint& a, const VectorPaint& b) {
                        if (!same_paint(p, a)) return;
                        p.color = b.color;
                        for (usize s = 0; s < p.stops.size(); ++s) p.stops[s].color = b.stops[s].color;
                    };
                    paint(groups[g].fill.paint, was[g].fill.paint, will[g].fill.paint);
                    paint(groups[g].stroke.paint, was[g].stroke.paint, will[g].stroke.paint);
                }
            }
        }
        child->set_mockup(next);
        return finish();
    }

    // O grupo passa a mostrar uma cópia da composição de dentro: o desfazer
    // guarda a de fora (com o que foi importado) e volta a apontar para a original.
    auto fork = [&]() -> bool {
        const CompositionId nid = tl.create_composition(child->name(), child->width(), child->height(), child->fps());
        Composition* copy = tl.composition(nid);
        comp = tl.composition(parentId);
        child = tl.composition(childId);
        outer = comp ? comp->layer(outerId) : nullptr;
        if (!copy || !child || !outer) return false;
        const std::string name = child->name();
        copy->restore_from(*child);
        copy->set_name(name);
        outer->nested.composition = nid;
        childId = nid;
        child = copy;
        return true;
    };

    if (op == "music") {
        const LayerId id = LayerId::unpack(musicId);
        const Layer* l = musicId ? comp->layer(id) : nullptr;
        if (musicId && (!l || !sounds(*l) || !l->source.valid())) return fail("music", "escolha uma camada com som");
        if (marked) history_.before_mutation(*comp, parentId, "musica do modelo");   // a música acabou de ser importada
        else history_.before_mutation(*child, childId, "musica do modelo");
        bump_model_revision_locked();
        if (marked && !fork()) return fail("memory", "composicao nao criada");
        l = musicId ? comp->layer(id) : nullptr;
        auto next = std::make_shared<MockupData>(*held);
        link_music(*child, *next, *m, look, l, id);
        child->set_mockup(next);
        if (marked) { selection_.assign(1, outerId.pack()); configure_playback_locked(comp); }
        prepare_mockup_music_locked();
        return finish();
    }

    if (op == "duration") {
        const i64 frames = std::max<i64>(1, std::llround(std::clamp(num(field(req, "seconds"), 0.0), 0.5, 3600.0) * fps));
        history_.before_mutation(*comp, parentId, "duracao do modelo");
        bump_model_revision_locked();
        outer->end = FrameIndex{outer->start.value + frames};
        // O conteúdo sobra; só um tempo maior que o de dentro o estica.
        if (frames > child->duration().value) {
            const i64 old = child->duration().value;
            child->set_duration(FrameIndex{frames});
            for (u32 i = 0; i < child->order().size(); ++i)
                if (Layer* l = child->layer(child->order().at(i)); l && l->end.value == old) l->end = FrameIndex{frames};
        }
        if (outer->end.value > comp->duration().value) comp->set_duration(outer->end);
        configure_playback_locked(comp);
        return finish();
    }

    if (op == "media" || op == "media_clear") {
        const std::string id = str(field(req, "field"));
        const i32 li = line_of(id);
        if (li < 0 || m->lines[static_cast<usize>(li)].kind != mockup::LineKind::Media) return fail("field", "campo sem imagem");
        const LayerId baseId = held->layers[static_cast<usize>(li)];
        if (!child->layer(baseId)) return fail("field", "a camada deste campo foi apagada");
        const LayerId fromId = LayerId::unpack(id_of(field(req, "from")));
        std::optional<Layer> src;
        if (op == "media") {
            const Layer* l = comp->layer(fromId);
            if (!l || fromId == outerId || (l->kind != LayerKind::Image && l->kind != LayerKind::Video)) return fail("media", "escolha uma imagem ou um video");
            src.emplace(*l);
        }
        history_.before_mutation(*comp, parentId, "imagem do modelo");
        bump_model_revision_locked();
        if (!fork()) return fail("memory", "composicao nao criada");
        Composition* copy = child;
        auto next = std::make_shared<MockupData>(*held);
        for (auto it = next->media.begin(); it != next->media.end();) {
            if (it->first != id) { ++it; continue; }
            media_.close_layer(it->second);
            (void)copy->remove_layer(it->second);
            it = next->media.erase(it);
        }
        if (src) {
            const mockup::Line& line = m->lines[static_cast<usize>(li)];
            const LayerId nl = copy->add_layer(src->kind, src->name);
            Layer* l = copy->layer(nl);
            if (!l) return fail("memory", "camada nao criada");
            const Vec3 anchor = src->transform.anchor;
            *l = *src;
            l->tracks = TrackSet{};
            l->trackId = copy->new_track_id();
            l->start = FrameIndex{0};
            l->end = copy->duration();
            l->offset = FrameIndex{0};
            l->loopMedia = l->kind == LayerKind::Video;
            l->muted = true;
            l->parent = baseId;
            l->clipToBelow = true;
            if (const Layer* base = copy->layer(baseId)) { l->matteSource = base->matteSource; l->matteMode = base->matteMode; }
            // Enche o lugar sem deformar; o que sobra fica atrás da moldura.
            const f32 iw = std::max(1.0f, anchor.x * 2.0f), ih = std::max(1.0f, anchor.y * 2.0f);
            const f32 s = std::max(look.n(line.args[2]) * look.k / iw, look.n(line.args[3]) * look.k / ih);
            l->transform = Transform{};
            l->transform.anchor = Vec3{iw * 0.5f, ih * 0.5f, 0.0f};
            l->transform.position = Vec3{look.n(line.args[0]) * look.k, look.n(line.args[1]) * look.k, 0.0f};
            l->transform.scale = Vec3{s, s, 1.0f};
            const i32 at = copy->order().index_of(baseId);
            (void)copy->order().move_to(nl, static_cast<u32>(at + 1));
            copy->rebuild_draw_order();
            next->media.emplace_back(id, nl);
            media_.close_layer(fromId);
            (void)comp->remove_layer(fromId);
            // A importação pode ter esticado o projeto; ela não ficou nele.
            if (const auto* d = field(req, "frames")) comp->set_duration(FrameIndex{static_cast<i64>(std::max(1.0, num(d, static_cast<f64>(comp->duration().value))))});
        }
        copy->set_mockup(next);
        comp->rebuild_draw_order();
        selection_.assign(1, outerId.pack());
        configure_playback_locked(comp);
        return finish();
    }
    return fail("op", "pedido desconhecido");
}

} // namespace aurea
