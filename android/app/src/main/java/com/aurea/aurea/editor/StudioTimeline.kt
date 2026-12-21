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
import androidx.compose.ui.geometry.Rect
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.graphics.drawscope.DrawScope
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.drawscope.clipRect
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.input.pointer.AwaitPointerEventScope
import androidx.compose.ui.input.pointer.PointerEventType
import androidx.compose.ui.input.pointer.PointerIcon
import androidx.compose.ui.input.pointer.PointerId
import androidx.compose.ui.input.pointer.PointerType
import androidx.compose.ui.input.pointer.isAltPressed
import androidx.compose.ui.input.pointer.isCtrlPressed
import androidx.compose.ui.input.pointer.isSecondaryPressed
import androidx.compose.ui.input.pointer.isShiftPressed
import androidx.compose.ui.input.pointer.isTertiaryPressed
import androidx.compose.ui.input.pointer.pointerHoverIcon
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
import com.aurea.aurea.editor.timeline.TimelinePlatform
import com.aurea.aurea.editor.timeline.TimelineZoomRequests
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

/** Cor e ícone da camada na Edição. */
internal fun studioLook(clip: LayerRow): Pair<Color, EditIcon> = when {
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
internal fun studioRows(layers: List<LayerRow>): List<StudioRow> = studioPack(layers) ?:
    layers.groupBy { if (it.trackId != 0) "t${it.trackId}" else "l${it.id}" }
        .map { (key, clips) -> StudioRow(key, clips.sortedBy { it.startFrame }) }
        .sortedWith(compareBy({ it.audio }, { it.front.zIndex }))

/** A partir deste número a faixa já foi arrumada no projeto (`Engine::kArrangedTrack`). */
internal const val ARRANGED_TRACK = 1 shl 20

/**
 * Computador: quem não se cruza no tempo aparece na mesma faixa, como num editor de vídeo. É a
 * conta de `Composition::arrange_rows`; a primeira edição grava no projeto ([EditorStore.arrangeTracks]).
 */
private fun studioPack(layers: List<LayerRow>): List<StudioRow>? {
    if (!PlatformStudio.desktop || layers.isEmpty() || layers.any { it.trackId >= ARRANGED_TRACK || it.clipToBelow || it.magnetic }) return null
    val level = HashMap<Long, Int>()
    val placed = ArrayList<LayerRow>(layers.size)
    for (l in layers.sortedByDescending { it.zIndex }) {
        val audio = l.kind == LayerType.Audio.kind
        val media = l.kind == LayerType.Video.kind || l.kind == LayerType.Image.kind || l.kind == LayerType.Group.kind
        var at = if (audio || media) 0 else 1
        for (p in placed) if ((p.kind == LayerType.Audio.kind) == audio && p.startFrame < l.endFrame && p.endFrame > l.startFrame) at = max(at, level.getValue(p.id) + 1)
        level[l.id] = at
        placed += l
    }
    val (sound, picture) = placed.groupBy { (it.kind == LayerType.Audio.kind) to level.getValue(it.id) }.entries.partition { it.key.first }
    fun rows(from: List<Map.Entry<Pair<Boolean, Int>, List<LayerRow>>>) = from.map { (key, clips) -> StudioRow("p${key.first}${key.second}", clips.sortedBy { it.startFrame }) }
    return rows(picture.sortedByDescending { it.key.second }) + rows(sound).sortedBy { it.front.zIndex }
}

/** Computador: a mídia que acabou de entrar desce para a faixa mais baixa em que cabe por cima de tudo o que ela cobre. */
internal fun studioSettle(store: EditorStore, id: Long) {
    val all = studioRows(store.layers)
    val clip = store.layers.firstOrNull { it.id == id } ?: return
    if (clip.trackId < ARRANGED_TRACK) return
    val rows = all.slice(studioSpan(all, clip.kind == LayerType.Audio.kind))
    val own = rows.indexOfFirst { row -> row.clips.any { it.id == id } }
    if (own < 0 || rows[own].clips.size > 1) return
    var free: StudioRow? = null
    for (row in if (clip.kind == LayerType.Audio.kind) rows.filterIndexed { i, _ -> i != own } else rows.drop(own + 1)) {
        if (row.overlap(id, clip.startFrame, clip.endFrame) != null) { if (clip.kind == LayerType.Audio.kind) continue else break }
        free = row
    }
    free?.let { store.dropClips(listOf(id), 0, it.front.id) }
}

/** Computador: o vão clicado entre dois clipes; Delete o fecha. */
internal class StudioGap(val row: List<Long>, val from: Int, val to: Int)

/** Fecha o vão: em todas as faixas quando nenhuma tem clipe ali; senão, só na dele. */
internal fun studioCloseGap(store: EditorStore, gap: StudioGap) {
    store.arrangeTracks()
    val free = store.layers.none { it.id !in gap.row && it.startFrame < gap.to && it.endFrame > gap.from }
    val moving = store.layers.filter { it.startFrame >= gap.to && !it.locked && (free || it.id in gap.row) }
    val by = gap.to - gap.from
    store.beginGesture("fechar vao")
    store.setLayerRanges(LongArray(moving.size) { moving[it].id }, IntArray(moving.size) { moving[it].startFrame - by }, IntArray(moving.size) { moving[it].endFrame - by })
    store.endGesture()
}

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
    if (PlatformStudio.desktop) store.arrangeTracks()
    val all = studioRows(store.layers)
    val audio = all.firstOrNull { row -> row.clips.any { it.id == layer } }?.audio ?: return false
    val rows = all.slice(studioSpan(all, audio))
    val index = rows.indexOfFirst { row -> row.clips.any { it.id == layer } }
    val row = rows.getOrNull(index) ?: return false
    // Computador: entra na faixa vizinha quando há espaço.
    if (PlatformStudio.desktop) rows.getOrNull(if (up) index - 1 else index + 1)?.let { next ->
        val clip = row.clips.first { it.id == layer }
        if (next.overlap(layer, clip.startFrame, clip.endFrame) == null && store.dropClips(listOf(layer), 0, next.front.id) != 0L) return true
    }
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
internal fun studioMoveRow(store: EditorStore, row: StudioRow, before: StudioRow?) {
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
    if (PlatformStudio.desktop) {
        store.arrangeTracks()
        if (store.dropClips(listOf(layer.id), start - layer.startFrame) != 0L) return
    }
    val end = start + layer.endFrame - layer.startFrame
    store.beginGesture("mover")
    store.setLayerRanges(longArrayOf(layer.id), intArrayOf(start), intArrayOf(end))
    studioRows(store.layers).firstOrNull { row -> row.clips.any { it.id == layer.id } }
        ?.overlap(layer.id, start, end)?.let { store.moveLayerToRow(layer.id, it.id, 0) }
    store.endGesture()
}

/** Fecha (ou abre) o espaço que aparar [before] deixou: o que vem depois dela anda junto, em todas as faixas. */
internal fun studioRipple(store: EditorStore, before: LayerRow) {
    val now = store.layers.firstOrNull { it.id == before.id } ?: return
    studioRipple(store, before, now.startFrame, now.endFrame)
}

/** O mesmo, com as bordas novas já sabidas (a lista do app ainda pode ser a de antes). */
internal fun studioRipple(store: EditorStore, before: LayerRow, start: Int, end: Int) {
    val head = before.startFrame - start
    val shift = if (head != 0) head else end - before.endFrame
    if (shift == 0) return
    val moving = store.layers.filter { !it.locked && (if (it.id == before.id) head != 0 else it.startFrame >= before.endFrame) }
    fun from(l: LayerRow) = (if (l.id == before.id) start else l.startFrame) + shift
    fun to(l: LayerRow) = (if (l.id == before.id) end else l.endFrame) + shift
    store.setLayerRanges(LongArray(moving.size) { moving[it].id }, IntArray(moving.size) { from(moving[it]) }, IntArray(moving.size) { to(moving[it]) })
}

private enum class StudioDragKind { TrimIn, TrimOut, Move, Keys, Row, Slip, Slide }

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
    /** Computador: Ctrl empurra o que vem depois; Alt leva uma cópia. */
    var insert = false
    var copy by mutableStateOf(false)
    /** Até onde a borda vai sem entrar no clipe ao lado. */
    var floor = 0
    var ceiling = Int.MAX_VALUE
    val tool = TimelinePlatform.tool
    /** Quadros já aceitos pelo motor (roll, slip e slide andam por diferença). */
    var applied = 0
}

@Stable
private class StudioView(pxPerFrame: Float) {
    var pxPerFrame by mutableFloatStateOf(pxPerFrame)
    var scrollFrames by mutableFloatStateOf(0f)
    var scrollY by mutableFloatStateOf(0f)
    var drag by mutableStateOf<StudioDrag?>(null)
    var scrubbing by mutableStateOf(false)
    /** Computador: o laço de seleção, a camada do menu do botão direito e o ponteiro em cima de uma borda. */
    var lasso by mutableStateOf<Rect?>(null)
    var menu by mutableStateOf<Pair<Long, Offset>?>(null)
    var overEdge by mutableStateOf(false)
    /** Tesoura: o x do ponteiro, ou −1 fora das faixas. */
    var razorX by mutableFloatStateOf(-1f)
    var tapAt = 0L
    var tapClip = 0L
}

/**
 * 1.2.4 (Discord, itens 10 e 11): zoom e rolagem da timeline inteira da Edição por projeto,
 * fora da composição (par do `StudioTimelineMemory` do iOS). Vive só no processo.
 */
internal object StudioTimelineMemory {
    data class View(val pxPerFrame: Float, val scrollY: Float)

    private val views = HashMap<String, View>()

    @Synchronized fun view(path: String?): View? = path?.let { views[it] }
    @Synchronized fun save(path: String?, pxPerFrame: Float, scrollY: Float) {
        if (path == null || !(pxPerFrame > 0f) || !pxPerFrame.isFinite() || !scrollY.isFinite()) return
        views[path] = View(pxPerFrame, scrollY.coerceAtLeast(0f))
    }

    /** Só para os testes. */
    @Synchronized internal fun clear() = views.clear()
}

/** [single]: só a faixa da camada escolhida (com um painel aberto embaixo). */
@Composable
internal fun StudioTimeline(store: EditorStore, modifier: Modifier, single: Boolean, bottomInset: Float = 0f, onMusic: (() -> Unit)? = null) {
    val density = LocalDensity.current
    val fps = store.project.fps.takeIf { it > 0f } ?: 30f
    // 1.2.4 (Discord, itens 10 e 11): a timeline inteira da Edição some quando um painel abre
    // (a faixa entra no lugar) e voltava no topo e no zoom padrão. Agora retoma zoom e rolagem
    // do projeto. Só no celular e só a timeline inteira (o Aurea PC enquadra sozinho).
    val remembers = !single && !TimelinePlatform.anchorAtStart
    val view = remember(store) {
        StudioView(with(density) { 79.dp.toPx() } / fps).also { v ->
            if (remembers) StudioTimelineMemory.view(store.project.path)?.let { v.pxPerFrame = it.pxPerFrame; v.scrollY = it.scrollY }
        }
    }
    if (remembers) LaunchedEffect(view) {
        snapshotFlow { view.pxPerFrame to view.scrollY }.collect { (ppf, y) -> StudioTimelineMemory.save(store.project.path, ppf, y) }
    }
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
    // Aurea PC: o 0 fica à esquerda, a vista rola sozinha e o cabeçote anda pela régua.
    val anchored = TimelinePlatform.anchorAtStart && !single
    val center = if (anchored) with(density) { (EyeW + 14.dp).toPx() } else width / 2f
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
    val contentBottomState = rememberUpdatedState(rulerH + (rows.size + if (onMusic != null) 1 else 0) * pitch + bottomInset)
    val contentBottom = contentBottomState.value
    val contentBottomNow by contentBottomState

    fun frameAt(x: Float) = view.scrollFrames + (x - center) / view.pxPerFrame
    fun rowAt(y: Float): Int = floor((y - rulerH + view.scrollY) / pitch).toInt()
    fun clampX() {
        view.scrollFrames = if (!anchored) clampCentered(view.scrollFrames, duration)
            else view.scrollFrames.coerceIn(0f, max(0f, duration - (width - center) * .6f / view.pxPerFrame))
    }
    /** Zoom mantendo o quadro sob [x] parado na tela. */
    fun zoomAt(x: Float, factor: Float) {
        val frame = frameAt(x)
        view.pxPerFrame = (view.pxPerFrame * factor).coerceIn(with(density) { 0.02.dp.toPx() }, with(density) { 40.dp.toPx() })
        view.scrollFrames = frame - (x - center) / view.pxPerFrame
        clampX()
    }
    fun fit() {
        if (duration <= 0 || width <= center) return
        view.pxPerFrame = ((width - center - handleW - with(density) { 24.dp.toPx() }) / duration)
            .coerceIn(with(density) { 0.02.dp.toPx() }, with(density) { 12.dp.toPx() })
        view.scrollFrames = 0f
    }
    if (anchored) androidx.compose.runtime.SideEffect {
        TimelinePlatform.frameAt = { frameAt(it).roundToInt().coerceAtLeast(0) }
        TimelinePlatform.rowAt = { y -> if (y < rulerH) 0L else currentRows.getOrNull(rowAt(y))?.front?.id ?: 0L }
    }
    /** Tesoura: gruda no cabeçote e nos marcadores com o encaixe ligado. */
    fun razorFrame(x: Float): Int {
        val frame = frameAt(x).roundToInt()
        if (!store.snapping) return frame
        val reach = with(density) { 7.dp.toPx() } / view.pxPerFrame
        return (store.markers.frames.toList() + store.playhead).minByOrNull { abs(it - frame) }?.takeIf { abs(it - frame) <= reach } ?: frame
    }
    fun clampY() { view.scrollY = view.scrollY.coerceIn(0f, max(0f, contentBottomNow - height)) }

    LaunchedEffect(duration, view.pxPerFrame) { if (view.drag == null) clampX() }
    LaunchedEffect(contentBottom, height) { clampY() }
    LaunchedEffect(view, anchored, width) {
        snapshotFlow { store.playhead }.collect { frame ->
            if (view.drag != null || view.scrubbing) return@collect
            if (!anchored) { view.scrollFrames = frame.toFloat(); return@collect }
            // Vira a página quando o cabeçote sai da vista (tocando: logo na borda direita).
            val at = center + (frame - view.scrollFrames) * view.pxPerFrame
            if (at < center - 1f || at > width - handleW) {
                view.scrollFrames = if (store.playing) frame.toFloat() else frame - (width - center) * .3f / view.pxPerFrame
                clampX()
            }
        }
    }
    if (anchored) {
        LaunchedEffect(store.projectGeneration, duration > 0, width > center) { fit() }
        LaunchedEffect(view, width) {
            TimelineZoomRequests.flow.collect { factor ->
                val at = center + (store.playhead - view.scrollFrames) * view.pxPerFrame
                zoomAt(if (at in center..width) at else width / 2f, factor)
            }
        }
        LaunchedEffect(view, width) { TimelineZoomRequests.fitFlow.collect { fit() } }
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
        if (drag.kind == StudioDragKind.TrimIn) delta = max(delta, drag.floor - clip.startFrame)
        if (drag.kind == StudioDragKind.TrimOut && drag.ceiling != Int.MAX_VALUE) delta = min(delta, drag.ceiling - clip.endFrame)
        if (snapped >= 0 && snapped != drag.snapped) haptics.performHapticFeedback(HapticFeedbackType.TextHandleMove)
        drag.snapped = snapped
        if (delta == drag.delta) return
        drag.delta = delta
        /** Pede a diferença ao motor; se ele recusa tudo, tenta um passo menor (o fim da mídia). */
        fun shift(operation: Int, sign: Int = 1, previous: Long = 0, next: Long = 0) {
            var step = delta - drag.applied
            while (step != 0 && !store.shiftClipTime(clip.id, operation, step * sign, previous, next)) step /= 2
            drag.applied += step
            if (step != 0) drag.changed = true
        }
        val trimming = drag.kind == StudioDragKind.TrimIn || drag.kind == StudioDragKind.TrimOut
        if (drag.kind == StudioDragKind.Slip) { shift(2, sign = -1); return }
        if (drag.kind == StudioDragKind.Slide || trimming && drag.tool == TimelinePlatform.CutTool.Roll) {
            val around = currentRows.firstOrNull { row -> row.clips.any { it.id == clip.id } }?.clips.orEmpty()
            val here = around.firstOrNull { it.id == clip.id } ?: return
            val before = around.firstOrNull { it.id != clip.id && it.endFrame == here.startFrame }?.id ?: 0L
            val after = around.firstOrNull { it.id != clip.id && it.startFrame == here.endFrame }?.id ?: 0L
            when {
                drag.kind == StudioDragKind.Slide -> if (before != 0L && after != 0L) shift(5, previous = before, next = after)
                drag.kind == StudioDragKind.TrimIn -> if (before != 0L) shift(3, previous = before)
                else -> if (after != 0L) shift(4, next = after)
            }
            return
        }
        if (trimming && drag.tool == TimelinePlatform.CutTool.Stretch) {
            val from = if (drag.kind == StudioDragKind.TrimIn) (clip.startFrame + delta).coerceIn(0, clip.endFrame - 1) else clip.startFrame
            val to = if (drag.kind == StudioDragKind.TrimOut) (clip.endFrame + delta).coerceAtLeast(clip.startFrame + 1) else clip.endFrame
            if (store.stretchLayerSpan(clip.id, from, to)) drag.changed = true
            return
        }
        // Aparar vai ao motor a cada passo: quem limita (mídia, vizinhos) é ele.
        if (drag.kind == StudioDragKind.TrimIn) { store.trimStart(clip.id, (clip.startFrame + delta).coerceAtLeast(0)); drag.changed = true }
        if (drag.kind == StudioDragKind.TrimOut) { store.trimEnd(clip.id, clip.endFrame + delta); drag.changed = true }
    }

    fun commit(drag: StudioDrag) {
        val clip = drag.clip
        val list = currentRows
        when (drag.kind) {
            StudioDragKind.TrimIn, StudioDragKind.TrimOut -> if (drag.tool == TimelinePlatform.CutTool.Ripple) studioRipple(store, clip)
            StudioDragKind.Slip, StudioDragKind.Slide -> Unit
            StudioDragKind.Keys -> store.moveKeyframesTogether(clip.id, drag.keys, drag.delta)
            StudioDragKind.Row -> {
                val row = list.getOrNull(drag.row) ?: return
                if (PlatformStudio.desktop) store.arrangeTracks()
                if (drag.target != drag.row && drag.target != drag.row + 1) studioMoveRow(store, row, list.getOrNull(drag.target)?.takeIf { it.audio == row.audio })
            }
            StudioDragKind.Move -> {
                val many = store.selection.size > 1 && clip.id in store.selection
                val moving = if (many) store.layers.filter { it.id in store.selection && !it.locked } else listOf(clip)
                val delta = max(drag.delta, -(moving.minOfOrNull { it.startFrame } ?: 0))
                val changesRow = !many && !single && drag.target != drag.row
                if (delta == 0 && !changesRow) return
                if (PlatformStudio.desktop) {
                    // Como nos editores de vídeo: solta por cima (ou empurrando), no lugar e na faixa do ponteiro.
                    store.arrangeTracks()
                    val span = studioSpan(list, clip.kind == LayerType.Audio.kind)
                    val anchor = when {
                        !changesRow -> 0L
                        drag.target < span.first -> -1L
                        drag.target > span.last -> -2L
                        else -> list[drag.target].front.id
                    }
                    val first = store.dropClips(moving.map { it.id }, delta, anchor, drag.insert, drag.copy)
                    if (first != 0L) { if (drag.copy && !many) store.select(first); return }
                }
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
            if (anchored) clampX()
            update(drag)
        }
    }

    Box(Modifier.fillMaxSize()) {
        Canvas(Modifier.fillMaxSize().then(if (!anchored) Modifier else Modifier.pointerInput(store, width, height) {
            // Roda: anda nas faixas (ou no tempo, se todas cabem); Shift: tempo; Ctrl ou Alt: zoom no ponteiro.
            awaitPointerEventScope {
                while (true) {
                    val event = awaitPointerEvent()
                    val change = event.changes.firstOrNull() ?: continue
                    if (event.type == PointerEventType.Exit) view.razorX = -1f
                    if (event.type == PointerEventType.Move && !change.pressed) {
                        val p = change.position
                        view.razorX = if (p.y >= rulerH && p.x > center && p.x < width - handleW) p.x else -1f
                        val row = if (p.y >= rulerH && p.x < width - handleW) currentRows.getOrNull(rowAt(p.y)) else null
                        val reach = 6.dp.toPx()
                        view.overEdge = row?.clips?.any { clip ->
                            abs(center + (clip.startFrame - view.scrollFrames) * view.pxPerFrame - p.x) <= reach ||
                                abs(center + (clip.endFrame - view.scrollFrames) * view.pxPerFrame - p.x) <= reach
                        } == true
                    }
                    if (event.type != PointerEventType.Scroll) continue
                    val wheel = change.scrollDelta.let { if (it.y != 0f) it.y else it.x }
                    if (wheel == 0f) continue
                    val keys = event.keyboardModifiers
                    when {
                        keys.isCtrlPressed || keys.isAltPressed -> zoomAt(change.position.x, if (wheel < 0f) 1.2f else 1f / 1.2f)
                        change.scrollDelta.y != 0f && !keys.isShiftPressed && contentBottomNow > height -> { view.scrollY += wheel * pitch; clampY() }
                        else -> { view.scrollFrames += wheel * 56.dp.toPx() / view.pxPerFrame; clampX() }
                    }
                    change.consume()
                }
            }
        }.then(if (view.overEdge) Modifier.pointerHoverIcon(TimelinePlatform.resizeCursor ?: PointerIcon.Default) else Modifier)).pointerInput(store, width, single) {
            val touchSlop = viewConfiguration.touchSlop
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
                return StudioDrag(kind, clip, row, keys, frameAt(at.x), if (kind == StudioDragKind.Row || kind == StudioDragKind.Slip) null else snaps(clip), view.scrollFrames).also { it.pointer = at }
            }

            fun tap(p: Offset, additive: Boolean = false) {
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
                if (hit == null) {
                    if (!single && !store.layerSelectMode) store.clearSelection()
                    if (anchored) PlatformStudio.gap = currentRows.getOrNull(rowAt(p.y))?.let { row ->
                        val frame = frameAt(p.x)
                        val next = row.clips.filter { it.startFrame > frame }.minOfOrNull { it.startFrame } ?: return@let null
                        StudioGap(row.clips.map { it.id }, row.clips.filter { it.endFrame <= frame }.maxOfOrNull { it.endFrame } ?: 0, next).takeIf { frame >= 0f }
                    }
                    return
                }
                val clip = hit.second
                if (anchored) {
                    // Computador: Ctrl/Shift soma; o segundo clique rápido abre a camada; clicar de novo não solta.
                    val now = System.nanoTime() / 1_000_000
                    val again = clip.id == view.tapClip && now - view.tapAt < 400
                    view.tapClip = clip.id
                    view.tapAt = now
                    if (additive) { store.select(clip.id, additive = true); return }
                    if (again && !store.layerSelectMode) { view.tapAt = 0; PlatformStudio.onOpen?.invoke(store, clip); return }
                }
                if (store.layerSelectMode) { store.toggleLayerPick(clip.id); return }
                val keys = if (clip.id == store.primary) keysAt(clip, p.x) else emptyList()
                if (keys.isNotEmpty()) {
                    store.pause()
                    store.selectKeyframe(clip.id, keys.first())
                    store.seek(keys.first().time + clip.startFrame - clip.offsetFrames)
                } else if (clip.id != store.primary || store.selection.size > 1) store.select(clip.id)
                else if (!single && !anchored) store.clearSelection()
            }

            /** Computador: régua = cabeçote embaixo do ponteiro; vazio = laço; botão do meio = arrastar a vista. */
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
                val down = if (anchored) anyDown() else awaitFirstDown(requireUnconsumed = false)
                if (down.isConsumed) return@awaitEachGesture
                val origin = down.position
                val hit = if (origin.y >= rulerH) clipAt(origin) else null
                val mouse = anchored && down.type == PointerType.Mouse
                val slop = if (mouse) 3.dp.toPx() else touchSlop
                val modifiers = currentEvent.keyboardModifiers
                PlatformStudio.gap = null
                if (mouse && hit != null && TimelinePlatform.tool == TimelinePlatform.CutTool.Track && !currentEvent.buttons.isSecondaryPressed && origin.x < width - handleW) {
                    // Tudo daqui para a frente (Shift: só esta faixa); arrastar leva junto.
                    val from = hit.second.startFrame
                    val ids = (if (modifiers.isShiftPressed) currentRows[hit.first].clips else store.layers).filter { it.startFrame >= from && it.id != hit.second.id }.map { it.id }
                    if (hit.second.id !in store.selection || store.selection.size != ids.size + 1) {
                        store.clearSelection()
                        (ids + hit.second.id).forEach { store.select(it, additive = true) }
                    }
                }
                val additive = mouse && (modifiers.isCtrlPressed || modifiers.isShiftPressed)
                if (mouse && currentEvent.buttons.isSecondaryPressed) {
                    if (origin.y < rulerH) {
                        val near = store.markers.frames.minByOrNull { abs(it - frameAt(origin.x)) }
                        if (near != null && abs(near - frameAt(origin.x)) * view.pxPerFrame < edge) store.openMarkerEditor(near)
                    } else if (hit != null) {
                        if (hit.second.id !in store.selection) store.select(hit.second.id)
                        view.menu = hit.second.id to origin
                    }
                    return@awaitEachGesture
                }
                if (mouse && currentEvent.buttons.isTertiaryPressed) {
                    follow(down.id) { p, before ->
                        view.scrollFrames -= (p.x - before.x) / view.pxPerFrame; clampX()
                        view.scrollY -= p.y - before.y; clampY()
                    }
                    return@awaitEachGesture
                }
                if (anchored && origin.y < rulerH) {
                    fun at(x: Float) = frameAt(x).roundToInt().coerceIn(0, max(0, duration - 1))
                    store.pause()
                    view.scrubbing = true
                    store.scrubStart(at(origin.x))
                    try {
                        follow(down.id) { p, _ ->
                            if (p.x > width - handleW || p.x < center) { view.scrollFrames += (if (p.x < center) -1f else 1f) * 14.dp.toPx() / view.pxPerFrame; clampX() }
                            store.scrubTo(at(p.x))
                        } ?: tap(origin)
                    } finally {
                        store.scrubEnd()
                        view.scrubbing = false
                    }
                    return@awaitEachGesture
                }
                if (mouse && hit == null && origin.x < width - handleW) {
                    val top = origin.y + view.scrollY
                    val from = frameAt(origin.x)
                    val end = follow(down.id) { p, _ ->
                        val x = center + (from - view.scrollFrames) * view.pxPerFrame
                        val y = top - view.scrollY
                        view.lasso = Rect(min(x, p.x), min(y, p.y), max(x, p.x), max(y, p.y))
                    }
                    val box = view.lasso
                    view.lasso = null
                    if (end == null || box == null || box.maxDimension < slop) { tap(origin); return@awaitEachGesture }
                    val range = frameAt(box.left)..frameAt(box.right)
                    val picked = currentRows.slice(rowAt(box.top).coerceAtLeast(0)..min(currentRows.lastIndex, rowAt(box.bottom)))
                        .flatMap { it.clips }.filter { it.startFrame < range.endInclusive && it.endFrame > range.start }
                    if (!additive) store.clearSelection()
                    picked.forEach { if (it.id !in store.selection) store.select(it.id, additive = true) }
                    return@awaitEachGesture
                }
                if (mouse && hit != null && TimelinePlatform.tool == TimelinePlatform.CutTool.Razor && origin.x < width - handleW) {
                    // Tesoura: um clique corta ali; com Shift, todas as faixas.
                    store.arrangeTracks()
                    store.splitAtPlayhead(if (modifiers.isShiftPressed) store.layers.filter { !it.locked }.map { it.id } else listOf(hit.second.id), razorFrame(origin.x))
                    follow(down.id) { _, _ -> }
                    return@awaitEachGesture
                }
                val knob = hit?.second?.takeIf { (it.id == store.primary || mouse) && !store.layerSelectMode }?.let { clip ->
                    val left = center + (clip.startFrame - view.scrollFrames) * view.pxPerFrame
                    val right = center + (clip.endFrame - view.scrollFrames) * view.pxPerFrame
                    val inside = min(if (mouse) 7.dp.toPx() else edge, (right - left) / 4f)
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
                if (phase == 0) { if (!handle && !(mouse && hit != null && TimelinePlatform.tool == TimelinePlatform.CutTool.Track)) tap(origin, additive); return@awaitEachGesture }
                val active: StudioDrag? = when {
                    phase == 2 -> null
                    handle -> rowAt(origin.y).let { start(StudioDragKind.Row, it, currentRows[it].front, origin) }
                    knob != null -> start(knob, hit.first, hit.second, origin)?.also { if (hit.second.id != store.primary) store.select(hit.second.id) }
                    (phase == null || mouse) && hit != null -> {
                        val clip = hit.second
                        val keys = if (clip.id == store.primary) keysAt(clip, origin.x) else emptyList()
                        val tool = TimelinePlatform.tool
                        start(if (tool == TimelinePlatform.CutTool.Slip) StudioDragKind.Slip else if (tool == TimelinePlatform.CutTool.Slide) StudioDragKind.Slide
                            else if (keys.isNotEmpty()) StudioDragKind.Keys else StudioDragKind.Move, hit.first, clip, origin, keys)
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
                val trims = active != null && active.kind in listOf(StudioDragKind.TrimIn, StudioDragKind.TrimOut, StudioDragKind.Slip, StudioDragKind.Slide)
                if (trims) store.beginGesture("aparar")
                if (anchored && active != null && trims) {
                    store.arrangeTracks()
                    if (active.tool != TimelinePlatform.CutTool.Ripple && active.tool != TimelinePlatform.CutTool.Roll) {
                        val around = currentRows.getOrNull(active.row)?.clips.orEmpty().filter { it.id != active.clip.id }
                        active.floor = around.filter { it.endFrame <= active.clip.startFrame }.maxOfOrNull { it.endFrame } ?: 0
                        active.ceiling = around.filter { it.startFrame >= active.clip.endFrame }.minOfOrNull { it.startFrame } ?: Int.MAX_VALUE
                    }
                }
                view.drag = active
                if (anchored && active == null && phase != 2) return@awaitEachGesture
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
                            if (mouse) { active.insert = event.keyboardModifiers.isCtrlPressed; active.copy = event.keyboardModifiers.isAltPressed }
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
                        if (anchored) Unit
                        else if (view.scrollFrames != active.startScroll) store.seek(view.scrollFrames.roundToInt())
                        else view.scrollFrames = store.playhead.toFloat()
                    }
                }
            }
        }) { drawStudio(store, view, rows, waves, texts, musicLabel, center, rulerH, rowH, pitch, fps, eyeW, if (single) 0f else handleW, density.density, anchored) }
        // Num desenho à parte: tocar move só o cabeçote, sem refazer as faixas.
        if (anchored) Canvas(Modifier.fillMaxSize()) {
            drawPlayhead(texts, center + (store.playhead - view.scrollFrames) * view.pxPerFrame, store.playhead, fps, view.pxPerFrame, eyeW, density.density)
            view.lasso?.let { box ->
                drawRect(AureaColors.Accent.copy(alpha = .14f), box.topLeft, box.size)
                drawRect(AureaColors.Accent, box.topLeft, box.size, style = Stroke(density.density))
            }
            if (TimelinePlatform.tool == TimelinePlatform.CutTool.Razor && view.razorX >= 0f) {
                val at = center + (razorFrame(view.razorX) - view.scrollFrames) * view.pxPerFrame
                drawLine(AureaColors.Keyframe, Offset(at, rulerH), Offset(at, size.height), 1.5f * density.density)
            }
        }
        view.menu?.let { (id, at) ->
            Box(Modifier.offset { IntOffset(at.x.roundToInt(), at.y.roundToInt()) }.size(1.dp)) { PlatformStudio.clipMenu?.invoke(store, id) { view.menu = null } }
        }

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
                ) {
                    EditToolIcon(if (shown) EditIcon.Eye else EditIcon.EyeOff, if (shown) AureaColors.Muted else AureaColors.Disabled, 18.dp)
                }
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

internal fun DrawScope.drawIcon(icon: EditIcon, x: Float, y: Float, side: Float, color: Color) {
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
    center: Float, rulerH: Float, rowH: Float, pitch: Float, fps: Float, eyeW: Float, handleW: Float, dp: Float, anchored: Boolean = false,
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
            row.clips.forEach { if (drag?.kind != StudioDragKind.Move || drag.clip.id != it.id || drag.copy) clip(it, 0, top, it.id in selection, it.id == primary, drag) }
        }
        PlatformStudio.gap?.let { gap ->
            val i = rows.indexOfFirst { row -> row.clips.any { it.id in gap.row } }
            if (i >= 0) drawRoundRect(AureaColors.Text.copy(alpha = .16f), Offset(x(gap.from.toFloat()), rulerH + i * pitch - view.scrollY), Size((gap.to - gap.from) * scale, rowH), CornerRadius(8f * dp))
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
        // No PC o cabeçote anda: a régua mostra o tempo de dois em dois traços longos.
        if (anchored && long && tick / step % 2 == 0) {
            val label = texts.measure(studioClock(tick, fps), AureaType.of(10f, FontWeight.W500).copy(fontFeatureSettings = "tnum"), softWrap = false, maxLines = 1)
            drawText(label, AureaColors.Muted, Offset(at - label.size.width / 2f, 21f * dp - label.size.height / 2f))
        }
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
    if (!anchored) drawPlayhead(texts, center, scroll.roundToInt().coerceAtLeast(0), fps, scale, 0f, dp)
}

/** Qualquer botão do mouse: o [awaitFirstDown] do computador só vê o principal. */
internal suspend fun AwaitPointerEventScope.anyDown(): androidx.compose.ui.input.pointer.PointerInputChange {
    while (true) awaitPointerEvent().let { if (it.type == PointerEventType.Press) return it.changes.first() }
}

internal fun studioClock(frame: Int, fps: Float): String {
    val rate = fps.roundToInt().coerceAtLeast(1)
    return "%02d:%02d:%02d".format(java.util.Locale.ROOT, frame / rate / 60, frame / rate % 60, frame % rate)
}

/** O quadro atual, o tempo e o cabeçote, interrompido por ele. */
private fun DrawScope.drawPlayhead(texts: TextMeasurer, at: Float, frame: Int, fps: Float, scale: Float, left: Float, dp: Float) {
    if (at < left || at > size.width) return
    val clock = texts.measure(studioClock(frame, fps), AureaType.of(12f, FontWeight.W600).copy(fontFeatureSettings = "tnum"), softWrap = false, maxLines = 1)
    // left > 0 = PC: o tempo anda por cima dos números da régua.
    if (left > 0f) drawRect(AureaColors.EditorCanvas, Offset(at - clock.size.width / 2f - 8f * dp, 13.5f * dp), Size(clock.size.width + 16f * dp, 15f * dp))
    drawRect(AureaColors.Accent, Offset(at, 0f), Size((scale).coerceIn(3f * dp, 14f * dp), 6f * dp))
    drawLine(AureaColors.Text, Offset(at, 0f), Offset(at, 13f * dp), 1.8f * dp)
    drawText(clock, AureaColors.Text, Offset(at - clock.size.width / 2f, 21f * dp - clock.size.height / 2f))
    drawLine(AureaColors.Text, Offset(at, 29f * dp), Offset(at, size.height), 1.8f * dp, StrokeCap.Round)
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
        val ratio = if (PlatformStudio.desktop) 1.6f else 1f
        val tile = rowH * ratio
        val px = rowH.roundToInt().coerceIn(16, 192)
        var k = floor((from - left) / tile).toInt().coerceAtLeast(0)
        clipPath(Path().apply { addRoundRect(RoundRect(left, top, left + w, top + rowH, radius)) }) {
            while (left + k * tile < to) {
                val frame = (clip.startFrame + k * tile / scale).roundToInt().coerceIn(clip.startFrame, max(clip.startFrame, clip.endFrame - 1))
                waves.thumbnail(store, clip.id, frame, px, generation, clip.startFrame - clip.offsetFrames)?.let { bitmap ->
                    val image = bitmap.asImageBitmap()
                    val w0 = min(image.width.toFloat(), image.height * ratio).roundToInt().coerceAtLeast(1)
                    val h0 = (w0 / ratio).roundToInt().coerceIn(1, image.height)
                    drawImage(image, IntOffset((image.width - w0) / 2, (image.height - h0) / 2), IntSize(w0, h0),
                        IntOffset((left + k * tile).roundToInt(), top.roundToInt()), IntSize(tile.roundToInt() + 1, rowH.roundToInt()), alpha = alpha)
                }
                k++
            }
            // Computador: o som do vídeo embaixo dos quadros.
            if (PlatformStudio.desktop && clip.kind == LayerType.Video.kind) drawWave(store, clip, waves, generation, top + rowH * .66f, rowH * .34f,
                origin + shift * scale, scale, from, to, dp, Color.White.copy(alpha = .7f * alpha), Color.Black.copy(alpha = .55f))
        }
    }
    // O nome acompanha a vista, depois da aba do olho.
    if (!picture) drawName(texts, icon, clip.name, max(left, min(eyeW + 4f * dp, right)), to, top, rowH, Color.White.copy(alpha = .9f * alpha), dp)
    if (selected) drawRoundRect(AureaColors.Text, Offset(left, top + dp), Size(w, rowH - 2f * dp), radius, style = Stroke(2f * dp))
    // Keyframes: um losango por instante; os escolhidos para arrastar seguem o dedo.
    val keys = StudioKeys.of(store.keyframes[clip.id])
    if (keys.isNotEmpty()) {
        val moving = drag?.takeIf { it.kind == StudioDragKind.Keys && it.clip.id == clip.id }
        // Tocando no PC, ler o cabeçote aqui refaria as faixas a cada quadro.
        val playhead = if (TimelinePlatform.anchorAtStart && store.playing) -1 else store.playhead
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
