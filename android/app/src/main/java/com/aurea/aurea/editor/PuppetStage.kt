package com.aurea.aurea.editor

import com.aurea.aurea.editor.panels.EditorPanel

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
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
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.role
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.aurea.aurea.R
import com.aurea.aurea.editor.panels.effectTypeId
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.tocavel
import com.aurea.aurea.editor.panels.detectHeadbopPhoto
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.launch
import kotlin.math.hypot

/**
 * FANTOCHE no palco (aurea.distort.puppet, o Puppet Pin do AE). "Editar pinos"
 * no cartão do efeito liga o modo: a malha deformada (clara) e os pinos
 * (pontos amarelos; o escolhido cheio) aparecem sobre a camada. Tocar na
 * camada = pino novo; arrastar um pino = move ao vivo (auto-key do palco no
 * cabeçote; o arrasto inteiro é UM passo de desfazer); segurar = apaga;
 * "Concluir" sai. Mesmo padrão da Malha de deformação (MeshWarpStage.kt): o
 * motor guarda e resolve (Engine::query_puppet e família) em fração da caixa
 * da camada; aqui só dedo e desenho, pelos cantos da camada.
 */
internal object PuppetStage {
    const val PIN_FLOATS = 4
    val TYPE: Int get() = effectTypeId("aurea.distort.puppet")
    var layer by mutableLongStateOf(0L)
    var effect by mutableIntStateOf(-1)
    var editing by mutableStateOf(false)
    /** Pino escolhido (índice do motor); −1 = nenhum. */
    var selected by mutableIntStateOf(-1)
    /** A doca (o antigo Rig) pediu o modo de pinos nesta camada assim que o cartão abrir. */
    var pendingEdit by mutableLongStateOf(0L)
    /** 0.4.5: "Grupo" ligado — tocar num pino põe/tira ele do grupo que gira em volta do escolhido (o pivô). */
    var grouping by mutableStateOf(false)
    /** Pinos do grupo (bit i = pino i; o pivô nunca entra). */
    var group by mutableIntStateOf(0)
    /** 1.1.6 — aba do rig no cartão: 0 pinos, 1 malha, 2 balanço, 3 parâmetros (PuppetRigTools.kt). */
    var tab by mutableIntStateOf(0)
    var showMesh by mutableStateOf(true)
    /** Vaga do balanço escolhido; −1 = o primeiro. */
    var chain by mutableIntStateOf(-1)
    /** Montando um balanço: os pinos tocados, da raiz à ponta; nulo = fora desse modo. */
    var picking by mutableStateOf<List<Int>?>(null)
    /** Parâmetro do rig escolhido (−1 nenhum) e "Editar pose" (arrastar grava a pose). */
    var param by mutableIntStateOf(-1)
    var posing by mutableStateOf(false)
    /** Pinos de dobra (a linha do tempo mostra a trilha do ângulo deles). Só leitura. */
    var bendPins: Set<Int> = emptySet()

    private fun resetRig() { chain = -1; picking = null; param = -1; posing = false }

    /** Pinos que giram em volta do escolhido (sem o próprio pivô). */
    fun ringMask(): Int = if (selected >= 0) group and (1 shl selected).inv() else 0

    fun open(layerId: Long, effectId: Int) {
        if (layer != layerId || effect != effectId) { selected = -1; editing = false; grouping = false; group = 0; resetRig() }
        layer = layerId
        effect = effectId
        if (pendingEdit == layerId) { editing = true; pendingEdit = 0L }
    }

    fun close(effectId: Int) {
        if (effect != effectId) return
        effect = -1
        editing = false
        selected = -1
        grouping = false
        group = 0
        resetRig()
    }
}

/** Raio do anel de girar o grupo de pinos e a folga do toque nele (0.4.5). */
private val PuppetRing = 56.dp
private val PuppetRingReach = 16.dp
/** Alcance do toque num pino (era 24 dp: pino pequeno era difícil de pegar). */
private val PinReach = 32.dp

/** Modo de pinos ligado na camada escolhida? */
internal fun puppetActive(store: EditorStore): Boolean {
    if (!PuppetStage.editing || PuppetStage.effect < 0 || store.selection.size != 1 || store.primary != PuppetStage.layer) return false
    val d = store.detail ?: return false
    return d.id == PuppetStage.layer && !d.locked
}

/**
 * A ferramenta Fantoche (a entrada "Rig" da doca): abre o cartão do efeito na
 * camada escolhida — cria o efeito se ainda não tem — já no modo de pinos.
 */
internal fun openPuppetTool(store: EditorStore, ui: EditorUi) {
    if (preparePuppetTool(store)) openPanel(store, ui, EditorPanel.Effects)
}

/**
 * Põe (ou foca) o Fantoche na camada escolhida, já no modo de pinos. Falso sem
 * camada. Quem chama abre o painel Efeitos (o navegador de Efeitos usa isto).
 */
internal fun preparePuppetTool(store: EditorStore): Boolean {
    val layer = store.primary ?: return false
    val type = PuppetStage.TYPE
    PuppetStage.pendingEdit = layer
    if (store.effects.any { it.typeId == type }) store.focusExistingEffect(type) else store.addEffectAndFocus(type)
    return true
}

private fun puppetCorners(store: EditorStore): FloatArray? {
    val d = store.detail ?: return null
    val c = FloatArray(8)
    return if (LayerGeometry.corners(d, c)) c else null
}

private fun uvToComp(c: FloatArray, u: Float, v: Float, out: FloatArray) {
    out[0] = c[0] + u * (c[2] - c[0]) + v * (c[6] - c[0])
    out[1] = c[1] + u * (c[3] - c[1]) + v * (c[7] - c[1])
}

private fun compToUv(c: FloatArray, x: Float, y: Float, out: FloatArray): Boolean {
    val ax = c[2] - c[0]; val ay = c[3] - c[1]
    val bx = c[6] - c[0]; val by = c[7] - c[1]
    val det = ax * by - ay * bx
    if (kotlin.math.abs(det) < 1e-6f) return false
    val px = x - c[0]; val py = y - c[1]
    out[0] = (px * by - py * bx) / det
    out[1] = (ax * py - ay * px) / det
    return true
}

private val PinYellow = Color(0xFFFFD60A)
private val MeshInk = Color(0x8CFFFFFF)

internal fun DrawScope.drawPuppetOverlay(store: EditorStore, m: StageMapper) {
    store.rigRevision; store.playhead   // editar ou andar o cabeçote redesenha
    val c = puppetCorners(store) ?: return
    val p = FloatArray(2)
    fun screen(u: Float, v: Float): Offset {
        uvToComp(c, u, v, p)
        return Offset(m.sx(p[0]), m.sy(p[1]))
    }
    // Malha deformada: triângulos em traço fino e claro.
    val mesh = if (PuppetStage.showMesh) store.puppetMesh(PuppetStage.layer, PuppetStage.effect) else FloatArray(0)
    if (mesh.size >= 6) {
        val path = Path()
        var i = 0
        while (i + 5 < mesh.size) {
            val a = screen(mesh[i], mesh[i + 1]); val b = screen(mesh[i + 2], mesh[i + 3]); val d = screen(mesh[i + 4], mesh[i + 5])
            path.moveTo(a.x, a.y); path.lineTo(b.x, b.y); path.lineTo(d.x, d.y); path.close()
            i += 6
        }
        drawPath(path, MeshInk, style = Stroke(1.dp.toPx()))
    }
    val under = ShellColors.OutlineUnder
    val pins = store.puppetPins(PuppetStage.layer, PuppetStage.effect)
    val group = PuppetStage.ringMask()
    // 1.1.6: balanços (linhas da raiz à ponta) e o que está sendo montado.
    val rig = PuppetRigInfo(store.puppetRig(PuppetStage.layer, PuppetStage.effect))
    fun pinAt(index: Int): Offset? {
        var j = 0
        while (j + PuppetStage.PIN_FLOATS <= pins.size) {
            if (pins[j].toInt() == index) return screen(pins[j + 1], pins[j + 2])
            j += PuppetStage.PIN_FLOATS
        }
        return null
    }
    fun chainLine(list: List<Int>, color: Color) {
        val pts = list.mapNotNull { pinAt(it) }
        for (i in 1 until pts.size) {
            drawLine(under, pts[i - 1], pts[i], 5.dp.toPx())
            drawLine(color, pts[i - 1], pts[i], 2.5.dp.toPx())
        }
    }
    for (c in rig.chains()) chainLine(rig.chainPins(c), if (c == PuppetStage.chain && PuppetStage.tab == 2) PinChainOn else PinChain)
    PuppetStage.picking?.let { chainLine(it, PinYellow) }
    var k = 0
    while (k + PuppetStage.PIN_FLOATS <= pins.size) {
        val index = pins[k].toInt()
        val o = screen(pins[k + 1], pins[k + 2])
        val chosen = index == PuppetStage.selected
        val r = 7.dp.toPx()
        drawCircle(under, r + 2.dp.toPx(), o)
        if (chosen) drawCircle(PinYellow, r, o)
        else drawCircle(PinYellow, r - 1.dp.toPx(), o, style = Stroke(2.5.dp.toPx()))
        // 0.4.5: pino do grupo = miolo azul; o pivô (escolhido com grupo) = cruz.
        if ((group shr index) and 1 == 1) drawCircle(PinGroup, 3.5.dp.toPx(), o)
        if (chosen && group != 0) {
            val s = 4.dp.toPx()
            drawLine(under, Offset(o.x - s, o.y), Offset(o.x + s, o.y), 2.dp.toPx())
            drawLine(under, Offset(o.x, o.y - s), Offset(o.x, o.y + s), 2.dp.toPx())
        }
        // Key do pino no cabeçote: anel externo.
        if (pins[k + 3] > 0.5f) drawCircle(PinYellow, r + 5.dp.toPx(), o, style = Stroke(1.5.dp.toPx()))
        // 1.1.6: marca do tipo (goma = quadrado, dobra = arco, sobreposição = losango) e a ordem na montagem.
        when (rig.pinType(index)) {
            PuppetRig.PIN_STARCH -> {
                val s = 3.dp.toPx()
                drawRect(under, Offset(o.x - s, o.y - s), androidx.compose.ui.geometry.Size(2 * s, 2 * s))
            }
            PuppetRig.PIN_BEND -> drawArc(under, -90f, 270f, false, Offset(o.x - r - 3.dp.toPx(), o.y - r - 3.dp.toPx()),
                androidx.compose.ui.geometry.Size(2 * (r + 3.dp.toPx()), 2 * (r + 3.dp.toPx())), style = Stroke(2.dp.toPx()))
            PuppetRig.PIN_OVERLAP -> {
                val s = 3.5.dp.toPx()
                val d = Path().apply { moveTo(o.x, o.y - s); lineTo(o.x + s, o.y); lineTo(o.x, o.y + s); lineTo(o.x - s, o.y); close() }
                drawPath(d, under)
            }
        }
        val order = PuppetStage.picking?.indexOf(index) ?: -1
        if (order >= 0) drawCircle(PinChainOn, 3.dp.toPx() + order * 0.6.dp.toPx(), o)
        k += PuppetStage.PIN_FLOATS
    }
    // Anel de girar o grupo em volta do pivô.
    pivotScreen(pins, c, m)?.let { o ->
        if (group == 0) return@let
        drawCircle(under, PuppetRing.toPx(), o, style = Stroke(4.dp.toPx()))
        drawCircle(PinGroup, PuppetRing.toPx(), o, style = Stroke(2.dp.toPx()))
    }
}

private val PinGroup = Color(0xFF4FC3FF)
/** Balanço no palco: a cor de keyframe do tema (o escolhido cheio). */
private val PinChainOn: Color get() = AureaColors.Keyframe
private val PinChain: Color get() = AureaColors.Keyframe.copy(alpha = 0.7f)

/** Onde o pivô (o pino escolhido) está na tela, ou nulo. */
private fun pivotScreen(pins: FloatArray, c: FloatArray, m: StageMapper): Offset? {
    val p = FloatArray(2)
    var k = 0
    while (k + PuppetStage.PIN_FLOATS <= pins.size) {
        if (pins[k].toInt() == PuppetStage.selected) {
            uvToComp(c, pins[k + 1], pins[k + 2], p)
            return Offset(m.sx(p[0]), m.sy(p[1]))
        }
        k += PuppetStage.PIN_FLOATS
    }
    return null
}

/** Pinos sob o dedo (índices do motor), do mais perto ao mais longe. */
private fun pickPins(pins: FloatArray, c: FloatArray, m: StageMapper, x: Float, y: Float, reach: Float): List<Int> {
    val p = FloatArray(2)
    val hits = ArrayList<Pair<Float, Int>>()
    var k = 0
    while (k + PuppetStage.PIN_FLOATS <= pins.size) {
        uvToComp(c, pins[k + 1], pins[k + 2], p)
        val d = hypot(x - m.sx(p[0]), y - m.sy(p[1]))
        if (d < reach) hits += d to pins[k].toInt()
        k += PuppetStage.PIN_FLOATS
    }
    return hits.sortedBy { it.first }.map { it.second }
}

/** Arrasto no anel: o grupo gira em volta do pivô (motor, px da camada). Um passo de desfazer. */
private suspend fun AwaitPointerEventScope.puppetRingGesture(store: EditorStore, m: StageMapper, down: PointerInputChange, c: FloatArray) {
    val layer = PuppetStage.layer
    val effect = PuppetStage.effect
    val pivot = PuppetStage.selected
    val mask = PuppetStage.ringMask()
    val slop = 6.dp.toPx()
    down.consume()
    var moved = false
    var sent = false
    var last = down.position
    val a = FloatArray(2)
    val b = FloatArray(2)
    while (true) {
        val e = awaitPointerEvent()
        val ch = e.changes.firstOrNull { it.id == down.id } ?: break
        ch.consume()
        if (!ch.pressed) break
        if (!moved && hypot(ch.position.x - down.position.x, ch.position.y - down.position.y) < slop) continue
        moved = true
        if (ch.position == last) continue
        if (!compToUv(c, m.cx(last.x), m.cy(last.y), a) || !compToUv(c, m.cx(ch.position.x), m.cy(ch.position.y), b)) continue
        if (store.puppetRotatePins(layer, effect, pivot, mask, a[0], a[1], b[0], b[1], sent)) sent = true
        last = ch.position
    }
    if (sent) store.rigGestureEnd()
}

/** Gesto no modo de pinos. Chamado com o primeiro toque; consome até o dedo subir. */
internal suspend fun AwaitPointerEventScope.puppetGesture(store: EditorStore, m: StageMapper, down: PointerInputChange) {
    val layer = PuppetStage.layer
    val effect = PuppetStage.effect
    val c = puppetCorners(store)
    val pins = if (m.valid && c != null) store.puppetPins(layer, effect) else FloatArray(0)
    val hits = if (m.valid && c != null) pickPins(pins, c, m, down.position.x, down.position.y, PinReach.toPx()) else emptyList()
    // 0.4.5: o anel em volta do pivô (fora dos pinos) gira o grupo.
    if (hits.isEmpty() && c != null && m.valid && PuppetStage.ringMask() != 0) {
        val o = pivotScreen(pins, c, m)
        if (o != null && kotlin.math.abs(hypot(down.position.x - o.x, down.position.y - o.y) - PuppetRing.toPx()) < PuppetRingReach.toPx()) {
            puppetRingGesture(store, m, down, c)
            return
        }
    }
    // 1.1.6: montando um balanço — tocar num pino o põe (ou tira) da cadeia; nada mais.
    PuppetStage.picking?.let { list ->
        down.consume()
        val pick = hits.firstOrNull()
        while (true) {
            val e = awaitPointerEvent()
            val ch = e.changes.firstOrNull { it.id == down.id } ?: break
            ch.consume()
            if (!ch.pressed) break
        }
        if (pick != null) PuppetStage.picking = if (pick in list) list - pick else if (list.size < 8) list + pick else list
        return
    }
    // Pino escolhido entre os candidatos fica (o arrasto leva ele); senão, o mais perto.
    val keepCurrent = PuppetStage.selected >= 0 && PuppetStage.selected in hits
    val hit = if (keepCurrent) PuppetStage.selected else hits.firstOrNull() ?: -1
    val slop = 6.dp.toPx()
    down.consume()
    var moved = false
    var sent = false
    val uv = FloatArray(2)
    while (true) {
        // Segurar parado sobre um pino (0,5 s) apaga.
        val e = if (!moved && hit >= 0 && !PuppetStage.posing) withTimeoutOrNull(500L) { awaitPointerEvent() } else awaitPointerEvent()
        if (e == null) {
            store.puppetRemovePin(layer, effect, hit)
            if (PuppetStage.selected == hit) PuppetStage.selected = -1
            PuppetStage.group = PuppetStage.group and (1 shl hit).inv()
            while (true) {   // o resto do toque não faz mais nada
                val rest = awaitPointerEvent()
                val ch = rest.changes.firstOrNull { it.id == down.id } ?: return
                ch.consume()
                if (!ch.pressed) return
            }
        }
        val ch = e.changes.firstOrNull { it.id == down.id } ?: break
        ch.consume()
        if (!ch.pressed) break
        if (!moved && hypot(ch.position.x - down.position.x, ch.position.y - down.position.y) < slop) continue
        moved = true
        if (hit < 0 || c == null || !m.valid) continue
        if (!compToUv(c, m.cx(ch.position.x), m.cy(ch.position.y), uv)) continue
        if (PuppetStage.posing && PuppetStage.param >= 0) {
            // "Editar pose": o arrasto grava onde o pino fica neste valor do parâmetro.
            val r = store.puppetRigEdit(layer, effect, PuppetRig.POSE_MOVE_PIN, PuppetStage.param, hit, floatArrayOf(uv[0], uv[1]), sent)
            if (r == -3) { PuppetStage.posing = false; break }
            sent = r >= 0 || sent
            continue
        }
        store.puppetMovePin(layer, effect, hit, uv[0], uv[1], sent)
        sent = true
    }
    if (sent) {
        PuppetStage.selected = hit
        store.rigGestureEnd()
        return
    }
    if (moved) return
    if (hit >= 0) {
        if (PuppetStage.grouping) {
            // Grupo: tocar põe/tira o pino (o pivô não entra; sem pivô, o primeiro tocado vira o pivô).
            if (PuppetStage.selected < 0) PuppetStage.selected = hit
            else if (hit != PuppetStage.selected) PuppetStage.group = PuppetStage.group xor (1 shl hit)
            store.rigGestureEnd()
            return
        }
        // Tocar de novo em pinos sobrepostos passa para o próximo debaixo do dedo.
        PuppetStage.selected = if (keepCurrent && hits.size > 1) hits[(hits.indexOf(hit) + 1) % hits.size] else hit
        return
    }
    if (PuppetStage.grouping || PuppetStage.posing) return   // no modo Grupo ou de pose, tocar fora não cria pino
    // Toque fora de pino, em cima da camada: pino novo.
    if (c == null || !m.valid || !compToUv(c, m.cx(down.position.x), m.cy(down.position.y), uv)) return
    if (uv[0] < -0.02f || uv[0] > 1.02f || uv[1] < -0.02f || uv[1] > 1.02f) { PuppetStage.selected = -1; return }
    val pin = store.puppetAddPin(layer, effect, uv[0], uv[1])
    if (pin >= 0) PuppetStage.selected = pin
}

/**
 * Ferramentas do Fantoche no cartão do efeito: "Editar pinos" liga o modo de
 * pinos no palco; "Concluir" sai. Fechar o cartão também sai.
 */
@Composable
internal fun PuppetCardTools(store: EditorStore, effectId: Int) {
    val layer = store.primary ?: return
    val editing = PuppetStage.editing && PuppetStage.effect == effectId && PuppetStage.layer == layer
    val label = stringResource(if (editing) R.string.puppet_done else R.string.puppet_edit_pins)
    val context = LocalContext.current
    val noPose = stringResource(R.string.autorig2d_no_pose)
    val existing = stringResource(R.string.autorig2d_existing)
    val unsupported = stringResource(R.string.autorig2d_parts_incompatible)
    val layered = stringResource(R.string.autorig2d_parts_created)
    val scope = rememberCoroutineScope()
    var analyzing by remember(layer, effectId) { mutableStateOf(false) }
    val row = store.editingLayers.firstOrNull { it.id == layer }
    val revision = store.rigRevision
    val empty = remember(layer, effectId, revision, store.curveRevision) {
        store.puppetPins(layer, effectId).isEmpty()
    }
    Column(Modifier.padding(bottom = 6.dp)) {
        if (row?.kind == 2 && !row.locked && empty) {
            fun startRig(parts: Boolean) {
                if (!store.requireHyperSubscription()) return
                val path = store.layerSourcePath(layer) ?: return
                val project = store.projectGeneration
                store.pause()
                analyzing = true
                scope.launch {
                    try {
                        val frameSize = 2 + 33 * 4
                        fun current() = store.projectGeneration == project && store.primary == layer &&
                            store.layerSourcePath(layer) == path && PuppetStage.effect == effectId && PuppetStage.layer == layer
                        suspend fun apply(pose: FloatArray?): Int {
                            if (pose == null || pose.size < frameSize) return -1
                            val landmarks = pose.copyOfRange(0, frameSize)
                            if (parts) return store.puppetAutoRigParts(layer, effectId, landmarks)
                            return store.puppetAutoRigImage(layer, effectId, landmarks) {
                                PuppetStage.pendingEdit = layer
                                PuppetStage.editing = true
                            }
                        }
                        val prefix = java.io.File(context.filesDir, "models/pose/humanart-tiny").path
                        val illustrated = com.aurea.aurea.BuildConfig.DEBUG &&
                            java.io.File("$prefix.param").isFile && java.io.File("$prefix.bin").isFile
                        val detected = detectHeadbopPhoto(context.applicationContext, path, rigOnly = true,
                            illustratedModel = prefix.takeIf { illustrated && parts })?.first
                        if (!current() || !store.requireHyperSubscription()) return@launch
                        var count = apply(detected)
                        if (count == -1 && illustrated) {
                            val fallback = detectHeadbopPhoto(context.applicationContext, path,
                                rigOnly = true, illustratedModel = prefix.takeUnless { parts })?.first
                            if (!current() || !store.requireHyperSubscription()) return@launch
                            count = apply(fallback)
                        }
                        if (store.projectGeneration == project) when {
                            count > 0 && parts -> store.showToast(layered)
                            count == -2 -> store.showToast(existing)
                            count == -3 -> store.showToast(unsupported)
                            count <= 0 -> store.showToast(noPose)
                        }
                    } catch (cancelled: CancellationException) {
                        throw cancelled
                    } catch (_: Exception) {
                        store.showToast(noPose)
                    } finally {
                        analyzing = false
                    }
                }
            }
            androidx.compose.material3.TextButton(enabled = !analyzing,
                modifier = Modifier.testTag("fx.puppet.autoRigParts"), onClick = { startRig(true) }) {
                Text(if (analyzing) stringResource(R.string.autorig2d_busy)
                    else "${stringResource(R.string.autorig2d_parts)} · ${stringResource(R.string.hyper_title)}")
            }
            androidx.compose.material3.TextButton(enabled = !analyzing,
                modifier = Modifier.testTag("fx.puppet.autoRigImage"), onClick = { startRig(false) }) {
                Text(stringResource(R.string.autorig2d_pins))
            }
        }
        // Rig 2D de rosto: parâmetros de rosto (virar, piscar, boca...) na mesma camada (FaceRigStage.kt).
        if (row?.kind == 2 && !row.locked) {
            androidx.compose.material3.TextButton(enabled = !analyzing,
                modifier = Modifier.testTag("fx.puppet.faceRig"), onClick = { addFaceRig(store) }) {
                Text("${stringResource(R.string.fx_name_face_rig)} · ${stringResource(R.string.hyper_title)}")
            }
        }
        Text(
            stringResource(R.string.puppet_hint),
            style = AureaType.Base.merge(TextStyle(fontSize = 11.5.sp, color = AureaColors.Muted)),
        )
        Box(
            Modifier
                .padding(top = 6.dp)
                .heightIn(min = 36.dp)
                .clip(RoundedCornerShape(8.dp))
                .background(if (editing) AureaColors.Accent else AureaColors.Chip)
                .testTag("fx.puppet.edit")
                .semantics { role = Role.Button; contentDescription = label }
                .tocavel(haptic = true, onClick = {
                    if (PuppetStage.effect != effectId || PuppetStage.layer != layer) PuppetStage.open(layer, effectId)
                    PuppetStage.editing = !editing
                    if (!PuppetStage.editing) {
                        if (PuppetStage.pendingEdit == layer) PuppetStage.pendingEdit = 0L
                        PuppetStage.selected = -1
                    }
                })
                .padding(horizontal = 12.dp, vertical = 8.dp),
        ) {
            Text(label, style = AureaType.Base.merge(TextStyle(fontSize = 12.sp, fontWeight = FontWeight.W600,
                color = if (editing) Color.Black else AureaColors.Text)))
        }
        // 0.4.5: girar um grupo de pinos em volta do pino escolhido (o pivô).
        if (editing) {
            val groupLabel = stringResource(R.string.puppet_group)
            Row(Modifier.padding(top = 6.dp), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                com.aurea.aurea.editor.panels.KitChip(groupLabel, on = PuppetStage.grouping,
                    modifier = Modifier.testTag("fx.puppet.group")) {
                    PuppetStage.grouping = !PuppetStage.grouping
                }
                if (PuppetStage.group != 0) com.aurea.aurea.editor.panels.KitChip(stringResource(R.string.puppet_group_clear), on = false) {
                    PuppetStage.group = 0
                }
            }
            if (PuppetStage.grouping || PuppetStage.group != 0) Text(
                stringResource(R.string.puppet_group_hint),
                style = AureaType.Base.merge(TextStyle(fontSize = 11.5.sp, color = AureaColors.Muted)),
            )
        }
        // 1.1.6: tipos de pino, malha, balanço e parâmetros do rig (PuppetRigTools.kt).
        androidx.compose.runtime.LaunchedEffect(layer, effectId) {
            if (PuppetStage.effect != effectId || PuppetStage.layer != layer) PuppetStage.open(layer, effectId)
        }
        PuppetRigTools(store, layer, effectId, editing, row?.locked == true)
    }
}
