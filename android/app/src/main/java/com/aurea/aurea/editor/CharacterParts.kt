package com.aurea.aurea.editor

import android.graphics.Bitmap
import androidx.annotation.StringRes
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.calculateCentroid
import androidx.compose.foundation.gestures.calculatePan
import androidx.compose.foundation.gestures.calculateZoom
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Rect
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.FilterQuality
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.graphics.drawscope.clipRect
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.IntSize
import androidx.compose.ui.unit.dp
import com.aurea.aurea.R
import com.aurea.aurea.editor.panels.EditorPanel
import com.aurea.aurea.engine.AureaEngine
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.theme.AureaColors
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import kotlin.math.max
import kotlin.math.min
import kotlin.math.roundToInt

/**
 * AUREA LIVE2D, "CORRIGIR PARTES": o que a separação errou, a pessoa pinta. Escolhe a parte
 * certa e passa o dedo por cima; o motor refaz só as partes tocadas e o que fica escondido
 * atrás delas (Engine::character_parts_*). Aplicar é um passo de desfazer. Gêmeo iOS:
 * CharacterPartsView.swift.
 */
internal enum class PartTool { Brush, Fill, Pick }

/** Uma parte que se pode pintar: o papel do motor (face_rig::PartRole) e o nome. */
internal class PartRoleItem(val role: Int, @StringRes val label: Int)

internal class CharacterPartsState(
    private val engine: AureaEngine,
    private val scope: CoroutineScope,
    /** A tela de espera do editor (nulo = acabou). */
    private val busy: (Int?) -> Unit,
    private val onFixed: () -> Unit,
    private val onFailed: () -> Unit,
) {
    /** O personagem aberto; nulo = fechado. */
    var layer by mutableStateOf<Long?>(null)
        private set
    var tool by mutableStateOf(PartTool.Brush)
    var role by mutableIntStateOf(FRINGE)
        private set
    /** Raio em fração do lado maior da imagem. */
    var radius by mutableFloatStateOf(0.02f)
    /** A tinta para no traço do desenho, sem vazar para a peça vizinha. */
    var snap by mutableStateOf(true)
    var steps by mutableIntStateOf(0)
        private set
    var changed by mutableStateOf(false)
        private set
    /** Bits das partes que o personagem tem. */
    var present by mutableIntStateOf(0)
        private set
    var width = 1
        private set
    var height = 1
        private set
    /** O desenho com a parte acesa; troca de objeto a cada pintura. */
    var frame by mutableStateOf<Bitmap?>(null)
        private set
    private var spare: Bitmap? = null
    private var pixels: java.nio.ByteBuffer? = null

    // Uma fila só, fora da UI: pintar e desenhar nunca disputam a trava do motor com o dedo.
    @OptIn(ExperimentalCoroutinesApi::class)
    private val worker = Dispatchers.Default.limitedParallelism(1)
    private val queue = Channel<() -> Unit>(Channel.UNLIMITED)
    private var working = false

    init {
        scope.launch(worker) {
            for (first in queue) {
                first()
                // Tudo o que o dedo já mandou entra antes de desenhar uma vez.
                while (true) (queue.tryReceive().getOrNull() ?: break)()
                redraw()
            }
        }
    }

    private suspend fun redraw() {
        val info = IntArray(5)
        if (!engine.characterPartsInfo(info)) return
        val k = min(1f, VIEW_SIDE / max(info[0], info[1]).toFloat())
        val w = max(1, (info[0] * k).roundToInt())
        val h = max(1, (info[1] * k).roundToInt())
        val into = spare?.takeIf { it.width == w && it.height == h } ?: try {
            Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888)
        } catch (_: OutOfMemoryError) { return }
        val raw = pixels?.takeIf { it.capacity() == w * h * 4 } ?: java.nio.ByteBuffer.allocateDirect(w * h * 4).also { pixels = it }
        if (!engine.characterPartsView(role, raw, w, h)) return
        raw.rewind()
        into.copyPixelsFromBuffer(raw)
        withContext(Dispatchers.Main) {
            if (layer == null) return@withContext
            width = info[0]
            height = info[1]
            steps = info[2]
            changed = info[3] != 0
            present = info[4]
            spare = frame
            frame = into
        }
    }

    fun open(target: Long) {
        if (layer != null || working) return
        working = true
        busy(R.string.l2d_fix_opening)
        scope.launch {
            val code = try {
                withContext(worker) { engine.characterPartsOpen(target) }
            } finally {
                working = false
                busy(null)
            }
            if (code != 0) { onFailed(); return@launch }
            tool = PartTool.Brush
            role = FRINGE
            layer = target
            queue.trySend {}
        }
    }

    fun choose(next: Int) {
        if (role == next) return
        role = next
        queue.trySend {}
    }

    /** Um trecho do pincel, em frações da imagem; [phase] 0 = desceu, 1 = continua, 2 = soltou. */
    fun stroke(from: Offset, to: Offset, phase: Int) {
        val r = radius; val part = role; val hold = snap
        queue.trySend { engine.characterPartsStroke(from.x, from.y, to.x, to.y, r, part, hold, phase) }
    }

    fun fill(at: Offset) {
        val part = role
        queue.trySend { engine.characterPartsFill(at.x, at.y, part) }
    }

    /** "Identificar": a parte embaixo do dedo vira a escolhida e o pincel volta. */
    fun pick(at: Offset) {
        queue.trySend {
            val found = engine.characterPartsRoleAt(at.x, at.y)
            scope.launch {
                role = found
                tool = PartTool.Brush
                queue.trySend {}
            }
        }
    }

    fun undo() { queue.trySend { engine.characterPartsUndo() } }

    /** Sai guardando o que foi pintado (um passo de desfazer no projeto). */
    fun finish() {
        if (layer == null || working) return
        working = true
        scope.launch {
            // Espera o último traço entrar na fila antes de saber se há o que guardar.
            var dirty = false
            val info = IntArray(5)
            withContext(worker) {
                while (true) (queue.tryReceive().getOrNull() ?: break)()
                dirty = engine.characterPartsInfo(info) && info[3] != 0
            }
            if (!dirty) { working = false; close(); return@launch }
            busy(R.string.l2d_fix_saving)
            val made = try {
                withContext(Dispatchers.IO) { engine.characterPartsApply() }
            } finally {
                working = false
                busy(null)
            }
            // Falhou: a pintura continua aberta para tentar de novo.
            if (made < 0) { onFailed(); return@launch }
            close()
            onFixed()
        }
    }

    /** Sai sem guardar. */
    fun close() {
        layer = null
        frame = null
        spare = null
        queue.trySend { pixels = null }
        steps = 0
        changed = false
        queue.trySend { engine.characterPartsClose() }
    }

    companion object {
        private const val VIEW_SIDE = 1600f
        const val BACKGROUND = 0
        const val FRINGE = 16
        /** PartEditor::kErase. */
        const val ERASE = 255
        val Head = listOf(
            PartRoleItem(16, R.string.l2d_role_fringe), PartRoleItem(17, R.string.l2d_role_locks), PartRoleItem(1, R.string.l2d_role_back),
            PartRoleItem(19, R.string.l2d_role_accessory), PartRoleItem(18, R.string.l2d_role_glasses), PartRoleItem(4, R.string.l2d_role_face),
            PartRoleItem(5, R.string.l2d_role_ears), PartRoleItem(14, R.string.l2d_role_nose), PartRoleItem(15, R.string.l2d_part_mouth),
        )
        val Eyes = listOf(
            PartRoleItem(8, R.string.l2d_role_iris_l), PartRoleItem(9, R.string.l2d_role_iris_r),
            PartRoleItem(6, R.string.l2d_role_white_l), PartRoleItem(7, R.string.l2d_role_white_r),
            PartRoleItem(10, R.string.l2d_role_lash_l), PartRoleItem(11, R.string.l2d_role_lash_r),
            PartRoleItem(12, R.string.l2d_brow_left), PartRoleItem(13, R.string.l2d_brow_right),
        )
        val Body = listOf(
            PartRoleItem(2, R.string.l2d_role_body), PartRoleItem(3, R.string.l2d_role_neck),
            PartRoleItem(20, R.string.l2d_arm_left), PartRoleItem(21, R.string.l2d_arm_right),
            PartRoleItem(22, R.string.l2d_leg_left), PartRoleItem(23, R.string.l2d_leg_right),
        )
        val Out = listOf(PartRoleItem(BACKGROUND, R.string.l2d_role_background), PartRoleItem(ERASE, R.string.l2d_role_erase))

        /** Braço e perna precisam dos ossos, que nascem com o personagem: só os que já existem. */
        fun offered(items: List<PartRoleItem>, present: Int) = items.filter { (it.role !in 20..23 && it.role != BACKGROUND) || (present shr it.role) and 1 != 0 }

        @StringRes
        fun label(role: Int): Int = (Head + Eyes + Body + Out).firstOrNull { it.role == role }?.label ?: R.string.l2d_role_erase
    }
}

/** A tela de pintar, por cima do palco: um dedo pinta, dois aproximam e arrastam. */
@Composable
internal fun CharacterPartsStage(store: EditorStore, ui: EditorUi) {
    val parts = store.characterParts
    if (parts.layer == null) return
    // Painel trocado ou outra camada escolhida: guarda e sai, sem perder o que foi pintado.
    val here = ui.panel == EditorPanel.Character && store.primary == parts.layer
    LaunchedEffect(here) { if (!here) parts.finish() }
    val label = stringResource(R.string.l2d_fix_canvas, stringResource(CharacterPartsState.label(parts.role)))
    val view = androidx.compose.runtime.remember(parts.layer) { PartsView() }
    Box(Modifier.fillMaxSize().background(AureaColors.EditorTopBar).testTag("live2d.corrigir.tela").semantics { contentDescription = label }
        .pointerInput(parts) { partsGestures(parts, view) }) {
        Canvas(Modifier.fillMaxSize()) {
            val shot = parts.frame ?: return@Canvas
            val at = view.place(size, parts.width, parts.height)
            // Xadrez calmo: o que é transparente no desenho não se confunde com cor.
            val cell = 10.dp.toPx()
            clipRect(at.left, at.top, at.right, at.bottom) {
                drawRect(Checker0)
                val x0 = max(0f, at.left); val y0 = max(0f, at.top)
                var row = ((y0 - at.top) / cell).toInt()
                while (at.top + row * cell < min(size.height, at.bottom)) {
                    var col = ((x0 - at.left) / cell).toInt()
                    while (at.left + col * cell < min(size.width, at.right)) {
                        if ((row + col) and 1 == 0) drawRect(Checker1, Offset(at.left + col * cell, at.top + row * cell), Size(cell, cell))
                        col++
                    }
                    row++
                }
            }
            drawImage(shot.asImageBitmap(), srcSize = IntSize(shot.width, shot.height),
                dstOffset = IntOffset(at.left.roundToInt(), at.top.roundToInt()), dstSize = IntSize(at.width.roundToInt(), at.height.roundToInt()),
                filterQuality = if (at.width > shot.width * 2) FilterQuality.None else FilterQuality.Medium)
            view.finger?.let { p ->
                val r = max(2.dp.toPx(), parts.radius * max(at.width, at.height))
                drawCircle(Color.Black.copy(alpha = 0.5f), r + 1.dp.toPx(), p, style = Stroke(3.dp.toPx()))
                drawCircle(Color.White, r, p, style = Stroke(1.5.dp.toPx()))
            }
        }
    }
}

private val Checker0 = Color(0xFF24262C)
private val Checker1 = Color(0xFF2D3037)

/** Zoom e deslocamento da tela de pintar (1 = cabe inteiro). */
private class PartsView {
    var zoom by mutableFloatStateOf(1f)
    var pan by mutableStateOf(Offset.Zero)
    var finger by mutableStateOf<Offset?>(null)

    fun place(box: Size, w: Int, h: Int): Rect {
        val fit = min(box.width / w, box.height / h) * 0.96f * zoom
        val size = Size(w * fit, h * fit)
        return Rect(Offset(box.width / 2 + pan.x - size.width / 2, box.height / 2 + pan.y - size.height / 2), size)
    }
}

private suspend fun androidx.compose.ui.input.pointer.PointerInputScope.partsGestures(parts: CharacterPartsState, view: PartsView) = awaitEachGesture {
    val down = awaitFirstDown(requireUnconsumed = false)
    down.consume()
    val box = Size(size.width.toFloat(), size.height.toFloat())
    fun at(p: Offset): Offset {
        val r = view.place(box, parts.width, parts.height)
        return Offset((p.x - r.left) / r.width, (p.y - r.top) / r.height)
    }
    val brush = parts.tool == PartTool.Brush
    var last = down.position
    var painting = false
    var moving = false
    if (brush) view.finger = down.position
    try {
        while (true) {
            val event = awaitPointerEvent()
            val pressed = event.changes.filter { it.pressed }
            if (!moving && pressed.size >= 2) {
                // O segundo dedo chegou: era zoom. O começo de traço que já saiu volta atrás.
                moving = true
                view.finger = null
                if (painting) { parts.stroke(at(last), at(last), 2); parts.undo(); painting = false }
            }
            if (moving) {
                if (pressed.size >= 2) {
                    val c = event.calculateCentroid(useCurrent = false)
                    val z = (view.zoom * event.calculateZoom()).coerceIn(1f, 12f)
                    val k = z / view.zoom
                    val center = Offset(box.width / 2, box.height / 2)
                    val next = (view.pan + center - c) * k + c - center + event.calculatePan()
                    view.zoom = z
                    val r = view.place(box, parts.width, parts.height)
                    val limX = max(0f, r.width / 2); val limY = max(0f, r.height / 2)
                    view.pan = if (z <= 1f) Offset.Zero else Offset(next.x.coerceIn(-limX, limX), next.y.coerceIn(-limY, limY))
                }
            } else {
                val change = event.changes.firstOrNull { it.id == down.id }
                if (change != null && change.pressed && brush) {
                    if (!painting && (change.position - down.position).getDistance() > viewConfiguration.touchSlop * 0.35f) {
                        painting = true
                        parts.stroke(at(down.position), at(change.position), 0)
                        last = change.position
                    } else if (painting && change.position != last) {
                        parts.stroke(at(last), at(change.position), 1)
                        last = change.position
                    }
                    view.finger = change.position
                }
            }
            event.changes.forEach { it.consume() }
            if (pressed.isEmpty()) break
        }
        if (!moving) when {
            painting -> parts.stroke(at(last), at(last), 2)
            brush -> { parts.stroke(at(down.position), at(down.position), 0); parts.stroke(at(down.position), at(down.position), 2) }
            parts.tool == PartTool.Fill -> parts.fill(at(down.position))
            else -> parts.pick(at(down.position))
        }
        painting = false
    } finally {
        if (painting) parts.stroke(at(last), at(last), 2)
        view.finger = null
    }
}
