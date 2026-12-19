package com.aurea.aurea.state

import com.aurea.aurea.engine.PodLayout
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertSame
import org.junit.Assert.assertTrue
import org.junit.Test
import java.nio.ByteBuffer
import java.nio.ByteOrder

/** `KeyframeSnapshot.updateDelta`: só as camadas que vieram do motor são relidas. */
class KeyframeSnapshotDeltaTest {
    private fun buffer(bytes: Int) = ByteBuffer.allocate(bytes).order(ByteOrder.nativeOrder())

    /** [layers]: (id, tempos dos keyframes ou null = não veio nesta leitura). */
    private fun read(snapshot: KeyframeSnapshot, revision: Long, vararg layers: Pair<Long, IntArray?>): Boolean? {
        val index = buffer(layers.size * KeyframeSnapshot.INDEX_BYTES)
        val total = layers.sumOf { it.second?.size ?: 0 }
        val rows = buffer(maxOf(1, total) * PodLayout.KEYFRAME_ROW_BYTES)
        var cursor = 0
        layers.forEachIndexed { i, (id, times) ->
            index.putLong(i * KeyframeSnapshot.INDEX_BYTES, id)
            index.putInt(i * KeyframeSnapshot.INDEX_BYTES + 8, times?.size ?: 0)
            index.putInt(i * KeyframeSnapshot.INDEX_BYTES + 12, if (times != null) 1 else 0)
            times?.forEach { t ->
                rows.putInt(cursor * PodLayout.KEYFRAME_ROW_BYTES + PodLayout.KF_OFF_TIME, t)
                cursor++
            }
        }
        return snapshot.updateDelta(index, layers.size, rows, revision)
    }

    @Test
    fun firstReadTakesEveryLayer() {
        val s = KeyframeSnapshot()
        assertEquals(true, read(s, 5, 1L to intArrayOf(0, 10), 2L to intArrayOf(3)))
        assertEquals(listOf(0, 10), s.map[1L]!!.map { it.time })
        assertEquals(listOf(3), s.map[2L]!!.map { it.time })
        assertEquals(5L, s.revision)
    }

    @Test
    fun onlyChangedLayerIsDecoded() {
        val s = KeyframeSnapshot()
        read(s, 5, 1L to intArrayOf(0, 10), 2L to intArrayOf(3))
        val untouched = s.map[2L]
        assertEquals(true, read(s, 6, 1L to intArrayOf(0, 12), 2L to null))
        assertEquals(listOf(0, 12), s.map[1L]!!.map { it.time })
        assertSame(untouched, s.map[2L])
        assertEquals(6L, s.revision)
    }

    @Test
    fun sameBytesKeepTheSameMap() {
        val s = KeyframeSnapshot()
        read(s, 5, 1L to intArrayOf(0, 10), 2L to intArrayOf(3))
        val map = s.map
        assertEquals(false, read(s, 7, 1L to intArrayOf(0, 10), 2L to null))
        assertSame(map, s.map)
        assertEquals(7L, s.revision)
    }

    @Test
    fun reorderOrRemovalChangesTheMap() {
        val s = KeyframeSnapshot()
        read(s, 5, 1L to intArrayOf(0), 2L to intArrayOf(3))
        assertTrue(read(s, 6, 2L to null, 1L to null)!!)
        assertEquals(listOf(2L, 1L), s.map.keys.toList())
        assertTrue(read(s, 7, 2L to null)!!)
        assertFalse(s.map.containsKey(1L))
    }

    @Test
    fun missingPreviousListAsksForFullRead() {
        val s = KeyframeSnapshot()
        read(s, 5, 1L to intArrayOf(0))
        assertNull(read(s, 6, 1L to null, 9L to null))
        s.clear()
        assertEquals(0L, s.revision)
    }
}
