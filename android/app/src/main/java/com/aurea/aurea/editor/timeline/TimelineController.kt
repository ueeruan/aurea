package com.aurea.aurea.editor.timeline

import androidx.compose.animation.core.exponentialDecay
import com.aurea.aurea.config.UiV2
import com.aurea.aurea.ui.i18n.AppText
import com.aurea.aurea.R
import android.app.Application
import androidx.compose.animation.core.AnimationState
import androidx.compose.animation.core.animateDecay
import androidx.compose.animation.splineBasedDecay
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.calculateCentroid
import androidx.compose.foundation.gestures.calculateZoom
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.runtime.withFrameNanos
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.hapticfeedback.HapticFeedback
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.input.pointer.AwaitPointerEventScope
import androidx.compose.ui.input.pointer.PointerEvent
import androidx.compose.ui.input.pointer.PointerId
import androidx.compose.ui.input.pointer.PointerInputChange
import androidx.compose.ui.input.pointer.PointerInputScope
import androidx.compose.ui.input.pointer.isShiftPressed
import androidx.compose.ui.input.pointer.util.VelocityTracker
import androidx.compose.ui.input.pointer.util.addPointerInputChange
import androidx.compose.ui.unit.Density
import com.aurea.aurea.engine.KeyframeRow
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.theme.LayerType
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.launch
import java.util.Arrays
import androidx.compose.animation.core.animateTo
import androidx.compose.animation.core.spring
import kotlin.math.abs
import kotlin.math.floor
import kotlin.math.max

/**
 * Dono ÚNICO dos gestos da timeline (spec §11.3): um `pointerInput` na raiz
 * decide pelo hit-test calculado (a mesma geometria do pintor) o que o pouso
 * atingiu — pílula > losango > alça > corpo > vazio — e cada gesto fala com o
 * motor só pelo [EditorStore].
 *
 * Contratos que a spec pediu para acertar no port:
 * - a vista É o playhead do motor; o gesto que anda no tempo abre um scrub
 *   (`scrubStart/scrubTo/scrubEnd`, sempre em par) e a vista fracionária só
 *   existe enquanto ele dura (§8.3-1, bug 10.13). A pinça só muda a escala;
 * - todo arrasto que muda o projeto é UM passo de desfazer, aberto na 1ª
 *   mutação real e fechado ao soltar ou cancelar;
 * - um só contrato de losango: toque = escolhe e abre a curva; arrastar = move
 *   (bug 10.1).
 */
internal class TimelineController(
    val store: EditorStore,
    val state: TimelineState,
    private val scope: CoroutineScope,
) {
    /** Estado: as linhas derivadas dependem do ramo (Omega = `referenceTrial`). */
    var metrics by mutableStateOf(TimelineMetrics(1f))

    init { LaneNames.app = store.getApplication<Application>() }
    var onEmptyTap: () -> Unit = {}
    var onClosePanel: () -> Unit = {}
    /** Omega (P1-3): segurar o tempo atual abre o menu ancorado na aba (a casca o mostra). */
    var onTimeMenu: () -> Unit = { store.openMarkerEditor(store.playhead) }
    var onKeyframeTap: (Long, KeyframeRow) -> Unit = { _, _ -> }
    var onTrackTap: (Long, Int, Int, Int) -> Unit = { _, _, _, _ -> }
    /**
     * Camadas com as trilhas abertas: VÁRIAS de uma vez, cada uma com o seu ▸/▾
     * na calha. Omega (área 03, D-1): moram no store — o ⋮ da camada abre e fecha.
     */
    val expandedLayers = StoreBackedSet({ store.timelineExpandedLayers }, { store.timelineExpandedLayers = it })
    /**
     * Omega 0.3.2 (área 03): a timeline da referência — o ramo `referenceTrial`
     * das métricas (ativo no app; os testes de coordenadas do ramo antigo seguem nele).
     */
    private val omega: Boolean get() = metrics.referenceTrial
    /** Trilhas de grupo (Posição, Escala...) abertas nos eixos. */
    val openGroups = mutableStateOf<Set<LaneGroupKey>>(emptySet())
    var haptics: HapticFeedback? = null
    /** Anúncio para o leitor de tela (TalkBack) depois de uma edição feita só com gesto. */
    var announce: ((String) -> Unit)? = null

    /** A fileira tem um trecho com as trilhas abertas? */
    fun isExpanded(r: RowModel): Boolean {
        val open = expandedLayers.value
        if (open.isEmpty()) return false
        for (s in r.segments) if (s.id in open) return true
        return false
    }

    /** Linhas derivadas do que o store leu; refeitas só as que mudaram (fase 8D). */
    private val rowCache = RowCache()
    private var expandedBase: List<RowModel>? = null
    private var expandedRevision = -1
    private var expandedId: Set<Long>? = null
    private var expandedGroups: Set<LaneGroupKey>? = null
    private var expandedResult: List<RowModel> = emptyList()
    private var sharedInput: List<RowModel>? = null
    private var sharedResult: List<RowModel> = emptyList()
    val rows = derivedStateOf {
        val focus = store.timelineFocus
        // AE "Ocultar camadas tímidas": as tímidas saem antes de tudo (a ordem e o reordenar usam ids).
        val cached = withoutShy(rowCache.build(store.layers, store.keyframes), store.hideShy)
        // Painel focado: na principal, o parâmetro dele forte e os outros
        // parâmetros animados esmaecidos (antes sumiam da barra).
        val perLayer = if (focus == null) cached else cached.map { row ->
            val layer = if (row.id == store.primary) store.layers.firstOrNull { it.id == row.id } else null
            if (row.id != store.primary || layer == null) row else buildFocusedRow(layer,
                store.keyframes[row.id].orEmpty(), focus, row.instants)
        }
        // Uma fileira por LINHA: refeita só quando as linhas por camada mudam.
        // Omega (P0-1): uma camada por linha, sem mudar o motor (`trackId` fica).
        val base = if (omega) timelineLayerRows(perLayer, perLayer = true)
        else if (sharedInput === perLayer) sharedResult else sharedRows(perLayer).also {
            sharedInput = perLayer
            sharedResult = it
        }
        val ids = expandedLayers.value.takeUnless { state.compact }.orEmpty()
        val groups = openGroups.value
        val revision = store.curveRevision
        val expanded = if (ids.isEmpty()) base
        else if (expandedBase === base && expandedId == ids && expandedGroups == groups && expandedRevision == revision) expandedResult
        else {
            expandedBase = base; expandedId = ids; expandedGroups = groups; expandedRevision = revision
            expandedRows(base, ids, groups, store.keyframes) { store.timelineEffects(it) }.also { expandedResult = it }
        }
        // 0.5.3: grupos abertos NA timeline (o conteúdo recuado embaixo de cada um).
        val innerRows = store.groupInnerRows
        if (state.compact || innerRows.isEmpty()) expanded
        else {
            // 1.2.4 (item 6): a camada de dentro escolhida mostra os losangos dela.
            val innerSel = store.groupInnerSelection
            val innerKeys = innerSel?.let { store.keysForLayer(it.second) }.orEmpty()
            withInlineGroups(expanded, innerModels(innerRows, innerSel, innerKeys))
        }
    }
    private var innerInput: Map<Long, List<com.aurea.aurea.state.GroupInnerRow>>? = null
    private var innerSelInput: Pair<Long, Long>? = null
    private var innerKeysInput: List<KeyframeRow>? = null
    private var innerResult: Map<Long, List<RowModel>> = emptyMap()
    /** As linhas de dentro viram RowModel uma vez por releitura do motor, escolha ou keyframes (não a cada quadro). */
    private fun innerModels(
        map: Map<Long, List<com.aurea.aurea.state.GroupInnerRow>>,
        selection: Pair<Long, Long>?,
        keys: List<KeyframeRow>,
    ): Map<Long, List<RowModel>> {
        if (innerInput === map && innerSelInput == selection && innerKeysInput === keys) return innerResult
        innerInput = map
        innerSelInput = selection
        innerKeysInput = keys
        innerResult = innerGroupModels(map, selection, keys)
        return innerResult
    }
    // Seleção como LongArray ordenado: `Set<Long>.contains` encaixotaria o id a cada linha pintada.
    private val selectedIds = derivedStateOf { store.selection.toLongArray().also { it.sort() } }
    private val primaryId = derivedStateOf { store.primary ?: NO_ID }

    fun isSelected(id: Long) = Arrays.binarySearch(selectedIds.value, id) >= 0
    /** 0.5.3: a linha está escolhida — a de dentro de um grupo pela seleção interna (os ids se repetem). */
    fun isRowSelected(s: RowModel): Boolean =
        if (s.inner) store.groupInnerSelection.let { it != null && it.first == s.group && it.second == s.id } else isSelected(s.id)
    fun selectionSize() = selectedIds.value.size
    private fun multi() = selectionSize() >= 2

    // =========================================================================
    // Linhas visíveis (no compacto, só a camada escolhida — A.01 `singleLayerId`)
    // =========================================================================
    private val compactRow = derivedStateOf { findCompactRow(rows.value) }

    fun rowCount(list: List<RowModel>): Int =
        if (!state.compact) list.size else if (compactRow.value != null) 1 else 0

    fun rowAt(list: List<RowModel>, i: Int): RowModel? =
        if (!state.compact) list.getOrNull(i) else compactRow.value

    fun rowHeight(row: RowModel): Float = timelineRowHeight(row, metrics.row, metrics.density)
    private var geometryRows: List<RowModel>? = null
    private var geometryMetrics: TimelineMetrics? = null
    private var rowOffsets = FloatArray(1)
    private var mainCameraRowIndex = -1
    private fun offsets(): FloatArray {
        val current = rows.value
        if (geometryRows !== current || geometryMetrics !== metrics) {
            geometryRows = current
            geometryMetrics = metrics
            rowOffsets = FloatArray(current.size + 1)
            mainCameraRowIndex = -1
            for (i in current.indices) {
                val row = current[i]
                rowOffsets[i + 1] = rowOffsets[i] + rowHeight(row)
                if (mainCameraRowIndex < 0 && row.track == null && !row.inner && row.type == LayerType.Camera && row.visible) {
                    mainCameraRowIndex = i
                }
            }
        }
        return rowOffsets
    }
    fun mainCameraRow(): Int {
        offsets()
        return mainCameraRowIndex
    }
    fun rowTop(index: Int): Float = if (state.compact) 0f else offsets().let { it[index.coerceIn(0, it.lastIndex)] }
    fun rowIndexAt(y: Float): Int = if (state.compact) {
        if (y < 0f) -1 else if (y < metrics.row) 0 else 1
    } else {
        val offsets = offsets()
        val index = Arrays.binarySearch(offsets, y)
        if (index >= 0) index else -index - 2
    }

    /**
     * No compacto aparece a LINHA inteira da escolhida: depois de um split os
     * dois pedaços continuam à vista (só o trecho escolhido fazia a metade
     * nova sumir, e o corte parecia não ter funcionado).
     */
    private fun findCompactRow(list: List<RowModel>): RowModel? {
        val p = primaryId.value
        // Omega (P0-1/P1-7): o foco mostra SÓ a linha da camada escolhida.
        if (omega) {
            for (i in list.indices) if (list[i].track == null && list[i].id == p) return list[i]
            return null
        }
        for (i in list.indices) if (list[i].segment(p) != null) return list[i]
        return null
    }

    /** O trecho [id], esteja ele sozinho na fileira ou dividindo a linha. */
    private fun rowById(id: Long): RowModel? {
        val list = rows.value
        // As linhas de dentro de um grupo aberto têm ids de OUTRA composição.
        for (i in list.indices) if (!list[i].inner) list[i].segment(id)?.let { return it }
        return null
    }

    /** 0.5.3: a linha de dentro (grupo, camada) como está agora. */
    private fun innerRowById(group: Long, id: Long): RowModel? {
        val list = rows.value
        for (r in list) if (r.inner && r.group == group && r.id == id) return r
        return null
    }

    /** Índice da fileira onde o trecho [id] mora (a última, como antes); −1 se nenhuma. */
    private fun rowIndexOf(list: List<RowModel>, id: Long): Int {
        var idx = -1
        for (i in list.indices) if (list[i].segment(id) != null) idx = i
        return idx
    }

    // 0.3.6: a parte coberta pelo painel por cima ([TimelineState.obscuredBottom]) não
    // conta como vista: a última fileira pode subir até logo acima dele.
    private fun maxScroll(n: Int): Float =
        max(0f, rowTop(n) + metrics.bottomPad - (state.height - metrics.rowsTop - state.obscuredBottom.coerceAtLeast(0f)))

    /** A rolagem à vista: presa aos limites, mais o elástico da ponta enquanto ele dura (UI v2). */
    fun clampedScroll(n: Int): Float = if (state.compact) 0f else state.scrollY.coerceIn(0f, maxScroll(n)) + state.overY

    private fun clampScroll(v: Float): Float = v.coerceIn(0f, maxScroll(rowCount(rows.value)))

    // =========================================================================
    // Vista (frame sob o cabeçote fixo)
    // =========================================================================
    private val fps: Float get() = TimeAxis.safeFps(store.project.fps)
    fun pxPerFrame(): Float = TimeAxis.pxPerFrame(state.pps, metrics.density, fps)
    fun view(): Double {
        val over = state.overX
        return if (over == 0f) restView() else restView() + over / pxPerFrame()
    }

    /** A vista sem o elástico: o tempo sob o cabeçote. */
    fun restView(): Double {
        // Modo AE: a vista é a rolagem própria (o 0 à esquerda das trilhas); o cabeçote anda.
        if (TimelinePlatform.anchorAtStart) return state.aeOrigin + (centerX() - aeLeft()) / pxPerFrame()
        val held = state.heldView
        if (!held.isNaN()) return held
        // Tocando, o cabeçote fracionário: a timeline desliza em vez de pular de quadro
        // em quadro. Longe do inteiro (um seek que o motor ainda não aplicou), vale o inteiro.
        val smooth = store.playheadSmooth
        val frame = store.playhead.toDouble()
        return if (!smooth.isNaN() && kotlin.math.abs(smooth - frame) < 1.5) smooth else frame
    }

    private fun centerX() = state.width / 2f
    /** Modo AE: onde o quadro 0 encosta (logo depois da coluna das camadas). */
    private fun aeLeft() = metrics.headerColumn + 12f * metrics.density

    /** Modo AE: rola a vista (sem mexer no cabeçote). */
    fun aePan(deltaFrames: Double) { state.aeOrigin = max(0.0, state.aeOrigin + deltaFrames) }

    /** Modo AE: o zoom mantém o cabeçote no mesmo lugar da tela. */
    fun aeZoom(factor: Float) {
        val head = store.playhead.toDouble()
        val x = TimeAxis.xOf(head, view(), pxPerFrame(), centerX())
        state.pps = Zoom.clamp(state.pps * factor)
        state.aeOrigin = max(0.0, head - (x - aeLeft()) / pxPerFrame())
    }

    /** Modo AE, tocando: o cabeçote saiu da vista → vira a página (como no AE). */
    fun aeFollow() {
        if (!TimelinePlatform.anchorAtStart || state.width <= 0) return
        val x = TimeAxis.xOf(store.playhead.toDouble(), view(), pxPerFrame(), centerX())
        if (x < aeLeft() || x > state.width - 8f * metrics.density)
            state.aeOrigin = max(0.0, store.playhead - 0.05 * (state.width - aeLeft()) / pxPerFrame())
    }
    private val DOUBLE_TAP_MS get() = android.view.ViewConfiguration.getDoubleTapTimeout().toLong()
    private fun frameAt(x: Float) = TimeAxis.frameAt(x, view(), pxPerFrame(), centerX())
    private fun xOf(frame: Int) = TimeAxis.xOf(frame.toDouble(), view(), pxPerFrame(), centerX())

    private var scrubOpen = false

    /** Fim do conteúdo em quadros (a barra de rolagem do tempo). */
    fun contentEnd(): Float {
        val nav = store.navigationEnd
        return (if (nav == Int.MAX_VALUE) store.project.durationFrames else nav).toFloat()
    }

    private fun limitView(v: Double): Double =
        TimeAxis.clampView(v, store.project.durationFrames).coerceAtMost(store.navigationEnd.toDouble())

    // --- UI v2: elástico das pontas ([Elastic]) ---------------------------------------
    private var springX: Job? = null
    private var springY: Job? = null

    /** Velocidade de entrada da mola, presa para o pico não passar de ~1/3 da vista. */
    private fun bounceVelocity(v: Float, size: Float): Float {
        val cap = size * 0.35f * kotlin.math.sqrt(Elastic.STIFFNESS) * 2.718f
        return v.coerceIn(-cap, cap)
    }

    private fun bounceX(v: Float) {
        springX?.cancel()
        springX = scope.launch {
            AnimationState(state.overX, bounceVelocity(v, state.width.toFloat()))
                .animateTo(0f, spring(1f, Elastic.STIFFNESS, 0.5f)) { state.overX = value }
            state.overX = 0f
        }
    }

    private fun bounceY(v: Float) {
        springY?.cancel()
        springY = scope.launch {
            AnimationState(state.overY, bounceVelocity(v, state.height.toFloat()))
                .animateTo(0f, spring(1f, Elastic.STIFFNESS, 0.5f)) { state.overY = value }
            state.overY = 0f
        }
    }

    /** Leva a vista a `v` pelo scrub do motor (o 1º passo abre o scrub e pausa). */
    private fun holdView(v: Double) {
        // Modo AE: segurar a vista (arrasto no vazio, inércia, auto-rolagem) só rola.
        if (TimelinePlatform.anchorAtStart) {
            state.aeOrigin = max(0.0, v - (centerX() - aeLeft()) / pxPerFrame())
            return
        }
        val c = limitView(v)
        val f = c.toFrame()
        state.heldView = c
        if (!scrubOpen) {
            scrubOpen = true
            if (store.playing) store.pause()
            store.scrubStart(f)
        } else {
            store.scrubTo(f)
        }
    }

    /**
     * Teto da auto-rolagem do gesto de edição em curso ([GestureLimit]); NONE
     * fora de gesto. Congelado no começo do arraste/aparo: o `navigationEnd`
     * vivo cresce com o próprio clipe arrastado e virava catraca.
     */
    private var gestureLimit = GestureLimit.NONE

    /** Captura o teto do gesto uma vez (no começo); os passos seguintes reusam. */
    private fun captureGestureLimit(): Long {
        if (gestureLimit == GestureLimit.NONE) {
            val nav = store.navigationEnd
            // Sem a leitura do motor (navigationEnd = Int.MAX_VALUE), usa o fim das camadas.
            val navEnd = if (nav == Int.MAX_VALUE) (rows.value.maxOfOrNull { it.end } ?: 0) else nav
            gestureLimit = GestureLimit.autoScrollLimit(navEnd.toLong(), store.project.durationFrames.toLong(), fps.toDouble())
        }
        return gestureLimit
    }

    /** Solta a vista: fecha o scrub e ela volta a ser o playhead do motor. */
    private fun releaseView() {
        if (scrubOpen) {
            scrubOpen = false
            store.scrubEnd()
        }
        state.heldView = Double.NaN
    }

    // =========================================================================
    // Desfazer: 1 gesto = 1 passo, aberto na 1ª mutação real
    // =========================================================================
    private var undoOpen = false

    private fun openUndo(label: String) {
        if (!undoOpen) {
            undoOpen = true
            store.beginGesture(label)
        }
    }

    private fun closeUndo() {
        if (undoOpen) {
            undoOpen = false
            store.endGesture()
        }
    }

    // =========================================================================
    // Háptico (spec §5.10)
    // =========================================================================
    private fun tick() = haptics?.performHapticFeedback(HapticFeedbackType.SegmentTick)
    private fun light() = haptics?.performHapticFeedback(HapticFeedbackType.VirtualKey)
    /** Um tique por frame que o losango anda (o dedo sente o passo, como a alça de texto). */
    private fun frameTick() = haptics?.performHapticFeedback(HapticFeedbackType.TextHandleMove)
    private fun heavy() = haptics?.performHapticFeedback(HapticFeedbackType.LongPress)

    private fun pauseIfPlaying() {
        if (store.playing) store.pause()
    }

    private fun setGuide(frame: Int) {
        if (frame == state.guideFrame) return
        if (frame != Snap.NONE) tick()
        state.guideFrame = frame
    }

    // =========================================================================
    // Hit-test
    // =========================================================================
    private class Hit {
        var kind = HitKind.NONE
        /** O TRECHO atingido; na pílula de uma fileira compartilhada, a fileira ([lane]). */
        var row: RowModel? = null
        /** A fileira inteira sob o dedo (reordenar na vertical leva a linha toda). */
        var lane: RowModel? = null
        var rowIndex = -1
        var keyIndex = -1
    }

    private val hitOut = IntArray(1)

    /** Hit-test de UM trecho na fileira (a mesma geometria do pintor); o losango vai em `hitOut[0]`. */
    private fun hitSegment(s: RowModel, x: Float, y: Float): HitKind {
        val m = metrics
        val x0 = xOf(s.start)
        val x1 = xOf(s.end)
        val adjustmentKeys = adjustmentSummary(s) && store.canSelectAdjustmentTimelineKeys(s.id) || summaryKeys(s)
        return RowHit.hit(
            m, x, y, state.width.toFloat(), x0, x1, handlesOn(s), state.compact && isRowSelected(s),
            keysEnabled = !s.inner && !multi() && KeyframeVisibility.visible(store.showAllKeyframes, s.track != null, isSelected(s.id)) &&
                KeyframeVisibility.editable(isSelected(s.id), store.keySelectMode, s.track != null),
            instants = s.instants,
            view = view(), pxPerFrame = pxPerFrame(), centerX = centerX(), out = hitOut,
            canEditKey = { index -> adjustmentKeys || s.keysAt[index].any { canEditKey(s, it) } },
        )
    }

    private fun canEditKey(row: RowModel, key: KeyframeRow): Boolean =
        store.canEditTimelineKeyframe(row.id, key.property, key.effectIndex)

    private fun adjustmentSummary(row: RowModel): Boolean =
        row.track == null && !row.inner && store.isSelectedTimelineAdjustment(row.id)

    /**
     * Feedback 10/12: o resumo da camada escolhida (qualquer tipo) arrasta todos os
     * keyframes do instante, com ou sem painel aberto — antes, num losango só de efeito
     * o arrasto caía no corpo e deslizava o clipe. O par do iOS: TimelineView.swift.
     */
    private fun summaryKeys(row: RowModel): Boolean =
        row.track == null && !row.inner && store.canDragTimelineSummaryKeys(row.id)

    /** Alças de aparar: só no trecho que é a ÚNICA escolha (Omega: só no foco, P1-7). */
    private fun handlesOn(s: RowModel) = if (s.inner) {
        // 0.5.3: a camada de dentro escolhida tem as alças na visão geral (o grupo continua fechado).
        s.inlineEditable && !s.locked && !state.compact && isRowSelected(s)
    } else s.track == null && selectionSize() == 1 && isSelected(s.id) && !s.locked &&
        // UI v2 (teste): as alças também na visão geral (no AM a borda apara direto, T7).
        (!omega || state.compact || UiV2.ligada)

    /**
     * O que está sob o dedo. 0.3.6 (keys, item 2): o losango da camada escolhida
     * tem alvo de [TimelineMetrics.keyReachV] × 2 (44 dp) na vertical — a linha
     * tem 28 —, então um toque que cai na régua, no vazio ou no corpo da linha
     * vizinha, mas perto do losango, vai para ele (antes a régua buscava, o vazio
     * saía do foco e o vizinho era escolhido). Alça, cabeçalho e losango da
     * própria linha continuam na frente.
     */
    private fun hitAt(p: Offset): Hit {
        val hit = rowHitAt(p)
        if (hit.kind != HitKind.RULER && hit.kind != HitKind.NONE && hit.kind != HitKind.BODY) return hit
        return nearKeyHit(p) ?: hit
    }

    /** Losango de uma camada (linha de camada, não trilha) cujo centro está a até [TimelineMetrics.keyReachV] do dedo. */
    private fun nearKeyHit(p: Offset): Hit? {
        val m = metrics
        if (p.x < m.headerColumn) return null
        val list = rows.value
        val n = rowCount(list)
        if (n == 0) return null
        val scroll = clampedScroll(n)
        val center = rowIndexAt(p.y - m.rowsTop + scroll)
        var best: Hit? = null
        var bestDy = Float.MAX_VALUE
        for (j in center - 1..center + 1) {
            if (j !in 0 until n) continue
            val r = rowAt(list, j) ?: continue
            if (r.track != null) continue   // trilhas abertas: LaneTouch
            val dy = kotlin.math.abs(p.y - (m.rowsTop + rowTop(j) - scroll + m.barTop + m.diamondCyNormal))
            if (dy > m.keyReachV || dy >= bestDy) continue
            for (s in r.segments) {
                if (hitSegment(s, p.x, m.diamondCyNormal) != HitKind.KEYFRAME) continue
                best = Hit().also {
                    it.kind = HitKind.KEYFRAME
                    it.row = s
                    it.lane = r
                    it.rowIndex = j
                    it.keyIndex = hitOut[0]
                }
                bestDy = dy
                break
            }
        }
        return best
    }

    private fun rowHitAt(p: Offset): Hit {
        val hit = Hit()
        val m = metrics
        // 0.3.3 recursos: o marcador antigo voltou — o relógio é parte da régua
        // (tocar não marca, segurar não abre menu); marca-se pelo botão do
        // transporte, pela âncora do palco ou pelo menu (como na 0.3.2).
        if (p.y < m.rowsTop) {
            hit.kind = HitKind.RULER
            return hit
        }
        val list = rows.value
        val n = rowCount(list)
        val scroll = clampedScroll(n)
        val i = rowIndexAt(p.y - m.rowsTop + scroll)
        if (i !in 0 until n) return hit
        val r = rowAt(list, i) ?: return hit
        val top = m.rowsTop + rowTop(i) - scroll
        val y = if (r.track == null) (p.y - top - m.barTop).coerceAtLeast(0f) else m.diamondCyNormal
        hit.lane = r
        hit.rowIndex = i
        if (r.track != null && !state.compact) return laneHit(hit, list, i, p.x, p.y - m.rowsTop + scroll)
        val segs = r.segments
        if (segs.size == 1) {
            val s = segs[0]
            hit.kind = hitSegment(s, p.x, y)
            if (s.track != null && hit.kind != HitKind.KEYFRAME) hit.kind = HitKind.BODY
            hit.row = s
            hit.keyIndex = hitOut[0]
            return hit
        }
        // FILEIRA COMPARTILHADA: a pílula é da fileira; o resto é de UM trecho.
        if (p.x < m.headerColumn) {
            hit.kind = hitSegment(segs[0], p.x, y)
            hit.row = r
            return hit
        }
        // Prioridade entre os trechos: alça/losango do trecho escolhido (as alças
        // ficam por cima do vizinho encostado) > o trecho sob o dedo (o escolhido,
        // se as barras mínimas se cruzam; senão o de cima no desenho) > qualquer
        // folga de toque que responda (losango na borda, alça por fora da barra).
        var best: RowModel? = null
        var bestKind = HitKind.NONE
        var bestKey = -1
        var bestScore = 0
        for (s in segs) {
            val kind = hitSegment(s, p.x, y)
            if (kind == HitKind.NONE) continue
            val x0 = xOf(s.start)
            val x1 = xOf(s.end)
            val score = when {
                kind == HitKind.KEYFRAME -> 5
                handlesOn(s) && (kind == HitKind.TRIM_START || kind == HitKind.TRIM_END) -> 4
                kind == HitKind.CAP_BACK && isSelected(s.id) -> 4
                p.x >= x0 && p.x <= x1 -> if (isSelected(s.id)) 3 else 2
                else -> 1
            }
            if (score > bestScore || (score == 2 && bestScore == 2)) {
                best = s
                bestKind = kind
                bestKey = hitOut[0]
                bestScore = score
            }
        }
        hit.row = best ?: segs[0]
        hit.kind = bestKind
        hit.keyIndex = bestKey
        return hit
    }

    /**
     * Toque numa TRILHA de propriedade (baixa, 16 dp): o losango da trilha sob
     * o dedo; se ali não há nada, o da trilha vizinha mais perto (folga
     * vertical — o alvo de cada losango fica com ≥ 32 dp). Na calha, a trilha
     * de GRUPO devolve HEADER (abre/fecha os eixos); o resto da trilha é BODY.
     */
    private fun laneHit(hit: Hit, list: List<RowModel>, index: Int, x: Float, contentY: Float): Hit {
        val order = LaneTouch.order({ rowAt(list, it)?.track != null }, offsets(), index, contentY, metrics.laneTouchReach)
        for (j in order) {
            val s = rowAt(list, j) ?: continue
            val kind = hitSegment(s, x, metrics.diamondCyNormal)
            val groupToggle = kind == HitKind.HEADER && s.track?.group == true
            if (kind == HitKind.KEYFRAME || groupToggle) {
                hit.kind = kind
                hit.row = s
                hit.lane = s
                hit.rowIndex = j
                hit.keyIndex = if (kind == HitKind.KEYFRAME) hitOut[0] else -1
                return hit
            }
        }
        val s = rowAt(list, index)
        hit.row = s
        hit.kind = if (s == null) HitKind.NONE else HitKind.BODY
        hit.keyIndex = -1
        return hit
    }

    // =========================================================================
    // Laço de gestos
    // =========================================================================
    /**
     * Roda do mouse (só no modo AE do Aurea PC; no toque não há roda): rola as
     * camadas; Shift rola o tempo. Alt/Ctrl + roda é o zoom (tratado na janela).
     */
    suspend fun PointerInputScope.handleWheel() {
        if (!TimelinePlatform.anchorAtStart) return
        awaitPointerEventScope {
            while (true) {
                val ev = awaitPointerEvent()
                if (ev.type != androidx.compose.ui.input.pointer.PointerEventType.Scroll) continue
                if (ev.changes.any { it.isConsumed }) continue
                val dy = ev.changes.firstOrNull()?.scrollDelta?.y ?: continue
                if (ev.keyboardModifiers.isShiftPressed) aePan(dy * 40.0 / pxPerFrame())
                else state.scrollY = clampScroll(state.scrollY + dy * 40f * metrics.density)
                ev.changes.forEach { it.consume() }
            }
        }
    }

    suspend fun PointerInputScope.handleGestures() {
        awaitEachGesture {
            val down = awaitFirstDown(requireUnconsumed = false)
            down.consume()
            // Modo AE: a régua leva o cabeçote até o ponteiro e segue o arrasto.
            if (TimelinePlatform.anchorAtStart && down.position.y < metrics.rowsTop) {
                fun seekAt(x: Float) = store.seek(frameAt(x).coerceIn(0.0, (store.navigationEnd.coerceAtLeast(1) - 1).toDouble()).toFrame())
                if (store.playing) store.pause()
                seekAt(down.position.x)
                while (true) {
                    val ev = awaitPointerEvent()
                    val ch = changeOf(ev, down.id) ?: break
                    if (!ch.pressed) { ch.consume(); break }
                    ch.consume()
                    seekAt(ch.position.x)
                }
                return@awaitEachGesture
            }
            // Um dedo que pousa para a inércia (horizontal e vertical) — e esse toque só para, não escolhe.
            val stoppedFling = stopFlings()
            try {
                if (!captionEdgeDrag(down)) gesture(down, stoppedFling)
            } finally {
                endInteraction()
            }
        }
    }

    private suspend fun AwaitPointerEventScope.captionEdgeDrag(down: PointerInputChange): Boolean {
        val hit = rowHitAt(down.position)
        val row = hit.row ?: return false
        if (row.inner || row.track != null || row.locked || down.position.x < metrics.headerColumn || store.captions.selectedBlocks.size != 1) return false
        val track = store.captionTracks.firstOrNull { it.layer == row.id } ?: return false
        val block = track.segments.firstOrNull { it.id in store.captions.selectedBlocks } ?: return false
        val shift = row.start - row.offset
        val left = xOf(block.start + shift)
        val right = xOf(block.end + shift)
        val distance = minOf(abs(down.position.x - left), abs(down.position.x - right))
        if (distance > 16f * metrics.density) return false
        val trimStart = abs(down.position.x - left) <= abs(down.position.x - right)
        val index = track.segments.indexOf(block)
        val lower = track.segments.getOrNull(index - 1)?.end ?: 0
        val upper = track.segments.getOrNull(index + 1)?.start ?: maxOf(block.end, store.project.durationFrames - shift)
        val initial = frameAt(down.position.x)
        var sent = if (trimStart) block.start else block.end
        store.captions.refreshTrack(track.layer)
        pauseIfPlaying()
        dragLoop(down.id, down.position, horizontal = true) { p ->
            val delta = kotlin.math.round(frameAt(p.x) - initial).toInt()
            val target = if (trimStart) (block.start + delta).coerceIn(lower, block.end - 1)
                else (block.end + delta).coerceIn(block.start + 1, upper)
            if (target != sent) {
                openUndo(AppText.get(store.getApplication<Application>(), R.string.panel_legendas))
                val command = org.json.JSONObject().put("op", "trim").put("ids", org.json.JSONArray().put(block.id))
                    .put("start", if (trimStart) target else block.start).put("end", if (trimStart) block.end else target)
                if (store.captions.editBlocks(command)) sent = target
            }
        }
        return true
    }

    /** SLOW: o prazo do toque longo venceu com o dedo rastejando — segue como arrasto. */
    private enum class Phase { TAP, DRAG, PINCH, LONG_PRESS, SLOW, CANCEL }

    private suspend fun AwaitPointerEventScope.gesture(down: PointerInputChange, stoppedFling: Boolean) {
        // Omega 0.3.2 (área 03): os gestos da referência (P1-1..P1-7).
        if (omega) return omegaGesture(down, stoppedFling)
        val hit = hitAt(down.position)
        val tracker = VelocityTracker()
        tracker.addPointerInputChange(down)
        val slop = viewConfiguration.touchSlop
        var phase = Phase.CANCEL
        var slopAt = down.position
        // Toque longo só com o dedo QUIETO: o prazo corria com o dedo rastejando
        // abaixo do slop e o primeiro movimento depois dele levantava a camada.
        val stillness = Press.Stillness(metrics.holdJitter)
        stillness.down(down.position.x, down.position.y, down.uptimeMillis)
        var last = down.position
        val finished = withTimeoutOrNull(LONG_PRESS_MS) {
            while (true) {
                val ev = awaitPointerEvent()
                if (pressedCount(ev) >= 2) {
                    phase = Phase.PINCH
                    break
                }
                val ch = changeOf(ev, down.id)
                if (ch == null) {
                    phase = Phase.CANCEL
                    break
                }
                if (!ch.pressed) {
                    ch.consume()
                    phase = if ((ch.position - down.position).getDistance() <= slop) Phase.TAP else Phase.CANCEL
                    break
                }
                tracker.addPointerInputChange(ch)
                last = ch.position
                stillness.move(ch.position.x, ch.position.y, ch.uptimeMillis)
                if ((ch.position - down.position).getDistance() > slop) {
                    ch.consume()
                    slopAt = ch.position
                    phase = Phase.DRAG
                    break
                }
            }
        }
        if (finished == null) {
            phase = if (stillness.still(down.uptimeMillis + LONG_PRESS_MS)) Phase.LONG_PRESS else Phase.SLOW
        }
        when (phase) {
            Phase.TAP -> if (!stoppedFling) onTap(hit, down.position)
            Phase.DRAG -> drag(hit, down, slopAt, tracker)
            Phase.PINCH -> pinch()
            Phase.LONG_PRESS -> longPress(hit, down, last, tracker, stoppedFling)
            Phase.SLOW -> awaitSlop(hit, down, tracker)
            Phase.CANCEL -> {}
        }
    }

    /** Fecha tudo o que o gesto abriu (também no cancelamento pelo sistema). */
    private fun endInteraction() {
        stopAutoScroll()
        closeUndo()
        store.timelineKeyDragActive = false
        state.guideFrame = Snap.NONE
        state.reorderSource = -1
        state.reorderTarget = -1
        state.liftId = 0L
        state.liftKind = RowDrop.NONE
        state.dragKeyLayer = 0L
        state.dragKeyFrame = Snap.NONE
        gestureLimit = GestureLimit.NONE
        // Omega (área 03): o clipe desce, a régua sai do realce, a barra de info some.
        if (state.movingIds.isNotEmpty()) state.movingIds = LongArray(0)
        state.moveOrigStart = Snap.NONE
        state.moveOrigEnd = Snap.NONE
        state.moveNewStart = Snap.NONE
        state.moveNewEnd = Snap.NONE
        state.handleState = 0
        state.stretchId = 0L
        state.stretchStart = Snap.NONE
        state.stretchEnd = Snap.NONE
        if (store.timelineInfo != null) store.timelineInfo = null
        if (flingJob == null) releaseView()
    }

    fun dispose() {
        stopFlings()
        endInteraction()
    }

    /** Mais um quadro de desenho (fora da fase de desenho: escrever estado lido nela ali mesmo é frágil). */
    private var redrawPosted = false
    // --- Fade das fileiras novas (RowFade) ------------------------------------------
    private var fadeProject: String? = null
    private var fadeKnown: LongArray? = null
    /** Camada nascida → instante (System.nanoTime) em que apareceu. Vazio quase sempre. */
    private val bornAt = HashMap<Long, Long>()

    /** Nova leitura das camadas da composição aberta: as que nasceram começam o fade. */
    fun noteLayers(project: String?, ids: LongArray, nowNanos: Long) {
        val sorted = ids.copyOf().also { it.sort() }
        val previous = if (project == fadeProject) fadeKnown else null
        fadeProject = project
        fadeKnown = sorted
        // Omega (P1-9): o fade é da linha que SAI do foco, não da camada nova.
        if (omega) return
        for (id in RowFade.born(previous, sorted)) bornAt[id] = nowNanos
        if (bornAt.isNotEmpty()) requestRedraw()
    }

    /** A camada que está no foco (fileira compacta) agora; [NO_ID] fora dele. */
    private var focusedLayer = NO_ID
    private var wasCompact = false

    /**
     * Omega (P1-9): ao voltar do foco para a visão geral, a linha da camada que
     * estava em foco surge com o fade de 600 ms (exceto vídeo, como na referência).
     */
    fun noteCompact(compact: Boolean, primary: Long?, nowNanos: Long) {
        if (!omega) return
        if (compact) {
            // A seleção some antes de a timeline sair do foco: guarda a última que esteve nele.
            if (primary != null) focusedLayer = primary
        } else if (wasCompact) {
            val id = focusedLayer
            focusedLayer = NO_ID
            val row = if (id == NO_ID) null else rowById(id)
            if (row != null && row.type != com.aurea.aurea.ui.theme.LayerType.Video) {
                bornAt[id] = nowNanos
                requestRedraw()
            }
        }
        wasCompact = compact
    }

    /**
     * Opacidade da fileira [r] agora (1 = parada). A fileira só anima se TODOS os
     * trechos dela são novos: um corte (o pedaço novo divide a linha velha) não pisca.
     */
    fun rowAlpha(r: RowModel, nowNanos: Long): Float {
        if (bornAt.isEmpty()) return 1f
        var oldest = Long.MAX_VALUE
        for (s in r.segments) {
            val born = bornAt[s.id] ?: return 1f
            oldest = minOf(oldest, born)
        }
        return RowFade.alpha((nowNanos - oldest) / 1_000_000L)
    }

    /** Fim do quadro: tira quem já terminou e pede o próximo enquanto há fade. */
    fun settleFades(nowNanos: Long) {
        if (bornAt.isEmpty()) return
        bornAt.values.removeAll { (nowNanos - it) / 1_000_000L >= RowFade.DURATION_MS }
        if (bornAt.isNotEmpty()) requestRedraw()
    }

    fun requestRedraw() {
        if (redrawPosted) return
        redrawPosted = true
        scope.launch {
            redrawPosted = false
            state.redrawTick++
        }
    }

    // --- Toque ------------------------------------------------------------------
    /**
     * Toque na régua: só leva o cabeçote ao instante do dedo. NÃO cria marca —
     * a régua divide a faixa com o relógio e o topo do cabeçote, e cada toque
     * para buscar um ponto deixava uma marca "do nada". 1.2.6: com batidas
     * marcadas, quase todo toque caía a 8dp de uma marca, puxava o cursor e abria
     * o editor. Agora o editor só abre no toque em cima da marca em que o cursor
     * JÁ está ([MarkerNav.opens]); marca nova nasce pelo botão ou pelo menu.
     */
    private fun rulerTap(x: Float) {
        tick()
        if (MarkerNav.opens(store.markers.frames, x, store.playhead, metrics.omegaMarkerNear) { xOf(it) }) {
            store.openMarkerEditor(store.playhead)
            return
        }
        val marker = MarkerNav.target(store.markers.frames, x, state.width.toFloat(), store.playhead, metrics.omegaMarkerPull) { xOf(it) }
        store.seek(if (marker != Snap.NONE) marker else frameAt(x).toFrame())
    }

    private fun onTap(hit: Hit, p: Offset) {
        val r = hit.row
        if (r != null && !r.inner && r.track == null && p.x >= metrics.headerColumn && hit.kind == HitKind.BODY) {
            val track = store.captionTracks.firstOrNull { it.layer == r.id }
            val local = frameAt(p.x) - r.start + r.offset
            val block = track?.segments?.firstOrNull { local >= it.start && local < it.end }
            if (block != null) {
                store.select(r.id, openOptions = false)
                store.captions.refreshTrack(r.id)
                store.captions.selectedBlocks = setOf(block.id)
                // O painel de texto e a prévia mostram o bloco do cabeçote: ele vem para o bloco tocado.
                val from = block.start + r.start - r.offset
                if (store.playhead < from || store.playhead >= block.end + r.start - r.offset) store.seek(from)
                return
            }
        }
        when (hit.kind) {
            HitKind.RULER -> when {
                state.panelOpen -> closePanelFromRuler()
                // 18/12 (pedido do dono): com camada escolhida, a régua só desfaz a seleção.
                selectionToLeave() -> leaveSelectionFromRuler()
                else -> rulerTap(p.x)
            }
            HitKind.NONE -> {
                store.clearSelectedKeyframe()
                // Escolhendo várias camadas, errar o clipe não desfaz o lote
                // montado (sai-se pelo "Concluir" da barra).
                if (!store.layerSelectMode) onEmptyTap()
            }
            HitKind.HEADER_EYE -> if (r != null) {
                light()
                // Escolhendo várias camadas o olho vira o ✓: o toque soma/tira a camada.
                if (store.layerSelectMode && r.track == null) store.toggleLayerPick(r.id)
                else setRowVisible(r, !r.visible)
            }
            // A.01: ‹ = selectNeighbor(+1), › = selectNeighbor(−1).
            HitKind.ARROW_PREV -> {
                tick()
                store.selectNeighbor(1)
            }
            HitKind.ARROW_NEXT -> {
                tick()
                store.selectNeighbor(-1)
            }
            // Tampa branca "‹" da fileira compacta: o mesmo que tocar na barra
            // escolhida — sai da seção (ou da doca), como sempre foi.
            HitKind.CAP_BACK -> if (r != null) selectTap(r)
            HitKind.KEYFRAME -> if (r != null) {
                // No modo de escolher camadas o losango do resumo é parte do clipe.
                if (store.layerSelectMode && r.track == null && !store.keySelectMode) selectTap(r)
                else keyframeTap(r, hit.keyIndex)
            }
            HitKind.HEADER -> if (r != null) {
                val track = r.track
                if (track != null) {
                    // ▸/▾ da trilha de GRUPO: mostra/esconde as trilhas por eixo.
                    if (track.group) {
                        tick()
                        val key = LaneGroupKey(r.id, track)
                        val open = openGroups.value
                        openGroups.value = if (key in open) open - key else open + key
                    }
                } else if (!state.compact) {
                    tick()
                    // Cada fileira tem o seu ▸/▾: abre/fecha só as trilhas DELA (as
                    // outras camadas abertas continuam abertas). Fileira
                    // compartilhada: abre o trecho escolhido nela (senão o primeiro);
                    // tocar de novo fecha, seja qual for o trecho aberto.
                    val open = expandedLayers.value
                    expandedLayers.value = if (isExpanded(r)) open - r.segments.map { it.id }.toSet() else open + expandTarget(r).id
                } else if (state.compactByDock) {
                    // Fileira compacta da doca: o ícone do tipo ABRE as trilhas da
                    // camada (a timeline volta inteira enquanto estão abertas) em vez de sair.
                    tick()
                    expandedLayers.value = expandedLayers.value + expandTarget(r).id
                } else selectTap(r)
            }
            HitKind.BODY, HitKind.TRIM_START, HitKind.TRIM_END -> if (r != null) {
                // Escolhendo keyframes, o corpo da camada da seleção não abre
                // painel nem doca (fecharia as trilhas abertas no meio da escolha).
                if ((store.keySelectMode && store.keySelection?.layer == r.id) || adjustmentSummary(r)) return
                if (r.track != null) onTrackTap(r.id, r.track.property, r.track.effect, r.track.param)
                else selectTap(r)
            }
            // Só a Omega acerta o tempo atual (omegaTap).
            HitKind.CURRENT_TIME -> {}
        }
    }

    /** O trecho cujas trilhas a pílula abre: o escolhido na fileira, senão o primeiro. */
    private fun expandTarget(r: RowModel): RowModel {
        for (s in r.segments) if (isSelected(s.id)) return s
        return r.segments[0]
    }

    /**
     * Olho da pílula: numa fileira compartilhada vale para a LINHA toda (todos
     * os trechos), num passo de desfazer; numa fileira comum, a camada, como
     * sempre foi.
     */
    private fun setRowVisible(r: RowModel, visible: Boolean) {
        val segs = r.segments
        if (segs.size == 1) {
            store.setLayerVisible(segs[0].id, visible)
            return
        }
        openUndo("visibilidade")
        for (s in segs) if (s.visible != visible) store.setLayerVisible(s.id, visible)
        closeUndo()
    }

    /** Segurar a pílula trava/destrava: a linha toda numa fileira compartilhada. */
    private fun setRowLocked(r: RowModel, locked: Boolean) {
        val segs = r.segments
        if (segs.size == 1) {
            store.setLayerLocked(segs[0].id, locked)
            return
        }
        openUndo("travar")
        for (s in segs) if (s.locked != locked) store.setLayerLocked(s.id, locked)
        closeUndo()
    }

    private fun selectTap(r: RowModel) {
        tick()
        // UI v2 (medido no AM 5.0.273): na seleção múltipla, tocar no CLIPE sai do modo e escolhe só
        // ele; somar e tirar camadas é pelo cabeçalho.
        if (metrics.am && store.layerSelectMode) {
            pauseIfPlaying()
            store.changeLayerSelectMode(false)
            store.select(r.id)
            return
        }
        val timelineOnly = store.selection.isNotEmpty() && store.selection == store.timelineOnlySelection
        when (layerTap(store.layerSelectMode, state.compact, selectionSize(), isSelected(r.id), timelineOnly)) {
            // A.01: no compacto, tocar na barra sai do painel (a casca decide pelo toque no vazio).
            LayerTap.LEAVE_COMPACT -> onEmptyTap()
            LayerTap.TOGGLE -> if (store.layerSelectMode) store.toggleLayerPick(r.id) else store.select(r.id, additive = true)
            LayerTap.REPLACE -> {
                pauseIfPlaying()
                store.select(r.id)
            }
            // Tocar de novo na escolhida a solta (a doca fecha: sem seleção, volta a barra de adicionar).
            LayerTap.DESELECT -> store.clearSelection()
        }
    }

    /**
     * Losango: escolhe a camada, leva o cabeçote ao instante e avisa a casca
     * (curva). No modo "Selecionar" o toque SOMA/TIRA da seleção de keyframes
     * — numa trilha, aquele keyframe; no resumo, todos do instante — sem buscar
     * (a vista É o cabeçote: buscar faria a timeline pular sob o dedo) e sem
     * abrir a curva.
     */
    private fun keyframeTap(r: RowModel, index: Int) {
        if (index !in r.instants.indices) return
        val diamond = r.keysAt[index]
        val group = diamond.filter { canEditKey(r, it) }
        if (group.size < diamond.size && adjustmentSummary(r) && store.canSelectAdjustmentTimelineKeys(r.id)) {
            tick()
            pauseIfPlaying()
            store.tapAdjustmentTimelineKeys(r.id, diamond)
            return
        }
        if (group.isEmpty() && !store.keySelectMode && summaryKeys(r)) {
            // Losango só de efeitos com o painel fechado: escolhe os keyframes do instante
            // (a barra de keyframes abre), como na camada de ajuste.
            tick()
            pauseIfPlaying()
            store.tapAdjustmentTimelineKeys(r.id, diamond)
            return
        }
        if (group.isEmpty()) return
        tick()
        pauseIfPlaying()
        if (store.keySelectMode) {
            store.toggleTimelineKeys(r.id, group)
            return
        }
        if (!(selectionSize() == 1 && isSelected(r.id))) store.select(r.id)
        // Correção #5 (0.4.4): no resumo (e na trilha de grupo) o 1º losango do instante
        // podia ser de uma trilha SEM trecho (1 marca só): a curva abria e fechava na
        // hora ("precisa de 2 keyframes"). Prefere a marca que abre um trecho, como o iOS.
        val key = group.firstOrNull { k ->
            store.keyframeNavigation(r.id, com.aurea.aurea.engine.TrackKey(k.property, k.effectIndex, k.paramIndex), r.instants[index])?.hasSegment == true
        } ?: group.first()
        store.seek(r.instants[index])
        // Trilha de grupo: todos os eixos daquele instante ficam escolhidos.
        store.tapTimelineKey(r.id, key, if (r.track?.group == true) group else listOf(key))
        onKeyframeTap(r.id, key)
    }

    // --- Toque longo ---------------------------------------------------------------
    /**
     * O gesto ainda não decidiu nada (prazo vencido com o dedo rastejando, ou
     * pouso onde toque longo não faz nada): espera o slop e segue como arrasto
     * (scrub, rolagem ou edição, pelo eixo).
     */
    private suspend fun AwaitPointerEventScope.awaitSlop(hit: Hit, down: PointerInputChange, tracker: VelocityTracker) {
        val slop = viewConfiguration.touchSlop
        while (true) {
            val ev = awaitPointerEvent()
            if (pressedCount(ev) >= 2) return pinch()
            val ch = changeOf(ev, down.id) ?: return
            if (!ch.pressed) return
            tracker.addPointerInputChange(ch)
            if ((ch.position - down.position).getDistance() > slop) {
                ch.consume()
                return if (omega) omegaDrag(hit, down, ch.position, tracker) else drag(hit, down, ch.position, tracker)
            }
        }
    }

    // =========================================================================
    // Omega 0.3.2 (área 03): gestos da referência
    // =========================================================================
    /** Toque no olho há pouco: um toque logo depois não sai do foco (janela de 200 ms). */
    private var eyeToggledAt = 0L
    private var lastBodyTap = NO_ID
    private var lastBodyTapAt = 0L

    /** Abre (ou fecha) as trilhas da camada, com cada eixo na sua trilha. */
    private fun revealLanes(r: RowModel) {
        tick()
        pauseIfPlaying()
        if (isExpanded(r)) {
            expandedLayers.value = expandedLayers.value - r.segments.map { it.id }.toSet()
            return
        }
        if (!isSelected(r.id)) store.select(r.id)
        val target = expandTarget(r)
        openGroups.value = openGroups.value + store.keyframes[target.id].orEmpty().filter { it.timelineVisible }
            .mapNotNull { k -> trackGroup(TimelineTrack(k.property, k.effectIndex, k.paramIndex))?.let { LaneGroupKey(target.id, it) } }
        expandedLayers.value = expandedLayers.value + target.id
    }

    /** Toque na linha entre duas chaves da trilha: abre a curva desse trecho. */
    private fun laneCurveTap(r: RowModel, x: Float): Boolean {
        val at = frameAt(x)
        for (i in 0 until r.instants.size - 1) {
            if (at >= r.instants[i] && at < r.instants[i + 1]) {
                if (r.keysAt[i].none { canEditKey(r, it) } || r.keysAt[i + 1].none { canEditKey(r, it) }) return false
                keyframeTap(r, i)
                return true
            }
        }
        return false
    }

    /** "Seleção múltipla" da referência: o modo de escolher várias, ou 2+ escolhidas. */
    private fun multiActive() = omegaMultiSelection(store.layerSelectMode, selectionSize())

    /**
     * O mesmo laço do gesto de sempre, com o prazo do toque longo POR ALVO
     * ([OmegaHold]): no foco, alça e corpo em 25 % do toque longo do sistema e
     * losango em 90 %; na visão geral, cabeçalho, clipe e losango em 95 %; o
     * fundo da linha e a alça ≡ (reordenar) e o tempo atual, o toque longo inteiro.
     */
    private suspend fun AwaitPointerEventScope.omegaGesture(down: PointerInputChange, stoppedFling: Boolean) {
        val hit = hitAt(down.position)
        val compact = state.compact
        val tracker = VelocityTracker()
        tracker.addPointerInputChange(down)
        // 0.3.6 (keys, item 2): no losango o dedo pode rolar um pouco mais antes de
        // o toque virar scrub (o toque curto "não pegava" com um leve arrasto).
        val slop = if (hit.kind == HitKind.KEYFRAME) max(viewConfiguration.touchSlop, metrics.keyTapSlop) else viewConfiguration.touchSlop
        val holdMs = OmegaHold.millis(viewConfiguration.longPressTimeoutMillis, hit.kind, compact, UiV2.animV2)
        // Alça do foco tocada: 30 % até o prazo (25 % do toque longo) virar corte.
        if (compact && (hit.kind == HitKind.TRIM_START || hit.kind == HitKind.TRIM_END)) state.handleState = 1
        var phase = Phase.CANCEL
        var slopAt = down.position
        var slopMs = 0L
        val stillness = Press.Stillness(metrics.holdJitter)
        stillness.down(down.position.x, down.position.y, down.uptimeMillis)
        var last = down.position
        val finished = withTimeoutOrNull(holdMs) {
            while (true) {
                val ev = awaitPointerEvent()
                if (pressedCount(ev) >= 2) {
                    phase = Phase.PINCH
                    break
                }
                val ch = changeOf(ev, down.id)
                if (ch == null) {
                    phase = Phase.CANCEL
                    break
                }
                if (!ch.pressed) {
                    ch.consume()
                    phase = if ((ch.position - down.position).getDistance() <= slop) Phase.TAP else Phase.CANCEL
                    break
                }
                tracker.addPointerInputChange(ch)
                last = ch.position
                stillness.move(ch.position.x, ch.position.y, ch.uptimeMillis)
                if ((ch.position - down.position).getDistance() > slop) {
                    ch.consume()
                    slopAt = ch.position
                    slopMs = ch.uptimeMillis - down.uptimeMillis
                    phase = Phase.DRAG
                    break
                }
            }
        }
        if (finished == null) {
            val deadline = down.uptimeMillis + holdMs
            phase = if (stillness.quietFor(deadline, OmegaHold.quietMs(holdMs))) Phase.LONG_PRESS else Phase.SLOW
        }
        if (phase != Phase.LONG_PRESS && state.handleState == 1) state.handleState = 0
        when (phase) {
            // O toque que só para a inércia não escolhe nada — exceto no losango:
            // ali o alvo é claro (antes o toque "não pegava" logo depois de rolar).
            Phase.TAP -> if (!stoppedFling || hit.kind == HitKind.KEYFRAME) omegaTap(hit, down.position)
            Phase.DRAG -> if (slopMs >= ScrollBars.GRAB_MS && !Press.horizontal(slopAt.x - down.position.x, slopAt.y - down.position.y) &&
                onScrollBar(down.position)) scrollBarDrag(down.id, down.position)
            else omegaDrag(hit, down, slopAt, tracker)
            Phase.PINCH -> pinch()
            Phase.LONG_PRESS -> omegaHold(hit, down, last, tracker, stoppedFling)
            Phase.SLOW -> awaitSlop(hit, down, tracker)
            Phase.CANCEL -> {}
        }
    }

    /**
     * Toques curtos da Omega (P1-1, P1-2, P1-3). No foco, qualquer toque fora do
     * olho, de um losango e do tempo atual sai do foco (`onEmptyTap`).
     */
    private fun omegaTap(hit: Hit, p: Offset) {
        val r = hit.row
        val compact = state.compact
        // 0.5.3: linha de dentro de um grupo aberto — escolhe no lugar; dois toques entram no grupo.
        if (r != null && r.inner && !compact && hit.kind != HitKind.RULER && hit.kind != HitKind.CURRENT_TIME) {
            innerTap(r)
            return
        }
        // 0.5.3: o chevron do grupo (no lugar da miniatura da pílula) abre/fecha o conteúdo.
        if (r != null && !compact && r.track == null && r.type == com.aurea.aurea.ui.theme.LayerType.Group && groupChevronHit(p)) {
            tick()
            store.toggleInlineGroup(r.id)
            announce?.invoke(AppText.get(store.getApplication<Application>(),
                if (store.isInlineGroupOpen(r.id)) R.string.om_tl_group_contents_shown else R.string.om_tl_group_contents_hidden))
            requestRedraw()
            return
        }
        if (edgeFlagTap(hit, p)) return
        when (hit.kind) {
            // 18/12 (pedido do dono): o toque no tempo atual não liga mais marcador — cada
            // toque perto do cabeçote deixava um "do nada". Vale o mesmo da régua, sem
            // levar o cursor; o marcador fica no botão do transporte e no segurar do tempo.
            HitKind.RULER, HitKind.CURRENT_TIME -> {
                // 0.3.6: com a barra da camada ou um painel aberto por cima (foco), o
                // toque na régua é o de SAIR dela: fecha como o resto do foco e não
                // leva o cabeçote (antes o tempo pulava para onde a pessoa tocou).
                if (compact) {
                    if (System.currentTimeMillis() - eyeToggledAt < EYE_GRACE_MS) return
                    store.clearSelectedKeyframe()
                    onEmptyTap()
                    return
                }
                // 17/12 (pedido do dono, como no Alight): painel aberto com a timeline inteira
                // (curva de easing flutuante) — o toque na régua só fecha o painel; o tempo fica.
                if (state.panelOpen) {
                    closePanelFromRuler()
                    return
                }
                // 18/12 (pedido do dono, como no Alight): com camada escolhida (também no
                // "Todas" da timeline inteira), o toque na régua só desfaz a seleção.
                if (selectionToLeave()) {
                    leaveSelectionFromRuler()
                    return
                }
                // 0.3.3 recursos: a régua da 0.3.2 — leva o cabeçote ao instante do
                // dedo; em cima de uma marca (12 dp) vai até ela e abre o editor
                // (nome, quadro e cor).
                if (hit.kind == HitKind.RULER) rulerTap(p.x)
                return
            }
            HitKind.HEADER_EYE -> if (r != null) {
                light()
                // Com a seleção múltipla o olho some: o toque ali soma/tira a camada.
                if (!compact && r.track == null && multiActive() && selectionSize() > 0) store.toggleLayerPick(r.id)
                else {
                    setRowVisible(r, !r.visible)
                    eyeToggledAt = System.currentTimeMillis()
                }
                return
            }
            HitKind.KEYFRAME -> if (r != null) {
                // No modo de escolher camadas o losango do resumo é parte do clipe.
                if (store.layerSelectMode && r.track == null && !store.keySelectMode) store.toggleLayerPick(r.id)
                else keyframeTap(r, hit.keyIndex)
                return
            }
            else -> {}
        }
        if (r != null && hit.kind == HitKind.HEADER && headerSwitchTap(r, p)) return
        // Dois toques no clipe: revela as trilhas de todas as propriedades da camada.
        if (r != null && r.track == null && hit.kind == HitKind.BODY && !multiActive()) {
            val now = System.currentTimeMillis()
            if (r.id == lastBodyTap && now - lastBodyTapAt <= DOUBLE_TAP_MS) {
                lastBodyTap = NO_ID
                revealLanes(r)
                return
            }
            lastBodyTap = r.id
            lastBodyTapAt = now
        }
        if (r != null && hit.kind == HitKind.BODY && adjustmentSummary(r)) return
        if (compact) {
            // Referência: no foco o toque curto sai dele (exceto logo depois do olho).
            if (System.currentTimeMillis() - eyeToggledAt < EYE_GRACE_MS) return
            store.clearSelectedKeyframe()
            onEmptyTap()
            return
        }
        when (hit.kind) {
            HitKind.HEADER -> if (r != null) {
                val track = r.track
                if (track != null) {
                    // ▸/▾ da trilha de GRUPO: mostra/esconde as trilhas por eixo.
                    if (track.group) {
                        tick()
                        val key = LaneGroupKey(r.id, track)
                        val open = openGroups.value
                        openGroups.value = if (key in open) open - key else open + key
                    }
                } else if (multiActive()) {
                    // Com seleção múltipla: põe ou tira a camada.
                    tick()
                    store.toggleLayerPick(r.id)
                } else {
                    // Sem ela: escolhe a camada, que entra em foco.
                    tick()
                    pauseIfPlaying()
                    store.select(r.id)
                }
            }
            HitKind.BODY, HitKind.TRIM_START, HitKind.TRIM_END -> if (r != null) {
                if (store.keySelectMode && store.keySelection?.layer == r.id) return
                if (r.track == null) selectTap(r)
                else if (!laneCurveTap(r, p.x)) onTrackTap(r.id, r.track.property, r.track.effect, r.track.param)
            }
            HitKind.NONE -> {
                store.clearSelectedKeyframe()
                // Com a seleção múltipla, o vazio a limpa; sem ela, a casca decide.
                if (store.layerSelectMode) {
                    store.clearSelection()
                    store.changeLayerSelectMode(false)
                } else {
                    onEmptyTap()
                }
            }
            else -> {}
        }
    }

    /**
     * Símbolos de 3D e de desfoque de movimento no cabeçalho (19/12/2026, pedido do dono): tocar
     * liga ou desliga na própria camada, sem mudar a seleção; cada toque é um passo de desfazer.
     */
    private fun headerSwitchTap(r: RowModel, p: Offset): Boolean {
        if (!r.hasSwitches || (!state.compact && multiActive() && selectionSize() > 0)) return false
        val which = HeaderSwitch.at(metrics, p.x) ?: return false
        eyeToggledAt = System.currentTimeMillis()
        light()
        if (r.locked) {
            store.showToast(AppText.get(store.getApplication<Application>(), R.string.editor_camada_bloqueada_desbloqueie_editar))
            return true
        }
        when (which) {
            HeaderSwitch.THREE_D -> if (!r.intrinsic3D) store.setLayer3D(r.id, !r.threeD)
            HeaderSwitch.MOTION_BLUR -> store.setLayerMotionBlur(r.id, !r.motionBlur)
        }
        return true
    }

    /** Toque na folhinha da borda ([EdgeFlag]): o cabeçote vai até o clipe; a escolha das camadas não muda. */
    private fun edgeFlagTap(hit: Hit, p: Offset): Boolean {
        val r = hit.row ?: return false
        if (hit.kind != HitKind.NONE) return false
        val m = metrics
        val w = state.width.toFloat()
        val (s, side) = edgeFlagOf(r, m, w, view(), pxPerFrame(), w / 2f) ?: return false
        val right = w - m.edgeFlagRight
        val reach = EdgeFlag.maxWidth(m.headerColumn, right)
        if (if (side > 0) p.x < right - reach else p.x > m.headerColumn + reach) return false
        tick()
        pauseIfPlaying()
        store.seek(EdgeFlag.frame(s.start, s.end, side))
        requestRedraw()
        return true
    }

    /** 0.5.3: o toque caiu no chevron do grupo (a caixa da miniatura na pílula, com folga de 6 dp)? */
    private fun groupChevronHit(p: Offset): Boolean {
        val m = metrics
        val reach = 6f * m.density
        return p.x >= max(m.omegaThumbLeft - reach, m.eyeHitRight) && p.x <= m.omegaThumbLeft + m.omegaThumbWidth + reach && p.x < m.headerColumn
    }

    private var lastInnerTap: Pair<Long, Long>? = null
    private var lastInnerTapAt = 0L

    /** Linha de dentro: o 1º toque escolhe (o contorno de escolha); dois toques entram no grupo com ela escolhida. */
    private fun innerTap(r: RowModel) {
        tick()
        pauseIfPlaying()
        val key = r.group to r.id
        val now = System.currentTimeMillis()
        if (lastInnerTap == key && now - lastInnerTapAt <= DOUBLE_TAP_MS) {
            lastInnerTap = null
            val inner = r.id
            store.openPrecomp(r.group)
            store.select(inner)
            return
        }
        lastInnerTap = key
        lastInnerTapAt = now
        if (isRowSelected(r)) store.clearGroupInnerSelection() else store.selectGroupInner(r.group, r.id)
        requestRedraw()
    }

    /**
     * Régua: em cima de um marcador (8 dp) vai até ele; no resto, leva o cursor ao
     * quadro tocado (relatório #11 — antes só navegava entre marcadores). Depois,
     * o mesmo que tocar no vazio.
     */
    /** Toque na régua com um painel aberto: fecha o painel e é consumido (o cursor não anda). */
    private fun closePanelFromRuler() {
        if (System.currentTimeMillis() - eyeToggledAt < EYE_GRACE_MS) return
        tick()
        store.clearSelectedKeyframe()
        onClosePanel()
        requestRedraw()
    }

    /** Há camada escolhida para desfazer (escolhendo várias, o lote só sai pelo "Concluir"). */
    private fun selectionToLeave(): Boolean = store.selection.isNotEmpty() && !store.layerSelectMode

    /** Toque na régua ou no tempo com camada escolhida: desfaz a seleção; o cursor não anda. */
    private fun leaveSelectionFromRuler() {
        if (System.currentTimeMillis() - eyeToggledAt < EYE_GRACE_MS) return
        tick()
        store.clearSelectedKeyframe()
        onEmptyTap()
        requestRedraw()
    }

    private fun omegaRulerTap(x: Float) {
        val frames = store.markers.frames
        val marker = MarkerNav.target(frames, x, state.width.toFloat(), store.playhead, metrics.omegaMarkerPull) { xOf(it) }
        tick()
        pauseIfPlaying()
        store.seek(if (marker != Snap.NONE) marker else frameAt(x).coerceIn(0.0, (store.navigationEnd.coerceAtLeast(1) - 1).toDouble()).toFrame())
        if (store.layerSelectMode) return
        onEmptyTap()
    }

    /** Arrasto antes do prazo (P1-4): eixo a 45°, tempo com inércia; a pilha rola. */
    private suspend fun AwaitPointerEventScope.omegaDrag(hit: Hit, down: PointerInputChange, slopAt: Offset, tracker: VelocityTracker) {
        val d = slopAt - down.position
        val horizontal = Press.horizontal(d.x, d.y)
        val r = hit.row
        val workHandle = if (hit.kind == HitKind.RULER && !state.compact) workAreaHandleAt(down.position) else 0
        when {
            // Timeline do AE: as alças da área de trabalho na régua.
            workHandle != 0 -> workAreaDrag(down, workHandle)
            boxStarts(hit) -> boxSelect(down)
            // 0.5.3: alça da camada de dentro escolhida (grupo aberto na timeline).
            r != null && r.inner && horizontal && (hit.kind == HitKind.TRIM_START || hit.kind == HitKind.TRIM_END) ->
                innerTrimDrag(r, hit.kind == HitKind.TRIM_START, down)
            r != null && (state.compact || UiV2.ligada) && horizontal && !state.speedHandles &&
                (hit.kind == HitKind.TRIM_START || hit.kind == HitKind.TRIM_END) ->
                trimDrag(r, hit.kind == HitKind.TRIM_START, down)
            r != null && store.layerSelectMode && hit.kind == HitKind.HEADER && r.track == null && !state.compact && !horizontal ->
                sweepSelect(down.id, slopAt, r)
            // No foco da camada e nas trilhas, o losango anda sem toque longo. 17/12 (vídeo do
            // Alight no iPhone): com a UI v2, também na visão geral — o losango da camada
            // escolhida já sai andando (antes o arrasto sem segurar rolava a timeline).
            r != null && hit.kind == HitKind.KEYFRAME && (state.compact || UiV2.ligada || r.track != null || store.keySelectMode || adjustmentSummary(r)) &&
                Press.timeEdit(d.x, d.y) -> keyframeDrag(r, hit.keyIndex, down)
            horizontal -> scrub(down.id, slopAt, tracker)
            !state.compact -> scroll(down.id, slopAt, tracker)
            else -> consumeUntilUp()
        }
    }

    // --- Timeline do AE: alças da área de trabalho na régua -------------------------
    /** Rascunho do arrasto de uma alça: o pintor desenha este enquanto o dedo anda. */
    var workAreaDraft: Pair<Int, Int>? = null
        private set

    /** Alça sob o dedo (alvo de 22 dp): −1 início, 1 fim, 0 nenhuma. */
    private fun workAreaHandleAt(p: Offset): Int {
        val area = store.workArea ?: return 0
        if (p.y >= metrics.rowsTop) return 0
        val reach = 22f * metrics.density
        val d0 = abs(p.x - TimeAxis.xOf(area.first.toDouble(), view(), pxPerFrame(), centerX()))
        val d1 = abs(p.x - TimeAxis.xOf(area.second.toDouble(), view(), pxPerFrame(), centerX()))
        if (minOf(d0, d1) > reach) return 0
        return if (d0 <= d1) -1 else 1
    }

    /** Arrasta o início (−1) ou o fim (1) da área; solta = um passo de desfazer no motor. */
    private suspend fun AwaitPointerEventScope.workAreaDrag(down: PointerInputChange, handle: Int) {
        val area = store.workArea ?: return
        var draft = area
        if (store.playing) store.pause()
        tick()
        val released = dragLoop(down.id, down.position, horizontal = true) { p ->
            val f = frameAt(p.x).toFrame().coerceIn(0, maxOf(1, store.project.durationFrames))
            draft = if (handle < 0) f.coerceAtMost(area.second - 1) to area.second
                    else area.first to f.coerceAtLeast(area.first + 1)
            workAreaDraft = draft
            requestRedraw()
        }
        workAreaDraft = null
        if (released && draft != area) store.setWorkArea(draft.first, draft.second)
        requestRedraw()
    }

    /** O toque longo da Omega começa uma linha a reordenar? (fundo da linha ou alça ≡, na visão geral). */
    private fun omegaReorders(hit: Hit, p: Offset): Boolean {
        val lane = hit.lane ?: return false
        if (state.compact || lane.track != null || multiActive() || store.keySelectMode || hit.kind == HitKind.KEYFRAME) return false
        return hit.kind == HitKind.NONE || p.x >= state.width - metrics.omegaGripZone
    }

    /** Toque longo aceito (prazo por alvo): o que a referência faz em cada lugar. */
    private suspend fun AwaitPointerEventScope.omegaHold(
        hit: Hit,
        down: PointerInputChange,
        holdAt: Offset,
        tracker: VelocityTracker,
        stoppedFling: Boolean,
    ) {
        val compact = state.compact
        if (hit.kind == HitKind.CURRENT_TIME) {
            // P1-3: o menu ancorado na aba do tempo (editar ou excluir o marcador do quadro).
            heavy()
            pauseIfPlaying()
            onTimeMenu()
            return consumeUntilUp()
        }
        val lane = hit.lane
        if (lane != null && omegaReorders(hit, down.position)) return reorderDrag(lane, hit.rowIndex, down, grabbed = null)
        if (store.keySelectMode && hit.kind != HitKind.KEYFRAME) return awaitSlop(hit, down, tracker)
        val r = hit.row ?: return awaitSlop(hit, down, tracker)
        // 0.5.3: linha de dentro de um grupo aberto — aparar pelas alças, mover pelo corpo.
        if (r.inner && !compact) {
            when (hit.kind) {
                HitKind.TRIM_START, HitKind.TRIM_END -> { light(); innerTrimDrag(r, hit.kind == HitKind.TRIM_START, down) }
                HitKind.BODY -> { heavy(); innerMoveDrag(r, down) }
                else -> awaitSlop(hit, down, tracker)
            }
            return
        }
        when {
            compact && r.track == null && (hit.kind == HitKind.TRIM_START || hit.kind == HitKind.TRIM_END) -> {
                light()
                if (state.speedHandles) speedDrag(r, hit.kind == HitKind.TRIM_START, down)
                else trimDrag(r, hit.kind == HitKind.TRIM_START, down)
            }
            hit.kind == HitKind.KEYFRAME -> {
                light()
                keyframeDrag(r, hit.keyIndex, down)
            }
            compact && r.track == null && hit.kind == HitKind.BODY -> {
                heavy()
                omegaLiftAndMove(r, down, holdAt)
            }
            !compact && r.track == null && hit.kind == HitKind.HEADER -> omegaHoldHeader(r, down)
            !compact && r.track == null && hit.kind == HitKind.BODY -> {
                if (stoppedFling) return awaitSlop(hit, down, tracker)
                // Levantar (P1-5): com a seleção múltipla, levanta todas as escolhidas.
                heavy()
                omegaLiftAndMove(r, down, holdAt)
            }
            else -> awaitSlop(hit, down, tracker)
        }
    }

    /**
     * O clipe sobe na hora (pulso e sombra); o arrasto, só no tempo, leva ele —
     * com a seleção múltipla, todas as escolhidas. Soltar sem mover não faz nada
     * e um segundo dedo vira pinça (nada é escolhido antes de o dedo andar).
     */
    private suspend fun AwaitPointerEventScope.omegaLiftAndMove(r: RowModel, down: PointerInputChange, holdAt: Offset) {
        state.movingIds = if (isSelected(r.id) && multi()) selectedIds.value.copyOf() else longArrayOf(r.id)
        state.liftStartNanos = System.nanoTime()
        requestRedraw()
        while (true) {
            val ev = awaitPointerEvent()
            if (pressedCount(ev) >= 2) {
                state.movingIds = LongArray(0)
                return pinch()
            }
            val ch = changeOf(ev, down.id)
            if (ch == null || !ch.pressed) {
                ch?.consume()
                state.movingIds = LongArray(0)
                return
            }
            consumeAll(ev)
            if ((ch.position - holdAt).getDistance() < metrics.axisSlop) continue
            pauseIfPlaying()
            if (!isSelected(r.id)) store.select(r.id, additive = multiActive(), openOptions = false)
            return moveDrag(rowById(r.id) ?: r, down)
        }
    }

    /**
     * Segurar o cabeçalho (P1-1; a decisão A.01 cede à referência): põe a camada
     * na seleção múltipla (ou tira), com háptico, e sem soltar o dedo a varredura
     * vertical pelos cabeçalhos soma cada camada por onde passa. Travar continua
     * no menu da camada.
     */
    private suspend fun AwaitPointerEventScope.omegaHoldHeader(r: RowModel, down: PointerInputChange) {
        heavy()
        pauseIfPlaying()
        if (!store.layerSelectMode) {
            if (!(selectionSize() == 1 && isSelected(r.id))) store.select(r.id, openOptions = false)
            store.changeLayerSelectMode(true)
        } else {
            store.toggleLayerPick(r.id)
        }
        sweepSelect(down.id, down.position, r, firstDone = true)
    }

    /**
     * Toque longo aceito com o dedo quieto em [holdAt]. O eixo se decide UMA
     * vez, pelo movimento a partir DALI (o que o dedo andou antes do prazo não
     * conta), e só um eixo CLARO edita (tempo 2:1 move, pilha 2:1 reordena);
     * uma diagonal só rola, que não custa nada.
     */
    private suspend fun AwaitPointerEventScope.longPress(
        hit: Hit,
        down: PointerInputChange,
        holdAt: Offset,
        tracker: VelocityTracker,
        stoppedFling: Boolean,
    ) {
        val r = hit.row
        val kind = hit.kind
        if (store.keySelectMode && kind != HitKind.KEYFRAME) return awaitSlop(hit, down, tracker)
        if ((r?.track != null && kind != HitKind.KEYFRAME) || r == null || kind == HitKind.NONE || kind == HitKind.RULER || kind == HitKind.HEADER_EYE) {
            // Sem ação de toque longo aqui: o gesto segue como arrasto (scrub/rolagem).
            return awaitSlop(hit, down, tracker)
        }
        heavy()
        while (true) {
            val ev = awaitPointerEvent()
            // Um segundo dedo desiste do toque longo: pinça, como antes do prazo.
            if (pressedCount(ev) >= 2) return pinch()
            val ch = changeOf(ev, down.id)
            if (ch == null || !ch.pressed) {
                ch?.consume()
                longPressStill(hit, r, stoppedFling)
                return
            }
            consumeAll(ev)
            val d = ch.position - holdAt
            if (d.getDistance() < metrics.axisSlop) continue
            val time = Press.timeEdit(d.x, d.y)
            when (kind) {
                HitKind.KEYFRAME -> if (time) keyframeDrag(r, hit.keyIndex, down)
                    else if (state.compact) compactStep(down.id, ch.position)
                    else scroll(down.id, ch.position, tracker)
                HitKind.HEADER -> if (!time && !state.compact) reorderDrag(hit.lane ?: r, hit.rowIndex, down, grabbed = null) else consumeUntilUp()
                // Segurar de propósito levanta o TRECHO: claramente na pilha ele sobe
                // ou desce SOZINHO (como na referência — a linha não vai junto;
                // a linha inteira anda pela pílula), claramente no tempo move o
                // trecho; o resto rola.
                else -> when {
                    time || state.compact -> longPressMove(r, down)
                    Press.stackEdit(d.x, d.y) -> liftDrag(r, hit.rowIndex, down)
                    else -> scroll(down.id, ch.position, tracker)
                }
            }
            return
        }
    }

    private fun longPressStill(hit: Hit, r: RowModel, stoppedFling: Boolean) {
        when (hit.kind) {
            // A.01: segurar o quadradinho trava/destrava.
            HitKind.HEADER -> {
                tick()
                setRowLocked(r, !r.locked)
            }
            HitKind.KEYFRAME -> keyframeTap(r, hit.keyIndex)
            else -> {
                // O dedo que só pousou para parar a inércia não escolhe (como no toque).
                if (stoppedFling) return
                tick()
                when {
                    // Escolhendo várias camadas, segurar parado vale o mesmo que tocar.
                    store.layerSelectMode -> store.toggleLayerPick(r.id)
                    else -> {
                        if (!isSelected(r.id)) store.select(r.id, additive = selectionSize() > 0)
                        store.changeLayerSelectMode(true)
                    }
                }
            }
        }
    }

    /**
     * Toque longo + arrasto no tempo. Bug 10.4: movia um clipe NÃO escolhido sem
     * escolhê-lo (sem contorno durante o arrasto). Agora ele é escolhido antes
     * (somado ao lote, se há lote) e o arrasto move o que está escolhido.
     */
    private suspend fun AwaitPointerEventScope.longPressMove(r: RowModel, down: PointerInputChange) {
        if (!isSelected(r.id)) {
            store.select(r.id, additive = multi(), openOptions = false)
        }
        moveDrag(rowById(r.id) ?: r, down)
    }

    // --- Arrasto ---------------------------------------------------------------------
    private suspend fun AwaitPointerEventScope.drag(hit: Hit, down: PointerInputChange, slopAt: Offset, tracker: VelocityTracker) {
        val d = slopAt - down.position
        // Lista inteira: a rolagem vertical ganha já em ~31° (Press.scrollWins);
        // fileira compacta: o empate de 45° (o vertical ali troca de camada).
        val horizontal = if (state.compact) Press.horizontal(d.x, d.y) else !Press.scrollWins(d.x, d.y)
        // Editar (losango, alça, mover) exige eixo claro, 2:1; scrub e rolagem ficam nos 45°.
        val edit = Press.timeEdit(d.x, d.y)
        val r = hit.row
        when {
            boxStarts(hit) -> boxSelect(down)
            // Escolhendo várias camadas: arrastar na vertical pela coluna das
            // pílulas soma cada camada por onde o dedo passa (sem rolar).
            r != null && store.layerSelectMode && hit.kind == HitKind.HEADER && r.track == null && !state.compact && !horizontal ->
                sweepSelect(down.id, slopAt, r)
            r != null && edit && hit.kind == HitKind.KEYFRAME -> keyframeDrag(r, hit.keyIndex, down)
            r != null && edit && hit.kind == HitKind.TRIM_START -> trimDrag(r, true, down)
            r != null && edit && hit.kind == HitKind.TRIM_END -> trimDrag(r, false, down)
            // Mouse no Aurea PC ([TimelinePlatform.mouseDragMovesClips]): arrastar o corpo
            // do clipe já move (sem segurar antes), como nos editores de computador.
            r != null && edit && r.track == null && hit.kind == HitKind.BODY && TimelinePlatform.mouseDragMovesClips &&
                down.type == androidx.compose.ui.input.pointer.PointerType.Mouse -> {
                pauseIfPlaying()
                if (!isSelected(r.id)) store.select(r.id, additive = multiActive(), openOptions = false)
                moveDrag(rowById(r.id) ?: r, down)
            }
            horizontal -> scrub(down.id, slopAt, tracker)
            !state.compact -> scroll(down.id, slopAt, tracker)
            else -> compactStep(down.id, slopAt)
        }
    }

    /**
     * Varredura do modo "Selecionar várias camadas": cada camada sob o dedo (na
     * coluna das pílulas) entra na seleção uma vez, com um toque háptico curto.
     */
    private suspend fun AwaitPointerEventScope.sweepSelect(id: PointerId, start: Offset, first: RowModel, firstDone: Boolean = false) {
        val seen = HashSet<Long>()
        fun visit(r: RowModel?) {
            if (r == null || r.track != null || !seen.add(r.id)) return
            if (!isSelected(r.id)) {
                store.toggleLayerPick(r.id)
                tick()
            }
        }
        // Omega (P1-1): a 1ª camada já entrou (ou saiu) no toque longo; a varredura segue dali.
        if (firstDone) seen.add(first.id) else visit(first)
        visit(hitAt(start).row)
        while (true) {
            val ev = awaitPointerEvent()
            if (pressedCount(ev) >= 2) return pinch()
            val ch = changeOf(ev, id) ?: return
            if (!ch.pressed) {
                ch.consume()
                return
            }
            ch.consume()
            visit(hitAt(Offset(start.x, ch.position.y)).row)
        }
    }

    /**
     * Fileira compacta: não há lista para rolar, então o arrasto vertical passa
     * pelas camadas como uma roda (o mesmo que as setas ‹ ›) — a timeline não
     * fica "presa" numa camada. Dedo para cima = a camada de baixo.
     */
    private suspend fun AwaitPointerEventScope.compactStep(id: PointerId, start: Offset) {
        var anchor = start.y
        while (true) {
            val ev = awaitPointerEvent()
            if (pressedCount(ev) >= 2) return pinch()
            val ch = changeOf(ev, id)
            if (ch == null || !ch.pressed) return
            ch.consume()
            val steps = Press.compactSteps(anchor - ch.position.y, metrics.row)
            if (steps == 0) continue
            anchor -= steps * metrics.row
            val before = store.primary
            store.selectNeighbor(if (steps > 0) 1 else -1)
            if (store.primary != before) tick()
        }
    }

    /** Scrub: o tempo anda sob o cabeçote fixo; arrastar para a DIREITA traz o passado. */
    private suspend fun AwaitPointerEventScope.scrub(id: PointerId, start: Offset, tracker: VelocityTracker) {
        val ppf = pxPerFrame()
        // UI v2: a vista pega no meio da volta do elástico continua de onde está.
        val elastic = metrics.am && !TimelinePlatform.anchorAtStart
        springX?.cancel()
        val view0 = if (elastic) restView() + Elastic.unrubber(state.overX, state.width.toFloat()) / ppf else view()
        holdView(view0)
        while (true) {
            val ev = awaitPointerEvent()
            if (pressedCount(ev) >= 2) { if (state.overX != 0f) bounceX(0f); return pinch() }
            val ch = changeOf(ev, id)
            // Soltou: o tempo fica onde o dedo parou (sem inércia — o dono
            // pediu; o quadro escolhido é o que estava sob o cabeçote).
            // 1.1.6: a inércia da Omega (P1-4) saiu de novo: "solto e ele se
            // mexe sozinho"; o cabeçote fica no quadro em que o dedo soltou.
            // UI v2 (teste): a inércia volta só na v2, com o decaimento medido no AM (T1).
            if (ch == null || !ch.pressed) {
                // 19/12/2026 (estudo novo do AM 5.0.273, pedido do dono: idêntico): a inércia vale
                // com a v2 ligada, também com a "Animação clássica".
                if (ch != null && UiV2.ligada) {
                    // O soltar entra no rastreador: um dedo que parou antes de soltar não desliza.
                    tracker.addPointerInputChange(ch)
                    val vx = tracker.calculateVelocity().x
                    if (state.overX != 0f) bounceX(-vx * Elastic.RESISTANCE) else startScrubFling(vx, ppf)
                } else if (state.overX != 0f) bounceX(0f)
                return
            }
            if (omega || UiV2.animV2) tracker.addPointerInputChange(ch)
            ch.consume()
            val raw = view0 - (ch.position.x - start.x) / ppf
            holdView(raw)
            if (elastic) state.overX = Elastic.rubber(((raw - limitView(raw)) * ppf).toFloat(), state.width.toFloat())
        }
    }

    /**
     * Omega (P1-4): inércia do scrub com o mesmo decaimento da rolagem. O scrub
     * do motor fica aberto até a inércia parar e fecha num passo; um dedo que
     * pousa para a inércia (e esse toque só para, não escolhe).
     */
    private fun startScrubFling(vx: Float, ppf: Float) {
        if (abs(vx) < metrics.flingMin || !(ppf > 0f)) return
        // UI v2: decaimento exponencial com τ ≈ 156 ms (fling do AM, T1): 1 / (4,2 × 1,53).
        // Para a 12 dp/s (o iOS para a 12 pt/s): sem isso o scrub ficava aberto ~0,7 s depois de a vista parar.
        val decay = if (UiV2.animV2) exponentialDecay<Float>(frictionMultiplier = UiV2Gestures.FLING_FRICTION,
                absVelocityThreshold = UiV2Gestures.FLING_STOP_DP * metrics.density)
            else splineBasedDecay<Float>(Density(metrics.density))
        val start = view()
        val job = scope.launch {
            AnimationState(0f, -vx).animateDecay(decay) {
                val before = view()
                val raw = start + value / ppf
                holdView(raw)
                // UI v2: bateu na ponta com velocidade → passa um pouco e volta.
                if (metrics.am && raw != limitView(raw)) {
                    cancelAnimation()
                    bounceX(velocity)
                    return@animateDecay
                }
                // Bateu no começo da composição (ou no fim da navegação): para.
                if (view() == before && abs(velocity) > 0f && abs(value) > 0f) cancelAnimation()
            }
        }
        flingJob = job
        job.invokeOnCompletion {
            if (flingJob === job) {
                flingJob = null
                releaseView()
            }
        }
    }

    private suspend fun AwaitPointerEventScope.scroll(id: PointerId, start: Offset, tracker: VelocityTracker) {
        springY?.cancel()
        val size = state.height.toFloat()
        val s0 = clampedScroll(rowCount(rows.value)) - state.overY + Elastic.unrubber(state.overY, size)
        while (true) {
            val ev = awaitPointerEvent()
            if (pressedCount(ev) >= 2) { if (state.overY != 0f) bounceY(0f); return pinch() }
            val ch = changeOf(ev, id)
            if (ch == null || !ch.pressed) {
                val vy = if (ch != null) tracker.calculateVelocity().y else 0f
                if (state.overY != 0f) bounceY(-vy * Elastic.RESISTANCE)
                else if (ch != null) startScrollFling(vy)
                return
            }
            tracker.addPointerInputChange(ch)
            ch.consume()
            scrollTo(s0 - (ch.position.y - start.y), size)
        }
    }

    /** Rola a lista até [raw]; na UI v2 o que passa da ponta vira elástico. */
    private fun scrollTo(raw: Float, size: Float) {
        val rest = clampScroll(raw)
        state.scrollY = rest
        if (metrics.am) state.overY = Elastic.rubber(raw - rest, size)
    }

    // --- UI v2: barra de rolagem da direita ---------------------------------------------
    /** Faixa vertical da barra desenhada neste quadro (o pintor escreve; NaN = escondida). */
    var barTop = Float.NaN
    var barBottom = Float.NaN
    /** px de lista por px de barra. */
    var barRatio = 0f

    private var barWake: Job? = null

    /** As barras ficam paradas [afterMs] antes de sumir: um único redesenho marcado, não um por quadro. */
    fun wakeBars(afterMs: Long) {
        if (barWake?.isActive == true) return
        barWake = scope.launch { kotlinx.coroutines.delay(afterMs); requestRedraw() }
    }

    private fun onScrollBar(p: Offset): Boolean = metrics.am && !state.compact && !barTop.isNaN() && barRatio > 0f &&
        p.x >= state.width - metrics.barReach && p.y in (barTop - metrics.barReach)..(barBottom + metrics.barReach)

    /** Segurar a barra e arrastar leva a lista inteira por ela (a barra engrossa). */
    private suspend fun AwaitPointerEventScope.scrollBarDrag(id: PointerId, start: Offset) {
        springY?.cancel()
        tick()
        val size = state.height.toFloat()
        val s0 = clampedScroll(rowCount(rows.value)) - state.overY
        val ratio = barRatio
        state.barHeld = true
        try {
            while (true) {
                val ev = awaitPointerEvent()
                val ch = changeOf(ev, id)
                if (ch == null || !ch.pressed || pressedCount(ev) >= 2) {
                    consumeAll(ev)
                    if (state.overY != 0f) bounceY(0f)
                    return consumeUntilUp()
                }
                consumeAll(ev)
                scrollTo(s0 + (ch.position.y - start.y) * ratio, size)
            }
        } finally {
            state.barHeld = false
        }
    }

    /** A pinça amplia em volta do cabeçote sem fazer scrub ou pausar. */
    private suspend fun AwaitPointerEventScope.pinch() {
        tick()
        // UI v2: o quadro sob os dedos no começo da pinça (par do iOS): mover os dois dedos leva a vista junto.
        var focusFrame = Double.NaN
        while (true) {
            val ev = awaitPointerEvent()
            if (pressedCount(ev) < 2) break
            val factor = ev.calculateZoom()
            if (TimelinePlatform.anchorAtStart) aeZoom(factor)
            else if (UiV2.ligada) {
                // UI v2: o instante sob os dedos fica sob os dedos (âncora no foco da pinça,
                // lida no código do AM 5.0.273); com o cabeçote fixo no meio, a vista anda
                // pelo scrub. Em 18/12 (item 9) isso tinha saído da v2 de fábrica; em 19/12 o
                // dono pediu a linha do tempo idêntica à do AM e a âncora voltou.
                val focus = ev.calculateCentroid(useCurrent = true)
                if (focus == Offset.Unspecified) state.pps = Zoom.clamp(state.pps * factor)
                else {
                    val focusX = focus.x
                    if (focusFrame.isNaN()) focusFrame = frameAt(focusX)
                    state.pps = Zoom.clamp(state.pps * factor)
                    holdView(UiV2Gestures.anchoredView(focusFrame, focusX, centerX(), pxPerFrame()))
                }
            }
            else state.pps = Zoom.clamp(state.pps * factor)
            consumeAll(ev)
        }
        // O dedo que sobrou não vira scrub até todos levantarem.
        consumeUntilUp()
    }

    // --- Mover clipe -------------------------------------------------------------------
    private suspend fun AwaitPointerEventScope.moveDrag(r: RowModel, down: PointerInputChange) {
        val ids: LongArray = if (isSelected(r.id)) selectedIds.value.copyOf() else longArrayOf(r.id)
        val group = ArrayList<Long>(ids.size)
        var minStart = Int.MAX_VALUE
        var locked = false
        for (id in ids) {
            val row = rowById(id) ?: continue
            group.add(id)
            minStart = minOf(minStart, row.start)
            locked = locked || row.locked
        }
        if (locked) {
            light()
            store.showToast(AppText.get(store.getApplication<Application>(), if (group.size > 1) R.string.edt_selection_locked_move else R.string.editor_camada_bloqueada_desbloqueie_editar))
            return consumeUntilUp()
        }
        if (group.isEmpty()) return consumeUntilUp()
        pauseIfPlaying()
        // LINHA MAGNÉTICA: arrastar na horizontal REORDENA a fita em vez de
        // soltar o trecho no tempo. Os vizinhos abrem espaço e a linha volta a
        // ficar encostada — é o gesto do Premiere e do CapCut. Com a linha
        // desligada vale o movimento livre de sempre.
        if (r.magnetic && group.size == 1) {
            reorderDrag(r, down)
            return
        }
        val length = r.end - r.start
        // O lote para inteiro no zero: nenhuma distância entre as camadas encolhe.
        val floorStart = r.start - minStart
        // O clipe fica SOB o dedo no ponto em que foi pego.
        val grab = r.start - frameAt(down.position.x)
        val targets = snapTargets(ids, own = null, ownEdges = false, ownKeys = false)
        val out = IntArray(2)
        // Fase 8D: posições ABSOLUTAS a partir do começo do gesto. O delta era
        // medido contra a linha relida do motor, que pode ainda não ter o passo
        // anterior (o comando é aplicado no quadro do motor): passo repetido ou
        // perdido. Absoluto é idempotente e o gesto não precisa reler nada.
        val groupIds = group.toLongArray()
        val baseStarts = IntArray(groupIds.size) { rowById(groupIds[it])?.start ?: 0 }
        val baseEnds = IntArray(groupIds.size) { rowById(groupIds[it])?.end ?: 0 }
        // Fim do lote preso ao teto do gesto: a auto-rolagem não estica a composição sem fim.
        val maxDelta = GestureLimit.maxShift(baseEnds.maxOrNull() ?: r.end, captureGestureLimit())
        val starts = IntArray(groupIds.size)
        val ends = IntArray(groupIds.size)
        var sent = 0
        // Omega (P1-5): o clipe sobe (pulso + sombra), a régua realça os tiques
        // do início e do fim e a barra de info mostra o início e o deslocamento.
        if (omega) {
            // O pulso começou no toque longo (omegaLiftAndMove); só recomeça se não houve.
            if (state.movingIds.isEmpty()) state.liftStartNanos = System.nanoTime()
            state.movingIds = groupIds.copyOf()
            state.handleState = 3
            state.moveOrigStart = r.start
            state.moveOrigEnd = r.end
            state.moveNewStart = r.start
            state.moveNewEnd = r.end
            omegaMoveInfo(minStart, 0)
            requestRedraw()
        }
        dragLoop(down.id, down.position, horizontal = true) { p ->
            val desired = (frameAt(p.x) + grab).toFrame()
            if (store.snapping) Snap.span(targets, desired, length, Snap.NONE, (metrics.snapClip / pxPerFrame()).toDouble(), out)
            else { out[0] = desired; out[1] = Snap.NONE }
            val target = out[0].coerceIn(floorStart, r.start + maxDelta)
            val delta = target - r.start
            if (delta != sent) {
                openUndo("mover")
                for (i in groupIds.indices) {
                    starts[i] = baseStarts[i] + delta
                    ends[i] = baseEnds[i] + delta
                }
                store.setLayerRanges(groupIds, starts, ends)
                sent = delta
                if (omega) {
                    state.moveNewStart = r.start + delta
                    state.moveNewEnd = r.end + delta
                    omegaMoveInfo(minStart + delta, delta)
                }
            }
            setGuide(if (target == out[0]) out[1] else Snap.NONE)
        }
    }

    // --- 0.5.3: grupo aberto na timeline (mover/aparar as camadas de dentro) -----------
    private fun innerRefused(r: RowModel): Boolean {
        val msg = when {
            !r.inlineEditable -> R.string.om_tl_group_inline_locked_time
            r.locked -> R.string.editor_camada_bloqueada_desbloqueie_editar
            else -> return false
        }
        light()
        store.showToast(AppText.get(store.getApplication<Application>(), msg))
        return true
    }

    /** O começo da composição de dentro no tempo de fora (a camada de dentro não passa dele). */
    private fun innerFloor(r: RowModel): Int {
        val g = rowById(r.group) ?: return 0
        return max(0, g.start - g.offset)
    }

    private suspend fun AwaitPointerEventScope.innerMoveDrag(r: RowModel, down: PointerInputChange) {
        if (innerRefused(r)) return consumeUntilUp()
        pauseIfPlaying()
        if (!isRowSelected(r)) store.selectGroupInner(r.group, r.id)
        val group = r.group
        val grab = r.start - frameAt(down.position.x)
        val floor = innerFloor(r)
        var sent = 0
        omegaMoveInfo(r.start, 0)
        dragLoop(down.id, down.position, horizontal = true) { p ->
            val target = GestureLimit.clampFrame(max(floor, (frameAt(p.x) + grab).toFrame()), captureGestureLimit())
            val delta = target - r.start
            if (delta != sent) {
                openUndo("mover")
                if (store.setGroupLayerRanges(group, longArrayOf(r.id), intArrayOf(r.start + delta), intArrayOf(r.end + delta))) sent = delta
                omegaMoveInfo(r.start + sent, sent)
            }
        }
    }

    private suspend fun AwaitPointerEventScope.innerTrimDrag(r: RowModel, start: Boolean, down: PointerInputChange) {
        if (innerRefused(r)) return consumeUntilUp()
        pauseIfPlaying()
        val group = r.group
        val id = r.id
        val grab = (if (start) r.start else r.end) - frameAt(down.position.x)
        val floor = innerFloor(r)
        val originalDuration = r.end - r.start
        state.handleState = 2
        omegaTrimInfo(r, originalDuration)
        dragLoop(down.id, down.position, horizontal = true) { p ->
            val target = GestureLimit.clampFrame(max(floor, (frameAt(p.x) + grab).toFrame()), captureGestureLimit())
            val cur = innerRowById(group, id) ?: return@dragLoop
            if (start && target != cur.start) {
                openUndo("aparar")
                store.trimGroupClip(group, id, 0, target)
            } else if (!start && target != cur.end) {
                openUndo("aparar")
                store.trimGroupClip(group, id, 1, target)
            }
            innerRowById(group, id)?.let { omegaTrimInfo(it, originalDuration) }
        }
    }

    // --- Omega: barra de info (P1-5 / P1-7) --------------------------------------------
    private fun text(id: Int): String = AppText.get(store.getApplication<Application>(), id)
    private fun tc(frame: Int): String = Timecode.format(frame, fps)
    private fun signed(delta: Int): String = (if (delta < 0) "−" else "+") + Timecode.format(abs(delta), fps)

    /** Mover: `[Início] mm:ss:ff  [Deslocamento] +mm:ss:ff` (o menor início do lote). */
    private fun omegaMoveInfo(start: Int, delta: Int) {
        store.timelineInfo = listOf(
            text(R.string.om_tl_info_start) to tc(start),
            text(R.string.om_tl_info_offset) to signed(delta),
        )
    }

    /** Aparar: Início, Entrada, Fim, Saída, Duração e Mudança. */
    private fun omegaTrimInfo(r: RowModel, originalDuration: Int) {
        val duration = r.end - r.start
        store.timelineInfo = listOf(
            text(R.string.om_tl_info_start) to tc(r.start),
            text(R.string.om_tl_info_in) to tc(r.offset),
            text(R.string.om_tl_info_end) to tc(r.end),
            text(R.string.om_tl_info_out) to tc(r.offset + duration),
            text(R.string.om_tl_info_duration) to tc(duration),
            text(R.string.om_tl_info_change) to signed(duration - originalDuration),
        )
    }

    /** Losango no arrasto: `mm:ss:ff (xx,x %)` dentro do clipe e o deslocamento. */
    private fun omegaKeyInfo(r: RowModel, frame: Int, origin: Int) {
        val span = (r.end - r.start).coerceAtLeast(1)
        val pct = ((frame - r.start).toDouble() / span * 100.0).coerceIn(0.0, 100.0)
        val percent = java.text.NumberFormat.getNumberInstance().apply {
            minimumFractionDigits = 1
            maximumFractionDigits = 1
        }.format(pct)
        store.timelineInfo = listOf(
            text(R.string.om_tl_info_key) to "${tc(frame)} ($percent %)",
            text(R.string.om_tl_info_offset) to signed(frame - origin),
        )
    }

    // --- Reordenar a linha magnética -----------------------------------------------------
    /**
     * O trecho segue o dedo e o motor o encaixa na fita: quem estava no lugar
     * anda, e no fim a linha fica lado a lado, sem buraco. O alvo é ABSOLUTO
     * (o ponto do dedo mais o que se agarrou no começo), então o gesto não
     * depende de reler a linha a cada passo.
     */
    private suspend fun AwaitPointerEventScope.reorderDrag(r: RowModel, down: PointerInputChange) {
        light()
        val grab = r.start - frameAt(down.position.x)
        val targets = snapTargets(longArrayOf(r.id), own = r, ownEdges = false, ownKeys = false)
        var sent = Int.MIN_VALUE
        dragLoop(down.id, down.position, horizontal = true) { p ->
            val desired = (frameAt(p.x) + grab).toFrame()
            val snapped = if (store.snapping) Snap.nearest(targets, desired.toDouble(), Snap.NONE, (metrics.snapClip / pxPerFrame()).toDouble()) else Snap.NONE
            val target = GestureLimit.clampFrame(max(0, if (snapped != Snap.NONE) snapped else desired), captureGestureLimit())
            if (target != sent) {
                openUndo("reordenar")
                if (store.reorderClip(r.id, target.toLong())) sent = target
            }
            setGuide(snapped)
        }
    }

    // --- Aparar ------------------------------------------------------------------------
    private suspend fun AwaitPointerEventScope.trimDrag(r: RowModel, start: Boolean, down: PointerInputChange) {
        if (r.locked) {
            store.showToast(AppText.get(store.getApplication<Application>(), R.string.editor_camada_bloqueada_desbloqueie_editar))
            return consumeUntilUp()
        }
        light()
        pauseIfPlaying()
        val id = r.id
        val grab = (if (start) r.start else r.end) - frameAt(down.position.x)
        // Os keyframes da própria camada ficam parados no tempo ao aparar: bons alvos.
        val targets = snapTargets(longArrayOf(id), own = r, ownEdges = false, ownKeys = true)
        // Modo Edição: aparar o começo não move a camada — conta o que já foi.
        val magnetic = start && (store.editMode || r.magnetic)
        var applied = 0
        // Omega (P1-7): a alça arrastada fica a 50 % e a barra de info mostra os seis campos.
        val originalDuration = r.end - r.start
        if (omega) {
            state.handleState = 2
            omegaTrimInfo(r, originalDuration)
        }
        dragLoop(down.id, down.position, horizontal = true) { p ->
            if (omega) rowById(id)?.let { omegaTrimInfo(it, originalDuration) }
            val desired = frameAt(p.x) + grab
            val snapped = if (store.snapping) Snap.nearest(targets, desired, Snap.NONE, (metrics.snapClip / pxPerFrame()).toDouble()) else Snap.NONE
            val proposed = if (snapped != Snap.NONE) snapped else desired.toFrame()
            val target = GestureLimit.clampFrame(if (magnetic) proposed else max(0, proposed), captureGestureLimit())
            val cur = rowById(id) ?: return@dragLoop
            if (magnetic) {
                val step = (target - r.start) - applied
                if (step != 0) {
                    openUndo("aparar")
                    applied += store.trimStartBy(id, step)
                }
            } else if (start && target != cur.start) {
                openUndo("aparar")
                store.trimStart(id, target)
            } else if (!start && target != cur.end) {
                openUndo("aparar")
                store.trimEnd(id, target)
            }
            setGuide(snapped)
        }
    }

    // --- Omega: alça de velocidade (P1-8) -----------------------------------------------
    /**
     * Com o painel Velocidade aberto, as alças do foco esticam a velocidade:
     * arrastar mostra a largura nova (prévia) e soltar estica a camada no motor
     * — a velocidade muda e o trecho da fonte fica —, num passo de desfazer.
     */
    private suspend fun AwaitPointerEventScope.speedDrag(r: RowModel, start: Boolean, down: PointerInputChange) {
        if (r.locked) {
            store.showToast(AppText.get(store.getApplication<Application>(), R.string.editor_camada_bloqueada_desbloqueie_editar))
            return consumeUntilUp()
        }
        pauseIfPlaying()
        val grab = (if (start) r.start else r.end) - frameAt(down.position.x)
        val duration0 = r.end - r.start
        state.handleState = 2
        state.stretchId = r.id
        state.stretchStart = r.start
        state.stretchEnd = r.end
        omegaSpeedInfo(duration0, duration0)
        val released = dragLoop(down.id, down.position, horizontal = true) { p ->
            val edge = GestureLimit.clampFrame(max(0, (frameAt(p.x) + grab).toFrame()), captureGestureLimit())
            if (start) state.stretchStart = edge.coerceAtMost(r.end - 1)
            else state.stretchEnd = edge.coerceAtLeast(r.start + 1)
            omegaSpeedInfo(duration0, state.stretchEnd - state.stretchStart)
        }
        val newStart = state.stretchStart
        val newEnd = state.stretchEnd
        if (released && (newStart != r.start || newEnd != r.end) && store.stretchLayerSpan(r.id, newStart, newEnd)) light()
    }

    /** Velocidade pela duração: `[Duração] mm:ss:ff  [Mudança] ±mm:ss:ff`. */
    private fun omegaSpeedInfo(oldDuration: Int, newDuration: Int) {
        store.timelineInfo = listOf(
            text(R.string.om_tl_info_duration) to tc(newDuration),
            text(R.string.om_tl_info_change) to signed(newDuration - oldDuration),
        )
    }

    // --- Arrastar losango -----------------------------------------------------------------
    /** Move the visible diamond's keys atomically, including linked scale axes. */
    private suspend fun AwaitPointerEventScope.keyframeDrag(r: RowModel, index: Int, down: PointerInputChange) {
        if (index !in r.instants.indices) return consumeUntilUp()
        val diamond = r.keysForDrag(index)
        if (r.locked) {
            light()
            store.showToast(AppText.get(store.getApplication<Application>(), R.string.edt_layer_locked_move_key))
            return consumeUntilUp()
        }
        // Losango ESCOLHIDO (lote de 2+ ou modo de escolha): a seleção inteira anda junta.
        val sel = store.keySelection
        val adjustmentBatch = r.id.takeIf {
            adjustmentSummary(r) && store.canSelectAdjustmentTimelineKeys(it) || summaryKeys(r)
        }
        // Na camada comum, UM keyframe escolhido (toque) não vira lote: o losango leva o
        // instante inteiro pelos caminhos abaixo.
        if (adjustmentBatch != null && sel != null && sel.on(r.id).isNotEmpty() && sel.containsAnyOn(r.id, diamond) &&
            (adjustmentSummary(r) || sel.size >= 2 || store.keySelectMode)) {
            return selectionDrag(r, index, down, adjustmentBatch)
        }
        val group = diamond.filter { canEditKey(r, it) }
        if (adjustmentBatch != null && group.size < diamond.size) {
            // 1.1.5 (feedback: "antes dava para mover vários keyframes da camada de ajuste"):
            // o losango do resumo escolhe os keyframes do instante e já os arrasta — nunca
            // cai no clipe nem nas alças de aparar. O par do iOS: TimelineView.swift.
            store.tapAdjustmentTimelineKeys(r.id, diamond)
            if (store.keySelection?.containsAnyOn(r.id, diamond) != true) return consumeUntilUp()
            return selectionDrag(r, index, down, adjustmentBatch)
        }
        if (group.isEmpty()) return consumeUntilUp()
        // Vale em qualquer camada da seleção (ela pode abranger várias).
        if (sel != null && (sel.size >= 2 || store.keySelectMode) && sel.containsAnyOn(r.id, group)) {
            return selectionDrag(r, index, down)
        }
        if (store.keySelectMode) return consumeUntilUp()
        light()
        pauseIfPlaying()
        if (!(selectionSize() == 1 && isSelected(r.id))) store.select(r.id, openOptions = false)
        val keys = group.flatMap { store.graphKeyGroup(r.id, it) }
            .filter { canEditKey(r, it) }
            .distinctBy { Triple(it.property, it.effectIndex, it.paramIndex) }
        if (keys.isEmpty()) return consumeUntilUp()
        val instants = r.dragInstants(keys)
        val limits = IntArray(2)
        Keyframes.dragLimits(instants, instants.indexOf(r.instants[index]), r.start, r.end, limits)
        val targets = snapTargets(longArrayOf(r.id), own = r, ownEdges = true, ownKeys = false)
        var current = r.instants[index]
        val origin = current
        val grab = current - frameAt(down.position.x)
        store.timelineKeyDragActive = true
        store.selectKeyframe(r.id, keys.first())
        state.dragKeyLayer = r.id
        state.dragKeyFrame = current
        if (omega) omegaKeyInfo(r, current, origin)
        dragLoop(down.id, down.position, horizontal = true) { p ->
            val desired = frameAt(p.x) + grab
            val snapped = if (store.snapping) Snap.nearest(targets, desired, Snap.NONE, (metrics.snapKey / pxPerFrame()).toDouble()) else Snap.NONE
            val t = (if (snapped != Snap.NONE) snapped else KeyDrag.quantize(desired, current, pxPerFrame(), metrics.keyDragHysteresis))
                .coerceIn(limits[0], limits[1])
            if (t != current) {
                openUndo("mover keyframe")
                val from = r.toLocal(current)
                val to = r.toLocal(t)
                if (store.editSelectedKeys(r.id, keys.map { it.copy(time = from) }, to - from)) {
                    current = t
                    store.selectKeyframe(r.id, keys.first().copy(time = to))
                    state.dragKeyFrame = t
                    if (omega) omegaKeyInfo(r, t, origin)
                    frameTick()
                }
            }
            setGuide(if (snapped != Snap.NONE && snapped == current) snapped else Snap.NONE)
        }
        // TalkBack: o arrasto só com gesto anuncia onde o keyframe ficou.
        if (current != origin) announce?.invoke(Timecode.format(current, fps))
    }

    /**
     * Arrasto de um losango escolhido: TODOS os keyframes da seleção (de
     * qualquer trilha) andam o mesmo número inteiro de frames, num passo de
     * desfazer. Cada passo manda ao motor só o INCREMENTO desde o último
     * aceito; colisão com keyframe não escolhido é recusada pelo motor e aí a
     * seleção fica onde estava (o próximo movimento tenta de novo).
     */
    private suspend fun AwaitPointerEventScope.selectionDrag(r: RowModel, index: Int, down: PointerInputChange, adjustmentBatch: Long? = null) {
        val sel = store.prepareTimelineKeyDrag(adjustmentBatch) ?: return consumeUntilUp()
        if (sel.isEmpty()) return consumeUntilUp()
        light()
        pauseIfPlaying()
        val grabbed = r.instants[index]
        // Cada camada da seleção fica dentro do próprio clipe, como o losango sozinho.
        val limits = sel.shiftLimits { id -> rowById(id)?.let { intArrayOf(it.start, it.end, it.offset) } }
        val lo = limits[0]
        val hi = limits[1]
        val targets = snapTargets(longArrayOf(r.id), own = r, ownEdges = true, ownKeys = false)
        val grab = grabbed - frameAt(down.position.x)
        store.timelineKeyDragActive = true
        var applied = 0
        state.dragKeyLayer = r.id
        state.dragKeyFrame = grabbed
        dragLoop(down.id, down.position, horizontal = true) { p ->
            val desired = frameAt(p.x) + grab
            val snapped = if (store.snapping) Snap.nearest(targets, desired, Snap.NONE, (metrics.snapKey / pxPerFrame()).toDouble()) else Snap.NONE
            val t = if (snapped != Snap.NONE) snapped else KeyDrag.quantize(desired, grabbed + applied, pxPerFrame(), metrics.keyDragHysteresis)
            val want = (t - grabbed).coerceIn(lo, hi)
            if (want != applied) {
                openUndo("mover keyframes")
                if (store.shiftTimelineKeys(want - applied, adjustmentBatch)) {
                    applied = want
                    state.dragKeyFrame = grabbed + applied
                    frameTick()
                }
            }
            setGuide(if (snapped != Snap.NONE && snapped == grabbed + applied) snapped else Snap.NONE)
        }
        if (applied != 0) announce?.invoke(Timecode.format(grabbed + applied, fps))
    }

    // --- Seleção por retângulo ---------------------------------------------------------------
    private fun boxStarts(hit: Hit): Boolean =
        store.keySelectMode && store.keySelection != null && !state.compact &&
            (hit.kind == HitKind.NONE || hit.kind == HitKind.BODY && hit.row?.let { it.track != null || adjustmentSummary(it) } == true)

    /**
     * Retângulo de seleção dos losangos (modo "Selecionar", veio do app antigo):
     * os cantos ficam presos ao CONTEÚDO (tempo e y das fileiras), então a
     * auto-rolagem nas bordas estende o retângulo. Tudo o que fica dentro SOMA
     * à seleção que havia no começo do arrasto (vários trilhos e camadas).
     */
    private suspend fun AwaitPointerEventScope.boxSelect(down: PointerInputChange) {
        val base = store.keySelection ?: return consumeUntilUp()
        pauseIfPlaying()
        val m = metrics
        val adjustmentLayer = base.layer.takeIf(store::canSelectAdjustmentTimelineKeys)
        val f0 = frameAt(down.position.x)
        val y0 = down.position.y - m.rowsTop + clampedScroll(rowCount(rows.value))
        state.boxFrame0 = f0
        state.boxY0 = y0
        state.boxFrame1 = f0
        state.boxY1 = y0
        state.boxActive = true
        try {
            dragLoop(down.id, down.position, horizontal = true, vertical = true) { p ->
                val list = rows.value
                val f1 = frameAt(p.x)
                val y1 = p.y - m.rowsTop + clampedScroll(rowCount(list))
                state.boxFrame1 = f1
                state.boxY1 = y1
                val picked = BoxSelect.pick(
                    list, offsets(),
                    keyCy = { r -> if (r.track != null) rowHeight(r) / 2f else m.barTop + m.diamondCyNormal },
                    frameLo = f0, frameHi = f1, yLo = y0, yHi = y1,
                    keysVisible = { s -> KeyframeVisibility.visible(store.showAllKeyframes, s.track != null, isSelected(s.id)) },
                )
                store.boxSelectTimelineKeys(base.plusAll(picked), adjustmentLayer)
            }
        } finally {
            state.boxActive = false
        }
    }

    // --- Reordenar ---------------------------------------------------------------------------
    /**
     * Lift a whole row, preview the gap, then commit the engine order. Numa
     * fileira compartilhada sobe a LINHA toda (todos os trechos andam juntos na
     * ordem de desenho); [grabbed] é o trecho sob o dedo (null = pela pílula).
     */
    private suspend fun AwaitPointerEventScope.reorderDrag(r: RowModel, index: Int, down: PointerInputChange, grabbed: RowModel?) {
        var locked = false
        for (s in r.segments) if (s.locked) locked = true
        if (locked) {
            light()
            store.showToast(AppText.get(store.getApplication<Application>(), R.string.editor_camada_bloqueada_desbloqueie_editar))
            return consumeUntilUp()
        }
        heavy()
        // UI v2 (gravação do dono no AM): a reprodução continua enquanto a camada troca de lugar.
        if (!metrics.am) pauseIfPlaying()
        if (omega) {
            // Omega (P1-6): reordenar pelo fundo da linha ou pela alça ≡ não mexe na seleção.
        } else if (grabbed != null) {
            if (!isSelected(grabbed.id)) store.select(grabbed.id, openOptions = false)
        } else {
            var any = false
            for (s in r.segments) if (isSelected(s.id)) any = true
            if (!any) store.select(r.segments[0].id, openOptions = false)
        }
        state.reorderSource = index
        state.reorderTarget = index
        state.reorderTop = metrics.rowsTop + rowTop(index) - clampedScroll(rowCount(rows.value))
        val grabOffset = down.position.y - state.reorderTop
        val released = dragLoop(down.id, down.position, horizontal = false) { p ->
            state.reorderTop = p.y - grabOffset
            val n = rowCount(rows.value)
            val t = rowIndexAt(p.y - metrics.rowsTop + clampedScroll(n)).coerceIn(0, maxOf(0, n - 1))
            if (t != state.reorderTarget) {
                tick()
                state.reorderTarget = t
            }
        }
        if (released && commitReorder(rows.value, index, state.reorderTarget)) light()
    }

    /**
     * Arrasto vertical de UM trecho (beta: "os textos andam todos juntos"): o
     * trecho sai da fileira e segue o dedo; o traço mostra entre quais fileiras
     * ele cai, ou a fileira acende quando ele entra numa linha magnética onde
     * cabe. Soltar fora da timeline (ou um 2º dedo) cancela. Um passo de desfazer
     * no motor (`move_layer_to_row`); a linha dele e os vizinhos não andam.
     */
    private suspend fun AwaitPointerEventScope.liftDrag(seg: RowModel, index: Int, down: PointerInputChange) {
        if (seg.locked) {
            light()
            store.showToast(AppText.get(store.getApplication<Application>(), R.string.editor_camada_bloqueada_desbloqueie_editar))
            return consumeUntilUp()
        }
        heavy()
        pauseIfPlaying()
        if (!isSelected(seg.id)) store.select(seg.id, openOptions = false)
        val source = rowIndexOf(rows.value, seg.id).takeIf { it >= 0 } ?: index
        if (source < 0) return consumeUntilUp()
        state.liftId = seg.id
        state.liftTop = metrics.rowsTop + rowTop(source) - clampedScroll(rowCount(rows.value))
        state.liftKind = RowDrop.NONE
        val grabOffset = down.position.y - state.liftTop
        var drop = RowDrop.Target.NONE
        val released = try {
            dragLoop(down.id, down.position, horizontal = false) { p ->
                state.liftTop = p.y - grabOffset
                val list = rows.value
                val n = list.size
                val outside = p.x < 0f || p.x > state.width || p.y < 0f || p.y > state.height
                val next = if (outside) RowDrop.Target.NONE else RowDrop.target(
                    list, FloatArray(n + 1) { rowTop(it) }, p.y - metrics.rowsTop + clampedScroll(n), seg, source,
                )
                if (next != drop) {
                    if (next.kind != RowDrop.NONE) tick()
                    drop = next
                    state.liftKind = next.kind
                    state.liftLineY = next.lineY
                    state.liftRow = next.row
                }
            }
        } finally {
            state.liftId = 0L
            state.liftKind = RowDrop.NONE
        }
        if (released && drop.kind != RowDrop.NONE && store.moveLayerToRow(seg.id, drop.anchor, drop.mode)) {
            light()
            announce?.invoke(AppText.get(store.getApplication<Application>(),
                if (drop.kind == RowDrop.JOIN) R.string.track2_row_joined else R.string.track2_row_moved))
        }
    }

    /**
     * Solta a fileira [source] sobre a fileira [target]: o grupo dela (a camada,
     * ou a linha inteira) vai para logo acima/abaixo do grupo do destino, num
     * passo de desfazer. Uma camada sozinha manda o MESMO comando de sempre.
     */
    private fun commitReorder(list: List<RowModel>, source: Int, target: Int): Boolean {
        val sourceRow = list.getOrNull(source) ?: return false
        val targetRow = list.getOrNull(target) ?: return false
        if (sourceRow.inner || targetRow.inner) {
            return sourceRow.inner && targetRow.inner && sourceRow.group == targetRow.group &&
                store.reorderGroupInner(sourceRow.group, sourceRow.id, targetRow.id)
        }
        val keys = timelineGroupKeys(list, byLine = !omega)
        if (source !in keys.indices || target !in keys.indices) return false
        val from = keys[source]
        val to = keys[target]
        if (from == to) return false
        val block = LinkedHashSet<Long>()
        val anchors = HashSet<Long>()
        for (i in list.indices) {
            val row = list[i]
            if (row.track != null) continue
            when (keys[i]) {
                from -> for (s in row.segments) block.add(s.id)
                to -> for (s in row.segments) anchors.add(s.id)
            }
        }
        val layers = store.layers
        val order = LongArray(layers.size) { layers[it].id }
        // A fileira do destino está onde está a camada MAIS ALTA dela.
        var anchor = NO_ID
        for (id in order) if (id in anchors) { anchor = id; break }
        if (anchor == NO_ID) return false
        val moves = RowOrder.moves(order, block, anchor, up = target < source)
        if (moves.isEmpty()) return false
        openUndo("reordenar")
        for ((id, displayIndex) in moves) store.reorderLayer(id, displayIndex)
        closeUndo()
        return true
    }

    /**
     * Laço comum dos arrastos que editam: aplica com o dedo atual e liga a
     * auto-rolagem na borda (que reaplica com o dedo parado). Devolve se terminou
     * soltando o dedo (cancelamento lança e cai no `finally` do gesto).
     */
    private suspend fun AwaitPointerEventScope.dragLoop(
        id: PointerId,
        origin: Offset,
        horizontal: Boolean,
        vertical: Boolean = !horizontal,
        apply: (Offset) -> Unit,
    ): Boolean {
        autoApply = apply
        if (horizontal) captureGestureLimit()
        autoHorizontal = horizontal
        autoVertical = vertical
        autoOrigin = origin
        // The sample that crossed touchSlop already belongs to this edit.
        // Apply it now, including a drag that pauses immediately afterward.
        currentEvent.changes.firstOrNull { it.id == id && it.pressed }?.let { change ->
            lastPointer = change.position
            apply(change.position)
            updateAutoScroll(change.position)
        }
        while (true) {
            val ev = awaitPointerEvent()
            val ch = changeOf(ev, id)
            if (pressedCount(ev) >= 2) { consumeAll(ev); stopAutoScroll(); return false }
            if (ch == null || !ch.pressed) {
                if (ch != null) apply(ch.position)
                consumeAll(ev)
                stopAutoScroll()
                return ch != null
            }
            consumeAll(ev)
            lastPointer = ch.position
            apply(ch.position)
            updateAutoScroll(ch.position)
        }
    }

    // =========================================================================
    // Auto-rolagem em RAMPA (faixa min(48 dp, 1/3 da janela), até 360 dp/s,
    // dt ≤ 0,05 s por quadro, intenção 4 dp)
    // =========================================================================
    private var autoJob: Job? = null
    /** Fatores com sinal em [−1, 1] (quanto o dedo entrou na faixa da borda). */
    private var autoDirX = 0f
    private var autoDirY = 0f
    private var autoApply: ((Offset) -> Unit)? = null
    private var autoHorizontal = true
    private var autoVertical = false
    private var autoOrigin = Offset.Zero
    private var lastPointer = Offset.Zero

    private fun updateAutoScroll(p: Offset) {
        val m = metrics
        autoDirX = if (autoHorizontal && omega) {
            // Omega (P1-5): 38 dp das bordas, 1× ao entrar até 5× na borda (120 dp/s × fator).
            val end = state.width.toFloat()
            OmegaScroll.edgeFactor(p.x, autoOrigin.x, 0f, end, AutoScroll.zone(m.autoEdge, end), m.autoIntent)
        } else if (autoHorizontal) {
            val start = m.headerColumn
            val end = state.width.toFloat()
            AutoScroll.speed(p.x, autoOrigin.x, start, end, AutoScroll.zone(m.autoEdge, end - start), m.autoIntent)
        } else {
            0f
        }
        autoDirY = if (autoVertical && !state.compact && omega && state.reorderSource >= 0) {
            // Omega (P1-6): faixas próprias do reordenar (em cima até rowsTop + 19 dp).
            OmegaScroll.reorderFactor(p.y, state.height.toFloat(), m.rowsTop, m.autoEdge)
        } else if (autoVertical && !state.compact) {
            val start = m.rowsTop
            val end = state.height.toFloat()
            AutoScroll.speed(p.y, autoOrigin.y, start, end, AutoScroll.zone(m.autoEdge, end - start), m.autoIntent)
        } else {
            0f
        }
        if ((autoDirX != 0f || autoDirY != 0f) && autoJob == null) {
            autoJob = scope.launch {
                var last = withFrameNanos { it }
                while (autoDirX != 0f || autoDirY != 0f) {
                    val now = withFrameNanos { it }
                    val dt = (now - last) / 1e9f
                    last = now
                    // A auto-rolagem horizontal anda no tempo pelo scrub (o cabeçote segue a vista).
                    if (autoDirX != 0f) {
                        val v = view()
                        holdView(GestureLimit.clampView(v + AutoScroll.step(autoDirX, metrics.autoSpeed, dt) / pxPerFrame(), v, gestureLimit))
                    }
                    if (autoDirY != 0f) state.scrollY = clampScroll(clampedScroll(rowCount(rows.value)) + AutoScroll.step(autoDirY, metrics.autoSpeed, dt))
                    autoApply?.invoke(lastPointer)
                }
                // Saiu da borda: a próxima entrada nela liga um laço novo.
                autoJob = null
            }
        }
    }

    private fun stopAutoScroll() {
        autoDirX = 0f
        autoDirY = 0f
        autoJob?.cancel()
        autoJob = null
        autoApply = null
    }

    // =========================================================================
    // Inércia
    // =========================================================================
    private var flingJob: Job? = null
    private var scrollJob: Job? = null

    /** Rolagem vertical com o fling do Android (Clamping). */
    private fun startScrollFling(vy: Float) {
        if (abs(vy) < metrics.flingMin) return
        val decay = splineBasedDecay<Float>(Density(metrics.density))
        scrollJob = scope.launch {
            var last = 0f
            AnimationState(0f, -vy).animateDecay(decay) {
                // Entrou no compacto no meio da inércia: a rolagem da lista fica
                // guardada como estava (o compacto não tem o que rolar e o clamp
                // dele a zeraria) e volta igual ao sair.
                if (state.compact) {
                    cancelAnimation()
                    return@animateDecay
                }
                val before = state.scrollY
                val after = clampScroll(before + (value - last))
                last = value
                state.scrollY = after
                if (after == before) {
                    cancelAnimation()
                    if (metrics.am) bounceY(velocity)
                }
            }
        }
    }

    /** Para as inércias; devolve se alguma ainda corria. */
    private fun stopFlings(): Boolean {
        var stopped = false
        val j = flingJob
        if (j != null) {
            flingJob = null
            j.cancel()
            releaseView()
            stopped = true
        }
        val s = scrollJob
        if (s != null) {
            stopped = stopped || s.isActive
            s.cancel()
            scrollJob = null
        }
        return stopped
    }

    // =========================================================================
    // Ímã: alvos reunidos uma vez por gesto
    // =========================================================================
    // A agulha só entra como alvo na timeline de Edição.
    private fun snapTargets(excluded: LongArray, own: RowModel?, ownEdges: Boolean, ownKeys: Boolean): IntArray {
        val sorted = excluded.copyOf().also { it.sort() }
        var buf = IntArray(64)
        var n = 0
        fun add(v: Int) {
            if (n == buf.size) buf = buf.copyOf(n * 2)
            buf[n++] = v
        }
        add(0)
        // UI v2 (teste): o cabeçote também é alvo (o prompt da v2; o AM não tem).
        if (UiV2.animV2) add(store.playhead)
        // Marcas e batidas da régua: o ímã principal da edição no ritmo.
        val mk = store.markers
        for (i in 0 until mk.size) add(mk.frames[i])
        // No compacto as outras camadas não aparecem: grudar nelas pareceria aleatório.
        if (!state.compact) {
            val list = rows.value
            // Cada TRECHO é um alvo (o vizinho na mesma fileira também).
            for (i in list.indices) for (row in list[i].segments) {
                if (Arrays.binarySearch(sorted, row.id) >= 0) continue
                add(row.start)
                add(row.end)
                for (t in row.instants) add(t)
            }
        }
        if (own != null) {
            if (ownEdges) {
                add(own.start)
                add(own.end)
            }
            if (ownKeys) for (t in own.instants) add(t)
        }
        return Snap.sortedDistinct(buf, n)
    }

    // =========================================================================
    // Revelar a camada escolhida e auto-zoom da A.01
    // =========================================================================
    /** Chave do revelar: muda quando a principal muda ou troca de linha. */
    fun revealKey(): Long {
        val p = primaryId.value
        return p * 31 + rowIndexOf(rows.value, p)
    }

    fun reveal() {
        if (state.compact) return
        val p = primaryId.value
        if (p == NO_ID) return
        val list = rows.value
        val idx = rowIndexOf(list, p)
        if (idx < 0) return
        // 0.3.6: a vista é o que fica ACIMA do painel por cima (doca, painel ou o
        // adicionar): a fileira escolhida não fica escondida atrás dele.
        val viewport = TimelineReveal.viewport(state.height.toFloat(), metrics.rowsTop, state.obscuredBottom)
        if (viewport <= 0f) return
        val top = rowTop(idx)
        val bottom = top + rowHeight(list[idx])
        val s = clampedScroll(list.size)
        val target = TimelineReveal.target(top, bottom, s, viewport)
        if (target != s) state.scrollY = target
    }

    /** A.01: projeto de 20 s ou mais nasce enquadrado na largura (uma vez; depois a pinça manda). */
    fun autoFit() {
        val path = store.project.path ?: return
        if (path == state.fittedPath) return
        // 1.2.4 (itens 10 e 11): a timeline recriada (modo de texto, tela cheia...) volta
        // com o zoom e a rolagem que o projeto tinha, sem enquadrar de novo nem ir ao topo.
        if (TimelineViewMemory.restore(state, path)) return
        // 0.3.6: só com a timeline já medida de verdade (largura útil > 0): medida no
        // primeiro passe, logo depois de abrir o projeto, dava o zoom mínimo e os
        // clipes sumiam da tela; a medida certa chega pelo snapshotFlow da largura.
        val available = state.width / metrics.density - AUTO_FIT_MARGIN_DP
        if (state.width <= 0 || state.height <= 0 || available <= 0f) return
        state.fittedPath = path
        // Outro projeto: a rolagem vertical do anterior não vale aqui.
        state.scrollY = 0f
        val seconds = store.project.durationFrames / fps
        if (seconds >= Zoom.AUTO_FIT_MIN_SECONDS) state.pps = Zoom.autoFit(available, seconds)
        TimelineViewMemory.saveView(path, state.pps, state.scrollY)
    }

    /** 1.2.4: guarda zoom e rolagem do projeto enquadrado (o [TimelineViewMemory]). */
    fun rememberView() {
        val path = store.project.path ?: return
        if (path != state.fittedPath) return
        TimelineViewMemory.saveView(path, state.pps, state.scrollY)
    }

    // =========================================================================
    // Utilidades de ponteiro (sem iteradores: o laço roda a cada evento)
    // =========================================================================
    private fun pressedCount(ev: PointerEvent): Int {
        var n = 0
        val list = ev.changes
        for (i in list.indices) if (list[i].pressed) n++
        return n
    }

    private fun changeOf(ev: PointerEvent, id: PointerId): PointerInputChange? {
        val list = ev.changes
        for (i in list.indices) if (list[i].id == id) return list[i]
        return null
    }

    private fun consumeAll(ev: PointerEvent) {
        val list = ev.changes
        for (i in list.indices) list[i].consume()
    }

    private suspend fun AwaitPointerEventScope.consumeUntilUp() {
        while (true) {
            val ev = awaitPointerEvent()
            consumeAll(ev)
            if (pressedCount(ev) == 0) return
        }
    }

    companion object {
        const val NO_ID = Long.MIN_VALUE
        /** Toque longo de 500 ms (a spec fixa; o padrão do Android é 400). */
        const val LONG_PRESS_MS = 500L
        private const val AUTO_FIT_MARGIN_DP = 32f
        /** Omega (P1-7): depois do olho, um toque nestes ms não sai do foco. */
        private const val EYE_GRACE_MS = 200L
    }
}

/** Um conjunto que mora no store, lido e escrito como `MutableState.value`. */
internal class StoreBackedSet(private val read: () -> Set<Long>, private val write: (Set<Long>) -> Unit) {
    var value: Set<Long>
        get() = read()
        set(v) = write(v)
}
