package com.aurea.aurea.editor.timeline

import com.aurea.aurea.editor.TransportLayout
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import kotlin.math.abs

/** 19/12/2026: elástico das pontas, barras finas, fileiras que deslizam e símbolos do cabeçalho. */
class TimelineElasticTest {
    @Test fun `o elástico resiste cada vez mais e nunca passa da vista`() {
        assertEquals(0f, Elastic.rubber(0f, 800f), 0f)
        var last = 0f
        for (raw in listOf(50f, 200f, 800f, 5000f, 1e7f)) {
            val shown = Elastic.rubber(raw, 800f)
            assertTrue(shown > last && shown < raw && shown <= 800f)
            assertEquals(-shown, Elastic.rubber(-raw, 800f), 0.001f)
            last = shown
        }
    }

    @Test fun `pegar a vista no meio da volta não dá salto`() {
        for (raw in listOf(-900f, -40f, 12f, 300f, 1500f)) {
            assertEquals(raw, Elastic.unrubber(Elastic.rubber(raw, 700f), 700f), abs(raw) * 0.01f)
        }
        assertEquals(0f, Elastic.unrubber(0f, 700f), 0f)
    }

    @Test fun `o clipe fora da vista diz de que lado está e o toque leva até ele`() {
        assertNull(EdgeFlag.nearest(listOf(100f to 300f), 62f, 380f))
        assertNull("um trecho à vista basta", EdgeFlag.nearest(listOf(-500f to -200f, 100f to 300f), 62f, 380f))
        assertEquals(0 to 1, EdgeFlag.nearest(listOf(900f to 1200f), 62f, 380f))
        assertEquals(0 to -1, EdgeFlag.nearest(listOf(-900f to 62f), 62f, 380f))
        assertEquals("o mais perto", 1 to 1, EdgeFlag.nearest(listOf(-900f to -400f, 420f to 800f), 62f, 380f))
        assertEquals(660, EdgeFlag.frame(660, 720, 1))
        assertEquals(719, EdgeFlag.frame(660, 720, -1))
        assertEquals(660, EdgeFlag.frame(660, 660, -1))
    }

    @Test fun `a barra de rolagem fica e depois some`() {
        assertEquals(1f, ScrollBars.alpha(0), 0f)
        assertEquals(1f, ScrollBars.alpha(ScrollBars.HOLD_MS - 1), 0f)
        assertEquals(0.5f, ScrollBars.alpha(ScrollBars.HOLD_MS + ScrollBars.FADE_MS / 2), 0.01f)
        assertEquals(0f, ScrollBars.alpha(ScrollBars.HOLD_MS + ScrollBars.FADE_MS), 0f)
    }

    @Test fun `o tamanho e o lugar da barra seguem a lista`() {
        val (top, length) = ScrollBars.thumb(400f, 400f, 1600f, 0f, 0f, 32f)
        assertEquals(0f, top, 0f)
        assertEquals(100f, length, 0.01f)
        val (end, sameLength) = ScrollBars.thumb(400f, 400f, 1600f, 1200f, 0f, 32f)
        assertEquals(400f, end + sameLength, 0.01f)
        // No elástico ela encolhe contra a ponta, sem sair do trilho.
        val (pulled, short) = ScrollBars.thumb(400f, 400f, 1600f, 1200f, 120f, 32f)
        assertTrue(short < length)
        assertEquals(400f, pulled + short, 0.01f)
    }

    @Test fun `a fileira chega ao lugar em cerca de um quarto de segundo`() {
        var y = 0f
        var frames = 0
        while (y != 100f && frames < 200) { y = RowGlide.step(y, 100f, 1f / 60f); frames++ }
        assertTrue("levou $frames quadros", frames in 10..25)
    }

    @Test fun `os símbolos de 3D e desfoque têm a metade direita do cabeçalho`() {
        val m = TimelineMetrics(1f, referenceTrial = true, am = true)
        assertEquals(96f, m.headerColumn, 0f)
        assertNull(HeaderSwitch.at(m, m.gutterEyeCx))
        assertNull(HeaderSwitch.at(m, m.omegaThumbLeft + m.omegaThumbWidth / 2))
        assertEquals(HeaderSwitch.THREE_D, HeaderSwitch.at(m, m.switch3dCx))
        assertEquals(HeaderSwitch.MOTION_BLUR, HeaderSwitch.at(m, m.switchBlurCx))
        assertNull(HeaderSwitch.at(m, m.headerColumn))
        // Fora da UI v2 o cabeçalho antigo não muda.
        assertNull(HeaderSwitch.at(TimelineMetrics(1f, referenceTrial = true), 55f))
    }

    @Test fun `o play fica no meio com qualquer quantidade de botões`() {
        assertEquals(3f, TransportLayout.sideCells(2, 3), 0f)
        assertEquals(1f, TransportLayout.sideCells(0, 0), 0f)
    }
}
