package com.aurea.aurea.editor.panels

import kotlin.math.abs
import kotlin.math.max
import kotlin.math.min
import kotlin.math.pow

/** Same monotone Hermite curve as the shared core, within one Repeat cycle. */
internal fun repeatCycleEase(progress: Float, easeIn: Float, easeOut: Float): Float {
    val remaining = 1f - progress
    return progress + progress * remaining * (easeOut * progress - easeIn * remaining)
}

// --- Retorno suave do Repetir (`repeat_return_of`, core/Math.hpp) -------------
// O parâmetro mora na FRAÇÃO de A, abaixo do inteiro das vezes:
// A = (vezes − 1 − 0,4·retorno) / 15. round(A·15) dá as mesmas vezes em
// qualquer leitor; retorno 0 = o dente de serra de sempre (projetos antigos).
internal const val REPEAT_RETURN_PACK = 0.4f
/** Fração do ciclo que a volta ocupa com o retorno em 1 (metade). */
internal const val REPEAT_RETURN_MAX_SHARE = 0.5f

/** O retorno suave (0..1) guardado em [a]; resto < 0,002 (ruído) ou > 0,4 (fora da grade) vale 0. */
internal fun repeatReturnOf(a: Float): Float {
    val v = a.coerceIn(0f, 1f) * 15f
    val gap = roundHalfUp(v) - v
    if (gap < 0.002f || gap > REPEAT_RETURN_PACK + 0.002f) return 0f
    return (gap / REPEAT_RETURN_PACK).coerceIn(0f, 1f)
}

/** O A do Repetir com [count] vezes (1..16) e retorno [ret] 0..1 (`repeat_pack_count`). */
internal fun repeatPackCount(count: Int, ret: Float): Float {
    val n = count.coerceIn(1, 16)
    val r = if (n > 1) ret.coerceIn(0f, 1f) else 0f
    return ((n - 1).toFloat() - REPEAT_RETURN_PACK * r) / 15f
}

/** O caso Repetir de `ease_cycle_curve` (core/Math.hpp), a mesma conta em f32. */
internal fun repeatCurve(t: Float, a: Float, b: Float, c: Float): Float {
    if (t <= 0f) return 0f
    if (t >= 1f) return 1f
    val n = 1f + roundHalfUp(a.coerceIn(0f, 1f) * 15f).coerceIn(0, 15)
    val easeIn = b.coerceIn(0f, 1f)
    val easeOut = c.coerceIn(0f, 1f)
    val ret = if (n > 1f) repeatReturnOf(a) else 0f
    if (ret <= 0f) {
        val p = t * n
        val u = p - kotlin.math.floor(p)
        if (easeIn == 0f && easeOut == 0f) return u
        return repeatCycleEase(u, easeIn, easeOut)
    }
    // Cada ciclo = subida (1−ρ) + volta (ρ); o último só sobe (termina em 1).
    val rho = REPEAT_RETURN_MAX_SHARE * ret
    val rise = 1f - rho
    val p = t * (n - rho)
    val k = kotlin.math.floor(p)
    if (k >= n - 1f) return repeatCycleEase(((p - (n - 1f)) / rise).coerceIn(0f, 1f), easeIn, easeOut)
    val f = p - k
    if (f < rise) return repeatCycleEase(f / rise, easeIn, easeOut)
    // A volta de 1 a 0 (Hermite com as velocidades da subida nas pontas): sem degrau.
    val s = ((f - rise) / rho).coerceIn(0f, 1f)
    val m0 = (1f - easeOut) * rho / rise
    val m1 = (1f - easeIn) * rho / rise
    val s2 = s * s
    val s3 = s2 * s
    return (2f * s3 - 3f * s2 + 1f) + (s3 - 2f * s2 + s) * m0 + (s3 - s2) * m1
}

// --- 1.1.5: Quique em loop / Quique decrescente (`bounce_loop_ease`, core/Math.hpp) ---
// Todos os saltos têm a MESMA duração e ocupam o trecho inteiro: a queda inicial
// (meio arco, 0 → 1) e N arcos balísticos que tocam 1. A = saltos (1 + round(A·15)),
// B = altura (0..1), C = decaimento (só no decrescente: cada salto tem 1 − 0,9·C
// da altura do anterior).
internal const val BOUNCE_LOOP_MAX = 16
internal const val BOUNCE_LOOP_DEFAULT = 6
internal const val BOUNCE_DECAY_DEFAULT = 0.35f

/** Saltos (1..16) guardados em [a] (`bounce_loop_count`). */
internal fun bounceLoopCountOf(a: Float): Int = 1 + roundHalfUp(a.coerceIn(0f, 1f) * 15f).coerceIn(0, 15)

/** O A de [count] saltos (`bounce_loop_pack_count`). */
internal fun bounceLoopPack(count: Int): Float = (count.coerceIn(1, BOUNCE_LOOP_MAX) - 1) / 15f

/** `ease_count` (core/Math.hpp): quantidade contínua; perto de um inteiro vale o inteiro. */
internal fun easeCount(v: Float, lo: Float, hi: Float): Float {
    if (!(v > lo)) return lo
    if (v >= hi) return hi
    val r = kotlin.math.floor(v + .5f)
    return if (abs(v - r) < .002f) r else v
}

/** A mesma conta do motor em f32 (desenho sem a biblioteca nativa, testes JVM). */
internal fun bounceLoopCurve(t: Float, a: Float, height: Float, decay: Float): Float {
    if (!(t > 0f)) return 0f
    if (t >= 1f) return 1f
    val n = 1f + easeCount(a * 15f, 0f, 15f)
    val arcs = kotlin.math.ceil(n).toInt()
    val h0 = height.coerceIn(0f, 1f)
    val ratio = 1f - 0.9f * decay.coerceIn(0f, 1f)
    val p = t * (n + 0.5f)
    if (p < 0.5f) return 4f * p * p
    val q = p - 0.5f
    val k = min(q.toInt(), arcs - 1)
    // Com fração, o último arco é mais curto e sobe com o quadrado da duração.
    val span = if (k == arcs - 1) n - (arcs - 1) else 1f
    val u = ((q - k) / span).coerceIn(0f, 1f)
    val h = h0 * span * span * ratio.toDouble().pow(k.toDouble()).toFloat()
    return 1f - 4f * h * u * (1f - u)
}

/** Same safeguarded inverse as the shared core: flat time tangents need
 * parameter convergence, not an absolute x-error early exit. */
internal fun cubicBezier(x1: Float, y1: Float, x2: Float, y2: Float, x: Float): Float {
    if (x <= 0f) return 0f
    if (x >= 1f) return 1f
    fun sample(t: Double, a: Float, b: Float): Double {
        val m = 1.0 - t
        return 3.0 * m * m * t * a + 3.0 * m * t * t * b + t * t * t
    }
    var low = 0.0
    var high = 1.0
    var t = x.toDouble()
    repeat(28) {
        val error = sample(t, x1, x2) - x
        if (error == 0.0) return sample(t, y1, y2).toFloat()
        if (error < 0.0) low = t else high = t
        val m = 1.0 - t
        val slope = 3.0 * m * m * x1 + 6.0 * m * t * (x2.toDouble() - x1) + 3.0 * t * t * (1.0 - x2)
        var next = (low + high) * 0.5
        if (abs(slope) > 1e-12) {
            val candidate = t - error / slope
            if (candidate > low && candidate < high) next = candidate
        }
        if (abs(next - t) < 1e-9) return sample(next, y1, y2).toFloat()
        t = next
    }
    return sample(t, y1, y2).toFloat()
}

// --- Editor da curva do trecho (como no app antigo) ---------------------------
// A alça vai para ONDE O DEDO ESTÁ (a mais perto do toque, em qualquer ponto do
// gráfico), encaixa em 0 e 1 perto das bordas, pode passar de 0..1 na vertical
// (−2..3, antecipação e overshoot) e a faixa vertical se ajusta à curva.

/** Faixa vertical das alças: além de 0..1 dá antecipação e overshoot. */
internal const val EASE_Y_MIN = -2f
internal const val EASE_Y_MAX = 3f

/**
 * A alça que o toque pega: a mais perto das duas (0 saída, 1 chegada), sempre
 * uma. As alças são desenhadas e tocadas EXATAMENTE onde os valores estão —
 * nada as afasta (o afastamento antigo de 30 dp fazia as bolinhas "se
 * repelirem" no arrasto). Uma sobre a outra (empate), decide o lado do toque
 * em relação a elas, na direção primeira marca → segunda ([keys] = k0x, k0y,
 * k1x, k1y): para o lado da segunda marca pega a de chegada; no centro ou
 * para o lado da primeira, a de saída. Cada uma continua pegável.
 */
internal fun grabHandle(x: Float, y: Float, shown: FloatArray, keys: FloatArray? = null): Int {
    val d1 = kotlin.math.hypot(x - shown[0], y - shown[1])
    val d2 = kotlin.math.hypot(x - shown[2], y - shown[3])
    if (keys != null && abs(d1 - d2) < HANDLE_TIE_PX) {
        val cx = (shown[0] + shown[2]) / 2f
        val cy = (shown[1] + shown[3]) / 2f
        val side = (x - cx) * (keys[2] - keys[0]) + (y - cy) * (keys[3] - keys[1])
        return if (side > 0f) 1 else 0
    }
    return if (d1 <= d2) 0 else 1
}

/** Diferença (px) abaixo da qual as duas alças empatam no toque (uma sobre a outra). */
internal const val HANDLE_TIE_PX = 1f

/**
 * Faixa vertical do gráfico: a curva inteira (com a força) e as alças, sempre
 * contendo 0..1, com 8 % de folga em cima e embaixo. [samples] = a curva
 * amostrada pelo motor (o que se desenha); sem ela, 257 pontos da mesma conta
 * — 41 perdiam os picos do elástico de 8 oscilações e a curva saía do gráfico.
 */
internal fun easeRange(ease: Ease, samples: FloatArray? = null): Pair<Float, Float> {
    var lo = 0f
    var hi = 1f
    val n = samples?.size?.takeIf { it >= 2 } ?: CURVE_SAMPLES
    for (i in 0 until n) {
        val v = samples?.get(i) ?: ease.transform(i / (n - 1f))
        if (v.isFinite()) { lo = min(lo, v); hi = max(hi, v) }
    }
    if (ease.hasHandles) {
        val h = ease.handles()
        lo = min(lo, min(h[1], h[3])); hi = max(hi, max(h[1], h[3]))
    }
    val pad = (hi - lo) * 0.08f
    return (lo - pad) to (hi + pad)
}

/** Encosta em 0 ou 1 quando está a menos de [tolerance] (na mesma unidade). */
internal fun snapUnit(v: Float, tolerance: Float): Float = when {
    abs(v) < tolerance -> 0f
    abs(v - 1f) < tolerance -> 1f
    else -> v
}

/**
 * A posição da alça (x 0..1, y −2..3) para o dedo em ([px], [py]) px do gráfico
 * de [width]×[height] com margem lateral [inset], faixa vertical [lo]..[hi] e
 * encaixe de [snapPx] px nas linhas 0 e 1.
 */
internal fun handleAt(px: Float, py: Float, inset: Float, width: Float, height: Float, lo: Float, hi: Float, snapPx: Float): FloatArray {
    val w = max(1f, width - 2 * inset)
    val h = max(1f, height)
    val span = if (hi - lo > 1e-3f) hi - lo else 1e-3f
    val x = snapUnit(((px - inset) / w).coerceIn(0f, 1f), snapPx / w)
    val y = snapUnit((lo + (h - py) / h * span).coerceIn(EASE_Y_MIN, EASE_Y_MAX), snapPx / h * span)
    return floatArrayOf(x, y)
}

/** O texto do trecho: `cubic-bezier(x1, y1, x2, y2)` e a força (×2, ×3) quando há. */
internal fun cubicBezierLabel(e: Ease): String {
    val h = e.handles()
    fun f(v: Float) = String.format(java.util.Locale.ROOT, "%.2f", v)
    val label = "cubic-bezier(${f(h[0])}, ${f(h[1])}, ${f(h[2])}, ${f(h[3])})"
    return if (e.isBezier && e.power > 1) "$label ×${e.power}" else label
}

/** Próxima força ao tocar no texto (×1 → ×2 → ×3 → ×1); vira bézier com as alças que se vê. */
internal fun nextPower(e: Ease): Ease {
    val h = e.handles()
    val next = if (e.isBezier) e.power % 3 + 1 else 2
    return Ease(Interp.BEZIER, h[0], h[1], h[2], h[3], next)
}

/** Pontos da curva do trecho no gráfico (t = i/256): o motor amostra este tanto. */
internal const val CURVE_SAMPLES = 257

/**
 * O valor da curva amostrada [samples] (t = i/(n−1)) em [t]: a reta entre os
 * dois pontos vizinhos — o ponto do cabeçote fica EM CIMA do traço desenhado.
 */
internal fun easeSampleAt(samples: FloatArray, t: Float): Float {
    if (samples.isEmpty()) return t
    if (samples.size == 1 || t <= 0f) return samples[0]
    if (t >= 1f) return samples.last()
    val x = t * (samples.size - 1)
    val i = x.toInt().coerceIn(0, samples.size - 2)
    val f = x - i
    return samples[i] + (samples[i + 1] - samples[i]) * f
}

// --- Tipos rápidos do editor de curva ----------------------------------------
// Os botões ao lado do gráfico: Linear, Suave, Passar do ponto (Overshoot),
// Elástico e Quique. Os três últimos têm parâmetros (sliders sob o gráfico).

internal enum class CurveQuickType { Linear, Ease, Overshoot, Elastic, Bounce }

/** O tipo rápido em que a curva do trecho se encaixa (nulo = Manter/Degraus). */
internal fun quickTypeOf(e: Ease): CurveQuickType? = when (e.interp) {
    Interp.LINEAR -> CurveQuickType.Linear
    Interp.BEZIER, Interp.CUSTOM, Interp.EASE_IN, Interp.EASE_OUT, Interp.EASE_IN_OUT -> CurveQuickType.Ease
    Interp.OVERSHOOT -> CurveQuickType.Overshoot
    Interp.ELASTIC -> CurveQuickType.Elastic
    Interp.BOUNCE -> CurveQuickType.Bounce
    else -> null
}

/** Quique padrão (3 saltos, força 0,5) com os parâmetros gravados. */
internal val DefaultBounce = Ease(Interp.BOUNCE, .375f, .5f, 1f, EASE_PARAM_MARKER)

/**
 * O easing que o botão [type] aplica sobre a curva [current]: o padrão do tipo;
 * tocar no tipo que já está escolhido mantém os parâmetros (nada muda).
 */
internal fun quickTypeEase(type: CurveQuickType, current: Ease): Ease {
    val same = quickTypeOf(current) == type
    return when (type) {
        CurveQuickType.Linear -> Ease(Interp.LINEAR, 0f, 0f, 1f, 1f)
        CurveQuickType.Ease -> if (same) current else Ease(Interp.BEZIER, .42f, 0f, .58f, 1f)
        CurveQuickType.Overshoot -> if (same) current.overshoot() else Ease(Interp.OVERSHOOT, 0f, 0f, 1f, 1f).overshoot()
        CurveQuickType.Elastic -> if (same) current.elastic() else Ease(Interp.ELASTIC, 0f, 0f, 1f, 1f).elastic()
        CurveQuickType.Bounce -> if (same) current else DefaultBounce
    }
}

// =============================================================================
// Omega painel (área 04, P1-11): o editor de curva no layout da referência —
// grupos (Curvas · Saltos e oscilações · Degraus) e as 4 vagas de cada grupo,
// e a alça arrastada de forma RELATIVA (posição de partida + deslocamento).
// =============================================================================

/** Os grupos da coluna da direita (ids `curve.category.<tag>`; iguais no iOS). */
internal enum class CurveCategory(val tag: String) { Curves("curves"), Bounces("bounces"), Loops("loops"), Steps("steps"), Free("free") }

/** 1.1.5: Quique em loop (6 saltos iguais, altura total) e Quique decrescente. */
internal val DefaultBounceLoop = Ease(Interp.BOUNCE_LOOP, bounceLoopPack(BOUNCE_LOOP_DEFAULT), 1f, 0f, EASE_PARAM_MARKER)
internal val DefaultBounceDecay = Ease(Interp.BOUNCE_DECAY, bounceLoopPack(BOUNCE_LOOP_DEFAULT), 1f, BOUNCE_DECAY_DEFAULT, EASE_PARAM_MARKER)

/** Uma vaga da coluna de presets: o nome (recurso) e o easing que ela aplica. */
internal class CurveSlot(val name: Int, val ease: Ease)

/**
 * As 4 vagas de cada grupo. "Oscilar" (Saltos) e "Degraus elásticos" (Degraus)
 * dependem de curvas novas no motor (P2-14): até lá a vaga fica vazia (nula).
 * "Passar do ponto" e "Manter" são extras do AUREA no grupo mais próximo.
 */
internal fun curveSlots(c: CurveCategory): List<CurveSlot?> = when (c) {
    CurveCategory.Curves -> listOf(
        CurveSlot(com.aurea.aurea.R.string.panel_linear, Ease(Interp.LINEAR, 0f, 0f, 1f, 1f)),
        CurveSlot(com.aurea.aurea.R.string.pn_ease_in, Ease(Interp.BEZIER, 0.42f, 0f, 1f, 1f)),
        CurveSlot(com.aurea.aurea.R.string.pn_ease_out, Ease(Interp.BEZIER, 0f, 0f, 0.58f, 1f)),
        CurveSlot(com.aurea.aurea.R.string.pn_ease_in_out, Ease(Interp.BEZIER, 0.42f, 0f, 0.58f, 1f)),
    )
    CurveCategory.Bounces -> listOf(
        CurveSlot(com.aurea.aurea.R.string.pn_textpreset_bounce, DefaultBounce),
        CurveSlot(com.aurea.aurea.R.string.pn_textpreset_elastic, Ease(Interp.ELASTIC, 0f, 0f, 1f, 1f).elastic()),
        CurveSlot(com.aurea.aurea.R.string.curve_type_overshoot, Ease(Interp.OVERSHOOT, 0f, 0f, 1f, 1f).overshoot()),
        // 0.4.6: "Oscilar" = a Onda (o linear com uma senoide por cima).
        CurveSlot(com.aurea.aurea.R.string.curve_type_wave, Ease(Interp.WAVE, 0f, 0f, 0f, 0f).wave()),
        CurveSlot(com.aurea.aurea.R.string.curve_type_cyclic, Ease(Interp.CYCLIC, 0f, 0f, 0f, 0f).cyclic()),
    )
    // 1.1.5: quiques que duram o trecho inteiro (um par de keyframes, N saltos).
    // As duas vagas de baixo ficam vazias (mesma altura das vagas dos outros grupos).
    CurveCategory.Loops -> listOf(
        CurveSlot(com.aurea.aurea.R.string.curve_type_bounce_loop, DefaultBounceLoop),
        CurveSlot(com.aurea.aurea.R.string.curve_type_bounce_decay, DefaultBounceDecay),
        null,
        null,
    )
    CurveCategory.Steps -> listOf(
        CurveSlot(com.aurea.aurea.R.string.pn_curve_steps4, Ease(Interp.STEPS, 0f, 0f, 1f, 1f)),
        CurveSlot(com.aurea.aurea.R.string.pn_ease_hold, Ease(Interp.HOLD, 0f, 0f, 1f, 1f)),
        // 0.4.6: repetição e aleatório.
        CurveSlot(com.aurea.aurea.R.string.curve_type_repeat, Ease(Interp.REPEAT, 0f, 0f, 0f, 0f).repeat(REPEAT_DEFAULT)),
        CurveSlot(com.aurea.aurea.R.string.curve_type_pingpong, Ease(Interp.PING_PONG, 0f, 0f, 0f, 0f).pingPong(PING_PONG_DEFAULT)),
        CurveSlot(com.aurea.aurea.R.string.curve_type_random, Ease(Interp.RANDOM, 0f, 0f, 0f, 0f).random()),
    )
    // Curva LIVRE: cada vaga é o ponto de partida; o motor a converte em
    // pontos editáveis (`free_ease_from_curve`) e o gráfico passa a ser livre.
    CurveCategory.Free -> listOf(
        CurveSlot(com.aurea.aurea.R.string.panel_linear, Ease(Interp.LINEAR, 0f, 0f, 1f, 1f)),
        CurveSlot(com.aurea.aurea.R.string.pn_ease_in_out, Ease(Interp.BEZIER, 0.42f, 0f, 0.58f, 1f)),
        CurveSlot(com.aurea.aurea.R.string.pn_textpreset_elastic, Ease(Interp.ELASTIC, 0f, 0f, 1f, 1f).elastic()),
        CurveSlot(com.aurea.aurea.R.string.pn_textpreset_bounce, DefaultBounce),
    )
}

/** O grupo que contém a curva do trecho (o grupo ativo da coluna). */
internal fun curveCategoryOf(e: Ease): CurveCategory = when (e.interp) {
    Interp.BOUNCE, Interp.ELASTIC, Interp.OVERSHOOT, Interp.WAVE, Interp.CYCLIC -> CurveCategory.Bounces
    Interp.BOUNCE_LOOP, Interp.BOUNCE_DECAY -> CurveCategory.Loops
    Interp.STEPS, Interp.HOLD, Interp.REPEAT, Interp.PING_PONG, Interp.RANDOM -> CurveCategory.Steps
    Interp.FREE -> CurveCategory.Free
    else -> CurveCategory.Curves
}

/**
 * A vaga acesa: só em curvas que não são bézier (como na referência) — a reta,
 * os saltos e os degraus acendem pelo tipo; a bézier livre não acende nenhuma.
 */
internal fun curveSlotActive(current: Ease, slot: Ease): Boolean =
    !current.isBezier && current.interp != Interp.FREE && slot.interp == current.interp

/**
 * Tocar no grupo aplica a 1ª vaga dele; tocar no grupo que já está ativo não
 * muda a curva (os parâmetros ficam).
 */
internal fun curveCategoryEase(c: CurveCategory, current: Ease): Ease? {
    // A Livre não troca por uma vaga: o painel converte a curva atual em pontos.
    if (curveCategoryOf(current) == c || c == CurveCategory.Free) return null
    return curveSlots(c).first()?.ease
}

/**
 * A alça arrastada de forma RELATIVA (referência): a posição de partida
 * ([x0], [y0]) mais o deslocamento do dedo ([dx], [dy] px) no gráfico de
 * [width]×[height] px com a faixa vertical [lo]..[hi]. x fica em 0..1; y em
 * −2..3 com [overshoot] ligado, ou em 0..1 sem ele; encaixa em 0 e 1 a menos
 * de [snapPx].
 */
internal fun dragHandle(
    x0: Float, y0: Float, dx: Float, dy: Float, width: Float, height: Float,
    lo: Float, hi: Float, snapPx: Float, overshoot: Boolean,
): FloatArray {
    val w = max(1f, width)
    val h = max(1f, height)
    val span = if (hi - lo > 1e-3f) hi - lo else 1e-3f
    val x = snapUnit((x0 + dx / w).coerceIn(0f, 1f), snapPx / w)
    val raw = y0 - dy / h * span
    val y = snapUnit(if (overshoot) raw.coerceIn(EASE_Y_MIN, EASE_Y_MAX) else raw.coerceIn(0f, 1f), snapPx / h * span)
    return floatArrayOf(x, y)
}

// =============================================================================
// Curva LIVRE (`Interpolation::FreeCurve`, animation/FreeEase.hpp): pontos
// [x, y, inX, inY, outX, outY] (alças relativas ao ponto). As pontas ficam em
// (0,0) e (1,1); as do meio vão a qualquer y em −4..5. A conta e a amostragem
// são do motor; aqui só as regras do arrasto (as mesmas do `free_ease_sanitize`).
// =============================================================================

internal const val FREE_EASE_FLOATS = 6
internal const val FREE_EASE_Y_MIN = -4f
internal const val FREE_EASE_Y_MAX = 5f
internal const val FREE_EASE_MIN_GAP = 0.001f
private const val FREE_EASE_HANDLE_Y = (FREE_EASE_Y_MAX - FREE_EASE_Y_MIN) * 2f

internal fun freePointCount(p: FloatArray): Int = p.size / FREE_EASE_FLOATS

/** As alças cabem no trecho vizinho (x) e na faixa (y), como o motor as guarda. */
internal fun freeEaseClampHandles(p: FloatArray): FloatArray {
    val n = freePointCount(p)
    if (n < 2) return p
    val q = p.copyOf()
    q[2] = 0f; q[3] = 0f
    q[(n - 1) * 6 + 4] = 0f; q[(n - 1) * 6 + 5] = 0f
    for (i in 0 until n - 1) {
        val dx = max(0f, q[(i + 1) * 6] - q[i * 6])
        q[i * 6 + 4] = q[i * 6 + 4].coerceIn(0f, dx)
        q[i * 6 + 5] = q[i * 6 + 5].coerceIn(-FREE_EASE_HANDLE_Y, FREE_EASE_HANDLE_Y)
        q[(i + 1) * 6 + 2] = q[(i + 1) * 6 + 2].coerceIn(-dx, 0f)
        q[(i + 1) * 6 + 3] = q[(i + 1) * 6 + 3].coerceIn(-FREE_EASE_HANDLE_Y, FREE_EASE_HANDLE_Y)
    }
    return q
}

/**
 * Arrasta o ponto [index] para ([x], [y]): só os do meio andam; x fica entre os
 * vizinhos (com a folga mínima), y em −4..5; as alças vão junto.
 */
internal fun freeEaseMovePoint(p: FloatArray, index: Int, x: Float, y: Float): FloatArray {
    val n = freePointCount(p)
    if (index <= 0 || index >= n - 1) return p
    val lo = p[(index - 1) * 6] + FREE_EASE_MIN_GAP
    val hi = p[(index + 1) * 6] - FREE_EASE_MIN_GAP
    if (hi <= lo) return p
    val q = p.copyOf()
    q[index * 6] = x.coerceIn(lo, hi)
    q[index * 6 + 1] = y.coerceIn(FREE_EASE_Y_MIN, FREE_EASE_Y_MAX)
    return freeEaseClampHandles(q)
}

/**
 * Arrasta a alça [side] (0 = chegada, 1 = saída) do ponto [index] para o
 * deslocamento ([hx], [hy]) relativo ao ponto. Num ponto do meio a alça oposta
 * segue alinhada (mesma direção, o comprimento dela): a curva continua lisa.
 */
internal fun freeEaseMoveHandle(p: FloatArray, index: Int, side: Int, hx: Float, hy: Float, smooth: Boolean = true): FloatArray {
    val n = freePointCount(p)
    if (index < 0 || index >= n) return p
    if ((side == 0 && index == 0) || (side == 1 && index == n - 1)) return p
    val q = p.copyOf()
    val o = index * 6
    val ix = if (side == 0) o + 2 else o + 4
    val iy = ix + 1
    q[ix] = if (side == 0) min(0f, hx) else max(0f, hx)
    q[iy] = hy
    if (smooth && index > 0 && index < n - 1) {
        val jx = if (side == 0) o + 4 else o + 2
        val jy = jx + 1
        val len = kotlin.math.hypot(q[jx], q[jy])
        val dir = kotlin.math.hypot(q[ix], q[iy])
        if (len > 1e-5f && dir > 1e-5f) {
            q[jx] = -q[ix] / dir * len
            q[jy] = -q[iy] / dir * len
        }
    }
    return freeEaseClampHandles(q)
}

/** Faixa vertical do gráfico livre: curva amostrada, pontos e alças, com 0..1 e 8 % de folga. */
internal fun freeEaseRange(points: FloatArray, samples: FloatArray?): Pair<Float, Float> {
    var lo = 0f
    var hi = 1f
    samples?.forEach { if (it.isFinite()) { lo = min(lo, it); hi = max(hi, it) } }
    for (i in 0 until freePointCount(points)) {
        val y = points[i * 6 + 1]
        for (v in floatArrayOf(y, y + points[i * 6 + 3], y + points[i * 6 + 5])) if (v.isFinite()) { lo = min(lo, v); hi = max(hi, v) }
    }
    val pad = (hi - lo) * 0.08f
    return (lo - pad) to (hi + pad)
}

/**
 * 1.1.5 (dono: "a gente move e ele só pula"): a 1ª puxada numa curva com
 * parâmetros (Quique, Elástico, Repetir...) converte a curva em pontos livres
 * com a MESMA forma e pega o ponto do meio mais perto do dedo — a até [hit] px
 * de ([px], [py]); −1 = nenhum perto (o painel põe um ponto em cima da curva
 * ali). [plotX]/[plotY] levam o x/y do ponto ao gráfico (px).
 */
internal fun nearestInnerFreePoint(p: FloatArray, px: Float, py: Float, hit: Float, plotX: (Float) -> Float, plotY: (Float) -> Float): Int {
    val n = freePointCount(p)
    var best = hit
    var at = -1
    for (i in 1 until n - 1) {
        val d = kotlin.math.hypot(plotX(p[i * 6]) - px, plotY(p[i * 6 + 1]) - py)
        if (d < best) { best = d; at = i }
    }
    return at
}

/** O ponto do meio mais perto em x de [x] (−1 = a curva só tem as pontas). */
internal fun nearestInnerFreePointByX(p: FloatArray, x: Float): Int {
    val n = freePointCount(p)
    var best = Float.MAX_VALUE
    var at = -1
    for (i in 1 until n - 1) {
        val d = abs(p[i * 6] - x)
        if (d < best) { best = d; at = i }
    }
    return at
}

/**
 * O ponto [index] da curva livre [p0] arrastado pelo dedo ([dx], [dy] px) num
 * gráfico de [width]×[height] px com a faixa [lo]..[hi]: x e y seguem o dedo
 * sem encaixe (fica onde a pessoa soltar), dentro dos vizinhos e de −4..5.
 */
internal fun freeEaseDragPoint(p0: FloatArray, index: Int, dx: Float, dy: Float, width: Float, height: Float, lo: Float, hi: Float): FloatArray {
    val w = max(1f, width)
    val h = max(1f, height)
    val span = if (hi - lo > 1e-3f) hi - lo else 1e-3f
    return freeEaseMovePoint(p0, index, p0[index * 6] + dx / w, p0[index * 6 + 1] - dy / h * span)
}

// -----------------------------------------------------------------------------
// 1.1.5: a CÍCLICA com quatro alças (`cyclic_shape_ease`, core/Math.hpp)
// -----------------------------------------------------------------------------

internal const val CYCLIC_PACK_SCALE = 1002001f
internal const val CYCLIC_PEAK_MIN = .02f
internal const val CYCLIC_PEAK_MAX = .98f
internal const val CYCLIC_PERIOD_MIN = 1f / 8.5f

/** Índices das alças: pico (horizontal), duração do ciclo (horizontal), decaimento (vertical), ponta (horizontal). */
internal const val CYCLIC_PEAK = 0
internal const val CYCLIC_LENGTH = 1
internal const val CYCLIC_DECAY = 2
internal const val CYCLIC_SHARP = 3
/** Altura da fileira da alça da ponta, acima da curva. */
internal const val CYCLIC_SHARP_Y = 1.24f

/** Decaimento e ponta (passos de 0,001) num campo só do keyframe. */
internal fun cyclicPack(decay: Float, sharp: Float): Float =
    (roundHalfUp(decay.coerceIn(0f, 1f) * 1000f) * 1001 + roundHalfUp(sharp.coerceIn(0f, 1f) * 1000f)) / CYCLIC_PACK_SCALE

internal fun cyclicUnpack(packed: Float): Int = kotlin.math.round(packed.coerceIn(0f, 1f) * CYCLIC_PACK_SCALE).toInt().coerceIn(0, 1002000)

internal fun cyclicShapeCurve(t: Float, a: Float, peak: Float, packed: Float): Float {
    val top = peak.coerceIn(CYCLIC_PEAK_MIN, CYCLIC_PEAK_MAX)
    val bits = cyclicUnpack(packed)
    val p = t * (a.coerceIn(0f, 1f) * 8f + .5f)
    val f = p - kotlin.math.floor(p)
    val u = if (f < top) f / top else 1f - (f - top) / (1f - top)
    val wave = .5f - .5f * kotlin.math.cos(Math.PI.toFloat() * u)
    val base = bits / 1001 / 1000f * t
    return base + (1f - base) * (wave + (u - wave) * (bits % 1001 / 1000f))
}

/** As quatro alças em (x, y) do gráfico. */
internal fun cyclicKnobs(e: Ease): FloatArray = floatArrayOf(
    min(1f, e.cyclicPeak * e.cyclicPeriod), 1f,
    min(1f, e.cyclicPeriod), 0f,
    1f, e.cyclicDecay,
    PARAM_MIN + e.cyclicSharp * PARAM_SPAN, CYCLIC_SHARP_Y,
)

/**
 * A alça no dedo: a mais perto. Entre as que quase empatam, a direção do arrasto
 * decide (na vertical, o decaimento; na horizontal, as outras).
 */
internal fun pickCyclicKnob(distance: FloatArray, vertical: Boolean?, tie: Float): Int {
    val best = distance.min()
    val near = distance.indices.filter { distance[it] <= best + tie }
    val fits = if (vertical == null) near else near.filter { (it == CYCLIC_DECAY) == vertical }
    return fits.ifEmpty { near }.minBy { distance[it] }
}

/** Quantos ciclos inteiros antes do último pico, quando a curva pousa exata no fim; −1 = não pousa. */
internal fun cyclicLanding(e: Ease): Int {
    val n = 1f / e.cyclicPeriod - e.cyclicPeak
    val whole = roundHalfUp(n)
    return if (whole in 1..8 && abs(n - whole) < .004f) whole else -1
}

/** Pico novo; a curva que pousa no fim continua pousando. */
internal fun Ease.cyclicWithPeak(peak: Float): Ease {
    val n = cyclicLanding(this)
    if (n < 0) return cyclicShape(peak = peak)
    // Com 8 ciclos só cabe pico até o meio (a duração mínima é 1/8,5).
    val p = peak.coerceIn(CYCLIC_PEAK_MIN, if (n == 8) .5f else CYCLIC_PEAK_MAX)
    return cyclicShape(period = 1f / (n + p), peak = p)
}

/**
 * Arrasto RELATIVO de uma alça: [dx] e [dy] em unidades do gráfico desde o começo.
 * A duração do ciclo desliza livre e só encosta de leve onde a curva pousa exata
 * no fim ([snap], nunca mais que 15 % do vão até o próximo pouso).
 */
internal fun dragCyclic(e: Ease, knob: Int, dx: Float, dy: Float, snap: Float): Ease = when (knob) {
    CYCLIC_PEAK -> {
        val x = e.cyclicPeak * e.cyclicPeriod + dx
        val n = cyclicLanding(e)
        e.cyclicWithPeak(if (n < 0) x / e.cyclicPeriod else n * x / max(.001f, 1f - x))
    }
    CYCLIC_LENGTH -> {
        val start = e.cyclicPeriod
        var period = (if (start > 1f) start * (1f + dx) else start + dx).coerceIn(CYCLIC_PERIOD_MIN, max(1f, start))
        val n = roundHalfUp(1f / period - e.cyclicPeak)
        if (n in 1..7) {
            val land = 1f / (n + e.cyclicPeak)
            val gap = land - 1f / (n + 1 + e.cyclicPeak)
            if (abs(period - land) < min(snap, gap * .15f)) period = land
        }
        e.cyclicShape(period = period)
    }
    CYCLIC_DECAY -> e.cyclicShape(decay = e.cyclicDecay + dy)
    else -> e.cyclicShape(sharp = e.cyclicSharp + dx / PARAM_SPAN)
}
