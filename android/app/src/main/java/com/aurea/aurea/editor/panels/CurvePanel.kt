package com.aurea.aurea.editor.panels

import com.aurea.aurea.engine.ParamType
import com.aurea.aurea.editor.AppBackdropSurface
import com.aurea.aurea.editor.appBackdrop
import com.aurea.aurea.ui.i18n.KeepLtr
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.Immutable
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.snapshotFlow
import androidx.compose.runtime.LaunchedEffect
import kotlinx.coroutines.flow.drop
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.annotation.StringRes
import androidx.compose.ui.res.stringResource
import com.aurea.aurea.R
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.PathEffect
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.StrokeJoin
import androidx.compose.ui.graphics.drawscope.DrawScope
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.progressBarRangeInfo
import androidx.compose.ui.semantics.setProgress
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.stateDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.aurea.aurea.editor.PlayButton
import com.aurea.aurea.engine.KeyframeRow
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.ds.AureaActionSheet
import com.aurea.aurea.ui.ds.AureaModalSheet
import com.aurea.aurea.ui.ds.AureaNamePrompt
import com.aurea.aurea.ui.ds.SheetAction
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.CupertinoGlyph
import com.aurea.aurea.ui.theme.CupertinoIcon
import com.aurea.aurea.ui.theme.tocavel
// Omega painel: (área 04, P1-11) o editor de curva no layout da referência.
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.ui.semantics.disabled
import com.aurea.aurea.ui.ds.FxRow
import com.aurea.aurea.ui.ds.AnchoredMenu
import com.aurea.aurea.ui.ds.MenuEntry
import kotlin.math.abs
import kotlin.math.max
import kotlin.math.min

/** `aurea::Interpolation` (engine/include/aurea/core/Types.hpp). */
internal object Interp {
    const val HOLD = 0
    const val LINEAR = 1
    const val BEZIER = 2
    const val EASE_IN = 3
    const val EASE_OUT = 4
    const val EASE_IN_OUT = 5
    const val CUSTOM = 6
    const val BOUNCE = 7
    const val ELASTIC = 8
    const val STEPS = 9
    /** "back": passa do valor final e volta (`Interpolation::Overshoot`). */
    const val OVERSHOOT = 10
    // 0.4.6: repetição e aleatórias (`ease_cycle_curve`, core/Math.hpp).
    const val REPEAT = 11
    const val PING_PONG = 12
    const val WAVE = 13
    const val RANDOM = 14
    const val CYCLIC = 15
    /** Curva LIVRE (`Interpolation::FreeCurve`): os pontos moram no motor (animation/FreeEase.hpp). */
    const val FREE = 16
    /** 1.1.5: quique que dura o trecho inteiro (`Interpolation::BounceLoop`/`BounceDecay`, `bounce_loop_ease`). */
    const val BOUNCE_LOOP = 17
    const val BOUNCE_DECAY = 18
}

/** `ease_hash01` (core/Math.hpp): a mesma conta em u32. */
internal fun easeHash01(i: Int, seed: Int): Float {
    var h = (i * 0x9E3779B1.toInt()) xor (seed + 0x7F4A7C15)
    h = h xor (h ushr 16); h *= 0x85EBCA6B.toInt(); h = h xor (h ushr 13); h *= 0xC2B2AE35.toInt(); h = h xor (h ushr 16)
    return (h ushr 8).toFloat() * (1f / 16777216f)
}

/** `ease_cycle_curve` (core/Math.hpp): Degraus, Repetir, Vai e volta, Onda, Aleatório. */
internal fun cycleCurve(interp: Int, t: Float, a: Float, b: Float, c: Float): Float {
    if (t <= 0f) return 0f
    if (t >= 1f) return 1f
    return when (interp) {
        Interp.STEPS -> { val n = (2 + roundHalfUp(a * 30f).coerceIn(0, 30)).toFloat(); kotlin.math.floor(t * n) / n }
        // Com o retorno suave (fração de A) a volta entre os ciclos é um S, sem queda vertical.
        Interp.REPEAT -> repeatCurve(t, a, b, c)
        Interp.PING_PONG -> {
            val h = 2 * roundHalfUp(a * 8f).coerceIn(0, 8) + 1
            val p = t * h; val k = kotlin.math.floor(p).toInt(); val f = p - k
            if (k % 2 == 0) f else 1f - f
        }
        Interp.WAVE -> {
            val n = 1f + easeCount(a * 15f, 0f, 15f)
            val turn = 2f * Math.PI.toFloat() * n
            val rest = if (n == kotlin.math.floor(n)) 0f else t * kotlin.math.sin(turn)
            t + .5f * b.coerceIn(0f, 1f) * (kotlin.math.sin(turn * t) - rest)
        }
        Interp.CYCLIC -> if (b > 0f) cyclicShapeCurve(t, a, b, c) else {
            val cycles = roundHalfUp(a * 8f).coerceIn(0, 8)
            .5f - .5f * kotlin.math.cos(Math.PI.toFloat() * (2 * cycles + 1) * t)
        }
        Interp.RANDOM -> {
            val n = 2 + roundHalfUp(a * 30f).coerceIn(0, 30)
            val seed = (c.coerceIn(0f, 1f) * 65535f).toInt()
            val p = t * n; val k = minOf(kotlin.math.floor(p).toInt(), n - 1)
            fun level(i: Int) = if (i <= 0) 0f else if (i >= n) 1f else easeHash01(i, seed)
            val l0 = level(k); val l1 = level(k + 1); val f = p - k
            val smooth = b.coerceIn(0f, 1f)
            if (smooth <= 0f) l0 else {
                val g = ((f - (1f - smooth)) / smooth).coerceIn(0f, 1f)
                l0 + (l1 - l0) * (g * g * (3f - 2f * g))
            }
        }
        else -> t
    }
}
internal const val STEPS_DEFAULT = 4
internal const val REPEAT_DEFAULT = 3
internal const val PING_PONG_DEFAULT = 3
internal const val WAVE_DEFAULT_CYCLES = 3
internal const val WAVE_DEFAULT_AMPLITUDE = .3f
internal const val RANDOM_DEFAULT_STEPS = 8

/**
 * Curvas com parâmetros (`kEaseParamMarker`, core/Math.hpp): com y2 = −10 o
 * Quique, o Elástico e o Overshoot leem os parâmetros em x1 (A), y1 (B) e x2
 * (sentido: < 0,5 = invertida). Sem o marcador, os padrões de sempre.
 */
internal const val EASE_PARAM_MARKER = -10f
/** Overshoot padrão: s = 1,70158 (≈ 10 % além do fim) em 0..1 → s 0..5. */
internal const val OVERSHOOT_DEFAULT_AMOUNT = 1.70158f / 5f
internal const val ELASTIC_DEFAULT_CYCLES = 3
internal const val ELASTIC_DEFAULT_DAMPING = .25f

/** `overshoot_ease` (core/Math.hpp), mesma conta em f32. */
internal fun overshootCurve(t: Float, amount: Float, reverse: Boolean): Float {
    if (t <= 0f) return 0f
    if (t >= 1f) return 1f
    val s = amount.coerceIn(0f, 1f) * 5f
    val u = (if (reverse) 1f - t else t) - 1f
    val v = 1f + (s + 1f) * u * u * u + s * u * u
    return if (reverse) 1f - v else v
}

/**
 * O `std::round` do motor (meio para longe do zero; nos valores ≥ 0 daqui é
 * floor(x+½)). O `kotlin.math.round` arredonda o meio para o PAR: x1 = 0,3125
 * dava 2 ciclos aqui e 3 no motor.
 */
internal fun roundHalfUp(x: Float): Int = kotlin.math.floor(x + 0.5f).toInt()

/** `elastic_ease` (core/Math.hpp): ciclos 1..8 com fração, amortecimento k = 2 + 16·B. */
internal fun elasticCurve(t: Float, cycles01: Float, damping01: Float, reverse: Boolean): Float {
    if (t <= 0f) return 0f
    if (t >= 1f) return 1f
    val n = easeCount(cycles01 * 8f, 1f, 8f)
    val end = if (n == kotlin.math.floor(n)) 1f else kotlin.math.cos(2f * Math.PI.toFloat() * n)
    val k = 2f + 16f * damping01.coerceIn(0f, 1f)
    val time = if (reverse) 1f - t else t
    val v = (1f - kotlin.math.exp(-k * time) * kotlin.math.cos(2f * Math.PI.toFloat() * n * time)) / (1f - kotlin.math.exp(-k) * end)
    return if (reverse) 1f - v else v
}

/**
 * Um easing como o motor o avalia (`apply_easing`): nomeado ou bézier com dois
 * pontos de controle. Para mostrar alças, os nomeados viram a bézier equivalente
 * (EaseIn t² = bézier (⅓,0)(⅔,⅓) exata).
 */
@Immutable
internal data class Ease(val interp: Int, val x1: Float, val y1: Float, val x2: Float, val y2: Float, val power: Int = 1) {
    val isBezier get() = interp == Interp.BEZIER || interp == Interp.CUSTOM

    /** Tem alças arrastáveis (bézier ou reta, que vira bézier ao ser puxada). */
    val hasHandles get() = isBezier || interp == Interp.LINEAR || interp == Interp.EASE_IN || interp == Interp.EASE_OUT || interp == Interp.EASE_IN_OUT
    val supportsInversion get() = interp in Interp.LINEAR..Interp.CUSTOM || interp == Interp.BOUNCE ||
        interp == Interp.OVERSHOOT || (interp == Interp.ELASTIC && y2 == EASE_PARAM_MARKER)
    /** Família com parâmetros (Quique, Elástico, Overshoot e, 0.4.6, as de repetição): x1..y2 são os parâmetros. */
    val isParametric get() = interp == Interp.BOUNCE || interp == Interp.ELASTIC || interp == Interp.OVERSHOOT || isCycle || isBounceLoop
    /** 1.1.5: Quique em loop / decrescente (saltos de mesma duração no trecho inteiro). */
    val isBounceLoop get() = interp == Interp.BOUNCE_LOOP || interp == Interp.BOUNCE_DECAY
    /** Degraus, Repetir, Vai e volta, Onda e Aleatório (`ease_cycle_curve`). */
    val isCycle get() = interp == Interp.STEPS || interp in Interp.REPEAT..Interp.CYCLIC
    private val marked get() = y2 == EASE_PARAM_MARKER

    // 0.4.6: parâmetros das curvas de repetição (a mesma codificação do motor).
    val stepsCount get() = if (interp == Interp.STEPS && marked) 2 + roundHalfUp(x1 * 30).coerceIn(0, 30) else STEPS_DEFAULT
    fun steps(count: Int) = Ease(Interp.STEPS, (count.coerceIn(2, 32) - 2) / 30f, 0f, 0f, EASE_PARAM_MARKER)
    val repeatCount get() = if (interp == Interp.REPEAT && marked) 1 + roundHalfUp(x1 * 15).coerceIn(0, 15) else REPEAT_DEFAULT
    val repeatEaseIn get() = if (interp == Interp.REPEAT && marked) y1.coerceIn(0f, 1f) else 0f
    val repeatEaseOut get() = if (interp == Interp.REPEAT && marked) x2.coerceIn(0f, 1f) else 0f
    /** Retorno suave entre os ciclos (0 = o dente de serra de sempre), guardado na fração de x1. */
    val repeatReturn get() = if (interp == Interp.REPEAT && marked && repeatCount > 1) repeatReturnOf(x1) else 0f
    fun repeat(count: Int = repeatCount, easeIn: Float = repeatEaseIn, easeOut: Float = repeatEaseOut, ret: Float = repeatReturn) =
        Ease(Interp.REPEAT, repeatPackCount(count, ret), easeIn.coerceIn(0f, 1f), easeOut.coerceIn(0f, 1f), EASE_PARAM_MARKER)
    val pingPongTurns get() = if (interp == Interp.PING_PONG && marked) 2 * roundHalfUp(x1 * 8).coerceIn(0, 8) + 1 else PING_PONG_DEFAULT
    fun pingPong(turns: Int) = Ease(Interp.PING_PONG, ((turns.coerceIn(1, 17) - 1) / 2) / 8f, 0f, 0f, EASE_PARAM_MARKER)
    /** 1.1.5: Cíclica com as quatro alças (y1 = pico > 0); sem elas, a senoide de sempre. */
    val cyclicShaped get() = interp == Interp.CYCLIC && marked && y1 > 0f
    val cyclicPeriod get() = 1f / ((if (cyclicShaped) x1.coerceIn(0f, 1f) * 8f else cyclicCount.toFloat()) + .5f)
    val cyclicPeak get() = if (cyclicShaped) y1.coerceIn(CYCLIC_PEAK_MIN, CYCLIC_PEAK_MAX) else .5f
    val cyclicDecay get() = if (cyclicShaped) cyclicUnpack(x2) / 1001 / 1000f else 0f
    val cyclicSharp get() = if (cyclicShaped) cyclicUnpack(x2) % 1001 / 1000f else 0f
    fun cyclicShape(period: Float = cyclicPeriod, peak: Float = cyclicPeak, decay: Float = cyclicDecay, sharp: Float = cyclicSharp) =
        Ease(Interp.CYCLIC, ((1f / period.coerceIn(CYCLIC_PERIOD_MIN, 2f) - .5f) / 8f).coerceIn(0f, 1f),
            peak.coerceIn(CYCLIC_PEAK_MIN, CYCLIC_PEAK_MAX), cyclicPack(decay, sharp), EASE_PARAM_MARKER)
    val cyclicCount: Int get() = when {
        cyclicShaped -> roundHalfUp(x1.coerceIn(0f, 1f) * 8f + .5f - cyclicPeak).coerceIn(1, 7)
        interp == Interp.CYCLIC && marked -> roundHalfUp(x1 * 8f).coerceIn(0, 8)
        else -> 3
    }
    /** Com as alças mexidas, a quantidade muda só a duração do ciclo e a curva pousa no fim. */
    fun cyclic(count: Int = cyclicCount) = if (cyclicShaped) cyclicShape(period = 1f / (count.coerceIn(1, 7) + cyclicPeak))
        else Ease(Interp.CYCLIC, count.coerceIn(0, 8) / 8f, 0f, 0f, EASE_PARAM_MARKER)
    val waveCycles get() = if (interp == Interp.WAVE && marked) 1 + roundHalfUp(x1 * 15).coerceIn(0, 15) else WAVE_DEFAULT_CYCLES
    val waveAmplitude get() = if (interp == Interp.WAVE && marked) y1.coerceIn(0f, 1f) else WAVE_DEFAULT_AMPLITUDE
    /** Ciclos com fração (o gráfico desliza; o slider anda de um em um). */
    val waveTurns get() = if (interp == Interp.WAVE && marked) 1f + easeCount(x1 * 15f, 0f, 15f) else WAVE_DEFAULT_CYCLES.toFloat()
    fun wave(cycles: Number = waveTurns, amplitude: Float = waveAmplitude) =
        Ease(Interp.WAVE, (cycles.toFloat().coerceIn(1f, 16f) - 1f) / 15f, amplitude.coerceIn(0f, 1f), 0f, EASE_PARAM_MARKER)
    val randomSteps get() = if (interp == Interp.RANDOM && marked) 2 + roundHalfUp(x1 * 30).coerceIn(0, 30) else RANDOM_DEFAULT_STEPS
    val randomSmooth get() = if (interp == Interp.RANDOM && marked) y1.coerceIn(0f, 1f) else 0f
    val randomSeed get() = if (interp == Interp.RANDOM && marked) x2.coerceIn(0f, 1f) else 0f
    fun random(steps: Int = randomSteps, smooth: Float = randomSmooth, seed: Float = randomSeed) =
        Ease(Interp.RANDOM, (steps.coerceIn(2, 32) - 2) / 30f, smooth.coerceIn(0f, 1f), seed.coerceIn(0f, 1f), EASE_PARAM_MARKER)

    val bounceLoopCount get() = if (isBounceLoop && marked) bounceLoopCountOf(x1) else BOUNCE_LOOP_DEFAULT
    val bounceLoopHeight get() = if (isBounceLoop && marked) y1.coerceIn(0f, 1f) else 1f
    val bounceLoopDecay get() = when {
        interp != Interp.BOUNCE_DECAY -> 0f
        marked -> x2.coerceIn(0f, 1f)
        else -> BOUNCE_DECAY_DEFAULT
    }
    val bounceLoopHops get() = if (isBounceLoop && marked) 1f + easeCount(x1 * 15f, 0f, 15f) else BOUNCE_LOOP_DEFAULT.toFloat()
    /** O mesmo tipo (loop ou decrescente) com os parâmetros gravados (o decaimento só no decrescente). */
    fun bounceLoop(count: Number = bounceLoopHops, height: Float = bounceLoopHeight, decay: Float = bounceLoopDecay): Ease {
        val decaying = interp == Interp.BOUNCE_DECAY
        return Ease(if (decaying) Interp.BOUNCE_DECAY else Interp.BOUNCE_LOOP, (count.toFloat().coerceIn(1f, BOUNCE_LOOP_MAX.toFloat()) - 1f) / 15f, height.coerceIn(0f, 1f),
            if (decaying) decay.coerceIn(0f, 1f) else 0f, EASE_PARAM_MARKER)
    }

    val overshootAmount get() = if (interp == Interp.OVERSHOOT && marked) x1.coerceIn(0f, 1f) else OVERSHOOT_DEFAULT_AMOUNT
    fun overshoot(amount: Float = overshootAmount) =
        Ease(Interp.OVERSHOOT, amount.coerceIn(0f, 1f), 0f, if (interp == Interp.OVERSHOOT && marked) x2 else 1f, EASE_PARAM_MARKER)

    val elasticCycles get() = if (interp == Interp.ELASTIC && marked) roundHalfUp(x1 * 8).coerceIn(1, 8) else ELASTIC_DEFAULT_CYCLES
    val elasticDamping get() = if (interp == Interp.ELASTIC && marked) y1.coerceIn(0f, 1f) else ELASTIC_DEFAULT_DAMPING
    val elasticTurns get() = if (interp == Interp.ELASTIC && marked) easeCount(x1 * 8f, 1f, 8f) else ELASTIC_DEFAULT_CYCLES.toFloat()
    fun elastic(cycles: Number = elasticTurns, damping: Float = elasticDamping) =
        Ease(Interp.ELASTIC, cycles.toFloat().coerceIn(1f, 8f) / 8f, damping.coerceIn(0f, 1f), if (interp == Interp.ELASTIC && marked) x2 else 1f, EASE_PARAM_MARKER)

    val bounceCount get() = if (y2 == -10f) roundHalfUp(x1 * 8).coerceIn(1, 8) else 3
    val bounceStrength get() = if (y2 == -10f) y1.coerceIn(.1f, .9f) else .5f
    val bounceHops get() = if (y2 == -10f) easeCount(x1 * 8f, 1f, 8f) else 3f
    fun bounce(count: Number = bounceHops, strength: Float = bounceStrength) =
        Ease(Interp.BOUNCE, count.toFloat() / 8f, strength, if (y2 == -10f) x2 else 1f, -10f)

    private fun ballistic(t: Float): Float {
        if (t <= 0f) return 0f
        if (t >= 1f) return 1f
        val reverse = x2 < .5f
        val time = if (reverse) 1f-t else t
        val r = bounceStrength
        var power = r
        var total = 1f
        val hops = kotlin.math.ceil(bounceHops).toInt()
        val last = bounceHops - (hops - 1)   // com fração, o último salto nasce aos poucos
        repeat(hops) { total += 2f*(if (it == hops-1) power*last else power); power *= r }
        val landing = 1f/total
        var result = (time/landing)*(time/landing)
        if (time >= landing) {
            var start = landing; power = r
            for (i in 0 until hops) {
                if (i == hops-1) power *= last
                val span = 2f*landing*power
                if (time <= start+span || i == hops-1) {
                    val u = ((time-start)/span).coerceIn(0f,1f)
                    result = 1f-4f*power*power*u*(1f-u); break
                }
                start += span; power *= r
            }
        }
        return if (reverse) 1f-result else result
    }
    fun transform(t: Float): Float = when (interp) {
        Interp.HOLD -> if (t < 1f) 0f else 1f
        Interp.LINEAR -> t
        Interp.EASE_IN -> t * t
        Interp.EASE_OUT -> 1f - (1f - t) * (1f - t)
        Interp.EASE_IN_OUT -> if (t < 0.5f) 2f * t * t else 1f - 2f * (1f - t) * (1f - t)
        Interp.BOUNCE -> if (y2 == -10f) ballistic(t) else {
            val u = t.coerceIn(0f, 1f)
            if (u < .5f) 4f*u*u else {
                val (start, span, height) = if (u < .75f) Triple(.5f,.25f,.25f) else if (u < .9f) Triple(.75f,.15f,.0625f) else Triple(.9f,.1f,.015625f)
                val p = (u-start)/span
                1f-4f*height*p*(1f-p)
            }
        }
        Interp.ELASTIC -> if (marked) elasticCurve(t, x1, y1, x2 < .5f) else if (t <= 0f) 0f else if (t >= 1f) 1f else ((1-kotlin.math.exp(-6.0*t)*kotlin.math.cos(6*Math.PI*t))/(1-kotlin.math.exp(-6.0))).toFloat()
        Interp.STEPS -> if (marked) cycleCurve(interp, t, x1, y1, x2) else kotlin.math.floor(t.coerceIn(0f,1f)*4f)/4f
        Interp.REPEAT, Interp.PING_PONG, Interp.WAVE, Interp.RANDOM, Interp.CYCLIC -> {
            val e = when (interp) {
                Interp.REPEAT -> repeat()
                Interp.PING_PONG -> pingPong(pingPongTurns)
                Interp.WAVE -> wave()
                Interp.CYCLIC -> if (cyclicShaped) this else cyclic()
                else -> random()
            }
            cycleCurve(interp, t, e.x1, e.y1, e.x2)
        }
        Interp.OVERSHOOT -> if (marked) overshootCurve(t, x1, x2 < .5f) else overshootCurve(t, OVERSHOOT_DEFAULT_AMOUNT, false)
        Interp.BOUNCE_LOOP, Interp.BOUNCE_DECAY -> bounceLoopCurve(t, (bounceLoopHops - 1f) / 15f, bounceLoopHeight, bounceLoopDecay)
        // Curva livre sem os pontos (só os campos do keyframe): a bézier aproximada que o motor guarda.
        Interp.FREE -> cubicBezier(x1.coerceIn(0f, 1f), y1, x2.coerceIn(0f, 1f), y2, t)
        // `keyframe_ease` (Curve.hpp): a força repete a MESMA bézier sobre o resultado.
        else -> {
            var u = cubicBezier(x1, y1, x2, y2, t)
            repeat(power.coerceIn(1, 3) - 1) { u = cubicBezier(x1, y1, x2, y2, u) }
            u
        }
    }

    /**
     * As alças mostradas: as da bézier. A reta mostra a bézier equivalente
     * (⅓,⅓)(⅔,⅔) — nas pontas as alças ficavam em cima das marcas, sem ter
     * onde pôr o dedo.
     */
    fun handles(): FloatArray = when (interp) {
        Interp.LINEAR -> floatArrayOf(1f / 3f, 1f / 3f, 2f / 3f, 2f / 3f)
        Interp.EASE_IN -> floatArrayOf(1f / 3f, 0f, 2f / 3f, 1f / 3f)
        Interp.EASE_OUT -> floatArrayOf(1f / 3f, 2f / 3f, 2f / 3f, 1f)
        // O suave nos dois lados do motor são duas parábolas (2t² / 1−2(1−t)²);
        // a bézier simétrica mais próxima delas (erro máximo 0,003) — a
        // (0,5;0)(0,5;1) de antes errava 0,02, e o primeiro arrasto da alça
        // mudava o trecho sem movê-la.
        Interp.EASE_IN_OUT -> floatArrayOf(0.484f, 0.042f, 0.516f, 0.958f)
        else -> floatArrayOf(x1, y1, x2, y2)
    }

    /** Alças espelhadas; nulo significa simétrica ou família sem inversão disponível. */
    fun inverted(): Ease? = when (interp) {
        Interp.BOUNCE -> bounce().copy(x2 = if (y2 == -10f && x2 < .5f) 1f else 0f)
        Interp.OVERSHOOT -> overshoot().copy(x2 = if (marked && x2 < .5f) 1f else 0f)
        Interp.ELASTIC -> if (marked) copy(x2 = if (x2 < .5f) 1f else 0f) else null
        Interp.EASE_IN -> copy(interp = Interp.EASE_OUT)
        Interp.EASE_OUT -> copy(interp = Interp.EASE_IN)
        Interp.BEZIER, Interp.CUSTOM -> {
            val m = Ease(Interp.BEZIER, 1f - x2, 1f - y2, 1f - x1, 1f - y1, power)
            if (abs(m.x1 - x1) < 0.01f && abs(m.y1 - y1) < 0.01f && abs(m.x2 - x2) < 0.01f && abs(m.y2 - y2) < 0.01f) null else m
        }
        else -> null
    }

    fun same(o: Ease): Boolean {
        if (interp != o.interp) return false
        if (!isBezier && !isParametric) return true
        if (interp == Interp.CYCLIC) return abs(cyclicPeriod - o.cyclicPeriod) < .002f && abs(cyclicPeak - o.cyclicPeak) < .01f &&
            abs(cyclicDecay - o.cyclicDecay) < .01f && abs(cyclicSharp - o.cyclicSharp) < .01f
        return power == o.power && abs(x1 - o.x1) < 0.01f && abs(y1 - o.y1) < 0.01f && abs(x2 - o.x2) < 0.01f && abs(y2 - o.y2) < 0.01f
    }
}

/**
 * 0.4.6: a ALÇA das curvas com parâmetros (Quique, Elástico, Passar do ponto e as
 * de repetição): arrastar no gráfico mexe a curva como nas bézier. Horizontal =
 * o parâmetro A (quantidade/oscilações/degraus/ciclos), vertical = B (força,
 * amortecimento, amplitude, suavizar). Nulo em B = a curva só tem A.
 */
internal fun Ease.paramA(): Float = when (interp) {
    Interp.BOUNCE -> (bounceHops - 1f) / 7f
    Interp.ELASTIC -> (elasticTurns - 1f) / 7f
    Interp.OVERSHOOT -> overshootAmount
    Interp.STEPS -> (stepsCount - 2) / 30f
    Interp.REPEAT -> (repeatCount - 1) / 15f
    Interp.PING_PONG -> ((pingPongTurns - 1) / 2) / 8f
    Interp.CYCLIC -> cyclicCount / 8f
    Interp.WAVE -> (waveTurns - 1f) / 15f
    Interp.RANDOM -> (randomSteps - 2) / 30f
    Interp.BOUNCE_LOOP, Interp.BOUNCE_DECAY -> (bounceLoopHops - 1f) / 15f
    else -> 0f
}

internal fun Ease.paramB(): Float? = when (interp) {
    Interp.BOUNCE -> (bounceStrength - .1f) / .8f
    Interp.ELASTIC -> elasticDamping
    Interp.WAVE -> waveAmplitude
    Interp.RANDOM -> randomSmooth
    Interp.BOUNCE_LOOP, Interp.BOUNCE_DECAY -> bounceLoopHeight
    else -> null
}

/** Onde mora a alça de parâmetros no gráfico: 15 %..85 % da largura/altura. */
internal const val PARAM_MIN = .15f
internal const val PARAM_SPAN = .7f

internal fun Ease.withParams(a: Float, b: Float?): Ease {
    val x = a.coerceIn(0f, 1f)
    val y = (b ?: 0f).coerceIn(0f, 1f)
    return when (interp) {
        Interp.BOUNCE -> bounce(count = 1f + x * 7f, strength = .1f + y * .8f)
        Interp.ELASTIC -> elastic(cycles = 1f + x * 7f, damping = y)
        Interp.OVERSHOOT -> overshoot(amount = x)
        Interp.STEPS -> steps(2 + kotlin.math.round(x * 30).toInt())
        Interp.REPEAT -> repeat(1 + roundHalfUp(x * 15f))
        Interp.PING_PONG -> pingPong(2 * kotlin.math.round(x * 8).toInt() + 1)
        Interp.CYCLIC -> cyclic(roundHalfUp(x * 8f))
        Interp.WAVE -> wave(cycles = 1f + x * 15f, amplitude = y)
        Interp.RANDOM -> random(steps = 2 + kotlin.math.round(x * 30).toInt(), smooth = y)
        Interp.BOUNCE_LOOP, Interp.BOUNCE_DECAY -> bounceLoop(count = 1f + x * 15f, height = y)
        else -> this
    }
}

/** Um preset de uma família: nome [A] e o easing do motor. */
/** [name] nulo = preset salvo (o nome dele está em [entry]). */

private class CurvePreset(@StringRes val name: Int?, val ease: Ease, val entry: com.aurea.aurea.presets.PresetEntry? = null)

private class CurveFamily(@StringRes val name: Int, val glyph: Char, val presets: List<CurvePreset>)

private fun bez(x1: Float, y1: Float, x2: Float, y2: Float) = Ease(Interp.BEZIER, x1, y1, x2, y2)

/**
 * Os presets prontos do menu "Presets" do editor (do app antigo): um menu
 * compacto, não blocos — o painel mantém o tamanho. O Bounce segue no botão.
 */
internal val StandardCurves: List<Pair<Int, Ease>> = listOf(
    R.string.pn_curve_std_smooth to bez(0.33f, 0f, 0.66f, 1f),
    R.string.pn_curve_std_in to bez(0.42f, 0f, 1f, 1f),
    R.string.pn_curve_std_out to bez(0f, 0f, 0.58f, 1f),
    R.string.pn_curve_std_overshoot to bez(0.34f, 1.56f, 0.64f, 1f),
    R.string.pn_curve_std_anticipate to bez(0.36f, 0f, 0.66f, -0.56f),
)

/**
 * O que vai para o preset de curva salvo ([interp, x1, y1, x2, y2, força]),
 * o inverso de [curvePresetEase]: a interpolação como está, as alças
 * mostradas e a força só na bézier.
 */
internal fun curvePresetValues(e: Ease): FloatArray {
    val h = e.handles()
    return floatArrayOf(e.interp.toFloat(), h[0], h[1], h[2], h[3], (if (e.isBezier) e.power else 1).toFloat())
}

/**
 * AS FAMÍLIAS DA CURVA [A] (`_familiasDaCurva`). As bézier da A.01 são as
 * mesmas alças (0,42 / 0,58); as famílias Bounce, Elastic e Steps usam
 * os avaliadores compartilhados reais (interp7/8/9), sem alças fictícias.
 */
private val Families = listOf(
    CurveFamily(
        R.string.pn_curve_family_bezier, CupertinoGlyph.Scribble,
        listOf(
            CurvePreset(R.string.panel_linear, Ease(Interp.LINEAR, 0f, 0f, 1f, 1f)),
            CurvePreset(R.string.pn_ease_in, bez(0.42f, 0f, 1f, 1f)),
            CurvePreset(R.string.pn_ease_out, bez(0f, 0f, 0.58f, 1f)),
            CurvePreset(R.string.pn_ease_in_out, bez(0.42f, 0f, 0.58f, 1f)),
        ),
    ),
    CurveFamily(R.string.pn_textpreset_bounce, CupertinoGlyph.Scribble,
        listOf(CurvePreset(R.string.pn_textpreset_bounce, Ease(Interp.BOUNCE,.375f,.5f,1f,-10f)),
               CurvePreset(R.string.pn_textpreset_elastic, Ease(Interp.ELASTIC,0f,0f,1f,1f)))),
    CurveFamily(R.string.pn_curve_steps4, CupertinoGlyph.ChartBarAltFill,
        listOf(CurvePreset(R.string.pn_curve_steps4, Ease(Interp.STEPS,0f,0f,1f,1f)),
               CurvePreset(R.string.pn_ease_hold, Ease(Interp.HOLD,0f,0f,1f,1f)))) ,
)

@StringRes
private fun nameOf(e: Ease): Int {
    for (f in Families) for (p in f.presets) if (e.same(p.ease) && p.name != null) return p.name
    return when (e.interp) {
        Interp.BOUNCE -> R.string.pn_textpreset_bounce
        Interp.ELASTIC -> R.string.pn_textpreset_elastic
        Interp.OVERSHOOT -> R.string.curve_type_overshoot
        Interp.STEPS -> R.string.curve_type_steps
        Interp.REPEAT -> R.string.curve_type_repeat
        Interp.PING_PONG -> R.string.curve_type_pingpong
        Interp.CYCLIC -> R.string.curve_type_cyclic
        Interp.WAVE -> R.string.curve_type_wave
        Interp.RANDOM -> R.string.curve_type_random
        Interp.FREE -> R.string.curve_free_category
        Interp.BOUNCE_LOOP -> R.string.curve_type_bounce_loop
        Interp.BOUNCE_DECAY -> R.string.curve_type_bounce_decay
        Interp.EASE_IN -> R.string.pn_ease_in
        Interp.EASE_OUT -> R.string.pn_ease_out
        Interp.EASE_IN_OUT -> R.string.pn_ease_in_out
        else -> R.string.pn_ease_bezier_custom
    }
}

/** Área de transferência da curva (Copiar curva / Colar curva). */
private object CurveClipboard {
    var ease: Ease? = null
    /** Os pontos quando a curva copiada é LIVRE (o [ease] sozinho é só a aproximação). */
    var free: FloatArray? = null
}

/** Reads the authoritative project curve, including after undo and reopen. */
internal fun easeOf(store: EditorStore, layer: Long, k: KeyframeRow): Ease {
    val h = store.queryKeyframeEasing(layer, k)
    return Ease(k.interpolation, h?.get(0) ?: 0.33f, h?.get(1) ?: 0f,
        h?.get(2) ?: 0.67f, h?.get(3) ?: 1f, h?.getOrNull(4)?.toInt()?.coerceIn(1, 3) ?: 1)
}

/**
 * Grava o trecho que sai de [start]. A curva é da PROPRIEDADE: o motor leva a
 * mesma curva a todos os eixos dela com keyframe no mesmo instante (Posição
 * X/Y/Z, Escala, Rotação, Âncora — também numa camada 2D), para que X e Y
 * cheguem juntos (beta: "o Y não acompanha o X"). Componentes de efeito
 * continuam independentes (o motor não os liga).
 */
internal fun applyEase(store: EditorStore, layer: Long, start: KeyframeRow, e: Ease) {
    val keys = store.keysForLayer(layer) ?: return
    keys.filter { it.time == start.time && it.sameTrack(start) }.forEach { k ->
        store.setKeyframeEasing(layer, k, e.interp, e.x1, e.y1, e.x2, e.y2, e.power, linkAxes = true)
    }
}

/**
 * A curva em TODOS os trechos da propriedade de [start] (e dos eixos do grupo),
 * num passo de desfazer. Falso = menos de 2 keyframes (nada a aplicar).
 */
internal fun applyEaseToProperty(store: EditorStore, layer: Long, start: KeyframeRow, e: Ease): Boolean {
    val keys = store.keysForLayer(layer) ?: return false
    val starts = propertySegmentStarts(keys, keys.track(start))
    if (starts.isEmpty()) return false
    store.setKeyframesEasing(layer, starts, e.interp, e.x1, e.y1, e.x2, e.y2, e.power, linkAxes = true)
    return true
}

/** Grava a curva LIVRE ([points], 6 floats por ponto) no trecho que sai de [start] (eixos ligados, como [applyEase]). */
internal fun applyFreeEase(store: EditorStore, layer: Long, start: KeyframeRow, points: FloatArray) {
    val keys = store.keysForLayer(layer) ?: return
    keys.filter { it.time == start.time && it.sameTrack(start) }.forEach { k ->
        store.setKeyframeFreeEase(layer, k, points, linkAxes = true)
    }
}

/** A curva LIVRE em todos os trechos da propriedade, num passo de desfazer. */
internal fun applyFreeEaseToProperty(store: EditorStore, layer: Long, start: KeyframeRow, points: FloatArray): Boolean {
    val keys = store.keysForLayer(layer) ?: return false
    val starts = propertySegmentStarts(keys, keys.track(start))
    if (starts.isEmpty()) return false
    store.setKeyframesFreeEase(layer, starts, points, linkAxes = true)
    return true
}

/** A curva livre amostrada pelo MOTOR (`free_ease_eval`); nulo sem a biblioteca nativa (testes JVM). */
internal fun freeEaseSamples(points: FloatArray, count: Int = CURVE_SAMPLES): FloatArray? = try {
    val out = FloatArray(count)
    if (com.aurea.aurea.engine.AureaEngine.nativeSampleFreeEase(points, out) == count) out else null
} catch (_: Throwable) { null }

/** Qualquer curva do motor em pontos livres editáveis (`free_ease_from_curve`): o elástico vira pontos. */
internal fun freeEaseFromEase(e: Ease): FloatArray? = try {
    com.aurea.aurea.engine.AureaEngine.nativeFreeEaseFromCurve(e.interp, e.x1, e.y1, e.x2, e.y2, e.power)
} catch (_: Throwable) { null }

private fun insertFreePoint(points: FloatArray, x: Float): FloatArray? = try {
    com.aurea.aurea.engine.AureaEngine.nativeFreeEaseInsert(points, x)
} catch (_: Throwable) { null }

private fun removeFreePoint(points: FloatArray, index: Int): FloatArray? = try {
    com.aurea.aurea.engine.AureaEngine.nativeFreeEaseRemove(points, index)
} catch (_: Throwable) { null }

/**
 * O EDITOR DE CURVA (Omega painel, área 04, P1-11; `fragment_animation_curve`
 * da referência), na altura dos painéis de propriedade (200 dp):
 *
 *   ┌60──┬──── gráfico (fundo P10) ───────────┬60 presets┬60 grupos┐
 *   │ ‹  │ [parâmetros, só nos tipos com eles] │ curva 0   │ Curvas  │◇ cue
 *   │ ◆± │  grade 32×32, curva, alças          │ curva 1   │ Saltos  │
 *   │ ⇄  │                                     │ curva 2   │ Degraus │
 *   │ ⋯  │ [◀]      RÓTULO (9, 50 %)      [▶] │ curva 3   │         │
 *   └────┴─────────────────────────────────────┴───────────┴─────────┘
 *
 * O ⋯ traz Copiar, Colar, Colar em todos os keyframes e Passar do ponto, e os
 * extras do AUREA (Valor, Velocidade, Presets, Curvas salvas, Salvar como
 * preset, Tela cheia). No trecho de VELOCIDADE só o grupo Curvas responde (as
 * outras curvas não se dividem). O keyframe vem de `store.selectedKeyframe`.
 */
private val CurveGreen get() = AureaColors.Accent
private val CurvePanelFill get() = AureaColors.EditorPanel
private val CurveRailFill get() = AureaColors.EditorPanelHigh

/** "Passar do ponto" do ⋯: desligado, a alça fica em 0..1 (como a referência sem *overshoot*). */
internal object CurveSettings {
    var overshoot by mutableStateOf(true)
}

@Composable
internal fun CurvePanel(env: PanelEnv, studio: StudioCurveFrame? = null) { ReferenceCurvePanel(env, studio = studio) }

/** 1.1.5 Edição: o gráfico por cima da prévia ([preview]), [gap] livre (reprodução e faixa) e as curvas embaixo. */
class StudioCurveFrame(val preview: androidx.compose.ui.unit.Dp, val gap: androidx.compose.ui.unit.Dp)

@Composable
private fun ReferenceCurvePanel(env: PanelEnv, expanded: Boolean = false, collapse: () -> Unit = {}, studio: StudioCurveFrame? = null) {
    var fullscreen by remember { mutableStateOf(false) }
    if (fullscreen) androidx.compose.ui.window.Dialog(onDismissRequest = { fullscreen = false },
        properties = androidx.compose.ui.window.DialogProperties(usePlatformDefaultWidth = false)) {
        Column(Modifier.fillMaxSize().background(CurvePanelFill).padding(8.dp)) {
            Box(Modifier.fillMaxWidth().weight(1f)) {
                ReferenceCurvePanel(env, expanded = true, collapse = { fullscreen = false })
            }
            PlayButton(env.store, Modifier.width(48.dp).align(Alignment.CenterHorizontally), tag = "curve.expanded.play")
        }
    }
    val store = env.store
    val back = {
        val r = env.returnTo()
        if (expanded) collapse() else if (r != null && r != EditorPanel.Curve) env.onOpenPanel(r) else env.onClose()
    }
    // O trecho: a marca escolhida (relida FRESCA do store) e a seguinte na trilha.
    val focusKey = store.selectedKeyframe?.second
    androidx.compose.runtime.DisposableEffect(store, focusKey?.property, focusKey?.effectIndex, focusKey?.paramIndex) {
        store.timelineFocus = focusKey?.let { listOf(com.aurea.aurea.engine.TrackKey(it.property, it.effectIndex, it.paramIndex)) }
        onDispose { store.timelineFocus = null }
    }
    androidx.compose.runtime.DisposableEffect(store) {
        store.curveEditorOpened()
        onDispose { store.curveEditorClosed() }
    }
    // O gráfico segue o que a pessoa olha: outra camada traz a trilha animada
    // dela; o cabeçote parado noutro trecho escolhe esse trecho.
    LaunchedEffect(store) { snapshotFlow { store.primary }.collect { followGraphLayer(store) } }
    LaunchedEffect(store) {
        snapshotFlow { store.playhead to store.playing }.drop(1)
            .collect { (_, playing) -> if (!playing) followGraphPlayhead(store) }
    }
    val segment by remember(store) {
        derivedStateOf {
            val (layer, sel) = store.selectedKeyframe ?: return@derivedStateOf null
            val keys = store.keysForLayer(layer) ?: return@derivedStateOf null
            val track = keys.track(sel)
            val detail = store.queryDetail(layer) ?: return@derivedStateOf null
            val target = com.aurea.aurea.engine.TrackKey(sel.property, sel.effectIndex, sel.paramIndex)
            val navigation = store.keyframeNavigation(layer, target, detail.timelineFrame(sel.time)) ?: return@derivedStateOf null
            if (!navigation.hasSegment) return@derivedStateOf null
            val a = track.firstOrNull { it.time == navigation.segmentStart } ?: return@derivedStateOf null
            val b = track.firstOrNull { it.time == navigation.segmentEnd } ?: return@derivedStateOf null
            Triple(layer, a, b)
        }
    }
    val seg = segment
    if (seg == null) {
        // Propriedade com menos de 2 keyframes: não há curva — avisa e volta.
        // Correção #5 (0.4.4): antes de voltar, procura um trecho que exista (o do
        // cabeçote ou o 1º da mesma trilha; senão outra trilha animada da camada,
        // como o `followGraphLayer`). Sem isso o editor abria e fechava na hora
        // quando a marca escolhida não abria trecho (resumo, marca fora do clipe).
        val chosen = store.selectedKeyframe
        if (chosen != null) {
            val needTwo = stringResource(R.string.pn_curve_need_two_keys)
            var recovered by remember { androidx.compose.runtime.mutableIntStateOf(0) }
            LaunchedEffect(chosen) {
                if (recovered < 2 && recoverCurveSegment(store, chosen.first, chosen.second)) {
                    recovered++
                    return@LaunchedEffect
                }
                store.showToast(needTwo)
                back()
            }
        }
        Column(Modifier.fillMaxSize().padding(top = studio?.let { it.preview + it.gap } ?: 0.dp).background(AureaColors.PanelFrameBackground), verticalArrangement = Arrangement.Center, horizontalAlignment = Alignment.CenterHorizontally) {
            Text(
                if (store.selectedKeyframe == null) stringResource(R.string.panel_toque_num_keyframe_timeline_npara_editar) else stringResource(R.string.panel_crie_pelo_menos_2_keyframes_npara),
                textAlign = TextAlign.Center,
                style = AureaType.Base.merge(TextStyle(fontSize = 13.sp, color = AureaColors.Muted)),
            )
            Spacer(Modifier.height(12.dp))
            Text(
                stringResource(R.string.panel_voltar),
                modifier = Modifier.tocavel { back() }.padding(horizontal = 16.dp, vertical = 8.dp),
                style = AureaType.Base.merge(TextStyle(fontSize = 15.sp, color = AureaColors.Accent)),
            )
        }
        return
    }
    val (layer, start, end) = seg
    val ease = remember(layer, start, store.curveRevision) { easeOf(store, layer, start) }
    // Curva LIVRE: os pontos do motor, relidos a cada revisão (desfazer, reabrir).
    val freePoints = remember(layer, start, store.curveRevision, ease.interp) {
        if (ease.interp == Interp.FREE) store.queryFreeEase(layer, start)?.takeIf { freePointCount(it) >= 2 } else null
    }
    // A curva que se desenha é a do MOTOR (a mesma conta que anima o projeto).
    val samples = remember(ease, freePoints) { freePoints?.let { freeEaseSamples(it) } ?: engineEaseSamples(ease) }
    val graphMode = store.curveGraphMode
    val copiedMsg = stringResource(R.string.curve_copied)
    val symmetricMsg = stringResource(R.string.pn_curve_symmetric)
    val needTwoMsg = stringResource(R.string.pn_curve_need_two_keys)
    var savePrompt by remember { mutableStateOf(false) }
    var temporalPrompt by remember { mutableStateOf(false) }
    // 1.2.0 (F10): valores exatos das alças e do quique/elástico.
    var exactPrompt by remember { mutableStateOf(false) }
    var springPrompt by remember { mutableStateOf(false) }
    var repeatPrompt by remember(layer, start.property, start.effectIndex, start.paramIndex, start.time) { mutableStateOf(false) }
    // 1.1.5: os parâmetros (saltos, altura...) num painel próprio — arrastar no
    // gráfico agora move a curva livremente (vira pontos livres) em vez de pular.
    var paramsPrompt by remember(layer, start.property, start.effectIndex, start.paramIndex, start.time) { mutableStateOf(false) }
    // A 1ª puxada numa curva com parâmetros vira curva LIVRE no meio do gesto: o
    // gráfico de parâmetros continua na tela até soltar (trocar de gráfico no meio
    // cancelaria o arrasto e a curva "pularia").
    var freeDragHold by remember(layer, start.property, start.effectIndex, start.paramIndex, start.time) { mutableStateOf(false) }
    // As curvas que a pessoa salvou (Presets › Curva): lidas uma vez por lista.
    val savedEntries = store.presets.user[com.aurea.aurea.presets.PresetKind.Curve].orEmpty()
    val saved = remember(savedEntries) {
        savedEntries.mapNotNull { e -> store.curveOfPreset(e)?.takeIf { it.size >= 5 }?.let { e to curvePresetEase(it) } }
    }
    fun setCurve(label: String, e: Ease) {
        store.beginGesture(label)
        applyEase(store, layer, start, e)
        store.endGesture()
    }
    fun setFree(label: String, points: FloatArray?) {
        if (points == null || freePointCount(points) < 2) return
        store.beginGesture(label)
        applyFreeEase(store, layer, start, points)
        store.endGesture()
    }
    val freeHint = stringResource(R.string.curve_free_hint)

    // Onde o cabeçote está dentro do trecho (0..1), lido NO DESENHO: só repinta.
    val progress: () -> Float? = {
        val t = store.detail?.localPlayhead
        if (t == null || t < start.time || t >= end.time || end.time <= start.time) null
        else (t - start.time).toFloat() / (end.time - start.time)
    }

    fun jump(dir: Int) {
        val detail = store.queryDetail(layer) ?: return
        val target = com.aurea.aurea.engine.TrackKey(start.property, start.effectIndex, start.paramIndex)
        val edge = detail.timelineFrame(if (dir < 0) start.time else end.time)
        val navigation = store.keyframeNavigation(layer, target, edge) ?: return
        val frame = if (dir < 0) {
            if (!navigation.hasPrevious) return
            navigation.previousFrame
        } else {
            if (!navigation.hasNext) return
            edge
        }
        val segment = store.keyframeNavigation(layer, target, frame)?.takeIf { it.hasSegment } ?: return
        val a = store.keysForLayer(layer).orEmpty().track(start).firstOrNull { it.time == segment.segmentStart } ?: return
        store.selectKeyframe(layer, a)
        store.pause()
        store.seek(frame)
    }

    val trackTarget = com.aurea.aurea.engine.TrackKey(start.property, start.effectIndex, start.paramIndex)
    val curveDetail = store.queryDetail(layer)
    val before = curveDetail?.let { store.keyframeNavigation(layer, trackTarget, it.timelineFrame(start.time)) }?.hasPrevious == true
    val after = curveDetail?.let { store.keyframeNavigation(layer, trackTarget, it.timelineFrame(end.time)) }?.hasNext == true
    // Velocidade: só o grupo Curvas (as outras curvas não se dividem; `disableNonSplittableEasing`).
    val onlyBezier = start.property == com.aurea.aurea.engine.TrackProperty.SPEED
    val category = curveCategoryOf(ease)
    val track = store.keysForLayer(layer).orEmpty().track(start)
    val local = store.detail?.takeIf { it.id == layer }?.localPlayhead
    val keyHere = local != null && track.any { it.time == local }
    // ◆±: marca ou tira a chave da trilha do trecho no cabeçote (o valor que a curva dá ali).
    val toggleKey = {
        val p = progress()
        val value = when {
            p != null && ease.interp == Interp.REPEAT -> start.value + (end.value - start.value) * ease.transform(p)
            p != null -> start.value + (end.value - start.value) * (samples?.let { easeSampleAt(it, p) } ?: ease.transform(p))
            local != null && local >= end.time -> end.value
            else -> start.value
        }
        store.toggleTrackKeyAtPlayhead(layer, trackTarget, value)
    }
    val menuEntries = buildList<MenuEntry> {
        add(MenuEntry.Item(stringResource(R.string.panel_copiar_curva), glyph = CupertinoGlyph.DocOnDoc, tag = "curve.copy") {
            CurveClipboard.ease = ease
            CurveClipboard.free = freePoints?.copyOf()
            store.showToast(copiedMsg)
        })
        add(MenuEntry.Item(stringResource(R.string.panel_colar_curva), glyph = CupertinoGlyph.DocOnClipboard,
            enabled = CurveClipboard.ease != null, tag = "curve.paste") {
            val free = CurveClipboard.free
            if (free != null) setFree("colar curva", free) else CurveClipboard.ease?.let { setCurve("colar curva", it) }
        })
        add(MenuEntry.Item(stringResource(R.string.om_curve_paste_all), enabled = CurveClipboard.ease != null, tag = "curve.pasteAll") {
            val free = CurveClipboard.free
            val copied = CurveClipboard.ease
            val ok = when {
                free != null -> applyFreeEaseToProperty(store, layer, start, free)
                copied != null -> applyEaseToProperty(store, layer, start, copied)
                else -> true
            }
            if (!ok) store.showToast(needTwoMsg)
        })
        add(MenuEntry.Item(
            stringResource(if (CurveSettings.overshoot) R.string.om_curve_overshoot_off else R.string.om_curve_overshoot_on),
            tag = "curve.overshoot",
        ) { CurveSettings.overshoot = !CurveSettings.overshoot })
        add(MenuEntry.Divider)
        // Mais do AUREA.
        add(MenuEntry.Item(stringResource(R.string.panel_curva), checked = graphMode == 0, tag = "curve.mode.0") { store.curveGraphMode = 0 })
        add(MenuEntry.Item(stringResource(R.string.particular_curve_value), checked = graphMode == 1, tag = "curve.mode.1") { store.curveGraphMode = 1 })
        add(MenuEntry.Item(stringResource(R.string.panel_velocidade), checked = graphMode == 2, tag = "curve.mode.2") { store.curveGraphMode = 2 })
        add(MenuEntry.Item(stringResource(R.string.panel_curve_apply_property), tag = "curve.applyAll") {
            val ok = if (freePoints != null) applyFreeEaseToProperty(store, layer, start, freePoints)
                else applyEaseToProperty(store, layer, start, ease)
            if (!ok) store.showToast(needTwoMsg)
        })
        add(MenuEntry.Item(stringResource(R.string.panel_presets), tag = "curve.presets",
            submenu = StandardCurves.map { (name, e) -> MenuEntry.Item(stringResource(name)) { setCurve("preset de curva", e) } }))
        if (saved.isNotEmpty()) {
            add(MenuEntry.Item(stringResource(R.string.om_curve_saved), tag = "curve.saved",
                submenu = saved.map { (entry, e) ->
                    MenuEntry.Item(entry.name, checked = ease.same(e)) {
                        setCurve("preset de curva", e)
                        store.presets.markUsed(entry)
                    }
                }))
        }
        // O preset de curva guarda 6 números: a curva livre (pontos) não cabe nele.
        add(MenuEntry.Item(stringResource(R.string.panel_salvar_curva_como_preset), enabled = ease.interp != Interp.FREE, tag = "curve.save") { savePrompt = true })
        if (ease.hasHandles) add(MenuEntry.Item(stringResource(R.string.om_curve_temporal), enabled = end.value != start.value, tag = "curve.temporal") { temporalPrompt = true })
        // 1.2.0 (F10): digitar as alças (x1 y1 x2 y2) e o quique/elástico com números.
        if (ease.hasHandles) add(MenuEntry.Item(stringResource(R.string.f10_exact_handles), tag = "curve.exact") { exactPrompt = true })
        add(MenuEntry.Item(stringResource(R.string.f10_spring), tag = "curve.spring") { springPrompt = true })
        add(MenuEntry.Item(stringResource(if (expanded) R.string.editor_sair_tela_cheia else R.string.panel_expandir), tag = "curve.fullscreen") {
            if (expanded) collapse() else fullscreen = true
        })
    }

    val segmentBar: @Composable (Modifier, Boolean) -> Unit = { barModifier, trail ->
        val editingRepeat = graphMode == 0 && freePoints == null && ease.interp == Interp.REPEAT
        // 1.1.5: as outras curvas com parâmetros abrem o painel de parâmetros.
        val editingParams = graphMode == 0 && freePoints == null && !editingRepeat && ease.isParametric
        CurveSegmentBar(
            modifier = barModifier,
            head = if (trail) curveTrailHead(store, start, end) else null,
            before = before,
            after = after,
            label = if (graphMode == 0) {
                when {
                    editingRepeat -> stringResource(R.string.curve_repeat_easing_button, ease.repeatCount)
                    freePoints != null -> freeHint
                    editingParams -> stringResource(R.string.curve_params_button, stringResource(nameOf(ease)))
                    !ease.hasHandles -> stringResource(nameOf(ease)).uppercase()
                    else -> cubicBezierLabel(ease)
                }
            } else stringResource(if (graphMode == 1) R.string.particular_curve_value else R.string.panel_velocidade).uppercase(),
            powered = graphMode == 0 && ease.hasHandles,
            onPower = { setCurve("força da curva", nextPower(ease)) },
            onEdit = when {
                editingRepeat -> ({ repeatPrompt = true })
                editingParams -> ({ paramsPrompt = true })
                else -> null
            },
            editTag = if (editingRepeat) "curve.repeat.easing" else "curve.params",
            editDescription = if (editingParams) stringResource(R.string.curve_params_title) else null,
            onJump = { jump(it) },
        )
    }
    val graph: @Composable () -> Unit = {
        if (graphMode != 0) {
            TrackGraph(store, layer, track, graphMode == 2)
        } else if (freePoints != null && !freeDragHold) {
            Column(Modifier.fillMaxSize()) {
                FreeCycleRail(
                    points = freePoints,
                    onBegin = { store.beginGesture("ciclos da curva") },
                    onChange = { applyFreeEase(store, layer, start, it) },
                    onEnd = { store.endGesture() },
                )
                Box(Modifier.fillMaxWidth().weight(1f)) {
                    FreeCurveGraph(
                        points = freePoints,
                        samples = samples,
                        description = freeHint,
                        progress = progress,
                        onBegin = { store.beginGesture("curva livre") },
                        onChange = { applyFreeEase(store, layer, start, it) },
                        onEnd = { store.endGesture() },
                        onSet = { setFree("curva livre", it) },
                    )
                }
            }
        } else {
            CurveGraph(
                ease = ease,
                samples = samples,
                progress = progress,
                overshoot = CurveSettings.overshoot,
                onBegin = { store.beginGesture("curva") },
                onChange = { applyEase(store, layer, start, it) },
                onEnd = { store.endGesture() },
                description = stringResource(R.string.curve_drag_free_hint),
                onFreeBegin = { freeDragHold = true; store.beginGesture("curva livre") },
                onFreeChange = { applyFreeEase(store, layer, start, it) },
                onFreeEnd = { store.endGesture(); freeDragHold = false },
            )
        }
    }
    val invert = {
        val inv = ease.inverted()
        if (inv == null) store.showToast(symmetricMsg) else setCurve("inverter curva", inv)
    }
    val pickSlot: (CurveCategory, Ease) -> Unit = { c, picked ->
        // Na Livre a vaga é o ponto de partida: a curva dela vira pontos editáveis.
        if (c == CurveCategory.Free) setFree("curva livre", freeEaseFromEase(picked))
        else if (!picked.same(ease) || picked.interp != ease.interp) setCurve("preset de curva", picked)
    }
    val pickCategory: (CurveCategory) -> Unit = { c ->
        // Livre: a curva ATUAL (qualquer preset, o elástico inclusive) vira pontos.
        if (c == CurveCategory.Free) { if (ease.interp != Interp.FREE) setFree("curva livre", freeEaseFromEase(ease)) }
        else curveCategoryEase(c, ease)?.let { setCurve("tipo de curva", it) }
    }

    if (studio != null) {
        // 1.1.5 Edição: o gráfico sobre a prévia; a reprodução e a faixa seguem à vista no meio.
        Column(Modifier.fillMaxSize().testTag("curve.panel")) {
            KeepLtr { Box(Modifier.fillMaxWidth().height(studio.preview).background(Color.Black.copy(alpha = .55f)).appBackdrop(AppBackdropSurface.Graph)) { graph() } }
            Spacer(Modifier.height(studio.gap))
            Column(Modifier.fillMaxWidth().weight(1f).background(AureaColors.PanelFrameBackground)) {
                StudioCurveTools(keyHere, toggleKey, ease.supportsInversion, invert, menuEntries)
                KeepLtr { segmentBar(Modifier, false) }
                if (graphMode == 0) StudioCurveList(category, ease, onlyBezier, saved, pickCategory, pickSlot)
            }
        }
    } else if (!expanded && com.aurea.aurea.ui.theme.AureaSkin.on) {
        // O mesmo trilho em todos os painéis, com as curvas prontas embaixo. O "+" só existe vindo de Efeitos.
        val byTag = menuEntries.filterIsInstance<MenuEntry.Item>().filter { it.tag in CurveCopyTags }
        Row(Modifier.fillMaxSize().testTag("curve.panel")) {
            com.aurea.aurea.ui.ds.MinTrailRail(
                com.aurea.aurea.ui.ds.MinTrail(
                    copy = byTag,
                    more = menuEntries.filterNot { it.tag in CurveCopyTags },
                    onAdd = if (env.returnTo() == EditorPanel.Effects) ({ back(); env.onOpenEffectsBrowser() }) else null,
                ),
                look = if (keyHere) com.aurea.aurea.ui.ds.KeyframeLook.KeyHere else com.aurea.aurea.ui.ds.KeyframeLook.Animated,
                onKey = toggleKey, onKeyLong = null, onCurve = back, curveOpen = true,
                onInvert = invert.takeIf { ease.supportsInversion },
            )
            Column(Modifier.weight(1f).fillMaxHeight()) {
                segmentBar(Modifier, true)
                KeepLtr { Box(Modifier.weight(1f).fillMaxWidth().appBackdrop(AppBackdropSurface.Graph)) { graph() } }
                if (graphMode == 0) CurveTrailPresets(category, ease, onlyBezier, saved, pickCategory, pickSlot)
            }
        }
    } else
    Row(Modifier.fillMaxSize().background(AureaColors.PanelFrameBackground).testTag("curve.panel")) {
        CurveLeftColumn(
            onBack = back,
            keyHere = keyHere,
            onKey = toggleKey,
            invertible = ease.supportsInversion,
            inverted = ease.supportsInversion && isInvertedEase(ease),
            onInvert = invert,
            menuEntries = menuEntries,
        )
        CurveDivider()
        Column(Modifier.weight(1f).fillMaxHeight().background(AureaColors.CurveGraphBackground)) {
            // O gráfico é tempo × valor: não espelha em árabe (ver `KeepLtr`).
            KeepLtr {
                Column(Modifier.weight(1f).fillMaxWidth()) {
                    // 1.2.5: imagem de fundo dos Ajustes atrás do gráfico (só desenho).
                    Box(Modifier.weight(1f).fillMaxWidth().appBackdrop(AppBackdropSurface.Graph)) {
                        graph()
                    }
                    // Bugs 0.3.4 (bug 10): no gráfico de Valor/Velocidade a faixa ◀ ▶ ficava
                    // POR CIMA dos últimos ~30 dp do gráfico (e da legenda): os pontos de
                    // valor baixo caíam embaixo dela e o toque ia para as setas/rótulo.
                    // Aqui ela fica ABAIXO do gráfico (como antes da interface nova).
                    // 0.4.0: também na Curva. Por cima, a faixa tomava o toque da alça
                    // de baixo (y perto de 0): "o slider de baixo às vezes não mexe".
                    segmentBar(Modifier, false)
                }
            }
        }
        if (graphMode == 0) {
            CurveDivider()
            CurvePresetColumn(category, ease, enabled = !onlyBezier || category == CurveCategory.Curves) { pickSlot(category, it.ease) }
            CurveGroupColumn(category, onlyBezier, pickCategory)
        }
    }

    if (paramsPrompt && graphMode == 0 && ease.isParametric && ease.interp != Interp.REPEAT) {
        CurveParamsSheet(
            ease = ease,
            onBegin = { store.beginGesture(it) },
            onChange = { applyEase(store, layer, start, it) },
            onEnd = { store.endGesture() },
            onDismiss = { paramsPrompt = false },
        )
    }

    if (repeatPrompt && graphMode == 0 && ease.interp == Interp.REPEAT) {
        val label = stringResource(R.string.curve_repeat_easing_title)
        RepeatEaseSheet(
            ease = ease,
            onApply = { next ->
                if (next != ease.repeat()) setCurve(label, next)
                repeatPrompt = false
            },
            onDismiss = { repeatPrompt = false },
        )
    }

    if (exactPrompt) {
        val h = ease.handles()
        NumberFieldsDialog(
            title = stringResource(R.string.f10_exact_handles),
            labels = listOf("x1", "y1", "x2", "y2"),
            initial = floatArrayOf(h[0], h[1], h[2], h[3]),
            tagPrefix = "curve.exact",
            onApply = { v -> setCurve("alças exatas", exactBezier(v)) },
            onDismiss = { exactPrompt = false },
        )
    }
    if (springPrompt) {
        val elastic = ease.interp == Interp.ELASTIC
        var kind by remember { mutableStateOf(if (elastic) 1 else 0) }
        val bounceRef = if (ease.interp == Interp.BOUNCE) ease else Ease(Interp.BOUNCE, 3f / 8f, .5f, 1f, -10f)
        val elasticRef = if (elastic) ease else Ease(Interp.ELASTIC, 3f / 8f, .5f, 1f, EASE_PARAM_MARKER)
        NumberFieldsDialog(
            title = stringResource(R.string.f10_spring),
            labels = listOf(stringResource(R.string.f10_spring_count),
                stringResource(if (kind == 0) R.string.f10_spring_bounce_strength else R.string.f10_spring_damping)),
            initial = if (kind == 0) floatArrayOf(bounceRef.bounceHops, bounceRef.bounceStrength * 100f)
                else floatArrayOf(elasticRef.elasticTurns, elasticRef.elasticDamping * 100f),
            tagPrefix = "curve.spring",
            header = {
                androidx.compose.foundation.layout.Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    com.aurea.aurea.home.FilterChip(stringResource(R.string.f10_spring_bounce), kind == 0, "curve.spring.bounce") { kind = 0 }
                    com.aurea.aurea.home.FilterChip(stringResource(R.string.f10_spring_elastic), kind == 1, "curve.spring.elastic") { kind = 1 }
                }
            },
            onApply = { v ->
                val count = v[0].coerceIn(1f, 8f)
                val amount = (v[1] / 100f)
                setCurve("quique exato", if (kind == 0) bounceRef.bounce(count, amount.coerceIn(.1f, .9f))
                    else elasticRef.elastic(count, amount.coerceIn(0f, 1f)))
            },
            onDismiss = { springPrompt = false },
        )
    }

    if (temporalPrompt) {
        TemporalEaseDialog(
            ease = ease,
            seconds = (end.time - start.time) / (store.project.fps.takeIf { it > 0f } ?: 30f),
            delta = end.value - start.value,
            onApply = { setCurve("velocidade e influência", bez(it[0], it[1], it[2], it[3])) },
            onDismiss = { temporalPrompt = false },
        )
    }

    if (savePrompt) {
        AureaNamePrompt(
            title = stringResource(R.string.panel_salvar_curva_como_preset),
            initial = stringResource(nameOf(ease)),
            onConfirm = { name ->
                // A interpolação vai como está (nomeada, reta, manter ou bézier com as alças).
                val v = curvePresetValues(ease)
                store.savePreset(com.aurea.aurea.presets.PresetKind.Curve, name, store.curvePresetJson(name, v[0].toInt(), v[1], v[2], v[3], v[4], v[5].toInt()))
            },
            onDismiss = { savePrompt = false },
        )
    }
}

/** A curva já está do lado "invertido" (o ⇄ fica aceso): bézier que começa rápido, ou parâmetro de sentido. */
/** Velocidade (unidades por segundo) e influência (%) do trecho, como no After Effects. A conta é do motor. */
@Composable
private fun TemporalEaseDialog(ease: Ease, seconds: Float, delta: Float, onApply: (FloatArray) -> Unit, onDismiss: () -> Unit) {
    val initial = remember(ease, seconds, delta) {
        val h = ease.handles()
        FloatArray(4).also { com.aurea.aurea.engine.AureaEngine.nativeTemporalEase(false, h[0], h[1], h[2], h[3], seconds, delta, it) }
    }
    val fields = remember(initial) { initial.map { mutableStateOf(String.format(java.util.Locale.US, "%.2f", it)) } }
    val labels = listOf(R.string.om_curve_speed_out, R.string.om_curve_influence_out, R.string.om_curve_speed_in, R.string.om_curve_influence_in)
    com.aurea.aurea.ui.ds.AureaAlert(
        title = stringResource(R.string.om_curve_temporal),
        onConfirm = {
            val v = FloatArray(4) { i -> fields[i].value.replace(',', '.').toFloatOrNull() ?: initial[i] }
            val handles = FloatArray(4)
            if (com.aurea.aurea.engine.AureaEngine.nativeTemporalEase(true, v[0], v[1], v[2], v[3], seconds, delta, handles)) onApply(handles)
        },
        onDismiss = onDismiss,
        extra = {
            Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
                labels.forEachIndexed { i, label ->
                    Text(stringResource(label), style = AureaType.Base.merge(TextStyle(fontSize = 13.sp, color = AureaColors.Muted)))
                    com.aurea.aurea.ui.ds.AureaDialogField(
                        value = fields[i].value,
                        onValueChange = { fields[i].value = it },
                        keyboardOptions = androidx.compose.foundation.text.KeyboardOptions(
                            keyboardType = androidx.compose.ui.text.input.KeyboardType.Decimal,
                            imeAction = androidx.compose.ui.text.input.ImeAction.Next,
                        ),
                        tag = "curve.temporal.$i",
                    )
                }
            }
        },
    )
}

/** 1.2.0 (F10): bézier das alças digitadas (x preso em 0..1, como no arrasto; y livre em −1..2). */
internal fun exactBezier(v: FloatArray): Ease =
    bez(v[0].coerceIn(0f, 1f), v[1].coerceIn(-1f, 2f), v[2].coerceIn(0f, 1f), v[3].coerceIn(-1f, 2f))

/** 1.2.0 (F10): diálogo de números (vírgula ou ponto), com um cabeçalho opcional. */
@Composable
private fun NumberFieldsDialog(
    title: String,
    labels: List<String>,
    initial: FloatArray,
    tagPrefix: String,
    header: (@Composable () -> Unit)? = null,
    onApply: (FloatArray) -> Unit,
    onDismiss: () -> Unit,
) {
    val fields = remember(initial.toList()) { initial.map { mutableStateOf(String.format(java.util.Locale.US, "%.3f", it).trimEnd('0').trimEnd('.')) } }
    com.aurea.aurea.ui.ds.AureaAlert(
        title = title,
        onConfirm = { onApply(FloatArray(initial.size) { i -> fields[i].value.replace(',', '.').toFloatOrNull()?.takeIf { it.isFinite() } ?: initial[i] }) },
        onDismiss = onDismiss,
        extra = {
            Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
                header?.invoke()
                labels.forEachIndexed { i, label ->
                    Text(label, style = AureaType.Base.merge(TextStyle(fontSize = 13.sp, color = AureaColors.Muted)))
                    com.aurea.aurea.ui.ds.AureaDialogField(
                        value = fields[i].value,
                        onValueChange = { fields[i].value = it },
                        keyboardOptions = androidx.compose.foundation.text.KeyboardOptions(
                            keyboardType = androidx.compose.ui.text.input.KeyboardType.Decimal,
                            imeAction = androidx.compose.ui.text.input.ImeAction.Next,
                        ),
                        tag = "$tagPrefix.$i",
                    )
                }
            }
        },
    )
}

private fun isInvertedEase(e: Ease): Boolean = when (e.interp) {
    Interp.BOUNCE, Interp.ELASTIC, Interp.OVERSHOOT -> e.y2 == EASE_PARAM_MARKER && e.x2 < .5f
    Interp.EASE_OUT -> true
    Interp.BEZIER, Interp.CUSTOM -> e.y1 > e.x1 && e.y2 > e.x2
    else -> false
}

@Composable
private fun CurveDivider() {
    Box(Modifier.width(PanelFrameDefaults.Divider).fillMaxHeight().background(AureaColors.PanelFrameDivider))
}

/** A coluna esquerda do editor (60): ‹ · ◆± · ⇄ · ⋯, células que repartem a altura. */
@Composable
private fun CurveLeftColumn(
    onBack: () -> Unit,
    keyHere: Boolean,
    onKey: () -> Unit,
    invertible: Boolean,
    inverted: Boolean,
    onInvert: () -> Unit,
    menuEntries: List<MenuEntry>,
) {
    var menu by remember { mutableStateOf(false) }
    Column(Modifier.width(PanelFrameDefaults.RailWidth).fillMaxHeight()) {
        CurveCell("curve.back", stringResource(R.string.panel_voltar), onBack) {
            CupertinoIcon(CupertinoGlyph.ChevronLeft, PanelMetrics.RailIcon, AureaColors.RailIconInk)
        }
        CurveCell("curve.keyframe", stringResource(if (keyHere) R.string.panel_tirar_keyframe_daqui else R.string.panel_marcar_keyframe_aqui), onKey) {
            com.aurea.aurea.ui.ds.KeyframeDiamondIcon(
                if (keyHere) com.aurea.aurea.ui.ds.KeyframeLook.KeyHere else com.aurea.aurea.ui.ds.KeyframeLook.Animated,
                enabled = true, modifier = Modifier.size(PanelMetrics.RailIcon),
            )
        }
        CurveCell("curve.reverse", stringResource(R.string.om_curve_reverse), onInvert, enabled = invertible, alpha = if (invertible) 1f else .5f) {
            CupertinoIcon(CupertinoGlyph.ArrowRightArrowLeft, PanelMetrics.RailIcon, if (inverted) AureaColors.Accent else AureaColors.RailIconInk)
        }
        Box(Modifier.weight(1f).fillMaxWidth()) {
            val more = stringResource(R.string.editor_mais)
            Box(
                Modifier.fillMaxSize().testTag("curve.menu").semantics { contentDescription = more }.tocavel(shrink = 1f) { menu = true },
                contentAlignment = Alignment.Center,
            ) { CupertinoIcon(CupertinoGlyph.Ellipsis, PanelMetrics.RailIcon, AureaColors.RailIconInk) }
            AnchoredMenu(expanded = menu, onDismiss = { menu = false }, entries = menuEntries, tag = "curve.menu.list")
        }
    }
}

@Composable
private fun ColumnScope.CurveCell(
    tag: String,
    label: String,
    onClick: () -> Unit,
    enabled: Boolean = true,
    alpha: Float = 1f,
    content: @Composable () -> Unit,
) {
    Box(
        Modifier.weight(1f).fillMaxWidth().testTag(tag)
            .semantics { contentDescription = label }
            .tocavel(enabled = enabled, shrink = 1f, onClick = onClick)
            .alpha(alpha),
        contentAlignment = Alignment.Center,
    ) { content() }
}

/** ◀ trecho anterior · rótulo (9, 50 %) · trecho seguinte ▶, na base do gráfico (LTR). */
@Composable
private fun CurveSegmentBar(
    modifier: Modifier,
    /** Ao lado do trilho: o ajuste e de quanto a quanto ele vai, na mesma linha da troca de trecho. */
    head: Pair<String, String?>? = null,
    before: Boolean,
    after: Boolean,
    label: String,
    powered: Boolean,
    onPower: () -> Unit,
    /** Repetir (suavização) ou, 1.1.5, os parâmetros da curva: o rótulo vira botão em destaque. */
    onEdit: (() -> Unit)?,
    editTag: String,
    editDescription: String?,
    onJump: (Int) -> Unit,
) {
    val previousLabel = stringResource(R.string.om_curve_prev)
    val nextLabel = stringResource(R.string.om_curve_next)
    if (head != null) {
        Row(modifier.fillMaxWidth().height(40.dp).padding(start = 8.dp), verticalAlignment = Alignment.CenterVertically) {
            Text(head.first, maxLines = 1, overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(1f).testTag("curve.trail.name"),
                style = AureaType.Base.merge(TextStyle(fontSize = 14.sp, fontWeight = FontWeight.W700, color = AureaColors.Text)))
            KeepLtr {
                Row(verticalAlignment = Alignment.CenterVertically) {
                    Box(Modifier.size(40.dp).testTag("curve.prev").semantics { contentDescription = previousLabel }.tocavel(enabled = before) { onJump(-1) },
                        contentAlignment = Alignment.Center) {
                        CupertinoIcon(CupertinoGlyph.ChevronLeft, 14.dp, if (before) AureaColors.Text else AureaColors.Disabled)
                    }
                    Text(if (onEdit != null) label else head.second ?: label, maxLines = 1, overflow = TextOverflow.Ellipsis,
                        modifier = Modifier.widthIn(max = 170.dp).testTag(if (onEdit == null) "curve.power" else editTag)
                            .semantics { contentDescription = editDescription ?: label }
                            .tocavel(enabled = powered || onEdit != null, shrink = 1f, onClick = onEdit ?: onPower).padding(vertical = 10.dp),
                        style = AureaType.Base.merge(TextStyle(fontSize = 13.sp, fontWeight = FontWeight.W500, fontFeatureSettings = "tnum",
                            color = if (onEdit == null) AureaColors.Muted else CurveGreen, textAlign = TextAlign.Center)))
                    Box(Modifier.size(40.dp).testTag("curve.next").semantics { contentDescription = nextLabel }.tocavel(enabled = after) { onJump(1) },
                        contentAlignment = Alignment.Center) {
                        CupertinoIcon(CupertinoGlyph.ChevronRight, 14.dp, if (after) AureaColors.Text else AureaColors.Disabled)
                    }
                }
            }
        }
        return
    }
    // 0.3.4 painéis: faixa de 44 (antes 40), setas 18 e rótulo 12 (antes 9).
    Row(modifier.fillMaxWidth().height(PanelMetrics.Touch), verticalAlignment = Alignment.CenterVertically) {
        // 1.0.8 visual minimalista: setas finas de 14 a 60 % e rótulo 12 a 60 %, sem caixa.
        Box(Modifier.size(44.dp, PanelMetrics.Touch).testTag("curve.prev").semantics { contentDescription = previousLabel }.tocavel(enabled = before) { onJump(-1) },
            contentAlignment = Alignment.Center) {
            CupertinoIcon(CupertinoGlyph.ChevronLeft, 14.dp, if (before) AureaColors.Text.copy(alpha = .6f) else AureaColors.Disabled)
        }
        // A curva do trecho; tocar troca a força (×1 → ×2 → ×3) — extra do AUREA.
        Text(
            label,
            maxLines = 1,
            overflow = TextOverflow.Ellipsis,
            modifier = Modifier.weight(1f).testTag(if (onEdit == null) "curve.power" else editTag)
                .then(if (onEdit != null && editDescription != null) Modifier.semantics { contentDescription = editDescription } else Modifier)
                .tocavel(enabled = powered || onEdit != null, shrink = 1f, onClick = onEdit ?: onPower).padding(vertical = 12.dp),
            style = AureaType.Base.merge(TextStyle(fontSize = PanelMetrics.Note, fontWeight = FontWeight.W500,
                color = if (onEdit == null) Color.White.copy(alpha = .6f) else CurveGreen, textAlign = TextAlign.Center)),
        )
        Box(Modifier.size(44.dp, PanelMetrics.Touch).testTag("curve.next").semantics { contentDescription = nextLabel }.tocavel(enabled = after) { onJump(1) },
            contentAlignment = Alignment.Center) {
            CupertinoIcon(CupertinoGlyph.ChevronRight, 14.dp, if (after) AureaColors.Text.copy(alpha = .6f) else AureaColors.Disabled)
        }
    }
}

/**
 * A coluna de presets (48, 4 vagas do grupo ativo). 1.0.8 visual minimalista:
 * sem fundo; só a acesa ganha a pílula em destaque a 22 % com contorno fino.
 */
@Composable
private fun CurvePresetColumn(category: CurveCategory, ease: Ease, enabled: Boolean, onPick: (CurveSlot) -> Unit) {
    Column(Modifier.width(PanelMetrics.CurveColumn).fillMaxHeight()) {
        curveSlots(category).forEachIndexed { i, slot ->
            if (slot == null) {
                Spacer(Modifier.weight(1f).fillMaxWidth())
            } else {
                val active = curveSlotActive(ease, slot.ease)
                val name = stringResource(slot.name)
                val points = remember(slot.ease) { engineEaseSamples(slot.ease, 49) ?: FloatArray(49) { slot.ease.transform(it / 48f) } }
                Box(
                    Modifier.weight(1f).fillMaxWidth().testTag("curve.slot.$i")
                        .semantics { contentDescription = name; selected = active }
                        .tocavel(enabled = enabled, shrink = 1f) { onPick(slot) }
                        .alpha(if (enabled) 1f else .25f)
                        .padding(horizontal = 6.dp, vertical = 4.dp)
                        .curvePick(active),
                    contentAlignment = Alignment.Center,
                ) {
                    CurveThumb(slot.ease, points, if (active) CurveGreen else AureaColors.RailIconInk)
                }
            }
        }
    }
}

private fun curveCategoryName(c: CurveCategory): Int = when (c) {
    CurveCategory.Curves -> R.string.om_curve_cat_curves
    CurveCategory.Bounces -> R.string.om_curve_cat_bounces
    CurveCategory.Loops -> R.string.om_curve_cat_loops
    CurveCategory.Steps -> R.string.om_curve_cat_steps
    CurveCategory.Free -> R.string.curve_free_category
}

/** Edição: ◆ · copiar · colar · inverter · ⋯ (o menu inteiro do editor), numa faixa de 44. */
@Composable
private fun StudioCurveTools(keyHere: Boolean, onKey: () -> Unit, invertible: Boolean, onInvert: () -> Unit, entries: List<MenuEntry>) {
    var menu by remember { mutableStateOf(false) }
    fun entry(tag: String) = entries.filterIsInstance<MenuEntry.Item>().first { it.tag == tag }
    Row(Modifier.fillMaxWidth().height(PanelMetrics.Touch), horizontalArrangement = Arrangement.SpaceEvenly, verticalAlignment = Alignment.CenterVertically) {
        StudioCurveButton("curve.keyframe", stringResource(if (keyHere) R.string.panel_tirar_keyframe_daqui else R.string.panel_marcar_keyframe_aqui), true, onKey) {
            com.aurea.aurea.ui.ds.KeyframeDiamondIcon(
                if (keyHere) com.aurea.aurea.ui.ds.KeyframeLook.KeyHere else com.aurea.aurea.ui.ds.KeyframeLook.Animated, enabled = true)
        }
        listOf(entry("curve.copy"), entry("curve.paste")).forEach { e ->
            StudioCurveButton(e.tag.orEmpty(), e.label, e.enabled, e.onClick) {
                CupertinoIcon(e.glyph ?: CupertinoGlyph.DocOnDoc, 20.dp, AureaColors.RailIconInk)
            }
        }
        StudioCurveButton("curve.reverse", stringResource(R.string.om_curve_reverse), invertible, onInvert) {
            CupertinoIcon(CupertinoGlyph.ArrowRightArrowLeft, 20.dp, AureaColors.RailIconInk)
        }
        Box {
            StudioCurveButton("curve.menu", stringResource(R.string.editor_mais), true, { menu = true }) {
                CupertinoIcon(CupertinoGlyph.Ellipsis, 20.dp, AureaColors.RailIconInk)
            }
            AnchoredMenu(expanded = menu, onDismiss = { menu = false }, entries = entries, tag = "curve.menu.list")
        }
    }
}

@Composable
private fun StudioCurveButton(tag: String, label: String, enabled: Boolean, onClick: () -> Unit, content: @Composable () -> Unit) {
    Box(Modifier.size(48.dp, PanelMetrics.Touch).testTag(tag).semantics { contentDescription = label }
        .tocavel(enabled = enabled, shrink = .92f, onClick = onClick).alpha(if (enabled) 1f else .25f), contentAlignment = Alignment.Center) { content() }
}

private val CurveCopyTags = setOf("curve.copy", "curve.paste", "curve.pasteAll")

/** O nome da propriedade animada; nulo = o título comum. Par do iOS: `trailTransformName`. */
private fun curveTransformName(property: Int): Int? = when (property) {
    in 0..2 -> R.string.tl_position
    in 3..5 -> R.string.tl_scale
    in 6..8 -> R.string.tl_rotation
    in 9..11 -> R.string.tl_anchor
    com.aurea.aurea.engine.TrackProperty.OPACITY -> R.string.tl_opacity
    13, 14 -> R.string.tl_skew
    else -> null
}

/** O ajuste desta curva e de quanto a quanto ele vai no trecho. */
@Composable
private fun curveTrailHead(store: EditorStore, start: KeyframeRow, end: KeyframeRow): Pair<String, String?> {
    val slot = if (start.property == com.aurea.aurea.engine.TrackProperty.EFFECT_PARAM)
        store.paramOf(start.effectIndex, start.paramIndex / 4)?.let { ParamSlot.of(it) } else null
    val d = slot?.let { paramDisplay(store.typeOf(start.effectIndex), it) }
    val range = if (slot == null || d == null || slot.type == ParamType.BOOL || slot.type == ParamType.ENUM || slot.type == ParamType.COLOR) null
        else listOf(start.value, end.value).joinToString(" – ") {
            com.aurea.aurea.ui.ds.comUnidade(com.aurea.aurea.ui.ds.numeroPtBr(d.toDisplay(it), d.decimals), d.suffix)
        }
    return (d?.label() ?: stringResource(curveTransformName(start.property) ?: R.string.panel_easing_curve)) to range
}

/** As mesmas curvas de sempre, deitadas: os grupos em palavras e, embaixo, cada curva com desenho e nome (as salvas entram em Curvas). */
@Composable
private fun CurveTrailPresets(
    category: CurveCategory, ease: Ease, onlyBezier: Boolean,
    saved: List<Pair<com.aurea.aurea.presets.PresetEntry, Ease>>,
    onCategory: (CurveCategory) -> Unit, onPick: (CurveCategory, Ease) -> Unit,
) {
    val groups = CurveCategory.entries.filter { !onlyBezier || it == CurveCategory.Curves }
    if (groups.size > 1) com.aurea.aurea.ui.ds.MinTabs(
        groups.map { com.aurea.aurea.ui.ds.MinTab(it.tag, stringResource(curveCategoryName(it)), "curve.category.${it.tag}") },
        category.tag, { id -> groups.firstOrNull { it.tag == id }?.let(onCategory) }, size = 13f, height = 36.dp, edge = 0.dp)
    val slots = curveSlots(category).filterNotNull()
    val options = slots.map { stringResource(it.name) to it.ease } +
        (if (category == CurveCategory.Curves) (StandardCurves.map { (name, e) -> stringResource(name) to e } + saved.map { (entry, e) -> entry.name to e })
            .filter { (_, e) -> slots.none { it.ease.same(e) } } else emptyList())
    val enabled = !onlyBezier || category == CurveCategory.Curves
    Row(Modifier.fillMaxWidth().horizontalScroll(rememberScrollState()).padding(bottom = 6.dp)) {
        options.forEachIndexed { i, (name, e) ->
            val active = curveSlotActive(ease, e)
            val points = remember(e) { engineEaseSamples(e, 49) ?: FloatArray(49) { e.transform(it / 48f) } }
            Column(Modifier.widthIn(min = 66.dp).height(56.dp).testTag("curve.slot.$i").semantics(mergeDescendants = true) { selected = active }
                .tocavel(enabled = enabled, shrink = .96f) { onPick(category, e) }.padding(horizontal = 8.dp), horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.Center) {
                CurveThumb(e, points, if (active) AureaColors.Text else AureaColors.Muted)
                Text(name, maxLines = 1, overflow = TextOverflow.Ellipsis, style = com.aurea.aurea.ui.ds.minText(active, 11f))
                Spacer(Modifier.height(3.dp))
                com.aurea.aurea.ui.ds.MinDot(active)
            }
        }
    }
}

/** Edição: as categorias em fichas e, embaixo, a lista de curvas com desenho e nome (as salvas entram em Curvas). */
@Composable
private fun StudioCurveList(
    category: CurveCategory,
    ease: Ease,
    onlyBezier: Boolean,
    saved: List<Pair<com.aurea.aurea.presets.PresetEntry, Ease>>,
    onCategory: (CurveCategory) -> Unit,
    onPick: (CurveCategory, Ease) -> Unit,
) {
    Row(Modifier.fillMaxWidth().height(40.dp).horizontalScroll(rememberScrollState()).padding(horizontal = 8.dp),
        horizontalArrangement = Arrangement.spacedBy(4.dp), verticalAlignment = Alignment.CenterVertically) {
        CurveCategory.entries.forEach { c ->
            val active = c == category
            val off = onlyBezier && c != CurveCategory.Curves
            Box(Modifier.height(40.dp).testTag("curve.category.${c.tag}").semantics { selected = active; if (off) disabled() }
                .tocavel(enabled = !off, shrink = .96f) { onCategory(c) }.alpha(if (off) .25f else 1f).padding(horizontal = 10.dp), contentAlignment = Alignment.Center) {
                Text(stringResource(curveCategoryName(c)), maxLines = 1, style = AureaType.Base.merge(TextStyle(fontSize = 13.sp,
                    fontWeight = FontWeight.W600, color = if (active) AureaColors.Accent else AureaColors.Muted)))
            }
        }
    }
    val options = curveSlots(category).filterNotNull().map { stringResource(it.name) to it.ease } +
        (if (category == CurveCategory.Curves) StandardCurves.map { (name, e) -> stringResource(name) to e } + saved.map { (entry, e) -> entry.name to e } else emptyList())
    Row(Modifier.fillMaxWidth().horizontalScroll(rememberScrollState()).padding(horizontal = 8.dp, vertical = 4.dp),
        horizontalArrangement = Arrangement.spacedBy(6.dp)) {
        options.forEachIndexed { i, (name, e) ->
            val active = curveSlotActive(ease, e)
            val enabled = !onlyBezier || category == CurveCategory.Curves
            val points = remember(e) { engineEaseSamples(e, 49) ?: FloatArray(49) { e.transform(it / 48f) } }
            Column(Modifier.width(72.dp).testTag("curve.slot.$i").semantics(mergeDescendants = true) { selected = active }
                .tocavel(enabled = enabled, shrink = .96f) { onPick(category, e) }.curvePick(active).padding(vertical = 6.dp, horizontal = 4.dp),
                horizontalAlignment = Alignment.CenterHorizontally) {
                CurveThumb(e, points, if (active) CurveGreen else AureaColors.RailIconInk)
                Text(name, maxLines = 1, overflow = TextOverflow.Ellipsis, style = AureaType.Base.merge(TextStyle(fontSize = 11.sp, color = AureaColors.Text)))
            }
        }
    }
}

/** A coluna de grupos (48): sem fundo; o ativo com a mesma pílula das vagas (1.0.8 visual minimalista). */
@Composable
private fun CurveGroupColumn(category: CurveCategory, onlyBezier: Boolean, onPick: (CurveCategory) -> Unit) {
    Column(Modifier.width(PanelMetrics.CurveColumn).fillMaxHeight()) {
        CurveCategory.entries.forEach { c ->
            val active = c == category
            val off = onlyBezier && c != CurveCategory.Curves
            val name = stringResource(curveCategoryName(c))
            // A Livre mostra o suave com os pontos (o ícone de "curva editável").
            val first = (if (c == CurveCategory.Free) curveSlots(c).getOrNull(1)?.ease else curveSlots(c).first()?.ease)
                ?: Ease(Interp.LINEAR, 0f, 0f, 1f, 1f)
            val points = remember(c) { engineEaseSamples(first, 49) ?: FloatArray(49) { first.transform(it / 48f) } }
            Box(
                Modifier.weight(1f).fillMaxWidth().testTag("curve.category.${c.tag}")
                    .semantics {
                        contentDescription = name
                        selected = active
                        if (off) disabled()
                    }
                    .tocavel(enabled = !off, shrink = 1f) { onPick(c) }
                    .alpha(if (off) .25f else 1f)
                    .padding(horizontal = 6.dp, vertical = 4.dp)
                    .curvePick(active),
                contentAlignment = Alignment.Center,
            ) {
                CurveThumb(first, points, if (active) CurveGreen else AureaColors.RailIconInk, dots = c == CurveCategory.Free)
            }
        }
    }
}

/** A pílula da vaga/grupo aceso: destaque a 22 % e contorno fino; o resto transparente. */
private fun Modifier.curvePick(active: Boolean): Modifier =
    if (!active) this
    else this
        .clip(RoundedCornerShape(FxRow.Soft))
        .background(AureaColors.FxSegmentPick)
        .border(1.dp, AureaColors.FxPickLine, RoundedCornerShape(FxRow.Soft))

/** A miniatura de uma curva (o motor amostra), na faixa que cabe o *overshoot*. */
@Composable
private fun CurveThumb(ease: Ease, points: FloatArray, color: Color, dots: Boolean = false) {
    Canvas(Modifier.size(PanelMetrics.CurveThumb)) {
        val (lo, hi) = easeRange(ease, points)
        val pad = 3.dp.toPx()
        val w = size.width - 2 * pad
        val h = size.height - 2 * pad
        val path = Path()
        if (dots) {
            // Os pontos da curva livre: pontas e meio.
            for (t in floatArrayOf(0f, .5f, 1f)) {
                val v = easeSampleAt(points, t)
                drawCircle(color, 2.dp.toPx(), Offset(pad + t * w, pad + h - (v - lo) / (hi - lo) * h))
            }
        }
        // Com o retorno suave a curva é contínua: a amostra do motor (sem os cortes).
        if (ease.interp == Interp.REPEAT && ease.repeatReturn <= 0f) {
            path.addRepeatCycles(ease) { x, y -> Offset(pad + x * w, pad + h - (y - lo) / (hi - lo) * h) }
        } else {
            points.forEachIndexed { i, v ->
                val x = pad + w * i / (points.size - 1)
                val y = pad + h - (v - lo) / (hi - lo) * h
                if (i == 0) path.moveTo(x, y) else path.lineTo(x, y)
            }
        }
        drawPath(path, color, style = Stroke(1.5.dp.toPx(), cap = StrokeCap.Round))
    }
}

/**
 * O GRÁFICO DA CURVA (`EasingCurveView` da referência): margem de 15 dp. 1.0.8
 * visual minimalista: grade discreta 4 × 4 (branco 6 %), curva de 2,5 dp com o
 * degradê do slider (destaque 70 % → 100 %), pontas = ponto de 6 dp, linhas das
 * alças de 1,5 dp em destaque a 60 %, alças = círculo branco de 14 dp com sombra
 * macia e halo de 26 dp (destaque 18 %) no dedo; cabeçote tracejado fino a 35 %.
 * O toque pega a alça MAIS PERTO e o arrasto é RELATIVO (posição de partida +
 * deslocamento); começar e soltar = um desfazer.
 *
 * 1.1.5 (dono: "a gente move e ele só pula... tenho que mover e deixar do jeito
 * que eu quero"): nas curvas sem alças (Quique, Quique em loop, Elástico,
 * Repetir...) arrastar NÃO mexe mais em parâmetros em degraus. A 1ª puxada
 * converte a curva em pontos livres com a MESMA forma (`free_ease_from_curve`),
 * pega o ponto mais perto do dedo (ou põe um em cima da curva ali) e ele segue o
 * dedo sem encaixe; ao soltar fica onde a pessoa deixou (o trecho vira Livre).
 */
@Composable
internal fun CurveGraph(
    ease: Ease,
    samples: FloatArray?,
    progress: () -> Float?,
    overshoot: Boolean,
    onBegin: () -> Unit,
    onChange: (Ease) -> Unit,
    onEnd: () -> Unit,
    description: String,
    onFreeBegin: () -> Unit,
    onFreeChange: (FloatArray) -> Unit,
    onFreeEnd: () -> Unit,
) {
    var activeRange by remember { mutableStateOf<Pair<Float, Float>?>(null) }
    /** A alça no dedo (0 saída, 1 chegada, −1 nenhuma): cresce 1,2×. */
    var activeHandle by remember { mutableIntStateOf(-1) }
    /** A alça de parâmetros no dedo (A, B): anda com ele mesmo nas curvas de quantidade inteira. */
    var paramPoint by remember { mutableStateOf<Offset?>(null) }
    /** A curva livre no dedo (a conversão do 1º arrasto) e o ponto dela que anda. */
    var draft by remember { mutableStateOf<FloatArray?>(null) }
    var draftIndex by remember { mutableIntStateOf(-1) }
    val draftSamples = remember(draft) { draft?.let { freeEaseSamples(it) } }
    // Na Cíclica a alça da ponta (suave ou reta) mora acima da curva.
    val fitted = remember(ease, samples) { easeRange(ease, samples).let { if (ease.interp == Interp.CYCLIC) it.first to it.second + .25f else it } }
    val yMin = activeRange?.first ?: fitted.first
    val yMax = activeRange?.second ?: fitted.second
    val current by rememberUpdatedState(ease)
    val range by rememberUpdatedState(Pair(yMin, yMax))
    val allow by rememberUpdatedState(overshoot)
    val begin by rememberUpdatedState(onBegin)
    val change by rememberUpdatedState(onChange)
    val end by rememberUpdatedState(onEnd)
    val freeBegin by rememberUpdatedState(onFreeBegin)
    val freeChange by rememberUpdatedState(onFreeChange)
    val freeEnd by rememberUpdatedState(onFreeEnd)
    val green = CurveGreen
    Box(
        Modifier
            .fillMaxSize()
            .testTag("curve.easingGraph")
            .semantics { if (!ease.hasHandles) contentDescription = description }
            .pointerInput(Unit) {
                awaitEachGesture {
                    val down = awaitFirstDown()
                    val e0 = current
                    if (size.width <= 0 || size.height <= 0) return@awaitEachGesture
                    if (e0.interp == Interp.CYCLIC) {
                        val inset0 = CURVE_INSET.toPx()
                        val w0 = max(1f, size.width - 2 * inset0)
                        val h0 = max(1f, size.height - 2 * inset0)
                        val (lo0, hi0) = range
                        val knobs = cyclicKnobs(e0)
                        val dist = FloatArray(4) { i ->
                            (down.position - Offset(inset0 + knobs[i * 2] * w0, inset0 + (1f - (knobs[i * 2 + 1] - lo0) / (hi0 - lo0)) * h0)).getDistance()
                        }
                        down.consume()
                        var knob = pickCyclicKnob(dist, null, 16.dp.toPx())
                        activeHandle = knob
                        var began = false
                        var from = down.position
                        var sent = e0
                        try {
                            while (true) {
                                val ev = awaitPointerEvent()
                                val ch = ev.changes.firstOrNull { it.id == down.id } ?: break
                                if (!ch.pressed) break
                                ch.consume()
                                if (!began) {
                                    val m = ch.position - down.position
                                    if (m.getDistance() < viewConfiguration.touchSlop) continue
                                    began = true
                                    knob = pickCyclicKnob(dist, abs(m.y) > abs(m.x), 16.dp.toPx())
                                    activeHandle = knob
                                    from = ch.position
                                    begin()
                                }
                                val d = ch.position - from
                                val next = dragCyclic(e0, knob, d.x / w0, -d.y / h0 * (hi0 - lo0), 4.dp.toPx() / w0)
                                if (next != sent) { sent = next; change(next) }
                            }
                        } finally {
                            activeHandle = -1
                            if (began) end()
                        }
                        return@awaitEachGesture
                    }
                    if (!e0.hasHandles && e0.isParametric) {
                        // Arrasto RELATIVO na alça de parâmetros (horizontal A, vertical B).
                        val inset0 = CURVE_INSET.toPx()
                        val w0 = max(1f, size.width - 2 * inset0)
                        val h0 = max(1f, size.height - 2 * inset0)
                        val a0 = e0.paramA()
                        val b0 = e0.paramB()
                        down.consume()
                        activeHandle = 0
                        var began = false
                        var from = down.position
                        var sent = e0
                        try {
                            while (true) {
                                val ev = awaitPointerEvent()
                                val ch = ev.changes.firstOrNull { it.id == down.id } ?: break
                                if (!ch.pressed) break
                                ch.consume()
                                if (!began) {
                                    if ((ch.position - down.position).getDistance() < viewConfiguration.touchSlop) continue
                                    began = true
                                    from = ch.position   // sem o salto da folga do toque
                                    begin()
                                }
                                val d = ch.position - from
                                val a = (a0 + d.x / (w0 * PARAM_SPAN)).coerceIn(0f, 1f)
                                val b = b0?.let { (it - d.y / (h0 * PARAM_SPAN)).coerceIn(0f, 1f) }
                                paramPoint = Offset(a, b ?: .5f)
                                val next = e0.withParams(a, b)
                                if (next != sent) { sent = next; change(next) }
                            }
                        } finally {
                            activeHandle = -1
                            paramPoint = null
                            if (began) end()
                            else if (e0.interp == Interp.RANDOM) {
                                // Toque sem arrastar no Aleatório: sorteia outro desenho.
                                begin()
                                change(e0.random(seed = (((e0.randomSeed * 65535f).toInt() + 7919) % 65536) / 65535f))
                                end()
                            }
                        }
                        return@awaitEachGesture
                    }
                    if (!e0.hasHandles) return@awaitEachGesture
                    val (lo, hi) = range
                    val inset = CURVE_INSET.toPx()
                    val w = max(1f, size.width - 2 * inset)
                    val h = max(1f, size.height - 2 * inset)
                    fun plot(x: Float, y: Float) = Offset(inset + x * w, inset + (1f - (y - lo) / (hi - lo)) * h)
                    val hh = e0.handles()
                    val p1 = plot(hh[0], hh[1])
                    val p2 = plot(hh[2], hh[3])
                    val k0 = plot(0f, 0f)
                    val k1 = plot(1f, 1f)
                    val which = grabHandle(down.position.x, down.position.y, floatArrayOf(p1.x, p1.y, p2.x, p2.y), floatArrayOf(k0.x, k0.y, k1.x, k1.y))
                    down.consume()
                    val first = which == 0
                    val x0 = if (first) hh[0] else hh[2]
                    val y0 = if (first) hh[1] else hh[3]
                    activeHandle = which
                    activeRange = Pair(lo, hi)
                    var began = false
                    var e = Ease(Interp.BEZIER, hh[0], hh[1], hh[2], hh[3], if (e0.isBezier) e0.power else 1)
                    val snap = CURVE_SNAP.toPx()
                    try {
                        while (true) {
                            val ev = awaitPointerEvent()
                            val ch = ev.changes.firstOrNull { it.id == down.id } ?: break
                            if (!ch.pressed) break
                            ch.consume()
                            if (!began) {
                                if ((ch.position - down.position).getDistance() < viewConfiguration.touchSlop) continue
                                began = true
                                begin()
                            }
                            val d = ch.position - down.position
                            val p = dragHandle(x0, y0, d.x, d.y, w, h, lo, hi, snap, allow)
                            if (!p[0].isFinite() || !p[1].isFinite()) continue
                            e = if (first) e.copy(x1 = p[0], y1 = p[1]) else e.copy(x2 = p[0], y2 = p[1])
                            change(e)
                        }
                    } finally {
                        activeRange = null
                        activeHandle = -1
                        if (began) end()
                    }
                }
            },
    ) {
        Canvas(Modifier.fillMaxSize()) {
            val inset = CURVE_INSET.toPx()
            val w = max(1f, size.width - 2 * inset)
            val h = max(1f, size.height - 2 * inset)
            fun pt(x: Float, y: Float) = Offset(inset + x * w, inset + (1f - (y - yMin) / (yMax - yMin)) * h)
            val y0 = pt(0f, 0f).y
            val y1 = pt(0f, 1f).y
            drawGrid(inset, w, h, y1, y0)
            val curve = Path()
            val free = draft
            if (free != null) {
                // A curva livre no dedo: a amostra do motor (sem ele, as bézier dos trechos).
                val values = draftSamples
                if (values != null && values.size >= 2) {
                    values.forEachIndexed { i, v ->
                        val q = pt(i / (values.size - 1f), v)
                        if (i == 0) curve.moveTo(q.x, q.y) else curve.lineTo(q.x, q.y)
                    }
                } else {
                    for (i in 0 until freePointCount(free) - 1) {
                        val a = i * 6
                        val b = (i + 1) * 6
                        val s0 = pt(free[a], free[a + 1])
                        if (i == 0) curve.moveTo(s0.x, s0.y)
                        val c1 = pt(free[a] + free[a + 4], free[a + 1] + free[a + 5])
                        val c2 = pt(free[b] + free[b + 2], free[b + 1] + free[b + 3])
                        val e = pt(free[b], free[b + 1])
                        curve.cubicTo(c1.x, c1.y, c2.x, c2.y, e.x, e.y)
                    }
                }
            } else if (ease.interp == Interp.REPEAT && ease.repeatReturn <= 0f) {
                drawRepeatResets(ease, ::pt)
                curve.addRepeatCycles(ease, ::pt)
            } else if (ease.isBezier && ease.power == 1) {
                val hh = ease.handles()
                val first = pt(0f, 0f)
                val last = pt(1f, 1f)
                val out = pt(hh[0], hh[1])
                val input = pt(hh[2], hh[3])
                curve.moveTo(first.x, first.y)
                curve.cubicTo(out.x, out.y, input.x, input.y, last.x, last.y)
            } else {
                for (i in 0..256) {
                    val t = i / 256f
                    val q = pt(t, samples?.getOrNull(i) ?: ease.transform(t))
                    if (i == 0) curve.moveTo(q.x, q.y) else curve.lineTo(q.x, q.y)
                }
            }
            val p0 = pt(0f, 0f)
            val p1 = pt(1f, 1f)
            if (free == null && ease.hasHandles) {
                val hh = ease.handles()
                val h1 = pt(hh[0], hh[1])
                val h2 = pt(hh[2], hh[3])
                // A linha da marca até a alça: fina, em destaque a 60 %.
                drawLine(green.copy(alpha = .6f), p0, h1, 1.5.dp.toPx(), StrokeCap.Round)
                drawLine(green.copy(alpha = .6f), p1, h2, 1.5.dp.toPx(), StrokeCap.Round)
            }
            // A curva com o degradê do slider (70 % → 100 %).
            val ink = Brush.linearGradient(listOf(green.copy(alpha = .7f), green), p0, p1)
            drawPath(curve, ink, style = Stroke(2.5.dp.toPx(), cap = StrokeCap.Round, join = StrokeJoin.Round))
            drawCircle(green, 3.dp.toPx(), p0)
            drawCircle(green, 3.dp.toPx(), p1)
            if (free == null && ease.interp == Interp.CYCLIC) {
                val k = cyclicKnobs(ease)
                val at = List(4) { pt(k[it * 2], k[it * 2 + 1]) }
                val line = green.copy(alpha = .6f)
                drawLine(line, p0, at[CYCLIC_DECAY], 1.5.dp.toPx(), StrokeCap.Round)
                drawLine(line, at[CYCLIC_PEAK], at[CYCLIC_SHARP], 1.5.dp.toPx(), StrokeCap.Round)
                val a = 3.5.dp.toPx()
                for (i in 0..3) {
                    drawCurveKnob(at[i], activeHandle == i)
                    val arrow = if (i == CYCLIC_DECAY) Offset(0f, a) else Offset(a, 0f)
                    drawLine(green, at[i] - arrow, at[i] + arrow, 1.5.dp.toPx(), StrokeCap.Round)
                }
            } else if (free == null && !ease.hasHandles && ease.isParametric) {
                // A alça de parâmetros: posição = (A, B) num quadro central do gráfico.
                val c = Offset(inset + (PARAM_MIN + (paramPoint?.x ?: ease.paramA()) * PARAM_SPAN) * w,
                               inset + (1f - (PARAM_MIN + (paramPoint?.y ?: ease.paramB() ?: .5f) * PARAM_SPAN)) * h)
                drawCurveKnob(c, activeHandle == 0)
                // Setas: só horizontal (curva de um parâmetro) ou as duas direções.
                val a = 3.5.dp.toPx()
                drawLine(green, Offset(c.x - a, c.y), Offset(c.x + a, c.y), 1.5.dp.toPx(), StrokeCap.Round)
                if (ease.paramB() != null) drawLine(green, Offset(c.x, c.y - a), Offset(c.x, c.y + a), 1.5.dp.toPx(), StrokeCap.Round)
            }
            if (free != null) {
                // O ponto no dedo (os outros pontos aparecem ao soltar, no gráfico livre).
                val i = draftIndex
                if (i in 1 until freePointCount(free) - 1) drawCurveKnob(pt(free[i * 6], free[i * 6 + 1]), true)
            } else if (ease.hasHandles) {
                val hh = ease.handles()
                for (k in 0..1) drawCurveKnob(if (k == 0) pt(hh[0], hh[1]) else pt(hh[2], hh[3]), activeHandle == k)
            }
        }
        // O cabeçote em camada própria: a linha tracejada fina no instante do trecho.
        Canvas(Modifier.fillMaxSize()) {
            val f = progress() ?: return@Canvas
            val inset = CURVE_INSET.toPx()
            val x = inset + f * max(1f, size.width - 2 * inset)
            drawLine(Color.White.copy(alpha = 0.35f), Offset(x, 0f), Offset(x, size.height),
                1.dp.toPx(), pathEffect = PathEffect.dashPathEffect(floatArrayOf(3.dp.toPx(), 3.dp.toPx())))
        }
    }
}

/** Draws each one-sided limit exactly and leaves the actual discontinuity open. */
private fun Path.addRepeatCycles(ease: Ease, plot: (Float, Float) -> Offset) {
    val cycles = ease.repeatCount
    val controlIn = (1f - ease.repeatEaseIn) / 3f
    val controlOut = 1f - (1f - ease.repeatEaseOut) / 3f
    for (cycle in 0 until cycles) {
        val first = plot(cycle.toFloat() / cycles, 0f)
        val handle1 = plot((cycle + 1f / 3f) / cycles, controlIn)
        val handle2 = plot((cycle + 2f / 3f) / cycles, controlOut)
        val last = plot((cycle + 1f) / cycles, 1f)
        moveTo(first.x, first.y)
        cubicTo(handle1.x, handle1.y, handle2.x, handle2.y, last.x, last.y)
    }
}

private fun DrawScope.drawRepeatResets(ease: Ease, plot: (Float, Float) -> Offset) {
    val resets = PathEffect.dashPathEffect(floatArrayOf(2.dp.toPx(), 3.dp.toPx()))
    for (cycle in 1 until ease.repeatCount) {
        val t = cycle.toFloat() / ease.repeatCount
        drawLine(CurveGreen.copy(alpha = .3f), plot(t, 1f), plot(t, 0f), 1.dp.toPx(), pathEffect = resets)
    }
}

/**
 * A curva do trecho amostrada pelo MOTOR (`sample_keyframe_ease`): o gráfico
 * desenha exatamente o que anima o projeto. Nulo (sem a biblioteca nativa, nos
 * testes JVM) = a mesma conta em Kotlin ([Ease.transform]).
 */
internal fun engineEaseSamples(e: Ease, count: Int = CURVE_SAMPLES): FloatArray? = try {
    val out = FloatArray(count)
    if (com.aurea.aurea.engine.AureaEngine.nativeSampleEase(e.interp, e.x1, e.y1, e.x2, e.y2, e.power, out) == count) out else null
} catch (_: Throwable) { null }

@Composable
private fun RepeatEaseSheet(ease: Ease, onApply: (Ease) -> Unit, onDismiss: () -> Unit) {
    var draft by remember(ease) { mutableStateOf(ease.repeat()) }
    val previewSamples = remember(draft) { if (draft.repeatReturn > 0f) engineEaseSamples(draft) else null }
    AureaModalSheet(onDismiss = onDismiss) {
        Box(Modifier.fillMaxWidth(), contentAlignment = Alignment.TopCenter) {
            Column(Modifier.widthIn(max = 430.dp).fillMaxWidth().verticalScroll(rememberScrollState())
                .padding(horizontal = 20.dp, vertical = 8.dp)) {
                Text(
                    stringResource(R.string.curve_repeat_easing_title),
                    modifier = Modifier.semantics { heading() },
                    style = AureaType.of(19f, FontWeight.SemiBold),
                )
                Canvas(Modifier.padding(vertical = 12.dp).fillMaxWidth().height(96.dp)
                    .clip(RoundedCornerShape(10.dp)).background(AureaColors.CurveGraphBackground)
                    .testTag("curve.repeat.preview")) {
                    val inset = 10.dp.toPx()
                    val w = max(1f, size.width - 2 * inset)
                    val h = max(1f, size.height - 2 * inset)
                    fun pt(x: Float, y: Float) = Offset(inset + x * w, inset + (1f - y) * h)
                    drawGrid(inset, w, h, inset, inset + h)
                    val cycles = Path()
                    if (draft.repeatReturn <= 0f) {
                        drawRepeatResets(draft, ::pt)
                        cycles.addRepeatCycles(draft, ::pt)
                    } else {
                        // Retorno suave: a curva do motor, contínua (o S entre os ciclos).
                        val values = previewSamples ?: FloatArray(CURVE_SAMPLES) { draft.transform(it / (CURVE_SAMPLES - 1f)) }
                        values.forEachIndexed { i, v ->
                            val q = pt(i / (values.size - 1f), v)
                            if (i == 0) cycles.moveTo(q.x, q.y) else cycles.lineTo(q.x, q.y)
                        }
                    }
                    drawPath(cycles, CurveGreen, style = Stroke(2.dp.toPx(), cap = StrokeCap.Round, join = StrokeJoin.Round))
                }
                // 1.1.5: as vezes moram aqui (o arrasto no gráfico agora deixa a curva livre).
                val timesLabel = stringResource(R.string.curve_param_repeats, draft.repeatCount)
                Text(timesLabel, style = AureaType.of(14f, FontWeight.Medium))
                androidx.compose.material3.Slider(
                    value = draft.repeatCount.toFloat(),
                    onValueChange = { v -> roundHalfUp(v).coerceIn(1, 16).let { n -> if (n != draft.repeatCount) draft = draft.repeat(count = n) } },
                    valueRange = 1f..16f,
                    steps = 14,
                    colors = androidx.compose.material3.SliderDefaults.colors(thumbColor = CurveGreen,
                        activeTrackColor = CurveGreen, inactiveTrackColor = CurveRailFill),
                    modifier = Modifier.fillMaxWidth().testTag("curve.repeat.count").semantics {
                        contentDescription = timesLabel
                        stateDescription = timesLabel
                    },
                )
                RepeatEaseSlider(
                    stringResource(R.string.curve_repeat_ease_in), draft.repeatEaseIn, "curve.repeat.easeIn",
                ) { draft = draft.repeat(easeIn = it) }
                RepeatEaseSlider(
                    stringResource(R.string.curve_repeat_ease_out), draft.repeatEaseOut, "curve.repeat.easeOut",
                ) { draft = draft.repeat(easeOut = it) }
                // Retorno suave: a volta entre os ciclos vira um S (sem a queda vertical). Com 1 vez não há volta.
                if (draft.repeatCount > 1) RepeatEaseSlider(
                    stringResource(R.string.curve_repeat_return), draft.repeatReturn, "curve.repeat.return",
                ) { draft = draft.repeat(ret = it) }
                TextButton(onClick = { onApply(draft) }, modifier = Modifier.align(Alignment.End).testTag("curve.repeat.apply")) {
                    Text(stringResource(R.string.common_apply))
                }
            }
        }
    }
}

@Composable
private fun RepeatEaseSlider(label: String, value: Float, tag: String, onChange: (Float) -> Unit) {
    val percent = stringResource(R.string.common_percent, roundHalfUp(value * 100f))
    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween, verticalAlignment = Alignment.CenterVertically) {
        Text(label, style = AureaType.of(14f, FontWeight.Medium))
        Text(percent, style = AureaType.of(13f, color = AureaColors.Muted))
    }
    androidx.compose.material3.Slider(
        value = value,
        onValueChange = onChange,
        colors = androidx.compose.material3.SliderDefaults.colors(thumbColor = CurveGreen,
            activeTrackColor = CurveGreen, inactiveTrackColor = CurveRailFill),
        modifier = Modifier.fillMaxWidth().testTag(tag).semantics {
            contentDescription = label
            stateDescription = percent
        },
    )
}

/**
 * 1.1.5: OS PARÂMETROS da curva (Quique em loop, Quique decrescente, Quique,
 * Elástico, Passar do ponto, Degraus, Vai e volta, Cíclica, Onda, Aleatório).
 * Antes eles mudavam arrastando no gráfico, em degraus ("a gente move e ele só
 * pula"); agora o arrasto no gráfico é livre e os números moram aqui. Cada
 * slider aplica ao vivo (o motor desenha a prévia) e é um desfazer por arrasto.
 */
@Composable
private fun CurveParamsSheet(ease: Ease, onBegin: (String) -> Unit, onChange: (Ease) -> Unit, onEnd: () -> Unit, onDismiss: () -> Unit) {
    val preview = remember(ease) { engineEaseSamples(ease) ?: FloatArray(CURVE_SAMPLES) { ease.transform(it / (CURVE_SAMPLES - 1f)) } }
    AureaModalSheet(onDismiss = onDismiss) {
        Box(Modifier.fillMaxWidth(), contentAlignment = Alignment.TopCenter) {
            Column(Modifier.widthIn(max = 430.dp).fillMaxWidth().verticalScroll(rememberScrollState())
                .padding(horizontal = 20.dp, vertical = 8.dp).testTag("curve.params.sheet")) {
                Text(
                    stringResource(R.string.curve_params_title),
                    modifier = Modifier.semantics { heading() },
                    style = AureaType.of(19f, FontWeight.SemiBold),
                )
                Text(stringResource(nameOf(ease)), style = AureaType.of(13f, color = AureaColors.Muted))
                Canvas(Modifier.padding(vertical = 12.dp).fillMaxWidth().height(96.dp)
                    .clip(RoundedCornerShape(10.dp)).background(AureaColors.CurveGraphBackground)
                    .testTag("curve.params.preview")) {
                    val (lo, hi) = easeRange(ease, preview)
                    val inset = 10.dp.toPx()
                    val w = max(1f, size.width - 2 * inset)
                    val h = max(1f, size.height - 2 * inset)
                    fun pt(x: Float, y: Float) = Offset(inset + x * w, inset + (1f - (y - lo) / (hi - lo)) * h)
                    drawGrid(inset, w, h, pt(0f, 1f).y, pt(0f, 0f).y)
                    val path = Path()
                    preview.forEachIndexed { i, v ->
                        val q = pt(i / (preview.size - 1f), v)
                        if (i == 0) path.moveTo(q.x, q.y) else path.lineTo(q.x, q.y)
                    }
                    drawPath(path, CurveGreen, style = Stroke(2.dp.toPx(), cap = StrokeCap.Round, join = StrokeJoin.Round))
                }
                when (ease.interp) {
                    Interp.BOUNCE_LOOP, Interp.BOUNCE_DECAY -> {
                        CurveCountSlider(stringResource(R.string.curve_param_bounces, ease.bounceLoopCount), ease.bounceLoopCount,
                            1, BOUNCE_LOOP_MAX, 1, "curve.bounceLoop.count", onBegin, onEnd) { onChange(ease.bounceLoop(count = it)) }
                        CurvePercentSlider(stringResource(R.string.curve_param_height), ease.bounceLoopHeight,
                            "curve.bounceLoop.height", onBegin, onEnd) { onChange(ease.bounceLoop(height = it)) }
                        if (ease.interp == Interp.BOUNCE_DECAY) CurvePercentSlider(stringResource(R.string.curve_param_decay),
                            ease.bounceLoopDecay, "curve.bounceLoop.decay", onBegin, onEnd) { onChange(ease.bounceLoop(decay = it)) }
                    }
                    Interp.BOUNCE -> {
                        CurveCountSlider(stringResource(R.string.curve_param_bounces, ease.bounceCount), ease.bounceCount,
                            1, 8, 1, "curve.bounce.count", onBegin, onEnd) { onChange(ease.bounce(count = it)) }
                        CurvePercentSlider(stringResource(R.string.curve_param_strength), (ease.bounceStrength - .1f) / .8f,
                            "curve.bounce.strength", onBegin, onEnd) { onChange(ease.bounce(strength = .1f + it * .8f)) }
                    }
                    Interp.ELASTIC -> {
                        CurveCountSlider(stringResource(R.string.curve_param_oscillations_value, ease.elasticCycles), ease.elasticCycles,
                            1, 8, 1, "curve.elastic.cycles", onBegin, onEnd) { onChange(ease.elastic(cycles = it)) }
                        CurvePercentSlider(stringResource(R.string.curve_param_damping), ease.elasticDamping,
                            "curve.elastic.damping", onBegin, onEnd) { onChange(ease.elastic(damping = it)) }
                    }
                    Interp.OVERSHOOT -> CurvePercentSlider(stringResource(R.string.curve_param_amount), ease.overshootAmount,
                        "curve.overshoot.amount", onBegin, onEnd) { onChange(ease.overshoot(amount = it)) }
                    Interp.STEPS -> CurveCountSlider(stringResource(R.string.curve_param_steps, ease.stepsCount), ease.stepsCount,
                        2, 32, 1, "curve.steps.count", onBegin, onEnd) { onChange(ease.steps(it)) }
                    Interp.PING_PONG -> CurveCountSlider(stringResource(R.string.curve_param_turns, ease.pingPongTurns), ease.pingPongTurns,
                        1, 17, 2, "curve.pingpong.turns", onBegin, onEnd) { onChange(ease.pingPong(it)) }
                    Interp.CYCLIC -> {
                        CurveCountSlider(stringResource(R.string.curve_param_cycles, ease.cyclicCount), ease.cyclicCount,
                            if (ease.cyclicShaped) 1 else 0, if (ease.cyclicShaped) 7 else 8, 1, "curve.cyclic.count", onBegin, onEnd) { onChange(ease.cyclic(it)) }
                        CurvePercentSlider(stringResource(R.string.curve_param_peak), ease.cyclicPeak,
                            "curve.cyclic.peak", onBegin, onEnd) { onChange(ease.cyclicWithPeak(it)) }
                        CurvePercentSlider(stringResource(R.string.curve_param_decay), ease.cyclicDecay,
                            "curve.cyclic.decay", onBegin, onEnd) { onChange(ease.cyclicShape(decay = it)) }
                        CurvePercentSlider(stringResource(R.string.curve_param_sharpness), ease.cyclicSharp,
                            "curve.cyclic.sharp", onBegin, onEnd) { onChange(ease.cyclicShape(sharp = it)) }
                    }
                    Interp.WAVE -> {
                        CurveCountSlider(stringResource(R.string.curve_param_cycles, ease.waveCycles), ease.waveCycles,
                            1, 16, 1, "curve.wave.cycles", onBegin, onEnd) { onChange(ease.wave(cycles = it)) }
                        CurvePercentSlider(stringResource(R.string.curve_param_amplitude), ease.waveAmplitude,
                            "curve.wave.amplitude", onBegin, onEnd) { onChange(ease.wave(amplitude = it)) }
                    }
                    Interp.RANDOM -> {
                        CurveCountSlider(stringResource(R.string.curve_param_steps, ease.randomSteps), ease.randomSteps,
                            2, 32, 1, "curve.random.steps", onBegin, onEnd) { onChange(ease.random(steps = it)) }
                        CurvePercentSlider(stringResource(R.string.curve_param_smooth), ease.randomSmooth,
                            "curve.random.smooth", onBegin, onEnd) { onChange(ease.random(smooth = it)) }
                        TextButton(onClick = {
                            onBegin("aleatorio")
                            onChange(ease.random(seed = (((ease.randomSeed * 65535f).toInt() + 7919) % 65536) / 65535f))
                            onEnd()
                        }, modifier = Modifier.testTag("curve.random.seed")) { Text(stringResource(R.string.curve_param_seed)) }
                    }
                    else -> Unit
                }
                TextButton(onClick = onDismiss, modifier = Modifier.align(Alignment.End).testTag("curve.params.close")) {
                    Text(stringResource(R.string.common_close))
                }
            }
        }
    }
}

/**
 * Um slider de parâmetro da curva: começa um gesto no 1º movimento e fecha ao
 * soltar (um desfazer por arrasto); sair da tela no meio também fecha.
 */
@Composable
private fun CurveParamSliderBase(
    label: String, valueText: String?, value: Float, range: ClosedFloatingPointRange<Float>, steps: Int, tag: String,
    onBegin: (String) -> Unit, onEnd: () -> Unit, onValue: (Float) -> Unit,
) {
    var dragging by remember { mutableStateOf(false) }
    val endNow by rememberUpdatedState(onEnd)
    androidx.compose.runtime.DisposableEffect(Unit) { onDispose { if (dragging) { dragging = false; endNow() } } }
    Row(Modifier.fillMaxWidth().padding(top = 6.dp), horizontalArrangement = Arrangement.SpaceBetween, verticalAlignment = Alignment.CenterVertically) {
        Text(label, style = AureaType.of(14f, FontWeight.Medium))
        if (valueText != null) Text(valueText, style = AureaType.of(13f, color = AureaColors.Muted))
    }
    androidx.compose.material3.Slider(
        value = value.coerceIn(range.start, range.endInclusive),
        onValueChange = { v ->
            if (!dragging) { dragging = true; onBegin("parametro da curva") }
            onValue(v)
        },
        onValueChangeFinished = { if (dragging) { dragging = false; onEnd() } },
        valueRange = range,
        steps = steps,
        colors = androidx.compose.material3.SliderDefaults.colors(thumbColor = CurveGreen,
            activeTrackColor = CurveGreen, inactiveTrackColor = CurveRailFill),
        modifier = Modifier.fillMaxWidth().testTag(tag).semantics {
            contentDescription = label
            stateDescription = valueText ?: label
        },
    )
}

/** Um inteiro da curva (saltos, degraus...): [step] 2 = só ímpares (Vai e volta). */
@Composable
private fun CurveCountSlider(
    label: String, value: Int, min: Int, max: Int, step: Int, tag: String,
    onBegin: (String) -> Unit, onEnd: () -> Unit, onSet: (Int) -> Unit,
) {
    val values = (max - min) / step
    CurveParamSliderBase(label, null, value.toFloat(), min.toFloat()..max.toFloat(), (values - 1).coerceAtLeast(0), tag, onBegin, onEnd) { raw ->
        val n = (min + roundHalfUp((raw - min) / step) * step).coerceIn(min, max)
        if (n != value) onSet(n)
    }
}

/** Uma fração da curva (0..1) mostrada em %. */
@Composable
private fun CurvePercentSlider(label: String, value: Float, tag: String, onBegin: (String) -> Unit, onEnd: () -> Unit, onSet: (Float) -> Unit) {
    val text = stringResource(R.string.common_percent, roundHalfUp(value.coerceIn(0f, 1f) * 100f))
    CurveParamSliderBase(label, text, value, 0f..1f, 0, tag, onBegin, onEnd) { onSet(it.coerceIn(0f, 1f)) }
}

/** Pastilha da fileira de presets (mesmo desenho do botão Bounce), alvo de 40 dp. */
@Composable
private fun CurveChip(label: String, active: Boolean = false, tag: String, onTap: () -> Unit) {
    Box(Modifier.height(PanelMetrics.Touch).testTag(tag).tocavel { onTap() }, contentAlignment = Alignment.Center) {
        Text(
            label, maxLines = 1, overflow = TextOverflow.Ellipsis,
            modifier = Modifier.widthIn(max = 140.dp).clip(RoundedCornerShape(14.dp))
                .background(if (active) CurveGreen.copy(alpha = .18f) else CurveRailFill)
                .border(1.dp, if (active) CurveGreen else Color.White.copy(alpha = .18f), RoundedCornerShape(14.dp))
                .padding(horizontal = 12.dp, vertical = 7.dp),
            style = AureaType.Base.merge(TextStyle(fontSize = PanelMetrics.Label, fontWeight = FontWeight.W600,
                color = if (active) CurveGreen else Color.White)),
        )
    }
}

/** Margem do gráfico da curva (a da referência): as pontas e as alças em 0 / 1 ficam tocáveis. */
private val CURVE_INSET = 15.dp
/** Raio do halo da alça no dedo. */
private val HANDLE_HIT = 28.dp
/** Encaixe da alça nas linhas 0 e 1 (x e y). */
private val CURVE_SNAP = 10.dp

/**
 * A grade (1.0.8 visual minimalista): 4 × 4 na área do gráfico, linhas finas a
 * 6 %, sem borda pesada; 0 e 1 só um tracejado fino a 12 % (com passar do ponto).
 */
private fun DrawScope.drawGrid(inset: Float, w: Float, h: Float, yTop: Float, yBottom: Float) {
    val c = AureaColors.CurveGridLine
    val thin = 1.dp.toPx()
    for (i in 0..4) {
        val x = inset + w * i / 4f
        val y = inset + h * i / 4f
        drawLine(c, Offset(x, inset), Offset(x, inset + h), thin)
        drawLine(c, Offset(inset, y), Offset(inset + w, y), thin)
    }
    val lim = Color.White.copy(alpha = 0.12f)
    val dash = PathEffect.dashPathEffect(floatArrayOf(2.dp.toPx(), 3.dp.toPx()))
    for (py in floatArrayOf(yTop, yBottom)) drawLine(lim, Offset(inset, py), Offset(inset + w, py), thin, pathEffect = dash)
}

/**
 * A alça (1.0.8): círculo branco de 14 dp com sombra macia (18 dp, preto a 25 %,
 * 1 dp abaixo) e, no dedo, halo de 26 dp em destaque a 18 % — o polegar do slider.
 */
private fun DrawScope.drawCurveKnob(c: Offset, held: Boolean) {
    if (held) drawCircle(AureaColors.FxThumbHalo, 13.dp.toPx(), c)
    val shadowR = 9.dp.toPx()
    val shadowC = Offset(c.x, c.y + 1.dp.toPx())
    drawCircle(
        Brush.radialGradient(
            0f to AureaColors.FxThumbShadow,
            0.7f to AureaColors.FxThumbShadow,
            1f to Color.Transparent,
            center = shadowC,
            radius = shadowR,
        ),
        shadowR,
        shadowC,
    )
    drawCircle(Color.White, 7.dp.toPx(), c)
}

/** Instante LOCAL do cabeçote na camada [layer] (o tempo das marcas dela). */
private fun localPlayhead(store: EditorStore, layer: Long): Int? {
    val row = store.editingLayers.firstOrNull { it.id == layer } ?: return null
    return store.playhead - row.startFrame + row.offsetFrames
}

/** Outra camada escolhida: o gráfico passa para a trilha animada dela (a mesma, se houver). */
private fun followGraphLayer(store: EditorStore) {
    val layer = store.primary ?: return
    val current = store.selectedKeyframe
    if (current?.first == layer) return
    val track = graphTrackFor(store.keysForLayer(layer).orEmpty(), current?.second)
    if (track.isEmpty()) { if (current != null) store.clearSelectedKeyframe(); return }
    val i = localPlayhead(store, layer)?.let { segmentIndexAt(track, it) } ?: 0
    store.selectKeyframe(layer, track[i.coerceAtLeast(0)])
}

/**
 * Correção #5 (0.4.4): a marca escolhida não abre trecho no motor. Escolhe o
 * início de um trecho que exista — na mesma trilha (o do cabeçote, senão o 1º),
 * senão noutra trilha animada da camada ([graphTrackFor]). Falso = não há curva
 * nenhuma para mostrar (aí o editor avisa e volta, como sempre).
 */
private fun recoverCurveSegment(store: EditorStore, layer: Long, sel: KeyframeRow): Boolean {
    val keys = store.keysForLayer(layer).orEmpty()
    val detail = store.queryDetail(layer) ?: return false
    fun startOf(track: List<KeyframeRow>): KeyframeRow? {
        if (track.size < 2) return null
        val head = track[0]
        val target = com.aurea.aurea.engine.TrackKey(head.property, head.effectIndex, head.paramIndex)
        for (frame in listOf(store.playhead) + track.map { detail.timelineFrame(it.time) }) {
            val nav = store.keyframeNavigation(layer, target, frame)?.takeIf { it.hasSegment } ?: continue
            val start = track.firstOrNull { it.time == nav.segmentStart } ?: continue
            if (track.any { it.time == nav.segmentEnd }) return start
        }
        return null
    }
    val start = startOf(keys.track(sel)) ?: startOf(graphTrackFor(keys, sel)) ?: return false
    if (start.time == sel.time && start.sameTrack(sel)) return false
    store.selectKeyframe(layer, start)
    return true
}

/** Cabeçote parado noutro trecho da trilha mostrada: o painel mostra esse trecho. */
private fun followGraphPlayhead(store: EditorStore) {
    if (store.timelineKeyDragActive) return
    val (layer, sel) = store.selectedKeyframe ?: return
    if (layer != store.primary) return
    val track = store.keysForLayer(layer).orEmpty().track(sel)
    val target = com.aurea.aurea.engine.TrackKey(sel.property, sel.effectIndex, sel.paramIndex)
    val navigation = store.keyframeNavigation(layer, target)?.takeIf { it.hasSegment } ?: return
    val start = track.firstOrNull { it.time == navigation.segmentStart } ?: return
    if (start.time != sel.time) store.selectKeyframe(layer, start)
}

/** Até onde o trilho da quantidade vai (a curva livre guarda 64 pontos). */
private const val FREE_CYCLES_MAX = 16

/**
 * 1.1.5: a QUANTIDADE de ciclos na curva editável. Fica numa faixa própria acima
 * do gráfico, para nunca disputar o toque com os pontos. Arrastar aumenta ou
 * diminui a partir da curva do começo do gesto: o que a pessoa mexeu nos outros
 * ciclos continua. Um arrasto = um desfazer.
 */
@Composable
private fun FreeCycleRail(points: FloatArray, onBegin: () -> Unit, onChange: (FloatArray) -> Unit, onEnd: () -> Unit) {
    val native = com.aurea.aurea.engine.AureaEngine
    val cycles = remember(points) { try { native.nativeFreeEaseCycles(points) } catch (_: Throwable) { 0 } }
    var held by remember { mutableStateOf<Float?>(null) }
    val current by rememberUpdatedState(points)
    val count by rememberUpdatedState(cycles)
    val begin by rememberUpdatedState(onBegin)
    val change by rememberUpdatedState(onChange)
    val end by rememberUpdatedState(onEnd)
    fun with(source: FloatArray, target: Float): FloatArray? = try { native.nativeFreeEaseWithCycles(source, target) } catch (_: Throwable) { null }
    val label = stringResource(R.string.curve_param_cycles, cycles)
    Row(
        Modifier.fillMaxWidth().height(32.dp).padding(start = 12.dp, end = 4.dp).testTag("curve.free.cycles").semantics(mergeDescendants = true) {
            contentDescription = label
            progressBarRangeInfo = androidx.compose.ui.semantics.ProgressBarRangeInfo(cycles.toFloat(), 0f..FREE_CYCLES_MAX.toFloat(), FREE_CYCLES_MAX - 1)
            setProgress { v ->
                val next = with(current, roundHalfUp(v).coerceIn(0, FREE_CYCLES_MAX).toFloat()) ?: return@setProgress false
                begin(); change(next); end()
                true
            }
        },
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Text(label, style = AureaType.of(12f, FontWeight.Medium, color = AureaColors.Muted), maxLines = 1)
        Canvas(Modifier.weight(1f).fillMaxHeight().pointerInput(Unit) {
            awaitEachGesture {
                val down = awaitFirstDown()
                val source = current
                val start = count.toFloat()
                val span = max(1f, size.width - 2 * CURVE_INSET.toPx())
                down.consume()
                held = start
                var began = false
                var from = down.position.x
                var sent: FloatArray? = null
                try {
                    while (true) {
                        val ch = awaitPointerEvent().changes.firstOrNull { it.id == down.id } ?: break
                        if (!ch.pressed) break
                        ch.consume()
                        if (!began) {
                            if (abs(ch.position.x - down.position.x) < viewConfiguration.touchSlop) continue
                            began = true
                            from = ch.position.x
                            begin()
                        }
                        val target = (start + (ch.position.x - from) / span * FREE_CYCLES_MAX).coerceIn(0f, FREE_CYCLES_MAX.toFloat())
                        held = target
                        val next = if (target == start) source else with(source, target) ?: continue
                        if (sent?.contentEquals(next) != true) { sent = next; change(next) }
                    }
                } finally {
                    held = null
                    if (began) end()
                }
            }
        }) {
            val inset = CURVE_INSET.toPx()
            val y = size.height / 2f
            val x = inset + (held ?: cycles.toFloat()).coerceIn(0f, FREE_CYCLES_MAX.toFloat()) / FREE_CYCLES_MAX * max(1f, size.width - 2 * inset)
            drawLine(AureaColors.Muted.copy(alpha = .35f), Offset(inset, y), Offset(size.width - inset, y), 2.dp.toPx(), StrokeCap.Round)
            drawLine(CurveGreen, Offset(inset, y), Offset(x, y), 2.dp.toPx(), StrokeCap.Round)
            drawCurveKnob(Offset(x, y), held != null)
            drawLine(CurveGreen, Offset(x - 3.5.dp.toPx(), y), Offset(x + 3.5.dp.toPx(), y), 1.5.dp.toPx(), StrokeCap.Round)
        }
    }
}

/** Lembra o último toque do gráfico livre (toque duplo). */
private class FreeTapMemory {
    var ms = 0L
    var x = 0f
    var y = 0f
}

/** Alvo do dedo no gráfico livre: ponto i (0..n−1) ou alça = FREE_HANDLE + 2·i + lado (0 chegada, 1 saída). */
private const val FREE_HANDLE = 1000

/**
 * O GRÁFICO DA CURVA LIVRE: os pontos e, no ponto escolhido, as duas alças.
 * Arrastar um ponto do meio o move (x entre os vizinhos, y em −4..5, acima de 1
 * e abaixo de 0); arrastar uma alça a gira/estica (a oposta segue alinhada).
 * Toque duplo ou toque longo num ponto do meio o tira; fora dos pontos, põe um
 * ponto EM CIMA da curva naquele instante (o motor divide o trecho sem mudar a
 * forma). A curva desenhada é a que o motor amostra; arrastar = um desfazer.
 */
@Composable
private fun FreeCurveGraph(
    points: FloatArray,
    samples: FloatArray?,
    description: String,
    progress: () -> Float?,
    onBegin: () -> Unit,
    onChange: (FloatArray) -> Unit,
    onEnd: () -> Unit,
    onSet: (FloatArray) -> Unit,
) {
    var selected by remember { mutableIntStateOf(-1) }
    var held by remember { mutableIntStateOf(-1) }
    var draft by remember { mutableStateOf<FloatArray?>(null) }
    var activeRange by remember { mutableStateOf<Pair<Float, Float>?>(null) }
    val tap = remember { FreeTapMemory() }
    val shown = draft ?: points
    val drawn = remember(shown, samples) { if (shown === points) samples else freeEaseSamples(shown) }
    val fitted = remember(shown, drawn) { freeEaseRange(shown, drawn) }
    val yMin = activeRange?.first ?: fitted.first
    val yMax = activeRange?.second ?: fitted.second
    val current by rememberUpdatedState(points)
    val range by rememberUpdatedState(Pair(yMin, yMax))
    val chosen by rememberUpdatedState(selected)
    val begin by rememberUpdatedState(onBegin)
    val change by rememberUpdatedState(onChange)
    val end by rememberUpdatedState(onEnd)
    val set by rememberUpdatedState(onSet)
    val green = CurveGreen
    Box(
        Modifier
            .fillMaxSize()
            .testTag("curve.freeGraph")
            .semantics { contentDescription = description }
            .pointerInput(Unit) {
                awaitEachGesture {
                    val down = awaitFirstDown()
                    if (size.width <= 0 || size.height <= 0) return@awaitEachGesture
                    val p0 = current
                    val n = freePointCount(p0)
                    if (n < 2) return@awaitEachGesture
                    val (lo, hi) = range
                    val inset = CURVE_INSET.toPx()
                    val w = max(1f, size.width - 2 * inset)
                    val h = max(1f, size.height - 2 * inset)
                    val span = if (hi - lo > 1e-3f) hi - lo else 1e-3f
                    fun plot(x: Float, y: Float) = Offset(inset + x * w, inset + (1f - (y - lo) / span) * h)
                    // O alvo mais perto: os pontos primeiro (empate fica com o ponto),
                    // depois as alças do ponto escolhido.
                    var target = -1
                    var best = HANDLE_HIT.toPx()
                    for (i in 0 until n) {
                        val d = (plot(p0[i * 6], p0[i * 6 + 1]) - down.position).getDistance()
                        if (d < best) { best = d; target = i }
                    }
                    val s = chosen
                    if (s in 0 until n) for (side in 0..1) {
                        if ((side == 0 && s == 0) || (side == 1 && s == n - 1)) continue
                        val o = s * 6
                        val hp = plot(p0[o] + p0[o + 2 + side * 2], p0[o + 1] + p0[o + 3 + side * 2])
                        val d = (hp - down.position).getDistance()
                        if (d < best) { best = d; target = FREE_HANDLE + 2 * s + side }
                    }
                    down.consume()
                    held = target
                    if (target in 0 until n) selected = target
                    activeRange = Pair(lo, hi)
                    var began = false
                    var moved = false
                    var upAt = down.uptimeMillis
                    try {
                        while (true) {
                            val ev = awaitPointerEvent()
                            val ch = ev.changes.firstOrNull { it.id == down.id } ?: break
                            upAt = ch.uptimeMillis
                            if (!ch.pressed) break
                            ch.consume()
                            if (!moved) {
                                if ((ch.position - down.position).getDistance() < viewConfiguration.touchSlop) continue
                                moved = true
                            }
                            if (target < 0) continue
                            val d = ch.position - down.position
                            val dx = d.x / w
                            val dy = -d.y / h * span
                            val next = if (target >= FREE_HANDLE) {
                                val i = (target - FREE_HANDLE) / 2
                                val side = (target - FREE_HANDLE) % 2
                                freeEaseMoveHandle(p0, i, side, p0[i * 6 + 2 + side * 2] + dx, p0[i * 6 + 3 + side * 2] + dy)
                            } else {
                                freeEaseMovePoint(p0, target, p0[target * 6] + dx, p0[target * 6 + 1] + dy)
                            }
                            if (next === p0) continue
                            if (!began) { began = true; begin() }
                            draft = next
                            change(next)
                        }
                    } finally {
                        held = -1
                        activeRange = null
                        draft = null
                        if (began) end()
                    }
                    if (moved) return@awaitEachGesture
                    // Toque sem arrasto: duplo (ou longo) põe/tira ponto; simples só escolhe.
                    val long = upAt - down.uptimeMillis >= viewConfiguration.longPressTimeoutMillis
                    val double = down.uptimeMillis - tap.ms <= viewConfiguration.doubleTapTimeoutMillis &&
                        (down.position - Offset(tap.x, tap.y)).getDistance() <= HANDLE_HIT.toPx()
                    if (!long && !double) {
                        tap.ms = down.uptimeMillis; tap.x = down.position.x; tap.y = down.position.y
                        if (target < 0) selected = -1
                        return@awaitEachGesture
                    }
                    tap.ms = 0L
                    if (target in 1 until n - 1) {
                        removeFreePoint(p0, target)?.let { selected = -1; set(it) }
                    } else if (target < FREE_HANDLE) {
                        val x = (down.position.x - inset) / w
                        insertFreePoint(p0, x)?.let { next ->
                            var at = -1
                            for (i in 1 until freePointCount(next) - 1) if (abs(next[i * 6] - x) < 1e-3f) at = i
                            selected = at
                            set(next)
                        }
                    }
                }
            },
    ) {
        Canvas(Modifier.fillMaxSize()) {
            val inset = CURVE_INSET.toPx()
            val w = max(1f, size.width - 2 * inset)
            val h = max(1f, size.height - 2 * inset)
            val span = if (yMax - yMin > 1e-3f) yMax - yMin else 1e-3f
            fun pt(x: Float, y: Float) = Offset(inset + x * w, inset + (1f - (y - yMin) / span) * h)
            drawGrid(inset, w, h, pt(0f, 1f).y, pt(0f, 0f).y)
            val n = freePointCount(shown)
            val curve = Path()
            val values = drawn
            if (values != null && values.size >= 2) {
                values.forEachIndexed { i, v ->
                    val q = pt(i / (values.size - 1f), v)
                    if (i == 0) curve.moveTo(q.x, q.y) else curve.lineTo(q.x, q.y)
                }
            } else {
                // Sem o motor (testes JVM): as bézier dos trechos direto.
                for (i in 0 until n - 1) {
                    val a = i * 6
                    val b = (i + 1) * 6
                    val s0 = pt(shown[a], shown[a + 1])
                    if (i == 0) curve.moveTo(s0.x, s0.y)
                    val c1 = pt(shown[a] + shown[a + 4], shown[a + 1] + shown[a + 5])
                    val c2 = pt(shown[b] + shown[b + 2], shown[b + 1] + shown[b + 3])
                    val e = pt(shown[b], shown[b + 1])
                    curve.cubicTo(c1.x, c1.y, c2.x, c2.y, e.x, e.y)
                }
            }
            val p0 = pt(0f, 0f)
            val p1 = pt(1f, 1f)
            val ink = Brush.linearGradient(listOf(green.copy(alpha = .7f), green), p0, p1)
            drawPath(curve, ink, style = Stroke(2.5.dp.toPx(), cap = StrokeCap.Round, join = StrokeJoin.Round))
            val s = selected
            if (s in 0 until n) {
                val o = s * 6
                val c = pt(shown[o], shown[o + 1])
                for (side in 0..1) {
                    if ((side == 0 && s == 0) || (side == 1 && s == n - 1)) continue
                    val hp = pt(shown[o] + shown[o + 2 + side * 2], shown[o + 1] + shown[o + 3 + side * 2])
                    drawLine(green.copy(alpha = .6f), c, hp, 1.5.dp.toPx(), StrokeCap.Round)
                    if (held == FREE_HANDLE + 2 * s + side) drawCircle(AureaColors.FxThumbHalo, 13.dp.toPx(), hp)
                    drawCircle(Color.White, 5.dp.toPx(), hp)
                    drawCircle(green, 3.dp.toPx(), hp)
                }
            }
            for (i in 0 until n) {
                val c = pt(shown[i * 6], shown[i * 6 + 1])
                when {
                    i == s && i > 0 && i < n - 1 -> drawCurveKnob(c, held == i)
                    i == 0 || i == n - 1 -> drawCircle(green, if (i == s) 5.dp.toPx() else 3.dp.toPx(), c)
                    else -> { drawCircle(Color.White, 6.dp.toPx(), c); drawCircle(green, 4.dp.toPx(), c) }
                }
            }
        }
        Canvas(Modifier.fillMaxSize()) {
            val f = progress() ?: return@Canvas
            val inset = CURVE_INSET.toPx()
            val x = inset + f * max(1f, size.width - 2 * inset)
            drawLine(Color.White.copy(alpha = 0.35f), Offset(x, 0f), Offset(x, size.height),
                1.dp.toPx(), pathEffect = PathEffect.dashPathEffect(floatArrayOf(3.dp.toPx(), 3.dp.toPx())))
        }
    }
}
