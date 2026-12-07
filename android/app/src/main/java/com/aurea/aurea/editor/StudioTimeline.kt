package com.aurea.aurea.editor

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.calculateCentroid
import androidx.compose.foundation.gestures.calculatePan
import androidx.compose.foundation.gestures.calculateZoom
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.Stable
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.runtime.snapshotFlow
import androidx.compose.runtime.withFrameNanos
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.foundation.layout.padding
import androidx.compose.ui.draw.clipToBounds
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.graphics.drawscope.DrawScope
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.drawscope.clipRect
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.input.pointer.positionChanged
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.onClick
import androidx.compose.ui.semantics.role
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.IntSize
import androidx.compose.ui.unit.dp
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.ui.geometry.RoundRect
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.StrokeJoin
import androidx.compose.ui.graphics.drawscope.clipPath
import androidx.compose.ui.graphics.drawscope.scale
import androidx.compose.ui.graphics.drawscope.translate
import androidx.compose.ui.text.TextMeasurer
import androidx.compose.ui.text.drawText
import androidx.compose.ui.text.font.FontStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.rememberTextMeasurer
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Constraints
import com.aurea.aurea.R
import com.aurea.aurea.editor.timeline.MarkerColors
import com.aurea.aurea.engine.KeyframeRow
import com.aurea.aurea.engine.LayerRow
import com.aurea.aurea.engine.TrackProperty
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.LayerType
import com.aurea.aurea.ui.theme.tocavel
import kotlin.math.abs
import kotlin.math.floor
import kotlin.math.max
import kotlin.math.min
import kotlin.math.roundToInt

// =============================================================================
//  AS FAIXAS DO ESTÚDIO (1.1.5). Cada faixa é uma linha do motor (`trackId`), da
//  frente para o fundo, com uma ou mais camadas lado a lado. O cabeçote fica
//  parado no meio e o conteúdo desliza embaixo dele.
//
//  Arrastar rola; pinça aproxima; toque escolhe. Só a camada escolhida tem alças
//  (aparar) e keyframes que respondem; segurar uma camada a move no tempo e entre
//  faixas; a alça da direita reordena a faixa. As regras são do motor.
// =============================================================================

private val RulerH = 46.dp
private val RulerSingleH = 36.dp
private val RowH = 36.dp
private val RowGap = 4.dp
private val EyeW = 38.dp
private val HandleW = 40.dp

/** Cor e ícone da camada no Estúdio. */
private fun studioLook(clip: LayerRow): Pair<Color, EditIcon> = when {
    clip.adjustment || clip.kind == LayerType.Adjustment.kind -> Color(0xFFA463F2) to EditIcon.Effects
    clip.kind == LayerType.Audio.kind -> Color(0xFF12B48B) to EditIcon.Music
    clip.kind == LayerType.Text.kind -> Color(0xFF7C6BFF) to EditIcon.Text
    clip.kind == LayerType.Shape.kind -> Color(0xFF2FA9EE) to EditIcon.Shapes
    clip.kind == LayerType.Null.kind -> Color(0xFFFA5F73) to EditIcon.NullObject
    clip.kind == LayerType.Camera.kind -> Color(0xFFF5B21B) to EditIcon.CameraView
    clip.kind == LayerType.Light.kind -> Color(0xFFE39A2D) to EditIcon.Adjust
    clip.kind == LayerType.Model3D.kind -> Color(0xFFF27F3D) to EditIcon.Cube
    clip.kind == LayerType.Particles.kind -> Color(0xFFE85FA8) to EditIcon.Particles
    clip.kind == LayerType.Group.kind -> Color(0xFF5F7BEA) to EditIcon.GroupLayers
    else -> Color(0xFF596274) to EditIcon.Media
}

/** Uma faixa: as camadas que dividem a mesma linha, em ordem de tempo. */
internal class StudioRow(val key: String, val clips: List<LayerRow>) {
    // `zIndex` 0 = a camada da frente.
    val front: LayerRow = clips.minBy { it.zIndex }
    val visible: Boolean get() = clips.any { it.visible }
    val audio: Boolean get() = front.kind == LayerType.Audio.kind

    /** Alguma OUTRA camada da faixa ocupa [start, end)? Devolve a primeira. */
    fun overlap(id: Long, start: Int, end: Int): LayerRow? = clips.firstOrNull { it.id != id && it.startFrame < end && it.endFrame > start }
}

/**
 * Os keyframes que a faixa mostra, em ordem de tempo. Aparar um clipe com curva de velocidade faz o
 * motor trocá-la por um tempo quadro a quadro: esses pontos não são do usuário e ficam de fora.
 */
internal object StudioKeys {
    private val cache = java.util.IdentityHashMap<List<KeyframeRow>, List<KeyframeRow>>()

    fun of(keys: List<KeyframeRow>?): List<KeyframeRow> {
        if (keys.isNullOrEmpty()) return emptyList()
        cache[keys]?.let { return it }
        if (cache.size > 256) cache.clear()
        return visible(keys).also { cache[keys] = it }
    }

    fun visible(keys: List<KeyframeRow>): List<KeyframeRow> {
        val remap = keys.filter { it.property == TrackProperty.TIME_REMAP }
        val baked = remap.size > 8 && remap.maxOf { it.time } - remap.minOf { it.time } < remap.size * 2
        return keys.filter { it.timelineVisible && !(baked && it.property == TrackProperty.TIME_REMAP) }.sortedBy { it.time }
    }
}

/** As faixas, da frente para o fundo; as de som vêm depois das visuais. Linha 0 (projeto antigo): a camada é a própria faixa. */
internal fun studioRows(layers: List<LayerRow>): List<StudioRow> =
    layers.groupBy { if (it.trackId != 0) "t${it.trackId}" else "l${it.id}" }
        .map { (key, clips) -> StudioRow(key, clips.sortedBy { it.startFrame }) }
        .sortedWith(compareBy({ it.audio }, { it.front.zIndex }))

/** Os índices das faixas do mesmo tipo (visual ou som) de [audio]: uma camada só anda entre elas. */
private fun studioSpan(rows: List<StudioRow>, audio: Boolean): IntRange {
    val visual = rows.count { !it.audio }
    return if (audio) visual until rows.size else 0 until visual
}

/**
 * Sobe ([up]) ou desce uma camada: sozinha na faixa, a faixa troca de lugar com a
 * vizinha; numa faixa dividida, ela sai para uma faixa própria desse lado.
 */
internal fun studioShift(store: EditorStore, layer: Long, up: Boolean): Boolean {
    val all = studioRows(store.layers)
    val audio = all.firstOrNull { row -> row.clips.any { it.id == layer } }?.audio ?: return false
    val rows = all.slice(studioSpan(all, audio))
    val index = rows.indexOfFirst { row -> row.clips.any { it.id == layer } }
    val row = rows.getOrNull(index) ?: return false
    val alone = row.clips.size == 1
    val anchor = when {
        up && alone -> rows.getOrNull(index - 1) ?: return false
        up -> row
        alone && index == rows.lastIndex -> return false
        alone -> rows.getOrNull(index + 2)
        else -> rows.getOrNull(index + 1)
    }
    return store.moveLayerToRow(layer, anchor?.clips?.first { it.id != layer }?.id ?: 0L, 0)
}

/** Leva a faixa inteira para logo acima de [before] (nulo = fundo), num passo de desfazer. */
private fun studioMoveRow(store: EditorStore, row: StudioRow, before: StudioRow?) {
    if (before === row) return
    store.beginGesture("mover faixa")
    val lead = row.clips.first()
    // A 1ª camada abre a faixa no lugar novo; as outras entram nela (não se sobrepõem no tempo).
    if (store.moveLayerToRow(lead.id, before?.front?.id ?: 0L, 0))
        row.clips.drop(1).forEach { store.moveLayerToRow(it.id, lead.id, 1) }
    store.endGesture()
}

/** Leva a camada para começar em [start]; se cair em cima da vizinha, ganha uma faixa própria logo acima. */
internal fun studioMoveTo(store: EditorStore, layer: LayerRow, start: Int) {
    val end = start + layer.endFrame - layer.startFrame
    store.beginGesture("mover")
    store.setLayerRanges(longArrayOf(layer.id), intArrayOf(start), intArrayOf(end))
    studioRows(store.layers).firstOrNull { row -> row.clips.any { it.id == layer.id } }
        ?.overlap(layer.id, start, end)?.let { store.moveLayerToRow(layer.id, it.id, 0) }
    store.endGesture()
}

private enum class StudioDragKind { TrimIn, TrimOut, Move, Keys, Row }

private class StudioDrag(
    val kind: StudioDragKind,
    val clip: LayerRow,
    val row: Int,
    val keys: List<KeyframeRow>,
    val grabFrame: Float,
    val snap: EditSnapTargets?,
    val startScroll: Float,
) {
    var pointer by mutableStateOf(Offset.Zero)
    var delta by mutableIntStateOf(0)
    var snapped by mutableIntStateOf(-1)
    /** Faixa de destino (uma antes da primeira do tipo = acima dela; uma depois da última = abaixo). */
    var target by mutableIntStateOf(row)
    var changed = false
}

@Stable
private class StudioView(pxPerFrame: Float) {
    var pxPerFrame by mutableFloatStateOf(pxPerFrame)
    var scrollFrames by mutableFloatStateOf(0f)
    var scrollY by mutableFloatStateOf(0f)
    var drag by mutableStateOf<StudioDrag?>(null)
    var scrubbing by mutableStateOf(false)
}

/** [single]: só a faixa da camada escolhida (com um painel aberto embaixo). */
@Composable
internal fun StudioTimeline(store: EditorStore, modifier: Modifier, single: Boolean, bottomInset: Float = 0f, onMusic: (() -> Unit)? = null) {
    val density = LocalDensity.current
    val fps = store.project.fps.takeIf { it > 0f } ?: 30f
    val view = remember(store) { StudioView(with(density) { 79.dp.toPx() } / fps) }
    val name = stringResource(R.string.studio_timeline)
    val all = remember(store.layers) { studioRows(store.layers) }
    val primary = store.primary
    val rows = if (single) all.filter { row -> row.clips.any { it.id == primary } } else all
    // A faixa "Adicionar música" fica no fim enquanto o projeto não tem som próprio.
    val music = onMusic.takeIf { !single && all.isNotEmpty() && store.layers.none { it.kind == LayerType.Audio.kind } }
    BoxWithConstraints(modifier.background(AureaColors.EditorCanvas).clipToBounds().testTag("studio.timeline").semantics { contentDescription = name }) {
        StudioLanes(store, view, rows, single, fps, constraints.maxWidth.toFloat(), constraints.maxHeight.toFloat(), bottomInset * density.density, music)
        if (all.isEmpty()) Text(stringResource(R.string.studio_empty), style = AureaType.of(13f, color = AureaColors.Muted), modifier = Modifier.align(Alignment.Center))
    }
}

@Composable
private fun StudioLanes(
    store: EditorStore, view: StudioView, rows: List<StudioRow>, single: Boolean, fps: Float, width: Float, height: Float, bottomInset: Float, onMusic: (() -> Unit)?,
) {
    val density = LocalDensity.current
    val haptics = LocalHapticFeedback.current
    val center = width / 2f
    val rulerH = with(density) { (if (single) RulerSingleH else RulerH).toPx() }
    val texts = rememberTextMeasurer(64)
    val musicLabel = if (onMusic != null) stringResource(R.string.studio_add_music) else null
    val addMusic by rememberUpdatedState(onMusic)
    val rowH = with(density) { RowH.toPx() }
    val pitch = rowH + with(density) { RowGap.toPx() }
    val eyeW = with(density) { EyeW.toPx() }
    val handleW = with(density) { HandleW.toPx() }
    val edge = with(density) { 14.dp.toPx() }
    val waves = remember { EditWaveCache() }
    val currentRows by rememberUpdatedState(rows)
    val duration by rememberUpdatedState(store.project.durationFrames)
    val contentBottom = rulerH + (rows.size + if (onMusic != null) 1 else 0) * pitch + bottomInset

    fun frameAt(x: Float) = view.scrollFrames + (x - center) / view.pxPerFrame
    fun rowAt(y: Float): Int = floor((y - rulerH + view.scrollY) / pitch).toInt()
    fun clampX() { view.scrollFrames = EditLaneLayout.clampCentered(view.scrollFrames, duration) }
    fun clampY() { view.scrollY = view.scrollY.coerceIn(0f, max(0f, contentBottom - height)) }

    LaunchedEffect(duration, view.pxPerFrame) { if (view.drag == null) clampX() }
    LaunchedEffect(contentBottom, height) { clampY() }
    LaunchedEffect(view) {
        snapshotFlow { store.playhead }.collect { frame ->
            if (view.drag == null && !view.scrubbing) view.scrollFrames = frame.toFloat()
        }
    }
    // A camada escolhida rola para dentro da vista, acima da barra de edição rápida.
    val primary = store.primary
    LaunchedEffect(primary, height, rows.size, bottomInset) {
        val index = rows.indexOfFirst { row -> row.clips.any { it.id == primary } }
        if (index < 0 || height <= 0f || view.drag != null) return@LaunchedEffect
        val top = index * pitch - view.scrollY
        val room = height - rulerH - bottomInset
        if (top < 0f) view.scrollY += top else if (top + pitch > room) view.scrollY += top + pitch - room
        clampY()
    }

    /** Reposiciona o arrasto pelo dedo (também quando a faixa rola sozinha na borda). */
    fun update(drag: StudioDrag) {
        if (drag.kind == StudioDragKind.Row) {
            drag.target = ((drag.pointer.y - rulerH + view.scrollY) / pitch).roundToInt().let {
                val span = studioSpan(currentRows, drag.clip.kind == LayerType.Audio.kind)
                it.coerceIn(span.first, span.last + 1)
            }
            return
        }
        val raw = (frameAt(drag.pointer.x) - drag.grabFrame).roundToInt()
        var delta = raw
        var snapped = -1
        val clip = drag.clip
        val targets = drag.snap
        if (targets != null) {
            val reach = with(density) { 9.dp.toPx() } / view.pxPerFrame
            val anchors = when (drag.kind) {
                StudioDragKind.TrimIn -> intArrayOf(clip.startFrame)
                StudioDragKind.TrimOut -> intArrayOf(clip.endFrame)
                StudioDragKind.Keys -> intArrayOf(drag.keys.first().time + clip.startFrame - clip.offsetFrames)
                else -> intArrayOf(clip.startFrame, clip.endFrame)
            }
            for (a in anchors) {
                val hit = targets.closest(a + raw, reach)
                if (hit != a + raw) { delta = hit - a; snapped = hit; break }
            }
        }
        if (drag.kind == StudioDragKind.Move) {
            delta = max(delta, -clip.startFrame)
            val span = studioSpan(currentRows, clip.kind == LayerType.Audio.kind)
            drag.target = rowAt(drag.pointer.y).coerceIn(span.first - 1, span.last + 1)
        }
        if (snapped >= 0 && snapped != drag.snapped) haptics.performHapticFeedback(HapticFeedbackType.TextHandleMove)
        drag.snapped = snapped
        if (delta == drag.delta) return
        drag.delta = delta
        // Aparar vai ao motor a cada passo: quem limita (mídia, vizinhos) é ele.
        if (drag.kind == StudioDragKind.TrimIn) { store.trimStart(clip.id, (clip.startFrame + delta).coerceAtLeast(0)); drag.changed = true }
        if (drag.kind == StudioDragKind.TrimOut) { store.trimEnd(clip.id, clip.endFrame + delta); drag.changed = true }
    }

    fun commit(drag: StudioDrag) {
        val clip = drag.clip
        val list = currentRows
        when (drag.kind) {
            StudioDragKind.TrimIn, StudioDragKind.TrimOut -> Unit
            StudioDragKind.Keys -> store.moveKeyframesTogether(clip.id, drag.keys, drag.delta)
            StudioDragKind.Row -> {
                val row = list.getOrNull(drag.row) ?: return
                if (drag.target != drag.row && drag.target != drag.row + 1) studioMoveRow(store, row, list.getOrNull(drag.target)?.takeIf { it.audio == row.audio })
            }
            StudioDragKind.Move -> {
                val many = store.selection.size > 1 && clip.id in store.selection
                val moving = if (many) store.layers.filter { it.id in store.selection && !it.locked } else listOf(clip)
                val delta = max(drag.delta, -(moving.minOfOrNull { it.startFrame } ?: 0))
                val changesRow = !many && !single && drag.target != drag.row
                if (delta == 0 && !changesRow) return
                store.beginGesture("mover")
                if (delta != 0) store.setLayerRanges(LongArray(moving.size) { moving[it].id },
                    IntArray(moving.size) { moving[it].startFrame + delta }, IntArray(moving.size) { moving[it].endFrame + delta })
                if (changesRow) {
                    val span = studioSpan(list, clip.kind == LayerType.Audio.kind)
                    val into = list.getOrNull(drag.target).takeIf { drag.target in span }
                    when {
                        drag.target < span.first -> list.getOrNull(span.first)?.clips?.firstOrNull { it.id != clip.id }?.let { store.moveLayerToRow(clip.id, it.id, 0) }
                        into == null -> store.moveLayerToRow(clip.id, 0L, 0)
                        else -> if (!store.moveLayerToRow(clip.id, into.front.id, 1)) store.moveLayerToRow(clip.id, into.front.id, 0)
                    }
                } else if (!many) {
                    // Caiu em cima da vizinha da mesma faixa: ganha uma faixa própria logo acima.
                    val row = studioRows(store.layers).firstOrNull { r -> r.clips.any { it.id == clip.id } }
                    row?.overlap(clip.id, clip.startFrame + delta, clip.endFrame + delta)?.let { store.moveLayerToRow(clip.id, it.id, 0) }
                }
                store.endGesture()
            }
        }
    }

    // Dedo perto da borda: o tempo continua andando sozinho.
    val drag = view.drag
    LaunchedEffect(drag) {
        if (drag == null || drag.kind == StudioDragKind.Row) return@LaunchedEffect
        val zone = with(density) { 44.dp.toPx() }
        while (true) {
            withFrameNanos { }
            val x = drag.pointer.x
            val push = when {
                x < zone -> (x - zone) / zone
                x > width - zone -> (x - width + zone) / zone
                else -> 0f
            }
            if (push == 0f) continue
            view.scrollFrames = (view.scrollFrames + push.coerceIn(-1f, 1f) * with(density) { 9.dp.toPx() } / view.pxPerFrame).coerceAtLeast(0f)
            update(drag)
        }
    }

    Box(Modifier.fillMaxSize()) {
        Canvas(Modifier.fillMaxSize().pointerInput(store, width, single) {
            val slop = viewConfiguration.touchSlop
            val longPressMs = viewConfiguration.longPressTimeoutMillis

            fun keysAt(clip: LayerRow, x: Float): List<KeyframeRow> {
                val keys = StudioKeys.of(store.keyframes[clip.id])
                val frame = frameAt(x)
                val near = keys.minByOrNull { abs(it.time + clip.startFrame - clip.offsetFrames - frame) } ?: return emptyList()
                return if (abs(near.time + clip.startFrame - clip.offsetFrames - frame) * view.pxPerFrame > edge * .8f) emptyList()
                else keys.filter { it.time == near.time }
            }

            fun clipAt(p: Offset): Pair<Int, LayerRow>? {
                val index = rowAt(p.y)
                val row = currentRows.getOrNull(index) ?: return null
                val frame = frameAt(p.x)
                val reach = edge / view.pxPerFrame
                val active = row.clips.firstOrNull { it.id == store.primary && frame >= it.startFrame - reach && frame <= it.endFrame + reach }
                return (active ?: row.clips.firstOrNull { frame >= it.startFrame && frame < it.endFrame })?.let { index to it }
            }

            fun snaps(clip: LayerRow): EditSnapTargets? {
                if (!store.snapping) return null
                val out = ArrayList<Int>()
                out += store.playhead
                out += 0
                store.markers.frames.forEach { out += it }
                store.layers.forEach { if (it.id != clip.id) { out += it.startFrame; out += it.endFrame } }
                return EditSnapTargets(out.toIntArray())
            }

            fun start(kind: StudioDragKind, row: Int, clip: LayerRow, at: Offset, keys: List<KeyframeRow> = emptyList()): StudioDrag? {
                if (clip.locked) {
                    haptics.performHapticFeedback(HapticFeedbackType.LongPress)
                    return null
                }
                if (store.playing) store.pause()
                return StudioDrag(kind, clip, row, keys, frameAt(at.x), if (kind == StudioDragKind.Row) null else snaps(clip), view.scrollFrames).also { it.pointer = at }
            }

            fun tap(p: Offset) {
                if (p.y < rulerH) {
                    val frames = store.markers.frames
                    val near = frames.minByOrNull { abs(it - frameAt(p.x)) }
                    store.pause()
                    store.seek(if (near != null && abs(near - frameAt(p.x)) * view.pxPerFrame < edge) near
                        else frameAt(p.x).roundToInt().coerceIn(0, max(0, duration - 1)))
                    return
                }
                val hit = clipAt(p)
                if (hit == null && rowAt(p.y) == currentRows.size && frameAt(p.x) >= 0f && frameAt(p.x) <= duration && !store.layerSelectMode)
                    addMusic?.let { it(); return }
                if (hit == null) { if (!single && !store.layerSelectMode) store.clearSelection(); return }
                val clip = hit.second
                if (store.layerSelectMode) { store.toggleLayerPick(clip.id); return }
                val keys = if (clip.id == store.primary) keysAt(clip, p.x) else emptyList()
                if (keys.isNotEmpty()) {
                    store.pause()
                    store.selectKeyframe(clip.id, keys.first())
                    store.seek(keys.first().time + clip.startFrame - clip.offsetFrames)
                } else if (clip.id != store.primary || store.selection.size > 1) store.select(clip.id)
                else if (!single) store.clearSelection()
            }

            awaitEachGesture {
                val down = awaitFirstDown(requireUnconsumed = false)
                if (down.isConsumed) return@awaitEachGesture
                val origin = down.position
                val hit = if (origin.y >= rulerH) clipAt(origin) else null
                val knob = hit?.second?.takeIf { it.id == store.primary && !store.layerSelectMode }?.let { clip ->
                    val left = center + (clip.startFrame - view.scrollFrames) * view.pxPerFrame
                    val right = center + (clip.endFrame - view.scrollFrames) * view.pxPerFrame
                    val inside = min(edge, (right - left) / 4f)
                    when {
                        origin.x <= left + inside -> StudioDragKind.TrimIn
                        origin.x >= right - inside -> StudioDragKind.TrimOut
                        else -> null
                    }
                }
                val handle = !single && origin.y >= rulerH && origin.x > width - handleW && rowAt(origin.y) in currentRows.indices
                // 0 toque, 1 passou da folga, 2 dois dedos, nulo = segurou.
                val phase = withTimeoutOrNull(longPressMs) {
                    var result = 0
                    while (true) {
                        val event = awaitPointerEvent()
                        if (event.changes.count { it.pressed } >= 2) { result = 2; break }
                        val change = event.changes.firstOrNull { it.id == down.id }
                        if (change == null || !change.pressed) break
                        if ((change.position - origin).getDistance() > slop) { result = 1; break }
                    }
                    result
                }
                if (phase == 0) { if (!handle) tap(origin); return@awaitEachGesture }
                val active: StudioDrag? = when {
                    phase == 2 -> null
                    handle -> rowAt(origin.y).let { start(StudioDragKind.Row, it, currentRows[it].front, origin) }
                    knob != null -> start(knob, hit.first, hit.second, origin)
                    phase == null && hit != null -> {
                        val clip = hit.second
                        val keys = if (clip.id == store.primary) keysAt(clip, origin.x) else emptyList()
                        start(if (keys.isNotEmpty()) StudioDragKind.Keys else StudioDragKind.Move, hit.first, clip, origin, keys)
                            ?.also { if (clip.id !in store.selection) store.select(clip.id) }
                    }
                    phase == null && origin.y < rulerH -> {
                        val near = store.markers.frames.minByOrNull { abs(it - frameAt(origin.x)) }
                        if (near != null && abs(near - frameAt(origin.x)) * view.pxPerFrame < edge) {
                            haptics.performHapticFeedback(HapticFeedbackType.LongPress)
                            store.openMarkerEditor(near)
                            return@awaitEachGesture
                        }
                        null
                    }
                    else -> null
                }
                if (active != null && phase == null) haptics.performHapticFeedback(HapticFeedbackType.LongPress)
                val trims = active?.kind == StudioDragKind.TrimIn || active?.kind == StudioDragKind.TrimOut
                if (trims) store.beginGesture("aparar")
                view.drag = active
                if (active == null) {
                    store.pause()
                    view.scrubbing = true
                    store.scrubStart(view.scrollFrames.roundToInt())
                }
                var last = origin
                var pinching = phase == 2
                var released = false
                try {
                    while (true) {
                        val event = awaitPointerEvent()
                        val pressed = event.changes.count { it.pressed }
                        if (pressed == 0) { released = true; break }
                        if (active == null && pressed >= 2) pinching = true
                        if (pinching) {
                            if (pressed >= 2) {
                                val zoom = event.calculateZoom()
                                val focus = event.calculateCentroid(useCurrent = true)
                                if (zoom != 1f && focus != Offset.Unspecified) {
                                    view.pxPerFrame = (view.pxPerFrame * zoom).coerceIn(with(density) { 0.15.dp.toPx() }, with(density) { 40.dp.toPx() })
                                }
                                view.scrollFrames -= event.calculatePan().x / view.pxPerFrame
                                clampX()
                                store.scrubTo(view.scrollFrames.roundToInt())
                            }
                            event.changes.forEach { if (it.positionChanged()) it.consume() }
                            continue
                        }
                        val change = event.changes.firstOrNull { it.id == down.id } ?: break
                        if (active != null) {
                            active.pointer = change.position
                            update(active)
                        } else {
                            view.scrollFrames -= (change.position.x - last.x) / view.pxPerFrame
                            clampX()
                            store.scrubTo(view.scrollFrames.roundToInt())
                            if (!single) { view.scrollY -= change.position.y - last.y; clampY() }
                        }
                        last = change.position
                        change.consume()
                    }
                    if (released && active != null) commit(active)
                } finally {
                    if (trims) store.endGesture()
                    if (view.scrubbing) store.scrubEnd()
                    view.scrubbing = false
                    view.drag = null
                    if (active != null) {
                        clampX()
                        if (view.scrollFrames != active.startScroll) store.seek(view.scrollFrames.roundToInt())
                        else view.scrollFrames = store.playhead.toFloat()
                    }
                }
            }
        }) { drawStudio(store, view, rows, waves, texts, musicLabel, center, rulerH, rowH, pitch, fps, eyeW, if (single) 0f else handleW, density.density) }

        val visible by remember(rows, height, pitch) {
            derivedStateOf {
                val first = floor(view.scrollY / pitch).toInt().coerceAtLeast(0)
                first..min(rows.lastIndex, floor((view.scrollY + height - rulerH) / pitch).toInt())
            }
        }
        // Rolando, o olho some por baixo da régua, como a faixa dele.
        Box(Modifier.fillMaxSize().padding(top = if (single) RulerSingleH else RulerH).clipToBounds()) {
            for (i in visible) key(rows[i].key) {
                val row = rows[i]
                val shown = row.visible
                val eye = stringResource(R.string.studio_visible, row.front.name)
                Box(
                    Modifier.offset { IntOffset(0, (i * pitch - view.scrollY).roundToInt()) }.size(EyeW, RowH)
                        .clip(RoundedCornerShape(topEnd = 8.dp, bottomEnd = 8.dp)).background(AureaColors.EditorRowPill)
                        .testTag("studio.row.$i.eye").semantics { contentDescription = eye; role = Role.Switch; selected = shown }
                        .tocavel(shrink = .9f) {
                            store.beginGesture("olho da faixa")
                            row.clips.forEach { store.setLayerVisible(it.id, !shown) }
                            store.endGesture()
                        },
                    contentAlignment = Alignment.Center,
                ) { EditToolIcon(if (shown) EditIcon.Eye else EditIcon.EyeOff, if (shown) AureaColors.Muted else AureaColors.Disabled, 18.dp) }
                row.clips.forEach { clip -> key(clip.id) { StudioClipTarget(store, clip, view, i, center, width, pitch) } }
            }
        }
    }
}

/** A camada para o leitor de tela e os testes; o toque de verdade é do Canvas. */
@Composable
private fun StudioClipTarget(store: EditorStore, clip: LayerRow, view: StudioView, row: Int, center: Float, width: Float, pitch: Float) {
    val density = LocalDensity.current
    val box by remember(clip, center, width) {
        derivedStateOf {
            val left = max(0f, center + (clip.startFrame - view.scrollFrames) * view.pxPerFrame)
            val right = min(width, center + (clip.endFrame - view.scrollFrames) * view.pxPerFrame)
            if (right - left < 1f) null else left.roundToInt() to (right - left).roundToInt()
        }
    }
    val (left, w) = box ?: return
    val picked = clip.id in store.selection
    Box(
        Modifier.offset { IntOffset(left, (row * pitch - view.scrollY).roundToInt()) }
            .width(with(density) { w.toDp() }).height(RowH).testTag("studio.clip.$row")
            .semantics {
                contentDescription = clip.name
                selected = picked
                role = Role.Button
                onClick { if (store.layerSelectMode) store.toggleLayerPick(clip.id) else store.select(clip.id); true }
            },
    )
}

private fun DrawScope.drawIcon(icon: EditIcon, x: Float, y: Float, side: Float, color: Color) {
    translate(x, y) {
        scale(side / 24f, side / 24f, Offset.Zero) {
            icon.paths.forEach { if (icon.filled) drawPath(it, color) else drawPath(it, color, style = Stroke(2f, cap = StrokeCap.Round, join = StrokeJoin.Round)) }
        }
    }
}

/** Ícone + nome em itálico, cortado com reticências no fim do bloco. */
private fun DrawScope.drawName(texts: TextMeasurer, icon: EditIcon, name: String, from: Float, to: Float, top: Float, rowH: Float, color: Color, dp: Float) {
    val side = 17f * dp
    if (to - from < side + 8f * dp) return
    drawIcon(icon, from + 8f * dp, top + (rowH - side) / 2f, side, color)
    val x = from + side + 14f * dp
    val room = (to - x - 8f * dp).toInt()
    if (room < 14f * dp) return
    val line = texts.measure(name, AureaType.of(13f, FontWeight.W600).copy(fontStyle = FontStyle.Italic, color = Color.White), TextOverflow.Ellipsis,
        softWrap = false, maxLines = 1, constraints = Constraints(maxWidth = room))
    drawText(line, color, Offset(x, top + (rowH - line.size.height) / 2f))
}

private fun DrawScope.drawStudio(
    store: EditorStore, view: StudioView, rows: List<StudioRow>, waves: EditWaveCache, texts: TextMeasurer, musicLabel: String?,
    center: Float, rulerH: Float, rowH: Float, pitch: Float, fps: Float, eyeW: Float, handleW: Float, dp: Float,
) {
    val scale = view.pxPerFrame
    val scroll = view.scrollFrames
    val drag = view.drag
    val generation = store.thumbnailGeneration
    val selection = store.selection
    val primary = store.primary
    val width = size.width
    val end = store.project.durationFrames
    fun x(frame: Float) = center + (frame - scroll) * scale
    fun clip(clip: LayerRow, shift: Int, top: Float, selected: Boolean, main: Boolean, drag: StudioDrag?) =
        drawStudioClip(store, clip, shift, top, rowH, x(0f), scale, waves, texts, generation, selected, main, drag, eyeW, dp)

    clipRect(0f, rulerH, width, size.height) {
        rows.forEachIndexed { i, row ->
            val top = rulerH + i * pitch - view.scrollY
            if (top > size.height || top + rowH < rulerH) return@forEachIndexed
            row.clips.forEach { if (drag?.kind != StudioDragKind.Move || drag.clip.id != it.id) clip(it, 0, top, it.id in selection, it.id == primary, drag) }
        }
        if (musicLabel != null) {
            val top = rulerH + rows.size * pitch - view.scrollY
            val left = x(0f)
            drawRoundRect(AureaColors.EditorRowPill, Offset(left, top), Size(max(end * scale, 2f), rowH), CornerRadius(8f * dp))
            drawName(texts, EditIcon.Music, musicLabel, max(left, eyeW + 4f * dp), min(x(end.toFloat()), width), top, rowH, AureaColors.Muted, dp)
        }
        if (drag?.kind == StudioDragKind.Move) {
            val top = if (drag.target == drag.row) rulerH + drag.row * pitch - view.scrollY else drag.pointer.y - rowH / 2f
            if (drag.target != drag.row) {
                val y = rulerH + drag.target * pitch - view.scrollY
                val span = studioSpan(rows, drag.clip.kind == LayerType.Audio.kind)
                val edge = rulerH + (if (drag.target < span.first) span.first else drag.target) * pitch - view.scrollY - 2f * dp
                if (drag.target in span) drawRoundRect(AureaColors.Accent.copy(alpha = .18f), Offset(0f, y), Size(width, rowH), CornerRadius(8f * dp))
                else drawLine(AureaColors.Accent, Offset(0f, edge), Offset(width, edge), 2f * dp)
            }
            clip(drag.clip, drag.delta, top, true, true, null)
        }
        if (drag != null && drag.snapped >= 0) drawLine(AureaColors.Keyframe, Offset(x(drag.snapped.toFloat()), rulerH), Offset(x(drag.snapped.toFloat()), size.height), 1.5f * dp)
        // A alça de ordem à direita: o conteúdo some embaixo dela.
        if (handleW > 0f) rows.indices.forEach { i ->
            val top = rulerH + i * pitch - view.scrollY
            drawRect(Brush.horizontalGradient(listOf(AureaColors.EditorCanvas.copy(alpha = 0f), AureaColors.EditorCanvas), width - handleW, width - handleW * .6f),
                Offset(width - handleW, top - 1f), Size(handleW, rowH + 2f))
            for (k in -1..1) {
                val y = top + rowH / 2f + k * 4.5f * dp
                drawLine(AureaColors.Muted, Offset(width - handleW / 2f - 7.5f * dp, y), Offset(width - handleW / 2f + 7.5f * dp, y), 1.5f * dp)
            }
        }
        if (drag?.kind == StudioDragKind.Row) {
            val y = rulerH + drag.target * pitch - view.scrollY - 2f * dp
            drawRoundRect(AureaColors.Accent.copy(alpha = .18f), Offset(0f, rulerH + drag.row * pitch - view.scrollY), Size(width, rowH), CornerRadius(8f * dp))
            drawLine(AureaColors.Accent, Offset(0f, y), Offset(width, y), 2f * dp)
        }
    }

    // Régua só do começo ao fim do projeto: traço longo por passo, curtos no meio.
    val step = rulerStepFrames(scale, fps, 40f * dp)
    val parts = intArrayOf(15, 10, 6, 5, 3, 2).firstOrNull { step % it == 0 && step / it * scale >= 4.5f * dp } ?: 1
    val small = step / parts
    var tick = floor((scroll - center / scale) / small).toInt().coerceAtLeast(0) * small
    val last = min(end.toFloat(), scroll + (width - center) / scale)
    while (tick <= last) {
        val at = x(tick.toFloat())
        val long = tick % step == 0
        drawLine(if (long) AureaColors.Muted else AureaColors.TickWeak, Offset(at, 0f), Offset(at, (if (long) 13f else 6f) * dp), dp)
        tick += small
    }
    val markers = store.markers
    for (i in 0 until markers.size) {
        val at = x(markers.frames[i].toFloat())
        if (at < -8f * dp || at > width + 8f * dp) continue
        drawPath(Path().apply {
            moveTo(at - 5f * dp, 0f); lineTo(at + 5f * dp, 0f); lineTo(at + 5f * dp, 7f * dp); lineTo(at, 12f * dp); lineTo(at - 5f * dp, 7f * dp); close()
        }, Color(MarkerColors.display(markers.colors[i])))
    }
    // O quadro atual, o tempo no meio e o cabeçote parado, interrompido por ele.
    drawRect(AureaColors.Accent, Offset(center, 0f), Size((scale).coerceIn(3f * dp, 14f * dp), 6f * dp))
    drawLine(AureaColors.Text, Offset(center, 0f), Offset(center, 13f * dp), 1.8f * dp)
    val frame = scroll.roundToInt().coerceAtLeast(0)
    val rate = fps.roundToInt().coerceAtLeast(1)
    val clock = texts.measure("%02d:%02d:%02d".format(java.util.Locale.ROOT, frame / rate / 60, frame / rate % 60, frame % rate),
        AureaType.of(12f, FontWeight.W600).copy(fontFeatureSettings = "tnum"), softWrap = false, maxLines = 1)
    drawText(clock, AureaColors.Text, Offset(center - clock.size.width / 2f, 21f * dp - clock.size.height / 2f))
    drawLine(AureaColors.Text, Offset(center, 29f * dp), Offset(center, size.height), 1.8f * dp, StrokeCap.Round)
}

private fun DrawScope.drawStudioClip(
    store: EditorStore, clip: LayerRow, shift: Int, top: Float, rowH: Float, origin: Float, scale: Float, waves: EditWaveCache, texts: TextMeasurer,
    generation: Int, selected: Boolean, primary: Boolean, drag: StudioDrag?, eyeW: Float, dp: Float,
) {
    val left = origin + (clip.startFrame + shift) * scale
    val right = origin + (clip.endFrame + shift) * scale
    if (right < 0f || left > size.width) return
    val (color, icon) = studioLook(clip)
    val radius = CornerRadius(8f * dp)
    val w = max(right - left, 2f)
    val from = max(left, 0f)
    val to = min(right, size.width)
    val alpha = if (clip.visible) 1f else .4f
    drawRoundRect(color.copy(alpha = alpha), Offset(left, top), Size(w, rowH), radius)
    val picture = !clip.adjustment && (clip.kind == LayerType.Video.kind || clip.kind == LayerType.Image.kind)
    if (clip.kind == LayerType.Audio.kind) {
        drawWave(store, clip, waves, generation, top, rowH, origin + shift * scale, scale, from, to, dp, Color.White.copy(alpha = .35f * alpha))
    } else if (picture) {
        // Vídeo e imagem: só a tira de quadros, sem nome.
        val tile = rowH
        val px = rowH.roundToInt().coerceIn(16, 192)
        var k = floor((from - left) / tile).toInt().coerceAtLeast(0)
        clipPath(Path().apply { addRoundRect(RoundRect(left, top, left + w, top + rowH, radius)) }) {
            while (left + k * tile < to) {
                val frame = (clip.startFrame + k * tile / scale).roundToInt().coerceIn(clip.startFrame, max(clip.startFrame, clip.endFrame - 1))
                waves.thumbnail(store, clip.id, frame, px, generation)?.let { bitmap ->
                    val image = bitmap.asImageBitmap()
                    val side = min(image.width, image.height).coerceAtLeast(1)
                    drawImage(image, IntOffset((image.width - side) / 2, (image.height - side) / 2), IntSize(side, side),
                        IntOffset((left + k * tile).roundToInt(), top.roundToInt()), IntSize(tile.roundToInt() + 1, rowH.roundToInt()), alpha = alpha)
                }
                k++
            }
        }
    }
    // O nome acompanha a vista, depois da aba do olho.
    if (!picture) drawName(texts, icon, clip.name, max(left, min(eyeW + 4f * dp, right)), to, top, rowH, Color.White.copy(alpha = .9f * alpha), dp)
    if (selected) drawRoundRect(AureaColors.Text, Offset(left, top + dp), Size(w, rowH - 2f * dp), radius, style = Stroke(2f * dp))
    // Keyframes: um losango por instante; os escolhidos para arrastar seguem o dedo.
    val keys = StudioKeys.of(store.keyframes[clip.id])
    if (keys.isNotEmpty()) {
        val moving = drag?.takeIf { it.kind == StudioDragKind.Keys && it.clip.id == clip.id }
        val playhead = store.playhead
        var lastTime = Int.MIN_VALUE
        for (key in keys) {
            if (key.time == lastTime) continue
            lastTime = key.time
            val held = moving != null && moving.keys.first().time == key.time
            val frame = key.time + clip.startFrame + shift - clip.offsetFrames + if (held) moving.delta else 0
            val at = origin + frame * scale
            if (at < left - 1f || at > right + 1f || at < 0f || at > size.width) continue
            val y = top + rowH - 8f * dp
            val r = (if (held) 7f else if (primary) 5f else 3.5f) * dp
            val diamond = Path().apply { moveTo(at, y - r); lineTo(at + r, y); lineTo(at, y + r); lineTo(at - r, y); close() }
            drawPath(diamond, if (held || frame == playhead) AureaColors.Accent else Color.White)
            drawPath(diamond, Color.Black.copy(alpha = .6f), style = Stroke(dp))
        }
    }
    if (primary && shift == 0) {
        // As alças de aparar da camada escolhida.
        val knob = Size(8f * dp, rowH - 2f * dp)
        for (edgeX in floatArrayOf(left - 4f * dp, right - 4f * dp)) {
            drawRoundRect(AureaColors.Text, Offset(edgeX, top + dp), knob, CornerRadius(3f * dp))
            drawLine(AureaColors.EditorCanvas, Offset(edgeX + 4f * dp, top + rowH * .35f), Offset(edgeX + 4f * dp, top + rowH * .65f), 1.5f * dp)
        }
    }
}
