package com.aurea.aurea.cut

import androidx.compose.ui.geometry.Offset
import com.aurea.aurea.ui.theme.LayerType
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** A organização da linha do tempo do AUREACUT e os encaixes do arrasto. */
class CutModelTest {
    private fun clip(id: Long, start: Int, end: Int, type: LayerType = LayerType.Video, track: Int = 1, main: Boolean = false, fx: Boolean = false) =
        CutClip(id, type.kind, start, end, track, main, fx)

    private val main = listOf(clip(1, 0, 30, main = true), clip(2, 30, 60, main = true), clip(3, 60, 90, main = true))

    @Test fun lanesComeInScreenOrder() {
        val board = CutModel.board(listOf(clip(9, 0, 90, LayerType.Audio, 5), clip(8, 0, 20, LayerType.Text, 4), clip(7, 0, 20, LayerType.Adjustment, 3), clip(6, 0, 20, LayerType.Shape, 6), clip(5, 0, 20, track = 2)) + main)
        assertEquals(listOf(CutLaneKind.Main, CutLaneKind.Overlay, CutLaneKind.Text, CutLaneKind.Sticker, CutLaneKind.Effect, CutLaneKind.Audio), board.lanes.map { it.kind })
        assertEquals(90, board.end)
    }

    @Test fun oneLanePerTrackAndOnePerLooseLayer() {
        val board = CutModel.board(main + listOf(clip(4, 0, 10, LayerType.Text, 7), clip(5, 20, 30, LayerType.Text, 7), clip(6, 0, 10, LayerType.Text, 0), clip(7, 0, 10, LayerType.Text, 0)))
        assertEquals(3, board.lanes.count { it.kind == CutLaneKind.Text })
        assertEquals(listOf(4L, 5L), board.laneOf(5)!!.clips.map { it.id })
    }

    @Test fun seamsOnlyWhereTwoClipsTouch() {
        val board = CutModel.board(listOf(main[0], main[1], clip(3, 70, 90, main = true)))
        assertEquals(listOf(30), board.seams.map { it.frame })
        assertEquals(1L to 2L, board.seams[0].outgoing to board.seams[0].incoming)
    }

    @Test fun theLastClipAnswersAtTheEndOfTheVideo() {
        val board = CutModel.board(main)
        assertEquals(2L, board.mainAt(30)?.id)
        assertEquals(3L, board.mainAt(90)?.id)
        assertNull(CutBoard.Empty.mainAt(0))
    }

    @Test fun draggingSnapsByTheCloserEdge() {
        val edges = intArrayOf(0, 30, 60)
        assertEquals(30 to 30, CutModel.snapSpan(32, 10, edges, 4f))
        assertEquals(20 to 30, CutModel.snapSpan(19, 10, edges, 4f))
        assertNull(CutModel.snapSpan(40, 10, edges, 4f))
        assertEquals(-1, CutModel.snap(40, edges, 4f))
    }

    @Test fun droppingBesideItselfChangesNothing() {
        val lane = CutModel.board(main).main!!
        assertEquals(30, CutModel.dropSeam(lane, 2, 58))
        assertEquals(0, CutModel.dropSeam(lane, 2, 3))
        assertEquals(90, CutModel.dropSeam(lane, 2, 88))
    }

    @Test fun clockAndRuler() {
        assertEquals("01:05", CutModel.clock(65 * 30, 30f))
        assertEquals("1.5s", CutModel.seconds(45, 30f))
        val step = CutModel.rulerStep(2f, 30f, 60f)
        assertTrue(step * 2f >= 60f)
        assertEquals("15f", CutModel.rulerLabel(45, 15, 30f))
        assertEquals("00:01", CutModel.rulerLabel(30, 15, 30f))
    }

    @Test fun pinchCarriesBothFingers() {
        fun at(m: FloatArray, p: Offset) = Offset(m[0] * p.x + m[2] * p.y + m[4], m[1] * p.x + m[3] * p.y + m[5])
        val a = Offset(10f, 20f); val b = Offset(50f, 20f); val c = Offset(30f, 60f); val d = Offset(30f, 140f)
        val m = pinchMatrix(a, b, c, d)
        listOf(a to c, b to d).forEach { (from, to) -> assertEquals(to.x, at(m, from).x, .01f); assertEquals(to.y, at(m, from).y, .01f) }
        assertEquals(Offset(15f, 18f), at(pinchMatrix(a, null, Offset(15f, 18f), null), a))
    }
}
