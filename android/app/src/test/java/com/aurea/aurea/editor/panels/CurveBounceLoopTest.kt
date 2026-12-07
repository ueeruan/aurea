package com.aurea.aurea.editor.panels

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * 1.1.5: Quique em loop / Quique decrescente (`bounce_loop_ease`, core/Math.hpp)
 * e o arrasto livre das curvas com parâmetros (dono: "a gente move e ele só
 * pula"). Gêmeo do `BounceLoopBouncesAcrossTheWholeSegmentAndLandsExactly` do
 * motor e dos casos do iOS (AnimationTools.swift).
 */
class CurveBounceLoopTest {
    @Test fun bounceLoopBouncesAcrossTheWholeSegment() {
        for (n in 1..BOUNCE_LOOP_MAX) {
            val a = bounceLoopPack(n)
            assertEquals(n, bounceLoopCountOf(a))
            assertEquals(0f, bounceLoopCurve(0f, a, 1f, 0f), 0f)
            assertEquals(1f, bounceLoopCurve(1f, a, 1f, 0f), 0f)
            // Cada pouso (fim da queda e de cada arco) toca o valor final.
            for (k in 0..n) assertEquals(1f, bounceLoopCurve((k + .5f) / (n + .5f), a, 1f, .5f), 1e-4f)
        }
        // 4 saltos de altura 0,6: todos os picos em 0,4 (iguais).
        val a4 = bounceLoopPack(4)
        for (k in 0 until 4) assertEquals(.4f, bounceLoopCurve((k + 1f) / 4.5f, a4, .6f, 0f), 1e-4f)
        // Decrescente: cada salto tem 1 − 0,9·C da altura do anterior.
        for (k in 0 until 4) {
            val h = 1f - bounceLoopCurve((k + 1f) / 4.5f, a4, 1f, .5f)
            assertEquals(Math.pow(.55, k.toDouble()).toFloat(), h, 1e-4f)
        }
    }

    @Test fun easeReadsAndWritesTheBounceLoopParameters() {
        assertEquals(Interp.BOUNCE_LOOP, DefaultBounceLoop.interp)
        assertEquals(BOUNCE_LOOP_DEFAULT, DefaultBounceLoop.bounceLoopCount)
        assertEquals(1f, DefaultBounceLoop.bounceLoopHeight, 0f)
        assertEquals(0f, DefaultBounceLoop.bounceLoopDecay, 0f)
        assertEquals(BOUNCE_DECAY_DEFAULT, DefaultBounceDecay.bounceLoopDecay, 0f)
        assertTrue(DefaultBounceLoop.isParametric)
        assertFalse(DefaultBounceLoop.hasHandles)
        assertFalse(DefaultBounceLoop.supportsInversion)
        val e = DefaultBounceDecay.bounceLoop(count = 9, height = .7f, decay = .2f)
        assertEquals(Interp.BOUNCE_DECAY, e.interp)
        assertEquals(9, e.bounceLoopCount)
        assertEquals(.7f, e.bounceLoopHeight, 1e-6f)
        assertEquals(.2f, e.bounceLoopDecay, 1e-6f)
        assertEquals(EASE_PARAM_MARKER, e.y2, 0f)
        // O loop nunca guarda decaimento.
        assertEquals(0f, DefaultBounceLoop.bounceLoop(decay = .9f).x2, 0f)
        // O desenho em Kotlin é a conta do motor.
        for (i in 0..64) assertEquals(bounceLoopCurve(i / 64f, e.x1, .7f, .2f), e.transform(i / 64f), 1e-6f)
        // Sem o marcador: 6 saltos de altura total (o padrão do motor).
        val legacy = Ease(Interp.BOUNCE_LOOP, .33f, 0f, .67f, 1f)
        assertEquals(0f, legacy.transform(1f / 6.5f), 1e-4f)
    }

    @Test fun loopsHaveTheirOwnGroup() {
        assertEquals(CurveCategory.Loops, curveCategoryOf(DefaultBounceLoop))
        assertEquals(CurveCategory.Loops, curveCategoryOf(DefaultBounceDecay))
        val slots = curveSlots(CurveCategory.Loops)
        assertEquals(Interp.BOUNCE_LOOP, slots[0]!!.ease.interp)
        assertEquals(Interp.BOUNCE_DECAY, slots[1]!!.ease.interp)
        assertEquals(DefaultBounceLoop, curveCategoryEase(CurveCategory.Loops, Ease(Interp.LINEAR, 0f, 0f, 1f, 1f)))
        assertNull(curveCategoryEase(CurveCategory.Loops, DefaultBounceLoop.bounceLoop(count = 3)))
        assertTrue(curveSlotActive(DefaultBounceLoop.bounceLoop(count = 3), slots[0]!!.ease))
        assertFalse(curveSlotActive(DefaultBounceLoop, slots[1]!!.ease))
    }

    @Test fun firstDragGrabsTheNearestPointAndFollowsTheFinger() {
        // Três pontos: (0,0), (0,5; 0,8), (1,1). Gráfico 200 × 100 px, faixa 0..1.
        val p = floatArrayOf(
            0f, 0f, 0f, 0f, .1f, .1f,
            .5f, .8f, -.1f, 0f, .1f, 0f,
            1f, 1f, -.1f, -.1f, 0f, 0f,
        )
        val px = { x: Float -> x * 200f }
        val py = { y: Float -> (1f - y) * 100f }
        assertEquals(1, nearestInnerFreePoint(p, 102f, 21f, 28f, px, py))
        assertEquals(-1, nearestInnerFreePoint(p, 20f, 90f, 28f, px, py))   // longe: o painel põe um ponto ali
        assertEquals(1, nearestInnerFreePointByX(p, .1f))
        // O ponto anda EXATAMENTE o que o dedo andou (sem encaixe em 0/1): 40 px → +0,2; 15 px para baixo → −0,15.
        val moved = freeEaseDragPoint(p, 1, 40f, 15f, 200f, 100f, 0f, 1f)
        assertEquals(.7f, moved[6], 1e-5f)
        assertEquals(.65f, moved[7], 1e-5f)
        // As alças vão junto (relativas ao ponto) e as pontas não andam.
        assertEquals(-.1f, moved[8], 1e-6f)
        assertEquals(0f, moved[0], 0f)
        assertEquals(1f, moved[12], 0f)
        // Perto do 1 não encaixa: fica onde o dedo deixou.
        val near = freeEaseDragPoint(p, 1, 0f, -18f, 200f, 100f, 0f, 1f)
        assertEquals(.98f, near[7], 1e-5f)
    }
}
