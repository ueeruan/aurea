package com.aurea.aurea.cut

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.unit.dp
import com.aurea.aurea.R
import com.aurea.aurea.editor.drawShapePreset
import com.aurea.aurea.engine.LayerDetail
import com.aurea.aurea.engine.TrackProperty
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.LayerType
import kotlin.math.abs
import kotlin.math.cos
import kotlin.math.ln
import kotlin.math.exp
import kotlin.math.roundToInt
import kotlin.math.sin

// =============================================================================
//  AUREACUT · o painel aberto e os painéis do clipe escolhido.
// =============================================================================

@Composable
internal fun CutPanelHost(store: EditorStore, state: CutState, board: CutBoard) {
    val done = { leavePanel(store, state) }
    when (val panel = state.panel) {
        null -> Unit
        is CutPanel.Media -> CutMediaPanel(store, state, panel, done)
        CutPanel.Audio -> CutAudioPanel(store, state, done)
        CutPanel.Voice -> CutVoicePanel(store, done)
        is CutPanel.Text -> CutTextPanel(store, state, panel, done)
        CutPanel.Stickers -> CutStickerPanel(store, state, done)
        CutPanel.Captions -> CutCaptionsPanel(store, board, done)
        CutPanel.Ratio -> CutRatioPanel(store, done)
        CutPanel.Background -> CutBackgroundPanel(store, board, state, done)
        CutPanel.Project -> CutProjectPanel(store, state, done)
        CutPanel.Speed -> CutSpeedPanel(store, done)
        CutPanel.Volume -> CutVolumePanel(store, done)
        CutPanel.Animation -> CutAnimationPanel(store, done)
        CutPanel.Mask -> CutMaskPanel(store, done)
        CutPanel.Transform -> CutTransformPanel(store, done)
        CutPanel.Blend -> CutBlendPanel(store, done)
        CutPanel.ShapeColor -> CutShapePanel(store, done)
        is CutPanel.Effects -> CutEffectsPanel(store, state, panel, done)
        is CutPanel.EffectControls -> CutEffectControls(store, state, panel, done)
        is CutPanel.Filters -> CutFiltersPanel(store, panel.clip, done)
        is CutPanel.Adjust -> CutAdjustPanel(store, panel.clip, done)
        is CutPanel.Transition -> CutTransitionPanel(store, board, panel, done)
    }
}

private fun percent(v: Float) = "${v.roundToInt()}%"
private fun timesOf(v: Float) = if (abs(v - v.roundToInt()) < .005f) "${v.roundToInt()}×" else "%.2f×".format(java.util.Locale.ROOT, v)

// --- Velocidade ----------------------------------------------------------------------

private val curveNames = intArrayOf(R.string.ac_curve_flat, R.string.ac_curve_montage, R.string.ac_curve_hero, R.string.ac_curve_bullet, R.string.ac_curve_fast_in, R.string.ac_curve_fast_out, R.string.ac_curve_jump, R.string.ac_curve_smooth)

@Composable
private fun CutSpeedPanel(store: EditorStore, done: () -> Unit) {
    val d = store.detail ?: return
    val row = store.layers.firstOrNull { it.id == d.id } ?: return
    var tab by rememberSaveable(d.id) { mutableIntStateOf(if (d.speedAnimated || d.timeRemap) 1 else 0) }
    CutPanelFrame(stringResource(R.string.ac_tool_speed), "speed", done) {
        CutTabs(listOf(stringResource(R.string.ac_speed_normal), stringResource(R.string.ac_speed_curve)), tab, "cut.speed.tab") {
            tab = it
            if (it == 0 && (d.speedAnimated || d.timeRemap)) store.setSpeedMode(0)
        }
        CutPanelBody {
            if (tab == 0) {
                // A barra é logarítmica: 1× fica no meio do caminho entre 0,1× e 10×.
                val span = remember(d.id) { floatArrayOf(1f, 1f) }
                CutSlider(stringResource(R.string.ac_tool_speed), ln(d.speed.coerceIn(.1f, 10f)), ln(.1f)..ln(10f), "cut.speed.value", origin = 0f, default = 0f,
                    format = { timesOf(exp(it)) },
                    onStart = { span[0] = d.speed; span[1] = (row.endFrame - row.startFrame).toFloat(); store.beginGesture("velocidade") },
                    onEnd = { store.endGesture() }) { v -> store.cutSpeed(d.id, span[0], span[1].roundToInt(), exp(v)) }
                val presets = floatArrayOf(.25f, .5f, 1f, 1.5f, 2f, 4f, 8f)
                CutChips(presets.map(::timesOf), presets.indexOfFirst { abs(it - d.speed) < .01f }, "cut.speed.preset") {
                    store.cutSpeed(d.id, d.speed, row.endFrame - row.startFrame, presets[it])
                }
                CutNote(stringResource(R.string.ac_speed_length, CutModel.seconds(row.endFrame - row.startFrame, store.project.fps)))
            } else {
                CutChips(curveNames.map { stringResource(it) }, -1, "cut.speed.curve") { store.setSpeedMode(1); store.applySpeedCurve(it) }
                store.speedCurve?.takeIf { it.size > 8 && it[5].toInt() == 1 }?.let { CutSpeedGraph(store, it) } ?: CutNote(stringResource(R.string.ac_speed_curve_hint))
            }
            CutSwitchRow(stringResource(R.string.ac_keep_pitch), d.keepPitch, "cut.speed.pitch") { store.setKeepPitch(it) }
        }
    }
}

/** O gráfico da velocidade: arrastar um ponto muda, tocar na linha cria, segurar apaga. */
@Composable
private fun CutSpeedGraph(store: EditorStore, data: FloatArray) {
    val live by rememberUpdatedState(data)
    val label = stringResource(R.string.ac_speed_curve)
    fun y(v: Float, h: Float) = h / 2f - (ln(v.coerceIn(.1f, 10f)) / ln(10f)) * h / 2f * .9f
    fun speedAt(py: Float, h: Float) = exp((h / 2f - py) / (h / 2f * .9f) * ln(10f)).coerceIn(.1f, 10f)
    Canvas(Modifier.fillMaxWidth().padding(vertical = 8.dp).height(120.dp).clip(RoundedCornerShape(12.dp)).background(AureaColors.Chip).semantics { contentDescription = label }.testTag("cut.speed.graph")
        .pointerInput(store) {
            awaitEachGesture {
                val down = awaitFirstDown()
                down.consume()
                val v = live
                val from = v[2]; val length = (v[3] - v[2]).coerceAtLeast(1f)
                val samples = v[0].toInt(); val keys = v[1].toInt()
                fun px(t: Float) = (t - from) / length * size.width
                var index = (0 until keys).minByOrNull { k -> val o = 8 + samples + k * 3; abs(px(v[o]) - down.position.x) + abs(y(v[o + 1], size.height.toFloat()) - down.position.y) }
                    ?.takeIf { k -> val o = 8 + samples + k * 3; abs(px(v[o]) - down.position.x) < 24 * density && abs(y(v[o + 1], size.height.toFloat()) - down.position.y) < 34 * density } ?: -1
                val fresh = index < 0
                store.pause()
                store.beginGesture("curva de velocidade")
                if (fresh) index = store.speedKeyInsert((from + down.position.x / size.width * length).roundToInt())
                var moved = false
                val began = System.nanoTime()
                while (true) {
                    val change = awaitPointerEvent().changes.first()
                    if (!change.pressed) {
                        if (!moved && !fresh && index >= 0 && System.nanoTime() - began > 450_000_000L) store.speedKeyRemove(index)
                        break
                    }
                    if (!moved && (change.position - down.position).getDistance() < viewConfiguration.touchSlop) continue
                    moved = true
                    change.consume()
                    if (index >= 0) index = store.speedKeyMove(index, (from + change.position.x / size.width * length).roundToInt(), speedAt(change.position.y, size.height.toFloat()))
                }
                store.endGesture()
            }
        }) {
        val from = data[2]; val length = (data[3] - data[2]).coerceAtLeast(1f)
        val n = data[0].toInt(); val keys = data[1].toInt()
        drawLine(AureaColors.Hairline, Offset(0f, size.height / 2), Offset(size.width, size.height / 2), 1.dp.toPx())
        val path = Path()
        for (i in 0 until n) { val x = i / (n - 1f).coerceAtLeast(1f) * size.width; val yy = y(data[8 + i], size.height); if (i == 0) path.moveTo(x, yy) else path.lineTo(x, yy) }
        drawPath(path, AureaColors.Accent, style = Stroke(2.dp.toPx()))
        val head = (data[4] - from) / length * size.width
        if (head in 0f..size.width) drawLine(Color.White.copy(alpha = .7f), Offset(head, 0f), Offset(head, size.height), 1.dp.toPx())
        for (k in 0 until keys) { val o = 8 + n + k * 3; if (o + 1 < data.size) { val c = Offset((data[o] - from) / length * size.width, y(data[o + 1], size.height)); drawCircle(Color.White, 6.dp.toPx(), c); drawCircle(AureaColors.Accent, 4.dp.toPx(), c) } }
    }
    CutNote(stringResource(R.string.ac_speed_graph_hint))
}

// --- Volume --------------------------------------------------------------------------

@Composable
private fun CutVolumePanel(store: EditorStore, done: () -> Unit) {
    val d = store.detail ?: return
    val fps = store.project.fps.takeIf { it > 0f } ?: 30f
    val most = ((d.endFrame - d.startFrame) / fps).coerceIn(.1f, 10f)
    CutPanelFrame(stringResource(R.string.ac_tool_volume), "volume", done) {
        CutPanelBody {
            CutSlider(stringResource(R.string.ac_tool_volume), d.audioVolume * 100f, 0f..200f, "cut.volume.value", default = 100f, enabled = !d.audioMuted, format = ::percent,
                key = d.volumeAnimated && d.hasKeyAtPlayhead(TrackProperty.AUDIO_VOLUME), onKey = { store.toggleVolumeKeyframe() },
                onStart = { store.beginGesture("volume") }, onEnd = { store.endGesture() }) { store.setAudioVolume(it / 100f) }
            CutSlider(stringResource(R.string.ac_fade_in), d.audioFadeIn / fps, 0f..most, "cut.volume.in", default = 0f, format = { "%.1fs".format(java.util.Locale.ROOT, it) },
                onStart = { store.beginGesture("fade") }, onEnd = { store.endGesture() }) { store.setAudioFade(true, (it * fps).roundToInt()) }
            CutSlider(stringResource(R.string.ac_fade_out), d.audioFadeOut / fps, 0f..most, "cut.volume.out", default = 0f, format = { "%.1fs".format(java.util.Locale.ROOT, it) },
                onStart = { store.beginGesture("fade") }, onEnd = { store.endGesture() }) { store.setAudioFade(false, (it * fps).roundToInt()) }
            CutSlider(stringResource(R.string.ac_pan), d.audioPan * 100f, -100f..100f, "cut.volume.pan", origin = 0f, default = 0f,
                onStart = { store.beginGesture("balanço") }, onEnd = { store.endGesture() }) { store.setAudioPan(it / 100f) }
            CutSwitchRow(stringResource(R.string.ac_mute), d.audioMuted, "cut.volume.mute") { store.setAudioMuted(it) }
        }
    }
}

// --- Animação de entrada e saída --------------------------------------------------------

private val motionNames = intArrayOf(R.string.ac_none, R.string.ae_transition_dissolve, R.string.ae_transition_slide_up, R.string.ae_transition_slide_left, R.string.ae_transition_zoom, R.string.ae_transition_spin)

@Composable
private fun CutAnimationPanel(store: EditorStore, done: () -> Unit) {
    val d = store.detail ?: return
    val fps = store.project.fps.takeIf { it > 0f } ?: 30f
    var tab by rememberSaveable { mutableIntStateOf(0) }
    val out = tab == 1
    val type = if (out) d.transitionOut else d.transitionIn
    val frames = if (out) d.transitionOutFrames else d.transitionInFrames
    val most = ((d.endFrame - d.startFrame) / 2f / fps).coerceIn(.1f, 5f)
    fun show(length: Int) { store.pause(); store.seek(if (out) (d.endFrame - length).coerceAtLeast(d.startFrame) else d.startFrame); store.play() }
    CutPanelFrame(stringResource(R.string.ac_tool_animation), "animation", done) {
        CutTabs(listOf(stringResource(R.string.ac_animation_in), stringResource(R.string.ac_animation_out)), tab, "cut.animation.tab") { tab = it }
        CutPanelBody {
            Row(Modifier.fillMaxWidth().horizontalScroll(rememberScrollState()).padding(vertical = 8.dp), horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                motionNames.forEachIndexed { i, name ->
                    CutTile(stringResource(name), type == i, "cut.animation.$i", Modifier.width(66.dp), onClick = {
                        val length = if (frames > 0) frames else (fps * .5f).roundToInt()
                        store.setLayerTransition(d.id, out, i, length)
                        if (i != 0) show(length)
                    }) { CutMotionPicture(i, out) }
                }
            }
            if (type != 0) CutSlider(stringResource(R.string.ac_duration), frames / fps, .1f..most, "cut.animation.length", format = { "%.1fs".format(java.util.Locale.ROOT, it) },
                onStart = { store.beginGesture("duração") }, onEnd = { store.endGesture() }) { store.setLayerTransition(d.id, out, type, (it * fps).roundToInt().coerceAtLeast(1)) }
        }
    }
}

/** O desenho de cada movimento, em laço. */
@Composable
private fun CutMotionPicture(type: Int, out: Boolean) {
    var t by remember { mutableFloatStateOf(1f) }
    LaunchedEffect(type) {
        if (type == 0 || !android.animation.ValueAnimator.areAnimatorsEnabled()) return@LaunchedEffect
        var from = 0L
        while (true) androidx.compose.runtime.withFrameNanos { now -> if (from == 0L) from = now; t = (((now - from) / 1_000_000L) % 1500L / 700f).coerceAtMost(1f) }
    }
    if (type == 0) { CutGlyph(CutIcon.Close, AureaColors.Muted, 22.dp); return }
    Canvas(Modifier.size(38.dp)) {
        val e = 1f - (1f - t) * (1f - t) * (1f - t)
        val k = if (out) 1f - e else e
        val alpha = if (type == 1) k else 1f
        val dx = if (type == 3) (1f - k) * size.width else 0f
        val dy = if (type == 2) (1f - k) * size.height else 0f
        val s = if (type == 4 || type == 5) k.coerceAtLeast(.02f) else 1f
        drawContext.transform.apply { translate(dx, dy); scale(s, s, center); if (type == 5) rotate((1f - k) * -180f, center) }
        drawRoundRect(AureaColors.Accent.copy(alpha = alpha), Offset(size.width * .12f, size.height * .2f), androidx.compose.ui.geometry.Size(size.width * .76f, size.height * .6f), androidx.compose.ui.geometry.CornerRadius(5.dp.toPx()))
    }
}

// --- Máscara -------------------------------------------------------------------------

/** Forma do motor → desenho (preset de forma) e nome. */
private val maskShapes = listOf(
    Triple(0, 10, R.string.ac_mask_rect), Triple(1, 0, R.string.ac_mask_circle), Triple(8, 25, R.string.sh_shape_diamond), Triple(3, 4, R.string.sh_shape_triangle),
    Triple(4, 16, R.string.sh_shape_pentagon), Triple(5, 6, R.string.mask_hexagon), Triple(6, 15, R.string.sh_shape_octagon), Triple(7, 11, R.string.editor_estrela),
)

@Composable
private fun CutMaskPanel(store: EditorStore, done: () -> Unit) {
    val d = store.detail ?: return
    val mask = store.masks?.takeIf { it.layer == d.id }?.masks?.lastOrNull()
    fun props(op: Int = mask!!.op, inverted: Boolean = mask!!.inverted, feather: Float = mask!!.feather, grow: Float = mask!!.expansion, opacity: Float = mask!!.opacity) =
        store.setMaskProps(mask!!.id, op, inverted, feather, grow, opacity)
    CutPanelFrame(stringResource(R.string.ac_tool_mask), "mask", done, leading = {
        if (mask != null) CutHeadAction(stringResource(R.string.ac_remove), "cut.mask.remove") { store.deleteMask(mask.id) }
    }) {
        CutPanelBody {
            Row(Modifier.fillMaxWidth().horizontalScroll(rememberScrollState()).padding(vertical = 8.dp), horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                maskShapes.forEach { (id, picture, name) ->
                    CutTile(stringResource(name), false, "cut.mask.$id", Modifier.width(62.dp), onClick = {
                        // Uma máscara por clipe, como a pessoa espera: a forma nova troca a antiga no mesmo passo.
                        store.pause()
                        val mark = store.mergeUndo()
                        mask?.let { store.deleteMask(it.id) }
                        store.addMaskPreset(id)
                        store.maskEdit = null
                        // Só o retângulo acompanha a proporção do clipe: círculo nasce círculo.
                        if (id != 0) store.masks?.masks?.lastOrNull()?.let { m ->
                            val b = MaskBox.of(m)
                            if (b != null) { val side = minOf(b.width, b.height); store.transformMaskPoints(m.id, IntArray(0), b.scaled(side / b.width, side / b.height), true) }
                        }
                        store.mergeUndo(mark)
                    }) { Canvas(Modifier.size(34.dp)) { drawShapePreset(picture, AureaColors.Text) } }
                }
            }
            if (mask == null) CutNote(stringResource(R.string.ac_mask_hint)) else {
                CutSwitchRow(stringResource(R.string.ac_mask_invert), mask.inverted, "cut.mask.invert") { props(inverted = it) }
                CutSlider(stringResource(R.string.ac_mask_feather), mask.feather, 0f..300f, "cut.mask.feather", default = 0f, onStart = { store.beginGesture("máscara") }, onEnd = { store.endGesture() }) { props(feather = it) }
                CutMaskShape(store, d, mask)
                CutSlider(stringResource(R.string.ac_mask_grow), mask.expansion, -200f..200f, "cut.mask.grow", origin = 0f, default = 0f, onStart = { store.beginGesture("máscara") }, onEnd = { store.endGesture() }) { props(grow = it) }
                CutSlider(stringResource(R.string.ac_opacity), mask.opacity * 100f, 0f..100f, "cut.mask.opacity", default = 100f, format = ::percent,
                    onStart = { store.beginGesture("máscara") }, onEnd = { store.endGesture() }) { props(opacity = it / 100f) }
            }
        }
    }
}

/** O retângulo que envolve os pontos da máscara, no espaço do clipe. */
internal class MaskBox(val left: Float, val top: Float, val width: Float, val height: Float) {
    val cx get() = left + width / 2f
    val cy get() = top + height / 2f
    fun scaled(sx: Float, sy: Float) = floatArrayOf(sx, 0f, 0f, sy, cx * (1 - sx), cy * (1 - sy))

    companion object {
        fun of(mask: EditorStore.MaskPath): MaskBox? {
            if (mask.count == 0) return null
            val xs = (0 until mask.count).map { mask.points[it * 6] }
            val ys = (0 until mask.count).map { mask.points[it * 6 + 1] }
            return MaskBox(xs.min(), ys.min(), (xs.max() - xs.min()).coerceAtLeast(1f), (ys.max() - ys.min()).coerceAtLeast(1f))
        }
    }
}

/** Posição, tamanho e giro da máscara: o motor move os pontos; aqui só sai a diferença de cada passo. */
@Composable
private fun CutMaskShape(store: EditorStore, d: LayerDetail, mask: EditorStore.MaskPath) {
    val box = MaskBox.of(mask) ?: return
    val cx = box.cx; val cy = box.cy
    val w = com.aurea.aurea.editor.LayerGeometry.width(d).coerceAtLeast(1f)
    val h = com.aurea.aurea.editor.LayerGeometry.height(d).coerceAtLeast(1f)
    val width = box.width; val height = box.height
    // O primeiro passo do arrasto grava o desfazer; os outros só continuam.
    val opened = remember { booleanArrayOf(false) }
    fun apply(m: FloatArray) { store.transformMaskPoints(mask.id, IntArray(0), m, opened[0]); opened[0] = true }
    fun scaled(sx: Float, sy: Float) = box.scaled(sx, sy)
    val start = { opened[0] = false; store.beginGesture("máscara") }
    val end = { opened[0] = false; store.endGesture() }
    CutSlider(stringResource(R.string.ac_position_x), cx / w * 100f - 50f, -100f..100f, "cut.mask.x", origin = 0f, default = 0f, format = ::percent, onStart = start, onEnd = end) { apply(floatArrayOf(1f, 0f, 0f, 1f, (it + 50f) / 100f * w - cx, 0f)) }
    CutSlider(stringResource(R.string.ac_position_y), cy / h * 100f - 50f, -100f..100f, "cut.mask.y", origin = 0f, default = 0f, format = ::percent, onStart = start, onEnd = end) { apply(floatArrayOf(1f, 0f, 0f, 1f, 0f, (it + 50f) / 100f * h - cy)) }
    CutSlider(stringResource(R.string.ac_width), width / w * 100f, 2f..200f, "cut.mask.w", format = ::percent, onStart = start, onEnd = end) { apply(scaled(it / 100f * w / width, 1f)) }
    CutSlider(stringResource(R.string.ac_height), height / h * 100f, 2f..200f, "cut.mask.h", format = ::percent, onStart = start, onEnd = end) { apply(scaled(1f, it / 100f * h / height)) }
    var turned by remember(mask.id) { mutableFloatStateOf(0f) }
    CutSlider(stringResource(R.string.ac_rotation), turned, -180f..180f, "cut.mask.turn", origin = 0f, default = 0f, format = { "${it.roundToInt()}°" }, onStart = start, onEnd = end) {
        val a = Math.toRadians((it - turned).toDouble()); turned = it
        val c = cos(a).toFloat(); val s = sin(a).toFloat()
        apply(floatArrayOf(c, s, -s, c, cx - c * cx + s * cy, cy - s * cx - c * cy))
    }
}

// --- Posição, tamanho e giro ---------------------------------------------------------------

@Composable
private fun CutTransformPanel(store: EditorStore, done: () -> Unit) {
    val d = store.detail ?: return
    val id = d.id
    val w = store.project.width.toFloat().coerceAtLeast(1f); val h = store.project.height.toFloat().coerceAtLeast(1f)
    val start = { store.beginGesture("transformar") }
    val end = { store.endGesture() }
    fun key(vararg p: Int) = p.any(d::hasKeyAtPlayhead)
    fun fit(cover: Boolean) {
        val sw = com.aurea.aurea.editor.LayerGeometry.width(d).coerceAtLeast(1f); val sh = com.aurea.aurea.editor.LayerGeometry.height(d).coerceAtLeast(1f)
        val k = (if (cover) maxOf(w / sw, h / sh) else minOf(w / sw, h / sh))
        store.beginGesture("ajustar à tela")
        store.setTransform2(TrackProperty.SCALE_X, if (d.scale[0] < 0) -k else k, TrackProperty.SCALE_Y, if (d.scale[1] < 0) -k else k, id)
        store.setTransform(TrackProperty.ROTATION_Z, 0f, id)
        store.setTransform2(TrackProperty.POSITION_X, w / 2f, TrackProperty.POSITION_Y, h / 2f, id)
        store.endGesture()
    }
    CutPanelFrame(stringResource(R.string.ac_tool_transform), "transform", done) {
        CutPanelBody {
            Row(Modifier.fillMaxWidth().horizontalScroll(rememberScrollState()).padding(vertical = 6.dp), horizontalArrangement = Arrangement.spacedBy(8.dp), verticalAlignment = Alignment.CenterVertically) {
                CutButton(stringResource(R.string.ac_fit), "cut.transform.fit", strong = false, icon = CutIcon.Shrink) { fit(false) }
                CutButton(stringResource(R.string.ac_fill), "cut.transform.fill", strong = false, icon = CutIcon.Full) { fit(true) }
                CutButton(stringResource(R.string.ac_flip_h), "cut.transform.flipH", strong = false, icon = CutIcon.FlipH) { store.flipLayer(id, false) }
                CutButton(stringResource(R.string.ac_flip_v), "cut.transform.flipV", strong = false, icon = CutIcon.FlipV) { store.flipLayer(id, true) }
                CutButton("90°", "cut.transform.turn", strong = false, icon = CutIcon.Rotate) { store.setTransform(TrackProperty.ROTATION_Z, d.rotation[2] + 90f, id) }
            }
            CutSlider(stringResource(R.string.ac_scale), abs(d.scale[0]) * 100f, 1f..400f, "cut.transform.scale", default = 100f, typed = 1f..5000f, format = ::percent, key = key(TrackProperty.SCALE_X),
                onKey = { store.toggleTransformKeyframe(intArrayOf(TrackProperty.SCALE_X, TrackProperty.SCALE_Y)) }, onStart = start, onEnd = end) {
                val ratio = if (abs(d.scale[0]) > .0001f) d.scale[1] / d.scale[0] else 1f
                val x = if (d.scale[0] < 0) -it / 100f else it / 100f
                store.setTransform2(TrackProperty.SCALE_X, x, TrackProperty.SCALE_Y, x * ratio, id)
            }
            CutSlider(stringResource(R.string.ac_rotation), d.rotation[2], -180f..180f, "cut.transform.rotation", origin = 0f, default = 0f, typed = -3600f..3600f, format = { "${it.roundToInt()}°" }, key = key(TrackProperty.ROTATION_Z),
                onKey = { store.toggleTransformKeyframe(intArrayOf(TrackProperty.ROTATION_Z)) }, onStart = start, onEnd = end) { store.setTransform(TrackProperty.ROTATION_Z, it, id) }
            CutSlider(stringResource(R.string.ac_position_x), d.position[0] - w / 2f, -w..w, "cut.transform.x", origin = 0f, default = 0f, typed = -20000f..20000f, key = key(TrackProperty.POSITION_X),
                onKey = { store.toggleTransformKeyframe(intArrayOf(TrackProperty.POSITION_X, TrackProperty.POSITION_Y)) }, onStart = start, onEnd = end) { store.setTransform(TrackProperty.POSITION_X, it + w / 2f, id) }
            CutSlider(stringResource(R.string.ac_position_y), d.position[1] - h / 2f, -h..h, "cut.transform.y", origin = 0f, default = 0f, typed = -20000f..20000f, key = key(TrackProperty.POSITION_Y),
                onKey = { store.toggleTransformKeyframe(intArrayOf(TrackProperty.POSITION_X, TrackProperty.POSITION_Y)) }, onStart = start, onEnd = end) { store.setTransform(TrackProperty.POSITION_Y, it + h / 2f, id) }
        }
    }
}

// --- Opacidade e mistura ----------------------------------------------------------------

private val blends = listOf(
    0 to R.string.particular_blend_normal, 4 to R.string.pn_blend_screen, 3 to R.string.pn_blend_multiply, 5 to R.string.pn_blend_overlay, 11 to R.string.pn_blend_soft_light, 10 to R.string.pn_blend_hard_light,
    1 to R.string.pn_blend_add, 8 to R.string.pn_blend_color_dodge, 9 to R.string.pn_blend_color_burn, 7 to R.string.pn_blend_lighten, 6 to R.string.pn_blend_darken,
)

@Composable
private fun CutBlendPanel(store: EditorStore, done: () -> Unit) {
    val d = store.detail ?: return
    CutPanelFrame(stringResource(R.string.ac_tool_blend), "blend", done) {
        CutPanelBody {
            CutSlider(stringResource(R.string.ac_opacity), d.opacity * 100f, 0f..100f, "cut.blend.opacity", default = 100f, format = ::percent, key = d.hasKeyAtPlayhead(TrackProperty.OPACITY),
                onKey = { store.toggleTransformKeyframe(intArrayOf(TrackProperty.OPACITY)) }, onStart = { store.beginGesture("opacidade") }, onEnd = { store.endGesture() }) { store.setTransform(TrackProperty.OPACITY, it / 100f, d.id) }
            CutSection(stringResource(R.string.ac_blend_mode))
            CutChips(blends.map { stringResource(it.second) }, blends.indexOfFirst { it.first == d.blendMode }, "cut.blend.mode") { store.setBlendMode(blends[it].first, d.id) }
        }
    }
}

// --- Forma -----------------------------------------------------------------------------

@Composable
private fun CutShapePanel(store: EditorStore, done: () -> Unit) {
    val fill = store.shapeFill
    CutPanelFrame(stringResource(R.string.ac_tool_color), "shapeColor", done) {
        CutPanelBody {
            if (fill == null || fill.size < 7) CutNote(stringResource(R.string.ac_shape_no_color))
            else CutColorRow(stringResource(R.string.ac_tool_color), fill.copyOfRange(3, 7), "cut.shape.fill") { store.setShapeFill(it[0], it[1], it[2], it[3]) }
        }
    }
}
