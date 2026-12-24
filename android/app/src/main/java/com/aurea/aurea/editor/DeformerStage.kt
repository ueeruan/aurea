package com.aurea.aurea.editor

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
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
import androidx.compose.ui.semantics.ProgressBarRangeInfo
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.progressBarRangeInfo
import androidx.compose.ui.semantics.role
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.setProgress
import androidx.compose.ui.semantics.stateDescription
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.aurea.aurea.R
import com.aurea.aurea.editor.panels.ChipRow
import com.aurea.aurea.editor.panels.KitChip
import com.aurea.aurea.editor.panels.KitHint
import com.aurea.aurea.editor.panels.KitTitle
import com.aurea.aurea.editor.panels.ScrollTabs
import com.aurea.aurea.editor.panels.ToggleLine
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.ds.KeyframeLook
import com.aurea.aurea.ui.ds.PropertyRow
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.tocavel
import kotlin.math.abs
import kotlin.math.hypot
import kotlin.math.roundToInt

/**
 * 1.2.0 (F9) — DEFORMADORES estilo Live2D no palco e no cartão do efeito
 * (aurea.rig.deformers). O motor guarda e resolve tudo (Engine::query_deformers
 * / deformer_edit; effects/Deformers.hpp): a árvore de warps (pai → filho), as
 * keyforms ligadas a parâmetros, os parâmetros (o ÚNICO keyframe do rig) e os
 * pêndulos. Aqui só dedo, desenho e controles; o iOS tem o mesmo cartão
 * (DeformerStage.swift).
 *
 * Palco: com "Editar grade" ligado, as grades visíveis aparecem sobre a
 * camada; a do deformador escolhido tem os pontos. Arrastar um ponto dobra a
 * camada (a forma vai para a keyform do valor atual do parâmetro ligado);
 * arrastar dentro da grade (fora dos pontos) move a grade inteira; tocar num
 * ponto de outra grade escolhe aquele deformador. Cada arrasto = um passo de
 * desfazer.
 */
internal object Deformer {
    // Engine.hpp: kDeformerHeader / ParamFloats / PendulumFloats / NodeFloats.
    const val HEADER = 8
    const val PARAM = 8
    const val PEND = 6
    const val NODE = 16
    const val MAX_PARAMS = 8

    // Engine::DeformerOp.
    const val ADD = 0
    const val DELETE = 1
    const val SET_PARENT = 2
    const val SET_GRID = 3
    const val SET_BOX = 4
    const val MOVE_POINT = 5
    const val MOVE_ALL = 6
    const val RESET_SHAPE = 7
    const val LINK = 8
    const val ADD_KEY = 9
    const val DELETE_KEY = 10
    const val SET_VISIBLE = 11
    const val ADD_PARAM = 12
    const val DELETE_PARAM = 13
    const val SET_PARAM_VALUE = 14
    const val SET_PARAM_RANGE = 15
    const val TOGGLE_PARAM_KEY = 16
    const val ADD_PENDULUM = 17
    const val DELETE_PENDULUM = 18
    const val SET_PENDULUM = 19
    const val TEMPLATE = 20

    // Campos de SET_PENDULUM.
    const val PEND_ON = 0
    const val PEND_INPUT = 1
    const val PEND_OUTPUT = 2
    const val PEND_DURATION = 3
    const val PEND_REACTION = 4
    const val PEND_DAMPING = 5
}

/** Leitura da consulta do motor (layout no Engine.hpp). */
internal class DeformerInfo(private val raw: FloatArray) {
    class Node(
        val index: Int, val parent: Int, val cols: Int, val rows: Int,
        val x0: Float, val y0: Float, val x1: Float, val y1: Float,
        val paramA: Int, val paramB: Int, val visible: Boolean, val keyHere: Int, val depth: Int,
        /** Pontos (u, v) como aparecem, linha a linha. */
        val points: FloatArray,
        /** Pares (a, b) das keyforms. */
        val keys: FloatArray,
    ) {
        val count get() = (cols + 1) * (rows + 1)
        val keyCount get() = keys.size / 2
    }

    val ok = raw.size >= Deformer.HEADER && raw[0] > 0.5f
    val nodes: List<Node>
    val pendulums: Int = if (ok) raw[3].toInt() else 0
    private val pendBase = Deformer.HEADER + Deformer.MAX_PARAMS * Deformer.PARAM

    init {
        val list = ArrayList<Node>()
        if (ok) {
            val n = raw[1].toInt()
            var o = pendBase + pendulums * Deformer.PEND
            for (i in 0 until n) {
                if (o + Deformer.NODE > raw.size) break
                val cols = raw[o + 1].toInt(); val rows = raw[o + 2].toInt(); val keys = raw[o + 9].toInt()
                val pts = (cols + 1) * (rows + 1)
                val start = o + Deformer.NODE
                if (start + pts * 2 + keys * 2 > raw.size) break
                list += Node(
                    i, raw[o].toInt(), cols, rows, raw[o + 3], raw[o + 4], raw[o + 5], raw[o + 6],
                    raw[o + 7].toInt(), raw[o + 8].toInt(), raw[o + 10] > 0.5f, raw[o + 11].toInt(), raw[o + 12].toInt(),
                    raw.copyOfRange(start, start + pts * 2), raw.copyOfRange(start + pts * 2, start + pts * 2 + keys * 2),
                )
                o = start + pts * 2 + keys * 2
            }
        }
        nodes = list
    }

    private fun p(i: Int) = Deformer.HEADER + i * Deformer.PARAM
    fun paramUsed(i: Int) = ok && i in 0 until Deformer.MAX_PARAMS && raw[p(i)] > 0.5f
    fun params(): List<Int> = (0 until Deformer.MAX_PARAMS).filter { paramUsed(it) }
    fun paramMin(i: Int) = raw[p(i) + 1]
    fun paramMax(i: Int) = raw[p(i) + 2]
    fun paramDefault(i: Int) = raw[p(i) + 3]
    fun paramKeyed(i: Int) = raw[p(i) + 4]
    fun paramEffective(i: Int) = raw[p(i) + 5]
    fun paramKeyHere(i: Int) = raw[p(i) + 6] > 0.5f
    fun paramAnimated(i: Int) = raw[p(i) + 7] > 0.5f

    private fun q(i: Int) = pendBase + i * Deformer.PEND
    fun pendOn(i: Int) = raw[q(i)] > 0.5f
    fun pendInput(i: Int) = raw[q(i) + 1].toInt()
    fun pendOutput(i: Int) = raw[q(i) + 2].toInt()
    fun pendDuration(i: Int) = raw[q(i) + 3]
    fun pendReaction(i: Int) = raw[q(i) + 4]
    fun pendDamping(i: Int) = raw[q(i) + 5]

    /** Os nós na ordem da árvore (pai antes dos filhos), como o painel do Live2D. */
    fun treeOrder(): List<Node> {
        val out = ArrayList<Node>()
        fun visit(parent: Int, guard: Int) {
            if (guard > nodes.size) return
            nodes.filter { it.parent == parent }.forEach { out += it; visit(it.index, guard + 1) }
        }
        visit(-1, 0)
        nodes.filter { it !in out }.forEach { out += it }   // proteção: nada some da lista
        return out
    }
}

internal object DeformerStage {
    var layer by mutableLongStateOf(0L)
    var effect by mutableIntStateOf(-1)
    var editing by mutableStateOf(false)
    /** Deformador escolhido (−1 = o primeiro). */
    var selected by mutableIntStateOf(-1)
    /** Aba do cartão: 0 deformadores, 1 parâmetros, 2 pêndulo. */
    var tab by mutableIntStateOf(0)
    var param by mutableIntStateOf(-1)
    var pendulum by mutableIntStateOf(-1)

    fun open(layerId: Long, effectId: Int) {
        if (layer != layerId || effect != effectId) { selected = -1; editing = true; param = -1; pendulum = -1 }
        layer = layerId
        effect = effectId
    }

    fun close(effectId: Int) {
        if (effect != effectId) return
        effect = -1
        editing = false
        selected = -1
    }
}

/** O palco está nas grades do efeito aberto na camada escolhida? */
internal fun deformerActive(store: EditorStore): Boolean {
    if (!DeformerStage.editing || DeformerStage.effect < 0 || store.selection.size != 1 || store.primary != DeformerStage.layer) return false
    val d = store.detail ?: return false
    return d.id == DeformerStage.layer && !d.locked
}

private fun deformerCorners(store: EditorStore): FloatArray? {
    val d = store.detail ?: return null
    val c = FloatArray(8)
    return if (LayerGeometry.corners(d, c)) c else null
}

private fun dUvToComp(c: FloatArray, u: Float, v: Float, out: FloatArray) {
    out[0] = c[0] + u * (c[2] - c[0]) + v * (c[6] - c[0])
    out[1] = c[1] + u * (c[3] - c[1]) + v * (c[7] - c[1])
}

private fun dCompToUv(c: FloatArray, x: Float, y: Float, out: FloatArray): Boolean {
    val ax = c[2] - c[0]; val ay = c[3] - c[1]
    val bx = c[6] - c[0]; val by = c[7] - c[1]
    val det = ax * by - ay * bx
    if (abs(det) < 1e-6f) return false
    val px = x - c[0]; val py = y - c[1]
    out[0] = (px * by - py * bx) / det
    out[1] = (ax * py - ay * px) / det
    return true
}

private val GridInk = Color(0xFF7FE3FF)
private val GridFaint = Color(0x997FE3FF)

/** O deformador escolhido de fato (o primeiro quando nada foi escolhido). */
private fun chosen(info: DeformerInfo): DeformerInfo.Node? =
    info.nodes.firstOrNull { it.index == DeformerStage.selected } ?: info.nodes.firstOrNull()

internal fun DrawScope.drawDeformerOverlay(store: EditorStore, m: StageMapper) {
    store.rigRevision; store.playhead   // editar ou andar o cabeçote redesenha
    val info = DeformerInfo(store.deformers(DeformerStage.layer, DeformerStage.effect))
    val c = deformerCorners(store) ?: return
    if (!info.ok) return
    val sel = chosen(info)
    val p = FloatArray(2)
    fun at(n: DeformerInfo.Node, k: Int): Offset {
        dUvToComp(c, n.points[k * 2], n.points[k * 2 + 1], p)
        return Offset(m.sx(p[0]), m.sy(p[1]))
    }
    val under = ShellColors.OutlineUnder
    for (n in info.nodes) {
        if (!n.visible && n.index != sel?.index) continue
        val path = Path()
        for (r in 0..n.rows) for (col in 0..n.cols) {
            val k = r * (n.cols + 1) + col
            val a = at(n, k)
            if (col < n.cols) { val b = at(n, k + 1); path.moveTo(a.x, a.y); path.lineTo(b.x, b.y) }
            if (r < n.rows) { val b = at(n, k + n.cols + 1); path.moveTo(a.x, a.y); path.lineTo(b.x, b.y) }
        }
        val mine = n.index == sel?.index
        drawPath(path, under, style = Stroke((if (mine) 3.5f else 2.5f).dp.toPx()))
        drawPath(path, if (mine) GridInk else GridFaint, style = Stroke((if (mine) 1.5f else 1f).dp.toPx()))
    }
    val s = sel ?: return
    val r = 5.dp.toPx()
    for (k in 0 until s.count) {
        val o = at(s, k)
        drawCircle(under, r + 1.5.dp.toPx(), o)
        drawCircle(Color.White, r, o)
    }
    // Keyform no valor atual: anel de destaque no centro da grade.
    if (s.keyHere >= 0) drawCircle(AureaColors.Keyframe, r + 6.dp.toPx(), at(s, s.count / 2), style = Stroke(2.dp.toPx()))
}

/** Gesto nas grades. Chamado com o primeiro toque; consome até o dedo subir. */
internal suspend fun AwaitPointerEventScope.deformerGesture(store: EditorStore, m: StageMapper, down: PointerInputChange) {
    val layer = DeformerStage.layer
    val effect = DeformerStage.effect
    val info = DeformerInfo(store.deformers(layer, effect))
    val c = deformerCorners(store)
    down.consume()
    if (!info.ok || c == null || !m.valid) {
        while (true) { val e = awaitPointerEvent(); val ch = e.changes.firstOrNull { it.id == down.id } ?: break; ch.consume(); if (!ch.pressed) break }
        return
    }
    val p = FloatArray(2)
    fun screen(n: DeformerInfo.Node, k: Int): Offset {
        dUvToComp(c, n.points[k * 2], n.points[k * 2 + 1], p)
        return Offset(m.sx(p[0]), m.sy(p[1]))
    }
    val reach = 26.dp.toPx()
    val sel = chosen(info)
    // Ponto do escolhido mais perto; senão, ponto de outra grade visível (toque = escolhe ela).
    var hit = -1
    var best = reach
    if (sel != null) for (k in 0 until sel.count) {
        val d = hypot(down.position.x - screen(sel, k).x, down.position.y - screen(sel, k).y)
        if (d < best) { best = d; hit = k }
    }
    var other: DeformerInfo.Node? = null
    if (hit < 0) {
        var b2 = reach
        for (n in info.nodes) {
            if (n === sel || !n.visible) continue
            for (k in 0 until n.count) {
                val d = hypot(down.position.x - screen(n, k).x, down.position.y - screen(n, k).y)
                if (d < b2) { b2 = d; other = n }
            }
        }
    }
    // Dentro da grade escolhida (caixa dos pontos na tela): arrastar move a grade inteira.
    var inside = false
    if (hit < 0 && other == null && sel != null) {
        var minX = Float.MAX_VALUE; var minY = Float.MAX_VALUE; var maxX = -Float.MAX_VALUE; var maxY = -Float.MAX_VALUE
        for (k in 0 until sel.count) {
            val o = screen(sel, k)
            minX = minOf(minX, o.x); maxX = maxOf(maxX, o.x); minY = minOf(minY, o.y); maxY = maxOf(maxY, o.y)
        }
        inside = down.position.x in minX..maxX && down.position.y in minY..maxY
    }
    val slop = 6.dp.toPx()
    var moved = false
    var sent = false
    val uv = FloatArray(2)
    val last = FloatArray(2)
    dCompToUv(c, m.cx(down.position.x), m.cy(down.position.y), last)
    while (true) {
        val e = awaitPointerEvent()
        val ch = e.changes.firstOrNull { it.id == down.id } ?: break
        ch.consume()
        if (!ch.pressed) break
        if (!moved && hypot(ch.position.x - down.position.x, ch.position.y - down.position.y) < slop) continue
        moved = true
        if (sel == null || !dCompToUv(c, m.cx(ch.position.x), m.cy(ch.position.y), uv)) continue
        if (hit >= 0) {
            if (store.deformerEdit(layer, effect, Deformer.MOVE_POINT, sel.index, hit, floatArrayOf(uv[0], uv[1]), sent) >= 0) sent = true
        } else if (inside) {
            val du = uv[0] - last[0]; val dv = uv[1] - last[1]
            if (store.deformerEdit(layer, effect, Deformer.MOVE_ALL, sel.index, 0, floatArrayOf(du, dv), sent) >= 0) sent = true
            last[0] = uv[0]; last[1] = uv[1]
        }
    }
    if (sent) {
        if (sel != null) DeformerStage.selected = sel.index
        store.rigGestureEnd()
        return
    }
    if (!moved && other != null) DeformerStage.selected = other.index
}

private fun fmt(v: Float, digits: Int): String =
    if (digits == 0) v.roundToInt().toString() else String.format(java.util.Locale.ROOT, "%.${digits}f", v)

/** Régua com faixa, keyframe e o que o leitor de tela precisa. `onValue(v, continuing)`. */
@Composable
private fun DeformerSlider(
    label: String, value: Float, min: Float, max: Float, digits: Int, tag: String,
    onValue: (Float, Boolean) -> Unit, onEnd: () -> Unit,
    keyframe: KeyframeLook = KeyframeLook.None, onKey: () -> Unit = {}, enabled: Boolean = true,
) {
    var dragging by remember { mutableStateOf(false) }
    PropertyRow(
        label = label,
        value = value,
        unitsPerDp = (max - min) / 180f,
        min = min,
        max = max,
        format = { fmt(it, digits) },
        selected = keyframe != KeyframeLook.None,
        onSelect = onKey,
        onGestureStart = { dragging = false },
        onValue = { v -> onValue(v.coerceIn(min, max), dragging); dragging = true },
        onGestureEnd = { if (dragging) onEnd(); dragging = false },
        onTapValue = {},
        modifier = Modifier.testTag(tag).semantics {
            contentDescription = label
            stateDescription = fmt(value, digits)
            progressBarRangeInfo = ProgressBarRangeInfo(value.coerceIn(min, max), min..max)
            setProgress { next -> onValue(next.coerceIn(min, max), false); onEnd(); true }
        },
        keyframe = keyframe,
        enabled = enabled,
    )
}

/** Diálogo de nome (deformador ou parâmetro). */
@Composable
private fun RenameDialog(initial: String, tag: String, onSave: (String) -> Unit, onDismiss: () -> Unit) {
    var text by remember { mutableStateOf(initial) }
    AlertDialog(
        onDismissRequest = onDismiss,
        title = { Text(stringResource(R.string.deformer_rename)) },
        text = { OutlinedTextField(text, { text = it.take(64) }, singleLine = true, modifier = Modifier.testTag(tag)) },
        confirmButton = { TextButton(onClick = { onSave(text) }) { Text(stringResource(R.string.common_save)) } },
        dismissButton = { TextButton(onClick = onDismiss) { Text(stringResource(R.string.common_cancel)) } },
    )
}

/**
 * Cartão do efeito: "Editar grade" liga o palco; abas Deformadores (árvore,
 * grade, parâmetro ligado, keyforms), Parâmetros e Pêndulo.
 */
@Composable
internal fun DeformerCardTools(store: EditorStore, effectId: Int) {
    val layer = store.primary ?: return
    androidx.compose.runtime.DisposableEffect(layer, effectId) {
        DeformerStage.open(layer, effectId)
        onDispose { DeformerStage.close(effectId) }
    }
    val revision = store.rigRevision
    val info = remember(layer, effectId, revision, store.curveRevision, store.panelPlayhead) {
        DeformerInfo(store.deformers(layer, effectId))
    }
    val locked = store.detail?.locked == true
    val editing = DeformerStage.editing && DeformerStage.effect == effectId && DeformerStage.layer == layer
    Column(Modifier.fillMaxWidth().padding(bottom = 6.dp)) {
        KitHint(stringResource(R.string.deformer_hint))
        val editLabel = stringResource(if (editing) R.string.puppet_done else R.string.deformer_edit)
        Box(
            Modifier
                .padding(top = 6.dp)
                .heightIn(min = 36.dp)
                .clip(RoundedCornerShape(8.dp))
                .background(if (editing) AureaColors.Accent else AureaColors.Chip)
                .testTag("deformer.edit")
                .semantics { role = Role.Button; contentDescription = editLabel }
                .tocavel(haptic = true, onClick = { DeformerStage.editing = !editing })
                .padding(horizontal = 12.dp, vertical = 8.dp),
        ) {
            Text(editLabel, style = AureaType.Base.merge(TextStyle(fontSize = 12.sp, fontWeight = FontWeight.W600,
                color = if (editing) Color.Black else AureaColors.Text)))
        }
        if (!info.ok) return@Column
        val tabs = listOf(stringResource(R.string.deformer_tab_tree), stringResource(R.string.deformer_tab_params),
            stringResource(R.string.deformer_tab_physics))
        ScrollTabs(tabs, DeformerStage.tab, onSelect = { DeformerStage.tab = it }, modifier = Modifier.testTag("deformer.tabs"))
        when (DeformerStage.tab) {
            0 -> TreeTab(store, layer, effectId, info, locked)
            1 -> ParamsTab(store, layer, effectId, info, locked)
            else -> PendulumTab(store, layer, effectId, info, locked)
        }
    }
}

@Composable
private fun TreeTab(store: EditorStore, layer: Long, effect: Int, info: DeformerInfo, locked: Boolean) {
    val names = remember(layer, effect, store.rigRevision) { store.deformerNames(layer, effect, 0) }
    val paramNames = remember(layer, effect, store.rigRevision) { store.deformerNames(layer, effect, 1) }
    val full = stringResource(R.string.deformer_full)
    val newName = stringResource(R.string.deformer_name, info.nodes.size + 1)
    fun add(parent: Int) {
        val i = store.deformerEdit(layer, effect, Deformer.ADD, 0, parent)
        if (i == -2) store.showToast(full)
        if (i >= 0) {
            store.deformerRename(layer, effect, 0, i, newName)
            DeformerStage.selected = i
            DeformerStage.editing = true
        }
    }
    if (info.nodes.isEmpty()) {
        KitHint(stringResource(R.string.deformer_empty_hint))
        if (!locked) ChipRow {
            KitChip(stringResource(R.string.deformer_template), on = false, modifier = Modifier.testTag("deformer.template")) {
                if (store.deformerEdit(layer, effect, Deformer.TEMPLATE, 0) >= 0) { DeformerStage.selected = 1; DeformerStage.editing = true }
            }
            KitChip(stringResource(R.string.deformer_add), on = false, modifier = Modifier.testTag("deformer.add")) { add(-1) }
        }
        return
    }
    val sel = chosen(info) ?: return
    // Árvore (pai → filhos recuados), olho para mostrar/ocultar a grade.
    Column(Modifier.fillMaxWidth().testTag("deformer.tree")) {
        info.treeOrder().forEach { n ->
            val on = n.index == sel.index
            val name = names.getOrNull(n.index) ?: ""
            Row(
                Modifier
                    .fillMaxWidth()
                    .heightIn(min = 44.dp)
                    .clip(RoundedCornerShape(8.dp))
                    .background(if (on) AureaColors.AccentDim else Color.Transparent)
                    .testTag("deformer.node.${n.index}")
                    .semantics(mergeDescendants = true) { role = Role.Button; contentDescription = name }
                    .tocavel(shrink = 1f) { DeformerStage.selected = n.index }
                    .padding(start = (8 + 16 * n.depth.coerceAtMost(6)).dp, end = 4.dp),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                Text(if (n.depth > 0) "└ $name" else name, modifier = Modifier.weight(1f), maxLines = 1,
                    style = AureaType.Base.merge(TextStyle(fontSize = 13.5.sp, fontWeight = if (on) FontWeight.W700 else FontWeight.W500,
                        color = if (on) AureaColors.Accent else AureaColors.Text)))
                val eye = stringResource(R.string.deformer_toggle_grid)
                Box(
                    Modifier.size(44.dp).testTag("deformer.visible.${n.index}")
                        .semantics { role = Role.Switch; contentDescription = eye; stateDescription = if (n.visible) "1" else "0" }
                        .tocavel(onClick = {
                            if (!locked) store.deformerEdit(layer, effect, Deformer.SET_VISIBLE, n.index, 0, floatArrayOf(if (n.visible) 0f else 1f))
                        }),
                    contentAlignment = Alignment.Center,
                ) {
                    Box(Modifier.size(14.dp).clip(RoundedCornerShape(7.dp))
                        .background(if (n.visible) GridInk else AureaColors.Chip))
                }
            }
        }
    }
    if (!locked) ChipRow {
        KitChip(stringResource(R.string.deformer_add), on = false, modifier = Modifier.testTag("deformer.add")) { add(-1) }
        KitChip(stringResource(R.string.deformer_add_child), on = false, modifier = Modifier.testTag("deformer.addChild")) { add(sel.index) }
    }
    // Pai (sem ciclo: o motor recusa; aqui só os que servem).
    KitTitle(stringResource(R.string.deformer_parent))
    ChipRow {
        KitChip(stringResource(R.string.deformer_parent_none), on = sel.parent < 0, modifier = Modifier.testTag("deformer.parent.none")) {
            if (!locked) store.deformerEdit(layer, effect, Deformer.SET_PARENT, sel.index, -1)
        }
        fun descends(n: DeformerInfo.Node): Boolean {
            var q = n.parent
            var guard = 0
            while (q >= 0 && guard++ <= info.nodes.size) { if (q == sel.index) return true; q = info.nodes.getOrNull(q)?.parent ?: -1 }
            return false
        }
        info.nodes.filter { it.index != sel.index && !descends(it) }.forEach { n ->
            KitChip(names.getOrNull(n.index) ?: "", on = sel.parent == n.index, modifier = Modifier.testTag("deformer.parent.${n.index}")) {
                if (!locked) store.deformerEdit(layer, effect, Deformer.SET_PARENT, sel.index, n.index)
            }
        }
    }
    val end = { store.rigGestureEnd() }
    DeformerSlider(stringResource(R.string.deformer_columns), sel.cols.toFloat(), 3f, 10f, 0, "deformer.columns",
        { v, c -> store.deformerEdit(layer, effect, Deformer.SET_GRID, sel.index, 0, floatArrayOf(v.roundToInt().toFloat(), sel.rows.toFloat()), c) },
        end, enabled = !locked)
    DeformerSlider(stringResource(R.string.deformer_rows), sel.rows.toFloat(), 3f, 10f, 0, "deformer.rows",
        { v, c -> store.deformerEdit(layer, effect, Deformer.SET_GRID, sel.index, 0, floatArrayOf(sel.cols.toFloat(), v.roundToInt().toFloat()), c) },
        end, enabled = !locked)
    // Parâmetro ligado (A) e o segundo, da grade 2D (B).
    val params = info.params()
    KitTitle(stringResource(R.string.deformer_link))
    ChipRow {
        KitChip(stringResource(R.string.deformer_link_none), on = sel.paramA < 0, modifier = Modifier.testTag("deformer.link.none")) {
            if (!locked) store.deformerEdit(layer, effect, Deformer.LINK, sel.index, -1, floatArrayOf(0f))
        }
        params.forEach { p ->
            KitChip(paramNames.getOrNull(p) ?: "", on = sel.paramA == p, modifier = Modifier.testTag("deformer.link.$p")) {
                if (!locked) store.deformerEdit(layer, effect, Deformer.LINK, sel.index, p, floatArrayOf(0f))
            }
        }
    }
    if (sel.paramA < 0) {
        KitHint(stringResource(R.string.deformer_link_hint))
    } else {
        if (params.size > 1) {
            KitTitle(stringResource(R.string.deformer_link_2d))
            ChipRow {
                KitChip(stringResource(R.string.deformer_link_none), on = sel.paramB < 0, modifier = Modifier.testTag("deformer.link2d.none")) {
                    if (!locked) store.deformerEdit(layer, effect, Deformer.LINK, sel.index, -1, floatArrayOf(1f))
                }
                params.filter { it != sel.paramA }.forEach { p ->
                    KitChip(paramNames.getOrNull(p) ?: "", on = sel.paramB == p, modifier = Modifier.testTag("deformer.link2d.$p")) {
                        if (!locked) store.deformerEdit(layer, effect, Deformer.LINK, sel.index, p, floatArrayOf(1f))
                    }
                }
            }
        }
        // O parâmetro ligado aqui mesmo, para gravar as formas sem trocar de aba.
        ParamSlider(store, layer, effect, info, sel.paramA, paramNames.getOrNull(sel.paramA) ?: "", locked, "deformer.linkedValue")
        if (sel.paramB >= 0) ParamSlider(store, layer, effect, info, sel.paramB, paramNames.getOrNull(sel.paramB) ?: "", locked, "deformer.linkedValueB")
        KitTitle(stringResource(R.string.deformer_keyforms))
        ChipRow {
            for (k in 0 until sel.keyCount) {
                val a = sel.keys[k * 2]; val b = sel.keys[k * 2 + 1]
                val label = if (sel.paramB >= 0) "${fmt(a, 2)} · ${fmt(b, 2)}" else fmt(a, 2)
                // Tocar leva o parâmetro àquela keyform (sem keyframe de tempo).
                KitChip(label, on = sel.keyHere == k, modifier = Modifier.testTag("deformer.key.$k")) {
                    if (locked) return@KitChip
                    store.deformerEdit(layer, effect, Deformer.SET_PARAM_VALUE, sel.paramA, 0, floatArrayOf(a), autoKey = false)
                    if (sel.paramB >= 0) store.deformerEdit(layer, effect, Deformer.SET_PARAM_VALUE, sel.paramB, 0, floatArrayOf(b), autoKey = false)
                }
            }
            if (!locked) KitChip(stringResource(R.string.deformer_add_key), on = false, modifier = Modifier.testTag("deformer.addKey")) {
                if (store.deformerEdit(layer, effect, Deformer.ADD_KEY, sel.index) == -2) store.showToast(full)
            }
            if (!locked && sel.keyHere >= 0 && sel.keyCount > 1) KitChip(stringResource(R.string.deformer_delete_key), on = false,
                modifier = Modifier.testTag("deformer.deleteKey")) {
                store.deformerEdit(layer, effect, Deformer.DELETE_KEY, sel.index, sel.keyHere)
            }
        }
        KitHint(stringResource(R.string.deformer_keyforms_hint))
    }
    var renaming by remember(sel.index) { mutableStateOf(false) }
    if (!locked) ChipRow {
        KitChip(stringResource(R.string.deformer_reset_shape), on = false, modifier = Modifier.testTag("deformer.reset")) {
            store.deformerEdit(layer, effect, Deformer.RESET_SHAPE, sel.index)
        }
        KitChip(stringResource(R.string.deformer_rename), on = false, modifier = Modifier.testTag("deformer.rename")) { renaming = true }
        KitChip(stringResource(R.string.deformer_delete), on = false, modifier = Modifier.testTag("deformer.delete")) {
            store.deformerEdit(layer, effect, Deformer.DELETE, sel.index)
            DeformerStage.selected = -1
        }
    }
    if (renaming) RenameDialog(names.getOrNull(sel.index) ?: "", "deformer.name",
        onSave = { store.deformerRename(layer, effect, 0, sel.index, it); renaming = false }, onDismiss = { renaming = false })
}

/** Régua do parâmetro com a faixa dele e o losango de keyframe no cabeçote. */
@Composable
private fun ParamSlider(store: EditorStore, layer: Long, effect: Int, info: DeformerInfo, p: Int, name: String, locked: Boolean, tag: String) {
    if (!info.paramUsed(p)) return
    val look = when {
        info.paramKeyHere(p) -> KeyframeLook.KeyHere
        info.paramAnimated(p) -> KeyframeLook.Animated
        else -> KeyframeLook.None
    }
    val lo = info.paramMin(p); val hi = info.paramMax(p)
    DeformerSlider(name.ifEmpty { stringResource(R.string.deformer_link) }, info.paramKeyed(p), lo, hi,
        if (hi - lo > 10f) 1 else 2, tag,
        { v, c -> store.deformerEdit(layer, effect, Deformer.SET_PARAM_VALUE, p, 0, floatArrayOf(v), c) },
        { store.rigGestureEnd() },
        keyframe = look,
        onKey = { if (!locked) store.deformerEdit(layer, effect, Deformer.TOGGLE_PARAM_KEY, p) },
        enabled = !locked)
}

@Composable
private fun ParamsTab(store: EditorStore, layer: Long, effect: Int, info: DeformerInfo, locked: Boolean) {
    val params = info.params()
    val names = remember(layer, effect, store.rigRevision) { store.deformerNames(layer, effect, 1) }
    val full = stringResource(R.string.deformer_full)
    val newName = stringResource(R.string.deformer_param_name, params.size + 1)
    ChipRow {
        params.forEach { p ->
            KitChip(names.getOrNull(p) ?: "", on = DeformerStage.param == p, modifier = Modifier.testTag("deformer.param.$p")) {
                DeformerStage.param = p
            }
        }
        if (!locked) KitChip(stringResource(R.string.deformer_param_add), on = false, modifier = Modifier.testTag("deformer.paramAdd")) {
            val slot = store.deformerEdit(layer, effect, Deformer.ADD_PARAM, 0, 0, floatArrayOf(-1f, 1f, 0f))
            if (slot == -2) store.showToast(full)
            if (slot >= 0) { store.deformerRename(layer, effect, 1, slot, newName); DeformerStage.param = slot }
        }
    }
    val p = DeformerStage.param.takeIf { it in params } ?: params.firstOrNull()
    if (p == null) {
        KitHint(stringResource(R.string.deformer_param_hint))
        return
    }
    val name = names.getOrNull(p) ?: ""
    ParamSlider(store, layer, effect, info, p, name, locked, "deformer.paramValue")
    // Faixa: as comuns do Live2D (Angle −30..30, Breath 0..1...).
    KitTitle(stringResource(R.string.deformer_param_range))
    val ranges = listOf(-1f to 1f, 0f to 1f, -10f to 10f, -30f to 30f)
    ChipRow {
        ranges.forEach { (lo, hi) ->
            val on = abs(info.paramMin(p) - lo) < 1e-4f && abs(info.paramMax(p) - hi) < 1e-4f
            KitChip("${fmt(lo, 0)} … ${fmt(hi, 0)}", on = on, modifier = Modifier.testTag("deformer.range.${fmt(lo, 0)}_${fmt(hi, 0)}")) {
                if (!locked) store.deformerEdit(layer, effect, Deformer.SET_PARAM_RANGE, p, 0, floatArrayOf(lo, hi, if (lo < 0f) 0f else lo))
            }
        }
    }
    KitHint(stringResource(R.string.deformer_param_hint))
    var renaming by remember(p) { mutableStateOf(false) }
    if (!locked) ChipRow {
        KitChip(stringResource(R.string.deformer_rename), on = false, modifier = Modifier.testTag("deformer.paramRename")) { renaming = true }
        KitChip(stringResource(R.string.deformer_param_delete), on = false, modifier = Modifier.testTag("deformer.paramDelete")) {
            store.deformerEdit(layer, effect, Deformer.DELETE_PARAM, p)
            DeformerStage.param = -1
        }
    }
    if (renaming) RenameDialog(name, "deformer.paramName",
        onSave = { store.deformerRename(layer, effect, 1, p, it); renaming = false }, onDismiss = { renaming = false })
}

@Composable
private fun PendulumTab(store: EditorStore, layer: Long, effect: Int, info: DeformerInfo, locked: Boolean) {
    val params = info.params()
    val names = remember(layer, effect, store.rigRevision) { store.deformerNames(layer, effect, 1) }
    val full = stringResource(R.string.deformer_full)
    val needParams = stringResource(R.string.deformer_need_params)
    ChipRow {
        for (i in 0 until info.pendulums) {
            KitChip(stringResource(R.string.deformer_pendulum, i + 1), on = DeformerStage.pendulum == i,
                modifier = Modifier.testTag("deformer.pendulum.$i")) { DeformerStage.pendulum = i }
        }
        if (!locked) KitChip(stringResource(R.string.deformer_pendulum_add), on = false, modifier = Modifier.testTag("deformer.pendulumAdd")) {
            if (params.size < 2) { store.showToast(needParams); return@KitChip }
            val i = store.deformerEdit(layer, effect, Deformer.ADD_PENDULUM, 0)
            if (i == -2) store.showToast(full)
            if (i >= 0) DeformerStage.pendulum = i
        }
    }
    val q = DeformerStage.pendulum.takeIf { it in 0 until info.pendulums } ?: if (info.pendulums > 0) 0 else null
    if (q == null) {
        KitHint(stringResource(R.string.deformer_pendulum_hint))
        return
    }
    fun set(field: Int, v: Float, c: Boolean = false) = store.deformerEdit(layer, effect, Deformer.SET_PENDULUM, q, field, floatArrayOf(v), c)
    ToggleLine(stringResource(R.string.deformer_pendulum_on), info.pendOn(q), Modifier.testTag("deformer.pendulumOn")) {
        if (!locked) set(Deformer.PEND_ON, if (it) 1f else 0f)
    }
    KitTitle(stringResource(R.string.deformer_pendulum_input))
    ChipRow {
        params.forEach { p ->
            KitChip(names.getOrNull(p) ?: "", on = info.pendInput(q) == p, modifier = Modifier.testTag("deformer.pendulumInput.$p")) {
                if (!locked) set(Deformer.PEND_INPUT, p.toFloat())
            }
        }
    }
    KitTitle(stringResource(R.string.deformer_pendulum_output))
    ChipRow {
        params.filter { it != info.pendInput(q) }.forEach { p ->
            KitChip(names.getOrNull(p) ?: "", on = info.pendOutput(q) == p, modifier = Modifier.testTag("deformer.pendulumOutput.$p")) {
                if (!locked) set(Deformer.PEND_OUTPUT, p.toFloat())
            }
        }
    }
    val end = { store.rigGestureEnd() }
    DeformerSlider(stringResource(R.string.deformer_duration), info.pendDuration(q), 0.05f, 3f, 2, "deformer.duration",
        { v, c -> set(Deformer.PEND_DURATION, v, c) }, end, enabled = !locked)
    DeformerSlider(stringResource(R.string.deformer_reaction), info.pendReaction(q), 0f, 1f, 2, "deformer.reaction",
        { v, c -> set(Deformer.PEND_REACTION, v, c) }, end, enabled = !locked)
    DeformerSlider(stringResource(R.string.deformer_damping), info.pendDamping(q), 0f, 1f, 2, "deformer.damping",
        { v, c -> set(Deformer.PEND_DAMPING, v, c) }, end, enabled = !locked)
    // O valor que sai agora (o atraso do peso), só leitura.
    val out = info.pendOutput(q)
    if (info.paramUsed(out)) {
        Row(Modifier.fillMaxWidth().padding(vertical = 4.dp), verticalAlignment = Alignment.CenterVertically) {
            Text(names.getOrNull(out) ?: "", modifier = Modifier.weight(1f),
                style = AureaType.Base.merge(TextStyle(fontSize = 12.5.sp, color = AureaColors.Muted)))
            Spacer(Modifier.width(8.dp))
            Text(fmt(info.paramEffective(out), 2), modifier = Modifier.testTag("deformer.pendulumValue"),
                style = AureaType.Base.merge(TextStyle(fontSize = 12.5.sp, fontWeight = FontWeight.W600, color = AureaColors.Text)))
        }
    }
    KitHint(stringResource(R.string.deformer_pendulum_hint))
    if (!locked) ChipRow {
        KitChip(stringResource(R.string.deformer_pendulum_delete), on = false, modifier = Modifier.testTag("deformer.pendulumDelete")) {
            store.deformerEdit(layer, effect, Deformer.DELETE_PENDULUM, q)
            DeformerStage.pendulum = -1
        }
    }
}
