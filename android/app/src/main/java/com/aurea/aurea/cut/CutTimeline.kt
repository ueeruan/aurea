package com.aurea.aurea.cut

import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.AnimationState
import androidx.compose.animation.core.animateDecay
import androidx.compose.animation.core.exponentialDecay
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.runtime.withFrameNanos
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.clipToBounds
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.RoundRect
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.graphics.drawscope.DrawScope
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.drawscope.clipPath
import androidx.compose.ui.graphics.drawscope.clipRect
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.input.pointer.PointerInputChange
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.input.pointer.positionChange
import androidx.compose.ui.input.pointer.util.VelocityTracker
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.CustomAccessibilityAction
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.customActions
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.stateDescription
import androidx.compose.ui.text.TextMeasurer
import androidx.compose.ui.text.drawText
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.rememberTextMeasurer
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Constraints
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.IntSize
import androidx.compose.ui.unit.dp
import com.aurea.aurea.R
import com.aurea.aurea.editor.EditWaveCache
import com.aurea.aurea.editor.drawWave
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.LayerType
import com.aurea.aurea.ui.theme.tocavel
import kotlinx.coroutines.Job
import kotlinx.coroutines.launch
import kotlin.math.abs
import kotlin.math.floor
import kotlin.math.max
import kotlin.math.min
import kotlin.math.roundToInt

// =============================================================================
//  AUREACUT · a linha do tempo. O cabeçote fica parado no meio e o vídeo anda
//  por baixo dele; a trilha principal não sai da tela e as outras faixas rolam.
//  Tocar escolhe, puxar a borda apara, segurar levanta o clipe.
// =============================================================================

private const val RULER = 24f
private const val MAIN = 54f
private const val GAP = 6f
private const val HANDLE = 15f

private fun heightOf(kind: CutLaneKind) = when (kind) {
    CutLaneKind.Main -> MAIN
    CutLaneKind.Overlay -> 40f
    CutLaneKind.Audio -> 36f
    else -> 30f
}

/** Uma fileira abaixo da principal: uma faixa, ou o convite para criar a primeira. */
private class CutRow(val lane: CutLane?, val hint: CutLaneKind?, val top: Float, val height: Float)

private fun rowsOf(board: CutBoard): List<CutRow> {
    val rows = ArrayList<CutRow>()
    var y = 0f
    fun add(lane: CutLane?, hint: CutLaneKind?, h: Float) { rows += CutRow(lane, hint, y, h); y += h + GAP }
    board.rest.forEach { add(it, null, heightOf(it.kind)) }
    if (board.main != null) {
        if (!board.has(CutLaneKind.Audio)) add(null, CutLaneKind.Audio, 34f)
        if (!board.has(CutLaneKind.Text)) add(null, CutLaneKind.Text, 34f)
    }
    return rows
}

/** O clipe levantado pelo dedo. */
private class CutLift(val clip: CutClip, val view0: Float, val x0: Float, val y0: Float) {
    var x by mutableStateOf(x0)
    var y by mutableStateOf(y0)
}

private class CutDrop(val start: Int, val toMain: Boolean, val toOverlay: Boolean, val laneOf: Long, val row: CutRow?, val snapped: Int)

private sealed interface CutHit {
    data class Clip(val clip: CutClip) : CutHit
    data class Edge(val clip: CutClip, val left: Boolean) : CutHit
    data class Seam(val seam: CutSeam) : CutHit
    data class Hint(val kind: CutLaneKind) : CutHit
    data object Mute : CutHit
    data object Empty : CutHit
}

@Composable
internal fun CutTimeline(
    store: EditorStore, state: CutState, board: CutBoard, modifier: Modifier = Modifier,
    onAddMedia: () -> Unit, onHint: (CutLaneKind) -> Unit, onSeam: (CutSeam) -> Unit, onTap: () -> Unit,
) {
    val haptic = LocalHapticFeedback.current
    val scope = rememberCoroutineScope()
    val texts = rememberTextMeasurer(64)
    val waves = remember(store) { EditWaveCache() }
    val rows = remember(board) { rowsOf(board) }
    val fps = store.project.fps.takeIf { it > 0f } ?: 30f
    var lift by remember { mutableStateOf<CutLift?>(null) }
    val fling = remember { arrayOfNulls<Job>(1) }
    // O motor está em modo de busca (dedo ou impulso): só um lado abre e fecha.
    val seeking = remember { booleanArrayOf(false) }
    val liveBoard by rememberUpdatedState(board)
    val liveRows by rememberUpdatedState(rows)
    val liveFps by rememberUpdatedState(fps)
    val addMedia by rememberUpdatedState(onAddMedia)
    val hint by rememberUpdatedState(onHint)
    val seamTap by rememberUpdatedState(onSeam)
    val tapped by rememberUpdatedState(onTap)
    val hintAudio = stringResource(R.string.ac_add_audio)
    val hintText = stringResource(R.string.ac_add_text)
    val label = stringResource(R.string.ac_timeline)
    val mainMuted = board.main?.clips.orEmpty().let { list -> list.any { it.row?.hasSound == true } && list.none { it.row?.hasSound == true && it.row.muted.not() } }

    BoxWithConstraints(modifier.clipToBounds().background(AureaColors.EditorCanvas)) {
        val density = androidx.compose.ui.platform.LocalDensity.current.density
        val widthPx = constraints.maxWidth.toFloat()
        val heightPx = constraints.maxHeight.toFloat()
        val dp = density

        fun scale() = state.zoom * dp / liveFps
        fun view() = if (state.hold.isNaN()) store.playhead.toFloat() else state.hold
        fun maxScroll() = ((liveRows.lastOrNull()?.let { it.top + it.height + 14f } ?: 0f) * dp - (heightPx - (RULER + MAIN + GAP * 2) * dp)).coerceAtLeast(0f)
        fun restTop() = (RULER + MAIN + GAP * 2) * dp - state.scrollY.coerceIn(0f, maxScroll())

        fun hit(p: Offset): CutHit {
            val s = scale()
            val origin = widthPx / 2f - view() * s
            fun x(frame: Int) = origin + frame * s
            val mainTop = RULER * dp + GAP * dp / 2
            val b = liveBoard
            val selected = b.find(store.primary)
            // As alças do clipe escolhido vêm primeiro: ficam por fora dele e valem mais que o vizinho.
            if (selected != null && selected.row?.locked != true) {
                val top: Float; val bottom: Float
                if (selected.main) { top = mainTop; bottom = top + MAIN * dp }
                else { val row = liveRows.firstOrNull { r -> r.lane?.clips?.any { it.id == selected.id } == true }; top = restTop() + (row?.top ?: 0f) * dp; bottom = top + (row?.height ?: 0f) * dp }
                if (p.y in top - 6 * dp..bottom + 6 * dp && (selected.main || p.y > mainTop + MAIN * dp)) {
                    val l = x(selected.start); val r = x(selected.end)
                    val inner = min(10f * dp, (r - l) / 3f)
                    if (p.x in l - 26 * dp..l + inner) return CutHit.Edge(selected, true)
                    if (p.x in r - inner..r + 26 * dp) return CutHit.Edge(selected, false)
                }
            }
            if (p.y in mainTop..mainTop + MAIN * dp) {
                if (b.main != null && p.x in origin - 60 * dp..origin - 8 * dp) return CutHit.Mute
                if (state.zoom > 14f) b.seams.firstOrNull { abs(p.x - x(it.frame)) < 16 * dp && !it.touches(store.primary) }?.let { return CutHit.Seam(it) }
                b.main?.clips?.firstOrNull { p.x >= x(it.start) && p.x < x(it.end) }?.let { return CutHit.Clip(it) }
                return CutHit.Empty
            }
            if (p.y > mainTop + MAIN * dp) {
                val y = (p.y - restTop()) / dp
                val row = liveRows.firstOrNull { y >= it.top - GAP / 2 && y < it.top + it.height + GAP / 2 } ?: return CutHit.Empty
                if (row.hint != null) return if (p.x > max(origin, 8 * dp)) CutHit.Hint(row.hint) else CutHit.Empty
                row.lane?.clips?.firstOrNull { p.x >= x(it.start) - 4 * dp && p.x < x(it.end) + 4 * dp }?.let { return CutHit.Clip(it) }
            }
            return CutHit.Empty
        }

        /** Onde o clipe levantado cai se o dedo soltar agora. */
        fun drop(l: CutLift): CutDrop {
            val s = scale()
            val b = liveBoard
            val moved = ((l.x - l.x0) / s + (view() - l.view0)).roundToInt()
            var start = max(0, l.clip.start + moved)
            val mainBottom = (RULER + GAP / 2 + MAIN) * dp
            val finger = (view() + (l.x - widthPx / 2f) / s).roundToInt()
            val main = b.main
            val overMain = l.y < mainBottom + 4 * dp
            if (l.clip.main) {
                if (!overMain || main == null) return CutDrop(start, false, true, 0, null, -1)
                return CutDrop(CutModel.dropSeam(main, l.clip.id, finger), true, false, 0, null, -1)
            }
            val kind = CutModel.kindOf(l.clip)
            if (overMain && kind == CutLaneKind.Overlay)
                return CutDrop(if (main == null) 0 else CutModel.dropSeam(main, l.clip.id, finger), true, false, 0, null, -1)
            var snapped = -1
            if (store.snapping) {
                CutModel.snapSpan(start, l.clip.length, b.edges(l.clip.id) + store.playhead, 9f * dp / s)?.let { (at, edge) -> if (at >= 0) { start = at; snapped = edge } }
            }
            val y = (l.y - restTop()) / dp
            val mine = liveRows.filter { it.lane?.kind == kind }
            val over = mine.firstOrNull { y >= it.top - GAP / 2 && y < it.top + it.height + GAP / 2 }
            val laneOf = when {
                over != null -> over.lane!!.clips.firstOrNull { it.id != l.clip.id }?.id ?: 0L
                mine.isNotEmpty() && y >= mine.last().top + mine.last().height && mine.last().lane!!.clips.size > 1 -> -1L
                else -> 0L
            }
            return CutDrop(start, false, false, laneOf, over ?: mine.lastOrNull(), snapped)
        }

        // Clipe levantado perto da borda: o vídeo rola sozinho.
        LaunchedEffect(lift) {
            val l = lift ?: return@LaunchedEffect
            var last = withFrameNanos { it }
            while (true) {
                val now = withFrameNanos { it }
                val dt = (now - last) / 1e9f
                last = now
                val zone = 44f * dp
                val push = when { l.x < zone -> (l.x - zone) / zone; l.x > widthPx - zone -> (l.x - (widthPx - zone)) / zone; else -> 0f }
                if (push != 0f) state.hold = (view() + push * 520f * dp * dt / scale()).coerceIn(0f, liveBoard.end.toFloat() + liveFps * 4)
            }
        }

        Canvas(
            Modifier.fillMaxSize().testTag("cut.timeline")
                .semantics {
                    contentDescription = label
                    stateDescription = CutModel.clock(store.playhead, fps)
                    customActions = board.lanes.flatMap { it.clips }.sortedBy { abs(it.start - store.playhead) }.take(12).map { clip ->
                        CustomAccessibilityAction("${clip.row?.name.orEmpty()} ${CutModel.clock(clip.start, fps)}") { store.select(clip.id, openOptions = false); true }
                    }
                }
                .pointerInput(store, state, widthPx, heightPx) {
                    awaitEachGesture {
                        val down = awaitFirstDown(requireUnconsumed = false)
                        fling[0]?.let { job -> fling[0] = null; job.cancel() }
                        val wasFlinging = seeking[0]
                        val target = hit(down.position)
                        var mode = 0   // 1 anda, 2 rola as faixas, 3 zoom, 4 apara, 5 levantado
                        val velocity = VelocityTracker()
                        var pos = view()
                        var span = 0f
                        val slop = viewConfiguration.touchSlop
                        val edge = target as? CutHit.Edge
                        val trim = edge?.let { TrimDrag(store, state, it.clip, it.left, liveBoard.edges(it.clip.id), store.playhead) }
                        val limit = System.nanoTime() + viewConfiguration.longPressTimeoutMillis * 1_000_000L
                        while (true) {
                            val liftable = mode == 0 && target is CutHit.Clip && target.clip.row?.locked != true
                            val event = if (liftable) {
                                val left = (limit - System.nanoTime()) / 1_000_000L
                                if (left <= 0) null else withTimeoutOrNull(left) { awaitPointerEvent() }
                            } else awaitPointerEvent()
                            if (event == null) {
                                // Segurou: o clipe sai do lugar e segue o dedo.
                                val clip = (target as CutHit.Clip).clip
                                if (store.playing) store.pause()
                                haptic.performHapticFeedback(HapticFeedbackType.LongPress)
                                if (store.primary != clip.id) store.select(clip.id, openOptions = false)
                                if (seeking[0]) { seeking[0] = false; store.scrubEnd() }
                                state.hold = view()
                                lift = CutLift(clip, view(), down.position.x, down.position.y)
                                mode = 5
                                continue
                            }
                            val pressed = event.changes.filter(PointerInputChange::pressed)
                            if (pressed.isEmpty()) {
                                event.changes.forEach { it.consume() }
                                when (mode) {
                                    0 -> {
                                        if (wasFlinging) { seeking[0] = false; store.scrubEnd() }
                                        state.hold = Float.NaN
                                        when (target) {
                                            is CutHit.Seam -> seamTap(target.seam)
                                            is CutHit.Hint -> hint(target.kind)
                                            CutHit.Mute -> liveBoard.main?.clips.orEmpty().filter { it.row?.hasSound == true }.let { list ->
                                                if (list.isNotEmpty()) store.setLayersAudioMuted(list.map { it.id }, list.any { it.row?.muted == false })
                                            }
                                            is CutHit.Clip -> {
                                                tapped()
                                                val clip = target.clip
                                                val frame = (view() + (down.position.x - widthPx / 2f) / scale())
                                                val key = store.keyframes[clip.id].orEmpty().map { it.time + clip.start - (clip.row?.offsetFrames ?: 0) }
                                                    .minByOrNull { abs(it - frame) }?.takeIf { store.primary == clip.id && abs(it - frame) * scale() < 10 * dp }
                                                if (key != null) store.seek(key)
                                                else if (store.primary == clip.id) store.clearSelection()
                                                else store.select(clip.id, openOptions = false)
                                            }
                                            CutHit.Empty -> { tapped(); store.clearSelection() }
                                            is CutHit.Edge -> Unit
                                        }
                                    }
                                    1 -> {
                                        val v = velocity.calculateVelocity().x
                                        fling[0] = scope.launch {
                                            var last = 0f
                                            try {
                                                if (abs(v) > 160 * dp) AnimationState(0f, -v).animateDecay(exponentialDecay(1.35f)) {
                                                    pos = (pos + (value - last) / scale()).coerceIn(0f, liveBoard.end.toFloat())
                                                    last = value
                                                    state.hold = pos
                                                    store.scrubTo(pos.roundToInt())
                                                    if (pos <= 0f || pos >= liveBoard.end) cancelAnimation()
                                                }
                                            } finally {
                                                // Outro dedo pode ter assumido o arrasto: aí quem fecha é ele.
                                                if (fling[0] === coroutineContext[Job]) { seeking[0] = false; store.scrubEnd(); state.hold = Float.NaN; fling[0] = null }
                                            }
                                        }
                                    }
                                    4 -> trim?.let { t ->
                                        t.finish()
                                        val goal = store.playhead.toFloat()
                                        fling[0] = scope.launch {
                                            try { Animatable(view()).animateTo(goal, tween(180)) { state.hold = value } } finally { if (fling[0] === coroutineContext[Job]) { state.hold = Float.NaN; fling[0] = null } }
                                        }
                                    }
                                    5 -> lift?.let { l ->
                                        val d = drop(l)
                                        lift = null
                                        when {
                                            abs(l.x - l.x0) < slop && abs(l.y - l.y0) < slop && view() == l.view0 -> Unit
                                            l.clip.main && d.toOverlay -> store.cutToOverlay(l.clip.id, d.start)
                                            l.clip.main -> if (d.start != l.clip.start) store.reorderClip(l.clip.id, d.start.toLong())
                                            d.toMain -> store.cutToMain(l.clip.id, d.start)
                                            else -> store.cutPlace(l.clip.id, d.start, 0, d.laneOf)
                                        }
                                        state.hold = Float.NaN
                                    }
                                }
                                break
                            }
                            if (pressed.size > 1 && mode != 4 && mode != 5) {
                                val d = abs(pressed[0].position.x - pressed[1].position.x).coerceAtLeast(24 * dp)
                                if (mode != 3) {
                                    if (seeking[0]) { seeking[0] = false; store.scrubEnd() }
                                    state.hold = Float.NaN
                                    mode = 3
                                } else if (span > 0f) state.zoom = (state.zoom * d / span).coerceIn(4f, 720f)
                                span = d
                                event.changes.forEach { it.consume() }
                                continue
                            }
                            if (mode == 3) { event.changes.forEach { it.consume() }; continue }
                            val p = pressed.first()
                            val total = p.position - down.position
                            if (mode == 0) {
                                if (abs(total.x) < slop && abs(total.y) < slop) continue
                                mode = when {
                                    trim != null -> 4
                                    abs(total.y) > abs(total.x) * 1.2f && down.position.y > (RULER + MAIN) * dp && maxScroll() > 0f -> 2
                                    else -> 1
                                }
                                if (store.playing) store.pause()
                                if (mode == 1 && !seeking[0]) { seeking[0] = true; store.scrubStart(pos.roundToInt()) }
                                if (mode != 1 && seeking[0]) { seeking[0] = false; store.scrubEnd() }
                                if (mode == 4) trim?.start(view())
                            }
                            when (mode) {
                                1 -> {
                                    velocity.addPosition(p.uptimeMillis, p.position)
                                    pos = (pos - p.positionChange().x / scale()).coerceIn(0f, liveBoard.end.toFloat())
                                    state.hold = pos
                                    store.scrubTo(pos.roundToInt())
                                }
                                2 -> state.scrollY = (state.scrollY - p.positionChange().y).coerceIn(0f, maxScroll())
                                4 -> if (trim?.move(total.x / scale(), 9f * dp / scale()) == true) haptic.performHapticFeedback(HapticFeedbackType.TextHandleMove)
                                5 -> lift?.let { l ->
                                    val before = drop(l).snapped
                                    l.x = p.position.x; l.y = p.position.y
                                    val now = drop(l).snapped
                                    if (now >= 0 && now != before) haptic.performHapticFeedback(HapticFeedbackType.TextHandleMove)
                                }
                            }
                            p.consume()
                        }
                    }
                },
        ) {
            val s = scale()
            val at = view()
            val origin = size.width / 2f - at * s
            val generation = store.thumbnailGeneration
            val lifted = lift
            val dropping = lifted?.let(::drop)
            drawRuler(texts, origin, s, fps, max(board.end, 0), dp)
            store.markers.frames.forEach { frame ->
                val x = origin + frame * s
                if (x in 0f..size.width) drawCircle(AureaColors.Keyframe, 2.6f * dp, Offset(x, (RULER - 3f) * dp))
            }
            val mainTop = (RULER + GAP / 2) * dp
            val selected = store.selection

            // Faixas de baixo: rolam e somem atrás da principal.
            clipRect(top = mainTop + (MAIN + GAP / 2) * dp) {
                val base = restTop()
                for (row in rows) {
                    val top = base + row.top * dp
                    if (top > size.height || top + row.height * dp < 0f) continue
                    if (row.hint != null) {
                        val left = max(origin, 10 * dp)
                        val text = if (row.hint == CutLaneKind.Audio) hintAudio else hintText
                        drawRoundRect(AureaColors.EditorRowPill, Offset(left, top), Size(max(size.width - left + 12 * dp, 0f), row.height * dp), CornerRadius(8 * dp))
                        drawCutIcon(CutIcon.Plus, Offset(left + 9 * dp, top + row.height * dp / 2 - 8 * dp), 16 * dp, AureaColors.Muted)
                        val m = texts.measure(text, AureaType.of(12.5f, color = AureaColors.Muted), maxLines = 1)
                        drawText(m, topLeft = Offset(left + 31 * dp, top + (row.height * dp - m.size.height) / 2))
                        continue
                    }
                    for (clip in row.lane!!.clips) {
                        if (clip.id == lifted?.clip?.id) continue
                        drawClip(store, waves, texts, generation, clip, row.lane.kind, top, row.height * dp, origin, s, fps, clip.id in selected, dp)
                    }
                }
            }

            // A trilha principal.
            board.main?.clips?.forEach { clip ->
                if (clip.id != lifted?.clip?.id || dropping?.toMain == true) drawClip(store, waves, texts, generation, clip, CutLaneKind.Main, mainTop, MAIN * dp, origin, s, fps, clip.id in selected, dp, if (clip.id == lifted?.clip?.id) .35f else 1f)
            }
            if (board.main != null && origin > 0f) {
                val box = 40 * dp
                drawRoundRect(AureaColors.EditorRowPill, Offset(origin - box - 12 * dp, mainTop + (MAIN * dp - box) / 2), Size(box, box), CornerRadius(9 * dp))
                drawCutIcon(if (mainMuted) CutIcon.Muted else CutIcon.Volume, Offset(origin - box / 2 - 22 * dp, mainTop + MAIN * dp / 2 - 10 * dp), 20 * dp, if (mainMuted) AureaColors.Accent else AureaColors.Muted)
            }
            store.modelRevision   // a emenda acende mesmo quando a lista de camadas não muda
            if (state.zoom > 14f && lifted == null) board.seams.forEach { seam ->
                if (seam.touches(store.primary)) return@forEach   // ali ficam as alças do escolhido
                val x = origin + seam.frame * s
                if (x < -20 * dp || x > size.width + 20 * dp) return@forEach
                val on = board.main!!.clips.firstOrNull { it.id == seam.incoming }?.let { store.cutTransition(it.id) != 0 } == true
                val half = 9.5f * dp
                drawRoundRect(if (on) AureaColors.Accent else Color.White, Offset(x - half, mainTop + MAIN * dp / 2 - half), Size(half * 2, half * 2), CornerRadius(5 * dp))
                drawCutIcon(CutIcon.Transition, Offset(x - 6.5f * dp, mainTop + MAIN * dp / 2 - 6.5f * dp), 13 * dp, if (on) AureaColors.OnAccent else Color.Black)
            }

            // A moldura e as alças do escolhido ficam por cima de tudo.
            if (lifted == null) board.find(store.primary)?.let { clip ->
                val row = rows.firstOrNull { r -> r.lane?.clips?.any { it.id == clip.id } == true }
                val top = if (clip.main) mainTop else restTop() + (row?.top ?: 0f) * dp
                val h = if (clip.main) MAIN * dp else (row?.height ?: 0f) * dp
                clipRect(top = if (clip.main) 0f else mainTop + (MAIN + GAP / 2) * dp) { drawSelection(clip, top, h, origin, s, fps, texts, dp) }
            }

            // O clipe levantado e onde ele cai.
            if (lifted != null && dropping != null) {
                val kind = if (dropping.toMain) CutLaneKind.Main else if (lifted.clip.main) CutLaneKind.Overlay else CutModel.kindOf(lifted.clip)
                if (dropping.toMain) {
                    val x = origin + dropping.start * s
                    drawLine(AureaColors.Accent, Offset(x, mainTop - 3 * dp), Offset(x, mainTop + (MAIN + 3) * dp), 3.5f * dp, StrokeCap.Round)
                    val h = heightOf(CutLaneKind.Overlay) * dp
                    val w = min(lifted.clip.length * s, 120 * dp)
                    val ghost = CutClip(lifted.clip.id, lifted.clip.kind, lifted.clip.start, lifted.clip.end, 0, true, lifted.clip.adjustment, lifted.clip.row)
                    drawClip(store, waves, texts, generation, ghost, CutLaneKind.Overlay, lifted.y - h / 2, h, lifted.x - w / 2 - ghost.start * s, s, fps, true, dp, .82f, w)
                } else {
                    val h = heightOf(kind) * dp
                    val top = dropping.row?.takeIf { dropping.laneOf >= 0 }?.let { restTop() + it.top * dp } ?: max(lifted.y - h / 2, mainTop + (MAIN + GAP) * dp)
                    val shift = (dropping.start - lifted.clip.start) * s
                    drawClip(store, waves, texts, generation, lifted.clip, kind, top, h, origin + shift, s, fps, true, dp, .85f)
                    if (dropping.snapped >= 0) drawLine(AureaColors.Accent, Offset(origin + dropping.snapped * s, RULER * dp), Offset(origin + dropping.snapped * s, size.height), 1.5f * dp)
                }
            }

            // O cabeçote.
            val px = size.width / 2f
            drawLine(Color.Black.copy(alpha = .45f), Offset(px, 3 * dp), Offset(px, size.height), 4 * dp, StrokeCap.Round)
            drawLine(Color.White, Offset(px, 3 * dp), Offset(px, size.height), 2 * dp, StrokeCap.Round)
        }

        // "+" fixo na direita: entra mídia na trilha principal.
        val add = stringResource(R.string.ac_add_media)
        Box(
            Modifier.align(Alignment.TopEnd).offset { IntOffset((-10 * dp).roundToInt(), ((RULER + GAP / 2 + (MAIN - 42) / 2) * dp).roundToInt()) }
                .size(42.dp).clip(RoundedCornerShape(10.dp)).background(Color.White).semantics { contentDescription = add }.testTag("cut.timeline.add").tocavel { addMedia() },
            contentAlignment = Alignment.Center,
        ) { CutGlyph(CutIcon.Plus, Color.Black, 24.dp) }
    }
}

/**
 * Aparar com o dedo. O motor apara a cada passo (é ele que segura o limite da
 * mídia e empurra os vizinhos) e a prévia mostra o quadro da borda.
 */
private class TrimDrag(private val store: EditorStore, private val state: CutState, private val clip: CutClip, private val left: Boolean, edges: IntArray, playhead: Int) {
    private val targets = edges + playhead
    private var view0 = 0f
    private var last = Int.MIN_VALUE
    private var snapped = false
    private var open = false

    fun start(view: Float) {
        view0 = view
        state.hold = view
        store.beginGesture("aparar")
        open = true
    }

    private fun now() = store.layers.firstOrNull { it.id == clip.id }

    /** [frames] desde o começo do arrasto. Devolve true quando acabou de encostar. */
    fun move(frames: Float, reach: Float): Boolean {
        val edge = if (left) clip.start else clip.end
        var goal = (edge + frames).roundToInt()
        val free = !(left && clip.main)
        val snap = if (free && store.snapping) CutModel.snap(goal, targets, reach) else -1
        if (snap >= 0) goal = snap
        goal = if (left) min(goal, clip.end - 1) else max(goal, clip.start + 1)
        val hit = snap >= 0 && !snapped
        snapped = snap >= 0
        if (goal == last) return hit
        last = goal
        val row = now() ?: return false
        if (left && clip.main) {
            // Na trilha principal o clipe fica no lugar e encolhe: quem anda é a vista.
            val applied = clip.length - (row.endFrame - row.startFrame)
            val step = goal - clip.start - applied
            if (step != 0) store.trimStart(clip.id, row.startFrame + step)
            val after = now() ?: return false
            state.hold = view0 - (clip.length - (after.endFrame - after.startFrame))
            store.seek(after.startFrame)
        } else if (left) {
            store.trimStart(clip.id, max(goal, 0))
            now()?.let { store.seek(it.startFrame) }
        } else {
            store.trimEnd(clip.id, goal)
            now()?.let { store.seek(it.endFrame - 1) }
        }
        return hit
    }

    fun finish() { if (open) { open = false; store.endGesture() } }
}

private fun DrawScope.drawRuler(texts: TextMeasurer, origin: Float, s: Float, fps: Float, end: Int, dp: Float) {
    val step = CutModel.rulerStep(s, fps, 62f * dp)
    val style = AureaType.of(10f, color = AureaColors.Subtle)
    var frame = max(0, floor(-origin / s / step).toInt() * step)
    while (true) {
        val x = origin + frame * s
        if (x > size.width || frame > end + step * 40) break
        val m = texts.measure(CutModel.rulerLabel(frame, step, fps), style, maxLines = 1)
        drawText(m, topLeft = Offset(x - m.size.width / 2f, 5f * dp))
        drawCircle(AureaColors.TickWeak, 1.2f * dp, Offset(x + step * s / 2f, 12f * dp))
        frame += step
    }
}

private fun colorOf(kind: CutLaneKind): Color = when (kind) {
    CutLaneKind.Text -> LayerType.Text.color
    CutLaneKind.Sticker -> LayerType.Shape.color
    CutLaneKind.Effect -> LayerType.Adjustment.color
    CutLaneKind.Audio -> LayerType.Audio.color
    else -> LayerType.Video.color
}

private fun iconOf(clip: CutClip, kind: CutLaneKind): CutIcon = when (kind) {
    CutLaneKind.Text -> CutIcon.Text
    CutLaneKind.Effect -> CutIcon.Effects
    CutLaneKind.Audio -> CutIcon.Music
    CutLaneKind.Sticker -> if (clip.kind == LayerType.Shape.kind) CutIcon.Sticker else CutIcon.Diamond3D
    else -> CutIcon.Folder
}

private fun DrawScope.drawClip(
    store: EditorStore, waves: EditWaveCache, texts: TextMeasurer, generation: Int, clip: CutClip, lane: CutLaneKind,
    top: Float, h: Float, origin: Float, s: Float, fps: Float, selected: Boolean, dp: Float, alpha: Float = 1f, forced: Float = 0f,
) {
    val gap = if (lane == CutLaneKind.Main) .75f * dp else 0f
    val left = origin + clip.start * s + gap
    val w = (if (forced > 0f) forced else clip.length * s) - gap * 2
    if (left + w < 0f || left > size.width || w <= 0f) return
    val row = clip.row
    val shown = if (row?.visible == false) alpha * .4f else alpha
    val radius = CornerRadius(min(7f * dp, w / 2))
    val from = max(left, 0f)
    val to = min(left + w, size.width)
    val picture = (lane == CutLaneKind.Main || lane == CutLaneKind.Overlay) && (clip.kind == LayerType.Video.kind || clip.kind == LayerType.Image.kind) && row != null
    // Miniatura ainda carregando fica cinza: a cor da faixa piscaria no meio da tira.
    drawRoundRect((if (picture) AureaColors.Chip else colorOf(lane)).copy(alpha = shown), Offset(left, top), Size(w, h), radius)
    clipPath(Path().apply { addRoundRect(RoundRect(left, top, left + w, top + h, radius)) }) {
        if (picture) {
            val px = h.roundToInt().coerceIn(16, 192)
            var k = floor((from - left) / h).toInt().coerceAtLeast(0)
            while (left + k * h < to) {
                val frame = (clip.start + k * h / s).roundToInt().coerceIn(clip.start, max(clip.start, clip.end - 1))
                waves.thumbnail(store, clip.id, frame, px, generation, clip.start - row.offsetFrames)?.let { bitmap ->
                    val image = bitmap.asImageBitmap()
                    val side = min(image.width, image.height).coerceAtLeast(1)
                    drawImage(image, IntOffset((image.width - side) / 2, (image.height - side) / 2), IntSize(side, side),
                        IntOffset((left + k * h).roundToInt(), top.roundToInt()), IntSize(h.roundToInt() + 1, h.roundToInt()), alpha = shown)
                }
                k++
            }
        } else {
            if (lane == CutLaneKind.Audio && row != null) drawWave(store, row, waves, generation, top + h * .2f, h * .8f, origin, s, from, to, dp, Color.White.copy(alpha = (if (row.muted) .18f else .42f) * shown))
            val at = max(from, 0f) + 7 * dp
            if (to - at > 22 * dp) {
                val size0 = min(15f * dp, h * .5f)
                val y = if (lane == CutLaneKind.Audio) top + 4 * dp else top + (h - size0) / 2
                drawCutIcon(iconOf(clip, lane), Offset(at, y), size0, Color.White.copy(alpha = .9f * shown))
                val room = (to - at - size0 - 10 * dp).toInt()
                if (room > 10 * dp) {
                    val m = texts.measure(row?.name.orEmpty(), AureaType.of(11.5f, FontWeight.W500, color = Color.White), overflow = TextOverflow.Ellipsis, maxLines = 1, softWrap = false, constraints = Constraints(maxWidth = room))
                    drawText(m, topLeft = Offset(at + size0 + 5 * dp, y + (size0 - m.size.height) / 2), alpha = .95f * shown)
                }
            }
        }
        if (picture && row.muted == true && row.hasSound && w > 30 * dp) drawCutIcon(CutIcon.Muted, Offset(max(left, 0f) + 5 * dp, top + h - 17 * dp), 13 * dp, Color.White.copy(alpha = shown))
        // Keyframes: um losango por instante.
        var lastX = Float.NEGATIVE_INFINITY
        store.keyframes[clip.id].orEmpty().filter { it.timelineVisible }.map { it.time }.distinct().sorted().forEach { time ->
            val x = origin + (time + clip.start - (row?.offsetFrames ?: 0)) * s
            if (x < left - 6 * dp || x > left + w + 6 * dp || x < 0f || x > size.width || x - lastX < 2 * dp) return@forEach
            lastX = x
            val r = (if (selected) 5.5f else 3.8f) * dp
            val y = top + h / 2
            val d = Path().apply { moveTo(x, y - r); lineTo(x + r, y); lineTo(x, y + r); lineTo(x - r, y); close() }
            drawPath(d, if (time + clip.start - (row?.offsetFrames ?: 0) == store.playhead) AureaColors.Accent else Color.White)
            drawPath(d, Color.Black.copy(alpha = .55f), style = Stroke(dp))
        }
    }
    if (selected && forced > 0f) drawRoundRect(Color.White, Offset(left, top), Size(w, h), radius, style = Stroke(2 * dp))
}

private fun DrawScope.drawSelection(clip: CutClip, top: Float, h: Float, origin: Float, s: Float, fps: Float, texts: TextMeasurer, dp: Float) {
    val left = origin + clip.start * s
    val right = origin + clip.end * s
    if (right < -30 * dp || left > size.width + 30 * dp) return
    val white = Color.White
    val locked = clip.row?.locked == true
    drawRect(white, Offset(left, top), Size(right - left, 2 * dp))
    drawRect(white, Offset(left, top + h - 2 * dp), Size(right - left, 2 * dp))
    val k = HANDLE * dp
    val r = CornerRadius(5 * dp)
    if (locked) {
        drawRoundRect(white, Offset(left, top), Size(right - left, h), CornerRadius(7 * dp), style = Stroke(2 * dp))
    } else {
        drawPath(Path().apply { addRoundRect(RoundRect(left - k, top, left + .5f * dp, top + h, topLeftCornerRadius = r, bottomLeftCornerRadius = r)) }, white)
        drawPath(Path().apply { addRoundRect(RoundRect(right - .5f * dp, top, right + k, top + h, topRightCornerRadius = r, bottomRightCornerRadius = r)) }, white)
        val bar = min(14 * dp, h * .45f)
        listOf(left - k / 2, right + k / 2).forEach { x -> drawLine(Color.Black.copy(alpha = .75f), Offset(x, top + (h - bar) / 2), Offset(x, top + (h + bar) / 2), 2.2f * dp, StrokeCap.Round) }
    }
    if (clip.main && right - left > 54 * dp) {
        val m = texts.measure(CutModel.seconds(clip.length, fps), AureaType.of(10f, FontWeight.W600, color = Color.White), maxLines = 1)
        val x = max(left, 0f) + 5 * dp
        drawRoundRect(Color.Black.copy(alpha = .55f), Offset(x, top + 5 * dp), Size(m.size.width + 8 * dp, m.size.height + 2 * dp), CornerRadius(4 * dp))
        drawText(m, topLeft = Offset(x + 4 * dp, top + 6 * dp))
    }
}
