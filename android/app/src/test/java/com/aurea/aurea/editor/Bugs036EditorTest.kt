package com.aurea.aurea.editor

import com.aurea.aurea.ui.theme.AureaIconStyle
import com.aurea.aurea.ui.theme.CupertinoGlyph
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** 0.3.6 (editor): Edição, transporte, tamanho do texto e o ícone de corte. */
class Bugs036EditorTest {

    @Test fun centeredNavigationStopsAtTheSequenceEdgesAndHandlesInvalidOffsets() {
        assertEquals(0f, clampCentered(-450f, 300), 0f)
        assertEquals(150.5f, clampCentered(150.5f, 300), 0f)
        assertEquals(300f, clampCentered(450f, 300), 0f)
        assertEquals(0f, clampCentered(10f, 0), 0f)
        assertEquals(0f, clampCentered(10f, -1), 0f)
        assertEquals(0f, clampCentered(Float.NaN, 300), 0f)
        assertEquals(0f, clampCentered(Float.POSITIVE_INFINITY, 300), 0f)
    }

    @Test fun snapGoesToTheNearestTargetInReach() {
        val targets = EditSnapTargets(intArrayOf(100, 130))
        assertEquals(100, targets.closest(103, 5f))
        assertEquals(130, targets.closest(127, 5f))
        assertEquals(115, targets.closest(115, 5f))
        assertEquals(105, targets.closest(105, 5f))
    }

    @Test fun snapIndexPreservesTheFirstTargetOnATie() {
        val targets = EditSnapTargets(intArrayOf(130, 100, 100, 130))
        assertEquals(130, targets.closest(115, 16f))
        val reverse = EditSnapTargets(intArrayOf(100, 130, 100, 130))
        assertEquals(100, reverse.closest(115, 16f))
        assertEquals(115, EditSnapTargets(intArrayOf()).closest(115, 16f))
        assertEquals(Int.MAX_VALUE, EditSnapTargets(intArrayOf(Int.MIN_VALUE)).closest(Int.MAX_VALUE, 16f))
    }

    @Test fun playIsInTheMiddleOfTheTransport() {
        assertEquals(0.5f, TransportLayout.playCenter(), 1e-6f)
        assertEquals(8f, TransportLayout.SIDE_WEIGHT * 2f + TransportLayout.CENTER_WEIGHT, 1e-6f)
    }

    @Test fun textSizeGoesBeyond144AndAcceptsTypedValues() {
        assertTrue(TextSizeSteps.last() >= 1000)
        assertEquals(TEXT_SIZE_MAX.toInt(), TextSizeSteps.last())
        for (i in 1 until TextSizeSteps.size) assertTrue(TextSizeSteps[i] > TextSizeSteps[i - 1])
        assertEquals(TextSizeSteps.indexOf(512), nearestSizeStep(500f))
        assertEquals(350f, parseTextSize("350")!!, 0f)
        assertEquals(72.5f, parseTextSize(" 72,5 ")!!, 0f)
        assertEquals(TEXT_SIZE_MAX, parseTextSize("99999")!!, 0f)
        assertEquals(1f, parseTextSize("0")!!, 0f)
        assertNull(parseTextSize("abc"))
        assertNull(parseTextSize(""))
    }

    @Test fun scissorsUseTheThinOutlineGlyph() {
        assertEquals(CupertinoGlyph.ScissorsAlt, AureaIconStyle.glyph(CupertinoGlyph.Scissors))
    }
}
