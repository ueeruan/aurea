package com.aurea.aurea.editor

import com.aurea.aurea.ui.theme.AureaIconStyle
import com.aurea.aurea.ui.theme.CupertinoGlyph
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** 0.3.6 (editor): Edição, transporte, tamanho do texto e o ícone de corte. */
class Bugs036EditorTest {

    @Test fun editViewportBoundsThousandsOfClipsAndLanes() {
        val starts = IntArray(10_000) { it * 5 }
        val ends = IntArray(starts.size) { starts[it] + 5 }
        val window = EditClipWindow(starts, ends)
        assertEquals(4500 until 4504, window.candidates(22_504f, 22_519f))
        assertEquals(9999 until 10_000, window.candidates(49_997f, 50_003f))
        assertEquals(10_000 until 10_000, window.candidates(50_001f, 50_010f))

        val lanes = EditLaneLayout.compute(3000, rulerH = 20f, laneH = 40f, gap = 6f)
        assertEquals(2000 until 2002, lanes.visible(92_025f, 92_100f))
    }

    @Test fun editViewportKeepsAnEarlierOverlappingClip() {
        val starts = intArrayOf(0, 1, 4, 8, 12)
        val ends = intArrayOf(10, 2, 6, 11, 20)
        val candidates = EditClipWindow(starts, ends).candidates(9f, 10f)
        val visible = candidates.filter { ends[it] >= 9 && starts[it] <= 10 }
        assertEquals(listOf(0, 3), visible)
    }
    @Test fun centeredNavigationStopsAtTheSequenceEdgesAndHandlesInvalidOffsets() {
        assertEquals(0f, EditLaneLayout.clampCentered(-450f, 300), 0f)
        assertEquals(150.5f, EditLaneLayout.clampCentered(150.5f, 300), 0f)
        assertEquals(300f, EditLaneLayout.clampCentered(450f, 300), 0f)
        assertEquals(0f, EditLaneLayout.clampCentered(10f, 0), 0f)
        assertEquals(0f, EditLaneLayout.clampCentered(10f, -1), 0f)
        assertEquals(0f, EditLaneLayout.clampCentered(Float.NaN, 300), 0f)
        assertEquals(0f, EditLaneLayout.clampCentered(Float.POSITIVE_INFINITY, 300), 0f)
    }

    @Test fun mobileTimelinePlacesTheMainTrackBeforeOverlaysAndAudio() {
        val tracks = listOf(
            EditTrackInfo(10, false, false, false, false, true, "V1"),
            EditTrackInfo(11, false, false, false, false, false, "V2"),
            EditTrackInfo(20, true, false, false, false, false, "A1"),
        )
        val data = EditTimelineData(tracks, emptyMap(), -1, -1, mainTrackId = 10)
        assertEquals(listOf("V1", "V2", "A1"), data.lanes.map { it.label })
    }

    @Test fun horizontalScrollStopsAtTheSequenceAndReclampsAfterZoomOrResize() {
        assertEquals(0f, EditLaneLayout.clampHorizontal(-450f, 300, 160f, 2f), 0f)
        assertEquals(150f, EditLaneLayout.clampHorizontal(150f, 300, 160f, 2f), 0f)
        assertEquals(220f, EditLaneLayout.clampHorizontal(450f, 300, 160f, 2f), 0f)
        assertEquals(50f, EditLaneLayout.clampHorizontal(220f, 300, 500f, 2f), 0f)
        assertEquals(0f, EditLaneLayout.clampHorizontal(220f, 60, 160f, 2f), 0f)
        assertEquals(0f, EditLaneLayout.clampHorizontal(220f, 300, 160f, .5f), 0f)
        assertEquals(0f, EditLaneLayout.clampHorizontal(10f, 300, 0f, 2f), 0f)
        assertEquals(0f, EditLaneLayout.clampHorizontal(10f, -1, 160f, 2f), 0f)
        assertEquals(0f, EditLaneLayout.clampHorizontal(Float.NaN, 300, 160f, 2f), 0f)
    }

    // Os mesmos números do desenho da Edição em 1× (régua 26 + 8, principal 56, linha 34, folga 6, base 12).
    @Test fun laneLayoutStopsWhenTheLastTrackReachesTheBottom() {
        val l = EditLaneLayout.compute(6, rulerH = 26f, laneH = 44f, gap = 1f)
        assertEquals(26f, l.tops[0], 0f)
        assertEquals(71f, l.tops[1], 0f)
        assertEquals(296f, l.bottom, 0f)
        assertEquals(2, l.laneAt(120f))
        assertEquals(-1, l.laneAt(10f))
        assertEquals(96f, EditLaneLayout.maxScroll(l.bottom, 200f), 0f)
        assertEquals(0f, EditLaneLayout.maxScroll(120f, 400f), 0f)
        assertEquals(0f, EditLaneLayout.maxScroll(900f, 0f), 0f)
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

    @Test fun timelinePayloadBecomesLanesFromTopToBottom() {
        val raw = longArrayOf(
            4, 1, 12, -1,
            10, 16L, 11, 18L,
            20, 1L or 16L, 21, 1L or 4L,
            77, 20,
        )
        val data = EditTimelineData.parse(raw)!!
        assertEquals(listOf("V2", "V1", "A1", "A2"), data.lanes.map { it.label })
        assertEquals(true, data.tracks[1].locked)
        assertEquals(true, data.tracks[3].muted)
        assertEquals(false, data.tracks[3].target)
        assertEquals(20, data.linkedAudio[77L])
        assertEquals(12L, data.markIn)
        assertEquals(null, EditTimelineData.parse(longArrayOf(9, 9, 0, 0)))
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
