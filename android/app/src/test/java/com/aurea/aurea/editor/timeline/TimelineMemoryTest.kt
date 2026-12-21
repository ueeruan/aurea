package com.aurea.aurea.editor.timeline

import com.aurea.aurea.editor.StudioTimelineMemory
import com.aurea.aurea.engine.KeyframeRow
import com.aurea.aurea.engine.LayerRow
import com.aurea.aurea.engine.PodLayout
import com.aurea.aurea.state.GroupInnerRow
import com.aurea.aurea.ui.theme.LayerType
import org.junit.After
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test
import java.nio.ByteBuffer

/**
 * 1.2.4 (Discord): item 6 (a camada de dentro escolhida de um grupo aberto mostra os losangos)
 * e itens 10 e 11 (zoom, rolagem e o chip Todas/Seleção voltam como estavam quando a timeline
 * sai da tela e volta, na Composição e na Edição).
 */
class TimelineMemoryTest {
    private fun layer(id: Long, start: Int, end: Int, offset: Int) = LayerRow(
        id = id, kind = LayerType.Image.kind, zIndex = 0, startFrame = start, endFrame = end, opacity = 1f,
        flags = PodLayout.FLAG_VISIBLE, effectCount = 0, maskCount = 0, keyframeCount = 0, blendMode = 0,
        parentIndex = -1, offsetFrames = offset, trackId = 0, nameOffset = 0, nameLength = 0, nameBlob = ByteBuffer.allocate(0),
    )

    private fun key(property: Int, time: Int, visible: Boolean = true) = KeyframeRow(property, -1, time, 1f, 1, 0, visible)

    @Before @After fun clean() {
        TimelineViewMemory.clear()
        StudioTimelineMemory.clear()
    }

    @Test fun `so a camada de dentro escolhida recebe os losangos, no tempo de fora`() {
        // Grupo 7 com duas camadas de dentro; os ids repetem os de fora (5 existe fora também).
        val a = GroupInnerRow(7L, layer(5L, start = 30, end = 90, offset = 4), editable = true)
        val b = GroupInnerRow(7L, layer(6L, start = 0, end = 60, offset = 0), editable = true)
        val keys = listOf(key(0, 10), key(8, 10), key(0, 24), key(0, 200, visible = false))
        val out = innerGroupModels(mapOf(7L to listOf(a, b)), selection = 7L to 5L, keys = keys)
        val rows = out.getValue(7L)
        // local + início − offset: 10 → 36, 24 → 50; os dois keyframes de 10 viram um instante.
        assertArrayEquals(intArrayOf(36, 50), rows[0].instants)
        assertEquals(2, rows[0].keysAt[0].size)
        assertTrue(rows[0].animated)
        // O keyframe fora do clipe e escondido marca a borda (como nas linhas de fora).
        assertTrue(rows[0].hiddenAfter)
        assertFalse(rows[0].hiddenBefore)
        // A linha continua de dentro (grupo na identidade) e a outra fica sem losangos.
        assertTrue(rows[0].inner && rows[0].group == 7L && rows[0].inlineEditable)
        assertFalse(rows[0].magnetic)
        assertArrayEquals(IntArray(0), rows[1].instants)
        assertTrue(rows[1].inner)
    }

    @Test fun `sem escolha ou com a escolha noutro grupo nenhuma linha de dentro tem losangos`() {
        val a = GroupInnerRow(7L, layer(5L, 0, 60, 0), editable = false)
        val keys = listOf(key(0, 10))
        assertArrayEquals(IntArray(0), innerGroupModels(mapOf(7L to listOf(a)), null, keys).getValue(7L)[0].instants)
        // Mesmo id de camada, outro grupo: não é a escolhida.
        val other = innerGroupModels(mapOf(7L to listOf(a)), 8L to 5L, keys).getValue(7L)[0]
        assertArrayEquals(IntArray(0), other.instants)
        assertFalse(other.inlineEditable)
        // Escolhida mas sem keyframes: a mesma linha de antes.
        assertArrayEquals(IntArray(0), innerGroupModels(mapOf(7L to listOf(a)), 7L to 5L, emptyList()).getValue(7L)[0].instants)
    }

    @Test fun `a timeline recriada volta com o zoom e a rolagem do projeto`() {
        val fresh = TimelineState()
        // Projeto sem memória: nada muda (o ajuste à duração decide na primeira vez).
        assertFalse(TimelineViewMemory.restore(fresh, "/p/a.aurea"))
        assertEquals(Zoom.DEFAULT_PPS, fresh.pps, 0f)
        assertEquals(0f, fresh.scrollY, 0f)
        assertNull(fresh.fittedPath)

        TimelineViewMemory.saveView("/p/a.aurea", 37f, 512f)
        val again = TimelineState()
        assertTrue(TimelineViewMemory.restore(again, "/p/a.aurea"))
        assertEquals(37f, again.pps, 0f)
        assertEquals(512f, again.scrollY, 0f)
        // Conta como já enquadrado: o autoFit não roda de novo nem zera a rolagem.
        assertEquals("/p/a.aurea", again.fittedPath)

        // Outro projeto não herda a memória do primeiro.
        assertFalse(TimelineViewMemory.restore(TimelineState(), "/p/b.aurea"))
        assertFalse(TimelineViewMemory.restore(TimelineState(), null))
    }

    @Test fun `valores invalidos nao entram na memoria e o zoom guardado respeita os limites`() {
        TimelineViewMemory.saveView(null, 50f, 10f)
        TimelineViewMemory.saveView("/p/x.aurea", Float.NaN, 10f)
        assertNull(TimelineViewMemory.view("/p/x.aurea"))
        TimelineViewMemory.saveView("/p/x.aurea", 5000f, -30f)
        val st = TimelineState()
        assertTrue(TimelineViewMemory.restore(st, "/p/x.aurea"))
        assertEquals(Zoom.MAX_PPS, st.pps, 0f)
        assertEquals(0f, st.scrollY, 0f)
    }

    @Test fun `o chip Todas Selecao fica guardado por projeto`() {
        assertNull(TimelineViewMemory.showAll("/p/a.aurea"))
        TimelineViewMemory.saveShowAll("/p/a.aurea", true)
        TimelineViewMemory.saveShowAll(null, false)
        assertEquals(true, TimelineViewMemory.showAll("/p/a.aurea"))
        assertNull(TimelineViewMemory.showAll("/p/b.aurea"))
        TimelineViewMemory.saveShowAll("/p/a.aurea", false)
        assertEquals(false, TimelineViewMemory.showAll("/p/a.aurea"))
    }

    @Test fun `a timeline da Edicao guarda zoom e rolagem por projeto`() {
        assertNull(StudioTimelineMemory.view("/p/a.aurea"))
        StudioTimelineMemory.save("/p/a.aurea", 4.5f, 300f)
        StudioTimelineMemory.save("/p/a.aurea", 0f, 10f)   // zoom inválido: ignorado
        StudioTimelineMemory.save(null, 3f, 1f)
        assertEquals(StudioTimelineMemory.View(4.5f, 300f), StudioTimelineMemory.view("/p/a.aurea"))
        StudioTimelineMemory.save("/p/a.aurea", 2f, -5f)
        assertEquals(StudioTimelineMemory.View(2f, 0f), StudioTimelineMemory.view("/p/a.aurea"))
        assertNull(StudioTimelineMemory.view("/p/b.aurea"))
    }
}
