package com.aurea.aurea.editor.panels

import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * Curvas com parâmetros do editor de curva (pedido de beta: a curva que passa
 * do ponto e balança): Overshoot, Elástico configurável e Quique, os botões de
 * tipo e a faixa vertical do gráfico. A conta é a de core/Math.hpp.
 */
class CurveParametricEaseTest {
    private fun samples(e: Ease, n: Int = 2001) = FloatArray(n) { e.transform(it / (n - 1f)) }

    @Test fun overshootPassesTheEndLandsExactlyAndMirrors() {
        val base = Ease(Interp.OVERSHOOT, 0f, 0f, 1f, 1f)
        // Sem marcador: o overshoot padrão (≈ 10 % além do fim).
        assertEquals(1.1f, samples(base).max(), 0.002f)
        for (amount in listOf(.1f, OVERSHOOT_DEFAULT_AMOUNT, .6f, 1f)) {
            val e = base.overshoot(amount)
            assertEquals(EASE_PARAM_MARKER, e.y2, 0f)
            assertEquals(0f, e.transform(0f), 0f)
            assertEquals(1f, e.transform(1f), 0f)
            assertTrue(samples(e).max() > 1f)
            assertTrue(samples(e).min() >= 0f)
        }
        assertTrue(samples(base.overshoot(.8f)).max() > samples(base.overshoot(.2f)).max())
        val out = base.overshoot(.5f)
        assertTrue(out.supportsInversion)
        val inv = out.inverted()!!
        assertEquals(.5f, inv.overshootAmount, 0f)
        for (i in 0..200) {
            val t = i / 200f
            assertEquals(1f - out.transform(1f - t), inv.transform(t), 1e-5f)
        }
        assertTrue(samples(inv).min() < 0f)       // antecipação: recua antes de partir
        assertEquals(out, inv.inverted())
    }

    @Test fun elasticDefaultIsTheLegacyCurveAndParametersChangeIt() {
        val legacy = Ease(Interp.ELASTIC, 0f, 0f, 1f, 1f)
        val def = legacy.elastic()
        assertEquals(3, def.elasticCycles)
        assertEquals(ELASTIC_DEFAULT_DAMPING, def.elasticDamping, 0f)
        for (i in 0..200) assertEquals(legacy.transform(i / 200f), def.transform(i / 200f), 1e-5f)
        // A curva antiga (sem parâmetros) continua sem inversão; a configurável inverte.
        assertFalse(legacy.supportsInversion)
        assertNull(legacy.inverted())
        assertTrue(def.supportsInversion)
        assertNotNull(def.inverted())
        for (cycles in 1..8) for (damping in listOf(0f, .5f, 1f)) {
            val e = def.elastic(cycles, damping)
            assertEquals(cycles, e.elasticCycles)
            assertEquals(0f, e.transform(0f), 0f)
            assertEquals(1f, e.transform(1f), 0f)
            assertTrue(samples(e).max() > 1f)        // passa do fim
        }
        // Assenta: no padrão, os últimos 10 % já estão no valor final.
        for (i in 900..1000) assertEquals(1f, def.transform(i / 1000f), .01f)
        // Mais amortecimento, cauda menor.
        fun tail(e: Ease) = (500..1000).maxOf { kotlin.math.abs(e.transform(it / 1000f) - 1f) }
        assertTrue(tail(def.elastic(4, .9f)) < tail(def.elastic(4, .1f)))
        // Trocar só um parâmetro mantém o outro.
        assertEquals(.8f, def.elastic(damping = .8f).elastic(cycles = 6).elasticDamping, 0f)
    }

    @Test fun bounceNeverPassesTheEnd() {
        for (count in 1..8) for (strength in listOf(.1f, .5f, .9f)) {
            val e = DefaultBounce.bounce(count, strength)
            assertTrue(samples(e).all { it in 0f..1f })
        }
        assertTrue(samples(Ease(Interp.BOUNCE, 0f, 0f, 1f, 1f)).all { it <= 1f })
    }

    @Test fun repeatEasesInsideEveryCycleAndKeepsTheResetAtItsBoundary() {
        val legacy = Ease(Interp.REPEAT, .9f, .8f, .7f, 1f)
        assertEquals(REPEAT_DEFAULT, legacy.repeatCount)
        assertEquals(.25f, legacy.transform(.25f / REPEAT_DEFAULT), 0f)
        assertEquals(0f, legacy.repeatEaseIn, 0f)
        assertEquals(0f, legacy.repeatEaseOut, 0f)

        val eased = legacy.repeat(4, easeIn = 1f, easeOut = .75f)
        for (cycle in 0 until eased.repeatCount) {
            val start = cycle / 4f
            assertEquals(0f, eased.transform(start), 0f)
            assertTrue(eased.transform(start + .25f / 4f) < .25f)
            assertTrue(eased.transform(start + .9f / 4f) > .9f)
            var previous = 0f
            for (sample in 1..99) {
                val value = eased.transform(start + sample / 400f)
                assertTrue(value in previous..1f)
                previous = value
            }
        }
        assertEquals(1f, eased.transform(1f), 0f)

        val edited = eased.withParams(8f / 15f, null).repeat(easeOut = .01f)
        assertEquals(9, edited.repeatCount)
        assertEquals(1f, edited.repeatEaseIn, 0f)
        assertEquals(.01f, edited.repeatEaseOut, 0f)
        assertEquals(edited, curvePresetEase(curvePresetValues(edited)))
    }

    @Test fun quickTypesMapEveryCurveAndKeepParametersOnRepeat() {
        assertEquals(CurveQuickType.Linear, quickTypeOf(Ease(Interp.LINEAR, 0f, 0f, 1f, 1f)))
        for (kind in listOf(Interp.BEZIER, Interp.CUSTOM, Interp.EASE_IN, Interp.EASE_OUT, Interp.EASE_IN_OUT))
            assertEquals(CurveQuickType.Ease, quickTypeOf(Ease(kind, .2f, 0f, .8f, 1f)))
        assertEquals(CurveQuickType.Overshoot, quickTypeOf(Ease(Interp.OVERSHOOT, 0f, 0f, 1f, 1f)))
        assertEquals(CurveQuickType.Elastic, quickTypeOf(Ease(Interp.ELASTIC, 0f, 0f, 1f, 1f)))
        assertEquals(CurveQuickType.Bounce, quickTypeOf(DefaultBounce))
        assertNull(quickTypeOf(Ease(Interp.HOLD, 0f, 0f, 1f, 1f)))
        assertNull(quickTypeOf(Ease(Interp.STEPS, 0f, 0f, 1f, 1f)))
        val bezier = Ease(Interp.BEZIER, .1f, .9f, .3f, 1f, 2)
        // Cada botão aplica a família dele; parâmetros com o marcador.
        for (type in CurveQuickType.entries) {
            val e = quickTypeEase(type, bezier)
            assertEquals(type, quickTypeOf(e))
            if (e.isParametric) assertEquals(EASE_PARAM_MARKER, e.y2, 0f)
        }
        // Tocar no tipo já escolhido não muda a curva (nem os parâmetros).
        assertEquals(bezier, quickTypeEase(CurveQuickType.Ease, bezier))
        val springy = Ease(Interp.ELASTIC, 0f, 0f, 1f, 1f).elastic(7, .6f)
        assertEquals(springy, quickTypeEase(CurveQuickType.Elastic, springy))
        val far = Ease(Interp.OVERSHOOT, 0f, 0f, 1f, 1f).overshoot(.9f)
        assertEquals(far, quickTypeEase(CurveQuickType.Overshoot, far))
        val bouncy = DefaultBounce.bounce(6, .8f)
        assertEquals(bouncy, quickTypeEase(CurveQuickType.Bounce, bouncy))
        // Vindo de outra família, os parâmetros de lá não vazam (o x1 do overshoot não vira saltos).
        assertEquals(DefaultBounce, quickTypeEase(CurveQuickType.Bounce, far))
        assertEquals(OVERSHOOT_DEFAULT_AMOUNT, quickTypeEase(CurveQuickType.Overshoot, springy).overshootAmount, 0f)
        assertEquals(ELASTIC_DEFAULT_CYCLES, quickTypeEase(CurveQuickType.Elastic, bouncy).elasticCycles)
    }

    @Test fun graphRangeGrowsToShowTheWholeOvershootAndEveryOscillation() {
        val over = Ease(Interp.OVERSHOOT, 0f, 0f, 1f, 1f).overshoot(1f)
        val (lo, hi) = easeRange(over)
        assertTrue(hi > samples(over).max())
        assertTrue(lo < 0f)
        // Elástico de 8 oscilações: 41 pontos perdiam picos; a faixa cobre todos.
        val spring = Ease(Interp.ELASTIC, 0f, 0f, 1f, 1f).elastic(8, 0f)
        val (sLo, sHi) = easeRange(spring)
        val dense = samples(spring, 20001)
        assertTrue(sHi >= dense.max())
        assertTrue(sLo <= dense.min())
        // Com a curva do motor, a faixa é a dos pontos desenhados.
        val drawn = floatArrayOf(0f, 1.5f, -.25f, 1f)
        val (dLo, dHi) = easeRange(Ease(Interp.LINEAR, 0f, 0f, 1f, 1f).copy(interp = Interp.ELASTIC), drawn)
        assertEquals(-.25f - 1.75f * .08f, dLo, 1e-5f)
        assertEquals(1.5f + 1.75f * .08f, dHi, 1e-5f)
    }

    @Test fun playheadPointSitsOnTheDrawnPolyline() {
        val s = floatArrayOf(0f, 1f, .5f)
        assertEquals(0f, easeSampleAt(s, 0f), 0f)
        assertEquals(.5f, easeSampleAt(s, .25f), 1e-6f)
        assertEquals(1f, easeSampleAt(s, .5f), 1e-6f)
        assertEquals(.75f, easeSampleAt(s, .75f), 1e-6f)
        assertEquals(.5f, easeSampleAt(s, 1f), 0f)
        assertEquals(.5f, easeSampleAt(s, 2f), 0f)
    }

    @Test fun savedPresetKeepsTheParametersAndTheMarker() {
        for (e in listOf(Ease(Interp.OVERSHOOT, 0f, 0f, 1f, 1f).overshoot(.7f).inverted()!!,
                         Ease(Interp.ELASTIC, 0f, 0f, 1f, 1f).elastic(5, .4f), DefaultBounce.bounce(2, .3f))) {
            val v = curvePresetValues(e)
            assertArrayEquals(floatArrayOf(e.interp.toFloat(), e.x1, e.y1, e.x2, EASE_PARAM_MARKER, 1f), v, 0f)
            val back = curvePresetEase(v)
            assertTrue(back.same(e))
            for (i in 0..50) assertEquals(e.transform(i / 50f), back.transform(i / 50f), 0f)
        }
    }

    /** Retorno suave do Repetir: a mesma codificação e a mesma conta do `ease_cycle_curve` do motor. */
    @Test fun repeatSmoothReturnKeepsTheCountLandsExactlyAndHasNoDrop() {
        // A antigo (grade k/15) = retorno 0: o dente de serra de sempre.
        val legacy = Ease(Interp.REPEAT, 0f, 0f, 0f, 0f).repeat(3)
        assertEquals(0f, legacy.repeatReturn, 0f)
        assertEquals(2f / 15f, legacy.x1, 0f)
        val smooth = legacy.repeat(ret = 1f)
        assertEquals(3, smooth.repeatCount)
        assertEquals(1f, smooth.repeatReturn, 1e-3f)
        // Mudar as vezes ou a suavização mantém o retorno.
        assertEquals(1f, smooth.repeat(5).repeatReturn, 1e-3f)
        assertEquals(1f, smooth.repeat(easeIn = .5f).repeatReturn, 1e-3f)
        // Com 1 vez não há costura: o retorno some.
        assertEquals(0f, smooth.repeat(1).repeatReturn, 0f)
        // A fora da grade (escrito à mão antes do retorno) continua dente de serra.
        assertEquals(0f, repeatReturnOf(.3f), 0f)
        assertEquals(0f, smooth.transform(0f), 0f)
        assertEquals(1f, smooth.transform(1f), 0f)
        val v = samples(smooth, 4097)
        var worst = 0f
        for (i in 1 until v.size) worst = maxOf(worst, kotlin.math.abs(v[i] - v[i - 1]))
        assertTrue("salto $worst", worst < .02f)
        val saw = samples(legacy, 4097)
        var drop = 0f
        for (i in 1 until saw.size) drop = maxOf(drop, saw[i - 1] - saw[i])
        assertTrue("o dente de serra cai na vertical", drop > .9f)
    }

    /** Curva livre: o arrasto respeita os vizinhos e a faixa −4..5, e a alça oposta segue alinhada. */
    @Test fun freeCurveDragRulesMatchTheEngine() {
        val p = floatArrayOf(
            0f, 0f, 0f, 0f, .2f, 0f,
            .5f, .5f, -.1f, -.1f, .1f, .1f,
            1f, 1f, -.2f, 0f, 0f, 0f,
        )
        val moved = freeEaseMovePoint(p, 1, 2f, 9f)
        assertEquals(1f - FREE_EASE_MIN_GAP, moved[6], 1e-6f)
        assertEquals(FREE_EASE_Y_MAX, moved[7], 0f)
        // As pontas não andam.
        assertTrue(freeEaseMovePoint(p, 0, .3f, .3f) === p)
        // A alça de saída girada: a de chegada fica do lado oposto, com o comprimento dela.
        val turned = freeEaseMoveHandle(p, 1, 1, .1f, -.1f)
        val len = kotlin.math.hypot(p[8], p[9])
        assertEquals(-.1f / kotlin.math.hypot(.1f, .1f) * len, turned[8], 1e-5f)
        assertEquals(.1f / kotlin.math.hypot(.1f, .1f) * len, turned[9], 1e-5f)
        // A alça não passa do ponto vizinho.
        val far = freeEaseMoveHandle(p, 1, 1, 3f, 0f)
        assertEquals(.5f, far[10], 1e-6f)
        val (lo, hi) = freeEaseRange(moved, null)
        assertTrue(hi > FREE_EASE_Y_MAX && lo < 0f)
    }

    /** A alça de Elástico, Quique e Onda desliza: um passo pequeno do dedo muda pouco a curva. */
    @Test fun parameterHandleSlidesWithoutSteps() {
        for (kind in listOf(Interp.ELASTIC, Interp.BOUNCE, Interp.WAVE)) {
            val base = Ease(kind, 0f, 0f, 1f, 1f)
            var last = samples(base.withParams(0f, base.paramB()), 201)
            for (i in 1..400) {
                val next = samples(base.withParams(i / 400f, base.paramB()), 201)
                assertTrue("tipo $kind passo $i", next.indices.maxOf { kotlin.math.abs(next[it] - last[it]) } < .2f)
                assertEquals(1f, next.last(), 0f)
                last = next
            }
        }
    }

    /** A Cíclica com quatro alças: igual à de sempre até mexer, e cada alça desliza sem salto. */
    @Test fun cyclicHandlesStartFromTheOldCurveAndSlide() {
        for (n in 1..8) {
            val old = Ease(Interp.CYCLIC, 0f, 0f, 0f, 0f).cyclic(n)
            val a = samples(old, 201)
            val b = samples(old.cyclicShape(), 201)
            assertTrue("$n ciclos", a.indices.maxOf { kotlin.math.abs(a[it] - b[it]) } < .01f)
            assertEquals(n, cyclicLanding(old))
        }
        val base = Ease(Interp.CYCLIC, 0f, 0f, 0f, 0f).cyclic(3)
        val shaped = base.cyclicShape(decay = .4f, sharp = .75f)
        assertEquals(.4f, shaped.cyclicDecay, .0011f)
        assertEquals(.75f, shaped.cyclicSharp, .0011f)
        // O pico anda e a curva continua pousando no fim, com os mesmos 3 ciclos.
        val moved = dragCyclic(shaped, CYCLIC_PEAK, .05f, 0f, .01f)
        assertTrue(moved.cyclicPeak > .6f)
        assertEquals(3, cyclicLanding(moved))
        assertEquals(1f, moved.transform(.9999f), .01f)
        assertEquals(.6f, dragCyclic(shaped, CYCLIC_DECAY, 0f, .2f, .01f).cyclicDecay, .0011f)
        // A duração do ciclo: passo pequeno do dedo, passo pequeno da alça.
        var last = cyclicKnobs(shaped)[2]
        for (i in 1..300) {
            val x = cyclicKnobs(dragCyclic(shaped, CYCLIC_LENGTH, i / 500f, 0f, .012f))[2]
            assertTrue("passo $i", x >= last && x - last < .016f)
            last = x
        }
        // Alças juntas: a direção do arrasto escolhe.
        assertEquals(CYCLIC_DECAY, pickCyclicKnob(floatArrayOf(90f, 4f, 8f, 90f), true, 16f))
        assertEquals(CYCLIC_LENGTH, pickCyclicKnob(floatArrayOf(90f, 8f, 4f, 90f), false, 16f))
        assertEquals(5, shaped.cyclic(5).cyclicCount)
    }
}
