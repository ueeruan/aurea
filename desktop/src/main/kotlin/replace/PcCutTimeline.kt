package com.aurea.aurea.editor

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.SideEffect
import androidx.compose.runtime.Stable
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
import androidx.compose.ui.draw.clipToBounds
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Rect
import androidx.compose.ui.geometry.RoundRect
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.graphics.drawscope.DrawScope
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.drawscope.clipPath
import androidx.compose.ui.graphics.drawscope.clipRect
import androidx.compose.ui.input.pointer.AwaitPointerEventScope
import androidx.compose.ui.input.pointer.PointerEventPass
import androidx.compose.ui.input.pointer.PointerEventType
import androidx.compose.ui.input.pointer.PointerIcon
import androidx.compose.ui.input.pointer.PointerId
import androidx.compose.ui.input.pointer.isAltPressed
import androidx.compose.ui.input.pointer.isCtrlPressed
import androidx.compose.ui.input.pointer.isSecondaryPressed
import androidx.compose.ui.input.pointer.isShiftPressed
import androidx.compose.ui.input.pointer.isTertiaryPressed
import androidx.compose.ui.input.pointer.pointerHoverIcon
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.onClick
import androidx.compose.ui.semantics.role
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.TextMeasurer
import androidx.compose.ui.text.drawText
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.rememberTextMeasurer
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Constraints
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.IntSize
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.aurea.aurea.R
import com.aurea.aurea.editor.timeline.MarkerColors
import com.aurea.aurea.editor.timeline.TimelinePlatform
import com.aurea.aurea.editor.timeline.TimelinePlatform.CutTool
import com.aurea.aurea.editor.timeline.TimelineZoomRequests
import com.aurea.aurea.engine.KeyframeRow
import com.aurea.aurea.engine.LayerRow
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.ds.AnchoredMenu
import com.aurea.aurea.ui.ds.AureaSurfaceTone
import com.aurea.aurea.ui.ds.MenuEntry
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.LayerType
import com.aurea.aurea.ui.theme.tocavel
import com.aurea.pc.PcApp
import java.awt.Cursor
import kotlin.math.abs
import kotlin.math.floor
import kotlin.math.max
import kotlin.math.min
import kotlin.math.roundToInt

// =============================================================================
//  A timeline de CORTE do Aurea PC, organizada como a do Premiere: as faixas de
//  vídeo sobem a partir da divisória (V1 encostada nela), as de som descem (A1),
//  o som do vídeo aparece ligado a ele na faixa de mesmo número e sempre há
//  faixas vazias para soltar. As cores e os clipes são os do Aurea.
// =============================================================================

private val LayerRow.isAudio get() = kind == LayerType.Audio.kind

/** Uma faixa: a área (vídeo ou som) e o número dela; 1 é a que encosta na divisória. */
internal data class CutSlot(val audio: Boolean, val number: Int)

/** [sound]: o som ligado aos vídeos, pelo número da faixa. */
internal class CutTracks(val video: Map<Int, StudioRow>, val audio: Map<Int, StudioRow>) {
    val sound: Map<Int, List<LayerRow>> = video.mapValues { (_, row) -> row.clips.filter { it.kind == LayerType.Video.kind && it.hasSound } }.filterValues { it.isNotEmpty() }
    private val slots = HashMap<Long, CutSlot>().also { out ->
        video.forEach { (n, row) -> row.clips.forEach { out[it.id] = CutSlot(false, n) } }
        audio.forEach { (n, row) -> row.clips.forEach { out[it.id] = CutSlot(true, n) } }
    }
    val videoTop = video.keys.maxOrNull() ?: 0
    val audioTop = max(audio.keys.maxOrNull() ?: 0, sound.keys.maxOrNull() ?: 0)

    fun of(id: Long): CutSlot? = slots[id]
    fun row(slot: CutSlot): StudioRow? = (if (slot.audio) audio else video)[slot.number]
    /** Tudo o que a faixa mostra; numa de som, também o som dos vídeos. */
    fun clips(slot: CutSlot): List<LayerRow> = row(slot)?.clips.orEmpty() + if (slot.audio) sound[slot.number].orEmpty() else emptyList()
    /** A faixa de som a partir de [number] em que nenhum som de vídeo está no caminho. */
    fun freeAudio(number: Int, start: Int, end: Int): Int {
        var n = number
        while (sound[n]?.any { it.startFrame < end && it.endFrame > start } == true) n++
        return n
    }
}

/** Os números das faixas (guardados por projeto) e as mudanças de faixa. As regras dos clipes são do motor. */
internal object PcCut {
    /** As faixas de som em solo (da sessão). */
    var solo by mutableStateOf(emptySet<Int>())
    /** Muda quando só o número de uma faixa mudou (o motor não avisa). */
    var revision by mutableIntStateOf(0)
    /** A faixa embaixo de um y (px) da timeline; nula = fora delas. */
    var slotAt: ((Float) -> CutSlot?)? = null

    private val prefs by lazy { PcApp.context.getSharedPreferences("pc_tracks", android.content.Context.MODE_PRIVATE) }
    private var scope = ""
    private var saved = HashMap<String, Int>()
    private var stored = ""
    private var builtFor: List<LayerRow>? = null
    private var built: CutTracks? = null

    fun tracks(store: EditorStore): CutTracks {
        val here = store.project.path.orEmpty().lowercase() + "|" + if (store.precompDepth > 0) store.compositionName else ""
        if (here != scope) {
            scope = here
            stored = prefs.getString(here, "").orEmpty()
            saved = HashMap()
            stored.split(';').forEach { pair -> pair.substringAfter('=', "").toIntOrNull()?.let { saved[pair.substringBefore('=')] = it } }
            builtFor = null
        }
        built?.let { if (builtFor === store.layers) return it }
        val now = build(store.layers)
        built = now
        builtFor = store.layers
        // Antes da primeira edição as faixas ainda são contas da tela: nada a guardar.
        val kept = (now.video.entries + now.audio.entries).filter { !it.value.key.startsWith("p") }
        kept.forEach { (n, row) -> saved[row.key] = n }
        val text = kept.joinToString(";") { "${it.value.key}=${it.key}" }
        if (text != stored && text.isNotEmpty() && store.project.path != null) { stored = text; prefs.edit().putString(here, text).apply() }
        return now
    }

    private fun build(layers: List<LayerRow>): CutTracks {
        val (sound, picture) = studioRows(layers).partition { it.audio }
        val upward = picture.asReversed()
        // Trocar duas faixas de lugar troca os números; uma faixa nova no meio empurra as de cima.
        val known = upward.mapNotNull { saved[it.key] }.sorted().iterator()
        val video = LinkedHashMap<Int, StudioRow>()
        var last = 0
        for (row in upward) { last = max(last + 1, if (row.key in saved) known.next() else 0); video[last] = row }
        val half = CutTracks(video, emptyMap())
        val audio = LinkedHashMap<Int, StudioRow>()
        fun free(n: Int, row: StudioRow) = n !in audio && row.clips.all { half.freeAudio(n, it.startFrame, it.endFrame) == n }
        val waiting = sound.filter { row ->
            val n = saved[row.key]
            if (n != null && free(n, row)) { audio[n] = row; false } else true
        }
        for (row in waiting) { var n = saved[row.key] ?: 1; while (!free(n, row)) n++; audio[n] = row }
        return CutTracks(video, audio)
    }

    private fun keep(store: EditorStore, id: Long, number: Int) {
        store.rereadLayers()
        val layer = store.layers.firstOrNull { it.id == id } ?: return
        saved[if (layer.trackId != 0) "t${layer.trackId}" else "l$id"] = number
        builtFor = null
        revision++
    }

    /** Leva o clipe à faixa [number] da área dele, [delta] quadros adiante, por cima do que houver. Devolve o clipe (ou a cópia); 0 = recusado. */
    fun put(store: EditorStore, id: Long, number: Int, delta: Int, insert: Boolean = false, copy: Boolean = false): Long {
        val layer = store.layers.firstOrNull { it.id == id } ?: return 0L
        val tracks = tracks(store)
        val rows = if (layer.isAudio) tracks.audio else tracks.video
        val own = tracks.of(id)?.number ?: return 0L
        rows[number]?.let { target ->
            val anchor = if (number == own) 0L else target.clips.first().id
            val made = store.dropClips(listOf(id), delta, anchor, insert, copy)
            store.rereadLayers()
            return if (made != 0L || anchor == 0L || target.clips.first().trackId != 0) made else legacy(store, layer, delta, anchor)
        }
        val alone = !copy && rows.getValue(own).clips.size == 1
        val between = rows.keys.any { it > min(own, number) && it < max(own, number) }
        val stays = alone && (layer.isAudio || !between)
        val made = store.dropClips(listOf(id), delta, if (stays) 0L else if (layer.isAudio) -2L else -1L, insert, copy)
        if (made == 0L) return 0L
        if (!stays && !layer.isAudio) {
            fun others(keep: (Int) -> Boolean) = rows.filter { (n, row) -> keep(n) && row.clips.any { it.id != made } }
            if (others { it > number }.isNotEmpty())
                store.moveLayerToRow(made, others { it < number }.maxByOrNull { it.key }?.value?.clips?.first { it.id != made }?.id ?: 0L, 0)
        }
        keep(store, made, number)
        return made
    }

    /** Projeto antigo com máscara de recorte: as camadas ainda não têm faixa no motor. */
    private fun legacy(store: EditorStore, layer: LayerRow, delta: Int, anchor: Long): Long {
        val start = max(0, layer.startFrame + delta)
        store.setLayerRanges(longArrayOf(layer.id), intArrayOf(start), intArrayOf(start + layer.durationFrames))
        if (!store.moveLayerToRow(layer.id, anchor, 1)) store.moveLayerToRow(layer.id, anchor, 0)
        return layer.id
    }

    /** Vários clipes juntos: andam [delta] quadros e [up] faixas para longe da divisória. */
    fun putAll(store: EditorStore, ids: List<Long>, up: Int, delta: Int, insert: Boolean, copy: Boolean): Long {
        if (up == 0) return store.dropClips(ids, delta, 0L, insert, copy)
        val tracks = tracks(store)
        var first = 0L
        store.beginGesture("mover")
        // Quem vai na frente sai primeiro: nenhum clipe do grupo cobre outro.
        ids.mapNotNull { id -> tracks.of(id)?.let { id to it.number } }.sortedBy { if (up > 0) -it.second else it.second }
            .forEach { (id, n) -> put(store, id, max(1, n + up), delta, copy = copy).let { if (first == 0L) first = it } }
        store.endGesture()
        return first
    }

    /** Sobe ou desce o clipe uma faixa; ocupada ali, as duas faixas trocam de lugar. */
    fun shift(store: EditorStore, id: Long, up: Boolean) {
        store.arrangeTracks()
        val layer = store.layers.firstOrNull { it.id == id && !it.locked } ?: return
        val tracks = tracks(store)
        val slot = tracks.of(id) ?: return
        val to = slot.number + if (up != slot.audio) 1 else -1
        if (to < 1) return
        val there = tracks.row(CutSlot(slot.audio, to))
        if (there?.overlap(id, layer.startFrame, layer.endFrame) == null) { store.beginGesture("mover"); put(store, id, to, 0); store.endGesture() }
        else if (tracks.row(slot)?.clips?.size == 1) swap(store, slot, to)
        else studioShift(store, id, up)
    }

    /** A faixa inteira vai para o número [to], trocando com a que estiver lá. */
    fun swap(store: EditorStore, slot: CutSlot, to: Int) {
        store.arrangeTracks()
        val tracks = tracks(store)
        val row = tracks.row(slot) ?: return
        val other = tracks.row(CutSlot(slot.audio, to))
        if (other != null && !slot.audio) if (to > slot.number) studioMoveRow(store, row, other) else studioMoveRow(store, other, row)
        keep(store, row.clips.first().id, to)
        other?.let { keep(store, it.clips.first().id, slot.number) }
    }
}

private enum class CutDragKind { TrimIn, TrimOut, Move, Keys, Slip, Slide }

/** O clipe embaixo do ponteiro; [linked] = a parte do som de um vídeo. */
private class CutHit(val clip: LayerRow, val slot: CutSlot, val linked: Boolean)

private class CutDrag(val kind: CutDragKind, val hit: CutHit, val keys: List<KeyframeRow>, val grabFrame: Float, val snap: EditSnapTargets?, val moving: List<LayerRow>, val tool: CutTool) {
    val clip get() = hit.clip
    var pointer by mutableStateOf(Offset.Zero)
    var delta by mutableIntStateOf(0)
    var snapped by mutableIntStateOf(-1)
    /** Faixas para longe da divisória. */
    var up by mutableIntStateOf(0)
    /** Ctrl empurra o que vem depois; Alt leva uma cópia. */
    var insert = false
    var copy by mutableStateOf(false)
    var floor = 0
    var ceiling = Int.MAX_VALUE
    /** Quadros já aceitos pelo motor (roll, slip e slide andam por diferença). */
    var applied = 0
}

@Stable
private class CutView(scale: Float) {
    /** Px por quadro e o quadro na borda esquerda. */
    var scale by mutableFloatStateOf(scale)
    var scroll by mutableFloatStateOf(0f)
    var videoScroll by mutableFloatStateOf(0f)
    var audioScroll by mutableFloatStateOf(0f)
    var drag by mutableStateOf<CutDrag?>(null)
    var scrubbing by mutableStateOf(false)
    var lasso by mutableStateOf<Rect?>(null)
    var menu by mutableStateOf<Pair<Long, Offset>?>(null)
    var cursor by mutableIntStateOf(Cursor.DEFAULT_CURSOR)
    var razorX by mutableFloatStateOf(-1f)
    var tapAt = 0L
    var tapClip = 0L
}

private val HeadW = 132.dp
private val CutRulerH = 32.dp
private val DividerH = 7.dp

/** As medidas da tela: onde cada faixa está. */
private class CutFrame(val view: CutView, val tracks: CutTracks, val width: Float, val height: Float, val d: Float, level: Int, split: Float) {
    val head = HeadW.value * d
    val left = head + 5f * d
    val ruler = CutRulerH.value * d
    val gap = 3f * d
    val videoH = floatArrayOf(28f, 42f, 56f, 84f)[level] * d
    val audioH = floatArrayOf(26f, 36f, 46f, 72f)[level] * d
    val videoCount = max(3, tracks.videoTop + 1)
    val audioCount = max(3, tracks.audioTop + 1)
    val divider = ruler + (height - ruler - DividerH.value * d) * split
    val audioTop = divider + DividerH.value * d
    val slots = (videoCount downTo 1).map { CutSlot(false, it) } + (1..audioCount).map { CutSlot(true, it) }

    fun x(frame: Float) = left + (frame - view.scroll) * view.scale
    fun frame(x: Float) = view.scroll + (x - left) / view.scale
    fun tall(slot: CutSlot) = if (slot.audio) audioH else videoH
    fun top(slot: CutSlot) = if (slot.audio) audioTop + gap + (slot.number - 1) * (audioH + gap) - view.audioScroll
        else divider - slot.number * (videoH + gap) + view.videoScroll
    fun slot(y: Float): CutSlot? = when {
        y < ruler || y > height || y in divider..audioTop -> null
        y < divider -> CutSlot(false, floor((divider + view.videoScroll - y) / (videoH + gap)).toInt().coerceAtLeast(0) + 1)
        else -> CutSlot(true, floor((y - audioTop - gap + view.audioScroll) / (audioH + gap)).toInt().coerceAtLeast(0) + 1)
    }
    fun clampY() {
        view.videoScroll = view.videoScroll.coerceIn(0f, max(0f, videoCount * (videoH + gap) + gap - (divider - ruler)))
        view.audioScroll = view.audioScroll.coerceIn(0f, max(0f, audioCount * (audioH + gap) + gap - (height - audioTop)))
    }
}

@Composable
internal fun PcCutTimeline(store: EditorStore, modifier: Modifier) {
    val density = LocalDensity.current
    val fps = store.project.fps.takeIf { it > 0f } ?: 30f
    val view = remember(store) { CutView(with(density) { 79.dp.toPx() } / fps) }
    val name = stringResource(R.string.studio_timeline)
    val tracks = remember(store.layers, store.project.path, store.precompDepth, PcCut.revision) { PcCut.tracks(store) }
    LaunchedEffect(store.project.path) { PcCut.solo = emptySet() }
    // O S vale para a faixa: clipes que entram ou saem dela acompanham.
    LaunchedEffect(tracks, PcCut.solo) {
        val want = PcCut.solo.flatMap { tracks.clips(CutSlot(true, it)) }.mapTo(HashSet()) { it.id }
        if (store.layers.any { (it.id in want) != it.soundSolo }) store.setSoundSolo(want.toLongArray())
    }
    Column(modifier.background(AureaColors.EditorCanvas).testTag("studio.timeline").semantics { contentDescription = name }) {
        BoxWithConstraints(Modifier.fillMaxWidth().weight(1f).clipToBounds()) {
            CutLanes(store, CutFrame(view, tracks, constraints.maxWidth.toFloat(), constraints.maxHeight.toFloat(), density.density, PcStudio.rowLevel(store), PcPanelLayout.cutSplit), fps)
            if (store.layers.isEmpty()) Text(stringResource(R.string.studio_empty), style = AureaType.of(13f, color = AureaColors.Muted), modifier = Modifier.align(Alignment.Center))
        }
        Row(Modifier.fillMaxWidth().height(15.dp)) {
            Spacer(Modifier.width(HeadW))
            var wide by remember { mutableFloatStateOf(1f) }
            PcTimeBar({ view.scroll }, { wide / view.scale }, { store.project.durationFrames.toFloat() }, Modifier.weight(1f).fillMaxSize(),
                onSize = { wide = max(1f, it - 5f * density.density) }, onFit = { TimelineZoomRequests.fit() }) { first, span ->
                view.scale = (wide / span).coerceIn(.02f * density.density, 40f * density.density)
                view.scroll = max(0f, first)
            }
        }
    }
}

/**
 * A barrinha do tempo (a do After Effects e do Premiere): mostra o trecho à vista.
 * Puxar o meio anda para a frente e para trás; puxar uma ponta aproxima ou afasta.
 */
@Composable
internal fun PcTimeBar(first: () -> Float, span: () -> Float, total: () -> Float, modifier: Modifier, onSize: (Float) -> Unit, onFit: () -> Unit, onRange: (Float, Float) -> Unit) {
    val from by rememberUpdatedState(first)
    val length by rememberUpdatedState(span)
    val whole by rememberUpdatedState(total)
    val range by rememberUpdatedState(onRange)
    val fit by rememberUpdatedState(onFit)
    val label = stringResource(R.string.pc_time_bar)
    var hot by remember { mutableStateOf(false) }
    var held by remember { mutableStateOf(false) }
    fun all() = max(1f, max(whole() * 1.04f, from() + length()))
    /** O começo e a largura do polegar em px: nunca some, mesmo com o zoom no máximo. */
    fun thumb(width: Float, d: Float): Pair<Float, Float> {
        val w = max(34f * d, width * (length() / all()).coerceIn(0f, 1f))
        val room = all() - length()
        return (if (room <= 0f) 0f else (width - w) * (from() / room).coerceIn(0f, 1f)) to w
    }
    Canvas(modifier.testTag("studio.timebar").semantics { contentDescription = label }
        .pointerHoverIcon(if (hot) PointerIcon(Cursor(Cursor.E_RESIZE_CURSOR)) else PointerIcon.Default)
        .pointerInput(Unit) {
            awaitPointerEventScope {
                while (true) {
                    val e = awaitPointerEvent(PointerEventPass.Initial)
                    val x = e.changes.first().position.x
                    val (at, w) = thumb(size.width.toFloat(), density)
                    if (e.type == PointerEventType.Exit) hot = false
                    else if (!e.changes.first().pressed) hot = abs(x - at) < 9.dp.toPx() || abs(x - at - w) < 9.dp.toPx()
                }
            }
        }
        .pointerInput(Unit) {
            var tapped = 0L
            awaitEachGesture {
                val down = awaitFirstDown()
                down.consume()
                val now = System.nanoTime() / 1_000_000
                if (now - tapped < 350) { tapped = 0; fit(); return@awaitEachGesture }
                tapped = now
                val everything = all()
                val wide = size.width.toFloat()
                val (at, w) = thumb(wide, density)
                var start = from()
                val shown = length()
                val x = down.position.x
                val mode = if (abs(x - at) < 9.dp.toPx()) -1 else if (abs(x - at - w) < 9.dp.toPx()) 1 else 0
                val last = max(0f, everything - shown)
                // Quadros por px da barra, contando o tamanho mínimo do polegar.
                val step = if (mode == 0) last / max(1f, wide - w) else everything / wide
                if (mode == 0 && (x < at || x > at + w)) { start = (start + (x - at - w / 2f) * step).coerceIn(0f, last); range(start, shown) }
                held = true
                try {
                    while (true) {
                        val change = awaitPointerEvent().changes.firstOrNull { it.id == down.id } ?: break
                        if (!change.pressed) break
                        if (abs(change.position.x - x) > 3f) tapped = 0
                        val by = (change.position.x - x) * step
                        if (by != 0f) when (mode) {
                            0 -> range((start + by).coerceIn(0f, last), shown)
                            -1 -> (start + by).coerceIn(0f, max(0f, start + shown - 4f)).let { range(it, start + shown - it) }
                            else -> range(start, (shown + by).coerceIn(4f, max(4f, everything * 1.5f)))
                        }
                        change.consume()
                    }
                } finally { held = false }
            }
        }) {
        onSize(size.width)
        val d = density
        val (at, w) = thumb(size.width, d)
        val h = 9f * d
        val y = (size.height - h) / 2f
        drawRoundRect(AureaColors.EditorRowPill.copy(alpha = .6f), Offset(0f, y), Size(size.width, h), CornerRadius(h / 2f))
        drawRoundRect(if (held) AureaColors.Accent.copy(alpha = .75f) else AureaColors.Muted.copy(alpha = .55f), Offset(at, y), Size(w, h), CornerRadius(h / 2f))
        for (x in floatArrayOf(at + h / 2f, at + w - h / 2f)) drawCircle(AureaColors.Text, h / 2f - 1.5f * d, Offset(x, size.height / 2f))
    }
}

@Composable
private fun CutLanes(store: EditorStore, frame: CutFrame, fps: Float) {
    val view = frame.view
    val d = frame.d
    val width = frame.width
    val height = frame.height
    val g by rememberUpdatedState(frame)
    val texts = rememberTextMeasurer(96)
    val waves = remember { EditWaveCache() }
    val duration by rememberUpdatedState(store.project.durationFrames)

    fun clampX() { view.scroll = view.scroll.coerceIn(0f, max(0f, duration * 1.04f - (width - g.left) * .4f / view.scale)) }
    fun zoomAt(x: Float, factor: Float) {
        val at = g.frame(x)
        view.scale = (view.scale * factor).coerceIn(.02f * d, 40f * d)
        view.scroll = at - (x - g.left) / view.scale
        clampX()
    }
    fun fit() {
        if (duration <= 0 || width <= g.left) return
        view.scale = ((width - g.left - 48f * d) / duration).coerceIn(.02f * d, 12f * d)
        view.scroll = 0f
    }
    /** Tesoura e mídia solta: gruda no cabeçote, nos marcadores e, com [edges], nas pontas dos clipes. */
    fun magnet(x: Float, edges: Boolean): Int {
        val at = g.frame(x).roundToInt().coerceAtLeast(0)
        if (!store.snapping) return at
        val stops = store.markers.frames.toList() + store.playhead + if (edges) store.layers.flatMap { listOf(it.startFrame, it.endFrame) } + 0 else emptyList()
        return stops.minByOrNull { abs(it - at) }?.takeIf { abs(it - at) <= 8f * d / view.scale } ?: at
    }
    SideEffect {
        TimelinePlatform.frameAt = { magnet(it, edges = true) }
        PcCut.slotAt = { g.slot(it) }
    }

    LaunchedEffect(duration) { if (view.drag == null) clampX() }
    LaunchedEffect(height, frame.videoCount, frame.audioCount, frame.videoH, frame.divider) { g.clampY() }
    LaunchedEffect(view, width) {
        snapshotFlow { store.playhead }.collect { at ->
            if (view.drag != null || view.scrubbing) return@collect
            // Vira a página quando o cabeçote sai da vista (tocando: logo na borda direita).
            val x = g.x(at.toFloat())
            if (x < g.left - 1f || x > width - 8f * d) {
                view.scroll = if (store.playing) at.toFloat() else at - (width - g.left) * .3f / view.scale
                clampX()
            }
        }
    }
    LaunchedEffect(store.projectGeneration, duration > 0, width > frame.left) { fit() }
    LaunchedEffect(view, width) {
        TimelineZoomRequests.flow.collect { factor -> g.x(store.playhead.toFloat()).let { zoomAt(if (it in g.left..width) it else (width + g.left) / 2f, factor) } }
    }
    LaunchedEffect(view, width) { TimelineZoomRequests.fitFlow.collect { fit() } }
    // A camada escolhida rola para dentro da vista.
    val primary = store.primary
    LaunchedEffect(primary, height, frame.videoCount, frame.audioCount) {
        val slot = g.tracks.of(primary ?: return@LaunchedEffect) ?: return@LaunchedEffect
        if (view.drag != null) return@LaunchedEffect
        val top = g.top(slot)
        if (slot.audio) {
            if (top < g.audioTop) view.audioScroll -= g.audioTop - top else if (top + g.audioH > height) view.audioScroll += top + g.audioH - height + g.gap
        } else if (top < g.ruler) view.videoScroll += g.ruler - top + g.gap else if (top + g.videoH > g.divider) view.videoScroll -= top + g.videoH - g.divider
        g.clampY()
    }

    /** Reposiciona o arrasto pelo ponteiro (também quando a vista rola sozinha na borda). */
    fun update(drag: CutDrag) {
        val clip = drag.clip
        val raw = (g.frame(drag.pointer.x) - drag.grabFrame).roundToInt()
        var delta = raw
        var snapped = -1
        drag.snap?.let { targets ->
            val anchors = when (drag.kind) {
                CutDragKind.TrimIn -> intArrayOf(clip.startFrame)
                CutDragKind.TrimOut -> intArrayOf(clip.endFrame)
                CutDragKind.Keys -> intArrayOf(drag.keys.first().time + clip.startFrame - clip.offsetFrames)
                else -> intArrayOf(clip.startFrame, clip.endFrame)
            }
            for (a in anchors) {
                val hit = targets.closest(a + raw, 9f * d / view.scale)
                if (hit != a + raw) { delta = hit - a; snapped = hit; break }
            }
        }
        if (drag.kind == CutDragKind.Move) {
            delta = max(delta, -drag.moving.minOf { it.startFrame })
            if (!drag.hit.linked) {
                val audio = drag.hit.slot.audio
                // Fora da área do clipe (na divisória, na régua, na outra área) vale a faixa mais perto.
                val y = if (audio) drag.pointer.y.coerceIn(g.audioTop + 1f, max(g.audioTop + 1f, height - 1f)) else drag.pointer.y.coerceIn(g.ruler, max(g.ruler, g.divider - 1f))
                var to = (g.slot(y)?.number ?: drag.hit.slot.number).coerceAtMost(if (audio) g.audioCount else g.videoCount)
                if (audio && drag.moving.size == 1) to = g.tracks.freeAudio(to, clip.startFrame + delta, clip.endFrame + delta)
                drag.up = max(to - drag.hit.slot.number, 1 - drag.moving.minOf { g.tracks.of(it.id)?.number ?: 1 })
            }
        }
        if (drag.kind == CutDragKind.TrimIn) delta = max(delta, drag.floor - clip.startFrame)
        if (drag.kind == CutDragKind.TrimOut && drag.ceiling != Int.MAX_VALUE) delta = min(delta, drag.ceiling - clip.endFrame)
        drag.snapped = snapped
        if (delta == drag.delta) return
        drag.delta = delta
        /** Pede a diferença ao motor; se ele recusa tudo, tenta um passo menor (o fim da mídia). */
        fun shift(operation: Int, sign: Int = 1, previous: Long = 0, next: Long = 0) {
            var step = delta - drag.applied
            while (step != 0 && !store.shiftClipTime(clip.id, operation, step * sign, previous, next)) step /= 2
            drag.applied += step
        }
        val trimming = drag.kind == CutDragKind.TrimIn || drag.kind == CutDragKind.TrimOut
        when {
            drag.kind == CutDragKind.Slip -> shift(2, sign = -1)
            drag.kind == CutDragKind.Slide || trimming && drag.tool == CutTool.Roll -> {
                // As bordas mudam a cada passo: os vizinhos saem da lista de agora.
                val here = store.layers.firstOrNull { it.id == clip.id } ?: return
                val row = store.layers.filter { it.trackId == here.trackId && it.id != clip.id }
                val before = row.firstOrNull { it.endFrame == here.startFrame }?.id ?: 0L
                val after = row.firstOrNull { it.startFrame == here.endFrame }?.id ?: 0L
                when (drag.kind) {
                    CutDragKind.Slide -> if (before != 0L && after != 0L) shift(5, previous = before, next = after)
                    CutDragKind.TrimIn -> if (before != 0L) shift(3, previous = before)
                    else -> if (after != 0L) shift(4, next = after)
                }
            }
            trimming && drag.tool == CutTool.Stretch -> store.stretchLayerSpan(clip.id,
                if (drag.kind == CutDragKind.TrimIn) (clip.startFrame + delta).coerceIn(0, clip.endFrame - 1) else clip.startFrame,
                if (drag.kind == CutDragKind.TrimOut) (clip.endFrame + delta).coerceAtLeast(clip.startFrame + 1) else clip.endFrame)
            // Aparar vai ao motor a cada passo: quem limita (a mídia) é ele.
            drag.kind == CutDragKind.TrimIn -> store.trimStart(clip.id, (clip.startFrame + delta).coerceAtLeast(0))
            drag.kind == CutDragKind.TrimOut -> store.trimEnd(clip.id, clip.endFrame + delta)
        }
    }

    fun commit(drag: CutDrag) {
        when (drag.kind) {
            CutDragKind.TrimIn, CutDragKind.TrimOut -> if (drag.tool == CutTool.Ripple) studioRipple(store, drag.clip)
            CutDragKind.Slip, CutDragKind.Slide -> Unit
            CutDragKind.Keys -> store.moveKeyframesTogether(drag.clip.id, drag.keys, drag.delta)
            CutDragKind.Move -> {
                if (drag.delta == 0 && drag.up == 0) return
                val ids = drag.moving.map { it.id }
                if (ids.size > 1) { PcCut.putAll(store, ids, drag.up, drag.delta, drag.insert, drag.copy); return }
                val number = g.tracks.of(drag.clip.id)?.number ?: return
                store.beginGesture("mover")
                val made = PcCut.put(store, drag.clip.id, number + drag.up, drag.delta, drag.insert, drag.copy)
                store.endGesture()
                if (made != 0L && drag.copy) store.select(made)
            }
        }
    }

    // Ponteiro perto da borda: a vista continua andando sozinha.
    val drag = view.drag
    LaunchedEffect(drag) {
        if (drag == null) return@LaunchedEffect
        val zone = 40f * d
        while (true) {
            withFrameNanos { }
            val p = drag.pointer
            val push = (if (p.x < g.left) (p.x - g.left) / zone else if (p.x > width - zone) (p.x - width + zone) / zone else 0f).coerceIn(-1f, 1f)
            val climb = drag.kind == CutDragKind.Move && if (drag.hit.slot.audio) p.y > height - 14f * d else p.y < g.ruler + 10f * d
            if (push == 0f && !climb) continue
            if (push != 0f) { view.scroll = max(0f, view.scroll + push * 9f * d / view.scale); clampX() }
            if (climb) { if (drag.hit.slot.audio) view.audioScroll += 4f * d else view.videoScroll += 4f * d; g.clampY() }
            update(drag)
        }
    }

    Box(Modifier.fillMaxSize()) {
        Canvas(Modifier.fillMaxSize().pointerInput(store, width) {
            // Como no Premiere: a roda anda no tempo; Ctrl ou Shift: nas faixas; Alt: zoom no ponteiro.
            awaitPointerEventScope {
                while (true) {
                    val event = awaitPointerEvent()
                    val change = event.changes.firstOrNull() ?: continue
                    val p = change.position
                    if (event.type == PointerEventType.Exit) view.razorX = -1f
                    if (event.type == PointerEventType.Move && !change.pressed) {
                        view.razorX = if (p.y >= g.ruler && p.x >= g.left) p.x else -1f
                        val edge = p.x >= g.left && g.slot(p.y)?.let { g.tracks.clips(it) }
                            ?.any { abs(g.x(it.startFrame.toFloat()) - p.x) <= 6f * d || abs(g.x(it.endFrame.toFloat()) - p.x) <= 6f * d } == true
                        view.cursor = if (p.y in g.divider..g.audioTop) Cursor.N_RESIZE_CURSOR else if (edge) Cursor.E_RESIZE_CURSOR else Cursor.DEFAULT_CURSOR
                    }
                    if (event.type != PointerEventType.Scroll) continue
                    val wheel = change.scrollDelta.let { if (it.y != 0f) it.y else it.x }
                    if (wheel == 0f) continue
                    val keys = event.keyboardModifiers
                    when {
                        keys.isAltPressed -> zoomAt(max(p.x, g.left), if (wheel < 0f) 1.2f else 1f / 1.2f)
                        keys.isCtrlPressed || keys.isShiftPressed || p.x < g.head -> {
                            if (p.y > g.divider) view.audioScroll += wheel * g.audioH else view.videoScroll -= wheel * g.videoH
                            g.clampY()
                        }
                        else -> { view.scroll += wheel * 56f * d / view.scale; clampX() }
                    }
                    change.consume()
                }
            }
        }.pointerHoverIcon(PointerIcon(Cursor(view.cursor))).pointerInput(store, width) {
            fun keysAt(clip: LayerRow, x: Float): List<KeyframeRow> {
                val keys = StudioKeys.of(store.keyframes[clip.id])
                val at = g.frame(x) - clip.startFrame + clip.offsetFrames
                val near = keys.minByOrNull { abs(it.time - at) } ?: return emptyList()
                return if (abs(near.time - at) * view.scale > 8f * d) emptyList() else keys.filter { it.time == near.time }
            }
            fun hitAt(p: Offset): CutHit? {
                if (p.x < g.left - 4f * d) return null
                val slot = g.slot(p.y) ?: return null
                val at = g.frame(p.x)
                val reach = 4f * d / view.scale
                val clips = g.tracks.clips(slot)
                val clip = clips.firstOrNull { at >= it.startFrame && at < it.endFrame } ?: clips.firstOrNull { at >= it.startFrame - reach && at <= it.endFrame + reach } ?: return null
                return CutHit(clip, slot, slot.audio && !clip.isAudio)
            }
            fun tap(p: Offset, additive: Boolean) {
                val hit = hitAt(p)
                if (hit == null) {
                    if (!store.layerSelectMode) store.clearSelection()
                    val at = g.frame(p.x)
                    PlatformStudio.gap = g.slot(p.y)?.let { g.tracks.row(it) }?.takeIf { at >= 0f && p.x >= g.left }?.let { row ->
                        val next = row.clips.filter { it.startFrame > at }.minOfOrNull { it.startFrame } ?: return@let null
                        StudioGap(row.clips.map { it.id }, row.clips.filter { it.endFrame <= at }.maxOfOrNull { it.endFrame } ?: 0, next)
                    }
                    return
                }
                // Ctrl/Shift soma; o segundo clique rápido abre a camada; clicar de novo não solta.
                val clip = hit.clip
                val now = System.nanoTime() / 1_000_000
                val again = clip.id == view.tapClip && now - view.tapAt < 400
                view.tapClip = clip.id
                view.tapAt = now
                if (store.layerSelectMode) { store.toggleLayerPick(clip.id); return }
                if (additive) { store.select(clip.id, additive = true); return }
                if (again) { view.tapAt = 0; PlatformStudio.onOpen?.invoke(store, clip); return }
                val keys = if (clip.id == store.primary && !hit.linked) keysAt(clip, p.x) else emptyList()
                if (keys.isNotEmpty()) {
                    store.pause()
                    store.selectKeyframe(clip.id, keys.first())
                    store.seek(keys.first().time + clip.startFrame - clip.offsetFrames)
                } else if (clip.id != store.primary || store.selection.size > 1) store.select(clip.id)
            }
            suspend fun AwaitPointerEventScope.follow(id: PointerId, step: (Offset, Offset) -> Unit): Offset? {
                var last: Offset? = null
                while (true) {
                    val change = awaitPointerEvent().changes.firstOrNull { it.id == id } ?: return last
                    if (!change.pressed) return last
                    val before = last ?: change.previousPosition
                    last = change.position
                    step(change.position, before)
                    change.consume()
                }
            }

            awaitEachGesture {
                val down = anyDown()
                if (down.isConsumed) return@awaitEachGesture
                val origin = down.position
                val modifiers = currentEvent.keyboardModifiers
                val buttons = currentEvent.buttons
                val hit = hitAt(origin)
                val tool = TimelinePlatform.tool
                PlatformStudio.gap = null
                if (buttons.isSecondaryPressed) {
                    if (origin.y < g.ruler) {
                        val near = store.markers.frames.minByOrNull { abs(it - g.frame(origin.x)) }
                        if (near != null && abs(near - g.frame(origin.x)) * view.scale < 12f * d) store.openMarkerEditor(near)
                    } else if (hit != null) {
                        if (hit.clip.id !in store.selection) store.select(hit.clip.id)
                        view.menu = hit.clip.id to origin
                    }
                    return@awaitEachGesture
                }
                if (buttons.isTertiaryPressed) {
                    follow(down.id) { p, before ->
                        view.scroll -= (p.x - before.x) / view.scale
                        if (origin.y > g.divider) view.audioScroll -= p.y - before.y else view.videoScroll += p.y - before.y
                        clampX()
                        g.clampY()
                    }
                    return@awaitEachGesture
                }
                if (origin.y in g.divider..g.audioTop) {
                    follow(down.id) { p, _ -> PcPanelLayout.cutSplit = ((p.y - g.ruler) / max(1f, height - g.ruler)).coerceIn(.15f, .85f) }
                    PcPanelLayout.save()
                    return@awaitEachGesture
                }
                if (origin.x < g.head) return@awaitEachGesture
                if (origin.y < g.ruler) {
                    // Clicar perto de um marcador vai a ele; arrastar leva o cabeçote.
                    fun at(x: Float) = g.frame(x).roundToInt().coerceIn(0, max(0, duration - 1))
                    val near = store.markers.frames.minByOrNull { abs(it - g.frame(origin.x)) }?.takeIf { abs(it - g.frame(origin.x)) * view.scale < 7f * d }
                    store.pause()
                    view.scrubbing = true
                    store.scrubStart(near ?: at(origin.x))
                    try {
                        follow(down.id) { p, _ ->
                            if (p.x > width - 10f * d || p.x < g.left) { view.scroll += (if (p.x < g.left) -1f else 1f) * 14f * d / view.scale; clampX() }
                            store.scrubTo(at(p.x))
                        }
                    } finally {
                        store.scrubEnd()
                        view.scrubbing = false
                    }
                    return@awaitEachGesture
                }
                val additive = modifiers.isCtrlPressed || modifiers.isShiftPressed
                val slop = 3f * d
                if (hit == null) {
                    val from = g.frame(origin.x)
                    val end = follow(down.id) { p, _ -> g.x(from).let { x -> view.lasso = Rect(min(x, p.x), min(origin.y, p.y), max(x, p.x), max(origin.y, p.y)) } }
                    val box = view.lasso
                    view.lasso = null
                    if (end == null || box == null || box.maxDimension < slop) { tap(origin, additive); return@awaitEachGesture }
                    val picked = g.slots.filter { g.top(it) < box.bottom && g.top(it) + g.tall(it) > box.top }.flatMap { g.tracks.clips(it) }
                        .filter { g.x(it.startFrame.toFloat()) < box.right && g.x(it.endFrame.toFloat()) > box.left }.distinctBy { it.id }
                    if (!additive) store.clearSelection()
                    picked.forEach { if (it.id !in store.selection) store.select(it.id, additive = true) }
                    return@awaitEachGesture
                }
                val clip = hit.clip
                if (tool == CutTool.Razor) {
                    // Um clique corta ali; com Shift, todas as faixas.
                    store.arrangeTracks()
                    store.splitAtPlayhead(if (modifiers.isShiftPressed) store.layers.filter { !it.locked }.map { it.id } else listOf(clip.id), magnet(origin.x, edges = false))
                    follow(down.id) { _, _ -> }
                    return@awaitEachGesture
                }
                if (tool == CutTool.Track) {
                    // Tudo daqui para a frente (Shift: só esta faixa); arrastar leva junto.
                    val ids = (if (modifiers.isShiftPressed) g.tracks.clips(hit.slot) else store.layers).filter { it.startFrame >= clip.startFrame && it.id != clip.id }.map { it.id }
                    if (clip.id !in store.selection || store.selection.size != ids.size + 1) {
                        store.clearSelection()
                        (ids + clip.id).forEach { store.select(it, additive = true) }
                    }
                }
                val x0 = g.x(clip.startFrame.toFloat())
                val x1 = g.x(clip.endFrame.toFloat())
                val inside = min(7f * d, (x1 - x0) / 4f)
                val knob = if (store.layerSelectMode || tool == CutTool.Track) null else if (origin.x <= x0 + inside) CutDragKind.TrimIn else if (origin.x >= x1 - inside) CutDragKind.TrimOut else null
                var moved = false
                while (true) {
                    val change = awaitPointerEvent().changes.firstOrNull { it.id == down.id } ?: break
                    if (!change.pressed) break
                    if ((change.position - origin).getDistance() > slop) { moved = true; break }
                }
                if (!moved) { if (tool != CutTool.Track) tap(origin, additive); return@awaitEachGesture }
                if (clip.locked) return@awaitEachGesture
                if (store.playing) store.pause()
                store.arrangeTracks()
                // A lista pode ter sido arrumada agora: o clipe é o de depois disso.
                val fresh = store.layers.firstOrNull { it.id == clip.id } ?: return@awaitEachGesture
                val keys = if (knob == null && clip.id == store.primary && !hit.linked) keysAt(clip, origin.x) else emptyList()
                val kind = knob ?: if (tool == CutTool.Slip) CutDragKind.Slip else if (tool == CutTool.Slide) CutDragKind.Slide else if (keys.isNotEmpty()) CutDragKind.Keys else CutDragKind.Move
                if (clip.id !in store.selection || knob != null && clip.id != store.primary) store.select(clip.id)
                val moving = if (kind == CutDragKind.Move && store.selection.size > 1) store.layers.filter { it.id in store.selection && !it.locked } else listOf(fresh)
                val row = store.layers.filter { it.trackId == fresh.trackId && it.trackId != 0 && it.id != fresh.id }
                // Ctrl na borda, com a Seleção: no encontro de dois clipes move o corte; fora dele, fecha o espaço.
                val touching = row.any { if (knob == CutDragKind.TrimIn) it.endFrame == fresh.startFrame else it.startFrame == fresh.endFrame }
                val using = if (knob == null || tool != CutTool.Select || !modifiers.isCtrlPressed) tool
                    else if (touching && abs(origin.x - if (knob == CutDragKind.TrimIn) x0 else x1) <= 3f * d) CutTool.Roll else CutTool.Ripple
                val fixed = moving.mapTo(HashSet()) { it.id }
                val snap = if (!store.snapping || kind == CutDragKind.Slip) null
                    else EditSnapTargets((listOf(store.playhead, 0) + store.markers.frames.toList() + store.layers.filter { it.id !in fixed }.flatMap { listOf(it.startFrame, it.endFrame) }).toIntArray())
                val active = CutDrag(kind, CutHit(fresh, hit.slot, hit.linked), keys, g.frame(origin.x), snap, moving, using)
                active.pointer = origin
                val trims = kind != CutDragKind.Move && kind != CutDragKind.Keys
                if (trims) store.beginGesture("aparar")
                if (knob != null && using != CutTool.Ripple && using != CutTool.Roll) {
                    active.floor = row.filter { it.endFrame <= fresh.startFrame }.maxOfOrNull { it.endFrame } ?: 0
                    active.ceiling = row.filter { it.startFrame >= fresh.endFrame }.minOfOrNull { it.startFrame } ?: Int.MAX_VALUE
                }
                view.drag = active
                var released = false
                try {
                    while (true) {
                        val event = awaitPointerEvent()
                        val change = event.changes.firstOrNull { it.id == down.id } ?: break
                        if (!change.pressed) { released = true; break }
                        active.pointer = change.position
                        active.insert = event.keyboardModifiers.isCtrlPressed
                        active.copy = event.keyboardModifiers.isAltPressed
                        update(active)
                        change.consume()
                    }
                    if (released) commit(active)
                } finally {
                    if (trims) store.endGesture()
                    view.drag = null
                    clampX()
                }
            }
        }) { drawCut(store, frame, waves, texts, fps) }
        // Num desenho à parte: tocar move só o cabeçote, sem refazer as faixas.
        Canvas(Modifier.fillMaxSize()) {
            val at = g.x(store.playhead.toFloat())
            if (at >= g.left - 1f && at <= size.width) {
                drawPath(Path().apply {
                    moveTo(at - 6f * d, g.ruler - 14f * d); lineTo(at + 6f * d, g.ruler - 14f * d); lineTo(at + 6f * d, g.ruler - 7f * d); lineTo(at, g.ruler); lineTo(at - 6f * d, g.ruler - 7f * d); close()
                }, AureaColors.Accent)
                drawLine(AureaColors.Accent, Offset(at, g.ruler - 2f * d), Offset(at, size.height), 1.5f * d)
            }
            view.lasso?.let { box ->
                drawRect(AureaColors.Accent.copy(alpha = .14f), box.topLeft, box.size)
                drawRect(AureaColors.Accent, box.topLeft, box.size, style = Stroke(d))
            }
            if (TimelinePlatform.tool == CutTool.Razor && view.razorX >= 0f) {
                val cut = g.x(magnet(view.razorX, edges = false).toFloat())
                drawLine(AureaColors.Keyframe, Offset(cut, g.ruler), Offset(cut, size.height), 1.5f * d)
            }
            // A mídia arrastada da biblioteca: a faixa e o quadro em que ela vai cair.
            if (PcBin.dragged != null && PcBin.lanes.contains(PcBin.overLanes)) {
                val p = PcBin.overLanes - PcBin.lanes.topLeft
                g.slot(p.y)?.let { drawLane(g, it, AureaColors.Accent.copy(alpha = .2f)) }
                val cut = g.x(magnet(p.x, edges = true).toFloat())
                drawLine(AureaColors.Accent, Offset(cut, g.ruler), Offset(cut, size.height), 1.5f * d)
            }
        }
        view.menu?.let { (id, at) ->
            Box(Modifier.offset { IntOffset(at.x.roundToInt(), at.y.roundToInt()) }.size(1.dp)) { PlatformStudio.clipMenu?.invoke(store, id) { view.menu = null } }
        }
        CutClock(store, fps)
        listOf(false, true).forEach { audio ->
            val top = if (audio) frame.audioTop else frame.ruler
            val tall = max(0f, if (audio) height - frame.audioTop else frame.divider - frame.ruler)
            Box(Modifier.offset { IntOffset(0, top.roundToInt()) }.size((width / d).dp, (tall / d).dp).clipToBounds()) {
                frame.slots.filter { it.audio == audio }.forEach { slot -> key(slot) {
                    CutHead(store, frame.tracks, slot, (frame.tall(slot) / d).dp, Modifier.offset { IntOffset(0, (g.top(slot) - top).roundToInt()) })
                    frame.tracks.row(slot)?.clips?.forEach { clip -> key(clip.id) { CutClipTarget(store, clip, frame, slot, top) } }
                } }
            }
        }
    }
}

/** O tempo do cabeçote, no canto, como no Premiere. */
@Composable
private fun CutClock(store: EditorStore, fps: Float) = Box(Modifier.size(HeadW, CutRulerH).padding(start = 12.dp), contentAlignment = Alignment.CenterStart) {
    Text(studioClock(store.playhead, fps), color = AureaColors.Accent, fontSize = 15.sp, fontWeight = FontWeight.SemiBold, maxLines = 1,
        style = androidx.compose.ui.text.TextStyle(fontFeatureSettings = "tnum"))
}

/** A camada para o leitor de tela e os testes; o clique de verdade é do Canvas. */
@Composable
private fun CutClipTarget(store: EditorStore, clip: LayerRow, g: CutFrame, slot: CutSlot, top: Float) {
    val picked = clip.id in store.selection
    val x0 = g.x(clip.startFrame.toFloat()).coerceIn(g.left, max(g.left, g.width))
    val x1 = g.x(clip.endFrame.toFloat()).coerceIn(g.left, max(g.left, g.width))
    if (x1 - x0 < 1f) return
    Box(Modifier.offset { IntOffset(x0.roundToInt(), (g.top(slot) - top).roundToInt()) }.size(((x1 - x0) / g.d).dp, (g.tall(slot) / g.d).dp).semantics {
        contentDescription = clip.name
        selected = picked
        role = Role.Button
        onClick { store.select(clip.id); true }
    })
}

/** O cabeçalho da faixa: nome, cadeado e olho (vídeo) ou cadeado, M e S (som); o botão direito abre o menu. */
@Composable
private fun CutHead(store: EditorStore, tracks: CutTracks, slot: CutSlot, height: Dp, modifier: Modifier) {
    var menu by remember { mutableStateOf(false) }
    val clips = tracks.clips(slot)
    val whole = tracks.row(slot) != null
    val some = clips.isNotEmpty()
    val locked = some && clips.all { it.locked }
    val name = (if (slot.audio) "A" else "V") + slot.number
    fun lock() {
        store.beginGesture("travar faixa")
        clips.forEach { store.setLayerLocked(it.id, !locked) }
        store.endGesture()
    }
    val menuTouch by rememberUpdatedState { menu = true }
    Row(modifier.width(HeadW - 3.dp).height(height).clip(RoundedCornerShape(topEnd = 8.dp, bottomEnd = 8.dp)).background(AureaColors.EditorRowPill.copy(alpha = if (some) 1f else .55f))
        .testTag("studio.track.$name").pointerInput(slot) {
            awaitPointerEventScope {
                while (true) awaitPointerEvent(PointerEventPass.Initial).let { e ->
                    if (e.type == PointerEventType.Press && e.buttons.isSecondaryPressed) { e.changes.forEach { it.consume() }; menuTouch() }
                }
            }
        }.padding(start = 12.dp, end = 6.dp), verticalAlignment = Alignment.CenterVertically) {
        Text(name, color = if (some) AureaColors.Text else AureaColors.Muted, fontSize = 12.sp, fontWeight = FontWeight.SemiBold, maxLines = 1, modifier = Modifier.weight(1f))
        HeadButton(stringResource(if (locked) R.string.pc_track_unlock else R.string.pc_track_lock), some, locked, ::lock) { tint -> EditToolIcon(if (locked) EditIcon.Lock else EditIcon.Unlock, tint, 15.dp) }
        if (slot.audio) {
            val muted = some && clips.all { it.muted }
            HeadButton(stringResource(R.string.pc_track_mute), some, muted, { store.setLayersAudioMuted(clips.map { it.id }, !muted) }) { HeadLetter("M", it) }
            val solo = slot.number in PcCut.solo
            HeadButton(stringResource(R.string.pc_track_solo), some || solo, solo, { PcCut.solo = if (solo) PcCut.solo - slot.number else PcCut.solo + slot.number }) { HeadLetter("S", it) }
        } else {
            val shown = !some || clips.any { it.visible }
            HeadButton(stringResource(R.string.studio_visible, name), some, false, {
                store.beginGesture("olho da faixa")
                clips.forEach { store.setLayerVisible(it.id, !shown) }
                store.endGesture()
            }) { tint -> EditToolIcon(if (shown) EditIcon.Eye else EditIcon.EyeOff, tint, 16.dp) }
        }
        if (menu) AnchoredMenu(true, { menu = false }, listOf(
            MenuEntry.Item(stringResource(R.string.pc_track_select), enabled = some) { store.clearSelection(); clips.forEach { store.select(it.id, additive = true) } },
            MenuEntry.Item(stringResource(if (locked) R.string.pc_track_unlock else R.string.pc_track_lock), enabled = some) { lock() },
            MenuEntry.Item(stringResource(R.string.pc_track_up), enabled = whole && (!slot.audio || slot.number > 1)) { PcCut.swap(store, slot, slot.number + if (slot.audio) -1 else 1) },
            MenuEntry.Item(stringResource(R.string.pc_track_down), enabled = whole && (slot.audio || slot.number > 1)) { PcCut.swap(store, slot, slot.number + if (slot.audio) 1 else -1) },
        ), width = 220.dp, tone = AureaSurfaceTone.Editor, tag = "studio.trackMenu")
    }
}

@Composable
private fun HeadLetter(letter: String, tint: Color) = Text(letter, color = tint, fontSize = 11.5.sp, fontWeight = FontWeight.Bold, maxLines = 1)

@Composable
private fun HeadButton(label: String, enabled: Boolean, on: Boolean, onClick: () -> Unit, content: @Composable (Color) -> Unit) =
    Box(Modifier.size(24.dp, 22.dp).clip(RoundedCornerShape(6.dp)).background(if (on) AureaColors.AccentDim else Color.Transparent)
        .semantics { contentDescription = label; selected = on; role = Role.Switch }.tocavel(enabled = enabled, shrink = .9f, onClick = onClick), contentAlignment = Alignment.Center) {
        content(if (on) AureaColors.Accent else if (enabled) AureaColors.Muted else AureaColors.Disabled)
    }

private fun DrawScope.drawLane(g: CutFrame, slot: CutSlot, color: Color) {
    val (from, to) = if (slot.audio) g.audioTop to size.height else g.ruler to g.divider
    clipRect(g.head, from, size.width, to) { drawRect(color, Offset(g.head, g.top(slot)), Size(size.width - g.head, g.tall(slot))) }
}

private fun DrawScope.drawCut(store: EditorStore, g: CutFrame, waves: EditWaveCache, texts: TextMeasurer, fps: Float) {
    val view = g.view
    val d = g.d
    val drag = view.drag
    val move = drag?.takeIf { it.kind == CutDragKind.Move }
    val lifted = if (move == null || move.copy) emptySet() else move.moving.mapTo(HashSet()) { it.id }
    val generation = store.thumbnailGeneration
    val end = store.project.durationFrames
    fun clip(clip: LayerRow, slot: CutSlot, shift: Int, linked: Boolean) =
        drawCutClip(store, g, clip, shift, g.top(slot), g.tall(slot), linked, waves, texts, generation, clip.id in store.selection, clip.id == store.primary, drag)

    for (audio in listOf(false, true)) clipRect(g.head, if (audio) g.audioTop else g.ruler, size.width, max(g.ruler, if (audio) size.height else g.divider)) {
        g.slots.forEach { slot ->
            if (slot.audio != audio || g.top(slot) > size.height || g.top(slot) + g.tall(slot) < g.ruler) return@forEach
            drawLane(g, slot, AureaColors.EditorRowPill.copy(alpha = .42f))
            g.tracks.row(slot)?.clips?.forEach { if (it.id !in lifted) clip(it, slot, 0, false) }
            if (audio) g.tracks.sound[slot.number]?.forEach { if (it.id !in lifted) clip(it, slot, 0, true) }
        }
        PlatformStudio.gap?.let { gap ->
            val slot = gap.row.firstOrNull()?.let { g.tracks.of(it) }?.takeIf { it.audio == audio } ?: return@let
            drawRoundRect(AureaColors.Text.copy(alpha = .16f), Offset(g.x(gap.from.toFloat()), g.top(slot)), Size((gap.to - gap.from) * view.scale, g.tall(slot)), CornerRadius(6f * d))
        }
        if (move != null) for (c in move.moving) {
            val from = g.tracks.of(c.id) ?: continue
            val to = CutSlot(from.audio, max(1, from.number + move.up))
            if (from.audio == audio) {
                if (move.up != 0) drawLane(g, to, AureaColors.Accent.copy(alpha = .16f))
                clip(c, to, move.delta, false)
            } else if (audio && c.kind == LayerType.Video.kind && c.hasSound) clip(c, CutSlot(true, to.number), move.delta, true)
        }
    }
    drawRect(AureaColors.EditorBarLine, Offset(0f, (g.divider + g.audioTop) / 2f - d), Size(size.width, 2f * d))

    // Régua: traço longo por passo, curtos no meio; o projeto termina num fio.
    val step = rulerStepFrames(view.scale, fps, 44f * d)
    val parts = intArrayOf(15, 10, 6, 5, 3, 2).firstOrNull { step % it == 0 && step / it * view.scale >= 4.5f * d } ?: 1
    val small = step / parts
    clipRect(g.left - d, 0f, size.width, size.height) {
        var tick = floor(view.scroll / step).toInt().coerceAtLeast(0) * step
        val last = g.frame(size.width)
        while (tick <= last) {
            val at = g.x(tick.toFloat())
            val long = tick % step == 0
            drawLine(if (long) AureaColors.Muted else AureaColors.TickWeak, Offset(at, g.ruler - (if (long) 11f else 5f) * d), Offset(at, g.ruler - d), d)
            if (long && tick / step % 2 == 0) {
                val label = texts.measure(studioClock(tick, fps), AureaType.of(10f, FontWeight.W500).copy(fontFeatureSettings = "tnum"), softWrap = false, maxLines = 1)
                drawText(label, AureaColors.Muted, Offset(at + 4f * d, 2f * d))
            }
            tick += small
        }
        if (end > 0) drawLine(AureaColors.Muted.copy(alpha = .5f), Offset(g.x(end.toFloat()), g.ruler), Offset(g.x(end.toFloat()), size.height), d)
        val markers = store.markers
        for (i in 0 until markers.size) {
            val at = g.x(markers.frames[i].toFloat())
            if (at < -8f * d || at > size.width + 8f * d) continue
            drawPath(Path().apply { moveTo(at - 5f * d, 0f); lineTo(at + 5f * d, 0f); lineTo(at + 5f * d, 7f * d); lineTo(at, 12f * d); lineTo(at - 5f * d, 7f * d); close() }, Color(MarkerColors.display(markers.colors[i])))
        }
        if (drag != null && drag.snapped >= 0) g.x(drag.snapped.toFloat()).let { drawLine(AureaColors.Keyframe, Offset(it, g.ruler), Offset(it, size.height), 1.5f * d) }
    }
}

private val SoundGreen = Color(0xFF12B48B)

/** [linked]: o som do vídeo, desenhado na faixa de som dele. */
private fun DrawScope.drawCutClip(
    store: EditorStore, g: CutFrame, clip: LayerRow, shift: Int, top: Float, tall: Float, linked: Boolean, waves: EditWaveCache, texts: TextMeasurer,
    generation: Int, selected: Boolean, primary: Boolean, drag: CutDrag?,
) {
    val d = g.d
    val scale = g.view.scale
    val origin = g.x(0f)
    val left = origin + (clip.startFrame + shift) * scale
    val right = origin + (clip.endFrame + shift) * scale
    val from = max(left, g.head)
    val to = min(right, size.width)
    if (to <= from) return
    val sound = linked || clip.isAudio
    val (look, icon) = studioLook(clip)
    val alpha = if (if (sound) !clip.muted else clip.visible) 1f else .4f
    val radius = CornerRadius(6f * d)
    // Um fio entre clipes encostados, para o corte aparecer.
    val w = max(right - left - d, 1.5f * d)
    val body = Path().apply { addRoundRect(RoundRect(left, top, left + w, top + tall, radius)) }
    val media = sound || !clip.adjustment && (clip.kind == LayerType.Video.kind || clip.kind == LayerType.Image.kind)
    val strip = if (media && tall >= 34f * d) 15f * d else 0f
    drawPath(body, if (sound) SoundGreen.copy(alpha = alpha * .62f) else look.copy(alpha = alpha))
    clipPath(body) {
        val y = top + strip
        val h = tall - strip
        if (sound) drawWave(store, clip, waves, generation, y, h, origin + shift * scale, scale, from, to, d, Color.White.copy(alpha = .85f * alpha))
        else if (media) {
            val tile = h * 1.6f
            val px = h.roundToInt().coerceIn(16, 192)
            var k = floor((from - left) / tile).toInt().coerceAtLeast(0)
            while (left + k * tile < to) {
                val at = (clip.startFrame + k * tile / scale).roundToInt().coerceIn(clip.startFrame, max(clip.startFrame, clip.endFrame - 1))
                waves.thumbnail(store, clip.id, at, px, generation, clip.startFrame - clip.offsetFrames)?.let { bitmap ->
                    val image = bitmap.asImageBitmap()
                    val w0 = min(image.width.toFloat(), image.height * 1.6f).roundToInt().coerceAtLeast(1)
                    val h0 = (w0 / 1.6f).roundToInt().coerceIn(1, image.height)
                    drawImage(image, IntOffset((image.width - w0) / 2, (image.height - h0) / 2), IntSize(w0, h0),
                        IntOffset((left + k * tile).roundToInt(), y.roundToInt()), IntSize(tile.roundToInt() + 1, h.roundToInt() + 1), alpha = alpha)
                }
                k++
            }
        }
        // O nome acompanha a vista; com efeito, o "fx" vem antes dele.
        val line = if (strip > 0f) strip else tall
        var x = from + 6f * d
        if (clip.effectCount > 0 && !linked && to - x > 26f * d) {
            val fx = texts.measure("fx", AureaType.of(9.5f, FontWeight.W700), softWrap = false, maxLines = 1)
            drawRoundRect(Color.Black.copy(alpha = .4f), Offset(x - 2f * d, top + (line - 12f * d) / 2f), Size(fx.size.width + 7f * d, 12f * d), CornerRadius(3f * d))
            drawText(fx, Color.White.copy(alpha = alpha), Offset(x + 1.5f * d, top + (line - fx.size.height) / 2f))
            x += fx.size.width + 11f * d
        }
        if (!media && to - x > 24f * d) { drawIcon(icon, x, top + (line - 14f * d) / 2f, 14f * d, Color.White.copy(alpha = .9f * alpha)); x += 19f * d }
        val room = (to - x - 5f * d).toInt()
        if (room > 14f * d) {
            val label = texts.measure(clip.name, AureaType.of(11f, FontWeight.W600).copy(color = Color.White), TextOverflow.Ellipsis, softWrap = false, maxLines = 1, constraints = Constraints(maxWidth = room))
            // Faixa baixa: o nome fica em cima dos quadros ou da onda, com um fundo para dar leitura.
            if (media && strip == 0f) drawRoundRect(Color.Black.copy(alpha = .5f), Offset(x - 3f * d, top + (tall - label.size.height) / 2f), Size(label.size.width + 6f * d, label.size.height.toFloat()), CornerRadius(3f * d))
            drawText(label, Color.White.copy(alpha = .95f * alpha), Offset(x, top + (line - label.size.height) / 2f))
        }
        if (clip.locked) drawRect(Color.Black.copy(alpha = .35f), Offset(from, top), Size(to - from, tall))
    }
    if (selected) drawRoundRect(AureaColors.Text, Offset(left + .5f * d, top + d), Size(max(d, w - d), tall - 2f * d), radius, style = Stroke(2f * d))
    if (linked) return
    val keys = StudioKeys.of(store.keyframes[clip.id])
    if (keys.isEmpty()) return
    val held = drag?.takeIf { it.kind == CutDragKind.Keys && it.clip.id == clip.id }
    // Tocando, ler o cabeçote aqui refaria as faixas a cada quadro.
    val playhead = if (store.playing) -1 else store.playhead
    var last = Int.MIN_VALUE
    for (key in keys) {
        if (key.time == last) continue
        last = key.time
        val grabbed = held != null && held.keys.first().time == key.time
        val frame = key.time + clip.startFrame + shift - clip.offsetFrames + if (grabbed) held!!.delta else 0
        val at = origin + frame * scale
        if (at < left - 1f || at > right + 1f || at < g.left - 1f || at > size.width) continue
        val y = top + tall - 8f * d
        val r = (if (grabbed) 7f else if (primary) 5f else 3.5f) * d
        val diamond = Path().apply { moveTo(at, y - r); lineTo(at + r, y); lineTo(at, y + r); lineTo(at - r, y); close() }
        drawPath(diamond, if (grabbed || frame == playhead) AureaColors.Accent else Color.White)
        drawPath(diamond, Color.Black.copy(alpha = .6f), style = Stroke(d))
    }
}
