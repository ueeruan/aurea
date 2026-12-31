package com.aurea.aurea.cut

import com.aurea.aurea.engine.LayerRow
import com.aurea.aurea.ui.theme.LayerType
import kotlin.math.abs
import kotlin.math.floor
import kotlin.math.roundToInt

// =============================================================================
//  AUREACUT · o modelo da tela. Aqui não há regra de edição: o motor
//  (EngineCut.cpp) corta, empurra e escolhe a faixa. Esta parte só organiza o
//  que ele devolve nas fileiras que a pessoa vê.
// =============================================================================

/** A ordem das fileiras na tela, de cima para baixo. */
internal enum class CutLaneKind { Main, Overlay, Text, Sticker, Effect, Audio }

internal class CutClip(
    val id: Long,
    val kind: Int,
    val start: Int,
    val end: Int,
    val track: Int,
    val main: Boolean,
    val adjustment: Boolean,
    val row: LayerRow? = null,
) {
    val length: Int get() = end - start
    fun has(frame: Int) = frame in start until end
}

internal class CutLane(val kind: CutLaneKind, val track: Int, val clips: List<CutClip>)

/** A emenda de dois clipes da trilha principal: o quadradinho da transição. */
internal class CutSeam(val outgoing: Long, val incoming: Long, val frame: Int) {
    fun touches(id: Long?) = id == outgoing || id == incoming
}

internal class CutBoard(val lanes: List<CutLane>) {
    val main: CutLane? = lanes.firstOrNull { it.kind == CutLaneKind.Main }
    val rest: List<CutLane> = lanes.filter { it.kind != CutLaneKind.Main }
    val seams: List<CutSeam> = main?.clips.orEmpty().zipWithNext()
        .filter { (a, b) -> a.end == b.start }.map { (a, b) -> CutSeam(a.id, b.id, b.start) }
    val end: Int = lanes.maxOfOrNull { lane -> lane.clips.maxOfOrNull { it.end } ?: 0 } ?: 0

    fun find(id: Long?): CutClip? = if (id == null) null else lanes.firstNotNullOfOrNull { lane -> lane.clips.firstOrNull { it.id == id } }
    fun laneOf(id: Long?): CutLane? = if (id == null) null else lanes.firstOrNull { lane -> lane.clips.any { it.id == id } }
    fun has(kind: CutLaneKind) = lanes.any { it.kind == kind }

    /** O clipe da trilha principal que o cabeçote atravessa (no fim do vídeo, o último). */
    fun mainAt(frame: Int): CutClip? = main?.clips?.let { list -> list.firstOrNull { it.has(frame) } ?: list.lastOrNull { frame >= it.end } }

    /** Começo e fim de todos os clipes, menos [except]: onde o arrasto encosta. */
    fun edges(except: Long): IntArray = buildSet {
        add(0)
        lanes.forEach { lane -> lane.clips.forEach { if (it.id != except) { add(it.start); add(it.end) } } }
    }.toIntArray()

    companion object { val Empty = CutBoard(emptyList()) }
}

internal object CutModel {
    fun of(row: LayerRow) = CutClip(row.id, row.kind, row.startFrame, row.endFrame, row.trackId, row.magnetic, row.adjustment, row)

    fun kindOf(clip: CutClip): CutLaneKind = when {
        clip.main -> CutLaneKind.Main
        clip.kind == LayerType.Audio.kind -> CutLaneKind.Audio
        clip.adjustment || clip.kind == LayerType.Adjustment.kind -> CutLaneKind.Effect
        clip.kind == LayerType.Text.kind -> CutLaneKind.Text
        clip.kind == LayerType.Video.kind || clip.kind == LayerType.Image.kind || clip.kind == LayerType.Group.kind -> CutLaneKind.Overlay
        else -> CutLaneKind.Sticker
    }

    /** Quem divide a mesma faixa fica na mesma fileira; a camada sem faixa tem a dela. */
    fun board(clips: List<CutClip>): CutBoard {
        val groups = LinkedHashMap<Pair<CutLaneKind, Long>, MutableList<CutClip>>()
        for (clip in clips) {
            if (clip.end <= clip.start) continue
            val kind = kindOf(clip)
            val key = when { kind == CutLaneKind.Main -> 0L; clip.track != 0 -> clip.track.toLong(); else -> -1L - clip.id }
            groups.getOrPut(kind to key) { mutableListOf() }.add(clip)
        }
        return CutBoard(groups.entries
            .sortedWith(compareBy({ it.key.first.ordinal }, { it.value.minOf(CutClip::track) }))
            .map { (key, list) -> CutLane(key.first, list.first().track, list.sortedBy(CutClip::start)) })
    }

    /** Encosta em [edges] quando está a menos de [reach] quadros; −1 = não encostou. */
    fun snap(frame: Int, edges: IntArray, reach: Float): Int {
        val near = edges.minByOrNull { abs(it - frame) } ?: return -1
        return if (abs(near - frame) <= reach) near else -1
    }

    /** O arrasto encosta pelo começo ou pelo fim do clipe, o que estiver mais perto. */
    fun snapSpan(start: Int, length: Int, edges: IntArray, reach: Float): Pair<Int, Int>? {
        val a = snap(start, edges, reach)
        val b = snap(start + length, edges, reach)
        val da = if (a < 0) Int.MAX_VALUE else abs(a - start)
        val db = if (b < 0) Int.MAX_VALUE else abs(b - start - length)
        return when {
            da == Int.MAX_VALUE && db == Int.MAX_VALUE -> null
            da <= db -> a to a
            else -> b - length to b
        }
    }

    /** Onde o clipe levantado cai na trilha principal: a emenda mais perto do dedo. */
    fun dropSeam(main: CutLane, lifted: Long, frame: Int): Int {
        val seams = main.clips.flatMap { listOf(it.start, it.end) }.distinct()
        val own = main.clips.firstOrNull { it.id == lifted }
        val best = seams.minByOrNull { abs(it - frame) } ?: 0
        return if (own != null && (best == own.start || best == own.end)) own.start else best
    }

    /** Minutos e segundos do transporte. */
    fun clock(frame: Int, fps: Float): String {
        val s = floor(frame / fps.coerceAtLeast(1f) + 1e-4f).toInt().coerceAtLeast(0)
        return "%02d:%02d".format(java.util.Locale.ROOT, s / 60, s % 60)
    }

    /** A duração no canto do clipe escolhido. */
    fun seconds(frames: Int, fps: Float): String = "%.1fs".format(java.util.Locale.ROOT, frames / fps.coerceAtLeast(1f))

    private val steps = floatArrayOf(.1f, .2f, .5f, 1f, 2f, 3f, 5f, 10f, 15f, 30f, 60f, 120f, 300f, 600f)

    /** De quantos em quantos quadros a régua escreve um tempo, com pelo menos [minPx] entre eles. */
    fun rulerStep(pxPerFrame: Float, fps: Float, minPx: Float): Int {
        val rate = fps.coerceAtLeast(1f)
        val s = steps.firstOrNull { it * rate * pxPerFrame >= minPx } ?: steps.last()
        return (s * rate).roundToInt().coerceAtLeast(1)
    }

    fun rulerLabel(frame: Int, step: Int, fps: Float): String {
        val rate = fps.coerceAtLeast(1f)
        if (step < rate.roundToInt()) {
            val rest = frame % rate.roundToInt()
            if (rest != 0) return "${rest}f"
        }
        return clock(frame, fps)
    }
}
