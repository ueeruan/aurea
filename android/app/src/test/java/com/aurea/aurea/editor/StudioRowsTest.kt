package com.aurea.aurea.editor

import com.aurea.aurea.engine.KeyframeRow
import com.aurea.aurea.engine.LayerRow
import com.aurea.aurea.engine.TrackProperty
import com.aurea.aurea.ui.theme.LayerType
import java.nio.ByteBuffer
import org.junit.Assert.assertEquals
import org.junit.Test

/** As faixas da interface de Edição: ordem, faixa dividida, som embaixo e keyframes mostrados. */
class StudioRowsTest {
    private fun layer(id: Long, z: Int, track: Int = 0, start: Int = 0, kind: Int = LayerType.Video.kind) = LayerRow(
        id = id, kind = kind, zIndex = z, startFrame = start, endFrame = start + 30, opacity = 1f, flags = 1, effectCount = 0,
        maskCount = 0, keyframeCount = 0, blendMode = 0, parentIndex = -1, offsetFrames = 0, trackId = track,
        nameOffset = 0, nameLength = 0, nameBlob = ByteBuffer.allocate(0),
    )

    private fun key(property: Int, time: Int, visible: Boolean = true) = KeyframeRow(property, 0, time, 0f, 0, 0, visible)

    private fun ids(layers: List<LayerRow>) = studioRows(layers).map { row -> row.clips.map { it.id } }

    @Test fun frontLayerComesFirst() = assertEquals(listOf(listOf(2L), listOf(1L)), ids(listOf(layer(1, z = 1), layer(2, z = 0))))

    @Test fun piecesOfTheSameTrackShareTheRowInTimeOrder() =
        assertEquals(listOf(listOf(3L), listOf(1L, 2L)), ids(listOf(layer(2, z = 1, track = 7, start = 30), layer(1, z = 2, track = 7), layer(3, z = 0))))

    @Test fun soundStaysBelowTheVisualRows() =
        assertEquals(listOf(listOf(2L), listOf(1L)), ids(listOf(layer(1, z = 0, kind = LayerType.Audio.kind), layer(2, z = 1))))

    @Test fun bakedSpeedDoesNotFillTheRowWithKeys() {
        val own = listOf(key(0, 20), key(0, 5), key(0, 90, visible = false))
        val baked = List(60) { key(TrackProperty.TIME_REMAP, it) }
        assertEquals(listOf(5, 20), StudioKeys.visible(baked + own).map { it.time })
        // O tempo remapeado à mão continua aparecendo.
        assertEquals(listOf(0, 5, 20, 60), StudioKeys.visible(own + key(TrackProperty.TIME_REMAP, 0) + key(TrackProperty.TIME_REMAP, 60)).map { it.time })
    }
}
