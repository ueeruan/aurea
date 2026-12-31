package com.aurea.aurea.cut

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clipToBounds
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.StrokeJoin
import androidx.compose.ui.graphics.drawscope.DrawScope
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.input.pointer.PointerInputChange
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.CustomAccessibilityAction
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.customActions
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.unit.dp
import com.aurea.aurea.R
import com.aurea.aurea.editor.PreviewSurface
import com.aurea.aurea.editor.StageMapper
import com.aurea.aurea.editor.StageView
import com.aurea.aurea.engine.LayerDetail
import com.aurea.aurea.engine.TrackProperty
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.LayerType
import kotlin.math.abs
import kotlin.math.atan2
import kotlin.math.hypot
import kotlin.math.roundToInt

// =============================================================================
//  AUREACUT · a prévia. Um dedo move, dois dedos aumentam e giram, e os quatro
//  cantos do elemento escolhido trazem as ações: apagar, editar, duplicar e
//  girar com escala. Tudo passa pelo motor num passo de desfazer.
// =============================================================================

private enum class CutGrip(val icon: CutIcon, val corner: Int) { Delete(CutIcon.Close, 0), Edit(CutIcon.Edit, 1), Turn(CutIcon.Rotate, 2), Copy(CutIcon.Copy, 3) }

private const val GRIP = 13f

/** Quem se mexe na prévia: imagem, texto, forma; som e efeito não têm corpo. */
private fun movable(d: LayerDetail?) = d != null && d.hasWorldCorners && d.kind != LayerType.Audio.kind && d.kind != LayerType.Adjustment.kind &&
    d.kind != LayerType.Camera.kind && d.kind != LayerType.Light.kind && !d.locked

@Composable
internal fun CutStage(store: EditorStore, state: CutState, board: CutBoard, modifier: Modifier = Modifier, onEditText: () -> Unit) {
    val m = remember { StageMapper() }
    val haptic = LocalHapticFeedback.current
    val live by rememberUpdatedState(board)
    val editText by rememberUpdatedState(onEditText)
    val label = stringResource(R.string.ac_preview)
    LaunchedEffect(store) { StageView.reset(store) }

    fun detail(): LayerDetail? = store.detail?.takeIf { d -> movable(d) && live.find(d.id)?.adjustment != true }
    fun visible(d: LayerDetail) = store.playhead in d.startFrame until d.endFrame
    /** Com o painel de máscara aberto, os dedos mexem na máscara, não no clipe. */
    fun maskOf(d: LayerDetail) = if (state.panel == CutPanel.Mask) store.masks?.takeIf { it.layer == d.id }?.masks?.lastOrNull() else null
    fun gripsFor(d: LayerDetail): List<CutGrip> = if (live.find(d.id)?.main == true || maskOf(d) != null) emptyList()
        else CutGrip.entries.filter { it != CutGrip.Edit || d.kind == LayerType.Text.kind }

    Box(modifier.clipToBounds().background(AureaColors.EditorCanvas)) {
        PreviewSurface(store, Modifier.fillMaxSize())
        Canvas(
            Modifier.fillMaxSize().testTag("cut.stage")
                .semantics {
                    contentDescription = label
                    customActions = listOf(CustomAccessibilityAction(label) { store.togglePlayback(); true })
                }
                .pointerInput(store) {
                    awaitEachGesture {
                        val down = awaitFirstDown(requireUnconsumed = false)
                        if (!m.valid) return@awaitEachGesture
                        val slop = viewConfiguration.touchSlop
                        val selected = detail()?.takeIf(::visible)
                        val grip = selected?.let { d ->
                            gripsFor(d).firstOrNull { g -> gripAt(d, m, g, density).let { hypot(it.x - down.position.x, it.y - down.position.y) } < 24 * density }
                        }
                        var drag: StageDrag? = null
                        var pinch = false
                        var moved = false
                        while (true) {
                            val event = awaitPointerEvent()
                            val pressed = event.changes.filter(PointerInputChange::pressed)
                            if (pressed.isEmpty()) {
                                event.changes.forEach { it.consume() }
                                if (drag != null) { drag.finish(); state.guideX = Float.NaN; state.guideY = Float.NaN }
                                else if (!moved) when (grip) {
                                    CutGrip.Delete -> selected.let { store.deleteLayers(listOf(it.id), ripple = false) }
                                    CutGrip.Edit -> editText()
                                    CutGrip.Copy -> selected.let { store.cutDuplicate(it.id) }
                                    else -> {
                                        val hit = store.hitTestStage(m.cx(down.position.x), m.cy(down.position.y), 6 * density / m.fit, 22 * density / m.fit, false, false,
                                            live.lanes.filter { it.kind != CutLaneKind.Audio && it.kind != CutLaneKind.Effect }.flatMap { l -> l.clips.map { it.id } })
                                        when {
                                            hit == null || hit == 0L -> { leaveForSelection(store, state); store.clearSelection() }
                                            hit != store.primary -> { leaveForSelection(store, state); store.select(hit, openOptions = false) }
                                            live.find(hit)?.kind == LayerType.Text.kind -> editText()
                                            else -> Unit
                                        }
                                    }
                                }
                                break
                            }
                            val first = pressed.first()
                            if (!moved && pressed.size == 1 && hypot(first.position.x - down.position.x, first.position.y - down.position.y) < slop) continue
                            moved = true
                            if (drag == null) {
                                // Arrastar um elemento que ainda não estava escolhido escolhe antes.
                                var target = selected
                                if (grip == null && pressed.size == 1) {
                                    val hit = store.hitTestStage(m.cx(down.position.x), m.cy(down.position.y), 6 * density / m.fit, 22 * density / m.fit, false, false,
                                        live.lanes.filter { it.kind != CutLaneKind.Audio && it.kind != CutLaneKind.Effect }.flatMap { l -> l.clips.map { it.id } })
                                    if (target == null && hit != null && hit != 0L) { store.select(hit, openOptions = false); target = detail() }
                                }
                                if (target == null) { event.changes.forEach { it.consume() }; continue }
                                if (store.playing) store.pause()
                                drag = StageDrag(store, state, m, target, grip == CutGrip.Turn, density, maskOf(target)?.id) { haptic.performHapticFeedback(HapticFeedbackType.TextHandleMove) }
                                drag.begin(pressed[0].position, pressed.getOrNull(1)?.position)
                                pinch = pressed.size > 1
                            } else if (pinch != pressed.size > 1) {
                                drag.begin(pressed[0].position, pressed.getOrNull(1)?.position)
                                pinch = pressed.size > 1
                            }
                            drag.move(pressed[0].position, pressed.getOrNull(1)?.position)
                            event.changes.forEach { it.consume() }
                        }
                    }
                },
        ) {
            m.update(size.width, size.height, 0f, store.project.width, store.project.height, false)
            if (!m.valid) return@Canvas
            if (!state.guideX.isNaN()) drawLine(AureaColors.Accent, Offset(m.sx(state.guideX), m.sy(0f)), Offset(m.sx(state.guideX), m.sy(m.compH)), 1.5f.dp.toPx())
            if (!state.guideY.isNaN()) drawLine(AureaColors.Accent, Offset(m.sx(0f), m.sy(state.guideY)), Offset(m.sx(m.compW), m.sy(state.guideY)), 1.5f.dp.toPx())
            if (store.playing) return@Canvas
            val d = detail()?.takeIf(::visible) ?: return@Canvas
            drawFrame(d, m)
            maskOf(d)?.let { drawMaskBox(d, m, it) }
            gripsFor(d).forEach { g ->
                val at = gripAt(d, m, g, density)
                val r = GRIP * density
                drawCircle(Color.Black.copy(alpha = .35f), r + 1.5f * density, at)
                drawCircle(Color.White, r, at)
                drawCutIcon(g.icon, Offset(at.x - r * .62f, at.y - r * .62f), r * 1.24f, if (g == CutGrip.Delete) AureaColors.Danger else Color.Black)
            }
        }
    }
}

/** Trocar de clipe com um painel dele aberto fecha o painel. */
internal fun leaveForSelection(store: EditorStore, state: CutState) {
    if (state.panel == null) return
    leavePanel(store, state)
    state.closeAll()
}

private fun corner(d: LayerDetail, m: StageMapper, k: Int) = Offset(m.sx(d.worldCorners[k * 2]), m.sy(d.worldCorners[k * 2 + 1]))

/** O canto do elemento, sem deixar o botão sair da tela nem encostar no vizinho num elemento pequeno. */
private fun gripAt(d: LayerDetail, m: StageMapper, grip: CutGrip, density: Float): Offset {
    val c = Offset((0..3).map { corner(d, m, it).x }.average().toFloat(), (0..3).map { corner(d, m, it).y }.average().toFloat())
    var p = corner(d, m, grip.corner)
    val far = hypot(p.x - c.x, p.y - c.y)
    val least = 30 * density
    if (far < least) p = if (far < 1f) c + Offset(if (grip.corner == 0 || grip.corner == 3) -least else least, if (grip.corner < 2) -least else least) * .72f
        else c + (p - c) * (least / far)
    // Um pouco para fora do canto, para não cobrir um texto pequeno.
    (p - c).let { v -> val n = v.getDistance(); if (n > 1f) p += v * (9 * density / n) }
    val r = (GRIP + 3) * density
    return Offset(p.x.coerceIn(r, (m.boxW - r).coerceAtLeast(r)), p.y.coerceIn(r, (m.boxH - r).coerceAtLeast(r)))
}

private fun DrawScope.drawFrame(d: LayerDetail, m: StageMapper) {
    val path = Path()
    for (k in 0..3) corner(d, m, k).let { if (k == 0) path.moveTo(it.x, it.y) else path.lineTo(it.x, it.y) }
    path.close()
    drawPath(path, Color.Black.copy(alpha = .35f), style = Stroke(3.2f * density, join = StrokeJoin.Round))
    drawPath(path, Color.White, style = Stroke(1.6f * density, join = StrokeJoin.Round))
}

private fun DrawScope.drawMaskBox(d: LayerDetail, m: StageMapper, mask: EditorStore.MaskPath) {
    val box = MaskBox.of(mask) ?: return
    val plane = ClipPlane(d, m)
    val path = Path()
    listOf(0f to 0f, 1f to 0f, 1f to 1f, 0f to 1f).forEachIndexed { i, (u, v) ->
        val p = plane.screen(box.left + box.width * u, box.top + box.height * v)
        if (i == 0) path.moveTo(p.x, p.y) else path.lineTo(p.x, p.y)
    }
    path.close()
    drawPath(path, AureaColors.Accent, style = Stroke(1.6f * density, join = StrokeJoin.Round))
}

/** Tela ↔ espaço do clipe, pelos cantos que o motor deu. */
internal class ClipPlane(d: LayerDetail, m: StageMapper) {
    private val o = corner(d, m, 0)
    private val u = (corner(d, m, 1) - o) / com.aurea.aurea.editor.LayerGeometry.width(d).coerceAtLeast(1f)
    private val v = (corner(d, m, 3) - o) / com.aurea.aurea.editor.LayerGeometry.height(d).coerceAtLeast(1f)
    private val det = u.x * v.y - u.y * v.x
    val valid get() = abs(det) > 1e-9f
    fun screen(x: Float, y: Float) = o + u * x + v * y
    fun local(p: Offset): Offset { val q = p - o; return Offset((q.x * v.y - q.y * v.x) / det, (u.x * q.y - u.y * q.x) / det) }
}

/** Leva (a0, b0) a (a1, b1) sem deformar; sem segundo dedo é só deslocar. A mesma ordem de transformMaskPoints. */
internal fun pinchMatrix(a0: Offset, b0: Offset?, a1: Offset, b1: Offset?): FloatArray {
    if (b0 == null || b1 == null) return floatArrayOf(1f, 0f, 0f, 1f, a1.x - a0.x, a1.y - a0.y)
    val p = b0 - a0; val q = b1 - a1
    val n = (p.x * p.x + p.y * p.y).coerceAtLeast(1e-3f)
    val c = (p.x * q.x + p.y * q.y) / n; val s = (p.x * q.y - p.y * q.x) / n
    return floatArrayOf(c, s, -s, c, a1.x - (c * a0.x - s * a0.y), a1.y - (s * a0.x + c * a0.y))
}

/** Um arrasto na prévia: posição, escala e giro a partir do quadro em que o gesto começou. */
private class StageDrag(
    private val store: EditorStore, private val state: CutState, private val m: StageMapper, private var base: LayerDetail,
    private val turn: Boolean, private val density: Float, private val mask: Int?, private val tick: () -> Unit,
) {
    private var a = Offset.Zero
    private var b: Offset? = null
    private var center = Offset.Zero
    private var open = false
    private var recorded = false
    private var caught = 0
    private val tmp = FloatArray(2)

    fun begin(first: Offset, second: Offset?) {
        store.detail?.takeIf { it.id == base.id }?.let { base = it }
        a = first; b = second
        base.parentToComp(base.position[0], base.position[1], tmp)
        center = Offset(m.sx(tmp[0]), m.sy(tmp[1]))
        if (!open) { open = true; store.beginGesture(if (mask != null) "máscara" else "mover na prévia") }
    }

    fun move(first: Offset, second: Offset?) {
        if (mask != null) {
            // Os pontos andam a cada passo, então a conta é do último toque para este.
            val plane = ClipPlane(base, m)
            if (!plane.valid) return
            store.transformMaskPoints(mask, IntArray(0), pinchMatrix(plane.local(a), b?.let(plane::local), plane.local(first), second?.let(plane::local)), recorded)
            recorded = true
            a = first; b = second
            return
        }
        val from = b
        when {
            turn && second == null -> spin(a - center, first - center)
            second != null && from != null -> {
                spin(from - a, second - first)
                place((first + second) / 2f - (a + from) / 2f)
            }
            else -> place(first - a)
        }
    }

    private fun spin(old: Offset, new: Offset) {
        val r0 = hypot(old.x, old.y).coerceAtLeast(8 * density)
        val k = (hypot(new.x, new.y) / r0).coerceIn(.02f, 50f)
        var angle = Math.toDegrees((atan2(new.y, new.x) - atan2(old.y, old.x)).toDouble()).toFloat()
        if (angle > 180f) angle -= 360f
        if (angle < -180f) angle += 360f
        var z = base.rotation[2] + angle
        val straight = (z / 90f).roundToInt() * 90f
        if (abs(z - straight) < 3f) { if (caught and 4 == 0) tick(); caught = caught or 4; z = straight } else caught = caught and 4.inv()
        store.setTransform2(TrackProperty.SCALE_X, base.scale[0] * k, TrackProperty.SCALE_Y, base.scale[1] * k, base.id)
        store.setTransform(TrackProperty.ROTATION_Z, z, base.id)
    }

    private fun place(delta: Offset) {
        base.parentToComp(base.position[0], base.position[1], tmp)
        var x = tmp[0] + delta.x / m.fit
        var y = tmp[1] + delta.y / m.fit
        // Encosta no centro do vídeo pelo meio do elemento, não pela âncora.
        val c = base.worldCorners
        val midX = (c[0] + c[2] + c[4] + c[6]) / 4f - tmp[0]
        val midY = (c[1] + c[3] + c[5] + c[7]) / 4f - tmp[1]
        val reach = 7 * density / m.fit
        val gx = m.compW / 2f; val gy = m.compH / 2f
        val onX = store.snapping && abs(x + midX - gx) < reach
        val onY = store.snapping && abs(y + midY - gy) < reach
        if (onX) x = gx - midX
        if (onY) y = gy - midY
        if (onX && caught and 1 == 0 || onY && caught and 2 == 0) tick()
        caught = (caught and 4) or (if (onX) 1 else 0) or (if (onY) 2 else 0)
        state.guideX = if (onX) gx else Float.NaN
        state.guideY = if (onY) gy else Float.NaN
        base.compToParent(x, y, tmp)
        store.setTransform2(TrackProperty.POSITION_X, tmp[0], TrackProperty.POSITION_Y, tmp[1], base.id)
    }

    fun finish() { if (open) { open = false; store.endGesture() } }
}
