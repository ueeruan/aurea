package com.aurea.aurea.editor

import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.drawscope.DrawScope
import com.aurea.aurea.editor.timeline.WaveGrid
import com.aurea.aurea.engine.LayerRow
import com.aurea.aurea.state.EditorStore
import kotlin.math.max
import kotlin.math.min
import kotlin.math.roundToInt

// Peças da timeline da Edição: encaixe, régua e onda (a conta do encaixe é testada na JVM).

/** A rolagem com o cabeçote no meio: do primeiro ao último quadro. */
internal fun clampCentered(offset: Float, duration: Int): Float =
    if (offset.isFinite()) offset.coerceIn(0f, duration.coerceAtLeast(0).toFloat()) else 0f

/** Indexes boundaries once per drag, with the original priority for equidistant targets. */
internal class EditSnapTargets(targets: IntArray) {
    private val ordered = LongArray(targets.size) { (targets[it].toLong() shl 32) or it.toLong() }.apply { sort() }

    fun closest(frame: Int, reach: Float): Int {
        val upper = lowerBound(frame)
        val lower = upper - 1
        val before = if (lower >= 0) frameAt(lower) else frame
        val after = if (upper < ordered.size) frameAt(upper) else frame
        val leftDistance = if (lower >= 0) frame.toLong() - before else Long.MAX_VALUE
        val rightDistance = if (upper < ordered.size) after.toLong() - frame else Long.MAX_VALUE
        val distance = min(leftDistance, rightDistance)
        if (distance == Long.MAX_VALUE || !(distance.toDouble() < reach.toDouble())) return frame
        return when {
            leftDistance < rightDistance -> before
            rightDistance < leftDistance -> after
            ordered[lowerBound(before)].toInt() < ordered[upper].toInt() -> before
            else -> after
        }
    }

    private fun frameAt(index: Int): Int = (ordered[index] shr 32).toInt()
    private fun lowerBound(frame: Int): Int = firstEditIndex(ordered.size) { frameAt(it) >= frame }
}

private inline fun firstEditIndex(count: Int, matches: (Int) -> Boolean): Int {
    var lo = 0
    var hi = count
    while (lo < hi) {
        val mid = lo + (hi - lo) / 2
        if (matches(mid)) hi = mid else lo = mid + 1
    }
    return lo
}

internal fun rulerStepFrames(pxPerFrame: Float, fps: Float, minGap: Float): Int {
    val seconds = intArrayOf(1, 2, 5, 10, 15, 30, 60, 120, 300, 600).firstOrNull { it * fps * pxPerFrame >= minGap } ?: 1200
    return (seconds * fps).roundToInt().coerceAtLeast(1)
}

internal fun DrawScope.drawWave(
    store: EditorStore,
    row: LayerRow,
    waves: EditWaveCache,
    generation: Int,
    top: Float,
    height: Float,
    originX: Float,
    pxPerFrame: Float,
    visibleLeft: Float,
    visibleRight: Float,
    dp: Float,
    color: Color,
    /** Faixa escura atrás da onda, só quando há onda (o som do vídeo, no computador). */
    band: Color? = null,
) {
    if (visibleRight - visibleLeft < 1f || pxPerFrame <= 0f) return
    val fpb = WaveGrid.framesPerBucket(1.5f * dp, pxPerFrame)
    val fromFrame = ((visibleLeft - originX) / pxPerFrame).toDouble()
    val toFrame = ((visibleRight - originX) / pxPerFrame).toDouble()
    val first = WaveGrid.bucketAt(max(fromFrame, row.startFrame.toDouble()), fpb)
    val last = WaveGrid.bucketAt(min(toFrame, row.endFrame.toDouble()) - 1e-6, fpb)
    if (last < first) return
    val wave = waves.get(store, row, fpb, generation, first, last) ?: return
    if (band != null) drawRect(band, Offset(visibleLeft, top), androidx.compose.ui.geometry.Size(visibleRight - visibleLeft, height))
    val stroke = max(1f, (fpb * pxPerFrame).toFloat() * 0.72f)
    val mid = top + height / 2f
    var b = first
    while (b <= last) {
        val v = wave.at(b) / 255f
        val x = (originX + (b + 0.5) * fpb * pxPerFrame).toFloat()
        b++
        if (v <= 0f) continue
        val half = v * height / 2f * 0.92f
        drawLine(color, Offset(x, mid - half), Offset(x, mid + half), strokeWidth = stroke)
    }
}

/**
 * Janelas da onda por clipe. O motor só é consultado quando a vista sai da
 * janela guardada, o degrau de zoom muda, o clipe muda de lugar ou chega
 * pedaço novo da onda: tocando, o quadro só lê números daqui.
 */
internal class EditWaveCache {
    class Wave(val first: Long, val count: Int, private val data: ByteArray) {
        fun at(k: Long): Int = if (k < first || k >= first + count) 0 else data[(k - first).toInt()].toInt() and 0xFF
    }

    private class Entry(
        val fpb: Double, val generation: Int, val start: Int, val end: Int, val offset: Int,
        val w0: Long, val w1: Long, val wave: Wave?,
    )

    private val entries = HashMap<Long, Entry>()
    private val buf: java.nio.ByteBuffer = java.nio.ByteBuffer.allocateDirect(MAX)
    private val win = LongArray(2)

    fun get(store: EditorStore, clip: LayerRow, fpb: Double, generation: Int, first: Long, last: Long): Wave? {
        if (last - first + 1 > MAX) return null
        entries[clip.id]?.let { e ->
            if (e.fpb == fpb && e.generation == generation && e.start == clip.startFrame && e.end == clip.endFrame &&
                e.offset == clip.offsetFrames && first >= e.w0 && last < e.w1) return e.wave
        }
        WaveGrid.window(first, last, MAX, win)
        val n = (win[1] - win[0]).toInt().coerceIn(0, MAX)
        buf.clear()
        val got = if (n > 0) store.queryWaveform(clip.id, win[0] * fpb, fpb, n, buf).coerceIn(0, n) else 0
        val wave = if (got > 0) Wave(win[0], got, ByteArray(got).also { buf.position(0); buf.get(it, 0, got) }) else null
        if (entries.size > 64) entries.clear()
        entries[clip.id] = Entry(fpb, generation, clip.startFrame, clip.endFrame, clip.offsetFrames, win[0], win[0] + n, wave)
        return wave
    }

    // 0.5.3: miniatura que o motor ainda não tinha → geração em que foi pedida. Sem
    // isto, cada clipe visível ainda sem miniatura fazia uma consulta bloqueante ao
    // motor (no lock do modelo que o render segura) a CADA desenho da timeline,
    // inclusive a cada quadro tocando. Só repergunta quando a geração de miniaturas
    // muda, como a timeline principal (ThumbStrip).
    private data class ThumbKey(val layer: Long, val frame: Int, val height: Int)
    private val thumbMisses = HashMap<ThumbKey, Int>()

    /** [origin]: o quadro da timeline em que a mídia do clipe começaria (início − deslocamento). */
    fun thumbnail(store: EditorStore, layer: Long, frame: Int, heightPx: Int, generation: Int, origin: Int) =
        ThumbKey(layer, frame - origin, heightPx).let { key ->
            if (thumbMisses[key] == generation) null
            else store.thumbnails.get(layer, frame, heightPx, origin = origin).also { bmp ->
                if (bmp == null) {
                    if (thumbMisses.size > MAX_THUMB_MISSES) thumbMisses.clear()
                    thumbMisses[key] = generation
                } else {
                    thumbMisses.remove(key)
                }
            }
        }

    private companion object { const val MAX = 4096; const val MAX_THUMB_MISSES = 512 }
}
