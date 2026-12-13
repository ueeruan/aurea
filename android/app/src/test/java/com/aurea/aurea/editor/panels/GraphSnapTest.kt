package com.aurea.aurea.editor.panels

import org.junit.Assert.assertEquals
import org.junit.Test

/** 1.2.0 (F10): ímã do gráfico de valor e alças digitadas. */
class GraphSnapTest {
    @Test fun gridStepIsRound() {
        assertEquals(1f, graphGridStep(8f), 1e-6f)
        assertEquals(20f, graphGridStep(150f), 1e-4f)
        assertEquals(0.05f, graphGridStep(0.4f), 1e-6f)
        assertEquals(0f, graphGridStep(0f), 0f)
    }

    @Test fun neighborWinsOverGridAndFarValuesStay() {
        // Perto do vizinho (100) e de uma marca (102): o vizinho ganha.
        assertEquals(100f, snapGraphValue(101.5f, listOf(100f, 300f), 2f, 3f), 0f)
        // Sem vizinho perto: a marca redonda.
        assertEquals(120f, snapGraphValue(119.2f, listOf(50f), 20f, 1f), 0f)
        // Longe de tudo: fica como veio.
        assertEquals(113f, snapGraphValue(113f, listOf(50f), 20f, 1f), 0f)
    }

    @Test fun typedHandlesAreClampedLikeTheDrag() {
        val e = exactBezier(floatArrayOf(-0.2f, 3f, 0.5f, -2f))
        assertEquals(Interp.BEZIER, e.interp)
        assertEquals(0f, e.x1, 0f); assertEquals(2f, e.y1, 0f)
        assertEquals(0.5f, e.x2, 0f); assertEquals(-1f, e.y2, 0f)
    }
}
