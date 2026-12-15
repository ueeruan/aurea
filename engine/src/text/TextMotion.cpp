// =============================================================================
//  Aurea / text / TextMotion.cpp
// =============================================================================
#include "aurea/text/TextMotion.hpp"

#include "aurea/animation/Curve.hpp"
#include "aurea/timeline/Layer.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace aurea::text {
namespace {

enum class Kind : u8 { Move, Type, Cipher, Code, Flicker, Blink, Flow, Jitter, Yoyo, Scatter, Space, Bulge, Roll, Free };
enum class Ease : u8 { Cubic, Bounce, Spring };
enum class Order : u8 { Forward, Reverse, Ends };
enum class Fade : u8 { Cut, Quick, Full };

/// Como a animação se mexe. Distâncias em fração do ajuste principal.
struct Act {
    Kind kind = Kind::Move;
    f32 dx = 0, dy = 0;
    Ease ease = Ease::Cubic;
    Fade fade = Fade::Cut;
    Order order = Order::Forward;
    f32 scale = 1.0f;       ///< escala de partida (sem o ajuste Escala)
    f32 blur = 0;           ///< em
    u32 cursor = 0;         ///< digitação: o caractere do cursor
    bool placeholder = false;   ///< digitação: o cursor ocupa todas as letras que faltam
};

struct Entry { MotionSpec spec; Act act; };

using C = MotionCategory;
using L = MotionLabel;
constexpr MotionParam kDist{L::Distance, 0, 1000, 150};
constexpr MotionParam together(f32 v) { return {L::Together, 0, 100, v}; }
constexpr MotionParam rotation(f32 v) { return {L::Rotation, -720, 720, v}; }
constexpr MotionParam scale(f32 v) { return {L::Scale, 0, 1000, v}; }

// O id é a posição + 1 e vai para o projeto: só acrescente no fim.
const Entry kSpecs[] = {
    // --- Entrar e sair --------------------------------------------------------
    {{"fly_top_in", C::Fly, 0, false, false, {kDist, together(50)}}, {.dy = -1, .fade = Fade::Quick}},
    {{"fly_bottom_in", C::Fly, 0, false, false, {kDist, together(50)}}, {.dy = 1, .fade = Fade::Quick}},
    {{"fly_left_in", C::Fly, 0, false, false, {kDist, together(50)}}, {.dx = -1, .fade = Fade::Quick}},
    {{"fly_right_in", C::Fly, 0, false, false, {kDist, together(50)}}, {.dx = 1, .fade = Fade::Quick}},
    {{"bounce_in", C::Fly, 0, false, false, {kDist, together(70)}}, {.dy = -1, .ease = Ease::Bounce, .fade = Fade::Quick}},
    {{"fly_top_out", C::Fly, 0, false, true, {kDist, together(50)}}, {.dy = -1, .fade = Fade::Quick}},
    {{"fly_bottom_out", C::Fly, 0, false, true, {kDist, together(50)}}, {.dy = 1, .fade = Fade::Quick}},
    {{"fly_left_out", C::Fly, 0, false, true, {kDist, together(50)}}, {.dx = -1, .fade = Fade::Quick}},
    {{"fly_right_out", C::Fly, 0, false, true, {kDist, together(50)}}, {.dx = 1, .fade = Fade::Quick}},
    {{"bounce_out", C::Fly, 0, false, true, {kDist, together(70)}}, {.dy = -1, .ease = Ease::Bounce, .fade = Fade::Quick}},
    {{"fade_fall", C::Fly, 0, false, false, {{L::Distance, 0, 1000, 60}, together(70)}}, {.dy = -1, .fade = Fade::Full}},
    {{"spin_in", C::Fly, 0, false, false, {rotation(180), together(60)}}, {.fade = Fade::Quick, .scale = 0}},
    {{"far_in", C::Fly, 0, false, false, {scale(400), together(60)}}, {.fade = Fade::Full, .blur = 0.12f}},
    {{"letter_rain", C::Fly, 0, true, false, {{L::Distance, 0, 1000, 400}, together(60)}}, {.dy = -1, .fade = Fade::Quick}},
    {{"scatter_in", C::Fly, 0, true, false, {{L::Distance, 0, 1000, 300}, together(60)}}, {.kind = Kind::Scatter, .fade = Fade::Quick}},
    {{"jitter", C::Fly, 0, false, false, {{L::Strength, 0, 100, 30}}}, {.kind = Kind::Jitter}},
    {{"yoyo", C::Fly, 0, false, false, {kDist, together(60)}}, {.kind = Kind::Yoyo, .fade = Fade::Quick}},
    {{"far_out", C::Fly, 0, false, true, {scale(400), together(60)}}, {.fade = Fade::Full, .blur = 0.12f}},
    {{"spring_in", C::Fly, 0, false, false, {kDist, together(70)}}, {.dy = 1, .ease = Ease::Spring, .fade = Fade::Quick}},
    // --- Digitação ------------------------------------------------------------
    {{"type_plain", C::Type, 0, false, false, {}}, {.kind = Kind::Type}},
    {{"type_bar", C::Type, 0, false, false, {}}, {.kind = Kind::Type, .cursor = '|'}},
    {{"type_underscore", C::Type, 0, false, false, {}}, {.kind = Kind::Type, .cursor = '_'}},
    {{"type_block", C::Type, 0, false, false, {}}, {.kind = Kind::Type, .cursor = 0x2588}},
    {{"type_pop", C::Type, 0, false, false, {scale(170), together(30)}}, {}},
    {{"type_random", C::Type, 0, true, false, {}}, {.kind = Kind::Type}},
    {{"type_blanks", C::Type, 0, false, false, {}}, {.kind = Kind::Type, .cursor = '_', .placeholder = true}},
    {{"cipher", C::Type, 0, false, false, {}}, {.kind = Kind::Cipher}},
    {{"type_words", C::Type, 1, false, false, {}}, {.kind = Kind::Type}},
    {{"type_hop", C::Type, 0, false, false, {{L::Distance, 0, 1000, 25}, together(30)}}, {.dy = -1}},
    {{"fade_middle", C::Type, 0, false, false, {together(50)}}, {.fade = Fade::Full, .order = Order::Ends}},
    {{"random_code", C::Type, 0, true, false, {}}, {.kind = Kind::Code}},
    {{"fade_in", C::Type, 0, false, false, {together(60)}}, {.fade = Fade::Full}},
    {{"random_in", C::Type, 0, true, false, {together(50)}}, {.fade = Fade::Full}},
    {{"random_out", C::Type, 0, true, true, {together(50)}}, {.fade = Fade::Full}},
    {{"erase_end", C::Type, 0, false, true, {}}, {.kind = Kind::Type, .order = Order::Reverse}},
    {{"erase_start", C::Type, 0, false, true, {}}, {.kind = Kind::Type}},
    {{"fade_out", C::Type, 0, false, true, {together(60)}}, {.fade = Fade::Full}},
    {{"erase_random", C::Type, 0, true, true, {}}, {.kind = Kind::Type}},
    // --- Piscar ---------------------------------------------------------------
    {{"flicker_sequence", C::Flicker, 0, false, false, {{L::Strength, 0, 100, 100}, together(50)}}, {.kind = Kind::Flicker}},
    {{"flicker_in", C::Flicker, 0, false, false, {{L::Strength, 0, 100, 100}, together(100)}}, {.kind = Kind::Flicker}},
    {{"flicker", C::Flicker, 0, false, false, {{L::Strength, 0, 100, 80}}}, {.kind = Kind::Blink}},
    {{"color_flow", C::Flicker, 0, false, false, {{L::Hue, 0, 360, 0}, together(50)}}, {.kind = Kind::Flow}},
    {{"flicker_out", C::Flicker, 0, false, true, {{L::Strength, 0, 100, 100}, together(100)}}, {.kind = Kind::Flicker}},
    // --- Esticar --------------------------------------------------------------
    {{"grow", C::Stretch, 0, false, false, {scale(0), together(100)}}, {}},
    {{"grow_sequence", C::Stretch, 0, false, false, {scale(0), together(50)}}, {}},
    {{"grow_fade", C::Stretch, 0, false, false, {scale(40), together(70)}}, {.fade = Fade::Full}},
    {{"grow_random", C::Stretch, 0, true, false, {scale(0), together(50)}}, {}},
    {{"grow_spin", C::Stretch, 0, false, false, {rotation(45), together(50)}}, {.scale = 0}},
    {{"shrink", C::Stretch, 0, false, true, {scale(0), together(100)}}, {}},
    {{"shrink_sequence", C::Stretch, 0, false, true, {scale(0), together(50)}}, {}},
    {{"shrink_fade", C::Stretch, 0, false, true, {scale(40), together(70)}}, {.fade = Fade::Full}},
    {{"shrink_random", C::Stretch, 0, true, true, {scale(0), together(50)}}, {}},
    {{"bulge", C::Stretch, 0, false, false, {scale(220), together(60)}}, {.kind = Kind::Bulge}},
    {{"fall_open", C::Stretch, 0, false, false, {{L::Spacing, -300, 300, 60}, scale(250)}}, {.kind = Kind::Space, .fade = Fade::Full, .blur = 0.2f}},
    // --- Espaçamento ----------------------------------------------------------
    {{"squeeze", C::Spacing, 0, false, false, {{L::Spacing, -300, 300, 80}}}, {.kind = Kind::Space}},
    {{"squeeze_fade", C::Spacing, 0, false, false, {{L::Spacing, -300, 300, 80}}}, {.kind = Kind::Space, .fade = Fade::Full}},
    {{"unfold", C::Spacing, 0, false, false, {{L::Spacing, -300, 300, -55}}}, {.kind = Kind::Space}},
    {{"unfold_fade", C::Spacing, 0, false, false, {{L::Spacing, -300, 300, -55}}}, {.kind = Kind::Space, .fade = Fade::Full, .blur = 0.06f}},
    // --- Avançado: o estado de partida é da pessoa ------------------------------
    {{"free_motion", C::Advanced, 0, false, false, {{L::PositionX, -2000, 2000, 0}, {L::PositionY, -2000, 2000, 100}, scale(100), rotation(0),
        {L::Opacity, 0, 100, 0}, together(60)}}, {.kind = Kind::Free}},
    {{"free_spacing", C::Advanced, 0, false, false, {{L::Spacing, -300, 300, 50}, {L::Opacity, 0, 100, 100}}}, {.kind = Kind::Free}},
    {{"free_character", C::Advanced, 0, false, false, {{L::CharacterShift, -200, 200, 12}, {L::Opacity, 0, 100, 100}, together(60)}}, {.kind = Kind::Roll}},
    {{"free_all", C::Advanced, 0, false, false, {{L::PositionX, -2000, 2000, 0}, {L::PositionY, -2000, 2000, 0}, scale(200), rotation(0),
        {L::Opacity, 0, 100, 0}, {L::Blur, 0, 100, 10}, {L::Spacing, -300, 300, 0}, together(60)}}, {.kind = Kind::Free}},
};

const Entry* entry(u32 id) noexcept { return id >= 1 && id <= std::size(kSpecs) ? &kSpecs[id - 1] : nullptr; }

u32 hash(u32 a, u32 b, u32 c) noexcept {
    u32 h = a * 0x9E3779B1u ^ (b + 0x7F4A7C15u) * 0x85EBCA77u ^ (c + 0x165667B1u) * 0xC2B2AE3Du;
    h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; h ^= h >> 15;
    return h;
}
f32 unit_random(u32 a, u32 b, u32 c) noexcept { return static_cast<f32>(hash(a, b, c) & 0xFFFFFFu) / 16777215.0f; }

std::vector<u32> shuffled(u32 count, u32 seed) {
    std::vector<u32> p(count);
    for (u32 i = 0; i < count; ++i) p[i] = i;
    for (u32 i = count; i > 1; --i) std::swap(p[i - 1], p[hash(seed, i, 7u) % i]);
    return p;
}

/// O quanto já andou (0..1), parado nas duas pontas.
f32 eased(Ease e, f32 t) noexcept {
    t = std::clamp(t, 0.0f, 1.0f);
    const f32 rest = 1.0f - t;
    if (e == Ease::Spring) return 1.0f - rest * rest * rest * std::cos(3.5f * kPi * t);
    if (e == Ease::Bounce) {
        constexpr f32 n = 7.5625f, d = 2.75f;
        if (t < 1.0f / d) return n * t * t;
        if (t < 2.0f / d) { t -= 1.5f / d; return n * t * t + 0.75f; }
        if (t < 2.5f / d) { t -= 2.25f / d; return n * t * t + 0.9375f; }
        t -= 2.625f / d;
        return n * t * t + 0.984375f;
    }
    return 1.0f - rest * rest * rest;
}

/// O que a animação precisa saber no instante.
struct State {
    const Entry* e = nullptr;
    f32 progress = 1;                     ///< 0..1
    f32 value[kMotionParamCount] = {};
    u32 count = 1, seed = 1, tick = 0;
    std::vector<u32> order;

    [[nodiscard]] f32 get(MotionLabel label, f32 fallback) const noexcept {
        for (u32 i = 0; i < kMotionParamCount; ++i) if (e->spec.params[i].label == label) return value[i];
        return fallback;
    }
    [[nodiscard]] u32 rank(u32 unit) const noexcept {
        unit = std::min(unit, count - 1);
        if (!order.empty()) return order[unit];
        if (e->act.order == Order::Reverse) return count - 1 - unit;
        // Das pontas para o meio: as duas letras do mesmo passo andam juntas.
        if (e->act.order == Order::Ends) return std::min(unit, count - 1 - unit) * 2;
        return unit;
    }
    /// 0..1 da unidade: "Juntas" 100 % = todas ao mesmo tempo, 0 = uma depois da outra.
    [[nodiscard]] f32 time(u32 r) const noexcept {
        const f32 gap = 1.0f - std::clamp(get(MotionLabel::Together, 100.0f) * 0.01f, 0.0f, 1.0f);
        const f32 steps = 1.0f + static_cast<f32>(count - 1) * gap;
        // A folga do arredondamento: em 100 % a última chega.
        return progress >= 1.0f ? 1.0f : std::clamp(progress * steps - static_cast<f32>(r) * gap, 0.0f, 1.0f);
    }
    /// Digitação: quantas unidades já passaram.
    [[nodiscard]] u32 typed() const noexcept {
        return std::min(count, static_cast<u32>(progress * static_cast<f32>(count) + 1e-3f));
    }
};

bool stepped(Kind k) noexcept { return k == Kind::Type || k == Kind::Cipher || k == Kind::Code || k == Kind::Roll; }

State state_at(const Entry& e, const TextAnimator& a, u32 ai, const TrackSet& tracks, f64 local, f64 fps, u32 count) {
    State s;
    s.e = &e;
    // As letras trocam antes do layout, uma vez por quadro: as amostras do
    // desfoque de movimento do mesmo quadro usam o mesmo passo.
    if (stepped(e.act.kind)) local = std::floor(local + 0.5);
    s.progress = std::clamp(anim_param(tracks, ai, kMotionProgress, local, a.motionProgress) * 0.01f, 0.0f, 1.0f);
    for (u32 i = 0; i < kMotionParamCount; ++i) s.value[i] = anim_param(tracks, ai, kMotionParam0 + i, local, a.motionParams[i]);
    s.count = std::max<u32>(1, count);
    s.seed = selector_seed(a.selector, tracks, ai, 0, local);
    s.tick = static_cast<u32>(std::max(0.0, std::floor(local / (fps > 0 ? fps : 30.0) * 14.0)));
    if (a.selector.randomOrder) s.order = shuffled(s.count, s.seed);
    return s;
}

struct Shape {
    f32 x = 0, y = 0;            ///< em
    f32 sx = 1, sy = 1, rotation = 0, opacity = 1, blur = 0;
    f32 spacing = 0;             ///< em entre letras
    f32 hue = 0, mix = 0;
};

Shape shape_of(const State& s, u32 unit) noexcept {
    const Act& act = s.e->act;
    const bool out = s.e->spec.out;
    const u32 r = s.rank(unit);
    Shape o;
    if (act.kind == Kind::Type) {
        const bool passed = r < s.typed();
        o.opacity = passed != out ? 1.0f : 0.0f;
        return o;
    }
    if (act.kind == Kind::Cipher) {
        // Três letras embaralhadas na frente da que acabou de sair.
        o.opacity = r < s.typed() + (s.progress > 0.0f ? 3u : 0u) ? 1.0f : 0.0f;
        return o;
    }
    if (act.kind == Kind::Code) { o.opacity = s.progress > 0.0f ? 1.0f : 0.0f; return o; }
    if (act.kind == Kind::Blink) {
        const u32 step = static_cast<u32>(s.progress * 40.0f);
        if (s.progress > 0.0f && s.progress < 1.0f && (hash(s.seed, r, step) & 1u)) o.opacity = 1.0f - s.get(MotionLabel::Strength, 80) * 0.01f;
        return o;
    }
    if (act.kind == Kind::Jitter) {
        if (s.progress <= 0.0f || s.progress >= 1.0f) return o;
        const u32 step = static_cast<u32>(s.progress * 60.0f);
        const f32 k = s.get(MotionLabel::Strength, 30) * 0.01f * std::min(1.0f, 8.0f * std::min(s.progress, 1.0f - s.progress));
        o.x = (unit_random(s.seed, unit, step * 3u) * 2 - 1) * k * 0.4f;
        o.y = (unit_random(s.seed, unit, step * 3u + 1u) * 2 - 1) * k * 0.4f;
        o.rotation = (unit_random(s.seed, unit, step * 3u + 2u) * 2 - 1) * k * 40.0f;
        return o;
    }
    const f32 t = s.time(r);
    const f32 shown = out ? 1.0f - t : t;         // 0 = fora, 1 = no lugar
    const f32 w = 1.0f - eased(act.ease, shown);  // quanto do estado de partida
    if (act.kind == Kind::Flow) {
        o.hue = s.get(MotionLabel::Hue, 0);
        o.mix = std::sin(kPi * t);
        return o;
    }
    if (act.kind == Kind::Bulge) {
        const f32 k = std::sin(kPi * t);
        o.sx = o.sy = 1.0f + k * k * (s.get(MotionLabel::Scale, 100) * 0.01f - 1.0f);
        return o;
    }
    if (act.kind == Kind::Flicker) {
        const f32 dim = 1.0f - s.get(MotionLabel::Strength, 100) * 0.01f;
        if (shown <= 0.0f) o.opacity = 0.0f;
        else if (shown < 1.0f) o.opacity = unit_random(s.seed, r, static_cast<u32>(shown * 12.0f)) < shown ? 1.0f : dim;
        return o;
    }
    switch (act.fade) {
        case Fade::Cut: o.opacity = shown > 0.0f ? 1.0f : 0.0f; break;
        case Fade::Quick: o.opacity = std::min(1.0f, shown * 3.0f); break;
        case Fade::Full: o.opacity = shown; break;
    }
    if (act.kind == Kind::Free || act.kind == Kind::Roll) {
        o.opacity = 1.0f + std::clamp(w, 0.0f, 1.0f) * (s.get(MotionLabel::Opacity, 100) * 0.01f - 1.0f);
        o.x = s.get(MotionLabel::PositionX, 0) * 0.01f * w;
        o.y = s.get(MotionLabel::PositionY, 0) * 0.01f * w;
    }
    const f32 distance = s.get(MotionLabel::Distance, 0) * 0.01f;
    if (act.kind == Kind::Scatter) {
        const f32 angle = unit_random(s.seed, unit, 11u) * 2.0f * kPi;
        o.x = std::cos(angle) * distance * w;
        o.y = std::sin(angle) * distance * w;
    } else if (act.kind == Kind::Yoyo) {
        o.y = -distance * std::cos(1.5f * kPi * shown) * (1.0f - shown);
    } else {
        o.x += act.dx * distance * w;
        o.y += act.dy * distance * w;
    }
    // Espaçamento: negativo abre do meio, então nunca some de vez antes de andar.
    if (act.kind == Kind::Space && act.fade == Fade::Cut) o.opacity = 1.0f;
    o.spacing = s.get(MotionLabel::Spacing, 0) * 0.01f * w;
    o.sx = o.sy = 1.0f + w * (s.get(MotionLabel::Scale, act.scale * 100.0f) * 0.01f - 1.0f);
    o.rotation = s.get(MotionLabel::Rotation, 0) * w;
    o.blur = std::max(0.0f, w) * s.get(MotionLabel::Blur, act.blur * 100.0f) * 0.01f;
    return o;
}

Vec3 hue_color(f32 degrees) noexcept {
    const f32 h = std::fmod(std::max(0.0f, degrees), 360.0f) / 60.0f;
    const auto channel = [h](f32 shift) {
        const f32 k = std::fmod(h + shift, 6.0f);
        return std::clamp(std::fabs(k - 3.0f) - 1.0f, 0.0f, 1.0f);
    };
    return {channel(0.0f), channel(4.0f), channel(2.0f)};
}

bool is_space(u32 cp) noexcept { return cp == ' ' || cp == '\n' || cp == '\t' || cp == '\r'; }

/// A letra embaralhada: maiúscula por maiúscula, dígito por dígito; o resto vira um sinal.
u32 scramble(u32 cp, u32 roll) noexcept {
    if (cp >= 'A' && cp <= 'Z') return 'A' + roll % 26;
    if (cp >= 'a' && cp <= 'z') return 'a' + roll % 26;
    if (cp >= '0' && cp <= '9') return '0' + roll % 10;
    static constexpr char kSigns[] = "#%&@$?!*+=";
    return static_cast<u32>(kSigns[roll % 10]);
}

u32 rolled(u32 cp, i32 d) noexcept {
    const auto turn = [d](u32 c, u32 lo, i32 n) { return lo + static_cast<u32>(((static_cast<i32>(c - lo) + d) % n + n) % n); };
    if (cp >= 'A' && cp <= 'Z') return turn(cp, 'A', 26);
    if (cp >= 'a' && cp <= 'z') return turn(cp, 'a', 26);
    if (cp >= '0' && cp <= '9') return turn(cp, '0', 10);
    return cp;
}

/// A unidade de cada código (como o seletor conta) e o total.
std::vector<u32> content_units(const std::vector<u32>& cps, u32 basedOn, u32& count) {
    std::vector<u32> units(cps.size());
    u32 word = 0, line = 0, ink = 0;
    bool inWord = false;
    for (usize i = 0; i < cps.size(); ++i) {
        const bool space = is_space(cps[i]);
        if (space && inWord) { ++word; inWord = false; }
        if (!space) inWord = true;
        units[i] = basedOn == 1 ? word : basedOn == 2 ? line : basedOn == 3 ? ink : static_cast<u32>(i);
        if (!space) ++ink;
        if (cps[i] == '\n') ++line;
    }
    count = std::max<u32>(1, basedOn == 1 ? word + (inWord ? 1u : 0u) : basedOn == 2 ? line + 1 : basedOn == 3 ? ink : static_cast<u32>(cps.size()));
    return units;
}

/// Onde fica o cursor: a primeira letra que falta (nunca numa quebra de linha). -1 = sem cursor.
i32 cursor_at(const State& s, const std::vector<u32>& cps, const std::vector<u32>& units) noexcept {
    if (!s.e->act.cursor || s.e->act.placeholder || !s.order.empty() || s.progress >= 1.0f) return -1;
    const u32 typed = s.typed();
    for (usize i = 0; i < cps.size(); ++i)
        if (units[i] >= typed && cps[i] != '\n' && cps[i] != '\r') return static_cast<i32>(i);
    return -1;
}

/// O código que aparece no lugar de `cps[i]`.
u32 shown_code(const State& s, const std::vector<u32>& cps, const std::vector<u32>& units, usize i, i32 cursor) noexcept {
    const Act& act = s.e->act;
    const u32 cp = cps[i];
    if (static_cast<i32>(i) == cursor) return act.cursor;
    if (is_space(cp)) return cp;
    const u32 r = s.rank(units[i]);
    if (act.placeholder && r >= s.typed() && s.progress > 0.0f) return act.cursor;
    if ((act.kind == Kind::Cipher || act.kind == Kind::Code) && s.progress < 1.0f && r >= s.typed())
        return scramble(cp, hash(s.seed, static_cast<u32>(i), s.tick));
    if (act.kind == Kind::Roll) {
        const f32 w = 1.0f - eased(act.ease, s.time(r));
        return rolled(cp, static_cast<i32>(std::lround(s.get(MotionLabel::CharacterShift, 0) * w)));
    }
    return cp;
}

} // namespace

u32 motion_count() noexcept { return static_cast<u32>(std::size(kSpecs)); }
const MotionSpec* motion_spec(u32 id) noexcept { const Entry* e = entry(id); return e ? &e->spec : nullptr; }

TextAnimator make_motion_animator(u32 id) {
    TextAnimator a;
    const MotionSpec* spec = motion_spec(id);
    if (!spec) return a;
    a.name = spec->key;
    a.motion = static_cast<u16>(id);
    a.selector.type = kTextSelectorRange;
    a.selector.basedOn = spec->basedOn;
    a.selector.randomOrder = spec->random;
    // Parado = o texto no lugar.
    a.motionProgress = spec->out ? 0.0f : 100.0f;
    for (u32 i = 0; i < kMotionParamCount; ++i) a.motionParams[i] = spec->params[i].value;
    return a;
}

bool motion_changes_content(u32 id) noexcept {
    const Entry* e = entry(id);
    return e && (e->act.cursor || e->act.kind == Kind::Cipher || e->act.kind == Kind::Code || e->act.kind == Kind::Roll);
}

std::vector<u32> decode_code_points(const std::string& s) {
    std::vector<u32> cps;
    cps.reserve(s.size());
    for (usize i = 0; i < s.size();) {
        const u8 c = static_cast<u8>(s[i]);
        const auto next = [&](usize k) { return static_cast<u32>(static_cast<u8>(s[i + k]) & 0x3Fu); };
        u32 cp = 0xFFFD;
        usize n = 1;
        if (c < 0x80) cp = c;
        else if ((c >> 5) == 0x6 && i + 1 < s.size()) { cp = (c & 0x1Fu) << 6 | next(1); n = 2; }
        else if ((c >> 4) == 0xE && i + 2 < s.size()) { cp = (c & 0x0Fu) << 12 | next(1) << 6 | next(2); n = 3; }
        else if ((c >> 3) == 0x1E && i + 3 < s.size()) { cp = (c & 0x07u) << 18 | next(1) << 12 | next(2) << 6 | next(3); n = 4; }
        cps.push_back(cp);
        i += n;
    }
    return cps;
}

std::string encode_code_points(const std::vector<u32>& cps) {
    std::string out;
    out.reserve(cps.size());
    const auto tail = [&](u32 cp, int shift) { out += static_cast<char>(0x80 | ((cp >> shift) & 0x3F)); };
    for (const u32 cp : cps) {
        if (cp < 0x80) out += static_cast<char>(cp);
        else if (cp < 0x800) { out += static_cast<char>(0xC0 | (cp >> 6)); tail(cp, 0); }
        else if (cp < 0x10000) { out += static_cast<char>(0xE0 | (cp >> 12)); tail(cp, 6); tail(cp, 0); }
        else { out += static_cast<char>(0xF0 | (cp >> 18)); tail(cp, 12); tail(cp, 6); tail(cp, 0); }
    }
    return out;
}

void apply_motion_content(const TextData& t, u32 ai, const TrackSet& tracks, f64 local, f64 fps, std::vector<u32>& cps, std::vector<u32>& slots) {
    if (ai >= t.animators.size() || cps.empty()) return;
    const TextAnimator& a = t.animators[ai];
    const Entry* e = entry(a.motion);
    if (!e) return;
    u32 count = 1;
    const std::vector<u32> units = content_units(cps, a.selector.basedOn, count);
    const State s = state_at(*e, a, ai, tracks, local, fps, count);
    const i32 cursor = cursor_at(s, cps, units);
    const std::vector<u32> before = cps;
    for (usize i = 0; i < cps.size(); ++i) {
        const u32 cp = shown_code(s, before, units, i, cursor);
        if (cp == before[i]) continue;
        if (slots.size() != cps.size()) slots.resize(cps.size(), 0u);
        // A vaga é a da letra do texto (a primeira troca vale): o texto não anda.
        // O cursor encosta à esquerda; as letras trocadas, no meio.
        if (!slots[i]) slots[i] = (before[i] & 0x1FFFFFu) | (static_cast<i32>(i) == cursor ? 1u : 2u) << 24;
        cps[i] = cp;
    }
}

void evaluate_motion(const TextData& t, u32 ai, const TrackSet& tracks, f64 local, f64 fps, const std::vector<GlyphUnits>& units,
                     u32 chars, u32 words, u32 lines, bool content, std::vector<GlyphAnim>& out) {
    if (ai >= t.animators.size()) return;
    const TextAnimator& a = t.animators[ai];
    const Entry* e = entry(a.motion);
    if (!e || units.empty()) return;
    const u32 basedOn = a.selector.basedOn;
    // Letras sem espaços: a posição entre as que têm tinta.
    std::vector<u32> seen;
    if (basedOn == 3) {
        for (const GlyphUnits& u : units) seen.push_back(u.charIndex);
        std::sort(seen.begin(), seen.end());
        seen.erase(std::unique(seen.begin(), seen.end()), seen.end());
    }
    const u32 count = basedOn == 1 ? words : basedOn == 2 ? lines : basedOn == 3 ? static_cast<u32>(seen.size()) : chars;
    const State s = state_at(*e, a, ai, tracks, local, fps, count);
    i32 cursor = -1;
    if (content && e->act.cursor) {
        const std::vector<u32> cps = decode_code_points(t.content);
        u32 total = 1;
        cursor = cursor_at(s, cps, content_units(cps, basedOn, total));
    }
    const f32 em = std::max(1.0f, t.size);
    const u32 lineSlots = std::max<u32>(1, lines) + 1;
    std::vector<f32> gap(units.size(), 0.0f), width(lineSlots, 0.0f);
    bool spaced = false;
    for (usize g = 0; g < units.size(); ++g) {
        const GlyphUnits& u = units[g];
        const u32 unit = basedOn == 1 ? u.wordIndex : basedOn == 2 ? u.lineIndex
                       : basedOn == 3 ? static_cast<u32>(std::lower_bound(seen.begin(), seen.end(), u.charIndex) - seen.begin()) : u.charIndex;
        Shape m = shape_of(s, unit);
        if (static_cast<i32>(u.charIndex) == cursor) m.opacity = 1.0f;
        if (content && e->act.placeholder && s.progress > 0.0f) m.opacity = 1.0f;
        GlyphAnim& o = out[g];
        o.translate = o.translate + Vec3{m.x * em, m.y * em, 0};
        o.scale.x *= m.sx;
        o.scale.y *= m.sy;
        o.rotation.z += m.rotation;
        o.opacity *= std::clamp(m.opacity, 0.0f, 1.0f);
        o.blur += m.blur * em;
        // Palavra e linha giram e crescem inteiras.
        if ((m.sx != 1.0f || m.rotation != 0.0f) && (basedOn == 1 || basedOn == 2)) o.anchorGrouping = basedOn;
        if (m.mix > 0.0f) { const Vec3 c = hue_color(m.hue); o.fill = Vec4{c.x, c.y, c.z, std::min(1.0f, m.mix)}; }
        if (m.spacing != 0.0f) { gap[g] = m.spacing * em; spaced = true; }
        width[std::min(u.lineIndex, lineSlots - 1)] += gap[g];
    }
    if (!spaced) return;
    // Abre e fecha a partir do meio de cada linha.
    std::vector<f32> pen(lineSlots, 0.0f);
    for (usize g = 0; g < units.size(); ++g) {
        const u32 li = std::min(units[g].lineIndex, lineSlots - 1);
        out[g].trackingShift += pen[li] + gap[g] * 0.5f - width[li] * 0.5f;
        pen[li] += gap[g];
    }
}

f32 motion_padding(const TextAnimator& a, u32 ai, const TrackSet& tracks, f32 size, usize chars) noexcept {
    const Entry* e = entry(a.motion);
    if (!e) return 0.0f;
    f32 extra = 0;
    for (u32 i = 0; i < kMotionParamCount; ++i) {
        f32 v = std::fabs(a.motionParams[i]);
        if (const Track* tr = tracks.find(TrackProperty::TextAnimParam, ai, kMotionParam0 + i)) {
            for (const Keyframe& k : tr->keys) v = std::max(v, std::fabs(k.value));
            // Expressão: o máximo do ajuste, porque o valor do quadro não é o teto.
            if (tr->has_expression()) v = std::max(std::fabs(e->spec.params[i].min), std::fabs(e->spec.params[i].max));
        }
        switch (e->spec.params[i].label) {
            case MotionLabel::Distance: case MotionLabel::PositionX: case MotionLabel::PositionY: extra += v * 0.01f; break;
            case MotionLabel::Scale: extra += std::max(0.0f, v * 0.01f - 1.0f); break;
            case MotionLabel::Rotation: if (v > 0) extra += 0.5f; break;
            case MotionLabel::Strength: extra += 0.5f; break;
            case MotionLabel::Blur: extra += v * 0.02f; break;
            case MotionLabel::Spacing: extra += v * 0.005f * static_cast<f32>(std::min<usize>(chars, 200)); break;
            default: break;
        }
    }
    return (extra + e->act.blur * 2.0f) * std::max(1.0f, size);
}

u32 motion_sample(u32 id, f32 progress, f32* out, u32 capacity) {
    const Entry* e = entry(id);
    if (!e || !out || capacity < kMotionSampleLetters * kMotionSampleFloats || !std::isfinite(progress)) return 0;
    TextAnimator a = make_motion_animator(id);
    a.motionProgress = std::clamp(progress, 0.0f, 1.0f) * 100.0f;
    TextData t;
    t.content = kMotionSample;
    t.size = 1.0f;
    const u16 motion = a.motion;
    t.animators.push_back(std::move(a));
    std::vector<GlyphUnits> units;
    for (u32 i = 0; i < kMotionSampleLetters; ++i) units.push_back({i, i / 2, 0});   // "palavras" de duas letras
    const TrackSet tracks;
    // O embaralhado muda com o tempo: um ciclo da miniatura vale 1,5 s.
    const f64 frame = static_cast<f64>(progress) * 45.0;
    std::vector<GlyphAnim> anim(kMotionSampleLetters);
    evaluate_motion(t, 0, tracks, frame, 30, units, kMotionSampleLetters, 3, 1, true, anim);
    std::vector<u32> cps = decode_code_points(t.content), slots;
    if (motion_changes_content(motion)) apply_motion_content(t, 0, tracks, frame, 30, cps, slots);
    for (u32 i = 0; i < kMotionSampleLetters; ++i) {
        const GlyphAnim& g = anim[i];
        const f32 row[kMotionSampleFloats] = {g.translate.x + g.trackingShift, g.translate.y, g.scale.x, g.scale.y, g.rotation.z, g.opacity,
                                              g.blur, g.fill.x, g.fill.y, g.fill.z, g.fill.w, static_cast<f32>(cps[i])};
        std::copy(std::begin(row), std::end(row), out + i * kMotionSampleFloats);
    }
    return kMotionSampleLetters;
}

} // namespace aurea::text
