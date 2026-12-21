package com.aurea.aurea.editor

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.drawscope.DrawScope
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.input.pointer.AwaitPointerEventScope
import androidx.compose.ui.input.pointer.PointerInputChange
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.liveRegion
import androidx.compose.ui.semantics.LiveRegionMode
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.aurea.aurea.R
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.LayerType
import kotlin.math.hypot
import kotlin.math.max
import kotlin.math.min

/**
 * OSSOS no palco (20/12/2026; nasceu como o "Rig 2D" da 0.0.2). O painel é o
 * [com.aurea.aurea.editor.panels.BonesPanel]; aqui só dedo e desenho. Par do
 * iOS: RigStage.swift.
 *
 *  - MONTAR (a prévia mostra o desenho parado):
 *      tocar no vazio = raiz nova (nada escolhido) ou junta nova ligada à
 *      escolhida (toques seguidos fazem a corrente); ARRASTAR no vazio = osso
 *      novo saindo da junta escolhida (ou raiz + osso) até onde o dedo sobe;
 *      tocar numa junta ou num osso escolhe (de novo = solta); arrastar a
 *      ponta gira e estica o osso (as de baixo vão junto); arrastar a raiz
 *      leva o esqueleto inteiro.
 *  - ANIMAR / PRENDER: arrastar a ponta posa no cabeçote (keyframe): a ponta
 *    de uma corrente dobra os ossos por IK, uma junta do meio gira por FK e a
 *    raiz anda. Arrastar o corpo de um osso leva a ponta dele.
 *
 * Cada gesto = UM passo de desfazer. Malha, pesos e pose são do motor.
 */
internal object RigStage {
    const val OFF = 0
    const val SETUP = 1
    const val ANIMATE = 2
    const val FLOATS = 5

    var mode by mutableIntStateOf(OFF)
    var layer by mutableLongStateOf(0L)
    /** Id da junta escolhida (−1 = nenhuma). O painel lê e escreve. */
    var selected by mutableIntStateOf(-1)
    var grabbed by mutableIntStateOf(-1)

    /** Abre o palco dos ossos na camada: Animar se já há osso; senão, Montar. */
    fun openFor(store: EditorStore, id: Long) {
        if (layer != id) selected = -1
        layer = id
        setMode(store, if (store.rigJoints(id, true).size >= 2 * FLOATS) ANIMATE else SETUP)
    }

    fun setMode(store: EditorStore, m: Int) {
        mode = m
        store.setRigSetupLayer(if (m == SETUP) layer else 0L)
    }

    fun close(store: EditorStore) {
        if (mode == OFF) return
        mode = OFF
        grabbed = -1
        store.setRigSetupLayer(0L)
    }
}

/** Camadas que aceitam ossos (o motor diz o mesmo: Engine rig_kind). */
internal fun rigLayerKind(kind: Int): Boolean =
    kind == LayerType.Image.kind || kind == LayerType.Text.kind || kind == LayerType.Shape.kind ||
        kind == LayerType.Null.kind || kind == LayerType.Group.kind

/** O palco está nos ossos da camada escolhida? */
internal fun rigActive(store: EditorStore): Boolean {
    if (RigStage.mode == RigStage.OFF || store.selection.size != 1 || store.primary != RigStage.layer) return false
    val d = store.detail ?: return false
    return d.id == RigStage.layer && rigLayerKind(d.kind) && !d.locked
}

private fun jointIndex(j: FloatArray, id: Int): Int {
    for (i in 0 until j.size / RigStage.FLOATS) if (j[i * RigStage.FLOATS].toInt() == id) return i
    return -1
}

private val BoneColor = Color(0xFFFFD166)
private val BoneEdge = Color(0xFF6B4E00)

internal fun DrawScope.drawRigOverlay(store: EditorStore, m: StageMapper) {
    store.rigRevision; store.playhead   // lidos aqui: editar ou andar o cabeçote redesenha
    val j = store.rigJoints(RigStage.layer, RigStage.mode == RigStage.SETUP)
    val n = j.size / RigStage.FLOATS
    val under = ShellColors.OutlineUnder
    val chosen = if (RigStage.grabbed >= 0) RigStage.grabbed else RigStage.selected
    // Osso = losango da junta pai até a ponta (largo perto do pai, fino na ponta).
    for (i in 0 until n) {
        val pi = jointIndex(j, j[i * RigStage.FLOATS + 1].toInt())
        if (pi < 0) continue
        val a = Offset(m.sx(j[pi * RigStage.FLOATS + 2]), m.sy(j[pi * RigStage.FLOATS + 3]))
        val b = Offset(m.sx(j[i * RigStage.FLOATS + 2]), m.sy(j[i * RigStage.FLOATS + 3]))
        val len = hypot(b.x - a.x, b.y - a.y)
        val on = j[i * RigStage.FLOATS].toInt() == chosen
        val fill = if (on) AureaColors.Accent else BoneColor
        if (len < 2f) continue
        val ux = (b.x - a.x) / len
        val uy = (b.y - a.y) / len
        val w = min(9.dp.toPx(), max(3.dp.toPx(), len * 0.14f))
        val k = Offset(a.x + ux * min(len * 0.2f, 18.dp.toPx()), a.y + uy * min(len * 0.2f, 18.dp.toPx()))
        val path = Path().apply {
            moveTo(a.x, a.y)
            lineTo(k.x - uy * w, k.y + ux * w)
            lineTo(b.x, b.y)
            lineTo(k.x + uy * w, k.y - ux * w)
            close()
        }
        drawPath(path, under, style = Stroke(3.dp.toPx()))
        drawPath(path, fill.copy(alpha = if (on) 0.95f else 0.8f))
        drawPath(path, BoneEdge.copy(alpha = 0.6f), style = Stroke(1.dp.toPx()))
    }
    for (i in 0 until n) {
        val id = j[i * RigStage.FLOATS].toInt()
        val c = Offset(m.sx(j[i * RigStage.FLOATS + 2]), m.sy(j[i * RigStage.FLOATS + 3]))
        val on = id == chosen
        val root = j[i * RigStage.FLOATS + 1] < 0f
        val r = (if (on) 8.dp else 6.dp).toPx()
        drawCircle(under, r + 1.5.dp.toPx(), c)
        drawCircle(if (on) AureaColors.Accent else Color.White, r, c)
        // Raiz: miolo escuro e um anel (é por ela que o esqueleto inteiro anda).
        if (root) {
            drawCircle(under, r * 0.4f, c)
            drawCircle(Color.White, r + 4.dp.toPx(), c, style = Stroke(1.5.dp.toPx()))
        }
        // Keyframe no cabeçote (Animar): anel amarelo.
        if (RigStage.mode != RigStage.SETUP && j[i * RigStage.FLOATS + 4] > 0.5f)
            drawCircle(BoneColor, r + (if (root) 7.dp else 4.dp).toPx(), c, style = Stroke(2.dp.toPx()))
    }
}

/** Junta sob o dedo (id), a mais próxima dentro de [reach]; −1 = nenhuma. */
private fun pickJoint(j: FloatArray, m: StageMapper, x: Float, y: Float, reach: Float): Int {
    var best = reach
    var hit = -1
    for (i in 0 until j.size / RigStage.FLOATS) {
        val d = hypot(x - m.sx(j[i * RigStage.FLOATS + 2]), y - m.sy(j[i * RigStage.FLOATS + 3]))
        if (d < best) { best = d; hit = j[i * RigStage.FLOATS].toInt() }
    }
    return hit
}

/** Osso sob o dedo (id da junta da ponta), pela distância ao segmento; −1 = nenhum. */
private fun pickBone(j: FloatArray, m: StageMapper, x: Float, y: Float, reach: Float): Int {
    var best = reach
    var hit = -1
    for (i in 0 until j.size / RigStage.FLOATS) {
        val pi = jointIndex(j, j[i * RigStage.FLOATS + 1].toInt())
        if (pi < 0) continue
        val ax = m.sx(j[pi * RigStage.FLOATS + 2]); val ay = m.sy(j[pi * RigStage.FLOATS + 3])
        val bx = m.sx(j[i * RigStage.FLOATS + 2]); val by = m.sy(j[i * RigStage.FLOATS + 3])
        val dx = bx - ax; val dy = by - ay
        val l2 = dx * dx + dy * dy
        val t = if (l2 > 1e-6f) (((x - ax) * dx + (y - ay) * dy) / l2).coerceIn(0f, 1f) else 0f
        val d = hypot(x - (ax + dx * t), y - (ay + dy * t))
        if (d < best) { best = d; hit = j[i * RigStage.FLOATS].toInt() }
    }
    return hit
}

/** Gesto nos ossos. Chamado com o primeiro toque; consome até o dedo subir. */
internal suspend fun AwaitPointerEventScope.rigGesture(store: EditorStore, m: StageMapper, down: PointerInputChange) {
    val layer = RigStage.layer
    val setup = RigStage.mode == RigStage.SETUP
    val j = store.rigJoints(layer, setup)
    // 22 dp: com 28 o toque para a próxima junta da corrente caía na anterior.
    val joint = if (m.valid) pickJoint(j, m, down.position.x, down.position.y, 22.dp.toPx()) else -1
    val bone = if (joint < 0 && m.valid) pickBone(j, m, down.position.x, down.position.y, 14.dp.toPx()) else -1
    // Arrastar o corpo de um osso leva a ponta dele pelo mesmo tanto.
    val grabbedId = if (joint >= 0) joint else bone
    val gi = jointIndex(j, grabbedId)
    val tipX = if (gi >= 0) j[gi * RigStage.FLOATS + 2] else 0f
    val tipY = if (gi >= 0) j[gi * RigStage.FLOATS + 3] else 0f
    val slop = 8.dp.toPx()
    down.consume()
    var moved = false
    var sent = false
    var created = -1   // Montar, arrasto no vazio: a junta da ponta do osso novo
    RigStage.grabbed = grabbedId
    try {
        while (true) {
            val e = awaitPointerEvent()
            val ch = e.changes.firstOrNull { it.id == down.id } ?: break
            ch.consume()
            if (!ch.pressed) break
            if (!moved && hypot(ch.position.x - down.position.x, ch.position.y - down.position.y) < slop) continue
            moved = true
            if (!m.valid) continue
            val x = m.cx(ch.position.x)
            val y = m.cy(ch.position.y)
            if (grabbedId >= 0) {
                val tx = tipX + (x - m.cx(down.position.x))
                val ty = tipY + (y - m.cy(down.position.y))
                if (setup) store.rigMoveJointTree(layer, grabbedId, tx, ty, sent) else store.rigPoseJoint(layer, grabbedId, tx, ty, sent)
                sent = true
                continue
            }
            if (!setup) continue
            // Montar: osso novo do escolhido (ou de uma raiz nova onde o dedo desceu) até o dedo.
            if (created < 0) {
                var parent = if (RigStage.selected >= 0 && jointIndex(j, RigStage.selected) >= 0) RigStage.selected else -1
                if (parent < 0) {
                    parent = store.rigAddJoint(layer, -1, m.cx(down.position.x), m.cy(down.position.y), false)
                    sent = parent >= 0
                    if (parent < 0) continue
                }
                created = store.rigAddJoint(layer, parent, x, y, sent)
                if (created < 0) continue
                sent = true
                RigStage.grabbed = created
            } else {
                store.rigMoveJointTree(layer, created, x, y, true)
            }
        }
    } finally {
        RigStage.grabbed = -1
    }
    if (sent) {
        RigStage.selected = if (created >= 0) created else grabbedId
        store.rigGestureEnd()
        return
    }
    if (moved || !m.valid) return
    // Toque: junta/osso = escolhe (de novo = solta); vazio no Montar = junta nova.
    if (grabbedId >= 0) {
        RigStage.selected = if (RigStage.selected == grabbedId) -1 else grabbedId
        return
    }
    if (setup) {
        val parent = if (RigStage.selected >= 0 && jointIndex(j, RigStage.selected) >= 0) RigStage.selected else -1
        val id = store.rigAddJoint(layer, parent, m.cx(down.position.x), m.cy(down.position.y), false)
        if (id >= 0) RigStage.selected = id
        store.rigGestureEnd()
    } else {
        RigStage.selected = -1
    }
}

/** A dica do modo em cima da prévia (os comandos moram no painel Ossos). */
@Composable
internal fun RigModeBar(store: EditorStore, modifier: Modifier) {
    if (RigStage.mode == RigStage.OFF) return
    val active = rigActive(store)
    // Trocou de camada, travou ou apagou: o modo fecha (e a prévia volta a deformar).
    LaunchedEffect(active) { if (!active) RigStage.close(store) }
    DisposableEffect(Unit) { onDispose { RigStage.close(store) } }
    if (!active) return
    val hint = stringResource(if (RigStage.mode == RigStage.SETUP) R.string.bones2d_hint_setup else R.string.bones2d_hint_animate)
    Text(
        hint,
        maxLines = 2,
        style = AureaType.Base.merge(TextStyle(fontSize = 11.sp, fontWeight = FontWeight.W600, color = Color.White)),
        modifier = modifier
            .testTag("bones.stage.hint")
            .semantics { liveRegion = LiveRegionMode.Polite }
            .clip(RoundedCornerShape(6.dp))
            .background(ShellColors.OutlineUnder)
            .padding(horizontal = 8.dp, vertical = 3.dp),
    )
}
