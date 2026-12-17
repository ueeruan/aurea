package com.aurea.aurea.editor

import androidx.annotation.StringRes
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.absoluteOffset
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.size
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.runtime.snapshotFlow
import androidx.compose.runtime.withFrameNanos
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.drawscope.DrawScope
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.input.pointer.AwaitPointerEventScope
import androidx.compose.ui.input.pointer.PointerInputChange
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.CustomAccessibilityAction
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.customActions
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.stateDescription
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.drawText
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.rememberTextMeasurer
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.aurea.aurea.R
import com.aurea.aurea.editor.panels.EditorPanel
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import kotlinx.coroutines.flow.drop
import kotlinx.coroutines.flow.first
import kotlin.math.hypot
import kotlin.math.roundToInt

/**
 * CONTROLES NA TELA do Aurea Live2D: quadradinhos dos dois lados do personagem,
 * cada um com um ponto no meio e uma linha até a parte que ele mexe. Arrastar o
 * quadradinho (ou a própria parte, pela bolinha) mexe; dois toques centralizam. O
 * cabelo puxado com força balança e volta sozinho. Quais existem, onde cada parte
 * está e o que o dedo faz são do motor (Engine::query_character_pads e
 * character_pad_move); gêmeo iOS: CharacterPads.swift.
 */
internal object CharacterPads {
    const val HEADER = 2
    const val STRIDE = 8
    const val FLOATS = HEADER + 9 * STRIDE
    const val HAIR = 3
    /** "Controles na tela" (painel do personagem). */
    var on by mutableStateOf(true)
    /** O que está sob o dedo (CharacterPad); −1 = nada. */
    var held by mutableIntStateOf(-1)
    /** A última leitura do motor, na ordem dele. */
    var read by mutableStateOf(FloatArray(0))
        private set
    /** Há quadradinhos à mostra; separado de [read], que muda a cada quadro com o cabelo balançando. */
    var shown by mutableStateOf(false)
        private set

    fun put(v: FloatArray) {
        read = v
        shown = count > 0
    }

    val count get() = if (read.isEmpty()) 0 else read[0].toInt()
    fun at(i: Int, field: Int) = read[HEADER + i * STRIDE + field]
}

/** Na ordem de Engine::CharacterPad. */
@StringRes
private val PadNames = intArrayOf(
    R.string.l2d_pad_head, R.string.l2d_pad_gaze, R.string.l2d_part_mouth, R.string.l2d_part_hair, R.string.l2d_sway,
    R.string.l2d_arm_left, R.string.l2d_arm_right, R.string.l2d_leg_left, R.string.l2d_leg_right,
)

/** O dedo anda isto (a partir do ponto) para ir do meio à borda. */
private val PadTravel = 34.dp
private val PartTravel = 64.dp
private val PartReach = 22.dp
private val Glass = Color(0xD9181B22)
private val Wire = Color(0xF2FFFFFF)

internal fun characterPadsActive(store: EditorStore, ui: EditorUi): Boolean =
    CharacterPads.on && ui.panel == EditorPanel.Character && !ui.fullscreen && !store.rawPlayback && !store.sceneEditor &&
        store.selection.size == 1 && CharacterPads.shown

/** Onde a parte do quadradinho [i] está na tela, ou nulo. */
private fun partAt(store: EditorStore, m: StageMapper, i: Int): Offset? {
    val d = store.detail ?: return null
    val c = FloatArray(8)
    if (!m.valid || !LayerGeometry.corners(d, c)) return null
    val u = CharacterPads.at(i, 1)
    val v = CharacterPads.at(i, 2)
    val x = c[0] + u * (c[2] - c[0]) + v * (c[6] - c[0])
    val y = c[1] + u * (c[3] - c[1]) + v * (c[7] - c[1])
    return Offset(m.sx(x), m.sy(y))
}

/** A parte sob o dedo, pela bolinha dela; −1 = nenhuma. */
internal fun pickCharacterPart(store: EditorStore, m: StageMapper, x: Float, y: Float, reach: Float): Int {
    var best = -1
    var near = reach
    for (i in 0 until CharacterPads.count) {
        val p = partAt(store, m, i) ?: continue
        val d = hypot(p.x - x, p.y - y)
        if (d < near) { near = d; best = i }
    }
    return best
}

internal fun AwaitPointerEventScope.characterPartReach(): Float = PartReach.toPx()

/** Arrastar a parte direto no personagem. */
internal suspend fun AwaitPointerEventScope.characterPartGesture(store: EditorStore, down: PointerInputChange, index: Int) {
    val layer = store.primary ?: return
    padDrag(store, layer, down, index, PartTravel.toPx()) {}
}

/** Um arrasto de quadradinho. Devolve se houve movimento. */
private suspend fun AwaitPointerEventScope.padDrag(store: EditorStore, layer: Long, down: PointerInputChange, index: Int, travel: Float,
                                                  onStart: () -> Unit): Boolean {
    if (index !in 0 until CharacterPads.count) return false
    val pad = CharacterPads.at(index, 0).toInt()
    val fromX = CharacterPads.at(index, 4)
    val fromY = CharacterPads.at(index, 5)
    val slop = viewConfiguration.touchSlop * 0.4f
    down.consume()
    CharacterPads.held = pad
    var sent = false
    try {
        while (true) {
            val change = awaitPointerEvent().changes.firstOrNull { it.id == down.id } ?: break
            change.consume()
            if (!change.pressed) break
            val d = change.position - down.position
            if (!sent && d.getDistance() < slop) continue
            if (!sent) onStart()
            store.characterPad(layer, pad, (fromX + d.x / travel).coerceIn(-1f, 1f), (fromY + d.y / travel).coerceIn(-1f, 1f), if (sent) 1 else 0)
            sent = true
        }
    } finally {
        CharacterPads.held = -1
        if (sent) store.characterPad(layer, pad, 0f, 0f, 2)
    }
    return sent
}

/** Relê o motor só enquanto algo anda (dedo, cabelo, reprodução); parado, espera a próxima mudança. */
@Composable
private fun PadReader(store: EditorStore, layer: Long) {
    LaunchedEffect(store, layer) {
        val next = FloatArray(CharacterPads.FLOATS)
        while (true) {
            var still = 0
            while (still < 3) {
                withFrameNanos { }
                val ok = store.characterPads(layer, next)
                if (!ok) next.fill(0f)
                if (!next.contentEquals(CharacterPads.read)) {
                    CharacterPads.put(next.copyOf())
                    still = 0
                } else still++
                if (next[1] > 0.5f || store.playing) still = 0
            }
            snapshotFlow { listOf(store.rigRevision, store.curveRevision, store.playhead, store.playing, store.detail) }.drop(1).first()
        }
    }
    androidx.compose.runtime.DisposableEffect(layer) { onDispose { CharacterPads.put(FloatArray(0)); CharacterPads.held = -1 } }
}

@Composable
internal fun CharacterPadsStage(store: EditorStore, ui: EditorUi, m: StageMapper) {
    if (!CharacterPads.on || ui.panel != EditorPanel.Character || ui.fullscreen || store.selection.size != 1) return
    val layer = store.primary ?: return
    key(layer) { PadReader(store, layer) }
    if (!characterPadsActive(store, ui)) return
    BoxWithConstraints(Modifier.fillMaxSize().testTag("live2d.palco")) {
        val density = LocalDensity.current
        val count = CharacterPads.count
        val side = IntArray(count) { CharacterPads.at(it, 3).toInt() }
        val rows = maxOf(1, side.count { it == 0 }, side.count { it == 1 })
        val gap = 6.dp
        // O nome vai dentro do quadradinho; cabem todos na altura que sobrar.
        val box = ((maxHeight - gap * (rows + 1)) / rows).coerceIn(34.dp, 58.dp)
        val margin = 8.dp
        val centers = Array(count) { Offset.Zero }
        val corners = Array(count) { 0.dp to 0.dp }
        for (s in 0..1) {
            val mine = (0 until count).filter { side[it] == s }
            val step = if (mine.isEmpty()) 0.dp else ((maxHeight - gap) / mine.size).coerceAtMost(box + 26.dp)
            val top = (maxHeight - step * mine.size) / 2
            mine.forEachIndexed { k, i ->
                val x = if (s == 0) margin else maxWidth - margin - box
                val y = top + step * k + (step - box) / 2
                corners[i] = x to y
                with(density) { centers[i] = Offset((x + box / 2).toPx(), (y + box / 2).toPx()) }
            }
        }
        val accent = AureaColors.Accent
        Canvas(Modifier.fillMaxSize()) {
            StageView.zoom; StageView.panX; StageView.panY
            for (i in 0 until minOf(count, CharacterPads.count)) {
                val part = partAt(store, m, i) ?: continue
                drawWire(centers[i], box.toPx() / 2, side[i] == 0, part, CharacterPads.held == CharacterPads.at(i, 0).toInt(), accent)
            }
        }
        for (i in 0 until count) key(CharacterPads.at(i, 0).toInt()) {
            PadBox(store, layer, i, Modifier.absoluteOffset(corners[i].first, corners[i].second).size(box))
        }
    }
}

/** A linha que sai do quadradinho, faz a curva e termina na bolinha da parte. */
private fun DrawScope.drawWire(center: Offset, half: Float, left: Boolean, part: Offset, held: Boolean, accent: Color) {
    val from = Offset(center.x + (if (left) half else -half), center.y)
    val mid = (from.x + part.x) / 2
    val path = Path().apply { moveTo(from.x, from.y); cubicTo(mid, from.y, mid, part.y, part.x, part.y) }
    val w = (if (held) 2.4f else 1.6f).dp.toPx()
    drawPath(path, Color.Black.copy(alpha = 0.35f), style = Stroke(w + 2.dp.toPx(), cap = StrokeCap.Round))
    drawPath(path, if (held) accent else Wire.copy(alpha = 0.85f), style = Stroke(w, cap = StrokeCap.Round))
    val r = (if (held) 6f else 4.5f).dp.toPx()
    drawCircle(Color.Black.copy(alpha = 0.35f), r + 1.5.dp.toPx(), part)
    drawCircle(Wire, r, part)
    drawCircle(accent, r * 0.58f, part)
}

@Composable
private fun PadBox(store: EditorStore, layer: Long, index: Int, modifier: Modifier) {
    val pad = CharacterPads.at(index, 0).toInt()
    val label = stringResource(PadNames[pad.coerceIn(PadNames.indices)])
    val haptic = LocalHapticFeedback.current
    val now by rememberUpdatedState(index)
    val accent = AureaColors.Accent
    val measurer = rememberTextMeasurer()
    val small = AureaType.Base.merge(TextStyle(fontSize = 8.5.sp, fontWeight = FontWeight.W600, color = Wire.copy(alpha = 0.8f)))
    val x = CharacterPads.at(index, 4)
    val y = CharacterPads.at(index, 5)
    val keyed = CharacterPads.at(index, 6)
    val flat = CharacterPads.at(index, 7) > 0.5f
    val center = stringResource(R.string.l2d_pad_center)
    val left = stringResource(R.string.l2d_dir_left)
    val right = stringResource(R.string.l2d_dir_right)
    val up = stringResource(R.string.l2d_dir_up)
    val down = stringResource(R.string.l2d_dir_down)
    val state = "${(x * 100).roundToInt()}, ${(y * 100).roundToInt()}"
    fun put(toX: Float, toY: Float): Boolean {
        store.characterPad(layer, pad, toX.coerceIn(-1f, 1f), toY.coerceIn(-1f, 1f), 0)
        store.characterPad(layer, pad, 0f, 0f, 2)
        return true
    }
    fun step(dx: Float, dy: Float) = put(CharacterPads.at(now, 4) + dx, CharacterPads.at(now, 5) + dy)
    val sides = listOf(CustomAccessibilityAction(left) { step(-0.25f, 0f) }, CustomAccessibilityAction(right) { step(0.25f, 0f) })
    val ends = if (flat) emptyList() else listOf(CustomAccessibilityAction(up) { step(0f, -0.25f) }, CustomAccessibilityAction(down) { step(0f, 0.25f) })
    Canvas(
        modifier.testTag("live2d.palco.$pad")
            .semantics {
                contentDescription = label
                stateDescription = state
                customActions = sides + ends + CustomAccessibilityAction(center) { put(0f, 0f) }
            }
            .pointerInput(layer, pad) {
                var lastTap = 0L
                awaitEachGesture {
                    val first = awaitFirstDown(requireUnconsumed = false)
                    val moved = padDrag(store, layer, first, now, PadTravel.toPx()) { haptic.performHapticFeedback(HapticFeedbackType.TextHandleMove) }
                    if (moved) lastTap = 0L
                    else if (first.uptimeMillis - lastTap < viewConfiguration.doubleTapTimeoutMillis) {
                        lastTap = 0L
                        put(0f, 0f)
                    } else lastTap = first.uptimeMillis
                }
            },
    ) {
        val held = CharacterPads.held == pad
        val s = size.minDimension
        val round = CornerRadius(s * 0.26f)
        drawRoundRect(Glass, cornerRadius = round)
        drawRoundRect(if (held) accent else Wire.copy(alpha = 0.55f), style = Stroke((if (held) 2f else 1.2f).dp.toPx()), cornerRadius = round)
        // O nome fica no rodapé quando há espaço; a pista do ponto, no meio.
        val named = s >= 44.dp.toPx()
        val c = Offset(size.width / 2, size.height / 2 - if (named) 4.dp.toPx() else 0f)
        val reach = s * 0.27f
        val groove = Wire.copy(alpha = 0.18f)
        drawLine(groove, Offset(c.x - reach, c.y), Offset(c.x + reach, c.y), 1.5.dp.toPx(), StrokeCap.Round)
        if (!flat) drawLine(groove, Offset(c.x, c.y - reach), Offset(c.x, c.y + reach), 1.5.dp.toPx(), StrokeCap.Round)
        val dot = Offset(c.x + x.coerceIn(-1f, 1f) * reach, c.y + y.coerceIn(-1f, 1f) * reach)
        val r = s * (if (held) 0.15f else 0.125f)
        drawCircle(accent.copy(alpha = 0.28f), r * 1.65f, dot)
        drawCircle(accent, r, dot)
        drawCircle(Color.White, r * 0.42f, dot)
        if (named) {
            val text = measurer.measure(label, small, maxLines = 1, overflow = androidx.compose.ui.text.style.TextOverflow.Ellipsis,
                constraints = androidx.compose.ui.unit.Constraints(maxWidth = (s - 6.dp.toPx()).toInt().coerceAtLeast(1)))
            drawText(text, topLeft = Offset((size.width - text.size.width) / 2, size.height - text.size.height - 3.dp.toPx()))
        }
        if (keyed > 0.5f) {
            val k = Offset(size.width - 8.dp.toPx(), 8.dp.toPx())
            val q = 3.dp.toPx()
            val diamond = Path().apply { moveTo(k.x, k.y - q); lineTo(k.x + q, k.y); lineTo(k.x, k.y + q); lineTo(k.x - q, k.y); close() }
            if (keyed > 1.5f) drawPath(diamond, accent) else drawPath(diamond, accent, style = Stroke(1.dp.toPx()))
        }
    }
}
