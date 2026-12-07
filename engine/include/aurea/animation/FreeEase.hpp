// =============================================================================
//  Aurea / animation / FreeEase.hpp
//
//  Curva LIVRE do trecho (Interpolation::FreeCurve), dez/2026. Pedido de
//  testador: "deixa os gráficos livres, pra você usar como quiser ... fica bem
//  melhor de fazer o shake". Os presets (Elástico, Quique...) só mexem em
//  parâmetros; aqui a pessoa arrasta pontos e alças para onde quiser (também
//  acima de 1 e abaixo de 0), põe e tira pontos.
//
//  Representação: pontos em ordem de x (0..1 = progresso do trecho), cada um
//  com a alça de chegada e a de saída RELATIVAS ao ponto (como as alças das
//  máscaras). Entre dois pontos, uma bézier cúbica; o x das alças fica dentro
//  do trecho, então x(s) é monotônico e cada t tem um só valor. As pontas são
//  (0,0) e (1,1): o trecho começa no keyframe da esquerda e chega exatamente
//  no da direita, como toda curva do motor.
//
//  Só cabeçalho (sem .cpp novo nos três sistemas de build). O motor avalia, as
//  UIs (Kotlin e Swift) só desenham o que o motor amostra.
// =============================================================================
#pragma once

#include "aurea/core/Types.hpp"
#include "aurea/core/Math.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace aurea {

struct FreeEasePoint {
    f32 x = 0.0f, y = 0.0f;
    f32 inX = 0.0f, inY = 0.0f;     ///< alça de chegada, relativa ao ponto (inX ≤ 0)
    f32 outX = 0.0f, outY = 0.0f;   ///< alça de saída, relativa ao ponto (outX ≥ 0)
};

/// Floats por ponto na ponte (JNI / Objective-C++): x, y, inX, inY, outX, outY.
inline constexpr u32 kFreeEaseFloats = 6;
/// Teto de pontos de uma curva (as UIs e a conversão respeitam).
inline constexpr u32 kFreeEaseMaxPoints = 64;
/// Pontos que a conversão de um preset usa no máximo (sobra espaço para a pessoa pôr mais).
inline constexpr u32 kFreeEaseConvertMaxPoints = 32;
/// Faixa vertical dos pontos: bem além de 0..1 (antecipação, overshoot, tremor).
inline constexpr f32 kFreeEaseYMin = -4.0f;
inline constexpr f32 kFreeEaseYMax = 5.0f;
/// Menor distância em x entre dois pontos vizinhos.
inline constexpr f32 kFreeEaseMinGap = 0.001f;

/// O parâmetro s da bézier de tempo (0, x1, x2, 1) em que x(s) = x. Mesmo
/// Newton protegido por bisseção de `cubic_bezier`.
[[nodiscard]] inline f64 free_ease_param(f64 x1, f64 x2, f64 x) noexcept {
    if (x <= 0.0) return 0.0;
    if (x >= 1.0) return 1.0;
    auto sample = [](f64 t, f64 a1, f64 a2) noexcept {
        const f64 mt = 1.0 - t;
        return 3.0 * mt * mt * t * a1 + 3.0 * mt * t * t * a2 + t * t * t;
    };
    auto slope = [](f64 t, f64 a1, f64 a2) noexcept {
        const f64 mt = 1.0 - t;
        return 3.0 * mt * mt * a1 + 6.0 * mt * t * (a2 - a1) + 3.0 * t * t * (1.0 - a2);
    };
    f64 lo = 0.0, hi = 1.0, t = x;
    for (int i = 0; i < 32; ++i) {
        const f64 err = sample(t, x1, x2) - x;
        if (err == 0.0) break;
        if (err < 0.0) lo = t; else hi = t;
        const f64 d = slope(t, x1, x2);
        f64 next = (lo + hi) * 0.5;
        if (std::abs(d) > 1e-12) {
            const f64 newton = t - err / d;
            if (newton > lo && newton < hi) next = newton;
        }
        if (std::abs(next - t) < 1e-10) { t = next; break; }
        t = next;
    }
    return t;
}

/// Índice do trecho [i, i+1] que contém x (pontos ordenados, n ≥ 2).
[[nodiscard]] inline u32 free_ease_segment(const FreeEasePoint* p, u32 n, f32 x) noexcept {
    u32 lo = 0, hi = n - 1;
    while (hi - lo > 1) {
        const u32 mid = (lo + hi) / 2;
        if (p[mid].x <= x) lo = mid; else hi = mid;
    }
    return lo;
}

/// O valor da curva livre no progresso t (0..1).
[[nodiscard]] inline f32 free_ease_eval(const FreeEasePoint* p, u32 n, f32 t) noexcept {
    if (!p || n < 2 || !std::isfinite(t)) return t;
    if (t <= p[0].x) return p[0].y;
    if (t >= p[n - 1].x) return p[n - 1].y;
    const u32 i = free_ease_segment(p, n, t);
    const FreeEasePoint& a = p[i];
    const FreeEasePoint& b = p[i + 1];
    const f32 dx = b.x - a.x;
    if (!(dx > 0.0f)) return b.y;
    const f64 c1 = static_cast<f64>(clampf(a.outX / dx, 0.0f, 1.0f));
    const f64 c2 = static_cast<f64>(clampf(1.0f + b.inX / dx, 0.0f, 1.0f));
    const f64 s = free_ease_param(c1, c2, static_cast<f64>((t - a.x) / dx));
    const f64 ms = 1.0 - s;
    const f64 y = ms * ms * ms * a.y + 3.0 * ms * ms * s * (static_cast<f64>(a.y) + a.outY)
                + 3.0 * ms * s * s * (static_cast<f64>(b.y) + b.inY) + s * s * s * b.y;
    return static_cast<f32>(y);
}

[[nodiscard]] inline f32 free_ease_eval(const std::vector<FreeEasePoint>& p, f32 t) noexcept {
    return free_ease_eval(p.data(), static_cast<u32>(p.size()), t);
}

/// A reta 0→1 em dois pontos (alças a ⅓), ponto de partida de uma curva nova.
inline void free_ease_linear(std::vector<FreeEasePoint>& out) {
    out.assign(2, FreeEasePoint{});
    out[0] = FreeEasePoint{0.0f, 0.0f, 0.0f, 0.0f, 1.0f / 3.0f, 1.0f / 3.0f};
    out[1] = FreeEasePoint{1.0f, 1.0f, -1.0f / 3.0f, -1.0f / 3.0f, 0.0f, 0.0f};
}

/// A forma válida: sem NaN, ordenada, pontas em (0,0) e (1,1), x estritamente
/// crescente (com folga mínima), y na faixa, e o x das alças dentro do trecho
/// vizinho (x(s) monotônico). Toda curva que entra no motor passa por aqui.
inline void free_ease_sanitize(std::vector<FreeEasePoint>& p) {
    p.erase(std::remove_if(p.begin(), p.end(), [](const FreeEasePoint& q) {
        return !std::isfinite(q.x) || !std::isfinite(q.y) || !std::isfinite(q.inX) || !std::isfinite(q.inY)
            || !std::isfinite(q.outX) || !std::isfinite(q.outY);
    }), p.end());
    if (p.size() < 2) { free_ease_linear(p); return; }
    std::stable_sort(p.begin(), p.end(), [](const FreeEasePoint& a, const FreeEasePoint& b) { return a.x < b.x; });
    if (p.size() > kFreeEaseMaxPoints) {
        const FreeEasePoint last = p.back();
        p.resize(kFreeEaseMaxPoints - 1);
        p.push_back(last);
    }
    p.front().x = 0.0f; p.front().y = 0.0f;
    p.back().x = 1.0f; p.back().y = 1.0f;
    // Pontos do meio: x dentro de (0, 1) com a folga mínima; quem não cabe sai.
    std::vector<FreeEasePoint> kept;
    kept.reserve(p.size());
    kept.push_back(p.front());
    for (usize i = 1; i + 1 < p.size(); ++i) {
        FreeEasePoint q = p[i];
        if (q.x < kept.back().x + kFreeEaseMinGap || q.x > 1.0f - kFreeEaseMinGap) continue;
        q.y = clampf(q.y, kFreeEaseYMin, kFreeEaseYMax);
        kept.push_back(q);
    }
    kept.push_back(p.back());
    p.swap(kept);
    p.front().inX = 0.0f; p.front().inY = 0.0f;
    p.back().outX = 0.0f; p.back().outY = 0.0f;
    const f32 handleY = (kFreeEaseYMax - kFreeEaseYMin) * 2.0f;
    for (usize i = 0; i + 1 < p.size(); ++i) {
        const f32 dx = p[i + 1].x - p[i].x;
        p[i].outX = clampf(p[i].outX, 0.0f, dx);
        p[i].outY = clampf(p[i].outY, -handleY, handleY);
        p[i + 1].inX = clampf(p[i + 1].inX, -dx, 0.0f);
        p[i + 1].inY = clampf(p[i + 1].inY, -handleY, handleY);
    }
}

/// Põe um ponto EM CIMA da curva no progresso x, sem mudar a forma (divisão de
/// de Casteljau do trecho). Falso = não cabe (perto demais de um ponto, teto).
inline bool free_ease_insert(std::vector<FreeEasePoint>& p, f32 x) {
    if (p.size() < 2 || p.size() >= kFreeEaseMaxPoints || !std::isfinite(x)) return false;
    const u32 n = static_cast<u32>(p.size());
    if (x <= p[0].x + kFreeEaseMinGap || x >= p[n - 1].x - kFreeEaseMinGap) return false;
    const u32 i = free_ease_segment(p.data(), n, x);
    FreeEasePoint& a = p[i];
    FreeEasePoint& b = p[i + 1];
    const f32 dx = b.x - a.x;
    if (!(dx > 0.0f) || x - a.x < kFreeEaseMinGap || b.x - x < kFreeEaseMinGap) return false;
    const f32 ox = clampf(a.outX, 0.0f, dx), ix = clampf(b.inX, -dx, 0.0f);
    const f64 s = free_ease_param(static_cast<f64>(ox / dx), static_cast<f64>(1.0f + ix / dx), static_cast<f64>((x - a.x) / dx));
    struct V { f64 x, y; };
    auto lerp = [](V u, V v, f64 k) { return V{u.x + (v.x - u.x) * k, u.y + (v.y - u.y) * k}; };
    const V p0{a.x, a.y}, p1{a.x + ox, static_cast<f64>(a.y) + a.outY};
    const V p2{b.x + ix, static_cast<f64>(b.y) + b.inY}, p3{b.x, b.y};
    const V q0 = lerp(p0, p1, s), q1 = lerp(p1, p2, s), q2 = lerp(p2, p3, s);
    const V r0 = lerp(q0, q1, s), r1 = lerp(q1, q2, s);
    const V m = lerp(r0, r1, s);
    FreeEasePoint mid;
    mid.x = static_cast<f32>(m.x);
    mid.y = static_cast<f32>(m.y);
    mid.inX = static_cast<f32>(r0.x - m.x); mid.inY = static_cast<f32>(r0.y - m.y);
    mid.outX = static_cast<f32>(r1.x - m.x); mid.outY = static_cast<f32>(r1.y - m.y);
    if (!(mid.x > a.x && mid.x < b.x)) return false;
    a.outX = static_cast<f32>(q0.x - p0.x); a.outY = static_cast<f32>(q0.y - p0.y);
    b.inX = static_cast<f32>(q2.x - p3.x); b.inY = static_cast<f32>(q2.y - p3.y);
    p.insert(p.begin() + static_cast<std::ptrdiff_t>(i) + 1, mid);
    return true;
}

/// Tira o ponto `index` (as pontas ficam). Falso = índice inválido ou ponta.
inline bool free_ease_remove(std::vector<FreeEasePoint>& p, u32 index) {
    if (index == 0 || index + 1 >= p.size()) return false;
    p.erase(p.begin() + static_cast<std::ptrdiff_t>(index));
    return true;
}

// 1.1.5: a QUANTIDADE de ciclos de uma curva livre (a alça do gráfico editável).
// Vale para qualquer desenho, venha de um preset ou da mão da pessoa: um ciclo
// vai de um pico/vale ao segundo seguinte. Aumentar repete o ÚLTIMO ciclo no
// fim; diminuir tira os últimos. O que a pessoa mexeu nos outros fica.
/// Os pontos de virada (pico ou vale), com as duas pontas da curva em volta.
inline std::vector<u32> free_ease_turns(const std::vector<FreeEasePoint>& p) {
    std::vector<u32> z;
    if (p.size() < 2) return z;
    z.push_back(0);
    f32 before = 0.0f;
    u32 at = 0;
    for (u32 i = 1; i < p.size(); ++i) {
        const f32 d = p[i].y - p[i - 1].y;
        if (std::fabs(d) < 1.0e-4f) continue;
        if (before != 0.0f && (d > 0.0f) != (before > 0.0f)) z.push_back(at);
        before = d;
        at = i;
    }
    z.push_back(static_cast<u32>(p.size()) - 1);
    return z;
}

[[nodiscard]] inline u32 free_ease_cycles(const std::vector<FreeEasePoint>& p) {
    const usize n = free_ease_turns(p).size();
    return n < 4 ? 0u : static_cast<u32>((n - 2) / 2);
}

/// A curva com `target` ciclos (aceita fração: o último nasce aos poucos, em
/// duração e em altura). Para no teto de pontos.
inline std::vector<FreeEasePoint> free_ease_with_cycles(const std::vector<FreeEasePoint>& source, f32 target) {
    std::vector<FreeEasePoint> p = source;
    if (p.size() < 2 || !std::isfinite(target)) return p;
    target = clampf(target, 0.0f, 32.0f);
    if (std::fabs(target - std::round(target)) < 0.02f) target = std::round(target);
    const u32 whole = static_cast<u32>(std::ceil(target));
    const f32 part = target - std::floor(target);
    // Começo e fim do último ciclo ficam nos pontos [from, size - 1].
    auto last_cycle = [](const std::vector<FreeEasePoint>& q) {
        const std::vector<u32> z = free_ease_turns(q);
        return z.size() < 4 ? 0u : z[z.size() - 3];
    };
    u32 count = free_ease_cycles(p);
    while (count > whole) {
        const u32 from = last_cycle(p);
        if (from == 0) break;
        p.resize(from + 1);
        p.back().y = 1.0f;
        p.back().outX = p.back().outY = 0.0f;
        --count;
    }
    while (count < whole) {
        const u32 n = static_cast<u32>(p.size());
        const u32 from = last_cycle(p);
        std::vector<FreeEasePoint> cycle;
        if (from == 0) {
            // Sem vaivém: o ciclo é a curva voltando e indo de novo.
            for (u32 i = n; i-- > 0;) cycle.push_back({p[n - 1].x - p[i].x, p[i].y, -p[i].outX, p[i].outY, -p[i].inX, p[i].inY});
            const f32 half = cycle.back().x;
            cycle.back().outX = p[0].outX; cycle.back().outY = p[0].outY;
            for (u32 i = 1; i < n; ++i) { cycle.push_back(p[i]); cycle.back().x += half; }
        } else {
            for (u32 i = from; i < n; ++i) { cycle.push_back(p[i]); cycle.back().x -= p[from].x; }
        }
        if (n + cycle.size() - 1 > kFreeEaseMaxPoints) break;
        // A cópia começa e termina na altura do fim: sem degrau na emenda.
        const FreeEasePoint first = cycle.front(), end = cycle.back(), joint = p.back();
        const f32 tilt = end.x > 0.0f ? (end.y - first.y) / end.x : 0.0f;
        p.back().outX = first.outX;
        p.back().outY = first.outY - tilt * first.outX;
        for (usize i = 1; i < cycle.size(); ++i) {
            FreeEasePoint q = cycle[i];
            q.y += joint.y - first.y - tilt * q.x;
            q.inY -= tilt * q.inX;
            q.outY -= tilt * q.outX;
            q.x += joint.x;
            p.push_back(q);
        }
        ++count;
    }
    if (part > 0.0f && count == whole) {
        const u32 from = last_cycle(p);
        if (from > 0) {
            const FreeEasePoint a = p[from];
            p[from].outX *= part; p[from].outY *= part;
            for (usize i = from + 1; i < p.size(); ++i) {
                FreeEasePoint& q = p[i];
                q.x = a.x + (q.x - a.x) * part;
                q.y = i + 1 == p.size() ? q.y : q.y * part + (1.0f - part);
                q.inX *= part; q.inY *= part; q.outX *= part; q.outY *= part;
            }
        }
    }
    const f32 total = p.back().x;
    if (!(total > 0.0f)) return source;
    for (FreeEasePoint& q : p) { q.x /= total; q.inX /= total; q.outX /= total; }
    free_ease_sanitize(p);
    return p;
}

/// A bézier de um trecho só que mais se parece com a curva livre (a alça de
/// saída do 1º ponto e a de chegada do último): o que o keyframe guarda em
/// bx1..by2 para quem avalia sem a Track (e o app antigo, que lê Linear).
inline void free_ease_bezier_hint(const std::vector<FreeEasePoint>& p, f32& bx1, f32& by1, f32& bx2, f32& by2) noexcept {
    if (p.size() < 2) { bx1 = 1.0f / 3.0f; by1 = 1.0f / 3.0f; bx2 = 2.0f / 3.0f; by2 = 2.0f / 3.0f; return; }
    bx1 = clampf(p.front().outX, 0.0f, 1.0f);
    by1 = clampf(p.front().outY, -2.0f, 3.0f);
    bx2 = clampf(1.0f + p.back().inX, 0.0f, 1.0f);
    by2 = clampf(1.0f + p.back().inY, -2.0f, 3.0f);
}

/// Uma curva do motor (o easing de um keyframe) vira pontos editáveis: a
/// bézier vira os dois pontos com as alças dela (exato); as outras (Elástico,
/// Quique, Repetir...) ganham um ponto em cada pico/vale e nos saltos, com as
/// alças na inclinação da curva, e mais pontos onde o erro passa de 1 % da
/// altura. `f` = a curva (0..1 → valor), como `keyframe_ease`.
template <typename Fn>
void free_ease_fit(Fn&& f, std::vector<FreeEasePoint>& out) {
    constexpr u32 kSamples = 512;
    f32 v[kSamples + 1];
    f32 lo = 0.0f, hi = 1.0f;
    for (u32 i = 0; i <= kSamples; ++i) {
        v[i] = f(static_cast<f32>(i) / kSamples);
        if (!std::isfinite(v[i])) v[i] = static_cast<f32>(i) / kSamples;
        lo = std::min(lo, v[i]); hi = std::max(hi, v[i]);
    }
    const f32 tolerance = 0.01f * (hi - lo);
    // Nós (instantes 0..1): pontas, picos/vales e as duas bordas de cada salto.
    // 1.1.5: cada pico/vale vai para o instante EXATO (busca ternária entre as
    // amostras vizinhas). Com 16 saltos o pouso (um bico) caía entre duas
    // amostras: o ponto ficava fora do bico e a inclinação de um lado misturava
    // os dois lados — a curva livre errava metade da altura ali.
    struct Knot { f32 t; bool exact; };
    std::vector<Knot> knots{{0.0f, false}, {1.0f, false}};
    for (u32 i = 1; i < kSamples; ++i) {
        const f32 d0 = v[i] - v[i - 1], d1 = v[i + 1] - v[i];
        const bool peak = d0 > 0.0f && d1 < 0.0f, valley = d0 < 0.0f && d1 > 0.0f;
        if (peak || valley) {
            const f32 sign = peak ? 1.0f : -1.0f;
            f32 a = static_cast<f32>(i - 1) / kSamples, b = static_cast<f32>(i + 1) / kSamples;
            for (int it = 0; it < 48; ++it) {
                const f32 m1 = a + (b - a) / 3.0f, m2 = b - (b - a) / 3.0f;
                const f32 f1 = sign * f(m1), f2 = sign * f(m2);
                if (!(std::isfinite(f1) && std::isfinite(f2))) break;
                if (f1 < f2) a = m1; else b = m2;
            }
            const f32 t = 0.5f * (a + b);
            // Fica com o instante achado só se ele de fato é o extremo (senão, a amostra).
            const f32 ft = f(t);
            const bool better = std::isfinite(ft) && sign * ft >= sign * v[i];
            knots.push_back({better ? t : static_cast<f32>(i) / kSamples, better});
        }
        if (std::fabs(d1) > 0.15f * (hi - lo)) {
            knots.push_back({static_cast<f32>(i) / kSamples, false});
            knots.push_back({static_cast<f32>(i + 1) / kSamples, false});
        }
    }
    auto build = [&](std::vector<Knot>& k) {
        std::sort(k.begin(), k.end(), [](const Knot& a, const Knot& b) { return a.t < b.t; });
        // Nós quase iguais viram um (fica o exato).
        std::vector<Knot> merged;
        for (const Knot& n : k) {
            if (!merged.empty() && n.t - merged.back().t < 0.25f / kSamples) {
                if (n.exact && !merged.back().exact && merged.size() > 1) merged.back() = n;
                continue;
            }
            merged.push_back(n);
        }
        merged.back().t = 1.0f;
        k.swap(merged);
        out.clear();
        for (usize j = 0; j < k.size(); ++j) {
            const f32 t = k[j].t;
            // Inclinação de cada lado (um bico, como o pouso do Quique, fica bico).
            // No nó exato o passo é curto: os dois lados não se misturam.
            const f32 h = k[j].exact ? 1.0e-4f : 0.5f / kSamples;
            const f32 ft = f(t);
            FreeEasePoint q;
            q.x = t;
            q.y = std::isfinite(ft) ? ft : t;
            const f32 left = t > 0.0f ? (ft - f(std::max(0.0f, t - h))) / std::min(h, t) : 0.0f;
            const f32 right = t < 1.0f ? (f(std::min(1.0f, t + h)) - ft) / std::min(h, 1.0f - t) : 0.0f;
            if (j > 0) {
                const f32 dx = t - k[j - 1].t;
                q.inX = -dx / 3.0f;
                q.inY = std::isfinite(left) ? -left * dx / 3.0f : 0.0f;
            }
            if (j + 1 < k.size()) {
                const f32 dx = k[j + 1].t - t;
                q.outX = dx / 3.0f;
                q.outY = std::isfinite(right) ? right * dx / 3.0f : 0.0f;
            }
            out.push_back(q);
        }
        free_ease_sanitize(out);
    };
    build(knots);
    while (knots.size() < kFreeEaseConvertMaxPoints) {
        f32 worst = tolerance;
        u32 at = 0;
        for (u32 i = 1; i < kSamples; ++i) {
            const f32 e = std::fabs(free_ease_eval(out, static_cast<f32>(i) / kSamples) - v[i]);
            if (e > worst) { worst = e; at = i; }
        }
        if (at == 0) break;
        const f32 t = static_cast<f32>(at) / kSamples;
        if (std::any_of(knots.begin(), knots.end(), [&](const Knot& n) { return std::fabs(n.t - t) < 0.25f / kSamples; })) break;
        knots.push_back({t, false});
        build(knots);
    }
}

/// O easing nomeado/bézier (os campos de um Keyframe) em pontos livres.
inline void free_ease_from_curve(Interpolation interp, f32 bx1, f32 by1, f32 bx2, f32 by2, u8 power,
                                 std::vector<FreeEasePoint>& out) {
    const bool bezier = interp == Interpolation::Bezier || interp == Interpolation::CustomCurve
                     || interp == Interpolation::FreeCurve;
    const u32 times = bezier && interp != Interpolation::FreeCurve ? std::clamp<u32>(power, 1u, 3u) : 1u;
    if (interp == Interpolation::Linear) { free_ease_linear(out); return; }
    if (bezier && times == 1) {
        out.assign(2, FreeEasePoint{});
        out[0] = FreeEasePoint{0.0f, 0.0f, 0.0f, 0.0f, clampf(bx1, 0.0f, 1.0f), by1};
        out[1] = FreeEasePoint{1.0f, 1.0f, clampf(bx2, 0.0f, 1.0f) - 1.0f, by2 - 1.0f, 0.0f, 0.0f};
        free_ease_sanitize(out);
        return;
    }
    if (interp == Interpolation::Hold) {
        // Segurar é um degrau no fim: o mais perto que uma curva contínua chega.
        out.assign(2, FreeEasePoint{});
        out[0] = FreeEasePoint{0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
        out[1] = FreeEasePoint{1.0f, 1.0f, 0.0f, -1.0f, 0.0f, 0.0f};
        free_ease_sanitize(out);
        return;
    }
    free_ease_fit([&](f32 t) {
        if (t <= 0.0f) return 0.0f;
        if (t >= 1.0f) return 1.0f;
        f32 u = apply_easing(interp, t, bx1, by1, bx2, by2);
        for (u32 i = 1; i < times; ++i) u = cubic_bezier(bx1, by1, bx2, by2, u);
        return u;
    }, out);
}

/// Ponte: floats [x, y, inX, inY, outX, outY]… ↔ pontos.
inline void free_ease_from_floats(const f32* v, u32 count, std::vector<FreeEasePoint>& out) {
    out.clear();
    if (!v) return;
    count = std::min(count, kFreeEaseMaxPoints);
    out.reserve(count);
    for (u32 i = 0; i < count; ++i) {
        const f32* q = v + static_cast<usize>(i) * kFreeEaseFloats;
        out.push_back(FreeEasePoint{q[0], q[1], q[2], q[3], q[4], q[5]});
    }
}

inline u32 free_ease_to_floats(const std::vector<FreeEasePoint>& p, f32* out, u32 capacityPoints) noexcept {
    if (!out) return 0;
    const u32 n = std::min(static_cast<u32>(p.size()), capacityPoints);
    for (u32 i = 0; i < n; ++i) {
        f32* q = out + static_cast<usize>(i) * kFreeEaseFloats;
        q[0] = p[i].x; q[1] = p[i].y; q[2] = p[i].inX; q[3] = p[i].inY; q[4] = p[i].outX; q[5] = p[i].outY;
    }
    return n;
}

} // namespace aurea
